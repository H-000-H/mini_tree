/**
 * @file system_init.c
 * @author H-000-H
 * @brief system init 实现
 * @note system_init (C 实现) — 两阶段启动流程
 * @note Phase 1 (Pre-OS): 关中断 → bootloop 检查 → IWDG → 设备树 → EventBus
 * @note Phase 2 (Start-Tasks): 驱动探测 → TWDT → scrubber → seal EventBus → AMP 副核
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "system_init.h"

#include "compiler_compat.h"
#include "config.h"
#include "device.h"
#include "driver.h"
#include "event_bus.h"
#include "hal_amp.h"
#include "interrupt.h"
#include "mini_backend.h"
#include "safe_state.h"
#include "status.h"
#include "system_cfg.h"
#include "system_scrubber.h"
#include "system_wdt.h"

#include "compiler_compat_poison.h"
#if defined(CONFIG_OS_BARE)
#include "xtask.h"
#elif defined(CONFIG_OS_FREERTOS)
#include "FreeRTOS.h"
#include "task.h"
#elif defined(CONFIG_OS_RTTHREAD)
#include <rtthread.h>
#endif
#ifdef CONFIG_USB
void usb_bus_task(void); /* TinyUSB 事件轮询 (声明见 bus/usb/usb_bus.h) */
#endif

/* -------------------------------------------------------------------------- */
/* 启动期全局中断控制 */
/* -------------------------------------------------------------------------- */
#if defined(__ARM_ARCH_7EM__) || defined(__CORTEX_M) || defined(__ARM_ARCH_6M__) || \
	defined(__ARM_ARCH_8M_BASE__)
#define IRQ_DISABLE() __asm__ volatile("cpsid i" ::: "memory")
#define IRQ_ENABLE() __asm__ volatile("cpsie i" ::: "memory")
#elif defined(__riscv)
#define IRQ_DISABLE() __asm__ volatile("csrci mstatus, 8" ::: "memory")
#define IRQ_ENABLE() __asm__ volatile("csrsi mstatus, 8" ::: "memory")
#else
#define IRQ_DISABLE() \
	do {          \
	} while (0)
#define IRQ_ENABLE() \
	do {         \
	} while (0)
#endif

static const char *tag = "SysInit";

/*禁止全局构造函数偷跑 */
volatile bool system_os_initialized = false;

#ifndef SYSTEM_IWDG_TIMEOUT_MS
#ifdef CONFIG_SYSTEM_IWDG_TIMEOUT_MS
#define SYSTEM_IWDG_TIMEOUT_MS CONFIG_SYSTEM_IWDG_TIMEOUT_MS
#else
#define SYSTEM_IWDG_TIMEOUT_MS 8000U
#endif
#endif

#ifndef SYSTEM_TWDT_TIMEOUT_MS
#ifdef CONFIG_SYSTEM_TWDT_TIMEOUT_MS
#define SYSTEM_TWDT_TIMEOUT_MS CONFIG_SYSTEM_TWDT_TIMEOUT_MS
#else
#define SYSTEM_TWDT_TIMEOUT_MS 3000U
#endif
#endif

/**
 * @brief Phase1 Pre-OS 初始化
 */
void mini_tree_pre_os_init(void)
{
	IRQ_DISABLE(); /* 关全局中断 — ISR 不得在框架就绪前触发 */
	MT_LOG_INFO(tag, "=== mini_tree Phase 1: Pre-OS Init ===");

	if (!safe_state_check_bootloop()) {
		MT_LOG_ERROR(tag, "bootloop protection triggered — system halted");
		return;
	}

#ifdef CONFIG_SYSTEM_WDT
	MINI_IGNORE_RESULT(system_wdt_init_iwdg(SYSTEM_IWDG_TIMEOUT_MS));
#endif

	if (device_tree_init() != MINI_OK)
		MT_LOG_WARN(tag, "device_tree_init failed (non-fatal)");

#ifdef CONFIG_EVENT_BUS
	if (event_bus_init() != MINI_OK) {
		MT_LOG_ERROR(tag, "EventBus init failed — entering safe state");
		enter_safe_state("EventBus init failed");
		return;
	}
#endif
	system_os_initialized = true;

#ifdef CONFIG_EVENT_BUS
	MINI_IGNORE_RESULT(event_bus_post(EVENT_SYS_BOOT, 0));
#endif

	MT_LOG_INFO(tag, "=== mini_tree Phase 1 complete ===");
}

/**
 * @brief Phase2 启动任务
 */
void mini_tree_start_tasks(void)
{
	MT_LOG_INFO(tag, "=== mini_tree Phase 2: Start Tasks ===");

	int probe_fail = board_driver_probe_all();
	if (probe_fail != 0)
		MT_LOG_WARN(tag, "board_driver_probe_all: %d device(s) failed", probe_fail);

#ifdef CONFIG_SYSTEM_WDT
	MINI_IGNORE_RESULT(system_wdt_init(SYSTEM_TWDT_TIMEOUT_MS));
#endif

#ifdef CONFIG_EVENT_BUS
	event_bus_start();
#endif

#ifdef CONFIG_SYSTEM_SCRUBBER
	MINI_IGNORE_RESULT(system_scrubber_start());
#endif

	safe_state_clear_bootloop();

#ifdef CONFIG_EVENT_BUS
	MINI_IGNORE_RESULT(event_bus_post(EVENT_SYS_READY, 0));

	/* 封表: 此后 subscribe() 全部失败, 分派侧无锁遍历只读表 */
	event_bus_seal();
#endif

#if CONFIG_CPU_CORES > 1
	/* AMP: 启动副核心 (Core 1 跑 hal_cpu_baremetal_entry) */
	hal_cpu_secondary_startup();
#endif

	MT_LOG_INFO(tag, "=== mini_tree Phase 2 complete ===");
}

/**
 * @brief 裸机主循环喂狗与事件推进
 */
void mini_tree_system_loop(void)
{
#ifdef CONFIG_SYSTEM_WDT
	system_wdt_feed();
	system_wdt_feed_iwdg();
#endif
#ifdef CONFIG_VIRQ
	interrupt_bottom_half_poll(); /**< 执行下半部队列 (裸机 + OS 后端均需轮询) */
#endif
#if defined(CONFIG_EVENT_BUS) && defined(CONFIG_OS_BARE)
	MINI_IGNORE_RESULT(event_bus_poll()); /**< 裸机排空并分发 EventBus 队列 */
#endif
#ifdef CONFIG_USB
	usb_bus_task(); /**< TinyUSB 事件轮询 (枚举 / CDC 收发推进) */
#endif
#ifdef CONFIG_OS_BARE
	x_scheduler_poll(); /**< 裸机调度器轮询 (coop/preempt 各实现同名函数) */
#endif
}

/**
 * @brief 系统初始化完成, 释放全局中断
 */
void system_init_complete(void)
{
	IRQ_ENABLE();
}

/**
 * @brief 一步完成框架初始化 (调度器仍未启动)
 * @details 三段固定顺序: 板级前置 -> 设备树驱动注册 -> 框架任务,
 *          各工程不必再抄一遍这串调用
 */
void mini_tree_init(void)
{
	mini_tree_pre_os_init();
	board_register_all_drivers();
	mini_tree_start_tasks();
}

/**
 * @brief 释放全局中断并启动后端调度器 (正常不返回)
 * @details 后端入口按编译配置选择; 若某个后端意外返回, 退化到裸机
 *          super-loop 继续跑框架任务, 而不是让 CPU 跑飞
 */
void mini_tree_start(void)
{
	system_init_complete();

#if defined(CONFIG_OS_MINI_OS)
	(void)mini_scheduler_start();
#elif defined(CONFIG_OS_FREERTOS)
	vTaskStartScheduler();
#elif defined(CONFIG_OS_RTTHREAD)
	rt_system_scheduler_start();
#elif defined(CONFIG_OS_BARE)
#if defined(CONFIG_SYSTEM_START_OWNS_LOOP) && CONFIG_SYSTEM_START_OWNS_LOOP
	xscheduler_start(); /* 明确要求框架接管主循环: 启动 xtask 调度, 不返回 */
#else
	/* 纯裸机默认行为: 主循环归用户, 这里只把中断放开就交还控制权,
	 * 用户自己 while (1) { ... } , 需要框架任务时调 mini_tree_system_loop() */
	return;
#endif
#endif

	for (;;)
	{
		mini_tree_system_loop();
	}
}
