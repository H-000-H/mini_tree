include("${CMAKE_CURRENT_LIST_DIR}/dep_fetch.cmake")

if(DEFINED MINI_TREE_TINYUSB_CMAKE_LOADED)
    return()
endif()
set(MINI_TREE_TINYUSB_CMAKE_LOADED ON)

set(MINI_TREE_TINYUSB_VERSION "0.21.0" CACHE STRING "TinyUSB git tag")
message(STATUS "mini_tree TinyUSB: ${MINI_TREE_TINYUSB_VERSION} (local-or-fetch on link)")

function(mini_tree_link_tinyusb target)
    if(NOT TARGET tinyusb)
        set(_tinyusb_source_dir "")
        if(COMMAND mini_tree_lib_source)
            mini_tree_lib_source(tinyusb _tinyusb_source_dir)
        endif()

        if(NOT _tinyusb_source_dir)
            set(MINI_TREE_TINYUSB_LOCAL_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../lib/tinyusb")
            mini_tree_dep_get(_tinyusb_source_dir
                NAME tinyusb
                LOCAL_DIR "${MINI_TREE_TINYUSB_LOCAL_DIR}"
                MARKER "src/tusb.c"
                GIT_REPOSITORY https://github.com/hathach/tinyusb
                GIT_TAG ${MINI_TREE_TINYUSB_VERSION}
            )
        endif()

        set(TINYUSB_SRC_DIR "${_tinyusb_source_dir}/src")
        # Inline the Device stack source list instead of including TinyUSB's CMakeLists
        # (it calls cmake_minimum_required inside a parent project).
        if(EXISTS "${TINYUSB_SRC_DIR}/tusb.c")
            set(TINYUSB_CORE_SRCS
                "${TINYUSB_SRC_DIR}/tusb.c"
                "${TINYUSB_SRC_DIR}/common/tusb_fifo.c"
                "${TINYUSB_SRC_DIR}/device/usbd.c"
                "${TINYUSB_SRC_DIR}/device/usbd_control.c"
                "${TINYUSB_SRC_DIR}/class/audio/audio_device.c"
                "${TINYUSB_SRC_DIR}/class/cdc/cdc_device.c"
                "${TINYUSB_SRC_DIR}/class/dfu/dfu_device.c"
                "${TINYUSB_SRC_DIR}/class/dfu/dfu_rt_device.c"
                "${TINYUSB_SRC_DIR}/class/hid/hid_device.c"
                "${TINYUSB_SRC_DIR}/class/midi/midi_device.c"
                "${TINYUSB_SRC_DIR}/class/midi/midi2_device.c"
                "${TINYUSB_SRC_DIR}/class/msc/msc_device.c"
                "${TINYUSB_SRC_DIR}/class/mtp/mtp_device.c"
                "${TINYUSB_SRC_DIR}/class/net/ecm_rndis_device.c"
                "${TINYUSB_SRC_DIR}/class/net/ncm_device.c"
                "${TINYUSB_SRC_DIR}/class/printer/printer_device.c"
                "${TINYUSB_SRC_DIR}/class/usbtmc/usbtmc_device.c"
                "${TINYUSB_SRC_DIR}/class/vendor/vendor_device.c"
                "${TINYUSB_SRC_DIR}/class/video/video_device.c"
            )
            # Filter to existing files (compatible across TinyUSB 0.16..0.21+)
            set(_existing_core_srcs "")
            foreach(_s IN LISTS TINYUSB_CORE_SRCS)
                if(EXISTS "${_s}")
                    list(APPEND _existing_core_srcs "${_s}")
                endif()
            endforeach()
            if(EXISTS "${_tinyusb_source_dir}/lib/networking/rndis_reports.c")
                list(APPEND _existing_core_srcs "${_tinyusb_source_dir}/lib/networking/rndis_reports.c")
            endif()
            set(TINYUSB_CORE_SRCS ${_existing_core_srcs})
        else()
            message(STATUS "mini_tree TinyUSB: src/tusb.c missing — empty core sources")
            set(TINYUSB_CORE_SRCS "")
        endif()

        # Optional DCD driver source relative to TinyUSB src/
        set(TINYUSB_DCD_SRCS "")
        if(DEFINED KCONFIG_DOT AND EXISTS "${KCONFIG_DOT}")
            file(STRINGS "${KCONFIG_DOT}" _tusb_dcd_line REGEX "^CONFIG_USB_TUSB_DCD_SRC=")
        else()
            set(_tusb_dcd_line "")
        endif()
        if(_tusb_dcd_line)
            string(REGEX REPLACE "^CONFIG_USB_TUSB_DCD_SRC=\"?([^\"]*)\"?$" "\\1" _tusb_dcd_src "${_tusb_dcd_line}")
            string(STRIP "${_tusb_dcd_src}" _tusb_dcd_src)
            if(_tusb_dcd_src)
                foreach(_dcd_item IN LISTS _tusb_dcd_src)
                    if(NOT EXISTS "${TINYUSB_SRC_DIR}/${_dcd_item}")
                        message(FATAL_ERROR
                            "CONFIG_USB_TUSB_DCD_SRC=\"${_dcd_item}\" 不在 ${TINYUSB_SRC_DIR} 下; "
                            "请填 TinyUSB src/ 内的 DCD 源 (如 portable/synopsys/dwc2/dcd_dwc2.c)")
                    endif()
                    list(APPEND TINYUSB_DCD_SRCS "${TINYUSB_SRC_DIR}/${_dcd_item}")
                endforeach()
                message(STATUS "mini_tree TinyUSB: DCD ${_tusb_dcd_src}")
            else()
                message(WARNING "CONFIG_USB_TINYUSB=y 但未指定 CONFIG_USB_TUSB_DCD_SRC: "
                    "只编 TinyUSB 协议栈核心, 链接 ELF 时需板级自行编入 DCD 驱动")
            endif()
        endif()

        add_library(tinyusb INTERFACE)
        target_sources(tinyusb INTERFACE ${TINYUSB_CORE_SRCS} ${TINYUSB_DCD_SRCS})
        target_include_directories(tinyusb INTERFACE
            "${TINYUSB_SRC_DIR}"
            "${_tinyusb_source_dir}/lib/networking"
        )
        if(NOT MINI_TREE_LWIP)
            target_include_directories(tinyusb INTERFACE
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../hal/usb/tusb_compat"
            )
        endif()
        message(STATUS "mini_tree TinyUSB: ${MINI_TREE_TINYUSB_VERSION} @ ${_tinyusb_source_dir}")
    endif()
    target_link_libraries(${target} PUBLIC tinyusb)
endfunction()
