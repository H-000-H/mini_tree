/**
 * @file uart_bus.h
 * @author H-000-H
 * @brief UART 总线 bus 层: DTS 精确池 + O(1) 句柄快路径 + 串行 I/O
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef UART_BUS_H
#define UART_BUS_H

#include "compiler_compat.h"
#include "hal_uart.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct device;
struct uart_bus_client;

/* -------------------------------------------------------------------------- */
/* Host API (VFS host 驱动调用) */
/* -------------------------------------------------------------------------- */
mt_err_t uart_bus_host_init(struct device		 *pdev,
			    const struct hal_uart_config *cfg) MINI_WARN_UNUSED_RESULT;
mt_err_t uart_bus_host_deinit(struct device *pdev) MINI_WARN_UNUSED_RESULT;

/* -------------------------------------------------------------------------- */
/* Client API (VFS/驱动持 uart_bus_client* 句柄, O(1) 免查表) */
/* -------------------------------------------------------------------------- */
mt_err_t uart_bus_client_register(struct device		  *pdev,
				  struct uart_bus_client **out) MINI_WARN_UNUSED_RESULT;
void	 uart_bus_client_unregister(struct uart_bus_client *client);

mt_err_t uart_bus_open(struct uart_bus_client *client) MINI_WARN_UNUSED_RESULT;
mt_err_t uart_bus_close(struct uart_bus_client *client) MINI_WARN_UNUSED_RESULT;

mt_err_t uart_bus_write(struct uart_bus_client *client, const uint8_t *data, size_t len,
			uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t uart_bus_read(struct uart_bus_client *client, uint8_t *data, size_t len,
		       uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
mt_err_t uart_bus_transfer(struct uart_bus_client *client, const uint8_t *tx, uint8_t *rx,
			   size_t tx_len, size_t rx_len,
			   uint32_t timeout_ms) MINI_WARN_UNUSED_RESULT;
struct hal_uart_bus_host *uart_bus_get_hal_host(struct uart_bus_client *client);

#ifdef __cplusplus
}
#endif

#endif /* UART_BUS_H */