/**
 * @file obj.h
 * @author H-000-H
 * @brief Shared kernel-object header for reference counting and deferred destruction.
 * @details Embedded in every sync-primitive descriptor so heap/static ownership,
 *          in-flight reference tracking, and deferred reclamation share one path.
 *          obj_ref is 1 (creator) + 1 per active API call, mutated only with IRQs masked.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef MINI_OS_OBJ_H
#define MINI_OS_OBJ_H
#include "minierr.h"
#include "memory.h"
#include "redef.h"
#if defined(__cplusplus)
extern "C"
{
#endif

#define MINI_OS_OBJ_FLAG_HEAP_OWNED 0x01u /**< descriptor allocated from kernel heap */
#define MINI_OS_OBJ_FLAG_DESTROY 0x02u    /**< destroy requested; new acquires are rejected */
#define MINI_OS_OBJ_FLAG_KILL 0x04u       /**< destroy wakes parked waiters instead of failing */
#define MINI_OS_OBJ_FLAG_TIMEOUT 0x08u    /**< killed waiters report TIMEOUT instead of DEAD */

typedef struct
{
    mini_os_uint8_t obj_ref;   /**< 1 (creator) + in-flight API calls */
    mini_os_uint8_t obj_flags; /**< MINI_OS_OBJ_FLAG_* bitmask */
} mini_os_obj_t;

/**
 * @brief Parked-thread object reference saved on the TCB.
 * @note Allows thread deletion during a blocking sync call to drop the acquired
 *       reference (and reclaim the object if last) instead of leaking it.
 */
typedef struct mini_os_wait_ref
{
    mini_os_obj_t* obj;
    void*          storage;
    mini_os_size_t size;
} mini_os_wait_ref_t;

/** Initialize header with creator reference (obj_ref = 1). */
MINI_OS_STATIC_INLINE void mini_os_obj_init(mini_os_obj_t* obj, mini_os_bool_t heap_owned)
{
    obj->obj_ref = 1u;
    obj->obj_flags = (heap_owned != MINI_OS_FALSE) ? (mini_os_uint8_t)MINI_OS_OBJ_FLAG_HEAP_OWNED : (mini_os_uint8_t)0u;
}

MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_obj_is_heap_owned(const mini_os_obj_t* obj) { return ((obj->obj_flags & (mini_os_uint8_t)MINI_OS_OBJ_FLAG_HEAP_OWNED) != 0u) ? MINI_OS_TRUE : MINI_OS_FALSE; }

/** True for caller-supplied storage; checked by delete/delete_static to reject mismatches. */
MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_obj_is_static(const mini_os_obj_t* obj) { return (mini_os_obj_is_heap_owned(obj) == MINI_OS_FALSE) ? MINI_OS_TRUE : MINI_OS_FALSE; }

MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_obj_is_destroyed(const mini_os_obj_t* obj) { return ((obj->obj_flags & (mini_os_uint8_t)MINI_OS_OBJ_FLAG_DESTROY) != 0u) ? MINI_OS_TRUE : MINI_OS_FALSE; }

MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_obj_is_kill_enabled(const mini_os_obj_t* obj) { return ((obj->obj_flags & (mini_os_uint8_t)MINI_OS_OBJ_FLAG_KILL) != 0u) ? MINI_OS_TRUE : MINI_OS_FALSE; }

MINI_OS_STATIC_INLINE mini_os_bool_t mini_os_obj_kill_reports_timeout(const mini_os_obj_t* obj) { return ((obj->obj_flags & (mini_os_uint8_t)MINI_OS_OBJ_FLAG_TIMEOUT) != 0u) ? MINI_OS_TRUE : MINI_OS_FALSE; }

/** Error code returned to waiters woken by a kill-armed destroy. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_obj_kill_error(const mini_os_obj_t* obj) { return (mini_os_obj_kill_reports_timeout(obj) != MINI_OS_FALSE) ? MINI_OS_ERR_TIMEOUT : MINI_OS_ERR_DEAD; }

/** Current reference count (must be read with IRQs masked). */
MINI_OS_STATIC_INLINE mini_os_uint8_t mini_os_obj_user_count(const mini_os_obj_t* obj) { return obj->obj_ref; }

/** Allow destroy to wake parked waiters with MINI_OS_ERR_DEAD. */
MINI_OS_STATIC_INLINE void mini_os_obj_enable_kill(mini_os_obj_t* obj)
{
    mini_os_irq_t irq = mini_os_irq_save();

    obj->obj_flags |= (mini_os_uint8_t)MINI_OS_OBJ_FLAG_KILL;
    mini_os_irq_restore(irq);
}

/** Allow destroy to wake parked waiters with MINI_OS_ERR_TIMEOUT. */
MINI_OS_STATIC_INLINE void mini_os_obj_enable_kill_reports_timeout(mini_os_obj_t* obj)
{
    mini_os_irq_t irq = mini_os_irq_save();

    obj->obj_flags |= (mini_os_uint8_t)(MINI_OS_OBJ_FLAG_KILL | MINI_OS_OBJ_FLAG_TIMEOUT);
    mini_os_irq_restore(irq);
}

/** Reclaim descriptor storage (caller must hold IRQ lock; zeroes static storage). */
MINI_OS_STATIC_INLINE void mini_os_obj_free_storage(mini_os_obj_t* obj, void* storage, mini_os_size_t size)
{
    if (mini_os_obj_is_heap_owned(obj) != MINI_OS_FALSE)
        (void)mini_os_free(storage);
    else
        MINI_OS_MEMSET(storage, 0, size);
}

/** Acquire an in-flight reference; returns MINI_OS_ERR_REJECT once destroy is requested. */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_obj_acquire(mini_os_obj_t* obj)
{
    mini_os_irq_t irq = mini_os_irq_save();
    mini_os_err_t err = MINI_OS_OK;

    if (mini_os_obj_is_destroyed(obj) != MINI_OS_FALSE)
        err = MINI_OS_ERR_REJECT;
    else
        obj->obj_ref = (mini_os_uint8_t)(obj->obj_ref + 1u);
    mini_os_irq_restore(irq);
    return err;
}

/** Drop an in-flight reference and reclaim storage if destroy is pending and ref hits 0. */
MINI_OS_STATIC_INLINE void mini_os_obj_release(mini_os_obj_t* obj, void* storage, mini_os_size_t size)
{
    mini_os_irq_t  irq = mini_os_irq_save();
    mini_os_bool_t reclaim = MINI_OS_FALSE;

    if (obj->obj_ref > 0u)
        obj->obj_ref = (mini_os_uint8_t)(obj->obj_ref - 1u);
    if (obj->obj_ref == 0u && mini_os_obj_is_destroyed(obj) != MINI_OS_FALSE)
        reclaim = MINI_OS_TRUE;
    if (reclaim != MINI_OS_FALSE)
        mini_os_obj_free_storage(obj, storage, size);
    mini_os_irq_restore(irq);
}

/**
 * @brief Mark object destroyed and drop the creator reference.
 * @return MINI_OS_OK if reclaimed immediately; MINI_OS_ERR_REJECT if in-flight
 *         users remain (the last mini_os_obj_release() will reclaim storage).
 */
MINI_OS_STATIC_INLINE mini_os_err_t mini_os_obj_request_destroy(mini_os_obj_t* obj, void* storage, mini_os_size_t size)
{
    mini_os_irq_t irq = mini_os_irq_save();
    mini_os_err_t err = MINI_OS_OK;

    obj->obj_flags |= (mini_os_uint8_t)MINI_OS_OBJ_FLAG_DESTROY;
    if (obj->obj_ref > 0u)
        obj->obj_ref = (mini_os_uint8_t)(obj->obj_ref - 1u);
    if (obj->obj_ref > 0u)
        err = MINI_OS_ERR_REJECT;
    else
        mini_os_obj_free_storage(obj, storage, size);
    mini_os_irq_restore(irq);
    return err;
}

#if defined(__cplusplus)
}
#endif
#endif /* MINI_OS_OBJ_H */
