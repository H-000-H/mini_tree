/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 I2C 硬件直投实现
 * @note 寄存器：CR1 0x00 / CR2 0x04 / OAR1 0x08 / OAR2 0x0C / TIMINGR 0x10 /
 *       TIMEOUTR 0x14 / ISR 0x18 / ICR 0x1C / PECR 0x20 / RXDR 0x24 / TXDR 0x28
 * @note 只实现主机轮询：写事务走 TXIS/TXDR，读事务走 RXNE/RXDR，
 *       一次事务用 AUTOEND 自动收尾，结束时检查 NACKF 判断从机是否存在
 */
#include "hal_i2c.h"
#include "status.h"
#include "compiler_compat.h"

#define I2C_CR1    0x00u
#define I2C_CR2    0x04u
#define I2C_TIMINGR 0x10u
#define I2C_ISR    0x18u
#define I2C_ICR    0x1Cu
#define I2C_RXDR   0x24u
#define I2C_TXDR   0x28u

#define CR1_PE (1u << 0)

#define CR2_START   (1u << 13)
#define CR2_STOP    (1u << 14)
#define CR2_NBYTES  (0xFFu << 16)
#define CR2_RELOAD  (1u << 24)
#define CR2_AUTOEND (1u << 25)
#define CR2_RD_WRN  (1u << 10)

#define ISR_TXIS  (1u << 1)
#define ISR_RXNE  (1u << 2)
#define ISR_NACKF (1u << 4)
#define ISR_STOPF (1u << 5)
#define ISR_TC    (1u << 6)
#define ISR_BERR  (1u << 7)
#define ISR_ARLO  (1u << 8)

#define ICR_NACKCF (1u << 4)
#define ICR_STOPCF (1u << 5)
#define ICR_BERRCF (1u << 8)
#define ICR_ARLOCF (1u << 9)

#define I2C_SPIN_PER_MS 20000u

/* 时钟频率到 TIMINGR：PRESC 固定 /10，低/高电平各占一半，够 100k/400k 用 */
#ifndef HAL_I2C_PCLK_HZ
#define HAL_I2C_PCLK_HZ 200000000u
#endif

static inline volatile uint32_t* i2c_reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

static uint32_t i2c_spin_budget (uint32_t timeout_ms)
{
    return (timeout_ms == 0u) ? 0u : (timeout_ms * I2C_SPIN_PER_MS);
}

static mt_err_t i2c_wait_isr (uintptr_t i2c, uint32_t mask, uint32_t timeout_ms)
{
    const uint32_t budget = i2c_spin_budget(timeout_ms);
    uint32_t       guard  = 0u;

    for (;;)
    {
        if ((*i2c_reg(i2c, I2C_ISR) & mask) != 0u)
            return MINI_OK;
        if (++guard > budget)
            return MINI_ERR_TIMEOUT;
    }
}

static uint32_t i2c_timing (uint32_t speed_hz)
{
    /* 分频到 20 MHz：PRESC=9 -> (9+1) 分频 */
    const uint32_t ticks = HAL_I2C_PCLK_HZ / 10u;
    uint32_t       half  = (speed_hz == 0u) ? 100u : (ticks / speed_hz / 2u);

    if (half < 4u)
        half = 4u;
    if (half > 255u)
        half = 255u;

    return (9u << 28) | (4u << 20) | (2u << 16) | ((half & 0xFFu) << 8) | (half & 0xFFu);
}

/* 一次事务的公共收尾：等 STOPF/TC，检查并清标志 */
static mt_err_t i2c_finish (uintptr_t i2c, uint32_t timeout_ms)
{
    const uint32_t mask = ISR_STOPF | ISR_TC | ISR_NACKF | ISR_BERR | ISR_ARLO;

    if (i2c_wait_isr(i2c, mask, timeout_ms) != MINI_OK)
        return MINI_ERR_TIMEOUT;

    {
        const uint32_t isr = *i2c_reg(i2c, I2C_ISR);

        *i2c_reg(i2c, I2C_ICR) = ICR_NACKCF | ICR_STOPCF | ICR_BERRCF | ICR_ARLOCF;

        if ((isr & ISR_NACKF) != 0u)
            return MINI_ERR_IO; /* 从机没有应答 */
        if ((isr & (ISR_BERR | ISR_ARLO)) != 0u)
            return MINI_ERR_IO;
    }

    return MINI_OK;
}

/* 写事务：START -> 逐字节 TXIS/TXDR -> STOPF */
static mt_err_t i2c_write_raw (struct hal_i2c_bus_host* host, uint32_t address,
                               const uint8_t* tx, size_t len, uint32_t timeout_ms)
{
    const uintptr_t i2c = host->i2c;

    *i2c_reg(i2c, I2C_CR2) = ((address & 0x7Fu) << 1) | ((uint32_t)len << 16) | CR2_START |
                             CR2_AUTOEND;

    for (size_t i = 0; i < len; i++)
    {
        if (i2c_wait_isr(i2c, ISR_TXIS | ISR_NACKF, timeout_ms) != MINI_OK)
            return MINI_ERR_TIMEOUT;

        /* 从机没应答就立刻收手：继续往 TXDR 写只会被硬件丢弃 */
        if ((*i2c_reg(i2c, I2C_ISR) & ISR_NACKF) != 0u)
        {
            *i2c_reg(i2c, I2C_ICR) = ICR_NACKCF | ICR_STOPCF;
            return MINI_ERR_IO;
        }

        *i2c_reg(i2c, I2C_TXDR) = tx[i];
    }

    return i2c_finish(i2c, timeout_ms);
}

/* 读事务：START(RD_WRN) -> 逐字节 RXNE/RXDR -> STOPF */
static mt_err_t i2c_read_raw (struct hal_i2c_bus_host* host, uint32_t address, uint8_t* rx,
                              size_t len, uint32_t timeout_ms)
{
    const uintptr_t i2c = host->i2c;

    *i2c_reg(i2c, I2C_CR2) = ((address & 0x7Fu) << 1) | ((uint32_t)len << 16) | CR2_RD_WRN |
                             CR2_START | CR2_AUTOEND;

    for (size_t i = 0; i < len; i++)
    {
        if (i2c_wait_isr(i2c, ISR_RXNE | ISR_NACKF, timeout_ms) != MINI_OK)
            return MINI_ERR_TIMEOUT;

        if ((*i2c_reg(i2c, I2C_ISR) & ISR_NACKF) != 0u)
        {
            *i2c_reg(i2c, I2C_ICR) = ICR_NACKCF | ICR_STOPCF;
            return MINI_ERR_IO;
        }

        rx[i] = (uint8_t)(*i2c_reg(i2c, I2C_RXDR) & 0xFFu);
    }

    return i2c_finish(i2c, timeout_ms);
}

/*============================================================================*/
/* 总线                                                                       */
/*============================================================================*/

mt_err_t hal_i2c_bus_host_init (struct hal_i2c_bus_host* host, int hw_idx,
                                const struct hal_i2c_bus_config* cfg)
{
    if (!host || !cfg || !cfg->i2c)
        return MINI_ERR_INVAL;

    host->cfg       = *cfg;
    host->i2c       = cfg->i2c;
    host->hw_idx    = hw_idx;
    host->ref_count = 0;
    host->bus_ready = false;
    host->hw_inited = false;

    return MINI_OK;
}

mt_err_t hal_i2c_bus_host_deinit (struct hal_i2c_bus_host* host)
{
    if (!host || !host->i2c)
        return MINI_ERR_INVAL;

    *i2c_reg(host->i2c, I2C_CR1) = 0u;

    host->bus_ready = false;
    host->hw_inited = false;
    host->ref_count = 0;

    return MINI_OK;
}

mt_err_t hal_i2c_dev_init (struct hal_i2c_dev* pdev, struct hal_i2c_bus_host* host,
                           const struct hal_i2c_device_config* dev_cfg)
{
    if (!pdev || !host || !dev_cfg)
        return MINI_ERR_INVAL;

    pdev->ctlr    = host;
    pdev->cfg     = *dev_cfg;
    pdev->hw_open = 0;

    return MINI_OK;
}

mt_err_t hal_i2c_dev_deinit (struct hal_i2c_dev* pdev)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    pdev->ctlr    = NULL;
    pdev->hw_open = 0;

    return MINI_OK;
}

mt_err_t hal_i2c_dev_hw_open (struct hal_i2c_dev* pdev)
{
    struct hal_i2c_bus_host* host;

    if (!pdev || !pdev->ctlr)
        return MINI_ERR_INVAL;

    host = pdev->ctlr;

    if (!host->hw_inited)
    {
        /* 先关再配：PE=0 时才能写 TIMINGR */
        *i2c_reg(host->i2c, I2C_CR1) = 0u;
        *i2c_reg(host->i2c, I2C_TIMINGR) = i2c_timing(pdev->cfg.clock_speed_hz);
        *i2c_reg(host->i2c, I2C_ICR)     = 0x3F38u; /* 清掉全部挂起标志 */
        *i2c_reg(host->i2c, I2C_CR1)     = CR1_PE;

        host->active_cfg = pdev->cfg;
        host->hw_inited  = true;
        host->bus_ready  = true;
    }

    pdev->hw_open = 1;
    host->ref_count++;

    return MINI_OK;
}

mt_err_t hal_i2c_dev_hw_close (struct hal_i2c_dev* pdev)
{
    if (!pdev || !pdev->ctlr)
        return MINI_ERR_INVAL;

    pdev->hw_open = 0;
    if (pdev->ctlr->ref_count > 0)
        pdev->ctlr->ref_count--;

    return MINI_OK;
}

/*============================================================================*/
/* 传输                                                                       */
/*============================================================================*/

mt_err_t hal_i2c_sync (struct hal_i2c_dev* pdev, const uint8_t* tx, uint8_t* rx, size_t len,
                       uint32_t timeout_ms)
{
    struct hal_i2c_bus_host* host;
    uint32_t                 address;
    mt_err_t                 err;

    if (!pdev || !pdev->ctlr || !len || (!tx && !rx))
        return MINI_ERR_INVAL;

    host    = pdev->ctlr;
    address = pdev->cfg.address;

    /* 先写后读：写的是寄存器地址/命令，读的是从机返回的数据 */
    if (tx)
    {
        err = i2c_write_raw(host, address, tx, len, timeout_ms);
        if (err != MINI_OK)
            return err;
    }

    if (rx)
        return i2c_read_raw(host, address, rx, len, timeout_ms);

    return MINI_OK;
}

mt_err_t hal_i2c_write (struct hal_i2c_dev* pdev, const uint8_t* tx, size_t len,
                        uint32_t timeout_ms)
{
    if (!pdev || !pdev->ctlr || !tx || !len)
        return MINI_ERR_INVAL;

    return i2c_write_raw(pdev->ctlr, pdev->cfg.address, tx, len, timeout_ms);
}

mt_err_t hal_i2c_read (struct hal_i2c_dev* pdev, uint8_t* rx, size_t len, uint32_t timeout_ms)
{
    if (!pdev || !pdev->ctlr || !rx || !len)
        return MINI_ERR_INVAL;

    return i2c_read_raw(pdev->ctlr, pdev->cfg.address, rx, len, timeout_ms);
}

/* 本平台没接 DMA：按约定返回 NOTSUPP */
mt_err_t hal_i2c_dma_write (struct hal_i2c_dev* pdev, const uint8_t* tx, size_t len,
                            uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(tx);
    MINI_IGNORE_RESULT(len);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_i2c_dma_read (struct hal_i2c_dev* pdev, uint8_t* rx, size_t len,
                           uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(rx);
    MINI_IGNORE_RESULT(len);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}

mt_err_t hal_i2c_dma_write_then_read (struct hal_i2c_dev* pdev, const uint8_t* tx, uint8_t* rx,
                                      size_t len, uint32_t timeout_ms)
{
    MINI_IGNORE_RESULT(pdev);
    MINI_IGNORE_RESULT(tx);
    MINI_IGNORE_RESULT(rx);
    MINI_IGNORE_RESULT(len);
    MINI_IGNORE_RESULT(timeout_ms);

    return MINI_ERR_NOTSUPP;
}
