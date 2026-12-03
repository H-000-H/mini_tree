#ifndef HOST_NET_H
#define HOST_NET_H
/**
 * @file host_net.h
 * @brief host 侧 lwIP + 网卡初始化 (AF_PACKET 或 TAP), client/server 共用
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "lwip/netif.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 起 lwIP 并把网卡挂上去
 * @param[in]  link_mode "raw" (AF_PACKET 真实网卡) 或 "tap" (虚拟网卡)
 * @param[in]  ifname    网卡名
 * @param[in]  ip_s      本侧 IP
 * @param[in]  prefix    前缀长度
 * @param[in]  gw_s      网关
 * @param[out] nif       返回的 netif
 * @return 0 成功, -1 失败
 */
int host_net_up(const char *link_mode, const char *ifname, const char *ip_s, int prefix,
                const char *gw_s, struct netif *nif);

/** @brief 推进协议栈定时器与网卡收包 */
void host_net_pump(struct netif *nif);

#ifdef __cplusplus
}
#endif

#endif /* HOST_NET_H */
