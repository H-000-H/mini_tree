cmake_minimum_required(VERSION 3.16)
project(mini_tree_net_host C)

# lwIP 源码: 默认复用 mini-tree 测试构建里 FetchContent 拉下来的那份。
# 换机器时若没有, 先在 test/ 下跑一次 ./run.sh --os net 18, 或用 -DLWIP_DIR=... 指定。
set(LWIP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../build/mt-net/_deps/mini_tree_fc_lwip-src"
    CACHE PATH "lwIP 源码目录")
if(NOT EXISTS "${LWIP_DIR}/src/include/lwip/init.h")
    message(FATAL_ERROR
        "找不到 lwIP 源码: ${LWIP_DIR}\n"
        "请先在 test/ 下执行 ./run.sh --os net 18 生成, 或传 -DLWIP_DIR=/path/to/lwip")
endif()

set(MT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(LWIP_CONTRIB_DIR "${LWIP_DIR}/contrib")

include("${LWIP_DIR}/src/Filelists.cmake")

# NO_SYS=1 只需要 core + ipv4 + ethernet netif; api/ 依赖 sys_arch, ppp 需要额外配置
list(FILTER lwipcore_SRCS EXCLUDE REGEX "/src/api/")
list(FILTER lwipnetif_SRCS EXCLUDE REGEX "/ppp/")
list(FILTER lwipnetif_SRCS EXCLUDE REGEX "/lowpan6")
list(FILTER lwipnetif_SRCS EXCLUDE REGEX "/bridgeif")
list(FILTER lwipnetif_SRCS EXCLUDE REGEX "/zepif")
list(FILTER lwipnetif_SRCS EXCLUDE REGEX "/6lowpan")

add_library(lwip_host STATIC ${lwipcore_SRCS} ${lwipcore4_SRCS} ${lwipnetif_SRCS})
target_include_directories(lwip_host PUBLIC
    "${LWIP_DIR}/src/include"
    "${CMAKE_CURRENT_SOURCE_DIR}"          # 让 opt.h 找到本目录的 lwipopts.h
    "${CMAKE_CURRENT_SOURCE_DIR}/stub"     # arch/cc.h 桩
    "${MT_ROOT}/lib/mbedtls/include"       # altcp_tls.h 需要 mbedtls/ssl.h
)

add_executable(net_host
    main.c
    host_net.c
    afpacketif.c
    "${MT_ROOT}/net/port/tcp/tcp_client.c"
    "${MT_ROOT}/net/port/tcp/tcp_server.c"
    "${MT_ROOT}/net/port/mqtt_broker/mqtt_broker.c"
    "${MT_ROOT}/net/port/mqtt/mqtt_client.c"
    "${MT_ROOT}/net/port/transport_glue/transport_glue.c"
    "${MT_ROOT}/net/port/http/http_client.c"
    "${MT_ROOT}/lib/coreHTTP/source/core_http_client.c"
    "${MT_ROOT}/lib/coreHTTP/source/dependency/3rdparty/llhttp/src/api.c"
    "${MT_ROOT}/lib/coreHTTP/source/dependency/3rdparty/llhttp/src/http.c"
    "${MT_ROOT}/lib/coreHTTP/source/dependency/3rdparty/llhttp/src/llhttp.c"
    "${MT_ROOT}/net/port/tls/tls_client.c"
    "${MT_ROOT}/net/port/https/https_client.c"
    "${MT_ROOT}/net/port/mqtts/mqtts_client.c"
    "${LWIP_DIR}/src/apps/altcp_tls/altcp_tls_mbedtls.c"
    "${LWIP_DIR}/src/apps/altcp_tls/altcp_tls_mbedtls_mem.c"
    "${MT_ROOT}/lib/coreMQTT/source/core_mqtt.c"
    "${MT_ROOT}/lib/coreMQTT/source/core_mqtt_serializer.c"
    "${MT_ROOT}/lib/coreMQTT/source/core_mqtt_state.c"
    "${MT_ROOT}/lib/coreMQTT/source/core_mqtt_serializer_private.c"
    "${MT_ROOT}/lib/coreMQTT/source/core_mqtt_prop_serializer.c"
    "${MT_ROOT}/lib/coreMQTT/source/core_mqtt_prop_deserializer.c"
    "${MT_ROOT}/algorithm/buffer/circle_fifo_buffer.c"
    "${MT_ROOT}/algorithm/buffer/double_buffer.c"
)

target_include_directories(net_host PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/stub"     # mini_time.h / system_log.h 桩优先
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${LWIP_DIR}/src/include"
    "${MT_ROOT}/net/port"
    "${MT_ROOT}/net/port/mqtt_broker"
    "${MT_ROOT}/net/port/http"
    "${MT_ROOT}/lib/coreHTTP/source/include"
    "${MT_ROOT}/lib/coreHTTP/source/interface"
    "${MT_ROOT}/lib/coreHTTP/source/dependency/3rdparty/llhttp/include"
    "${MT_ROOT}/net/port/tls"
    "${MT_ROOT}/net/port/https"
    "${MT_ROOT}/net/port/mqtts"
    "${MT_ROOT}/lib/mbedtls/include"
    "${MT_ROOT}/net/port/mqtt"
    "${MT_ROOT}/lib/coreMQTT/source/include"
    "${MT_ROOT}/lib/coreMQTT/source/include/private"
    "${MT_ROOT}/lib/coreMQTT/source/interface"
    "${MT_ROOT}/net/port/tcp"
    "${MT_ROOT}/algorithm/buffer"
    "${MT_ROOT}/core/include"
    "${MT_ROOT}/mini-log/inc"
)

target_compile_definitions(net_host PRIVATE CONFIG_TCP_SERVER_MAX_CLIENTS=4 CONFIG_TCP_RX_BUF_SIZE=2048 CONFIG_TCP_CLIENT_RX_BUFFER_SIZE=8192)
target_compile_options(net_host PRIVATE -O2 -g -Wall -Wextra -Wno-unused-parameter)
set(MBEDTLS_LIB_DIR "/tmp/mbedtls-host/library" CACHE PATH "host 版 mbedTLS 静态库目录")
find_library(MBEDTLS_LIB mbedtls PATHS "${MBEDTLS_LIB_DIR}" NO_DEFAULT_PATH)
find_library(MBEDX509_LIB mbedx509 PATHS "${MBEDTLS_LIB_DIR}" NO_DEFAULT_PATH)
find_library(MBEDCRYPTO_LIB mbedcrypto PATHS "${MBEDTLS_LIB_DIR}" NO_DEFAULT_PATH)
if(NOT MBEDTLS_LIB)
    message(FATAL_ERROR "找不到 host 版 mbedTLS，先跑 test/net-host/build_mbedtls.sh")
endif()

target_link_libraries(net_host PRIVATE lwip_host ${MBEDTLS_LIB} ${MBEDX509_LIB} ${MBEDCRYPTO_LIB})
