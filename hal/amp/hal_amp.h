/**
 * @file hal_amp.h
 * @author H-000-H
 * @brief CPU HAL: 紧急停止、AMP 启动、ISR 检测与中断控制 (平台提供强实现覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_AMP_H
#define HAL_AMP_H

#include "compiler_compat.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*CPU 紧急停止与 AMP API*/
/* -------------------------------------------------------------------------- */
/**
 * @brief CPU 紧急停止全部核心
 * @note 单核模式: 仅关当前核心中断; 双核模式: 关中断 + 跨核暂停 (挂起对端核心)
 */
void hal_cpu_emergency_stop_all_cores(void);

/**
 * @brief 从核启动入口 (AMP 模式下由主核引导调用)
 */
void hal_cpu_secondary_startup(void);

/**
 * @brief 裸金属主循环入口 (无 RTOS 时)
 */
void hal_cpu_baremetal_entry(void);

/**
 * @brief 获取当前核心 ID
 * @return 核心编号 (0=主核, 1=从核)
 */
mt_err_t hal_cpu_get_id(void);
/* -------------------------------------------------------------------------- */

/*ISR 检测*/
/* -------------------------------------------------------------------------- */
/**
 * @brief 判断当前是否处于中断上下文
 * @return 非零 = 在 ISR; 0 = 在任务上下文
 */
int hal_is_in_isr(void);

#ifndef DEBUG
#define HAL_ASSERT_NOT_ISR() ((void)0)
#else
#define HAL_ASSERT_NOT_ISR()           \
	do {                           \
		if (hal_is_in_isr()) { \
			mini_trap();   \
		}                      \
	} while (0)
#endif
/* -------------------------------------------------------------------------- */

/*外设中断控制器操作 (NVIC / PFIC / PLIC)*/
/* -------------------------------------------------------------------------- */
/**
 * @brief 使能指定硬件中断
 * @param[in] irq_num 中断号
 */
void hal_irq_enable(int irq_num);

/**
 * @brief 禁用指定硬件中断
 * @param[in] irq_num 中断号
 */
void hal_irq_disable(int irq_num);

/**
 * @brief 设置指定硬件中断优先级
 * @param[in] irq_num  中断号
 * @param[in] priority 优先级 (0=最高)
 */
void hal_irq_set_priority(int irq_num, int priority);

/**
 * @brief 获取指定硬件中断优先级
 * @param[in] irq_num 中断号
 * @return 当前优先级
 */
int hal_irq_get_priority(int irq_num);
/* -------------------------------------------------------------------------- */

#ifdef __cplusplus
}
#endif

#endif /* HAL_AMP_H */
