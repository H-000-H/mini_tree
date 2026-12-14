/**
 * @file hal_usb.c
 * @author H-000-H
 * @brief hal usb 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_usb.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化 USB 控制器底层硬件 (usb_bus_host_init 调用)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 cfg、开启 USB 时钟与电源域、
 *          配置 DP/DM/VBUS/ID 引脚复用 (若有)。
 *        - 不应做: 不得在此使能 USB NVIC 中断 (由随后的 hal_usb_irq_enable 负责),
 *          也不得接管 TinyUSB 协议栈内部的端点/枚举状态机。
 */
MINI_WEAK mt_err_t hal_usb_bus_host_init(struct hal_usb_bus_host	 *host,
					 const struct hal_usb_bus_config *cfg)
{
	(void)host;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 USB 控制器底层硬件
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 关闭 USB 外设电源/时钟与相关引脚状态。
 *        - 不应做: 不得在未关闭中断前直接断电导致悬空误触发。
 */
MINI_WEAK mt_err_t hal_usb_bus_host_deinit(struct hal_usb_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 使能 USB 硬件中断
 * @note  平台内部约定:
 *        - 应做: 根据 host 配置使能对应 USB NVIC/PLIC 中断线。
 *        - 不应做: 不得在中断使能前未完成控制器时钟与引脚初始化。
 */
MINI_WEAK mt_err_t hal_usb_irq_enable(const struct hal_usb_bus_host *host)
{
	MINI_UNUSED_PARAM(host);
	return MINI_OK;
}

/**
 * @brief 禁用 USB 硬件中断
 * @note  平台内部约定:
 *        - 应做: 屏蔽对应 USB 中断线。
 *        - 不应做: 不得在未确认时直接清空未保存的 host 配置缓存。
 */
MINI_WEAK mt_err_t hal_usb_irq_disable(const struct hal_usb_bus_host *host)
{
	MINI_UNUSED_PARAM(host);
	return MINI_OK;
}

/**
 * @brief 校验并解析 USB 传输模式 (如 DMA / 中断)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 检查硬件与 cfg->dma_cfg 是否支持请求的 xfer_mode, 不支持返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在此直接发起端点数据传输。
 */
MINI_WEAK mt_err_t hal_usb_resolve_xfer_mode(const struct hal_usb_bus_host *host,
					     uint32_t			    xfer_mode)
{
	(void)host;
	(void)xfer_mode;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
