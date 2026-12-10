/**
 * @file safe_state.c
 * @author H-000-H
 * @brief safe state 实现
 * @note safe_state.c — 安全状态实现
 * @note enter_safe_state 顺序: 置位进入标志 → 用户钩子 → hal_platform_critical_hardware_lock
 *       → 挂起调度器 → 关中断 → 死循环
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "safe_state.h"

#include "hal_amp.h"
#include "hal_platform_safety.h"
#include "mini_backend.h"
#include "mini_critical.h"
#include <stddef.h>
#include <stdint.h>

#include "compiler_compat_poison.h"

/* 进入标志与用户钩子: enter_safe_state 可能在异常上下文执行, 保持无锁访问 */
static volatile bool		 safe_state_entered_flag = false;
static volatile safe_state_enter_hook_t enter_hook	  = NULL;

/**
 * @brief 注册进入安全状态的钩子 (传 NULL 表示注销)
 * @param[in] hook 钩子函数指针
 */
void safe_state_set_enter_hook(safe_state_enter_hook_t hook)
{
	enter_hook = hook;
}

/**
 * @brief 查询是否已进入安全状态
 * @return true 已进入
 */
bool safe_state_is_entered(void)
{
	return safe_state_entered_flag;
}

/**
 * @brief 进入不可恢复的安全状态 (置位标志 → 用户钩子 → 硬件闭锁 → 冻结调度 → 关中断 → 死循环)
 * @param[in] reason 触发原因描述 (透传给用户钩子)
 */
void enter_safe_state(const char *reason)
{
	safe_state_entered_flag = true;

	safe_state_enter_hook_t hook = enter_hook;
	if (hook)
		hook(reason);

	/* 平台具体硬件闭锁 (PWM/I2S/SPI 停止, LED, 蜂鸣器) */
	MINI_IGNORE_RESULT(hal_platform_critical_hardware_lock());

	/* 冻结 OS (单向不可恢复): 先挂起调度器, 再关中断; 两者都不可恢复 */
	mini_sched_freeze();
	mini_irq_disable();

	while (1)
		__asm__ volatile("nop");
}

/**
 * @brief NMI 紧急标记 (委托平台 IRAM 安全实现)
 */
void safe_state_nmi_emergency_stamp(void)
{
	hal_platform_nmi_emergency_stamp();
}
