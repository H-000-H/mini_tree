/**
 * @file board_device.c
 * @author H-000-H
 * @brief board device 实现
 * @note board_device.c — 板级设备模型运行时实现
 * @note 维护 device 实例表与 per-device 递归锁 (device_tree_init 静态分配存储).
 * @note 实现设备查找、属性解析 (safe_parse_int32 替代 strtol).
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "board_config.h"
#include "board_devtable.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "event_bus.h"
#include "hal_amp.h"
#include "mini_backend.h"
#include "mini_slot.h"
#include "safe_state.h"
#include "status.h"
#include <stdint.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* 运行时设备实例表 */
/* -------------------------------------------------------------------------- */
/* 设备锁存储按「设备树 okay 且绑定真实驱动的节点」生成的紧凑槽位分配
 * (BOARD_DEV_LOCK_COUNT / board_dev_lock_slot), 不再按全部 DEV_ID_COUNT
 * 预留; 每槽尺寸随当前后端实际 mutex 对象大小 (MINI_MUTEX_STORAGE_SIZE)。
 * 锁对象在驱动 probe 成功的单线程阶段 (device_lock_bind) 动态创建, 未用到的
 * 平台/无驱动节点不占锁槽也不创建内核锁。 */
#define DEVICE_LOCK_SLOT_COUNT ((BOARD_DEV_LOCK_COUNT) > 0 ? (BOARD_DEV_LOCK_COUNT) : 1)
static struct device devices[DEV_ID_COUNT] MINI_ALIGNED(4);
#if !(defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT))
static uint8_t device_lock_storage[DEVICE_LOCK_SLOT_COUNT][MINI_MUTEX_STORAGE_SIZE] MINI_ALIGNED(4);
#endif

/**
 * @brief 判断设备状态机是否允许 from→to 迁移
 * @param[in] from 当前状态
 * @param[in] to 目标状态
 * @return 1 允许, 0 禁止
 */
static int device_status_can_transit(enum device_status from, enum device_status to)
{
	if (from == to)
		return 1;

	switch (from) {
	case DEVICE_STATUS_DISABLED:
		return to == DEVICE_STATUS_READY || to == DEVICE_STATUS_UNINIT;
	case DEVICE_STATUS_UNINIT:
		return to == DEVICE_STATUS_READY || to == DEVICE_STATUS_ERROR ||
		       to == DEVICE_STATUS_DISABLED;
	case DEVICE_STATUS_READY:
		return to == DEVICE_STATUS_PROBED || to == DEVICE_STATUS_DISABLED ||
		       to == DEVICE_STATUS_ERROR;
	case DEVICE_STATUS_PROBED:
		return to == DEVICE_STATUS_RUNNING || to == DEVICE_STATUS_SUSPENDED ||
		       to == DEVICE_STATUS_READY || to == DEVICE_STATUS_REMOVED ||
		       to == DEVICE_STATUS_ERROR;
	case DEVICE_STATUS_RUNNING:
		return to == DEVICE_STATUS_SUSPENDED || to == DEVICE_STATUS_READY ||
		       to == DEVICE_STATUS_REMOVED || to == DEVICE_STATUS_ERROR ||
		       to == DEVICE_STATUS_PROBED;
	case DEVICE_STATUS_SUSPENDED:
		/* close 允许从 SUSPENDED 直接回到 PROBED，否则挂起后关闭会卡在
		 * SUSPENDED 状态，后续 open 永远被拒绝。 */
		return to == DEVICE_STATUS_RUNNING || to == DEVICE_STATUS_PROBED ||
		       to == DEVICE_STATUS_READY || to == DEVICE_STATUS_REMOVED ||
		       to == DEVICE_STATUS_ERROR;
	case DEVICE_STATUS_ERROR:
		return to == DEVICE_STATUS_REMOVED;
	case DEVICE_STATUS_REMOVED:
		return to == DEVICE_STATUS_READY || to == DEVICE_STATUS_DISABLED;
	default:
		return 0;
	}
}

/**
 * @brief 初始化设备树运行时实例表 (device/lock/lifecycle)
 * @return 有设备返回 MINI_OK, 无设备返回 MINI_ERR_IO
 */
mt_err_t device_tree_init(void)
{
	for (int index = 0; index < DEV_ID_COUNT; index++) {
		const struct device_node *node = board_node_get((device_id_t)index);
		devices[index].node	       = node;
		devices[index].status	       = node ? node->status : DEVICE_STATUS_DISABLED;
		devices[index].priv_data       = NULL;
		devices[index].ops	       = NULL;
#if !(defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT))
		devices[index].lock	       = NULL;
#endif
		devices[index].platform_data   = NULL;
		devices[index].bus_host	       = NULL;
		dev_lc_reset(&devices[index].lc);

		if (node && devices[index].status != DEVICE_STATUS_DISABLED &&
		    !(node->flags & DEVICE_FLAG_DIRECT)) {
			/* 生命周期先绑定; 运行时锁在驱动 probe 成功后才动态创建 */
			device_lc_bind(&devices[index]);
		}
	}

	return board_dev_count() > 0 ? MINI_OK : MINI_ERR_IO;
}

/* -------------------------------------------------------------------------- */
/* 运行时设备实例访问 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 按 device_id 获取运行时 device 实例
 * @param id 设备 ID
 * @return 成功返回 device 指针, 非法 id 返回 ERR_PTR
 */
struct device *board_dev_get(device_id_t id)
{
	if ((int)id < 0 || (int)id >= DEV_ID_COUNT)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	return &devices[id];
}

/**
 * @brief 按设备名查找 device
 * @param name 设备名字符串
 * @return 成功返回 device 指针, 未找到返回 ERR_PTR
 */
struct device *device_find(const char *name)
{
	device_id_t id;

	if (!name)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	id = board_dev_find(name);
	if ((int)id < 0)
		return (struct device *)ERR_PTR(MINI_ERR_NODEV);
	return board_dev_get(id);
}

/**
 * @brief 按 label 查找 device
 * @param label 设备 label 字符串
 * @return 成功返回 device 指针, 未找到返回 ERR_PTR
 */
struct device *device_find_by_label(const char *label)
{
	device_id_t id;

	if (!label)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	id = board_dev_find_by_label(label);
	{
		struct device *found = board_dev_get(id);
		if (!IS_ERR_OR_NULL(found))
			return found;
	}

	/* 兼容 DTS 节点内 `label = "..."` 属性查找 (board_dev_find_by_label 仅匹配节点标签名) */
	for (int i = 0; i < board_dev_count(); i++) {
		struct device *pdev = board_dev_get((device_id_t)i);
		const char    *prop_label = NULL;
		if (!IS_ERR_OR_NULL(pdev) &&
		    device_get_prop_str(pdev, "label", &prop_label) == MINI_OK &&
		    prop_label && strcmp(prop_label, label) == 0)
			return pdev;
	}
	return (struct device *)ERR_PTR(MINI_ERR_NODEV);
}

/**
 * @brief 解析 phandle 属性并返回关联 device
 * @param pdev 当前 device 指针
 * @param key phandle 属性键名
 * @return 成功返回关联 device 指针, 失败返回 ERR_PTR
 */
struct device *device_get_phandle_dev(const struct device *pdev, const char *key)
{
	const char *val;

	if (!pdev || !key)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	if (device_get_prop_str(pdev, key, &val) != MINI_OK)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	/* dtc-lite 将 phandle 引用存为 label 名字符串 */
	return device_find_by_label(val);
}

/**
 * @brief 按 device_id 查找 device (board_dev_get 别名)
 * @param id 设备 ID
 * @return device 指针或 ERR_PTR
 */
struct device *device_find_by_id(device_id_t id)
{
	return board_dev_get(id);
}

/**
 * @brief 按设备树路径查找 device
 * @param path 设备树路径字符串
 * @return 成功返回 device 指针, 未找到返回 ERR_PTR
 */
struct device *device_find_by_path(const char *path)
{
	if (!path)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	for (int index = 0; index < DEV_ID_COUNT; index++) {
		const struct device_node *node = board_node_get((device_id_t)index);
		if (node && node->path && strcmp(node->path, path) == 0)
			return board_dev_get((device_id_t)index);
	}
	return (struct device *)ERR_PTR(MINI_ERR_NODEV);
}

/**
 * @brief 按 compatible 字符串查找 device
 * @param compatible compatible 字符串
 * @return 成功返回 device 指针, 未找到返回 ERR_PTR
 */
struct device *device_find_by_compatible(const char *compatible)
{
	device_id_t id;

	if (!compatible)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	id = board_dev_find_by_compat(compatible);
	if ((int)id < 0)
		return (struct device *)ERR_PTR(MINI_ERR_NODEV);
	return board_dev_get(id);
}

/**
 * @brief 获取 device 的父 device (deps[0])
 * @param pdev 当前 device 指针
 * @return 成功返回父 device 指针, 无父节点返回 ERR_PTR
 */
struct device *device_get_parent(const struct device *pdev)
{
	const struct device_node *node;

	if (!pdev || !pdev->node)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	node = pdev->node;
	if (node->dep_count <= 0 || !node->deps)
		return (struct device *)ERR_PTR(MINI_ERR_NODEV);
	return board_dev_get(node->deps[0]);
}

static const struct device_property *device_find_prop(const struct device *pdev, const char *key)
{
	if (!pdev || !pdev->node || !key)
		return NULL;
	const struct device_node *node = pdev->node;
	for (int index = 0; index < node->prop_count; index++) {
		if (strcmp(node->props[index].key, key) == 0)
			return &node->props[index];
	}
	return NULL;
}

/* -------------------------------------------------------------------------- */
/* 属性读取（通过 pdev->node, 编译期原生整型/字符串直读） */
/* -------------------------------------------------------------------------- */
/**
 * @brief 读取整型设备树属性
 * @param[in] pdev device 指针
 * @param[in] key 属性键名
 * @param[out] val 输出整型值
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_get_prop_int(const struct device *pdev, const char *key, int *val)
{
	const struct device_property *prop = device_find_prop(pdev, key);
	if (!prop || !val)
		return MINI_ERR_INVAL;
	if (prop->type == DEVICE_PROP_INT) {
		*val = (int)prop->u.int_val;
		return MINI_OK;
	}
	if (prop->type == DEVICE_PROP_INT_ARRAY && prop->count > 0U && prop->u.int_arr) {
		*val = (int)prop->u.int_arr[0];
		return MINI_OK;
	}
	return MINI_ERR_INVAL;
}

/**
 * @brief 读取整型数组设备树属性
 * @param[in] pdev device 指针
 * @param[in] key 属性键名
 * @param[out] out_arr 输出整型数组
 * @param[in] max_len 数组最大容量
 * @return 成功返回元素个数, 失败返回负数错误码
 */
mt_err_t device_get_prop_int_array(const struct device *pdev, const char *key, int *out_arr,
				   int max_len)
{
	const struct device_property *prop = device_find_prop(pdev, key);
	if (!prop || !out_arr || max_len <= 0)
		return MINI_ERR_INVAL;

	if (prop->type == DEVICE_PROP_INT_ARRAY && prop->u.int_arr) {
		int count = (int)prop->count;
		if (count > max_len)
			count = max_len;
		for (int i = 0; i < count; i++)
			out_arr[i] = (int)prop->u.int_arr[i];
		return count;
	}
	if (prop->type == DEVICE_PROP_INT) {
		out_arr[0] = (int)prop->u.int_val;
		return 1;
	}
	return MINI_ERR_INVAL;
}

/**
 * @brief 读取字符串设备树属性
 * @param[in] pdev device 指针
 * @param[in] key 属性键名
 * @param[out] val 输出字符串指针 (指向 node 内存储)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_get_prop_str(const struct device *pdev, const char *key, const char **val)
{
	const struct device_property *prop = device_find_prop(pdev, key);
	if (!prop || !val || prop->type != DEVICE_PROP_STR)
		return MINI_ERR_INVAL;
	*val = prop->u.str;
	return MINI_OK;
}

/**
 * @brief 读取布尔型设备树属性 (同 get_prop_int)
 * @param[in] pdev device 指针
 * @param[out] key 属性键名
 * @param[out] val 输出整型布尔值 (0/1)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_get_prop_bool(const struct device *pdev, const char *key, int *val)
{
	return device_get_prop_int(pdev, key, val);
}

/**
 * @brief 获取设备 reg 描述符
 * @param[in] pdev device 指针
 * @param[out] idx reg 索引
 * @param[out] out 输出 reg 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_get_reg(const struct device *pdev, int idx, const struct device_reg **out)
{
	if (!pdev || !pdev->node || !out)
		return MINI_ERR_INVAL;
	if (idx < 0 || idx >= (int)pdev->node->reg_count)
		return MINI_ERR_INVAL;
	if (!pdev->node->regs)
		return MINI_ERR_INVAL;
	*out = &pdev->node->regs[idx];
	return MINI_OK;
}

/**
 * @brief 获取设备 irq 描述符
 * @param[in] pdev device 指针
 * @param[out] idx irq 索引
 * @param[out] out 输出 irq 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_get_irq(const struct device *pdev, int idx, const struct device_irq **out)
{
	if (!pdev || !pdev->node || !out)
		return MINI_ERR_INVAL;
	if (idx < 0 || idx >= (int)pdev->node->irq_count)
		return MINI_ERR_INVAL;
	if (!pdev->node->irqs)
		return MINI_ERR_INVAL;
	*out = &pdev->node->irqs[idx];
	return MINI_OK;
}

/**
 * @brief 获取 device 名称
 * @param[in] pdev device 指针
 * @return 名称字符串, pdev 无效返回 NULL
 */
const char *device_get_name(const struct device *pdev)
{
	if (IS_ERR_OR_NULL(pdev) || !pdev->node)
		return NULL;
	return pdev->node->name;
}

/**
 * @brief 获取 device compatible 字符串
 * @param[in] pdev device 指针
 * @return compatible 字符串, pdev 无效返回 NULL
 */
const char *device_get_compatible(const struct device *pdev)
{
	if (IS_ERR_OR_NULL(pdev) || !pdev->node)
		return NULL;
	return pdev->node->compatible;
}

/**
 * @brief 获取 device 当前状态
 * @param pdev device 指针
 * @return 设备状态枚举, pdev 无效返回 DEVICE_STATUS_DISABLED
 */
enum device_status device_get_status(const struct device *pdev)
{
	if (IS_ERR_OR_NULL(pdev))
		return DEVICE_STATUS_DISABLED;
	return pdev->status;
}

/**
 * @brief 获取 device 关键性等级
 * @param pdev device 指针
 * @return 关键性枚举, pdev 无效返回 DEVICE_CRIT_WARNING
 */
enum device_criticality device_get_criticality(const struct device *pdev)
{
	if (IS_ERR_OR_NULL(pdev) || !pdev->node)
		return DEVICE_CRIT_WARNING;
	return (enum device_criticality)pdev->node->criticality;
}

/**
 * @brief 设置 device 状态 (持锁校验状态机迁移)
 * @param[in] pdev device 指针
 * @param[in] status 目标状态
 * @return 成功返回 MINI_OK, 非法迁移返回 MINI_ERR_INVAL
 */
mt_err_t device_set_status(struct device *pdev, enum device_status status)
{
	int ret = MINI_OK;

	if (!pdev)
		return MINI_ERR_INVAL;
#if !(defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT))
	if (pdev->lock && mini_mutex_lock(pdev->lock, MINI_LOCK_TIMEOUT_DEFAULT_MS) != MINI_OK)
		return MINI_ERR_BUSY;
#endif

	if (!device_status_can_transit(pdev->status, status))
		ret = MINI_ERR_INVAL;
	else
		pdev->status = status;

#if !(defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT))
	if (pdev->lock)
		MINI_IGNORE_RESULT(mini_mutex_unlock(pdev->lock));
#endif
	return ret;
}

/**
 * @brief 设置 device 私有数据指针
 * @param[in] pdev device 指针
 * @param[in] priv 私有数据指针
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_INVAL
 */
mt_err_t device_set_priv(struct device *pdev, void *priv)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->priv_data = priv;
	return MINI_OK;
}

/**
 * @brief 获取 device 私有数据指针
 * @param[in] pdev device 指针
 * @return 成功返回 priv 指针, 未设置或非法返回 ERR_PTR
 */
void *device_get_priv(const struct device *pdev)
{
	if (!pdev)
		return ERR_PTR(MINI_ERR_INVAL);
	if (!pdev->priv_data)
		return ERR_PTR(MINI_ERR_NODEV);
	return pdev->priv_data;
}

/* -------------------------------------------------------------------------- */
/* 设备遍历 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 获取第一个 device (按 devtable 顺序)
 * @return 成功返回 device 指针, 无设备返回 ERR_PTR
 */
struct device *device_get_first(void)
{
	if (board_dev_count() <= 0)
		return (struct device *)ERR_PTR(MINI_ERR_NODEV);
	return board_dev_get((device_id_t)0);
}

/**
 * @brief 获取下一个 device (devtable 顺序)
 * @param prev 当前 device 指针
 * @return 成功返回下一 device 指针, 末尾或非法返回 ERR_PTR
 */
struct device *device_get_next(const struct device *prev)
{
	if (!prev)
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	if (IS_ERR(prev))
		return (struct device *)ERR_PTR(MINI_ERR_INVAL);
	for (int index = 0; index < board_dev_count(); index++) {
		if (board_dev_get((device_id_t)index) == prev) {
			int next = index + 1;
			if (next >= board_dev_count())
				return (struct device *)ERR_PTR(MINI_ERR_NODEV);
			return board_dev_get((device_id_t)next);
		}
	}
	return (struct device *)ERR_PTR(MINI_ERR_INVAL);
}

/**
 * @brief 获取已注册 device 数量
 * @return device 数量
 */
int device_get_count(void)
{
	return board_dev_count();
}

/* -------------------------------------------------------------------------- */
/* VFS 转发层 */
/* 所有 VFS 入口在持锁状态下完成状态检查 + ops 调用. */
/* device_open/close/suspend/resume + device_write/read/ioctl 全部 */
/* 在 device_lock(pdev) 保护下执行 check-then-act, 阻断多线程重入. */
/* pdev->lock 使用 mini_mutex_create_static_recursive; 驱动 io_lock 使用默认 plain 锁: */
/* - device_write(st7789) → write_cmd → device_write(spi) 持有不同锁, 安全 */
/* - 驱动内部对 pdev 自身递归加锁, 递归 mutex 放行 */
/* device_ops_unregister() 用于 remove 路径清理 priv_data + ops. */
/* -------------------------------------------------------------------------- */
/**
 * @brief 打开 device (持锁, PROBED→RUNNING)
 * @param[in] pdev device 指针
 * @param[in] flags 打开标志 (DEV_O_*, 0 = 读写+阻塞)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_open(struct device *pdev, uint32_t flags)
{
	if (!pdev || (flags & ~DEV_O_MASK) != 0u)
		return MINI_ERR_INVAL;
	HAL_ASSERT_NOT_ISR();

	if (device_lock(pdev) != MINI_OK)
		return MINI_ERR_BUSY;
	if (!pdev->ops) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}
	if (pdev->status == DEVICE_STATUS_RUNNING) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_OK;
	}
	if (pdev->status != DEVICE_STATUS_PROBED) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}

	int ret = MINI_OK;
	if (pdev->ops->open)
		ret = pdev->ops->open(pdev, flags);
	else if (pdev->ops->init)
		ret = pdev->ops->init(pdev);
	if (ret == MINI_OK)
		MINI_IGNORE_RESULT(device_set_status(pdev, DEVICE_STATUS_RUNNING));
	MINI_IGNORE_RESULT(device_unlock(pdev));
	return ret;
}

/**
 * @brief 关闭 device (持锁, RUNNING/SUSPENDED→PROBED)
 * @param[in] pdev device 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_close(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	HAL_ASSERT_NOT_ISR();
	if (device_lock(pdev) != MINI_OK)
		return MINI_ERR_BUSY;
	if (!pdev->ops) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}
	if (pdev->status != DEVICE_STATUS_RUNNING && pdev->status != DEVICE_STATUS_SUSPENDED) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}

	int ret = pdev->ops->close ? pdev->ops->close(pdev) : MINI_OK;
	if (ret == MINI_OK)
		MINI_IGNORE_RESULT(device_set_status(pdev, DEVICE_STATUS_PROBED));
	MINI_IGNORE_RESULT(device_unlock(pdev));
	return ret;
}

/**
 * @brief 写 device (持锁, 需 RUNNING 且 ops->write)
 * @param[in] pdev device 指针
 * @param[in] buf 数据缓冲
 * @param[in] len 字节数
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK 或驱动返回值, 失败返回负数错误码
 */
mt_err_t device_write(struct device *pdev, const void *buf, size_t len, uint32_t timeout_ms)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	HAL_ASSERT_NOT_ISR();
	if (device_lock(pdev) != MINI_OK)
		return MINI_ERR_BUSY;
	if (!pdev->ops || !pdev->ops->write || pdev->status != DEVICE_STATUS_RUNNING) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}
	int ret = pdev->ops->write(pdev, buf, len, timeout_ms);
	MINI_IGNORE_RESULT(device_unlock(pdev));
	return ret;
}

/**
 * @brief 读 device (持锁, 需 RUNNING 且 ops->read)
 * @param[in] pdev device 指针
 * @param[out] buf 数据缓冲
 * @param[out] len 字节数
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回已读字节数或 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_read(struct device *pdev, void *buf, size_t len, uint32_t timeout_ms)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	HAL_ASSERT_NOT_ISR();
	if (device_lock(pdev) != MINI_OK)
		return MINI_ERR_BUSY;
	if (!pdev->ops || !pdev->ops->read || pdev->status != DEVICE_STATUS_RUNNING) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}
	int ret = pdev->ops->read(pdev, buf, len, timeout_ms);
	MINI_IGNORE_RESULT(device_unlock(pdev));
	return ret;
}

/**
 * @brief ioctl 控制 device (持锁, 需 RUNNING 且 ops->ioctl)
 * @param[in] pdev device 指针
 * @param[in] cmd 控制命令
 * @param[in] arg 命令参数指针
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (毫秒)
 * @return 成功返回 MINI_OK 或驱动返回值, 失败返回负数错误码
 */
mt_err_t device_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len, uint32_t timeout_ms)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	HAL_ASSERT_NOT_ISR();
	if (device_lock(pdev) != MINI_OK)
		return MINI_ERR_BUSY;
	if (!pdev->ops || !pdev->ops->ioctl || pdev->status != DEVICE_STATUS_RUNNING) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}
	int ret = pdev->ops->ioctl(pdev, cmd, arg, arg_len, timeout_ms);
	MINI_IGNORE_RESULT(device_unlock(pdev));
	return ret;
}

/**
 * @brief 挂起 device (RUNNING→SUSPENDED)
 * @param[in] pdev device 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_suspend(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	HAL_ASSERT_NOT_ISR();

	if (device_lock(pdev) != MINI_OK)
		return MINI_ERR_BUSY;
	if (pdev->status != DEVICE_STATUS_RUNNING) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}

	int ret = MINI_OK;
	if (pdev->ops && pdev->ops->suspend) {
		ret = pdev->ops->suspend(pdev);
		if (ret != MINI_OK) {
			MINI_IGNORE_RESULT(device_unlock(pdev));
			return ret;
		}
	}
	MINI_IGNORE_RESULT(device_set_status(pdev, DEVICE_STATUS_SUSPENDED));
	MINI_IGNORE_RESULT(device_unlock(pdev));
	return MINI_OK;
}

/**
 * @brief 恢复 device (SUSPENDED→RUNNING)
 * @param[in] pdev device 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_resume(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	HAL_ASSERT_NOT_ISR();

	if (device_lock(pdev) != MINI_OK)
		return MINI_ERR_BUSY;
	if (pdev->status != DEVICE_STATUS_SUSPENDED) {
		MINI_IGNORE_RESULT(device_unlock(pdev));
		return MINI_ERR_IO;
	}

	int ret = MINI_OK;
	if (pdev->ops && pdev->ops->resume) {
		ret = pdev->ops->resume(pdev);
		if (ret != MINI_OK) {
			MINI_IGNORE_RESULT(device_unlock(pdev));
			return ret;
		}
	}
	MINI_IGNORE_RESULT(device_set_status(pdev, DEVICE_STATUS_RUNNING));
	MINI_IGNORE_RESULT(device_unlock(pdev));
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 设备锁（probe 成功后按紧凑槽位动态创建，运行期仅有限时加锁） */
/* -------------------------------------------------------------------------- */
/**
 * @brief 为设备动态创建运行时递归互斥锁 (仅 status=okay 且有驱动的节点)
 * @param[in] pdev device 指针
 * @return MINI_OK 已创建/已存在; MINI_ERR_INVAL 平台/无驱动节点; MINI_ERR_NOMEM 创建失败
 * @note 仅在驱动 probe 成功的单线程 Phase 2 调用, 无并发竞争; 幂等。
 */
mt_err_t device_lock_bind(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	if (pdev < devices || pdev >= &devices[DEV_ID_COUNT])
		return MINI_ERR_INVAL;

	device_id_t id	 = (device_id_t)(pdev - devices);
	int	    slot = board_dev_lock_slot(id);
	if (slot < 0 || slot >= (int)(BOARD_DEV_LOCK_COUNT))
		return MINI_ERR_INVAL; /* 平台容器 / 无驱动 / disabled / direct 节点无需锁 */

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT)
	/* 单核协同裸机不存在线程抢占, 省去 per-device mutex 存储与指针开销 */
	return MINI_OK;
#else
	if (pdev->lock)
		return MINI_OK;
	/* pdev->lock 必须递归: device_open 持锁后会调 device_set_status 再锁一次 */
	mini_mutex_t *lock = NULL;
	if (mini_mutex_create_static_recursive(&lock, device_lock_storage[slot],
					       sizeof(device_lock_storage[slot])) != MINI_OK)
		return MINI_ERR_NOMEM;
	pdev->lock = lock;
	return MINI_OK;
#endif
}

/**
 * @brief 获取 device 递归互斥锁
 * @param[in] pdev device 指针
 * @return 成功返回 MINI_OK, 失败返回 MINI_ERR_BUSY 或 MINI_ERR_INVAL
 */
mt_err_t device_lock(struct device *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT)
	return MINI_OK;
#else
	if (!pdev->lock)
		return MINI_ERR_BUSY;
	return mini_mutex_lock(pdev->lock, MINI_LOCK_TIMEOUT_DEFAULT_MS) == MINI_OK ? MINI_OK
										    : MINI_ERR_BUSY;
#endif
}

/**
 * @brief 释放 device 递归互斥锁
 * @param[in] pdev device 指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t device_unlock(struct device *pdev)
{
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_PREEMPT)
	if (!pdev)
		return MINI_ERR_INVAL;
	return MINI_OK;
#else
	if (!pdev || !pdev->lock)
		return MINI_ERR_INVAL;
	return mini_mutex_unlock(pdev->lock) == MINI_OK ? MINI_OK : MINI_ERR_IO;
#endif
}

mt_err_t device_read_int_props(const struct device		 *pdev,
			       const struct device_int_prop_desc *descs, size_t count,
			       void *dst_struct)
{
	if (!pdev || !descs || !dst_struct)
		return MINI_ERR_INVAL;

	uint8_t *base = (uint8_t *)dst_struct;
	for (size_t i = 0U; i < count; i++) {
		int	 val = 0;
		mt_err_t err = device_get_prop_int(pdev, descs[i].name, &val);
		if (err != MINI_OK) {
			if (descs[i].required)
				return MINI_ERR_INVAL;
			continue;
		}
		void *dst = base + descs[i].offset;
		if (descs[i].size == 1U) {
			*(uint8_t *)dst = (uint8_t)val;
		} else if (descs[i].size == 2U) {
			*(uint16_t *)dst = (uint16_t)val;
		} else {
			*(uint32_t *)dst = (uint32_t)val;
		}
	}
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 驱动卸载清理：状态锁定 → 广播 → 持锁斩断 */
/* 必须在持有 pdev->lock 的前提下置空 ops, */
/* 阻断 TOCTOU 竞态 (Thread A 在 device_read 中已通过 status 检查, */
/* Thread B 同时卸载置空 ops → NULL 解引用 → HardFault). */
/* 1. 获取 pdev->lock, 阻断所有正在进行的 VFS 操作 */
/* 2. 标记 REMOVED, 阻断新 I/O 重入 */
/* 3. 广播 DeviceRemoved 事件, 通知 UI/异步任务立即释引用 */
/* 4. 持锁置空 priv_data 与 ops */
/* 5. 释放锁 */
/* -------------------------------------------------------------------------- */
/**
 * @brief 卸载驱动: 标记 REMOVED、广播事件、持锁清空 ops/priv
 * @param[in] pdev device 指针
 */
void device_ops_unregister(struct device *pdev)
{
	if (!pdev)
		return;

	if (device_lock(pdev) != MINI_OK)
		return;

	MINI_IGNORE_RESULT(device_set_status(pdev, DEVICE_STATUS_REMOVED));

	MINI_IGNORE_RESULT(device_unlock(pdev));

#ifdef CONFIG_EVENT_BUS
	MINI_IGNORE_RESULT(event_bus_post(EVENT_SYS_DEVICE_REMOVED, (uintptr_t)pdev));
#endif

	if (device_lock(pdev) != MINI_OK)
		return;

	MINI_IGNORE_RESULT(device_set_priv(pdev, NULL));
	pdev->ops = NULL;

	MINI_IGNORE_RESULT(device_unlock(pdev));
}

/**
 * @brief 获取 device 关联的生命周期状态机
 * @param pdev device 指针
 * @return 成功返回 dev_lifecycle 指针, 非法返回 ERR_PTR
 */
struct dev_lifecycle *device_lc(struct device *pdev)
{
	if (!pdev)
		return (struct dev_lifecycle *)ERR_PTR(MINI_ERR_INVAL);
	return &pdev->lc;
}

/**
 * @brief 初始化并绑定 device 生命周期状态机
 * @param[in] pdev device 指针
 */
void device_lc_bind(struct device *pdev)
{
	if (pdev)
		dev_lc_init(&pdev->lc);
}

void *device_pool_claim(struct device *pdev, const char *magic, struct mini_slot *ctrl,
			void *pool_base, size_t elem_size, int *out_idx)
{
	if (!pdev || !ctrl || !pool_base || elem_size == 0U)
		return NULL;
	if (magic != NULL)
		pdev->magic = magic;

	int idx = mini_slot_claim(ctrl);
	if (idx < 0)
		return NULL;

	void *elem = (uint8_t *)pool_base + ((size_t)idx * elem_size);
	memset(elem, 0, elem_size);
	if (out_idx != NULL)
		*out_idx = idx;
	return elem;
}

mt_err_t device_pool_remove(struct device *pdev, struct mini_slot *ctrl, void *pool_base,
			    size_t elem_size, int pool_idx,
			    mt_err_t (*hw_deinit)(struct device *pdev, void *priv))
{
	struct dev_lifecycle *lc;
	void		     *elem;
	mt_err_t	      ret;

	if (!pdev || !ctrl || !pool_base || elem_size == 0U || pool_idx < 0)
		return MINI_ERR_INVAL;

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	elem = (uint8_t *)pool_base + ((size_t)pool_idx * elem_size);

	dev_lc_remove_start(lc);
	device_ops_unregister(pdev);

	if (dev_lc_remove_drain(lc, MINI_WAIT_FOREVER) != MINI_OK) {
		dev_lc_remove_finish(lc);
		return MINI_ERR_IO;
	}

	if (hw_deinit != NULL) {
		ret = hw_deinit(pdev, elem);
		if (ret != MINI_OK) {
			dev_lc_remove_finish(lc);
			return ret;
		}
	}

	memset(elem, 0, elem_size);
	MINI_IGNORE_RESULT(mini_slot_release(ctrl, pool_idx));

	dev_lc_remove_finish(lc);
	return MINI_OK;
}
