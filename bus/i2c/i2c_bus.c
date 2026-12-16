/**
 * @file i2c_bus.c
 * @author H-000-H
 * @brief I2C 总线 bus 层实现 (委托 bus.c 统一生命周期 + DTS 精确池 + O(1) 句柄快路径)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "i2c_bus.h"

#include "board_define_i2c.h"
#include "bus.h"
#include "compiler_compat.h"
#include "device.h"
#include "hal_i2c.h"
#include "status.h"

#define I2C_BUS_HOST_MAX ((I2C_VFS_PRIV_COUNT) > 0 ? (I2C_VFS_PRIV_COUNT) : 1)
#define I2C_BUS_CLIENT_MAX ((I2C_VFS_CLIENT_COUNT) > 0 ? (I2C_VFS_CLIENT_COUNT) : 1)

/** @brief I2C host 运行时描述符 (首成员嵌入 bus_host_desc) */
struct i2c_bus_host {
	struct bus_host_desc	base;	  /**< 公共生命周期基类 */
	struct hal_i2c_bus_host hal_host; /**< 嵌入 HAL host */
};

/** @brief I2C client 运行时描述符 (首成员嵌入 bus_client_desc) */
struct i2c_bus_client {
	struct bus_client_desc	     base;    /**< 公共 client 基类 */
	struct hal_i2c_device_config cfg;     /**< 设备配置 (DTSI 直投) */
	struct hal_i2c_dev	     hal_dev; /**< HAL 设备对象 */
};

static struct i2c_bus_host   i2c_hosts[I2C_BUS_HOST_MAX];
static uint8_t		     i2c_host_used[I2C_BUS_HOST_MAX];
static struct bus_pool	     i2c_host_pool;

static struct i2c_bus_client i2c_clients[I2C_BUS_CLIENT_MAX];
static uint8_t		     i2c_client_used[I2C_BUS_CLIENT_MAX];
static struct bus_pool	     i2c_client_pool;

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void i2c_bus_pool_init(void)
{
	bus_pool_init(&i2c_host_pool, i2c_hosts, i2c_host_used, sizeof(i2c_hosts[0]),
		      I2C_BUS_HOST_MAX);
	bus_pool_init(&i2c_client_pool, i2c_clients, i2c_client_used, sizeof(i2c_clients[0]),
		      I2C_BUS_CLIENT_MAX);
}

MINI_STATIC_INLINE struct i2c_bus_host *i2c_client_host(const struct i2c_bus_client *client)
{
	return (client && client->base.host) ? (struct i2c_bus_host *)client->base.host : NULL;
}

static mt_err_t i2c_hal_init_cb(void *host_obj, int hw_idx, const void *cfg)
{
	struct i2c_bus_host *host = (struct i2c_bus_host *)host_obj;
	return hal_i2c_bus_host_init(&host->hal_host, hw_idx,
				     (const struct hal_i2c_bus_config *)cfg);
}

static mt_err_t i2c_hal_deinit_cb(void *host_obj)
{
	struct i2c_bus_host *host = (struct i2c_bus_host *)host_obj;
	return hal_i2c_bus_host_deinit(&host->hal_host);
}

static mt_err_t i2c_open_hw_cb(void *client_obj)
{
	struct i2c_bus_client *client = (struct i2c_bus_client *)client_obj;
	struct i2c_bus_host   *host   = i2c_client_host(client);
	mt_err_t	       ret;

	if (!host)
		return MINI_ERR_NODEV;

	ret = hal_i2c_dev_init(&client->hal_dev, &host->hal_host, &client->cfg);
	if (ret != MINI_OK)
		return ret;
	ret = hal_i2c_dev_hw_open(&client->hal_dev);
	if (ret != MINI_OK)
		MINI_IGNORE_RESULT(hal_i2c_dev_deinit(&client->hal_dev));
	return ret;
}

static mt_err_t i2c_close_hw_cb(void *client_obj)
{
	struct i2c_bus_client *client = (struct i2c_bus_client *)client_obj;
	MINI_IGNORE_RESULT(hal_i2c_dev_hw_close(&client->hal_dev));
	MINI_IGNORE_RESULT(hal_i2c_dev_deinit(&client->hal_dev));
	return MINI_OK;
}

mt_err_t i2c_bus_host_init(struct device *pdev, const struct hal_i2c_bus_config *cfg)
{
	return bus_host_register(&i2c_host_pool, pdev, BUS_TYPE_I2C, i2c_hal_init_cb, cfg, NULL);
}

mt_err_t i2c_bus_host_deinit(struct device *pdev)
{
	return bus_host_unregister(&i2c_host_pool, pdev, BUS_TYPE_I2C, i2c_hal_deinit_cb);
}

int i2c_bus_host_role(struct device *pdev)
{
	struct bus_host_desc *desc;
	struct i2c_bus_host  *host;

	if (!pdev)
		return -1;

	desc = bus_host_from_dev(pdev, BUS_TYPE_I2C);
	if (!desc)
		desc = bus_host_of_child(pdev, BUS_TYPE_I2C);
	if (!desc)
		return -1;

	host = (struct i2c_bus_host *)desc;
	return host->hal_host.cfg.bus_role == HAL_I2C_BUS_ROLE_MASTER ? I2C_BUS_ROLE_MASTER
								      : I2C_BUS_ROLE_SLAVE;
}

mt_err_t i2c_bus_client_register(struct device *pdev, const struct hal_i2c_device_config *cfg,
				 struct i2c_bus_client **out)
{
	struct i2c_bus_client *client = NULL;
	mt_err_t	       ret;

	if (!pdev || !cfg || !out)
		return MINI_ERR_INVAL;

	ret = bus_client_register(&i2c_client_pool, pdev, BUS_TYPE_I2C,
				  (struct bus_client_desc **)&client);
	if (ret != MINI_OK)
		return ret;

	client->cfg = *cfg;
	*out	    = client;
	return MINI_OK;
}

void i2c_bus_client_unregister(struct i2c_bus_client *client)
{
	bus_client_unregister(&i2c_client_pool, client ? &client->base : NULL, i2c_close_hw_cb);
}

mt_err_t i2c_bus_open(struct i2c_bus_client *client)
{
	return bus_client_open_hw(client ? &client->base : NULL, i2c_open_hw_cb);
}

mt_err_t i2c_bus_close(struct i2c_bus_client *client)
{
	return bus_client_close_hw(client ? &client->base : NULL, i2c_close_hw_cb);
}

static mt_err_t i2c_master_write_mode(struct i2c_bus_client *client, struct i2c_bus_host *host,
				      const uint8_t *tx, size_t len, uint32_t timeout_ms,
				      uint32_t xfer_mode)
{
	if (xfer_mode > HAL_I2C_XFER_DMA)
		return MINI_ERR_INVAL;
	if (xfer_mode == HAL_I2C_XFER_POLL)
		return hal_i2c_write(&client->hal_dev, tx, len, timeout_ms);
	if (xfer_mode == HAL_I2C_XFER_DMA)
		return hal_i2c_dma_write(&client->hal_dev, tx, len, timeout_ms);

	if (host->hal_host.cfg.dma_tx.dma_enable) {
		int ret = hal_i2c_dma_write(&client->hal_dev, tx, len, timeout_ms);
		if (ret != MINI_ERR_NOTSUPP)
			return ret;
	}
	return hal_i2c_write(&client->hal_dev, tx, len, timeout_ms);
}

static mt_err_t i2c_master_read_mode(struct i2c_bus_client *client, struct i2c_bus_host *host,
				     uint8_t *rx, size_t len, uint32_t timeout_ms,
				     uint32_t xfer_mode)
{
	if (xfer_mode > HAL_I2C_XFER_DMA)
		return MINI_ERR_INVAL;
	if (xfer_mode == HAL_I2C_XFER_POLL)
		return hal_i2c_read(&client->hal_dev, rx, len, timeout_ms);
	if (xfer_mode == HAL_I2C_XFER_DMA)
		return hal_i2c_dma_read(&client->hal_dev, rx, len, timeout_ms);

	if (host->hal_host.cfg.dma_rx.dma_enable) {
		int ret = hal_i2c_dma_read(&client->hal_dev, rx, len, timeout_ms);
		if (ret != MINI_ERR_NOTSUPP)
			return ret;
	}
	return hal_i2c_read(&client->hal_dev, rx, len, timeout_ms);
}

mt_err_t i2c_bus_transfer(struct i2c_bus_client *client, const uint8_t *tx, uint8_t *rx,
			  size_t len, uint32_t timeout_ms, uint32_t xfer_mode)
{
	struct i2c_bus_host *host = i2c_client_host(client);

	if (len == 0U || (!tx && !rx) || xfer_mode > HAL_I2C_XFER_DMA)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;

	if (host->hal_host.cfg.bus_role == HAL_I2C_BUS_ROLE_SLAVE)
		return hal_i2c_slave_sync(&client->hal_dev, tx, rx, len, timeout_ms);
	if (host->hal_host.cfg.bus_role != HAL_I2C_BUS_ROLE_MASTER)
		return MINI_ERR_NODEV;

	if (tx && rx) {
		if (xfer_mode == HAL_I2C_XFER_POLL)
			return hal_i2c_sync(&client->hal_dev, tx, rx, len, timeout_ms);
		if (xfer_mode == HAL_I2C_XFER_DMA)
			return hal_i2c_dma_write_then_read(&client->hal_dev, tx, rx, len,
							   timeout_ms);
		if (host->hal_host.cfg.dma_tx.dma_enable &&
		    (len == 1U || host->hal_host.cfg.dma_rx.dma_enable)) {
			int ret = hal_i2c_dma_write_then_read(&client->hal_dev, tx, rx, len,
							      timeout_ms);
			if (ret != MINI_ERR_NOTSUPP)
				return ret;
		}
		return hal_i2c_sync(&client->hal_dev, tx, rx, len, timeout_ms);
	}
	if (tx)
		return i2c_master_write_mode(client, host, tx, len, timeout_ms, xfer_mode);
	return i2c_master_read_mode(client, host, rx, len, timeout_ms, xfer_mode);
}

mt_err_t i2c_bus_write(struct i2c_bus_client *client, const uint8_t *tx, size_t len,
		       uint32_t timeout_ms, uint32_t xfer_mode)
{
	struct i2c_bus_host *host = i2c_client_host(client);

	if (!tx || len == 0U)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_I2C_BUS_ROLE_MASTER)
		return MINI_ERR_NOTSUPP;

	return i2c_master_write_mode(client, host, tx, len, timeout_ms, xfer_mode);
}

mt_err_t i2c_bus_read(struct i2c_bus_client *client, uint8_t *rx, size_t len, uint32_t timeout_ms,
		      uint32_t xfer_mode)
{
	struct i2c_bus_host *host = i2c_client_host(client);

	if (!rx || len == 0U)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_I2C_BUS_ROLE_MASTER)
		return MINI_ERR_NOTSUPP;

	return i2c_master_read_mode(client, host, rx, len, timeout_ms, xfer_mode);
}

mt_err_t i2c_bus_slave_sync(struct i2c_bus_client *client, const uint8_t *tx, uint8_t *rx,
			    size_t len, uint32_t timeout_ms)
{
	struct i2c_bus_host *host = i2c_client_host(client);

	if (len == 0U || (!tx && !rx))
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_I2C_BUS_ROLE_SLAVE)
		return MINI_ERR_NOTSUPP;

	return hal_i2c_slave_sync(&client->hal_dev, tx, rx, len, timeout_ms);
}

mt_err_t i2c_bus_slave_queue_tx(struct i2c_bus_client *client, const uint8_t *data, size_t len,
				uint32_t timeout_ms)
{
	struct i2c_bus_host *host = i2c_client_host(client);

	if (!data || len == 0U)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_I2C_BUS_ROLE_SLAVE)
		return MINI_ERR_NOTSUPP;

	return hal_i2c_slave_queue_tx(&client->hal_dev, data, len, timeout_ms);
}

mt_err_t i2c_bus_slave_get_trans_result(struct i2c_bus_client *client, uint8_t *rx_data,
					size_t rx_cap, size_t *trans_len, uint32_t timeout_ms)
{
	struct i2c_bus_host *host = i2c_client_host(client);

	if (!rx_data || rx_cap == 0U || !trans_len)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	if (host->hal_host.cfg.bus_role != HAL_I2C_BUS_ROLE_SLAVE)
		return MINI_ERR_NOTSUPP;

	return hal_i2c_slave_get_trans_result(&client->hal_dev, rx_data, rx_cap, trans_len,
					      timeout_ms);
}

struct hal_i2c_bus_host *i2c_bus_get_hal_host(struct i2c_bus_client *client)
{
	struct i2c_bus_host *host = i2c_client_host(client);
	return host ? &host->hal_host : NULL;
}