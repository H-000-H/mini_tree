/**
 * @file hal_eth.c
 * @author H-000-H
 * @brief Ethernet HAL 弱桩实现 (供板级 OBJECT 库强符号覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 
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

/**
 * @note 平台内部约定:
 *       - 应做: 配置 RMII/MII GPIO、开 MAC/TX/RX 时钟、配置 MAC 地址与 MDIO 时钟分频、
 *               初始化 DMA 收发描述符环 (但保持 DMA 未启动)。
 *       - 不应做: 不要在此直接启动 DMA 或使能收发中断; 校验 cfg->base_addr 与 mtu。
 */
MINI_WEAK mt_err_t hal_eth_init(struct hal_eth_dev *pdev, const struct hal_eth_config *cfg)
{
	if (!pdev || !cfg || cfg->base_addr == 0U)
		return MINI_ERR_INVAL;
	pdev->cfg     = *cfg;
	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 停止 MAC/DMA 并关闭时钟与中断。
 *       - 不应做: 未打开时调用不得崩溃。
 */
MINI_WEAK mt_err_t hal_eth_deinit(struct hal_eth_dev *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 复位/启动 PHY 自协商、绑定描述符环、使能 MAC TX/RX 与 DMA。
 *       - 不应做: 链路未 UP 时不要死等阻塞 open 返回 (链路状态通过 hal_eth_get_link 查询)。
 */
MINI_WEAK mt_err_t hal_eth_open(struct hal_eth_dev *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 停止 MAC/DMA 收发并置 pdev->is_open = false。
 *       - 不应做: 不要清空已配置的 cfg。
 */
MINI_WEAK mt_err_t hal_eth_close(struct hal_eth_dev *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->is_open = false;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 将完整二层帧写入当前空闲 TX 描述符并触发 DMA 发送 (DMATPDR);
 *               TX 描述符满时返回 MINI_ERR_BUSY 或 MINI_ERR_AGAIN。
 *       - 不应做: 不要假定 frame 长期有效, 必须在函数返回前拷入 DMA TX 缓冲; 校验 len <= mtu。
 */
MINI_WEAK mt_err_t hal_eth_send_frame(struct hal_eth_dev *pdev, const void *frame, size_t len)
{
	if (!pdev || !frame || len == 0U)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 检查当前 RX 描述符是否由 CPU 持有 (OWN==0); 有帧则拷贝至 buf,
 *               回填 *out_len 并把描述符交还 DMA (OWN=1); 无帧时返回 MINI_ERR_AGAIN。
 *       - 不应做: 不可阻塞等待收包; 若帧长超过 buf_size, 丢弃/归还描述符并返回 MINI_ERR_NOMEM。
 */
MINI_WEAK mt_err_t hal_eth_recv_frame(struct hal_eth_dev *pdev, void *buf, size_t buf_size,
				      size_t *out_len)
{
	if (!pdev || !buf || !out_len || buf_size == 0U)
		return MINI_ERR_INVAL;
	*out_len = 0U;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 读取 PHY MDIO 状态寄存器 (BMCR/BMSR 等) 更新 info->link_up / speed_mbps /
 *               full_duplex, 并同步 MAC 双工/速率控制位。
 *       - 不应做: MDIO 读取失败时不可虚假报告 link_up = true。
 */
MINI_WEAK mt_err_t hal_eth_get_link(struct hal_eth_dev *pdev, struct hal_eth_link_info *info)
{
	if (!pdev || !info)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @note 平台内部约定:
 *       - 应做: 返回当前有效 MAC 地址 (6 字节)。
 *       - 不应做: 不可对 NULL 指针写入。
 */
MINI_WEAK mt_err_t hal_eth_get_mac(const struct hal_eth_dev *pdev,
				   uint8_t		     mac_out[HAL_ETH_MAC_LEN])
{
	if (!pdev || !mac_out)
		return MINI_ERR_INVAL;
	for (size_t i = 0U; i < HAL_ETH_MAC_LEN; i++)
		mac_out[i] = pdev->cfg.mac[i];
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 保存收帧通知回调 (cb 可为 NULL 表示取消), 供 ETH Rx ISR 通知上层排空。
 *       - 不应做: 不要在 ISR 里直接回调执行耗时协议处理。
 */
MINI_WEAK mt_err_t hal_eth_set_rx_callback(struct hal_eth_dev *pdev, hal_eth_rx_cb_t cb, void *ctx)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->rx_cb  = cb;
	pdev->rx_ctx = ctx;
	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 使能或屏蔽 MAC RX DMA 中断及 NVIC。
 *       - 不应做: 不得在 HAL 内部写死 ETH_IRQHandler。
 */
MINI_WEAK mt_err_t hal_eth_irq_enable(struct hal_eth_dev *pdev, bool enable)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	(void)enable;
	return MINI_ERR_NOTSUPP;
}
