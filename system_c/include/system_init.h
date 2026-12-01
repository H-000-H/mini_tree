/**
 * @file system_init.h
 * @author H-000-H
 * @brief 系统初始化与调度启动接口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#pragma once

/*
 * mini_tree 两步启动流程 (先建对象, 再收尾/起调度):
 *
 * 方式 A — 框架自动接管调度 (跨后端零分支):
 *   mini_tree_init();
 *   // 此处创建业务线程 / 信号量 / 队列, 打开设备或调用 event_bus_subscribe()
 *   mini_tree_start_with_schedule(); // RTOS 启动内核调度器; 裸机启动 xtask 并进主循环
 *
 * 方式 B — 用户自行启动调度或编写主循环:
 *   mini_tree_init();
 *   // 此处创建业务对象或调用 event_bus_subscribe()
 *   mini_tree_start();               // 封禁 EventBus 并释放全局中断后返回
 *   // 随后自行调用 vTaskStartScheduler() / mini_scheduler_start() / 裸机 while(1)
 *
 * 注意事项:
 *   1. mini_tree_init() 内部关闭全局中断并完成设备树初始化与驱动 probe, 返回时
 *      EventBus 尚未封表, 业务模块可正常调用 event_bus_subscribe()。
 *   2. mini_tree_start() 与 mini_tree_start_with_schedule() 均会广播 EVENT_SYS_READY
 *      并封禁 EventBus 订阅表, 二选一调用即可。
 */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 一步完成框架初始化 (关中断 -> 设备树 -> EventBus -> 驱动 probe -> 框架任务)
 * @note 返回后调度器尚未启动、EventBus 尚未封表, 可自由创建业务线程与订阅事件;
 *       完成后调用 mini_tree_start() 或 mini_tree_start_with_schedule()。
 */
void mini_tree_init(void);

/**
 * @brief 完成启动收尾 (封禁 EventBus + 释放全局中断) 并返回, 由调用方自行启动调度
 * @note 适合希望手动调用内核原生启动函数 (如 vTaskStartScheduler)、自行编写裸机
 *       while(1) 主循环 (若用 xtask 需自行调 xscheduler_start), 或 ESP-IDF app_main 场景。
 */
void mini_tree_start(void);

/**
 * @brief 完成启动收尾并由框架自动启动后端调度 (正常不返回, ESP-IDF 除外)
 * @note - FreeRTOS / mini-os / RT-Thread: 调用 mini_scheduler_start() 切入首线程并原子开中断;
 *       - 裸机 (CONFIG_OS_BARE): 启动 xtask 时基 (非 XTASK_NONE 时)、开中断并接管主循环;
 *       - ESP-IDF (ESP_PLATFORM): app_main 已在任务上下文中, 释放中断后返回。
 */
void mini_tree_start_with_schedule(void);

/* -------------------------------------------------------------------------- */
/* 底层分阶段原语 (供需要精细控制初始化顺序的场景使用)                         */
/* -------------------------------------------------------------------------- */

/**
 * @brief Phase 1 前置初始化 (关中断 / bootloop 检查 / IWDG / 设备树 / EventBus 初始化)
 */
void mini_tree_pre_os_init(void);

/**
 * @brief Phase 2 框架任务启动 (驱动 probe / TWDT / EventBus 分发启动 / Scrubber / AMP)
 */
void mini_tree_start_tasks(void);

/**
 * @brief 收尾并释放全局中断 (等价于 mini_tree_start, 保留兼容)
 */
void system_init_complete(void);

/**
 * @brief 裸机主循环单步推进 (喂狗 / VIRQ 下半部 / EventBus 轮询 / TinyUSB / xtask)
 */
void mini_tree_system_loop(void);

#ifdef __cplusplus
}
#endif
