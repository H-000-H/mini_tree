# =============================================================================
# 新项目 HAL 强覆盖模板 — 复制到 <proj>/hal/CMakeLists.txt
#   必须使用 OBJECT 库, 保证强符号无条件参与链接覆盖 libmini_tree.a 中的 MINI_WEAK 桩。
# =============================================================================

file(GLOB BOARD_HAL_SRCS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/hal_*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/arch_tick_port.c"
)

if(BOARD_HAL_SRCS)
    add_library(board_hal OBJECT ${BOARD_HAL_SRCS})
    target_link_libraries(board_hal PRIVATE mini_tree_usage)
    add_dependencies(board_hal mini_tree_gen)
endif()
