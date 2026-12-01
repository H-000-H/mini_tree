/**
 * @file event_bus.h
 * @author H-000-H
 * @brief 轻量发布/订阅事件总线: ID 区间订阅, task + ISR 均可 post
 * @note  用户事件基于 EVENT_USER_BASE 自定义; 框架只搬运 ID, 不解释业务语义
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef EVENT_BUS_H
#define EVENT_BUS_H

#include "compiler_compat.h"
#include "status.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 框架级事件 ID */
#define EVENT_SYS_BOOT 0x0000		/* 系统冷启动完成 */
#define EVENT_SYS_READY 0x0001		/* 所有框架任务已就绪 */
#define EVENT_SYS_FAULT 0x0002		/* 系统级故障, 进入安全状态 */
#define EVENT_SYS_DEVICE_REMOVED 0x0003 /* 设备从设备树中移除 */

/* 用户事件基线: #define EVENT_MY_FEATURE (EVENT_USER_BASE + 0) */
#define EVENT_USER_BASE 0x1000u

struct event {
	uint32_t  id;  /**< 事件 ID (框架级或用户定义) */
	uintptr_t arg; /**< 事件参数 (指针或整数值) */
};

/* 事件回调类型 */
typedef void (*event_callback_t)(const struct event *event, void *user_data);

/* -------------------------------------------------------------------------- */
/* EventBus C API (统一返回 MINI_OK / MINI_ERR_* 错误码) */
/* -------------------------------------------------------------------------- */
/**
 * @brief 初始化事件总线 (创建队列/锁/同步信号量, 启动前调用)
 * @return MINI_OK 成功; MINI_ERR_ISR 中断上下文调用; MINI_ERR_NOMEM 资源不足
 */
mt_err_t event_bus_init(void) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 订阅 [id_min, id_max] 闭区间内的事件
 * @param[in] id_min 订阅区间下界
 * @param[in] id_max 订阅区间上界
 * @param[in] callback 事件回调 (task / 主循环上下文调用)
 * @param[in] user_data 回调私有数据
 * @return MINI_OK 成功; MINI_ERR_ISR 中断上下文调用; MINI_ERR_NOTSUPP 已封表;
 *         MINI_ERR_INVAL 参数非法/未初始化; MINI_ERR_TIMEOUT 锁超时; MINI_ERR_NOSPC 槽位已满
 */
mt_err_t event_bus_subscribe(uint32_t id_min, uint32_t id_max, event_callback_t callback,
			     void *user_data) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 发布事件 (task / 主循环上下文)
 * @param[in] id 事件 ID (框架级或用户自定义)
 * @param[in] arg 事件参数 (指针或整数值)
 * @return MINI_OK 成功; MINI_ERR_ISR 中断上下文调用; MINI_ERR_AGAIN 总线未就绪; MINI_ERR_NOSPC
 * 队列满
 */
mt_err_t event_bus_post(uint32_t id, uintptr_t arg) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 发布事件 (ISR 上下文)
 * @param[in] id 事件 ID
 * @param[in] arg 事件参数
 * @param[out] px_yield_required ISR 内是否需要请求上下文切换
 * @return MINI_OK 成功; MINI_ERR_AGAIN 总线未就绪; MINI_ERR_NOSPC 队列满
 */
mt_err_t event_bus_post_from_isr(uint32_t id, uintptr_t arg,
				 bool *px_yield_required) MINI_WARN_UNUSED_RESULT;
/**
 * @brief 启动事件分发 (RTOS 创建低优先级后台分发任务; 裸机进入主循环轮询态)
 */
void event_bus_start(void);
/**
 * @brief 以手动推进方式启动: 只置运行标志, 不创建分发任务 (四后端通用)
 * @note  适合裸机主循环, 以及 RTOS 上希望自己控制分发时机的场景;
 *        启动后必须自行调用 event_bus_poll(), 否则事件只入队不分发.
 * @return MINI_OK 成功; MINI_ERR_AGAIN 未初始化/正在停止; MINI_ERR_NODEV 无队列;
 *         MINI_ERR_STATE 已启动 (含分发任务模式)
 */
mt_err_t event_bus_start_poll(void) MINI_WARN_UNUSED_RESULT;

/**
 * @brief 裸机/无任务模式下排空并分发待处理事件 (单轮最多消费队列深度条)
 * @return 本轮实际分发的事件数量 (分发任务运行中时直接返回 0)
 */
size_t event_bus_poll(void);
/**
 * @brief 停止事件分发并回收队列/锁/信号量资源
 * @note 仅限非 dispatch 任务上下文调用 (禁止在 ISR 或事件回调内部自调)
 */
void event_bus_stop(void);
/**
 * @brief 封存总线: 禁止后续订阅 (启动后调用, 冻结订阅表)
 */
void event_bus_seal(void);
/**
 * @brief 查询因队列满而丢弃的事件数
 * @return 累计丢弃事件数
 */
size_t event_bus_dropped_count(void);

#ifdef __cplusplus
}
#endif

#endif /* EVENT_BUS_H */
