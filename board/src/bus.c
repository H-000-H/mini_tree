/**
 * @file bus.c
 * @author H-000-H
 * @brief bus 实现
 * @note BUS CORE 实现 — 总线子系统通用框架
 * @note 静态表: controllers[DEV_ID_COUNT] (按 device_id 索引) + controller_used[] 位图
 * @note 查找: device_get_name → board_dev_find → device_id → controllers[id]
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "bus.h"

#include "board_devtable.h"
#include "compiler_compat.h"
#include "device.h"
#include "status.h"
#include <stddef.h>
#include <string.h>

static struct bus_controller controllers[DEV_ID_COUNT] MINI_ALIGNED(4);
/* 1 bit / device_id, 与 mini_slot 位图语义一致 */
static uint8_t controller_used[(DEV_ID_COUNT + 7) / 8] MINI_ALIGNED(4);

MINI_STATIC_INLINE void ctlr_used_set(device_id_t id)
{
	controller_used[(size_t)id >> 3] |= (uint8_t)(1u << ((size_t)id & 7u));
}

MINI_STATIC_INLINE void ctlr_used_clear(device_id_t id)
{
	controller_used[(size_t)id >> 3] &= (uint8_t)~(1u << ((size_t)id & 7u));
}

MINI_STATIC_INLINE bool ctlr_used_test(device_id_t id)
{
	return (controller_used[(size_t)id >> 3] & (uint8_t)(1u << ((size_t)id & 7u))) != 0u;
}

/**
 * @brief 将 device 转换为 device_id (通过 board_dev_find 线性扫描)
 * @param[in] pdev 输入的 device 指针
 * @return 找到返回 device_id, 未找到返回 (device_id_t)-1
 */
static device_id_t device_to_id(const struct device *pdev)
{
	if (!pdev || !pdev->node)
		return (device_id_t)-1;
	return board_dev_find(device_get_name(pdev));
}

/**
 * @brief 绑定 device 到总线控制器静态表
 * @param[in] pdev controller device 指针
 * @param[in] type 总线类型
 * @param[in] ctlr_ops 控制器操作表
 * @param[in] hw_ctx 硬件上下文指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t bus_controller_bind_full(struct device *pdev, bus_type_t type,
				  const struct bus_controller_ops *ctlr_ops, void *hw_ctx)
{
	device_id_t id;

	if (!pdev || type == 0)
		return MINI_ERR_INVAL;

	id = device_to_id(pdev);
	if (id == (device_id_t)-1 || (int)id >= DEV_ID_COUNT)
		return MINI_ERR_INVAL;

	controllers[id].type	 = type;
	controllers[id].ctlr_ops = ctlr_ops;
	controllers[id].hw_ctx	 = hw_ctx;
	ctlr_used_set(id);
	return MINI_OK;
}

/**
 * @brief 获取 device 自身绑定的总线控制器
 * @param[in] pdev device 指针
 * @param[out] out 输出 bus_controller 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t bus_controller_get(const struct device *pdev, struct bus_controller **out)
{
	device_id_t id;

	if (!out)
		return MINI_ERR_INVAL;
	*out = NULL;
	if (!pdev)
		return MINI_ERR_INVAL;

	id = device_to_id(pdev);
	if (id == (device_id_t)-1 || (int)id >= DEV_ID_COUNT || !ctlr_used_test(id))
		return MINI_ERR_NODEV;

	*out = &controllers[id];
	return MINI_OK;
}

/**
 * @brief 获取 device 父节点绑定的总线控制器 (client 查 host)
 * @param[in] pdev client device 指针
 * @param[out] out 输出 bus_controller 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t bus_controller_of(const struct device *pdev, struct bus_controller **out)
{
	struct device *parent;
	device_id_t    id;

	if (!out)
		return MINI_ERR_INVAL;
	*out = NULL;

	if (!pdev)
		return MINI_ERR_INVAL;

	parent = device_get_parent(pdev);
	if (IS_ERR(parent))
		return PTR_ERR(parent);

	id = device_to_id(parent);
	if (id == (device_id_t)-1 || (int)id >= DEV_ID_COUNT || !ctlr_used_test(id))
		return MINI_ERR_NODEV;

	*out = &controllers[id];
	return MINI_OK;
}

/**
 * @brief 解绑 device 的总线控制器并清零槽位
 * @param[in] pdev controller device 指针
 */
void bus_controller_unbind(struct device *pdev)
{
	device_id_t id;

	if (!pdev)
		return;

	id = device_to_id(pdev);
	if (id == (device_id_t)-1 || (int)id >= DEV_ID_COUNT)
		return;

	ctlr_used_clear(id);
	mini_mem_set(&controllers[id], 0, sizeof(controllers[id]));
}

/* -------------------------------------------------------------------------- */
/* Async callback bridge */
/* -------------------------------------------------------------------------- */
/**
 * @brief 从异步桥接池申请空闲槽位
 * @param slots 桥接槽位数组
 * @param slot_count 槽位数量
 * @return 成功返回 bridge 指针, 池满返回 NULL
 */
struct bus_async_bridge *bus_async_bridge_claim(struct bus_async_bridge *slots, size_t slot_count)
{
	size_t index;

	if (!slots || slot_count == 0)
		return NULL;

	for (index = 0; index < slot_count; index++) {
		if (!slots[index].in_use) {
			slots[index].in_use = 1;
			return &slots[index];
		}
	}
	return NULL;
}

/**
 * @brief 绑定异步桥接槽位到用户回调
 * @param[in] bridge bridge 指针
 * @param[in] pdev 关联 device 指针
 * @param[in] cb 用户完成回调
 * @param[in] userdata 回调用户数据
 */
void bus_async_bridge_bind(struct bus_async_bridge *bridge, struct device *pdev,
			   bus_async_user_cb_t cb, void *userdata)
{
	if (!bridge)
		return;
	bridge->pdev	 = pdev;
	bridge->cb	 = cb;
	bridge->userdata = userdata;
}

void bus_async_bridge_release(struct bus_async_bridge *bridge)
{
	if (!bridge)
		return;
	bridge->pdev	 = NULL;
	bridge->cb	 = NULL;
	bridge->userdata = NULL;
	bridge->in_use	 = 0;
}

void bus_async_bridge_complete(void *userdata, const void *trans)
{
	struct bus_async_bridge *bridge = (struct bus_async_bridge *)userdata;

	if (!bridge)
		return;

	if (bridge->cb)
		bridge->cb(bridge->pdev, trans, bridge->userdata);

	/* ISR 安全: 单字节写释放槽位 */
	bridge->in_use = 0;
}
