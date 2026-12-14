/**
 * @file os_vectors.h
 * @author H-000-H
 * @brief 向量表里 SVC / PendSV / SysTick 该接谁 — 由 OS 后端决定，板级不要再猜
 * @note  各内核对这三个异常入口的命名不一致:
 *          FreeRTOS  : 端口函数在 FreeRTOSConfig.h 里被改名成 CMSIS 名字
 *                      (SVC_Handler / PendSV_Handler)，SysTick 走 xPortSysTickHandler
 *          mini-os   : port.S 里是小写的 svc_handler / pendsv_handler /
 *                      mini_os_systick_handler
 *          RT-Thread : PendSV 用 CMSIS 名字；SysTick_Handler 由 mini-tree 后端提供
 *        板级向量表直接用 MINI_OS_VEC_* 即可，不需要 include 各内核的头。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARD_OS_VECTORS_H
#define BOARD_OS_VECTORS_H

#include "config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 没有 OS 接管时的兜底入口，板级可覆盖（默认用测试板的 Default_Handler） */
#ifndef MINI_OS_VEC_NONE
#ifdef Default_Handler
#define MINI_OS_VEC_NONE Default_Handler
#else
extern void Default_Handler(void);
#define MINI_OS_VEC_NONE Default_Handler
#endif
#endif

#if defined(CONFIG_OS_FREERTOS)
extern void SVC_Handler(void);
extern void PendSV_Handler(void);
extern void xPortSysTickHandler(void);
#define MINI_OS_VEC_SVC SVC_Handler
#define MINI_OS_VEC_PENDSV PendSV_Handler
#define MINI_OS_VEC_SYSTICK xPortSysTickHandler

#elif defined(CONFIG_OS_MINI_OS)
extern void svc_handler(void);
extern void pendsv_handler(void);
extern void mini_os_systick_handler(void);
#define MINI_OS_VEC_SVC svc_handler
#define MINI_OS_VEC_PENDSV pendsv_handler
#define MINI_OS_VEC_SYSTICK mini_os_systick_handler

#elif defined(CONFIG_OS_RTTHREAD)
extern void PendSV_Handler(void);
extern void SysTick_Handler(void); /* 由 mini_backend_rtthread.c 提供 */
#define MINI_OS_VEC_SVC MINI_OS_VEC_NONE
#define MINI_OS_VEC_PENDSV PendSV_Handler
#define MINI_OS_VEC_SYSTICK SysTick_Handler

#else
extern void SysTick_Handler(void); /* 由 arch/arm/cortex-m/arch_tick.c 提供 (weak), 供裸机 xtask 时基使用 */
#define MINI_OS_VEC_SVC MINI_OS_VEC_NONE
#define MINI_OS_VEC_PENDSV MINI_OS_VEC_NONE
#define MINI_OS_VEC_SYSTICK SysTick_Handler
#endif

#ifdef __cplusplus
}
#endif

#endif /* BOARD_OS_VECTORS_H */
