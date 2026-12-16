/**
 * @file hal_can.c
 * @brief STM32F103C8T6 CAN HAL (基于 ST HAL stm32f1xx_hal_can.h + LL GPIO/RCC)
 * @note  STM32F103C8T6 仅含 CAN1 (14 组过滤器 bank 0..13), 挂载 APB1 (36 MHz)。
 *        位时序与工作模式兼容 DTS 传入裸 TQ 数值 (如 sjw=1..4, bs1=1..16, bs2=1..8)
 *        或直接传入 ST HAL 宏 (CAN_SJW_* / CAN_BS1_* / CAN_BS2_* / CAN_MODE_*)。
 *
 * +------------------------------------------------------------------------------------------------+
 * | VFS (vfs-can.c) DTS -> HAL 字段映射                                                            |
 * +------+---------------------------------------------+-------------------------------------------+
 * | 级别 | DTS 属性                                    | HAL 配置字段                              |
 * +------+---------------------------------------------+-------------------------------------------+
 * | 必选 | can-base / can-clk                          | cfg.can / cfg.can_clk_periph              |
 * | 必选 | tx-{port,pin,clk,af} / rx-{port,pin,clk,af} | cfg.tx.* / cfg.rx.*                       |
 * | 可选 | tx/rx-{output-type,speed,mode,pull}         | cfg.{tx,rx}.*                             |
 * | 可选 | irqn / irq-priority / it-enable             | cfg.{irqn,irq_priority,it_enable}         |
 * | 可选 | prescaler / mode / sjw / bs1 / bs2          | cfg.{prescaler,mode,sjw,bs1,bs2}          |
 * | 可选 | auto-{bus-off,wakeup,retransmit}            | cfg.auto_*                                |
 * | 可选 | rx-fifo-locked / tx-fifo-prio / tt-mode     | cfg.{rx_fifo_locked,tx_fifo_prio,tt_mode} |
 * +------+---------------------------------------------+-------------------------------------------+
 */

#include "hal_can.h"

#include "f103_hal_common.h"
#include "mini_time.h"
#include "status.h"
#include "stm32f1xx_hal.h"
#include <string.h>

#define F103_CAN_FILTER_BANKS 14U

static CAN_HandleTypeDef s_can_handles[HAL_CAN_HOST_MAX];

static CAN_HandleTypeDef *can_resolve_handle(struct hal_can_bus_host *host)
{
	if (host->priv != NULL)
		return (CAN_HandleTypeDef *)host->priv;

	int idx	   = ((host->hw_idx >= 0) && ((uint32_t)host->hw_idx < HAL_CAN_HOST_MAX))
			     ? host->hw_idx
			     : 0;
	host->priv = &s_can_handles[idx];
	return &s_can_handles[idx];
}

static void can_pin_apply(const struct hal_can_pin_cfg *pin, bool is_tx)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	f103_gpio_enable_clk(pin->port, pin->clk_bus);
	port   = (GPIO_TypeDef *)pin->port;
	ll_pin = f103_gpio_to_ll_pin((uint32_t)pin->pin);

	if (is_tx)
	{
		LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_ALTERNATE);
		LL_GPIO_SetPinSpeed(port, ll_pin,
				    (pin->speed != 0U) ? pin->speed : LL_GPIO_SPEED_FREQ_HIGH);
		LL_GPIO_SetPinOutputType(port, ll_pin,
					 (pin->output_type != 0U) ? LL_GPIO_OUTPUT_OPENDRAIN
								  : LL_GPIO_OUTPUT_PUSHPULL);
	}
	else
	{
		LL_GPIO_SetPinMode(port, ll_pin, LL_GPIO_MODE_INPUT);
		LL_GPIO_SetPinPull(port, ll_pin,
				   (pin->pull == 2U) ? LL_GPIO_PULL_DOWN : LL_GPIO_PULL_UP);
	}

	if (pin->af != 0U)
		f103_afio_apply_remap(pin->af);
}

static uint32_t can_resolve_mode(uint32_t mode)
{
	switch (mode)
	{
	case 0U:
		return CAN_MODE_NORMAL;
	case 1U:
		return CAN_MODE_LOOPBACK;
	case 2U:
		return CAN_MODE_SILENT;
	case 3U:
		return CAN_MODE_SILENT_LOOPBACK;
	default:
		return mode;
	}
}

static uint32_t can_resolve_sjw(uint32_t sjw)
{
	if ((sjw >= 1U) && (sjw <= 4U))
		return (sjw - 1U) << CAN_BTR_SJW_Pos;
	return sjw;
}

static uint32_t can_resolve_bs1(uint32_t bs1)
{
	if ((bs1 >= 1U) && (bs1 <= 16U))
		return (bs1 - 1U) << CAN_BTR_TS1_Pos;
	return bs1;
}

static uint32_t can_resolve_bs2(uint32_t bs2)
{
	if ((bs2 >= 1U) && (bs2 <= 8U))
		return (bs2 - 1U) << CAN_BTR_TS2_Pos;
	return bs2;
}

static bool can_timeout(uint32_t start_ms, uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
		return true;
	return (uint32_t)(mini_time_ms() - start_ms) >= timeout_ms;
}

/**
 * @brief 初始化 CAN 总线主机对象 (can_bus_host_init 调用, 仅绑定与缓存)
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 cfg==NULL 返回 MINI_ERR_INVAL; 缓存 host->can 与 cfg 并置 host->bus_ready=false; 支持重复调用恢复配置。
 *        - 不应做: 不得在此退出 INIT 模式上线通信 (硬件上线由 hal_can_hw_open 负责)。
 */
mt_err_t hal_can_bus_host_init(struct hal_can_bus_host *host, int hw_idx,
			       const struct hal_can_bus_config *cfg)
{
	if ((host == NULL) || (cfg == NULL) || (cfg->can == 0U))
		return MINI_ERR_INVAL;

	if (host->hw_inited || (host->ref_count > 0))
		(void)hal_can_bus_host_deinit(host);

	host->cfg	= *cfg;
	host->can	= cfg->can;
	host->priv	= NULL;
	host->rx_cb	= NULL;
	host->rx_user	= NULL;
	host->hw_idx	= hw_idx;
	host->ref_count = 0;
	host->bus_ready = false;
	host->hw_inited = false;
	(void)can_resolve_handle(host);
	return MINI_OK;
}

/**
 * @brief 反初始化 CAN 总线主机对象
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 清 host->bus_ready=false 并关闭控制器时钟/资源。
 *        - 不应做: 若同控制器族共享消息 RAM 或时钟, 不得破坏其它活跃节点 (如 FDCAN1/FDCAN2)。
 */
mt_err_t hal_can_bus_host_deinit(struct hal_can_bus_host *host)
{
	CAN_HandleTypeDef *hcan;

	if (host == NULL)
		return MINI_ERR_INVAL;

	if ((host->hw_inited || (host->ref_count > 0)) && (host->cfg.irqn >= 0))
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);

	if (host->priv != NULL)
	{
		hcan = (CAN_HandleTypeDef *)host->priv;
		if (hcan->Instance != NULL)
		{
			(void)HAL_CAN_DeactivateNotification(hcan, CAN_IT_RX_FIFO0_MSG_PENDING |
									   CAN_IT_RX_FIFO1_MSG_PENDING);
			(void)HAL_CAN_Stop(hcan);
			(void)HAL_CAN_DeInit(hcan);
			hcan->Instance = NULL;
		}
	}

	host->priv	= NULL;
	host->rx_cb	= NULL;
	host->rx_user	= NULL;
	host->ref_count = 0;
	host->bus_ready = false;
	host->hw_inited = false;
	return MINI_OK;
}

/**
 * @brief 打开 CAN 硬件控制器 (支持引用计数嵌套)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 首次打开 (ref_count 0->1) 时配置引脚复用、位定时、工作模式 (含回环) 及互不重叠的消息 RAM 分片,
 *          退出 INIT 模式并置 bus_ready=true; 嵌套打开仅递增 ref_count 并返回 MINI_OK。
 *        - 不应做: 嵌套打开时不得重新复位控制器或丢失已配置好的过滤器。
 */
mt_err_t hal_can_hw_open(struct hal_can_bus_host *host)
{
	CAN_HandleTypeDef *hcan;
	uint32_t	   clk_mask;

	if ((host == NULL) || (host->can == 0U))
		return MINI_ERR_INVAL;

	if (host->ref_count > 0)
	{
		host->ref_count++;
		return MINI_OK;
	}

	clk_mask = (host->cfg.can_clk_periph != 0U) ? host->cfg.can_clk_periph
						    : LL_APB1_GRP1_PERIPH_CAN1;
	LL_APB1_GRP1_EnableClock(clk_mask);

	can_pin_apply(&host->cfg.tx, true);
	can_pin_apply(&host->cfg.rx, false);

	hcan = can_resolve_handle(host);
	(void)memset(hcan, 0, sizeof(*hcan));
	hcan->Instance			= (CAN_TypeDef *)host->can;
	hcan->Init.Prescaler		= (host->cfg.prescaler != 0U) ? host->cfg.prescaler : 9U;
	hcan->Init.Mode			= can_resolve_mode(host->cfg.mode);
	hcan->Init.SyncJumpWidth	= can_resolve_sjw(host->cfg.sjw);
	hcan->Init.TimeSeg1		= can_resolve_bs1(host->cfg.bs1);
	hcan->Init.TimeSeg2		= can_resolve_bs2(host->cfg.bs2);
	hcan->Init.TimeTriggeredMode	= (host->cfg.tt_mode != 0U) ? ENABLE : DISABLE;
	hcan->Init.AutoBusOff		= (host->cfg.auto_bus_off != 0U) ? ENABLE : DISABLE;
	hcan->Init.AutoWakeUp		= (host->cfg.auto_wakeup != 0U) ? ENABLE : DISABLE;
	hcan->Init.AutoRetransmission	= (host->cfg.auto_retransmit != 0U) ? ENABLE : DISABLE;
	hcan->Init.ReceiveFifoLocked	= (host->cfg.rx_fifo_locked != 0U) ? ENABLE : DISABLE;
	hcan->Init.TransmitFifoPriority = (host->cfg.tx_fifo_prio != 0U) ? ENABLE : DISABLE;

	if (HAL_CAN_Init(hcan) != HAL_OK)
		return MINI_ERR_IO;

	if (HAL_CAN_Start(hcan) != HAL_OK)
	{
		(void)HAL_CAN_DeInit(hcan);
		hcan->Instance = NULL;
		return MINI_ERR_IO;
	}

	if ((host->cfg.it_enable != 0U) && (host->cfg.irqn >= 0))
	{
		(void)HAL_CAN_ActivateNotification(hcan, CAN_IT_RX_FIFO0_MSG_PENDING |
								 CAN_IT_RX_FIFO1_MSG_PENDING);
		NVIC_SetPriority((IRQn_Type)host->cfg.irqn, host->cfg.irq_priority);
		NVIC_EnableIRQ((IRQn_Type)host->cfg.irqn);
	}

	host->hw_inited = true;
	host->bus_ready = true;
	host->ref_count = 1;
	return MINI_OK;
}

/**
 * @brief 关闭 CAN 硬件控制器 (支持引用计数嵌套)
 * @note  平台内部约定:
 *        - 应做: host==NULL 返回 MINI_ERR_INVAL; 递减 ref_count, 仅当 ref_count 归零时才切回 INIT 模式并清 bus_ready=false。
 *        - 不应做: ref_count>0 时不得提前关闭总线或清除 bus_ready, 且关闭归零后须支持再次 hw_open 上线。
 */
mt_err_t hal_can_hw_close(struct hal_can_bus_host *host)
{
	CAN_HandleTypeDef *hcan;

	if ((host == NULL) || (host->can == 0U))
		return MINI_ERR_INVAL;

	if ((host->ref_count == 0) && !host->hw_inited)
		return MINI_OK;

	if (host->ref_count > 0)
		host->ref_count--;

	if (host->ref_count == 0)
	{
		hcan = can_resolve_handle(host);
		if (host->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
		if (hcan->Instance != NULL)
		{
			(void)HAL_CAN_DeactivateNotification(hcan, CAN_IT_RX_FIFO0_MSG_PENDING |
									   CAN_IT_RX_FIFO1_MSG_PENDING);
			(void)HAL_CAN_Stop(hcan);
		}
		host->bus_ready = false;
		host->hw_inited = false;
	}
	return MINI_OK;
}

/**
 * @brief 发送一帧 CAN 报文
 * @note  平台内部约定:
 *        - 应做: host==NULL、frame==NULL、非法 DLC (>8) 或携带 CAN_ERR_FLAG 返回 MINI_ERR_INVAL;
 *          支持标准帧与扩展帧 (保留 CAN_EFF_FLAG), 正常模式下发送方不得自收。
 *        - 不应做: 不得修改调用方传入的 const frame 结构体, 也不得在发送超时时卡死硬件邮箱。
 */
mt_err_t hal_can_transmit(struct hal_can_bus_host *host, const struct can_frame *frame,
			  uint32_t timeout_ms)
{
	CAN_HandleTypeDef  *hcan;
	CAN_TxHeaderTypeDef hdr;
	uint8_t		    payload[CAN_MAX_DLEN];
	uint32_t	    mailbox = 0U;
	uint32_t	    start;

	if ((host == NULL) || (host->can == 0U) || !hal_can_frame_is_valid(frame))
		return MINI_ERR_INVAL;
	if (!host->bus_ready)
		return MINI_ERR_NODEV;

	hcan = can_resolve_handle(host);
	(void)memset(&hdr, 0, sizeof(hdr));
	if ((frame->can_id & CAN_EFF_FLAG) != 0U)
	{
		hdr.IDE	  = CAN_ID_EXT;
		hdr.ExtId = frame->can_id & CAN_EFF_MASK;
	}
	else
	{
		hdr.IDE	  = CAN_ID_STD;
		hdr.StdId = frame->can_id & CAN_SFF_MASK;
	}
	hdr.RTR = ((frame->can_id & CAN_RTR_FLAG) != 0U) ? CAN_RTR_REMOTE : CAN_RTR_DATA;
	hdr.DLC = frame->can_dlc;
	hdr.TransmitGlobalTime = DISABLE;

	(void)memset(payload, 0, sizeof(payload));
	if (frame->can_dlc > 0U)
		(void)memcpy(payload, frame->data, frame->can_dlc);

	start = mini_time_ms();
	while (HAL_CAN_GetTxMailboxesFreeLevel(hcan) == 0U)
	{
		if (timeout_ms == 0U)
			return MINI_ERR_AGAIN;
		if (can_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	if (HAL_CAN_AddTxMessage(hcan, &hdr, payload, &mailbox) != HAL_OK)
		return MINI_ERR_IO;

	if (timeout_ms == 0U)
		return MINI_OK;

	while (HAL_CAN_IsTxMessagePending(hcan, mailbox) != 0U)
	{
		if (can_timeout(start, timeout_ms))
		{
			(void)HAL_CAN_AbortTxRequest(hcan, mailbox);
			return MINI_ERR_TIMEOUT;
		}
	}

	return MINI_OK;
}

/**
 * @brief 从指定 RX FIFO 接收一帧 CAN 报文
 * @note  平台内部约定:
 *        - 应做: host==NULL、frame==NULL 或非法 fifo 索引返回 MINI_ERR_INVAL;
 *          空 FIFO 时 timeout_ms==0 返回 MINI_ERR_AGAIN, timeout_ms>0 超时返回 MINI_ERR_TIMEOUT; 扩展帧须完整还原 29 位 ID 与 CAN_EFF_FLAG。
 *        - 不应做: 不得混淆 FIFO0 与 FIFO1, 也不得在 timeout_ms==0 时阻塞等待。
 */
mt_err_t hal_can_receive(struct hal_can_bus_host *host, struct can_frame *frame, uint32_t fifo,
			 uint32_t timeout_ms)
{
	CAN_HandleTypeDef  *hcan;
	CAN_RxHeaderTypeDef hdr;
	uint8_t		    payload[CAN_MAX_DLEN];
	uint32_t	    rx_fifo;
	uint32_t	    start;

	if ((host == NULL) || (host->can == 0U) || (frame == NULL) || (fifo >= HAL_CAN_FIFO_COUNT))
		return MINI_ERR_INVAL;
	if (!host->bus_ready)
		return MINI_ERR_NODEV;

	hcan	= can_resolve_handle(host);
	rx_fifo = (fifo == 0U) ? CAN_RX_FIFO0 : CAN_RX_FIFO1;
	start	= mini_time_ms();

	while (HAL_CAN_GetRxFifoFillLevel(hcan, rx_fifo) == 0U)
	{
		if (timeout_ms == 0U)
			return MINI_ERR_AGAIN;
		if (can_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	(void)memset(&hdr, 0, sizeof(hdr));
	(void)memset(payload, 0, sizeof(payload));
	if (HAL_CAN_GetRxMessage(hcan, rx_fifo, &hdr, payload) != HAL_OK)
		return MINI_ERR_IO;

	(void)memset(frame, 0, sizeof(*frame));
	if (hdr.IDE == CAN_ID_EXT)
		frame->can_id = (hdr.ExtId & CAN_EFF_MASK) | CAN_EFF_FLAG;
	else
		frame->can_id = hdr.StdId & CAN_SFF_MASK;

	if (hdr.RTR == CAN_RTR_REMOTE)
		frame->can_id |= CAN_RTR_FLAG;

	frame->can_dlc = (hdr.DLC <= CAN_MAX_DLEN) ? (uint8_t)hdr.DLC : CAN_MAX_DLEN;
	if (frame->can_dlc > 0U)
		(void)memcpy(frame->data, payload, frame->can_dlc);

	return MINI_OK;
}

/**
 * @brief 配置 CAN 接收过滤器与 FIFO 路由
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 filter==NULL 返回 MINI_ERR_INVAL; 按 filter->fifo 将匹配报文路由至 FIFO0 或 FIFO1。
 *        - 不应做: 若需短暂进 INIT/配置模式改写过滤器, 不得在退出时意外丢失回环或原有工作模式。
 */
mt_err_t hal_can_filter_config(struct hal_can_bus_host		  *host,
			       const struct hal_can_filter_config *filter)
{
	CAN_HandleTypeDef *hcan;
	CAN_FilterTypeDef  fi;
	uint32_t	   id_reg;
	uint32_t	   mask_reg;

	if ((host == NULL) || (filter == NULL) || (filter->bank >= F103_CAN_FILTER_BANKS) ||
	    (filter->fifo >= HAL_CAN_FIFO_COUNT))
		return MINI_ERR_INVAL;

	hcan = can_resolve_handle(host);
	if (hcan->Instance == NULL)
		hcan->Instance = (CAN_TypeDef *)host->can;

	(void)memset(&fi, 0, sizeof(fi));
	fi.FilterBank  = filter->bank;
	fi.FilterMode  = (filter->mode == HAL_CAN_FILTER_MODE_LIST) ? CAN_FILTERMODE_IDLIST
								    : CAN_FILTERMODE_IDMASK;
	fi.FilterScale = (filter->scale == HAL_CAN_FILTER_SCALE_16BIT) ? CAN_FILTERSCALE_16BIT
								       : CAN_FILTERSCALE_32BIT;
	fi.FilterFIFOAssignment = (filter->fifo == 0U) ? CAN_FILTER_FIFO0 : CAN_FILTER_FIFO1;
	fi.FilterActivation	= CAN_FILTER_ENABLE;
	fi.SlaveStartFilterBank = F103_CAN_FILTER_BANKS;

	if (fi.FilterScale == CAN_FILTERSCALE_32BIT)
	{
		if (filter->ide != 0U)
		{
			id_reg	 = ((filter->id & CAN_EFF_MASK) << 3) | CAN_ID_EXT;
			mask_reg = ((filter->mask & CAN_EFF_MASK) << 3) | CAN_ID_EXT;
		}
		else
		{
			id_reg	 = (filter->id & CAN_SFF_MASK) << 21;
			mask_reg = (filter->mask & CAN_SFF_MASK) << 21;
		}
		if (filter->rtr != 0U)
			id_reg |= CAN_RTR_REMOTE;

		fi.FilterIdHigh	    = (id_reg >> 16) & 0xFFFFU;
		fi.FilterIdLow	    = id_reg & 0xFFFFU;
		fi.FilterMaskIdHigh = (mask_reg >> 16) & 0xFFFFU;
		fi.FilterMaskIdLow  = mask_reg & 0xFFFFU;
	}
	else
	{
		fi.FilterIdHigh	    = (filter->id & CAN_SFF_MASK) << 5;
		fi.FilterIdLow	    = (filter->mask & CAN_SFF_MASK) << 5;
		fi.FilterMaskIdHigh = 0U;
		fi.FilterMaskIdLow  = 0U;
	}

	return (HAL_CAN_ConfigFilter(hcan, &fi) == HAL_OK) ? MINI_OK : MINI_ERR_IO;
}

/**
 * @brief 获取 CAN 控制器错误状态与计数
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 out_state==NULL 返回 MINI_ERR_INVAL; 通过 HAL_CAN_DIAG_* 编码返回总线错误状态与 REC/TEC。
 *        - 不应做: 不得在查询状态时清除控制器错误标志或复位总线。
 */
mt_err_t hal_can_get_state(struct hal_can_bus_host *host, uint32_t *out_state)
{
	CAN_TypeDef *can;
	uint32_t     esr;
	uint32_t     state;
	uint32_t     rec;
	uint32_t     tec;
	uint32_t     lec;

	if ((host == NULL) || (host->can == 0U) || (out_state == NULL))
		return MINI_ERR_INVAL;

	can = (CAN_TypeDef *)host->can;
	esr = can->ESR;

	if (!host->bus_ready)
		state = HAL_CAN_STATE_STOPPED;
	else if ((esr & CAN_ESR_BOFF) != 0U)
		state = HAL_CAN_STATE_BUS_OFF;
	else if ((esr & CAN_ESR_EPVF) != 0U)
		state = HAL_CAN_STATE_ERROR_PASSIVE;
	else
		state = HAL_CAN_STATE_ERROR_ACTIVE;

	rec	   = (esr & CAN_ESR_REC_Msk) >> CAN_ESR_REC_Pos;
	tec	   = (esr & CAN_ESR_TEC_Msk) >> CAN_ESR_TEC_Pos;
	lec	   = (esr & CAN_ESR_LEC_Msk) >> CAN_ESR_LEC_Pos;
	*out_state = HAL_CAN_DIAG_PACK(state, rec, tec, lec);
	return MINI_OK;
}
