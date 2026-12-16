# SPDX-License-Identifier: Apache-2.0
# STM32F407ZGT6 板级注入脚本 — 参考 mini_tree/porting/template/board/board_port.cmake
#
# dtsi / dt-bindings 由 mini-tree 按 board.dts 所在目录自动推断 (board/dtsi、board/dt-bindings)。
#
# 如需切换 RTOS 或第三方库，在此追加本地路径:
#   mini_tree_register(LIB freertos "/path/to/FreeRTOS-Kernel")
#   mini_tree_register(LIB rtthread "/path/to/rt-thread-nano")
#   mini_tree_register(LIB tinyusb  "/path/to/tinyusb")   # 开启 CONFIG_USB 时必需

mini_tree_register(
    DTS "${CMAKE_CURRENT_LIST_DIR}/dts/board.dts"
    VENDOR_INC_DIRS
        "${CMAKE_CURRENT_LIST_DIR}/../Drivers/CMSIS/Device/ST/STM32F4xx/Include"
        "${CMAKE_CURRENT_LIST_DIR}/../Drivers/CMSIS/Include"
        "${CMAKE_CURRENT_LIST_DIR}/../Drivers/STM32F4xx_HAL_Driver/Inc"
    VENDOR_DEFINES
        STM32F407xx
        USE_FULL_LL_DRIVER
)
