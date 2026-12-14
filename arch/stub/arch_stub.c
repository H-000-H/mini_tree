/**
 * @file arch_stub.c
 * @author H-000-H
 * @brief 架构汇编原语弱符号兜底 (用于 host / 未适配架构 / ESP-IDF 等)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "mini_arch.h"

#include "compiler_compat.h"

MINI_WEAK uint32_t arch_irq_save(void)
{
	return 0U;
}

MINI_WEAK void arch_irq_restore(uint32_t state)
{
	(void)state;
}

MINI_WEAK void arch_irq_disable(void)
{
}

MINI_WEAK void arch_irq_enable(void)
{
}

MINI_WEAK int arch_in_isr(void)
{
	return 0;
}

MINI_WEAK void arch_wfi(void)
{
}

MINI_WEAK void arch_nop(void)
{
}

MINI_WEAK void arch_dmb(void)
{
}

MINI_WEAK void arch_dsb(void)
{
}

MINI_WEAK void arch_isb(void)
{
}
