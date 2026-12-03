/**
 * @file vfs-periph-case.cc
 * @brief Phase 09: 经 VFS 统一 open / ioctl / read / write / close 验证各外设总线
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "vfs-periph-case.hh"
#include "device.h"
#include "vfs-adc.h"
#include "vfs-can.h"
#include "vfs-dac.h"
#include "vfs-spi.h"
#include "vfs-tim.h"

#include <cstdio>
#include <cstring>

namespace
{
    constexpr std::uint32_t kTimeoutMs = 20u;
}

namespace test
{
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
        }

    private:
        void adc()
        {
            struct device* dev = device_find_by_label("adc0");
            vfs_adc_arg    arg{};

            check("ADC: found", dev != nullptr);
            check("ADC: open", device_open(dev, nullptr) == MINI_OK);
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
            struct device* dev = device_find_by_label("dac0");
            vfs_dac_arg    arg{};

            check("DAC: found", dev != nullptr);
            check("DAC: open", device_open(dev, nullptr) == MINI_OK);

            arg.value = 2048u;
            check("DAC: write value",
                  device_ioctl(dev, DAC_CMD_WRITE_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);

            arg.value = 0u;
            check("DAC: readback value",
                  device_ioctl(dev, DAC_CMD_GET_VALUE, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check_eq("DAC: value=2048", static_cast<std::uint32_t>(arg.value), 2048u);
            check("DAC: start output",
                  device_ioctl(dev, DAC_CMD_START, &arg, sizeof(arg), kTimeoutMs) == MINI_OK);
            check("DAC: close", device_close(dev) == MINI_OK);
        }

        void tim()
        {
            struct device* dev = device_find_by_label("tim2");
            vfs_tim_arg    arg{};

            check("TIM: found", dev != nullptr);
            check("TIM: open", device_open(dev, nullptr) == MINI_OK);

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
            struct device*   dev = device_find_by_label("spi4_client");
            spi_transfer_arg arg{};
            std::uint8_t     tx[4] = { 0x11u, 0x22u, 0x33u, 0x44u };
            std::uint8_t     rx[4] = {};

            check("SPI: found", dev != nullptr);
            check("SPI: open", device_open(dev, nullptr) == MINI_OK);
            /* 前面阶段改过 SPI4 的帧格式、也把它关过；关掉重开一次，让 VFS 按自己的
             * 配置把硬件重新建一遍，不吃前序阶段留下的现场 */
            check("SPI: reopen resets format",
                  (device_close(dev) == MINI_OK) && (device_open(dev, nullptr) == MINI_OK));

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
            struct device* dev   = device_find_by_label("i2c1_client");
            std::uint8_t   tx[4] = { 0xA1u, 0xB2u, 0xC3u, 0xD4u };
            std::uint8_t   rx[4] = {};

            check("I2C: found", dev != nullptr);
            check("I2C: open", device_open(dev, nullptr) == MINI_OK);
            check("I2C: write 4B", device_write(dev, tx, sizeof(tx), kTimeoutMs) == MINI_OK);
            check("I2C: read 4B", device_read(dev, rx, sizeof(rx), kTimeoutMs) == MINI_OK);
            check("I2C: echo match", std::memcmp(tx, rx, sizeof(tx)) == 0);
            check("I2C: close", device_close(dev) == MINI_OK);
        }

        void can()
        {
            struct device*   dev = device_find_by_label("can1_client");
            can_transfer_arg arg{};

            check("CAN: found", dev != nullptr);
            check("CAN: open", device_open(dev, nullptr) == MINI_OK);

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
    };

    TestCase& vfs_periph_case() noexcept
    {
        static VfsPeriphCase s_case;
        return s_case;
    }
} // namespace test
