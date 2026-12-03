/**
 * @file interrupt.h
 * @author H-000-H
 * @brief 中断下半部延迟执行器 (Kconfig 优先级桶 + 同级无锁链表 FIFO + CLZ 寻优 + 句柄 container_of
 * 反查)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef __INTERRUPT_H__
#define __INTERRUPT_H__

#include "compiler_compat.h"
#include "hal_amp.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**< 下半部回调函数类型 */
typedef void (*bottom_half_fn_t)(void *arg);

/**
 * @brief 句柄锚点成员 (作为首成员内嵌于节点中, 供 container_of 零开销反查所属节点)
 */
typedef struct bottom_half_token {
	bottom_half_fn_t fn;
} bottom_half_token_t;

/**< 下半部句柄 (队列控制块完全隐藏在 interrupt.c 内) */
typedef bottom_half_token_t *bottom_half_handle_t;

/* -------------------------------------------------------------------------- */
/*                              优先级级数与工作任务参数                       */
/* -------------------------------------------------------------------------- */
/**< 优先级级数: Kconfig 可配 1..32, 默认 8 (0 .. LEVELS-1, 越大越优先, 走 32 位 CLZ) */
#ifndef BOTTOM_HALF_PRIO_LEVELS
#ifdef CONFIG_BOTTOM_HALF_PRIO_LEVELS
#define BOTTOM_HALF_PRIO_LEVELS ((uint32_t)CONFIG_BOTTOM_HALF_PRIO_LEVELS)
#else
#define BOTTOM_HALF_PRIO_LEVELS 8U
#endif
#endif

#define BOTTOM_HALF_PRIO_DEFAULT 0U
#define BOTTOM_HALF_PRIO_HIGHEST (BOTTOM_HALF_PRIO_LEVELS - 1U)

MINI_STATIC_ASSERT((BOTTOM_HALF_PRIO_LEVELS >= 1U) && (BOTTOM_HALF_PRIO_LEVELS <= 32U),
		   "BOTTOM_HALF_PRIO_LEVELS must be in [1, 32]");

/**< 专用下半部处理线程栈大小 (仅 RTOS 后端使用) */
#ifndef BOTTOM_HALF_TASK_STACK_SIZE
#ifdef CONFIG_BOTTOM_HALF_TASK_STACK_SIZE
#define BOTTOM_HALF_TASK_STACK_SIZE ((uint32_t)CONFIG_BOTTOM_HALF_TASK_STACK_SIZE)
#else
#define BOTTOM_HALF_TASK_STACK_SIZE 2048U
#endif
#endif

/**< 专用下半部处理线程高优先级 (FreeRTOS 越大越高; mini-os/RT-Thread 越小越高) */
#ifndef BOTTOM_HALF_TASK_PRIORITY
#ifdef CONFIG_BOTTOM_HALF_TASK_PRIO
#define BOTTOM_HALF_TASK_PRIORITY ((uint32_t)CONFIG_BOTTOM_HALF_TASK_PRIO)
#elif defined(CONFIG_OS_FREERTOS)
#define BOTTOM_HALF_TASK_PRIORITY 28U
#else
#define BOTTOM_HALF_TASK_PRIORITY 1U
#endif
#endif

#ifndef BOTTOM_HALF_TASK_NAME
#define BOTTOM_HALF_TASK_NAME "bh_worker"
#endif

/* -------------------------------------------------------------------------- */
/*                              下半部侵入式节点 (数量不封顶)                  */
/* -------------------------------------------------------------------------- */
/**
 * @brief 下半部侵入式节点 (仅 16 字节, 不含数组, 同一优先级可挂任意多个节点按 FIFO 执行)
 * @note  调用方静态持有节点并经 interrupt_bottom_half_bind() 获取句柄。
 */
typedef struct bottom_half_node {
	bottom_half_token_t	 tok;	/**< 首成员: 句柄锚点 (含 fn) */
	void			*arg;	/**< 回调参数 */
	struct bottom_half_node *next;	/**< 同级侵入式单向链表指针 */
	uint8_t			 prio;	/**< 优先级 0 .. BOTTOM_HALF_PRIO_LEVELS-1 */
	MINI_ATOMIC_UINT8	 state; /**< 原子状态机 (纯 CAS 流转) */
} bottom_half_node_t;

/**
 * @brief 判断当前是否在中断上下文
 */
MINI_STATIC_INLINE bool bottom_half_in_isr(void)
{
	return hal_is_in_isr() != 0;
}

/* -------------------------------------------------------------------------- */
/*                              下半部对外 API                                */
/* -------------------------------------------------------------------------- */
/**
 * @brief 初始化系统下半部控制块 (mini_pre_execution 自动调用, 幂等)
 */
void interrupt_bottom_half_init(void);

/**
 * @brief 启动系统高优下半部处理任务 (RTOS 线程 / 裸机 xtask 协程, 幂等)
 * @return MINI_OK 成功; 负错误码失败
 */
mt_err_t interrupt_bottom_half_start(void);

/**
 * @brief 绑定下半部节点并返回句柄 (节点总数量不限, 同优先级内严格 FIFO)
 * @param[out] node 调用方提供的静态节点存储
 * @param[in]  fn   下半部回调函数
 * @param[in]  arg  回调参数
 * @param[in]  prio 优先级 (0 .. BOTTOM_HALF_PRIO_LEVELS-1, 越大越优先; 超界自动钳位)
 * @return 成功返回句柄 (&node->tok); node 或 fn 为空返回 NULL
 */
bottom_half_handle_t interrupt_bottom_half_bind(bottom_half_node_t *node, bottom_half_fn_t fn,
						void *arg, uint8_t prio);

/**
 * @brief 按默认最低优先级 (0) 绑定下半部节点并返回句柄
 */
MINI_STATIC_INLINE bottom_half_handle_t interrupt_bottom_half_bind_default(bottom_half_node_t *node,
									   bottom_half_fn_t    fn,
									   void		      *arg)
{
	return interrupt_bottom_half_bind(node, fn, arg, (uint8_t)BOTTOM_HALF_PRIO_DEFAULT);
}

/**
 * @brief 触发下半部执行 (container_of 反查节点 + 纯 CAS 无锁入同级链 + 二值信号量唤醒)
 * @param[in] handle bind 返回的句柄
 * @return MINI_OK 成功 (含已在链去重或标记补跑); MINI_ERR_INVAL 句柄非法
 */
mt_err_t interrupt_bottom_half_submit(bottom_half_handle_t handle);

/**
 * @brief 查询下半部控制块是否已完成初始化 (只读, 供测试/诊断)
 */
bool interrupt_bottom_half_inited(void);

/**
 * @brief 手动按优先级从高到低 (同级 FIFO) 排空待执行下半部
 */
void interrupt_bottom_half_poll(void);

#ifdef __cplusplus
}
#endif
#endif /* __INTERRUPT_H__ */
