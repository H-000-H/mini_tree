# =============================================================================
# 新项目根 CMakeLists.txt 接入模板 — 参考复制到 <proj>/CMakeLists.txt
# =============================================================================
cmake_minimum_required(VERSION 3.22)
project(my_board LANGUAGES C CXX ASM)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# 1. 板级工程源码 (启动文件、中断入口、main、厂商库)
add_executable(${PROJECT_NAME}
    User/main.c
    User/it_template.c
    # Startup/startup_xxx.S
)

# 2. 注入板级 DTS 与 Kconfig 后引入 mini-tree
set(MINI_TREE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/path/to/mini-tree" CACHE PATH "mini-tree 源码目录")
set(MINI_TREE_BOARD_PORT "${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake" CACHE FILEPATH "")
set(KCONFIG_DOT "${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config" CACHE FILEPATH "")

add_subdirectory("${MINI_TREE_DIR}" "${CMAKE_BINARY_DIR}/_mini_tree")

# 3. 板级 HAL 强覆盖 (OBJECT 库)
add_subdirectory(hal)

# 4. 链接顺序: 应用 + mini_tree + board_hal (OBJECT 库)
target_link_libraries(${PROJECT_NAME}
    PRIVATE
    mini_tree
    board_hal
)
