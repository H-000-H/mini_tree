/**
 * @file can_bus.c
 * @author H-000-H
 * @brief CAN 总线子系统 bus 层实现
 * @note  1. 静态池容量直接对齐 DTS 节点数 (CAN_VFS_PRIV_COUNT / CAN_VFS_CLIENT_COUNT),
 *           不再按全板 DEV_ID_COUNT 浪费静态内存;
 *        2. 收发/过滤/状态查询全部通过 can_bus_client 指针 O(1) 直达 HAL host,
 *           彻底消除旧版每帧 board_dev_find(strcmp) 的线性扫描开销。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#define CAN_BUS_IMPL
#include "can_bus.h"

#include "board_define_can.h"
#include "bus.h"
#include "compiler_compat.h"
#include "device.h"
#include "hal_can.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

#define CAN_BUS_HOST_MAX ((CAN_VFS_PRIV_COUNT) > 0 ? (CAN_VFS_PRIV_COUNT) : 1)
#define CAN_BUS_CLIENT_MAX ((CAN_VFS_CLIENT_COUNT) > 0 ? (CAN_VFS_CLIENT_COUNT) : 1)

/** @brief CAN host 运行时描述符 */
struct can_bus_host {
	struct device	       *pdev;	   /**< 关联控制器设备 */
	struct hal_can_bus_host hal_host;  /**< 嵌入 HAL host */
	MINI_ATOMIC_INT		ref_count; /**< 已注册 client 引用计数 */
};

/** @brief CAN client 运行时描述符 */
struct can_bus_client {
	struct device	    *pdev;     /**< 关联客户端设备 */
	struct can_bus_host *host;     /**< 所属 host */
	int		     slot_idx; /**< client 池槽位 */
	uint8_t		     hw_open;  /**< 当前 client 打开标志 */
};

static struct can_bus_host   can_hosts[CAN_BUS_HOST_MAX];
static uint8_t		     can_host_used[CAN_BUS_HOST_MAX];
static mini_slot_t	     can_host_pool_ctrl;

static struct can_bus_client can_clients[CAN_BUS_CLIENT_MAX];
static uint8_t		     can_client_used[CAN_BUS_CLIENT_MAX];
static mini_slot_t	     can_client_pool_ctrl;

static const char *const tag = "can_bus";

mini_pre_execution(MINI_PRE_EXEC_PRIO_RES_POOL) static void can_bus_pool_init(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&can_host_pool_ctrl, can_host_used, CAN_BUS_HOST_MAX));
	MINI_IGNORE_RESULT(
		mini_slot_init(&can_client_pool_ctrl, can_client_used, CAN_BUS_CLIENT_MAX));
}

static struct can_bus_host *can_host_from_device(struct device *pdev)
{
	for (int i = 0; i < CAN_BUS_HOST_MAX; i++) {
		if (mini_slot_is_used(&can_host_pool_ctrl, i) && can_hosts[i].pdev == pdev)
			return &can_hosts[i];
	}
	return NULL;
}

static struct can_bus_client *can_client_find_by_device(struct device *pdev)
{
	for (int i = 0; i < CAN_BUS_CLIENT_MAX; i++) {
		if (mini_slot_is_used(&can_client_pool_ctrl, i) && can_clients[i].pdev == pdev)
			return &can_clients[i];
	}
	return NULL;
}

/* -------------------------------------------------------------------------- */
/* controller_ops (挂载到通用 bus_controller 模型) */
/* -------------------------------------------------------------------------- */
static mt_err_t can_host_init_impl(struct device *pdev, const void *cfg);
static mt_err_t can_host_deinit_impl(struct device *pdev);
static int	can_host_role_impl(struct device *pdev);
static mt_err_t can_client_register_impl(struct device *pdev, const void *cfg, void **out);
static void	can_client_unregister_by_dev(struct device *pdev);

static const struct bus_controller_ops can_controller_ops = {
	.init		   = can_host_init_impl,
	.deinit		   = can_host_deinit_impl,
	.role		   = can_host_role_impl,
	.client_register   = can_client_register_impl,
	.client_unregister = can_client_unregister_by_dev,
};

static mt_err_t can_host_init_impl(struct device *pdev, const void *cfg)
{
	const struct hal_can_bus_config *host_cfg = (const struct hal_can_bus_config *)cfg;
	struct can_bus_host		*host;
	int				 idx;
	int				 ret;

	if (!pdev || !host_cfg)
		return MINI_ERR_INVAL;

	if (can_host_from_device(pdev))
		return MINI_OK;

	idx = mini_slot_claim(&can_host_pool_ctrl);
	if (idx < 0)
		return MINI_ERR_NOMEM;

	host = &can_hosts[idx];
	MINI_MEM_SET(host, 0, sizeof(*host));
	host->pdev = pdev;
	MINI_ATOMIC_RUNTIME_INIT(&host->ref_count, 0);

	ret = hal_can_bus_host_init(&host->hal_host, idx, host_cfg);
	if (ret != MINI_OK) {
		MINI_MEM_SET(host, 0, sizeof(*host));
		MINI_IGNORE_RESULT(mini_slot_release(&can_host_pool_ctrl, idx));
		return ret;
	}

	ret = bus_controller_bind_full(pdev, BUS_TYPE_CAN, &can_controller_ops, host);
	if (ret != MINI_OK) {
		MINI_IGNORE_RESULT(hal_can_bus_host_deinit(&host->hal_host));
		MINI_MEM_SET(host, 0, sizeof(*host));
		MINI_IGNORE_RESULT(mini_slot_release(&can_host_pool_ctrl, idx));
		return ret;
	}

	return MINI_OK;
}

mt_err_t can_bus_host_init(struct device *pdev, const struct hal_can_bus_config *cfg)
{
	return can_host_init_impl(pdev, cfg);
}

static mt_err_t can_host_deinit_impl(struct device *pdev)
{
	struct can_bus_host *host;
	int		     idx;
	int		     ret;

	if (!pdev)
		return MINI_ERR_INVAL;

	host = can_host_from_device(pdev);
	if (!host)
		return MINI_ERR_NODEV;

	if (MINI_ATOMIC_LOAD(&host->ref_count, MINI_SEQ_CST) != 0) {
		MT_LOG_WARN(tag, "host deinit busy: ref_count=%d",
			    MINI_ATOMIC_LOAD(&host->ref_count, MINI_SEQ_CST));
		return MINI_ERR_BUSY;
	}

	idx = (int)(host - can_hosts);
	bus_controller_unbind(pdev);

	ret = hal_can_bus_host_deinit(&host->hal_host);
	if (ret == MINI_OK) {
		MINI_MEM_SET(host, 0, sizeof(*host));
		MINI_IGNORE_RESULT(mini_slot_release(&can_host_pool_ctrl, idx));
	}
	return ret;
}

mt_err_t can_bus_host_deinit(struct device *pdev)
{
	return can_host_deinit_impl(pdev);
}

static int can_host_role_impl(struct device *pdev)
{
	MINI_IGNORE_RESULT(pdev);
	return 0; /* CAN 为对等广播总线, 无主从角色区分 */
}

static mt_err_t can_client_register_impl(struct device *pdev, const void *cfg, void **out)
{
	struct bus_controller *ctlr;
	struct can_bus_host   *host;
	struct can_bus_client *client;
	int		       idx;

	MINI_IGNORE_RESULT(cfg);

	if (!pdev || !out)
		return MINI_ERR_INVAL;

	client = can_client_find_by_device(pdev);
	if (client) {
		*out = client;
		return MINI_OK;
	}

	if (bus_controller_of(pdev, &ctlr) != MINI_OK)
		return MINI_ERR_NODEV;

	host = (struct can_bus_host *)ctlr->hw_ctx;
	if (!host)
		return MINI_ERR_IO;

	idx = mini_slot_claim(&can_client_pool_ctrl);
	if (idx < 0)
		return MINI_ERR_NOMEM;

	client = &can_clients[idx];
	MINI_MEM_SET(client, 0, sizeof(*client));
	client->pdev	 = pdev;
	client->host	 = host;
	client->slot_idx = idx;

	(void)MINI_ATOMIC_FETCH_ADD(&host->ref_count, 1, MINI_SEQ_CST);

	*out = client;
	return MINI_OK;
}

mt_err_t can_bus_client_register(struct device *pdev, struct can_bus_client **out)
{
	return can_client_register_impl(pdev, NULL, (void **)out);
}

void can_bus_client_unregister(struct can_bus_client *client)
{
	struct can_bus_host *host;
	int		     idx;

	if (!client || !client->pdev)
		return;

	if (client->hw_open)
		MINI_IGNORE_RESULT(can_bus_close(client));

	host = client->host;
	idx  = client->slot_idx;

	if (host)
		(void)MINI_ATOMIC_FETCH_SUB(&host->ref_count, 1, MINI_SEQ_CST);

	MINI_MEM_SET(client, 0, sizeof(*client));
	MINI_IGNORE_RESULT(mini_slot_release(&can_client_pool_ctrl, idx));
}

static void can_client_unregister_by_dev(struct device *pdev)
{
	can_bus_client_unregister(can_client_find_by_device(pdev));
}

/* -------------------------------------------------------------------------- */
/* O(1) Client 数据通路与控制操作 */
/* -------------------------------------------------------------------------- */
mt_err_t can_bus_open(struct can_bus_client *client)
{
	mt_err_t ret;

	if (!client || !client->host)
		return MINI_ERR_NODEV;

	if (client->hw_open)
		return MINI_OK;

	ret = hal_can_hw_open(&client->host->hal_host);
	if (ret != MINI_OK)
		return ret;

	client->hw_open = 1U;
	return MINI_OK;
}

mt_err_t can_bus_close(struct can_bus_client *client)
{
	if (!client || !client->host)
		return MINI_ERR_NODEV;

	if (client->hw_open) {
		MINI_IGNORE_RESULT(hal_can_hw_close(&client->host->hal_host));
		client->hw_open = 0U;
	}
	return MINI_OK;
}

mt_err_t can_bus_transmit(struct can_bus_client *client, const struct can_frame *frame,
			  uint32_t timeout_ms)
{
	if (!frame)
		return MINI_ERR_INVAL;
	if (!client || !client->host || !client->hw_open)
		return MINI_ERR_NODEV;

	return hal_can_transmit(&client->host->hal_host, frame, timeout_ms);
}

mt_err_t can_bus_receive(struct can_bus_client *client, struct can_frame *frame, uint32_t fifo,
			 uint32_t timeout_ms)
{
	if (!frame)
		return MINI_ERR_INVAL;
	if (!client || !client->host || !client->hw_open)
		return MINI_ERR_NODEV;

	return hal_can_receive(&client->host->hal_host, frame, fifo, timeout_ms);
}

mt_err_t can_bus_filter_config(struct can_bus_client		  *client,
			       const struct hal_can_filter_config *filter)
{
	if (!filter)
		return MINI_ERR_INVAL;
	if (!client || !client->host)
		return MINI_ERR_NODEV;

	return hal_can_filter_config(&client->host->hal_host, filter);
}

mt_err_t can_bus_get_state(struct can_bus_client *client, uint32_t *out_state)
{
	if (!out_state)
		return MINI_ERR_INVAL;
	if (!client || !client->host)
		return MINI_ERR_NODEV;

	return hal_can_get_state(&client->host->hal_host, out_state);
}
