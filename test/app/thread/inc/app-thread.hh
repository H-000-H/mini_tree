#ifndef TEST_APP_THREAD_HH
#define TEST_APP_THREAD_HH
/**
 * @file app-thread.hh
 * @brief 测试应用层任务注册与裸机执行入口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

namespace app
{
    /** @brief RTOS 后端下注册测试主任务; 裸机后端为空操作 */
    void register_thread() noexcept;

    /** @brief 裸机后端下直接运行选中的测试套件 */
    void run_bare_suite() noexcept;
} // namespace app

#endif /* TEST_APP_THREAD_HH */
