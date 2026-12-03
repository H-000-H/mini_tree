# 扫描注册：dtc-lite (DRIVER_REGISTER) 与 MINI_MAGIC_REGISTER 共用。
#
# 外部工程用法：
#   include(${MINI_TREE_DIR}/cmake/mini_tree_scan.cmake)
#   mini_tree_register_scan(DIRS ${CMAKE_CURRENT_SOURCE_DIR}/my_vfs)
#   add_subdirectory(${MINI_TREE_DIR} ...)
#
# 必须在 add_subdirectory(mini_tree) 之前注册，custom command 才能拿到路径。

include_guard(GLOBAL)

set(MINI_TREE_SCAN_MODULE_DIR "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "")
get_filename_component(MINI_TREE_SCAN_ROOT "${MINI_TREE_SCAN_MODULE_DIR}/.." ABSOLUTE)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${MINI_TREE_SCAN_MODULE_DIR}/../tools/gen_magic_defs.py")

function(mini_tree_register_scan)
    cmake_parse_arguments(ARG "" "" "DIRS;FILES" ${ARGN})

    set(_dirs "")
    foreach(_dir IN LISTS ARG_DIRS)
        get_filename_component(_abs "${_dir}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND _dirs "${_abs}")
    endforeach()

    set(_files "")
    foreach(_file IN LISTS ARG_FILES)
        get_filename_component(_abs "${_file}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        list(APPEND _files "${_abs}")
    endforeach()

    set_property(GLOBAL APPEND PROPERTY MINI_TREE_SCAN_DIRS ${_dirs})
    set_property(GLOBAL APPEND PROPERTY MINI_TREE_SCAN_FILES ${_files})
endfunction()

function(mini_tree_collect_scan OUT_DIRS OUT_FILES OUT_DEPS)
    get_property(_dirs GLOBAL PROPERTY MINI_TREE_SCAN_DIRS)
    get_property(_files GLOBAL PROPERTY MINI_TREE_SCAN_FILES)
    list(REMOVE_DUPLICATES _dirs)
    list(REMOVE_DUPLICATES _files)

    set(_deps ${_files})
    foreach(_dir IN LISTS _dirs)
        if(IS_DIRECTORY "${_dir}")
            file(GLOB_RECURSE _glob CONFIGURE_DEPENDS
                "${_dir}/*.h" "${_dir}/*.c" "${_dir}/*.hpp" "${_dir}/*.cpp")
            list(APPEND _deps ${_glob})
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _deps)

    set(${OUT_DIRS} "${_dirs}" PARENT_SCOPE)
    set(${OUT_FILES} "${_files}" PARENT_SCOPE)
    set(${OUT_DEPS} "${_deps}" PARENT_SCOPE)
endfunction()

# 生成 MINI_MAGIC_DEFINITIONS (configure 期)，结果通过 OUT_VAR 返回。
function(mini_tree_generate_magic_defs OUT_VAR PYTHON_EXECUTABLE)
    mini_tree_collect_scan(_dirs _files _deps)

    set(_out_dir "${CMAKE_BINARY_DIR}/generated/magic")
    set(_out "${_out_dir}/mini_magic_defs.cmake")
    file(MAKE_DIRECTORY "${_out_dir}")

    # USB 目录可能因裁剪没进 dtc 扫描，但 vfs-usb.h 的魔数仍需生成。
    set(_magic_dirs ${_dirs})
    foreach(_extra "${MINI_TREE_SCAN_ROOT}/vfs/usb" "${MINI_TREE_SCAN_ROOT}/bus/usb")
        if(IS_DIRECTORY "${_extra}")
            list(APPEND _magic_dirs "${_extra}")
        endif()
    endforeach()

    execute_process(
        COMMAND "${PYTHON_EXECUTABLE}"
                "${MINI_TREE_SCAN_MODULE_DIR}/../tools/gen_magic_defs.py"
                ${_magic_dirs} ${_files}
                --root "${MINI_TREE_SCAN_ROOT}"
                --output "${_out}"
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _stdout
        ERROR_VARIABLE _stderr
    )
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "gen_magic_defs.py failed:\n${_stdout}${_stderr}")
    endif()

    include("${_out}")
    set(${OUT_VAR} "${MINI_MAGIC_DEFINITIONS}" PARENT_SCOPE)
endfunction()
