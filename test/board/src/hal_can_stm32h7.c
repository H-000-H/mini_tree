/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 FDCAN 硬件直投实现 (支持 RX FIFO0 / FIFO1、引用计数开闭与标准诊断状态字)
 * @note 寄存器：TEST 0x10 / RWD 0x14 / CCCR 0x18 / NBTP 0x1C / ECR 0x40 /
 *       PSR 0x44 / GFC 0x80 / SIDFC 0x84 / XIDFC 0x88 / XIDAM 0x90 /
 *       RXF0C 0xA0 / RXF0S 0xA4 / RXF0A 0xA8 /
 *       RXF1C 0xB0 / RXF1S 0xB4 / RXF1A 0xB8 / RXESC 0xBC /
 *       TXBC 0xC0 / TXFQS 0xC4 / TXESC 0xC8 / TXBRP 0xCC / TXBAR 0xD0 /
 *       TXBCR 0xD4 / TXBTO 0xD8
 */
#include "compiler_compat.h"
#include "hal_can.h"
#include "status.h"

#define CAN_TEST 0x10u
#define CAN_CCCR 0x18u
#define CAN_NBTP 0x1Cu
#define CAN_ECR 0x40u
#define CAN_PSR 0x44u
#define CAN_GFC 0x80u
#define CAN_SIDFC 0x84u
#define CAN_XIDFC 0x88u
#define CAN_XIDAM 0x90u
#define CAN_RXF0C 0xA0u
#define CAN_RXF0S 0xA4u
#define CAN_RXF0A 0xA8u
#define CAN_RXF1C 0xB0u
#define CAN_RXF1S 0xB4u
#define CAN_RXF1A 0xB8u
#define CAN_RXESC 0xBCu
#define CAN_TXBC 0xC0u
#define CAN_TXFQS 0xC4u
#define CAN_TXESC 0xC8u
#define CAN_TXBRP 0xCCu
#define CAN_TXBAR 0xD0u
#define CAN_TXBCR 0xD4u
#define CAN_TXBTO 0xD8u

#define CCCR_INIT (1u << 0)
#define CCCR_CCE (1u << 1)
#define CCCR_TEST (1u << 7)

#define TEST_LBCK (1u << 4)

/* 未匹配帧默认收进 RX FIFO0（0 = FIFO0，1 = FIFO1，2/3 = 丢弃） */
#define GFC_ANFS_FIFO0 (0u << 4)
#define GFC_ANFE_FIFO0 (0u << 2)
#define GFC_ANFS_FIFO1 (1u << 4)
#define GFC_ANFE_FIFO1 (1u << 2)

#define RXFS_FL_MASK 0x7Fu    /* 填充数 */
#define RXFS_PI_SHIFT 16u     /* 写指针 */
#define RXFC_FS_SHIFT 16u     /* FIFO 元素数（7 位） */

#define PSR_LEC_MASK 0x07u
#define PSR_EP (1u << 5)
#define PSR_BO (1u << 7)

/* 分区：4 个发送缓冲 + 4 个 RX FIFO0 元素 + 4 个 RX FIFO1 元素，每元素 4 字 */
#define CAN_TX_FIFO_COUNT 4u
#define CAN_RX_FIFO_COUNT 4u
#define CAN_ELMT_WORDS 4u
#define CAN_TX_RAM_WORD 0u
#define CAN_RX0_RAM_WORD (CAN_TX_FIFO_COUNT * CAN_ELMT_WORDS)
#define CAN_RX1_RAM_WORD ((CAN_TX_FIFO_COUNT + CAN_RX_FIFO_COUNT) * CAN_ELMT_WORDS)
#define CAN_RX_FIFO_WM 2u

/* H7 的两个 FDCAN 实例共用 10KB 消息 RAM，每个实例分配 320 字（1280 字节）互不重叠 */
#define CAN_RAM_AREA_WORDS 320u

#define CAN_SPIN_PER_MS 20000u

#ifndef HAL_CAN_MESSAGE_RAM
#define HAL_CAN_MESSAGE_RAM 0x4000AC00u
#endif

static inline volatile uint32_t *can_reg(uintptr_t base, uint32_t off)
{
	return (volatile uint32_t *)(base + off);
}

static inline volatile uint32_t *can_ram(uint32_t word_off)
{
	return (volatile uint32_t *)(HAL_CAN_MESSAGE_RAM + (word_off * 4u));
}

static inline uint32_t can_area_word(const struct hal_can_bus_host *host)
{
	return (host->hw_idx > 0) ? ((uint32_t)host->hw_idx * CAN_RAM_AREA_WORDS) : 0u;
}

static uint32_t can_spin_budget(uint32_t timeout_ms)
{
	return (timeout_ms == 0u) ? 0u : (timeout_ms * CAN_SPIN_PER_MS);
}

static mt_err_t can_wait_bits(uintptr_t can, uint32_t off, uint32_t mask, int want_set,
			      uint32_t timeout_ms)
{
	const uint32_t budget = can_spin_budget(timeout_ms);
	uint32_t       guard  = 0u;

	for (;;) {
		const int is_set = ((*can_reg(can, off) & mask) != 0u) ? 1 : 0;

		if (is_set == want_set)
			return MINI_OK;
		if (++guard > budget)
			return MINI_ERR_TIMEOUT;
	}
}

static uint32_t can_nbtp(const struct hal_can_bus_config *cfg)
{
	const uint32_t brp   = (cfg->prescaler > 0u) ? (cfg->prescaler - 1u) : 0u;
	const uint32_t tseg1 = (cfg->bs1 > 0u) ? (cfg->bs1 - 1u) : 0u;
	const uint32_t tseg2 = (cfg->bs2 > 0u) ? (cfg->bs2 - 1u) : 0u;
	const uint32_t sjw   = (cfg->sjw > 0u) ? (cfg->sjw - 1u) : 0u;

	return ((sjw & 0x7Fu) << 25) | ((brp & 0x1FFu) << 16) | ((tseg1 & 0xFFu) << 8) |
	       (tseg2 & 0x7Fu);
}

static void can_write_element(volatile uint32_t *elmt, const struct can_frame *frame)
{
	uint32_t t0 = (frame->can_id & CAN_EFF_FLAG) ? (frame->can_id & CAN_EFF_MASK)
						     : ((frame->can_id & CAN_SFF_MASK) << 18);
	uint32_t t1  = ((uint32_t)frame->can_dlc & 0xFu) << 16;
	uint32_t db0 = 0u;
	uint32_t db1 = 0u;

	if (frame->can_id & CAN_EFF_FLAG)
		t0 |= (1u << 30);
	if (frame->can_id & CAN_RTR_FLAG)
		t0 |= (1u << 29);

	for (uint32_t i = 0u; i < 4u && i < frame->can_dlc; i++)
		db0 |= ((uint32_t)frame->data[i]) << (i * 8u);
	for (uint32_t i = 4u; i < 8u && i < frame->can_dlc; i++)
		db1 |= ((uint32_t)frame->data[i]) << ((i - 4u) * 8u);

	elmt[0] = t0;
	elmt[1] = t1;
	elmt[2] = db0;
	elmt[3] = db1;
}

static void can_read_element(const volatile uint32_t *elmt, struct can_frame *frame)
{
	const uint32_t t0  = elmt[0];
	const uint32_t t1  = elmt[1];
	const uint32_t db0 = elmt[2];
	const uint32_t db1 = elmt[3];
	uint8_t	       dlc = (uint8_t)((t1 >> 16) & 0xFu);

	if (dlc > CAN_MAX_DLEN)
		dlc = CAN_MAX_DLEN;

	frame->can_id = (t0 & (1u << 30)) ? (t0 & CAN_EFF_MASK) : ((t0 >> 18) & CAN_SFF_MASK);
	if (t0 & (1u << 30))
		frame->can_id |= CAN_EFF_FLAG;
	if (t0 & (1u << 29))
		frame->can_id |= CAN_RTR_FLAG;

	frame->can_dlc = dlc;
	frame->__pad   = 0u;
	frame->__res0  = 0u;
	frame->__res1  = 0u;

	for (uint32_t i = 0u; i < 4u; i++)
		frame->data[i] = (i < dlc) ? (uint8_t)(db0 >> (i * 8u)) : 0u;
	for (uint32_t i = 4u; i < 8u; i++)
		frame->data[i] = (i < dlc) ? (uint8_t)(db1 >> ((i - 4u) * 8u)) : 0u;
}

/*============================================================================*/
/* 控制器生命周期                                                             */
/*============================================================================*/

mt_err_t hal_can_bus_host_init(struct hal_can_bus_host *host, int hw_idx,
			       const struct hal_can_bus_config *cfg)
{
	if (!host || !cfg || !cfg->can)
		return MINI_ERR_INVAL;

	host->cfg	= *cfg;
	host->can	= cfg->can;
	host->priv	= NULL;
	host->rx_cb	= NULL;
	host->rx_user	= NULL;
	host->hw_idx	= hw_idx;
	host->ref_count = 0;
	host->bus_ready = false;
	host->hw_inited = false;

	return MINI_OK;
}

mt_err_t hal_can_bus_host_deinit(struct hal_can_bus_host *host)
{
	if (!host || !host->can)
		return MINI_ERR_INVAL;

	*can_reg(host->can, CAN_CCCR) |= CCCR_INIT;

	host->bus_ready = false;
	host->hw_inited = false;
	host->ref_count = 0;

	return MINI_OK;
}

mt_err_t hal_can_hw_open(struct hal_can_bus_host *host)
{
	const struct hal_can_bus_config *cfg;
	uint32_t			 area_base;

	if (!host || !host->can)
		return MINI_ERR_INVAL;

	if (host->hw_inited) {
		host->ref_count++;
		return MINI_OK;
	}

	cfg	  = &host->cfg;
	area_base = can_area_word(host);

	/* 进入配置态 */
	*can_reg(host->can, CAN_CCCR) |= (CCCR_INIT | CCCR_CCE);
	if (can_wait_bits(host->can, CAN_CCCR, CCCR_INIT, 1, 10u) != MINI_OK)
		return MINI_ERR_TIMEOUT;

	*can_reg(host->can, CAN_NBTP) = can_nbtp(cfg);

	/* 消息 RAM 分区：TX FIFO + RX FIFO0 + RX FIFO1 */
	*can_reg(host->can, CAN_TXESC) = 0u;
	*can_reg(host->can, CAN_TXBC)  = (1u << 30) | ((uint32_t)CAN_TX_FIFO_COUNT << 24) |
					((area_base + CAN_TX_RAM_WORD) << 2);

	*can_reg(host->can, CAN_RXESC) = 0u;
	*can_reg(host->can, CAN_RXF0C) = ((uint32_t)CAN_RX_FIFO_WM << 24) |
					 ((uint32_t)CAN_RX_FIFO_COUNT << 16) |
					 ((area_base + CAN_RX0_RAM_WORD) << 2);
	*can_reg(host->can, CAN_RXF1C) = ((uint32_t)CAN_RX_FIFO_WM << 24) |
					 ((uint32_t)CAN_RX_FIFO_COUNT << 16) |
					 ((area_base + CAN_RX1_RAM_WORD) << 2);

	/* 默认未匹配帧路由至 RX FIFO0 */
	*can_reg(host->can, CAN_SIDFC) = 0u;
	*can_reg(host->can, CAN_XIDFC) = 0u;
	*can_reg(host->can, CAN_XIDAM) = CAN_EFF_MASK;
	*can_reg(host->can, CAN_GFC)   = GFC_ANFS_FIFO0 | GFC_ANFE_FIFO0;

	/* 回环位按 cfg->mode 显式写入，避免上次残留 */
	*can_reg(host->can, CAN_CCCR) |= CCCR_TEST;
	*can_reg(host->can, CAN_TEST) = ((cfg->mode & 1u) != 0u) ? TEST_LBCK : 0u;

	/* 退出配置态（INIT 与 CCE 必须一并清除） */
	*can_reg(host->can, CAN_CCCR) &= ~(CCCR_INIT | CCCR_CCE);
	if (can_wait_bits(host->can, CAN_CCCR, CCCR_INIT, 0, 10u) != MINI_OK)
		return MINI_ERR_TIMEOUT;

	host->hw_inited = true;
	host->bus_ready = true;
	host->ref_count = 1;

	return MINI_OK;
}

mt_err_t hal_can_hw_close(struct hal_can_bus_host *host)
{
	if (!host || !host->can)
		return MINI_ERR_INVAL;

	if (host->ref_count > 1) {
		host->ref_count--;
		return MINI_OK;
	}

	host->ref_count = 0;
	host->hw_inited = false;
	host->bus_ready = false;
	*can_reg(host->can, CAN_CCCR) |= CCCR_INIT;

	return MINI_OK;
}

/*============================================================================*/
/* 过滤器与状态                                                               */
/*============================================================================*/

mt_err_t hal_can_filter_config(struct hal_can_bus_host		  *host,
			       const struct hal_can_filter_config *filter)
{
	uint32_t gfc;
	bool	 was_running;

	if (!host || !host->can || !filter || (filter->fifo >= HAL_CAN_FIFO_COUNT))
		return MINI_ERR_INVAL;

	/* GFC / XIDAM 属于受 CCE 保护寄存器；若已在运行态，短暂切 INIT|CCE 更新后恢复 */
	was_running = ((*can_reg(host->can, CAN_CCCR) & CCCR_INIT) == 0u);
	if (was_running) {
		*can_reg(host->can, CAN_CCCR) |= (CCCR_INIT | CCCR_CCE);
		(void)can_wait_bits(host->can, CAN_CCCR, CCCR_INIT, 1, 5u);
	}

	*can_reg(host->can, CAN_XIDAM) = CAN_EFF_MASK;

	gfc = *can_reg(host->can, CAN_GFC);
	gfc &= ~((3u << 4) | (3u << 2));
	gfc |= (filter->fifo == 0u) ? (GFC_ANFS_FIFO0 | GFC_ANFE_FIFO0)
				    : (GFC_ANFS_FIFO1 | GFC_ANFE_FIFO1);
	*can_reg(host->can, CAN_GFC) = gfc;

	if (was_running) {
		*can_reg(host->can, CAN_CCCR) &= ~(CCCR_INIT | CCCR_CCE);
		(void)can_wait_bits(host->can, CAN_CCCR, CCCR_INIT, 0, 5u);
	}

	return MINI_OK;
}

mt_err_t hal_can_get_state(struct hal_can_bus_host *host, uint32_t *out_state)
{
	uint32_t cccr;
	uint32_t psr;
	uint32_t ecr;
	uint32_t norm_state;
	uint32_t tec;
	uint32_t rec;

	if (!host || !host->can || !out_state)
		return MINI_ERR_INVAL;

	cccr = *can_reg(host->can, CAN_CCCR);
	psr  = *can_reg(host->can, CAN_PSR);
	ecr  = *can_reg(host->can, CAN_ECR);

	if (!host->bus_ready || ((cccr & CCCR_INIT) != 0u))
		norm_state = HAL_CAN_STATE_STOPPED;
	else if ((psr & PSR_BO) != 0u)
		norm_state = HAL_CAN_STATE_BUS_OFF;
	else if ((psr & PSR_EP) != 0u)
		norm_state = HAL_CAN_STATE_ERROR_PASSIVE;
	else
		norm_state = HAL_CAN_STATE_ERROR_ACTIVE;

	tec = ecr & 0xFFu;
	rec = (ecr >> 8) & 0x7Fu;

	*out_state = HAL_CAN_DIAG_PACK(norm_state, rec, tec, psr & PSR_LEC_MASK);
	return MINI_OK;
}

/*============================================================================*/
/* 收发                                                                       */
/*============================================================================*/

static volatile uint32_t *can_element(uintptr_t can, uint32_t cfg_off, uint32_t index)
{
	const uint32_t start_word = (*can_reg(can, cfg_off) >> 2) & 0x3FFFu;

	return can_ram(start_word + (index * CAN_ELMT_WORDS));
}

static uint32_t can_tx_slots(uintptr_t can)
{
	const uint32_t txbc = *can_reg(can, CAN_TXBC);
	const uint32_t ndtb = (txbc >> 16) & 0x3Fu;
	const uint32_t tfqs = (txbc >> 24) & 0x3Fu;

	return ndtb + tfqs;
}

mt_err_t hal_can_transmit(struct hal_can_bus_host *host, const struct can_frame *frame,
			  uint32_t timeout_ms)
{
	uintptr_t	   can;
	uint32_t	   slots;
	uint32_t	   budget;
	uint32_t	   guard = 0u;
	uint32_t	   index = 0xFFFFFFFFu;
	volatile uint32_t *elmt;

	if (!host || !host->can || !hal_can_frame_is_valid(frame))
		return MINI_ERR_INVAL;
	if (!host->bus_ready)
		return MINI_ERR_STATE;

	can   = host->can;
	slots = can_tx_slots(can);
	if ((slots == 0u) || (slots > 32u))
		return MINI_ERR_NOTSUPP;

	budget = can_spin_budget(timeout_ms);

	/* 等待空闲发送槽位 */
	for (;;) {
		const uint32_t pending = *can_reg(can, CAN_TXBRP);

		for (uint32_t i = 0u; i < slots; i++) {
			if ((pending & (1u << i)) == 0u) {
				index = i;
				break;
			}
		}
		if (index != 0xFFFFFFFFu)
			break;
		if (++guard > budget)
			return (timeout_ms == 0u) ? MINI_ERR_AGAIN : MINI_ERR_TIMEOUT;
	}

	elmt = can_element(can, CAN_TXBC, index);
	can_write_element(elmt, frame);

	*can_reg(can, CAN_TXBAR) = (1u << index);

	if (can_wait_bits(can, CAN_TXBRP, (1u << index), 0, timeout_ms) != MINI_OK)
		return MINI_ERR_TIMEOUT;

	return MINI_OK;
}

mt_err_t hal_can_receive(struct hal_can_bus_host *host, struct can_frame *frame, uint32_t fifo,
			 uint32_t timeout_ms)
{
	uintptr_t	   can;
	uint32_t	   rxfc_off;
	uint32_t	   rxfs_off;
	uint32_t	   rxfa_off;
	uint32_t	   budget;
	uint32_t	   guard = 0u;
	uint32_t	   rxfs;
	uint32_t	   fill;
	uint32_t	   put_index;
	uint32_t	   fifo_size;
	uint32_t	   get_index;
	volatile uint32_t *elmt;

	if (!host || !host->can || !frame || (fifo >= HAL_CAN_FIFO_COUNT))
		return MINI_ERR_INVAL;
	if (!host->bus_ready)
		return MINI_ERR_STATE;

	can	 = host->can;
	rxfc_off = (fifo == 0u) ? CAN_RXF0C : CAN_RXF1C;
	rxfs_off = (fifo == 0u) ? CAN_RXF0S : CAN_RXF1S;
	rxfa_off = (fifo == 0u) ? CAN_RXF0A : CAN_RXF1A;
	budget	 = can_spin_budget(timeout_ms);

	fifo_size = (*can_reg(can, rxfc_off) >> RXFC_FS_SHIFT) & 0x7Fu;
	if (fifo_size == 0u)
		return MINI_ERR_NOTSUPP;

	for (;;) {
		rxfs = *can_reg(can, rxfs_off);
		if ((rxfs & RXFS_FL_MASK) != 0u)
			break;
		if (++guard > budget)
			return (timeout_ms == 0u) ? MINI_ERR_AGAIN : MINI_ERR_TIMEOUT;
	}

	fill	  = rxfs & RXFS_FL_MASK;
	put_index = (rxfs >> RXFS_PI_SHIFT) & 0x3Fu;
	get_index = (put_index + fifo_size - fill) % fifo_size;

	elmt = can_element(can, rxfc_off, get_index);
	can_read_element(elmt, frame);

	*can_reg(can, rxfa_off) = get_index;

	return MINI_OK;
}
