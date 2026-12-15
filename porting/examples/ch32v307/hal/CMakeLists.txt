set(CH32_HAL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

# -----------------------------------------------------------------------------
# 1. WCH 标准外设库 (仅收录当前平台代码与 HAL 实现依赖的外设模块)
# -----------------------------------------------------------------------------
add_library(ch32_periph STATIC
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_gpio.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_rcc.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_usart.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_spi.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_i2c.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_tim.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_adc.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_dac.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_dma.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_exti.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_misc.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_flash.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_dbgmcu.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_opa.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_crc.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_iwdg.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_wwdg.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_rng.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_rtc.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_bkp.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_pwr.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_can.c"
        "${CH32_HAL_ROOT}/Peripheral/src/ch32v30x_eth.c"
)
target_include_directories(ch32_periph PUBLIC
        "${CH32_HAL_ROOT}/Peripheral/inc"
        "${CH32_HAL_ROOT}/Core"
        "${CH32_HAL_ROOT}/Debug"
        "${CH32_HAL_ROOT}/User"
)

file(GLOB CH32_HAL_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/hal_*.c")

if(CH32_HAL_SRCS)
    add_library(ch32_hal OBJECT ${CH32_HAL_SRCS})

    # mini_tree_usage 是 mini-tree 导出的公共接口镜像 (include dirs + CONFIG_* 宏)
    target_link_libraries(ch32_hal PRIVATE mini_tree_usage ch32_periph)

    # 架构编译选项 
    target_compile_options(ch32_hal PRIVATE
            -march=rv32imac_zicsr
            -mabi=ilp32
            -mcmodel=medany
            -msmall-data-limit=8
            -mno-save-restore
            -Wall
            -Wextra
            -Wno-unused-parameter
    )
    add_dependencies(ch32_hal mini_tree_gen)
else()
    message(STATUS "hal/: 尚未提供 hal_*.c, 平台调用落到 mini_tree 弱符号空桩")
endif()
