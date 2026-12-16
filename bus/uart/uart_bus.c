/**
 * @file uart_bus.c
 * @author H-000-H
 * @brief UART 总线 bus 层实现 (委托 bus.c 统一生命周期 + O(1) 句柄快路径)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "uart_bus.h"

#include "board_define_uart.h"
#include "bus.h"
#include "compiler_compat.h"
#include "device.h"
#include "hal_uart.h"
#include "status.h"
#include "system_log.h"

#define UART_BUS_HOST_MAX ((UART_VFS_PRIV_COUNT) > 0 ? (UART_VFS_PRIV_COUNT) : 1)
#define UART_BUS_CLIENT_MAX ((UART_VFS_COUNT) > 0 ? (UART_VFS_COUNT) : 1)

/** @brief UART host 运行时描述符 (首成员嵌入 bus_host_desc) */
struct uart_bus_host {
	struct bus_host_desc	 base;	   /**< 公共生命周期基类 */
	struct hal_uart_bus_host hal_host; /**< 嵌入 HAL host */
};

/** @brief UART client 运行时描述符 (首成员嵌入 bus_client_desc) */
struct uart_bus_client {
	struct bus_client_desc base;	/**< 公共 client 基类 */
	struct hal_uart_dev    hal_dev; /**< HAL 设备对象 */
};

static struct uart_bus_host   uart_hosts[UART_BUS_HOST_MAX];
static uint8_t		      uart_host_used[UART_BUS_HOST_MAX];
static struct bus_pool	      uart_host_pool;

static struct uart_bus_client uart_clients[UART_BUS_CLIENT_MAX];
static uint8_t		      uart_client_used[UART_BUS_CLIENT_MAX];
static struct bus_pool	      uart_client_pool;

static const char *const tag = "uart_bus";

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void uart_bus_pool_init(void)
{
	bus_pool_init(&uart_host_pool, uart_hosts, uart_host_used, sizeof(uart_hosts[0]),
		      UART_BUS_HOST_MAX);
	bus_pool_init(&uart_client_pool, uart_clients, uart_client_used, sizeof(uart_clients[0]),
		      UART_BUS_CLIENT_MAX);
}

MINI_STATIC_INLINE struct uart_bus_host *uart_client_host(const struct uart_bus_client *client)
{
	return (client && client->base.host) ? (struct uart_bus_host *)client->base.host : NULL;
}

static mt_err_t uart_hal_init_cb(void *host_obj, int hw_idx, const void *cfg)
{
	struct uart_bus_host *host = (struct uart_bus_host *)host_obj;
	MINI_IGNORE_RESULT(hw_idx);
	return hal_uart_dev_init(&host->hal_host, (const struct hal_uart_config *)cfg);
}

static mt_err_t uart_hal_deinit_cb(void *host_obj)
{
	struct uart_bus_host *host = (struct uart_bus_host *)host_obj;
	if (host->hal_host.hw_inited)
		return hal_uart_dev_hw_close(&host->hal_host);
	return MINI_OK;
}

static mt_err_t uart_host_open_cb(void *host_obj)
{
	struct uart_bus_host *host = (struct uart_bus_host *)host_obj;
	return hal_uart_dev_hw_open(&host->hal_host);
}

static mt_err_t uart_host_close_cb(void *host_obj)
{
	struct uart_bus_host *host = (struct uart_bus_host *)host_obj;
	if (host->hal_host.hw_inited)
		return hal_uart_dev_hw_close(&host->hal_host);
	return MINI_OK;
}

static mt_err_t uart_client_close_cb(void *client_obj)
{
	struct uart_bus_client *client = (struct uart_bus_client *)client_obj;
	client->hal_dev.hw_open	       = 0;
	return bus_client_close_shared_hw(&client->base, uart_host_close_cb);
}

mt_err_t uart_bus_host_init(struct device *pdev, const struct hal_uart_config *cfg)
{
	mt_err_t ret = bus_host_register(&uart_host_pool, pdev, BUS_TYPE_UART, uart_hal_init_cb,
					 cfg, NULL);
	if (ret == MINI_OK && pdev && cfg) {
		MT_LOG_INFO(tag, "host init OK: %s uart=%lu baud=%lu", device_get_name(pdev),
			    (unsigned long)cfg->uart, (unsigned long)cfg->baud_rate);
	}
	return ret;
}

mt_err_t uart_bus_host_deinit(struct device *pdev)
{
	return bus_host_unregister(&uart_host_pool, pdev, BUS_TYPE_UART, uart_hal_deinit_cb);
}

mt_err_t uart_bus_client_register(struct device *pdev, struct uart_bus_client **out)
{
	struct uart_bus_client *client = NULL;
	mt_err_t		ret;

	if (!pdev || !out)
		return MINI_ERR_INVAL;

	ret = bus_client_register(&uart_client_pool, pdev, BUS_TYPE_UART,
				  (struct bus_client_desc **)&client);
	if (ret != MINI_OK)
		return ret;

	client->hal_dev.ctlr	= &uart_client_host(client)->hal_host;
	client->hal_dev.hw_open = 0;
	*out			= client;
	return MINI_OK;
}

void uart_bus_client_unregister(struct uart_bus_client *client)
{
	bus_client_unregister(&uart_client_pool, client ? &client->base : NULL,
			      uart_client_close_cb);
}

mt_err_t uart_bus_open(struct uart_bus_client *client)
{
	struct uart_bus_host *host = uart_client_host(client);
	mt_err_t	      ret;

	if (!host)
		return MINI_ERR_NODEV;

	ret = bus_client_open_shared_hw(&client->base, uart_host_open_cb);
	if (ret == MINI_OK) {
		client->hal_dev.ctlr	= &host->hal_host;
		client->hal_dev.hw_open = 1;
	}
	return ret;
}

mt_err_t uart_bus_close(struct uart_bus_client *client)
{
	if (!client || !client->base.host)
		return MINI_ERR_NODEV;
	client->hal_dev.hw_open = 0;
	return bus_client_close_shared_hw(&client->base, uart_host_close_cb);
}

mt_err_t uart_bus_write(struct uart_bus_client *client, const uint8_t *data, size_t len,
			uint32_t timeout_ms)
{
	if (!data || len == 0U)
		return MINI_ERR_INVAL;
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;

	return hal_uart_write(&client->hal_dev, data, len, timeout_ms);
}

mt_err_t uart_bus_read(struct uart_bus_client *client, uint8_t *data, size_t len,
		       uint32_t timeout_ms)
{
	if (!data || len == 0U)
		return MINI_ERR_INVAL;
	if (!client || !client->base.host || !client->base.hw_open)
		return MINI_ERR_NODEV;

	return hal_uart_read(&client->hal_dev, data, len, timeout_ms);
}

mt_err_t uart_bus_transfer(struct uart_bus_client *client, const uint8_t *tx, uint8_t *rx,
			   size_t tx_len, size_t rx_len, uint32_t timeout_ms)
{
	mt_err_t ret = MINI_OK;

	if (!client || (!tx && !rx))
		return MINI_ERR_INVAL;

	if (tx && tx_len > 0U) {
		ret = uart_bus_write(client, tx, tx_len, timeout_ms);
		if (ret != MINI_OK)
			return ret;
	}
	if (rx && rx_len > 0U)
		return uart_bus_read(client, rx, rx_len, timeout_ms);
	return ret;
}

struct hal_uart_bus_host *uart_bus_get_hal_host(struct uart_bus_client *client)
{
	struct uart_bus_host *host = uart_client_host(client);
	return host ? &host->hal_host : NULL;
}