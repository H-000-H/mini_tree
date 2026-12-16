/**
 * @file i2c_bus.h
 * @author H-000-H
 * @brief I2C 总线 bus 层: DTS 精确池 + O(1) 句柄快路径 + 同步/DMA 传输
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef I2C_BUS_H
#define I2C_BUS_H

#include "compiler_compat.h"
#include "hal_i2c.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;
struct i2c_bus_client;

#define I2C_BUS_ROLE_MASTER HAL_I2C_BUS_ROLE_MASTER
#define I2C_BUS_ROLE_SLAVE HAL_I2C_BUS_ROLE_SLAVE

/* -------------------------------------------------------------------------- */
/* Host API (VFS host 驱动调用) */
/* -------------------------------------------------------------------------- */
mt_err_t i2c_bus_host_init(struct device		   *pdev,
			   const struct hal_i2c_bus_config *cfg) MINI_WARN_UNUSED_RESULT;
mt_err_t i2c_bus_host_deinit(struct device *pdev) MINI_WARN_UNUSED_RESULT;
int	 i2c_bus_host_role(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* Client API (VFS/驱动持 i2c_bus_client* 句柄, O(1) 免查表) */
/* -------------------------------------------------------------------------- */
mt_err_t i2c_bus_client_register(struct device *pdev, const struct hal_i2c_device_config *cfg,
				 struct i2c_bus_client **out) MINI_WARN_UNUSED_RESULT;
void	 i2c_bus_client_unregister(struct i2c_bus_client *client);

mt_err_t i2c_bus_open(struct i2c_bus_client *client) MINI_WARN_UNUSED_RESULT;
mt_err_t i2c_bus_close(struct i2c_bus_client *client) MINI_WARN_UNUSED_RESULT;

mt_err_t i2c_bus_transfer(struct i2c_bus_client *client, const uint8_t *tx, uint8_t *rx,
			  size_t len, uint32_t timeout_ms,
			  uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
mt_err_t i2c_bus_read(struct i2c_bus_client *client, uint8_t *rx, size_t len, uint32_t timeout_ms,
		      uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
mt_err_t i2c_bus_write(struct i2c_bus_client *client, const uint8_t *tx, size_t len,
		       uint32_t timeout_ms, uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;

mt_err_t i2c_bus_slave_sync(struct i2c_bus_client *client, const uint8_t *tx, uint8_t *rx,
			    size_t len, uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t i2c_bus_slave_queue_tx(struct i2c_bus_client *client, const uint8_t *data, size_t len,
				uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t i2c_bus_slave_get_trans_result(struct i2c_bus_client *client, uint8_t *rx_data,
					size_t rx_cap, size_t *trans_len,
					uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
struct hal_i2c_bus_host *i2c_bus_get_hal_host(struct i2c_bus_client *client);

#ifdef __cplusplus
}
#endif

#endif /* I2C_BUS_H */