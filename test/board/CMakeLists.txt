# ==============================================================================
# board_component — STM32H743 (Renode) 板级启动、向量表与全量强符号 HAL 实现
# ==============================================================================
# 使用 OBJECT 库以便将全部强符号 (Reset_Handler / g_vectors / hal_*_stm32h7)
# 直接并入可执行文件，确保 100% 覆盖 mini_tree 静态库内的 weak HAL 桩函数。
# ==============================================================================

set(BOARD_COMPONENT_NAME board_component)

set(BOARD_COMPONENT_SRC
    ${CMAKE_CURRENT_SOURCE_DIR}/src/board.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_gpio_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_uart_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_spi_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_i2c_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_adc_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_dac_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_tim_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_can_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_iwdg_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_rtc_stm32h7.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_eth_stm32h7.c
)

set(BOARD_COMPONENT_INC
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)

set(BOARD_COMPONENT_HEADS
    ${CMAKE_CURRENT_SOURCE_DIR}/inc/board.h
)

add_library(${BOARD_COMPONENT_NAME} OBJECT
    ${BOARD_COMPONENT_SRC}
    ${BOARD_COMPONENT_HEADS}
)

target_include_directories(${BOARD_COMPONENT_NAME} PUBLIC
    ${BOARD_COMPONENT_INC}
    ${MINI_TREE_INCLUDE_DIRS}
)
