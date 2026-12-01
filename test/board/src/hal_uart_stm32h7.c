/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 UART 硬件直投实现
 * @note 寄存器布局是新版映射：CR1 0x00 / CR2 0x04 / CR3 0x08 / BRR 0x0C /
 *       GTPR 0x10 / RTOR 0x14 / RQR 0x18 / ISR 0x1C / ICR 0x20 /
 *       RDR 0x24 / TDR 0x28，与 F1/F4 的 SR/DR/BRR/CR1 顺序不同
 * @note 轮询模式直接用 RXNE 标志；it_enable 打开时额外使能 RXNEIE 与 NVIC，
 *       由中断层负责把 IRQ 分发到 VIRQ(uart, N)
 */
#include "hal_uart.h"
#include "status.h"
#include "compiler_compat.h"

#define USART_CR1     0x00u
#define USART_CR2     0x04u
#define USART_CR3     0x08u
#define USART_BRR     0x0Cu
#define USART_ISR     0x1Cu
#define USART_ICR     0x20u
#define USART_RDR     0x24u
#define USART_TDR     0x28u

#define CR1_UE     (1u << 0)
#define CR1_RE     (1u << 2)
#define CR1_TE     (1u << 3)
#define CR1_RXNEIE (1u << 5)

#define CR2_STOP_2BIT (2u << 12)

#define ISR_RXNE (1u << 5)
#define ISR_TC   (1u << 6)
#define ISR_TXE  (1u << 7)

#define ICR_TCCF (1u << 6)

/* APB2 上 USART1/6、APB1 上其余；测试平台两路都是 200 MHz（与 Renode 平台描述一致） */
#ifndef HAL_UART_PCLK_HZ
#define HAL_UART_PCLK_HZ 200000000u
#endif

/* 轮询等待的迭代预算：不是精确毫秒，只保证有界且随时间线性放大 */
#define UART_SPIN_PER_MS 20000u

#define GPIO_MODER 0x00u
#define GPIO_OTYPER 0x04u
#define GPIO_OSPEEDR 0x08u
#define GPIO_AFR0 0x20u

static inline volatile uint32_t* uart_reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

static inline uint32_t gpio_pin_index (uint32_t pin)
{
    uint32_t idx = 0;

    while ((pin > 1u) && (idx < 31u))
    {
        pin >>= 1;
        idx++;
    }
    return idx;
}

/* 把某个引脚切成复用模式并写 AF 号：UART 的 TX/RX 都走这条路 */
static void uart_pin_config (const struct hal_uart_pin_cfg* pin)
{
    uint32_t           idx;
    uint32_t           off;
    uint32_t           shift;
    volatile uint32_t* moder;
    volatile uint32_t* afr;

    if (!pin->port || !pin->pin)
        return;

    idx   = gpio_pin_index(pin->pin);
    off   = GPIO_AFR0 + ((idx / 8u) * 4u);
    shift = (idx % 8u) * 4u;

    moder = uart_reg(pin->port, GPIO_MODER);
    *moder = (*moder & ~(3u << (idx * 2u))) | (2u << (idx * 2u)); /* 复用模式 */

    afr  = uart_reg(pin->port, off);
    *afr = (*afr & ~(0xFu << shift)) | ((pin->af & 0xFu) << shift);

    /* 复用输出固定推挽，速度按配置位写 */
    *uart_reg(pin->port, GPIO_OTYPER) &= ~pin->pin;
    *uart_reg(pin->port, GPIO_OSPEEDR) =
        (*uart_reg(pin->port, GPIO_OSPEEDR) & ~(3u << (idx * 2u))) |
        ((pin->speed & 3u) << (idx * 2u));
}

/* 波特率：OVER8=0 时 BRR = fCK / baud，整数部分在高 12 位、小数在低 4 位 */
static uint32_t uart_baud_div (uint32_t baud)
{
    if (!baud)
        return 0u;

    return (HAL_UART_PCLK_HZ + (baud / 2u)) / baud;
}

static uint32_t uart_spin_budget (uint32_t timeout_ms)
{
    return (timeout_ms == 0u) ? 0u : (timeout_ms * UART_SPIN_PER_MS);
}

/*============================================================================*/
/* 初始化与开关                                                               */
/*============================================================================*/

mt_err_t hal_uart_dev_init (struct hal_uart_bus_host* host, const struct hal_uart_config* cfg)
{
    if (!host || !cfg || !cfg->uart || !cfg->baud_rate)
        return MINI_ERR_INVAL;

    host->cfg        = *cfg;
    host->uart       = cfg->uart;
    host->uart_queue = NULL;
    host->rx_dropped = 0u;
    host->status     = 0u;
    host->hw_inited  = false;

    if (fifo_uni_init(&host->rx_fifo, host->rx_buf, (uint16_t)sizeof(uint8_t),
                      (uint16_t)HAL_UART_RX_RING_SIZE) != 0)
        return MINI_ERR_INVAL;

    return MINI_OK;
}

mt_err_t hal_uart_dev_hw_open (struct hal_uart_bus_host* host)
{
    const struct hal_uart_config* cfg;
    uint32_t                      cr1;

    if (!host || !host->uart)
        return MINI_ERR_INVAL;

    cfg = &host->cfg;

    uart_pin_config(&cfg->tx);
    uart_pin_config(&cfg->rx);

    *uart_reg(host->uart, USART_BRR) = uart_baud_div(cfg->baud_rate);

    /* 停止位：0/1 都按 1 位，2 按 2 位（其余位宽在 H7 上非法） */
    *uart_reg(host->uart, USART_CR2) = (cfg->stop_bits == 2u) ? CR2_STOP_2BIT : 0u;

    /* 硬件流控与过采样保持复位值，本平台只做常规 8N1 */
    *uart_reg(host->uart, USART_CR3) = 0u;

    cr1 = CR1_UE;
    if ((cfg->direction == 2u) || (cfg->hw_control == 0u)) /* 默认收发都开 */
    {
        cr1 |= CR1_TE | CR1_RE;
    }

    if ((cfg->it_enable != 0u) && (cfg->irqn >= 0))
    {
        cr1 |= CR1_RXNEIE;
        /* NVIC 使能排在最后，避免中断先于硬件配置就绪到来 */
        *(volatile uint32_t*)0xE000E100u = (1u << (uint32_t)cfg->irqn);
    }

    *uart_reg(host->uart, USART_CR1) = cr1;

    host->hw_inited = true;
    return MINI_OK;
}

mt_err_t hal_uart_dev_hw_close (struct hal_uart_bus_host* host)
{
    if (!host || !host->uart)
        return MINI_ERR_INVAL;

    *uart_reg(host->uart, USART_CR1) = 0u; /* 清 UE 让外设回到复位态 */
    host->hw_inited = false;
    return MINI_OK;
}

/*============================================================================*/
/* 收发                                                                       */
/*============================================================================*/

mt_err_t hal_uart_write (struct hal_uart_dev* pdev, const uint8_t* data, size_t len,
                         uint32_t timeout_ms)
{
    struct hal_uart_bus_host* host;
    uint32_t                  budget;

    if (!pdev || !pdev->ctlr || (!data && len))
        return MINI_ERR_INVAL;
    if (!len)
        return MINI_OK;

    host   = pdev->ctlr;
    budget = uart_spin_budget(timeout_ms);

    for (size_t i = 0; i < len; i++)
    {
        uint32_t guard = 0u;

        while ((*uart_reg(host->uart, USART_ISR) & ISR_TXE) == 0u)
        {
            if (++guard > budget)
                return MINI_ERR_TIMEOUT;
        }
        *uart_reg(host->uart, USART_TDR) = data[i];
    }

    /* 等最后一字节移出移位寄存器，保证调用返回时线路上已经发完 */
    {
        uint32_t guard = 0u;

        while ((*uart_reg(host->uart, USART_ISR) & ISR_TC) == 0u)
        {
            if (++guard > budget)
                return MINI_ERR_TIMEOUT;
        }
        *uart_reg(host->uart, USART_ICR) = ICR_TCCF;
    }

    return MINI_OK;
}

mt_err_t hal_uart_read (struct hal_uart_dev* pdev, uint8_t* data, size_t len,
                        uint32_t timeout_ms)
{
    struct hal_uart_bus_host* host;
    uint32_t                  budget;

    if (!pdev || !pdev->ctlr || !data)
        return MINI_ERR_INVAL;
    if (!len)
        return MINI_OK;

    host   = pdev->ctlr;
    budget = uart_spin_budget(timeout_ms);

    for (size_t i = 0; i < len; i++)
    {
        uint32_t guard = 0u;

        /* 中断模式优先从环形缓冲取，轮询模式直接看 RXNE */
        if (fifo_uni_read_block(&host->rx_fifo, &data[i], 1u, NULL) == 0)
            continue;

        while ((*uart_reg(host->uart, USART_ISR) & ISR_RXNE) == 0u)
        {
            if (++guard > budget)
                return MINI_ERR_TIMEOUT;
        }
        data[i] = (uint8_t)(*uart_reg(host->uart, USART_RDR) & 0xFFu);
    }

    return MINI_OK;
}

/* 本平台没接 DMA：配置里没开就按约定返回 NOTSUPP，开了也还没实现 */
mt_err_t hal_uart_write_dma (struct hal_uart_dev* pdev, const uint8_t* data, size_t len,
                             uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(data);
    MINI_IGNORE_RESULT(len);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_uart_dma_abort (struct hal_uart_dev* pdev)
{
    MINI_IGNORE_RESULT(pdev);

    return MINI_ERR_NOTSUPP;
}

/*============================================================================*/
/* VIRQ 索引                                                                  */
/*============================================================================*/

int hal_uart_virq_index (uintptr_t uart_base)
{
    switch (uart_base)
    {
        case 0x40011000u: return 0; /* USART1 */
        case 0x40004400u: return 1; /* USART2 */
        case 0x40004800u: return 2; /* USART3 */
        case 0x40004C00u: return 3; /* UART4  */
        case 0x40005000u: return 4; /* UART5  */
        case 0x40011400u: return 5; /* USART6 */
        case 0x40007800u: return 6; /* UART7  */
        case 0x40007C00u: return 7; /* UART8  */
        default: return -1;
    }
}
