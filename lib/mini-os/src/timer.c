/**
 * @file timer.c
 * @author H-000-H
 * @brief Dedicated tick-wheel timer implementation (HARD ISR and SOFT thread modes)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <timer.h>

#include "minierr.h"
#include <list.h>
#include <memory.h>
#include <mini_config.h>
#include <obj.h>
#include <redef.h>
#include <schedule.h>
#include <semaphore.h>
#include <thread.h>

#if MINI_OS_TIMER

/* Dedicated timer wheel (MINI_OS_TICK_WHEEL must be a power of 2), separate from the thread wheel. */
static mini_os_list_t   s_timer_wheel[MINI_OS_TICK_WHEEL];
static mini_os_uint32_t s_timer_slot = 0;

/* Expired SOFT timers awaiting execution on s_timer_thread, signaled via s_timer_sem. */
static mini_os_list_t      s_soft_pending;
static mini_os_semaphore_t s_timer_sem;

static mini_os_thread_t  s_timer_tcb;
static mini_os_uint32_t  s_timer_stack[MINI_OS_TIMER_THREAD_STACK_SIZE / 4u] MINI_OS_ALIGN(8);
static mini_os_thread_t* s_timer_thread = MINI_OS_NULL;

#if MINI_OS_FIND_BY_NAME
static mini_os_list_t s_mini_os_timer_list;
#endif

/* Pre-main constructor: initialize wheel, pending list, and empty wakeup semaphore. */
MINI_OS_CONSTRUCTOR(MINI_OS_TIMER_DESTRUCTOR) void mini_os_g_timer_init(void)
{
    mini_os_uint32_t i;

    for (i = 0; i < (mini_os_uint32_t)MINI_OS_TICK_WHEEL; i++)
        mini_os_list_init(&s_timer_wheel[i]);
    s_timer_slot = 0;
    mini_os_list_init(&s_soft_pending);
    (void)mini_os_semaphore_create_static("timer_sem", 1u, 0u, &s_timer_sem);
#if MINI_OS_FIND_BY_NAME
    mini_os_list_init(&s_mini_os_timer_list);
#endif
}

/* Arm timer into the wheel. When slot == s_timer_slot (period is a multiple of wheel size),
 * insert at head with round - 1 so an active mini_os_timer_tick() scan neither counts this
 * pass nor revisits a newly appended tail node. Caller holds IRQ lock. */
static void timer_wheel_insert(mini_os_timer_t* timer)
{
    mini_os_uint32_t ticks = (mini_os_uint32_t)timer->trigger_tick;
    mini_os_uint32_t slot = (s_timer_slot + ticks) & MINI_OS_TICK_WHEEL_MASK;
    mini_os_uint32_t shift = (mini_os_uint32_t)MINI_OS_CTZ(MINI_OS_TICK_WHEEL);

    timer->flag |= (mini_os_uint8_t)MINI_OS_TIMER_FLAG_ACTIVE;
    if (slot == s_timer_slot)
    {
        timer->round = (ticks >> shift) - 1u;
        (void)mini_os_list_head(&timer->list_node, &s_timer_wheel[slot]);
    }
    else
    {
        timer->round = (ticks - 1u) >> shift;
        (void)mini_os_list_tail(&timer->list_node, &s_timer_wheel[slot]);
    }
}

/* Detach timer from wheel or soft-pending list (no-op if unlinked) and clear ACTIVE.
 * Caller holds IRQ lock. */
static void timer_unlink(mini_os_timer_t* timer)
{
    mini_os_list_remove(&timer->list_node);
    timer->round = 0;
    timer->flag &= (mini_os_uint8_t)~MINI_OS_TIMER_FLAG_ACTIVE;
}

/* Validate ONE_SHOT/PERIODIC and HARD/SOFT selector flags. */
static mini_os_bool_t timer_selectors_valid(mini_os_uint8_t trigger_num, mini_os_uint8_t trigger_mode)
{
    if ((trigger_num & (mini_os_uint8_t)~MINI_OS_TIMER_FLAG_PERIODIC) != 0u)
        return MINI_OS_FALSE;
    if ((trigger_mode & (mini_os_uint8_t)~MINI_OS_TIMER_FLAG_SOFT) != 0u)
        return MINI_OS_FALSE;
    return MINI_OS_TRUE;
}

/* Populate timer descriptor and link into name registry if enabled. */
static mini_os_err_t timer_init(mini_os_timer_t* timer, const char* name, mini_os_timer_callback cb, void* arg, mini_os_tick_t tick, mini_os_uint8_t flag, mini_os_bool_t heap_owned)
{
    if (timer == MINI_OS_NULL || cb == MINI_OS_NULL || tick <= 0 || (flag & (mini_os_uint8_t)~0x03u) != 0u)
        return MINI_OS_ERR_INVAL;
    mini_os_set_name(timer->timer_name, name, sizeof(timer->timer_name));
    timer->callback = cb;
    timer->arg = arg;
    timer->trigger_tick = tick;
    timer->flag = flag;
    timer->round = 0;
    mini_os_obj_init(&timer->obj, heap_owned);
    mini_os_list_init(&timer->list_node);
#if MINI_OS_FIND_BY_NAME
    mini_os_list_init(&timer->list_name_node);
    mini_os_list_tail(&timer->list_name_node, &s_mini_os_timer_list);
#endif
    return MINI_OS_OK;
}

mini_os_timer_t* mini_os_timer_create(const char* name, mini_os_timer_callback cb, void* arg, mini_os_tick_t trigger_tick, mini_os_uint8_t trigger_num, mini_os_uint8_t trigger_mode)
{
    mini_os_timer_t* timer;
    mini_os_uint8_t  flag;

    if (cb == MINI_OS_NULL || trigger_tick <= 0 || timer_selectors_valid(trigger_num, trigger_mode) == MINI_OS_FALSE)
        return MINI_OS_NULL;
    timer = (mini_os_timer_t*)mini_os_malloc(sizeof(mini_os_timer_t));
    if (timer == MINI_OS_NULL)
        return MINI_OS_NULL;
    flag = (mini_os_uint8_t)(trigger_num | trigger_mode);
    if (timer_init(timer, name, cb, arg, trigger_tick, flag, MINI_OS_TRUE) != MINI_OS_OK)
    {
        (void)mini_os_free(timer);
        return MINI_OS_NULL;
    }
    return timer;
}

mini_os_timer_t* mini_os_timer_create_static(const char* name, mini_os_timer_callback cb, void* arg, mini_os_tick_t trigger_tick, mini_os_uint8_t trigger_num, mini_os_uint8_t trigger_mode, mini_os_timer_t* timer)
{
    mini_os_uint8_t flag;

    if (timer == MINI_OS_NULL || cb == MINI_OS_NULL || trigger_tick <= 0 || timer_selectors_valid(trigger_num, trigger_mode) == MINI_OS_FALSE)
        return MINI_OS_NULL;
    flag = (mini_os_uint8_t)(trigger_num | trigger_mode);
    if (timer_init(timer, name, cb, arg, trigger_tick, flag, MINI_OS_FALSE) != MINI_OS_OK)
        return MINI_OS_NULL;
    return timer;
}

/* Drain s_soft_pending in thread context. Re-arm/deactivate under IRQ lock BEFORE running
 * the callback (unlocked), since the callback may block, stop, or delete the timer. */
static void timer_run_soft_callbacks(void)
{
    mini_os_timer_t* timer;
    mini_os_list_t*  node;
    mini_os_irq_t    irq;

    for (;;)
    {
        irq = mini_os_irq_save();
        if (mini_os_list_is_empty(&s_soft_pending))
        {
            mini_os_irq_restore(irq);
            break;
        }
        node = s_soft_pending.next;
        timer = mini_os_container_of(node, mini_os_timer_t, list_node);
        mini_os_list_remove(node);
        if ((timer->flag & MINI_OS_TIMER_FLAG_PERIODIC) != 0u)
            timer_wheel_insert(timer);
        else
            timer->flag &= (mini_os_uint8_t)~MINI_OS_TIMER_FLAG_ACTIVE;
        mini_os_irq_restore(irq);

        if (timer->callback != MINI_OS_NULL)
            timer->callback(timer->arg);
    }
}

/* Service thread entry: drain before parking so items queued prior to first run are not missed. */
static void mini_os_timer_thread_entry(void* param)
{
    (void)param;
    for (;;)
    {
        timer_run_soft_callbacks();
        (void)mini_os_semaphore_take(&s_timer_sem, MINI_OS_WAIT_FOREVER);
    }
}

/* Lazily spawn static service thread on first SOFT start (scheduler ready list is not
 * initialized yet when pre-main constructors run). */
static void timer_thread_ensure(void)
{
    if (s_timer_thread != MINI_OS_NULL)
        return;
    s_timer_thread = mini_os_thread_create_static(MINI_OS_TIMER_THREAD_NAME, MINI_OS_TIMER_THREAD_STACK_SIZE, MINI_OS_TIMER_THREAD_PRIORITY, mini_os_timer_thread_entry, MINI_OS_NULL, s_timer_stack, &s_timer_tcb);
}

mini_os_err_t mini_os_timer_start(mini_os_timer_t* timer)
{
    mini_os_irq_t irq;

    if (timer == MINI_OS_NULL || timer->trigger_tick <= 0)
        return MINI_OS_ERR_INVAL;
    if ((timer->flag & MINI_OS_TIMER_FLAG_SOFT) != 0u)
        timer_thread_ensure();
    irq = mini_os_irq_save();
    timer_unlink(timer);
    timer_wheel_insert(timer);
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_timer_stop(mini_os_timer_t* timer)
{
    mini_os_irq_t irq;

    if (timer == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    irq = mini_os_irq_save();
    timer_unlink(timer);
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

/* Unlink timer and reclaim heap or static descriptor immediately. */
static mini_os_err_t mini_os_timer_delete_common(mini_os_timer_t* timer, mini_os_bool_t is_static)
{
    mini_os_irq_t irq;

    if (timer == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    if (mini_os_obj_is_static(&timer->obj) != is_static)
        return MINI_OS_ERR_NOTSUPP;

    irq = mini_os_irq_save();
    timer_unlink(timer);
#if MINI_OS_FIND_BY_NAME
    mini_os_list_remove(&timer->list_name_node);
#endif
    (void)mini_os_obj_request_destroy(&timer->obj, timer, sizeof(mini_os_timer_t));
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_timer_delete(mini_os_timer_t* timer) { return mini_os_timer_delete_common(timer, MINI_OS_FALSE); }

mini_os_err_t mini_os_timer_delete_static(mini_os_timer_t* timer) { return mini_os_timer_delete_common(timer, MINI_OS_TRUE); }

mini_os_err_t mini_os_timer_set_trigger_tick(mini_os_timer_t* timer, mini_os_tick_t trigger_tick)
{
    mini_os_irq_t  irq;
    mini_os_bool_t was_active;

    if (timer == MINI_OS_NULL || trigger_tick <= 0)
        return MINI_OS_ERR_INVAL;
    irq = mini_os_irq_save();
    was_active = (mini_os_bool_t)((timer->flag & MINI_OS_TIMER_FLAG_ACTIVE) != 0u);
    timer_unlink(timer);
    timer->trigger_tick = trigger_tick;
    if (was_active != MINI_OS_FALSE)
        timer_wheel_insert(timer);
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

mini_os_err_t mini_os_timer_set_callback(mini_os_timer_t* timer, mini_os_timer_callback cb, void* arg)
{
    mini_os_irq_t irq;

    if (timer == MINI_OS_NULL || cb == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    irq = mini_os_irq_save();
    timer->callback = cb;
    timer->arg = arg;
    mini_os_irq_restore(irq);
    return MINI_OS_OK;
}

void mini_os_timer_tick(void)
{
    mini_os_list_t*  node;
    mini_os_list_t*  next;
    mini_os_timer_t* timer;
    mini_os_bool_t   wake = MINI_OS_FALSE;

    s_timer_slot = (s_timer_slot + 1) & MINI_OS_TICK_WHEEL_MASK;

    for (node = s_timer_wheel[s_timer_slot].next; node != &s_timer_wheel[s_timer_slot]; node = next)
    {
        next = node->next;
        timer = mini_os_container_of(node, mini_os_timer_t, list_node);
        if (timer->round > 0)
        {
            timer->round--;
            continue;
        }
        mini_os_list_remove(&timer->list_node);

        if ((timer->flag & MINI_OS_TIMER_FLAG_SOFT) != 0u)
        {
            mini_os_list_tail(&timer->list_node, &s_soft_pending);
            wake = MINI_OS_TRUE;
        }
        else
        {
            /* Re-arm/deactivate BEFORE invoking callback: callback may stop or delete timer. */
            if ((timer->flag & MINI_OS_TIMER_FLAG_PERIODIC) != 0u)
                timer_wheel_insert(timer);
            else
                timer->flag &= (mini_os_uint8_t)~MINI_OS_TIMER_FLAG_ACTIVE;
            if (timer->callback != MINI_OS_NULL)
                timer->callback(timer->arg);
        }
    }

    if (wake != MINI_OS_FALSE)
    {
        (void)mini_os_semaphore_give_isr(&s_timer_sem);
        (void)mini_os_schedule_yield_isr();
    }
}

#endif /* MINI_OS_TIMER */
