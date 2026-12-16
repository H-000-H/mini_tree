/**
 * @file hal_eth.c
 * @brief CH32V307 Ethernet HAL (基于 WCH SPL ch32v30x_eth / ch32v30x_rcc / ch32v30x_gpio)
 * @note  CH32V307 移植要点:
 *        - 全程走 WCH 库函数 (ETH_DMATx/RxDescChainInit, ETH_Start, ETH_HandleTx/RxPkt, PHY MDIO)
 *        - open 仅启动自协商不阻塞等 link up; BMSR 锁存位连读两次判断当前链路状态
 *        - 描述符数量默认 TX=2/RX=2 (可由 HAL_ETH_TX/RX_DESC_CNT 覆盖, 未调用时 gc-sections 零占用)
 *
 * +---------------------------------------------------------------------+
 * | VFS (vfs-eth.c) DTS -> HAL 字段映射                                 |
 * +------+------------------------------------+-------------------------+
 * | 级别 | DTS 属性                           | HAL 配置字段            |
 * +------+------------------------------------+-------------------------+
 * | 必选 | eth-base                           | cfg.base_addr           |
 * | 可选 | eth-clk                            | cfg.clk_reg             |
 * | 可选 | phy-addr / phy-mode (0=RMII,1=MII) | cfg.phy_addr / cfg.mode |
 * | 可选 | mtu / flags                        | cfg.mtu / cfg.flags     |
 * | 可选 | mac-addr[6]                        | cfg.mac[0..5]           |
 * +------+------------------------------------+-------------------------+
 */

#include "hal_eth.h"

#include "ch32v30x_eth.h"
#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "mini_time.h"
#include "status.h"
#include <string.h>

#ifndef HAL_ETH_TX_DESC_CNT
#define HAL_ETH_TX_DESC_CNT 2U
#endif
#ifndef HAL_ETH_RX_DESC_CNT
#define HAL_ETH_RX_DESC_CNT 2U
#endif

#define ETH_SW_RST_TIMEOUT_MS 100U

static ETH_DMADESCTypeDef s_tx_desc[HAL_ETH_TX_DESC_CNT] __attribute__((aligned(4)));
static ETH_DMADESCTypeDef s_rx_desc[HAL_ETH_RX_DESC_CNT] __attribute__((aligned(4)));
static uint8_t		  s_tx_buf[HAL_ETH_TX_DESC_CNT][ETH_MAX_PACKET_SIZE]
	__attribute__((aligned(4)));
static uint8_t s_rx_buf[HAL_ETH_RX_DESC_CNT][ETH_MAX_PACKET_SIZE] __attribute__((aligned(4)));

/* 触发 ETH DMA 软复位并有界等待完成 */
static mt_err_t eth_soft_reset(void)
{
	uint32_t start = mini_time_ms();

	ETH_SoftwareReset();
	while (ETH_GetSoftwareResetStatus() == SET)
	{
		if ((uint32_t)(mini_time_ms() - start) >= ETH_SW_RST_TIMEOUT_MS)
			return MINI_ERR_TIMEOUT;
	}
	return MINI_OK;
}

/**
 * @file hal_eth.c
 * @author H-000-H
 * @brief Ethernet HAL 弱桩实现 (供板级 OBJECT 库强符号覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_eth.h"

/**
 * @note 平台内部约定:
 *       - 应做: 配置 RMII/MII GPIO、开 MAC/TX/RX 时钟、配置 MAC 地址与 MDIO 时钟分频、
 *               初始化 DMA 收发描述符环 (但保持 DMA 未启动)。
 *       - 不应做: 不要在此直接启动 DMA 或使能收发中断; 校验 cfg->base_addr 与 mtu。
 */
mt_err_t hal_eth_init(struct hal_eth_dev *pdev, const struct hal_eth_config *cfg)
{
	uint8_t	 mac[HAL_ETH_MAC_LEN];
	mt_err_t ret;

	if ((pdev == NULL) || (cfg == NULL) || (cfg->base_addr == 0U))
		return MINI_ERR_INVAL;
	if ((cfg->mtu != 0U) && (cfg->mtu > ETH_MAX_PACKET_SIZE))
		return MINI_ERR_INVAL;

	if (pdev->is_open)
		(void)hal_eth_close(pdev);

	pdev->cfg = *cfg;
	if (pdev->cfg.mtu == 0U)
		pdev->cfg.mtu = HAL_ETH_DEFAULT_MTU;
	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;

	/* 使能 ETH MAC/TX/RX 时钟与 RMII/MII 接口选择 */
	RCC_AHBPeriphClockCmd(RCC_AHBPeriph_ETH_MAC | RCC_AHBPeriph_ETH_MAC_Tx |
				      RCC_AHBPeriph_ETH_MAC_Rx,
			      ENABLE);
	RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
	GPIO_ETH_MediaInterfaceConfig((cfg->mode == 0U) ? GPIO_ETH_MediaInterface_RMII
							: GPIO_ETH_MediaInterface_MII);

	ret = eth_soft_reset();
	if (ret != MINI_OK)
		return ret;

	(void)memcpy(mac, pdev->cfg.mac, HAL_ETH_MAC_LEN);
	ETH_MACAddressConfig(ETH_MAC_Address0, mac);

	/* 初始化 DMA 描述符链 (保持 DMA 未启动, 由 hal_eth_open 启动) */
	ETH_DMATxDescChainInit(s_tx_desc, &s_tx_buf[0][0], HAL_ETH_TX_DESC_CNT);
	ETH_DMARxDescChainInit(s_rx_desc, &s_rx_buf[0][0], HAL_ETH_RX_DESC_CNT);

	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 停止 MAC/DMA 并关闭时钟与中断。
 *       - 不应做: 未打开时调用不得崩溃。
 */
mt_err_t hal_eth_deinit(struct hal_eth_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (pdev->cfg.base_addr != 0U)
	{
		ETH_DMATransmissionCmd(DISABLE);
		ETH_DMAReceptionCmd(DISABLE);
		ETH_MACTransmissionCmd(DISABLE);
		ETH_MACReceptionCmd(DISABLE);
		ETH_DMAITConfig(ETH_DMA_IT_NIS | ETH_DMA_IT_R, DISABLE);

		RCC_AHBPeriphClockCmd(RCC_AHBPeriph_ETH_MAC | RCC_AHBPeriph_ETH_MAC_Tx |
					      RCC_AHBPeriph_ETH_MAC_Rx,
				      DISABLE);
		pdev->cfg.base_addr = 0U;
	}

	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 复位/启动 PHY 自协商、绑定描述符环、使能 MAC TX/RX 与 DMA。
 *       - 不应做: 链路未 UP 时不要死等阻塞 open 返回 (链路状态通过 hal_eth_get_link 查询)。
 */
mt_err_t hal_eth_open(struct hal_eth_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (pdev->is_open)
		return MINI_OK;

	/* 启动 PHY 自协商 (不阻塞等待 link up, 由 hal_eth_get_link 查询) */
	(void)ETH_WritePHYRegister(pdev->cfg.phy_addr, PHY_BCR,
				   PHY_AutoNegotiation | PHY_Restart_AutoNegotiation);

	ETH_DMATxDescChainInit(s_tx_desc, &s_tx_buf[0][0], HAL_ETH_TX_DESC_CNT);
	ETH_DMARxDescChainInit(s_rx_desc, &s_rx_buf[0][0], HAL_ETH_RX_DESC_CNT);
	ETH_Start();

	pdev->is_open = true;
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 停止 MAC/DMA 收发并置 pdev->is_open = false。
 *       - 不应做: 不要清空已配置的 cfg。
 */
mt_err_t hal_eth_close(struct hal_eth_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (!pdev->is_open)
		return MINI_OK;

	ETH_DMATransmissionCmd(DISABLE);
	ETH_DMAReceptionCmd(DISABLE);
	ETH_MACTransmissionCmd(DISABLE);
	ETH_MACReceptionCmd(DISABLE);

	pdev->is_open = false;
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 将完整二层帧写入当前空闲 TX 描述符并触发 DMA 发送 (DMATPDR);
 *               TX 描述符满时返回 MINI_ERR_BUSY 或 MINI_ERR_AGAIN。
 *       - 不应做: 不要假定 frame 长期有效, 必须在函数返回前拷入 DMA TX 缓冲; 校验 len <= mtu。
 */
mt_err_t hal_eth_send_frame(struct hal_eth_dev *pdev, const void *frame, size_t len)
{
	uint32_t ret;

	if ((pdev == NULL) || (frame == NULL) || (len == 0U))
		return MINI_ERR_INVAL;
	if (!pdev->is_open)
		return MINI_ERR_NODEV;
	if (len > pdev->cfg.mtu)
		return MINI_ERR_INVAL;

	ret = ETH_HandleTxPkt((uint8_t *)frame, (uint16_t)len);
	return (ret == ETH_SUCCESS) ? MINI_OK : MINI_ERR_BUSY;
}

/**
 * @note 平台内部约定:
 *       - 应做: 检查当前 RX 描述符是否由 CPU 持有 (OWN==0); 有帧则拷贝至 buf,
 *               回填 *out_len 并把描述符交还 DMA (OWN=1); 无帧时返回 MINI_ERR_AGAIN。
 *       - 不应做: 不可阻塞等待收包; 若帧长超过 buf_size, 丢弃/归还描述符并返回 MINI_ERR_NOMEM。
 */
mt_err_t hal_eth_recv_frame(struct hal_eth_dev *pdev, void *buf, size_t buf_size, size_t *out_len)
{
	uint32_t pkt_len;

	if ((pdev == NULL) || (buf == NULL) || (out_len == NULL) || (buf_size == 0U))
		return MINI_ERR_INVAL;

	*out_len = 0U;
	if (!pdev->is_open)
		return MINI_ERR_NODEV;

	pkt_len = ETH_GetRxPktSize();
	if (pkt_len == 0U)
		return MINI_ERR_AGAIN;

	/* 帧长超调用方缓冲时必须丢弃并归还描述符给 DMA, 否则 RX 环会卡死 */
	if (pkt_len > buf_size)
	{
		ETH_DropRxPkt();
		return MINI_ERR_NOMEM;
	}

	pkt_len = ETH_HandleRxPkt((uint8_t *)buf);
	if (pkt_len == 0U)
		return MINI_ERR_AGAIN;

	*out_len = (size_t)pkt_len;
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 读取 PHY MDIO 状态寄存器 (BMCR/BMSR 等) 更新 info->link_up / speed_mbps /
 *               full_duplex, 并同步 MAC 双工/速率控制位。
 *       - 不应做: MDIO 读取失败时不可虚假报告 link_up = true。
 */
mt_err_t hal_eth_get_link(struct hal_eth_dev *pdev, struct hal_eth_link_info *info)
{
	uint16_t bsr;
	uint16_t bcr;

	if ((pdev == NULL) || (info == NULL))
		return MINI_ERR_INVAL;

	/* BMSR 链路位为锁存低有效, 连读两次取当前状态 */
	(void)ETH_ReadPHYRegister(pdev->cfg.phy_addr, PHY_BSR);
	bsr = ETH_ReadPHYRegister(pdev->cfg.phy_addr, PHY_BSR);
	if (bsr == 0xFFFFU)
	{
		info->link_up	  = false;
		info->speed_mbps  = 0U;
		info->full_duplex = false;
		return MINI_ERR_IO;
	}

	info->link_up = ((bsr & PHY_Linked_Status) != 0U);
	if (!info->link_up)
	{
		info->speed_mbps  = 0U;
		info->full_duplex = false;
		return MINI_OK;
	}

	bcr		  = ETH_ReadPHYRegister(pdev->cfg.phy_addr, PHY_BCR);
	info->speed_mbps  = ((bcr & PHY_HALFDUPLEX_100M) != 0U) ? 100U : 10U;
	info->full_duplex = ((bcr & PHY_FULLDUPLEX_10M) != 0U);
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 返回当前有效 MAC 地址 (6 字节)。
 *       - 不应做: 不可对 NULL 指针写入。
 */
mt_err_t hal_eth_get_mac(const struct hal_eth_dev *pdev, uint8_t mac_out[HAL_ETH_MAC_LEN])
{
	if ((pdev == NULL) || (mac_out == NULL))
		return MINI_ERR_INVAL;

	(void)memcpy(mac_out, pdev->cfg.mac, HAL_ETH_MAC_LEN);
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 保存收帧通知回调 (cb 可为 NULL 表示取消), 供 ETH Rx ISR 通知上层排空。
 *       - 不应做: 不要在 ISR 里直接回调执行耗时协议处理。
 */
mt_err_t hal_eth_set_rx_callback(struct hal_eth_dev *pdev, hal_eth_rx_cb_t cb, void *ctx)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	pdev->rx_cb  = cb;
	pdev->rx_ctx = ctx;
	return MINI_OK;
}
