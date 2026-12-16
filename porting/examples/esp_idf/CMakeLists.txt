# 全系列 ESP 统一 HAL 强实现组件 — 对接 ESP-IDF v6.1 官方驱动库
#
# 覆盖 ESP-IDF 全系列 13 款 MCU:
#   esp32 / esp32s2 / esp32s3 / esp32c2 / esp32c3 / esp32c5 /
#   esp32c6 / esp32c61 / esp32h2 / esp32h21 / esp32h4 / esp32p4 / esp32s31
#
# 所有模块均按 <soc/soc_caps.h> 条件编译: 芯片支持的硬件走官方 IDF 驱动,
# 芯片未配备的外设返回 MINI_ERR_NOTSUPP, 保证全屏蔽策略下任意芯片零链接缺失。

idf_build_get_property(_esp_target IDF_TARGET)

set(_esp_hal_reqs
    mini_tree
    freertos
    esp_driver_gpio
    esp_driver_uart
    esp_driver_spi
    esp_driver_i2c
    esp_driver_ledc
    esp_driver_gptimer
    esp_adc
    spi_flash
    esp_timer
    esp_system
    esp_hw_support
    esp_rom
)

if(_esp_target MATCHES "^(esp32|esp32s2)$")
    list(APPEND _esp_hal_reqs esp_driver_dac)
endif()

if(_esp_target MATCHES "^(esp32|esp32p4|esp32s31)$")
    list(APPEND _esp_hal_reqs esp_eth)
endif()

if(NOT _esp_target STREQUAL "esp32c2")
    list(APPEND _esp_hal_reqs esp_driver_i2s)
endif()

if(NOT _esp_target MATCHES "^(esp32c2|esp32c61)$")
    list(APPEND _esp_hal_reqs esp_driver_twai)
endif()

if(NOT _esp_target MATCHES "^(esp32c2|esp32c3|esp32c61)$")
    list(APPEND _esp_hal_reqs esp_driver_pcnt)
endif()

idf_component_register(
    WHOLE_ARCHIVE
    SRCS
        "src/hal_adc_esp.c"
        "src/hal_amp_esp.c"
        "src/hal_can_esp.c"
        "src/hal_crc_esp.c"
        "src/hal_dac_esp.c"
        "src/hal_eth_esp.c"
        "src/hal_flash_esp.c"
        "src/hal_gpio_esp.c"
        "src/hal_i2c_esp.c"
        "src/hal_i2s_esp.c"
        "src/hal_iwdg_esp.c"
        "src/hal_platform_safety_esp.c"
        "src/hal_rng_esp.c"
        "src/hal_rtc_esp.c"
        "src/hal_spi_esp.c"
        "src/hal_tim_esp.c"
        "src/hal_uart_esp.c"
        "src/hal_usb_esp.c"
        "src/hal_wwdg_esp.c"
    PRIV_INCLUDE_DIRS
        "${CMAKE_BINARY_DIR}/generated/board/mini_tree"
    REQUIRES
        ${_esp_hal_reqs}
)
