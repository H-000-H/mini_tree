/**
 * @file arch_tick_stub.c
 * @author H-000-H
 * @brief 非 Cortex-M 架构节拍接口弱默认桩 (板级可强覆盖 arch_tick_init/deinit, 否则由调度器回退 TIM)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "mini_arch.h"

#include "compiler_compat.h"
#include "status.h"

MINI_WEAK mt_err_t arch_tick_init(uint32_t tick_hz)
{
	(void)tick_hz;
	return MINI_ERR_NOTSUPP;
}

MINI_WEAK mt_err_t arch_tick_deinit(void)
{
	return MINI_OK;
}

MINI_WEAK void arch_tick_irq_handler(void)
{
}
