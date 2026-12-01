/**
 * @file test-suite-runner.cc
 * @brief 测试套件注册表与分批次筛选执行实现
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-suite-runner.hh"

#include "hal-adc-case.hh"
#include "hal-can-case.hh"
#include "hal-gpio-case.hh"
#include "hal-i2c-case.hh"
#include "hal-smoke-case.hh"
#include "hal-spi-case.hh"
#include "hal-uart-case.hh"
#include "runtime-backend-task-case.hh"
#include "runtime-coroutine-case.hh"
#include "runtime-event-bus-case.hh"
#include "runtime-syscmd-case.hh"
#include "vfs-core-case.hh"
#include "vfs-dts-case.hh"
#include "vfs-iwdg-reset-case.hh"
#include "vfs-periph-case.hh"
#include "vfs-wdt-rtc-case.hh"

#include <cstdio>

namespace app
{
    namespace
    {
        using CaseFactory = test::TestCase& (*)() noexcept;

        constexpr CaseFactory kAllCases[] = {
            test::hal_smoke_case,       // 00: smoke      [hal]
            test::hal_gpio_case,        // 01: gpio       [hal]
            test::hal_uart_case,        // 02: uart       [hal]
            test::hal_spi_case,         // 03: spi        [hal]
            test::vfs_dts_case,         // 04: dts        [vfs]
            test::hal_adc_case,         // 05: adc        [hal]
            test::hal_can_case,         // 06: can        [hal]
            test::hal_i2c_case,         // 07: i2c        [hal]
            test::vfs_core_case,        // 08: vfs-core   [vfs]
            test::vfs_periph_case,      // 09: vfs-periph [vfs]
            test::vfs_wdt_rtc_case,     // 10: wdt-rtc    [vfs]
            test::vfs_iwdg_reset_case,  // 11: iwdg-reset [vfs, explicit]
            test::runtime_backend_task_case, // 12: backend-task [runtime, 原生 API]
            test::runtime_coroutine_case, // 13: coroutine [runtime]
            test::runtime_event_bus_case, // 14: event-bus [runtime]
            test::runtime_syscmd_case,  // 15: syscmd     [runtime]
        };

        bool parse_uint(std::string_view sv, unsigned& out) noexcept
        {
            if (sv.empty())
                return false;
            unsigned val = 0u;
            for (char ch : sv)
            {
                if (ch < '0' || ch > '9')
                    return false;
                val = val * 10u + static_cast<unsigned>(ch - '0');
            }
            out = val;
            return true;
        }
    } // namespace

    TestSuiteRunner& TestSuiteRunner::instance() noexcept
    {
        static TestSuiteRunner s_instance;
        return s_instance;
    }

    bool TestSuiteRunner::match_token(const test::TestCase& tc, std::string_view token,
                                      bool& explicit_named) noexcept
    {
        if (token.empty())
            return false;

        // 1) 模块分组匹配 (默认跳过破坏性复位用例)
        if (token == "all")
            return true;
        if (token == "hal")
            return tc.group() == test::CaseGroup::Hal;
        if (token == "vfs")
            return tc.group() == test::CaseGroup::Vfs;
        if (token == "runtime")
            return tc.group() == test::CaseGroup::Runtime;

        // 2) 短标签精确匹配 (视为显式点名)
        if (token == tc.tag())
        {
            explicit_named = true;
            return true;
        }

        // 3) 区间编号匹配 (如 "01-07")
        const auto dash = token.find('-');
        if (dash != std::string_view::npos)
        {
            unsigned lo = 0u;
            unsigned hi = 0u;
            if (parse_uint(token.substr(0, dash), lo) &&
                parse_uint(token.substr(dash + 1u), hi))
            {
                return tc.id() >= lo && tc.id() <= hi;
            }
        }

        // 4) 单个数字编号匹配 (兼容旧编号 16 -> 15 syscmd)
        unsigned idx = 0u;
        if (parse_uint(token, idx))
        {
            if (idx == 16u && tc.id() == 15u)
            {
                explicit_named = true;
                return true;
            }
            if (idx == tc.id())
            {
                explicit_named = true;
                return true;
            }
        }

        return false;
    }

    bool TestSuiteRunner::match_case(const test::TestCase& tc, std::string_view filter) noexcept
    {
        if (filter.empty())
            return !tc.explicit_only();

        bool matched        = false;
        bool explicit_named = false;
        std::size_t pos     = 0u;

        while (pos <= filter.size())
        {
            const auto comma = filter.find(',', pos);
            const auto token = (comma == std::string_view::npos)
                                   ? filter.substr(pos)
                                   : filter.substr(pos, comma - pos);

            if (match_token(tc, token, explicit_named))
                matched = true;

            if (comma == std::string_view::npos)
                break;
            pos = comma + 1u;
        }

        if (!matched)
            return false;
        if (tc.explicit_only() && !explicit_named)
            return false;
        return true;
    }

    void TestSuiteRunner::run_selected(std::string_view filter) noexcept
    {
        for (CaseFactory factory : kAllCases)
        {
            test::TestCase& tc = factory();

            if (match_case(tc, filter))
            {
                std::printf("\n== Phase %02u [%s]: %s\n",
                            static_cast<unsigned>(tc.id()), tc.tag(), tc.title());
                tc.run();
            }
            else
            {
                std::printf("-- Phase %02u [%s] skipped (%s)\n",
                            static_cast<unsigned>(tc.id()), tc.tag(), tc.title());
            }
        }

        std::printf("\nRESULT: %d pass, %d fail\n",
                    test::passed_count(), test::failed_count());
    }
} // namespace app
