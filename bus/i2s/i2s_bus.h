/**
 * @file i2s_bus.h
 * @author H-000-H
 * @brief I2S 总线 bus 层: DTS 精确池 + O(1) 句柄快路径 + sync/DMA/circular/async
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef I2S_BUS_H
#define I2S_BUS_H

#include "compiler_compat.h"
#include "hal_i2s.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;
struct i2s_bus_client;

#define I2S_BUS_ROLE_MASTER HAL_I2S_BUS_ROLE_MASTER
#define I2S_BUS_ROLE_SLAVE HAL_I2S_BUS_ROLE_SLAVE

/* -------------------------------------------------------------------------- */
/* Host API (VFS host 驱动调用) */
/* -------------------------------------------------------------------------- */
mt_err_t i2s_bus_host_init(struct device		   *pdev,
			   const struct hal_i2s_bus_config *cfg) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_host_deinit(struct device *pdev) MINI_WARN_UNUSED_RESULT;
int	 i2s_bus_host_role(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* Client API (VFS/驱动持 i2s_bus_client* 句柄, O(1) 免查表) */
/* -------------------------------------------------------------------------- */
mt_err_t i2s_bus_client_register(struct device *pdev, const struct hal_i2s_device_config *cfg,
				 struct i2s_bus_client **out) MINI_WARN_UNUSED_RESULT;
void	 i2s_bus_client_unregister(struct i2s_bus_client *client);

mt_err_t i2s_bus_open(struct i2s_bus_client *client) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_close(struct i2s_bus_client *client) MINI_WARN_UNUSED_RESULT;

mt_err_t i2s_bus_transfer(struct i2s_bus_client *client, const uint16_t *tx, uint16_t *rx,
			  size_t samples, uint32_t timeout_ms,
			  uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_transfer_async(struct i2s_bus_client *client, const uint16_t *tx, uint16_t *rx,
				size_t samples, void (*cb)(struct device *, const void *, void *),
				void  *userdata) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_transfer_poll(struct i2s_bus_client *client,
			       uint32_t		      timeout_ms) MINI_WARN_UNUSED_RESULT;

mt_err_t i2s_bus_set_dma_irq_mode(struct i2s_bus_client *client,
				  uint32_t		 irq_mode) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_get_dma_irq_mode(struct i2s_bus_client *client,
				  uint32_t		*irq_mode) MINI_WARN_UNUSED_RESULT;

mt_err_t i2s_bus_dma_circ_start(struct i2s_bus_client *client, int tx_enable,
				int rx_enable) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_dma_circ_stop(struct i2s_bus_client *client) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_dma_circ_write(struct i2s_bus_client *client, const uint16_t *data,
				uint32_t samples) MINI_WARN_UNUSED_RESULT;
mt_err_t i2s_bus_dma_circ_read(struct i2s_bus_client *client, uint16_t *data,
			       uint32_t samples) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* I2S_BUS_H */