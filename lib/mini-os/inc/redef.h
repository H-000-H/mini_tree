/**
 * @file redef.h
 * @author H-000-H
 * @brief Freestanding base types, compiler abstractions, atomics, and utility macros.
 * @note Targets 32-bit platforms with no C library dependency (uses only <stddef.h>).
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef REDEF_H
#define REDEF_H

#include <stddef.h> /* freestanding compiler header */

#if defined(__cplusplus)
extern "C"
{
#endif
#include <mini_config.h>

/* Base types */
typedef signed char        mini_os_int8_t;
typedef signed short       mini_os_int16_t;
typedef signed int         mini_os_int32_t;
typedef signed long long   mini_os_int64_t;
typedef unsigned char      mini_os_uint8_t;
typedef unsigned short     mini_os_uint16_t;
typedef unsigned int       mini_os_uint32_t;
typedef unsigned long long mini_os_uint64_t;
typedef mini_os_int8_t     mini_os_bool_t;
typedef size_t             mini_os_size_t;

/* Volatile base types */
typedef volatile signed char    mini_os_volatile_int8_t;
typedef volatile signed short   mini_os_volatile_int16_t;
typedef volatile signed int     mini_os_volatile_int32_t;
typedef volatile unsigned char  mini_os_volatile_uint8_t;
typedef volatile unsigned short mini_os_volatile_uint16_t;
typedef volatile unsigned int   mini_os_volatile_uint32_t;

/* Kernel scalar types */
typedef mini_os_int32_t mini_os_err_t;
typedef signed long     mini_os_irq_t;
typedef signed long     mini_os_tick_t;
typedef signed long     mini_os_user_data_t;

#define MINI_OS_TRUE (1)
#define MINI_OS_FALSE (0)

/* Use nullptr in C++ (where void* does not implicitly convert) and (void*)0 in C;
 * falls back to integer 0 when MINI_OS_NULL_TO_STANDARD is 0. */
#if MINI_OS_NULL_TO_STANDARD
#ifdef __cplusplus
#define MINI_OS_NULL nullptr
#else
#define MINI_OS_NULL ((void*)0)
#endif
#else
#define MINI_OS_NULL (0)
#endif

#define MINI_OS_UINT8_MAX (0xffu)
#define MINI_OS_UINT16_MAX (0xffffu)
#define MINI_OS_UINT32_MAX (0xffffffffu)
#define MINI_OS_DELAY_FOREVER ((mini_os_tick_t) - 1)
#define MINI_OS_WAIT_FOREVER ((mini_os_tick_t) - 1)

/* Compiler builtins and attributes */
#if defined(__clang__) || defined(__GNUC__)
#define MINI_OS_VA_START(x, l) __builtin_va_start(x, l)
#define MINI_OS_VA_END(x) __builtin_va_end(x)
#define MINI_OS_VA_ARG(x, l) __builtin_va_arg(x, l)
#define MINI_OS_SECTION(x) __attribute__((section(x)))
#define MINI_OS_CLZ(x) (__builtin_clz(x))
#define MINI_OS_CTZ(x) (__builtin_ctz(x))
#define MINI_OS_POPCOUNT(x) (__builtin_popcount(x))
#define MINI_OS_BSWAP(x) (__builtin_bswap(x))
#define MINI_OS_ALIGN(x) __attribute__((aligned(x)))
#define MINI_OS_UNUSED(x) __attribute__((unused))
#define MINI_OS_USED(x) __attribute__((used))
#define MINI_OS_NO_RETURN __attribute__((noreturn))
#define MINI_OS_FORCE_INLINE __attribute__((always_inline))
#define MINI_OS_WEAK __attribute__((weak))
#define MINI_OS_INLINE __inline
#define MINI_OS_STATIC static
#define MINI_OS_STATIC_INLINE static __inline
#define MINI_OS_STATIC_FORCE_INLINE static __attribute__((always_inline))
#define MINI_OS_TYPEOF(x) __typeof__(x)
#define MINI_OS_CONSTRUCTOR(x) __attribute__((constructor(x)))
#define MINI_OS_ASM __attribute__((naked))
#else
#define MINI_OS_INLINE inline
#define MINI_OS_STATIC static
#define MINI_OS_STATIC_INLINE static inline
#define MINI_OS_WEAK           /* no portable C equivalent */
#define MINI_OS_CONSTRUCTOR(x) /* no portable C equivalent */

/* Pure C 32-bit bit-operation fallbacks (CLZ/CTZ return 32 when x == 0). */
MINI_OS_STATIC_INLINE mini_os_uint32_t mini_os_clz_fallback(mini_os_uint32_t x)
{
    mini_os_uint32_t n = 0u;
    if (x == 0u)
        return 32u;
    while ((x & 0x80000000u) == 0u)
    {
        n++;
        x <<= 1u;
    }
    return n;
}

MINI_OS_STATIC_INLINE mini_os_uint32_t mini_os_ctz_fallback(mini_os_uint32_t x)
{
    mini_os_uint32_t n = 0u;
    if (x == 0u)
        return 32u;
    while ((x & 1u) == 0u)
    {
        n++;
        x >>= 1u;
    }
    return n;
}

MINI_OS_STATIC_INLINE mini_os_uint32_t mini_os_popcount_fallback(mini_os_uint32_t x)
{
    mini_os_uint32_t n = 0u;
    while (x != 0u)
    {
        x &= x - 1u;
        n++;
    }
    return n;
}

MINI_OS_STATIC_INLINE mini_os_uint32_t mini_os_bswap_fallback(mini_os_uint32_t x) { return ((x & 0x000000FFu) << 24) | ((x & 0x0000FF00u) << 8) | ((x & 0x00FF0000u) >> 8) | ((x & 0xFF000000u) >> 24); }

#define MINI_OS_CLZ(x) mini_os_clz_fallback((mini_os_uint32_t)(x))
#define MINI_OS_CTZ(x) mini_os_ctz_fallback((mini_os_uint32_t)(x))
#define MINI_OS_POPCOUNT(x) mini_os_popcount_fallback((mini_os_uint32_t)(x))
#define MINI_OS_BSWAP(x) mini_os_bswap_fallback((mini_os_uint32_t)(x))
#endif

/* Interrupt masking primitives (implemented in port.S; PRIMASK by default, or
 * BASEPRI when MINI_OS_IRQ_MAX_SYSCALL_PRIORITY is defined on M3/M4/M7). */
void          mini_os_irq_disable(void);
void          mini_os_irq_enable(void);
mini_os_irq_t mini_os_irq_save(void);                       /**< save state and mask (nestable) */
void          mini_os_irq_restore(mini_os_irq_t irq_level); /**< restore saved state */

#include <critical.h>

/* Atomic types and operations */
#if defined(__clang__) || defined(__GNUC__)
typedef mini_os_int8_t  mini_os_atomic_int8_t;
typedef mini_os_uint8_t mini_os_atomic_uint8_t;

typedef mini_os_int16_t  mini_os_atomic_int16_t;
typedef mini_os_uint16_t mini_os_atomic_uint16_t;

typedef mini_os_int32_t  mini_os_atomic_int32_t;
typedef mini_os_uint32_t mini_os_atomic_uint32_t;

#define MINI_OS_RELAXED __ATOMIC_RELAXED
#define MINI_OS_ACQUIRE __ATOMIC_ACQUIRE
#define MINI_OS_RELEASE __ATOMIC_RELEASE
#define MINI_OS_ACQ_REL __ATOMIC_ACQ_REL
#define MINI_OS_SEQ_CST __ATOMIC_SEQ_CST
#define MINI_OS_ATOMIC_STORE(ptr, value, mem) __atomic_store_n((ptr), (value), (mem))
#define MINI_OS_ATOMIC_LOAD(ptr, mem) __atomic_load_n((ptr), (mem))
#define MINI_OS_ATOMIC_ADD_FETCH(ptr, value, mem) __atomic_add_fetch((ptr), (value), (mem))
#define MINI_OS_ATOMIC_SUB_FETCH(ptr, value, mem) __atomic_sub_fetch((ptr), (value), (mem))
#define MINI_OS_ATOMIC_FETCH_ADD(ptr, value, mem) __atomic_fetch_add((ptr), (value), (mem))
#define MINI_OS_ATOMIC_FETCH_SUB(ptr, value, mem) __atomic_fetch_sub((ptr), (value), (mem))
#define MINI_OS_ATOMIC_TEST_AND_SET(ptr, mem) __atomic_test_and_set((ptr), (mem))
#define MINI_OS_ATOMIC_CAS(ptr, expected, desired, mem_success, mem_fail) __atomic_compare_exchange_n((ptr), (expected), (desired), MINI_OS_TRUE, (mem_success), (mem_fail))
#define MINI_OS_ATOMIC_EXCHANGE(ptr, value, mem) __atomic_exchange_n((ptr), (value), (mem))
#define MINI_OS_ATOMIC_INIT(ptr, val) MINI_OS_ATOMIC_STORE((ptr), (val), MINI_OS_RELAXED)
#else
typedef mini_os_volatile_int8_t  mini_os_atomic_int8_t;
typedef mini_os_volatile_uint8_t mini_os_atomic_uint8_t;

typedef mini_os_volatile_int16_t  mini_os_atomic_int16_t;
typedef mini_os_volatile_uint16_t mini_os_atomic_uint16_t;

typedef mini_os_volatile_int32_t  mini_os_atomic_int32_t;
typedef mini_os_volatile_uint32_t mini_os_atomic_uint32_t;

#define MINI_OS_RELAXED 0
#define MINI_OS_ACQUIRE 0
#define MINI_OS_RELEASE 0
#define MINI_OS_ACQ_REL 0
#define MINI_OS_SEQ_CST 0

/* ISO C11 _Generic atomic fallback (single-core UP: masks IRQs around each access;
 * memory-order arguments are accepted for API parity only). */

#define MINI_OS_ATOMIC_STORE_FN(SUFFIX, TYPE, VTYPE)                                                                                                                                                                                                     \
    MINI_OS_STATIC_INLINE void mini_os_atomic_store_##SUFFIX(VTYPE* ptr, TYPE value)                                                                                                                                                                     \
    {                                                                                                                                                                                                                                                    \
        mini_os_irq_t irq = mini_os_irq_save();                                                                                                                                                                                                          \
        *ptr = value;                                                                                                                                                                                                                                    \
        mini_os_irq_restore(irq);                                                                                                                                                                                                                        \
    }

#define MINI_OS_ATOMIC_LOAD_FN(SUFFIX, TYPE, VTYPE)                                                                                                                                                                                                      \
    MINI_OS_STATIC_INLINE TYPE mini_os_atomic_load_##SUFFIX(const VTYPE* ptr)                                                                                                                                                                            \
    {                                                                                                                                                                                                                                                    \
        mini_os_irq_t irq = mini_os_irq_save();                                                                                                                                                                                                          \
        TYPE          value = *ptr;                                                                                                                                                                                                                      \
        mini_os_irq_restore(irq);                                                                                                                                                                                                                        \
        return value;                                                                                                                                                                                                                                    \
    }

#define MINI_OS_ATOMIC_FETCH_ADD_FN(SUFFIX, TYPE, VTYPE)                                                                                                                                                                                                 \
    MINI_OS_STATIC_INLINE TYPE mini_os_atomic_fetch_add_##SUFFIX(VTYPE* ptr, TYPE value)                                                                                                                                                                 \
    {                                                                                                                                                                                                                                                    \
        mini_os_irq_t irq = mini_os_irq_save();                                                                                                                                                                                                          \
        TYPE          old = *ptr;                                                                                                                                                                                                                        \
        *ptr = old + value;                                                                                                                                                                                                                              \
        mini_os_irq_restore(irq);                                                                                                                                                                                                                        \
        return old;                                                                                                                                                                                                                                      \
    }

#define MINI_OS_ATOMIC_FETCH_SUB_FN(SUFFIX, TYPE, VTYPE)                                                                                                                                                                                                 \
    MINI_OS_STATIC_INLINE TYPE mini_os_atomic_fetch_sub_##SUFFIX(VTYPE* ptr, TYPE value)                                                                                                                                                                 \
    {                                                                                                                                                                                                                                                    \
        mini_os_irq_t irq = mini_os_irq_save();                                                                                                                                                                                                          \
        TYPE          old = *ptr;                                                                                                                                                                                                                        \
        *ptr = old - value;                                                                                                                                                                                                                              \
        mini_os_irq_restore(irq);                                                                                                                                                                                                                        \
        return old;                                                                                                                                                                                                                                      \
    }

#define MINI_OS_ATOMIC_CAS_FN(SUFFIX, TYPE, VTYPE)                                                                                                                                                                                                       \
    MINI_OS_STATIC_INLINE mini_os_int32_t mini_os_atomic_cas_##SUFFIX(VTYPE* ptr, TYPE* expected, TYPE desired)                                                                                                                                          \
    {                                                                                                                                                                                                                                                    \
        mini_os_irq_t   irq = mini_os_irq_save();                                                                                                                                                                                                        \
        mini_os_int32_t result;                                                                                                                                                                                                                          \
        if (*ptr == *expected)                                                                                                                                                                                                                           \
        {                                                                                                                                                                                                                                                \
            *ptr = desired;                                                                                                                                                                                                                              \
            result = MINI_OS_TRUE;                                                                                                                                                                                                                       \
        }                                                                                                                                                                                                                                                \
        else                                                                                                                                                                                                                                             \
        {                                                                                                                                                                                                                                                \
            *expected = *ptr;                                                                                                                                                                                                                            \
            result = MINI_OS_FALSE;                                                                                                                                                                                                                      \
        }                                                                                                                                                                                                                                                \
        mini_os_irq_restore(irq);                                                                                                                                                                                                                        \
        return result;                                                                                                                                                                                                                                   \
    }

#define MINI_OS_ATOMIC_EXCHANGE_FN(SUFFIX, TYPE, VTYPE)                                                                                                                                                                                                  \
    MINI_OS_STATIC_INLINE TYPE mini_os_atomic_exchange_##SUFFIX(VTYPE* ptr, TYPE value)                                                                                                                                                                  \
    {                                                                                                                                                                                                                                                    \
        mini_os_irq_t irq = mini_os_irq_save();                                                                                                                                                                                                          \
        TYPE          old = *ptr;                                                                                                                                                                                                                        \
        *ptr = value;                                                                                                                                                                                                                                    \
        mini_os_irq_restore(irq);                                                                                                                                                                                                                        \
        return old;                                                                                                                                                                                                                                      \
    }

MINI_OS_ATOMIC_STORE_FN(int8, mini_os_int8_t, mini_os_volatile_int8_t)
MINI_OS_ATOMIC_STORE_FN(uint8, mini_os_uint8_t, mini_os_volatile_uint8_t)
MINI_OS_ATOMIC_STORE_FN(int16, mini_os_int16_t, mini_os_volatile_int16_t)
MINI_OS_ATOMIC_STORE_FN(uint16, mini_os_uint16_t, mini_os_volatile_uint16_t)
MINI_OS_ATOMIC_STORE_FN(int32, mini_os_int32_t, mini_os_volatile_int32_t)
MINI_OS_ATOMIC_STORE_FN(uint32, mini_os_uint32_t, mini_os_volatile_uint32_t)

MINI_OS_ATOMIC_LOAD_FN(int8, mini_os_int8_t, mini_os_volatile_int8_t)
MINI_OS_ATOMIC_LOAD_FN(uint8, mini_os_uint8_t, mini_os_volatile_uint8_t)
MINI_OS_ATOMIC_LOAD_FN(int16, mini_os_int16_t, mini_os_volatile_int16_t)
MINI_OS_ATOMIC_LOAD_FN(uint16, mini_os_uint16_t, mini_os_volatile_uint16_t)
MINI_OS_ATOMIC_LOAD_FN(int32, mini_os_int32_t, mini_os_volatile_int32_t)
MINI_OS_ATOMIC_LOAD_FN(uint32, mini_os_uint32_t, mini_os_volatile_uint32_t)

MINI_OS_ATOMIC_FETCH_ADD_FN(int8, mini_os_int8_t, mini_os_volatile_int8_t)
MINI_OS_ATOMIC_FETCH_ADD_FN(uint8, mini_os_uint8_t, mini_os_volatile_uint8_t)
MINI_OS_ATOMIC_FETCH_ADD_FN(int16, mini_os_int16_t, mini_os_volatile_int16_t)
MINI_OS_ATOMIC_FETCH_ADD_FN(uint16, mini_os_uint16_t, mini_os_volatile_uint16_t)
MINI_OS_ATOMIC_FETCH_ADD_FN(int32, mini_os_int32_t, mini_os_volatile_int32_t)
MINI_OS_ATOMIC_FETCH_ADD_FN(uint32, mini_os_uint32_t, mini_os_volatile_uint32_t)

MINI_OS_ATOMIC_FETCH_SUB_FN(int8, mini_os_int8_t, mini_os_volatile_int8_t)
MINI_OS_ATOMIC_FETCH_SUB_FN(uint8, mini_os_uint8_t, mini_os_volatile_uint8_t)
MINI_OS_ATOMIC_FETCH_SUB_FN(int16, mini_os_int16_t, mini_os_volatile_int16_t)
MINI_OS_ATOMIC_FETCH_SUB_FN(uint16, mini_os_uint16_t, mini_os_volatile_uint16_t)
MINI_OS_ATOMIC_FETCH_SUB_FN(int32, mini_os_int32_t, mini_os_volatile_int32_t)
MINI_OS_ATOMIC_FETCH_SUB_FN(uint32, mini_os_uint32_t, mini_os_volatile_uint32_t)

MINI_OS_ATOMIC_CAS_FN(int8, mini_os_int8_t, mini_os_volatile_int8_t)
MINI_OS_ATOMIC_CAS_FN(uint8, mini_os_uint8_t, mini_os_volatile_uint8_t)
MINI_OS_ATOMIC_CAS_FN(int16, mini_os_int16_t, mini_os_volatile_int16_t)
MINI_OS_ATOMIC_CAS_FN(uint16, mini_os_uint16_t, mini_os_volatile_uint16_t)
MINI_OS_ATOMIC_CAS_FN(int32, mini_os_int32_t, mini_os_volatile_int32_t)
MINI_OS_ATOMIC_CAS_FN(uint32, mini_os_uint32_t, mini_os_volatile_uint32_t)

MINI_OS_ATOMIC_EXCHANGE_FN(int8, mini_os_int8_t, mini_os_volatile_int8_t)
MINI_OS_ATOMIC_EXCHANGE_FN(uint8, mini_os_uint8_t, mini_os_volatile_uint8_t)
MINI_OS_ATOMIC_EXCHANGE_FN(int16, mini_os_int16_t, mini_os_volatile_int16_t)
MINI_OS_ATOMIC_EXCHANGE_FN(uint16, mini_os_uint16_t, mini_os_volatile_uint16_t)
MINI_OS_ATOMIC_EXCHANGE_FN(int32, mini_os_int32_t, mini_os_volatile_int32_t)
MINI_OS_ATOMIC_EXCHANGE_FN(uint32, mini_os_uint32_t, mini_os_volatile_uint32_t)

#undef MINI_OS_ATOMIC_STORE_FN
#undef MINI_OS_ATOMIC_LOAD_FN
#undef MINI_OS_ATOMIC_FETCH_ADD_FN
#undef MINI_OS_ATOMIC_FETCH_SUB_FN
#undef MINI_OS_ATOMIC_CAS_FN
#undef MINI_OS_ATOMIC_EXCHANGE_FN

#define MINI_OS_ATOMIC_STORE(ptr, value, mem)                                                                                                                                                                                                            \
    _Generic((ptr),                                                                                                                                                                                                                                      \
        mini_os_volatile_int8_t*: mini_os_atomic_store_int8,                                                                                                                                                                                             \
        mini_os_volatile_uint8_t*: mini_os_atomic_store_uint8,                                                                                                                                                                                           \
        mini_os_volatile_int16_t*: mini_os_atomic_store_int16,                                                                                                                                                                                           \
        mini_os_volatile_uint16_t*: mini_os_atomic_store_uint16,                                                                                                                                                                                         \
        mini_os_volatile_int32_t*: mini_os_atomic_store_int32,                                                                                                                                                                                           \
        mini_os_volatile_uint32_t*: mini_os_atomic_store_uint32)((ptr), (value))

#define MINI_OS_ATOMIC_LOAD(ptr, mem)                                                                                                                                                                                                                    \
    _Generic((ptr),                                                                                                                                                                                                                                      \
        mini_os_volatile_int8_t*: mini_os_atomic_load_int8,                                                                                                                                                                                              \
        mini_os_volatile_uint8_t*: mini_os_atomic_load_uint8,                                                                                                                                                                                            \
        mini_os_volatile_int16_t*: mini_os_atomic_load_int16,                                                                                                                                                                                            \
        mini_os_volatile_uint16_t*: mini_os_atomic_load_uint16,                                                                                                                                                                                          \
        mini_os_volatile_int32_t*: mini_os_atomic_load_int32,                                                                                                                                                                                            \
        mini_os_volatile_uint32_t*: mini_os_atomic_load_uint32,                                                                                                                                                                                          \
        const mini_os_volatile_int8_t*: mini_os_atomic_load_int8,                                                                                                                                                                                        \
        const mini_os_volatile_uint8_t*: mini_os_atomic_load_uint8,                                                                                                                                                                                      \
        const mini_os_volatile_int16_t*: mini_os_atomic_load_int16,                                                                                                                                                                                      \
        const mini_os_volatile_uint16_t*: mini_os_atomic_load_uint16,                                                                                                                                                                                    \
        const mini_os_volatile_int32_t*: mini_os_atomic_load_int32,                                                                                                                                                                                      \
        const mini_os_volatile_uint32_t*: mini_os_atomic_load_uint32)((ptr))

#define MINI_OS_ATOMIC_FETCH_ADD(ptr, value, mem)                                                                                                                                                                                                        \
    _Generic((ptr),                                                                                                                                                                                                                                      \
        mini_os_volatile_int8_t*: mini_os_atomic_fetch_add_int8,                                                                                                                                                                                         \
        mini_os_volatile_uint8_t*: mini_os_atomic_fetch_add_uint8,                                                                                                                                                                                       \
        mini_os_volatile_int16_t*: mini_os_atomic_fetch_add_int16,                                                                                                                                                                                       \
        mini_os_volatile_uint16_t*: mini_os_atomic_fetch_add_uint16,                                                                                                                                                                                     \
        mini_os_volatile_int32_t*: mini_os_atomic_fetch_add_int32,                                                                                                                                                                                       \
        mini_os_volatile_uint32_t*: mini_os_atomic_fetch_add_uint32)((ptr), (value))

#define MINI_OS_ATOMIC_FETCH_SUB(ptr, value, mem)                                                                                                                                                                                                        \
    _Generic((ptr),                                                                                                                                                                                                                                      \
        mini_os_volatile_int8_t*: mini_os_atomic_fetch_sub_int8,                                                                                                                                                                                         \
        mini_os_volatile_uint8_t*: mini_os_atomic_fetch_sub_uint8,                                                                                                                                                                                       \
        mini_os_volatile_int16_t*: mini_os_atomic_fetch_sub_int16,                                                                                                                                                                                       \
        mini_os_volatile_uint16_t*: mini_os_atomic_fetch_sub_uint16,                                                                                                                                                                                     \
        mini_os_volatile_int32_t*: mini_os_atomic_fetch_sub_int32,                                                                                                                                                                                       \
        mini_os_volatile_uint32_t*: mini_os_atomic_fetch_sub_uint32)((ptr), (value))

#define MINI_OS_ATOMIC_CAS(ptr, expected, desired, mem_success, mem_fail)                                                                                                                                                                                \
    _Generic((ptr),                                                                                                                                                                                                                                      \
        mini_os_volatile_int8_t*: mini_os_atomic_cas_int8,                                                                                                                                                                                               \
        mini_os_volatile_uint8_t*: mini_os_atomic_cas_uint8,                                                                                                                                                                                             \
        mini_os_volatile_int16_t*: mini_os_atomic_cas_int16,                                                                                                                                                                                             \
        mini_os_volatile_uint16_t*: mini_os_atomic_cas_uint16,                                                                                                                                                                                           \
        mini_os_volatile_int32_t*: mini_os_atomic_cas_int32,                                                                                                                                                                                             \
        mini_os_volatile_uint32_t*: mini_os_atomic_cas_uint32)((ptr), (expected), (desired))

#define MINI_OS_ATOMIC_EXCHANGE(ptr, value, mem)                                                                                                                                                                                                         \
    _Generic((ptr),                                                                                                                                                                                                                                      \
        mini_os_volatile_int8_t*: mini_os_atomic_exchange_int8,                                                                                                                                                                                          \
        mini_os_volatile_uint8_t*: mini_os_atomic_exchange_uint8,                                                                                                                                                                                        \
        mini_os_volatile_int16_t*: mini_os_atomic_exchange_int16,                                                                                                                                                                                        \
        mini_os_volatile_uint16_t*: mini_os_atomic_exchange_uint16,                                                                                                                                                                                      \
        mini_os_volatile_int32_t*: mini_os_atomic_exchange_int32,                                                                                                                                                                                        \
        mini_os_volatile_uint32_t*: mini_os_atomic_exchange_uint32)((ptr), (value))

#define MINI_OS_ATOMIC_TEST_AND_SET(ptr, mem) (MINI_OS_ATOMIC_EXCHANGE((ptr), 1, (mem)) != 0)
#define MINI_OS_ATOMIC_RUNTIME_INIT(p, val) MINI_OS_ATOMIC_STORE((p), (val), MINI_OS_RELAXED)
#define MINI_OS_ASSERT(condition, fmt) _Static_assert(condition, fmt)
#endif

/* Freestanding memory and string primitives */
#if defined(__clang__) || defined(__GNUC__)
#define MINI_OS_MEMSET(dst, val, n) __builtin_memset((dst), (val), (n))
#define MINI_OS_MEMCPY(dst, src, n) __builtin_memcpy((dst), (src), (n))
#define MINI_OS_MEMMOVE(dst, src, n) __builtin_memmove((dst), (src), (n))
#define MINI_OS_MEMNCPY(dst, src, n) __builtin_memcpy((dst), (src), (n))
#else
MINI_OS_STATIC_INLINE void* mini_os_memset_fallback(void* dst, mini_os_int32_t val, mini_os_size_t n)
{
    mini_os_uint8_t* p = (mini_os_uint8_t*)dst;
    mini_os_size_t   i;

    for (i = 0u; i < n; i++)
        p[i] = (mini_os_uint8_t)val;
    return dst;
}

/* Regions must not overlap; use MINI_OS_MEMMOVE when overlap is possible. */
MINI_OS_STATIC_INLINE void* mini_os_memcpy_fallback(void* dst, const void* src, mini_os_size_t n)
{
    mini_os_uint8_t*       d = (mini_os_uint8_t*)dst;
    const mini_os_uint8_t* s = (const mini_os_uint8_t*)src;
    mini_os_size_t         i;

    for (i = 0u; i < n; i++)
        d[i] = s[i];
    return dst;
}

MINI_OS_STATIC_INLINE void* mini_os_memmove_fallback(void* dst, const void* src, mini_os_size_t n)
{
    mini_os_uint8_t*       d = (mini_os_uint8_t*)dst;
    const mini_os_uint8_t* s = (const mini_os_uint8_t*)src;

    if (d <= s || d >= s + n)
        return mini_os_memcpy_fallback(dst, src, n);
    while (n-- > 0u)
        d[n] = s[n];
    return dst;
}

#define MINI_OS_MEMSET(dst, val, n) mini_os_memset_fallback((dst), (val), (n))
#define MINI_OS_MEMCPY(dst, src, n) mini_os_memcpy_fallback((dst), (src), (n))
#define MINI_OS_MEMMOVE(dst, src, n) mini_os_memmove_fallback((dst), (src), (n))
#define MINI_OS_MEMNCPY(dst, src, n) mini_os_memcpy_fallback((dst), (src), (n))
#endif

#if defined(__clang__) || defined(__GNUC__)
#define MINI_OS_STRCMP(s1, s2) __builtin_strcmp((s1), (s2))
#else
MINI_OS_STATIC_INLINE mini_os_int32_t mini_os_strcmp_fallback(const char* s1, const char* s2)
{
    while (*s1 != '\0' && *s1 == *s2)
    {
        s1++;
        s2++;
    }
    return (mini_os_int32_t)((mini_os_uint8_t)*s1 - (mini_os_uint8_t)*s2);
}
#define MINI_OS_STRCMP(s1, s2) mini_os_strcmp_fallback((s1), (s2))
#endif

/** Bounded string copy; always NUL-terminates dst (empty if name is NULL). */
MINI_OS_STATIC_INLINE void mini_os_set_name(char* dst, const char* name, mini_os_size_t size)
{
    mini_os_size_t i = 0u;

    if (name != MINI_OS_NULL)
    {
        while (name[i] != '\0' && i < size - 1u)
        {
            dst[i] = name[i];
            i++;
        }
    }
    dst[i] = '\0';
}

/** Align x up or down to power-of-2 boundary a. */
#define MINI_OS_MEMORY_ALIGN_UP(x, a) ((((size_t)(x)) + ((size_t)(a) - 1u)) & (~((size_t)(a) - 1u)))
#define MINI_OS_MEMORY_ALIGN_DOWN(x, a) (((size_t)(x)) & ~((size_t)(a) - 1u))

#define MINI_OS_ASSERT(condition, fmt) _Static_assert(condition, fmt)

/** Enclosing structure from member pointer (type-checked on GCC/Clang). */
#if defined(__clang__) || defined(__GNUC__)
#define mini_os_container_of(ptr, type, member)                                                                                                                                                                                                          \
    ({                                                                                                                                                                                                                                                   \
        const MINI_OS_TYPEOF(((type*)0)->member)* mptr = (ptr);                                                                                                                                                                                          \
        (type*)((char*)mptr - __builtin_offsetof(type, member));                                                                                                                                                                                         \
    })
#else
#define mini_os_container_of(ptr, type, member) ((type*)((char*)(ptr) - offsetof(type, member)))
#endif

#define mini_os_boolify(val) (!!(val))

/* Cortex-M SCB / SysTick registers */
#define MINI_OS_PENDSV_IRQ *(volatile mini_os_uint8_t*)0xE000ED22      /**< PendSV priority byte (SHPR3) */
#define MINI_OS_SYSTICK_IRQ *(volatile mini_os_uint8_t*)0xE000ED23     /**< SysTick priority byte (SHPR3) */
#define MINI_OS_SYSTICK_CTRL *(volatile mini_os_uint32_t*)0xE000E010
#define MINI_OS_SYSTICK_RELOAD *(volatile mini_os_uint32_t*)0xE000E014
#define MINI_OS_SYSTICK_VAL *(volatile mini_os_uint32_t*)0xE000E018
#define MINI_OS_SYSTICK_CTRL_ENABLE (1u << 0)
#define MINI_OS_SYSTICK_CTRL_TICKINT (1u << 1)
#define MINI_OS_SYSTICK_CTRL_CLKSOURCE (1u << 2) /**< 1 = processor clock */

#if defined(__cplusplus)
}
#endif

#endif /* REDEF_H */
