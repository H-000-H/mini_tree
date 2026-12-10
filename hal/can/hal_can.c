/**
 * @file hal_can.c
 * @author H-000-H
 * @brief CAN HAL 弱符号默认桩 — 板级提供强实现覆盖
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_can.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件提供强实现, 缺失直接链接报错。 */
#else
MINI_WEAK mt_err_t hal_can_bus_host_init(struct hal_can_bus_host *host, int hw_idx,
					 const struct hal_can_bus_config *cfg)
{
	(void)host;
	(void)hw_idx;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_can_bus_host_deinit(struct hal_can_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_can_hw_open(struct hal_can_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_can_hw_close(struct hal_can_bus_host *host)
{
	(void)host;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_can_transmit(struct hal_can_bus_host *host, const struct can_frame *frame,
				    uint32_t timeout_ms)
{
	(void)host;
	(void)frame;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_can_receive(struct hal_can_bus_host *host, struct can_frame *frame,
				   uint32_t fifo, uint32_t timeout_ms)
{
	(void)host;
	(void)frame;
	(void)fifo;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_can_filter_config(struct hal_can_bus_host	    *host,
					 const struct hal_can_filter_config *filter)
{
	(void)host;
	(void)filter;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_can_get_state(struct hal_can_bus_host *host, uint32_t *out_state)
{
	(void)host;
	(void)out_state;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */

/* -------------------------------------------------------------------------- */
/* 协议超集钩子弱默认实现                                                     */
/* -------------------------------------------------------------------------- */
/* 钩子是 VFS 路径上的可选扩展点, 默认透传即普通 Classic CAN。                */
/* 放在 ESP 条件编译之外: 即使 HAL 主体由板级强实现接管, 钩子仍需默认实现。   */

MINI_WEAK int can_hook_on_open(struct device *pdev)
{
	(void)pdev;
	return MINI_OK;
}

MINI_WEAK int can_hook_on_close(struct device *pdev)
{
	(void)pdev;
	return MINI_OK;
}

MINI_WEAK int can_hook_pre_tx(struct device *pdev, struct can_frame *frame)
{
	(void)pdev;
	(void)frame;
	return MINI_OK;
}

MINI_WEAK int can_hook_post_tx(struct device *pdev, const struct can_frame *frame, int tx_ret)
{
	(void)pdev;
	(void)frame;
	return tx_ret;
}

MINI_WEAK int can_hook_filter_match(struct device *pdev, const struct can_frame *frame)
{
	(void)pdev;
	(void)frame;
	return MINI_OK;
}

MINI_WEAK int can_hook_on_rx(struct device *pdev, struct can_frame *frame)
{
	(void)pdev;
	(void)frame;
	return MINI_OK;
}

MINI_WEAK int can_hook_on_err(struct device *pdev, int err)
{
	(void)pdev;
	(void)err;
	return MINI_OK;
}
