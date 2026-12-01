/**
 * @copyright SPDX-License-Identifier: Apache-2.0
 * @file port.c
 * @brief Cortex-M port C support: FPU init, CPUID check, MSP sentinel, and SVC dispatch
 * @author H-000-H
 */
#include "port.h"

#include "minierr.h"
#include "mini_config.h"
#include "redef.h"

/* Accessed directly from svc_handler in port.S */
svc_call_back g_svc_cb = NULL;
void* g_svc_arg = NULL;

/* SCB->CPUID (0xE000ED00) part-number field bits[15:4] */
#define MINI_OS_SCB_CPUID 0xE000ED00U
#define MINI_OS_CPUID_PARTNO_SHIFT 4
#define MINI_OS_CPUID_PARTNO_MASK 0xFFFU
#define MINI_OS_CPUID_PARTNO_M0 0xC20U
#define MINI_OS_CPUID_PARTNO_M0P 0xC60U
#define MINI_OS_CPUID_PARTNO_M3 0xC23U
#define MINI_OS_CPUID_PARTNO_M4 0xC24U
#define MINI_OS_CPUID_PARTNO_M7 0xC27U

#if MINI_OS_ARCH_HAS_FPU && MINI_OS_USE_FPU
#define MINI_OS_CPACR 0xE000ED88U
#define MINI_OS_CPACR_FPU_MASK (0xFU << 20) /* CP10/CP11 full access */

/* Pre-main constructor: enable FPU before any FP instruction or context switch runs. */
MINI_OS_CONSTRUCTOR(MINI_OS_FPU_ENABLE_CONSTRUCTOR)
static void mini_os_fpu_enable_ctor(void)
{
    volatile mini_os_uint32_t* cpacr = (volatile mini_os_uint32_t*)MINI_OS_CPACR;

    *cpacr |= MINI_OS_CPACR_FPU_MASK;
    __asm__ volatile("dsb\n"
                     "isb" ::
                         : "memory");
}
#endif /* MINI_OS_ARCH_HAS_FPU && MINI_OS_USE_FPU */

mini_os_err_t mini_os_cpu_probe(void)
{
    volatile mini_os_uint32_t* cpuid = (volatile mini_os_uint32_t*)MINI_OS_SCB_CPUID;
    mini_os_uint32_t           partno = (*cpuid >> MINI_OS_CPUID_PARTNO_SHIFT) & MINI_OS_CPUID_PARTNO_MASK;

#if MINI_OS_ARCH == MINI_OS_ARCH_M0
    if (partno != MINI_OS_CPUID_PARTNO_M0 && partno != MINI_OS_CPUID_PARTNO_M0P)
#elif MINI_OS_ARCH == MINI_OS_ARCH_M3
    if (partno != MINI_OS_CPUID_PARTNO_M3)
#elif MINI_OS_ARCH == MINI_OS_ARCH_M4
    if (partno != MINI_OS_CPUID_PARTNO_M4)
#elif MINI_OS_ARCH == MINI_OS_ARCH_M7
    if (partno != MINI_OS_CPUID_PARTNO_M7)
#else
#error "mini-os: unsupported MINI_OS_ARCH value in mini_os_cpu_probe"
#endif
        return MINI_OS_ERR_NOTSUPP;
    return MINI_OS_OK;
}

/* Pre-main fail-fast guard: halt before mismatched port assembly can corrupt stacks. */
MINI_OS_CONSTRUCTOR(MINI_OS_CPU_PROBE_CONSTRUCTOR)
static void mini_os_cpu_probe_ctor(void)
{
    if (mini_os_cpu_probe() != MINI_OS_OK)
    {
        for (;;)
        {
        }
    }
}

#if MINI_OS_STACK_OVERFLOW_CHECK
/* MSP stack `[__mini_os_heap_end, _estack)` grows down; `__mini_os_heap_end` is hit first. */
extern mini_os_uint32_t __mini_os_heap_end;

MINI_OS_CONSTRUCTOR(MINI_OS_STACK_SENTINEL_CONSTRUCTOR)
static void mini_os_stack_sentinel_ctor(void) { __mini_os_heap_end = MINI_OS_STACK_MAGIC; }

void mini_os_stack_overflow_check(void)
{
    if (__mini_os_heap_end != MINI_OS_STACK_MAGIC)
    {
        for (;;)
        {
        }
    }
}
#endif /* MINI_OS_STACK_OVERFLOW_CHECK */

void mini_os_svc_set_callback(svc_call_back cb, void* arg)
{
    g_svc_cb = cb;
    g_svc_arg = arg;
}

mini_os_uint8_t mini_os_svc_get_num(mini_os_uint32_t* frame)
{
    mini_os_uint32_t pc = frame[6];                       /* Stacked PC = instruction after 2-byte Thumb SVC */
    mini_os_uint8_t  num = *((mini_os_uint8_t*)(pc - 1)); /* [pc-2] = 0xDF opcode, [pc-1] = imm8 */
    return num;
}

void mini_os_svc_dispatch(mini_os_uint32_t* frame, svc_call_back cb, void* arg)
{
    if (cb != NULL)
        cb(frame, arg);
}
