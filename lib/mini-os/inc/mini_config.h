/**
 * @file mini_config.h
 * @author H-000-H
 * @brief Kernel configuration header (definitions only).
 * @details Every option resolves in three tiers:
 *  1. CONFIG_<NAME>  - Kconfig output (<config.h>)
 *  2. MINI_OS_<NAME> - external build override (-D or parent project)
 *  3. Built-in default
 * @note Feature switches are always defined as 1 or 0; test them with #if, never #ifdef.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef MINI_CONFIG_H
#define MINI_CONFIG_H

/* Pull in mini-tree's <config.h> when present (detected via <compiler_compat.h>,
 * which is intentionally omitted here to avoid macro conflicts). */
#if __has_include(<config.h>) && __has_include(<compiler_compat.h>)
#include <config.h>
#endif

/* 1 = nullptr / (void*)0; 0 = integer 0 (default when Kconfig selects OS_MINI_OS). */
#ifdef CONFIG_MINI_OS_NULL_TO_STANDARD
#define MINI_OS_NULL_TO_STANDARD CONFIG_MINI_OS_NULL_TO_STANDARD
#elif defined(KCONFIG_CONFIG_H) && defined(CONFIG_OS_MINI_OS)
#define MINI_OS_NULL_TO_STANDARD 0
#elif defined(MINI_OS_NULL_TO_STANDARD)
/* external override */
#else
#define MINI_OS_NULL_TO_STANDARD 1
#endif

/* Maximum object name lengths (bytes, including terminating NUL). */
#if defined(CONFIG_MINI_OS_THREADS_NAME_LEN)
#define MINI_OS_THREADS_NAME_LEN CONFIG_MINI_OS_THREADS_NAME_LEN
#elif defined(CONFIG_THREADS_NAME_LEN)
#define MINI_OS_THREADS_NAME_LEN CONFIG_THREADS_NAME_LEN
#elif defined(MINI_OS_THREADS_NAME_LEN)
/* external override */
#else
#define MINI_OS_THREADS_NAME_LEN 32
#endif

#if defined(CONFIG_MINI_OS_QUEUE_NAME_LEN)
#define MINI_OS_QUEUE_NAME_LEN CONFIG_MINI_OS_QUEUE_NAME_LEN
#elif defined(CONFIG_QUEUE_NAME_LEN)
#define MINI_OS_QUEUE_NAME_LEN CONFIG_QUEUE_NAME_LEN
#elif defined(MINI_OS_QUEUE_NAME_LEN)
/* external override */
#else
#define MINI_OS_QUEUE_NAME_LEN 32
#endif

#if defined(CONFIG_MINI_OS_SEMAPHORE_NAME_LEN)
#define MINI_OS_SEMAPHORE_NAME_LEN CONFIG_MINI_OS_SEMAPHORE_NAME_LEN
#elif defined(CONFIG_SEMAPHORE_NAME_LEN)
#define MINI_OS_SEMAPHORE_NAME_LEN CONFIG_SEMAPHORE_NAME_LEN
#elif defined(MINI_OS_SEMAPHORE_NAME_LEN)
/* external override */
#else
#define MINI_OS_SEMAPHORE_NAME_LEN 32
#endif

#define MINI_OS_IDLE_THREAD_NAME "idle_thread"

/* Constructor priorities (0..100 reserved; hardware probes run before kernel init). */
#define MINI_OS_IDLE_THREAD_CONSTRUCTOR 105
#define MINI_OS_FIND_BY_NAME_CONSTRUCTOR 110
#define MINI_OS_SEMAPHORE_REGISTRY_CONSTRUCTOR 111
#define MINI_OS_MUTEX_REGISTRY_CONSTRUCTOR 112
#define MINI_OS_FPU_ENABLE_CONSTRUCTOR 100     /**< runs first before any FP instruction */
#define MINI_OS_CPU_PROBE_CONSTRUCTOR 101      /**< fails fast on core mismatch */
#define MINI_OS_STACK_SENTINEL_CONSTRUCTOR 102 /**< plants sentinel before threads init */
#define MINI_OS_TIMER_DESTRUCTOR 113           /**< timer module init constructor priority */

/**
 * @brief Soft-timer service thread configuration.
 * @note Runs at MINI_OS_PRIORITY - 2 (one step above idle so priority-based lookups
 *       never hit the idle loop, yet still below application work) and spawns lazily
 *       on the first SOFT timer start once the scheduler is running.
 *       Stack size must be >= MINI_OS_THREAD_MIN_STACK_SIZE and 8-byte aligned.
 */
#define MINI_OS_TIMER_THREAD_NAME "timer_thread"
#ifdef CONFIG_MINI_OS_TIMER_THREAD_PRIORITY
#define MINI_OS_TIMER_THREAD_PRIORITY CONFIG_MINI_OS_TIMER_THREAD_PRIORITY
#elif defined(MINI_OS_TIMER_THREAD_PRIORITY)
/* external override */
#else
#define MINI_OS_TIMER_THREAD_PRIORITY (MINI_OS_PRIORITY - 2)
#endif
#ifdef CONFIG_MINI_OS_TIMER_THREAD_STACK_SIZE
#define MINI_OS_TIMER_THREAD_STACK_SIZE CONFIG_MINI_OS_TIMER_THREAD_STACK_SIZE
#elif defined(MINI_OS_TIMER_THREAD_STACK_SIZE)
/* external override */
#else
#define MINI_OS_TIMER_THREAD_STACK_SIZE 512
#endif

/* Software timer module (0 = disabled: omits timer API and SysTick timer hook). */
#ifdef CONFIG_MINI_OS_TIMER
#define MINI_OS_TIMER CONFIG_MINI_OS_TIMER
#elif defined(MINI_OS_TIMER)
/* external override */
#else
#define MINI_OS_TIMER 0
#endif

/* MSP stack-overflow check: plants MINI_OS_STACK_MAGIC at __mini_os_heap_end
 * (the heap/MSP boundary) and verifies it on every idle-loop pass. */
#ifdef CONFIG_MINI_OS_STACK_OVERFLOW_CHECK
#define MINI_OS_STACK_OVERFLOW_CHECK CONFIG_MINI_OS_STACK_OVERFLOW_CHECK
#elif defined(MINI_OS_STACK_OVERFLOW_CHECK)
/* external override */
#else
#define MINI_OS_STACK_OVERFLOW_CHECK 0
#endif

#ifdef CONFIG_MINI_OS_STACK_MAGIC
#define MINI_OS_STACK_MAGIC CONFIG_MINI_OS_STACK_MAGIC
#elif defined(MINI_OS_STACK_MAGIC)
/* external override */
#else
#define MINI_OS_STACK_MAGIC 0x060815u
#endif

#if defined(CONFIG_MINI_OS_SLAB_CHECK_SIZE)
#define MINI_OS_SLAB_CHECK_SIZE CONFIG_MINI_OS_SLAB_CHECK_SIZE
#elif defined(CONFIG_MINI_EXECUTION_SLAB_CHECK_SIZE)
#define MINI_OS_SLAB_CHECK_SIZE CONFIG_MINI_EXECUTION_SLAB_CHECK_SIZE
#elif defined(MINI_OS_SLAB_CHECK_SIZE)
/* external override */
#else
#define MINI_OS_SLAB_CHECK_SIZE 0 /**< 0 = disabled */
#endif

/* Priority levels (multiple of 8, <= 32; 0 = highest, MINI_OS_PRIORITY - 1 = idle). */
#ifdef CONFIG_MINI_OS_PRIORITY
#define MINI_OS_PRIORITY CONFIG_MINI_OS_PRIORITY
#elif defined(MINI_OS_PRIORITY)
/* external override */
#else
#define MINI_OS_PRIORITY 32
#endif

#ifdef CONFIG_MINI_OS_THREAD_MIN_STACK_SIZE
#define MINI_OS_THREAD_MIN_STACK_SIZE CONFIG_MINI_OS_THREAD_MIN_STACK_SIZE
#elif defined(MINI_OS_THREAD_MIN_STACK_SIZE)
/* external override */
#else
#define MINI_OS_THREAD_MIN_STACK_SIZE 256
#endif

/**
 * @brief Enable thread detach/join support (adds corpse-tracking fields to every TCB).
 * @note Controls detach and join together: join pins the terminated TCB until its
 *       return value is collected; detached threads are reaped immediately by idle.
 */
#ifdef CONFIG_MINI_OS_THREAD_DETACH
#define MINI_OS_THREAD_DETACH CONFIG_MINI_OS_THREAD_DETACH
#elif defined(MINI_OS_THREAD_DETACH)
/* external override */
#else
#define MINI_OS_THREAD_DETACH 0
#endif

/* Number of 32-bit ready-bitmap words. */
#ifdef CONFIG_MINI_OS_PRIORITY
#define MINI_OS_PRIORITY_NUM (CONFIG_MINI_OS_PRIORITY / 32)
#elif defined(MINI_OS_PRIORITY_NUM)
/* external override */
#else
#define MINI_OS_PRIORITY_NUM (MINI_OS_PRIORITY / 32)
#endif

/* Sub-groups per priority (time-slice granularity). */
#ifdef CONFIG_MINI_OS_SAME_PRIORITY
#define MINI_OS_SAME_PRIORITY CONFIG_MINI_OS_SAME_PRIORITY
#elif defined(MINI_OS_SAME_PRIORITY)
/* external override */
#else
#define MINI_OS_SAME_PRIORITY (MINI_OS_PRIORITY / 8)
#endif

/* Numeric architecture IDs used by preprocessor #if checks (including port.S). */
#define MINI_OS_ARCH_M0 0
#define MINI_OS_ARCH_M3 1
#define MINI_OS_ARCH_M4 2
#define MINI_OS_ARCH_M7 3

#ifdef CONFIG_ARCH
#define MINI_OS_ARCH CONFIG_ARCH
#elif defined(MINI_OS_ARCH)
/* external override */
#else
#define MINI_OS_ARCH MINI_OS_ARCH_M4
#endif

/* Per-core constants derived from MINI_OS_ARCH (shared with port.S). */
#if MINI_OS_ARCH == MINI_OS_ARCH_M0
#define MINI_OS_NVIC_PRIO_BITS 2
#define MINI_OS_ARCH_HAS_FPU 0
#elif MINI_OS_ARCH == MINI_OS_ARCH_M3
#define MINI_OS_NVIC_PRIO_BITS 4
#define MINI_OS_ARCH_HAS_FPU 0
#elif MINI_OS_ARCH == MINI_OS_ARCH_M4
#define MINI_OS_NVIC_PRIO_BITS 4
#define MINI_OS_ARCH_HAS_FPU 1
#elif MINI_OS_ARCH == MINI_OS_ARCH_M7
#define MINI_OS_NVIC_PRIO_BITS 4
#define MINI_OS_ARCH_HAS_FPU 1
/* L1 D-cache maintenance flags for mini_os_dcache_ops. */
#define MINI_OS_CACHE_FLUSH (1 << 0)      /**< clean dirty lines to memory */
#define MINI_OS_CACHE_INVALIDATE (1 << 1) /**< discard cached lines */
#define MINI_OS_CACHE_LINESIZE 32u
#else
#error "unsupported MINI_OS_ARCH value"
#endif

/* Critical-section IRQ masking: undefined = mask all IRQs via PRIMASK; defined
 * (M3/M4/M7 only) = mask NVIC priorities >= MINI_OS_IRQ_MAX_SYSCALL_PRIORITY via
 * BASEPRI, leaving numerically lower (more urgent) interrupts unmasked. */
#ifdef CONFIG_MINI_OS_IRQ_MAX_SYSCALL_PRIORITY
#define MINI_OS_IRQ_MAX_SYSCALL_PRIORITY CONFIG_MINI_OS_IRQ_MAX_SYSCALL_PRIORITY
#elif defined(MINI_OS_IRQ_MAX_SYSCALL_PRIORITY)
/* external override */
#else
/* default: mask all interrupts via PRIMASK */
#endif

#if defined(MINI_OS_IRQ_MAX_SYSCALL_PRIORITY)
#if MINI_OS_ARCH == MINI_OS_ARCH_M0
#error "MINI_OS_IRQ_MAX_SYSCALL_PRIORITY: Cortex-M0 has no BASEPRI hardware, remove it"
#endif
#if MINI_OS_IRQ_MAX_SYSCALL_PRIORITY == 0
#error "MINI_OS_IRQ_MAX_SYSCALL_PRIORITY must be non-zero (0 would mask nothing)"
#endif
#if MINI_OS_IRQ_MAX_SYSCALL_PRIORITY >= (1 << MINI_OS_NVIC_PRIO_BITS)
#error "MINI_OS_IRQ_MAX_SYSCALL_PRIORITY exceeds the NVIC priority range"
#endif
#define MINI_OS_IRQ_USE_BASEPRI 1

/* Shift priority number into the upper implemented bits of the 8-bit BASEPRI field. */
#define MINI_OS_IRQ_BASEPRI_THRESHOLD ((MINI_OS_IRQ_MAX_SYSCALL_PRIORITY) << (8u - MINI_OS_NVIC_PRIO_BITS))
#else
#define MINI_OS_IRQ_USE_BASEPRI 0
#endif

/* Lazy FPU s16-s31 context save/restore in PendSV (M4/M7; adds a flag word per frame). */
#define MINI_OS_NO_FPU 0
#define MINI_OS_FPU 1
#ifdef CONFIG_MINI_OS_USE_FPU
#define MINI_OS_USE_FPU CONFIG_MINI_OS_USE_FPU
#elif defined(MINI_OS_USE_FPU)
/* external override */
#else
#define MINI_OS_USE_FPU MINI_OS_NO_FPU
#endif

/* Must be >= MINI_OS_THREAD_MIN_STACK_SIZE. */
#ifdef CONFIG_MINI_OS_DEFAULT_IDLE_STACK_SIZE
#define MINI_OS_DEFAULT_IDLE_STACK_SIZE CONFIG_MINI_OS_DEFAULT_IDLE_STACK_SIZE
#elif defined(MINI_OS_DEFAULT_IDLE_STACK_SIZE)
/* external override */
#else
#define MINI_OS_DEFAULT_IDLE_STACK_SIZE 256
#endif

#define MINI_OS_CONTROL_REGISTER_MSP_PRIVILEGE 0u
#define MINI_OS_CONTROL_REGISTER_MSP_USER 1u
#define MINI_OS_CONTROL_REGISTER_PSP_PRIVILEGE 2u
#define MINI_OS_CONTROL_REGISTER_PSP_USER 3u
#define MINI_OS_NONE_THREAD_TO_RESTORE 0u /**< marker: no outgoing thread on first switch */

/* Thread time-wheel slot count (must be a power of 2). */
#ifdef CONFIG_MINI_OS_TICK_WHEEL
#define MINI_OS_TICK_WHEEL CONFIG_MINI_OS_TICK_WHEEL
#elif defined(MINI_OS_TICK_WHEEL)
/* external override */
#else
#define MINI_OS_TICK_WHEEL 32u
#endif

#define MINI_OS_TICK_WHEEL_MASK (MINI_OS_TICK_WHEEL - 1)

/* 64-bit tick counting via 32-bit wrap-around counter (enables mini_os_get_tick_long_time()). */
#ifdef CONFIG_MINI_OS_LONG_TIME
#define MINI_OS_LONG_TIME CONFIG_MINI_OS_LONG_TIME
#elif defined(MINI_OS_LONG_TIME)
/* external override */
#else
#define MINI_OS_LONG_TIME 0
#endif

/* OS tick frequency in Hz (default 1000 = 1 ms per tick). */
#ifdef CONFIG_MINI_OS_DEFAULT_SYSTICK
#define MINI_OS_DEFAULT_SYSTICK CONFIG_MINI_OS_DEFAULT_SYSTICK
#elif defined(MINI_OS_DEFAULT_SYSTICK)
/* external override */
#else
#define MINI_OS_DEFAULT_SYSTICK 1000u
#endif

/* CPU clock in Hz used to compute the SysTick reload value. */
#ifdef CONFIG_MINI_OS_CPU_CLOCK_HZ
#define MINI_OS_CPU_CLOCK_HZ CONFIG_MINI_OS_CPU_CLOCK_HZ
#elif defined(MINI_OS_CPU_CLOCK_HZ)
/* external override */
#else
#define MINI_OS_CPU_CLOCK_HZ 72000000u
#endif

/* Round-robin time slicing among equal-priority threads. */
#ifdef CONFIG_MINI_OS_TIME_SLICE
#define MINI_OS_TIME_SLICE CONFIG_MINI_OS_TIME_SLICE
#elif defined(MINI_OS_TIME_SLICE)
/* external override */
#else
#define MINI_OS_TIME_SLICE 0
#endif

/* Object lookup registries by name (threads, semaphores, mutexes). */
#ifdef CONFIG_MINI_OS_FIND_BY_NAME
#define MINI_OS_FIND_BY_NAME CONFIG_MINI_OS_FIND_BY_NAME
#elif defined(MINI_OS_FIND_BY_NAME)
/* external override */
#else
#define MINI_OS_FIND_BY_NAME 0
#endif

/* 32-bit event groups. */
#ifdef CONFIG_MINI_OS_EVENT
#define MINI_OS_EVENT CONFIG_MINI_OS_EVENT
#elif defined(MINI_OS_EVENT)
/* external override */
#else
#define MINI_OS_EVENT 0
#endif

/* Max mutex priority-inheritance propagation depth (also bounds wait cycles). */
#ifdef CONFIG_MINI_OS_MUTEX_PI_CHAIN_MAX
#define MINI_OS_MUTEX_PI_CHAIN_MAX CONFIG_MINI_OS_MUTEX_PI_CHAIN_MAX
#elif defined(MINI_OS_MUTEX_PI_CHAIN_MAX)
/* external override */
#else
#define MINI_OS_MUTEX_PI_CHAIN_MAX 8u
#endif

/* Header-only spinlock (when 0, inc/spinlock.h compiles to nothing). */
#ifdef CONFIG_MINI_OS_SPINLOCK
#define MINI_OS_SPINLOCK CONFIG_MINI_OS_SPINLOCK
#elif defined(MINI_OS_SPINLOCK)
/* external override */
#else
#define MINI_OS_SPINLOCK 0
#endif

#ifdef CONFIG_MINI_OS_SPINLOCK_ATOMIC
#define MINI_OS_SPINLOCK_ATOMIC CONFIG_MINI_OS_SPINLOCK_ATOMIC
#elif defined(MINI_OS_SPINLOCK_ATOMIC)
/* external override */
#else
#define MINI_OS_SPINLOCK_ATOMIC 0
#endif

#ifdef CONFIG_MINI_OS_SPINLOCK_NUM
#define MINI_OS_SPINLOCK_NUM CONFIG_MINI_OS_SPINLOCK_NUM
#elif defined(MINI_OS_SPINLOCK_NUM)
/* external override */
#else
#define MINI_OS_SPINLOCK_NUM 256
#endif

/* Bounded pause+poll loop (MINI_OS_SPINLOCK_NUM iterations) before yielding in atomic spinlocks. */
#ifdef CONFIG_MINI_OS_SPINLOCK_YIELD
#define MINI_OS_SPINLOCK_YIELD CONFIG_MINI_OS_SPINLOCK_YIELD
#elif defined(MINI_OS_SPINLOCK_YIELD)
/* external override */
#else
#define MINI_OS_SPINLOCK_YIELD 0
#endif

/* Same-priority earliest-deadline-first ordering. */
#ifdef CONFIG_MINI_OS_THREAD_EDF
#define MINI_OS_THREAD_EDF CONFIG_MINI_OS_THREAD_EDF
#elif defined(MINI_OS_THREAD_EDF)
/* external override */
#else
#define MINI_OS_THREAD_EDF 0
#endif

/* Global SCHED_DEADLINE class (EDF + CBS + GRUB reclaiming). */
#ifdef CONFIG_MINI_OS_THREAD_DEADLINE
#define MINI_OS_THREAD_DEADLINE CONFIG_MINI_OS_THREAD_DEADLINE
#elif defined(MINI_OS_THREAD_DEADLINE)
/* external override */
#else
#define MINI_OS_THREAD_DEADLINE 0
#endif

/* Reserved per-TCB direct task notifications. */
#ifdef CONFIG_MINI_OS_NOTIFY
#define MINI_OS_NOTIFY CONFIG_MINI_OS_NOTIFY
#elif defined(MINI_OS_NOTIFY)
/* external override */
#else
#define MINI_OS_NOTIFY 0
#endif

#ifdef CONFIG_MINI_OS_NOTIFY_ARRAY_ENTRIES
#define MINI_OS_NOTIFY_ARRAY_ENTRIES CONFIG_MINI_OS_NOTIFY_ARRAY_ENTRIES
#elif defined(MINI_OS_NOTIFY_ARRAY_ENTRIES)
/* external override */
#else
#define MINI_OS_NOTIFY_ARRAY_ENTRIES 1u
#endif
#endif /* MINI_CONFIG_H */
