/**
 * @file mini_slot.c
 * @author H-000-H
 * @brief 槽位池实现 (线程/中断安全的定长索引分配器)
 * @note 临界区策略按后端分发:
 * @note - ESP_PLATFORM        : 池内嵌 portMUX_TYPE (mini_slot_t.mux_storage)
 * @note - CONFIG_OS_FREERTOS: taskENTER_CRITICAL / taskEXIT_CRITICAL (非 ESP)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "mini_slot.h"

#include "mini_critical.h"

#if defined(ESP_PLATFORM)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal_amp.h"
#elif defined(CONFIG_OS_FREERTOS)
#include "FreeRTOS.h"
#include "task.h"
#endif

/* -------------------------------------------------------------------------- */
/* 临界区 (按后端分发)                                                         */
/* -------------------------------------------------------------------------- */
#if defined(ESP_PLATFORM)
/**
 * @brief ESP 平台: 池内嵌 portMUX_TYPE, 任务与 ISR 分别走对应入口
 */
_Static_assert(sizeof(portMUX_TYPE) <= MINI_SLOT_MUX_STORAGE_SIZE,
	       "MINI_SLOT_MUX_STORAGE_SIZE too small for portMUX_TYPE");

typedef uint32_t mini_slot_irq_t;

MINI_STATIC_INLINE portMUX_TYPE *mini_slot_mux(mini_slot_t *pool)
{
	return (portMUX_TYPE *)pool->mux_storage;
}

MINI_STATIC_INLINE mini_slot_irq_t mini_slot_enter(mini_slot_t *pool)
{
	portMUX_TYPE *mux = mini_slot_mux(pool);
	if (hal_is_in_isr())
		portENTER_CRITICAL_ISR(mux);
	else
		taskENTER_CRITICAL(mux);
	return 0U;
}

MINI_STATIC_INLINE void mini_slot_exit(mini_slot_t *pool, mini_slot_irq_t irq)
{
	MINI_UNUSED_PARAM(irq);
	portMUX_TYPE *mux = mini_slot_mux(pool);
	if (hal_is_in_isr())
		portEXIT_CRITICAL_ISR(mux);
	else
		taskEXIT_CRITICAL(mux);
}

MINI_STATIC_INLINE void mini_slot_mux_init(mini_slot_t *pool)
{
	portMUX_INITIALIZE(mini_slot_mux(pool));
}

#elif defined(CONFIG_OS_FREERTOS)
/**
 * @brief 非 ESP FreeRTOS: 内核嵌套临界区 (port 内部自带嵌套计数, 无需存储)
 */
typedef uint32_t mini_slot_irq_t;

MINI_STATIC_INLINE mini_slot_irq_t mini_slot_enter(mini_slot_t *pool)
{
	MINI_UNUSED_PARAM(pool);
	taskENTER_CRITICAL();
	return 0U;
}

MINI_STATIC_INLINE void mini_slot_exit(mini_slot_t *pool, mini_slot_irq_t irq)
{
	MINI_UNUSED_PARAM(pool);
	MINI_UNUSED_PARAM(irq);
	taskEXIT_CRITICAL();
}

MINI_STATIC_INLINE void mini_slot_mux_init(mini_slot_t *pool)
{
	MINI_UNUSED_PARAM(pool);
}

#else
/**
 * @brief 裸机 / mini-os / RT-Thread: 可嵌套关中断
 */
typedef mini_irq_state_t mini_slot_irq_t;

MINI_STATIC_INLINE mini_slot_irq_t mini_slot_enter(mini_slot_t *pool)
{
	MINI_UNUSED_PARAM(pool);
	return mini_critical_enter();
}

MINI_STATIC_INLINE void mini_slot_exit(mini_slot_t *pool, mini_slot_irq_t irq)
{
	MINI_UNUSED_PARAM(pool);
	mini_critical_exit(irq);
}

MINI_STATIC_INLINE void mini_slot_mux_init(mini_slot_t *pool)
{
	MINI_UNUSED_PARAM(pool);
}

#endif /* 临界区分发 */

/* -------------------------------------------------------------------------- */
/* 位图辅助: 1 bit / 槽位, 找空位直接用编译器内建 CTZ                         */
/* -------------------------------------------------------------------------- */
#define MINI_SLOT_BITS_PER_BYTE 8u

MINI_STATIC_INLINE size_t mini_slot_bitmap_bytes(size_t slot_count)
{
	return (slot_count + MINI_SLOT_BITS_PER_BYTE - 1u) / MINI_SLOT_BITS_PER_BYTE;
}

/* -------------------------------------------------------------------------- */
/* 槽位池 API                                                                  */
/* -------------------------------------------------------------------------- */

mt_err_t mini_slot_init(mini_slot_t *pool, volatile uint8_t *used_slots, size_t slot_count)
{
	if (!pool || !used_slots || slot_count == 0)
		return MINI_ERR_INVAL;

	pool->used_slots = used_slots;
	pool->slot_count = slot_count;

	/* 按位图字节数清零 (1 bit / 槽位, 避免按 slot_count 清零导致越界写) */
	const size_t bytes = mini_slot_bitmap_bytes(slot_count);
	for (size_t iter_index = 0; iter_index < bytes; iter_index++)
		used_slots[iter_index] = 0;

	mini_slot_mux_init(pool);

	return MINI_OK;
}

int mini_slot_claim(mini_slot_t *pool)
{
	if (!pool || !pool->used_slots || pool->slot_count == 0)
		return MINI_ERR_INVAL;

	mini_slot_irq_t irq = mini_slot_enter(pool);

	int	     claimed_index = -1;
	const size_t bytes	   = mini_slot_bitmap_bytes(pool->slot_count);

	for (size_t byte_index = 0; byte_index < bytes; byte_index++) {
		uint8_t free_bits = (uint8_t)~pool->used_slots[byte_index];

		/* 最后一个字节掩掉超出 slot_count 的位 */
		if (byte_index == bytes - 1u) {
			const size_t tail = pool->slot_count & 7u;

			if (tail != 0u)
				free_bits &= (uint8_t)((1u << tail) - 1u);
		}
		if (free_bits == 0u)
			continue;

		const uint8_t bit   = (uint8_t)__builtin_ctz((unsigned)free_bits);
		claimed_index	    = (int)((byte_index << 3) + bit);
		pool->used_slots[byte_index] |= (uint8_t)(1u << bit);
		break;
	}

	mini_slot_exit(pool, irq);
	return claimed_index;
}

mt_err_t mini_slot_release(mini_slot_t *pool, int slot_index)
{
	if (!pool || !pool->used_slots || slot_index < 0 || (size_t)slot_index >= pool->slot_count)
		return MINI_ERR_INVAL;

	mini_slot_irq_t irq = mini_slot_enter(pool);
	pool->used_slots[slot_index >> 3] &= (uint8_t)~(1u << (slot_index & 7));
	mini_slot_exit(pool, irq);
	return MINI_OK;
}

bool mini_slot_is_used(mini_slot_t *pool, int slot_index)
{
	if (!pool || !pool->used_slots || slot_index < 0 || (size_t)slot_index >= pool->slot_count)
		return false;
	return (pool->used_slots[slot_index >> 3] & (uint8_t)(1u << (slot_index & 7))) != 0u;
}
