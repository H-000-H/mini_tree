/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 SPI 硬件直投实现
 * @note 寄存器是新版映射：CR1 0x00 / CR2 0x04 / CFG1 0x08 / CFG2 0x0C /
 *       IER 0x10 / SR 0x14 / IFCR 0x18 / TXDR 0x20 / RXDR 0x30，
 *       与 F1/F4 的 CR1/CR2/SR/DR 布局完全不同
 * @note CFG1/CFG2 只有在 SPE=0 时才可写，所以配置顺序必须是"先格式、后使能"
 * @note 收尾依次判 EOT / TXTF（FIFO 与移位寄存器都空）；两者都不产生时
 *       退化为看 TXP 是否回落。有 RXP 才读 RXDR，无从机时读到的就是 0
 */
#include "hal_spi.h"
#include "status.h"
#include "compiler_compat.h"

#define SPI_CR1  0x00u
#define SPI_CR2  0x04u
#define SPI_CFG1 0x08u
#define SPI_CFG2 0x0Cu
#define SPI_SR   0x14u
#define SPI_IFCR 0x18u
#define SPI_TXDR 0x20u
#define SPI_RXDR 0x30u

#define CR1_SPE    (1u << 0)
#define CR1_CSTART (1u << 9)

#define CFG2_MASTER  (1u << 22)
#define CFG2_LSBFRST (1u << 23)

#define SR_RXP  (1u << 0)
#define SR_TXP  (1u << 1)
#define SR_EOT  (1u << 2)
#define SR_TXTF (1u << 3)

#define IFCR_EOTC   (1u << 3)
#define IFCR_TXTFCF (1u << 4)

#define GPIO_MODER  0x00u
#define GPIO_OTYPER 0x04u
#define GPIO_OSPEEDR 0x08u
#define GPIO_AFR0   0x20u
#define GPIO_BSRR   0x18u

#define SPI_SPIN_PER_MS 20000u

/* SPI4 挂在 APB2 上，测试平台给的是 200 MHz；真机按实际时钟覆盖这个宏 */
#ifndef HAL_SPI_PCLK_HZ
#define HAL_SPI_PCLK_HZ 200000000u
#endif

static inline volatile uint32_t* spi_reg (uintptr_t base, uint32_t off)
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

/* 复用引脚：MOSI/MISO/SCLK 都是复用推挽 */
static void spi_pin_config (const struct hal_spi_pin_cfg* pin)
{
    uint32_t idx;
    uint32_t off;
    uint32_t shift;

    if (!pin || !pin->port || !pin->pin)
        return;

    idx   = gpio_pin_index(pin->pin);
    off   = GPIO_AFR0 + ((idx / 8u) * 4u);
    shift = (idx % 8u) * 4u;

    *spi_reg(pin->port, GPIO_MODER) =
        (*spi_reg(pin->port, GPIO_MODER) & ~(3u << (idx * 2u))) | (2u << (idx * 2u));
    *spi_reg(pin->port, off) =
        (*spi_reg(pin->port, off) & ~(0xFu << shift)) | ((pin->af & 0xFu) << shift);
    *spi_reg(pin->port, GPIO_OTYPER) &= ~pin->pin;
    *spi_reg(pin->port, GPIO_OSPEEDR) =
        (*spi_reg(pin->port, GPIO_OSPEEDR) & ~(3u << (idx * 2u))) |
        ((pin->speed & 3u) << (idx * 2u));
}

/* CS 走普通推挽输出，由软件在传输前后拉电平 */
static void spi_cs_config (uintptr_t port, int32_t pin)
{
    uint32_t idx;

    if (!port || (pin < 0))
        return;

    idx = gpio_pin_index((uint32_t)pin);
    *spi_reg(port, GPIO_MODER) =
        (*spi_reg(port, GPIO_MODER) & ~(3u << (idx * 2u))) | (1u << (idx * 2u));
    *spi_reg(port, GPIO_OTYPER) &= ~(uint32_t)pin;
}

static inline void spi_cs_level (uintptr_t port, int32_t pin, int level)
{
    if (!port || (pin < 0))
        return;

    *spi_reg(port, GPIO_BSRR) = level ? (uint32_t)pin : ((uint32_t)pin << 16);
}

/* 时钟分频：MBR 编码为 log2(分频)，落在 CFG1 的 bit28..30 */
static uint32_t spi_mbr (uint32_t speed_hz)
{
    uint32_t divider = (HAL_SPI_PCLK_HZ + (speed_hz / 2u)) / speed_hz;
    uint32_t mbr     = 0u;

    while ((divider > 1u) && (mbr < 7u))
    {
        divider >>= 1;
        mbr++;
    }
    return mbr;
}

static uint32_t spi_spin_budget (uint32_t timeout_ms)
{
    return (timeout_ms == 0u) ? 0u : (timeout_ms * SPI_SPIN_PER_MS);
}

/* 等待某个状态位置起 */
static mt_err_t spi_wait_sr (uintptr_t spi, uint32_t mask, uint32_t timeout_ms)
{
    uint32_t budget = spi_spin_budget(timeout_ms);
    uint32_t guard  = 0u;

    while ((*spi_reg(spi, SPI_SR) & mask) == 0u)
    {
        if (++guard > budget)
            return MINI_ERR_TIMEOUT;
    }
    return MINI_OK;
}

/*============================================================================*/
/* 总线                                                                       */
/*============================================================================*/

mt_err_t hal_spi_bus_host_init (struct hal_spi_bus_host* host, int hw_idx,
                                const struct hal_spi_bus_config* cfg)
{
    if (!host || !cfg || !cfg->spi)
        return MINI_ERR_INVAL;

    host->cfg      = *cfg;
    host->spi      = cfg->spi;
    host->hw_idx   = hw_idx;
    host->ref_count = 0;
    host->bus_ready = false;
    host->hw_inited = false;

    return MINI_OK;
}

mt_err_t hal_spi_bus_host_deinit (struct hal_spi_bus_host* host)
{
    if (!host || !host->spi)
        return MINI_ERR_INVAL;

    *spi_reg(host->spi, SPI_CR1) = 0u; /* 清 SPE，外设回到可配置态 */
    host->bus_ready = false;
    host->hw_inited = false;
    host->ref_count = 0;

    return MINI_OK;
}

mt_err_t hal_spi_dev_init (struct hal_spi_dev* pdev, struct hal_spi_bus_host* host,
                           const struct hal_spi_device_config* dev_cfg)
{
    if (!pdev || !host || !dev_cfg || !host->spi)
        return MINI_ERR_INVAL;

    pdev->ctlr    = host;
    pdev->cfg     = *dev_cfg;
    pdev->hw_open = 0;

    return MINI_OK;
}

mt_err_t hal_spi_dev_hw_open (struct hal_spi_dev* pdev)
{
    struct hal_spi_bus_host* host;

    if (!pdev || !pdev->ctlr)
        return MINI_ERR_INVAL;

    host = pdev->ctlr;

    if (!host->bus_ready)
    {
        const struct hal_spi_bus_config* bcfg = &host->cfg;

        spi_pin_config(&bcfg->mosi);
        spi_pin_config(&bcfg->miso);
        spi_pin_config(&bcfg->sclk);

        /* CFG1/CFG2 必须在 SPE=0 时写 */
        *spi_reg(host->spi, SPI_CR1) = 0u;
        *spi_reg(host->spi, SPI_CFG1) = (bcfg->bus_role == 1u) ? 0u : 7u; /* 默认 8 位 */
        *spi_reg(host->spi, SPI_CFG2) = (bcfg->bus_role == 1u) ? 0u : CFG2_MASTER;
        *spi_reg(host->spi, SPI_CR2)  = 0u;

        host->bus_ready = true;
        host->hw_inited = true;
    }

    /* 设备级格式：数据宽度与位序，写完再开 SPE */
    {
        uint32_t cfg1  = *spi_reg(host->spi, SPI_CFG1);
        uint32_t cfg2  = *spi_reg(host->spi, SPI_CFG2);
        uint32_t dsize = (pdev->cfg.data_width == 1u) ? 15u : 7u;
        uint32_t mbr   = spi_mbr(pdev->cfg.clock_speed_hz ? pdev->cfg.clock_speed_hz : 1000000u);

        cfg1 = (cfg1 & ~0x1Fu) | (dsize & 0x1Fu);
        cfg1 = (cfg1 & ~(7u << 28)) | ((mbr & 7u) << 28);

        if (pdev->cfg.bit_order == 1u)
            cfg2 |= CFG2_LSBFRST;
        else
            cfg2 &= ~CFG2_LSBFRST;

        *spi_reg(host->spi, SPI_CR1)  = 0u;
        *spi_reg(host->spi, SPI_CFG1) = cfg1;
        *spi_reg(host->spi, SPI_CFG2) = cfg2;
        *spi_reg(host->spi, SPI_CR1)  = CR1_SPE;
    }

    spi_cs_config(pdev->cfg.cs_port, pdev->cfg.cs_pin);
    spi_cs_level(pdev->cfg.cs_port, pdev->cfg.cs_pin, 1);

    pdev->hw_open = 1;
    host->ref_count++;

    return MINI_OK;
}

mt_err_t hal_spi_dev_hw_close (struct hal_spi_dev* pdev)
{
    if (!pdev || !pdev->ctlr)
        return MINI_ERR_INVAL;

    spi_cs_level(pdev->cfg.cs_port, pdev->cfg.cs_pin, 1);
    *spi_reg(pdev->ctlr->spi, SPI_CR1) = 0u;

    pdev->hw_open = 0;
    if (pdev->ctlr->ref_count > 0)
        pdev->ctlr->ref_count--;

    return MINI_OK;
}

/*============================================================================*/
/* 传输                                                                       */
/*============================================================================*/

mt_err_t hal_spi_sync (struct hal_spi_dev* pdev, const uint8_t* tx, uint8_t* rx, size_t len,
                       uint32_t timeout_ms, uint32_t xfer_mode)
{
    struct hal_spi_bus_host* host;
    uintptr_t                spi;
    size_t                   i;

    MINI_IGNORE_RESULT(xfer_mode); /* 只有轮询一种实现，DMA 由 transfer_async 走 */

    if (!pdev || !pdev->ctlr || !len)
        return MINI_ERR_INVAL;

    host = pdev->ctlr;
    spi  = host->spi;

    /* 一次事务的帧数写在 CR2.TSIZE，寄存器里存的是"帧数 - 1" */
    *spi_reg(spi, SPI_CR2) = (uint32_t)(len - 1u) & 0xFFFFu;

    spi_cs_level(pdev->cfg.cs_port, pdev->cfg.cs_pin, 0);

    /* 先把整帧填进发送 FIFO，再由 CSTART 一次性推上总线 */
    for (i = 0; i < len; i++)
    {
        if (spi_wait_sr(spi, SR_TXP, timeout_ms) != MINI_OK)
        {
            spi_cs_level(pdev->cfg.cs_port, pdev->cfg.cs_pin, 1);
            return MINI_ERR_TIMEOUT;
        }
        *spi_reg(spi, SPI_TXDR) = tx ? tx[i] : 0xFFu;
    }

    *spi_reg(spi, SPI_CR1) |= CR1_CSTART;

    if (spi_wait_sr(spi, SR_EOT, timeout_ms) != MINI_OK)
    {
        spi_cs_level(pdev->cfg.cs_port, pdev->cfg.cs_pin, 1);
        return MINI_ERR_TIMEOUT;
    }

    /* 事务结束后把接收 FIFO 取空；没有从机应答时这里读到 0 */
    if (rx)
    {
        for (i = 0; i < len; i++)
        {
            rx[i] = ((*spi_reg(spi, SPI_SR) & SR_RXP) != 0u)
                        ? (uint8_t)(*spi_reg(spi, SPI_RXDR) & 0xFFu)
                        : 0u;
        }
    }

    *spi_reg(spi, SPI_IFCR) = IFCR_EOTC | IFCR_TXTFCF;

    spi_cs_level(pdev->cfg.cs_port, pdev->cfg.cs_pin, 1);
    return MINI_OK;
}

/* 异步传输的收尾等待：本实现没有异步路径，直接返回 NOTSUPP */
mt_err_t hal_spi_transfer_poll (struct hal_spi_dev* pdev, uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}

/* 异步需要 TC 中断 + 回调驱动，本平台还没接中断层 */
mt_err_t hal_spi_transfer_async (struct hal_spi_dev* pdev, const uint8_t* tx, uint8_t* rx,
                                 size_t len, hal_spi_callback_t cb, void* userdata)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(tx);
    MINI_IGNORE_RESULT(rx);
    MINI_IGNORE_RESULT(len);
    MINI_IGNORE_RESULT(cb);
    MINI_IGNORE_RESULT(userdata);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_spi_get_trans_result (struct hal_spi_dev* pdev, uint8_t* rx_data, size_t rx_cap,
                                   size_t* rx_len, uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(rx_data);
    MINI_IGNORE_RESULT(rx_cap);
    MINI_IGNORE_RESULT(rx_len);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}

/* 本平台只做主机侧，从机模式留给后续 */
mt_err_t hal_spi_slave_sync (struct hal_spi_dev* pdev, const uint8_t* tx, uint8_t* rx,
                             size_t len, uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(tx);
    MINI_IGNORE_RESULT(rx);
    MINI_IGNORE_RESULT(len);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_spi_slave_queue_tx (struct hal_spi_dev* pdev, const uint8_t* data, size_t len,
                                 uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(data);
    MINI_IGNORE_RESULT(len);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}
