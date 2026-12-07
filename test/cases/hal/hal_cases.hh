#ifndef TEST_CASES_HAL_CASES_HH
#define TEST_CASES_HAL_CASES_HH
/**
 * @file hal_cases.hh
 * @brief HAL 层测试用例工厂声明：平台冒烟及 GPIO/UART/SPI/ADC/FDCAN/I2C
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "test-case.hh"

namespace test
{
    TestCase& hal_smoke_case() noexcept;
    TestCase& hal_gpio_case() noexcept;
    TestCase& hal_uart_case() noexcept;
    TestCase& hal_spi_case() noexcept;
    TestCase& hal_adc_case() noexcept;
    TestCase& hal_can_case() noexcept;
    TestCase& hal_i2c_case() noexcept;
}

#endif /* TEST_CASES_HAL_CASES_HH */
