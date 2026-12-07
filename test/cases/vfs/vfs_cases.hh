#ifndef TEST_CASES_VFS_CASES_HH
#define TEST_CASES_VFS_CASES_HH
/**
 * @file vfs_cases.hh
 * @brief VFS 用例工厂声明：04 DTS、08 core、09 periph、10 wdt-rtc、11 iwdg-reset、20 disproof
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-case.hh"

namespace test
{
    TestCase& vfs_dts_case() noexcept;
    TestCase& vfs_core_case() noexcept;
    TestCase& vfs_periph_case() noexcept;
    TestCase& vfs_wdt_rtc_case() noexcept;
    TestCase& vfs_iwdg_reset_case() noexcept;
    TestCase& phase20_disproof_case() noexcept;
}

#endif /* TEST_CASES_VFS_CASES_HH */
