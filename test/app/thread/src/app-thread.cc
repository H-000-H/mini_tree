/**
 * @file app-thread.cc
 * @brief 测试任务组装实现 (对齐应用工程写法: RTOS 创建任务后交由调度器运行, 裸机主上下文直接推进)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "app-thread.hh"
#include "config.h"
#include "mini_backend.h"
#include "system_log.h"
#include "test-suite-runner.hh"

#include <cstdint>

#ifndef TEST_FILTER
#define TEST_FILTER ""
#endif

namespace app
{
    namespace
    {
        inline constexpr std::uint32_t kRunnerStackBytes = 8192u;
        inline constexpr std::uint32_t kRunnerPriority   = 5u;

#if !defined(CONFIG_OS_BARE)
        void runner_task_entry(void* param)
        {
            (void)param;
            TestSuiteRunner::instance().run_selected(TEST_FILTER);
            mini_task_self_delete();
        }
#endif
    } // namespace

    void register_thread() noexcept
    {
#if !defined(CONFIG_OS_BARE)
        mini_task_handle_t handle = nullptr;
        if (mini_task_create_handle("test_runner", kRunnerStackBytes, kRunnerPriority,
                                    runner_task_entry, nullptr, 0, &handle) != MINI_OK)
        {
            MT_LOG_ERROR("TestApp", "failed to create test_runner task");
        }
#endif
    }

    void run_bare_suite() noexcept
    {
        TestSuiteRunner::instance().run_selected(TEST_FILTER);
    }
} // namespace app
