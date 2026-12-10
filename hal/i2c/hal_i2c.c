/**
 * @file hal_i2c.c
 * @author H-000-H
 * @brief hal i2c 实现
 * @note Weak empty HAL stub — board overrides.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_i2c.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
MINI_WEAK mt_err_t hal_i2c_bus_host_init(struct hal_i2c_bus_host *host, int hw_idx,
					 const struct hal_i2c_bus_config *cfg)
{
	(void)host;
	(void)hw_idx;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_bus_host_deinit(struct hal_i2c_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_dev_hw_open(struct hal_i2c_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_dev_hw_close(struct hal_i2c_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_dev_init(struct hal_i2c_dev *pdev, struct hal_i2c_bus_host *host,
				    const struct hal_i2c_device_config *dev_cfg)
{
	(void)pdev;
	(void)host;
	(void)dev_cfg;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_dev_deinit(struct hal_i2c_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx,
				size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len,
				 uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len,
				uint32_t timeout_ms)
{
	(void)pdev;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_dma_write(struct hal_i2c_dev *pdev, const uint8_t *tx, size_t len,
				     uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_dma_read(struct hal_i2c_dev *pdev, uint8_t *rx, size_t len,
				    uint32_t timeout_ms)
{
	(void)pdev;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_dma_write_then_read(struct hal_i2c_dev *pdev, const uint8_t *tx,
					       uint8_t *rx, size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_slave_sync(struct hal_i2c_dev *pdev, const uint8_t *tx, uint8_t *rx,
				      size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)tx;
	(void)rx;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_slave_queue_tx(struct hal_i2c_dev *pdev, const uint8_t *data,
					  size_t len, uint32_t timeout_ms)
{
	(void)pdev;
	(void)data;
	(void)len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_i2c_slave_get_trans_result(struct hal_i2c_dev *pdev, uint8_t *rx_data,
						  size_t rx_cap, size_t *trans_len,
						  uint32_t timeout_ms)
{
	(void)pdev;
	(void)rx_data;
	(void)rx_cap;
	(void)trans_len;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
