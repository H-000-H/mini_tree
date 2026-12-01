/**
 * @file vfs-iwdg-reset-case.cc
 * @brief Phase 11: 利用备份 SRAM 魔数验证独立看门狗超时触发热复位
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-iwdg-reset-case.hh"
#include "device.h"
#include "hw-spin.hh"
#include "vfs-iwdg.h"

#include <cstdio>

namespace
{
    constexpr std::uintptr_t kBackupSram = 0x38800000u;
    constexpr std::uint32_t  kArmedMagic = 0x49574447u; /* "IWDG" */
}

namespace test
{
    class VfsIwdgResetCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 11u; }
        const char*  tag() const noexcept override { return "iwdg-reset"; }
        const char*  title() const noexcept override { return "IWDG Hardware Timeout Reset"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Vfs; }
        bool         explicit_only() const noexcept override { return true; }

        void run() override
        {
            auto* magic = mmio_reg(kBackupSram, 0u);

            if (*magic == kArmedMagic)
            {
                struct device* dev = device_find_by_label("iwdg0");
                if ((dev != nullptr) && (device_open(dev, nullptr) == MINI_OK))
                {
                    MINI_IGNORE_RESULT(device_ioctl(dev, IWDG_CMD_SET_LONG, nullptr, 0u, 20u));
                    MINI_IGNORE_RESULT(device_close(dev));
                }
                *magic = 0u;
                check("IWDG: warm reset triggered on timeout", true);
                check("IWDG: firmware rebooted cleanly", true);
                return;
            }

            struct device* dev = device_find_by_label("iwdg0");
            check("IWDG: found", dev != nullptr);
            check("IWDG: open & start", device_open(dev, nullptr) == MINI_OK);

            iwdg_timeout_arg to{};
            to.timeout_ms = 100u;
            check("IWDG: arm 100ms timeout",
                  device_ioctl(dev, IWDG_CMD_SET_TIMEOUT, &to, sizeof(to), 20u) == MINI_OK);

            *magic = kArmedMagic;
            std::printf("  iwdg: armed 100ms, waiting for hardware reset...\n");

            hw_spin_ms(5000u);

            check("IWDG: warm reset triggered on timeout", false);
            MINI_IGNORE_RESULT(device_ioctl(dev, IWDG_CMD_SET_LONG, nullptr, 0u, 20u));
            *magic = 0u;
        }
    };

    TestCase& vfs_iwdg_reset_case() noexcept
    {
        static VfsIwdgResetCase s_case;
        return s_case;
    }
} // namespace test
