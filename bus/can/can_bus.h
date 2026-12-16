/**
 * @file can_bus.h
 * @author H-000-H
 * @brief CAN 总线 bus 层: 按 DTS 精确配额的 host/client 池 + O(1) 句柄快路径
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef CAN_BUS_H
#define CAN_BUS_H

#include "compiler_compat.h"
#include "hal_can.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;
struct can_bus_client;

/* -------------------------------------------------------------------------- */
/* Host API (VFS host 驱动调用) */
/* -------------------------------------------------------------------------- */
mt_err_t can_bus_host_init(struct device		   *pdev,
			   const struct hal_can_bus_config *cfg) MINI_WARN_UNUSED_RESULT;
mt_err_t can_bus_host_deinit(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* Client API (VFS client 驱动直接持 can_bus_client 指针, O(1) 免查表) */
/* -------------------------------------------------------------------------- */
mt_err_t can_bus_client_register(struct device		*pdev,
				 struct can_bus_client **out) MINI_WARN_UNUSED_RESULT;
void	 can_bus_client_unregister(struct can_bus_client *client);

mt_err_t can_bus_open(struct can_bus_client *client) MINI_WARN_UNUSED_RESULT;
mt_err_t can_bus_close(struct can_bus_client *client) MINI_WARN_UNUSED_RESULT;

mt_err_t can_bus_transmit(struct can_bus_client *client, const struct can_frame *frame,
			  uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t can_bus_receive(struct can_bus_client *client, struct can_frame *frame, uint32_t fifo,
			 uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t can_bus_filter_config(struct can_bus_client		  *client,
			       const struct hal_can_filter_config *filter) MINI_WARN_UNUSED_RESULT;
mt_err_t can_bus_get_state(struct can_bus_client *client,
			   uint32_t		 *out_state) MINI_WARN_UNUSED_RESULT;
struct hal_can_bus_host *can_bus_get_hal_host(struct can_bus_client *client);

#ifdef __cplusplus
}
#endif

#endif /* CAN_BUS_H */
