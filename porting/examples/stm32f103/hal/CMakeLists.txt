# STM32F103C8T6 平台驱动库与 mini-tree HAL 强覆盖 — 参考 mini_tree/porting/template/hal/CMakeLists.txt
#
# 驱动策略:
#   - 除 CAN / USB 仅有 ST HAL 外，其余外设全部使用 STM32F1 LL 库。
#   - board_hal 必须是 OBJECT 库: 强符号无条件参与链接，才能覆盖 libmini_tree.a 里的 MINI_WEAK 桩
#     (参见 mini_tree/porting/PORTING_GUIDE.md 专题 A.2)。
#   - 用不到的外设直接删掉对应 hal_*.c，glob 会自动跟随；默认使用 Cortex-M3 SysTick，不编 arch_tick_port.c。

set(F103_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(F103_DRV_SRC "${F103_ROOT}/Drivers/STM32F1xx_HAL_Driver/Src")

# -----------------------------------------------------------------------------
# 1. STM32F103 外设库 (LL 主体 + CAN/USB 所需最小 HAL 子集)
# -----------------------------------------------------------------------------
add_library(stm32f1_periph STATIC
    # CMSIS 系统时钟变量与初始化
    "${F103_ROOT}/Core/Src/system_stm32f1xx.c"

    # LL 驱动 (IWDG / WWDG 为纯头文件实现，无 .c)
    "${F103_DRV_SRC}/stm32f1xx_ll_rcc.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_utils.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_pwr.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_gpio.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_exti.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_dma.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_usart.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_spi.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_i2c.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_tim.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_adc.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_rtc.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_crc.c"

    # CAN / USB 仅有 HAL 驱动，附带其依赖的最小 HAL 基础 (hal / cortex / ll_usb)
    "${F103_DRV_SRC}/stm32f1xx_hal.c"
    "${F103_DRV_SRC}/stm32f1xx_hal_cortex.c"
    "${F103_DRV_SRC}/stm32f1xx_hal_can.c"
    "${F103_DRV_SRC}/stm32f1xx_hal_pcd.c"
    "${F103_DRV_SRC}/stm32f1xx_hal_pcd_ex.c"
    "${F103_DRV_SRC}/stm32f1xx_ll_usb.c"
)

target_include_directories(stm32f1_periph PUBLIC
    "${F103_ROOT}/Core/Inc"
)

target_include_directories(stm32f1_periph SYSTEM PUBLIC
    "${F103_ROOT}/Drivers/STM32F1xx_HAL_Driver/Inc"
    "${F103_ROOT}/Drivers/STM32F1xx_HAL_Driver/Inc/Legacy"
    "${F103_ROOT}/Drivers/CMSIS/Device/ST/STM32F1xx/Include"
    "${F103_ROOT}/Drivers/CMSIS/Include"
)

target_compile_definitions(stm32f1_periph PUBLIC
    USE_FULL_LL_DRIVER
    USE_HAL_DRIVER
    STM32F103xB
    $<$<CONFIG:Debug>:DEBUG>
)

target_compile_options(stm32f1_periph PRIVATE
    -Wno-unused-parameter
)

# -----------------------------------------------------------------------------
# 2. 板级 HAL 强覆盖 (必须 OBJECT 库!)
# -----------------------------------------------------------------------------
file(GLOB HAL_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/hal_*.c")

add_library(board_hal OBJECT ${HAL_SRCS})
target_link_libraries(board_hal PRIVATE mini_tree_usage stm32f1_periph)
add_dependencies(board_hal mini_tree_gen)
