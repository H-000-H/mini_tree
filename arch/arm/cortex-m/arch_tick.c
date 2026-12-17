/**
 * @file arch_tick.c
 * @author H-000-H
 * @brief ARM Cortex-M 系统节拍默认实现 (SysTick, Weak 可被板级强覆盖为任意 TIM)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "mini_arch.h"

#include "compiler_compat.h"
#include "dt_config_gen.h"
#include "status.h"

#define ARCH_SYSTICK_BASE	   0xE000E010UL
#define ARCH_SYSTICK_REG_CTRL	   0x00U
#define ARCH_SYSTICK_REG_LOAD	   0x04U
#define ARCH_SYSTICK_REG_VAL	   0x08U
#define ARCH_SYSTICK_CTRL_ENABLE   (1U << 0)
#define ARCH_SYSTICK_CTRL_TICKINT  (1U << 1)
#define ARCH_SYSTICK_CTRL_CLKSOURCE (1U << 2)
#define ARCH_SYSTICK_LOAD_MASK	   0xFFFFFFU

MINI_WEAK mt_err_t arch_tick_init(uint32_t tick_hz)
{
	uint32_t cpu_hz;
	uint32_t reload;

	if (tick_hz == 0U)
		return MINI_ERR_INVAL;

	cpu_hz = (uint32_t)DTC_GEN_CPU_CLOCK_HZ;
	if (cpu_hz == 0U)
		return MINI_ERR_INVAL;

	reload = cpu_hz / tick_hz;
	if (reload == 0U || reload > (ARCH_SYSTICK_LOAD_MASK + 1U))
		return MINI_ERR_INVAL;
	reload -= 1U;

	mini_reg_write32(ARCH_SYSTICK_BASE + ARCH_SYSTICK_REG_CTRL, 0U);
	mini_reg_write32(ARCH_SYSTICK_BASE + ARCH_SYSTICK_REG_LOAD, reload);
	mini_reg_write32(ARCH_SYSTICK_BASE + ARCH_SYSTICK_REG_VAL, 0U);
	mini_reg_write32(ARCH_SYSTICK_BASE + ARCH_SYSTICK_REG_CTRL,
			 ARCH_SYSTICK_CTRL_CLKSOURCE | ARCH_SYSTICK_CTRL_TICKINT |
				 ARCH_SYSTICK_CTRL_ENABLE);
	return MINI_OK;
}

MINI_WEAK mt_err_t arch_tick_deinit(void)
{
	mini_reg_write32(ARCH_SYSTICK_BASE + ARCH_SYSTICK_REG_CTRL, 0U);
	mini_reg_write32(ARCH_SYSTICK_BASE + ARCH_SYSTICK_REG_LOAD, 0U);
	mini_reg_write32(ARCH_SYSTICK_BASE + ARCH_SYSTICK_REG_VAL, 0U);
	return MINI_OK;
}

#if !defined(CONFIG_ARCH_CUSTOM_SYSTICK_HANDLER)
MINI_WEAK void SysTick_Handler(void)
{
	arch_tick_irq_handler();
}
#endif

MINI_WEAK void arch_tick_irq_handler(void)
{
}
