/**
 * @file vfs-iwdg.c
 * @author H-000-H
 * @brief IWDG VFS 实现 — open 启动看门狗, ioctl 喂狗/超时; close 不关硬件
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#define IWDG_VFS_IMPL
#include "vfs-iwdg.h"

#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

struct vfs_iwdg_priv {
	struct file_operations ops;	 /**< VFS 操作表 */
	struct hal_iwdg_dev    iwdg;	 /**< HAL IWDG 设备 */
	int		       pool_idx; /**< 池索引 */
};
static struct vfs_iwdg_priv iwdg_priv;
static uint8_t		    used;
static mini_slot_t	    pool;
static const char	   *tag = "vfs_iwdg";

/**
 * @brief IWDG VFS 私有数据池启动初始化
 */
mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void boot(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&pool, &used, 1));
}

/**
 * @brief IWDG 打开: 引用计数, 首次打开时调用 hal_iwdg_start 启动独立看门狗
 * @param[in] pdev 设备对象指针
 * @param[in] arg 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_iwdg_open(struct device *pdev, uint32_t flags)
{
	struct vfs_iwdg_priv *priv;
	struct dev_lifecycle *lc;
	int		      first, ret;
	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct vfs_iwdg_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;
	ret = MINI_OK;
	if (first == 1) {
		ret = hal_iwdg_start(&priv->iwdg);
		if (ret != MINI_OK)
			dev_lc_open_abort(lc);
	}
	if (ret == MINI_OK)
		dev_lc_open_end(lc);
	return ret;
}

/**
 * @brief IWDG 关闭: 仅递减 lifecycle 引用, 不停止硬件 (IWDG 启动后不可关闭)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_iwdg_close(struct device *pdev)
{
	struct dev_lifecycle *lc;
	int		      last;
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;
	/* IWDG 一旦启动不能真正关闭, 仅释放 lifecycle */
	dev_lc_close_end(lc);
	return MINI_OK;
}

/**
 * @brief IWDG ioctl: 喂狗, 设置/恢复超时
 * @param[in] pdev 设备对象指针
 * @param[in] cmd 控制命令 (IWDG_CMD_*)
 * @param[in] arg 命令参数指针 (IWDG_CMD_SET_TIMEOUT 时为 iwdg_timeout_arg)
 * @param[in] arg_len 参数长度
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 未知命令返回 MINI_ERR_INVAL, 失败返回负数错误码
 */
static mt_err_t vfs_iwdg_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len, uint32_t to)
{
	struct vfs_iwdg_priv *priv;
	struct dev_lifecycle *lc;
	int		      ret;
	MINI_IGNORE_RESULT(to);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct vfs_iwdg_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;
	switch (cmd) {
	case IWDG_CMD_FEED:
		ret = hal_iwdg_feed(&priv->iwdg);
		break;
	case IWDG_CMD_SET_TIMEOUT: {
		const struct iwdg_timeout_arg *timeout_arg = arg;
		ret = (!timeout_arg || arg_len < sizeof(*timeout_arg))
			      ? MINI_ERR_INVAL
			      : hal_iwdg_set_timeout_ms(&priv->iwdg, timeout_arg->timeout_ms);
		break;
	}
	case IWDG_CMD_SET_LONG:
		ret = hal_iwdg_set_long_timeout(&priv->iwdg);
		break;
	case IWDG_CMD_RESTORE:
		ret = hal_iwdg_restore_timeout(&priv->iwdg);
		break;
	default:
		ret = MINI_ERR_INVAL;
		break;
	}
	dev_lc_io_end(lc);
	return ret;
}

static const struct file_operations fops = {
	.open  = vfs_iwdg_open,
	.close = vfs_iwdg_close,
	.ioctl = vfs_iwdg_ioctl,
};

/**
 * @brief IWDG 设备探测: 解析 timeout-ms, hal_iwdg_init, 注册 fops
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_iwdg_probe(struct device *pdev)
{
	struct hal_iwdg_config cfg   = { .timeout_ms = 8000,
					 .prer	     = 0xFFFFFFFFU,
					 .rlr	     = 0xFFFFFFFFU };
	int		       value = 0, idx, ret;
	if (!pdev)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(MINI_TREE_DEVICE_MAGIC_CREATE(iwdg, pdev));

	idx = mini_slot_claim(&pool);
	if (idx < 0)
		return MINI_ERR_NOMEM;
	if ((device_get_prop_int(pdev, "timeout-ms", &value) == MINI_OK) && (value > 0))
		cfg.timeout_ms = (uint32_t)value;
	MINI_MEM_SET(&iwdg_priv, 0, sizeof(iwdg_priv));
	iwdg_priv.pool_idx = idx;
	ret		   = hal_iwdg_init(&iwdg_priv.iwdg, &cfg);
	if (ret != MINI_OK) {
		MINI_IGNORE_RESULT(mini_slot_release(&pool, idx));
		return ret;
	}
	iwdg_priv.ops = fops;
	pdev->ops     = &iwdg_priv.ops;
	device_lc_bind(pdev);
	if (device_set_priv(pdev, &iwdg_priv) != MINI_OK) {
		MINI_IGNORE_RESULT(mini_slot_release(&pool, idx));
		return MINI_ERR_IO;
	}
	MT_LOG_INFO(tag, "probe OK");
	return MINI_OK;
}

/**
 * @brief IWDG 设备移除: 注销 fops 并释放私有池 (不停止硬件, 不做 lifecycle drain)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK
 */
static mt_err_t vfs_iwdg_remove(struct device *pdev)
{
	MINI_IGNORE_RESULT(pdev);
	device_ops_unregister(pdev);
	MINI_IGNORE_RESULT(mini_slot_release(&pool, 0));
	return MINI_OK;
}

DRIVER_REGISTER(vfs_iwdg, "mt-iwdg", vfs_iwdg_probe, vfs_iwdg_remove)
