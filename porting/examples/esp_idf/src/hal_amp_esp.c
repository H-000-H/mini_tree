/**
 * @file hal_amp_esp.c
 * @brief ESP 全系列 CPU / AMP / 中断控制 HAL (基于 ESP-IDF esp_cpu.h + FreeRTOS 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - 双核 Xtensa LX7: hal_cpu_get_id() 委托 esp_cpu_get_core_id() (0/1)
 *        - hal_cpu_emergency_stop_all_cores(): 关当前核中断 + esp_cpu_stall() 挂起对端核心
 *        - hal_is_in_isr(): 委托 FreeRTOS xPortInIsrContext()
 *        - hal_irq_enable / disable: 委托 esp_cpu_intr_enable() / esp_cpu_intr_disable()
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (由内核与中断子系统直接调用)               |
 * +----------------------------------------------------------------------+
 */

#include "hal_amp.h"

#include "compiler_compat.h"
#include "esp_cpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "soc/soc_caps.h"
#include "status.h"

void hal_cpu_emergency_stop_all_cores(void)
{
	int cur = esp_cpu_get_core_id();

	portDISABLE_INTERRUPTS();
#if (SOC_CPU_CORES_NUM > 1)
	for (int core = 0; core < SOC_CPU_CORES_NUM; core++)
	{
		if (core != cur)
			esp_cpu_stall(core);
	}
#else
	MINI_UNUSED_PARAM(cur);
#endif
}

void hal_cpu_secondary_startup(void)
{
	/* ESP-IDF FreeRTOS SMP 启动阶段已由系统自动拉起 CPU1 */
}

void hal_cpu_baremetal_entry(void)
{
	/* ESP-IDF 始终运行于 FreeRTOS 任务上下文 */
}

mt_err_t hal_cpu_get_id(void)
{
	return (mt_err_t)esp_cpu_get_core_id();
}

int hal_is_in_isr(void)
{
	return (int)xPortInIsrContext();
}

void hal_irq_enable(int irq_num)
{
	if ((irq_num >= 0) && (irq_num < 32))
		esp_cpu_intr_enable(1U << (unsigned)irq_num);
}

void hal_irq_disable(int irq_num)
{
	if ((irq_num >= 0) && (irq_num < 32))
		esp_cpu_intr_disable(1U << (unsigned)irq_num);
}

void hal_irq_set_priority(int irq_num, int priority)
{
#if SOC_CPU_HAS_FLEXIBLE_INTC
	if ((irq_num >= 0) && (irq_num < 32))
		esp_cpu_intr_set_priority(irq_num, priority);
#else
	/* Xtensa 架构中断号优先级由芯片固定映射, 不可运行时改写 */
	MINI_UNUSED_PARAM(irq_num);
	MINI_UNUSED_PARAM(priority);
#endif
}

int hal_irq_get_priority(int irq_num)
{
#if SOC_CPU_HAS_FLEXIBLE_INTC
	if ((irq_num >= 0) && (irq_num < 32))
		return (int)esp_cpu_intr_get_priority(irq_num);
	return 0;
#else
	MINI_UNUSED_PARAM(irq_num);
	return 0;
#endif
}
