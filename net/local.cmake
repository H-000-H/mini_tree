# Optional net extensions (tls/https/mqtts/http/broker), included by
# net/CMakeLists.txt when present. 对应配置项统一在根 Kconfig.mini_tree
# (if LWIP 内), 默认全部关闭, 按需在 .config 中显式开启。

if(NOT DEFINED MINI_TREE_ROOT)
    set(MINI_TREE_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
endif()
include("${MINI_TREE_ROOT}/cmake/corehttp.cmake")
include("${MINI_TREE_ROOT}/cmake/mbedtls.cmake")

# mbedtls 2.28 的 cmake_minimum_required(2.8) 低于 CMake 3.27+ 兼容下限,
# 注入策略版本下限 (仅影响其后 add_subdirectory 的 mbedtls 子项目)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# .config 桥接: bool 未选中时文件内为 "# CONFIG_XXX is not set", 选中时无该行
if(DEFINED MINI_TREE_DOTCONFIG)
    set(MINI_TREE_NET_DOTCONFIG "${MINI_TREE_DOTCONFIG}")
else()
    set(MINI_TREE_NET_DOTCONFIG "${CMAKE_CURRENT_SOURCE_DIR}/../.config")
endif()
if(EXISTS "${MINI_TREE_NET_DOTCONFIG}")
    file(STRINGS "${MINI_TREE_NET_DOTCONFIG}" _net_local_mqtt_on REGEX "^CONFIG_NET_MQTT_USE_COREMQTT=y$")
    file(STRINGS "${MINI_TREE_NET_DOTCONFIG}" _net_local_mqtts_on REGEX "^CONFIG_NET_MQTTS_USE_COREMQTT=y$")
    file(STRINGS "${MINI_TREE_NET_DOTCONFIG}" _net_local_corehttp_on REGEX "^CONFIG_NET_HTTP_USE_COREHTTP=y$")
    file(STRINGS "${MINI_TREE_NET_DOTCONFIG}" _net_local_altcp_tls_on REGEX "^CONFIG_LWIP_ALTCP_TLS=y$")
    file(STRINGS "${MINI_TREE_NET_DOTCONFIG}" _net_local_altcp_tls_mbedtls_on REGEX "^CONFIG_LWIP_ALTCP_TLS_MBEDTLS=y$")
else()
    set(_net_local_mqtt_on "")
    set(_net_local_mqtts_on "")
    set(_net_local_corehttp_on "")
    set(_net_local_altcp_tls_on "")
    set(_net_local_altcp_tls_mbedtls_on "")
endif()

# HTTP Client (明文, coreHTTP 薄包装): 依赖 coreHTTP 头与源, 只有显式开启时才编入
if(_net_local_corehttp_on)
    target_sources(mini_tree_net PRIVATE
        port/http/http_client.h
        port/http/http_client.c
    )
endif()

# MQTT Broker (明文服务端, 依赖 coreMQTT; 随 NET_MQTT_USE_COREMQTT 门控, 关闭时不编入)
if(_net_local_mqtt_on)
    target_sources(mini_tree_net PRIVATE
        port/mqtt_broker/mqtt_broker.h
        port/mqtt_broker/mqtt_broker.c
    )
endif()

# 加密通道 (altcp_tls 直连封装): tls 底座 + https/mqtts 包装层 + mbedtls 配置
if(_net_local_altcp_tls_on)
    target_sources(mini_tree_net PRIVATE
        port/tls/tls_client.h
        port/tls/tls_client.c
        port/tls/mbedtls_config.h
        port/https/https_client.h
        port/https/https_client.c
    )
    # MQTTS 依赖 coreMQTT + altcp_tls + NET_MQTTS_USE_COREMQTT 显式开启
    if(_net_local_mqtt_on AND _net_local_mqtts_on)
        target_sources(mini_tree_net PRIVATE
            port/mqtts/mqtts_client.h
            port/mqtts/mqtts_client.c
        )
    endif()
    if(_net_local_altcp_tls_mbedtls_on)
        mini_tree_link_mbedtls(mini_tree_net "${CMAKE_CURRENT_SOURCE_DIR}/port/tls")

        # Handshake buffer size from CONFIG_TLS_CONTENT_LEN, applied to both sides.
        set(_tls_content_len 2048)
        if(EXISTS "${MINI_TREE_NET_DOTCONFIG}")
            file(STRINGS "${MINI_TREE_NET_DOTCONFIG}" _tls_content_line
                 REGEX "^CONFIG_TLS_CONTENT_LEN=[0-9]+$")
            if(_tls_content_line)
                string(REGEX REPLACE "^CONFIG_TLS_CONTENT_LEN=([0-9]+)$" "\\1"
                       _tls_content_len "${_tls_content_line}")
            endif()
        endif()
        target_compile_definitions(mini_tree_net PUBLIC
            "MBEDTLS_SSL_MAX_CONTENT_LEN=${_tls_content_len}")
        foreach(_mb_tgt mini_tree_mbedtls_mbedtls mini_tree_mbedtls_mbedx509
                        mini_tree_mbedtls_mbedcrypto)
            if(TARGET ${_mb_tgt})
                target_compile_definitions(${_mb_tgt} PUBLIC
                    "MBEDTLS_SSL_MAX_CONTENT_LEN=${_tls_content_len}")
            endif()
        endforeach()
    endif()
endif()

# coreHTTP: HTTP/HTTPS 共用 (https 传输直连 altcp_tls, 不经 transport_glue)
if(_net_local_corehttp_on)
    mini_tree_link_corehttp(mini_tree_net "${CMAKE_CURRENT_SOURCE_DIR}/port/http")
endif()
