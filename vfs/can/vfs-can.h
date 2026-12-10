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
#define CAN_CMD_COUNT 4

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

#ifdef __cplusplus
}
#endif

#ifndef CAN_VFS_IMPL
#pragma GCC poison can_bus_host_init can_bus_host_deinit
#pragma GCC poison can_bus_client_register can_bus_client_unregister
#pragma GCC poison can_bus_open can_bus_close
#pragma GCC poison can_bus_transmit can_bus_receive can_bus_filter_config can_bus_get_state
#endif

#endif /* CAN_VFS_H */
