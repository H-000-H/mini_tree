/**
 * @file xtask_internal.h
 * @author H-000-H
 * @brief xtask 内部共享契约: 时间轮操作与就绪队列挂钩 (coop / preempt 共用)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef XTASK_INTERNAL_H
#define XTASK_INTERNAL_H

#include "xtask.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 获取当前活跃调度器 (默认 &scheduler, 兼容显式传入自定义 x_scheduler 场景) */
x_scheduler *x_sched_active_get(void);

/** @brief 设置当前活跃调度器 */
void x_sched_active_set(x_scheduler *sched);

/** @brief 将任务插入对应后端的就绪队列 (调用方已持临界区锁) */
void x_sched_ready_insert_locked(x_scheduler *sched, x_task *task);

/** @brief 从对应后端的就绪队列摘除任务 (调用方已持临界区锁) */
void x_sched_ready_remove_locked(x_scheduler *sched, x_task *task);

/** @brief 将任务投入时间轮 (ticks >= 1, 调用方已持临界区锁) */
void x_wheel_insert_locked(x_scheduler *sched, x_task *task, uint32_t ticks, uint8_t state);

/** @brief 从时间轮 O(1) 摘除任务 (调用方已持临界区锁) */
void x_wheel_remove_locked(x_task *task);

/** @brief 推进时间轮 ms 拍并唤醒到期任务 / 超时等待者 (调用方已持临界区锁) */
void x_wheel_advance_locked(x_scheduler *sched, uint32_t ms);

/** @brief 计算时间轮中最近一个到期任务的剩余 tick 数 (空轮返回 0, 调用方已持临界区锁) */
uint32_t x_wheel_next_expiry_locked(const x_scheduler *sched);

#ifdef __cplusplus
}
#endif

#endif /* XTASK_INTERNAL_H */
