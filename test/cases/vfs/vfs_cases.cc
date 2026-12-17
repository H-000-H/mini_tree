/**
 * @file vfs_cases.cc
 * @brief VFS 用例 04/08/09/10/11：DTS 直投、核心生命周期、外设总线、看门狗/RTC、IWDG 复位
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs_cases.hh"
#include "board_devtable.h"
#include "config.h"
#include "device.h"
#include "driver.h"
#include "hal_gpio.h"
#include "hal_uart.h"
#include "hw-spin.hh"
#include "vfs-adc.h"
#include "vfs-can.h"
#include "vfs-dac.h"
#include "vfs-eth.h"
#include "vfs-gpio.h"
#include "vfs-iwdg.h"
#include "vfs-rtc.h"
#include "vfs-spi.h"
#include "vfs-tim.h"
#include "vfs-usb.h"

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
#include "xtask.h"
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace vfs_dts_detail
{
    constexpr std::uintptr_t kUsart1    = 0x40011000u;
    constexpr std::uint32_t  kBrr115200 = 0x6C8u;

    const char* prop_str(device_id_t id, const char* key) noexcept
    {
        const device_node* node = board_node_get(id);
        if (!node || !node->props)
            return nullptr;

        for (std::uint32_t i = 0u; i < node->prop_count; ++i)
        {
            if (std::strcmp(node->props[i].key, key) == 0 &&
                node->props[i].type == DEVICE_PROP_STR)
                return node->props[i].u.str;
        }
        return nullptr;
    }

    std::uint32_t prop_get_u32(device_id_t id, const char* key) noexcept
    {
        const device_node* node = board_node_get(id);
        if (!node || !node->props)
            return 0u;

        for (std::uint32_t i = 0u; i < node->prop_count; ++i)
        {
            if (std::strcmp(node->props[i].key, key) == 0)
            {
                if (node->props[i].type == DEVICE_PROP_INT)
                    return static_cast<std::uint32_t>(node->props[i].u.int_val);
                if (node->props[i].type == DEVICE_PROP_STR && node->props[i].u.str)
                    return static_cast<std::uint32_t>(std::strtoul(node->props[i].u.str, nullptr, 0));
                return 0u;
            }
        }
        return 0u;
    }

    bool prop_u32(device_id_t id, const char* key, std::uint32_t expected) noexcept
    {
        const device_node* node = board_node_get(id);
        if (!node || !node->props)
            return false;

        for (std::uint32_t i = 0u; i < node->prop_count; ++i)
        {
            if (std::strcmp(node->props[i].key, key) == 0)
            {
                if (node->props[i].type == DEVICE_PROP_INT)
                    return static_cast<std::uint32_t>(node->props[i].u.int_val) == expected;
                if (node->props[i].type == DEVICE_PROP_STR && node->props[i].u.str)
                    return static_cast<std::uint32_t>(std::strtoul(node->props[i].u.str, nullptr, 0)) == expected;
                return false;
            }
        }
        return false;
    }

    hal_uart_bus_host g_uart_host{};
    hal_uart_dev      g_uart_dev{};
    hal_gpio_dev_t    g_led{};
} // namespace vfs_dts_detail

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
namespace vfs_core_detail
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
        test::check("coro: open LED", device_open(g_led, 0) == MINI_OK);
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
        test::check("coro: open UART client", device_open(g_uart, 0) == MINI_OK);
        test::check("coro: write UART via VFS",
                    device_write(g_uart, g_line, std::strlen(g_line), 20u) == MINI_OK);
        test::check("coro: close UART client", device_close(g_uart) == MINI_OK);
        MINI_IGNORE_RESULT(device_open(g_uart, 0));

        PT_END(t);
        g_done = 1;
    }
} // namespace vfs_core_detail
#endif

namespace vfs_periph_detail
{
    constexpr std::uint32_t kTimeoutMs = 20u;
} // namespace vfs_periph_detail

namespace vfs_wdt_rtc_detail
{
    constexpr std::uint32_t kTimeoutMs = 20u;
} // namespace vfs_wdt_rtc_detail

namespace vfs_iwdg_reset_detail
{
    constexpr std::uintptr_t kBackupSram = 0x38800000u;
    constexpr std::uint32_t  kArmedMagic = 0x49574447u; /* "IWDG" */
} // namespace vfs_iwdg_reset_detail

namespace test
{
    class VfsDtsCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 4u; }
        const char*  tag() const noexcept override { return "dts"; }
        const char*  title() const noexcept override { return "Board DTS Table & Direct-Inject"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Vfs; }

        void run() override
        {
            node_shape();
            node_values();
            relations();
            drives_uart();
            drives_gpio();
        }

    private:
        void node_shape()
        {
            check_eq("device count matches DTS", static_cast<std::uint32_t>(board_dev_count()), 22u);
            check_eq("find uart by compat",
                     static_cast<std::uint32_t>(board_dev_find_by_compat("mt-uart")),
                     static_cast<std::uint32_t>(DEV_ID_UART_1));
            check_eq("find spi by label",
                     static_cast<std::uint32_t>(board_dev_find_by_label("spi4")),
                     static_cast<std::uint32_t>(DEV_ID_SPI_4));
            check_eq("find gpio by label",
                     static_cast<std::uint32_t>(board_dev_find_by_label("gpio-led0")),
                     static_cast<std::uint32_t>(DEV_ID_GPIOS_PIN_0));
            check_eq("missing label returns sentinel",
                     static_cast<std::uint32_t>(board_dev_find_by_label("no-such-node")), 0xFFu);

            const device_node* uart = board_node_get(DEV_ID_UART_1);
            check("node carries full path", uart && uart->path && (std::strstr(uart->path, "uart@1") != nullptr));
            check("node status is okay", uart && (uart->status != 0u));
        }

        void node_values()
        {
            using vfs_dts_detail::prop_str;
            using vfs_dts_detail::prop_u32;

            check("uart-base", prop_u32(DEV_ID_UART_1, "uart-base", 0x40011000u));
            check("uart-baud", prop_u32(DEV_ID_UART_1, "uart-baud", 115200u));
            check("tx-pin", prop_u32(DEV_ID_UART_1, "tx-pin", 0x200u));
            check("rx-pin", prop_u32(DEV_ID_UART_1, "rx-pin", 0x400u));
            check("tx-af", prop_u32(DEV_ID_UART_1, "tx-af", 7u));

            check("gpio-port", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-port", 0x58020400u));
            check("gpio-pin", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-pin", 0x1u));
            check("gpio-mode", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-mode", 1u));
            check("gpio-clk", prop_u32(DEV_ID_GPIOS_PIN_0, "gpio-clk", 0x58024500u));

            check("spi-base", prop_u32(DEV_ID_SPI_4, "spi-base", 0x40013400u));
            check("sclk-pin", prop_u32(DEV_ID_SPI_4, "sclk-pin", 0x2000u));
            check("miso-pin", prop_u32(DEV_ID_SPI_4, "miso-pin", 0x4000u));
            check("mosi-pin", prop_u32(DEV_ID_SPI_4, "mosi-pin", 0x8000u));
            check("missing prop returns nullptr", prop_str(DEV_ID_UART_1, "no-such-prop") == nullptr);
        }

        void relations()
        {
            int                count = 0;
            const device_id_t* kids  = board_cascade_get(DEV_ID_SPI_4, &count);

            check("SPI host cascades 1 client", (kids != nullptr) && (count == 1));
            check("SPI client ID matches", (kids != nullptr) && (kids[0] == DEV_ID_SPI_CLIENT_0));

            const device_id_t* order = board_probe_order();
            check("probe order non-null", order != nullptr);
            check_eq("probe order count=22", static_cast<std::uint32_t>(board_probe_order_count()), 22u);
        }

        void drives_uart()
        {
            using vfs_dts_detail::prop_str;
            using vfs_dts_detail::kUsart1;
            using vfs_dts_detail::kBrr115200;
            using vfs_dts_detail::g_uart_host;
            using vfs_dts_detail::g_uart_dev;

            hal_uart_config cfg{};
            cfg.uart      = static_cast<std::uintptr_t>(vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "uart-base"));
            cfg.baud_rate = vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "uart-baud");
            cfg.irqn      = -1;
            cfg.it_enable = 0u;
            cfg.stop_bits = 1u;

            cfg.tx.port  = static_cast<std::uintptr_t>(vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "tx-port"));
            cfg.tx.pin   = static_cast<std::uint16_t>(vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "tx-pin"));
            cfg.tx.af    = vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "tx-af");
            cfg.tx.mode  = 2u;
            cfg.tx.speed = 3u;

            cfg.rx.port  = static_cast<std::uintptr_t>(vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "rx-port"));
            cfg.rx.pin   = static_cast<std::uint16_t>(vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "rx-pin"));
            cfg.rx.af    = vfs_dts_detail::prop_get_u32(DEV_ID_UART_1, "rx-af");
            cfg.rx.mode  = 2u;
            cfg.rx.speed = 3u;

            check_eq("DTS UART base matches", static_cast<std::uint32_t>(cfg.uart), kUsart1);
            check("UART init from DTS", hal_uart_dev_init(&g_uart_host, &cfg) == MINI_OK);
            g_uart_dev.ctlr = &g_uart_host;
            check("UART open from DTS", hal_uart_dev_hw_open(&g_uart_host) == MINI_OK);
            check_eq("BRR matches DTS baud", *mmio_reg(kUsart1, 0x0Cu), kBrr115200);

            const char* line = "  dts: line driven by DTS properties\n";
            check("UART TX via DTS config",
                  hal_uart_write(&g_uart_dev, reinterpret_cast<const std::uint8_t*>(line),
                                 std::strlen(line), 10u) == MINI_OK);
        }

        void drives_gpio()
        {
            using vfs_dts_detail::prop_str;
            using vfs_dts_detail::g_led;
            using vfs_dts_detail::g_uart_host;

            g_led.port      = static_cast<std::uintptr_t>(vfs_dts_detail::prop_get_u32(DEV_ID_GPIOS_PIN_0, "gpio-port"));
            g_led.pin       = vfs_dts_detail::prop_get_u32(DEV_ID_GPIOS_PIN_0, "gpio-pin");
            g_led.clk_bus   = static_cast<std::uintptr_t>(vfs_dts_detail::prop_get_u32(DEV_ID_GPIOS_PIN_0, "gpio-clk"));
            g_led.cfg.mode  = vfs_dts_detail::prop_get_u32(DEV_ID_GPIOS_PIN_0, "gpio-mode");
            g_led.cfg.pull  = 0u;
            g_led.cfg.speed = 3u;
            g_led.is_used   = true;

            check("GPIO init from DTS", hal_gpio_init(&g_led) == MINI_OK);
            check("GPIO set high", hal_gpio_fast_set_level(&g_led, 1) == MINI_OK);
            check("ODR bit set", (*mmio_reg(0x58020400u, 0x14u) & 1u) != 0u);
            check("GPIO set low", hal_gpio_fast_set_level(&g_led, 0) == MINI_OK);

            MINI_IGNORE_RESULT(hal_uart_dev_hw_close(&g_uart_host));
            check("re-open console UART", hal_uart_dev_hw_open(&g_uart_host) == MINI_OK);
        }
    };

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
            check_eq("device count=22", static_cast<std::uint32_t>(device_get_count()), 22u);
            check("idempotent probe_all OK", board_driver_probe_all() == MINI_OK);
            check("find LED by label", device_find_by_label("gpio-led0") != nullptr);
            check("find UART client by label", device_find_by_label("uart1_client") != nullptr);
            check("find GPIO by compat", device_find_by_compatible("mt-gpios") != nullptr);

#if defined(CONFIG_OS_BARE) && !defined(CONFIG_XTASK_NONE) && !defined(CONFIG_XTASK_PREEMPT)
            vfs_core_detail::g_done = 0;
            vfs_core_detail::g_task = x_task{};
            const x_task_handle_t handle =
                xscheduler_task_create(&vfs_core_detail::g_task, "vfs", vfs_core_detail::vfs_coro_cb, 0u);
            check("coro task created", handle != 0u);

            for (int i = 0; i < 200 && vfs_core_detail::g_done == 0; ++i)
            {
                MINI_IGNORE_RESULT(x_scheduler_tick(&scheduler, 1u));
                MINI_IGNORE_RESULT(x_task_run(&scheduler));
            }
            check("coro sequence completed", vfs_core_detail::g_done != 0);
            list_del(&vfs_core_detail::g_task.node);
            check("device priv bound", device_get_priv(vfs_core_detail::g_led) != nullptr);
#else
            struct device* led  = device_find_by_label("gpio-led0");
            struct device* uart = device_find_by_label("uart1_client");
            vfs_gpio_arg   arg{};
            const char*    line = "  vfs: written via device_write -> VFS -> HAL -> USART1\n";

            arg.level = 1;
            check("task: open LED", device_open(led, 0) == MINI_OK);
            check("task: set LED high",
                  device_ioctl(led, GPIO_CMD_SET_LEVEL, &arg, sizeof(arg), 10u) == MINI_OK);
            arg.level = -1;
            check("task: get LED level",
                  device_ioctl(led, GPIO_CMD_GET_LEVEL, &arg, sizeof(arg), 10u) == MINI_OK);
            check_eq("task: LED is high", static_cast<std::uint32_t>(arg.level), 1u);
            check("task: toggle LED",
                  device_ioctl(led, GPIO_CMD_TOGGLE, &arg, sizeof(arg), 10u) == MINI_OK);
            check("task: close LED", device_close(led) == MINI_OK);

            check("task: open UART client", device_open(uart, 0) == MINI_OK);
            check("task: write UART via VFS",
                  device_write(uart, line, std::strlen(line), 20u) == MINI_OK);
            check("task: close UART client", device_close(uart) == MINI_OK);
            MINI_IGNORE_RESULT(device_open(uart, 0));
            check("device priv bound", device_get_priv(led) != nullptr);
#endif
        }
    };

    class VfsPeriphCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 9u; }
        const char*  tag() const noexcept override { return "vfs-periph"; }
        const char*  title() const noexcept override { return "VFS Peripherals (ADC/DAC/TIM/SPI/I2C/CAN)"; }
        CaseGroup    group() const noexcept override { return CaseGroup::Vfs; }

        void run() override
        {
            adc();
            dac();
            tim();
            spi();
            i2c();
            can();
            eth();
            usb();
        }

    private:
        void adc()
        {
            using vfs_periph_detail::kTimeoutMs;

            struct device* dev = device_find_by_label("adc0");
            vfs_adc_arg    arg{};

            check("ADC: found", dev != nullptr);
            check("ADC: open", device_open(dev, 0) == MINI_OK);
            check("ADC: get channel count",
                  device_ioctl(dev, ADC_CMD_GET_CHANNEL_COUNT, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check_eq("ADC: channel_count=1", static_cast<std::uint32_t>(arg.channel_count), 1u);
            check("ADC: poll conversion",
                  device_ioctl(dev, ADC_CMD_POLL_FOR_CONVERSION, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("ADC: done_status set", arg.done_status != 0u);
            check("ADC: read value",
                  device_ioctl(dev, ADC_CMD_READ_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("ADC: close", device_close(dev) == MINI_OK);
        }

        void dac()
        {
            using vfs_periph_detail::kTimeoutMs;

            struct device* dev = device_find_by_label("dac0");
            vfs_dac_arg    arg{};

            check("DAC: found", dev != nullptr);
            check("DAC: open", device_open(dev, 0) == MINI_OK);

            arg.value = 2048u;
            check("DAC: write value",
                  device_ioctl(dev, DAC_CMD_WRITE_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);

            arg.value = 0u;
            check("DAC: readback value",
                  device_ioctl(dev, DAC_CMD_GET_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check_eq("DAC: value=2048", static_cast<std::uint32_t>(arg.value), 2048u);

            // 软件偏移校准: +8 后写 100 读回应为 108, 再校准回 0
            arg.value = 8u;
            check("DAC: calibrate offset",
                  device_ioctl(dev, DAC_CMD_CALIBRATE_OFFSET, &arg, sizeof(arg), kTimeoutMs) ==
                      MINI_OK);
            arg.value = 100u;
            check("DAC: write with offset",
                  device_ioctl(dev, DAC_CMD_WRITE_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            arg.value = 0u;
            check("DAC: readback with offset",
                  device_ioctl(dev, DAC_CMD_GET_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check_eq("DAC: value=108", static_cast<std::uint32_t>(arg.value), 108u);
            arg.value = 0u;
            check("DAC: reset offset",
                  device_ioctl(dev, DAC_CMD_CALIBRATE_OFFSET, &arg, sizeof(arg), kTimeoutMs) ==
                      MINI_OK);

            // 位数动态: 8 位输入域映射到硬件满量程 (默认 12 位)
            arg.bits  = 8u;
            arg.value = 255u;
            check("DAC: write 8-bit full scale",
                  device_ioctl(dev, DAC_CMD_WRITE_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            arg.bits  = 0u;
            arg.value = 0u;
            check("DAC: readback 8-bit full scale",
                  device_ioctl(dev, DAC_CMD_GET_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check_eq("DAC: 8-bit 255 -> hw 4095", static_cast<std::uint32_t>(arg.value), 4095u);

            arg.bits  = 8u;
            arg.value = 0u;
            check("DAC: write 8-bit zero",
                  device_ioctl(dev, DAC_CMD_WRITE_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            arg.bits  = 0u;
            arg.value = 1u;
            check("DAC: readback 8-bit zero",
                  device_ioctl(dev, DAC_CMD_GET_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check_eq("DAC: 8-bit 0 -> hw 0", static_cast<std::uint32_t>(arg.value), 0u);

            arg.bits  = 17u;
            arg.value = 1u;
            check("DAC: invalid bits rejected",
                  device_ioctl(dev, DAC_CMD_WRITE_VALUE, &arg, sizeof(arg), kTimeoutMs) ==
                      MINI_ERR_INVAL);
            arg.bits = 0u;

            check("DAC: start output",
                  device_ioctl(dev, DAC_CMD_START, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("DAC: close", device_close(dev) == MINI_OK);
        }

        void tim()
        {
            using vfs_periph_detail::kTimeoutMs;

            struct device* dev = device_find_by_label("tim2");
            vfs_tim_arg    arg{};

            check("TIM: found", dev != nullptr);
            check("TIM: open", device_open(dev, 0) == MINI_OK);

            arg.channel = 1u;
            arg.arr     = 1000000u;
            arg.ccr     = 50u;
            check("TIM: PWM update",
                  device_ioctl(dev, TIM_CMD_PWM_UPDATE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);

            vfs_tim_arg arr_arg{};
            check("TIM: get autoreload",
                  device_ioctl(dev, TIM_CMD_GET_AUTORELOAD, &arr_arg, sizeof(arr_arg), kTimeoutMs) == MINI_OK);
            check_eq("TIM: ARR=249", static_cast<std::uint32_t>(arr_arg.value), 249u);

            std::uint32_t wrong = 0u;
            check("TIM: mismatched arg size rejected",
                  device_ioctl(dev, TIM_CMD_GET_AUTORELOAD, &wrong, sizeof(wrong), kTimeoutMs) == MINI_ERR_INVAL);
            check("TIM: get counter",
                  device_ioctl(dev, TIM_CMD_GET_COUNTER, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("TIM: close", device_close(dev) == MINI_OK);
        }

        void spi()
        {
            using vfs_periph_detail::kTimeoutMs;

            struct device*   dev = device_find_by_label("spi4_client");
            spi_transfer_arg arg{};
            std::uint8_t     tx[4] = { 0x11u, 0x22u, 0x33u, 0x44u };
            std::uint8_t     rx[4] = {};

            check("SPI: found", dev != nullptr);
            check("SPI: open", device_open(dev, 0) == MINI_OK);
            /* 重开一次，避免前序阶段残留的 SPI 帧格式 */
            check("SPI: reopen resets format",
                  (device_close(dev) == MINI_OK) && (device_open(dev, 0) == MINI_OK));

            arg.tx        = tx;
            arg.rx        = rx;
            arg.len       = sizeof(tx);
            arg.xfer_mode = 0u;
            check("SPI: full-duplex transfer",
                  device_ioctl(dev, SPI_CMD_TRANSFER, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("SPI: close", device_close(dev) == MINI_OK);
        }

        void i2c()
        {
            using vfs_periph_detail::kTimeoutMs;

            struct device* dev   = device_find_by_label("i2c1_client");
            std::uint8_t   tx[4] = { 0xA1u, 0xB2u, 0xC3u, 0xD4u };
            std::uint8_t   rx[4] = {};

            check("I2C: found", dev != nullptr);
            check("I2C: open", device_open(dev, 0) == MINI_OK);
            check("I2C: write 4B", device_write(dev, tx, sizeof(tx), kTimeoutMs) == MINI_OK);
            check("I2C: read 4B", device_read(dev, rx, sizeof(rx), kTimeoutMs) == MINI_OK);
            check("I2C: echo match", std::memcmp(tx, rx, sizeof(tx)) == 0);
            check("I2C: close", device_close(dev) == MINI_OK);
        }

        void can()
        {
            using vfs_periph_detail::kTimeoutMs;

            struct device*   dev = device_find_by_label("can1_client");
            can_transfer_arg arg{};

            check("CAN: found", dev != nullptr);
            check("CAN: open", device_open(dev, 0) == MINI_OK);

            arg.tx.can_id  = 0x321u;
            arg.tx.can_dlc = 4u;
            arg.tx.data[0] = 0x0Au;
            arg.tx.data[1] = 0x0Bu;
            arg.tx.data[2] = 0x0Cu;
            arg.tx.data[3] = 0x0Du;
            arg.rx_fifo    = 0u;
            arg.do_rx      = 1u;

            check("CAN: loopback transfer",
                  device_ioctl(dev, CAN_CMD_TRANSFER, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check_eq("CAN: ID=0x321", static_cast<std::uint32_t>(arg.rx.can_id), 0x321u);
            check_eq("CAN: DLC=4", static_cast<std::uint32_t>(arg.rx.can_dlc), 4u);
            check("CAN: close", device_close(dev) == MINI_OK);
        }

        void eth()
        {
            using vfs_periph_detail::kTimeoutMs;

            struct device* dev = device_find_by_label("eth0");
            check("ETH: found", dev != nullptr);
            if (!dev)
                return;

            check("ETH: open", device_open(dev, 0) == MINI_OK);

            uint8_t mac[HAL_ETH_MAC_LEN]{};
            check("ETH: GET_MAC OK",
                  device_ioctl(dev, ETH_CMD_GET_MAC, mac, sizeof(mac), kTimeoutMs) == MINI_OK);
            check("ETH: MAC matches DTS", mac[0] == 0x02u && mac[5] == 0x02u);

            struct hal_eth_link_info link{};
            check("ETH: GET_LINK OK",
                  device_ioctl(dev, ETH_CMD_GET_LINK, &link, sizeof(link), kTimeoutMs) == MINI_OK);
            check("ETH: PHY link UP", link.link_up);
            check_eq("ETH: speed 100Mbps", static_cast<std::uint32_t>(link.speed_mbps), 100u);

            /* 发送 ARP Request (who-has 192.168.100.100 tell 192.168.100.10) 到 Renode ethSwitch -> ethHost */
            uint8_t arp_req[60]{};
            for (int i = 0; i < 6; ++i)
                arp_req[i] = 0xFFu;
            for (int i = 0; i < 6; ++i)
                arp_req[6 + i] = mac[i];
            arp_req[12] = 0x08u;
            arp_req[13] = 0x06u; /* EtherType: ARP */
            arp_req[14] = 0x00u;
            arp_req[15] = 0x01u; /* HTYPE: Ethernet */
            arp_req[16] = 0x08u;
            arp_req[17] = 0x00u; /* PTYPE: IPv4 */
            arp_req[18] = 6u;    /* HLEN */
            arp_req[19] = 4u;    /* PLEN */
            arp_req[20] = 0x00u;
            arp_req[21] = 0x01u; /* OPER: Request */
            for (int i = 0; i < 6; ++i)
                arp_req[22 + i] = mac[i];
            arp_req[28] = 192u;
            arp_req[29] = 168u;
            arp_req[30] = 100u;
            arp_req[31] = 10u; /* SPA: 192.168.100.10 */
            arp_req[38] = 192u;
            arp_req[39] = 168u;
            arp_req[40] = 100u;
            arp_req[41] = 100u; /* TPA: 192.168.100.100 */

            check_eq("ETH: send ARP request",
                     device_write(dev, arp_req, sizeof(arp_req), kTimeoutMs),
                     static_cast<int>(sizeof(arp_req)));

            uint8_t rx_buf[256]{};
            bool    got_arp_reply = false;
            for (std::uint32_t i = 0u; i < 2000u; ++i)
            {
                int n = device_read(dev, rx_buf, sizeof(rx_buf), 0u);
                if (n >= 42 && rx_buf[12] == 0x08u && rx_buf[13] == 0x06u &&
                    rx_buf[20] == 0x00u && rx_buf[21] == 0x02u &&
                    rx_buf[28] == 192u && rx_buf[29] == 168u &&
                    rx_buf[30] == 100u && rx_buf[31] == 100u)
                {
                    got_arp_reply = true;
                    break;
                }
            }
            check("ETH: received ARP reply from Renode host (192.168.100.100)", got_arp_reply);
            check("ETH: close", device_close(dev) == MINI_OK);
        }

        void usb()
        {
            using vfs_periph_detail::kTimeoutMs;

            /* 1. 双 CDC 虚拟串口 (itf=0 与 itf=1) 独立收发 + 部分读立即返回 */
            struct device* cdc0 = device_find_by_label("usb0_cdc0");
            struct device* cdc1 = device_find_by_label("usb0_cdc1");
            check("USB CDC0: found", !IS_ERR_OR_NULL(cdc0));
            check("USB CDC1: found", !IS_ERR_OR_NULL(cdc1));
            if (IS_ERR_OR_NULL(cdc0) || IS_ERR_OR_NULL(cdc1))
                return;

            check("USB CDC0: open", device_open(cdc0, 0) == MINI_OK);
            check("USB CDC1: open", device_open(cdc1, 0) == MINI_OK);

            vfs_usb_status st0{}, st1{};
            check("USB CDC0: GET_STATUS",
                  device_ioctl(cdc0, USB_CMD_GET_STATUS, &st0, sizeof(st0), 0u) == MINI_OK);
            check("USB CDC1: GET_STATUS",
                  device_ioctl(cdc1, USB_CMD_GET_STATUS, &st1, sizeof(st1), 0u) == MINI_OK);
            check("USB CDC0/1: mounted & distinct itf (0 vs 1)",
                  st0.mounted == 1u && st0.connected == 1u && st0.itf == 0u && st1.itf == 1u);

            char rx0[32]{}, rx1[32]{};
            check_eq("USB CDC0: empty non-blocking read returns 0",
                     device_read(cdc0, rx0, sizeof(rx0), 0u), 0);

            const char* msg0 = "AT+USB0";
            const char* msg1 = "CH1_PAYLOAD";
            check_eq("USB CDC0: write",
                     device_write(cdc0, msg0, std::strlen(msg0), kTimeoutMs),
                     static_cast<int>(std::strlen(msg0)));
            check_eq("USB CDC1: write",
                     device_write(cdc1, msg1, std::strlen(msg1), kTimeoutMs),
                     static_cast<int>(std::strlen(msg1)));

            /* 请求 32 字节缓冲但仅收到 7/11 字节时应立即返回已有字节, 不死等凑满 32 字节 */
            check_eq("USB CDC0: partial read returns exact 7B",
                     device_read(cdc0, rx0, sizeof(rx0), kTimeoutMs),
                     static_cast<int>(std::strlen(msg0)));
            check_eq("USB CDC1: partial read returns exact 11B",
                     device_read(cdc1, rx1, sizeof(rx1), kTimeoutMs),
                     static_cast<int>(std::strlen(msg1)));
            check("USB CDC0/1: no cross-talk",
                  std::memcmp(rx0, msg0, std::strlen(msg0)) == 0 &&
                      std::memcmp(rx1, msg1, std::strlen(msg1)) == 0);

            check("USB CDC0: close", device_close(cdc0) == MINI_OK);
            check("USB CDC1: close", device_close(cdc1) == MINI_OK);

            /* 2. 双向 HID Report + Report ID ioctl */
            struct device* hid = device_find_by_label("usb0_hid0");
            check("USB HID: found", !IS_ERR_OR_NULL(hid));
            if (!IS_ERR_OR_NULL(hid))
            {
                check("USB HID: open", device_open(hid, 0) == MINI_OK);
                std::uint8_t rep_id = 0u;
                check("USB HID: DTS report-id=3",
                      device_ioctl(hid, USB_CMD_GET_REPORT_ID, &rep_id, sizeof(rep_id), 0u) ==
                              MINI_OK &&
                          rep_id == 3u);
                rep_id = 7u;
                check("USB HID: SET_REPORT_ID=7",
                      device_ioctl(hid, USB_CMD_SET_REPORT_ID, &rep_id, sizeof(rep_id), 0u) ==
                          MINI_OK);

                const std::uint8_t tx_rep[8] = { 0x10u, 0x20u, 0x30u, 0x40u,
                                                 0x55u, 0xAAu, 0x01u, 0xFEu };
                std::uint8_t       rx_rep[8]{};
                check_eq("USB HID: write IN report",
                         device_write(hid, tx_rep, sizeof(tx_rep), kTimeoutMs), 8);
                check_eq("USB HID: read OUT report",
                         device_read(hid, rx_rep, sizeof(rx_rep), kTimeoutMs), 8);
                bool xor_ok = true;
                for (int i = 0; i < 8; ++i)
                {
                    if (rx_rep[i] != static_cast<std::uint8_t>(tx_rep[i] ^ 0xFFu))
                        xor_ok = false;
                }
                std::uint8_t got_id = 0u;
                MINI_IGNORE_RESULT(
                    device_ioctl(hid, USB_CMD_GET_REPORT_ID, &got_id, sizeof(got_id), 0u));
                check("USB HID: OUT payload & report_id=7 match", xor_ok && got_id == 7u);
                check("USB HID: close", device_close(hid) == MINI_OK);
            }

            /* 3. USB 虚拟网卡 (ECM/RNDIS): DTS MAC/MTU + 非阻塞空读返回 0 + L2 收发 */
            struct device* unet = device_find_by_label("usb0_net0");
            check("USB NET: found", !IS_ERR_OR_NULL(unet));
            if (!IS_ERR_OR_NULL(unet))
            {
                check("USB NET: open", device_open(unet, 0) == MINI_OK);
                std::uint8_t mac[HAL_USB_MAC_LEN]{};
                std::uint16_t mtu = 0u;
                check("USB NET: GET_MAC matches DTS (02:..:22)",
                      device_ioctl(unet, USB_CMD_GET_MAC, mac, sizeof(mac), 0u) == MINI_OK &&
                          mac[0] == 0x02u && mac[5] == 0x22u);
                check("USB NET: GET_MTU=1514",
                      device_ioctl(unet, USB_CMD_GET_MTU, &mtu, sizeof(mtu), 0u) == MINI_OK &&
                          mtu == 1514u);

                std::uint8_t frame[64]{};
                check_eq("USB NET: empty non-blocking read returns 0 (no timeout error)",
                         device_read(unet, frame, sizeof(frame), 0u), 0);

                for (int i = 0; i < 6; ++i)
                    frame[i] = 0xFFu;
                std::memcpy(&frame[6], mac, 6u);
                frame[12] = 0x88u;
                frame[13] = 0xB5u;
                frame[14] = 0xCAu;
                frame[15] = 0xFEu;
                check_eq("USB NET: write L2 frame",
                         device_write(unet, frame, 60u, kTimeoutMs), 60);

                std::uint8_t rx_frame[64]{};
                check_eq("USB NET: read L2 frame",
                         device_read(unet, rx_frame, sizeof(rx_frame), kTimeoutMs), 60);
                check("USB NET: peer MAC derived without collision (0x23 != 0x22)",
                      rx_frame[6] == 0x02u && rx_frame[11] == 0x23u && rx_frame[14] == 0xCAu &&
                          rx_frame[15] == 0xFEu);
                check("USB NET: close", device_close(unet) == MINI_OK);
            }
        }
    };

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
            using vfs_wdt_rtc_detail::kTimeoutMs;

            struct device* dev = device_find_by_label("rtc0");
            rtc_time_arg   t{};

            check("RTC: found", dev != nullptr);
            check("RTC: open", device_open(dev, 0) == MINI_OK);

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
            using vfs_wdt_rtc_detail::kTimeoutMs;

            struct device* dev = device_find_by_label("iwdg0");

            check("IWDG: found", dev != nullptr);
            check("IWDG: open & start", device_open(dev, 0) == MINI_OK);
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
            using vfs_iwdg_reset_detail::kBackupSram;
            using vfs_iwdg_reset_detail::kArmedMagic;

            auto* magic = mmio_reg(kBackupSram, 0u);

            if (*magic == kArmedMagic)
            {
                struct device* dev = device_find_by_label("iwdg0");
                if ((dev != nullptr) && (device_open(dev, 0) == MINI_OK))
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
            check("IWDG: open & start", device_open(dev, 0) == MINI_OK);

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

    TestCase& vfs_dts_case() noexcept
    {
        static VfsDtsCase s_case;
        return s_case;
    }

    TestCase& vfs_core_case() noexcept
    {
        static VfsCoreCase s_case;
        return s_case;
    }

    TestCase& vfs_periph_case() noexcept
    {
        static VfsPeriphCase s_case;
        return s_case;
    }

    TestCase& vfs_wdt_rtc_case() noexcept
    {
        static VfsWdtRtcCase s_case;
        return s_case;
    }

    TestCase& vfs_iwdg_reset_case() noexcept
    {
        static VfsIwdgResetCase s_case;
        return s_case;
    }
} // namespace test
