/**
 * @file xtask_sem.c
 * @author H-000-H
 * @brief 裸机时间轮管理与基于协程+侵入式链表的计数/二值信号量实现
 * @note  时间轮槽与圈数算法同 mini-os schedule.c, 唤醒/超时均为 O(1) 链表摘挂
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "compiler_compat.h"

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)

#include "hal_amp.h"
#include "mini_critical.h"
#include "xtask_internal.h"

static x_scheduler *s_active_sched = &scheduler;

x_scheduler *x_sched_active_get(void)
{
	return (s_active_sched != NULL) ? s_active_sched : &scheduler;
}

void x_sched_active_set(x_scheduler *sched)
{
	s_active_sched = (sched != NULL) ? sched : &scheduler;
}

/* -------------------------------------------------------------------------- */
/* 时间轮核心 (调用方须持临界区锁)                                             */
/* -------------------------------------------------------------------------- */

void x_wheel_insert_locked(x_scheduler *sched, x_task *task, uint32_t ticks, uint8_t state)
{
	uint32_t slot;
	uint32_t round;

	if (!sched || !task || ticks == 0U)
		return;

	slot  = (sched->wheel_cursor + ticks) & X_TICK_WHEEL_MASK;
	round = (ticks - 1U) >> mini_ctz(X_TICK_WHEEL);

	task->wheel_round = round;
	task->wheel_slot  = (uint8_t)slot;
	task->state	  = state;
	list_add_tail(&task->node, &sched->wheel[slot]);
}

void x_wheel_remove_locked(x_task *task)
{
	if (!task || task->wheel_slot >= X_TICK_WHEEL)
		return;

	list_del(&task->node);
	task->wheel_round = 0U;
	task->wheel_slot  = X_TICK_WHEEL_NONE;
}

static void x_sem_wake_task_locked(x_scheduler *sched, x_task *task, mt_err_t status)
{
	list_del(&task->wait_node);
	task->wait_list	  = NULL;
	task->wait_status = status;
	if (task->wheel_slot < X_TICK_WHEEL)
		x_wheel_remove_locked(task);
	x_sched_ready_insert_locked(sched, task);
}

void x_wheel_advance_locked(x_scheduler *sched, uint32_t ms)
{
	uint32_t step;

	if (!sched || ms == 0U)
		return;

	for (step = 0U; step < ms; step++) {
		list_node *bucket;
		list_node *pos;
		list_node *next;

		sched->wheel_cursor = (sched->wheel_cursor + 1U) & X_TICK_WHEEL_MASK;
		bucket		    = &sched->wheel[sched->wheel_cursor];

		for (pos = bucket->next; pos != bucket; pos = next) {
			x_task *task = container_of(pos, x_task, node);
			next	     = pos->next;

			if (task->wheel_round > 0U) {
				task->wheel_round--;
				continue;
			}

			list_del(&task->node);
			task->wheel_slot = X_TICK_WHEEL_NONE;

			if (task->wait_list != NULL)
				x_sem_wake_task_locked(sched, task, MINI_ERR_TIMEOUT);
			else
				x_sched_ready_insert_locked(sched, task);
		}
	}
}

uint32_t x_wheel_next_expiry_locked(const x_scheduler *sched)
{
	uint32_t earliest = UINT32_MAX;
	uint32_t slot;

	if (!sched)
		return 0U;

	for (slot = 0U; slot < X_TICK_WHEEL; slot++) {
		const list_node *bucket = &sched->wheel[slot];
		const list_node *pos;
		uint32_t	 dist;

		if (list_empty(bucket))
			continue;

		dist = (slot - sched->wheel_cursor) & X_TICK_WHEEL_MASK;
		if (dist == 0U)
			dist = X_TICK_WHEEL;

		for (pos = bucket->next; pos != bucket; pos = pos->next) {
			const x_task *task   = container_of(pos, x_task, node);
			uint32_t      remain = dist + task->wheel_round * X_TICK_WHEEL;
			if (remain < earliest)
				earliest = remain;
		}
	}

	return (earliest == UINT32_MAX) ? 0U : earliest;
}

void x_task_delay_park(x_task *task, uint32_t ms)
{
	mini_irq_state_t irq;

	if (!task || ms == 0U)
		return;

	irq = mini_critical_enter();
	x_wheel_insert_locked(x_sched_active_get(), task, ms, X_TASK_SLEEPING);
	mini_critical_exit(irq);
}

void xscheduler_task_remove(x_task *task)
{
	mini_irq_state_t irq;
	x_scheduler	*sched;

	if (!task)
		return;

	irq   = mini_critical_enter();
	sched = x_sched_active_get();

	if (task->wait_list != NULL) {
		list_del(&task->wait_node);
		task->wait_list = NULL;
	}
	if (task->wheel_slot < X_TICK_WHEEL)
		x_wheel_remove_locked(task);
	else if (task->state == X_TASK_READY)
		x_sched_ready_remove_locked(sched, task);

	task->state = X_TASK_IDLE;
	mini_critical_exit(irq);
}

/* -------------------------------------------------------------------------- */
/* 裸机协程信号量 (侵入式等待链表 + 时间轮超时)                                */
/* -------------------------------------------------------------------------- */

mt_err_t x_sem_init(x_sem_t *sem, uint16_t max_count, uint16_t init_count)
{
	if (!sem || max_count == 0U || init_count > max_count)
		return MINI_ERR_INVAL;

	sem->count     = init_count;
	sem->max_count = max_count;
	list_init(&sem->wait_list);
	return MINI_OK;
}

mt_err_t x_sem_init_binary(x_sem_t *sem)
{
	return x_sem_init(sem, 1U, 0U);
}

mt_err_t x_sem_try_take(x_sem_t *sem)
{
	mini_irq_state_t irq;

	if (!sem || sem->max_count == 0U)
		return MINI_ERR_INVAL;

	irq = mini_critical_enter();
	if (sem->count > 0U) {
		sem->count--;
		mini_critical_exit(irq);
		return MINI_OK;
	}
	mini_critical_exit(irq);
	return MINI_ERR_TIMEOUT;
}

mt_err_t x_sem_wait_begin(x_task *task, x_sem_t *sem, uint32_t timeout_ms)
{
	mini_irq_state_t irq;
	x_scheduler	*sched;

	if (!task || !sem || sem->max_count == 0U) {
		if (task)
			task->wait_status = MINI_ERR_INVAL;
		return MINI_ERR_INVAL;
	}
	if (hal_is_in_isr()) {
		task->wait_status = MINI_ERR_ISR;
		return MINI_ERR_ISR;
	}

	irq = mini_critical_enter();
	if (sem->count > 0U) {
		sem->count--;
		task->wait_status = MINI_OK;
		mini_critical_exit(irq);
		return MINI_OK;
	}

	if (timeout_ms == 0U) {
		task->wait_status = MINI_ERR_TIMEOUT;
		mini_critical_exit(irq);
		return MINI_ERR_TIMEOUT;
	}

	sched		  = x_sched_active_get();
	task->state	  = X_TASK_BLOCKED;
	task->wait_list	  = &sem->wait_list;
	task->wait_status = MINI_ERR_TIMEOUT;
	list_add_tail(&task->wait_node, &sem->wait_list);

	if (timeout_ms != X_WAIT_FOREVER)
		x_wheel_insert_locked(sched, task, timeout_ms, X_TASK_BLOCKED);

	mini_critical_exit(irq);
	return MINI_ERR_BUSY;
}

static mt_err_t x_sem_give_common(x_sem_t *sem)
{
	mini_irq_state_t irq;

	if (!sem || sem->max_count == 0U)
		return MINI_ERR_INVAL;

	irq = mini_critical_enter();
	if (!list_empty(&sem->wait_list)) {
		x_task *waiter = container_of(sem->wait_list.next, x_task, wait_node);
		x_sem_wake_task_locked(x_sched_active_get(), waiter, MINI_OK);
		mini_critical_exit(irq);
		return MINI_OK;
	}

	if (sem->count >= sem->max_count) {
		mini_critical_exit(irq);
		return MINI_ERR_BUSY;
	}

	sem->count++;
	mini_critical_exit(irq);
	return MINI_OK;
}

mt_err_t x_sem_give(x_sem_t *sem)
{
	return x_sem_give_common(sem);
}

mt_err_t x_sem_give_isr(x_sem_t *sem)
{
	return x_sem_give_common(sem);
}

mt_err_t x_sem_get_count(x_sem_t *sem, uint16_t *out_count)
{
	mini_irq_state_t irq;

	if (!sem || !out_count || sem->max_count == 0U)
		return MINI_ERR_INVAL;

	irq	   = mini_critical_enter();
	*out_count = sem->count;
	mini_critical_exit(irq);
	return MINI_OK;
}

void x_sem_destroy(x_sem_t *sem)
{
	mini_irq_state_t irq;
	x_scheduler	*sched;

	if (!sem)
		return;

	irq   = mini_critical_enter();
	sched = x_sched_active_get();
	while (!list_empty(&sem->wait_list)) {
		x_task *waiter = container_of(sem->wait_list.next, x_task, wait_node);
		x_sem_wake_task_locked(sched, waiter, MINI_ERR_IO);
	}
	sem->count     = 0U;
	sem->max_count = 0U;
	mini_critical_exit(irq);
}

#endif /* CONFIG_OS_BARE && !CONFIG_XTASK_NONE */
