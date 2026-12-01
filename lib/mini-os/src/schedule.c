/**
 * @file schedule.c
 * @author H-000-H
 * @brief Scheduler, CBS/GRUB deadline accounting, thread time wheel, and sync-wait implementation
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <schedule.h>

#include "minierr.h"
#include <list.h>
#include <mini_config.h>
#include <port.h>
#include <redef.h>
#include <semaphore.h>
#include <thread.h>
#include <timer.h>

mini_os_uint32_t g_priority = 0u;
mini_os_list_t   g_ready_running_list[MINI_OS_PRIORITY];

extern mini_os_thread_t* mini_os_current_thread;

static mini_os_uint8_t s_current_priority = 0;

mini_os_uint32_t g_global_tick = 0;
#if MINI_OS_LONG_TIME
mini_os_uint32_t g_global_tick_overflow = 0;
#endif

MINI_OS_ASSERT((MINI_OS_TICK_WHEEL & MINI_OS_TICK_WHEEL_MASK) == 0, "MINI_OS_TICK_WHEEL must be a power of 2");

static mini_os_list_t s_wheel[MINI_OS_TICK_WHEEL];

#if MINI_OS_THREAD_DEADLINE
/* Runnable DL + deadline-promoted threads in global EDF order (not tracked in g_priority). */
static mini_os_list_t s_dl_ready_list;
/* Every live SCHED_DEADLINE task (ready or blocked) so SysTick catches deadlines missed while sleeping. */
static mini_os_list_t s_dl_all_list;

/* True for real DL tasks and mutex holders promoted via dl_deadline_inherit != 0 (so DL waiters
 * are not preempted by later-deadline DL tasks; promoted holders have dl_period == 0 and bypass CBS).
 * Caller holds IRQ lock. */
MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_dl_scheduled(const mini_os_thread_t* thread) { return (mini_os_bool_t)(thread->sched_policy == MINI_OS_SCHED_DEADLINE || thread->dl_deadline_inherit != 0); }
#endif /* MINI_OS_THREAD_DEADLINE */

static mini_os_uint32_t s_current_slot = 0;

#if MINI_OS_THREAD_DEADLINE
#define MINI_OS_DL_BW_SCALE (1u << 20)
#define MINI_OS_DL_BW_MAX ((mini_os_uint64_t)(95u) * MINI_OS_DL_BW_SCALE / 100u)

/* Admitted DL bandwidth sum (changes only on create/teardown/set_bandwidth). */
static mini_os_uint64_t s_dl_this_bw = 0u;
/* Contending DL bandwidth sum in s_dl_ready_list; (s_dl_this_bw - s_dl_running_bw) is GRUB-reclaimable. */
static mini_os_uint64_t s_dl_running_bw = 0u;

/* Task bandwidth (runtime / period) in 1/2^20 CPU units. */
static mini_os_uint64_t mini_os_dl_bw_of(mini_os_tick_t runtime, mini_os_tick_t period) { return ((mini_os_uint64_t)runtime * (mini_os_uint64_t)MINI_OS_DL_BW_SCALE) / (mini_os_uint64_t)period; }

mini_os_err_t mini_os_dl_bandwidth_reserve(mini_os_tick_t runtime, mini_os_tick_t period)
{
    mini_os_uint64_t add = mini_os_dl_bw_of(runtime, period);

    if (s_dl_this_bw + add > (mini_os_uint64_t)MINI_OS_DL_BW_MAX)
        return MINI_OS_ERR_BUSY;
    s_dl_this_bw += add;
    return MINI_OS_OK;
}

void mini_os_dl_bandwidth_release(mini_os_tick_t runtime, mini_os_tick_t period)
{
    mini_os_uint64_t sub = mini_os_dl_bw_of(runtime, period);

    s_dl_this_bw = (s_dl_this_bw >= sub) ? (s_dl_this_bw - sub) : 0u;
}

static mini_os_dl_miss_hook_t s_dl_miss_hook = MINI_OS_NULL;
static void*                  s_dl_miss_param = MINI_OS_NULL;

mini_os_err_t mini_os_dl_miss_hook_set(mini_os_dl_miss_hook_t hook, void* param)
{
    s_dl_miss_hook = hook;
    s_dl_miss_param = param;
    return MINI_OS_OK;
}

/* Count deadline miss and invoke hook before advancing dl_deadline_time. */
static void mini_os_dl_report_miss(mini_os_thread_t* thread)
{
    thread->dl_miss_count++;
    if (s_dl_miss_hook != MINI_OS_NULL)
        s_dl_miss_hook(thread, thread->dl_deadline_time, s_dl_miss_param);
}

static mini_os_dl_finish_hook_t s_dl_finish_hook = MINI_OS_NULL;
static void*                    s_dl_finish_param = MINI_OS_NULL;

mini_os_err_t mini_os_dl_finish_hook_set(mini_os_dl_finish_hook_t hook, void* param)
{
    s_dl_finish_hook = hook;
    s_dl_finish_param = param;
    return MINI_OS_OK;
}

/* Count completed job and invoke hook in thread context. */
static void mini_os_dl_report_finish(mini_os_thread_t* thread)
{
    thread->dl_finish_count++;
    if (s_dl_finish_hook != MINI_OS_NULL)
        s_dl_finish_hook(thread, thread->dl_deadline_time, s_dl_finish_param);
}

static void mini_os_dl_new_job(mini_os_thread_t* thread, mini_os_uint32_t now);
static void mini_os_dl_list_insert(mini_os_thread_t* thread);
#endif /* MINI_OS_THREAD_DEADLINE */

mini_os_err_t mini_os_schedule_init(void)
{
    mini_os_uint32_t i;

    g_priority = 0;
    for (i = 0; i < (mini_os_uint32_t)MINI_OS_PRIORITY; i++)
        mini_os_list_init(&g_ready_running_list[i]);
    for (i = 0; i < (mini_os_uint32_t)MINI_OS_TICK_WHEEL; i++)
        mini_os_list_init(&s_wheel[i]);
#if MINI_OS_THREAD_DEADLINE
    mini_os_list_init(&s_dl_ready_list);
    mini_os_list_init(&s_dl_all_list);
    s_dl_this_bw = 0u;
    s_dl_running_bw = 0u;
#endif
    s_current_slot = 0;
    return MINI_OS_OK;
}

/* Leave CONTROL.SPSEL untouched: PSP holds MINI_OS_NONE_THREAD_TO_RESTORE (0), so
 * switching SPSEL before PendSV entry would stack onto 0xFFFFFFE0; PendSV's EXC_RETURN
 * switches Thread mode onto PSP once the first thread's SP is loaded. */
mini_os_err_t mini_os_schedule_start(void)
{
    MINI_OS_PENDSV_IRQ = 0xFF;  /* lowest priority: never preempts user IRQs */
    MINI_OS_SYSTICK_IRQ = 0xFE; /* second-lowest */
    mini_os_psp_set(MINI_OS_NONE_THREAD_TO_RESTORE);
    mini_os_yield_trigger();
    mini_os_irq_enable();
    return MINI_OS_OK;
}

/* Select next runnable thread and publish in mini_os_current_thread (called from PendSV). */
mini_os_err_t mini_os_schedule_switch(void)
{
    mini_os_list_t*   next_node;
    mini_os_thread_t* next_thread;

    if (mini_os_current_thread != MINI_OS_NULL)
    {
        if (mini_os_current_thread->state == MINI_OS_THREAD_STATE_RUNNING)
            mini_os_current_thread->state = MINI_OS_THREAD_STATE_READY;
    }

#if MINI_OS_THREAD_DEADLINE
    if (mini_os_list_is_empty(&s_dl_ready_list) == MINI_OS_FALSE)
    {
        next_node = s_dl_ready_list.next;
    }
    else
#endif
    {
        mini_os_uint8_t old_priority = s_current_priority;
        mini_os_uint8_t next_priority = mini_os_get_highest_priority();

        if (next_priority >= (mini_os_uint8_t)MINI_OS_PRIORITY)
            return MINI_OS_ERR_NODEV;
        s_current_priority = next_priority;

        next_node = g_ready_running_list[next_priority].next;

#if MINI_OS_THREAD_EDF
        /* EDF heads never round-robin; only NORMAL peers rotate. */
        if (mini_os_container_of(next_node, mini_os_thread_t, list_node)->sched_policy == MINI_OS_SCHED_NORMAL)
#endif
        {
            /* Verify current->priority == next_priority because mutex PI can re-link
             * the running thread into another bucket without updating s_current_priority. */
            if (mini_os_current_thread != MINI_OS_NULL && next_priority == old_priority && mini_os_current_thread->priority == next_priority && mini_os_current_thread->state == MINI_OS_THREAD_STATE_READY && mini_os_current_thread->list_node.next != &mini_os_current_thread->list_node)
            {
                next_node = mini_os_current_thread->list_node.next;
                if (next_node == &g_ready_running_list[next_priority])
                    next_node = next_node->next; /* wrap past sentinel */
            }
        }
    }

    next_thread = mini_os_container_of(next_node, mini_os_thread_t, list_node);
    next_thread->state = MINI_OS_THREAD_STATE_RUNNING;
    mini_os_current_thread = next_thread;
    return MINI_OS_OK;
}

mini_os_err_t mini_os_schedule_yield(void)
{
    mini_os_irq_t irq_level = mini_os_irq_save();
    mini_os_yield_trigger();
    mini_os_irq_restore(irq_level);
    mini_os_barrier();
    return MINI_OS_OK;
}

mini_os_err_t mini_os_schedule_yield_isr(void)
{
    mini_os_irq_t irq_level = mini_os_irq_save();

    if (mini_os_current_thread != MINI_OS_NULL)
    {
        mini_os_bool_t preempt = MINI_OS_FALSE;

#if MINI_OS_THREAD_DEADLINE
        if (mini_os_list_is_empty(&s_dl_ready_list) == MINI_OS_FALSE)
        {
            if (s_dl_ready_list.next != &mini_os_current_thread->list_node)
                preempt = MINI_OS_TRUE;
        }
        else
#endif
        {
            mini_os_uint8_t highest = mini_os_get_highest_priority();

            if (highest < mini_os_current_thread->priority)
                preempt = MINI_OS_TRUE;
#if MINI_OS_THREAD_EDF
            else if (highest == mini_os_current_thread->priority && highest < (mini_os_uint8_t)MINI_OS_PRIORITY)
            {
                /* Same-priority EDF head has an earlier deadline than the running thread. */
                mini_os_list_t* head = g_ready_running_list[highest].next;

                if (head != &g_ready_running_list[highest] && head != &mini_os_current_thread->list_node && mini_os_container_of(head, mini_os_thread_t, list_node)->sched_policy == MINI_OS_SCHED_EDF)
                    preempt = MINI_OS_TRUE;
            }
#endif
        }
        if (preempt == MINI_OS_TRUE)
            mini_os_yield_trigger();
    }
    mini_os_irq_restore(irq_level);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_add_thread_to_ready_running_list(mini_os_thread_t* thread)
{
    if (!thread || thread->state == MINI_OS_THREAD_STATE_READY || thread->state == MINI_OS_THREAD_STATE_RUNNING || thread->priority >= MINI_OS_PRIORITY)
        return MINI_OS_ERR_INVAL;
    mini_os_irq_t irq_level = mini_os_irq_save();
    thread->state = MINI_OS_THREAD_STATE_READY;
#if MINI_OS_THREAD_DEADLINE
    if (mini_os_dl_scheduled(thread) != MINI_OS_FALSE)
    {
        /* Only real DL tasks run non-deferrable CBS and bandwidth accounting (promoted holders have period 0). */
        if (thread->sched_policy == MINI_OS_SCHED_DEADLINE)
        {
            if ((mini_os_int32_t)((mini_os_tick_t)g_global_tick - thread->dl_deadline_time) >= 0)
            {
                if (thread->dl_job_done == MINI_OS_FALSE)
                    mini_os_dl_report_miss(thread);
                mini_os_dl_new_job(thread, g_global_tick);
            }
        }
        mini_os_dl_list_insert(thread);
        if (thread->sched_policy == MINI_OS_SCHED_DEADLINE)
            s_dl_running_bw += mini_os_dl_bw_of(thread->dl_run_time, (mini_os_tick_t)thread->dl_period);
    }
    else
#endif /* MINI_OS_THREAD_DEADLINE */
#if MINI_OS_THREAD_EDF
        if (thread->sched_policy == MINI_OS_SCHED_EDF)
    {
        /* Queue EDF threads by effective deadline ahead of all NORMAL peers (FIFO on ties). */
        mini_os_list_t* head = &g_ready_running_list[thread->priority];
        mini_os_list_t* node;

        for (node = head->next; node != head; node = node->next)
        {
            mini_os_thread_t* ready = mini_os_container_of(node, mini_os_thread_t, list_node);

            if (ready->sched_policy == MINI_OS_SCHED_NORMAL)
                break;
            if (mini_os_deadline_before(mini_os_thread_effective_deadline(thread), mini_os_thread_effective_deadline(ready)) == MINI_OS_TRUE)
                break;
        }
        (void)mini_os_list_add(node, node->prev, &thread->list_node);
        g_priority |= (1u << thread->priority);
    }
    else
#endif /* MINI_OS_THREAD_EDF */
    {
        (void)mini_os_list_tail(&thread->list_node, &g_ready_running_list[thread->priority]);
        g_priority |= (1u << thread->priority);
    }
    mini_os_irq_restore(irq_level);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_remove_thread_from_ready_running_list(mini_os_thread_t* thread)
{
    if (!thread || (thread->state != MINI_OS_THREAD_STATE_READY && thread->state != MINI_OS_THREAD_STATE_RUNNING) || thread->priority >= MINI_OS_PRIORITY)
        return MINI_OS_ERR_INVAL;

    mini_os_irq_t irq_level = mini_os_irq_save();

    mini_os_list_remove(&thread->list_node);

#if MINI_OS_THREAD_DEADLINE
    if (mini_os_dl_scheduled(thread) != MINI_OS_FALSE)
    {
        if (thread->sched_policy == MINI_OS_SCHED_DEADLINE)
        {
            mini_os_uint64_t bw = mini_os_dl_bw_of(thread->dl_run_time, (mini_os_tick_t)thread->dl_period);

            s_dl_running_bw = (s_dl_running_bw >= bw) ? (s_dl_running_bw - bw) : 0u;
        }
        mini_os_irq_restore(irq_level);
        return MINI_OS_OK;
    }
#endif
    if (mini_os_list_is_empty(&g_ready_running_list[thread->priority]))
        g_priority &= ~(1u << thread->priority);

    mini_os_irq_restore(irq_level);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_wheel_remove(mini_os_thread_t* thread)
{
    if (!thread || thread->state != MINI_OS_THREAD_STATE_BLOCKED)
        return MINI_OS_ERR_INVAL;

    mini_os_irq_t irq_level = mini_os_irq_save();

    mini_os_list_remove(&thread->list_node);
    thread->round = 0;
    thread->wheel_slot = (mini_os_uint8_t)MINI_OS_TICK_WHEEL;

    mini_os_irq_restore(irq_level);
    return MINI_OS_OK;
}

#if MINI_OS_THREAD_DEADLINE
/* Insert into s_dl_ready_list by effective deadline (FIFO on ties). Caller holds IRQ lock. */
static void mini_os_dl_list_insert(mini_os_thread_t* thread)
{
    mini_os_list_t* node;

    for (node = s_dl_ready_list.next; node != &s_dl_ready_list; node = node->next)
    {
        mini_os_thread_t* ready = mini_os_container_of(node, mini_os_thread_t, list_node);
        if (mini_os_deadline_before(mini_os_thread_effective_deadline(thread), mini_os_thread_effective_deadline(ready)) == MINI_OS_TRUE)
            break;
    }
    (void)mini_os_list_add(node, node->prev, &thread->list_node);
}

/* Refill CBS budget and advance dl_deadline_time by whole periods past now. Caller holds IRQ lock. */
static void mini_os_dl_new_job(mini_os_thread_t* thread, mini_os_uint32_t now)
{
    thread->dl_budget = thread->dl_run_time;
    thread->dl_budget_frac = 0u;
    do
    {
        thread->dl_deadline_time += (mini_os_tick_t)thread->dl_period;
    } while ((mini_os_int32_t)(thread->dl_deadline_time - (mini_os_tick_t)now) <= 0);
    thread->dl_throttled = MINI_OS_FALSE;
    thread->dl_job_done = MINI_OS_FALSE;
}

void mini_os_dl_all_list_add(mini_os_thread_t* thread)
{
    mini_os_irq_t irq = mini_os_irq_save();

    mini_os_list_tail(&thread->dl_all_node, &s_dl_all_list);
    mini_os_irq_restore(irq);
}

void mini_os_dl_all_list_remove(mini_os_thread_t* thread)
{
    mini_os_irq_t irq = mini_os_irq_save();

    mini_os_list_remove(&thread->dl_all_node);
    mini_os_irq_restore(irq);
}

/* Sweep s_dl_all_list for expired own deadlines: report misses even for blocked tasks
 * (non-deferrable CBS) and re-sort only runnable ones in s_dl_ready_list. Caller holds IRQ lock. */
static void mini_os_dl_replenish_due(void)
{
    mini_os_uint32_t now = g_global_tick;
    mini_os_list_t*  node;
    mini_os_list_t*  next;

    for (node = s_dl_all_list.next; node != &s_dl_all_list; node = next)
    {
        mini_os_thread_t* thread  = mini_os_container_of(node, mini_os_thread_t, dl_all_node);
        mini_os_bool_t    on_ready;

        next = node->next;
        if (thread->sched_policy != MINI_OS_SCHED_DEADLINE)
            continue;
        if ((mini_os_int32_t)((mini_os_tick_t)now - thread->dl_deadline_time) < 0)
            continue;

        on_ready = (mini_os_bool_t)(thread->state == MINI_OS_THREAD_STATE_READY ||
                                    thread->state == MINI_OS_THREAD_STATE_RUNNING);
        if (thread->dl_job_done == MINI_OS_FALSE)
            mini_os_dl_report_miss(thread);
        if (on_ready != MINI_OS_FALSE)
            mini_os_list_remove(&thread->list_node);
        mini_os_dl_new_job(thread, now);
        if (on_ready != MINI_OS_FALSE)
            mini_os_dl_list_insert(thread);
    }
}

/* Park budget-exhausted DL task in the time wheel until its deadline and pend switch. Caller holds IRQ lock. */
static void mini_os_dl_throttle(mini_os_thread_t* thread)
{
    mini_os_uint32_t remain;

    (void)mini_os_remove_thread_from_ready_running_list(thread);
    thread->dl_throttled = MINI_OS_TRUE;
    thread->dl_throttle_count++;
    remain = mini_os_tick_until((mini_os_tick_t)thread->dl_deadline_time);
    if (remain == 0u)
        remain = 1u;
    (void)mini_os_wheel_insert(thread, remain);
    mini_os_yield_trigger();
}

/* Charge running DL task at GRUB rate (running_bw / this_bw) in 1/2^20 sub-ticks
 * so blocked DL bandwidth is reclaimed proportionally. Caller holds IRQ lock. */
static void mini_os_dl_tick_decrement(mini_os_thread_t* current)
{
    mini_os_uint64_t delta;

    if (s_dl_this_bw == 0u)
        return;
    if (current == MINI_OS_NULL || current->sched_policy != MINI_OS_SCHED_DEADLINE || current->dl_throttled == MINI_OS_TRUE)
        return;

    delta = (s_dl_running_bw * (mini_os_uint64_t)MINI_OS_DL_BW_SCALE) / s_dl_this_bw;
    if (delta == 0u)
        delta = 1u;

    current->dl_budget_frac = (mini_os_uint32_t)(current->dl_budget_frac + (mini_os_uint32_t)delta);
    while (current->dl_budget_frac >= (mini_os_uint32_t)MINI_OS_DL_BW_SCALE)
    {
        current->dl_budget_frac = (mini_os_uint32_t)(current->dl_budget_frac - (mini_os_uint32_t)MINI_OS_DL_BW_SCALE);
        if (current->dl_budget > 0)
            current->dl_budget--;
    }
    if (current->dl_budget == 0)
        mini_os_dl_throttle(current);
}

/* Mark job done (reporting a miss here if already late so the boundary does not double-count),
 * then sleep on dl_activation until the period boundary starts the next job. */
mini_os_err_t mini_os_deadline_job_finish(void)
{
    mini_os_thread_t* current = mini_os_current_thread;
    mini_os_uint32_t  remain;
    mini_os_bool_t    late;

    if (current == MINI_OS_NULL || current->sched_policy != MINI_OS_SCHED_DEADLINE)
        return MINI_OS_ERR_INVAL;

    late = (mini_os_tick_until((mini_os_tick_t)current->dl_deadline_time) == 0u) ? MINI_OS_TRUE : MINI_OS_FALSE;

    mini_os_dl_report_finish(current);
    if (late == MINI_OS_TRUE)
        mini_os_dl_report_miss(current);
    current->dl_job_done = MINI_OS_TRUE;

    remain = mini_os_tick_until((mini_os_tick_t)current->dl_deadline_time);
    if (remain == 0u)
        remain = 1u;
    if (current->dl_activation != MINI_OS_NULL)
        (void)mini_os_semaphore_take(current->dl_activation, (mini_os_tick_t)remain);
    else
        mini_os_schedule_delay(remain);
    return MINI_OS_OK;
}
#endif /* MINI_OS_THREAD_DEADLINE */

/* Advance thread time wheel one slot and wake expired delays/throttles/sync timeouts. Caller holds IRQ lock. */
static void mini_os_tick_decrement(void)
{
    mini_os_list_t *  node, *next;
    mini_os_thread_t* thread;
    s_current_slot = (s_current_slot + 1) & MINI_OS_TICK_WHEEL_MASK;

    for (node = s_wheel[s_current_slot].next; node != &s_wheel[s_current_slot]; node = next)
    {
        next = node->next;
        thread = mini_os_container_of(node, mini_os_thread_t, list_node);
        if (thread->round > 0)
        {
            thread->round--;
            continue;
        }

        mini_os_list_remove(&thread->list_node);
        thread->wheel_slot = (mini_os_uint8_t)MINI_OS_TICK_WHEEL;
#if MINI_OS_THREAD_DEADLINE
        if (thread->sched_policy == MINI_OS_SCHED_DEADLINE && thread->dl_throttled == MINI_OS_TRUE)
        {
            if (thread->dl_job_done == MINI_OS_FALSE)
                mini_os_dl_report_miss(thread);
            mini_os_dl_new_job(thread, g_global_tick);
        }
#endif
        if (thread->wait_list != MINI_OS_NULL)
        {
            mini_os_sync_wake_thread(thread, MINI_OS_FALSE);
        }
        else
        {
            mini_os_add_thread_to_ready_running_list(thread);
        }
    }
}

mini_os_err_t mini_os_wheel_insert(mini_os_thread_t* thread, mini_os_uint32_t ticks)
{
    mini_os_uint32_t slot, round;

    if (thread == MINI_OS_NULL || ticks == 0u)
        return MINI_OS_ERR_INVAL;

    slot = (s_current_slot + ticks) & MINI_OS_TICK_WHEEL_MASK;
    round = (ticks - 1u) >> (MINI_OS_CTZ(MINI_OS_TICK_WHEEL));

    thread->round = round;
    thread->wheel_slot = (mini_os_uint8_t)slot;
    thread->state = MINI_OS_THREAD_STATE_BLOCKED;
    mini_os_list_tail(&thread->list_node, &s_wheel[slot]);
    return MINI_OS_OK;
}

mini_os_uint32_t mini_os_wheel_remain(mini_os_thread_t* thread)
{
    mini_os_uint32_t remain;

    if (thread == MINI_OS_NULL || thread->wheel_slot >= MINI_OS_TICK_WHEEL)
        return 0u;
    remain = ((mini_os_uint32_t)thread->wheel_slot - s_current_slot) & MINI_OS_TICK_WHEEL_MASK;
    if (remain == 0u)
        remain = MINI_OS_TICK_WHEEL; /* zero slot distance = full revolution (matches ticks - 1 round formula) */
    return remain + thread->round * MINI_OS_TICK_WHEEL;
}

void mini_os_schedule_delay(mini_os_uint32_t ticks)
{
    mini_os_irq_t irq_level;

    if (mini_os_current_thread == MINI_OS_NULL || ticks == 0u)
        return;
    irq_level = mini_os_irq_save();

    mini_os_remove_thread_from_ready_running_list(mini_os_current_thread);
    mini_os_wheel_insert(mini_os_current_thread, ticks);

    mini_os_irq_restore(irq_level);
    mini_os_schedule_yield();
}

mini_os_err_t mini_os_sync_wait_park(mini_os_list_t* wait_list, mini_os_uint32_t wait_mask, mini_os_tick_t timeout_tick, mini_os_irq_t irq_level, mini_os_obj_t* wait_obj, void* wait_storage, mini_os_size_t wait_size)
{
    mini_os_thread_t* current;
    mini_os_bool_t    done;
    mini_os_irq_t     irq;

    if (wait_list == MINI_OS_NULL || timeout_tick == 0 || mini_os_current_thread == MINI_OS_NULL)
    {
        mini_os_irq_restore(irq_level);
        return MINI_OS_ERR_INVAL;
    }

    /* Park inside caller's critical section via wait_node (and list_node for finite wheel timeout). */
    current = mini_os_current_thread;
    (void)mini_os_remove_thread_from_ready_running_list(current);
    current->state = MINI_OS_THREAD_STATE_BLOCKED;
    current->wait_list = wait_list;
#if MINI_OS_EVENT
    current->wait_mask = wait_mask;
#endif
    current->wait_status = MINI_OS_FALSE;
    mini_os_sync_wait_ref_push(current, wait_obj, wait_storage, wait_size);
    mini_os_list_tail(&current->wait_node, wait_list);
    if (timeout_tick != (mini_os_tick_t)-1)
    {
        (void)mini_os_wheel_insert(current, (mini_os_uint32_t)timeout_tick);
    }
    mini_os_irq_restore(irq_level);
    (void)mini_os_schedule_yield();

    irq = mini_os_irq_save();
    done = current->wait_status;
    current->wait_status = MINI_OS_TRUE;
    mini_os_sync_wait_ref_pop(current);
    mini_os_irq_restore(irq);
    return (done != MINI_OS_FALSE) ? MINI_OS_OK : MINI_OS_ERR_TIMEOUT;
}

void mini_os_sync_wait_ref_push(mini_os_thread_t* thread, mini_os_obj_t* obj, void* storage, mini_os_size_t size)
{
    if (thread == MINI_OS_NULL || thread->wait_ref_depth >= (mini_os_uint8_t)MINI_OS_THREAD_WAIT_REF_MAX)
        return;

    thread->wait_refs[thread->wait_ref_depth].obj = obj;
    thread->wait_refs[thread->wait_ref_depth].storage = storage;
    thread->wait_refs[thread->wait_ref_depth].size = size;
    thread->wait_ref_depth = (mini_os_uint8_t)(thread->wait_ref_depth + 1u);
}

void mini_os_sync_wait_ref_pop(mini_os_thread_t* thread)
{
    if (thread == MINI_OS_NULL || thread->wait_ref_depth == 0u)
        return;
    thread->wait_ref_depth = (mini_os_uint8_t)(thread->wait_ref_depth - 1u);
}

void mini_os_sync_wait_ref_drop_all(mini_os_thread_t* thread)
{
    while (thread != MINI_OS_NULL && thread->wait_ref_depth > 0u)
    {
        mini_os_wait_ref_t* ref = &thread->wait_refs[thread->wait_ref_depth - 1u];

        thread->wait_ref_depth = (mini_os_uint8_t)(thread->wait_ref_depth - 1u);
        mini_os_obj_release(ref->obj, ref->storage, ref->size);
    }
}

void mini_os_sync_wake_thread(mini_os_thread_t* thread, mini_os_bool_t succeeded)
{
    mini_os_list_remove(&thread->wait_node);
    thread->wait_list = MINI_OS_NULL;
    thread->wait_status = succeeded;
    if (thread->wheel_slot < MINI_OS_TICK_WHEEL)
    {
        (void)mini_os_wheel_remove(thread);
    }
    (void)mini_os_add_thread_to_ready_running_list(thread);
}

mini_os_bool_t mini_os_sync_wake_all(mini_os_list_t* wait_list, mini_os_bool_t succeeded)
{
    mini_os_list_t* node;
    mini_os_list_t* next;
    mini_os_bool_t  woken = MINI_OS_FALSE;

    for (node = wait_list->next; node != wait_list; node = next)
    {
        mini_os_thread_t* thread = mini_os_container_of(node, mini_os_thread_t, wait_node);

        next = node->next;
        mini_os_sync_wake_thread(thread, succeeded);
        woken = MINI_OS_TRUE;
    }
    return woken;
}

#if MINI_OS_TIME_SLICE
/* Charge running NORMAL thread's quantum; refill and yield on expiry. Caller holds IRQ lock. */
static void mini_os_tick_slice_decrement(void)
{
    mini_os_thread_t* current_thread = mini_os_current_thread;

    if (current_thread == MINI_OS_NULL || current_thread->init_tick_num == 0)
        return;
#if MINI_OS_THREAD_EDF || MINI_OS_THREAD_DEADLINE
    if (current_thread->sched_policy != MINI_OS_SCHED_NORMAL)
        return;
#endif
    if (current_thread->remain_tick > 0)
        current_thread->remain_tick--;
    if (current_thread->remain_tick == 0)
    {
        current_thread->remain_tick = current_thread->init_tick_num;
        mini_os_schedule_yield();
    }
}
#endif

void mini_os_systick_handler(void)
{
    mini_os_irq_t irq_level = mini_os_irq_save();
    mini_os_tick_decrement();
#if MINI_OS_TIME_SLICE
    mini_os_tick_slice_decrement();
#endif
    g_global_tick++;
#if MINI_OS_LONG_TIME
    if (g_global_tick == 0u)
        g_global_tick_overflow++;
#endif
#if MINI_OS_THREAD_DEADLINE
    /* Replenish due periods after g_global_tick advances so DL helpers see updated now. */
    mini_os_dl_replenish_due();
    mini_os_dl_tick_decrement(mini_os_current_thread);
#endif
#if MINI_OS_TIMER
    mini_os_timer_tick();
#endif
    mini_os_irq_restore(irq_level);

    (void)mini_os_schedule_yield_isr();
}

#if MINI_OS_LONG_TIME
mini_os_err_t mini_os_get_tick_long_time(mini_os_uint32_t* tick, mini_os_uint32_t* overflow)
{
    *tick = g_global_tick;
    *overflow = g_global_tick_overflow;
    return MINI_OS_OK;
}
#endif

mini_os_err_t mini_os_get_tick(mini_os_tick_t* tick)
{
    *tick = g_global_tick;
    return MINI_OS_OK;
}

mini_os_uint32_t mini_os_tick_until(mini_os_uint32_t deadline)
{
    mini_os_uint32_t now = g_global_tick;

    if ((mini_os_int32_t)(deadline - now) <= 0)
        return 0u;
    return deadline - now;
}

MINI_OS_WEAK void mini_os_systick_init(mini_os_uint32_t ticks_per_ms)
{
    mini_os_uint32_t reload;

    if (ticks_per_ms == 0u)
        ticks_per_ms = 1000u / MINI_OS_DEFAULT_SYSTICK;

    reload = (MINI_OS_CPU_CLOCK_HZ / 1000u) * ticks_per_ms;

    MINI_OS_SYSTICK_RELOAD = reload - 1u;
    MINI_OS_SYSTICK_VAL = 0u;
    MINI_OS_SYSTICK_CTRL = MINI_OS_SYSTICK_CTRL_CLKSOURCE | MINI_OS_SYSTICK_CTRL_TICKINT | MINI_OS_SYSTICK_CTRL_ENABLE;
}
