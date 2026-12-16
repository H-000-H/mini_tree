/**
 * @file vfs-eth.h
 * @author H-000-H
 * @brief vfs-eth 头文件
 * @note 片内以太网 VFS 层: 仅暴露二层原始帧读写与链路控制, 不依赖 lwIP
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef VFS_ETH_H
#define VFS_ETH_H

#include "compiler_compat.h"
#include "hal_eth.h"
#include "status.h"
#include <stddef.h>
#include <stdint.h>

struct device;

#ifdef __cplusplus
extern "C" {
#endif

#define ETH_CMD_BASE MINI_MAGIC_REGISTER(ETH)
#define ETH_CMD_GET_MAC (ETH_CMD_BASE + 0x01)	/**< arg: uint8_t[6] */
#define ETH_CMD_GET_LINK (ETH_CMD_BASE + 0x02)	/**< arg: struct hal_eth_link_info */
#define ETH_CMD_GET_INFO (ETH_CMD_BASE + 0x03)	/**< arg: struct hal_eth_config */
#define ETH_CMD_SET_RX_CB (ETH_CMD_BASE + 0x04) /**< arg: struct vfs_eth_rx_cb_arg */
#define ETH_CMD_IRQ_ENABLE (ETH_CMD_BASE + 0x05)
#define ETH_CMD_IRQ_DISABLE (ETH_CMD_BASE + 0x06)
#define ETH_CMD_COUNT 6

struct vfs_eth_rx_cb_arg {
	hal_eth_rx_cb_t cb;
	void	       *ctx;
};

struct hal_eth_dev *vfs_eth_get_hal_dev(struct device *pdev);
mt_err_t	    vfs_eth_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_eth_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* VFS_ETH_H */
