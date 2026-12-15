# SPDX-License-Identifier: Apache-2.0
# 板级注入 — 复制到 <proj>/board/board_port.cmake
# dtsi / dt-bindings 由 mini-tree 按 board.dts 所在目录自动推断 (board/dtsi、board/dt-bindings),
# 只有放在别处时才需要显式 DTSI / BINDINGS_DIR。
# 用 RTOS 或第三方库时在此追加 (全部本地路径, 不联网):
#   mini_tree_register(LIB freertos "/path/to/FreeRTOS-Kernel")
#   mini_tree_register(LIB tinyusb  "/path/to/tinyusb")   # 开启 CONFIG_USB 时必需

mini_tree_register(DTS "${CMAKE_CURRENT_LIST_DIR}/dts/board.dts")
