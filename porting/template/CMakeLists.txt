# 新项目根 CMakeLists.txt — 复制到 <proj>/CMakeLists.txt
cmake_minimum_required(VERSION 3.22)
project(my_board LANGUAGES C CXX ASM)

# mini-tree 源码目录 (可用 -DMINI_TREE_DIR=... 覆盖)
set(MINI_TREE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree" CACHE PATH "")
set(MINI_TREE_BOARD_PORT "${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake")
set(KCONFIG_DOT "${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config")

# 板级 DTS / Kconfig 必须在 add_subdirectory 之前注入
add_subdirectory("${MINI_TREE_DIR}" mini_tree)
add_subdirectory(hal)

add_executable(${PROJECT_NAME}
    User/main.c
    User/it_template.c
    # Startup/startup_xxx.S    芯片启动文件
    # board/linker/xxx.ld      链接脚本 (走 target_link_options 传入 -T)
)

target_link_libraries(${PROJECT_NAME} PRIVATE mini_tree board_hal)
