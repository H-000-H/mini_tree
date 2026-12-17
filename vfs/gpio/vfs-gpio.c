/**
 * @file vfs-gpio.c
 * @author H-000-H
 * @brief GPIO VFS 实现 — open/close 引用计数 + ioctl 电平读写/翻转
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-gpio.h"

#include "board_config.h"
#include "board_define_gpio.h"
#include "compiler_compat.h"
#include "dev_lifecycle.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "hal_gpio.h"
#include "mini_slot.h"
#include "status.h"
#include "system_log.h"
#include <stdint.h>

/* 池大小宏见 board_define_gpio.h (数量由 DTS 节点数自动生成) */
static const char *const tag = "vfs-gpio";

struct vfs_gpio_priv {
	struct file_operations ops;	      /**< VFS 操作表 */
	hal_gpio_dev_t	       obj;	      /**< HAL GPIO 设备对象 */
	int		       default_level; /**< 默认电平 */
	int		       pool_idx;      /**< 池索引 */
};

static struct vfs_gpio_priv	       gpio_priv_pool[VFS_GPIO_PIN_COUNT] MINI_ALIGNED(4);
static uint8_t			       gpio_priv_used[VFS_GPIO_PIN_COUNT] MINI_ALIGNED(4);
static mini_slot_t gpio_priv_pool_ctrl MINI_ALIGNED(4);

/**
 * @brief GPIO VFS 私有数据池启动初始化
 */
mini_pre_execution(MINI_PRE_EXEC_PRIO_DRIVER_POOL) static void gpio_priv_pool_boot_init(void)
{
	MINI_IGNORE_RESULT(
		mini_slot_init(&gpio_priv_pool_ctrl, gpio_priv_used, VFS_GPIO_PIN_COUNT));
}

/**
 * @brief GPIO 设备打开操作 (引用计数, 首次打开时调用 HAL 初始化)
 * @param[in] pdev 设备对象指针
 * @param[in] arg 打开参数 (未使用)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_gpio_open(struct device *pdev, uint32_t flags)
{
	struct vfs_gpio_priv *priv;
	struct dev_lifecycle *lc;
	int		      first;
	int		      ret;

	MINI_IGNORE_RESULT(flags);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_gpio_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	first = dev_lc_open_begin(lc);
	if (first < 0)
		return first;

	if (first == 1) {
		/* probe 时已认领该对象；末次 close 的 hal_gpio_deinit 会清 is_used。
		 * VFS 仍是对象持有者，重开前先重新认领，否则 init 会以“未使用”拒绝。 */
		priv->obj.is_used = true;
		ret = hal_gpio_init(&priv->obj);
		if (ret != MINI_OK) {
			dev_lc_open_abort(lc);
			return ret;
		}
		if (priv->default_level != 0) {
			ret = hal_gpio_fast_set_level(&priv->obj, priv->default_level);
			if (ret != MINI_OK) {
				MINI_IGNORE_RESULT(hal_gpio_deinit(&priv->obj));
				dev_lc_open_abort(lc);
				return ret;
			}
		}
	}

	dev_lc_open_end(lc);
	return MINI_OK;
}

/**
 * @brief GPIO 设备关闭操作 (引用计数, 末次关闭时调用 HAL 反初始化)
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_gpio_close(struct device *pdev)
{
	struct vfs_gpio_priv *priv;
	struct dev_lifecycle *lc;
	int		      last;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_gpio_priv, ops);
	lc   = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	last = dev_lc_close_begin(lc);
	if (last < 0)
		return last;

	if (last) {
		MINI_IGNORE_RESULT(hal_gpio_deinit(&priv->obj));
	}

	dev_lc_close_end(lc);
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* ioctl 命令处理函数 — 每个函数封装一个 HAL 调用 */
/* -------------------------------------------------------------------------- */
typedef mt_err_t (*gpio_cmd_handler_t)(struct vfs_gpio_priv *priv, void *arg, size_t arg_len);

typedef struct {
	gpio_cmd_handler_t handler;
} gpio_ioctl_map_t;

/**
 * @brief GPIO 命令处理: 翻转电平
 * @param[in] priv GPIO VFS 私有数据指针
 * @param[in] arg 命令参数指针 (vfs_gpio_arg)
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t gpio_cmd_toggle(struct vfs_gpio_priv *priv, void *arg, size_t arg_len)
{
	const struct vfs_gpio_arg *vfs_arg = (const struct vfs_gpio_arg *)arg;
	if (!vfs_arg || arg_len < sizeof(*vfs_arg))
		return MINI_ERR_INVAL;
	return hal_gpio_fast_toggle(&priv->obj);
}

/**
 * @brief GPIO 命令处理: 设置电平
 * @param[in] priv GPIO VFS 私有数据指针
 * @param[in] arg 命令参数指针 (vfs_gpio_arg)
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t gpio_cmd_set_level(struct vfs_gpio_priv *priv, void *arg, size_t arg_len)
{
	struct vfs_gpio_arg *vfs_arg = (struct vfs_gpio_arg *)arg;
	if (!vfs_arg || arg_len < sizeof(*vfs_arg))
		return MINI_ERR_INVAL;
	vfs_arg->obj = &priv->obj;
	return hal_gpio_fast_set_level(&priv->obj, vfs_arg->level);
}

/**
 * @brief GPIO 命令处理: 获取电平 (回写 obj 供快路径复用)
 * @param[in] priv GPIO VFS 私有数据指针
 * @param[in] arg 命令参数指针 (vfs_gpio_arg, 输出 level 与 obj)
 * @param[in] arg_len 参数长度
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t gpio_cmd_get_level(struct vfs_gpio_priv *priv, void *arg, size_t arg_len)
{
	struct vfs_gpio_arg *vfs_arg = (struct vfs_gpio_arg *)arg;
	if (!vfs_arg || arg_len < sizeof(*vfs_arg))
		return MINI_ERR_INVAL;
	vfs_arg->obj = &priv->obj;
	return hal_gpio_fast_get_level(&priv->obj, &vfs_arg->level);
}

static mt_err_t gpio_cmd_set_irq_cb(struct vfs_gpio_priv *priv, void *arg, size_t arg_len)
{
	const struct vfs_gpio_irq_cb_arg *cb_arg = (const struct vfs_gpio_irq_cb_arg *)arg;
	if (!cb_arg || arg_len < sizeof(*cb_arg))
		return MINI_ERR_INVAL;
	return hal_gpio_set_irq_callback(&priv->obj, cb_arg->cb, cb_arg->user);
}

static mt_err_t gpio_cmd_irq_enable(struct vfs_gpio_priv *priv, void *arg, size_t arg_len)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	return hal_gpio_irq_enable(&priv->obj, true);
}

static mt_err_t gpio_cmd_irq_disable(struct vfs_gpio_priv *priv, void *arg, size_t arg_len)
{
	MINI_IGNORE_RESULT(arg);
	MINI_IGNORE_RESULT(arg_len);
	return hal_gpio_irq_enable(&priv->obj, false);
}

hal_gpio_dev_t *vfs_gpio_get_hal_dev(struct device *pdev)
{
	if (!pdev || !pdev->ops)
		return NULL;
	return &container_of(pdev->ops, struct vfs_gpio_priv, ops)->obj;
}

/* -------------------------------------------------------------------------- */
/* ioctl 命令映射表 — index = (cmd - GPIO_CMD_BASE - 1), 与 GPIO_CMD_* 一一对应 */
/* -------------------------------------------------------------------------- */
static const gpio_ioctl_map_t gpio_ioctl_map[GPIO_CMD_COUNT] = {
	[GPIO_CMD_TOGGLE - GPIO_CMD_BASE - 1]	   = { gpio_cmd_toggle },
	[GPIO_CMD_SET_LEVEL - GPIO_CMD_BASE - 1]   = { gpio_cmd_set_level },
	[GPIO_CMD_GET_LEVEL - GPIO_CMD_BASE - 1]   = { gpio_cmd_get_level },
	[GPIO_CMD_SET_IRQ_CB - GPIO_CMD_BASE - 1]  = { gpio_cmd_set_irq_cb },
	[GPIO_CMD_IRQ_ENABLE - GPIO_CMD_BASE - 1]  = { gpio_cmd_irq_enable },
	[GPIO_CMD_IRQ_DISABLE - GPIO_CMD_BASE - 1] = { gpio_cmd_irq_disable },
};

/**
 * @brief GPIO 设备 ioctl 控制 (命令映射表 O(1) 派发)
 * @param[in] pdev 设备对象指针
 * @param[in] cmd 控制命令 (GPIO_CMD_*)
 * @param[in] arg 命令参数指针
 * @param[in] arg_len 参数长度
 * @param[in] timeout_ms 超时 (未使用)
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
static mt_err_t vfs_gpio_ioctl(struct device *pdev, int cmd, void *arg, size_t arg_len,
			       uint32_t timeout_ms)
{
	struct vfs_gpio_priv *priv;
	struct dev_lifecycle *lc;
	gpio_cmd_handler_t    handler = NULL;
	int		      ret;
	int32_t		      offset;
	uint8_t		      index;

	MINI_IGNORE_RESULT(timeout_ms);
	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	lc = device_lc(pdev);
	if (IS_ERR(lc))
		return PTR_ERR(lc);

	ret = dev_lc_io_begin(lc);
	if (ret != MINI_OK)
		return ret;

	priv = container_of(pdev->ops, struct vfs_gpio_priv, ops);

	offset = (int32_t)cmd - (int32_t)GPIO_CMD_BASE;
	if (offset < 1 || offset > GPIO_CMD_COUNT) {
		dev_lc_io_end(lc);
		return MINI_ERR_INVAL;
	}
	index = (uint8_t)(offset - 1);

	handler = gpio_ioctl_map[index].handler;
	if (handler != NULL)
		ret = handler(priv, arg, arg_len);
	else
		ret = MINI_ERR_INVAL;

	if (ret != MINI_OK && ret != MINI_ERR_INVAL)
		ret = MINI_ERR_IO;

	dev_lc_io_end(lc);
	return ret;
}

static const struct file_operations gpio_fops = {
	.open  = vfs_gpio_open,
	.close = vfs_gpio_close,
	.ioctl = vfs_gpio_ioctl,
};

/**
 * @brief GPIO 设备探测: 申请池槽, 解析 DTS 硬件直投值, 绑定 fops 与生命周期
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_gpio_probe(struct device *pdev)
{
	struct vfs_gpio_priv *priv;
	static const struct device_int_prop_desc gpio_props[] = {
		{ "gpio-port", offsetof(struct vfs_gpio_priv, obj.port),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.port), 1U },
		{ "gpio-pin", offsetof(struct vfs_gpio_priv, obj.pin),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.pin), 1U },
		{ "gpio-clk", offsetof(struct vfs_gpio_priv, obj.clk_bus),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.clk_bus), 1U },
		{ "gpio-mode", offsetof(struct vfs_gpio_priv, obj.cfg.mode),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.mode), 1U },
		{ "gpio-pull", offsetof(struct vfs_gpio_priv, obj.cfg.pull),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.pull), 1U },
		{ "gpio-speed", offsetof(struct vfs_gpio_priv, obj.cfg.speed),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.speed), 0U },
		{ "gpio-otype", offsetof(struct vfs_gpio_priv, obj.cfg.output_type),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.output_type), 0U },
		{ "gpio-af", offsetof(struct vfs_gpio_priv, obj.cfg.af),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.af), 0U },
		{ "gpio-intr", offsetof(struct vfs_gpio_priv, obj.cfg.intr),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.intr), 0U },
		{ "gpio-deinit-mode", offsetof(struct vfs_gpio_priv, obj.cfg.deinit_mode),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.deinit_mode), 0U },
		{ "gpio-deinit-pull", offsetof(struct vfs_gpio_priv, obj.cfg.deinit_pull),
		  sizeof(((struct vfs_gpio_priv *)0)->obj.cfg.deinit_pull), 0U },
		{ "default-level", offsetof(struct vfs_gpio_priv, default_level),
		  sizeof(((struct vfs_gpio_priv *)0)->default_level), 0U },
	};
	int pool_idx;
	int ret;

	priv = (struct vfs_gpio_priv *)device_pool_claim(pdev, MINI_TREE_DEVICE_MAGIC_OF(gpio),
							 &gpio_priv_pool_ctrl, gpio_priv_pool,
							 sizeof(gpio_priv_pool[0]), &pool_idx);
	if (!priv) {
		if (pdev)
			MT_LOG_ERROR(tag, "Failed to claim gpio pool");
		return pdev ? MINI_ERR_NOMEM : MINI_ERR_INVAL;
	}
	priv->pool_idx = pool_idx;

	if (device_read_int_props(pdev, gpio_props, sizeof(gpio_props) / sizeof(gpio_props[0]),
				  priv) != MINI_OK) {
		ret = MINI_ERR_INVAL;
		goto err_pool;
	}
	priv->obj.is_used = true;

	device_lc_bind(pdev);
	priv->ops = gpio_fops;
	pdev->ops = &priv->ops;

	if (device_set_priv(pdev, priv) != MINI_OK) {
		ret = MINI_ERR_IO;
		goto err_unbind;
	}

	/* mode 为 uint32_t: Xtensa 上 uint32_t == unsigned long, %d 会触发 -Wformat */
	MT_LOG_INFO(tag, "probe OK: port=0x%x pin=0x%x clk=0x%x mode=%u",
		    (unsigned)priv->obj.port, (unsigned)priv->obj.pin,
		    (unsigned)priv->obj.clk_bus, (unsigned)priv->obj.cfg.mode);
	return MINI_OK;

/* 回滚 device_lc_bind + pdev->ops (原 err_mutex 因 io_mutex 存在而得名, 现按其实际职责改名) */
err_unbind:
	pdev->ops = NULL;
	dev_lc_reset(device_lc(pdev));
err_pool:
	mini_mem_set(priv, 0, sizeof(*priv));
	MINI_IGNORE_RESULT(mini_slot_release(&gpio_priv_pool_ctrl, pool_idx));
	return ret;
}

/**
 * @brief GPIO 设备移除: 拒新 IO, 等待已有 IO 排空, 释放池槽与互斥锁
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
MINI_WEAK mt_err_t vfs_gpio_remove(struct device *pdev)
{
	struct vfs_gpio_priv *priv;

	if (!pdev || !pdev->ops)
		return MINI_ERR_INVAL;

	priv = container_of(pdev->ops, struct vfs_gpio_priv, ops);
	return device_pool_remove(pdev, &gpio_priv_pool_ctrl, gpio_priv_pool,
				  sizeof(gpio_priv_pool[0]), priv->pool_idx, NULL);
}

DRIVER_REGISTER_WEAK(gpios, "mt-gpios", vfs_gpio_probe, vfs_gpio_remove)