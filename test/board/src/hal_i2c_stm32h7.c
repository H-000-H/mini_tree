/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 I2C 硬件直投实现
 * @note 寄存器：CR1 0x00 / CR2 0x04 / OAR1 0x08 / OAR2 0x0C / TIMINGR 0x10 /
 *       TIMEOUTR 0x14 / ISR 0x18 / ICR 0x1C / PECR 0x20 / RXDR 0x24 / TXDR 0x28
 * @note 只实现主机轮询：写事务走 TXIS/TXDR，读事务走 RXNE/RXDR，
 *       一次事务用 AUTOEND 自动收尾，结束时检查 NACKF 判断从机是否存在
 */
#include "compiler_compat.h"
#include "hal_i2c.h"
#include "status.h"

#define I2C_CR1 0x00u
#define I2C_CR2 0x04u
#define I2C_OAR1 0x08u
#define I2C_TIMINGR 0x10u
#define I2C_ISR 0x18u
#define I2C_ICR 0x1Cu
#define I2C_RXDR 0x24u
#define I2C_TXDR 0x28u

#define CR1_PE (1u << 0)

#define OAR1_OA1EN (1u << 15)

#define CR2_START (1u << 13)
#define CR2_STOP (1u << 14)
#define CR2_NBYTES (0xFFu << 16)
#define CR2_RELOAD (1u << 24)
#define CR2_AUTOEND (1u << 25)
#define CR2_RD_WRN (1u << 10)

#define ISR_TXIS (1u << 1)
#define ISR_RXNE (1u << 2)
#define ISR_ADDR (1u << 3)
#define ISR_NACKF (1u << 4)
#define ISR_STOPF (1u << 5)
#define ISR_TC (1u << 6)
#define ISR_BERR (1u << 7)
#define ISR_ARLO (1u << 8)
#define ISR_DIR (1u << 16)

#define ICR_ADDRCF (1u << 3)
#define ICR_NACKCF (1u << 4)
#define ICR_STOPCF (1u << 5)
#define ICR_BERRCF (1u << 8)
#define ICR_ARLOCF (1u << 9)

#define I2C_SPIN_PER_MS 20000u

/* 时钟频率到 TIMINGR：PRESC 固定 /10，低/高电平各占一半，够 100k/400k 用 */
#ifndef HAL_I2C_PCLK_HZ
#define HAL_I2C_PCLK_HZ 200000000u
#endif

static uint32_t i2c_spin_budget(uint32_t timeout_ms)
{
	return (timeout_ms == 0u) ? 0u : (timeout_ms * I2C_SPIN_PER_MS);
}

static mt_err_t i2c_wait_isr(uintptr_t i2c, uint32_t mask, uint32_t timeout_ms)
{
	const uint32_t budget = i2c_spin_budget(timeout_ms);
	uint32_t       guard  = 0u;

	for (;;) {
		if ((*mini_reg_at(i2c, I2C_ISR) & mask) != 0u)
			return MINI_OK;
		if (++guard > budget)
			return MINI_ERR_TIMEOUT;
	}
}

static uint32_t i2c_timing(uint32_t speed_hz)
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
static mt_err_t i2c_finish(uintptr_t i2c, uint32_t timeout_ms)
{
	const uint32_t mask = ISR_STOPF | ISR_TC | ISR_NACKF | ISR_BERR | ISR_ARLO;

	if (i2c_wait_isr(i2c, mask, timeout_ms) != MINI_OK)
		return MINI_ERR_TIMEOUT;

	{
		const uint32_t isr = *mini_reg_at(i2c, I2C_ISR);

		*mini_reg_at(i2c, I2C_ICR) = ICR_NACKCF | ICR_STOPCF | ICR_BERRCF | ICR_ARLOCF;

		if ((isr & ISR_NACKF) != 0u)
			return MINI_ERR_IO; /* 从机没有应答 */
		if ((isr & (ISR_BERR | ISR_ARLO)) != 0u)
			return MINI_ERR_IO;
	}

	return MINI_OK;
}

/* 写事务：START -> 逐字节 TXIS/TXDR -> STOPF */
static mt_err_t i2c_write_raw(struct hal_i2c_bus_host *host, uint32_t address, const uint8_t *tx,
			      size_t len, uint32_t timeout_ms)
{
	const uintptr_t i2c = host->i2c;

	*mini_reg_at(i2c, I2C_CR2) =
		((address & 0x7Fu) << 1) | ((uint32_t)len << 16) | CR2_START | CR2_AUTOEND;

	for (size_t i = 0; i < len; i++) {
		if (i2c_wait_isr(i2c, ISR_TXIS | ISR_NACKF, timeout_ms) != MINI_OK)
			return MINI_ERR_TIMEOUT;

		/* 从机没应答就立刻收手：继续往 TXDR 写只会被硬件丢弃 */
		if ((*mini_reg_at(i2c, I2C_ISR) & ISR_NACKF) != 0u) {
			*mini_reg_at(i2c, I2C_ICR) = ICR_NACKCF | ICR_STOPCF;
			return MINI_ERR_IO;
		}

		*mini_reg_at(i2c, I2C_TXDR) = tx[i];
	}

	return i2c_finish(i2c, timeout_ms);
}

/* 读事务：START(RD_WRN) -> 逐字节 RXNE/RXDR -> STOPF */
static mt_err_t i2c_read_raw(struct hal_i2c_bus_host *host, uint32_t address, uint8_t *rx,
			     size_t len, uint32_t timeout_ms)
{
	const uintptr_t i2c = host->i2c;

	*mini_reg_at(i2c, I2C_CR2) = ((address & 0x7Fu) << 1) | ((uint32_t)len << 16) | CR2_RD_WRN |
				 CR2_START | CR2_AUTOEND;

	for (size_t i = 0; i < len; i++) {
		if (i2c_wait_isr(i2c, ISR_RXNE | ISR_NACKF, timeout_ms) != MINI_OK)
			return MINI_ERR_TIMEOUT;

		if ((*mini_reg_at(i2c, I2C_ISR) & ISR_NACKF) != 0u) {
			*mini_reg_at(i2c, I2C_ICR) = ICR_NACKCF | ICR_STOPCF;
			return MINI_ERR_IO;
		}

		rx[i] = (uint8_t)(*mini_reg_at(i2c, I2C_RXDR) & 0xFFu);
	}

	return i2c_finish(i2c, timeout_ms);
}

/*============================================================================*/
/* 总线                                                                       */
/*============================================================================*/

mt_err_t hal_i2c_bus_host_init(struct hal_i2c_bus_host *host, int hw_idx,
			       const struct hal_i2c_bus_config *cfg)
{
	if (!host || !cfg || !cfg->i2c)
		return MINI_ERR_INVAL;

	host->cfg	= *cfg;
	host->i2c	= cfg->i2c;
	host->hw_idx	= hw_idx;
	host->ref_count = 0;
	host->bus_ready = false;
	host->hw_inited = false;

	return MINI_OK;
}

mt_err_t hal_i2c_bus_host_deinit(struct hal_i2c_bus_host *host)
{
	if (!host || !host->i2c)
		return MINI_ERR_INVAL;

	*mini_reg_at(host->i2c, I2C_CR1) = 0u;

	host->bus_ready = false;
	host->hw_inited = false;
	host->ref_count = 0;

	return MINI_OK;
}

mt_err_t hal_i2c_dev_init(struct hal_i2c_dev *pdev, struct hal_i2c_bus_host *host,
			  const struct hal_i2c_device_config *dev_cfg)
{
	if (!pdev || !host || !dev_cfg)
		return MINI_ERR_INVAL;

	pdev->ctlr    = host;
	pdev->cfg     = *dev_cfg;
	pdev->hw_open = 0;

	return MINI_OK;
}

mt_err_t hal_i2c_dev_deinit(struct hal_i2c_dev *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;

	pdev->ctlr    = NULL;
	pdev->hw_open = 0;

	return MINI_OK;
}

mt_err_t hal_i2c_dev_hw_open(struct hal_i2c_dev *pdev)
{
	struct hal_i2c_bus_host *host;

	if (!pdev || !pdev->ctlr)
		return MINI_ERR_INVAL;

	host = pdev->ctlr;

	if (!host->hw_inited) {
		/* 先关再配：PE=0 时才能写 TIMINGR */
		*mini_reg_at(host->i2c, I2C_CR1)	 = 0u;
		*mini_reg_at(host->i2c, I2C_TIMINGR) = i2c_timing(pdev->cfg.clock_speed_hz);
		*mini_reg_at(host->i2c, I2C_ICR)	 = 0x3F38u; /* 清掉全部挂起标志 */
		*mini_reg_at(host->i2c, I2C_CR1)	 = CR1_PE;

		host->active_cfg = pdev->cfg;
		host->hw_inited	 = true;
		host->bus_ready	 = true;
	}

	pdev->hw_open = 1;
	host->ref_count++;

	return MINI_OK;
}

mt_err_t hal_i2c_dev_hw_close(struct hal_i2c_dev *pdev)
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

mt_err_t hal_i2c_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
		      uint32_t timeout_ms)
{
	struct hal_i2c_bus_host *host;
	uint32_t		 address;
	mt_err_t		 err;

	if (!pdev || !pdev->ctlr || !len || (!tx && !rx))
		return MINI_ERR_INVAL;

	host	= pdev->ctlr;
	address = pdev->cfg.address;

	/* 先写后读：写的是寄存器地址/命令，读的是从机返回的数据 */
	if (tx) {
		err = i2c_write_raw(host, address, tx, len, timeout_ms);
		if (err != MINI_OK)
			return err;
	}

	if (rx)
		return i2c_read_raw(host, address, rx, len, timeout_ms);

	return MINI_OK;
}

mt_err_t hal_i2c_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len, uint32_t timeout_ms)
{
	if (!pdev || !pdev->ctlr || !tx || !len)
		return MINI_ERR_INVAL;

	return i2c_write_raw(pdev->ctlr, pdev->cfg.address, tx, len, timeout_ms);
}

mt_err_t hal_i2c_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	if (!pdev || !pdev->ctlr || !rx || !len)
		return MINI_ERR_INVAL;

	return i2c_read_raw(pdev->ctlr, pdev->cfg.address, rx, len, timeout_ms);
}

/* 本平台没接 DMA：按约定返回 NOTSUPP */
mt_err_t hal_i2c_dma_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len,
			   uint32_t timeout_ms)
{
	MINI_IGNORE_RESULT(pdev);
	MINI_IGNORE_RESULT(tx);
	MINI_IGNORE_RESULT(len);
	MINI_IGNORE_RESULT(timeout_ms);

	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_i2c_dma_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	MINI_IGNORE_RESULT(pdev);
	MINI_IGNORE_RESULT(rx);
	MINI_IGNORE_RESULT(len);
	MINI_IGNORE_RESULT(timeout_ms);

	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_i2c_dma_write_then_read(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx,
				     size_t len, uint32_t timeout_ms)
{
	MINI_IGNORE_RESULT(pdev);
	MINI_IGNORE_RESULT(tx);
	MINI_IGNORE_RESULT(rx);
	MINI_IGNORE_RESULT(len);
	MINI_IGNORE_RESULT(timeout_ms);

	return MINI_ERR_NOTSUPP;
}

/*============================================================================*/
/* 从机模式 (轮询状态机: OAR1 地址匹配 → ISR.DIR 判方向 → RXDR/TXDR 搬运)      */
/*============================================================================*/

static uint32_t i2c_slave_own_addr(const struct hal_i2c_dev *pdev)
{
	/* own_address 优先; 都按 7-bit 右对齐传入, 写 OAR1 时左移 1 位 */
	uint32_t addr = (pdev->cfg.own_address != 0u) ? pdev->cfg.own_address : pdev->cfg.address;

	return (addr & 0x7Fu) << 1;
}

/* 配置自身地址并使能外设; 从机常驻, 每次调用只刷新 OAR1 */
static mt_err_t i2c_slave_arm(struct hal_i2c_dev *pdev)
{
	struct hal_i2c_bus_host *host = pdev->ctlr;
	const uintptr_t		 i2c  = host->i2c;

	if (!host->hw_inited) {
		*mini_reg_at(i2c, I2C_CR1)	  = 0u;
		*mini_reg_at(i2c, I2C_TIMINGR) = i2c_timing(pdev->cfg.clock_speed_hz);
		*mini_reg_at(i2c, I2C_ICR)	  = 0x3F38u;
	}

	*mini_reg_at(i2c, I2C_OAR1) = i2c_slave_own_addr(pdev) | OAR1_OA1EN;

	if (!host->hw_inited) {
		*mini_reg_at(i2c, I2C_CR1) = CR1_PE;
		host->active_cfg       = pdev->cfg;
		host->hw_inited	       = true;
		host->bus_ready	       = true;
	}

	return MINI_OK;
}

/* 等一次地址匹配; master_read=1 表示主机要读(我们从机发) */
static mt_err_t i2c_slave_wait_addr(uintptr_t i2c, uint32_t timeout_ms, int *master_read)
{
	uint32_t isr;

	if (i2c_wait_isr(i2c, ISR_ADDR | ISR_NACKF, timeout_ms) != MINI_OK)
		return MINI_ERR_TIMEOUT;

	isr = *mini_reg_at(i2c, I2C_ISR);
	if ((isr & ISR_NACKF) != 0u) {
		*mini_reg_at(i2c, I2C_ICR) = ICR_NACKCF | ICR_STOPCF;
		return MINI_ERR_IO;
	}

	*mini_reg_at(i2c, I2C_ICR) = ICR_ADDRCF;
	*master_read	       = ((isr & ISR_DIR) != 0u) ? 1 : 0;
	return MINI_OK;
}

/* 主机写我们: 逐字节 RXNE → RXDR, 直到 STOP/NACK */
static mt_err_t i2c_slave_rx(uintptr_t i2c, uint8_t *rx, size_t cap, size_t *got,
			     uint32_t timeout_ms)
{
	const uint32_t budget = i2c_spin_budget(timeout_ms);
	uint32_t       guard  = 0u;
	size_t	       n      = 0u;

	for (;;) {
		const uint32_t isr = *mini_reg_at(i2c, I2C_ISR);

		if ((isr & ISR_RXNE) != 0u) {
			const uint8_t byte = (uint8_t)(*mini_reg_at(i2c, I2C_RXDR) & 0xFFu);

			if (rx != NULL && n < cap)
				rx[n] = byte;
			if (n < cap)
				n++;
			guard = 0u;
			continue;
		}
		if ((isr & (ISR_STOPF | ISR_NACKF)) != 0u)
			break;
		if (++guard > budget)
			return MINI_ERR_TIMEOUT;
	}

	*mini_reg_at(i2c, I2C_ICR) = ICR_ADDRCF | ICR_NACKCF | ICR_STOPCF;
	if (got != NULL)
		*got = n;
	return MINI_OK;
}

/* 主机读我们: 逐字节 TXIS → TXDR, 主机 NACK/STOP 视为正常结束 */
static mt_err_t i2c_slave_tx(uintptr_t i2c, const uint8_t *tx, size_t len, uint32_t timeout_ms)
{
	const uint32_t budget = i2c_spin_budget(timeout_ms);
	uint32_t       guard  = 0u;
	size_t	       sent   = 0u;

	while (sent < len) {
		const uint32_t isr = *mini_reg_at(i2c, I2C_ISR);

		if ((isr & (ISR_NACKF | ISR_STOPF)) != 0u) {
			*mini_reg_at(i2c, I2C_ICR) = ICR_STOPCF | ICR_NACKCF;
			return MINI_OK;
		}
		if ((isr & ISR_TXIS) != 0u) {
			*mini_reg_at(i2c, I2C_TXDR) = tx[sent++];
			guard			= 0u;
			continue;
		}
		if (++guard > budget)
			return MINI_ERR_TIMEOUT;
	}

	/* 等主机收尾 (STOP 或最后一个字节的 NACK) */
	guard = 0u;
	for (;;) {
		const uint32_t isr = *mini_reg_at(i2c, I2C_ISR);

		if ((isr & (ISR_STOPF | ISR_NACKF | ISR_TC)) != 0u) {
			*mini_reg_at(i2c, I2C_ICR) = ICR_STOPCF | ICR_NACKCF;
			return MINI_OK;
		}
		if (++guard > budget)
			return MINI_ERR_TIMEOUT;
	}
}

static mt_err_t i2c_slave_check(const struct hal_i2c_dev *pdev, size_t len)
{
	if (!pdev || !pdev->ctlr || len == 0u || len > HAL_I2C_MAX_XFER)
		return MINI_ERR_INVAL;
	if (pdev->cfg.own_address == 0u && pdev->cfg.address == 0u)
		return MINI_ERR_INVAL;
	return MINI_OK;
}

mt_err_t hal_i2c_slave_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx, size_t len,
			    uint32_t timeout_ms)
{
	struct hal_i2c_bus_host *host;
	int			 master_read = 0;
	mt_err_t		 err;

	err = i2c_slave_check(pdev, len);
	if (err != MINI_OK)
		return err;
	if (!tx && !rx)
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	err  = i2c_slave_arm(pdev);
	if (err != MINI_OK)
		return err;

	err = i2c_slave_wait_addr(host->i2c, timeout_ms, &master_read);
	if (err != MINI_OK)
		return err;

	if (master_read) {
		if (!tx)
			return MINI_ERR_INVAL;
		return i2c_slave_tx(host->i2c, tx, len, timeout_ms);
	}

	if (!rx)
		return MINI_ERR_INVAL;
	return i2c_slave_rx(host->i2c, rx, len, NULL, timeout_ms);
}

mt_err_t hal_i2c_slave_queue_tx(struct hal_i2c_dev *pdev, const uint8_t *data, size_t len,
				uint32_t timeout_ms)
{
	struct hal_i2c_bus_host *host;
	int			 master_read = 0;
	mt_err_t		 err;

	err = i2c_slave_check(pdev, len);
	if (err != MINI_OK)
		return err;
	if (!data)
		return MINI_ERR_INVAL;

	host = pdev->ctlr;
	err  = i2c_slave_arm(pdev);
	if (err != MINI_OK)
		return err;

	err = i2c_slave_wait_addr(host->i2c, timeout_ms, &master_read);
	if (err != MINI_OK)
		return err;

	if (!master_read) {
		/* 本次是主机写事务, 与 queue_tx 期望方向不符 */
		*mini_reg_at(host->i2c, I2C_ICR) = ICR_STOPCF | ICR_NACKCF;
		return MINI_ERR_IO;
	}

	return i2c_slave_tx(host->i2c, data, len, timeout_ms);
}

mt_err_t hal_i2c_slave_get_trans_result(struct hal_i2c_dev *pdev, uint8_t *rx_data, size_t rx_cap,
					size_t *trans_len, uint32_t timeout_ms)
{
	struct hal_i2c_bus_host *host;
	int			 master_read = 0;
	mt_err_t		 err;

	if (!rx_data || rx_cap == 0u || !trans_len)
		return MINI_ERR_INVAL;

	err = i2c_slave_check(pdev, rx_cap);
	if (err != MINI_OK)
		return err;

	host = pdev->ctlr;
	err  = i2c_slave_arm(pdev);
	if (err != MINI_OK)
		return err;

	err = i2c_slave_wait_addr(host->i2c, timeout_ms, &master_read);
	if (err != MINI_OK)
		return err;

	if (master_read) {
		*mini_reg_at(host->i2c, I2C_ICR) = ICR_STOPCF | ICR_NACKCF;
		return MINI_ERR_IO;
	}

	return i2c_slave_rx(host->i2c, rx_data, rx_cap, trans_len, timeout_ms);
}
