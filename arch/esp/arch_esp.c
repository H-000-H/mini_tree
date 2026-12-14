/**
 * @file arch_esp.c
 * @author H-000-H
 * @brief ESP-IDF 架构原语接入 (直接委托 ESP-IDF / FreeRTOS Port 抽象)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "mini_arch.h"

#include "compiler_compat.h"
#include "esp_cpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

MINI_WEAK uint32_t arch_irq_save(void)
{
	return (uint32_t)portSET_INTERRUPT_MASK_FROM_ISR();
}

MINI_WEAK void arch_irq_restore(uint32_t state)
{
	portCLEAR_INTERRUPT_MASK_FROM_ISR((UBaseType_t)state);
}

MINI_WEAK void arch_irq_disable(void)
{
	portDISABLE_INTERRUPTS();
}

MINI_WEAK void arch_irq_enable(void)
{
	portENABLE_INTERRUPTS();
}

MINI_WEAK int arch_in_isr(void)
{
	return (int)xPortInIsrContext();
}

MINI_WEAK void arch_wfi(void)
{
	esp_cpu_wait_for_intr();
}

MINI_WEAK void arch_nop(void)
{
}

MINI_WEAK void arch_dmb(void)
{
	__sync_synchronize();
}

MINI_WEAK void arch_dsb(void)
{
	__sync_synchronize();
}

MINI_WEAK void arch_isb(void)
{
	__sync_synchronize();
}
