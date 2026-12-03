/**
 * @file xtask_preempt.c
 * @author H-000-H
 * @brief 抢占式分组优先级调度器 (O(1) CLZ 就绪组 + 时间轮管理延时与超时)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifdef CONFIG_OS_BARE
#ifdef CONFIG_XTASK_PREEMPT

#include "board_devtable.h"
#include "compiler_compat.h"
#include "device.h"
#include "dt_config_gen.h"
#include "hal_systick.h"
#include "mini_critical.h"
#include "mini_time.h"
#include "vfs-tim.h"
#include "xtask_internal.h"

/* -------------------------------------------------------------------------- */
/* 分组优先级参数 (Kconfig 控制) */
/* -------------------------------------------------------------------------- */

#ifndef CONFIG_X_PREEMPT_PRIO_LEVELS
#define CONFIG_X_PREEMPT_PRIO_LEVELS 32
#endif
#ifndef CONFIG_X_PREEMPT_PRIO_PER_GROUP
#define CONFIG_X_PREEMPT_PRIO_PER_GROUP 8
#endif
#ifndef CONFIG_X_PREEMPT_MAX_TASKS
#define CONFIG_X_PREEMPT_MAX_TASKS 8
#endif

#define X_PREEMPT_PRIO_LEVELS CONFIG_X_PREEMPT_PRIO_LEVELS
#define X_PREEMPT_PRIO_PER_GROUP CONFIG_X_PREEMPT_PRIO_PER_GROUP
#define X_PREEMPT_PRIO_GROUP (X_PREEMPT_PRIO_LEVELS / X_PREEMPT_PRIO_PER_GROUP)

#if (X_PREEMPT_PRIO_LEVELS % X_PREEMPT_PRIO_PER_GROUP) != 0
#error "X_PREEMPT_PRIO_LEVELS must be a multiple of X_PREEMPT_PRIO_PER_GROUP"
#endif
#if X_PREEMPT_PRIO_GROUP > 32
#error "X_PREEMPT_PRIO_GROUP must be <= 32 (uint32_t group bitmap)"
#endif

/* -------------------------------------------------------------------------- */
/* 数据结构 */
/* -------------------------------------------------------------------------- */

/** 抢占式任务槽位 (内嵌 x_task 作为首成员) */
struct x_preempt_task {
	x_task	task;	  /**< 基础任务 TCB (node 复用挂就绪组或时间轮) */
	uint8_t priority; /**< 0..LEVELS-1, 数值越大优先级越高 */
};

/** 抢占式调度器私有状态 */
struct x_preempt_priv {
	uint32_t	      group_bitmap;			/**< 组就绪位图 */
	list_node	      ready_head[X_PREEMPT_PRIO_GROUP]; /**< 每组一条就绪链表 */
	hal_tim_device	     *tim;	      /**< 通用定时器句柄 (SysTick 路径为 NULL) */
	uint32_t	      tick_period;    /**< 周期 ARR (WFI 后恢复, 仅通用 TIM 路径) */
	int		      tick_delay;     /**< 周期模式每次中断 tick 增量 (ms) */
	uint32_t	      oneshot_ticks;  /**< 当前 ARR 对应的 tick 增量 */
	bool		      systick_active; /**< 当前 tick 源为 SysTick */
	struct x_preempt_task task[CONFIG_X_PREEMPT_MAX_TASKS]; /**< 静态任务池 */
};

x_scheduler		     scheduler;
static struct x_preempt_priv preempt_priv;
static x_task		    *current_task;

uint32_t x_scheduler_now(void)
{
	return MINI_ATOMIC_LOAD(&scheduler.tick_count, MINI_RELAXED);
}

x_task *x_scheduler_current(void)
{
	return current_task;
}

/* -------------------------------------------------------------------------- */
/* 内部就绪队列与空闲休眠 */
/* -------------------------------------------------------------------------- */

static uint32_t prio_group(uint32_t priority)
{
	return priority / X_PREEMPT_PRIO_PER_GROUP;
}

void x_sched_ready_insert_locked(x_scheduler *sched, x_task *task)
{
	struct x_preempt_task *slot;
	uint32_t	       group;
	list_node	      *head;
	list_node	      *pos;

	MINI_UNUSED_PARAM(sched);
	if (!task)
		return;

	slot  = container_of(task, struct x_preempt_task, task);
	group = prio_group(slot->priority);
	head  = &preempt_priv.ready_head[group];
	pos   = head->next;

	while (pos != head) {
		struct x_preempt_task *cur = container_of(pos, struct x_preempt_task, task.node);
		if (cur->priority <= slot->priority)
			break;
		pos = pos->next;
	}

	task->state = X_TASK_READY;
	list_add(&task->node, pos, pos->prev);
	preempt_priv.group_bitmap |= (1U << group);
}

void x_sched_ready_remove_locked(x_scheduler *sched, x_task *task)
{
	struct x_preempt_task *slot;
	uint32_t	       group;

	MINI_UNUSED_PARAM(sched);
	if (!task)
		return;

	slot  = container_of(task, struct x_preempt_task, task);
	group = prio_group(slot->priority);
	list_del(&task->node);
	if (list_empty(&preempt_priv.ready_head[group]))
		preempt_priv.group_bitmap &= ~(1U << group);
}

static struct x_preempt_task *ready_highest_locked(void)
{
	uint32_t   group_index;
	list_node *head;

	if (preempt_priv.group_bitmap == 0U)
		return NULL;
	group_index = 31U - MINI_CLZ(preempt_priv.group_bitmap);
	head	    = &preempt_priv.ready_head[group_index];
	if (list_empty(head))
		return NULL;
	return container_of(head->next, struct x_preempt_task, task.node);
}

static void idle_wfi(void)
{
	mini_irq_state_t   irq;
	uint32_t	   remaining;
	uint32_t	   max_sleep;
	uint32_t	   arr;
	struct vfs_tim_arg tim_arg = { 0 };

	if (preempt_priv.systick_active) {
		MINI_WFI();
		return;
	}

	if (preempt_priv.tim == NULL || preempt_priv.tick_period == 0U)
		return;

	irq	  = mini_critical_enter();
	remaining = x_wheel_next_expiry_locked(&scheduler);
	mini_critical_exit(irq);

	if (remaining == 0U)
		return;

	max_sleep = 0xFFFFU / preempt_priv.tick_period;
	if (remaining > max_sleep)
		remaining = max_sleep;

	arr = preempt_priv.tick_period * remaining;
	if (arr == 0U)
		return;

	tim_arg.obj = preempt_priv.tim;
	MINI_IGNORE_RESULT(vfs_tim_fast_set_counter(&tim_arg));
	tim_arg.arr		   = arr;
	preempt_priv.oneshot_ticks = remaining;
	MINI_IGNORE_RESULT(vfs_tim_fast_set_autoreload(&tim_arg));
	MINI_WFI();

	tim_arg.value = 0U;
	if (vfs_tim_fast_get_counter(&tim_arg) == MINI_OK && tim_arg.value != 0U) {
		uint32_t elapsed = tim_arg.value / preempt_priv.tick_period;
		if (elapsed > 0U && elapsed <= preempt_priv.oneshot_ticks) {
			preempt_priv.oneshot_ticks -= elapsed;
			MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, elapsed));
		}
	}

	tim_arg.arr = preempt_priv.tick_period;
	MINI_IGNORE_RESULT(vfs_tim_fast_set_autoreload(&tim_arg));
	preempt_priv.oneshot_ticks = (uint32_t)preempt_priv.tick_delay;
}

/* -------------------------------------------------------------------------- */
/* 对外 API */
/* -------------------------------------------------------------------------- */

mini_pre_execution(MINI_PRE_EXEC_PRIO_SCHEDULER) static void xscheduler_early_init(void)
{
	uint32_t group;

	x_scheduler_init(&scheduler);
	for (group = 0U; group < X_PREEMPT_PRIO_GROUP; group++)
		list_init(&preempt_priv.ready_head[group]);
	preempt_priv.group_bitmap   = 0U;
	preempt_priv.tim	    = NULL;
	preempt_priv.tick_period    = 0U;
	preempt_priv.tick_delay	    = 1;
	preempt_priv.oneshot_ticks  = 1U;
	preempt_priv.systick_active = false;
}

mt_err_t xscheduler_start(void)
{
	mt_err_t ret;

#ifdef CHOSEN_SCHEDULER_TIM
	struct device *tick_dev = board_dev_get(CHOSEN_SCHEDULER_TIM);
	if (tick_dev != NULL && device_open(tick_dev, NULL) == MINI_OK) {
		preempt_priv.tim = vfs_tim_get_hal_dev(tick_dev);
		if (preempt_priv.tim != NULL) {
			struct vfs_tim_arg tim_arg = { 0 };
			tim_arg.obj		   = preempt_priv.tim;
			if (vfs_tim_fast_get_autoreload(&tim_arg) == MINI_OK && tim_arg.value != 0U)
				preempt_priv.tick_period = tim_arg.value;
			MINI_IGNORE_RESULT(device_get_prop_int(tick_dev, "tick_delay",
							       &preempt_priv.tick_delay));
			preempt_priv.oneshot_ticks = (uint32_t)preempt_priv.tick_delay;
			return MINI_OK;
		}
		MINI_IGNORE_RESULT(device_close(tick_dev));
	}
#endif

	ret = hal_systick_init(DTC_GEN_TICK_RATE_HZ);
	if (ret != MINI_OK)
		return ret;

	preempt_priv.tim	    = NULL;
	preempt_priv.systick_active = true;
	int delay		    = 1000 / DTC_GEN_TICK_RATE_HZ;
	preempt_priv.tick_delay	    = (delay >= 1) ? delay : 1;

	return MINI_OK;
}

void hal_systick_irq_handler(void)
{
	MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, (unsigned int)preempt_priv.tick_delay));
}

void xscheduler_tim_irq_handler(void)
{
	if (preempt_priv.tim == NULL)
		return;

	struct vfs_tim_arg tim_arg = { 0 };
	tim_arg.obj		   = preempt_priv.tim;
	if (vfs_tim_fast_clear_update_flag(&tim_arg) == MINI_OK)
		MINI_IGNORE_RESULT(
			x_scheduler_tick(&scheduler, (unsigned int)preempt_priv.oneshot_ticks));
}

x_task_handle_t x_scheduler_task_create(const char *name, uint32_t period_ms, uint32_t priority,
					void (*cb)(x_task *), void *param)
{
	struct x_preempt_task *slot = NULL;
	x_task		      *task;
	mini_irq_state_t       irq;
	uint32_t	       index;

	MINI_UNUSED_PARAM(param);
	if (!cb || !name || priority >= X_PREEMPT_PRIO_LEVELS)
		return 0U;

	irq = mini_critical_enter();
	for (index = 0U; index < CONFIG_X_PREEMPT_MAX_TASKS; index++) {
		if (preempt_priv.task[index].task.state == X_TASK_IDLE &&
		    preempt_priv.task[index].task.name == NULL) {
			slot = &preempt_priv.task[index];
			break;
		}
	}
	if (!slot) {
		mini_critical_exit(irq);
		return 0U;
	}

	task	       = &slot->task;
	task->name     = name;
	task->xTask_cb = cb;
	slot->priority = (uint8_t)priority;
	MINI_ATOMIC_STORE(&task->period, period_ms, MINI_RELAXED);
	task->wheel_round = 0U;
	task->pt_line	  = 0U;
	task->wheel_slot  = X_TICK_WHEEL_NONE;
	task->state	  = X_TASK_IDLE;
	task->wait_status = MINI_OK;
	task->wait_list	  = NULL;
	list_init(&task->node);
	list_init(&task->wait_node);

	if (period_ms == 0U)
		x_sched_ready_insert_locked(&scheduler, task);
	else
		x_wheel_insert_locked(&scheduler, task, period_ms, X_TASK_SLEEPING);
	mini_critical_exit(irq);

	return (x_task_handle_t)(uintptr_t)task;
}

mt_err_t x_scheduler_tick(x_scheduler *sched, unsigned int ms)
{
	x_scheduler	*target = (sched != NULL) ? sched : &scheduler;
	mini_irq_state_t irq;

	if (ms == 0U)
		return MINI_OK;

	irq = mini_critical_enter();
	MINI_ATOMIC_ADD_FETCH(&target->tick_count, ms, MINI_RELAXED);
	x_wheel_advance_locked(target, ms);
	mini_critical_exit(irq);
	return MINI_OK;
}

mt_err_t x_task_run_preempt(x_scheduler *sched)
{
	x_scheduler	      *target = (sched != NULL) ? sched : &scheduler;
	struct x_preempt_task *slot;
	mini_irq_state_t       irq;

	irq  = mini_critical_enter();
	slot = ready_highest_locked();
	if (slot == NULL) {
		mini_critical_exit(irq);
		idle_wfi();
		return MINI_OK;
	}

	x_sched_ready_remove_locked(target, &slot->task);
	slot->task.state = X_TASK_RUNNING;
	x_sched_active_set(target);
	mini_critical_exit(irq);

	if (slot->task.xTask_cb) {
		current_task = &slot->task;
		slot->task.xTask_cb(&slot->task);
		current_task = NULL;
	}

	irq = mini_critical_enter();
	if (slot->task.state == X_TASK_RUNNING) {
		if (slot->task.pt_line == 0U) {
			uint32_t period = MINI_ATOMIC_LOAD(&slot->task.period, MINI_RELAXED);
			if (period > 0U)
				x_wheel_insert_locked(target, &slot->task, period, X_TASK_SLEEPING);
			else
				x_sched_ready_insert_locked(target, &slot->task);
		} else {
			x_sched_ready_insert_locked(target, &slot->task);
		}
	}
	mini_critical_exit(irq);
	return MINI_OK;
}

void x_scheduler_poll(void)
{
	MINI_IGNORE_RESULT(x_task_run_preempt(&scheduler));
}

#endif /* CONFIG_XTASK_PREEMPT */
#endif /* CONFIG_OS_BARE */
