# mini-tree: portable MCU middleware.
#
# Board / product projects either add this directory as a subdirectory or use
# the ESP-IDF component entry (cmake/esp_idf.cmake).  Device tree and driver
# registration all go through mini_tree_register() from cmake/mini_tree.cmake.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND NOT CMAKE_SCRIPT_MODE_FILE)
    cmake_minimum_required(VERSION 3.20)
    project(mini_tree LANGUAGES C ASM)
endif()

set(MINI_TREE_ROOT "${CMAKE_CURRENT_LIST_DIR}")
include("${MINI_TREE_ROOT}/cmake/mini_tree.cmake")

if(ESP_PLATFORM)
    include("${MINI_TREE_ROOT}/cmake/esp_idf.cmake")
    return()
endif()

# Board port hook: the file calls mini_tree_register() for the board DTS and
# any extra driver scan roots.
if(DEFINED MINI_TREE_BOARD_PORT AND EXISTS "${MINI_TREE_BOARD_PORT}")
    include("${MINI_TREE_BOARD_PORT}")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Only adapters used by mini-tree itself are loaded.  Every other library is
# registered by the board with mini_tree_register(LIB <name> <path>) and built
# from its own top-level CMakeLists.txt.
foreach(_module lwip coremqtt corehttp mbedtls)
    include("${MINI_TREE_ROOT}/cmake/${_module}.cmake")
endforeach()
include("${MINI_TREE_ROOT}/hal/paths.cmake")

# ---------------------------------------------------------------------------
# Kconfig
# ---------------------------------------------------------------------------
set(KCONFIG_DOT "${MINI_TREE_ROOT}/.config" CACHE FILEPATH "Kconfig .config used for this build")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${KCONFIG_DOT}")
set(MINI_TREE_DOTCONFIG "${KCONFIG_DOT}")
set(MINI_TREE_KCONFIG_GEN_DIR "${CMAKE_BINARY_DIR}/generated/kconfig/mini_tree")

# OS backend comes from mini_tree_register(LIB ...); Kconfig only configures
# that kernel's features. The choice is forced into the generated config.h so
# CONFIG_OS_* matches the registered kernel.
mini_tree_registered_os(_os_name _os_source)
if(_os_name STREQUAL "freertos")
    set(MINI_TREE_OS_BACKEND FREERTOS)
    set(MINI_OS_DEFINE CONFIG_OS_FREERTOS)
    set(MINI_TREE_OS_GENCONFIG freertos)
elseif(_os_name STREQUAL "rtthread")
    set(MINI_TREE_OS_BACKEND RTTHREAD)
    set(MINI_OS_DEFINE CONFIG_OS_RTTHREAD)
    set(MINI_TREE_OS_GENCONFIG rtthread)
elseif(_os_name STREQUAL "mini-os")
    set(MINI_TREE_OS_BACKEND MINI_OS)
    set(MINI_OS_DEFINE CONFIG_OS_MINI_OS)
    set(MINI_TREE_OS_GENCONFIG mini-os)
else()
    set(MINI_TREE_OS_BACKEND BARE)
    set(MINI_OS_DEFINE CONFIG_OS_BARE)
    set(MINI_TREE_OS_GENCONFIG bare)
endif()
set(MINI_TREE_OS_SOURCE "${_os_source}")

# Resolve default values (and select() results) before any Kconfig switch is read.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${MINI_TREE_KCONFIG_GEN_DIR}"
    COMMAND "${Python3_EXECUTABLE}" "${MINI_TREE_ROOT}/tools/kconfig/genconfig.py"
            "${MINI_TREE_ROOT}/Kconfig.non_esp" "${MINI_TREE_KCONFIG_GEN_DIR}"
            --config "${KCONFIG_DOT}" --os "${MINI_TREE_OS_GENCONFIG}"
    WORKING_DIRECTORY "${MINI_TREE_ROOT}"
    RESULT_VARIABLE _kconfig_rc)
if(NOT _kconfig_rc EQUAL 0)
    message(FATAL_ERROR "genconfig.py failed (rc=${_kconfig_rc}); check Python3 and kconfiglib")
endif()

mini_tree_kconfig_bool(MINI_TREE_SYSTEM      SYSTEM)
mini_tree_kconfig_bool(_event_bus            EVENT_BUS)
mini_tree_kconfig_bool(MINI_TREE_USB         USB)
mini_tree_kconfig_bool(MINI_TREE_BH_WORK_QUEUE BH_WORK_QUEUE)
mini_tree_kconfig_bool(MINI_TREE_SYS_CMD     SYS_CMD)
mini_tree_kconfig_bool(MINI_TREE_OTA         MINI_OTA)
mini_tree_kconfig_bool(_xtask_coop           XTASK_COOP)
mini_tree_kconfig_bool(_xtask_preempt        XTASK_PREEMPT)
mini_tree_kconfig_bool(_bare_mini_os_mem     OS_BARE_MINI_OS_MEM)
mini_tree_kconfig_bool(MINI_TREE_LWIP        LWIP)

# EVENT_BUS requires the system runtime.
if(_event_bus AND MINI_TREE_SYSTEM)
    set(MINI_TREE_EVENT_BUS ON)
else()
    set(MINI_TREE_EVENT_BUS OFF)
endif()

if(_xtask_preempt)
    set(MINI_TREE_XTASK ON)
    set(MINI_TREE_XTASK_PREEMPT ON)
elseif(_xtask_coop)
    set(MINI_TREE_XTASK ON)
    set(MINI_TREE_XTASK_PREEMPT OFF)
else()
    set(MINI_TREE_XTASK OFF)
    set(MINI_TREE_XTASK_PREEMPT OFF)
endif()

if(MINI_TREE_OTA)
    file(STRINGS "${KCONFIG_DOT}" _ota_crypto REGEX "^CONFIG_IMAGE_CRYPTO=1$")
    if(_ota_crypto)
        set(MINI_TREE_OTA_CRYPTO ON)
    else()
        set(MINI_TREE_OTA_CRYPTO OFF)
    endif()
endif()

if(MINI_TREE_USB)
    file(STRINGS "${KCONFIG_DOT}" _usb_tusb_off
        REGEX "^(# CONFIG_USB_TINYUSB is not set|CONFIG_USB_TINYUSB=n)$")
    if(_usb_tusb_off)
        set(MINI_TREE_USB_TINYUSB OFF)
    else()
        set(MINI_TREE_USB_TINYUSB ON)
        include("${MINI_TREE_ROOT}/cmake/tinyusb.cmake")
    endif()
else()
    set(MINI_TREE_USB_TINYUSB OFF)
endif()

# ---------------------------------------------------------------------------
# Registration and code generation
# ---------------------------------------------------------------------------
mini_tree_collect()
mini_tree_codegen(kconfig)

mini_tree_common_sources()
mini_tree_driver_sources(MINI_TREE_DRIVER_SRCS)
if(MINI_OS_DEFINE STREQUAL "CONFIG_OS_BARE" AND _bare_mini_os_mem)
    list(APPEND MINI_TREE_CORE_SRCS "${MINI_TREE_ROOT}/lib/mini-os/src/memory.c")
endif()

mini_tree_includes(MINI_TREE_INCLUDE_DIRS)

# ---------------------------------------------------------------------------
# arch: 真汇编原语层 (按 Kconfig PLATFORM 选择对应 .S, 其余走 weak stub)
# ---------------------------------------------------------------------------
file(STRINGS "${KCONFIG_DOT}" _mini_fpu_platform REGEX "^CONFIG_PLATFORM_ARM_(CM4F|CM7)=y$")
if(_mini_fpu_platform)
    set(MINI_TREE_HAS_FPU ON)
else()
    set(MINI_TREE_HAS_FPU OFF)
endif()

file(STRINGS "${KCONFIG_DOT}" _mini_arch_arm REGEX "^CONFIG_PLATFORM_ARM_CM[0-9A-Z]*=y$")
file(STRINGS "${KCONFIG_DOT}" _mini_arch_riscv REGEX "^CONFIG_PLATFORM_RISCV=y$")
if(_mini_arch_arm)
    set(MINI_TREE_ARCH_SRCS
        "${MINI_TREE_ROOT}/arch/arm/cortex-m/arch_asm.S"
        "${MINI_TREE_ROOT}/arch/arm/cortex-m/arch_tick.c")
elseif(_mini_arch_riscv)
    set(MINI_TREE_ARCH_SRCS
        "${MINI_TREE_ROOT}/arch/riscv/arch_asm.S"
        "${MINI_TREE_ROOT}/arch/stub/arch_tick_stub.c")
else()
    set(MINI_TREE_ARCH_SRCS
        "${MINI_TREE_ROOT}/arch/stub/arch_stub.c"
        "${MINI_TREE_ROOT}/arch/stub/arch_tick_stub.c")
endif()

# ---------------------------------------------------------------------------
# mini_tree target
# ---------------------------------------------------------------------------
add_library(mini_tree STATIC
    ${MINI_TREE_ARCH_SRCS}
    ${MINI_TREE_HAL_SRCS}
    ${MINI_TREE_BOARD_SRCS}
    ${MINI_TREE_CORE_SRCS}
    ${MINI_TREE_DRIVER_SRCS}
    ${MINI_TREE_SYSTEM_SRCS}
    ${MINI_TREE_BOARD_GEN_SRCS})

target_include_directories(mini_tree PUBLIC ${MINI_TREE_INCLUDE_DIRS})
target_compile_definitions(mini_tree PUBLIC
    ${MINI_OS_DEFINE}
    ${MINI_TREE_MAGIC_DEFINITIONS})
add_dependencies(mini_tree mini_tree_gen)

if(MINI_OS_DEFINE STREQUAL "CONFIG_OS_BARE" AND MINI_TREE_XTASK)
    target_include_directories(mini_tree PUBLIC "${MINI_TREE_ROOT}/time_slice/task")
    target_sources(mini_tree PRIVATE
        "${MINI_TREE_ROOT}/time_slice/task/xtask.h"
        "${MINI_TREE_ROOT}/time_slice/task/xtask_internal.h"
        "${MINI_TREE_ROOT}/time_slice/task/xtask_sem.c")
    if(MINI_TREE_XTASK_PREEMPT)
        target_sources(mini_tree PRIVATE "${MINI_TREE_ROOT}/time_slice/task/xtask_preempt.c")
        set_source_files_properties("${MINI_TREE_ROOT}/time_slice/task/xtask_preempt.c"
            PROPERTIES COMPILE_DEFINITIONS CONFIG_XTASK_PREEMPT)
    else()
        target_sources(mini_tree PRIVATE "${MINI_TREE_ROOT}/time_slice/task/xtask_coop.c")
    endif()
endif()

if(MINI_OS_DEFINE STREQUAL "CONFIG_OS_BARE" AND _bare_mini_os_mem)
    target_include_directories(mini_tree PUBLIC "${MINI_TREE_ROOT}/lib/mini-os/inc")
endif()

# Interrupt bottom half needs a scheduler unless the app polls itself;
# under mini-os, bh/work_queue.h forwards directly to mini-os's native per-core workqueue.
if(MINI_TREE_BH_WORK_QUEUE AND NOT (MINI_OS_DEFINE STREQUAL "CONFIG_OS_BARE" AND NOT MINI_TREE_XTASK) AND NOT (MINI_OS_DEFINE STREQUAL "CONFIG_OS_MINI_OS"))
    target_sources(mini_tree PRIVATE "${MINI_TREE_ROOT}/bh/work_queue.c")
endif()

# ---------------------------------------------------------------------------
# Optional subsystems
# ---------------------------------------------------------------------------
if(MINI_TREE_SYS_CMD)
    if(NOT CMAKE_CXX_COMPILER AND CMAKE_C_COMPILER MATCHES "gcc(\\.exe)?$")
        string(REGEX REPLACE "gcc(\\.exe)?$" "g++\\1" _inferred_cxx "${CMAKE_C_COMPILER}")
        if(EXISTS "${_inferred_cxx}")
            set(CMAKE_CXX_COMPILER "${_inferred_cxx}" CACHE FILEPATH "CXX compiler" FORCE)
        else()
            get_filename_component(_inferred_cxx_name "${_inferred_cxx}" NAME)
            find_program(_found_cxx "${_inferred_cxx_name}")
            if(_found_cxx)
                set(CMAKE_CXX_COMPILER "${_found_cxx}" CACHE FILEPATH "CXX compiler" FORCE)
            endif()
        endif()
    endif()
    if(NOT CMAKE_CXX_FLAGS AND CMAKE_C_FLAGS)
        set(CMAKE_CXX_FLAGS "${CMAKE_C_FLAGS}" CACHE STRING "Flags used by the CXX compiler" FORCE)
    endif()
    enable_language(CXX)

    mini_tree_lib_source(sys_cmd _sys_cmd_source)
    if(NOT _sys_cmd_source)
        mini_tree_lib_source(sys-cmd _sys_cmd_source)
    endif()
    if(NOT _sys_cmd_source)
        set(_sys_cmd_source "${MINI_TREE_ROOT}/lib/sys_cmd")
    endif()
    if(NOT EXISTS "${_sys_cmd_source}/CMakeLists.txt")
        message(FATAL_ERROR
            "sys_cmd enabled but not found at ${_sys_cmd_source}; "
            "init the submodule or register LIB sys_cmd <path>")
    endif()
    add_subdirectory("${_sys_cmd_source}" "${CMAKE_BINARY_DIR}/_mini_tree/sys_cmd")
    add_dependencies(sys_cmd mini_tree_gen)
    target_include_directories(sys_cmd SYSTEM PRIVATE
        "${MINI_TREE_KCONFIG_GEN_DIR}"
        "${MINI_TREE_ROOT}/core/include")
    target_link_libraries(mini_tree PUBLIC sys_cmd)
endif()

if(MINI_TREE_OTA)
    mini_tree_lib_source(mini-ota _ota_source)
    if(NOT _ota_source)
        set(_ota_source "${MINI_TREE_ROOT}/lib/mini-ota")
    endif()
    if(NOT EXISTS "${_ota_source}/CMakeLists.txt")
        message(FATAL_ERROR
            "mini-ota enabled but not found at ${_ota_source}; "
            "init the submodule or register LIB mini-ota <path>")
    endif()
    add_subdirectory("${_ota_source}" "${CMAKE_BINARY_DIR}/_mini_tree/mini-ota")
    add_dependencies(mini_ota mini_tree_gen)
    target_include_directories(mini_ota SYSTEM PRIVATE
        "${MINI_TREE_KCONFIG_GEN_DIR}"
        "${MINI_TREE_ROOT}/core/include")

    file(STRINGS "${KCONFIG_DOT}" _ota_platform REGEX "^CONFIG_PLATFORM_")
    if(_ota_platform STREQUAL "CONFIG_PLATFORM_ARM_CM7=y")
        target_compile_definitions(arch PRIVATE MINI_BOOT_M7=1)
    elseif(_ota_platform STREQUAL "CONFIG_PLATFORM_ARM_CM4F=y")
        target_compile_definitions(arch PRIVATE MINI_BOOT_M4=1)
    elseif(_ota_platform STREQUAL "CONFIG_PLATFORM_ARM_CM3=y")
        target_compile_definitions(arch PRIVATE MINI_BOOT_M3=1)
    elseif(_ota_platform STREQUAL "CONFIG_PLATFORM_ARM_CM0=y")
        target_compile_definitions(arch PRIVATE MINI_BOOT_M0=1)
    endif()
    target_link_libraries(mini_tree PUBLIC mini_ota)
endif()

if(MINI_TREE_LWIP)
    add_subdirectory(net)
    add_dependencies(mini_tree_net mini_tree_gen)
    target_compile_definitions(mini_tree_net PRIVATE ${MINI_TREE_MAGIC_DEFINITIONS})
    target_link_libraries(mini_tree_net PUBLIC lib)
    target_link_libraries(mini_tree PUBLIC mini_tree_net)
endif()

# Consumers that only receive include directories (mini-os and other kernels)
# use this mirror of mini_tree's public interface.
add_library(mini_tree_usage INTERFACE)
get_target_property(_mt_incs mini_tree INTERFACE_INCLUDE_DIRECTORIES)
get_target_property(_mt_defs mini_tree INTERFACE_COMPILE_DEFINITIONS)
get_target_property(_mt_opts mini_tree INTERFACE_COMPILE_OPTIONS)
target_include_directories(mini_tree_usage INTERFACE ${_mt_incs})
target_compile_definitions(mini_tree_usage INTERFACE ${_mt_defs})
if(_mt_opts)
    target_compile_options(mini_tree_usage INTERFACE ${_mt_opts})
endif()

# ---------------------------------------------------------------------------
# OS kernel and registered libraries
# ---------------------------------------------------------------------------
if(NOT TARGET kconfig_generate)
    add_custom_target(kconfig_generate)
endif()
if(NOT TARGET board_dts_generate)
    add_custom_target(board_dts_generate)
endif()

if(MINI_TREE_OS_BACKEND STREQUAL "FREERTOS")
    include("${MINI_TREE_ROOT}/cmake/freertos.cmake")
    mini_tree_use_freertos()
elseif(MINI_TREE_OS_BACKEND STREQUAL "RTTHREAD")
    include("${MINI_TREE_ROOT}/cmake/rtthread.cmake")
    mini_tree_use_rtthread()
elseif(MINI_TREE_OS_BACKEND STREQUAL "MINI_OS")
    set(_mini_os_dir "${MINI_TREE_OS_SOURCE}")
    if(NOT _mini_os_dir)
        set(_mini_os_dir "${MINI_TREE_ROOT}/lib/mini-os")
    endif()
    if(NOT EXISTS "${_mini_os_dir}/CMakeLists.txt")
        message(FATAL_ERROR
            "mini-os selected but not found at ${_mini_os_dir}; "
            "init the submodule or register LIB mini-os <path>")
    endif()
    file(STRINGS "${KCONFIG_DOT}" _platform REGEX "^CONFIG_PLATFORM_")
    if(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM7=y")
        set(MINI_OS_MCU cortex-m7)
    elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM4F=y")
        set(MINI_OS_MCU cortex-m4)
    elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM3=y")
        set(MINI_OS_MCU cortex-m3)
    elseif(_platform STREQUAL "CONFIG_PLATFORM_ARM_CM0=y")
        set(MINI_OS_MCU cortex-m0)
    endif()
    add_subdirectory("${_mini_os_dir}" "${CMAKE_BINARY_DIR}/_mini_tree/mini-os")
    target_link_libraries(mini-os PRIVATE mini_tree_usage)
    add_library(mini_os_kernel ALIAS mini-os)
endif()

# Every other registered library: add its top-level CMake and link the target
# it defines (<name> or <name>::<name>).
mini_tree_registered_libs(_registered_libs)
set(_extra_lib_targets "")
foreach(_entry IN LISTS _registered_libs)
    string(FIND "${_entry}" "=" _pos)
    string(SUBSTRING "${_entry}" 0 ${_pos} _name)
    math(EXPR _src_pos "${_pos} + 1")
    string(SUBSTRING "${_entry}" ${_src_pos} -1 _src)

    if(_name MATCHES "^(freertos|rt-thread|rtthread|rt-nano|rtthread-nano|rt_nano|rt-thread-nano|mini-os|mini_os|mini-ota|sys_cmd|sys-cmd|lwip|coremqtt|corehttp|mbedtls|tinyusb)$")
        continue()
    endif()
    if(NOT IS_DIRECTORY "${_src}")
        message(FATAL_ERROR "mini_tree_register(LIB ${_name}): not a directory: ${_src}")
    endif()
    if(NOT EXISTS "${_src}/CMakeLists.txt")
        message(FATAL_ERROR
            "mini_tree_register(LIB ${_name}): missing top-level CMakeLists.txt in ${_src}")
    endif()

    add_subdirectory("${_src}" "${CMAKE_BINARY_DIR}/_mini_tree/lib_${_name}")
    if(TARGET ${_name})
        list(APPEND _extra_lib_targets ${_name})
    elseif(TARGET ${_name}::${_name})
        list(APPEND _extra_lib_targets ${_name}::${_name})
    else()
        message(FATAL_ERROR
            "mini_tree_register(LIB ${_name}): its CMakeLists.txt defined neither "
            "'${_name}' nor '${_name}::${_name}'")
    endif()
endforeach()
list(REMOVE_DUPLICATES _extra_lib_targets)

add_library(lib INTERFACE)
if(MINI_TREE_OS_BACKEND STREQUAL "FREERTOS")
    target_link_libraries(lib INTERFACE freertos_kernel)
elseif(MINI_TREE_OS_BACKEND STREQUAL "RTTHREAD")
    target_link_libraries(lib INTERFACE rtthread_kernel)
elseif(MINI_TREE_OS_BACKEND STREQUAL "MINI_OS")
    target_link_libraries(lib INTERFACE mini_os_kernel)
endif()
if(_extra_lib_targets)
    target_link_libraries(lib INTERFACE ${_extra_lib_targets})
endif()
target_link_libraries(mini_tree PUBLIC lib)

if(MSVC)
    target_compile_options(mini_tree PRIVATE /wd4100 /wd4101 /wd4102)
else()
    target_compile_options(mini_tree PRIVATE -Wno-unused-value -Wno-unused-variable)
endif()

if(MINI_TREE_USB AND MINI_TREE_USB_TINYUSB)
    mini_tree_link_tinyusb(mini_tree)
    target_link_libraries(mini_tree PUBLIC tinyusb)
endif()

# ---------------------------------------------------------------------------
# Export for standalone consumers (test/, product trees)
# ---------------------------------------------------------------------------
set(_usage_incs ${_mt_incs})
foreach(_kernel freertos_kernel rtthread_kernel mini_os_kernel threadx_kernel sys_cmd)
    if(TARGET ${_kernel})
        get_target_property(_kernel_incs ${_kernel} INTERFACE_INCLUDE_DIRECTORIES)
        if(_kernel_incs)
            list(APPEND _usage_incs ${_kernel_incs})
        endif()
    endif()
endforeach()
list(REMOVE_DUPLICATES _usage_incs)
if(_mt_defs AND NOT _mt_defs STREQUAL "_mt_defs-NOTFOUND")
    string(JOIN ";" _usage_defs ${_mt_defs})
else()
    set(_usage_defs "")
endif()
if(_mt_opts AND NOT _mt_opts STREQUAL "_mt_opts-NOTFOUND")
    string(JOIN ";" _usage_opts ${_mt_opts})
else()
    set(_usage_opts "")
endif()

# Archives that live outside libmini_tree.a.  A consumer that links the raw
# archive (instead of the imported CMake targets) must link these too: the
# kernel, the net stack, mini-ota and any registered static library.
set(_link_archives "")
foreach(_archive_target
        freertos_kernel rtthread_kernel mini_os_kernel
        mini_tree_net mini_ota sys_cmd
        ${_extra_lib_targets})
    if(TARGET ${_archive_target})
        get_target_property(_archive_type ${_archive_target} TYPE)
        if(_archive_type STREQUAL "STATIC_LIBRARY")
            list(APPEND _link_archives "$<TARGET_FILE:${_archive_target}>")
        endif()
    endif()
endforeach()
list(REMOVE_DUPLICATES _link_archives)

file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/mini_tree-usage.cmake" CONTENT
"# Generated by mini-tree. Do not edit.
set(MINI_TREE_LIBRARY \"${CMAKE_BINARY_DIR}/libmini_tree.a\")
set(MINI_TREE_INCLUDE_DIRS \"${_usage_incs}\")
set(MINI_TREE_COMPILE_DEFINITIONS \"${_usage_defs}\")
set(MINI_TREE_COMPILE_OPTIONS \"${_usage_opts}\")
set(MINI_TREE_LINK_ARCHIVES \"${_link_archives}\")
set(MINI_TREE_HAS_FPU \"${MINI_TREE_HAS_FPU}\")
")

# lib/ declares kconfig_generate / board_dts_generate placeholders so its
# subdirectories can depend on them before the real targets exist.
if(TARGET kconfig_generate)
    add_dependencies(kconfig_generate mini_tree_gen)
endif()
if(TARGET board_dts_generate)
    add_dependencies(board_dts_generate mini_tree_gen)
endif()
