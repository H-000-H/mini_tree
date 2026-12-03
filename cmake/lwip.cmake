# lwIP: loaded on first mini_tree_link_lwip() call; local lib/lwip first.
# The board supplies lwipopts.h (and arch/cc.h, sys_arch, ...).
include("${CMAKE_CURRENT_LIST_DIR}/dep_fetch.cmake")

if(DEFINED MINI_TREE_LWIP_CMAKE_LOADED)
    return()
endif()
set(MINI_TREE_LWIP_CMAKE_LOADED ON)

set(MINI_TREE_LWIP_VERSION "STABLE-2_2_1_RELEASE" CACHE STRING "lwIP git tag")
message(STATUS "mini_tree lwIP: ${MINI_TREE_LWIP_VERSION} (local-or-fetch on link)")

# Link lwIP into <target>; <port_include_dir> must contain lwipopts.h.
function(mini_tree_link_lwip target)
    if(${ARGC} LESS 2)
        message(FATAL_ERROR "mini_tree_link_lwip(<target> <port_include_dir>)")
    endif()
    set(_port_inc "${ARGV1}")
    if(NOT EXISTS "${_port_inc}/lwipopts.h")
        message(FATAL_ERROR "mini_tree_link_lwip: lwipopts.h not found in ${_port_inc}")
    endif()

    set(_lwip_repo_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
    set(MINI_TREE_LWIP_DOTCONFIG "${_lwip_repo_root}/.config")
    set(MINI_TREE_LWIP_LOCAL_DIR "${_lwip_repo_root}/lib/lwip")

    if(NOT TARGET mini_tree_lwip)
        mini_tree_dep_get(_lwip_source_dir
            NAME lwip
            LOCAL_DIR "${MINI_TREE_LWIP_LOCAL_DIR}"
            MARKER "src/include/lwip/init.h"
            GIT_REPOSITORY https://github.com/lwip-tcpip/lwip
            GIT_TAG ${MINI_TREE_LWIP_VERSION}
        )

        set(LWIP_DIR "${_lwip_source_dir}")

        # PPP sources are guarded by PPP_SUPPORT; enabled via CONFIG_MINI_TREE_PPP_SUPPORT.
        set(_lwip_dotconfig "${MINI_TREE_LWIP_DOTCONFIG}")
        if(DEFINED KCONFIG_DOT)
            set(_lwip_dotconfig "${KCONFIG_DOT}")
        endif()
        set(_mini_tree_lwip_PPP_SRCS "")
        if(EXISTS "${_lwip_dotconfig}")
            file(STRINGS "${_lwip_dotconfig}" _mini_tree_lwip_PPP_ON REGEX "^CONFIG_MINI_TREE_PPP_SUPPORT=y$")
            if(_mini_tree_lwip_PPP_ON)
                file(GLOB _mini_tree_lwip_PPP_SRCS
                    "${LWIP_DIR}/src/netif/ppp/*.c"
                    "${LWIP_DIR}/src/netif/ppp/polarssl/*.c"
                )
                message(STATUS "mini_tree lwIP: PPP sources enabled (pppos)")
            endif()
        endif()

        # Default stack (no PPP / 6LoWPAN / apps) — suitable for Ethernet / USB-RNDIS / etc.
        set(_mini_tree_lwip_SRCS
            ${LWIP_DIR}/src/core/init.c
            ${LWIP_DIR}/src/core/def.c
            ${LWIP_DIR}/src/core/dns.c
            ${LWIP_DIR}/src/core/inet_chksum.c
            ${LWIP_DIR}/src/core/ip.c
            ${LWIP_DIR}/src/core/mem.c
            ${LWIP_DIR}/src/core/memp.c
            ${LWIP_DIR}/src/core/netif.c
            ${LWIP_DIR}/src/core/pbuf.c
            ${LWIP_DIR}/src/core/raw.c
            ${LWIP_DIR}/src/core/stats.c
            ${LWIP_DIR}/src/core/sys.c
            ${LWIP_DIR}/src/core/altcp.c
            ${LWIP_DIR}/src/core/altcp_alloc.c
            ${LWIP_DIR}/src/core/altcp_tcp.c
            # altcp TLS is empty unless LWIP_ALTCP_TLS is enabled (then link mbedtls).
            ${LWIP_DIR}/src/apps/altcp_tls/altcp_tls_mbedtls.c
            ${LWIP_DIR}/src/apps/altcp_tls/altcp_tls_mbedtls_mem.c
            ${LWIP_DIR}/src/core/tcp.c
            ${LWIP_DIR}/src/core/tcp_in.c
            ${LWIP_DIR}/src/core/tcp_out.c
            ${LWIP_DIR}/src/core/timeouts.c
            ${LWIP_DIR}/src/core/udp.c
            ${LWIP_DIR}/src/core/ipv4/acd.c
            ${LWIP_DIR}/src/core/ipv4/autoip.c
            ${LWIP_DIR}/src/core/ipv4/dhcp.c
            ${LWIP_DIR}/src/core/ipv4/etharp.c
            ${LWIP_DIR}/src/core/ipv4/icmp.c
            ${LWIP_DIR}/src/core/ipv4/igmp.c
            ${LWIP_DIR}/src/core/ipv4/ip4_frag.c
            ${LWIP_DIR}/src/core/ipv4/ip4.c
            ${LWIP_DIR}/src/core/ipv4/ip4_addr.c
            ${LWIP_DIR}/src/core/ipv6/dhcp6.c
            ${LWIP_DIR}/src/core/ipv6/ethip6.c
            ${LWIP_DIR}/src/core/ipv6/icmp6.c
            ${LWIP_DIR}/src/core/ipv6/inet6.c
            ${LWIP_DIR}/src/core/ipv6/ip6.c
            ${LWIP_DIR}/src/core/ipv6/ip6_addr.c
            ${LWIP_DIR}/src/core/ipv6/ip6_frag.c
            ${LWIP_DIR}/src/core/ipv6/mld6.c
            ${LWIP_DIR}/src/core/ipv6/nd6.c
            ${LWIP_DIR}/src/api/api_lib.c
            ${LWIP_DIR}/src/api/api_msg.c
            ${LWIP_DIR}/src/api/err.c
            ${LWIP_DIR}/src/api/if_api.c
            ${LWIP_DIR}/src/api/netbuf.c
            ${LWIP_DIR}/src/api/netdb.c
            ${LWIP_DIR}/src/api/netifapi.c
            ${LWIP_DIR}/src/api/sockets.c
            ${LWIP_DIR}/src/api/tcpip.c
            ${LWIP_DIR}/src/netif/ethernet.c
            ${_mini_tree_lwip_PPP_SRCS}
        )

        add_library(mini_tree_lwip INTERFACE)
        add_library(lwip::lwip ALIAS mini_tree_lwip)
        target_sources(mini_tree_lwip INTERFACE ${_mini_tree_lwip_SRCS})
        target_include_directories(mini_tree_lwip INTERFACE
            "${LWIP_DIR}/src/include"
        )
        message(STATUS "mini_tree lwIP: ${MINI_TREE_LWIP_VERSION} @ ${LWIP_DIR}")
    endif()

    target_link_libraries(${target} PUBLIC mini_tree_lwip)
    target_include_directories(${target} PUBLIC "${_port_inc}")
endfunction()
