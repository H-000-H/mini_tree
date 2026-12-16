/**
 * @file hal_eth.h
 * @author H-000-H
 * @brief Ethernet HAL 硬件直投层 (片内 MAC/PHY 二层帧收发与链路查询)
 * @note  只处理以太网二层原始帧, 不引入任何 lwIP/TCP-IP 依赖
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef HAL_ETH_H
#define HAL_ETH_H

#include "compiler_compat.h"
#include "status.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HAL_ETH_MAC_LEN 6U
#define HAL_ETH_DEFAULT_MTU 1514U /**< 含 14 字节以太网帧头 */

typedef void (*hal_eth_rx_cb_t)(void *ctx);

/**
 * @brief Ethernet 硬件配置 (DTS 直投)
 */
struct hal_eth_config {
	uintptr_t base_addr;		   /**< MAC 外设基址 */
	uintptr_t clk_reg;		   /**< 时钟使能寄存器基址 (可选) */
	uint8_t	  phy_addr;		   /**< PHY MDIO 地址 (0..31) */
	uint8_t	  mode;			   /**< 0=RMII, 1=MII */
	uint8_t	  mac[HAL_ETH_MAC_LEN];	   /**< MAC 地址 */
	uint16_t  mtu;			   /**< 最大帧长 (含 Ethernet 头, 默认 1514) */
	uint32_t  flags;		   /**< 扩展标志 (如环回/混杂模式) */
	int32_t	  irqn;			   /**< MAC 中断号; -1=无中断 */
	uint32_t  irq_priority;		   /**< 中断优先级 */
};

/**
 * @brief Ethernet 链路状态
 */
struct hal_eth_link_info {
	bool	 link_up;     /**< 物理链路是否连通 */
	uint16_t speed_mbps;  /**< 速率: 10 / 100 / 1000 */
	bool	 full_duplex; /**< true=全双工, false=半双工 */
};

/**
 * @brief Ethernet HAL 设备对象
 */
struct hal_eth_dev {
	struct hal_eth_config cfg;     /**< 配置快照 */
	bool		      is_open; /**< 运行时打开状态 */
	hal_eth_rx_cb_t	      rx_cb;   /**< 收帧中断通知回调 */
	void		     *rx_ctx;  /**< 回调私有上下文 */
};

mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_init(struct hal_eth_dev	   *pdev,
					      const struct hal_eth_config *cfg);
mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_deinit(struct hal_eth_dev *pdev);
mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_open(struct hal_eth_dev *pdev);
mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_close(struct hal_eth_dev *pdev);

mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_send_frame(struct hal_eth_dev *pdev, const void *frame,
						    size_t len);
mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_recv_frame(struct hal_eth_dev *pdev, void *buf,
						    size_t buf_size, size_t *out_len);

mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_get_link(struct hal_eth_dev	   *pdev,
						  struct hal_eth_link_info *info);
mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_get_mac(const struct hal_eth_dev *pdev,
						 uint8_t		   mac_out[HAL_ETH_MAC_LEN]);
mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_set_rx_callback(struct hal_eth_dev *pdev,
							 hal_eth_rx_cb_t cb, void *ctx);

/**
 * @brief 使能或禁用以太网 MAC 接收中断 (板级实现)
 * @param[in] pdev   ETH 设备对象指针
 * @param[in] enable true=使能, false=禁用
 * @return 成功返回 MINI_OK, 不支持返回 MINI_ERR_NOTSUPP
 */
mt_err_t MINI_WARN_UNUSED_RESULT hal_eth_irq_enable(struct hal_eth_dev *pdev, bool enable);

/**
 * @brief 供板级 ETH_IRQHandler 在清完硬件标志后调用, 触发收帧回调
 * @param[in] pdev ETH 设备对象指针
 */
MINI_STATIC_INLINE void hal_eth_rx_notify_isr(struct hal_eth_dev *pdev)
{
	if (pdev && pdev->rx_cb)
		pdev->rx_cb(pdev->rx_ctx);
}

#ifdef __cplusplus
}
#endif

#endif /* HAL_ETH_H */
