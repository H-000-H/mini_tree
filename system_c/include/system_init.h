/**
 * @file system_init.h
 * @author H-000-H
 * @brief system init 头文件
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#pragma once

/*
 * mini_tree 系统初始化接口.
 *
 *   mini_tree_pre_os_init();
 *   board_register_all_drivers();
 *   mini_tree_start_tasks();
 * #ifdef CONFIG_OS_BARE
 *   xscheduler_start();
 *   system_init_complete();
 *   while (1) { mini_tree_system_loop(); }   // 裸机
 * #elif defined(CONFIG_OS_FREERTOS)
 *   system_init_complete();
 *   vTaskStartScheduler();                   // FreeRTOS
 * #elif defined(CONFIG_OS_RTTHREAD)
 *   system_init_complete();
 *   rt_system_scheduler_start();             // RT-Thread
 * #endif
 *
 * 业务任务请走 mini_task_create_handle (裸机下返回 MINI_ERR_NOTSUPP:
 * 裸机任务由 xtask 的 x_scheduler_task_create 承担, 是周期回调模型而非线程入口).
 *
 * 注: 上面的启动时序里 mini-os 后端是
 *   mini_scheduler_start();   // OS 后端启动内核调度器
 * (OS 后端独有; 裸机仍用 xscheduler_start()).
 */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 系统初始化前置阶段 (调度器启动前: 板级外设/驱动注册/静态分配)
 */
void mini_tree_pre_os_init(void);
/**
 * @brief 启动框架任务 (EventBus 分发、下半部任务等)
 */
void mini_tree_start_tasks(void);

/**
 * @brief 裸机 super-loop 入口 (OS 后端由内核调度, 通常不调用)
 */
void mini_tree_system_loop(void);

/**
 * @brief 系统初始化完成 — 释放全局中断 (启动调度器 / 进入 while 前调用)
 */
void system_init_complete(void);

/**
 * @brief 一步完成框架初始化 (调度器仍未启动)
 * @details 等价于依次调用:
 *          mini_tree_pre_os_init() -> board_register_all_drivers() -> mini_tree_start_tasks()
 * @note 返回后即可创建业务线程 / 信号量 / 定时器等对象,
 *       全部建好之后再调用 mini_tree_start() 打开调度
 */
void mini_tree_init(void);

/**
 * @brief 释放全局中断并启动 OS 调度器 — 正常不返回
 * @details 等价于 system_init_complete() + 后端调度器启动:
 *          mini-os / FreeRTOS / RT-Thread 分别走各自入口, 均不返回;
 *          裸机后端默认**只开中断后返回**, 主循环由用户自己写
 *          (需要框架任务时在循环里调 mini_tree_system_loop());
 *          若 Kconfig 打开 SYSTEM_START_OWNS_LOOP=y, 则改为启动 xtask
 *          调度并接管主循环
 * @note 必须在 mini_tree_init() 之后、业务线程创建完成后调用
 */
void mini_tree_start(void);

#ifdef __cplusplus
}
#endif
