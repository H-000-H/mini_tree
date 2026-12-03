#ifndef LWIPOPTS_H
#define LWIPOPTS_H
/**
 * @file lwipopts.h
 * @brief host 侧 lwIP 配置 (Linux + TAP 网卡, NO_SYS=1 单线程轮询)
 * @note  与 net/lwipopts.h 区分: 这里不依赖 Kconfig 的 CONFIG_* 宏,
 *        只用于 test/net-host 把 net/port/tcp/tcp_client.c 跑在 Linux 上。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#define NO_SYS 1
#define SYS_LIGHTWEIGHT_PROT 0
#define LWIP_TIMERS 1
#define LWIP_TCP 1
#define LWIP_UDP 0
#define LWIP_RAW 0
#define LWIP_ICMP 1
#define LWIP_ARP 1
#define LWIP_ETHERNET 1
#define LWIP_IPV4 1
#define LWIP_IPV6 0
#define LWIP_DHCP 0
#define LWIP_AUTOIP 0
#define LWIP_DNS 0
#define LWIP_NETCONN 0
#define LWIP_SOCKET 0
#define LWIP_NETIF_API 0
#define LWIP_NETIF_STATUS_CALLBACK 0
#define LWIP_NETIF_LINK_CALLBACK 0
#define LWIP_NETIF_LOOPBACK 0

#define MEM_ALIGNMENT 4
#define MEM_SIZE (64 * 1024)
#define MEMP_NUM_PBUF 32
#define MEMP_NUM_TCP_PCB 8
#define MEMP_NUM_TCP_PCB_LISTEN 4
#define MEMP_NUM_TCP_SEG 64
#define MEMP_NUM_SYS_TIMEOUT 16
#define PBUF_POOL_SIZE 32
#define PBUF_POOL_BUFSIZE 1600

#define TCP_MSS 1460
#define TCP_WND (8 * TCP_MSS)
#define TCP_SND_BUF (8 * TCP_MSS)
#define TCP_SND_QUEUELEN ((4 * TCP_SND_BUF) / TCP_MSS)

#define LWIP_DEBUG 0
#define LWIP_STATS 0
#define LWIP_NOASSERT 0

/* host 上 newlib/glibc 的 errno 可用, 不需要 lwIP 自带 */
#define LWIP_PROVIDE_ERRNO 0

/* altcp / TLS: tls_client.c 用 altcp_tls_mbedtls 封装 */
#define LWIP_ALTCP 1
#define LWIP_ALTCP_TLS 1
#define LWIP_ALTCP_TLS_MBEDTLS 1
#define MEMP_NUM_ALTCP_PCB 8

#define LWIP_COMPAT_SOCKETS 0
#define LWIP_POSIX_SOCKETS_IO_NAMES 0

#endif /* LWIPOPTS_H */
