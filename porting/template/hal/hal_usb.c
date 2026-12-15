/**
 * @file hal_usb.c
 * @author H-000-H
 * @brief 板级 USB Device HAL 强覆盖模板
 * @note  移植说明:
 *        - 默认开启 CONFIG_USB_TINYUSB=y 时, 板级只需实现以下 4 个底层硬件钩子,
 *          并在芯片 USB 中断服务函数 (如 OTG_FS_IRQHandler / USBHS_IRQHandler) 中调用
 *          hal_usb_irq_handler(rhport) 即可开箱工作 (CDC/NET/HID 与默认描述符均已内置)。
 *        - 若关闭 CONFIG_USB_TINYUSB 改用原厂 USB 库或 CherryUSB, 可参照 mini-tree/hal/usb/hal_usb.c
 *          后半部分一并实现协议栈与类数据面钩子。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +--------------------------------------------------------------------------------------------------+
 * | VFS (vfs-usb.c) DTS -> HAL 字段映射                                                              |
 * +------+---------------------------------------------+---------------------------------------------+
 * | 级别 | DTS 属性                                    | HAL 配置字段                                |
 * +------+---------------------------------------------+---------------------------------------------+
 * | 必选 | usb-base / rhport (或 reg)                  | cfg.usb_base / cfg.rhport                   |
 * | 可选 | irqn / high-speed / vbus-sense / dma-enable | cfg.{irqn,high_speed,vbus_sense,dma_enable} |
 * | 可选 | dp-{port,pin,af} / dm-{port,pin,af}         | cfg.dp.* / cfg.dm.*                         |
 * +------+---------------------------------------------+---------------------------------------------+
 */

/* 整个文件由 CONFIG_USB 守门: 关闭 USB 时 hal/usb 不在 include 路径里,
 * 不守门会直接 fatal error: hal_usb.h: No such file or directory。 */
#include "config.h"

#if defined(CONFIG_USB)

#include "hal_usb.h"

#include "compiler_compat.h"
#include "status.h"

/**
 * @brief 初始化 USB 控制器底层时钟、PHY 与可选引脚
 * @note  平台内部约定:
 *        - 应做: dev==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 cfg 到 dev->cfg, 开启 USB 时钟/电源域/PHY;
 *          仅当 cfg->dp.port != 0 / cfg->dm.port != 0 时配置对应 GPIO AF (专用 USB PHY 引脚无需操作 GPIO);
 *          成功后置 dev->hw_inited = 1。
 *        - 不应做: 不得在此使能 USB NVIC/PLIC 中断 (由随后的 hal_usb_irq_enable 负责),
 *          也不得在此提前拉高 D+ 上拉或启动协议栈枚举。
 */
mt_err_t hal_usb_hw_init(struct hal_usb_dev *dev, const struct hal_usb_config *cfg)
{
	if (!dev || !cfg)
		return MINI_ERR_INVAL;

	dev->cfg       = *cfg;
	dev->hw_inited = 1U;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 USB 控制器底层硬件
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 关闭 USB PHY/外设时钟并恢复已配置的 GPIO, 清零 dev->hw_inited。
 *        - 不应做: 不得在未调用 hal_usb_irq_disable 屏蔽中断前直接断电关钟。
 */
mt_err_t hal_usb_hw_deinit(struct hal_usb_dev *dev)
{
	if (!dev)
		return MINI_ERR_INVAL;

	dev->hw_inited = 0U;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 使能 USB 控制器中断线
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 按 dev->cfg.irqn 配置合适优先级并使能 NVIC/PLIC 中断。
 *        - 不应做: 不得在硬件与协议栈未完成初始化前调用。
 */
mt_err_t hal_usb_irq_enable(const struct hal_usb_dev *dev)
{
	if (!dev)
		return MINI_ERR_INVAL;
	return MINI_OK;
}

/**
 * @brief 屏蔽 USB 控制器中断线
 * @note  平台内部约定:
 *        - 应做: dev==NULL 返回 MINI_ERR_INVAL; 在 NVIC/PLIC 中屏蔽 dev->cfg.irqn。
 *        - 不应做: 不得清空 dev->cfg 配置快照。
 */
mt_err_t hal_usb_irq_disable(const struct hal_usb_dev *dev)
{
	if (!dev)
		return MINI_ERR_INVAL;
	return MINI_OK;
}

#endif /* CONFIG_USB */
