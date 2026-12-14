# SPDX-License-Identifier: Apache-2.0
# 新项目板级注入模板 — 复制到 <proj>/board/board_port.cmake

get_filename_component(_BOARD_DIR "${CMAKE_SOURCE_DIR}/board" ABSOLUTE)

mini_tree_register(
    DTS "${_BOARD_DIR}/dts/board.dts")

if(IS_DIRECTORY "${_BOARD_DIR}/dtsi")
    mini_tree_register(DTSI "${_BOARD_DIR}/dtsi")
endif()
