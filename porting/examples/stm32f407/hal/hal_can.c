/**
 * @file hal_can.c
 * @brief STM32F407ZGT6 bxCAN HAL 强实现 (ST HAL_CAN + LL GPIO/RCC)
 *
 * STM32F4 无 LL_CAN，故 CAN 控制器使用 ST HAL_CAN，GPIO 与时钟仍全部使用 LL。
 * 全面对齐新版 mini_tree/hal/can/hal_can.h 契约:
 *   - hal_can_bus_host_init 仅绑定与缓存，不提前退出 INIT 上线。
 *   - hal_can_hw_open / hal_can_hw_close 严格按 ref_count 嵌套计数管理控制器上下线。
 *   - 修复旧版 CAN2 从控制器使用 bank 0 的 Bug (STM32F4 CAN2 过滤组从 bank 14 起)。
 *   - timeout_ms == 0 且 FIFO/邮箱无就绪时返回 MINI_ERR_AGAIN；超时返回 MINI_ERR_TIMEOUT。
 *   - hal_can_get_state 按 HAL_CAN_DIAG_PACK(state, rec, tec, lec) 输出完整诊断字。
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

#include "f407_hal_common.h"
#include "stm32f4xx_hal.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_gpio.h"

#define F407_CAN_SLAVE_FILTER_BANK_START 14U

static CAN_HandleTypeDef s_hcan_pool[HAL_CAN_HOST_MAX];

static int can_slot_index(const struct hal_can_bus_host *host)
{
	if (!host)
	{
		return -1;
	}
	if (host->hw_idx >= 0 && host->hw_idx < (int)HAL_CAN_HOST_MAX)
	{
		return host->hw_idx;
	}
	if (host->can == CAN1_BASE)
	{
		return 0;
	}
	if (host->can == CAN2_BASE)
	{
		return 1;
	}
	return -1;
}

static CAN_HandleTypeDef *can_get_handle(struct hal_can_bus_host *host)
{
	if (!host)
	{
		return NULL;
	}
	if (host->priv != NULL)
	{
		return (CAN_HandleTypeDef *)host->priv;
	}
	int idx = can_slot_index(host);
	if (idx < 0)
	{
		return NULL;
	}
	host->priv = &s_hcan_pool[idx];
	return &s_hcan_pool[idx];
}

static mt_err_t can_gpio_config(const struct hal_can_pin_cfg *pin)
{
	if (!pin || !pin->port || !pin->pin)
	{
		return MINI_ERR_INVAL;
	}

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= pin->pin;
	init.Mode	= pin->mode ? pin->mode : LL_GPIO_MODE_ALTERNATE;
	init.Speed	= pin->speed ? pin->speed : LL_GPIO_SPEED_FREQ_VERY_HIGH;
	init.OutputType = pin->output_type ? pin->output_type : LL_GPIO_OUTPUT_PUSHPULL;
	init.Pull	= pin->pull ? pin->pull : LL_GPIO_PULL_NO;
	init.Alternate	= pin->af;

	f407_gpio_clk_enable(pin->port, pin->clk_bus);
	LL_GPIO_Init((GPIO_TypeDef *)pin->port, &init);
	return MINI_OK;
}

static void can_gpio_reset(const struct hal_can_pin_cfg *pin)
{
	if (!pin || !pin->port || !pin->pin)
	{
		return;
	}
	GPIO_TypeDef *port = (GPIO_TypeDef *)pin->port;
	LL_GPIO_SetPinMode(port, pin->pin, LL_GPIO_MODE_ANALOG);
	LL_GPIO_SetPinPull(port, pin->pin, LL_GPIO_PULL_NO);
}

static uint32_t can_translate_mode(uint32_t cfg_mode)
{
	/* 兼容 DTS 直接传 HAL CAN_MODE_* 宏值或跨平台简化值 (0=normal, 1=loopback) */
	if (cfg_mode == CAN_MODE_NORMAL || cfg_mode == CAN_MODE_LOOPBACK ||
	    cfg_mode == CAN_MODE_SILENT || cfg_mode == CAN_MODE_SILENT_LOOPBACK)
	{
		return cfg_mode;
	}
	if (cfg_mode == 1U)
	{
		return CAN_MODE_LOOPBACK;
	}
	if (cfg_mode == 2U)
	{
		return CAN_MODE_SILENT;
	}
	if (cfg_mode == 3U)
	{
		return CAN_MODE_SILENT_LOOPBACK;
	}
	return CAN_MODE_NORMAL;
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
	if (!host || !cfg || !cfg->can || hw_idx < 0 || hw_idx >= (int)HAL_CAN_HOST_MAX)
	{
		return MINI_ERR_INVAL;
	}

	if (host->hw_inited || (host->ref_count > 0))
	{
		MINI_IGNORE_RESULT(hal_can_bus_host_deinit(host));
	}

	MINI_IGNORE_RESULT(mini_mem_set(host, 0, sizeof(*host)));
	host->cfg	= *cfg;
	host->can	= cfg->can;
	host->hw_idx	= hw_idx;
	host->priv	= &s_hcan_pool[hw_idx];
	host->priv	= NULL;
	host->rx_cb	= NULL;
	host->rx_user	= NULL;
	host->bus_ready = false;
	host->hw_inited = false;
	host->ref_count = 0;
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
	if (!host)
	{
		return MINI_ERR_INVAL;
	}

	if (host->hw_inited)
	{
		host->ref_count = 1;
		MINI_IGNORE_RESULT(hal_can_hw_close(host));
	}

	/* 注意: CAN2 依赖 CAN1 时钟与共享过滤组，反初始化 CAN2 时绝不关 CAN1 时钟 */
	if (host->cfg.can == CAN2_BASE)
	{
		LL_APB1_GRP1_DisableClock(LL_APB1_GRP1_PERIPH_CAN2);
	}

	host->priv	= NULL;
	host->rx_cb	= NULL;
	host->rx_user	= NULL;
	host->bus_ready = false;
	host->hw_inited = false;
	host->ref_count = 0;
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
	if (!host || !host->can)
	{
		return MINI_ERR_INVAL;
	}

	/* 嵌套打开: 仅递增引用计数，不重置控制器也不丢失已有过滤器 */
	if (host->ref_count > 0)
	{
		host->ref_count++;
		return MINI_OK;
	}

	CAN_HandleTypeDef *hcan = can_get_handle(host);
	if (!hcan)
	{
		return MINI_ERR_INVAL;
	}

	mt_err_t ret = can_gpio_config(&host->cfg.tx);
	if (ret != MINI_OK)
	{
		return ret;
	}
	ret = can_gpio_config(&host->cfg.rx);
	if (ret != MINI_OK)
	{
		can_gpio_reset(&host->cfg.tx);
		return ret;
	}

	uint32_t clk = host->cfg.can_clk_periph;
	if (clk == 0U)
	{
		clk = (host->can == CAN2_BASE) ? LL_APB1_GRP1_PERIPH_CAN2
					       : LL_APB1_GRP1_PERIPH_CAN1;
	}
	LL_APB1_GRP1_EnableClock(clk);
	if (host->can == CAN2_BASE)
	{
		/* RM0090: CAN2 为从控制器，访问过滤器和时钟前必须开启 CAN1 时钟 */
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_CAN1);
	}

	MINI_IGNORE_RESULT(mini_mem_set(hcan, 0, sizeof(*hcan)));
	hcan->Instance			= (CAN_TypeDef *)host->can;
	hcan->Init.Prescaler		= host->cfg.prescaler ? host->cfg.prescaler : 6U;
	hcan->Init.Mode			= can_translate_mode(host->cfg.mode);
	hcan->Init.SyncJumpWidth	= host->cfg.sjw ? host->cfg.sjw : CAN_SJW_1TQ;
	hcan->Init.TimeSeg1		= host->cfg.bs1 ? host->cfg.bs1 : CAN_BS1_6TQ;
	hcan->Init.TimeSeg2		= host->cfg.bs2 ? host->cfg.bs2 : CAN_BS2_1TQ;
	hcan->Init.TimeTriggeredMode	= host->cfg.tt_mode ? ENABLE : DISABLE;
	hcan->Init.AutoBusOff		= host->cfg.auto_bus_off ? ENABLE : DISABLE;
	hcan->Init.AutoWakeUp		= host->cfg.auto_wakeup ? ENABLE : DISABLE;
	hcan->Init.AutoRetransmission	= host->cfg.auto_retransmit ? ENABLE : DISABLE;
	hcan->Init.ReceiveFifoLocked	= host->cfg.rx_fifo_locked ? ENABLE : DISABLE;
	hcan->Init.TransmitFifoPriority = host->cfg.tx_fifo_prio ? ENABLE : DISABLE;

	if (HAL_CAN_Init(hcan) != HAL_OK)
	{
		can_gpio_reset(&host->cfg.tx);
		can_gpio_reset(&host->cfg.rx);
		return MINI_ERR_IO;
	}

	/* 默认全通滤波器: CAN1 用 bank 0，CAN2 用 SlaveStartFilterBank (bank 14) */
	struct hal_can_filter_config accept_all = {
		.bank  = (host->can == CAN2_BASE) ? F407_CAN_SLAVE_FILTER_BANK_START : 0U,
		.mode  = HAL_CAN_FILTER_MODE_MASK,
		.scale = HAL_CAN_FILTER_SCALE_32BIT,
		.fifo  = 0U,
		.id    = 0U,
		.mask  = 0U,
		.ide   = 0U,
		.rtr   = 0U,
	};
	if (hal_can_filter_config(host, &accept_all) != MINI_OK)
	{
		MINI_IGNORE_RESULT(HAL_CAN_DeInit(hcan));
		can_gpio_reset(&host->cfg.tx);
		can_gpio_reset(&host->cfg.rx);
		return MINI_ERR_IO;
	}

	if (HAL_CAN_Start(hcan) != HAL_OK)
	{
		MINI_IGNORE_RESULT(HAL_CAN_DeInit(hcan));
		can_gpio_reset(&host->cfg.tx);
		can_gpio_reset(&host->cfg.rx);
		return MINI_ERR_IO;
	}

	if (host->cfg.it_enable != 0U && host->cfg.irqn >= 0)
	{
		MINI_IGNORE_RESULT(HAL_CAN_ActivateNotification(
			hcan, CAN_IT_RX_FIFO0_MSG_PENDING | CAN_IT_RX_FIFO1_MSG_PENDING));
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
	if (!host)
	{
		return MINI_ERR_INVAL;
	}
	if (host->ref_count <= 0)
	{
		host->bus_ready = false;
		host->hw_inited = false;
		return MINI_OK;
	}

	host->ref_count--;
	if (host->ref_count > 0)
	{
		return MINI_OK;
	}

	CAN_HandleTypeDef *hcan = can_get_handle(host);
	if (host->cfg.it_enable != 0U && host->cfg.irqn >= 0)
	{
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
	}
	if (hcan && host->hw_inited)
	{
		MINI_IGNORE_RESULT(HAL_CAN_Stop(hcan));
		MINI_IGNORE_RESULT(HAL_CAN_DeInit(hcan));
	}
	can_gpio_reset(&host->cfg.tx);
	can_gpio_reset(&host->cfg.rx);

	host->bus_ready = false;
	host->hw_inited = false;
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
	if (!host || !hal_can_frame_is_valid(frame))
	{
		return MINI_ERR_INVAL;
	}
	if (!host->bus_ready)
	{
		return MINI_ERR_NODEV;
	}

	CAN_HandleTypeDef *hcan = can_get_handle(host);
	if (!hcan)
	{
		return MINI_ERR_IO;
	}

	uint32_t start = f407_time_ms();
	while (HAL_CAN_GetTxMailboxesFreeLevel(hcan) == 0U)
	{
		if (timeout_ms == 0U)
		{
			return MINI_ERR_AGAIN;
		}
		if (f407_timeout_expired(start, timeout_ms))
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	CAN_TxHeaderTypeDef hdr;
	MINI_IGNORE_RESULT(mini_mem_set(&hdr, 0, sizeof(hdr)));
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

	uint8_t payload[CAN_MAX_DLEN];
	for (uint8_t i = 0U; i < frame->can_dlc; i++)
	{
		payload[i] = frame->data[i];
	}

	uint32_t mailbox = 0U;
	if (HAL_CAN_AddTxMessage(hcan, &hdr, payload, &mailbox) != HAL_OK)
	{
		return MINI_ERR_IO;
	}

	if (timeout_ms > 0U)
	{
		while (HAL_CAN_IsTxMessagePending(hcan, mailbox) != 0U)
		{
			if (f407_timeout_expired(start, timeout_ms))
			{
				MINI_IGNORE_RESULT(HAL_CAN_AbortTxRequest(hcan, mailbox));
				return MINI_ERR_TIMEOUT;
			}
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
	if (!host || !frame || fifo >= HAL_CAN_FIFO_COUNT)
	{
		return MINI_ERR_INVAL;
	}
	if (!host->bus_ready)
	{
		return MINI_ERR_NODEV;
	}

	CAN_HandleTypeDef *hcan = can_get_handle(host);
	if (!hcan)
	{
		return MINI_ERR_IO;
	}

	uint32_t rx_fifo = (fifo == 0U) ? CAN_RX_FIFO0 : CAN_RX_FIFO1;
	uint32_t start	 = f407_time_ms();
	while (HAL_CAN_GetRxFifoFillLevel(hcan, rx_fifo) == 0U)
	{
		if (timeout_ms == 0U)
		{
			return MINI_ERR_AGAIN;
		}
		if (f407_timeout_expired(start, timeout_ms))
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	CAN_RxHeaderTypeDef hdr;
	MINI_IGNORE_RESULT(mini_mem_set(frame, 0, sizeof(*frame)));
	if (HAL_CAN_GetRxMessage(hcan, rx_fifo, &hdr, frame->data) != HAL_OK)
	{
		return MINI_ERR_IO;
	}

	if (hdr.IDE == CAN_ID_EXT)
	{
		frame->can_id = (hdr.ExtId & CAN_EFF_MASK) | CAN_EFF_FLAG;
	}
	else
	{
		frame->can_id = hdr.StdId & CAN_SFF_MASK;
	}
	if (hdr.RTR == CAN_RTR_REMOTE)
	{
		frame->can_id |= CAN_RTR_FLAG;
	}
	frame->can_dlc = (uint8_t)((hdr.DLC > CAN_MAX_DLEN) ? CAN_MAX_DLEN : hdr.DLC);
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
	if (!host || !filter || filter->bank >= HAL_CAN_FILTER_MAX ||
	    filter->fifo >= HAL_CAN_FIFO_COUNT)
	{
		return MINI_ERR_INVAL;
	}

	CAN_HandleTypeDef *hcan = can_get_handle(host);
	if (!hcan || !hcan->Instance)
	{
		return MINI_ERR_INVAL;
	}

	CAN_FilterTypeDef flt;
	MINI_IGNORE_RESULT(mini_mem_set(&flt, 0, sizeof(flt)));
	flt.FilterBank		 = filter->bank;
	flt.FilterFIFOAssignment = (filter->fifo == 0U) ? CAN_FILTER_FIFO0 : CAN_FILTER_FIFO1;
	flt.FilterMode	= (filter->mode == HAL_CAN_FILTER_MODE_LIST) ? CAN_FILTERMODE_IDLIST
								     : CAN_FILTERMODE_IDMASK;
	flt.FilterScale = (filter->scale == HAL_CAN_FILTER_SCALE_32BIT) ? CAN_FILTERSCALE_32BIT
									: CAN_FILTERSCALE_16BIT;
	flt.FilterActivation	 = CAN_FILTER_ENABLE;
	flt.SlaveStartFilterBank = F407_CAN_SLAVE_FILTER_BANK_START;

	if (filter->scale == HAL_CAN_FILTER_SCALE_32BIT)
	{
		uint32_t id_reg = filter->ide ? ((filter->id & CAN_EFF_MASK) << 3U)
					      : ((filter->id & CAN_SFF_MASK) << 21U);
		if (filter->ide)
		{
			id_reg |= (1U << 2U);
		}
		if (filter->rtr)
		{
			id_reg |= (1U << 1U);
		}
		flt.FilterIdHigh = (uint16_t)(id_reg >> 16U);
		flt.FilterIdLow	 = (uint16_t)(id_reg & 0xFFFFU);

		uint32_t mask_reg = 0U;
		if (filter->mode == HAL_CAN_FILTER_MODE_MASK)
		{
			mask_reg = filter->ide ? ((filter->mask & CAN_EFF_MASK) << 3U)
					       : ((filter->mask & CAN_SFF_MASK) << 21U);
			if (filter->mask != 0U)
			{
				mask_reg |= (1U << 2U) | (1U << 1U);
			}
		}
		else
		{
			mask_reg = filter->ide ? ((filter->mask & CAN_EFF_MASK) << 3U)
					       : ((filter->mask & CAN_SFF_MASK) << 21U);
			if (filter->ide)
			{
				mask_reg |= (1U << 2U);
			}
		}
		flt.FilterMaskIdHigh = (uint16_t)(mask_reg >> 16U);
		flt.FilterMaskIdLow  = (uint16_t)(mask_reg & 0xFFFFU);
	}
	else
	{
		uint16_t id0 = (uint16_t)((filter->id & CAN_SFF_MASK) << 5U);
		uint16_t id1 = (uint16_t)((filter->mask & CAN_SFF_MASK) << 5U);
		if (filter->rtr)
		{
			id0 |= (uint16_t)(1U << 4U);
		}
		flt.FilterIdHigh     = id0;
		flt.FilterIdLow	     = id1;
		flt.FilterMaskIdHigh = 0U;
		flt.FilterMaskIdLow  = 0U;
	}

	return (HAL_CAN_ConfigFilter(hcan, &flt) == HAL_OK) ? MINI_OK : MINI_ERR_IO;
}

/**
 * @brief 获取 CAN 控制器错误状态与计数
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 out_state==NULL 返回 MINI_ERR_INVAL; 通过 HAL_CAN_DIAG_* 编码返回总线错误状态与 REC/TEC。
 *        - 不应做: 不得在查询状态时清除控制器错误标志或复位总线。
 */
mt_err_t hal_can_get_state(struct hal_can_bus_host *host, uint32_t *out_state)
{
	if (!host || !out_state)
	{
		return MINI_ERR_INVAL;
	}
	if (!host->hw_inited || !host->bus_ready || !host->can)
	{
		*out_state = HAL_CAN_DIAG_PACK(HAL_CAN_STATE_STOPPED, 0U, 0U, 0U);
		return MINI_OK;
	}

	uint32_t esr   = ((CAN_TypeDef *)host->can)->ESR;
	uint32_t rec   = (esr & CAN_ESR_REC_Msk) >> CAN_ESR_REC_Pos;
	uint32_t tec   = (esr & CAN_ESR_TEC_Msk) >> CAN_ESR_TEC_Pos;
	uint32_t lec   = (esr & CAN_ESR_LEC_Msk) >> CAN_ESR_LEC_Pos;
	uint32_t state = HAL_CAN_STATE_ERROR_ACTIVE;

	if ((esr & CAN_ESR_BOFF) != 0U)
	{
		state = HAL_CAN_STATE_BUS_OFF;
	}
	else if ((esr & CAN_ESR_EPVF) != 0U)
	{
		state = HAL_CAN_STATE_ERROR_PASSIVE;
	}

	*out_state = HAL_CAN_DIAG_PACK(state, rec, tec, lec);
	return MINI_OK;
}
