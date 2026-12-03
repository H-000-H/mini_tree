/**
 * @file xtask_coop.c
 * @author H-000-H
 * @brief 协调式时间片调度器 (O(1) 就绪队列 + 时间轮管理延时与周期)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifdef CONFIG_OS_BARE
#ifndef CONFIG_XTASK_PREEMPT

#include "board_devtable.h"
#include "compiler_compat.h"
#include "device.h"
#include "dt_config_gen.h"
#include "hal_systick.h"
#include "mini_critical.h"
#include "vfs-tim.h"
#include "xtask_internal.h"

struct x_coop_priv {
	hal_tim_device *tim;	    /**< 定时器 (xscheduler_start 绑定) */
	int		tick_delay; /**< 每次中断 tick 增量 */
};

static struct x_coop_priv coop_priv;

x_scheduler scheduler;

static x_task *current_task;

uint32_t x_scheduler_now(void)
{
	return MINI_ATOMIC_LOAD(&x_sched_active_get()->tick_count, MINI_RELAXED);
}

x_task *x_scheduler_current(void)
{
	return current_task;
}

void x_sched_ready_insert_locked(x_scheduler *sched, x_task *task)
{
	if (!sched || !task)
		return;
	task->state = X_TASK_READY;
	list_add_tail(&task->node, &sched->ready_head);
}

void x_sched_ready_remove_locked(x_scheduler *sched, x_task *task)
{
	MINI_UNUSED_PARAM(sched);
	if (!task)
		return;
	list_del(&task->node);
}

mini_pre_execution(MINI_PRE_EXEC_PRIO_SCHEDULER) static void xscheduler_early_init(void)
{
	x_scheduler_init(&scheduler);
	coop_priv.tim	     = NULL;
	coop_priv.tick_delay = 1;
}

/**
 * @brief 启动 tick 源: chosen TIM 显式覆盖优先, 否则默认 SysTick
 */
mt_err_t xscheduler_start(void)
{
	mt_err_t ret;

#ifdef CHOSEN_SCHEDULER_TIM
	struct device *tick_dev = board_dev_get(CHOSEN_SCHEDULER_TIM);
	if (tick_dev != NULL && device_open(tick_dev, NULL) == MINI_OK) {
		coop_priv.tim = vfs_tim_get_hal_dev(tick_dev);
		if (coop_priv.tim != NULL) {
			MINI_IGNORE_RESULT(
				device_get_prop_int(tick_dev, "tick_delay", &coop_priv.tick_delay));
			return MINI_OK;
		}
		MINI_IGNORE_RESULT(device_close(tick_dev));
	}
#endif

	ret = hal_systick_init(DTC_GEN_TICK_RATE_HZ);
	if (ret != MINI_OK)
		return ret;

	coop_priv.tim	     = NULL;
	int delay	     = 1000 / DTC_GEN_TICK_RATE_HZ;
	coop_priv.tick_delay = (delay >= 1) ? delay : 1;

	return MINI_OK;
}

void hal_systick_irq_handler(void)
{
	MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, (unsigned int)coop_priv.tick_delay));
}

void xscheduler_tim_irq_handler(void)
{
	if (coop_priv.tim == NULL)
		return;

	struct vfs_tim_arg tim_arg = { 0 };
	tim_arg.obj		   = coop_priv.tim;
	if (vfs_tim_fast_clear_update_flag(&tim_arg) == MINI_OK)
		MINI_IGNORE_RESULT(
			x_scheduler_tick(&scheduler, (unsigned int)coop_priv.tick_delay));
}

x_task_handle_t xscheduler_task_create(x_task *task, const char *name, void (*cb)(x_task *),
				       unsigned int period_ms)
{
	mini_irq_state_t irq;

	if (!task || !cb || !name)
		return 0U;

	task->name     = name;
	task->xTask_cb = cb;
	MINI_ATOMIC_STORE(&task->period, period_ms, MINI_RELAXED);
	task->wheel_round = 0U;
	task->pt_line	  = 0U;
	task->wheel_slot  = X_TICK_WHEEL_NONE;
	task->state	  = X_TASK_IDLE;
	task->wait_status = MINI_OK;
	task->wait_list	  = NULL;
	list_init(&task->node);
	list_init(&task->wait_node);

	irq = mini_critical_enter();
	if (period_ms == 0U)
		x_sched_ready_insert_locked(&scheduler, task);
	else
		x_wheel_insert_locked(&scheduler, task, period_ms, X_TASK_SLEEPING);
	mini_critical_exit(irq);

	return (x_task_handle_t)(uintptr_t)task;
}

mt_err_t x_scheduler_tick(x_scheduler *sched, unsigned int ms)
{
	mini_irq_state_t irq;

	if (!sched)
		return MINI_ERR_INVAL;
	if (ms == 0U)
		return MINI_OK;

	irq = mini_critical_enter();
	MINI_ATOMIC_ADD_FETCH(&sched->tick_count, ms, MINI_RELAXED);
	x_wheel_advance_locked(sched, ms);
	mini_critical_exit(irq);
	return MINI_OK;
}

mt_err_t x_task_run(x_scheduler *sched)
{
	list_node	 batch_head;
	mini_irq_state_t irq;

	if (!sched)
		return MINI_ERR_INVAL;

	irq = mini_critical_enter();
	if (list_empty(&sched->ready_head)) {
		mini_critical_exit(irq);
		return MINI_OK;
	}

	/* O(1) 摘取当前就绪批次, 防止 period==0 任务在单次 poll 中无限自旋 */
	batch_head.next	      = sched->ready_head.next;
	batch_head.prev	      = sched->ready_head.prev;
	batch_head.next->prev = &batch_head;
	batch_head.prev->next = &batch_head;
	list_init(&sched->ready_head);
	x_sched_active_set(sched);
	mini_critical_exit(irq);

	while (!list_empty(&batch_head)) {
		x_task *task;

		irq  = mini_critical_enter();
		task = container_of(batch_head.next, struct x_task, node);
		list_del(&task->node);
		task->state = X_TASK_RUNNING;
		mini_critical_exit(irq);

		current_task = task;
		if (task->xTask_cb)
			task->xTask_cb(task);
		current_task = NULL;

		irq = mini_critical_enter();
		/* 回调中若已通过 PT_DELAY / PT_SEM_WAIT 进入 SLEEPING/BLOCKED (或已被 ISR 唤醒回
		 * READY), 其链表位置已安顿完毕; 仅在仍为 RUNNING 时按完成态或让出态归位 */
		if (task->state == X_TASK_RUNNING) {
			if (task->pt_line == 0U) {
				uint32_t period = MINI_ATOMIC_LOAD(&task->period, MINI_RELAXED);
				if (period > 0U)
					x_wheel_insert_locked(sched, task, period, X_TASK_SLEEPING);
				else
					x_sched_ready_insert_locked(sched, task);
			} else {
				x_sched_ready_insert_locked(sched, task);
			}
		}
		mini_critical_exit(irq);
	}

	return MINI_OK;
}

void x_scheduler_poll(void)
{
	MINI_IGNORE_RESULT(x_task_run(&scheduler));
}

#endif /* !CONFIG_XTASK_PREEMPT */
#endif /* CONFIG_OS_BARE */
