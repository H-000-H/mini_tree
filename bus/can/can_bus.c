/**
 * @file can_bus.c
 * @author H-000-H
 * @brief CAN 总线子系统 bus 层实现 (委托 bus.c 统一生命周期 + O(1) 句柄快路径)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "can_bus.h"

#include "board_define_can.h"
#include "bus.h"
#include "compiler_compat.h"
#include "device.h"
#include "hal_can.h"
#include "status.h"

#define CAN_BUS_HOST_MAX ((CAN_VFS_PRIV_COUNT) > 0 ? (CAN_VFS_PRIV_COUNT) : 1)
#define CAN_BUS_CLIENT_MAX ((CAN_VFS_CLIENT_COUNT) > 0 ? (CAN_VFS_CLIENT_COUNT) : 1)

/** @brief CAN host 运行时描述符 (首成员嵌入 bus_host_desc) */
struct can_bus_host {
	struct bus_host_desc	base;	  /**< 公共生命周期基类 */
	struct hal_can_bus_host hal_host; /**< 嵌入 HAL host */
};

/** @brief CAN client 运行时描述符 (首成员嵌入 bus_client_desc) */
struct can_bus_client {
	struct bus_client_desc base; /**< 公共 client 基类 */
};

static struct can_bus_host   can_hosts[CAN_BUS_HOST_MAX];
static uint8_t		     can_host_used[CAN_BUS_HOST_MAX];
static struct bus_pool	     can_host_pool;

static struct can_bus_client can_clients[CAN_BUS_CLIENT_MAX];
static uint8_t		     can_client_used[CAN_BUS_CLIENT_MAX];
static struct bus_pool	     can_client_pool;

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void can_bus_pool_init(void)
{
	bus_pool_init(&can_host_pool, can_hosts, can_host_used, sizeof(can_hosts[0]),
		      CAN_BUS_HOST_MAX);
	bus_pool_init(&can_client_pool, can_clients, can_client_used, sizeof(can_clients[0]),
		      CAN_BUS_CLIENT_MAX);
}

MINI_STATIC_INLINE struct can_bus_host *can_client_host(const struct can_bus_client *client)
{
	return (client && client->base.host) ? (struct can_bus_host *)client->base.host : NULL;
}

static mt_err_t can_hal_init_cb(void *host_obj, int hw_idx, const void *cfg)
{
	struct can_bus_host *host = (struct can_bus_host *)host_obj;
	return hal_can_bus_host_init(&host->hal_host, hw_idx,
				     (const struct hal_can_bus_config *)cfg);
}

static mt_err_t can_hal_deinit_cb(void *host_obj)
{
	struct can_bus_host *host = (struct can_bus_host *)host_obj;
	return hal_can_bus_host_deinit(&host->hal_host);
}

static mt_err_t can_host_open_cb(void *host_obj)
{
	struct can_bus_host *host = (struct can_bus_host *)host_obj;
	return hal_can_hw_open(&host->hal_host);
}

static mt_err_t can_host_close_cb(void *host_obj)
{
	struct can_bus_host *host = (struct can_bus_host *)host_obj;
	return hal_can_hw_close(&host->hal_host);
}

static mt_err_t can_client_close_cb(void *client_obj)
{
	struct can_bus_client *client = (struct can_bus_client *)client_obj;
	return bus_client_close_shared_hw(&client->base, can_host_close_cb);
}

mt_err_t can_bus_host_init(struct device *pdev, const struct hal_can_bus_config *cfg)
{
	return bus_host_register(&can_host_pool, pdev, BUS_TYPE_CAN, can_hal_init_cb, cfg, NULL);
}

mt_err_t can_bus_host_deinit(struct device *pdev)
{
	return bus_host_unregister(&can_host_pool, pdev, BUS_TYPE_CAN, can_hal_deinit_cb);
}

mt_err_t can_bus_client_register(struct device *pdev, struct can_bus_client **out)
{
	return bus_client_register(&can_client_pool, pdev, BUS_TYPE_CAN,
				   (struct bus_client_desc **)out);
}

void can_bus_client_unregister(struct can_bus_client *client)
{
	bus_client_unregister(&can_client_pool, client ? &client->base : NULL, can_client_close_cb);
}

mt_err_t can_bus_open(struct can_bus_client *client)
{
	return bus_client_open_shared_hw(client ? &client->base : NULL, can_host_open_cb);
}

mt_err_t can_bus_close(struct can_bus_client *client)
{
	return bus_client_close_shared_hw(client ? &client->base : NULL, can_host_close_cb);
}

mt_err_t can_bus_transmit(struct can_bus_client *client, const struct can_frame *frame,
			  uint32_t timeout_ms)
{
	struct can_bus_host *host = can_client_host(client);

	if (!frame)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;

	return hal_can_transmit(&host->hal_host, frame, timeout_ms);
}

mt_err_t can_bus_receive(struct can_bus_client *client, struct can_frame *frame, uint32_t fifo,
			 uint32_t timeout_ms)
{
	struct can_bus_host *host = can_client_host(client);

	if (!frame)
		return MINI_ERR_INVAL;
	if (!host || !client->base.hw_open)
		return MINI_ERR_NODEV;

	return hal_can_receive(&host->hal_host, frame, fifo, timeout_ms);
}

mt_err_t can_bus_filter_config(struct can_bus_client		  *client,
			       const struct hal_can_filter_config *filter)
{
	struct can_bus_host *host = can_client_host(client);

	if (!filter)
		return MINI_ERR_INVAL;
	if (!host)
		return MINI_ERR_NODEV;

	return hal_can_filter_config(&host->hal_host, filter);
}

mt_err_t can_bus_get_state(struct can_bus_client *client, uint32_t *out_state)
{
	struct can_bus_host *host = can_client_host(client);

	if (!out_state)
		return MINI_ERR_INVAL;
	if (!host)
		return MINI_ERR_NODEV;

	return hal_can_get_state(&host->hal_host, out_state);
}

struct hal_can_bus_host *can_bus_get_hal_host(struct can_bus_client *client)
{
	struct can_bus_host *host = can_client_host(client);
	return host ? &host->hal_host : NULL;
}