/**
 * @file vfs_disproof.cc
 * @brief Phase 20: 反证法 —— 用非法输入 / 非法状态证明各 IP 不会“错误地成功”
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs_cases.hh"
#include "board_devtable.h"
#include "device.h"
#include "hw-spin.hh"
#include "status.h"
#include "vfs-adc.h"
#include "vfs-can.h"
#include "vfs-dac.h"
#include "vfs-gpio.h"
#include "vfs-i2c.h"
#include "vfs-iwdg.h"
#include "vfs-rtc.h"
#include "vfs-spi.h"
#include "vfs-tim.h"
#include "vfs-uart.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace phase20_detail
{
    constexpr std::uint32_t kTimeoutMs = 20u;

    struct IpRow {
        const char* label;     /**< DTS label */
        int         cmd;       /**< 一个对参数长度敏感的合法命令 */
        const char* magic;     /**< 驱动 probe 时写入的魔数 */
        bool        lifecycle; /**< 是否在该行顺带验证 suspend/resume */
    };

    /* gpio-led1 作主矩阵，避免与 Phase 08 的 gpio-led0 互相干扰 */
    constexpr IpRow kIps[] = {
        { "gpio-led1", static_cast<int>(GPIO_CMD_GET_LEVEL), MINI_TREE_DEVICE_MAGIC_OF(gpio), true },
        { "uart1_client", static_cast<int>(UART_CMD_TRANSFER), MINI_TREE_DEVICE_MAGIC_OF(uart), false },
        { "spi4_client", static_cast<int>(SPI_CMD_TRANSFER), MINI_TREE_DEVICE_MAGIC_OF(spi), false },
        { "i2c1_client", static_cast<int>(I2C_CMD_TRANSFER), MINI_TREE_DEVICE_MAGIC_OF(i2c), false },
        { "adc0", static_cast<int>(ADC_CMD_GET_CHANNEL_COUNT), MINI_TREE_DEVICE_MAGIC_OF(adc), false },
        { "can1_client", static_cast<int>(CAN_CMD_TRANSFER), MINI_TREE_DEVICE_MAGIC_OF(can), false },
        { "dac0", static_cast<int>(DAC_CMD_GET_VALUE), MINI_TREE_DEVICE_MAGIC_OF(dac), false },
        { "tim2", static_cast<int>(TIM_CMD_GET_AUTORELOAD), MINI_TREE_DEVICE_MAGIC_OF(tim), false },
        { "iwdg0", static_cast<int>(IWDG_CMD_SET_TIMEOUT), MINI_TREE_DEVICE_MAGIC_OF(iwdg), false },
        { "rtc0", static_cast<int>(RTC_CMD_GET_TIME), MINI_TREE_DEVICE_MAGIC_OF(rtc), false },
    };

    void expect_name(char* buf, std::size_t size, const char* label, const char* what)
    {
        std::snprintf(buf, size, "%s: %s", label, what);
    }

    /** 打开设备执行一段反证逻辑；设备不存在或打不开时直接返回 false。 */
    template <typename Fn>
    bool with_open_device(const char* label, Fn&& fn)
    {
        struct device* dev = device_find_by_label(label);
        if (IS_ERR_OR_NULL(dev))
            return false;
        MINI_IGNORE_RESULT(device_close(dev));
        if (device_open(dev, 0) != MINI_OK)
            return false;
        fn(dev);
        MINI_IGNORE_RESULT(device_close(dev));
        return true;
    }
} // namespace phase20_detail

namespace test
{
    using namespace phase20_detail;

    class Phase20DisproofCase final : public TestCase
    {
    public:
        std::uint8_t id() const noexcept override { return 20u; }
        const char*  tag() const noexcept override { return "disproof"; }
        const char*  title() const noexcept override { return "Disproof: invalid input/state rejected across IPs"; }
        CaseGroup group() const noexcept override { return CaseGroup::Vfs; }

        void run() override
        {
            device_tree_contract();
            dts_boundary();
            matrix();

            /* 正向用例的反面 / 边界（含 GPIO close -> reopen 修复回归） */
            uart_boundary();
            iwdg_boundary();
            gpio_reopen_boundary();
            vfs_core_boundary();
            smoke_boundary();
            spi_boundary();
            i2c_boundary();
            adc_boundary();
            can_boundary();
            dac_boundary();
            tim_boundary();
            rtc_boundary();

            gpio_negative();
            uart_negative();
            spi_negative();
            i2c_negative();
            adc_negative();
            can_negative();
            dac_negative();
            tim_negative();
            iwdg_negative();
            rtc_negative();
        }

    private:
        /* 设备模型：非法查找、空参数与属性/reg/irq 越界必须失败 */
        void device_tree_contract()
        {
            check("find(NULL) rejected", IS_ERR_OR_NULL(device_find(nullptr)));
            check("find(unknown) rejected",
                  IS_ERR_OR_NULL(device_find("__mini_tree_no_such_device__")));
            check("find_by_label(NULL) rejected", IS_ERR_OR_NULL(device_find_by_label(nullptr)));
            check("find_by_label(unknown) rejected",
                  IS_ERR_OR_NULL(device_find_by_label("__mini_tree_no_such_label__")));
            check("find_by_compatible(NULL) rejected",
                  IS_ERR_OR_NULL(device_find_by_compatible(nullptr)));
            check("find_by_compatible(unknown) rejected",
                  IS_ERR_OR_NULL(device_find_by_compatible("__mini_tree_no_such_compat__")));
            check("find_by_path(NULL) rejected", IS_ERR_OR_NULL(device_find_by_path(nullptr)));
            check("find_by_path(unknown) rejected",
                  IS_ERR_OR_NULL(device_find_by_path("/__mini_tree_no_such_path__")));
            check("find_by_id(out of range) rejected",
                  IS_ERR_OR_NULL(device_find_by_id((device_id_t)0xFFu)));

            check("open(NULL) rejected", device_open(nullptr, 0) != MINI_OK);
            check("close(NULL) rejected", device_close(nullptr) != MINI_OK);
            check("read(NULL) rejected", device_read(nullptr, nullptr, 0u, kTimeoutMs) != MINI_OK);
            check("write(NULL) rejected", device_write(nullptr, nullptr, 0u, kTimeoutMs) != MINI_OK);
            check("ioctl(NULL) rejected", device_ioctl(nullptr, 0, nullptr, 0u, kTimeoutMs) != MINI_OK);
            check("suspend(NULL) rejected", device_suspend(nullptr) != MINI_OK);
            check("resume(NULL) rejected", device_resume(nullptr) != MINI_OK);

            check("get_name(NULL) rejected", device_get_name(nullptr) == nullptr);
            check("get_compatible(NULL) rejected", device_get_compatible(nullptr) == nullptr);
            check("get_status(NULL) rejected", device_get_status(nullptr) == DEVICE_STATUS_DISABLED);
            check("get_priv(NULL) rejected", IS_ERR(device_get_priv(nullptr)));

            struct device* dev = device_find_by_label("adc0");
            int            value = 0;
            const char*    str   = nullptr;
            const struct device_reg* reg = nullptr;
            const struct device_irq* irq = nullptr;

            check("property: missing key rejected",
                  device_get_prop_int(dev, "__mini_tree_no_such_prop__", &value) != MINI_OK);
            check("property: NULL key rejected",
                  device_get_prop_int(dev, nullptr, &value) != MINI_OK);
            check("property: NULL out rejected",
                  device_get_prop_int(dev, "channel-num", nullptr) != MINI_OK);
            check("property: missing string rejected",
                  device_get_prop_str(dev, "__mini_tree_no_such_prop__", &str) != MINI_OK);
            check("reg: negative index rejected", device_get_reg(dev, -1, &reg) != MINI_OK);
            check("reg: out-of-range index rejected", device_get_reg(dev, 999, &reg) != MINI_OK);
            check("irq: out-of-range index rejected", device_get_irq(dev, 0, &irq) != MINI_OK);
        }

        /* 全 IP 负向矩阵：状态 / 参数 / 命令 / 魔数 */
        void matrix()
        {
            std::uint8_t payload[64] = {};
            char         name[96];

            for (const IpRow& row : kIps)
            {
                struct device* dev = device_find_by_label(row.label);

                expect_name(name, sizeof(name), row.label, "found");
                check(name, !IS_ERR_OR_NULL(dev));
                if (IS_ERR_OR_NULL(dev))
                    continue;

                /* probe 后设备默认已打开，open 幂等，保证后续 ioctl 可达 */
                expect_name(name, sizeof(name), row.label, "open");
                const bool opened = (device_open(dev, 0) == MINI_OK);
                check(name, opened);
                if (!opened)
                    continue;

                if (row.lifecycle)
                    lifecycle(dev, row.label);

                expect_name(name, sizeof(name), row.label, "NULL arg rejected");
                check(name, device_ioctl(dev, row.cmd, nullptr, sizeof(payload), kTimeoutMs) != MINI_OK);

                expect_name(name, sizeof(name), row.label, "zero arg_len rejected");
                check(name, device_ioctl(dev, row.cmd, payload, 0u, kTimeoutMs) != MINI_OK);

                expect_name(name, sizeof(name), row.label, "unknown cmd rejected");
                check(name,
                      device_ioctl(dev, row.cmd + 0x100, payload, sizeof(payload), kTimeoutMs) != MINI_OK);

                expect_name(name, sizeof(name), row.label, "device magic matches");
                check(name, device_magic_check(dev, row.magic) == MINI_OK);

                expect_name(name, sizeof(name), row.label, "wrong device magic rejected");
                check(name, device_magic_check(dev, "not-a-mini-tree-device") != MINI_OK);

                expect_name(name, sizeof(name), row.label, "close");
                check(name, device_close(dev) == MINI_OK);

                expect_name(name, sizeof(name), row.label, "double close rejected");
                check(name, device_close(dev) != MINI_OK);

                expect_name(name, sizeof(name), row.label, "ioctl after close rejected");
                check(name, device_ioctl(dev, row.cmd, payload, sizeof(payload), kTimeoutMs) != MINI_OK);
            }
        }

        /* 生命周期：重复挂起与重复恢复必须失败 */
        void lifecycle(struct device* dev, const char* label)
        {
            char name[96];

            expect_name(name, sizeof(name), label, "resume while running rejected");
            check(name, device_resume(dev) != MINI_OK);

            expect_name(name, sizeof(name), label, "suspend");
            check(name, device_suspend(dev) == MINI_OK);

            expect_name(name, sizeof(name), label, "double suspend rejected");
            check(name, device_suspend(dev) != MINI_OK);

            expect_name(name, sizeof(name), label, "resume");
            check(name, device_resume(dev) == MINI_OK);

            expect_name(name, sizeof(name), label, "double resume rejected");
            check(name, device_resume(dev) != MINI_OK);
        }

        /* 正向用例的反面：越界与非法状态必须失败 */
        void dts_boundary()
        {
            int                count = -1;
            const device_id_t* list  = nullptr;
            const device_id_t  bad   = static_cast<device_id_t>(DEV_ID_COUNT);

            list = board_cascade_get(bad, &count);
            check("DTS: cascade invalid id rejected", (list == nullptr) && (count == 0));

            count = -1;
            list  = board_cascade_get(DEV_ID_GPIOS_PIN_0, &count);
            check("DTS: cascade leaf returns empty", (list == nullptr) && (count == 0));

            check("DTS: node invalid id rejected", board_node_get(bad) == nullptr);
            check("DTS: node negative id rejected",
                  board_node_get(static_cast<device_id_t>(-1)) == nullptr);
            check("DTS: device invalid id rejected", IS_ERR_OR_NULL(board_dev_get(bad)));
            check("DTS: probe fn invalid id rejected", board_probe_get_fn(bad) == nullptr);
            check("DTS: remove fn invalid id rejected", board_remove_get_fn(bad) == nullptr);

            check("DTS: empty label rejected", IS_ERR_OR_NULL(device_find_by_label("")));
            check_eq("DTS: probe order covers all devices",
                     static_cast<std::uint32_t>(board_probe_order_count()),
                     static_cast<std::uint32_t>(device_get_count()));
        }

        /* 裸 MMIO：只允许影响目标引脚 */
        void smoke_boundary()
        {
            constexpr std::uintptr_t kGpioB = 0x58020400u;
            constexpr std::uint32_t  kModer = 0x00u;
            constexpr std::uint32_t  kOdr   = 0x14u;
            constexpr std::uint32_t  kBsrr  = 0x18u;
            constexpr std::uint32_t  kPin6  = 1u << 6;
            constexpr std::uint32_t  kPin7  = 1u << 7;

            volatile std::uint32_t* moder = mmio_reg(kGpioB, kModer);
            volatile std::uint32_t* odr   = mmio_reg(kGpioB, kOdr);
            volatile std::uint32_t* bsrr  = mmio_reg(kGpioB, kBsrr);

            const std::uint32_t saved_moder = *moder;
            *moder = (saved_moder & ~((3u << 12) | (3u << 14))) | (1u << 12) | (1u << 14);
            *bsrr  = (kPin6 << 16) | (kPin7 << 16);

            *bsrr = kPin6;
            check("MMIO: set pin6 leaves pin7 alone",
                  ((*odr & kPin6) != 0u) && ((*odr & kPin7) == 0u));

            *bsrr = kPin6 << 16;
            check("MMIO: reset pin6 leaves pin7 alone",
                  ((*odr & kPin6) == 0u) && ((*odr & kPin7) == 0u));

            *bsrr = kPin7;
            check("MMIO: set pin7 leaves pin6 alone",
                  ((*odr & kPin7) != 0u) && ((*odr & kPin6) == 0u));
            *bsrr = kPin7 << 16;

            const std::uint32_t moder_before = *moder;
            *moder = (moder_before & ~(3u << 12)) | (2u << 12);
            check("MMIO: MODER 2-bit field write isolated",
                  (((*moder >> 12) & 3u) == 2u) &&
                      (((*moder >> 14) & 3u) == ((moder_before >> 14) & 3u)));

            *moder = saved_moder;
            *bsrr  = (kPin6 << 16) | (kPin7 << 16);
        }

        /* 回归：GPIO 末次 close 后必须能再次 open，并重复多轮 */
        void gpio_reopen_boundary()
        {
            const char* labels[] = { "gpio-led0", "gpio-led1" };
            char        name[96];

            for (const char* label : labels)
            {
                struct device* dev = device_find_by_label(label);
                expect_name(name, sizeof(name), label, "found");
                check(name, !IS_ERR_OR_NULL(dev));
                if (IS_ERR_OR_NULL(dev))
                    continue;

                for (int cycle = 1; cycle <= 3; ++cycle)
                {
                    expect_name(name, sizeof(name), label, "reopen cycle");
                    check(name, device_open(dev, 0) == MINI_OK);
                    check(name, device_get_status(dev) == DEVICE_STATUS_RUNNING);

                    vfs_gpio_arg arg{};
                    arg.level = 1;
                    check(name,
                          device_ioctl(dev, GPIO_CMD_SET_LEVEL, &arg, sizeof(arg), kTimeoutMs) ==
                              MINI_OK);
                    arg.level = -1;
                    check(name,
                          (device_ioctl(dev, GPIO_CMD_GET_LEVEL, &arg, sizeof(arg), kTimeoutMs) ==
                           MINI_OK) &&
                              (arg.level == 1));
                    check(name,
                          device_ioctl(dev, GPIO_CMD_TOGGLE, &arg, sizeof(arg), kTimeoutMs) ==
                              MINI_OK);

                    check(name, device_close(dev) == MINI_OK);
                    check(name, device_get_status(dev) == DEVICE_STATUS_PROBED);
                    check(name, device_close(dev) != MINI_OK);
                    check(name,
                          device_ioctl(dev, GPIO_CMD_GET_LEVEL, &arg, sizeof(arg), kTimeoutMs) !=
                              MINI_OK);
                }

                /* 关闭态下 suspend/resume 必须失败 */
                expect_name(name, sizeof(name), label, "suspend while closed rejected");
                check(name, device_suspend(dev) != MINI_OK);
                expect_name(name, sizeof(name), label, "resume while closed rejected");
                check(name, device_resume(dev) != MINI_OK);

                /* SUSPENDED 允许 close，随后仍可 reopen */
                check(name, device_open(dev, 0) == MINI_OK);
                check(name, device_suspend(dev) == MINI_OK);
                check(name, device_close(dev) == MINI_OK);
                check(name, device_open(dev, 0) == MINI_OK);
                check(name, device_close(dev) == MINI_OK);
            }
        }

        /* VFS core 状态机边界 */
        void vfs_core_boundary()
        {
            struct device* led = device_find_by_label("gpio-led0");
            check("VFS core: LED found", !IS_ERR_OR_NULL(led));
            if (IS_ERR_OR_NULL(led))
                return;

            void* priv = device_get_priv(led);
            check("VFS core: priv bound", priv != nullptr);
            check("VFS core: close while PROBED rejected", device_close(led) != MINI_OK);
            check("VFS core: open", device_open(led, 0) == MINI_OK);
            check("VFS core: status RUNNING", device_get_status(led) == DEVICE_STATUS_RUNNING);
            check("VFS core: priv stable across reopen", device_get_priv(led) == priv);
            check("VFS core: suspend", device_suspend(led) == MINI_OK);
            check("VFS core: ioctl while suspended rejected",
                  device_ioctl(led, GPIO_CMD_GET_LEVEL, nullptr, 0u, kTimeoutMs) != MINI_OK);
            check("VFS core: close while suspended OK", device_close(led) == MINI_OK);
            check("VFS core: status PROBED", device_get_status(led) == DEVICE_STATUS_PROBED);
            check("VFS core: priv survives close", device_get_priv(led) == priv);
            check("VFS core: reopen after close OK", device_open(led, 0) == MINI_OK);
            check("VFS core: final close OK", device_close(led) == MINI_OK);
        }

        /* UART：短参数、关闭后写、重开后可写 */
        void uart_boundary()
        {
            struct device* dev = device_find_by_label("uart1_client");
            check("UART: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("UART: open", device_open(dev, 0) == MINI_OK);

            uart_transfer_arg arg{};
            arg.tx     = reinterpret_cast<const std::uint8_t*>("x");
            arg.tx_len = 1u;
            check("UART: short arg rejected",
                  device_ioctl(dev, UART_CMD_TRANSFER, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("UART: close", device_close(dev) == MINI_OK);
            const std::uint8_t byte = 0x5Au;
            check("UART: write after close rejected",
                  device_write(dev, &byte, 1u, kTimeoutMs) != MINI_OK);

            check("UART: reopen after close", device_open(dev, 0) == MINI_OK);
            check("UART: write after reopen OK", device_write(dev, &byte, 1u, kTimeoutMs) == MINI_OK);
            check("UART: final close", device_close(dev) == MINI_OK);
            /* uart1_client 为测试串口, 测完 close 后需恢复打开以便后续日志输出 */
            MINI_IGNORE_RESULT(device_open(dev, 0));
        }

        /* SPI：短参数、关闭后写、重开后可传 */
        void spi_boundary()
        {
            struct device* dev = device_find_by_label("spi4_client");
            check("SPI: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("SPI: open", device_open(dev, 0) == MINI_OK);

            std::uint8_t     tx[1] = { 0x5Au };
            std::uint8_t     rx[1] = {};
            spi_transfer_arg arg{};
            arg.tx        = tx;
            arg.rx        = rx;
            arg.len       = sizeof(tx);
            arg.xfer_mode = SPI_XFER_POLL;
            check("SPI: short arg rejected",
                  device_ioctl(dev, SPI_CMD_TRANSFER, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("SPI: close", device_close(dev) == MINI_OK);
            check("SPI: write after close rejected",
                  device_write(dev, tx, sizeof(tx), kTimeoutMs) != MINI_OK);

            check("SPI: reopen after close", device_open(dev, 0) == MINI_OK);
            check("SPI: transfer after reopen OK",
                  device_ioctl(dev, SPI_CMD_TRANSFER, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("SPI: final close", device_close(dev) == MINI_OK);
        }

        /* I2C：短参数、关闭后读写、重开后可 echo */
        void i2c_boundary()
        {
            struct device* dev = device_find_by_label("i2c1_client");
            check("I2C: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("I2C: open", device_open(dev, 0) == MINI_OK);

            std::uint8_t tx[2] = { 0xA5u, 0x5Au };
            std::uint8_t rx[2] = {};
            i2c_transfer_arg arg{};
            arg.tx        = tx;
            arg.rx        = rx;
            arg.len       = sizeof(tx);
            arg.xfer_mode = I2C_XFER_AUTO;
            check("I2C: short arg rejected",
                  device_ioctl(dev, I2C_CMD_TRANSFER, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("I2C: close", device_close(dev) == MINI_OK);
            check("I2C: write after close rejected",
                  device_write(dev, tx, sizeof(tx), kTimeoutMs) != MINI_OK);
            check("I2C: read after close rejected",
                  device_read(dev, rx, sizeof(rx), kTimeoutMs) != MINI_OK);

            check("I2C: reopen after close", device_open(dev, 0) == MINI_OK);
            check("I2C: write after reopen OK", device_write(dev, tx, sizeof(tx), kTimeoutMs) == MINI_OK);
            check("I2C: read after reopen OK", device_read(dev, rx, sizeof(rx), kTimeoutMs) == MINI_OK);
            check("I2C: echo after reopen matches", std::memcmp(tx, rx, sizeof(tx)) == 0);
            check("I2C: final close", device_close(dev) == MINI_OK);
        }

        /* ADC：index == count 边界必须拒绝 */
        void adc_boundary()
        {
            struct device* dev = device_find_by_label("adc0");
            check("ADC: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("ADC: open", device_open(dev, 0) == MINI_OK);

            vfs_adc_arg arg{};
            check("ADC: short arg rejected",
                  device_ioctl(dev, ADC_CMD_GET_CHANNEL_COUNT, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("ADC: channel count readable",
                  device_ioctl(dev, ADC_CMD_GET_CHANNEL_COUNT, &arg, sizeof(arg), kTimeoutMs) ==
                      MINI_OK);
            const std::uint32_t count = arg.channel_count;

            vfs_adc_arg edge{};
            edge.channel_index = count;
            check("ADC: index == channel_count rejected",
                  device_ioctl(dev, ADC_CMD_GET_CHANNEL_ID, &edge, sizeof(edge), kTimeoutMs) !=
                      MINI_OK);

            if (count > 0u)
            {
                vfs_adc_arg last{};
                last.channel_index = count - 1u;
                check("ADC: last valid index accepted",
                      device_ioctl(dev, ADC_CMD_GET_CHANNEL_ID, &last, sizeof(last), kTimeoutMs) ==
                          MINI_OK);
            }

            check("ADC: close", device_close(dev) == MINI_OK);
        }

        /* CAN：DLC=9、FIFO1、短参数必须拒绝 */
        void can_boundary()
        {
            struct device* dev = device_find_by_label("can1_client");
            check("CAN: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("CAN: open", device_open(dev, 0) == MINI_OK);

            can_frame frame{};
            frame.can_id  = 0x123u;
            frame.can_dlc = 8u;
            check("CAN: DLC=8 accepted", device_write(dev, &frame, sizeof(frame), kTimeoutMs) == MINI_OK);

            frame.can_dlc = 9u;
            check("CAN: DLC=9 rejected", device_write(dev, &frame, sizeof(frame), kTimeoutMs) != MINI_OK);

            can_transfer_arg arg{};
            arg.tx.can_id  = 0x321u;
            arg.tx.can_dlc = 4u;
            arg.rx_fifo    = 1u; /* 只支持 FIFO0 */
            arg.do_rx      = 1u;
            check("CAN: FIFO1 rejected",
                  device_ioctl(dev, CAN_CMD_TRANSFER, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);
            check("CAN: short arg rejected",
                  device_ioctl(dev, CAN_CMD_TRANSFER, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("CAN: close", device_close(dev) == MINI_OK);
        }

        /* DAC：短参数、关闭后读取、重开后可读 */
        void dac_boundary()
        {
            struct device* dev = device_find_by_label("dac0");
            check("DAC: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("DAC: open", device_open(dev, 0) == MINI_OK);

            vfs_dac_arg arg{};
            arg.value = 1u;
            check("DAC: short arg rejected",
                  device_ioctl(dev, DAC_CMD_WRITE_VALUE, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("DAC: close", device_close(dev) == MINI_OK);
            check("DAC: ioctl after close rejected",
                  device_ioctl(dev, DAC_CMD_GET_VALUE, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);
            check("DAC: reopen after close", device_open(dev, 0) == MINI_OK);
            check("DAC: read after reopen OK",
                  device_ioctl(dev, DAC_CMD_GET_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("DAC: final close", device_close(dev) == MINI_OK);
        }

        /* TIM：越界通道、短参数、重开后可读 */
        void tim_boundary()
        {
            struct device* dev = device_find_by_label("tim2");
            check("TIM: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("TIM: open", device_open(dev, 0) == MINI_OK);

            vfs_tim_arg arg{};
            arg.channel = 4u;
            arg.arr     = 100u;
            arg.ccr     = 50u;
            check("TIM: channel 4 rejected",
                  device_ioctl(dev, TIM_CMD_PWM_UPDATE, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);
            check("TIM: short arg rejected",
                  device_ioctl(dev, TIM_CMD_PWM_UPDATE, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("TIM: close", device_close(dev) == MINI_OK);
            check("TIM: reopen after close", device_open(dev, 0) == MINI_OK);
            vfs_tim_arg arr{};
            check("TIM: autoreload after reopen OK",
                  device_ioctl(dev, TIM_CMD_GET_AUTORELOAD, &arr, sizeof(arr), kTimeoutMs) ==
                      MINI_OK);
            check("TIM: final close", device_close(dev) == MINI_OK);
        }

        /* RTC：月/日/时/分/秒越界必须拒绝 */
        void rtc_boundary()
        {
            struct device* dev = device_find_by_label("rtc0");
            check("RTC: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("RTC: open", device_open(dev, 0) == MINI_OK);

            rtc_time_arg base{};
            base.time.year    = 2026u;
            base.time.month   = 1u;
            base.time.day     = 1u;
            base.time.hour    = 0u;
            base.time.minute  = 0u;
            base.time.second  = 0u;
            base.time.weekday = 1u;
            check("RTC: valid time accepted",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &base, sizeof(base), kTimeoutMs) == MINI_OK);

            rtc_time_arg bad = base;
            bad.time.month   = 0u;
            check("RTC: month 0 rejected",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &bad, sizeof(bad), kTimeoutMs) != MINI_OK);
            bad       = base;
            bad.time.day = 0u;
            check("RTC: day 0 rejected",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &bad, sizeof(bad), kTimeoutMs) != MINI_OK);
            bad        = base;
            bad.time.hour = 24u;
            check("RTC: hour 24 rejected",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &bad, sizeof(bad), kTimeoutMs) != MINI_OK);
            bad          = base;
            bad.time.minute = 60u;
            check("RTC: minute 60 rejected",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &bad, sizeof(bad), kTimeoutMs) != MINI_OK);
            bad          = base;
            bad.time.second = 60u;
            check("RTC: second 60 rejected",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &bad, sizeof(bad), kTimeoutMs) != MINI_OK);
            check("RTC: short arg rejected",
                  device_ioctl(dev, RTC_CMD_SET_TIME, &base, sizeof(base) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("RTC: close", device_close(dev) == MINI_OK);
            check("RTC: reopen after close", device_open(dev, 0) == MINI_OK);
            rtc_time_arg got{};
            check("RTC: get time after reopen OK",
                  device_ioctl(dev, RTC_CMD_GET_TIME, &got, sizeof(got), kTimeoutMs) == MINI_OK);
            check("RTC: final close", device_close(dev) == MINI_OK);
        }

        /* IWDG：0 超时、短参数、关闭后喂狗 */
        void iwdg_boundary()
        {
            struct device* dev = device_find_by_label("iwdg0");
            check("IWDG: found", !IS_ERR_OR_NULL(dev));
            if (IS_ERR_OR_NULL(dev))
                return;

            check("IWDG: open", device_open(dev, 0) == MINI_OK);
            check("IWDG: feed after open OK",
                  device_ioctl(dev, IWDG_CMD_FEED, nullptr, 0u, kTimeoutMs) == MINI_OK);

            iwdg_timeout_arg arg{};
            arg.timeout_ms = 0u;
            check("IWDG: zero timeout rejected",
                  device_ioctl(dev, IWDG_CMD_SET_TIMEOUT, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);

            arg.timeout_ms = 3000u;
            check("IWDG: short arg rejected",
                  device_ioctl(dev, IWDG_CMD_SET_TIMEOUT, &arg, sizeof(arg) - 1u, kTimeoutMs) !=
                      MINI_OK);

            check("IWDG: close", device_close(dev) == MINI_OK);
            check("IWDG: feed after close rejected",
                  device_ioctl(dev, IWDG_CMD_FEED, nullptr, 0u, kTimeoutMs) != MINI_OK);
            check("IWDG: reopen after close", device_open(dev, 0) == MINI_OK);
            check("IWDG: feed after reopen OK",
                  device_ioctl(dev, IWDG_CMD_FEED, nullptr, 0u, kTimeoutMs) == MINI_OK);
            check("IWDG: leave on max timeout",
                  device_ioctl(dev, IWDG_CMD_SET_LONG, nullptr, 0u, kTimeoutMs) == MINI_OK);
            check("IWDG: final close", device_close(dev) == MINI_OK);
        }

        /* 各 IP 语义反证 */
        void gpio_negative()
        {
            check("GPIO: fast set NULL rejected",
                  vfs_gpio_set_level(nullptr) == MINI_ERR_INVAL);
            check("GPIO: fast get NULL rejected",
                  vfs_gpio_get_level(nullptr) == MINI_ERR_INVAL);
            check("GPIO: fast toggle NULL rejected",
                  vfs_gpio_toggle(nullptr) == MINI_ERR_INVAL);
        }

        void uart_negative()
        {
            const bool opened = with_open_device("uart1_client", [](struct device* dev) {
                uart_transfer_arg arg{}; // tx/rx 都为空
                check("UART: empty transfer rejected",
                      device_ioctl(dev, UART_CMD_TRANSFER, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);
            });
            check("UART: open for negative tests", opened);
            struct device* uart_dev = device_find_by_label("uart1_client");
            if (!IS_ERR_OR_NULL(uart_dev))
                MINI_IGNORE_RESULT(device_open(uart_dev, 0));
        }

        void spi_negative()
        {
            const bool opened = with_open_device("spi4_client", [](struct device* dev) {
                std::uint8_t     tx[4] = { 1u, 2u, 3u, 4u };
                std::uint8_t     rx[4] = {};
                spi_transfer_arg arg{};
                arg.tx        = tx;
                arg.rx        = rx;
                arg.len       = sizeof(tx);
                arg.xfer_mode = 0xFFu; // 超出 AUTO/POLL/DMA
                check("SPI: invalid xfer_mode rejected",
                      device_ioctl(dev, SPI_CMD_TRANSFER, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);
            });
            check("SPI: open for negative tests", opened);
        }

        void i2c_negative()
        {
            const bool opened = with_open_device("i2c1_client", [](struct device* dev) {
                std::uint8_t     tx[1] = { 0u };
                i2c_transfer_arg arg{};
                arg.tx        = tx;
                arg.rx        = nullptr;
                arg.len       = 0u; // 零长度
                arg.xfer_mode = I2C_XFER_AUTO;
                check("I2C: zero-length transfer rejected",
                      device_ioctl(dev, I2C_CMD_TRANSFER, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);
            });
            check("I2C: open for negative tests", opened);
        }

        void adc_negative()
        {
            const bool opened = with_open_device("adc0", [](struct device* dev) {
                vfs_adc_arg arg{};

                arg.channel_index = 99u;
                check("ADC: out-of-range channel index rejected",
                      device_ioctl(dev, ADC_CMD_GET_CHANNEL_ID, &arg, sizeof(arg), kTimeoutMs) !=
                          MINI_OK);

                arg = vfs_adc_arg{};
                arg.channel_id = 0xFFFFu;
                check("ADC: unknown channel id rejected",
                      device_ioctl(dev, ADC_CMD_READ_VALUE, &arg, sizeof(arg), kTimeoutMs) !=
                          MINI_OK);
            });
            check("ADC: open for negative tests", opened);
        }

        void can_negative()
        {
            const bool opened = with_open_device("can1_client", [](struct device* dev) {
                struct can_frame frame{};
                check("CAN: short frame write rejected",
                      device_write(dev, &frame, sizeof(frame) - 1u, kTimeoutMs) != MINI_OK);
                check("CAN: NULL frame write rejected",
                      device_write(dev, nullptr, sizeof(frame), kTimeoutMs) != MINI_OK);
            });
            check("CAN: open for negative tests", opened);
        }

        void dac_negative()
        {
            const bool opened = with_open_device("dac0", [](struct device* dev) {
                vfs_dac_arg arg{};
                arg.data = nullptr;
                arg.len  = 4u;
                check("DAC: NULL DMA data rejected",
                      device_ioctl(dev, DAC_CMD_DMA_WRITE_BUFFER, &arg, sizeof(arg), kTimeoutMs) !=
                          MINI_OK);
            });
            check("DAC: open for negative tests", opened);
        }

        void tim_negative()
        {
            const bool opened = with_open_device("tim2", [](struct device* dev) {
                vfs_tim_arg arg{};
                arg.channel = 4u; // 实现只接受 0..3
                arg.arr     = 100u;
                arg.ccr     = 50u;
                check("TIM: out-of-range PWM channel rejected",
                      device_ioctl(dev, TIM_CMD_PWM_UPDATE, &arg, sizeof(arg), kTimeoutMs) !=
                          MINI_OK);
            });
            check("TIM: open for negative tests", opened);
        }

        void iwdg_negative()
        {
            const bool opened = with_open_device("iwdg0", [](struct device* dev) {
                iwdg_timeout_arg arg{};
                arg.timeout_ms = 0u;
                check("IWDG: zero timeout rejected",
                      device_ioctl(dev, IWDG_CMD_SET_TIMEOUT, &arg, sizeof(arg), kTimeoutMs) !=
                          MINI_OK);
            });
            check("IWDG: open for negative tests", opened);
        }

        void rtc_negative()
        {
            const bool opened = with_open_device("rtc0", [](struct device* dev) {
                rtc_time_arg arg{};
                arg.time.year    = 2026u;
                arg.time.month   = 13u; // 非法月份
                arg.time.day     = 1u;
                arg.time.hour    = 0u;
                arg.time.minute  = 0u;
                arg.time.second  = 0u;
                arg.time.weekday = 1u;
                check("RTC: month 13 rejected",
                      device_ioctl(dev, RTC_CMD_SET_TIME, &arg, sizeof(arg), kTimeoutMs) != MINI_OK);
            });
            check("RTC: open for negative tests", opened);
        }
    };

    TestCase& phase20_disproof_case() noexcept
    {
        static Phase20DisproofCase s_case;
        return s_case;
    }
} // namespace test
