/**
 * @file vfs-can.h
 * @author H-000-H
 * @brief CAN VFS 接口 (SocketCAN 风格帧读写 + TRANSFER / RECEIVE / SET_FILTER / GET_STATE)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef CAN_VFS_H
#define CAN_VFS_H

#include "compiler_compat.h"
#include "device.h"
#include "hal_can.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAN_CMD_BASE MINI_MAGIC_REGISTER(CAN)
#define CAN_CMD_TRANSFER (CAN_CMD_BASE + 0x01)
#define CAN_CMD_SET_FILTER (CAN_CMD_BASE + 0x02)
#define CAN_CMD_GET_STATE (CAN_CMD_BASE + 0x03)
#define CAN_CMD_RECEIVE (CAN_CMD_BASE + 0x04)
#define CAN_CMD_SET_RX_CB (CAN_CMD_BASE + 0x05) /**< arg: struct can_rx_cb_arg */
#define CAN_CMD_COUNT 5

struct can_transfer_arg {
	struct can_frame tx;
	struct can_frame rx;
	uint32_t	 rx_fifo;
	uint32_t	 do_rx;
};

struct can_filter_arg {
	struct hal_can_filter_config filter;
};

struct can_state_arg {
	uint32_t state;
};

/** @brief 指定 RX FIFO (0 或 1) 接收单帧的 ioctl 参数 */
struct can_rx_arg {
	struct can_frame frame;
	uint32_t	 fifo;
};

/** @brief 注册 CAN RX 中断回调的 ioctl 参数 */
struct can_rx_cb_arg {
	hal_can_rx_isr_cb_t cb;	  /**< RX 中断回调 (ISR 上下文) */
	void		   *user; /**< 回调用户数据 */
};

struct hal_can_bus_host *vfs_can_get_hal_host(struct device *pdev);
mt_err_t		 vfs_can_priv_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_can_priv_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t can_vfs_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t can_vfs_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* CAN_VFS_H */
