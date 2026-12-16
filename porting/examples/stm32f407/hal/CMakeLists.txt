# SPDX-License-Identifier: Apache-2.0
# STM32F407ZGT6 板级 HAL 强覆盖 (参考 mini_tree/porting/template/hal/CMakeLists.txt)
#
# 专题 A.2 规则:
#   board_hal 必须为 OBJECT 库, 确保所有 hal_*.c 强符号无条件参与链接,
#   覆盖 libmini_tree.a 中的 MINI_WEAK 弱桩实现。

file(GLOB HAL_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/hal_*.c")

add_library(board_hal OBJECT ${HAL_SRCS})
target_include_directories(board_hal PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(board_hal PRIVATE mini_tree_usage stm32_platform)
add_dependencies(board_hal mini_tree_gen)
