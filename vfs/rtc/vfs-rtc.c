/**
 * @file vfs-rtc.c
 * @author H-000-H
 * @brief RTC VFS 实现 — open/close 引用计数 + ioctl 时间/闹钟/唤醒派发
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-rtc.h"

#include "board_define_rtc.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"

/* 池大小宏见 board_define_rtc.h (数量由 DTS 节点数自动生成) */

struct vfs_rtc_priv {
	struct file_operations ops;	 /**< VFS 操作表 */
	struct hal_rtc_dev     rtc;	 /**< HAL RTC 设备 */
	int		       pool_idx; /**< 池索引 */
};

static struct vfs_rtc_priv   pool[RTC_VFS_POOL] MINI_ALIGNED(4);
static uint8_t		     used[RTC_VFS_POOL] MINI_ALIGNED(4);
static mini_slot_t pool_ctrl MINI_ALIGNED(4);
static const char *const     tag = "vfs_rtc";

/**
 * @brief RTC VFS 私有数据池启动初始化
 */
mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void vfs_rtc_pool_boot(void)
{
	MINI_IGNORE_RESULT(mini_slot_init(&pool_ctrl, used, RTC_VFS_POOL));
}

/**
 * @brief RTC 设备打开: 引用计数, 首次打开时调用 hal_rtc_open
 * @param[in] pdev 设备对象指针
 * @param[in] arg 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_rtc_open(struct device *pdev, uint32_t flags)
{
	struct vfs_rtc_priv  *priv;
	struct dev_lifecycle *lc;
	int		      first, ret;

	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct vfs_rtc_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;
	ret = MINI_OK;
	if (first == 1) {
		ret = hal_rtc_open(&priv->rtc);
		if (ret != MINI_OK)
			dev_lc_open_abort(lc);
	}
	if (ret == MINI_OK)
		dev_lc_open_end(lc);
	return ret;
}

/**
 * @brief RTC 设备关闭: 引用计数, 末次关闭时调用 hal_rtc_close
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_rtc_close(struct device *pdev)
{
	struct vfs_rtc_priv  *priv;
	struct dev_lifecycle *lc;
	int		      last;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct vfs_rtc_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;
	if (last == 1)
		MINI_IGNORE_RESULT(hal_rtc_close(&priv->rtc));
	dev_lc_close_end(lc);
	return MINI_OK;
}

/**
 * @brief RTC 命令: 设置当前时间
 * @param[in] priv RTC 私有数据指针
 * @param[in] arg rtc_time_arg 参数指针
 * @param[in] arg_len 参数长度
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t rtc_cmd_set_time(struct vfs_rtc_priv *priv, void *arg, size_t arg_len, uint32_t to)
{
	const struct rtc_time_arg *time_arg = (const struct rtc_time_arg *)arg;
	MINI_IGNORE_RESULT(to);
	if (!time_arg || arg_len < sizeof(*time_arg))
		return MINI_ERR_INVAL;
	return hal_rtc_set_time(&priv->rtc, &time_arg->time);
}

/**
 * @brief RTC 命令: 读取当前时间
 * @param[in] priv RTC 私有数据指针
 * @param[in] arg rtc_time_arg 输出参数指针
 * @param[in] arg_len 参数长度
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t rtc_cmd_get_time(struct vfs_rtc_priv *priv, void *arg, size_t arg_len, uint32_t to)
{
	struct rtc_time_arg *time_arg = (struct rtc_time_arg *)arg;
	MINI_IGNORE_RESULT(to);
	if (!time_arg || arg_len < sizeof(*time_arg))
		return MINI_ERR_INVAL;
	return hal_rtc_get_time(&priv->rtc, &time_arg->time);
}

/**
 * @brief RTC 命令: 设置闹钟 (回调固定为 NULL)
 * @param[in] priv RTC 私有数据指针
 * @param[in] arg rtc_time_arg 参数指针
 * @param[in] arg_len 参数长度
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t rtc_cmd_set_alarm(struct vfs_rtc_priv *priv, void *arg, size_t arg_len, uint32_t to)
{
	const struct rtc_time_arg *time_arg = (const struct rtc_time_arg *)arg;
	MINI_IGNORE_RESULT(to);
	if (!time_arg || arg_len < sizeof(*time_arg))
		return MINI_ERR_INVAL;
	return hal_rtc_set_alarm(&priv->rtc, &time_arg->time, priv->rtc.alarm_cb,
				 priv->rtc.alarm_user);
}

/**
 * @brief RTC 命令: 取消闹钟
 * @param[in] priv RTC 私有数据指针
 * @param[in] arg 未使用
 * @param[in] arg_len 未使用
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t rtc_cmd_cancel_alarm(struct vfs_rtc_priv *priv, void *arg, size_t arg_len,
				     uint32_t to)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	MINI_IGNORE_RESULT(to);
	return hal_rtc_cancel_alarm(&priv->rtc);
}

/**
 * @brief RTC 命令: 设置唤醒定时器
 * @param[in] priv RTC 私有数据指针
 * @param[in] arg rtc_wakeup_arg 参数指针
 * @param[in] arg_len 参数长度
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t rtc_cmd_set_wakeup(struct vfs_rtc_priv *priv, void *arg, size_t arg_len,
				   uint32_t to)
{
	const struct rtc_wakeup_arg *time_arg = (const struct rtc_wakeup_arg *)arg;
	MINI_IGNORE_RESULT(to);
	if (!time_arg || arg_len < sizeof(*time_arg))
		return MINI_ERR_INVAL;
	return hal_rtc_set_wakeup_timer(&priv->rtc, time_arg->seconds);
}

/**
 * @brief RTC 命令: 取消唤醒定时器
 * @param[in] priv RTC 私有数据指针
 * @param[in] arg 未使用
 * @param[in] arg_len 未使用
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t rtc_cmd_cancel_wakeup(struct vfs_rtc_priv *priv, void *arg, size_t arg_len,
				      uint32_t to)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	MINI_IGNORE_RESULT(to);
	return hal_rtc_cancel_wakeup_timer(&priv->rtc);
}

/**
 * @brief RTC 命令: 全局强制停止 RTC 硬件 (不依赖 priv 实例)
 * @param[in] priv 未使用
 * @param[in] arg 未使用
 * @param[in] arg_len 未使用
 * @param[in] to 未使用
 * @return 成功返回 MINI_OK
 */
static mt_err_t rtc_cmd_force_stop(struct vfs_rtc_priv *priv, void *arg, size_t arg_len,
				   uint32_t to)
{
	MINI_IGNORE_RESULT(priv);
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	MINI_IGNORE_RESULT(to);
	MINI_IGNORE_RESULT(hal_rtc_force_stop());
	return MINI_OK;
}

static mt_err_t rtc_cmd_set_alarm_cb(struct vfs_rtc_priv *priv, void *arg, size_t arg_len,
				     uint32_t to)
{
	const struct rtc_alarm_cb_arg *cb_arg = (const struct rtc_alarm_cb_arg *)arg;
	MINI_IGNORE_RESULT(to);
	if (!cb_arg || arg_len < sizeof(*cb_arg))
		return MINI_ERR_INVAL;
	priv->rtc.alarm_cb   = cb_arg->cb;
	priv->rtc.alarm_user = cb_arg->user;
	return MINI_OK;
}

static mt_err_t rtc_cmd_irq_enable(struct vfs_rtc_priv *priv, void *arg, size_t arg_len,
				   uint32_t to)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	MINI_IGNORE_RESULT(to);
	return hal_rtc_irq_enable(&priv->rtc, true);
}

static mt_err_t rtc_cmd_irq_disable(struct vfs_rtc_priv *priv, void *arg, size_t arg_len,
				    uint32_t to)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	MINI_IGNORE_RESULT(to);
	return hal_rtc_irq_enable(&priv->rtc, false);
}

struct hal_rtc_dev *vfs_rtc_get_hal_dev(struct device *pdev)
{
	if (!pdev || !pdev->ops)
		return NULL;
	return &container_of(pdev->ops, struct vfs_rtc_priv, ops)->rtc;
}

typedef mt_err_t (*rtc_ioctl_fn)(struct vfs_rtc_priv *, void *, size_t, uint32_t);
static const rtc_ioctl_fn rtc_ioctl[RTC_CMD_COUNT] = {
	[RTC_CMD_SET_TIME - RTC_CMD_BASE - 1]	   = rtc_cmd_set_time,
	[RTC_CMD_GET_TIME - RTC_CMD_BASE - 1]	   = rtc_cmd_get_time,
	[RTC_CMD_SET_ALARM - RTC_CMD_BASE - 1]	   = rtc_cmd_set_alarm,
	[RTC_CMD_CANCEL_ALARM - RTC_CMD_BASE - 1]  = rtc_cmd_cancel_alarm,
	[RTC_CMD_SET_WAKEUP - RTC_CMD_BASE - 1]	   = rtc_cmd_set_wakeup,
	[RTC_CMD_CANCEL_WAKEUP - RTC_CMD_BASE - 1] = rtc_cmd_cancel_wakeup,
	[RTC_CMD_FORCE_STOP - RTC_CMD_BASE - 1]	   = rtc_cmd_force_stop,
	[RTC_CMD_SET_ALARM_CB - RTC_CMD_BASE - 1]  = rtc_cmd_set_alarm_cb,
	[RTC_CMD_IRQ_ENABLE - RTC_CMD_BASE - 1]	   = rtc_cmd_irq_enable,
	[RTC_CMD_IRQ_DISABLE - RTC_CMD_BASE - 1]   = rtc_cmd_irq_disable,
};

/**
 * @brief RTC ioctl 派发入口
 * @param[in] pdev 设备对象指针
 * @param[in] cmd 控制命令
 * @param[in] arg 命令参数指针
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 未使用 (透传给子命令)
 * @return 成功返回 MINI_OK, 未知命令返回 MINI_ERR_INVAL, 失败返回负数错误码
 */
static mt_err_t vfs_rtc_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			      uint32_t timeout_ms)
{
	struct vfs_rtc_priv  *priv;
	struct dev_lifecycle *lc;
	int32_t		      off;
	int		      ret;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;
	priv = container_of(pdev->ops, struct vfs_rtc_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);
	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;
	off = (int32_t)cmd - (int32_t)RTC_CMD_BASE;
	if (off < 1 || off > RTC_CMD_COUNT || !rtc_ioctl[off - 1])
		ret = MINI_ERR_INVAL;
	else
		ret = rtc_ioctl[off - 1](priv, arg, arg_len, timeout_ms);
	dev_lc_io_end(lc);
	return ret;
}

static const struct file_operations rtc_fops = {
	.open  = vfs_rtc_open,
	.close = vfs_rtc_close,
	.ioctl = vfs_rtc_ioctl,
};

/**
 * @brief 解析 RTC DTS 属性, 填入 hal_rtc_config
 * @param[in] pdev 设备对象指针
 * @param[in] cfg 输出的 RTC 配置结构指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_rtc_parse_dts(struct device *pdev, struct hal_rtc_config *cfg)
{
	static const struct device_int_prop_desc rtc_props[] = {
		{ "hw-instance", offsetof(struct hal_rtc_config, rtc),
		  sizeof(((struct hal_rtc_config *)0)->rtc), 1U },
		{ "clk-source", offsetof(struct hal_rtc_config, clk_source),
		  sizeof(((struct hal_rtc_config *)0)->clk_source), 0U },
		{ "async-prediv", offsetof(struct hal_rtc_config, async_prediv),
		  sizeof(((struct hal_rtc_config *)0)->async_prediv), 0U },
		{ "sync-prediv", offsetof(struct hal_rtc_config, sync_prediv),
		  sizeof(((struct hal_rtc_config *)0)->sync_prediv), 0U },
		{ "format-24h", offsetof(struct hal_rtc_config, format_24h),
		  sizeof(((struct hal_rtc_config *)0)->format_24h), 0U },
		{ "irqn", offsetof(struct hal_rtc_config, irqn),
		  sizeof(((struct hal_rtc_config *)0)->irqn), 0U },
	};
	mini_mem_set(cfg, 0, sizeof(*cfg));
	cfg->format_24h = 1U;
	cfg->irqn	= -1;
	return device_read_int_props(pdev, rtc_props, sizeof(rtc_props) / sizeof(rtc_props[0]),
				     cfg);
}

/**
 * @brief RTC 设备探测: 解析 DTS, hal_rtc_init, 注册 fops
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_rtc_probe(struct device *pdev)
{
	struct vfs_rtc_priv *priv;
	int		     idx, ret;

	priv = (struct vfs_rtc_priv *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(rtc),
						       &pool_ctrl, pool, sizeof(pool[0]), &idx);
	if (!priv)
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	priv->pool_idx = idx;
	ret	       = vfs_rtc_parse_dts(pdev, &priv->rtc.cfg);
	if (ret != MINI_OK)
		goto err;
	ret = hal_rtc_init(&priv->rtc, &priv->rtc.cfg);
	if (ret != MINI_OK)
		goto err;
	priv->ops = rtc_fops;
	pdev->ops = &priv->ops;
	device_lc_bind(pdev);
	if (device_set_priv(pdev, priv) != MINI_OK) {
		ret = MINI_ERR_IO;
		goto err_hal;
	}
	MT_LOG_INFO(tag, "probe OK: %s", device_get_name(pdev));
	return MINI_OK;
err_hal:
	MINI_IGNORE_RESULT(hal_rtc_deinit(&priv->rtc));
err:
	MINI_IGNORE_RESULT(mini_slot_release(&pool_ctrl, idx));
	return ret;
}

/**
 * @brief RTC 设备移除: remove_start → 排空 IO → hal_rtc_deinit → 释放私有池
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_rtc_deinit_cb(struct device *pdev, void *ctx)
{
	struct vfs_rtc_priv *priv = (struct vfs_rtc_priv *)ctx;
	(void)pdev;

	MINI_IGNORE_RESULT(hal_rtc_deinit(&priv->rtc));
	return MINI_OK;
}

MINI_WEAK mt_err_t vfs_rtc_remove(struct device *pdev)
{
	struct vfs_rtc_priv *priv;

	if (!pdev)
		return MINI_ERR_INVAL;
	priv = (struct vfs_rtc_priv *)device_get_priv(pdev);
	if (IS_ERR(priv))
		return PTR_ERR(priv);
	return device_pool_remove(pdev, &pool_ctrl, pool, sizeof(struct vfs_rtc_priv),
				  priv->pool_idx, vfs_rtc_deinit_cb);
}

DRIVER_REGISTER_WEAK(vfs_rtc, "mt-rtc", vfs_rtc_probe, vfs_rtc_remove)
