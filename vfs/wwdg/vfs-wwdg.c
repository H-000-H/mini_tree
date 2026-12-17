/**
 * @file vfs-wwdg.c
 * @author H-000-H
 * @brief WWDG VFS 实现 — open 启动窗口看门狗, ioctl 窗口内喂狗
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-wwdg.h"

#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "status.h"
#include "system_log.h"

struct vfs_wwdg_priv {
	struct file_operations ops;  /**< VFS 操作表 */
	struct hal_wwdg_dev    wwdg; /**< HAL WWDG 设备 */
};
static struct vfs_wwdg_priv wwdg_priv;
static int		    wwdg_priv_used; /**< 单实例私有的占用标记 */
static const char	   *tag = "vfs_wwdg";

/**
 * @brief WWDG 打开: 引用计数, 首次打开时调用 hal_wwdg_start 启动窗口看门狗
 * @param[in] pdev 设备对象指针
 * @param[in] arg 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_wwdg_open(struct device *pdev, uint32_t flags)
{
	struct vfs_wwdg_priv *priv;
	struct dev_lifecycle *lc;
	int		      first, ret;
	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct vfs_wwdg_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;
	ret = MINI_OK;
	if (first == 1) {
		ret = hal_wwdg_start(&priv->wwdg);
		if (ret != MINI_OK)
			dev_lc_open_abort(lc);
	}
	if (ret == MINI_OK)
		dev_lc_open_end(lc);
	return ret;
}

/**
 * @brief WWDG 关闭: 仅递减 lifecycle 引用, 不调用 hal 停止 (硬件可能仍在运行)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_wwdg_close(struct device *pdev)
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
	dev_lc_close_end(lc);
	return MINI_OK;
}

/**
 * @brief WWDG ioctl: 窗口内喂狗 (WWDG_CMD_FEED)
 * @param[in] pdev 设备对象指针
 * @param[in] cmd 控制命令
 * @param[in] arg 未使用
 * @param[in] arg_len 未使用
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 未知命令返回 MINI_ERR_INVAL, 失败返回负数错误码
 */
static mt_err_t vfs_wwdg_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len, uint32_t to)
{
	struct vfs_wwdg_priv *priv;
	struct dev_lifecycle *lc;
	int		      ret;
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	MINI_IGNORE_RESULT(to);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct vfs_wwdg_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;
	if ((uint32_t)cmd == WWDG_CMD_FEED) {
		ret = hal_wwdg_feed(&priv->wwdg);
	} else if ((uint32_t)cmd == WWDG_CMD_SET_EWI_CB) {
		const struct wwdg_ewi_cb_arg *cb_arg = (const struct wwdg_ewi_cb_arg *)arg;
		if (!cb_arg || arg_len < sizeof(*cb_arg))
			ret = MINI_ERR_INVAL;
		else
			ret = hal_wwdg_set_ewi_callback(&priv->wwdg, cb_arg->cb, cb_arg->user);
	} else {
		ret = MINI_ERR_INVAL;
	}
	dev_lc_io_end(lc);
	return ret;
}

struct hal_wwdg_dev *vfs_wwdg_get_hal_dev(struct device *pdev)
{
	if (!pdev || !pdev->ops)
		return NULL;
	return &container_of(pdev->ops, struct vfs_wwdg_priv, ops)->wwdg;
}

static const struct file_operations fops = {
	.open  = vfs_wwdg_open,
	.close = vfs_wwdg_close,
	.ioctl = vfs_wwdg_ioctl,
};

/**
 * @brief WWDG 设备探测: 解析 window/counter/prescaler, hal_wwdg_init, 注册 fops
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_wwdg_probe(struct device *pdev)
{
	struct hal_wwdg_config cfg = {
		.window = 0x50, .counter = 0x7F, .prescaler = 1, .ewi_enable = 0, .irqn = -1, .irq_priority = 0
	};
	int value = 0, ret;
	if (!pdev)
		return MINI_ERR_INVAL;
	if (wwdg_priv_used)
		return MINI_ERR_NOSPC; /* 私有数据只有一份，硬件也只有一个 WWDG */

	MINI_IGNORE_RESULT(MINI_TREE_DEVICE_MAGIC_CREATE(wwdg, pdev));

	static const struct device_int_prop_desc wwdg_props[] = {
		{ "window", offsetof(struct hal_wwdg_config, window),
		  sizeof(((struct hal_wwdg_config *)0)->window), 0U },
		{ "counter", offsetof(struct hal_wwdg_config, counter),
		  sizeof(((struct hal_wwdg_config *)0)->counter), 0U },
		{ "prescaler", offsetof(struct hal_wwdg_config, prescaler),
		  sizeof(((struct hal_wwdg_config *)0)->prescaler), 0U },
		{ "ewi-enable", offsetof(struct hal_wwdg_config, ewi_enable),
		  sizeof(((struct hal_wwdg_config *)0)->ewi_enable), 0U },
		{ "irqn", offsetof(struct hal_wwdg_config, irqn),
		  sizeof(((struct hal_wwdg_config *)0)->irqn), 0U },
		{ "irq-priority", offsetof(struct hal_wwdg_config, irq_priority),
		  sizeof(((struct hal_wwdg_config *)0)->irq_priority), 0U },
	};
	MINI_IGNORE_RESULT(device_read_int_props(
		pdev, wwdg_props, sizeof(wwdg_props) / sizeof(wwdg_props[0]), &cfg));
	mini_mem_set(&wwdg_priv, 0, sizeof(wwdg_priv));
	ret = hal_wwdg_init(&wwdg_priv.wwdg, &cfg);
	if (ret != MINI_OK)
		return ret;
	wwdg_priv.ops = fops;
	pdev->ops     = &wwdg_priv.ops;
	device_lc_bind(pdev);
	if (device_set_priv(pdev, &wwdg_priv) != MINI_OK) {
		device_ops_unregister(pdev);
		return MINI_ERR_IO;
	}
	wwdg_priv_used = 1;
	MT_LOG_INFO(tag, "probe OK");
	return MINI_OK;
}

/**
 * @brief WWDG 设备移除: 注销 fops (不停止硬件, 不做 lifecycle drain)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK
 */
MINI_WEAK mt_err_t vfs_wwdg_remove(struct device *pdev)
{
	device_ops_unregister(pdev);
	wwdg_priv_used = 0;
	return MINI_OK;
}

DRIVER_REGISTER_WEAK(vfs_wwdg, "mt-wwdg", vfs_wwdg_probe, vfs_wwdg_remove)
