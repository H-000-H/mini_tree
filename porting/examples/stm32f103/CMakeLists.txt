# STM32F103C8T6 mini-tree 工程根 CMakeLists.txt
# 参考 mini_tree/porting/PORTING_GUIDE.md 与 porting/template/CMakeLists.txt

cmake_minimum_required(VERSION 3.22)

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/gcc-arm-none-eabi.cmake"
        CACHE FILEPATH "ARM Cortex-M3 交叉编译工具链")
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "构建类型: Debug / Release")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

project(f103c8t6 VERSION 1.0.0 LANGUAGES C CXX ASM)

# -----------------------------------------------------------------------------
# 1. 接入 mini-tree (板级 DTS / Kconfig 必须在 add_subdirectory 之前注入)
# -----------------------------------------------------------------------------
set(MINI_TREE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../lib/mini_tree"
    CACHE PATH "mini-tree 源码目录")
if(NOT EXISTS "${MINI_TREE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "找不到 mini-tree: ${MINI_TREE_DIR} (可用 -DMINI_TREE_DIR=<路径> 覆盖)")
endif()

set(MINI_TREE_BOARD_PORT "${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake"
    CACHE FILEPATH "mini-tree 板级注入脚本")
set(KCONFIG_DOT "${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config"
    CACHE FILEPATH "mini-tree Kconfig 配置文件")

add_subdirectory("${MINI_TREE_DIR}" "${CMAKE_BINARY_DIR}/_mini_tree")

# 专题 A.1 非静默加固: 断言 DTS 节点确实进入生成物 (防 -I 静默吞节点)
set(_board_nodes_h "${CMAKE_BINARY_DIR}/generated/board/mini_tree/board_nodes.h")
if(EXISTS "${_board_nodes_h}")
    file(READ "${_board_nodes_h}" _nodes_h)
    if(_nodes_h MATCHES "DEV_ID_COUNT[ \t]*=?[ \t]*([0-9]+)")
        if(CMAKE_MATCH_1 LESS 2)
            message(FATAL_ERROR
                "DTS 节点未进入生成物 (DEV_ID_COUNT=${CMAKE_MATCH_1}): "
                "检查 .dtsi 是否被放进 -I / VENDOR_INC_DIRS；SoC 节点应内联进 board.dts 或用 /include/ 引入。")
        endif()
    endif()
endif()

# -----------------------------------------------------------------------------
# 2. 平台外设库 (LL 主体 + CAN/USB 最小 HAL) 与板级 HAL 强覆盖 (OBJECT 库)
# -----------------------------------------------------------------------------
add_subdirectory(hal)

# 专题 A.2 非静默加固: 断言 board_hal 必须为 OBJECT 库 (防 STATIC 库导致弱桩胜出)
get_target_property(_hal_type board_hal TYPE)
if(NOT _hal_type STREQUAL "OBJECT_LIBRARY")
    message(FATAL_ERROR
        "board_hal 必须是 OBJECT 库 (当前 ${_hal_type}): "
        "STATIC 库里的强符号不会被链接，MINI_WEAK 弱桩会胜出导致硬件无反应。")
endif()

# -----------------------------------------------------------------------------
# 3. 固件可执行目标
# -----------------------------------------------------------------------------
set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/STM32F103xx_FLASH.ld")

add_executable(${PROJECT_NAME}
    Core/Src/main.c
    Core/Src/stm32f1xx_it.c
    Core/Src/syscalls.c
    Core/Src/sysmem.c
    startup_stm32f103xb.s
)

# 兼容 Cube/GCC 下 C++ 误带 ob 隐式链接
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

target_link_libraries(${PROJECT_NAME} PRIVATE
    mini_tree
    board_hal
    stm32f1_periph
    m
)

target_link_options(${PROJECT_NAME} PRIVATE
    -T "${LINKER_SCRIPT}"
    --specs=nano.specs
    -Wl,-Map=${PROJECT_NAME}.map,--gc-sections,--print-memory-usage
)

set_target_properties(${PROJECT_NAME} PROPERTIES
    SUFFIX ".elf"
    LINK_DEPENDS "${LINKER_SCRIPT}"
    ADDITIONAL_CLEAN_FILES "${PROJECT_NAME}.map"
)

# -----------------------------------------------------------------------------
# 4. 固件产物: bin / hex / 体积报告
# -----------------------------------------------------------------------------
if(CMAKE_OBJCOPY)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        WORKING_DIRECTORY $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${PROJECT_NAME}> ${PROJECT_NAME}.bin
        COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:${PROJECT_NAME}> ${PROJECT_NAME}.hex
        COMMENT "Generate ${PROJECT_NAME}.bin & ${PROJECT_NAME}.hex"
        VERBATIM
    )
endif()

if(CMAKE_SIZE)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        WORKING_DIRECTORY $<TARGET_FILE_DIR:${PROJECT_NAME}>
        COMMAND ${CMAKE_SIZE} --format=berkeley $<TARGET_FILE_NAME:${PROJECT_NAME}>
        COMMENT "STM32F103C8T6 Firmware Memory Usage"
        VERBATIM
    )
endif()
