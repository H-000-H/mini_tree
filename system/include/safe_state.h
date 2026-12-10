/**
 * @file safe_state.h
 * @author H-000-H
 * @brief safe state 头文件
 * @note safe_state — 不可恢复安全状态接口
 * @note enter_safe_state: Task 上下文调用, 永不返回; NMI 用 safe_state_nmi_emergency_stamp
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 进入安全状态时的用户钩子
 * @param[in] reason 触发原因描述 (即传给 enter_safe_state 的字符串)
 * @note 在硬件闭锁/冻结调度之前调用, 可用于落盘、点亮自有指示灯等最后动作。
 *       运行上下文可能是异常/中断, 严禁 printf / mutex / Flash 访问。
 */
typedef void (*safe_state_enter_hook_t)(const char *reason);

/**
 * @brief 注册进入安全状态的钩子 (传 NULL 表示注销)
 * @param[in] hook 钩子函数指针
 */
void safe_state_set_enter_hook(safe_state_enter_hook_t hook);

/**
 * @brief 查询是否已进入安全状态
 * @return true 已进入 (标志在 enter_safe_state 开头置位, 供钩子/NMI/调试读取)
 */
bool safe_state_is_entered(void);

/*
 * 进入不可恢复的安全状态
 *
 * 本函数从 Task 上下文调用, 不能用于 NMI / ISR.
 * BOD NMI 等不可屏蔽中断请使用 safe_state_nmi_emergency_stamp().
 *
 * 本函数永不返回.
 */
void enter_safe_state(const char *reason) __attribute__((noreturn));

/*
 * BOD NMI 紧急标记 (掉电保护)
 *
 * 由平台实现 (如 soc_port_mcu 或 stm32_hal_port),
 * 平台实现本身必须置于 IRAM 中.
 *
 * 严禁: printf / mutex / FreeRTOS API / Flash 访问
 */
void safe_state_nmi_emergency_stamp(void);

#ifdef __cplusplus
}
#endif
