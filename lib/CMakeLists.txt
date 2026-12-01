# ==============================================================================
# lib — 按 OS 后端条件编入的内核 + 基础设施
# ==============================================================================
# 保留 vendor：freeRTOS / rtthread（按 Kconfig）· ETL（仅 include + cmake）
# 其余基础设施（tinyusb / lwIP / cJSON）通过 cmake/*.cmake FetchContent 按需拉取
# ==============================================================================

get_filename_component(MINI_TREE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
if(DEFINED MINI_TREE_DOTCONFIG)
    set(MINI_TREE_CONFIG "${MINI_TREE_DOTCONFIG}")
else()
    set(MINI_TREE_CONFIG "${MINI_TREE_ROOT}/.config")
endif()

if(NOT DEFINED MINI_TREE_KCONFIG_GEN_DIR)
    set(MINI_TREE_KCONFIG_GEN_DIR "${CMAKE_BINARY_DIR}/generated/kconfig/mini_tree")
endif()
if(NOT DEFINED MINI_TREE_BOARD_GEN_DIR)
    set(MINI_TREE_BOARD_GEN_DIR "${CMAKE_BINARY_DIR}/generated/board/mini_tree")
endif()

# 兼容别名：真正的生成命令在父工程 (mini_tree_gen)，这里只占位，
# 由父工程在定义 mini_tree_gen 之后补 add_dependencies；
# 直接把 KCONFIG_OUT / GEN_SRCS 写进 DEPENDS 会在子目录里变成"无规则可生成"的相对路径。
if(NOT TARGET kconfig_generate)
    add_custom_target(kconfig_generate)
endif()
if(NOT TARGET board_dts_generate)
    add_custom_target(board_dts_generate)
endif()

# ── OS 后端（读 mini_tree/.config）──
set(OS_BACKEND "BARE")
if(EXISTS "${MINI_TREE_CONFIG}")
    file(STRINGS "${MINI_TREE_CONFIG}" _os_choice REGEX "^CONFIG_OS_(MINI_OS|FREERTOS|RTTHREAD|BARE)=y$")
    if(_os_choice STREQUAL "CONFIG_OS_MINI_OS=y")
        set(OS_BACKEND "MINI_OS")
    elseif(_os_choice STREQUAL "CONFIG_OS_FREERTOS=y")
        set(OS_BACKEND "FREERTOS")
    elseif(_os_choice STREQUAL "CONFIG_OS_RTTHREAD=y")
        set(OS_BACKEND "RTTHREAD")

    elseif(_os_choice STREQUAL "CONFIG_OS_BARE=y")
        set(OS_BACKEND "BARE")
    endif()
endif()

# FreeRTOS 端口：未通过 -D 指定时由 freeRTOS/CMakeLists.txt 按 Kconfig PLATFORM 派生
if(NOT DEFINED FREERTOS_PORT)
    set(FREERTOS_PORT "")
endif()
if(NOT DEFINED FREERTOS_HEAP OR FREERTOS_HEAP STREQUAL "")
    set(FREERTOS_HEAP "4")
endif()

if(OS_BACKEND STREQUAL "FREERTOS")
    add_subdirectory(freeRTOS)
endif()
if(OS_BACKEND STREQUAL "RTTHREAD")
    add_subdirectory(rtthread)
endif()

# mini-os 内核 (自研 RTOS, 仅 Cortex-M; risc-v port 为空壳, Kconfig 层已限制)
if(OS_BACKEND STREQUAL "MINI_OS")
    # MCU 名仅用于独立构建兜底; 嵌入式构建的 -mcpu 由工具链文件全局注入,
    # lib/mini-os/CMakeLists.txt 在 add_subdirectory 场景下不再自带 arch flags
    file(STRINGS "${MINI_TREE_CONFIG}" _mini_os_platform REGEX "^CONFIG_PLATFORM_")
    if(_mini_os_platform STREQUAL "CONFIG_PLATFORM_ARM_CM7=y")
        set(MINI_OS_MCU cortex-m7)
    elseif(_mini_os_platform STREQUAL "CONFIG_PLATFORM_ARM_CM4F=y")
        set(MINI_OS_MCU cortex-m4)
    elseif(_mini_os_platform STREQUAL "CONFIG_PLATFORM_ARM_CM3=y")
        set(MINI_OS_MCU cortex-m3)
    elseif(_mini_os_platform STREQUAL "CONFIG_PLATFORM_ARM_CM0=y")
        set(MINI_OS_MCU cortex-m0)
    endif()
    add_subdirectory(mini-os)
    # mini-os 也是 mini_tree 的"消费者"：它必须看到生成的 config.h（决定
    # MINI_OS_ARCH 与各功能开关，拿不到就静默退回 MINI_OS_ARCH_M4 → 上电在
    # cpu_probe 里死等）以及 core/include（minierr 与 MINI_ERR_* 对齐）。
    # 统一从 mini_tree_usage 取，不再在这里手抄 -I。
    target_link_libraries(mini-os PRIVATE mini_tree_usage)
    add_library(mini_os_kernel ALIAS mini-os)
endif()
# ThreadX 端口: 未通过 -D 指定时按 Kconfig PLATFORM 派生 (ports/cortex_*/gnu)
if(NOT DEFINED THREADX_ARCH)
    set(THREADX_ARCH "")
endif()
if(NOT DEFINED THREADX_TOOLCHAIN)
    set(THREADX_TOOLCHAIN "gnu")
endif()
if(OS_BACKEND STREQUAL "THREADX")
    if(THREADX_ARCH STREQUAL "")
        file(STRINGS "${MINI_TREE_CONFIG}" _kconfig_platform REGEX "^CONFIG_PLATFORM_")
        if(_kconfig_platform STREQUAL "CONFIG_PLATFORM_ARM_CM7=y")
            set(THREADX_ARCH "cortex_m7")
        elseif(_kconfig_platform STREQUAL "CONFIG_PLATFORM_ARM_CM4F=y")
            set(THREADX_ARCH "cortex_m4")
        elseif(_kconfig_platform STREQUAL "CONFIG_PLATFORM_ARM_CM3=y")
            set(THREADX_ARCH "cortex_m3")
        elseif(_kconfig_platform STREQUAL "CONFIG_PLATFORM_ARM_CM0=y")
            set(THREADX_ARCH "cortex_m0")
        elseif(_kconfig_platform STREQUAL "CONFIG_PLATFORM_RISCV=y")
            set(THREADX_ARCH "risc-v32")
        endif()
    endif()
    # 项目 tx_user.h: 1 ms tick + 栈检查 (官方 CMake 自动注入 TX_INCLUDE_USER_DEFINE_FILE)
    set(TX_USER_FILE "${CMAKE_CURRENT_LIST_DIR}/threadx/tx_user.h")
    add_subdirectory(threadx)
    add_library(threadx_kernel ALIAS threadx)
endif()
if(OS_BACKEND STREQUAL "UCOS_III")
    add_subdirectory(uC-OS3)
endif()
if(OS_BACKEND STREQUAL "UCOS_II")
    add_subdirectory(uC-OS2)
endif()

# ── RTOS 源码树状态 ──
foreach(_rtos IN ITEMS freeRTOS rtthread threadx uC-OS3 uC-OS2)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/${_rtos}")
        message(STATUS "RTOS ${_rtos}: present under lib/${_rtos}")
    else()
        message(STATUS "RTOS ${_rtos}: MISSING under lib/${_rtos}")
    endif()
endforeach()
message(STATUS "Infra bricks (tinyusb/lwIP/cJSON): FetchContent via cmake/*.cmake; ETL vendored")

add_library(lib INTERFACE)
if(OS_BACKEND STREQUAL "MINI_OS")
    target_link_libraries(lib INTERFACE mini_os_kernel)
elseif(OS_BACKEND STREQUAL "FREERTOS")
    target_link_libraries(lib INTERFACE freertos_kernel)
elseif(OS_BACKEND STREQUAL "RTTHREAD")
    target_link_libraries(lib INTERFACE rtthread_kernel)
elseif(OS_BACKEND STREQUAL "THREADX")
    target_link_libraries(lib INTERFACE threadx_kernel)
elseif(OS_BACKEND STREQUAL "UCOS_III")
    target_link_libraries(lib INTERFACE ucos_iii_kernel)
elseif(OS_BACKEND STREQUAL "UCOS_II")
    target_link_libraries(lib INTERFACE ucos_ii_kernel)
endif()
