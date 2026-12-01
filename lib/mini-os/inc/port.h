/**
 * @file port.h
 * @author H-000-H
 * @brief Cortex-M architecture port interface
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef PORT_H
#define PORT_H
#ifdef __cplusplus
extern "C"
{
#endif
#include <redef.h>
typedef void (*svc_call_back)(mini_os_uint32_t* frame, void* arg);

/** @brief Register the SVC handler callback and opaque argument (`MINI_OS_NULL` disables). */
void mini_os_svc_set_callback(svc_call_back cb, void* arg);

/** @brief Extract the 8-bit SVC immediate from stacked exception @p frame. */
mini_os_uint8_t mini_os_svc_get_num(mini_os_uint32_t* frame);

/** @brief Invoke @p cb (if non-NULL) with stacked SVC @p frame and @p arg. */
void mini_os_svc_dispatch(mini_os_uint32_t* frame, svc_call_back cb, void* arg);

/* Context-switch and exception entry points (implemented in port.S) */
void pendsv_handler(void);

void svc_handler(void);

void mini_os_start_first_thread(void);

void mini_os_yield_trigger(void);

/** @brief Full data and instruction synchronization barrier (`dsb` + `isb`). */
void mini_os_barrier(void);

/** @brief Enter low-power wait-for-interrupt (`wfi`). */
void mini_os_wfi(void);

/** @brief Spin-wait hint (`yield`). */
void mini_os_pause(void);

/** @brief Set NVIC priority for @p irq (`0` = highest). */
mini_os_err_t mini_os_nvic_set_priority(mini_os_uint32_t irq, mini_os_uint32_t priority);

/** @brief Write Process Stack Pointer (`PSP`). */
void mini_os_psp_set(mini_os_uint32_t psp);

/** @brief Write `CONTROL` register followed by `isb`. */
void mini_os_set_control(mini_os_uint32_t control);

/**
 * @brief Verify running Cortex-M CPUID part number matches compiled `MINI_OS_ARCH`.
 * @return MINI_OS_OK on match, MINI_OS_ERR_NOTSUPP on mismatch (also checked pre-main).
 */
mini_os_err_t mini_os_cpu_probe(void);

#if MINI_OS_STACK_OVERFLOW_CHECK
/**
 * @brief Check MSP stack sentinel at `__mini_os_heap_end`; halts if overwritten.
 */
void mini_os_stack_overflow_check(void);
#endif /* MINI_OS_STACK_OVERFLOW_CHECK */

#if MINI_OS_ARCH == MINI_OS_ARCH_M7
/** @brief Invalidate and enable L1 instruction cache. */
void mini_os_icache_enable(void);

/** @brief Disable L1 instruction cache. */
void mini_os_icache_disable(void);

/** @brief Invalidate all sets/ways and enable L1 data cache. */
void mini_os_dcache_enable(void);

/** @brief Disable L1 data cache and clean+invalidate all dirty lines. */
void mini_os_dcache_disable(void);

/** @brief Invalidate I-cache lines covering `[addr, addr + size)` (32-byte aligned out). */
void mini_os_icache_invalidate_by_addr(void* addr, mini_os_uint32_t size);

/**
 * @brief Perform D-cache maintenance (`MINI_OS_CACHE_FLUSH` / `MINI_OS_CACHE_INVALIDATE`) on `[addr, addr + size)`.
 * @return MINI_OS_OK, or MINI_OS_ERR_INVAL if @p ops selects neither operation.
 * @note Range rounds outward to 32-byte cache lines. DMA TX: `FLUSH` before transfer.
 *       DMA RX: `INVALIDATE` after transfer — invalidate-only discards dirty data
 *       without writeback, so the buffer must be cache-line aligned and untouched by CPU.
 */
mini_os_err_t mini_os_dcache_ops(void* addr, mini_os_uint32_t size, mini_os_uint32_t ops);
#endif /* MINI_OS_ARCH == MINI_OS_ARCH_M7 */

#ifdef __cplusplus
}
#endif
#endif /* PORT_H */
