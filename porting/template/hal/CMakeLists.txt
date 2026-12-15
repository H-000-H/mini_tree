# 板级 HAL 强覆盖 — 复制到 <proj>/hal/CMakeLists.txt
# 必须 OBJECT 库: 强符号无条件参与链接, 才能覆盖 libmini_tree.a 里的 MINI_WEAK 桩。
# 用不到的外设直接删掉对应 hal_*.c, glob 会自动跟着变。
# arch_tick_port.c 不在 glob 里: 默认 SysTick / chosen scheduler-tim 已够用,
# 需要自定义节拍源时再手动加进下面的列表。

file(GLOB HAL_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/hal_*.c")

add_library(board_hal OBJECT ${HAL_SRCS})
target_link_libraries(board_hal PRIVATE mini_tree_usage)
add_dependencies(board_hal mini_tree_gen)
