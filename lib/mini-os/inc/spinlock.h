/**
 * @file spinlock.h
 * @author H-000-H
 * @brief Header-only spinlock (compiled only when MINI_OS_SPINLOCK == 1).
 * @details Two modes selected by MINI_OS_SPINLOCK_ATOMIC:
 *  - Atomic (SMP, 1): non-reentrant TAS spinlock; pauses (or polls MINI_OS_SPINLOCK_NUM
 *    iterations when MINI_OS_SPINLOCK_YIELD == 1) and yields on contention.
 *  - Single-core (default, 0): reentrant IRQ-masked critical section with nesting count.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef SPINLOCK_H
#define SPINLOCK_H
#include <mini_config.h>

#if MINI_OS_SPINLOCK
#ifdef __cplusplus
extern "C"
{
#endif
#include "minierr.h"
#include <port.h>
#include <redef.h>
#include <schedule.h>

typedef struct mini_os_spinlock mini_os_spinlock_t;

struct mini_os_spinlock
{
#if MINI_OS_SPINLOCK_ATOMIC
    mini_os_atomic_int8_t locked; /**< 0 = unlocked, 1 = locked */
#else
    mini_os_irq_t   irq;  /**< interrupt state saved at outermost lock */
    mini_os_uint8_t nest; /**< nesting depth */
#endif /* MINI_OS_SPINLOCK_ATOMIC */
};

MINI_OS_STATIC_INLINE mini_os_err_t mini_os_spinlock_init(mini_os_spinlock_t* spinlock)
{
    if (spinlock == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
#if MINI_OS_SPINLOCK_ATOMIC
    MINI_OS_ATOMIC_STORE(&spinlock->locked, 0, MINI_OS_RELAXED);
#else
    spinlock->irq = 0;
    spinlock->nest = 0;
#endif /* MINI_OS_SPINLOCK_ATOMIC */
    return MINI_OS_OK;
}

/**
 * @brief Acquire spinlock.
 * @note In atomic mode, TEST_AND_SET returns non-zero while already held; single-core
 *       mode is reentrant and records the restore state only at nest == 0.
 */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_spinlock_lock(mini_os_spinlock_t* spinlock)
{
    if (spinlock == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
#if MINI_OS_SPINLOCK_ATOMIC
    while (MINI_OS_ATOMIC_TEST_AND_SET(&spinlock->locked, MINI_OS_ACQUIRE))
    {
#if MINI_OS_SPINLOCK_YIELD
        mini_os_uint32_t i;

        for (i = 0; i < MINI_OS_SPINLOCK_NUM; i++)
        {
            if (MINI_OS_ATOMIC_LOAD(&spinlock->locked, MINI_OS_RELAXED) == 0)
                break;
            mini_os_pause();
        }
#else
        mini_os_pause();
#endif /* MINI_OS_SPINLOCK_YIELD */
        (void)mini_os_schedule_yield();
    }
#else
    {
        mini_os_irq_t irq = mini_os_irq_save();

        if (spinlock->nest == 0u)
            spinlock->irq = irq;
        spinlock->nest++;
    }
#endif /* MINI_OS_SPINLOCK_ATOMIC */
    return MINI_OS_OK;
}

/** Release spinlock (returns MINI_OS_ERR_INVAL in single-core mode if unheld). */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_spinlock_unlock(mini_os_spinlock_t* spinlock)
{
    if (spinlock == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
#if MINI_OS_SPINLOCK_ATOMIC
    MINI_OS_ATOMIC_STORE(&spinlock->locked, 0, MINI_OS_RELEASE);
#else
    if (spinlock->nest == 0u)
        return MINI_OS_ERR_INVAL;
    spinlock->nest--;
    if (spinlock->nest == 0u)
        mini_os_irq_restore(spinlock->irq);
#endif /* MINI_OS_SPINLOCK_ATOMIC */
    return MINI_OS_OK;
}

MINI_OS_STATIC_INLINE mini_os_err_t mini_os_spinlock_is_locked(mini_os_spinlock_t* spinlock, mini_os_bool_t* locked)
{
    if (spinlock == MINI_OS_NULL || locked == MINI_OS_NULL)
        return MINI_OS_ERR_INVAL;
#if MINI_OS_SPINLOCK_ATOMIC
    *locked = (MINI_OS_ATOMIC_LOAD(&spinlock->locked, MINI_OS_RELAXED) != 0) ? MINI_OS_TRUE : MINI_OS_FALSE;
#else
    *locked = (spinlock->nest > 0u) ? MINI_OS_TRUE : MINI_OS_FALSE;
#endif /* MINI_OS_SPINLOCK_ATOMIC */
    return MINI_OS_OK;
}
#ifdef __cplusplus
}
#endif
#endif /* MINI_OS_SPINLOCK */
#endif /* SPINLOCK_H */
