/**
 * @file spi_bus.h
 * @author H-000-H
 * @brief SPI 总线 bus 层: DTS 精确池 + O(1) 句柄快路径 + 同步/异步传输
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPI_BUS_H
#define SPI_BUS_H

#include "compiler_compat.h"
#include "hal_spi.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;
struct spi_bus_client;

#define SPI_BUS_ROLE_MASTER HAL_SPI_BUS_ROLE_MASTER
#define SPI_BUS_ROLE_SLAVE HAL_SPI_BUS_ROLE_SLAVE

/* -------------------------------------------------------------------------- */
/* Host API (VFS host 驱动调用) */
/* -------------------------------------------------------------------------- */
mt_err_t spi_bus_host_init(struct device		   *pdev,
			   const struct hal_spi_bus_config *cfg) MINI_WARN_UNUSED_RESULT;
mt_err_t spi_bus_host_deinit(struct device *pdev) MINI_WARN_UNUSED_RESULT;
int	 spi_bus_host_role(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* Client API (VFS/驱动持 spi_bus_client* 句柄, O(1) 免查表) */
/* -------------------------------------------------------------------------- */
mt_err_t spi_bus_client_register(struct device *pdev, const struct hal_spi_device_config *cfg,
				 struct spi_bus_client **out) MINI_WARN_UNUSED_RESULT;
void	 spi_bus_client_unregister(struct spi_bus_client *client);

mt_err_t spi_bus_open(struct spi_bus_client *client) MINI_WARN_UNUSED_RESULT;
mt_err_t spi_bus_close(struct spi_bus_client *client) MINI_WARN_UNUSED_RESULT;

mt_err_t spi_bus_transfer(struct spi_bus_client *client, const uint8_t *tx, uint8_t *rx,
			  size_t len, uint32_t timeout_ms,
			  uint32_t xfer_mode) MINI_WARN_UNUSED_RESULT;

mt_err_t spi_bus_slave_sync(struct spi_bus_client *client, const uint8_t *tx, uint8_t *rx,
			    size_t len, uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t spi_bus_slave_queue_tx(struct spi_bus_client *client, const uint8_t *data, size_t len,
				uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t spi_bus_slave_get_trans_result(struct spi_bus_client *client, uint8_t *rx_data,
					size_t rx_cap, size_t *trans_len,
					uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;

mt_err_t spi_bus_transfer_async(struct spi_bus_client *client, const uint8_t *tx, uint8_t *rx,
				size_t len,
				void (*cb)(struct device *pdev, const void *trans, void *userdata),
				void *userdata) MINI_WARN_UNUSED_RESULT;
mt_err_t spi_bus_transfer_poll(struct spi_bus_client *client,
			       uint32_t		      timeout_ms) MINI_WARN_UNUSED_RESULT;
struct hal_spi_bus_host *spi_bus_get_hal_host(struct spi_bus_client *client);

#ifdef __cplusplus
}
#endif

#endif /* SPI_BUS_H */