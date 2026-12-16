# SPDX-License-Identifier: Apache-2.0
# STM32F407ZGT6 mini-tree 工程根 CMakeLists.txt
# 遵循 mini_tree/porting/PORTING_GUIDE.md (专题 A.1 / A.2 非静默加固)

cmake_minimum_required(VERSION 3.22)

if(NOT CMAKE_GENERATOR)
    set(CMAKE_GENERATOR "Ninja" CACHE INTERNAL "" FORCE)
endif()

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/gcc-arm-none-eabi.cmake"
        CACHE FILEPATH "Toolchain file")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "构建类型: Debug / Release")
endif()

# BOOT_BUILD=ON 时构建 bootloader 固件 (stm32f407xx_flash_boot.ld, 0x08000000/64KB)
option(BOOT_BUILD "构建 bootloader 固件(替代 app)" OFF)

# A/B 双分区:
#   image1 -> 0x08020000 (FLASH_AREA_ID_IMAGE_0)
#   image2 -> 0x08080000 (FLASH_AREA_ID_IMAGE_1)
set(APP_IMAGE "image1" CACHE STRING "app 链接分区: image1(0x08020000) 或 image2(0x08080000)")
if(NOT BOOT_BUILD AND NOT APP_IMAGE STREQUAL "image1" AND NOT APP_IMAGE STREQUAL "image2")
    message(FATAL_ERROR "APP_IMAGE 只能是 image1 或 image2, 当前: ${APP_IMAGE}")
endif()

if(BOOT_BUILD)
    set(CMAKE_PROJECT_NAME Boot)
elseif(APP_IMAGE STREQUAL "image2")
    set(CMAKE_PROJECT_NAME STM32F407ZGT6_img2)
else()
    set(CMAKE_PROJECT_NAME STM32F407ZGT6)
endif()

project(${CMAKE_PROJECT_NAME} LANGUAGES C CXX ASM)
message(STATUS "STM32F407ZGT6 Build type: ${CMAKE_BUILD_TYPE}")

# -----------------------------------------------------------------------------
# 1. 接入外部 mini-tree (板级 DTS / Kconfig 必须在 add_subdirectory 之前注入)
# -----------------------------------------------------------------------------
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
        if(CMAKE_MATCH_1 LESS 3)
            message(FATAL_ERROR
                "DTS 节点未进入生成物 (DEV_ID_COUNT=${CMAKE_MATCH_1}): "
                "检查 .dtsi 是否被放进 -I / VENDOR_INC_DIRS；板级节点应内联进 board/dts/board.dts。")
        endif()
    endif()
endif()

# -----------------------------------------------------------------------------
# 2. 平台外设库 (LL 主体 + CAN/Flash 最小 HAL) 与板级 HAL 强覆盖 (OBJECT 库)
# -----------------------------------------------------------------------------
add_executable(${CMAKE_PROJECT_NAME})

add_subdirectory(cmake/stm32)
add_subdirectory(hal)

# 专题 A.2 非静默加固: 断言 board_hal 必须为 OBJECT 库 (防 STATIC 库导致弱桩胜出)
get_target_property(_hal_type board_hal TYPE)
if(NOT _hal_type STREQUAL "OBJECT_LIBRARY")
    message(FATAL_ERROR
        "board_hal 必须是 OBJECT 库 (当前 ${_hal_type}): "
        "STATIC 库里的强符号不会被链接，MINI_WEAK 弱桩会胜出导致硬件无反应。")
endif()

# -----------------------------------------------------------------------------
# 3. 固件源与目标装配 (boot vs app)
# -----------------------------------------------------------------------------
if(BOOT_BUILD)
    target_sources(${CMAKE_PROJECT_NAME} PRIVATE
        ota-stm32f4/flash_stm32f4.c
        ota-stm32f4/flash_stm32f4.h
        hal/system_stm32f407.c
        hal/syscalls.c
    )
    target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/hal"
        "${CMAKE_CURRENT_SOURCE_DIR}/ota-stm32f4"
        "${MINI_TREE_DIR}/lib/mini-ota/bootutil/inc"
    )
else()
    target_sources(${CMAKE_PROJECT_NAME} PRIVATE
        hal/system_stm32f407.c
        hal/syscalls.c
        ota-stm32f4/flash_stm32f4.c
        ota-stm32f4/flash_stm32f4.h
        app/ota/app_ota.cc
        app/ota/app_ota.hh
        app/communicate/base/app_communicate_base.cc
        app/communicate/base/app_communicate_base.hh
        app/cmd/uart/app_uart_cmd.cc
        app/cmd/uart/app_uart_cmd.hh
        app/button/app_button.cc
        app/button/app_button.hh
        app/button/lib/button.hh
    )
    target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/hal"
        "${CMAKE_CURRENT_SOURCE_DIR}/ota-stm32f4"
        "${MINI_TREE_DIR}/lib/mini-ota/bootutil/inc"
    )
endif()

# 兼容 GCC 下 C++ 误带 ob 隐式链接
list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE
    stm32_platform
    board_hal
    mini_tree
)

target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    "${MINI_TREE_DIR}/time_slice/task"
)

target_link_options(${CMAKE_PROJECT_NAME} PRIVATE
    -L "${CMAKE_CURRENT_SOURCE_DIR}"
)

# -----------------------------------------------------------------------------
# 4. 可选组件: TinyUSB / lwIP / LVGL (均按 Kconfig 与存在性软接入)
# -----------------------------------------------------------------------------
if(NOT BOOT_BUILD)
    mini_tree_kconfig_bool(_F407_USB_ON USB)
    if(_F407_USB_ON)
        mini_tree_link_tinyusb(${CMAKE_PROJECT_NAME})
        get_target_property(_tinyusb_inc_dirs tinyusb INTERFACE_INCLUDE_DIRECTORIES)
        if(_tinyusb_inc_dirs)
            list(GET _tinyusb_inc_dirs 0 TINYUSB_SRC_DIR)
            if(EXISTS "${TINYUSB_SRC_DIR}/portable/synopsys/dwc2/dcd_dwc2.c")
                target_sources(${CMAKE_PROJECT_NAME} PRIVATE
                    "${TINYUSB_SRC_DIR}/portable/synopsys/dwc2/dcd_dwc2.c"
                    "${TINYUSB_SRC_DIR}/portable/synopsys/dwc2/dwc2_common.c"
                )
                target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
                    "${TINYUSB_SRC_DIR}/portable/synopsys/dwc2"
                )
            endif()
        endif()
    endif()

    mini_tree_kconfig_bool(_F407_LWIP_ON LWIP)
    if(_F407_LWIP_ON AND COMMAND mini_tree_link_lwip AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/net")
        mini_tree_link_lwip(${CMAKE_PROJECT_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/net")
    endif()
endif()

option(UI_LVGL "构建 ui/lvgl (LVGL 上屏胶水层)" OFF)
if(NOT BOOT_BUILD AND UI_LVGL)
    if(EXISTS "${MINI_TREE_DIR}/cmake/lvgl.cmake")
        include("${MINI_TREE_DIR}/cmake/lvgl.cmake")
        set(CONFIG_LV_USE_THORVG OFF CACHE BOOL "LVGL ThorVG (MCU 不用)" FORCE)
        file(GLOB_RECURSE UI_SRCS CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.cc"
            "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/ui/*.hh")
        target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${UI_SRCS}
            app/ui/main/ui_app.cc
            app/ui/page/page-manage/page-manage.cc
            app/ui/page/page-router/page_router.cc
            app/ui/global/dektop/desktop.cc
            app/ui/global/dektop/desktop_320x240.c
            app/ui/global/top-bar/top_bar.cc
            app/ui/home/lock/lock_screen.cc
            app/ui/home/setting/base/setting_base.cc
            app/ui/home/setting/main/setting_main.cc
            app/secure/lock-password/lock-password.cc
            app/ui/common/page_layout.cc
        )
        file(GLOB UI_INC_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/ui/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/ui/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/ui/global/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/ui/home/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/ui/home/setting/*"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/ui/page/*")
        set(UI_INC_SUBDIRS "")
        foreach(d ${UI_INC_DIRS})
            if(IS_DIRECTORY "${d}")
                list(APPEND UI_INC_SUBDIRS "${d}")
            endif()
        endforeach()
        target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/ui"
            "${CMAKE_CURRENT_SOURCE_DIR}/app/secure/lock-password"
            ${UI_INC_SUBDIRS})
        mini_tree_link_lvgl(${CMAKE_PROJECT_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/ui/lvgl")
    else()
        message(WARNING "UI_LVGL=ON 但未找到 ${MINI_TREE_DIR}/cmake/lvgl.cmake，跳过 LVGL 链接")
    endif()
endif()

# -----------------------------------------------------------------------------
# 5. 构建后产物: compile_commands / bin / hex / disasm
# -----------------------------------------------------------------------------
if(NOT BOOT_BUILD)
    add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/compile_commands.json"
            "${CMAKE_CURRENT_SOURCE_DIR}/compile_commands.json"
        COMMENT "Sync compile_commands.json -> project root (clangd)"
    )
endif()

if(CMAKE_OBJCOPY)
    add_custom_command(TARGET ${CMAKE_PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary
            "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>"
            "$<TARGET_FILE_DIR:${CMAKE_PROJECT_NAME}>/${CMAKE_PROJECT_NAME}.bin"
        COMMAND ${CMAKE_OBJCOPY} -O ihex
            "$<TARGET_FILE:${CMAKE_PROJECT_NAME}>"
            "$<TARGET_FILE_DIR:${CMAKE_PROJECT_NAME}>/${CMAKE_PROJECT_NAME}.hex"
        COMMENT "Generate ${CMAKE_PROJECT_NAME}.bin / ${CMAKE_PROJECT_NAME}.hex"
    )
endif()

if(EXISTS "${MINI_TREE_DIR}/cmake/disasm.cmake")
    include("${MINI_TREE_DIR}/cmake/disasm.cmake")
    mini_tree_add_disasm_postbuild("${KCONFIG_DOT}" ${CMAKE_PROJECT_NAME})
endif()
