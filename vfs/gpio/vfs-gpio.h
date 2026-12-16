/**
 * @file vfs-gpio.h
 * @author H-000-H
 * @brief vfs-gpio 头文件
 * @note GPIO VFS — 通用 IO 口 VFS 层
 * @note 架构位置: [VFS Layer (本文件)] → HAL Layer (无 bus)
 * @note 职责: file_operations + dev_lifecycle + DTS; ioctl 电平读/写/翻转。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef VFS_GPIO_H
#define VFS_GPIO_H

#include "device.h"
#include "hal_gpio.h"
#include "status.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GPIO_CMD_BASE MINI_MAGIC_REGISTER(GPIO)
#define GPIO_CMD_TOGGLE GPIO_CMD_BASE + 0x01
#define GPIO_CMD_SET_LEVEL GPIO_CMD_BASE + 0x02
#define GPIO_CMD_GET_LEVEL GPIO_CMD_BASE + 0x03
#define GPIO_CMD_SET_IRQ_CB (GPIO_CMD_BASE + 0x04)  /**< arg: struct vfs_gpio_irq_cb_arg */
#define GPIO_CMD_IRQ_ENABLE (GPIO_CMD_BASE + 0x05)  /**< 无参数: 使能外部中断 */
#define GPIO_CMD_IRQ_DISABLE (GPIO_CMD_BASE + 0x06) /**< 无参数: 禁用外部中断 */
#define GPIO_CMD_COUNT 6

struct vfs_gpio_irq_cb_arg {
	hal_gpio_irq_cb_t cb;	/**< 外部中断回调 (ISR 上下文) */
	void		 *user; /**< 回调用户数据 */
};

struct vfs_gpio_arg {
	int		level; /**< 电平值 (0=LOW, 1=HIGH) */
	hal_gpio_dev_t *obj;   /**< 指向 VFS priv 嵌入的 HAL 对象 */
};

/**
 * @brief 快速设置 GPIO 输出电平 (热路径, 不走生命周期)
 * @param[in] vfs_arg 参数包 (含 obj 与 level)
 * @return 成功返回 MINI_OK, 参数非法返回 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t vfs_gpio_set_level(struct vfs_gpio_arg *vfs_arg)
{
	if (IS_ERR(vfs_arg))
		return PTR_ERR(vfs_arg);
	if (!vfs_arg || !vfs_arg->obj)
		return MINI_ERR_INVAL;
	return hal_gpio_fast_set_level(vfs_arg->obj, vfs_arg->level);
}

/**
 * @brief 快速读取 GPIO 输入电平 (热路径, 不走生命周期)
 * @param[in] vfs_arg 参数包 (含 obj; level 回传结果)
 * @return 成功返回 MINI_OK, 参数非法返回 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t vfs_gpio_get_level(struct vfs_gpio_arg *vfs_arg)
{
	if (IS_ERR(vfs_arg))
		return PTR_ERR(vfs_arg);
	if (!vfs_arg || !vfs_arg->obj)
		return MINI_ERR_INVAL;
	return hal_gpio_fast_get_level(vfs_arg->obj, &vfs_arg->level);
}

/**
 * @brief 快速翻转 GPIO 输出电平 (热路径, 不走生命周期)
 * @param[in] vfs_arg 参数包 (含 obj)
 * @return 成功返回 MINI_OK, 参数非法返回 MINI_ERR_INVAL
 */
MINI_STATIC_INLINE mt_err_t vfs_gpio_toggle(struct vfs_gpio_arg *vfs_arg)
{
	if (IS_ERR(vfs_arg))
		return PTR_ERR(vfs_arg);
	if (!vfs_arg || !vfs_arg->obj)
		return MINI_ERR_INVAL;
	return hal_gpio_fast_toggle(vfs_arg->obj);
}

struct device;
hal_gpio_dev_t *vfs_gpio_get_hal_dev(struct device *pdev);
mt_err_t	vfs_gpio_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_gpio_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* VFS_GPIO_H */
