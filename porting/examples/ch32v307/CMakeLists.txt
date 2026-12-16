cmake_minimum_required(VERSION 3.22)
if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/riscv32-wch-elf-ch32v307.cmake"
            CACHE FILEPATH "RISC-V WCH 交叉工具链配置")
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "构建类型: Debug / Release")
endif()

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

project(CH32V307VCT VERSION 1.0.0 LANGUAGES C CXX ASM)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CH307_NODE_SRCS
        # Core 硬件支持
        "${CMAKE_CURRENT_SOURCE_DIR}/Core/core_riscv.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/User/system_ch32v30x.c"

        # Debug 辅助 (printf 重定向到 USART1)
        "${CMAKE_CURRENT_SOURCE_DIR}/Debug/debug.c"

        # User 硬件中断
        "${CMAKE_CURRENT_SOURCE_DIR}/User/ch32v30x_it.c"

        # 启动汇编文件 (CH32V307 大容量型号使用 D8C)
        "${CMAKE_CURRENT_SOURCE_DIR}/Startup/startup_ch32v30x_D8C.S"

        # 应用入口
        "${CMAKE_CURRENT_SOURCE_DIR}/User/main.c"
)

set(CH307_NODE_HDR_DIRS
        "${CMAKE_CURRENT_SOURCE_DIR}/Peripheral/inc"
        "${CMAKE_CURRENT_SOURCE_DIR}/Core"
        "${CMAKE_CURRENT_SOURCE_DIR}/Debug"
        "${CMAKE_CURRENT_SOURCE_DIR}/User"
)

set(LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/Ld/Link.ld")

add_executable(${PROJECT_NAME} ${CH307_NODE_SRCS})
target_include_directories(${PROJECT_NAME} PRIVATE ${CH307_NODE_HDR_DIRS})


# 自动探测 mini-tree 源码目录: 优先 -DMINI_TREE_DIR / 环境变量 MINI_TREE_DIR,
# 其次工程内 lib/mini-tree 或当前仓库根目录 (../../..)
if(NOT DEFINED MINI_TREE_DIR OR NOT EXISTS "${MINI_TREE_DIR}/CMakeLists.txt")
    if(DEFINED ENV{MINI_TREE_DIR} AND EXISTS "$ENV{MINI_TREE_DIR}/CMakeLists.txt")
        set(MINI_TREE_DIR "$ENV{MINI_TREE_DIR}" CACHE PATH "mini-tree 源码目录" FORCE)
    else()
        foreach(_mt_cand
            "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree"
            "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini_tree"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
            if(EXISTS "${_mt_cand}/CMakeLists.txt")
                get_filename_component(_mt_abs "${_mt_cand}" ABSOLUTE)
                set(MINI_TREE_DIR "${_mt_abs}" CACHE PATH "mini-tree 源码目录" FORCE)
                break()
            endif()
        endforeach()
    endif()
endif()
if(NOT EXISTS "${MINI_TREE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "找不到 mini-tree: 请通过 -DMINI_TREE_DIR=<路径> 或环境变量 MINI_TREE_DIR 指定")
endif()

# 板级注入: 注册 DTS, 由 mini_tree/CMakeLists.txt 在 mini_tree_collect() 前 include
set(MINI_TREE_BOARD_PORT "${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake"
        CACHE FILEPATH "mini-tree 板级注入文件")

# Kconfig 配置: 平台 = RISC-V
set(KCONFIG_DOT "${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config"
        CACHE FILEPATH "mini-tree Kconfig 配置")

add_subdirectory("${MINI_TREE_DIR}" "${CMAKE_BINARY_DIR}/_mini_tree")

# -----------------------------------------------------------------------------
# 平台层: WCH 标准外设库 + mini_tree HAL 强符号覆盖
# -----------------------------------------------------------------------------
add_subdirectory(hal)

# -----------------------------------------------------------------------------
# 应用层 (C++ 组件库): 依赖 mini_tree, ABI 参数在下方统一注入
# -----------------------------------------------------------------------------
add_subdirectory(app)

target_link_libraries(${PROJECT_NAME}
        PRIVATE
        mini_tree
        app
        nosys
)
if(TARGET ch32_hal)
    target_link_libraries(${PROJECT_NAME} PRIVATE ch32_hal)
endif()
if(TARGET ch32_periph)
    target_link_libraries(${PROJECT_NAME} PRIVATE ch32_periph)
endif()

# -----------------------------------------------------------------------------
# 统一 ABI / 编译参数 (应用、mini-tree、外设库三处必须一致)
# -----------------------------------------------------------------------------
set(CH307_ARCH_OPTS
        -march=rv32imac_zicsr
        -mabi=ilp32
        -mcmodel=medany
        -msmall-data-limit=8
        -mno-save-restore
)

set(GLOBAL_WARN_OPTS
        -Wall
        -Wextra
        -Wno-unused-parameter
        -Wno-unused-variable
)

set(CH307_BUILD_OPTS
        -ffunction-sections
        -fdata-sections
        $<$<CONFIG:Debug>:-Og>
        $<$<CONFIG:Debug>:-ggdb3>
        $<$<CONFIG:Release>:-Os>
        $<$<CONFIG:Release>:-DNDEBUG>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
)

set(CH307_COMPILE_OPTIONS
        ${CH307_ARCH_OPTS}
        ${GLOBAL_WARN_OPTS}
        ${CH307_BUILD_OPTS}
)

target_compile_options(${PROJECT_NAME} PRIVATE ${CH307_COMPILE_OPTIONS})
target_compile_options(mini_tree PRIVATE ${CH307_COMPILE_OPTIONS})
if(TARGET app)
    target_compile_options(app PRIVATE ${CH307_COMPILE_OPTIONS})
endif()
if(TARGET freertos_kernel)
    target_compile_options(freertos_kernel PRIVATE ${CH307_COMPILE_OPTIONS})
endif()
if(TARGET ch32_periph)
    target_compile_options(ch32_periph PRIVATE ${CH307_COMPILE_OPTIONS})
endif()

# CH32V307 (rv32imac) 只有 32 位 lr.w/sc.w, 没有 1/2 字节 CAS;
# WCH 工具链不带 libatomic (__atomic_compare_exchange_1), 窄类型原子
# 改走 arch/riscv 的 arch_irq_save/restore 临界区实现。
target_compile_definitions(mini_tree PUBLIC MINI_ATOMIC_SOFT_NARROW=1)

# -----------------------------------------------------------------------------
# 链接参数
# -----------------------------------------------------------------------------
target_link_options(${PROJECT_NAME} PRIVATE
        -T "${LINKER_SCRIPT}"
        -nostartfiles
        --specs=nosys.specs
        --specs=nano.specs
        -Wl,-Map=${PROJECT_NAME}.map,--gc-sections,--print-memory-usage
)

# 可执行文件带上 .elf 后缀, 便于 WCH-Link / OpenOCD / 调试器识别
set_target_properties(${PROJECT_NAME} PROPERTIES SUFFIX ".elf")

# -----------------------------------------------------------------------------
# 固件产物: bin / hex / 体积报告
# -----------------------------------------------------------------------------
if(CMAKE_OBJCOPY)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            WORKING_DIRECTORY $<TARGET_FILE_DIR:${PROJECT_NAME}>
            COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${PROJECT_NAME}> ${PROJECT_NAME}.bin
            COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:${PROJECT_NAME}> ${PROJECT_NAME}.hex
            COMMENT "Generate firmware binary & hex image"
            VERBATIM)
endif()

if(CMAKE_SIZE)
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
            WORKING_DIRECTORY $<TARGET_FILE_DIR:${PROJECT_NAME}>
            COMMAND ${CMAKE_COMMAND} -E echo "=================================================="
            COMMAND ${CMAKE_COMMAND} -E echo "         CH32V307VCT Firmware Memory Usage"
            COMMAND ${CMAKE_COMMAND} -E echo "=================================================="
            COMMAND "${CMAKE_SIZE}" --format=berkeley $<TARGET_FILE_NAME:${PROJECT_NAME}>
            COMMENT "Firmware memory usage"
            VERBATIM)
endif()
