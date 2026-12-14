# mini-tree build module: registration, code generation and shared source lists.
#
# A board/product project only needs mini_tree_register() before including this
# project; everything else (device tree, DRIVER_REGISTER scan, MINI_MAGIC_REGISTER
# scan, vendor headers) is derived from it.

include_guard(GLOBAL)

get_filename_component(MINI_TREE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# Root directory for sources pulled by mini_tree_register(LIB <name> <url>).
# Empty => <dir-of-the-calling-CMakeLists>/lib, created if missing.
# Set it before configuring to override, e.g. -DMINI_TREE_DEPS_DIR=~/deps.
set(MINI_TREE_DEPS_DIR "" CACHE PATH "Root for URL-based LIB dependencies")

# Resolve a Python 3 interpreter for tools/deps/fetch_deps.py.
function(_mini_tree_python out_var)
    if(Python3_EXECUTABLE)
        set(${out_var} "${Python3_EXECUTABLE}" PARENT_SCOPE)
        return()
    endif()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(${out_var} "${Python3_EXECUTABLE}" PARENT_SCOPE)
        return()
    endif()
    find_program(_mini_tree_python_bin NAMES python3 python)
    if(NOT _mini_tree_python_bin)
        message(FATAL_ERROR
            "mini_tree: URL dependency needs Python 3, but neither python3 nor python was found")
    endif()
    set(${out_var} "${_mini_tree_python_bin}" PARENT_SCOPE)
endfunction()

# _mini_tree_fetch_dep(<out_dir> NAME <name> URL <url>[#ref])
# Clone at configure time; the helper script skips already-present checkouts.
function(_mini_tree_fetch_dep out_dir)
    cmake_parse_arguments(FETCH "" "NAME;URL" "" ${ARGN})
    if(NOT FETCH_NAME OR NOT FETCH_URL)
        message(FATAL_ERROR "_mini_tree_fetch_dep: NAME and URL are required")
    endif()

    if(MINI_TREE_DEPS_DIR)
        set(_dest "${MINI_TREE_DEPS_DIR}")
    else()
        # CMAKE_CURRENT_SOURCE_DIR is the directory of the CMakeLists that
        # called mini_tree_register(), not mini-tree's own source tree.
        set(_dest "${CMAKE_CURRENT_SOURCE_DIR}/lib")
    endif()

    _mini_tree_python(_py)
    execute_process(
        COMMAND "${_py}" "${MINI_TREE_SOURCE_DIR}/tools/deps/fetch_deps.py"
                "${FETCH_URL}" --name "${FETCH_NAME}" --dest "${_dest}"
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _stdout
        ERROR_VARIABLE _stderr)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR
            "mini_tree_register(LIB ${FETCH_NAME} ${FETCH_URL}): fetch failed (rc=${_rc})\n"
            "${_stderr}")
    endif()
    if(_stderr)
        string(STRIP "${_stderr}" _stderr)
        message(STATUS "${_stderr}")
    endif()
    if(NOT _stdout)
        message(FATAL_ERROR
            "mini_tree_register(LIB ${FETCH_NAME} ${FETCH_URL}): fetcher returned no path")
    endif()
    string(STRIP "${_stdout}" _resolved)
    set(${out_dir} "${_resolved}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# mini_tree_register(
#     [DTS        <file>...]       # board entry DTS; the first one is compiled,
#                                  # additional files are watched as dependencies
#     [DTSI       <file|dir>...]   # external dtsi fragments (files, or directories
#                                  # expanded to *.dtsi)
#     [BINDINGS_DIR <dir>]         # dt-bindings root
#     [DRIVERS    <dir>...]        # vfs + product drivers (same registration macros)
#     [DRIVER_FILES <file>...]     # individual files to scan for registrations
#     [VENDOR_INC_DIRS <dir>...]   # vendor HAL include paths for dtc-lite -I
#     [VENDOR_DEFINES  <macro>...] # vendor defines for dtc-lite -D
# )
#
# DTS/DTSI describe the device tree in the usual Linux way: one board .dts that
# includes any number of .dtsi fragments.  DTS and DTSI may point outside this
# repository.  VFS and product drivers are not distinguished here because both
# use the same DRIVER_REGISTER / MINI_MAGIC_REGISTER scan.
#
# May be called more than once; lists accumulate.
# ---------------------------------------------------------------------------
function(mini_tree_register)
    cmake_parse_arguments(REG ""
        "BINDINGS_DIR"
        "DTS;DTSI;DRIVERS;DRIVER_FILES;VENDOR_INC_DIRS;VENDOR_DEFINES;LIB"
        ${ARGN})

    if(REG_BINDINGS_DIR)
        get_filename_component(_abs "${REG_BINDINGS_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        set_property(GLOBAL PROPERTY MINI_TREE_REG_BINDINGS_DIR "${_abs}")
    endif()

    foreach(_list DTS DTSI DRIVERS DRIVER_FILES VENDOR_INC_DIRS)
        foreach(_path IN LISTS REG_${_list})
            get_filename_component(_abs "${_path}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
            set_property(GLOBAL APPEND PROPERTY "MINI_TREE_REG_${_list}" "${_abs}")
        endforeach()
    endforeach()
    set_property(GLOBAL APPEND PROPERTY MINI_TREE_REG_VENDOR_DEFINES ${REG_VENDOR_DEFINES})

    # LIB is a flat <name> <path> pair list, e.g.
    #   mini_tree_register(LIB freertos /path/to/FreeRTOS-Kernel
    #                      LIB cjson    https://github.com/example/cJSON.git)
    # A git URL is cloned by tools/deps/fetch_deps.py into MINI_TREE_DEPS_DIR
    # (default: <calling-project>/lib); <url>#<ref> selects a branch/tag/commit.
    set(_libs ${REG_LIB})
    list(LENGTH _libs _lib_count)
    math(EXPR _lib_rem "${_lib_count} % 2")
    if(_lib_rem)
        message(FATAL_ERROR "mini_tree_register(LIB ...): expected <name> <path-or-url> pairs")
    endif()
    while(_libs)
        list(POP_FRONT _libs _lib_name)
        list(POP_FRONT _libs _lib_src)
        string(TOLOWER "${_lib_name}" _lib_key)
        if(_lib_src MATCHES "^(https?://|git://|ssh://|git@|file://)")
            _mini_tree_fetch_dep(_lib_abs NAME "${_lib_name}" URL "${_lib_src}")
        else()
            get_filename_component(_lib_abs "${_lib_src}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
        set_property(GLOBAL APPEND PROPERTY MINI_TREE_REG_LIBS "${_lib_key}=${_lib_abs}")
    endwhile()
endfunction()

# mini_tree_lib_source(<name> <out_var>)
function(mini_tree_lib_source NAME OUT_VAR)
    string(TOLOWER "${NAME}" _key)
    get_property(_libs GLOBAL PROPERTY MINI_TREE_REG_LIBS)
    set(_src "")
    foreach(_entry IN LISTS _libs)
        string(FIND "${_entry}" "=" _pos)
        if(_pos GREATER 0)
            string(SUBSTRING "${_entry}" 0 ${_pos} _name)
            math(EXPR _src_pos "${_pos} + 1")
            string(SUBSTRING "${_entry}" ${_src_pos} -1 _value)
            if(_name STREQUAL _key)
                set(_src "${_value}")
            endif()
        endif()
    endforeach()
    set(${OUT_VAR} "${_src}" PARENT_SCOPE)
endfunction()

# mini_tree_registered_libs(<out_var>) -> list of "name=path" entries.
function(mini_tree_registered_libs OUT_VAR)
    get_property(_libs GLOBAL PROPERTY MINI_TREE_REG_LIBS)
    set(${OUT_VAR} "${_libs}" PARENT_SCOPE)
endfunction()

# mini_tree_registered_os(<out_name> <out_source>)
# Returns freertos / rtthread / mini-os / "" (BARE).
function(mini_tree_registered_os OUT_NAME OUT_SOURCE)
    set(_found "")
    set(_source "")
    foreach(_candidate
            FreeRTOS rt-thread rtthread rt-nano rtthread-nano rt_nano rt-thread-nano
            mini-os mini_os)
        mini_tree_lib_source("${_candidate}" _src)
        if(_src)
            if(_found)
                message(FATAL_ERROR
                    "mini_tree_register: more than one RTOS registered (${_found} and ${_candidate})")
            endif()
            if(_candidate MATCHES "^(rt-thread|rtthread|rt-nano|rtthread-nano|rt_nano|rt-thread-nano)$")
                set(_found "rtthread")
            elseif(_candidate MATCHES "^mini")
                set(_found "mini-os")
            else()
                set(_found "freertos")
            endif()
            set(_source "${_src}")
        endif()
    endforeach()
    set(${OUT_NAME} "${_found}" PARENT_SCOPE)
    set(${OUT_SOURCE} "${_source}" PARENT_SCOPE)
endfunction()

# Resolve registered values plus in-tree defaults into the caller's scope.
function(mini_tree_collect)
    get_property(_dts        GLOBAL PROPERTY MINI_TREE_REG_DTS)
    get_property(_dtsi       GLOBAL PROPERTY MINI_TREE_REG_DTSI)
    get_property(_bindings   GLOBAL PROPERTY MINI_TREE_REG_BINDINGS_DIR)
    get_property(_drivers    GLOBAL PROPERTY MINI_TREE_REG_DRIVERS)
    get_property(_driver_files GLOBAL PROPERTY MINI_TREE_REG_DRIVER_FILES)
    get_property(_vendor_inc GLOBAL PROPERTY MINI_TREE_REG_VENDOR_INC_DIRS)
    get_property(_vendor_def GLOBAL PROPERTY MINI_TREE_REG_VENDOR_DEFINES)

    if(NOT _dts)
        set(_dts "${MINI_TREE_SOURCE_DIR}/board/dts/board.dts")
    endif()
    list(GET _dts 0 _dts_entry)

    # Infer dtsi / dt-bindings from the board DTS layout when not registered:
    #   board/dts/board.dts -> board/dtsi and board/dt-bindings
    get_filename_component(_dts_dir "${_dts_entry}" DIRECTORY)
    get_filename_component(_dts_parent "${_dts_dir}" DIRECTORY)
    if(NOT _dtsi)
        if(IS_DIRECTORY "${_dts_parent}/dtsi")
            set(_dtsi "${_dts_parent}/dtsi")
        elseif(IS_DIRECTORY "${_dts_dir}")
            set(_dtsi "${_dts_dir}")
        else()
            set(_dtsi "${MINI_TREE_SOURCE_DIR}/board/dtsi")
        endif()
    endif()
    if(NOT _bindings)
        if(IS_DIRECTORY "${_dts_parent}/dt-bindings")
            set(_bindings "${_dts_parent}/dt-bindings")
        else()
            set(_bindings "${MINI_TREE_SOURCE_DIR}/board/dt-bindings")
        endif()
    endif()

    # Expand DTSI inputs: directories contribute every *.dtsi they contain.
    set(_dtsi_files "")
    set(_dtsi_dirs "")
    foreach(_item IN LISTS _dtsi)
        if(IS_DIRECTORY "${_item}")
            list(APPEND _dtsi_dirs "${_item}")
            if(CMAKE_SCRIPT_MODE_FILE)
                file(GLOB _found "${_item}/*.dtsi")
            else()
                file(GLOB _found CONFIGURE_DEPENDS "${_item}/*.dtsi")
            endif()
            list(APPEND _dtsi_files ${_found})
        elseif(EXISTS "${_item}")
            get_filename_component(_parent "${_item}" DIRECTORY)
            list(APPEND _dtsi_dirs "${_parent}")
            list(APPEND _dtsi_files "${_item}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _dtsi_files)
    list(REMOVE_DUPLICATES _dtsi_dirs)

    # In-tree vfs/bus/product-driver directories are scanned by default.
    file(GLOB _in_tree
        LIST_DIRECTORIES true
        "${MINI_TREE_SOURCE_DIR}/drivers/*/src"
        "${MINI_TREE_SOURCE_DIR}/drivers/*/include"
        "${MINI_TREE_SOURCE_DIR}/vfs/*"
        "${MINI_TREE_SOURCE_DIR}/bus/*")
    set(_scan_dirs ${_in_tree} ${_drivers})
    if(NOT MINI_TREE_USB)
        list(FILTER _scan_dirs EXCLUDE REGEX "/usb$")
    endif()
    list(REMOVE_DUPLICATES _scan_dirs)

    set(_deps ${_driver_files})
    foreach(_dir IN LISTS _scan_dirs)
        if(IS_DIRECTORY "${_dir}")
            if(CMAKE_SCRIPT_MODE_FILE)
                file(GLOB_RECURSE _found
                    "${_dir}/*.h" "${_dir}/*.c" "${_dir}/*.hpp" "${_dir}/*.cpp")
            else()
                file(GLOB_RECURSE _found CONFIGURE_DEPENDS
                    "${_dir}/*.h" "${_dir}/*.c" "${_dir}/*.hpp" "${_dir}/*.cpp")
            endif()
            list(APPEND _deps ${_found})
        endif()
    endforeach()
    if(NOT CMAKE_SCRIPT_MODE_FILE)
        foreach(_file IN LISTS _driver_files)
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_file}")
        endforeach()
    endif()
    list(REMOVE_DUPLICATES _deps)

    set(MINI_TREE_DTS              "${_dts_entry}"    PARENT_SCOPE)
    set(MINI_TREE_DTS_FILES        "${_dts}"          PARENT_SCOPE)
    set(MINI_TREE_DTSI_FILES       "${_dtsi_files}"   PARENT_SCOPE)
    set(MINI_TREE_DTSI_DIRS        "${_dtsi_dirs}"    PARENT_SCOPE)
    set(MINI_TREE_BINDINGS_DIR     "${_bindings}"     PARENT_SCOPE)
    set(MINI_TREE_SCAN_DIRS        "${_scan_dirs}"    PARENT_SCOPE)
    set(MINI_TREE_SCAN_FILES       "${_driver_files}" PARENT_SCOPE)
    set(MINI_TREE_SCAN_DEPS        "${_deps}"         PARENT_SCOPE)
    set(MINI_TREE_VENDOR_INC_DIRS  "${_vendor_inc}"   PARENT_SCOPE)
    set(MINI_TREE_VENDOR_DEFINES   "${_vendor_def}"   PARENT_SCOPE)
endfunction()

# Read CONFIG_<symbol>=y from KCONFIG_DOT into OUT_VAR (ON/OFF).
function(mini_tree_kconfig_bool OUT_VAR SYMBOL)
    set(_hit "")
    if(DEFINED KCONFIG_DOT AND EXISTS "${KCONFIG_DOT}")
        file(STRINGS "${KCONFIG_DOT}" _hit REGEX "^CONFIG_${SYMBOL}=y$")
    endif()
    if(_hit)
        set(${OUT_VAR} ON PARENT_SCOPE)
    else()
        set(${OUT_VAR} OFF PARENT_SCOPE)
    endif()
endfunction()

function(_mini_tree_make_dir OUT_VAR)
    set(_dirs "")
    foreach(_dir IN LISTS ARGN)
        if(IS_DIRECTORY "${_dir}")
            list(APPEND _dirs "${_dir}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _dirs)
    set(${OUT_VAR} "${_dirs}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# mini_tree_codegen(<kconfig|esp>)
#
# Generates config.h, the board device table, and MINI_MAGIC_REGISTER definitions.
# Results are returned in the caller's scope:
#   MINI_TREE_KCONFIG_GEN_DIR  MINI_TREE_BOARD_GEN_DIR
#   MINI_TREE_BOARD_GEN_SRCS   MINI_TREE_MAGIC_DEFINITIONS
#   MINI_TREE_GEN_TARGET (non-ESP only)
# ---------------------------------------------------------------------------
function(mini_tree_codegen MODE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    set(_gen          "${CMAKE_BINARY_DIR}/generated")
    set(_kconfig_dir  "${_gen}/kconfig/mini_tree")
    set(_board_dir    "${_gen}/board/mini_tree")
    set(_magic_dir    "${_gen}/magic")
    file(MAKE_DIRECTORY "${_kconfig_dir}" "${_board_dir}" "${_magic_dir}")

    set(_board_srcs
        "${_board_dir}/board_devtable.c"
        "${_board_dir}/board_probe.c")
    set(_board_hdrs
        "${_board_dir}/board_nodes.h"
        "${_board_dir}/board_devtable.h"
        "${_board_dir}/board_handles.h"
        "${_board_dir}/dt_config_gen.h")
    set(_board_used "${_board_dir}/dt_used_drivers.txt")
    set(_config_h   "${_kconfig_dir}/config.h")

    set(MINI_TREE_KCONFIG_GEN_DIR  "${_kconfig_dir}"  PARENT_SCOPE)
    set(MINI_TREE_BOARD_GEN_DIR    "${_board_dir}"    PARENT_SCOPE)
    set(MINI_TREE_BOARD_GEN_SRCS   "${_board_srcs}"   PARENT_SCOPE)
    set(MINI_TREE_MAGIC_DEFINITIONS ""                PARENT_SCOPE)

    # ESP-IDF includes this file in script mode while resolving requirements;
    # build-system commands are not scriptable there.
    if(CMAKE_SCRIPT_MODE_FILE)
        return()
    endif()

    # MINI_MAGIC_REGISTER -> MINI_IOTCAL_MAGIC_* compile definitions (configure time).
    set(_magic_file "${_magic_dir}/mini_magic_defs.cmake")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${MINI_TREE_SOURCE_DIR}/tools/gen/gen_magic_defs.py"
                ${MINI_TREE_SCAN_DIRS} ${MINI_TREE_SCAN_FILES}
                --root "${MINI_TREE_SOURCE_DIR}"
                --output "${_magic_file}"
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _stdout
        ERROR_VARIABLE _stderr)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "gen_magic_defs.py failed:\n${_stdout}${_stderr}")
    endif()
    include("${_magic_file}")
    set(MINI_TREE_MAGIC_DEFINITIONS "${MINI_MAGIC_DEFINITIONS}" PARENT_SCOPE)

    # ---- config.h ----
    if(MODE STREQUAL "esp")
        add_custom_command(
            OUTPUT "${_config_h}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_kconfig_dir}"
            COMMAND "${CMAKE_COMMAND}" -E echo "#pragma once" > "${_config_h}"
            COMMAND "${CMAKE_COMMAND}" -E echo "#include \"sdkconfig.h\"" >> "${_config_h}"
            COMMENT "Generating config.h forwarder (ESP-IDF)"
            VERBATIM)
    else()
        set(_genconfig_os_args "")
        if(MINI_TREE_OS_GENCONFIG)
            set(_genconfig_os_args --os "${MINI_TREE_OS_GENCONFIG}")
        endif()
        add_custom_command(
            OUTPUT "${_config_h}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_kconfig_dir}"
            COMMAND "${Python3_EXECUTABLE}" "${MINI_TREE_SOURCE_DIR}/tools/kconfig/genconfig.py"
                    "${MINI_TREE_SOURCE_DIR}/Kconfig.non_esp" "${_kconfig_dir}"
                    --config "${KCONFIG_DOT}" ${_genconfig_os_args}
            DEPENDS
                "${MINI_TREE_SOURCE_DIR}/Kconfig.non_esp"
                "${MINI_TREE_SOURCE_DIR}/Kconfig.mini_tree"
                "${MINI_TREE_SOURCE_DIR}/tools/kconfig/genconfig.py"
                "${KCONFIG_DOT}"
            COMMENT "Generating mini_tree config.h"
            WORKING_DIRECTORY "${MINI_TREE_SOURCE_DIR}"
            VERBATIM)
    endif()

    # ---- device tree + driver table ----
    # MINI_TREE_DTC_INC_DIRS is an internal bucket (e.g. ESP-IDF headers);
    # VENDOR_INC_DIRS comes from the board's mini_tree_register() call.
    set(_dtc_inc_dirs ${MINI_TREE_VENDOR_INC_DIRS} ${MINI_TREE_DTC_INC_DIRS})
    get_filename_component(_bindings_parent "${MINI_TREE_BINDINGS_DIR}" DIRECTORY)
    list(APPEND _dtc_inc_dirs "${_bindings_parent}")
    list(APPEND _dtc_inc_dirs ${MINI_TREE_DTSI_DIRS})
    foreach(_dts IN LISTS MINI_TREE_DTS_FILES)
        get_filename_component(_dir "${_dts}" DIRECTORY)
        list(APPEND _dtc_inc_dirs "${_dir}")
    endforeach()

    set(_dtc_inc_existing "")
    foreach(_dir IN LISTS _dtc_inc_dirs)
        if(IS_DIRECTORY "${_dir}")
            list(APPEND _dtc_inc_existing "${_dir}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _dtc_inc_existing)

    # Same split as the include dirs: board defines vs internal (e.g. IDF target).
    set(_dtc_args "")
    foreach(_def IN LISTS MINI_TREE_VENDOR_DEFINES MINI_TREE_DTC_DEFINES)
        list(APPEND _dtc_args "-D${_def}")
    endforeach()

    # Include dirs go through a file so the command line stays short on Windows.
    set(_dtc_inc_file "${_board_dir}/dtc_includes.txt")
    set(_dtc_inc_text "")
    foreach(_dir IN LISTS _dtc_inc_existing)
        string(APPEND _dtc_inc_text "${_dir}\n")
    endforeach()
    set(_dtc_inc_old "")
    if(EXISTS "${_dtc_inc_file}")
        file(READ "${_dtc_inc_file}" _dtc_inc_old)
    endif()
    if(NOT _dtc_inc_old STREQUAL _dtc_inc_text)
        file(WRITE "${_dtc_inc_file}" "${_dtc_inc_text}")
    endif()

    # Keep the command line short on Windows by scanning in-tree relative paths.
    set(_scan_args "")
    foreach(_dir IN LISTS MINI_TREE_SCAN_DIRS MINI_TREE_SCAN_FILES)
        if(IS_ABSOLUTE "${_dir}" AND "${_dir}" MATCHES "^${MINI_TREE_SOURCE_DIR}/")
            file(RELATIVE_PATH _rel "${MINI_TREE_SOURCE_DIR}" "${_dir}")
            list(APPEND _scan_args "${_rel}")
        else()
            list(APPEND _scan_args "${_dir}")
        endif()
    endforeach()

    file(GLOB _dtc_py "${MINI_TREE_SOURCE_DIR}/tools/dts/dtc_lite/*.py")
    file(GLOB_RECURSE _bindings "${MINI_TREE_BINDINGS_DIR}/*.h")

    # Configure 期先生成一次板级表与 dt_used_drivers.txt，保证首次构建即可按 DTS 裁剪源码
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${MINI_TREE_SOURCE_DIR}/tools/dts/dtc-lite.py"
                "${MINI_TREE_DTS}" "${_board_dir}" ${_dtc_args}
                --include-file "${_dtc_inc_file}" ${_scan_args}
        WORKING_DIRECTORY "${MINI_TREE_SOURCE_DIR}"
        RESULT_VARIABLE _dtc_rc
        OUTPUT_VARIABLE _dtc_stdout
        ERROR_VARIABLE _dtc_stderr)
    if(NOT _dtc_rc EQUAL 0)
        message(FATAL_ERROR "dtc-lite.py failed (rc=${_dtc_rc}):\n${_dtc_stdout}${_dtc_stderr}")
    endif()

    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${MINI_TREE_SOURCE_DIR}/tools/dts/dtc-lite.py"
        ${_dtc_py}
        ${MINI_TREE_DTS_FILES}
        ${MINI_TREE_DTSI_FILES}
        ${_bindings}
        ${MINI_TREE_SCAN_DEPS})

    add_custom_command(
        OUTPUT ${_board_srcs} ${_board_hdrs} "${_board_used}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_board_dir}"
        COMMAND "${Python3_EXECUTABLE}" "${MINI_TREE_SOURCE_DIR}/tools/dts/dtc-lite.py"
                "${MINI_TREE_DTS}" "${_board_dir}" ${_dtc_args}
                --include-file "${_dtc_inc_file}" ${_scan_args}
        DEPENDS
            "${MINI_TREE_SOURCE_DIR}/tools/dts/dtc-lite.py"
            ${_dtc_py}
            "${_dtc_inc_file}"
            ${MINI_TREE_DTS_FILES}
            ${MINI_TREE_DTSI_FILES}
            ${_bindings}
            ${MINI_TREE_SCAN_DEPS}
        COMMENT "Compiling device tree ${MINI_TREE_DTS}"
        WORKING_DIRECTORY "${MINI_TREE_SOURCE_DIR}"
        VERBATIM)

    set_source_files_properties(${_board_srcs} PROPERTIES GENERATED TRUE)
    add_custom_target(mini_tree_gen
        DEPENDS "${_config_h}" ${_board_srcs} ${_board_hdrs})
endfunction()

# ---------------------------------------------------------------------------
# mini_tree_common_sources()
#
# HAL / board / core / system / common utilities.
# DTS-driven drivers (vfs / bus / product drivers) are resolved separately by
# mini_tree_driver_sources() from dt_used_drivers.txt.
# ---------------------------------------------------------------------------
function(mini_tree_common_sources)
    set(_hal
        "${MINI_TREE_SOURCE_DIR}/hal/gpio/hal_gpio.c"
        "${MINI_TREE_SOURCE_DIR}/hal/spi/hal_spi.c"
        "${MINI_TREE_SOURCE_DIR}/hal/uart/hal_uart.c"
        "${MINI_TREE_SOURCE_DIR}/hal/i2c/hal_i2c.c"
        "${MINI_TREE_SOURCE_DIR}/hal/can/hal_can.c"
        "${MINI_TREE_SOURCE_DIR}/hal/rtc/hal_rtc.c"
        "${MINI_TREE_SOURCE_DIR}/hal/i2s/hal_i2s.c"
        "${MINI_TREE_SOURCE_DIR}/hal/iwdg/hal_iwdg.c"
        "${MINI_TREE_SOURCE_DIR}/hal/wwdg/hal_wwdg.c"
        "${MINI_TREE_SOURCE_DIR}/hal/adc/hal_adc.c"
        "${MINI_TREE_SOURCE_DIR}/hal/dac/hal_dac.c"
        "${MINI_TREE_SOURCE_DIR}/hal/flash/hal_flash.c"
        "${MINI_TREE_SOURCE_DIR}/hal/eth/hal_eth.c"
        "${MINI_TREE_SOURCE_DIR}/hal/rng/hal_rng.c"
        "${MINI_TREE_SOURCE_DIR}/hal/crc/hal_crc.c"
        "${MINI_TREE_SOURCE_DIR}/hal/opa/hal_opa.c"
        "${MINI_TREE_SOURCE_DIR}/hal/tim/hal_tim.c"
        "${MINI_TREE_SOURCE_DIR}/hal/amp/hal_amp.c"
        "${MINI_TREE_SOURCE_DIR}/hal/system/hal_platform_safety.c")

    set(_board
        "${MINI_TREE_SOURCE_DIR}/board/src/board_device.c"
        "${MINI_TREE_SOURCE_DIR}/board/src/dev_lifecycle.c"
        "${MINI_TREE_SOURCE_DIR}/board/src/board_driver.c"
        "${MINI_TREE_SOURCE_DIR}/board/src/bus.c")

    set(_core
        "${MINI_TREE_SOURCE_DIR}/core/src/mini_backend_bare.c"
        "${MINI_TREE_SOURCE_DIR}/core/src/mini_backend_freertos.c"
        "${MINI_TREE_SOURCE_DIR}/core/src/mini_backend_mini_os.c"
        "${MINI_TREE_SOURCE_DIR}/core/src/mini_backend_rtthread.c"
        "${MINI_TREE_SOURCE_DIR}/core/src/mini_slot.c"
        "${MINI_TREE_SOURCE_DIR}/core/src/mini_time.c"
        "${MINI_TREE_SOURCE_DIR}/core/src/status.c"
        "${MINI_TREE_SOURCE_DIR}/algorithm/buffer/circle_fifo_buffer.c"
        "${MINI_TREE_SOURCE_DIR}/algorithm/buffer/double_buffer.c"
        "${MINI_TREE_SOURCE_DIR}/mini-log/src/log.c"
        "${MINI_TREE_SOURCE_DIR}/mini-log/src/crc.c"
        "${MINI_TREE_SOURCE_DIR}/mini-log/src/mini_log_port.c")
    if(MINI_TREE_EVENT_BUS)
        list(APPEND _core "${MINI_TREE_SOURCE_DIR}/core/src/event_bus.c")
    endif()

    set(_system "")
    if(MINI_TREE_SYSTEM)
        set(_system
            "${MINI_TREE_SOURCE_DIR}/system/src/system_init.c"
            "${MINI_TREE_SOURCE_DIR}/system/src/safe_state.c"
            "${MINI_TREE_SOURCE_DIR}/system/src/flash_bridge.c")
    endif()

    if(MINI_TREE_USB)
        list(APPEND _hal "${MINI_TREE_SOURCE_DIR}/hal/usb/hal_usb.c")
    endif()

    set(MINI_TREE_HAL_SRCS     "${_hal}"    PARENT_SCOPE)
    set(MINI_TREE_BOARD_SRCS   "${_board}"  PARENT_SCOPE)
    set(MINI_TREE_CORE_SRCS    "${_core}"   PARENT_SCOPE)
    set(MINI_TREE_SYSTEM_SRCS  "${_system}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# mini_tree_driver_sources(<out_var>)
#
# Resolves in-tree vfs/bus/product drivers strictly from dt_used_drivers.txt
# (generated by dtc-lite.py), plus explicit Kconfig runtime hooks.
# Also sets MINI_TREE_EXTERNAL_DRIVER_SRCS in the caller's scope for any
# matched sources outside MINI_TREE_SOURCE_DIR.
# ---------------------------------------------------------------------------
function(mini_tree_driver_sources OUT_VAR)
    file(GLOB _all_in_tree
        "${MINI_TREE_SOURCE_DIR}/vfs/*/*.c"
        "${MINI_TREE_SOURCE_DIR}/bus/*/*.c"
        "${MINI_TREE_SOURCE_DIR}/drivers/*/src/*.c")
    if(NOT MINI_TREE_USB)
        list(FILTER _all_in_tree EXCLUDE REGEX "/(vfs|bus)/usb/")
    endif()

    set(_used_file "${MINI_TREE_BOARD_GEN_DIR}/dt_used_drivers.txt")
    set(_selected "")
    set(_external "")

    if(EXISTS "${_used_file}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_used_file}")
        file(STRINGS "${_used_file}" _used)
        set(_used_norm "")
        foreach(_u IN LISTS _used)
            if(_u)
                file(TO_CMAKE_PATH "${_u}" _u_cmake)
                list(APPEND _used_norm "${_u_cmake}")
            endif()
        endforeach()

        set(_in_tree_norm "")
        foreach(_src IN LISTS _all_in_tree)
            get_filename_component(_src_real "${_src}" REALPATH)
            file(TO_CMAKE_PATH "${_src_real}" _src_cmake)
            list(APPEND _in_tree_norm "${_src_cmake}")
            if(_src_cmake IN_LIST _used_norm)
                list(APPEND _selected "${_src}")
            endif()
        endforeach()

        foreach(_u IN LISTS _used_norm)
            if(NOT (_u IN_LIST _in_tree_norm))
                list(APPEND _external "${_u}")
            endif()
        endforeach()
    else()
        set(_selected ${_all_in_tree})
    endif()

    # 运行时非 DTS 显式引用补齐:
    # - bare + xtask 调度器会调 vfs_tim_get_hal_dev()
    # - CONFIG_USB 启用时 system_init.c 会调 usb_bus_task()
    if(MINI_OS_DEFINE STREQUAL "CONFIG_OS_BARE" AND MINI_TREE_XTASK)
        list(APPEND _selected "${MINI_TREE_SOURCE_DIR}/vfs/tim/vfs-tim.c")
    endif()
    if(MINI_TREE_USB)
        list(APPEND _selected
            "${MINI_TREE_SOURCE_DIR}/bus/usb/usb_bus.c"
            "${MINI_TREE_SOURCE_DIR}/bus/usb/usb_net_cb.c")
    endif()

    list(REMOVE_DUPLICATES _selected)
    list(REMOVE_DUPLICATES _external)
    set(${OUT_VAR} "${_selected}" PARENT_SCOPE)
    set(MINI_TREE_EXTERNAL_DRIVER_SRCS "${_external}" PARENT_SCOPE)
endfunction()

# Include directories shared by every target in the tree.
function(mini_tree_includes OUT_VAR)
    file(GLOB _vfs  LIST_DIRECTORIES true "${MINI_TREE_SOURCE_DIR}/vfs/*")
    file(GLOB _bus  LIST_DIRECTORIES true "${MINI_TREE_SOURCE_DIR}/bus/*")
    file(GLOB _hal  LIST_DIRECTORIES true "${MINI_TREE_SOURCE_DIR}/hal/*")
    file(GLOB _drv  LIST_DIRECTORIES true
        "${MINI_TREE_SOURCE_DIR}/drivers/*/include"
        "${MINI_TREE_SOURCE_DIR}/drivers/*/src")

    set(_dirs
        "${MINI_TREE_SOURCE_DIR}"
        "${MINI_TREE_SOURCE_DIR}/board"
        "${MINI_TREE_SOURCE_DIR}/board/include"
        "${MINI_TREE_SOURCE_DIR}/board/define/vfs"
        "${MINI_TREE_SOURCE_DIR}/core/include"
        "${MINI_TREE_SOURCE_DIR}/arch/include"
        "${MINI_TREE_SOURCE_DIR}/system/include"
        "${MINI_TREE_SOURCE_DIR}/algorithm/buffer"
        "${MINI_TREE_SOURCE_DIR}/mini-log/inc"
        "${MINI_TREE_SOURCE_DIR}/bh"
        "${MINI_TREE_SOURCE_DIR}/bus/include"
        ${_vfs} ${_bus} ${_hal} ${_drv}
        ${HAL_INCLUDE_DIRS}
        "${MINI_TREE_KCONFIG_GEN_DIR}"
        "${MINI_TREE_BOARD_GEN_DIR}")
    if(MINI_TREE_USB)
        list(APPEND _dirs "${MINI_TREE_SOURCE_DIR}/hal/usb")
    else()
        list(FILTER _dirs EXCLUDE REGEX "/(bus|vfs|hal)/usb$")
    endif()

    _mini_tree_make_dir(_dirs ${_dirs})
    set(${OUT_VAR} "${_dirs}" PARENT_SCOPE)
endfunction()
