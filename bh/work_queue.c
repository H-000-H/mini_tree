/**
 * @file work_queue.c
 * @author H-000-H
 * @brief 工作队列实现 (中断下半部延迟执行: Kconfig 优先级桶 + 纯 CAS 无锁 MPSC 同级 FIFO
 * 链表 + CLZ 寻优 + container_of)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "work_queue.h"

#include "compiler_compat.h"
#include "mini_backend.h"
#include "status.h"
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
#include "xtask.h"
#endif

/** @brief 节点状态枚举 CAS 流转, 保证同一节点不重复入链 */
enum {
	WQ_STATE_IDLE	   = 0U, /**< 空闲态 */
	WQ_STATE_PENDING   = 1U, /**< 已挂在 ic_head 或 fifo_head 中等待执行 */
	WQ_STATE_EXECUTING = 2U, /**< Worker 正在执行回调 fn() */
	WQ_STATE_RERUN	   = 3U, /**< fn() 执行期间再次 submit, 返回后自动补入同级队尾 */
};

/**
 * @brief 隐藏在 .c 内部的全局控制块 默认 8 级优先级, 静态桶开销小
 * @note  - ic_head[p]  : ISR/生产者侧通过 CAS 无锁头插压栈 (LIFO 收集, 零临界区);
 *        - fifo_head[p]: 单一 Worker 私有同级队列, 每次用 atomic_exchange 摘取 ic_head[p]
 *                        整串反转后尾接至 fifo_tail[p], 严格还原同级 FIFO
 * 顺序并支持逐个弹出以响应高优插队。
 */
struct wq_ctrl {
	MINI_ATOMIC_UINT        prio_bitmap;			/**< 非空优先级位图 (CLZ 寻优) */
	bh_work_queue_node_t   *ic_head[BH_WORK_QUEUE_PRIO_LEVELS];	/**< 多生产者 CAS 无锁入链栈顶 */
	bh_work_queue_node_t   *fifo_head[BH_WORK_QUEUE_PRIO_LEVELS]; /**< 消费者私有同级 FIFO 队头 */
	bh_work_queue_node_t   *fifo_tail[BH_WORK_QUEUE_PRIO_LEVELS]; /**< 消费者私有同级 FIFO 队尾 */
#if !defined(CONFIG_OS_BARE)
	uint8_t		    sem_storage[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);
	mini_sem_t	   *sem;
	mini_task_handle_t  worker;
#elif !defined(CONFIG_XTASK_NONE)
	x_sem_t sem;
#ifndef CONFIG_XTASK_PREEMPT
	x_task worker_task;
#endif
#endif
	bool inited;
	bool started;
};

static struct wq_ctrl s_wq;

/* -------------------------------------------------------------------------- */
/* 纯 CAS 位图与无锁 MPSC 同级链表操作                                         */
/* -------------------------------------------------------------------------- */

static bool wq_bitmap_set_cas(MINI_ATOMIC_UINT *bmp, uint32_t bit)
{
	uint32_t old = MINI_ATOMIC_LOAD(bmp, MINI_RELAXED);

	for (;;) {
		if ((old & bit) != 0U)
			return true;
		if (MINI_ATOMIC_CAS(bmp, &old, old | bit, MINI_ACQ_REL, MINI_RELAXED))
			return false;
	}
}


static void wq_bitmap_clear_cas(MINI_ATOMIC_UINT *bmp, uint32_t bit)
{
	uint32_t old = MINI_ATOMIC_LOAD(bmp, MINI_RELAXED);

	while ((old & bit) != 0U) {
		if (MINI_ATOMIC_CAS(bmp, &old, old & ~bit, MINI_ACQ_REL, MINI_RELAXED))
			break;
	}
}

/** @brief 消费者私有: 将单节点尾插入 fifo_head[prio] */
static void wq_fifo_append_one(uint32_t prio, bh_work_queue_node_t *node)
{
	node->next = NULL;
	if (s_wq.fifo_head[prio] == NULL) {
		s_wq.fifo_head[prio] = node;
		s_wq.fifo_tail[prio] = node;
	} else {
		s_wq.fifo_tail[prio]->next = node;
		s_wq.fifo_tail[prio]	   = node;
	}
}

/**
 * @brief 消费者私有(下半同级链表自己读)
 * @details
	- 原理 : 时间投入的必然是LIFO(类栈) 反转后就是FIFO
	- 实现 : 原子摘取 ic_head[prio] 整条 LIFO 链, 原地反转为 FIFO 后尾接到 fifo_head[prio]
	- C->B->A  raw　＝　null
 先原子吃掉原来的头　raw　＝　C（很安全链表头就是全部（可以这样看作））
	- 然后反转链表　A->B->C（暂存　头插）
	- 最后头就是　A->（Ｂ－＞Ｃ　．．．后面自动跟随）
 */
static void wq_harvest_incoming(uint32_t prio)
{
	bh_work_queue_node_t *raw =
		MINI_ATOMIC_EXCHANGE(&s_wq.ic_head[prio], (bh_work_queue_node_t *)NULL, MINI_ACQ_REL);
	bh_work_queue_node_t *rev_head = NULL;
	bh_work_queue_node_t *rev_tail = raw;

	if (raw == NULL)
		return;

	/* LIFO 链首节点即为最晚到达者 (反转后成为新队尾) */
	while (raw != NULL) {
		bh_work_queue_node_t *next = raw->next;
		raw->next		= rev_head;
		rev_head		= raw;
		raw			= next;
	}

	if (s_wq.fifo_head[prio] == NULL) {
		s_wq.fifo_head[prio] = rev_head;
		s_wq.fifo_tail[prio] = rev_tail;
	} else {
		s_wq.fifo_tail[prio]->next = rev_head;
		s_wq.fifo_tail[prio]	   = rev_tail;
	}
}

/**
 * @brief 无锁弹出当前全局最高优先级队列的队头节点 (每次仅弹 1 个, 保证更高优到达时下轮立即抢占)
 */
static bh_work_queue_node_t *wq_pop_highest_fifo(void)
{
	for (;;) {
		uint32_t	   bmp = MINI_ATOMIC_LOAD(&s_wq.prio_bitmap, MINI_ACQUIRE);
		uint32_t	   prio;
		uint32_t	   bit;
		bh_work_queue_node_t *node;

		if (bmp == 0U)
			return NULL;

		prio = 31U - mini_clz(bmp);
		bit  = 1U << prio;

		/* 先清位再收割 ic_head[prio]:
		 * 若期间新 ISR 压栈并重设 bit, 绝不会漏掉新节点;
		 * 若本桶弹出 1 个后仍有剩余同级节点, 立即重设 bit 供后续轮次继续消费。 */
		if (s_wq.fifo_head[prio] == NULL) {
			wq_bitmap_clear_cas(&s_wq.prio_bitmap, bit);
			wq_harvest_incoming(prio);
			if (s_wq.fifo_head[prio] == NULL)
				continue;
		} else {
			wq_harvest_incoming(prio);
		}

		node		      = s_wq.fifo_head[prio];
		s_wq.fifo_head[prio] = node->next;
		if (s_wq.fifo_head[prio] == NULL) {
			s_wq.fifo_tail[prio] = NULL;
			/* 再次收割可能刚刚到达的同级节点; 若彻底空则清位, 否则补置位 */
			wq_bitmap_clear_cas(&s_wq.prio_bitmap, bit);
			wq_harvest_incoming(prio);
			if (s_wq.fifo_head[prio] != NULL)
				(void)wq_bitmap_set_cas(&s_wq.prio_bitmap, bit);
		} else {
			(void)wq_bitmap_set_cas(&s_wq.prio_bitmap, bit);
		}

		node->next = NULL;
		return node;
	}
}

static void wq_drain_pending(void)
{
	if (!s_wq.inited || bh_work_queue_in_isr())
		return;

	for (;;) {
		bh_work_queue_node_t *node = wq_pop_highest_fifo();
		bh_work_queue_fn_t    fn;
		uint8_t		   expected;

		if (node == NULL)
			break;

		MINI_ATOMIC_STORE(&node->state, (uint8_t)WQ_STATE_EXECUTING, MINI_RELEASE);

		fn = MINI_ATOMIC_LOAD(&node->tok.fn, MINI_ACQUIRE);
		if (fn != NULL)
			fn(node->arg);

		expected = (uint8_t)WQ_STATE_EXECUTING;
		if (!MINI_ATOMIC_CAS(&node->state, &expected, (uint8_t)WQ_STATE_IDLE, MINI_ACQ_REL,
				     MINI_ACQUIRE)) {
			/* 回调执行期间再次触发 (RERUN): 先收割期间先到的同级项, 再将自身尾插补跑 */
			uint32_t prio = (node->prio < BH_WORK_QUEUE_PRIO_LEVELS)
						? (uint32_t)node->prio
						: BH_WORK_QUEUE_PRIO_HIGHEST;
			MINI_ATOMIC_STORE(&node->state, (uint8_t)WQ_STATE_PENDING, MINI_RELEASE);
			wq_harvest_incoming(prio);
			wq_fifo_append_one(prio, node);
			(void)wq_bitmap_set_cas(&s_wq.prio_bitmap, 1U << prio);
		}
	}
}

#if !defined(CONFIG_OS_BARE)
static void wq_rtos_worker_entry(void *arg)
{
	MINI_UNUSED_PARAM(arg);
	if (s_wq.sem == NULL)
		return;

	for (;;) {
		if (mini_sem_wait(s_wq.sem, MINI_WAIT_FOREVER) != MINI_OK)
			continue;
		wq_drain_pending();
	}
}
#elif !defined(CONFIG_XTASK_NONE)
static void wq_xtask_worker_entry(x_task *task)
{
	PT_BEGIN(task);
	for (;;) {
		PT_SEM_TAKE(task, &s_wq.sem, X_WAIT_FOREVER);
		wq_drain_pending();
	}
	PT_END(task);
}
#endif

/* -------------------------------------------------------------------------- */
/* 对外 API 实现                                                              */
/* -------------------------------------------------------------------------- */

void bh_work_queue_init(void)
{
	uint32_t idx;

	if (s_wq.inited)
		return;

	MINI_ATOMIC_STORE(&s_wq.prio_bitmap, 0U, MINI_RELAXED);
	for (idx = 0U; idx < BH_WORK_QUEUE_PRIO_LEVELS; idx++) {
		s_wq.ic_head[idx]   = NULL;
		s_wq.fifo_head[idx] = NULL;
		s_wq.fifo_tail[idx] = NULL;
	}
	s_wq.started = false;

#if !defined(CONFIG_OS_BARE)
	s_wq.sem    = NULL;
	s_wq.worker = NULL;
	if (mini_sem_create_binary_static(&s_wq.sem, s_wq.sem_storage, sizeof(s_wq.sem_storage)) !=
		    MINI_OK ||
	    s_wq.sem == NULL) {
		return;
	}
#elif !defined(CONFIG_XTASK_NONE)
	if (x_sem_init_binary(&s_wq.sem) != MINI_OK)
		return;
#endif

	s_wq.inited = true;
}

mini_pre_execution(MINI_PRE_EXEC_PRIO_IRQ_BOTTOM) static void bh_work_queue_pool_init(void)
{
	bh_work_queue_init();
}

mt_err_t bh_work_queue_start(void)
{
	if (bh_work_queue_in_isr())
		return MINI_ERR_ISR;
	if (!s_wq.inited) {
		bh_work_queue_init();
		if (!s_wq.inited)
			return MINI_ERR_NOMEM;
	}
	if (s_wq.started)
		return MINI_OK;

#if !defined(CONFIG_OS_BARE)
	{
		mt_err_t ret = mini_task_create_handle(
			BH_WORK_QUEUE_TASK_NAME, BH_WORK_QUEUE_TASK_STACK_SIZE, BH_WORK_QUEUE_TASK_PRIORITY,
			wq_rtos_worker_entry, NULL, 0, &s_wq.worker);
		if (ret == MINI_OK)
			s_wq.started = true;
		return ret;
	}
#elif !defined(CONFIG_XTASK_NONE)
#ifdef CONFIG_XTASK_PREEMPT
	{
		uint32_t top_prio = 31U;
#ifdef CONFIG_X_PREEMPT_PRIO_LEVELS
		top_prio = (uint32_t)(CONFIG_X_PREEMPT_PRIO_LEVELS - 1);
#endif
		if (x_scheduler_task_create(BH_WORK_QUEUE_TASK_NAME, 0U, top_prio,
					    wq_xtask_worker_entry, NULL) == 0U) {
			return MINI_ERR_NOMEM;
		}
	}
#else
	if (xscheduler_task_create(&s_wq.worker_task, BH_WORK_QUEUE_TASK_NAME, wq_xtask_worker_entry,
				   0U) == 0U) {
		return MINI_ERR_NOMEM;
	}
#endif
	s_wq.started = true;
	return MINI_OK;
#else
	return MINI_ERR_NOTSUPP;
#endif
}

bh_work_queue_handle_t bh_work_queue_bind(bh_work_queue_node_t *node, bh_work_queue_fn_t fn, void *arg,
				    uint8_t prio)
{
	if (!node || !fn)
		return NULL;
	if (!s_wq.inited && !bh_work_queue_in_isr())
		bh_work_queue_init();

	node->arg  = arg;
	node->next = NULL;
	node->prio = (prio < BH_WORK_QUEUE_PRIO_LEVELS) ? prio : (uint8_t)BH_WORK_QUEUE_PRIO_HIGHEST;
	MINI_ATOMIC_STORE(&node->state, (uint8_t)WQ_STATE_IDLE, MINI_RELAXED);
	MINI_ATOMIC_STORE(&node->tok.fn, fn, MINI_RELEASE);
	return &node->tok;
}

mt_err_t bh_work_queue_submit(bh_work_queue_handle_t handle)
{
	bh_work_queue_node_t *node;
	bh_work_queue_node_t *old_head;
	uint32_t	   prio;
	uint8_t		   st;

	if (handle == NULL || !s_wq.inited)
		return MINI_ERR_INVAL;

	node = container_of(handle, bh_work_queue_node_t, tok);
	if (MINI_ATOMIC_LOAD(&node->tok.fn, MINI_ACQUIRE) == NULL)
		return MINI_ERR_INVAL;

	/* 1. 纯 CAS 推进节点状态: IDLE -> PENDING 唯一获得入链权; EXECUTING -> RERUN 标记补跑 */
	st = MINI_ATOMIC_LOAD(&node->state, MINI_ACQUIRE);
	for (;;) {
		if (st == (uint8_t)WQ_STATE_PENDING || st == (uint8_t)WQ_STATE_RERUN)
			return MINI_OK;
		if (st == (uint8_t)WQ_STATE_EXECUTING) {
			if (MINI_ATOMIC_CAS(&node->state, &st, (uint8_t)WQ_STATE_RERUN, MINI_ACQ_REL,
					    MINI_ACQUIRE))
				return MINI_OK;
			continue;
		}
		if (MINI_ATOMIC_CAS(&node->state, &st, (uint8_t)WQ_STATE_PENDING, MINI_ACQ_REL,
				    MINI_ACQUIRE)) {
			break;
		}
	}

	/* 2. 纯 CAS 无锁头插进入对应优先级的同级链 ic_head[prio] */
	prio	 = (node->prio < BH_WORK_QUEUE_PRIO_LEVELS) ? (uint32_t)node->prio
							  : BH_WORK_QUEUE_PRIO_HIGHEST;
	old_head = MINI_ATOMIC_LOAD(&s_wq.ic_head[prio], MINI_RELAXED);
	do {
		node->next = old_head;
	} while (
		!MINI_ATOMIC_CAS(&s_wq.ic_head[prio], &old_head, node, MINI_RELEASE, MINI_RELAXED));

	/* 3. 置位非空优先级位图并唤醒 Worker。
	 * 二值信号量 post 幂等，即便该位原本已置位也必须唤醒一次：
	 * Worker 可能刚把上一批消费完、已阻塞在 sem_wait，而位图尚未及时清除，
	 * 此时提前 return 会让这一批永久滞留（丢唤醒）。 */
	(void)wq_bitmap_set_cas(&s_wq.prio_bitmap, 1U << prio);

#if !defined(CONFIG_OS_BARE)
	if (s_wq.sem != NULL) {
		if (bh_work_queue_in_isr()) {
			bool yield_req = false;
			MINI_IGNORE_RESULT(mini_sem_post_from_isr(s_wq.sem, &yield_req));
			mini_yield_from_isr(yield_req);
		} else {
			MINI_IGNORE_RESULT(mini_sem_post(s_wq.sem));
		}
	}
#elif !defined(CONFIG_XTASK_NONE)
	MINI_IGNORE_RESULT(x_sem_give_isr(&s_wq.sem));
#endif

	return MINI_OK;
}

bool bh_work_queue_inited(void)
{
	return s_wq.inited;
}

void bh_work_queue_poll(void)
{
	wq_drain_pending();
}
