cmake_minimum_required(VERSION 3.22)
enable_language(C CXX ASM)

# ============================================================
# cmake/stm32 — STM32F407 平台驱动库 (LL 主体 + 最小 HAL + startup + 应用入口)
# 原则: 有 LL 一律用 LL，仅对无 LL 的外设 (CAN) 及既有 OTA Flash 后端保留最小 ST HAL。
# ============================================================

get_filename_component(STM32_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

set(STM32_DEFINES
    USE_FULL_LL_DRIVER
    USE_HAL_DRIVER
    STM32F407xx
    $<$<CONFIG:Debug>:DEBUG>
)

set(STM32_APP_INCLUDE_DIRS
    "${STM32_ROOT}/main"
    "${STM32_ROOT}/app"
    "${STM32_ROOT}/app/stm-unique"
    "${STM32_ROOT}/app/led"
    "${STM32_ROOT}/app/ota"
    "${STM32_ROOT}/app/communicate"
    "${STM32_ROOT}/app/communicate/base"
    "${STM32_ROOT}/app/communicate/uart"
    "${STM32_ROOT}/app/cmd"
    "${STM32_ROOT}/app/cmd/uart"
    "${STM32_ROOT}/app/button"
    "${STM32_ROOT}/app/button/button_base"
    "${STM32_ROOT}/app/ui/main"
)

set(STM32_VENDOR_INCLUDE_DIRS
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Inc"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Inc/Legacy"
    "${STM32_ROOT}/Drivers/CMSIS/Device/ST/STM32F4xx/Include"
    "${STM32_ROOT}/Drivers/CMSIS/Include"
)

if(BOOT_BUILD)
    set(STM32_APP_SRCS
        "${STM32_ROOT}/main/main_boot.cc"
        "${STM32_ROOT}/main/main_common.cc"
        "${STM32_ROOT}/startup_stm32f407xx.s"
    )
else()
    set(STM32_APP_SRCS
        "${STM32_ROOT}/main/main_app.cc"
        "${STM32_ROOT}/main/main_common.cc"
        "${STM32_ROOT}/startup_stm32f407xx.s"
        "${STM32_ROOT}/app/led/app_led.cc"
        "${STM32_ROOT}/app/communicate/base/app_communicate_base.cc"
        "${STM32_ROOT}/app/communicate/uart/app_uart_recv.cc"
    )
    if(UI_LVGL)
        list(APPEND STM32_APP_SRCS "${STM32_ROOT}/app/ui/main/ui_task.cc")
    endif()
endif()

# LL 外设驱动 (主体) + 最小 ST HAL (仅 HAL 基础 + CAN + ota-stm32f4 用的 Flash HAL)
set(STM32_Drivers_Src
    # ---- LL 驱动 (优先全部用 LL) ----
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_adc.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_dac.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_dma.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_exti.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_gpio.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_i2c.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_rcc.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_rtc.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_spi.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_tim.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_usart.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_ll_utils.c"
    # ---- 最小 ST HAL (无 LL 的 CAN + HAL 基础 + ota-stm32f4 兼容) ----
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_cortex.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_can.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_flash.c"
    "${STM32_ROOT}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_flash_ex.c"
)

add_library(STM32_Drivers STATIC ${STM32_Drivers_Src})
target_include_directories(STM32_Drivers PUBLIC ${STM32_APP_INCLUDE_DIRS})
target_include_directories(STM32_Drivers SYSTEM PUBLIC ${STM32_VENDOR_INCLUDE_DIRS})
target_compile_definitions(STM32_Drivers PUBLIC ${STM32_DEFINES})

add_library(stm32_platform ALIAS STM32_Drivers)

if(NOT TARGET "${CMAKE_PROJECT_NAME}")
    add_executable(${CMAKE_PROJECT_NAME})
endif()

target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${STM32_APP_SRCS})
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE STM32_Drivers)

set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES
    ADDITIONAL_CLEAN_FILES "${CMAKE_PROJECT_NAME}.map"
)
