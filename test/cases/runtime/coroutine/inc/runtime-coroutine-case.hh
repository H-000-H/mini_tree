#ifndef TEST_CASES_RUNTIME_COROUTINE_HH
#define TEST_CASES_RUNTIME_COROUTINE_HH
/**
 * @file runtime-coroutine-case.hh
 * @brief Phase 13: protothread 多协程交错调度测试 (裸机 xtask 专用)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-case.hh"

namespace test
{
    TestCase& runtime_coroutine_case() noexcept;
} // namespace test

#endif /* TEST_CASES_RUNTIME_COROUTINE_HH */
