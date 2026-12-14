/**
 * @file ethif.h
 * @author H-000-H
 * @brief 片内以太网 lwIP 接口适配 (ethif: net -> VFS device_* -> hal_eth)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef NET_PORT_ETHIF_H
#define NET_PORT_ETHIF_H

#include "lwip/netif.h"
#include "status.h"
#include <stddef.h>
#include <stdint.h>

struct device;

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 将收到的二层原始帧注入 lwIP
 * @param[in] netif lwIP 网络接口
 * @param[in] frame 二层帧缓冲
 * @param[in] len   帧字节数
 * @return ERR_OK 成功; 其他 lwIP 错误码
 */
err_t ethif_input(struct netif *netif, const uint8_t *frame, size_t len);

/**
 * @brief lwIP netif_add 初始化回调 (netif->state 须为 vfs-eth struct device *)
 */
err_t ethif_init(struct netif *netif);

/**
 * @brief 通过设备指针绑定并注册 lwIP netif (打开设备、读 MAC/MTU、设默认网卡)
 * @param[in]  dev       mt-eth 设备句柄
 * @param[out] out_netif 可选回传创建的 struct netif *
 * @return MINI_OK 成功; 其他负数错误码
 */
mt_err_t ethif_init_device(struct device *dev, struct netif **out_netif);

/**
 * @brief 按 DTS label 查找 mt-eth 设备并注册 lwIP netif
 */
mt_err_t ethif_init_dev(const char *dev_name, struct netif **out_netif);

/**
 * @brief 轮询收帧并同步物理链路状态 (建议每轮或收到 RX 通知后调用)
 * @param[in] netif lwIP 网络接口
 * @return 本次处理的帧数 (>= 0)
 */
int ethif_poll(struct netif *netif);

#ifdef __cplusplus
}
#endif

#endif /* NET_PORT_ETHIF_H */
