/**
 * @file vfs-wdt-rtc-case.cc
 * @brief Phase 10: RTC 日历/闹钟/唤醒与 IWDG 喂狗及分频计算验证
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-wdt-rtc-case.hh"
#include "device.h"
#include "hw-spin.hh"
#include "vfs-iwdg.h"
#include "vfs-rtc.h"

#include <cstdio>

namespace
{
    constexpr std::uint32_t kTimeoutMs = 20u;
}

namespace test
{
    class VfsWdtRtcCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 10u; }
        const char*  tag() const noexcept override { return "wdt-rtc"; }
        const char*  title() const noexcept override { return "VFS Watchdog & RTC"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Vfs; }

        void run() override
        {
            dwt_enable();
            rtc();
            iwdg();
        }

    private:
        void rtc()
        {
            struct device* dev = device_find_by_label("rtc0");
            rtc_time_arg   t{};

            check("RTC: found", dev != nullptr);
            check("RTC: open", device_open(dev, nullptr) == MINI_OK);

            t.time.year    = 2026u;
            t.time.month   = 12u;
            t.time.day     = 1u;
            t.time.hour    = 20u;
            t.time.minute  = 30u;
            t.time.second  = 0u;
            t.time.weekday = 2u;
            check("RTC: set time",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &t, sizeof(t), kTimeoutMs) == MINI_OK);

            rtc_time_arg got{};
            check("RTC: get time",
                  device_ioctl(dev, RTC_CMD_GET_TIME, &got, sizeof(got), kTimeoutMs) == MINI_OK);
            check_eq("RTC: year=2026", got.time.year, 2026u);
            check_eq("RTC: month=12", got.time.month, 12u);
            check_eq("RTC: day=1", got.time.day, 1u);
            check_eq("RTC: hour=20", got.time.hour, 20u);
            check_eq("RTC: minute=30", got.time.minute, 30u);

            auto*               ssr  = mmio_reg(0x58004000u, 0x28u);
            const std::uint32_t ssr0 = *ssr;
            std::uint32_t       ssr1 = ssr0;
            for (unsigned i = 0u; i < 64u && ssr1 == ssr0; ++i)
            {
                hw_spin_ms(1u);
                ssr1 = *ssr;
            }
            check("RTC: subsecond counter advancing", ssr1 != ssr0);

            rtc_time_arg again{};
            check("RTC: re-read valid",
                  device_ioctl(dev, RTC_CMD_GET_TIME, &again, sizeof(again), kTimeoutMs) == MINI_OK);
            check_eq("RTC: day stable", again.time.day, 1u);
            check_eq("RTC: hour stable", again.time.hour, 20u);

            rtc_time_arg alarm = t;
            alarm.time.minute  = 31u;
            check("RTC: set alarm",
                  device_ioctl(dev, RTC_CMD_SET_ALARM, &alarm, sizeof(alarm), kTimeoutMs) == MINI_OK);
            check("RTC: cancel alarm",
                  device_ioctl(dev, RTC_CMD_CANCEL_ALARM, nullptr, 0u, kTimeoutMs) == MINI_OK);

            rtc_wakeup_arg wk{};
            wk.seconds = 5u;
            check("RTC: set wakeup",
                  device_ioctl(dev, RTC_CMD_SET_WAKEUP, &wk, sizeof(wk), kTimeoutMs) == MINI_OK);
            check("RTC: cancel wakeup",
                  device_ioctl(dev, RTC_CMD_CANCEL_WAKEUP, nullptr, 0u, kTimeoutMs) == MINI_OK);
            check("RTC: force stop",
                  device_ioctl(dev, RTC_CMD_FORCE_STOP, nullptr, 0u, kTimeoutMs) == MINI_OK);
            check("RTC: close", device_close(dev) == MINI_OK);
        }

        void iwdg()
        {
            struct device* dev = device_find_by_label("iwdg0");

            check("IWDG: found", dev != nullptr);
            check("IWDG: open & start", device_open(dev, nullptr) == MINI_OK);
            check("IWDG: feed", device_ioctl(dev, IWDG_CMD_FEED, nullptr, 0u, kTimeoutMs) == MINI_OK);

            iwdg_timeout_arg to{};
            to.timeout_ms = 3000u;
            check("IWDG: set timeout 3s",
                  device_ioctl(dev, IWDG_CMD_SET_TIMEOUT, &to, sizeof(to), kTimeoutMs) == MINI_OK);
            check("IWDG: feed after timeout update",
                  device_ioctl(dev, IWDG_CMD_FEED, nullptr, 0u, kTimeoutMs) == MINI_OK);
            check("IWDG: zero arg size rejected",
                  device_ioctl(dev, IWDG_CMD_SET_TIMEOUT, &to, 0u, kTimeoutMs) == MINI_ERR_INVAL);

            check("IWDG: set max timeout",
                  device_ioctl(dev, IWDG_CMD_SET_LONG, nullptr, 0u, kTimeoutMs) == MINI_OK);
            check("IWDG: restore 2s",
                  device_ioctl(dev, IWDG_CMD_RESTORE, nullptr, 0u, kTimeoutMs) == MINI_OK);

            check_eq("IWDG: PR=2", *mmio_reg(0x58004800u, 0x04u), 2u);
            check_eq("IWDG: RLR=3999", *mmio_reg(0x58004800u, 0x08u), 3999u);

            for (unsigned i = 0u; i < 20u; ++i)
            {
                hw_spin_ms(5u);
                MINI_IGNORE_RESULT(device_ioctl(dev, IWDG_CMD_FEED, nullptr, 0u, kTimeoutMs));
            }
            check("IWDG: survived periodic feed", true);

            check("IWDG: leave on max timeout",
                  device_ioctl(dev, IWDG_CMD_SET_LONG, nullptr, 0u, kTimeoutMs) == MINI_OK);
            check("IWDG: close", device_close(dev) == MINI_OK);
        }
    };

    TestCase& vfs_wdt_rtc_case() noexcept
    {
        static VfsWdtRtcCase s_case;
        return s_case;
    }
} // namespace test
