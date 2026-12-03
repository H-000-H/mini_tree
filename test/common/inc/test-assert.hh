#ifndef TEST_COMMON_ASSERT_HH
#define TEST_COMMON_ASSERT_HH
/**
 * @file test-assert.hh
 * @brief 测试断言与全局通过/失败统计接口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include <cstdint>

namespace test
{
    /** @brief 单项布尔断言: 通过计入 pass, 失败计入 fail 并输出条目名 */
    void check(const char* name, bool ok) noexcept;

    /** @brief 相等性断言: 失败时额外输出实际值与期望值 */
    void check_eq(const char* name, std::uint32_t actual, std::uint32_t expected) noexcept;

    /** @brief 累计通过断言数 */
    int passed_count() noexcept;

    /** @brief 累计失败断言数 */
    int failed_count() noexcept;
} // namespace test

#endif /* TEST_COMMON_ASSERT_HH */
