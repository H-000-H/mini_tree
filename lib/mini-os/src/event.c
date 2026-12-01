/**
 * @file event.c
 * @author H-000-H
 * @brief Event group implementation
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <event.h>

#include "minierr.h"
#include <list.h>
#include <obj.h>
#include <redef.h>
#include <schedule.h>
#include <thread.h>

#if MINI_OS_EVENT

mini_os_event_group_t* mini_os_event_group_create(mini_os_uint32_t event_id, mini_os_event_type_t type)
{
    mini_os_event_group_t* event_group = (mini_os_event_group_t*)mini_os_malloc(sizeof(mini_os_event_group_t));

    if (event_group == MINI_OS_NULL)
        return MINI_OS_NULL;
    mini_os_list_init(&event_group->wait_list);
    event_group->event = event_id;
    event_group->event_type = type;
    event_group->is_auto_clear = MINI_OS_TRUE;
    mini_os_obj_init(&event_group->obj, MINI_OS_TRUE);
    return event_group;
}

mini_os_event_group_t* mini_os_event_group_create_static(mini_os_event_group_t* event_group, mini_os_uint32_t event_id, mini_os_event_type_t type)
{
    if (event_group == MINI_OS_NULL)
        return MINI_OS_NULL;
    mini_os_list_init(&event_group->wait_list);
    event_group->event = event_id;
    event_group->event_type = type;
    event_group->is_auto_clear = MINI_OS_TRUE;
    mini_os_obj_init(&event_group->obj, MINI_OS_FALSE);
    return event_group;
}

/* Drain parked waiters on destroy; DEAD wakes return OK from park so wait() re-checks
 * destroyed state at the top of its loop. Caller holds IRQ lock. */
static mini_os_bool_t mini_os_event_kill_waiters(mini_os_event_group_t* event_group)
{
    return mini_os_sync_wake_all(&event_group->wait_list, (mini_os_obj_kill_error(&event_group->obj) == MINI_OS_ERR_DEAD) ? MINI_OS_TRUE : MINI_OS_FALSE);
}

mini_os_err_t mini_os_event_group_delete(mini_os_event_group_t* event_group)
{
    mini_os_irq_t  irq;
    mini_os_bool_t killed = MINI_OS_FALSE;

    if (event_group == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    if (mini_os_obj_is_heap_owned(&event_group->obj) == MINI_OS_FALSE)
        return MINI_OS_ERR_NOTSUPP;

    irq = mini_os_irq_save();
    if (mini_os_obj_user_count(&event_group->obj) > 1u)
    {
        if (mini_os_obj_is_kill_enabled(&event_group->obj) == MINI_OS_FALSE)
        {
            mini_os_irq_restore(irq);
            return MINI_OS_ERR_REJECT;
        }
        killed = mini_os_event_kill_waiters(event_group);
    }
    (void)mini_os_obj_request_destroy(&event_group->obj, event_group, sizeof(mini_os_event_group_t));
    mini_os_irq_restore(irq);

    if (killed != MINI_OS_FALSE)
        (void)mini_os_schedule_yield();
    return MINI_OS_OK;
}

mini_os_err_t mini_os_event_group_enable_kill(mini_os_event_group_t* event_group)
{
    if (event_group == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    mini_os_obj_enable_kill(&event_group->obj);
    return MINI_OS_OK;
}

/* Test whether current flags satisfy mask under WHOLE or OR mode. */
static mini_os_bool_t mini_os_event_satisfied(const mini_os_event_group_t* event_group, mini_os_uint32_t mask)
{
    if (event_group->event_type == MINI_OS_EVENT_WHOLE_TYPE)
        return ((event_group->event & mask) == mask) ? MINI_OS_TRUE : MINI_OS_FALSE;
    return ((event_group->event & mask) != 0u) ? MINI_OS_TRUE : MINI_OS_FALSE;
}

/* Wake every waiter whose mask is satisfied. Bits are not cleared here; each woken
 * waiter re-checks and auto-clears in wait(), re-parking if a peer consumed them first.
 * Caller holds IRQ lock. */
static mini_os_bool_t mini_os_event_wake_satisfied(mini_os_event_group_t* event_group)
{
    mini_os_list_t*   node;
    mini_os_list_t*   next;
    mini_os_thread_t* thread;
    mini_os_bool_t    woken = MINI_OS_FALSE;

    for (node = event_group->wait_list.next; node != &event_group->wait_list; node = next)
    {
        next = node->next;
        thread = mini_os_container_of(node, mini_os_thread_t, wait_node);
        if (!mini_os_event_satisfied(event_group, thread->wait_mask))
            continue;
        mini_os_sync_wake_thread(thread, MINI_OS_TRUE);
        woken = MINI_OS_TRUE;
    }
    return woken;
}

/* Apply event flags and wake satisfied waiters atomically under IRQ lock. */
static mini_os_bool_t mini_os_event_apply(mini_os_event_group_t* event_group, mini_os_uint32_t event)
{
    mini_os_irq_t  irq;
    mini_os_bool_t woken;

    irq = mini_os_irq_save();
    if (event_group->event_type == MINI_OS_EVENT_WHOLE_TYPE)
        event_group->event = event;
    else
        event_group->event |= event;
    woken = mini_os_event_wake_satisfied(event_group);
    mini_os_irq_restore(irq);
    return woken;
}

mini_os_err_t mini_os_event_group_set(mini_os_event_group_t* event_group, mini_os_uint32_t event)
{
    mini_os_err_t  err;
    mini_os_bool_t woken;

    if (event_group == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    err = mini_os_obj_acquire(&event_group->obj);
    if (err != MINI_OS_OK)
        return err;

    woken = mini_os_event_apply(event_group, event);
    mini_os_obj_release(&event_group->obj, event_group, sizeof(mini_os_event_group_t));
    if (woken)
        (void)mini_os_schedule_yield();
    return MINI_OS_OK;
}

mini_os_err_t mini_os_event_group_set_isr(mini_os_event_group_t* event_group, mini_os_uint32_t event)
{
    mini_os_err_t err;

    if (event_group == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    err = mini_os_obj_acquire(&event_group->obj);
    if (err != MINI_OS_OK)
        return err;

    (void)mini_os_event_apply(event_group, event);
    mini_os_obj_release(&event_group->obj, event_group, sizeof(mini_os_event_group_t));
    return MINI_OS_OK;
}

mini_os_err_t mini_os_event_group_get(mini_os_event_group_t* event_group, mini_os_uint32_t* event)
{
    mini_os_err_t err;
    mini_os_irq_t irq;

    if (event_group == MINI_OS_NULL || event == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    err = mini_os_obj_acquire(&event_group->obj);
    if (err != MINI_OS_OK)
        return err;

    irq = mini_os_irq_save();
    *event = event_group->event;
    mini_os_irq_restore(irq);
    mini_os_obj_release(&event_group->obj, event_group, sizeof(mini_os_event_group_t));
    return MINI_OS_OK;
}

mini_os_err_t mini_os_event_group_clear(mini_os_event_group_t* event_group, mini_os_uint32_t event)
{
    mini_os_err_t err;
    mini_os_irq_t irq;

    if (event_group == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    err = mini_os_obj_acquire(&event_group->obj);
    if (err != MINI_OS_OK)
        return err;

    irq = mini_os_irq_save();
    event_group->event &= ~event;
    mini_os_irq_restore(irq);
    mini_os_obj_release(&event_group->obj, event_group, sizeof(mini_os_event_group_t));
    return MINI_OS_OK;
}

mini_os_err_t mini_os_event_group_set_auto_clear(mini_os_event_group_t* event_group, mini_os_bool_t is_auto_clear)
{
    mini_os_err_t err;
    mini_os_irq_t irq;

    if (event_group == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
    err = mini_os_obj_acquire(&event_group->obj);
    if (err != MINI_OS_OK)
        return err;

    irq = mini_os_irq_save();
    event_group->is_auto_clear = is_auto_clear;
    mini_os_irq_restore(irq);
    mini_os_obj_release(&event_group->obj, event_group, sizeof(mini_os_event_group_t));
    return MINI_OS_OK;
}

mini_os_err_t mini_os_event_group_wait(mini_os_event_group_t* event_group, mini_os_uint32_t mask, mini_os_tick_t timeout_tick, mini_os_uint32_t* out_event)
{
    mini_os_uint32_t deadline = 0;
    mini_os_err_t    err;

    if (event_group == MINI_OS_NULL || mask == 0u)
        return MINI_OS_ERR_INVAL;
    err = mini_os_obj_acquire(&event_group->obj);
    if (err != MINI_OS_OK)
        return err;
    if (timeout_tick > 0 && timeout_tick != (mini_os_tick_t)-1)
    {
        mini_os_tick_t now = 0;

        (void)mini_os_get_tick(&now);
        deadline = (mini_os_uint32_t)now + (mini_os_uint32_t)timeout_tick;
    }

    for (;;)
    {
        mini_os_irq_t irq = mini_os_irq_save();

        if (mini_os_event_satisfied(event_group, mask))
        {
            if (out_event != MINI_OS_NULL)
                *out_event = event_group->event & mask;
            if (event_group->is_auto_clear)
                event_group->event &= ~mask;
            mini_os_irq_restore(irq);
            err = MINI_OS_OK;
            break;
        }
        if (mini_os_obj_is_destroyed(&event_group->obj) != MINI_OS_FALSE)
        {
            mini_os_irq_restore(irq);
            err = MINI_OS_ERR_DEAD;
            break;
        }
        if (timeout_tick == 0)
        {
            mini_os_irq_restore(irq);
            err = MINI_OS_ERR_AGAIN;
            break;
        }
        if (mini_os_thread_get_current() == MINI_OS_NULL)
        {
            mini_os_irq_restore(irq);
            err = MINI_OS_ERR_INVAL;
            break;
        }
        /* Park atomically under IRQ lock; recompute remaining ticks on retry to keep
         * the overall deadline exact when another waiter consumed auto-cleared bits. */
        if (timeout_tick != (mini_os_tick_t)-1)
        {
            mini_os_uint32_t remain = mini_os_tick_until(deadline);

            if (remain == 0u)
            {
                mini_os_irq_restore(irq);
                err = MINI_OS_ERR_TIMEOUT;
                break;
            }
            if (mini_os_sync_wait_park(&event_group->wait_list, mask, (mini_os_tick_t)remain, irq, &event_group->obj, event_group, sizeof(mini_os_event_group_t)) != MINI_OS_OK)
            {
                err = MINI_OS_ERR_TIMEOUT;
                break;
            }
        }
        else if (mini_os_sync_wait_park(&event_group->wait_list, mask, timeout_tick, irq, &event_group->obj, event_group, sizeof(mini_os_event_group_t)) != MINI_OS_OK)
        {
            err = MINI_OS_ERR_TIMEOUT;
            break;
        }
    }
    mini_os_obj_release(&event_group->obj, event_group, sizeof(mini_os_event_group_t));
    return err;
}

#endif /* MINI_OS_EVENT */
