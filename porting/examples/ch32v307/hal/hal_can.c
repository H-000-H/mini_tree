/**
 * @file hal_can.c
 * @brief CH32V307 CAN HAL (基于 WCH SPL ch32v30x_can / ch32v30x_gpio / ch32v30x_rcc)
 * @note  CH32V307 移植要点:
 *        - CAN1/CAN2 挂载 APB1, 位时序/工作模式/控制标志/引脚均由 DTS 直投
 *        - auto_retransmit=1 映射为 CAN_NART=DISABLE (SPL 为禁止自动重传极性)
 *        - 过滤器按 32bit/16bit 组装标准/扩展 ID 写入 CAN_FilterInit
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

#include "ch32v30x_can.h"
#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "core_riscv.h"
#include "mini_time.h"
#include "status.h"
#include <string.h>

/* 使能引脚时钟并配置 CAN TX/RX 复用与重映射 */
static void can_pin_apply(const struct hal_can_pin_cfg *pin, GPIOMode_TypeDef fallback_mode)
{
	GPIO_InitTypeDef init;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	if (pin->clk_bus != 0U)
		RCC_APB2PeriphClockCmd(pin->clk_bus, ENABLE);

	GPIO_StructInit(&init);
	init.GPIO_Pin	= pin->pin;
	init.GPIO_Mode	= (pin->mode != 0U) ? (GPIOMode_TypeDef)pin->mode : fallback_mode;
	init.GPIO_Speed = (pin->speed != 0U) ? (GPIOSpeed_TypeDef)pin->speed : GPIO_Speed_50MHz;
	GPIO_Init((GPIO_TypeDef *)pin->port, &init);

	if (pin->af != 0U)
	{
		RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO, ENABLE);
		GPIO_PinRemapConfig(pin->af, ENABLE);
	}
}

/* 判定收发等待是否超时 (timeout_ms==0 表示不等待) */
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
	if (host == NULL)
		return MINI_ERR_INVAL;

	if ((host->hw_inited || (host->ref_count > 0)) && (host->cfg.irqn >= 0))
		NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);

	if (host->hw_inited && (host->can != 0U))
	{
		CAN_ITConfig((CAN_TypeDef *)host->can, CAN_IT_FMP0 | CAN_IT_FMP1, DISABLE);
		CAN_DeInit((CAN_TypeDef *)host->can);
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
	CAN_TypeDef    *can;
	CAN_InitTypeDef init;

	if ((host == NULL) || (host->can == 0U))
		return MINI_ERR_INVAL;

	if (host->ref_count > 0)
	{
		host->ref_count++;
		return MINI_OK;
	}

	can = (CAN_TypeDef *)host->can;
	if (host->cfg.can_clk_periph != 0U)
		RCC_APB1PeriphClockCmd(host->cfg.can_clk_periph, ENABLE);

	can_pin_apply(&host->cfg.tx, GPIO_Mode_AF_PP);
	can_pin_apply(&host->cfg.rx, GPIO_Mode_IPU);

	CAN_DeInit(can);
	CAN_StructInit(&init);
	init.CAN_Prescaler = (uint16_t)host->cfg.prescaler;
	init.CAN_Mode	   = (uint8_t)host->cfg.mode;
	init.CAN_SJW	   = (uint8_t)host->cfg.sjw;
	init.CAN_BS1	   = (uint8_t)host->cfg.bs1;
	init.CAN_BS2	   = (uint8_t)host->cfg.bs2;
	init.CAN_TTCM	   = (host->cfg.tt_mode != 0U) ? ENABLE : DISABLE;
	init.CAN_ABOM	   = (host->cfg.auto_bus_off != 0U) ? ENABLE : DISABLE;
	init.CAN_AWUM	   = (host->cfg.auto_wakeup != 0U) ? ENABLE : DISABLE;
	/* CAN_NART 为"禁止自动重传", 与 auto_retransmit 语义相反 */
	init.CAN_NART	   = (host->cfg.auto_retransmit != 0U) ? DISABLE : ENABLE;
	init.CAN_RFLM	   = (host->cfg.rx_fifo_locked != 0U) ? ENABLE : DISABLE;
	init.CAN_TXFP	   = (host->cfg.tx_fifo_prio != 0U) ? ENABLE : DISABLE;

	if (CAN_Init(can, &init) != CAN_InitStatus_Success)
		return MINI_ERR_IO;

	if ((host->cfg.it_enable != 0U) && (host->cfg.irqn >= 0))
	{
		CAN_ITConfig(can, CAN_IT_FMP0 | CAN_IT_FMP1, ENABLE);
		NVIC_SetPriority((IRQn_Type)host->cfg.irqn, (uint8_t)host->cfg.irq_priority);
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
	CAN_TypeDef *can;

	if ((host == NULL) || (host->can == 0U))
		return MINI_ERR_INVAL;

	if ((host->ref_count == 0) && !host->hw_inited)
		return MINI_OK;

	if (host->ref_count > 0)
		host->ref_count--;

	if (host->ref_count == 0)
	{
		can = (CAN_TypeDef *)host->can;
		if (host->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)host->cfg.irqn);
		CAN_ITConfig(can, CAN_IT_FMP0 | CAN_IT_FMP1, DISABLE);
		(void)CAN_OperatingModeRequest(can, CAN_OperatingMode_Initialization);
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
	CAN_TypeDef *can;
	CanTxMsg     msg;
	uint8_t	     mbox;
	uint32_t     start;

	if ((host == NULL) || (host->can == 0U) || !hal_can_frame_is_valid(frame))
		return MINI_ERR_INVAL;
	if (!host->bus_ready)
		return MINI_ERR_NODEV;

	can = (CAN_TypeDef *)host->can;
	(void)memset(&msg, 0, sizeof(msg));
	if ((frame->can_id & CAN_EFF_FLAG) != 0U)
	{
		msg.IDE	  = CAN_Id_Extended;
		msg.ExtId = frame->can_id & CAN_EFF_MASK;
	}
	else
	{
		msg.IDE	  = CAN_Id_Standard;
		msg.StdId = frame->can_id & CAN_SFF_MASK;
	}
	msg.RTR = ((frame->can_id & CAN_RTR_FLAG) != 0U) ? CAN_RTR_Remote : CAN_RTR_Data;
	msg.DLC = frame->can_dlc;
	if (frame->can_dlc > 0U)
		(void)memcpy(msg.Data, frame->data, frame->can_dlc);

	start = mini_time_ms();
	do
	{
		mbox = CAN_Transmit(can, &msg);
		if (mbox != CAN_TxStatus_NoMailBox)
			break;
		if (timeout_ms == 0U)
			return MINI_ERR_AGAIN;
		if (can_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	} while (true);

	if (timeout_ms == 0U)
		return MINI_OK;

	while (CAN_TransmitStatus(can, mbox) == CAN_TxStatus_Pending)
	{
		if (can_timeout(start, timeout_ms))
		{
			CAN_CancelTransmit(can, mbox);
			return MINI_ERR_TIMEOUT;
		}
	}

	return (CAN_TransmitStatus(can, mbox) == CAN_TxStatus_Ok) ? MINI_OK : MINI_ERR_IO;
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
	CAN_TypeDef *can;
	CanRxMsg     msg;
	uint8_t	     fifo_num;
	uint32_t     start;

	if ((host == NULL) || (host->can == 0U) || (frame == NULL) || (fifo >= HAL_CAN_FIFO_COUNT))
		return MINI_ERR_INVAL;
	if (!host->bus_ready)
		return MINI_ERR_NODEV;

	can	 = (CAN_TypeDef *)host->can;
	fifo_num = (fifo == 0U) ? CAN_FIFO0 : CAN_FIFO1;
	start	 = mini_time_ms();

	while (CAN_MessagePending(can, fifo_num) == 0U)
	{
		if (timeout_ms == 0U)
			return MINI_ERR_AGAIN;
		if (can_timeout(start, timeout_ms))
			return MINI_ERR_TIMEOUT;
	}

	(void)memset(&msg, 0, sizeof(msg));
	CAN_Receive(can, fifo_num, &msg);

	(void)memset(frame, 0, sizeof(*frame));
	if (msg.IDE == CAN_Id_Extended)
		frame->can_id = (msg.ExtId & CAN_EFF_MASK) | CAN_EFF_FLAG;
	else
		frame->can_id = msg.StdId & CAN_SFF_MASK;

	if (msg.RTR == CAN_RTR_Remote)
		frame->can_id |= CAN_RTR_FLAG;

	frame->can_dlc = (msg.DLC <= CAN_MAX_DLEN) ? msg.DLC : CAN_MAX_DLEN;
	if (frame->can_dlc > 0U)
		(void)memcpy(frame->data, msg.Data, frame->can_dlc);

	return MINI_OK;
}

/**
 * @brief 配置 CAN 接收过滤器与 FIFO 路由
 * @note  平台内部约定:
 *        - 应做: host==NULL 或 filter==NULL 返回 MINI_ERR_INVAL; 按 filter->fifo 将匹配报文路由至 FIFO0 或 FIFO1。
 *        - 不应做: 若需短暂进 INIT/配置模式改写过滤器, 不得在退出时意外丢失回环或原有工作模式。
 */
mt_err_t hal_can_filter_config(struct hal_can_bus_host *host,
			       const struct hal_can_filter_config *filter)
{
	CAN_FilterInitTypeDef fi;
	uint32_t	      id_reg;
	uint32_t	      mask_reg;

	if ((host == NULL) || (filter == NULL) || (filter->bank >= HAL_CAN_FILTER_MAX) ||
	    (filter->fifo >= HAL_CAN_FIFO_COUNT))
		return MINI_ERR_INVAL;

	fi.CAN_FilterNumber	    = (uint8_t)filter->bank;
	fi.CAN_FilterMode	    = (filter->mode == HAL_CAN_FILTER_MODE_LIST)
					      ? CAN_FilterMode_IdList
					      : CAN_FilterMode_IdMask;
	fi.CAN_FilterScale	    = (filter->scale == HAL_CAN_FILTER_SCALE_16BIT)
					      ? CAN_FilterScale_16bit
					      : CAN_FilterScale_32bit;
	fi.CAN_FilterFIFOAssignment = (filter->fifo == 0U) ? CAN_Filter_FIFO0 : CAN_Filter_FIFO1;
	fi.CAN_FilterActivation	    = ENABLE;

	if (fi.CAN_FilterScale == CAN_FilterScale_32bit)
	{
		/* bxCAN 32-bit 过滤器布局: [31:21]=STID, [31:3]=EXID, bit2=IDE, bit1=RTR */
		if (filter->ide != 0U)
		{
			id_reg	 = ((filter->id & CAN_EFF_MASK) << 3) | CAN_Id_Extended;
			mask_reg = ((filter->mask & CAN_EFF_MASK) << 3) | CAN_Id_Extended;
		}
		else
		{
			id_reg	 = (filter->id & CAN_SFF_MASK) << 21;
			mask_reg = (filter->mask & CAN_SFF_MASK) << 21;
		}
		if (filter->rtr != 0U)
			id_reg |= CAN_RTR_Remote;

		fi.CAN_FilterIdHigh	= (uint16_t)(id_reg >> 16);
		fi.CAN_FilterIdLow	= (uint16_t)(id_reg & 0xFFFFU);
		fi.CAN_FilterMaskIdHigh = (uint16_t)(mask_reg >> 16);
		fi.CAN_FilterMaskIdLow	= (uint16_t)(mask_reg & 0xFFFFU);
	}
	else
	{
		fi.CAN_FilterIdHigh	= (uint16_t)((filter->id & CAN_SFF_MASK) << 5);
		fi.CAN_FilterIdLow	= (uint16_t)((filter->mask & CAN_SFF_MASK) << 5);
		fi.CAN_FilterMaskIdHigh = 0U;
		fi.CAN_FilterMaskIdLow	= 0U;
	}

	CAN_FilterInit(&fi);
	return MINI_OK;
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
	uint32_t     state;
	uint8_t	     rec;
	uint8_t	     tec;
	uint8_t	     lec;

	if ((host == NULL) || (host->can == 0U) || (out_state == NULL))
		return MINI_ERR_INVAL;

	can = (CAN_TypeDef *)host->can;
	if (!host->bus_ready)
		state = HAL_CAN_STATE_STOPPED;
	else if (CAN_GetFlagStatus(can, CAN_FLAG_BOF) != RESET)
		state = HAL_CAN_STATE_BUS_OFF;
	else if (CAN_GetFlagStatus(can, CAN_FLAG_EPV) != RESET)
		state = HAL_CAN_STATE_ERROR_PASSIVE;
	else
		state = HAL_CAN_STATE_ERROR_ACTIVE;

	rec	   = CAN_GetReceiveErrorCounter(can);
	tec	   = CAN_GetLSBTransmitErrorCounter(can);
	lec	   = CAN_GetLastErrorCode(can);
	*out_state = HAL_CAN_DIAG_PACK(state, rec, tec, lec);
	return MINI_OK;
}
