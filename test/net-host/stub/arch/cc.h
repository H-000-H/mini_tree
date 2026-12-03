#ifndef LWIP_ARCH_CC_H
#define LWIP_ARCH_CC_H
/**
 * @file cc.h
 * @brief host 侧 lwIP 平台适配头 (Linux/x86_64, 仅测试用)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <endian.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define LWIP_PLATFORM_DIAG(x) \
    do {                      \
        printf x;             \
    } while (0)
#define LWIP_PLATFORM_ASSERT(x)                    \
    do {                                           \
        fprintf(stderr, "lwIP assert: %s\n", (x)); \
        abort();                                   \
    } while (0)
#define LWIP_RAND() ((uint32_t)rand())

typedef uint32_t sys_prot_t;

#endif /* LWIP_ARCH_CC_H */
