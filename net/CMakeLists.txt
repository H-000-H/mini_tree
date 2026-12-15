# lwIP port layer and optional network transports.

get_filename_component(MINI_TREE_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
include("${MINI_TREE_ROOT}/cmake/coremqtt.cmake")

set(_net_gen_cfg "${CMAKE_BINARY_DIR}/generated/board/mini_tree/dt_config_gen.h")
set(_ethif_srcs "port/ethif/*.c")
if(EXISTS "${_net_gen_cfg}")
    file(STRINGS "${_net_gen_cfg}" _eth_zero REGEX "^#define DTC_GEN_COUNT_MT_ETH +0$")
    if(_eth_zero)
        set(_ethif_srcs "")
    endif()
endif()

file(GLOB MINI_TREE_NET_PORT_SRCS
    port/*.c
    ${_ethif_srcs}
    port/pppif/*.c
    port/tcp/*.c
    port/transport_glue/*.c)

if(DEFINED MINI_TREE_DOTCONFIG)
    set(_dotconfig "${MINI_TREE_DOTCONFIG}")
else()
    set(_dotconfig "${MINI_TREE_ROOT}/.config")
endif()

set(_mqtt "")
set(_usb_net "")
if(EXISTS "${_dotconfig}")
    file(STRINGS "${_dotconfig}" _mqtt    REGEX "^CONFIG_NET_MQTT_USE_COREMQTT=y$")
    file(STRINGS "${_dotconfig}" _usb_net REGEX "^CONFIG_USB_NET=y$")
endif()

add_library(mini_tree_net STATIC
    sys/sys_arch.c
    ${MINI_TREE_NET_PORT_SRCS}
    port/pppif/pppif.h
    port/transport_glue/transport_glue.h
    port/transport_glue/transport_glue.c
    port/net_error.h)

if(_mqtt)
    target_sources(mini_tree_net PRIVATE
        port/mqtt/mqtt_client.h
        port/mqtt/mqtt_client.c
        port/mqtt/core_mqtt_config.h)
endif()

set(_usb_net_ok 0)
if(_usb_net)
    set(_usb_net_ok 1)
    if(EXISTS "${_net_gen_cfg}")
        file(STRINGS "${_net_gen_cfg}" _ecm_zero REGEX "^#define DTC_GEN_COUNT_MT_USB_CDC_ECM +0$")
        if(_ecm_zero)
            set(_usb_net_ok 0)
        endif()
    endif()
endif()

if(_usb_net_ok)
    target_sources(mini_tree_net PRIVATE
        port/usb/usbethif.h
        port/usb/usbethif.c)
    target_include_directories(mini_tree_net PRIVATE
        "${MINI_TREE_ROOT}/board/define/vfs"
        "${MINI_TREE_ROOT}/hal/usb"
        "${MINI_TREE_ROOT}/vfs/usb")
endif()

target_include_directories(mini_tree_net PUBLIC
    "${MINI_TREE_ROOT}"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/port"
    "${MINI_TREE_ROOT}/core/include"
    "${MINI_TREE_ROOT}/arch/include"
    "${MINI_TREE_ROOT}/mini-log/inc"
    "${MINI_TREE_ROOT}/algorithm/buffer"
    "${MINI_TREE_ROOT}/board/include"
    "${MINI_TREE_ROOT}/board/define/vfs"
    "${MINI_TREE_ROOT}/hal/eth"
    "${MINI_TREE_ROOT}/vfs/eth"
    "${MINI_TREE_ROOT}/hal/gpio"
    "${MINI_TREE_ROOT}/system/include"
    "${MINI_TREE_ROOT}/time_slice/task"
    "${CMAKE_BINARY_DIR}/generated/kconfig/mini_tree"
    "${CMAKE_BINARY_DIR}/generated/board/mini_tree")

mini_tree_link_lwip(mini_tree_net "${CMAKE_CURRENT_SOURCE_DIR}")

# Export lwIP and lwipopts.h through mini_tree so standalone consumers get them.
if(TARGET mini_tree AND TARGET mini_tree_lwip)
    get_target_property(_lwip_incs mini_tree_lwip INTERFACE_INCLUDE_DIRECTORIES)
    if(_lwip_incs)
        target_include_directories(mini_tree PUBLIC ${_lwip_incs})
    endif()
    target_include_directories(mini_tree PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

if(_mqtt)
    mini_tree_link_coremqtt(mini_tree_net "${CMAKE_CURRENT_SOURCE_DIR}/port/mqtt")
endif()

include("${CMAKE_CURRENT_SOURCE_DIR}/local.cmake" OPTIONAL)
