/**
 * @file spi_bus.c
 * @author H-000-H
 * @brief SPI 总线 bus 层实现 (委托 bus.c 统一生命周期 + DTS 精确池 + O(1) 句柄快路径)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "spi_bus.h"

#include "board_define_spi.h"
#include "bus.h"
#include "compiler_compat.h"
#include "device.h"
#include "hal_spi.h"
#include "status.h"
#include "system_log.h"

#define SPI_BUS_HOST_MAX ((SPI_VFS_PRIV_COUNT) > 0 ? (SPI_VFS_PRIV_COUNT) : 1)
#define SPI_BUS_CLIENT_MAX ((SPI_VFS_CLIENT_COUNT) > 0 ? (SPI_VFS_CLIENT_COUNT) : 1)

/** @brief SPI host 运行时描述符 (首成员嵌入 bus_host_desc) */
struct spi_bus_host {
	struct bus_host_desc	base;	  /**< 公共生命周期基类 */
	struct hal_spi_bus_host hal_host; /**< 嵌入 HAL host */
};

/** @brief SPI client 运行时描述符 (首成员嵌入 bus_client_desc) */
struct spi_bus_client {
	struct bus_client_desc	     base;    /**< 公共 client 基类 */
	struct hal_spi_device_config cfg;     /**< 设备配置 (DTSI 直投) */
	struct hal_spi_dev	     hal_dev; /**< HAL 设备对象 */
};

static struct spi_bus_host   spi_hosts[SPI_BUS_HOST_MAX];
static uint8_t		     spi_host_used[SPI_BUS_HOST_MAX];
static struct bus_pool	     spi_host_pool;

static struct spi_bus_client spi_clients[SPI_BUS_CLIENT_MAX];
static uint8_t		     spi_client_used[SPI_BUS_CLIENT_MAX];
static struct bus_pool	     spi_client_pool;

static struct bus_async_bridge spi_bridge_pool[SPI_BUS_CLIENT_MAX][HAL_SPI_MAX_ASYNC];
static const char *const       tag = "spi_bus";

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void spi_bus_pool_init(void)
{
	bus_pool_init(&spi_host_pool, spi_hosts, spi_host_used, sizeof(spi_hosts[0]),
		      SPI_BUS_HOST_MAX);
	bus_pool_init(&spi_client_pool, spi_clients, spi_client_used, sizeof(spi_clients[0]),
		      SPI_BUS_CLIENT_MAX);
}

MINI_STATIC_INLINE struct spi_bus_host *spi_client_host(const struct spi_bus_client *client)
{
	return (client && client->base.host) ? (struct spi_bus_host *)client->base.host : NULL;
}

static mt_err_t spi_hal_init_cb(void *host_obj, int hw_idx, const void *cfg)
{
	struct spi_bus_host *host = (struct spi_bus_host *)host_obj;
	return hal_spi_bus_host_init(&host->hal_host, hw_idx,
				     (const struct hal_spi_bus_config *)cfg);
}

static mt_err_t spi_hal_deinit_cb(void *host_obj)
{
	struct spi_bus_host *host = (struct spi_bus_host *)host_obj;
	return hal_spi_bus_host_deinit(&host->hal_host);
}

static mt_err_t spi_open_hw_cb(void *client_obj)
{
	struct spi_bus_client *client = (struct spi_bus_client *)client_obj;
	struct spi_bus_host   *host   = spi_client_host(client);
	mt_err_t	       ret;

	if (!host)
		return MINI_ERR_NODEV;

	ret = hal_spi_dev_init(&client->hal_dev, &host->hal_host, &client->cfg);
	if (ret != MINI_OK)
		return ret;
	return hal_spi_dev_hw_open(&client->hal_dev);
}

static mt_err_t spi_close_hw_cb(void *client_obj)
{
	struct spi_bus_client *client = (struct spi_bus_client *)client_obj;
	return hal_spi_dev_hw_close(&client->hal_dev);
}

mt_err_t spi_bus_host_init(struct device *pdev, const struct hal_spi_bus_config *cfg)
{
	mt_err_t ret =
		bus_host_register(&spi_host_pool, pdev, BUS_TYPE_SPI, spi_hal_init_cb, cfg, NULL);
	if (ret == MINI_OK && pdev && cfg) {
		MT_LOG_INFO(tag, "host init OK: %s role=%s spi=0x%lx", device_get_name(pdev),
			    cfg->bus_role == HAL_SPI_BUS_ROLE_SLAVE ? "slave" : "master",
			    (unsigned long)cfg->spi);
	}
	return ret;
}

mt_err_t spi_bus_host_deinit(struct device *pdev)
{
	return bus_host_unregister(&spi_host_pool, pdev, BUS_TYPE_SPI, spi_hal_deinit_cb);
}

int spi_bus_host_role(struct device *pdev)
{
	struct bus_host_desc *desc;
	struct spi_bus_host  *host;

	if (!pdev)
		return -1;

	desc = bus_host_from_dev(pdev, BUS_TYPE_SPI);
	if (!desc)
		desc = bus_host_of_child(pdev, BUS_TYPE_SPI);
	if (!desc)
		return -1;

	host = (struct spi_bus_host *)desc;
	return host->hal_host.cfg.bus_role == HAL_SPI_BUS_ROLE_MASTER ? SPI_BUS_ROLE_MASTER
								      : SPI_BUS_ROLE_SLAVE;
}

mt_err_t spi_bus_client_register(struct device *pdev, const struct hal_spi_device_config *cfg,
				 struct spi_bus_client **out)
{
	struct spi_bus_client *client = NULL;
	mt_err_t	       ret;

	if (!pdev || !cfg || !out)
		return MINI_ERR_INVAL;

	ret = bus_client_register(&spi_client_pool, pdev, BUS_TYPE_SPI,
				  (struct bus_client_desc **)&client);
	if (ret != MINI_OK)
		return ret;

	client->cfg = *cfg;
	*out	    = client;
	return MINI_OK;
}

void spi_bus_client_unregister(struct spi_bus_client *client)
{
	bus_client_unregister(&spi_client_pool, client ? &client->base : NULL, spi_close_hw_cb);
}

mt_err_t spi_bus_open(struct spi_bus_client *client)
{
	return bus_client_open_hw(client ? &client->base : NULL, spi_open_hw_cb);
}

mt_err_t spi_bus_close(struct spi_bus_client *client)
{
	return bus_client_close_hw(client ? &client->base : NULL, spi_close_hw_cb);
}

mt_err_t spi_bus_transfer(struct spi_bus_client *client, const uint8_t *tx, uint8_t *rx,
			  size_t len, uint32_t timeout_ms, uint32_t xfer_mode)
{
	struct spi_bus_host *host = spi_client_host(client);

	if (len == 0U)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;

	if (host->hal_host.cfg.bus_role == HAL_SPI_BUS_ROLE_SLAVE)
		return hal_spi_slave_sync(&client->hal_dev, tx, rx, len, timeout_ms);
	return hal_spi_sync(&client->hal_dev, tx, rx, len, timeout_ms, xfer_mode);
}

static void spi_async_hal_cb(struct hal_spi_dev *hal_dev, const void *trans, void *userdata)
{
	MINI_IGNORE_RESULT(hal_dev);
	bus_async_bridge_complete(userdata, trans);
}

mt_err_t spi_bus_transfer_async(struct spi_bus_client *client, const uint8_t *tx, uint8_t *rx,
				size_t len,
				void (*cb)(struct device *pdev, const void *trans, void *userdata),
				void *userdata)
{
	struct spi_bus_host	*host = spi_client_host(client);
	struct bus_async_bridge *bridge;
	mt_err_t		 ret;

	if (len == 0U)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER)
		return MINI_ERR_INVAL;

	if (!cb)
		return hal_spi_transfer_async(&client->hal_dev, tx, rx, len, NULL, NULL);

	bridge = bus_async_bridge_claim(spi_bridge_pool[client->base.slot_idx], HAL_SPI_MAX_ASYNC);
	if (!bridge)
		return MINI_ERR_BUSY;

	bus_async_bridge_bind(bridge, client->base.pdev, cb, userdata);

	ret = hal_spi_transfer_async(&client->hal_dev, tx, rx, len, spi_async_hal_cb, bridge);
	if (ret != MINI_OK)
		bus_async_bridge_release(bridge);
	return ret;
}

mt_err_t spi_bus_transfer_poll(struct spi_bus_client *client, uint32_t timeout_ms)
{
	struct spi_bus_host *host = spi_client_host(client);

	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_SPI_BUS_ROLE_MASTER)
		return MINI_ERR_INVAL;

	return hal_spi_transfer_poll(&client->hal_dev, timeout_ms);
}

mt_err_t spi_bus_slave_sync(struct spi_bus_client *client, const uint8_t *tx, uint8_t *rx,
			    size_t len, uint32_t timeout_ms)
{
	struct spi_bus_host *host = spi_client_host(client);

	if (len == 0U || (!tx && !rx))
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
		return MINI_ERR_INVAL;

	return hal_spi_slave_sync(&client->hal_dev, tx, rx, len, timeout_ms);
}

mt_err_t spi_bus_slave_queue_tx(struct spi_bus_client *client, const uint8_t *data, size_t len,
				uint32_t timeout_ms)
{
	struct spi_bus_host *host = spi_client_host(client);

	if (!data || len == 0U)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
		return MINI_ERR_INVAL;

	return hal_spi_slave_queue_tx(&client->hal_dev, data, len, timeout_ms);
}

mt_err_t spi_bus_slave_get_trans_result(struct spi_bus_client *client, uint8_t *rx_data,
					size_t rx_cap, size_t *trans_len, uint32_t timeout_ms)
{
	struct spi_bus_host *host = spi_client_host(client);

	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_SPI_BUS_ROLE_SLAVE)
		return MINI_ERR_INVAL;

	return hal_spi_get_trans_result(&client->hal_dev, rx_data, rx_cap, trans_len, timeout_ms);
}

struct hal_spi_bus_host *spi_bus_get_hal_host(struct spi_bus_client *client)
{
	struct spi_bus_host *host = spi_client_host(client);
	return host ? &host->hal_host : NULL;
}