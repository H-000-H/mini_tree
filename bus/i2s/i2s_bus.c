/**
 * @file i2s_bus.c
 * @author H-000-H
 * @brief I2S 总线 bus 层实现 (委托 bus.c 统一生命周期 + DTS 精确池 + O(1) 句柄快路径)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "i2s_bus.h"

#include "board_define_i2s.h"
#include "bus.h"
#include "compiler_compat.h"
#include "device.h"
#include "hal_i2s.h"
#include "status.h"
#include "system_log.h"

#define I2S_BUS_HOST_MAX ((I2S_HOST_POOL) > 0 ? (I2S_HOST_POOL) : 1)
#define I2S_BUS_CLIENT_MAX ((I2S_CLIENT_POOL) > 0 ? (I2S_CLIENT_POOL) : 1)
#define I2S_MAX_ASYNC 2U

/** @brief I2S host 运行时描述符 (首成员嵌入 bus_host_desc) */
struct i2s_bus_host {
	struct bus_host_desc	base;	  /**< 公共生命周期基类 */
	struct hal_i2s_bus_host hal_host; /**< 嵌入 HAL host */
};

/** @brief I2S client 运行时描述符 (首成员嵌入 bus_client_desc) */
struct i2s_bus_client {
	struct bus_client_desc	     base;	  /**< 公共 client 基类 */
	struct hal_i2s_device_config cfg;	  /**< 设备配置 (DTSI 直投) */
	struct hal_i2s_dev	     hal_i2s_dev; /**< HAL 设备对象 */
};

static struct i2s_bus_host   i2s_hosts[I2S_BUS_HOST_MAX];
static uint8_t		     i2s_host_used[I2S_BUS_HOST_MAX];
static struct bus_pool	     i2s_host_pool;

static struct i2s_bus_client i2s_clients[I2S_BUS_CLIENT_MAX];
static uint8_t		     i2s_client_used[I2S_BUS_CLIENT_MAX];
static struct bus_pool	     i2s_client_pool;

static struct bus_async_bridge i2s_bridge_pool[I2S_BUS_CLIENT_MAX][I2S_MAX_ASYNC];
static const char *const       tag = "i2s_bus";

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void i2s_bus_pool_init(void)
{
	bus_pool_init(&i2s_host_pool, i2s_hosts, i2s_host_used, sizeof(i2s_hosts[0]),
		      I2S_BUS_HOST_MAX);
	bus_pool_init(&i2s_client_pool, i2s_clients, i2s_client_used, sizeof(i2s_clients[0]),
		      I2S_BUS_CLIENT_MAX);
}

MINI_STATIC_INLINE struct i2s_bus_host *i2s_client_host(const struct i2s_bus_client *client)
{
	return (client && client->base.host) ? (struct i2s_bus_host *)client->base.host : NULL;
}

static mt_err_t i2s_hal_init_cb(void *host_obj, int hw_idx, const void *cfg)
{
	struct i2s_bus_host *host = (struct i2s_bus_host *)host_obj;
	return hal_i2s_bus_host_init(&host->hal_host, hw_idx,
				     (const struct hal_i2s_bus_config *)cfg);
}

static mt_err_t i2s_hal_deinit_cb(void *host_obj)
{
	struct i2s_bus_host *host = (struct i2s_bus_host *)host_obj;
	return hal_i2s_bus_host_deinit(&host->hal_host);
}

static mt_err_t i2s_open_hw_cb(void *client_obj)
{
	struct i2s_bus_client *client = (struct i2s_bus_client *)client_obj;
	struct i2s_bus_host   *host   = i2s_client_host(client);
	mt_err_t	       ret;

	if (!host)
		return MINI_ERR_NODEV;

	ret = hal_i2s_dev_init(&client->hal_i2s_dev, &host->hal_host, &client->cfg);
	if (ret != MINI_OK)
		return ret;
	ret = hal_i2s_dev_hw_open(&client->hal_i2s_dev);
	if (ret != MINI_OK)
		MINI_IGNORE_RESULT(hal_i2s_dev_deinit(&client->hal_i2s_dev));
	return ret;
}

static mt_err_t i2s_close_hw_cb(void *client_obj)
{
	struct i2s_bus_client *client = (struct i2s_bus_client *)client_obj;
	MINI_IGNORE_RESULT(hal_i2s_dev_hw_close(&client->hal_i2s_dev));
	MINI_IGNORE_RESULT(hal_i2s_dev_deinit(&client->hal_i2s_dev));
	return MINI_OK;
}

mt_err_t i2s_bus_host_init(struct device *pdev, const struct hal_i2s_bus_config *cfg)
{
	mt_err_t ret =
		bus_host_register(&i2s_host_pool, pdev, BUS_TYPE_I2S, i2s_hal_init_cb, cfg, NULL);
	if (ret == MINI_OK && pdev)
		MT_LOG_INFO(tag, "host init OK: %s", device_get_name(pdev));
	return ret;
}

mt_err_t i2s_bus_host_deinit(struct device *pdev)
{
	return bus_host_unregister(&i2s_host_pool, pdev, BUS_TYPE_I2S, i2s_hal_deinit_cb);
}

int i2s_bus_host_role(struct device *pdev)
{
	struct bus_host_desc *desc;
	struct i2s_bus_host  *host;

	if (!pdev)
		return -1;

	desc = bus_host_from_dev(pdev, BUS_TYPE_I2S);
	if (!desc)
		desc = bus_host_of_child(pdev, BUS_TYPE_I2S);
	if (!desc)
		return -1;

	host = (struct i2s_bus_host *)desc;
	return (int)host->hal_host.cfg.bus_role;
}

mt_err_t i2s_bus_client_register(struct device *pdev, const struct hal_i2s_device_config *cfg,
				 struct i2s_bus_client **out)
{
	struct i2s_bus_client *client = NULL;
	mt_err_t	       ret;

	if (!pdev || !cfg || !out)
		return MINI_ERR_INVAL;

	ret = bus_client_register(&i2s_client_pool, pdev, BUS_TYPE_I2S,
				  (struct bus_client_desc **)&client);
	if (ret != MINI_OK)
		return ret;

	client->cfg = *cfg;
	*out	    = client;
	return MINI_OK;
}

void i2s_bus_client_unregister(struct i2s_bus_client *client)
{
	bus_client_unregister(&i2s_client_pool, client ? &client->base : NULL, i2s_close_hw_cb);
}

mt_err_t i2s_bus_open(struct i2s_bus_client *client)
{
	return bus_client_open_hw(client ? &client->base : NULL, i2s_open_hw_cb);
}

mt_err_t i2s_bus_close(struct i2s_bus_client *client)
{
	return bus_client_close_hw(client ? &client->base : NULL, i2s_close_hw_cb);
}

mt_err_t i2s_bus_transfer(struct i2s_bus_client *client, const uint16_t *tx, uint16_t *rx,
			  size_t samples, uint32_t timeout_ms, uint32_t xfer_mode)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_sync(&client->hal_i2s_dev, tx, rx, samples, timeout_ms, xfer_mode);
}

static void i2s_async_hal_cb(struct hal_i2s_dev *hal_dev, const void *trans, void *userdata)
{
	MINI_IGNORE_RESULT(hal_dev);
	bus_async_bridge_complete(userdata, trans);
}

mt_err_t i2s_bus_transfer_async(struct i2s_bus_client *client, const uint16_t *tx, uint16_t *rx,
				size_t samples, void (*cb)(struct device *, const void *, void *),
				void  *userdata)
{
	struct bus_async_bridge *bridge;
	mt_err_t		 ret;

	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;

	if (!cb)
		return hal_i2s_transfer_async(&client->hal_i2s_dev, tx, rx, samples, NULL, NULL);

	bridge = bus_async_bridge_claim(i2s_bridge_pool[client->base.slot_idx], I2S_MAX_ASYNC);
	if (!bridge)
		return MINI_ERR_BUSY;

	bus_async_bridge_bind(bridge, client->base.pdev, cb, userdata);

	ret = hal_i2s_transfer_async(&client->hal_i2s_dev, tx, rx, samples, i2s_async_hal_cb,
				     bridge);
	if (ret != MINI_OK)
		bus_async_bridge_release(bridge);
	return ret;
}

mt_err_t i2s_bus_transfer_poll(struct i2s_bus_client *client, uint32_t timeout_ms)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_transfer_poll(&client->hal_i2s_dev, timeout_ms);
}

mt_err_t i2s_bus_set_dma_irq_mode(struct i2s_bus_client *client, uint32_t irq_mode)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_set_dma_irq_mode(&client->hal_i2s_dev, irq_mode);
}

mt_err_t i2s_bus_get_dma_irq_mode(struct i2s_bus_client *client, uint32_t *irq_mode)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_get_dma_irq_mode(&client->hal_i2s_dev, irq_mode);
}

mt_err_t i2s_bus_dma_circ_start(struct i2s_bus_client *client, int tx_enable, int rx_enable)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_dma_circ_start(&client->hal_i2s_dev, tx_enable, rx_enable);
}

mt_err_t i2s_bus_dma_circ_stop(struct i2s_bus_client *client)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_dma_circ_stop(&client->hal_i2s_dev);
}

mt_err_t i2s_bus_dma_circ_write(struct i2s_bus_client *client, const uint16_t *data,
				uint32_t samples)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_dma_circ_write(&client->hal_i2s_dev, data, samples);
}

mt_err_t i2s_bus_dma_circ_read(struct i2s_bus_client *client, uint16_t *data, uint32_t samples)
{
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;
	return hal_i2s_dma_circ_read(&client->hal_i2s_dev, data, samples);
}