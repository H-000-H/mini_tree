#ifndef AFPACKETIF_H
#define AFPACKETIF_H
/**
 * @file afpacketif.h
 * @brief 把 Linux AF_PACKET 原始套接字包装成 lwIP netif (host 侧测试用)
 * @note  用真实网卡收发以太网帧; 需要 CAP_NET_RAW (root 或 setcap)。
 *        不绑定具体网卡名, 由调用方传入, 便于在任意机器上跑。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>

#include "lwip/netif.h"

#ifdef __cplusplus
extern "C" {
#endif

struct afp_state {
    int     fd;      /**< AF_PACKET socket */
    int     ifindex; /**< 网卡索引 */
    uint8_t mac[6];  /**< 网卡 MAC */
};

/**
 * @brief 打开指定网卡的 AF_PACKET socket (真实网卡, 需要有线的物理口)
 * @param[in]  ifname 网卡名 (如 "eth0" / "enp3s0")
 * @param[out] st     状态
 * @return 0 成功, -1 失败(可用 errno 判断)
 */
int afp_open(const char *ifname, struct afp_state *st);

/**
 * @brief 附着到 TAP 虚拟网卡 (无可用有线网卡时的降级路径)
 * @note  设备需由外部先创建 (ip tuntap add dev <ifname> mode tap);
 *        本函数只 open(/dev/net/tun) + TUNSETIFF 附着。
 * @param[in]  ifname 已存在的 TAP 名 (如 "mttap0")
 * @param[out] st     状态
 * @return 0 成功, -1 失败
 */
int tap_open(const char *ifname, struct afp_state *st);

/** @brief netif 初始化回调, 传给 netif_add() */
err_t afp_link_init(struct netif *netif);

/**
 * @brief 非阻塞收包并交给 lwIP
 * @return 本次处理的帧数
 */
int afp_poll(struct netif *netif);

#ifdef __cplusplus
}
#endif

#endif /* AFPACKETIF_H */
