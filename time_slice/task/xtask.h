/**
 * @file xtask.h
 * @author H-000-H
 * @brief 裸机时间片调度器、时间轮与协程信号量 (仅 CONFIG_OS_BARE 且非 CONFIG_XTASK_NONE)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef XTASK_H
#define XTASK_H

#ifndef CONFIG_OS_BARE
#error "xtask.h is bare-metal only; enable CONFIG_OS_BARE or do not include this header"
#endif

#include "compiler_compat.h"
#include "compiler_inline.h"
#include "hal_tim.h"
#include "status.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uintptr_t x_task_handle_t;

/** @brief 信号量永久等待常量 */
#define X_WAIT_FOREVER UINT32_MAX

/** @brief 时间轮槽位数 (须为 2 的幂且 <= 128, 可由 Kconfig CONFIG_XTASK_TICK_WHEEL 覆盖) */
#ifndef X_TICK_WHEEL
#ifdef CONFIG_XTASK_TICK_WHEEL
#define X_TICK_WHEEL ((uint32_t)CONFIG_XTASK_TICK_WHEEL)
#else
#define X_TICK_WHEEL 32U
#endif
#endif

#define X_TICK_WHEEL_MASK (X_TICK_WHEEL - 1U)
#define X_TICK_WHEEL_NONE 0xFFU

MINI_STATIC_ASSERT((X_TICK_WHEEL >= 2U) && (X_TICK_WHEEL <= 128U) &&
			   ((X_TICK_WHEEL & X_TICK_WHEEL_MASK) == 0U),
		   "X_TICK_WHEEL must be a power of 2 in [2, 128]");

/* -------------------------------------------------------------------------- */
/* 侵入式双向链表 */
/* -------------------------------------------------------------------------- */

typedef struct list_node {
	struct list_node *next;
	struct list_node *prev;
} list_node;

/**
 * @brief 初始化链表节点 (自环)
 * @param[in] node 节点
 */
MINI_STATIC_INLINE mt_err_t list_init(list_node *node)
{
	node->next = node;
	node->prev = node;
	return MINI_OK;
}

/**
 * @brief 将 new_node 插入到 next 与 prev 之间
 * @param[in] new_node 新节点
 * @param[in] next 后继
 * @param[in] prev 前驱
 */
MINI_STATIC_INLINE mt_err_t list_add(list_node *new_node, list_node *next, list_node *prev)
{
	next->prev     = new_node;
	new_node->prev = prev;
	new_node->next = next;
	prev->next     = new_node;
	return MINI_OK;
}

/**
 * @brief 尾插 (即头节点前)
 * @param[in] new_node 新节点
 * @param[in] head 链表头
 */
MINI_STATIC_INLINE int list_add_tail(list_node *new_node, list_node *head)
{
	return list_add(new_node, head, head->prev);
}

/**
 * @brief 从链表摘下节点 (自我删除)
 * @param[in] node 节点
 */
MINI_STATIC_INLINE void list_del(list_node *node)
{
	node->prev->next = node->next;
	node->next->prev = node->prev;
	node->next	 = node;
	node->prev	 = node;
}

/**
 * @brief 链表是否为空
 * @param[in] head 链表头
 * @return true 空; false 非空
 */
MINI_STATIC_INLINE bool list_empty(const list_node *head)
{
	return head->next == head;
}

/* -------------------------------------------------------------------------- */
/* 任务、时间轮调度器与裸机协程信号量 */
/* -------------------------------------------------------------------------- */

/** @brief 任务运行状态 */
typedef enum {
	X_TASK_IDLE	= 0, /**< 未注册或已摘除 */
	X_TASK_READY	= 1, /**< 在就绪队列中等待调度 */
	X_TASK_RUNNING	= 2, /**< 正在执行回调 */
	X_TASK_SLEEPING = 3, /**< 在时间轮中等待周期或延时到期 */
	X_TASK_BLOCKED	= 4, /**< 挂在信号量等待链表 (有限超时时同时在时间轮中) */
} x_task_state_t;

/** @brief 任务控制块 (TCB) */
typedef struct x_task {
	const char *name;			/**< 任务名 */
	void (*xTask_cb)(struct x_task *param); /**< 任务回调 */
	MINI_ATOMIC_UINT period;		/**< 周期 (ms, 0 = 无固定周期) */
	uint32_t	 wheel_round;		/**< 时间轮剩余圈数 */
	uint16_t	 pt_line;		/**< protothread 让出点行号 (0 = 非协程/完成) */
	uint8_t		 wheel_slot;		/**< 时间轮槽位 (X_TICK_WHEEL_NONE 表示不在轮上) */
	uint8_t		 state;			/**< x_task_state_t 状态 */
	mt_err_t	 wait_status;		/**< 信号量等待唤醒结果 */
	list_node	*wait_list;		/**< 当前挂入的信号量等待表头 (未等待为 NULL) */
	list_node	 node;			/**< 调度链表节点 (就绪链表或时间轮桶) */
	list_node	 wait_node;		/**< 信号量等待链表节点 */
} x_task;

/** @brief 调度器 (coop/preempt 共用时间轮与滴答计数) */
typedef struct x_scheduler {
	MINI_ATOMIC_UINT tick_count;	      /**< 系统滴答计数 (ms) */
	uint32_t	 wheel_cursor;	      /**< 时间轮当前槽位游标 */
	list_node	 ready_head;	      /**< 协调式就绪链表头 */
	list_node	 wheel[X_TICK_WHEEL]; /**< 时间轮哈希槽数组 */
} x_scheduler;

extern x_scheduler scheduler;

/**
 * @brief 初始化调度器与时间轮各槽链表
 * @param[in] sched 调度器指针
 */
MINI_STATIC_INLINE void x_scheduler_init(x_scheduler *sched)
{
	uint32_t idx;

	if (!sched)
		return;
	MINI_ATOMIC_STORE(&sched->tick_count, 0U, MINI_RELAXED);
	sched->wheel_cursor = 0U;
	list_init(&sched->ready_head);
	for (idx = 0U; idx < X_TICK_WHEEL; idx++)
		list_init(&sched->wheel[idx]);
}

/**
 * @brief 推进时间轮并累加系统滴答
 * @param[in] sched 调度器
 * @param[in] ms 滴答增量 (ms)
 * @return MINI_OK / MINI_ERR_INVAL
 */
mt_err_t x_scheduler_tick(x_scheduler *sched, unsigned int ms);

/** @brief 当前系统滴答 (ms) */
uint32_t x_scheduler_now(void);

/** @brief 当前正在执行的任务 TCB (主循环上下文返回 NULL) */
x_task *x_scheduler_current(void);

/**
 * @brief 从调度器安全摘除任务 (同时清理时间轮与信号量等待节点)
 * @param[in] task 任务指针
 */
void xscheduler_task_remove(x_task *task);

/**
 * @brief 将当前协程任务挂入时间轮延时 ms 毫秒 (供 PT_DELAY 内部调用)
 * @param[in] task 任务指针
 * @param[in] ms 延时毫秒数 (> 0)
 */
void x_task_delay_park(x_task *task, uint32_t ms);

/* -------------------------------------------------------------------------- */
/* 裸机信号量 (侵入式等待链表 + 时间轮超时, 对齐 mini-os 语义) */
/* -------------------------------------------------------------------------- */

/** @brief 裸机计数/二值信号量描述符 */
typedef struct x_sem {
	uint16_t  count;     /**< 当前可用资源数 */
	uint16_t  max_count; /**< 最大容量 (>= 1; 1 = 二值信号量) */
	list_node wait_list; /**< 等待任务侵入式链表 (通过 x_task.wait_node 挂载) */
} x_sem_t;

/** @brief 编译期静态初始化宏 */
#define X_SEM_INIT(name, max_cnt, init_cnt)                                      \
	{                                                                        \
		.count = (uint16_t)(init_cnt), .max_count = (uint16_t)(max_cnt), \
		.wait_list = { &(name).wait_list, &(name).wait_list }            \
	}

/** @brief 二值信号量编译期初始化宏 (初始计数为 0) */
#define X_SEM_BINARY_INIT(name) X_SEM_INIT(name, 1U, 0U)

/**
 * @brief 初始化计数信号量
 * @param[out] sem 信号量指针
 * @param[in] max_count 最大容量 (>= 1)
 * @param[in] init_count 初始计数 (<= max_count)
 * @return MINI_OK 或 MINI_ERR_INVAL
 */
mt_err_t x_sem_init(x_sem_t *sem, uint16_t max_count, uint16_t init_count);

/**
 * @brief 初始化二值信号量 (初始计数 0, 最大容量 1)
 * @param[out] sem 信号量指针
 * @return MINI_OK 或 MINI_ERR_INVAL
 */
mt_err_t x_sem_init_binary(x_sem_t *sem);

/**
 * @brief 非阻塞获取信号量
 * @param[in,out] sem 信号量指针
 * @return MINI_OK 成功获取; MINI_ERR_TIMEOUT 当前为空; MINI_ERR_INVAL 参数非法
 */
mt_err_t x_sem_try_take(x_sem_t *sem);

/**
 * @brief 协程等待信号量入口 (由 PT_SEM_WAIT 调用)
 * @param[in,out] task 当前协程任务
 * @param[in,out] sem 目标信号量
 * @param[in] timeout_ms 超时毫秒数 (0 = 非阻塞; X_WAIT_FOREVER = 永久等待)
 * @return MINI_OK 已直接拿到无需让出; MINI_ERR_BUSY 已挂入 wait_list 与时间轮需让出;
 *         其他负错误码为立即失败 (结果同步写入 task->wait_status)
 */
mt_err_t x_sem_wait_begin(x_task *task, x_sem_t *sem, uint32_t timeout_ms);

/**
 * @brief 释放信号量 (任务上下文: 若有等待任务直接移交并唤醒首节点, 否则 count++)
 * @param[in,out] sem 信号量指针
 * @return MINI_OK 成功; MINI_ERR_BUSY 已达上限且无等待者; MINI_ERR_INVAL 参数非法
 */
mt_err_t x_sem_give(x_sem_t *sem);

/**
 * @brief 释放信号量 (中断上下文安全, 语义同 x_sem_give)
 * @param[in,out] sem 信号量指针
 * @return MINI_OK / MINI_ERR_BUSY / MINI_ERR_INVAL
 */
mt_err_t x_sem_give_isr(x_sem_t *sem);

/**
 * @brief 读取当前可用计数
 * @param[in] sem 信号量指针
 * @param[out] out_count 计数输出指针
 * @return MINI_OK 或 MINI_ERR_INVAL
 */
mt_err_t x_sem_get_count(x_sem_t *sem, uint16_t *out_count);

/**
 * @brief 销毁/复位信号量, 唤醒所有挂起任务并返回 MINI_ERR_IO
 * @param[in,out] sem 信号量指针
 */
void x_sem_destroy(x_sem_t *sem);

MINI_STATIC_INLINE void x_sem_store_err(mt_err_t *dst, mt_err_t err)
{
	if (dst != NULL)
		*dst = err;
}

/* -------------------------------------------------------------------------- */
/* protothread 协程与同步原语宏 (PT_*) */
/* -------------------------------------------------------------------------- */
/**
 * @brief 任务回调内的轻量协程宏 (无堆、无独立栈, 基于 switch-case 恢复让出点)
 * @note  跨让出点的局部变量不保留, 需存 TCB 或静态变量。
 */
#define PT_BEGIN(task)                     \
	{                                  \
		uint8_t _pt_yielded = 1U;  \
		(void)_pt_yielded;         \
		switch ((task)->pt_line) { \
		case 0:

#define PT_YIELD(task)                                \
	do {                                          \
		_pt_yielded	= 0U;                 \
		(task)->pt_line = (uint16_t)__LINE__; \
		MINI_FALLTHROUGH;                     \
	case __LINE__:                                \
		if (_pt_yielded == 0U) {              \
			return;                       \
		}                                     \
	} while (0)

#define PT_WAIT_UNTIL(task, cond)                     \
	do {                                          \
		(task)->pt_line = (uint16_t)__LINE__; \
		MINI_FALLTHROUGH;                     \
	case __LINE__:                                \
		if (!(cond)) {                        \
			return;                       \
		}                                     \
	} while (0)

#define PT_DELAY(task, ms)                                    \
	do {                                                  \
		if ((ms) > 0U) {                              \
			x_task_delay_park((task), (ms));      \
			(task)->pt_line = (uint16_t)__LINE__; \
			return;                               \
		case __LINE__:;                               \
		}                                             \
	} while (0)

/**
 * @brief 协程等待信号量 (挂入侵入式等待链表 + 时间轮超时唤醒, 零轮询)
 * @param[in] task 当前协程 x_task*
 * @param[in] sem 目标 x_sem_t*
 * @param[in] timeout_ms 超时毫秒数 (0 / 有限毫秒 / X_WAIT_FOREVER)
 * @param[out] err_ptr mt_err_t* 结果输出指针 (可传 NULL; MINI_OK=成功, MINI_ERR_TIMEOUT=超时)
 */
#define PT_SEM_WAIT(task, sem, timeout_ms, err_ptr)                                       \
	do {                                                                              \
		if (x_sem_wait_begin((task), (sem), (timeout_ms)) == MINI_ERR_BUSY) {     \
			(task)->pt_line = (uint16_t)__LINE__;                             \
			return;                                                           \
		case __LINE__:;                                                           \
		}                                                                         \
		x_sem_store_err((err_ptr),                                                \
				((task) != NULL) ? (task)->wait_status : MINI_ERR_INVAL); \
	} while (0)

#define PT_SEM_TAKE(task, sem, timeout_ms) PT_SEM_WAIT(task, sem, timeout_ms, NULL)

#define PT_END(task)         \
	}                    \
	(task)->pt_line = 0; \
	}

#ifdef CONFIG_XTASK_PREEMPT
/** @brief 创建抢占式任务 (任务池自分配)
 * @param[in] priority 优先级, 越大越优先
 * @return 任务句柄; 池满/非法返回 0
 */
x_task_handle_t x_scheduler_task_create(const char *name, uint32_t period_ms, uint32_t priority,
					void (*cb)(x_task *), void *param);

/** @brief 运行最高优先级就绪任务 (无任务时精确 WFI) */
mt_err_t x_task_run_preempt(x_scheduler *sched);

/** @brief 轮询全局抢占式调度器 */
void x_scheduler_poll(void);
#else
/** @brief 注册周期任务 (使用全局 scheduler, 调用方静态分配 TCB) */
x_task_handle_t xscheduler_task_create(x_task *task, const char *name, void (*cb)(x_task *),
				       unsigned int period_ms);

/** @brief 运行到期任务 */
mt_err_t x_task_run(x_scheduler *sched);

/** @brief 轮询全局调度器 (主循环调用) */
void x_scheduler_poll(void);
#endif

/** @brief 启动调度器: 打开 chosen TIM, 未配则用 SysTick
 * @note 必须在 mini_tree_start_tasks() 之后调用
 * @return 成功返回 MINI_OK; 两个 tick 源都不可用时返回失败码 (非 Cortex-M 通常为
 *         MINI_ERR_NOTSUPP), 此时调度器没有 tick, 任务不会运行
 */
mt_err_t xscheduler_start(void) MINI_WARN_UNUSED_RESULT;

/** @brief 通用 TIM 滴答中断入口: 清 update flag + 累加 tick (chosen TIM 模式下由板级 ISR 调用) */
void xscheduler_tim_irq_handler(void);

#ifdef __cplusplus
}
#endif

#endif /* XTASK_H */
