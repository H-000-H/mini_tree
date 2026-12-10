/**
 * @file hal_iwdg.c
 * @author H-000-H
 * @brief hal iwdg 实现
 * @note Weak empty HAL stub — board overrides.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_iwdg.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: HAL 主体编译为空 — hal_iwdg_* 由板级组件提供强实现, 缺失直接链接报错。
 * 框架钩子 (hal_iwdg_boot / hal_iwdg_boot_feed) 的默认实现保留在下方, 不随平台清空。 */
#else
MINI_WEAK mt_err_t hal_iwdg_init(struct hal_iwdg_dev *pdev, const struct hal_iwdg_config *cfg)
{
	(void)pdev;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_iwdg_start(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_iwdg_feed(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_iwdg_set_timeout_ms(struct hal_iwdg_dev *pdev, uint32_t timeout_ms)
{
	(void)pdev;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_iwdg_set_long_timeout(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t hal_iwdg_restore_timeout(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */

/* -------------------------------------------------------------------------- */
/* 框架启动期钩子默认实现                                                     */
/* -------------------------------------------------------------------------- */
static struct hal_iwdg_dev boot_iwdg;
static bool		   boot_iwdg_active = false;

MINI_WEAK mt_err_t hal_iwdg_boot(uint32_t timeout_ms)
{
	struct hal_iwdg_config cfg;

	if (boot_iwdg_active)
		return MINI_OK;

	cfg.timeout_ms = timeout_ms;
	cfg.prer       = 0xFFFFFFFFU;
	cfg.rlr	       = 0xFFFFFFFFU;
	if (hal_iwdg_init(&boot_iwdg, &cfg) != MINI_OK)
		return MINI_ERR_IO;
	if (hal_iwdg_start(&boot_iwdg) != MINI_OK)
		return MINI_ERR_IO;

	boot_iwdg_active = true;
	return MINI_OK;
}

MINI_WEAK void hal_iwdg_boot_feed(void)
{
	if (boot_iwdg_active)
		MINI_IGNORE_RESULT(hal_iwdg_feed(&boot_iwdg));
}

MINI_WEAK void hal_iwdg_boot_extend(void)
{
	if (boot_iwdg_active)
		MINI_IGNORE_RESULT(hal_iwdg_set_long_timeout(&boot_iwdg));
}

MINI_WEAK void hal_iwdg_boot_restore(void)
{
	if (boot_iwdg_active)
		MINI_IGNORE_RESULT(hal_iwdg_restore_timeout(&boot_iwdg));
}
