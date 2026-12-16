/**
 * @file hal_eth.c
 * @brief STM32F407ZGT6 片内 10/100 以太网 MAC+DMA HAL 强实现 (LL 时钟/SYSCFG + CMSIS ETH 寄存器)
 *
 * 硬件规格 (STM32F407 RM0090 §33):
 *   - Synopsys 10/100 MAC + 增强型链式 DMA 描述符环 (4 TX / 4 RX)
 *   - 支持 RMII (mode=0, SYSCFG->PMC.MII_RMII_SEL=1) 与 MII (mode=1)
 *   - 支持 MDIO 读 PHY BMCR/BMSR 并同步 MACCR.FES / MACCR.DM 速率与双工位
 *   - 零 lwIP 依赖，只处理二层原始帧收发与链路查询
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

#include "f407_hal_common.h"
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"

#define F407_ETH_DESC_COUNT 4U
#define F407_ETH_BUF_SIZE 1536U
#define F407_ETH_SPIN_LIMIT 200000U

/* 增强型 TX 描述符 TDES0 位域 (RM0090 §33.6.6) */
#define F407_TDES0_OWN (1UL << 31)
#define F407_TDES0_IC (1UL << 30)
#define F407_TDES0_LS (1UL << 29)
#define F407_TDES0_FS (1UL << 28)
#define F407_TDES0_TCH (1UL << 20) /* 第二地址链式模式 */

/* 增强型 RX 描述符 RDES0 / RDES1 位域 (RM0090 §33.6.7) */
#define F407_RDES0_OWN (1UL << 31)
#define F407_RDES0_FL_SHIFT 16U
#define F407_RDES0_FL_MASK 0x3FFFU
#define F407_RDES0_ES (1UL << 15)
#define F407_RDES0_FS (1UL << 9)
#define F407_RDES0_LS (1UL << 8)
#define F407_RDES1_RCH (1UL << 14) /* 第二地址链式模式 */

/* IEEE 802.3 标准 PHY 寄存器 */
#define F407_PHY_REG_BMCR 0U
#define F407_PHY_REG_BMSR 1U
#define F407_BMSR_LINK_STATUS (1U << 2)
#define F407_BMCR_SPEED_100 (1U << 13)
#define F407_BMCR_DUPLEX_FULL (1U << 8)

struct f407_eth_desc
{
	volatile uint32_t des0;
	volatile uint32_t des1;
	volatile uint32_t des2;
	volatile uint32_t des3;
};

static struct f407_eth_desc s_tx_descs[F407_ETH_DESC_COUNT] MINI_ALIGNED(4);
static struct f407_eth_desc s_rx_descs[F407_ETH_DESC_COUNT] MINI_ALIGNED(4);
static uint8_t		    s_tx_bufs[F407_ETH_DESC_COUNT][F407_ETH_BUF_SIZE] MINI_ALIGNED(4);
static uint8_t		    s_rx_bufs[F407_ETH_DESC_COUNT][F407_ETH_BUF_SIZE] MINI_ALIGNED(4);
static uint32_t		    s_tx_idx;
static uint32_t		    s_rx_idx;
static struct hal_eth_dev  *s_active_eth;

static uint32_t eth_mdio_cr_bits(void)
{
	/* RM0090 §33.8.1: 按 HCLK 频率选 MDC 时钟分频 (1.0..2.5MHz) */
	uint32_t hclk = SystemCoreClock;
	if (hclk >= 150000000U)
	{
		return ETH_MACMIIAR_CR_Div102;
	}
	if (hclk >= 100000000U)
	{
		return ETH_MACMIIAR_CR_Div62;
	}
	if (hclk >= 60000000U)
	{
		return ETH_MACMIIAR_CR_Div42;
	}
	if (hclk >= 35000000U)
	{
		return ETH_MACMIIAR_CR_Div26;
	}
	return ETH_MACMIIAR_CR_Div16;
}

static mt_err_t eth_mdio_read(ETH_TypeDef *eth, uint8_t phy_addr, uint8_t reg, uint16_t *out)
{
	uint32_t guard = F407_ETH_SPIN_LIMIT;
	while ((eth->MACMIIAR & ETH_MACMIIAR_MB) != 0U)
	{
		if (--guard == 0U)
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	eth->MACMIIAR = (((uint32_t)(phy_addr & 0x1FU) << 11U) & ETH_MACMIIAR_PA) |
			(((uint32_t)(reg & 0x1FU) << 6U) & ETH_MACMIIAR_MR) | eth_mdio_cr_bits() |
			ETH_MACMIIAR_MB;

	guard = F407_ETH_SPIN_LIMIT;
	while ((eth->MACMIIAR & ETH_MACMIIAR_MB) != 0U)
	{
		if (--guard == 0U)
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	*out = (uint16_t)(eth->MACMIIDR & 0xFFFFU);
	return MINI_OK;
}

static void eth_reset_rings(ETH_TypeDef *eth)
{
	s_tx_idx = 0U;
	s_rx_idx = 0U;

	for (uint32_t i = 0U; i < F407_ETH_DESC_COUNT; i++)
	{
		uint32_t next = (i + 1U) % F407_ETH_DESC_COUNT;

		s_tx_descs[i].des0 = F407_TDES0_TCH;
		s_tx_descs[i].des1 = 0U;
		s_tx_descs[i].des2 = (uint32_t)(uintptr_t)s_tx_bufs[i];
		s_tx_descs[i].des3 = (uint32_t)(uintptr_t)&s_tx_descs[next];

		s_rx_descs[i].des0 = F407_RDES0_OWN;
		s_rx_descs[i].des1 = F407_RDES1_RCH | (F407_ETH_BUF_SIZE & 0x1FFFU);
		s_rx_descs[i].des2 = (uint32_t)(uintptr_t)s_rx_bufs[i];
		s_rx_descs[i].des3 = (uint32_t)(uintptr_t)&s_rx_descs[next];
	}
	__DSB();

	eth->DMATDLAR = (uint32_t)(uintptr_t)&s_tx_descs[0];
	eth->DMARDLAR = (uint32_t)(uintptr_t)&s_rx_descs[0];
}

void f407_eth_irq_dispatch(void)
{
	struct hal_eth_dev *dev = s_active_eth;
	ETH_TypeDef *eth   = (dev && dev->cfg.base_addr) ? (ETH_TypeDef *)dev->cfg.base_addr : ETH;
	uint32_t     dmasr = eth->DMASR;

	if ((dmasr & ETH_DMASR_RS) != 0U)
	{
		eth->DMASR = ETH_DMASR_RS | ETH_DMASR_NIS;
		if (dev && dev->is_open && dev->rx_cb)
		{
			dev->rx_cb(dev->rx_ctx);
		}
	}
	else if ((dmasr & (ETH_DMASR_NIS | ETH_DMASR_AIS)) != 0U)
	{
		eth->DMASR = dmasr & (ETH_DMASR_NIS | ETH_DMASR_AIS | ETH_DMASR_TS |
				      ETH_DMASR_RBUS | ETH_DMASR_TBUS);
	}
}

/**
 * @note 平台内部约定:
 *       - 应做: 配置 RMII/MII GPIO、开 MAC/TX/RX 时钟、配置 MAC 地址与 MDIO 时钟分频、
 *               初始化 DMA 收发描述符环 (但保持 DMA 未启动)。
 *       - 不应做: 不要在此直接启动 DMA 或使能收发中断; 校验 cfg->base_addr 与 mtu。
 */
mt_err_t hal_eth_init(struct hal_eth_dev *pdev, const struct hal_eth_config *cfg)
{
	if (!pdev || !cfg || cfg->base_addr == 0U)
	{
		return MINI_ERR_INVAL;
	}

	uint16_t mtu = cfg->mtu ? cfg->mtu : (uint16_t)HAL_ETH_DEFAULT_MTU;
	if (mtu > F407_ETH_BUF_SIZE)
	{
		return MINI_ERR_INVAL;
	}

	pdev->cfg     = *cfg;
	pdev->cfg.mtu = mtu;
	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;

	/* 选择 RMII(mode=0) 或 MII(mode=1): 须在使能 ETH MAC 时钟前配置 SYSCFG->PMC */
	LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_SYSCFG);
	if (cfg->mode == 0U)
	{
		SYSCFG->PMC |= SYSCFG_PMC_MII_RMII_SEL;
	}
	else
	{
		SYSCFG->PMC &= ~SYSCFG_PMC_MII_RMII_SEL;
	}

	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_ETHMAC | LL_AHB1_GRP1_PERIPH_ETHMACTX |
				 LL_AHB1_GRP1_PERIPH_ETHMACRX);

	ETH_TypeDef *eth = (ETH_TypeDef *)cfg->base_addr;

	/* DMA 软件复位 */
	eth->DMABMR |= ETH_DMABMR_SR;
	uint32_t guard = F407_ETH_SPIN_LIMIT;
	while ((eth->DMABMR & ETH_DMABMR_SR) != 0U)
	{
		if (--guard == 0U)
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	/* 写入 6 字节 MAC 地址 */
	eth->MACA0HR = ((uint32_t)cfg->mac[5] << 8U) | (uint32_t)cfg->mac[4];
	eth->MACA0LR = ((uint32_t)cfg->mac[3] << 24U) | ((uint32_t)cfg->mac[2] << 16U) |
		       ((uint32_t)cfg->mac[1] << 8U) | (uint32_t)cfg->mac[0];

	/* 帧过滤: 支持 flags bit0 混杂/接收全部帧，默认单播+广播 */
	eth->MACFFR = ((cfg->flags & 1U) != 0U) ? ETH_MACFFR_RA : 0U;

	/* DMA 总线配置: 增强型描述符 + AAL + 固定突发 */
	eth->DMABMR = ETH_DMABMR_AAB | ETH_DMABMR_FB | ETH_DMABMR_RDP_32Beat |
		      ETH_DMABMR_PBL_32Beat | ETH_DMABMR_EDE;

	eth_reset_rings(eth);
	s_active_eth = pdev;
	/* 契约: init 不提前启动 DMA 与收发中断 */
	return MINI_OK;
}

mt_err_t hal_eth_deinit(struct hal_eth_dev *pdev)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}

	if (pdev->cfg.base_addr != 0U)
	{
		ETH_TypeDef *eth = (ETH_TypeDef *)pdev->cfg.base_addr;
		eth->DMAIER	 = 0U;
		eth->DMAOMR &= ~(ETH_DMAOMR_ST | ETH_DMAOMR_SR);
		eth->MACCR &= ~(ETH_MACCR_TE | ETH_MACCR_RE);
		NVIC_DisableIRQ(ETH_IRQn);
		LL_AHB1_GRP1_DisableClock(LL_AHB1_GRP1_PERIPH_ETHMAC |
					  LL_AHB1_GRP1_PERIPH_ETHMACTX |
					  LL_AHB1_GRP1_PERIPH_ETHMACRX);
		pdev->cfg.base_addr = 0U;
	}

	if (s_active_eth == pdev)
	{
		s_active_eth = NULL;
	}
	pdev->is_open = false;
	pdev->rx_cb   = NULL;
	pdev->rx_ctx  = NULL;
	return MINI_OK;
}

mt_err_t hal_eth_open(struct hal_eth_dev *pdev)
{
	if (!pdev || pdev->cfg.base_addr == 0U)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->is_open)
	{
		return MINI_OK;
	}

	ETH_TypeDef *eth = (ETH_TypeDef *)pdev->cfg.base_addr;
	eth_reset_rings(eth);

	/* 默认 100M 全双工 + 自动剥离填充 CRC (后续 get_link 会同步实际 PHY 协商结果) */
	uint32_t maccr =
		ETH_MACCR_FES | ETH_MACCR_DM | ETH_MACCR_APCS | ETH_MACCR_TE | ETH_MACCR_RE;
	if ((pdev->cfg.flags & 2U) != 0U)
	{
		maccr |= ETH_MACCR_LM; /* 可选 MAC 内部环回 */
	}
	eth->MACCR = maccr;
	eth->DMAOMR =
		ETH_DMAOMR_RSF | ETH_DMAOMR_TSF | ETH_DMAOMR_FEF | ETH_DMAOMR_ST | ETH_DMAOMR_SR;
	eth->DMASR  = 0xFFFFFFFFU;
	eth->DMAIER = ETH_DMAIER_NISE | ETH_DMAIER_RIE;

	s_active_eth  = pdev;
	pdev->is_open = true;
	return MINI_OK;
}

mt_err_t hal_eth_close(struct hal_eth_dev *pdev)
{
	if (!pdev || pdev->cfg.base_addr == 0U)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->is_open)
	{
		return MINI_OK;
	}

	ETH_TypeDef *eth = (ETH_TypeDef *)pdev->cfg.base_addr;
	eth->DMAIER	 = 0U;
	eth->DMAOMR &= ~(ETH_DMAOMR_ST | ETH_DMAOMR_SR);
	eth->MACCR &= ~(ETH_MACCR_TE | ETH_MACCR_RE);
	eth->DMASR  = 0xFFFFFFFFU;
	pdev->is_open = false;
	return MINI_OK;
}

mt_err_t hal_eth_send_frame(struct hal_eth_dev *pdev, const void *frame, size_t len)
{
	if (!pdev || !frame || len == 0U || len > pdev->cfg.mtu || len > F407_ETH_BUF_SIZE)
	{
		return MINI_ERR_INVAL;
	}
	if (!pdev->is_open)
	{
		return MINI_ERR_STATE;
	}

	struct f407_eth_desc *d = &s_tx_descs[s_tx_idx];
	if ((d->des0 & F407_TDES0_OWN) != 0U)
	{
		return MINI_ERR_BUSY;
	}

	const uint8_t *src = (const uint8_t *)frame;
	uint8_t	      *dst = s_tx_bufs[s_tx_idx];
	for (size_t i = 0U; i < len; i++)
	{
		dst[i] = src[i];
	}

	d->des1 = (uint32_t)len & 0x1FFFU;
	__DSB();
	d->des0 = F407_TDES0_OWN | F407_TDES0_LS | F407_TDES0_FS | F407_TDES0_TCH;
	__DSB();

	s_tx_idx = (s_tx_idx + 1U) % F407_ETH_DESC_COUNT;

	ETH_TypeDef *eth = (ETH_TypeDef *)pdev->cfg.base_addr;
	if ((eth->DMASR & ETH_DMASR_TBUS) != 0U)
	{
		eth->DMASR = ETH_DMASR_TBUS;
	}
	eth->DMATPDR = 0U;
	return MINI_OK;
}

mt_err_t hal_eth_recv_frame(struct hal_eth_dev *pdev, void *buf, size_t buf_size, size_t *out_len)
{
	if (!pdev || !buf || !out_len || buf_size == 0U)
	{
		return MINI_ERR_INVAL;
	}
	*out_len = 0U;
	if (!pdev->is_open)
	{
		return MINI_ERR_STATE;
	}

	struct f407_eth_desc *d = &s_rx_descs[s_rx_idx];
	__DSB();
	if ((d->des0 & F407_RDES0_OWN) != 0U)
	{
		return MINI_ERR_AGAIN;
	}

	uint32_t rdes0	 = d->des0;
	uint32_t pkt_len = (rdes0 >> F407_RDES0_FL_SHIFT) & F407_RDES0_FL_MASK;
	bool	 bad_frame =
		((rdes0 & F407_RDES0_ES) != 0U) ||
		((rdes0 & (F407_RDES0_FS | F407_RDES0_LS)) != (F407_RDES0_FS | F407_RDES0_LS));

	/* 归还描述符给 DMA 的公共路径 */
	mt_err_t ret = MINI_OK;
	if (bad_frame || pkt_len == 0U)
	{
		ret = MINI_ERR_IO;
	}
	else
	{
		/* STM32F4 ETH 硬件通常包含末尾 4 字节 FCS */
		size_t copy_len = (pkt_len > 4U) ? (size_t)(pkt_len - 4U) : (size_t)pkt_len;
		if (copy_len > buf_size)
		{
			ret = MINI_ERR_NOMEM;
		}
		else
		{
			const uint8_t *src = s_rx_bufs[s_rx_idx];
			uint8_t	      *dst = (uint8_t *)buf;
			for (size_t i = 0U; i < copy_len; i++)
			{
				dst[i] = src[i];
			}
			*out_len = copy_len;
		}
	}

	d->des1 = F407_RDES1_RCH | (F407_ETH_BUF_SIZE & 0x1FFFU);
	__DSB();
	d->des0 = F407_RDES0_OWN;
	__DSB();

	s_rx_idx = (s_rx_idx + 1U) % F407_ETH_DESC_COUNT;

	ETH_TypeDef *eth = (ETH_TypeDef *)pdev->cfg.base_addr;
	if ((eth->DMASR & ETH_DMASR_RBUS) != 0U)
	{
		eth->DMASR   = ETH_DMASR_RBUS;
		eth->DMARPDR = 0U;
	}
	return ret;
}

mt_err_t hal_eth_get_link(struct hal_eth_dev *pdev, struct hal_eth_link_info *info)
{
	if (!pdev || !info || pdev->cfg.base_addr == 0U)
	{
		return MINI_ERR_INVAL;
	}

	info->link_up	  = false;
	info->speed_mbps  = 0U;
	info->full_duplex = false;

	ETH_TypeDef *eth  = (ETH_TypeDef *)pdev->cfg.base_addr;
	uint16_t     bmsr = 0U;
	uint16_t     bmcr = 0U;

	/* BMSR.LINK_STATUS 为 latch-low，连读两次获得当前实时链路状态 */
	mt_err_t ret = eth_mdio_read(eth, pdev->cfg.phy_addr, F407_PHY_REG_BMSR, &bmsr);
	if (ret != MINI_OK)
	{
		return ret;
	}
	ret = eth_mdio_read(eth, pdev->cfg.phy_addr, F407_PHY_REG_BMSR, &bmsr);
	if (ret != MINI_OK)
	{
		return ret;
	}
	ret = eth_mdio_read(eth, pdev->cfg.phy_addr, F407_PHY_REG_BMCR, &bmcr);
	if (ret != MINI_OK)
	{
		return ret;
	}

	/* 0xFFFF 表示 MDIO 无 PHY 应答 */
	if (bmsr == 0xFFFFU || bmcr == 0xFFFFU)
	{
		return MINI_ERR_IO;
	}

	info->link_up	  = (bmsr & F407_BMSR_LINK_STATUS) != 0U;
	info->speed_mbps  = (bmcr & F407_BMCR_SPEED_100) ? 100U : 10U;
	info->full_duplex = (bmcr & F407_BMCR_DUPLEX_FULL) != 0U;

	if (info->link_up)
	{
		uint32_t maccr = eth->MACCR;
		if (info->speed_mbps == 100U)
		{
			maccr |= ETH_MACCR_FES;
		}
		else
		{
			maccr &= ~ETH_MACCR_FES;
		}
		if (info->full_duplex)
		{
			maccr |= ETH_MACCR_DM;
		}
		else
		{
			maccr &= ~ETH_MACCR_DM;
		}
		eth->MACCR = maccr;
	}
	return MINI_OK;
}

mt_err_t hal_eth_get_mac(const struct hal_eth_dev *pdev, uint8_t mac_out[HAL_ETH_MAC_LEN])
{
	if (!pdev || !mac_out)
	{
		return MINI_ERR_INVAL;
	}
	for (size_t i = 0U; i < HAL_ETH_MAC_LEN; i++)
	{
		mac_out[i] = pdev->cfg.mac[i];
	}
	return MINI_OK;
}

mt_err_t hal_eth_set_rx_callback(struct hal_eth_dev *pdev, hal_eth_rx_cb_t cb, void *ctx)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	pdev->rx_cb  = cb;
	pdev->rx_ctx = ctx;
	return MINI_OK;
}
