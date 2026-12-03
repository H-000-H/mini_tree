/**
 * @file system_init.c
 * @author H-000-H
 * @brief 系统初始化与调度启动实现
 * @note  mini_tree_init()                : Phase 1 + Phase 2 初始化, EventBus 保持可订阅
 * @note  mini_tree_start()               : 封禁 EventBus + 开中断后返回, 用户自管调度
 * @note  mini_tree_start_with_schedule() : 封禁 EventBus + 框架自动启动后端调度/裸机主循环
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "system_init.h"

#include "compiler_compat.h"
#include "config.h"
#include "device.h"
#include "driver.h"
#include "event_bus.h"
#include "hal_amp.h"
#if defined(CONFIG_BOTTOM_HALF) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
#include "interrupt.h"
#endif
#include "mini_backend.h"
#include "safe_state.h"
#include "status.h"
#include "system_cfg.h"
#include "system_scrubber.h"
#include "system_wdt.h"

#include "compiler_compat_poison.h"
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
#include "xtask.h"
#endif
#ifdef CONFIG_USB
void usb_bus_task(void); /* TinyUSB 事件轮询 (声明见 bus/usb/usb_bus.h) */
#endif

/* -------------------------------------------------------------------------- */
/* 启动期全局中断控制 */
/* -------------------------------------------------------------------------- */
#if defined(__ARM_ARCH_7EM__) || defined(__CORTEX_M) || defined(__ARM_ARCH_6M__) || \
	defined(__ARM_ARCH_8M_BASE__) || defined(__ARM_ARCH_8M_MAIN__)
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

/* 框架 Phase 1 完成标记 (对外只读状态位) */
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
 * @brief 启动收口: 确保 EventBus 已启动、广播 EVENT_SYS_READY 并冻结订阅表 (幂等)
 * @note  放在业务对象创建之后、调度器/中断放行之前, 保证 mini_tree_init() 返回后
 *        业务侧仍可调用 event_bus_subscribe()。
 */
static void system_finalize_boot(void)
{
	static bool finalized = false;

	if (finalized)
		return;
	finalized = true;

#ifdef CONFIG_EVENT_BUS
	event_bus_start();
	MINI_IGNORE_RESULT(event_bus_post(EVENT_SYS_READY, 0));
	event_bus_seal();
#endif
}

/**
 * @brief Phase 1 Pre-OS 初始化
 */
void mini_tree_pre_os_init(void)
{
	IRQ_DISABLE(); /* 关全局中断: 防止 probe 期间外设 ISR 在框架就绪前抢跑 */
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
 * @brief Phase 2 驱动探测与框架任务启动 (不封禁 EventBus, 留给业务初始化阶段订阅)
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

#if defined(CONFIG_BOTTOM_HALF) && !(defined(CONFIG_OS_BARE) && defined(CONFIG_XTASK_NONE))
	MINI_IGNORE_RESULT(interrupt_bottom_half_start());
#endif

#ifdef CONFIG_EVENT_BUS
	event_bus_start();
#endif

#ifdef CONFIG_SYSTEM_SCRUBBER
	MINI_IGNORE_RESULT(system_scrubber_start());
#endif

	safe_state_clear_bootloop();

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
#if defined(CONFIG_EVENT_BUS) && defined(CONFIG_OS_BARE)
	MINI_IGNORE_RESULT(event_bus_poll());
#endif
#ifdef CONFIG_USB
	usb_bus_task();
#endif
#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE)
	x_scheduler_poll();
#endif
}

/**
 * @brief 一步完成框架初始化 (调度器未启动, EventBus 未封表)
 */
void mini_tree_init(void)
{
	mini_tree_pre_os_init();
	board_register_all_drivers();
	mini_tree_start_tasks();
}

/**
 * @brief 完成收尾并释放全局中断后返回, 由调用方自行启动调度或进入主循环
 */
void mini_tree_start(void)
{
	system_finalize_boot();
	IRQ_ENABLE();
}

/**
 * @brief 收尾并由框架自动启动后端调度器 / 接管裸机主循环 (正常不返回, ESP-IDF 除外)
 * @note  RTOS 内核在切换至首个线程时自行原子开中断, 此处不在调度器启动前提前裸开中断,
 *        避免 PSP 未就绪窗口被外设 ISR 抢入; 若调度器意外返回则兜底进入 super-loop。
 */
void mini_tree_start_with_schedule(void)
{
	system_finalize_boot();

#if defined(ESP_PLATFORM)
	/* ESP-IDF: app_main 已运行在 FreeRTOS 任务中, 放开中断后直接交还 */
	IRQ_ENABLE();
	return;
#elif defined(CONFIG_OS_BARE)
#if !defined(CONFIG_XTASK_NONE)
	mt_err_t sched_ret = xscheduler_start();
	if (sched_ret != MINI_OK)
		MT_LOG_ERROR(tag,
			     "xscheduler_start failed (%d): no tick source (SysTick absent and no "
			     "scheduler-tim in DTS), tasks will never run",
			     (int)sched_ret);
#endif
	IRQ_ENABLE();
#else
	MINI_IGNORE_RESULT(mini_scheduler_start());
	IRQ_ENABLE();
#endif

	for (;;) {
		mini_tree_system_loop();
	}
}
