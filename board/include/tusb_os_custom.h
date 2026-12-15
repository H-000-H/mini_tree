/**
 * @file tusb_os_custom.h
 * @author H-000-H
 * @brief TinyUSB OPT_OS_CUSTOM 适配头 — 直接基于 mini-tree 内部原语 (mini_backend / mini_critical / mini_time)
 * @note  统一支撑 mini-os / FreeRTOS / RT-Thread / ESP-IDF 全部抢占式内核:
 *        1. 彻底消除 TinyUSB 内置 osal_freertos.h 的头文件目录差异问题 (freertos/FreeRTOS.h vs FreeRTOS.h);
 *        2. 让自研 mini-os 获得完整的 TinyUSB 互斥锁 (_usbd_mutex) 与零空转阻塞事件队列;
 *        3. 全部内核对象采用内嵌静态存储 (_static), 零堆分配、不消耗动态锁池。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef TUSB_OS_CUSTOM_H_
#define TUSB_OS_CUSTOM_H_

#include "compiler_compat.h"
#include "mini_backend.h"
#include "mini_critical.h"
#include "mini_time.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 唤醒 USB 协议栈守护线程 (由 hal_usb_tusb.c 实现)
 * @param[in] in_isr         是否在中断上下文中调用
 * @param[out] yield_pending ISR 下累加是否需要出口切换上下文 (可为 NULL)
 */
void hal_usb_tusb_wake_daemon(bool in_isr, bool *yield_pending);

/* -------------------------------------------------------------------------- */
/* Task & Time API                                                            */
/* -------------------------------------------------------------------------- */
typedef mini_task_handle_t osal_task_handle_t;

TU_ATTR_ALWAYS_INLINE static inline osal_task_handle_t osal_task_get_current_handle(void)
{
	return (osal_task_handle_t)1;
}

TU_ATTR_ALWAYS_INLINE static inline void osal_task_delay(uint32_t msec)
{
	mini_delay_ms(msec);
}

TU_ATTR_ALWAYS_INLINE static inline uint32_t osal_time_millis(void)
{
	return mini_time_ms();
}

/* -------------------------------------------------------------------------- */
/* Spinlock API (可嵌套关中断临界区)                                          */
/* -------------------------------------------------------------------------- */
typedef struct {
	mini_irq_state_t saved_state;
	uint32_t	 nested;
} osal_spinlock_t;

#define OSAL_SPINLOCK_DEF(_name, _int_set) osal_spinlock_t _name = { 0U, 0U }

TU_ATTR_ALWAYS_INLINE static inline void osal_spin_init(osal_spinlock_t *ctx)
{
	if (ctx) {
		ctx->saved_state = 0U;
		ctx->nested	 = 0U;
	}
}

TU_ATTR_ALWAYS_INLINE static inline void osal_spin_deinit(osal_spinlock_t *ctx)
{
	MINI_UNUSED_PARAM(ctx);
}

TU_ATTR_ALWAYS_INLINE static inline void osal_spin_lock(osal_spinlock_t *ctx, bool in_isr)
{
	MINI_UNUSED_PARAM(in_isr);
	if (!ctx)
		return;
	mini_irq_state_t st = mini_critical_enter();
	if (ctx->nested == 0U)
		ctx->saved_state = st;
	ctx->nested++;
}

TU_ATTR_ALWAYS_INLINE static inline void osal_spin_unlock(osal_spinlock_t *ctx, bool in_isr)
{
	MINI_UNUSED_PARAM(in_isr);
	if (!ctx || ctx->nested == 0U)
		return;
	ctx->nested--;
	if (ctx->nested == 0U)
		mini_critical_exit(ctx->saved_state);
}

/* -------------------------------------------------------------------------- */
/* Binary Semaphore API (静态存储)                                            */
/* -------------------------------------------------------------------------- */
typedef struct {
	uint8_t	    storage[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);
	mini_sem_t *sem;
} osal_semaphore_def_t;

typedef osal_semaphore_def_t *osal_semaphore_t;

TU_ATTR_ALWAYS_INLINE static inline osal_semaphore_t
osal_semaphore_create(osal_semaphore_def_t *semdef)
{
	if (!semdef)
		return NULL;
	semdef->sem = NULL;
	if (mini_sem_create_binary_static(&semdef->sem, semdef->storage, sizeof(semdef->storage)) !=
	    MINI_OK)
		return NULL;
	return semdef;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_semaphore_delete(osal_semaphore_t semd_hdl)
{
	if (semd_hdl && semd_hdl->sem) {
		mini_sem_destroy(semd_hdl->sem);
		semd_hdl->sem = NULL;
	}
	return true;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_semaphore_post(osal_semaphore_t sem_hdl, bool in_isr)
{
	if (!sem_hdl || !sem_hdl->sem)
		return false;
	if (in_isr) {
		bool yield = false;
		bool ok	   = mini_sem_post_from_isr(sem_hdl->sem, &yield);
		mini_yield_from_isr(yield);
		return ok;
	}
	return mini_sem_post(sem_hdl->sem);
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_semaphore_wait(osal_semaphore_t sem_hdl,
							     uint32_t	      msec)
{
	if (!sem_hdl || !sem_hdl->sem)
		return false;
	uint32_t wait_ms = (msec == UINT32_MAX) ? MINI_WAIT_FOREVER : msec;
	return mini_sem_wait(sem_hdl->sem, wait_ms) == MINI_OK;
}

TU_ATTR_ALWAYS_INLINE static inline void osal_semaphore_reset(osal_semaphore_t sem_hdl)
{
	if (sem_hdl && sem_hdl->sem)
		MINI_IGNORE_RESULT(mini_sem_wait(sem_hdl->sem, 0U));
}

/* -------------------------------------------------------------------------- */
/* Mutex API (静态存储, 支持优先级继承)                                       */
/* -------------------------------------------------------------------------- */
typedef struct {
	uint8_t	      storage[MINI_MUTEX_STORAGE_SIZE] MINI_ALIGNED(4);
	mini_mutex_t *mtx;
} osal_mutex_def_t;

typedef osal_mutex_def_t *osal_mutex_t;

TU_ATTR_ALWAYS_INLINE static inline osal_mutex_t osal_mutex_create(osal_mutex_def_t *mdef)
{
	if (!mdef)
		return NULL;
	mdef->mtx = NULL;
	if (mini_mutex_create_static(&mdef->mtx, mdef->storage, sizeof(mdef->storage)) != MINI_OK)
		return NULL;
	return mdef;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_mutex_delete(osal_mutex_t mutex_hdl)
{
	if (mutex_hdl && mutex_hdl->mtx) {
		mini_mutex_destroy(mutex_hdl->mtx);
		mutex_hdl->mtx = NULL;
	}
	return true;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_mutex_lock(osal_mutex_t mutex_hdl, uint32_t msec)
{
	if (!mutex_hdl || !mutex_hdl->mtx)
		return false;
	uint32_t wait_ms = (msec == UINT32_MAX) ? MINI_WAIT_FOREVER : msec;
	return mini_mutex_lock(mutex_hdl->mtx, wait_ms) == MINI_OK;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_mutex_unlock(osal_mutex_t mutex_hdl)
{
	if (!mutex_hdl || !mutex_hdl->mtx)
		return false;
	return mini_mutex_unlock(mutex_hdl->mtx) == MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* Queue API (静态环形缓冲 + 二值信号量事件唤醒, 零动态队列池消耗)            */
/* -------------------------------------------------------------------------- */
typedef struct {
	uint16_t	  depth;
	uint16_t	  item_sz;
	volatile uint16_t wr_idx;
	volatile uint16_t rd_idx;
	volatile uint16_t count;
	uint8_t		 *buf;
	mini_sem_t	 *sem;
	uint8_t		  sem_storage[MINI_SEM_STORAGE_SIZE] MINI_ALIGNED(4);
} osal_queue_def_t;

typedef osal_queue_def_t *osal_queue_t;

#define OSAL_QUEUE_DEF(_int_set, _name, _depth, _type)                   \
	static _type	 _name##_##buf[_depth];                          \
	osal_queue_def_t _name = { .depth   = (uint16_t)(_depth),        \
				   .item_sz = (uint16_t)sizeof(_type),   \
				   .wr_idx  = 0U,                        \
				   .rd_idx  = 0U,                        \
				   .count   = 0U,                        \
				   .buf	    = (uint8_t *)_name##_##buf,  \
				   .sem	    = NULL }

TU_ATTR_ALWAYS_INLINE static inline osal_queue_t osal_queue_create(osal_queue_def_t *qdef)
{
	if (!qdef || !qdef->buf || qdef->depth == 0U || qdef->item_sz == 0U)
		return NULL;
	qdef->wr_idx = 0U;
	qdef->rd_idx = 0U;
	qdef->count  = 0U;
	qdef->sem    = NULL;
	if (mini_sem_create_binary_static(&qdef->sem, qdef->sem_storage,
					  sizeof(qdef->sem_storage)) != MINI_OK)
		return NULL;
	return qdef;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_queue_delete(osal_queue_t qhdl)
{
	if (qhdl) {
		if (qhdl->sem) {
			mini_sem_destroy(qhdl->sem);
			qhdl->sem = NULL;
		}
		mini_irq_state_t st = mini_critical_enter();
		qhdl->wr_idx	    = 0U;
		qhdl->rd_idx	    = 0U;
		qhdl->count	    = 0U;
		mini_critical_exit(st);
	}
	return true;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_queue_empty(osal_queue_t qhdl)
{
	if (!qhdl)
		return true;
	mini_irq_state_t st    = mini_critical_enter();
	bool		 empty = (qhdl->count == 0U);
	mini_critical_exit(st);
	return empty;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_queue_send(osal_queue_t qhdl, const void *data,
							 bool in_isr)
{
	if (!qhdl || !data)
		return false;

	mini_irq_state_t st = mini_critical_enter();
	if (qhdl->count >= qhdl->depth) {
		mini_critical_exit(st);
		return false;
	}
	mini_mem_copy(qhdl->buf + ((size_t)qhdl->wr_idx * qhdl->item_sz), data, qhdl->item_sz);
	qhdl->wr_idx = (uint16_t)((qhdl->wr_idx + 1U) % qhdl->depth);
	qhdl->count++;
	mini_critical_exit(st);

	if (in_isr) {
		bool yield = false;
		if (qhdl->sem)
			MINI_IGNORE_RESULT(mini_sem_post_from_isr(qhdl->sem, &yield));
		hal_usb_tusb_wake_daemon(true, &yield);
		mini_yield_from_isr(yield);
	} else {
		if (qhdl->sem)
			MINI_IGNORE_RESULT(mini_sem_post(qhdl->sem));
		hal_usb_tusb_wake_daemon(false, NULL);
	}
	return true;
}

TU_ATTR_ALWAYS_INLINE static inline bool osal_queue_receive(osal_queue_t qhdl, void *data,
							    uint32_t msec)
{
	if (!qhdl || !data)
		return false;

	uint32_t start = (msec != 0U && msec != UINT32_MAX) ? mini_time_ms() : 0U;

	for (;;) {
		mini_irq_state_t st = mini_critical_enter();
		if (qhdl->count > 0U) {
			mini_mem_copy(data, qhdl->buf + ((size_t)qhdl->rd_idx * qhdl->item_sz),
				      qhdl->item_sz);
			qhdl->rd_idx = (uint16_t)((qhdl->rd_idx + 1U) % qhdl->depth);
			qhdl->count--;
			mini_critical_exit(st);
			return true;
		}
		mini_critical_exit(st);

		if (msec == 0U || !qhdl->sem)
			return false;

		uint32_t wait_ms = MINI_WAIT_FOREVER;
		if (msec != UINT32_MAX) {
			uint32_t elapsed = mini_time_ms() - start;
			if (elapsed >= msec)
				return false;
			wait_ms = msec - elapsed;
		}
		if (mini_sem_wait(qhdl->sem, wait_ms) != MINI_OK)
			return false;
	}
}

#ifdef __cplusplus
}
#endif

#endif /* TUSB_OS_CUSTOM_H_ */
