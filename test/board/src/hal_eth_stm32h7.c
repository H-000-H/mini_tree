/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H743 以太网 DWC ETH QoS 硬件直投实现 (适配 Renode SynopsysDWCEthernetQualityOfService)
 */
#include "compiler_compat.h"
#include "hal_eth.h"
#include "mini_arch.h"
#include "status.h"

/* RCC AHB1ENR (0x580244D8): ETH1MACEN=15, ETH1TXEN=16, ETH1RXEN=17 */
#define RCC_ETH1_EN_MASK ((1u << 15) | (1u << 16) | (1u << 17))

/* MAC 寄存器偏移 (base = 0x40028000) */
#define ETH_MACCR 0x0000u
#define ETH_MACPFR 0x0008u
#define ETH_MACMDIOAR 0x0200u
#define ETH_MACMDIODR 0x0204u
#define ETH_MACA0HR 0x0300u
#define ETH_MACA0LR 0x0304u

/* MTL 寄存器偏移 */
#define ETH_MTLTXQOMR 0x0D00u
#define ETH_MTLRXQOMR 0x0D30u

/* DMA 寄存器偏移 */
#define ETH_DMAMR 0x1000u
#define ETH_DMASBMR 0x1004u
#define ETH_DMACCR 0x1100u
#define ETH_DMACTXCR 0x1104u
#define ETH_DMACRXCR 0x1108u
#define ETH_DMACTXDLAR 0x1114u
#define ETH_DMACRXDLAR 0x111Cu
#define ETH_DMACTXDTPR 0x1120u
#define ETH_DMACRXDTPR 0x1128u
#define ETH_DMACTXRLR 0x112Cu
#define ETH_DMACRXRLR 0x1130u

#define MACCR_RE (1u << 0)
#define MACCR_TE (1u << 1)
#define MACCR_DM (1u << 13)
#define MACCR_FES (1u << 14)
#define MACCR_ACS (1u << 20)
#define MACCR_CST (1u << 21)

#define MACMDIOAR_MB (1u << 0)
#define MACMDIOAR_GOC_READ (3u << 2)
#define MACMDIOAR_CR_DIV (4u << 8)

#define DMAMR_SWR (1u << 0)
#define DMACTXCR_ST (1u << 0)
#define DMACRXCR_SR (1u << 0)

#define DESC_OWN (1u << 31)
#define DESC_TX_FD (1u << 29)
#define DESC_TX_LD (1u << 28)
#define DESC_RX_BUF1V (1u << 24)
#define DESC_LEN_MASK 0x7FFFu

#define PHY_REG_BMCR 0u
#define PHY_REG_BMSR 1u
#define BMSR_LINK_STATUS (1u << 2)
#define BMCR_SPEED_100 (1u << 13)
#define BMCR_DUPLEX_FULL (1u << 8)

#define ETH_DESC_COUNT 4u
#define ETH_BUF_SIZE 1536u
#define ETH_MDIO_SPIN_LIMIT 100000u

struct eth_dma_desc {
	volatile uint32_t des0;
	volatile uint32_t des1;
	volatile uint32_t des2;
	volatile uint32_t des3;
};

static struct eth_dma_desc tx_descs[ETH_DESC_COUNT] MINI_ALIGNED(32);
static struct eth_dma_desc rx_descs[ETH_DESC_COUNT] MINI_ALIGNED(32);
static uint8_t		   tx_bufs[ETH_DESC_COUNT][ETH_BUF_SIZE] MINI_ALIGNED(32);
static uint8_t		   rx_bufs[ETH_DESC_COUNT][ETH_BUF_SIZE] MINI_ALIGNED(32);
static uint32_t		   g_tx_idx = 0u;
static uint32_t		   g_rx_idx = 0u;

static volatile uint32_t *eth_reg(uintptr_t base, uint32_t off)
{
	return (volatile uint32_t *)(base + off);
}

static mt_err_t eth_mdio_read(uintptr_t base, uint8_t phy_addr, uint8_t reg, uint16_t *out)
{
	uint32_t ar = ((uint32_t)(phy_addr & 0x1Fu) << 21) | ((uint32_t)(reg & 0x1Fu) << 16) |
		      MACMDIOAR_CR_DIV | MACMDIOAR_GOC_READ | MACMDIOAR_MB;
	*eth_reg(base, ETH_MACMDIOAR) = ar;

	for (uint32_t i = 0u; i < ETH_MDIO_SPIN_LIMIT; i++) {
		if ((*eth_reg(base, ETH_MACMDIOAR) & MACMDIOAR_MB) == 0u) {
			*out = (uint16_t)(*eth_reg(base, ETH_MACMDIODR) & 0xFFFFu);
			return MINI_OK;
		}
	}
	return MINI_ERR_TIMEOUT;
}

static void eth_reset_rings(uintptr_t base)
{
	g_tx_idx = 0u;
	g_rx_idx = 0u;

	for (uint32_t i = 0u; i < ETH_DESC_COUNT; i++) {
		tx_descs[i].des0 = (uint32_t)(uintptr_t)tx_bufs[i];
		tx_descs[i].des1 = 0u;
		tx_descs[i].des2 = 0u;
		tx_descs[i].des3 = 0u;

		rx_descs[i].des0 = (uint32_t)(uintptr_t)rx_bufs[i];
		rx_descs[i].des1 = 0u;
		rx_descs[i].des2 = 0u;
		rx_descs[i].des3 = DESC_OWN | DESC_RX_BUF1V;
	}
	arch_dmb();

	*eth_reg(base, ETH_DMACCR)     = 0u;
	*eth_reg(base, ETH_DMACTXDLAR) = (uint32_t)(uintptr_t)&tx_descs[0];
	*eth_reg(base, ETH_DMACTXRLR)  = ETH_DESC_COUNT - 1u;
	*eth_reg(base, ETH_DMACTXDTPR) = (uint32_t)(uintptr_t)&tx_descs[0];

	*eth_reg(base, ETH_DMACRXDLAR) = (uint32_t)(uintptr_t)&rx_descs[0];
	*eth_reg(base, ETH_DMACRXRLR)  = ETH_DESC_COUNT - 1u;
	*eth_reg(base, ETH_DMACRXDTPR) = (uint32_t)(uintptr_t)&rx_descs[ETH_DESC_COUNT - 1u];
}

mt_err_t hal_eth_init(struct hal_eth_dev *pdev, const struct hal_eth_config *cfg)
{
	if (!pdev || !cfg || cfg->base_addr == 0U || cfg->mtu == 0U || cfg->mtu > ETH_BUF_SIZE)
		return MINI_ERR_INVAL;

	pdev->cfg     = *cfg;
	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;

	if (cfg->clk_reg != 0U)
		*(volatile uint32_t *)cfg->clk_reg |= RCC_ETH1_EN_MASK;

	/* DMA 软复位 */
	*eth_reg(cfg->base_addr, ETH_DMAMR) = DMAMR_SWR;
	for (uint32_t i = 0u; i < ETH_MDIO_SPIN_LIMIT; i++) {
		if ((*eth_reg(cfg->base_addr, ETH_DMAMR) & DMAMR_SWR) == 0u)
			break;
	}

	*eth_reg(cfg->base_addr, ETH_DMASBMR) = 1u;
	*eth_reg(cfg->base_addr, ETH_MACA0HR) =
		((uint32_t)cfg->mac[5] << 8) | (uint32_t)cfg->mac[4];
	*eth_reg(cfg->base_addr, ETH_MACA0LR) = ((uint32_t)cfg->mac[3] << 24) |
						((uint32_t)cfg->mac[2] << 16) |
						((uint32_t)cfg->mac[1] << 8) | (uint32_t)cfg->mac[0];
	*eth_reg(cfg->base_addr, ETH_MACPFR) = (1u << 31); /* RA: 接收所有有效以太网帧 */

	eth_reset_rings(cfg->base_addr);
	return MINI_OK;
}

mt_err_t hal_eth_deinit(struct hal_eth_dev *pdev)
{
	if (!pdev)
		return MINI_ERR_INVAL;

	if (pdev->cfg.base_addr != 0U) {
		*eth_reg(pdev->cfg.base_addr, ETH_MACCR)    = 0u;
		*eth_reg(pdev->cfg.base_addr, ETH_DMACTXCR) = 0u;
		*eth_reg(pdev->cfg.base_addr, ETH_DMACRXCR) = 0u;
	}
	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;
	return MINI_OK;
}

mt_err_t hal_eth_open(struct hal_eth_dev *pdev)
{
	if (!pdev || pdev->cfg.base_addr == 0U)
		return MINI_ERR_INVAL;

	uintptr_t base = pdev->cfg.base_addr;
	eth_reset_rings(base);

	*eth_reg(base, ETH_MTLTXQOMR) = (2u << 2) | (1u << 1);
	*eth_reg(base, ETH_MTLRXQOMR) = (1u << 5);
	*eth_reg(base, ETH_DMACRXCR)  = DMACRXCR_SR | (ETH_BUF_SIZE << 1);
	*eth_reg(base, ETH_DMACTXCR)  = DMACTXCR_ST;
	*eth_reg(base, ETH_MACCR) =
		MACCR_TE | MACCR_RE | MACCR_DM | MACCR_FES | MACCR_ACS | MACCR_CST;

	pdev->is_open = true;
	return MINI_OK;
}

mt_err_t hal_eth_close(struct hal_eth_dev *pdev)
{
	if (!pdev || pdev->cfg.base_addr == 0U)
		return MINI_ERR_INVAL;

	uintptr_t base		     = pdev->cfg.base_addr;
	*eth_reg(base, ETH_MACCR)    = 0u;
	*eth_reg(base, ETH_DMACTXCR) = 0u;
	*eth_reg(base, ETH_DMACRXCR) = 0u;
	pdev->is_open		     = false;
	return MINI_OK;
}

mt_err_t hal_eth_send_frame(struct hal_eth_dev *pdev, const void *frame, size_t len)
{
	if (!pdev || !frame || len == 0U || len > pdev->cfg.mtu || len > ETH_BUF_SIZE)
		return MINI_ERR_INVAL;
	if (!pdev->is_open)
		return MINI_ERR_STATE;

	struct eth_dma_desc *d = &tx_descs[g_tx_idx];
	if ((d->des3 & DESC_OWN) != 0u)
		return MINI_ERR_BUSY;

	const uint8_t *src = (const uint8_t *)frame;
	uint8_t	      *dst = tx_bufs[g_tx_idx];
	for (size_t i = 0u; i < len; i++)
		dst[i] = src[i];

	d->des0 = (uint32_t)(uintptr_t)dst;
	d->des1 = 0u;
	d->des2 = (uint32_t)len & 0x3FFFu;
	arch_dmb();
	d->des3 = DESC_OWN | DESC_TX_FD | DESC_TX_LD | ((uint32_t)len & DESC_LEN_MASK);
	arch_dmb();

	g_tx_idx = (g_tx_idx + 1u) % ETH_DESC_COUNT;
	*eth_reg(pdev->cfg.base_addr, ETH_DMACTXDTPR) = (uint32_t)(uintptr_t)&tx_descs[g_tx_idx];
	return MINI_OK;
}

mt_err_t hal_eth_recv_frame(struct hal_eth_dev *pdev, void *buf, size_t buf_size, size_t *out_len)
{
	if (!pdev || !buf || !out_len || buf_size == 0U)
		return MINI_ERR_INVAL;
	*out_len = 0U;
	if (!pdev->is_open)
		return MINI_ERR_STATE;

	struct eth_dma_desc *d = &rx_descs[g_rx_idx];
	arch_dmb();
	if ((d->des3 & DESC_OWN) != 0u)
		return MINI_ERR_AGAIN;

	uint32_t pkt_len = d->des3 & DESC_LEN_MASK;
	/* 部分硬件/仿真器带 4 字节 FCS; 确保不越界拷贝 */
	size_t copy_len = (size_t)pkt_len;
	if (copy_len > buf_size) {
		d->des0 = (uint32_t)(uintptr_t)rx_bufs[g_rx_idx];
		d->des1 = 0u;
		d->des2 = 0u;
		arch_dmb();
		d->des3  = DESC_OWN | DESC_RX_BUF1V;
		g_rx_idx = (g_rx_idx + 1u) % ETH_DESC_COUNT;
		*eth_reg(pdev->cfg.base_addr, ETH_DMACRXDTPR) = (uint32_t)(uintptr_t)d;
		return MINI_ERR_NOMEM;
	}

	const uint8_t *src = rx_bufs[g_rx_idx];
	uint8_t	      *dst = (uint8_t *)buf;
	for (size_t i = 0u; i < copy_len; i++)
		dst[i] = src[i];
	*out_len = copy_len;

	d->des0 = (uint32_t)(uintptr_t)rx_bufs[g_rx_idx];
	d->des1 = 0u;
	d->des2 = 0u;
	arch_dmb();
	d->des3  = DESC_OWN | DESC_RX_BUF1V;
	g_rx_idx = (g_rx_idx + 1u) % ETH_DESC_COUNT;
	*eth_reg(pdev->cfg.base_addr, ETH_DMACRXDTPR) = (uint32_t)(uintptr_t)d;
	return MINI_OK;
}

mt_err_t hal_eth_get_link(struct hal_eth_dev *pdev, struct hal_eth_link_info *info)
{
	if (!pdev || !info || pdev->cfg.base_addr == 0U)
		return MINI_ERR_INVAL;

	uint16_t bmsr = 0u;
	uint16_t bmcr = 0u;
	mt_err_t rc   = eth_mdio_read(pdev->cfg.base_addr, pdev->cfg.phy_addr, PHY_REG_BMSR, &bmsr);
	if (rc != MINI_OK)
		return rc;
	rc = eth_mdio_read(pdev->cfg.base_addr, pdev->cfg.phy_addr, PHY_REG_BMCR, &bmcr);
	if (rc != MINI_OK)
		return rc;

	info->link_up	  = (bmsr & BMSR_LINK_STATUS) != 0u;
	info->speed_mbps  = (bmcr & BMCR_SPEED_100) ? 100u : 10u;
	info->full_duplex = (bmcr & BMCR_DUPLEX_FULL) != 0u;
	return MINI_OK;
}

mt_err_t hal_eth_get_mac(const struct hal_eth_dev *pdev, uint8_t mac_out[HAL_ETH_MAC_LEN])
{
	if (!pdev || !mac_out)
		return MINI_ERR_INVAL;
	for (size_t i = 0u; i < HAL_ETH_MAC_LEN; i++)
		mac_out[i] = pdev->cfg.mac[i];
	return MINI_OK;
}

mt_err_t hal_eth_set_rx_callback(struct hal_eth_dev *pdev, hal_eth_rx_cb_t cb, void *ctx)
{
	if (!pdev)
		return MINI_ERR_INVAL;
	pdev->rx_cb  = cb;
	pdev->rx_ctx = ctx;
	return MINI_OK;
}
