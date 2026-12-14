#ifndef TEST_CASES_RUNTIME_CASES_HH
#define TEST_CASES_RUNTIME_CASES_HH
/**
 * @file runtime_cases.hh
 * @brief Runtime 组用例工厂声明
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-case.hh"

namespace test
{
    TestCase& runtime_backend_task_case() noexcept;
    TestCase& runtime_coroutine_case() noexcept;
    TestCase& runtime_event_bus_case() noexcept;
    TestCase& runtime_bottom_half_case() noexcept;
    TestCase& runtime_net_api_case() noexcept;
    TestCase& runtime_bug_regression_case() noexcept;
} // namespace test

#endif /* TEST_CASES_RUNTIME_CASES_HH */
