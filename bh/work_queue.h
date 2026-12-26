/**
 * @file work_queue.h
 * @author H-000-H
 * @brief 工作队列延迟执行器 (用于中断下半部; Kconfig 优先级桶 + 同级无锁链表 FIFO + CLZ 寻优 +
 * 句柄 container_of 反查)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef __BH_WORK_QUEUE_H__
#define __BH_WORK_QUEUE_H__

#include "compiler_compat.h"
#include "hal_amp.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 判断当前是否在中断上下文
 */
MINI_STATIC_INLINE bool bh_work_queue_in_isr(void)
{
	return hal_is_in_isr() != 0;
}

#if defined(CONFIG_OS_MINI_OS) && (defined(CONFIG_BH_WORK_QUEUE) || defined(CONFIG_MINI_OS_WORKQUEUE))

/* mini-os 后端直接复用内核原生的 per-core 无锁 workqueue, 此处仅做零开销类型与内联转发 */
#include "workqueue.h"

typedef mini_os_work_fn_t     bh_work_queue_fn_t;
typedef mini_os_work_token_t  bh_work_queue_token_t;
typedef mini_os_work_handle_t bh_work_queue_handle_t;
typedef mini_os_work_t	      bh_work_queue_node_t;

#define BH_WORK_QUEUE_PRIO_LEVELS ((uint32_t)MINI_OS_WORKQUEUE_PRIO_LEVELS)
#define BH_WORK_QUEUE_PRIO_DEFAULT ((uint32_t)MINI_OS_WORK_PRIO_DEFAULT)
#define BH_WORK_QUEUE_PRIO_HIGHEST ((uint32_t)MINI_OS_WORK_PRIO_HIGHEST)
#define BH_WORK_QUEUE_TASK_STACK_SIZE ((uint32_t)MINI_OS_WORKQUEUE_TASK_STACK_SIZE)
#define BH_WORK_QUEUE_TASK_PRIORITY ((uint32_t)MINI_OS_WORKQUEUE_TASK_PRIORITY)
#ifndef BH_WORK_QUEUE_TASK_NAME
#define BH_WORK_QUEUE_TASK_NAME "work_queue"
#endif

MINI_STATIC_INLINE void bh_work_queue_init(void)
{
	mini_os_workqueue_init();
}

MINI_STATIC_INLINE mt_err_t bh_work_queue_start(void)
{
	return (mt_err_t)mini_os_workqueue_start();
}

MINI_STATIC_INLINE bh_work_queue_handle_t bh_work_queue_bind(bh_work_queue_node_t *node,
							       bh_work_queue_fn_t    fn, void *arg,
							       uint8_t prio)
{
	return mini_os_work_bind(node, fn, arg, prio);
}

MINI_STATIC_INLINE bh_work_queue_handle_t bh_work_queue_bind_default(bh_work_queue_node_t *node,
								       bh_work_queue_fn_t    fn,
								       void		    *arg)
{
	return mini_os_work_bind(node, fn, arg, (uint8_t)BH_WORK_QUEUE_PRIO_DEFAULT);
}

MINI_STATIC_INLINE mt_err_t bh_work_queue_submit(bh_work_queue_handle_t handle)
{
	return (mt_err_t)mini_os_work_submit(handle);
}

MINI_STATIC_INLINE bool bh_work_queue_inited(void)
{
	return mini_os_workqueue_inited() != 0;
}

MINI_STATIC_INLINE void bh_work_queue_poll(void)
{
	mini_os_workqueue_poll();
}

#else /* 非 mini-os 后端 (FreeRTOS / RT-Thread / 裸机 xtask) 或未启用时保持原样 */

/**< 工作队列回调函数类型 */
typedef void (*bh_work_queue_fn_t)(void *arg);

/**
 * @brief 句柄锚点成员 (作为首成员内嵌于节点中, 供 container_of 零开销反查所属节点)
 */
typedef struct bh_work_queue_token {
	bh_work_queue_fn_t fn;
} bh_work_queue_token_t;

/**< 工作队列句柄 (队列控制块完全隐藏在 work_queue.c 内) */
typedef bh_work_queue_token_t *bh_work_queue_handle_t;

/* -------------------------------------------------------------------------- */
/*                              优先级级数与工作任务参数                       */
/* -------------------------------------------------------------------------- */
/**< 优先级级数: Kconfig 可配 1..32, 默认 8 (0 .. LEVELS-1, 越大越优先, 走 32 位 CLZ) */
#ifndef BH_WORK_QUEUE_PRIO_LEVELS
#ifdef CONFIG_BH_WORK_QUEUE_PRIO_LEVELS
#define BH_WORK_QUEUE_PRIO_LEVELS ((uint32_t)CONFIG_BH_WORK_QUEUE_PRIO_LEVELS)
#else
#define BH_WORK_QUEUE_PRIO_LEVELS 8U
#endif
#endif

#define BH_WORK_QUEUE_PRIO_DEFAULT 0U
#define BH_WORK_QUEUE_PRIO_HIGHEST (BH_WORK_QUEUE_PRIO_LEVELS - 1U)

MINI_STATIC_ASSERT((BH_WORK_QUEUE_PRIO_LEVELS >= 1U) && (BH_WORK_QUEUE_PRIO_LEVELS <= 32U),
		   "BH_WORK_QUEUE_PRIO_LEVELS must be in [1, 32]");

/**< 专用工作队列处理线程栈大小 (仅 RTOS 后端使用) */
#ifndef BH_WORK_QUEUE_TASK_STACK_SIZE
#ifdef CONFIG_BH_WORK_QUEUE_TASK_STACK_SIZE
#define BH_WORK_QUEUE_TASK_STACK_SIZE ((uint32_t)CONFIG_BH_WORK_QUEUE_TASK_STACK_SIZE)
#else
#define BH_WORK_QUEUE_TASK_STACK_SIZE 2048U
#endif
#endif

/**< 专用工作队列处理线程高优先级 (FreeRTOS 越大越高; mini-os/RT-Thread 越小越高) */
#ifndef BH_WORK_QUEUE_TASK_PRIORITY
#ifdef CONFIG_BH_WORK_QUEUE_TASK_PRIO
#define BH_WORK_QUEUE_TASK_PRIORITY ((uint32_t)CONFIG_BH_WORK_QUEUE_TASK_PRIO)
#elif defined(CONFIG_OS_FREERTOS)
#define BH_WORK_QUEUE_TASK_PRIORITY 28U
#else
#define BH_WORK_QUEUE_TASK_PRIORITY 1U
#endif
#endif

#ifndef BH_WORK_QUEUE_TASK_NAME
#define BH_WORK_QUEUE_TASK_NAME "work_queue"
#endif

/* -------------------------------------------------------------------------- */
/*                              工作队列侵入式节点 (数量不封顶)                */
/* -------------------------------------------------------------------------- */
/**
 * @brief 工作队列侵入式节点 (仅 16 字节, 不含数组, 同一优先级可挂任意多个节点按 FIFO 执行)
 * @note  调用方静态持有节点并经 bh_work_queue_bind() 获取句柄。
 */
typedef struct bh_work_queue_node {
	bh_work_queue_token_t	 tok;	/**< 首成员: 句柄锚点 (含 fn) */
	void			*arg;	/**< 回调参数 */
	struct bh_work_queue_node *next;	/**< 同级侵入式单向链表指针 */
	uint8_t			 prio;	/**< 优先级 0 .. BH_WORK_QUEUE_PRIO_LEVELS-1 */
	MINI_ATOMIC_UINT8	 state; /**< 原子状态机 (纯 CAS 流转) */
} bh_work_queue_node_t;

/* -------------------------------------------------------------------------- */
/*                              工作队列对外 API                              */
/* -------------------------------------------------------------------------- */
/**
 * @brief 初始化系统工作队列控制块 (mini_pre_execution 自动调用, 幂等)
 */
void bh_work_queue_init(void);

/**
 * @brief 启动系统高优工作队列处理任务 (RTOS 线程 / 裸机 xtask 协程, 幂等)
 * @return MINI_OK 成功; 负错误码失败
 */
mt_err_t bh_work_queue_start(void);

/**
 * @brief 绑定工作队列节点并返回句柄 (节点总数量不限, 同优先级内严格 FIFO)
 * @param[out] node 调用方提供的静态节点存储
 * @param[in]  fn   工作队列回调函数
 * @param[in]  arg  回调参数
 * @param[in]  prio 优先级 (0 .. BH_WORK_QUEUE_PRIO_LEVELS-1, 越大越优先; 超界自动钳位)
 * @return 成功返回句柄 (&node->tok); node 或 fn 为空返回 NULL
 */
bh_work_queue_handle_t bh_work_queue_bind(bh_work_queue_node_t *node, bh_work_queue_fn_t fn, void *arg,
				    uint8_t prio);

/**
 * @brief 按默认最低优先级 (0) 绑定工作队列节点并返回句柄
 */
MINI_STATIC_INLINE bh_work_queue_handle_t bh_work_queue_bind_default(bh_work_queue_node_t *node,
							       bh_work_queue_fn_t	  fn, void *arg)
{
	return bh_work_queue_bind(node, fn, arg, (uint8_t)BH_WORK_QUEUE_PRIO_DEFAULT);
}

/**
 * @brief 触发工作队列执行 (container_of 反查节点 + 纯 CAS 无锁入同级链 + 二值信号量唤醒)
 * @param[in] handle bind 返回的句柄
 * @return MINI_OK 成功 (含已在链去重或标记补跑); MINI_ERR_INVAL 句柄非法
 */
mt_err_t bh_work_queue_submit(bh_work_queue_handle_t handle);

/**
 * @brief 查询工作队列控制块是否已完成初始化 (只读, 供测试/诊断)
 */
bool bh_work_queue_inited(void);

/**
 * @brief 手动按优先级从高到低 (同级 FIFO) 排空待执行工作
 */
void bh_work_queue_poll(void);

#endif /* CONFIG_OS_MINI_OS && (CONFIG_BH_WORK_QUEUE || CONFIG_MINI_OS_WORKQUEUE) */

#ifdef __cplusplus
}
#endif
#endif /* __BH_WORK_QUEUE_H__ */
