/**
 * @file vfs-uart.h
 * @author H-000-H
 * @brief vfs-uart 头文件
 * @note UART VFS — UART 总线子系统 VFS 层
 * @note 架构位置: [VFS Layer (本文件)] → Bus Layer → HAL Layer
 * @note 职责: file_operations 挂载 + dev_lifecycle (互斥/引用计数) + DTS 解析; I/O 全走 bus 层。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef UART_VFS_H
#define UART_VFS_H

#include "compiler_compat.h"
#include "device.h"
#include "hal_uart.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UART_CMD_BASE MINI_MAGIC_REGISTER(UART)
#define UART_CMD_TRANSFER UART_CMD_BASE + 0x01
#define UART_CMD_SET_RX_CB (UART_CMD_BASE + 0x02) /**< arg: struct vfs_uart_rx_cb_arg */
#define UART_CMD_COUNT 2

/** @brief UART RX 中断通知回调参数 (ioctl SET_RX_CB) */
struct vfs_uart_rx_cb_arg {
	hal_uart_rx_isr_cb_t cb;   /**< ISR 接收通知回调 */
	void		    *user; /**< 回调用户数据 */
};

/** @brief UART 收发参数 (ioctl TRANSFER) */
struct uart_transfer_arg {
	const uint8_t *tx;     /**< 发送缓冲区 (可为 NULL) */
	uint8_t	      *rx;     /**< 接收缓冲区 (可为 NULL) */
	size_t	       tx_len; /**< 发送长度 */
	size_t	       rx_len; /**< 接收长度 */
};

/**
 * @brief UART Client 设备探测: 申请池槽, 注册 client, 绑定 fops 与生命周期
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t vfs_uart_priv_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_uart_priv_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

struct hal_uart_bus_host *vfs_uart_get_hal_host(struct device *pdev);
mt_err_t		  uart_vfs_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/**
 * @brief UART Client 设备移除: 拒新 IO, 排空已有 IO, 注销 client, 释放池槽
 * @param[in] pdev 设备对象指针
 * @return 成功返回 MINI_OK, 失败返回负数错误码
 */
mt_err_t uart_vfs_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* UART_VFS_H */
