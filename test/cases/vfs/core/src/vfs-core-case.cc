/**
 * @file vfs-core-case.cc
 * @brief Phase 08: 验证 VFS 设备树就绪状态及 GPIO/UART 全链路访问
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-core-case.hh"
#include "config.h"
#include "device.h"
#include "driver.h"
#include "vfs-gpio.h"
#include "vfs-uart.h"

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
#include "xtask.h"
#endif

#include <cstdio>
#include <cstring>

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
namespace
{
    x_task         g_task{};
    volatile int   g_done = 0;
    struct device* g_led  = nullptr;
    struct device* g_uart = nullptr;
    vfs_gpio_arg   g_arg{};
    const char*    g_line = "  vfs: written via device_write -> VFS -> HAL -> USART1\n";

    void vfs_coro_cb(x_task* t)
    {
        if (g_done != 0)
            return;

        PT_BEGIN(t);

        g_led       = device_find_by_label("gpio-led0");
        g_arg.level = 1;
        test::check("coro: open LED", device_open(g_led, nullptr) == MINI_OK);
        test::check("coro: set LED high",
                    device_ioctl(g_led, GPIO_CMD_SET_LEVEL, &g_arg, sizeof(g_arg), 10u) == MINI_OK);

        PT_DELAY(t, 5);

        g_arg.level = -1;
        test::check("coro: get LED level",
                    device_ioctl(g_led, GPIO_CMD_GET_LEVEL, &g_arg, sizeof(g_arg), 10u) == MINI_OK);
        test::check_eq("coro: LED is high", static_cast<std::uint32_t>(g_arg.level), 1u);

        test::check("coro: toggle LED",
                    device_ioctl(g_led, GPIO_CMD_TOGGLE, &g_arg, sizeof(g_arg), 10u) == MINI_OK);

        PT_DELAY(t, 5);

        g_arg.level = -1;
        MINI_IGNORE_RESULT(device_ioctl(g_led, GPIO_CMD_GET_LEVEL, &g_arg, sizeof(g_arg), 10u));
        test::check_eq("coro: LED toggled low", static_cast<std::uint32_t>(g_arg.level), 0u);
        test::check("coro: close LED", device_close(g_led) == MINI_OK);

        PT_DELAY(t, 5);

        g_uart = device_find_by_label("uart1_client");
        test::check("coro: open UART client", device_open(g_uart, nullptr) == MINI_OK);
        test::check("coro: write UART via VFS",
                    device_write(g_uart, g_line, std::strlen(g_line), 20u) == MINI_OK);
        test::check("coro: close UART client", device_close(g_uart) == MINI_OK);

        PT_END(t);
        g_done = 1;
    }
} // namespace
#endif

namespace test
{
    class VfsCoreCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 8u; }
        const char*  tag() const noexcept override { return "vfs-core"; }
        const char*  title() const noexcept override { return "VFS Core & Device Lifecycle"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Vfs; }

        void run() override
        {
            check("device tree initialized", device_get_count() > 0);
            check_eq("device count=16", static_cast<std::uint32_t>(device_get_count()), 16u);
            check("idempotent probe_all OK", board_driver_probe_all() == MINI_OK);
            check("find LED by label", device_find_by_label("gpio-led0") != nullptr);
            check("find UART client by label", device_find_by_label("uart1_client") != nullptr);
            check("find GPIO by compat", device_find_by_compatible("mt-gpios") != nullptr);

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
            g_done    = 0;
            g_task    = x_task{};
            const x_task_handle_t handle = xscheduler_task_create(&g_task, "vfs", vfs_coro_cb, 0u);
            check("coro task created", handle != 0u);

            for (int i = 0; i < 200 && g_done == 0; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }
            check("coro sequence completed", g_done != 0);
            list_del(&g_task.node);
            check("device priv bound", device_get_priv(g_led) != nullptr);
#else
            struct device* led  = device_find_by_label("gpio-led0");
            struct device* uart = device_find_by_label("uart1_client");
            vfs_gpio_arg   arg{};
            const char*    line = "  vfs: written via device_write -> VFS -> HAL -> USART1\n";

            arg.level = 1;
            check("task: open LED", device_open(led, nullptr) == MINI_OK);
            check("task: set LED high",
                  device_ioctl(led, GPIO_CMD_SET_LEVEL, &arg, sizeof(arg), 10u) == MINI_OK);
            arg.level = -1;
            check("task: get LED level",
                  device_ioctl(led, GPIO_CMD_GET_LEVEL, &arg, sizeof(arg), 10u) == MINI_OK);
            check_eq("task: LED is high", static_cast<std::uint32_t>(arg.level), 1u);
            check("task: toggle LED",
                  device_ioctl(led, GPIO_CMD_TOGGLE, &arg, sizeof(arg), 10u) == MINI_OK);
            check("task: close LED", device_close(led) == MINI_OK);

            check("task: open UART client", device_open(uart, nullptr) == MINI_OK);
            check("task: write UART via VFS",
                  device_write(uart, line, std::strlen(line), 20u) == MINI_OK);
            check("task: close UART client", device_close(uart) == MINI_OK);
            check("device priv bound", device_get_priv(led) != nullptr);
#endif
        }
    };

    TestCase& vfs_core_case() noexcept
    {
        static VfsCoreCase s_case;
        return s_case;
    }
} // namespace test
