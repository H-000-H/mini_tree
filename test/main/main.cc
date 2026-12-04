/**
 * @file main.cc
 * @brief STM32H743 (Renode) 集成测试固件入口
 * @note  同时覆盖两套正式启动入口:
 *        - RTOS 后端: mini_tree_init() -> app::register_thread() -> mini_tree_start_with_schedule()
 *        - 裸机后端: mini_tree_init() -> mini_tree_start() -> 执行测试套件 -> mini_tree_system_loop()
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "app-thread.hh"
#include "config.h"
#include "system_init.h"

#include <cstdio>

#ifndef TEST_BACKEND
#define TEST_BACKEND "bare"
#endif

#ifndef TEST_FILTER
#define TEST_FILTER ""
#endif

#if defined(TEST_FAULT_DEMO)
/** @brief 故意执行未定义指令, 验证 mini-log 故障汇编能保存并打印异常现场 */
[[noreturn]] static void trigger_fault_demo()
{
    std::printf("\n[fault] trigger: undefined instruction (UDF)\n");
    __asm volatile("udf #0");
    for (;;)
    {
    }
}
#endif

int main()
{
    std::printf("\n=== mini-tree Integration Test (STM32H743 Cortex-M7 / backend=%s) ===\n",
                TEST_BACKEND);
    std::printf("Filter: %s\n", (TEST_FILTER[0] != '\0') ? TEST_FILTER : "default (all non-reset)");

    mini_tree_init();
    app::register_thread();

#if defined(TEST_FAULT_DEMO)
    trigger_fault_demo();
#endif

#if defined(CONFIG_OS_BARE)
    mini_tree_start();
    app::run_bare_suite();
    for (;;)
    {
        mini_tree_system_loop();
    }
#else
    mini_tree_start_with_schedule();
#endif

    return 0;
}
