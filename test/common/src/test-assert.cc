/**
 * @file test-assert.cc
 * @brief 测试断言计数与格式化输出实现
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-assert.hh"

#include <cstdio>

namespace test
{
    namespace
    {
        int g_passed = 0;
        int g_failed = 0;
    } // namespace

    void check(const char* name, bool ok) noexcept
    {
        if (ok)
        {
            ++g_passed;
            std::printf("  [ok]   %s\n", name);
        }
        else
        {
            ++g_failed;
            std::printf("  [FAIL] %s\n", name);
        }
    }

    void check_eq(const char* name, std::uint32_t actual, std::uint32_t expected) noexcept
    {
        if (actual == expected)
        {
            ++g_passed;
            std::printf("  [ok]   %s\n", name);
        }
        else
        {
            ++g_failed;
            std::printf("  [FAIL] %s (actual=%lu, expected=%lu)\n", name,
                        static_cast<unsigned long>(actual),
                        static_cast<unsigned long>(expected));
        }
    }

    int passed_count() noexcept
    {
        return g_passed;
    }

    int failed_count() noexcept
    {
        return g_failed;
    }
} // namespace test
