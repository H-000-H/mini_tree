/**
 * @file usbethif.h
 * @author H-000-H
 * @brief USB CDC-ECM / RNDIS / NCM 虚拟网卡 lwIP 接口适配
 * @note  遵循分层: net -> VFS (device_read / device_write / device_ioctl) -> hal_usb
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef USBETHIF_H
#define USBETHIF_H

#include "compiler_compat.h"
#include "device.h"
#include "lwip/err.h"
#include "lwip/netif.h"
#include "status.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 将收到的二层以太网帧送入 lwIP netif
 * @return ERR_OK 成功; 其他 lwIP 错误码表示失败
 */
err_t usb_ethif_input(struct netif *netif, const uint8_t *frame, size_t len);

/**
 * @brief lwIP netif_add 初始化回调 (netif->state 须已指向 mt-usb-cdc-ecm device)
 */
err_t usb_ethif_init(struct netif *netif);

/**
 * @brief 按已获取的 VFS device 句柄注册并启用 USB 虚拟网卡 netif
 */
mt_err_t usb_ethif_init_device(struct device *dev, struct netif **out_netif);

/**
 * @brief 按 DTS label 查找并注册 USB 虚拟网卡 netif (兼容旧签名: 0=成功, -1=失败)
 */
int usb_ethif_init_dev(const char *dev_name);

/**
 * @brief 非阻塞同步链路状态并排空接收队列中的以太网帧送入 lwIP
 * @return 本次处理的帧数 (>= 0)
 */
int usb_ethif_poll(struct netif *netif);

#ifdef __cplusplus
}
#endif

#endif /* USBETHIF_H */
