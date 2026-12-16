# 新项目根 CMakeLists.txt — 复制到 <proj>/CMakeLists.txt
cmake_minimum_required(VERSION 3.22)
project(my_board LANGUAGES C CXX ASM)

# mini-tree 源码目录 (支持 -DMINI_TREE_DIR=...、环境变量 MINI_TREE_DIR 或工程内 lib/mini-tree)
if(NOT DEFINED MINI_TREE_DIR OR NOT EXISTS "${MINI_TREE_DIR}/CMakeLists.txt")
    if(DEFINED ENV{MINI_TREE_DIR} AND EXISTS "$ENV{MINI_TREE_DIR}/CMakeLists.txt")
        set(MINI_TREE_DIR "$ENV{MINI_TREE_DIR}" CACHE PATH "mini-tree 源码目录" FORCE)
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree/CMakeLists.txt")
        set(MINI_TREE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree" CACHE PATH "mini-tree 源码目录" FORCE)
    elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini_tree/CMakeLists.txt")
        set(MINI_TREE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini_tree" CACHE PATH "mini-tree 源码目录" FORCE)
    endif()
endif()
if(NOT EXISTS "${MINI_TREE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "找不到 mini-tree: 请通过 -DMINI_TREE_DIR=<路径> 或环境变量 MINI_TREE_DIR 指定")
endif()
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
