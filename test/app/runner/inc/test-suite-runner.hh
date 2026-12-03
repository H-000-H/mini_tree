#ifndef TEST_APP_SUITE_RUNNER_HH
#define TEST_APP_SUITE_RUNNER_HH
/**
 * @file test-suite-runner.hh
 * @brief 测试套件调度器: 管理用例表并按编译期/命令行筛选条件分批运行
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-case.hh"
#include <string_view>

namespace app
{
    class TestSuiteRunner
    {
    public:
        TestSuiteRunner(const TestSuiteRunner&)            = delete;
        TestSuiteRunner& operator=(const TestSuiteRunner&) = delete;

        static TestSuiteRunner& instance() noexcept;

        /** @brief 按筛选条件依次执行命中的测试阶段并输出汇总行 */
        void run_selected(std::string_view filter) noexcept;

    private:
        TestSuiteRunner() noexcept = default;

        static bool match_case(const test::TestCase& tc, std::string_view filter) noexcept;
        static bool match_token(const test::TestCase& tc, std::string_view token,
                                bool& explicit_named) noexcept;
    };
} // namespace app

#endif /* TEST_APP_SUITE_RUNNER_HH */
