/**
 * @file hal_tim.c
 * @brief CH32V307 TIM HAL (基于 WCH SPL ch32v30x_tim / ch32v30x_gpio / ch32v30x_rcc)
 * @note  CH32V307 移植要点:
 *        - TIM1/8/9/10 挂载 APB2 且为高级定时器 (带 BDTR/MOE), TIM2~7 挂载 APB1
 *        - 时钟/时基/OC/IC/编码器/霍尔/BDTR 均由 DTS 直投 SPL, 仅通道号 1..4 映射至 TIM_Channel_1..4
 *
 * +--------------------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-tim.c) DTS -> HAL 字段映射                                                                                |
 * +----------+---------------------------------------------------+-----------------------------------------------------+
 * | 级别     | DTS 属性                                          | HAL 配置字段                                        |
 * +----------+---------------------------------------------------+-----------------------------------------------------+
 * | 必选     | hw-instance / tim-mode                            | host->tim_handle / host->mode                       |
 * | 必选     | prescaler / counter-mode / autoreload             | host->base.{prescaler,counter_mode,autoreload}      |
 * | 可选     | clk-periph / irqn / irq-priority / interrupt-mask | host.{clk_periph,irqn,irq_priority,int_mask}        |
 * | 可选     | clock-division / repetition-counter               | host->base.{clock_division,repetition_counter}      |
 * | 可选     | active-chn-mask                                   | host->active_chn_mask                               |
 * | 模式专属 | oc / ic / encoder / hall 通道与引脚 / bdtr        | host->{oc_mode,ic_mode,encoder_mode,hall_mode,bdtr} |
 * +----------+---------------------------------------------------+-----------------------------------------------------+
 */

#include "hal_tim.h"

#include "ch32v30x_gpio.h"
#include "ch32v30x_rcc.h"
#include "ch32v30x_tim.h"
#include "core_riscv.h"
#include "status.h"

/* 判断是否为挂载 APB2 的高级定时器 (TIM1/8/9/10) */
static bool tim_is_apb2(uintptr_t tim_base)
{
	return (tim_base == TIM1_BASE) || (tim_base == TIM8_BASE) || (tim_base == TIM9_BASE) ||
	       (tim_base == TIM10_BASE);
}

/* 按基址选 APB2 或 APB1 使能定时器时钟 */
static void tim_clk_enable(uintptr_t tim_base, uint32_t clk_periph)
{
	if (clk_periph == 0U)
		return;
	if (tim_is_apb2(tim_base))
		RCC_APB2PeriphClockCmd(clk_periph, ENABLE);
	else
		RCC_APB1PeriphClockCmd(clk_periph, ENABLE);
}

/* 使能引脚时钟并配置定时器通道引脚与重映射 */
static void tim_pin_apply(const struct hal_tim_pin_cfg *pin, GPIOMode_TypeDef fallback_mode)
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

/* 将 1..4 通道号映射为 TIM_Channel_1..4 */
static uint16_t tim_channel_from_id(uint32_t ch_id)
{
	switch (ch_id)
	{
	case 1U:
		return TIM_Channel_1;
	case 2U:
		return TIM_Channel_2;
	case 3U:
		return TIM_Channel_3;
	case 4U:
		return TIM_Channel_4;
	default:
		return 0xFFFFU;
	}
}

/* 初始化输出比较/PWM 通道与高级定时器 BDTR/MOE */
static void tim_init_oc_channels(TIM_TypeDef *tim, const hal_tim_host_config *host)
{
	for (uint32_t i = 0U; i < HAL_OUTPUT_COMPARE_TIM_MAX_CHANNELS; i++)
	{
		uint32_t ch_id = host->oc_mode.channel[i].channel_id;
		if ((ch_id < 1U) || (ch_id > 4U))
			continue;
		if ((host->active_chn_mask != 0U) && ((host->active_chn_mask & (1U << ch_id)) == 0U))
			continue;

		tim_pin_apply(&host->oc_mode.pin[i], GPIO_Mode_AF_PP);

		TIM_OCInitTypeDef oc;
		TIM_OCStructInit(&oc);
		oc.TIM_OCMode	    = (uint16_t)host->oc_mode.config[i].oc_mode;
		oc.TIM_OutputState  = (host->oc_mode.config[i].oc_state != 0U)
					      ? (uint16_t)host->oc_mode.config[i].oc_state
					      : TIM_OutputState_Enable;
		oc.TIM_OutputNState = (uint16_t)host->oc_mode.config[i].oc_n_state;
		oc.TIM_Pulse	    = (uint16_t)host->oc_mode.config[i].compare_value;
		oc.TIM_OCPolarity   = (uint16_t)host->oc_mode.config[i].oc_polarity;
		oc.TIM_OCNPolarity  = (uint16_t)host->oc_mode.config[i].oc_n_polarity;
		oc.TIM_OCIdleState  = (uint16_t)host->oc_mode.config[i].oc_idle_state;
		oc.TIM_OCNIdleState = (uint16_t)host->oc_mode.config[i].oc_n_idle_state;

		switch (ch_id)
		{
		case 1U:
			TIM_OC1Init(tim, &oc);
			TIM_OC1PreloadConfig(tim, TIM_OCPreload_Enable);
			break;
		case 2U:
			TIM_OC2Init(tim, &oc);
			TIM_OC2PreloadConfig(tim, TIM_OCPreload_Enable);
			break;
		case 3U:
			TIM_OC3Init(tim, &oc);
			TIM_OC3PreloadConfig(tim, TIM_OCPreload_Enable);
			break;
		case 4U:
			TIM_OC4Init(tim, &oc);
			TIM_OC4PreloadConfig(tim, TIM_OCPreload_Enable);
			break;
		default:
			break;
		}
	}

	/* 高级定时器 (TIM1/8/9/10) 必须置位 BDTR.MOE 才有 PWM 物理输出 */
	if (tim_is_apb2(host->tim_handle))
	{
		TIM_BDTRInitTypeDef bdtr;
		TIM_BDTRStructInit(&bdtr);
		bdtr.TIM_OSSRState	 = (uint16_t)host->bdtr.ossr_state;
		bdtr.TIM_OSSIState	 = (uint16_t)host->bdtr.ossi_state;
		bdtr.TIM_LOCKLevel	 = (uint16_t)host->bdtr.lock_level;
		bdtr.TIM_DeadTime	 = (uint16_t)host->bdtr.dead_time;
		bdtr.TIM_Break		 = (uint16_t)host->bdtr.break_state;
		bdtr.TIM_BreakPolarity	 = (uint16_t)host->bdtr.break_polarity;
		bdtr.TIM_AutomaticOutput = (uint16_t)host->bdtr.automatic_output;
		TIM_BDTRConfig(tim, &bdtr);
		TIM_CtrlPWMOutputs(tim, ENABLE);
	}
}

/* 初始化输入捕获通道与引脚 */
static void tim_init_ic_channels(TIM_TypeDef *tim, const hal_tim_host_config *host)
{
	for (uint32_t i = 0U; i < HAL_INPUT_CAPTURE_TIM_MAX_CHANNELS; i++)
	{
		uint32_t ch_id = host->ic_mode.channel[i].channel_id;
		uint16_t ch    = tim_channel_from_id(ch_id);
		if (ch == 0xFFFFU)
			continue;
		if ((host->active_chn_mask != 0U) && ((host->active_chn_mask & (1U << ch_id)) == 0U))
			continue;

		tim_pin_apply(&host->ic_mode.pin[i], GPIO_Mode_IN_FLOATING);

		TIM_ICInitTypeDef ic;
		TIM_ICStructInit(&ic);
		ic.TIM_Channel	   = ch;
		ic.TIM_ICPolarity  = (uint16_t)host->ic_mode.config[i].polarity;
		ic.TIM_ICSelection = (host->ic_mode.config[i].active_input != 0U)
					     ? (uint16_t)host->ic_mode.config[i].active_input
					     : TIM_ICSelection_DirectTI;
		ic.TIM_ICPrescaler = (uint16_t)host->ic_mode.config[i].prescaler;
		ic.TIM_ICFilter	   = (uint16_t)host->ic_mode.config[i].filter;
		TIM_ICInit(tim, &ic);
	}
}

/**
 * @brief 绑定 TIM 设备与主机/平台配置 (probe 阶段调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、unique==NULL 或 host==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->unique 与 pdev->host。
 *        - 不应做: 不得在此使能计数器或开启 PWM 输出 (硬件打开由 vfs_tim_open 调 hal_tim_open 负责)。
 */
mt_err_t hal_tim_device_init(hal_tim_device *pdev, hal_tim_platform_unique_config *unique,
			     hal_tim_host_config *host)
{
	if ((pdev == NULL) || (host == NULL) || (host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	if ((pdev->host != NULL) && (pdev->host->tim_handle != 0U))
		(void)hal_tim_close(pdev);

	pdev->host   = host;
	pdev->unique = unique;
	return MINI_OK;
}

/**
 * @brief 解绑 TIM 设备 (remove/probe 失败回滚调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 清理软件绑定指针。
 *        - 不应做: 若同定时器仍有其它功能运行, 不得无条件破坏无关外设状态。
 */
mt_err_t hal_tim_device_deinit(hal_tim_device *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if ((pdev->host != NULL) && (pdev->host->tim_handle != 0U))
	{
		(void)hal_tim_close(pdev);
		TIM_DeInit((TIM_TypeDef *)pdev->host->tim_handle);
	}

	pdev->host   = NULL;
	pdev->unique = NULL;
	return MINI_OK;
}

/**
 * @brief 打开并配置 TIM 硬件 (首次 open 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 开启 TIM 与关联引脚时钟, 按 host 配置模式 (基础/OC/IC/编码器/霍尔) 初始化硬件并启动。
 *        - 不应做: 不得忽略高级定时器的主输出使能 (MOE) 导致 PWM 无波形。
 */
mt_err_t hal_tim_open(hal_tim_device *pdev)
{
	const hal_tim_host_config *host;
	TIM_TypeDef		  *tim;
	TIM_TimeBaseInitTypeDef	   tb;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	host = pdev->host;
	tim  = (TIM_TypeDef *)host->tim_handle;

	tim_clk_enable(host->tim_handle, host->clk_periph);

	TIM_TimeBaseStructInit(&tb);
	tb.TIM_Prescaler	 = (uint16_t)host->base.prescaler;
	tb.TIM_CounterMode	 = (uint16_t)host->base.counter_mode;
	tb.TIM_Period		 = (uint16_t)host->base.autoreload;
	tb.TIM_ClockDivision	 = (uint16_t)host->base.clock_division;
	tb.TIM_RepetitionCounter = (uint8_t)host->base.repetition_counter;
	TIM_TimeBaseInit(tim, &tb);
	/* 使能 ARR 影子寄存器, 防止运行期更新周期产生毛刺 */
	TIM_ARRPreloadConfig(tim, ENABLE);

	switch (host->mode)
	{
	case HAL_TIM_MODE_OC:
		tim_init_oc_channels(tim, host);
		break;
	case HAL_TIM_MODE_IC:
		tim_init_ic_channels(tim, host);
		break;
	case HAL_TIM_MODE_ENCODER:
		for (uint32_t i = 0U; i < HAL_ENCODER_TIM_MAX_CHANNELS; i++)
			tim_pin_apply(&host->encoder_mode.pin[i], GPIO_Mode_IN_FLOATING);
		TIM_EncoderInterfaceConfig(tim, (uint16_t)host->encoder_mode.config.hw_cfg.mode,
					   (uint16_t)host->encoder_mode.config.hw_cfg.ic1_polarity,
					   (uint16_t)host->encoder_mode.config.hw_cfg.ic2_polarity);
		break;
	case HAL_TIM_MODE_HALLSENSOR:
		for (uint32_t i = 0U; i < HAL_HALL_TIM_MAX_CHANNELS; i++)
			tim_pin_apply(&host->hall_mode.phase_pins[i], GPIO_Mode_IN_FLOATING);
		TIM_SelectHallSensor(tim, ENABLE);
		break;
	default:
		break;
	}

	if (host->int_mask != 0U)
		TIM_ITConfig(tim, (uint16_t)host->int_mask, ENABLE);
	if (host->irqn >= 0)
	{
		NVIC_SetPriority((IRQn_Type)host->irqn, (uint8_t)host->irq_priority);
		NVIC_EnableIRQ((IRQn_Type)host->irqn);
	}

	return MINI_OK;
}

/**
 * @brief 关闭 TIM 硬件 (末次 close 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止计数、关闭中断与通道输出。
 *        - 不应做: 不得破坏 pdev->host 配置快照 (后续再次 open 需复用)。
 */
mt_err_t hal_tim_close(hal_tim_device *pdev)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (pdev->host->irqn >= 0)
		NVIC_DisableIRQ((IRQn_Type)pdev->host->irqn);
	tim->DMAINTENR = 0U;
	tim->INTFR     = 0U;
	tim->CCER      = 0U;
	if (tim_is_apb2(pdev->host->tim_handle))
		TIM_CtrlPWMOutputs(tim, DISABLE);
	TIM_Cmd(tim, DISABLE);
	return MINI_OK;
}

/**
 * @brief 运行期更新 PWM 周期 (ARR) 与占空比 (CCR)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或非法 channel 返回 MINI_ERR_INVAL; 更新指定通道的 ARR/CCR (注意上层 vfs_tim_arg 传入 arr 与 ccr)。
 *        - 不应做: 不得在更新占空比时复位整个定时器导致其它通道相位/输出中断。
 */
mt_err_t hal_tim_pwm_update(hal_tim_device *pdev, uint32_t channel, uint32_t frequency,
			    uint32_t duty)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (frequency > 0U)
		TIM_SetAutoreload(tim, (uint16_t)frequency);

	switch (channel)
	{
	case 1U:
		TIM_SetCompare1(tim, (uint16_t)duty);
		break;
	case 2U:
		TIM_SetCompare2(tim, (uint16_t)duty);
		break;
	case 3U:
		TIM_SetCompare3(tim, (uint16_t)duty);
		break;
	case 4U:
		TIM_SetCompare4(tim, (uint16_t)duty);
		break;
	default:
		return MINI_ERR_INVAL;
	}
	return MINI_OK;
}

/**
 * @brief 配置 TIM 中断使能掩码
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 按 interrupt_config 写入 DIER 中断使能位。
 *        - 不应做: 不得在未清挂起标志时直接误触发陈旧中断。
 */
mt_err_t hal_tim_interrupt_config(hal_tim_device *pdev, uint32_t interrupt_config)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	TIM_ITConfig(tim, (uint16_t)interrupt_config, (interrupt_config != 0U) ? ENABLE : DISABLE);
	return MINI_OK;
}

/**
 * @brief 读取当前计数器值 (CNT)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 从硬件 CNT 寄存器读取。
 *        - 不应做: 不得修改计数值或清中断标志。
 */
mt_err_t hal_tim_get_counter(const hal_tim_device *pdev, uint32_t *value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U) ||
	    (value == NULL))
		return MINI_ERR_INVAL;

	*value = (uint32_t)TIM_GetCounter((TIM_TypeDef *)pdev->host->tim_handle);
	return MINI_OK;
}

/**
 * @brief 读取输入捕获通道值 (CCR)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、value==NULL 或非法 channel 返回 MINI_ERR_INVAL; 读取对应通道捕获寄存器。
 *        - 不应做: 不得阻塞等待捕获边沿到来。
 */
mt_err_t hal_tim_get_capture_value(const hal_tim_device *pdev, uint32_t channel, uint32_t *value)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U) ||
	    (value == NULL))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	switch (channel)
	{
	case 1U:
		*value = (uint32_t)TIM_GetCapture1(tim);
		break;
	case 2U:
		*value = (uint32_t)TIM_GetCapture2(tim);
		break;
	case 3U:
		*value = (uint32_t)TIM_GetCapture3(tim);
		break;
	case 4U:
		*value = (uint32_t)TIM_GetCapture4(tim);
		break;
	default:
		return MINI_ERR_INVAL;
	}
	return MINI_OK;
}

/**
 * @brief 读取编码器模式计数值
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 读取当前编码器计数。
 *        - 不应做: 不得在读取后自动清零计数器 (除非另有显式清零操作)。
 */
mt_err_t hal_tim_get_encoder_value(const hal_tim_device *pdev, uint32_t *value)
{
	return hal_tim_get_counter(pdev, value);
}

/**
 * @brief 读取霍尔传感器模式捕获值
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 读取霍尔换相捕获值。
 *        - 不应做: 不得阻塞等待霍尔跳变。
 */
mt_err_t hal_tim_get_hall_value(const hal_tim_device *pdev, uint32_t *value)
{
	return hal_tim_get_capture_value(pdev, 1U, value);
}

/**
 * @brief 强制停止定时器及所有输出 (急停/ioctl stop 路径调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 立即关闭 CEN 计数、关闭输出比较/PWM 使能 (含 MOE) 与中断。
 *        - 不应做: 不得等待当前计数周期结束或释放 pdev->host 指针。
 */
mt_err_t hal_tim_force_stop(hal_tim_device *pdev)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (tim_is_apb2(pdev->host->tim_handle))
		TIM_CtrlPWMOutputs(tim, DISABLE);
	TIM_Cmd(tim, DISABLE);
	return MINI_OK;
}

/**
 * @brief 启动编码器接口模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 配置编码器计数模式并使能定时器。
 *        - 不应做: 不得破坏已绑定的引脚复用配置。
 */
mt_err_t hal_tim_encoder_start(hal_tim_device *pdev, uint32_t encoder_mode)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	TIM_EncoderInterfaceConfig(tim, (uint16_t)encoder_mode,
				   (uint16_t)pdev->host->encoder_mode.config.hw_cfg.ic1_polarity,
				   (uint16_t)pdev->host->encoder_mode.config.hw_cfg.ic2_polarity);
	TIM_Cmd(tim, ENABLE);
	return MINI_OK;
}

/**
 * @brief 启动霍尔传感器接口模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 使能霍尔异或输入与定时器计数。
 *        - 不应做: 不得在内部阻塞等待换相事件。
 */
mt_err_t hal_tim_hall_start(hal_tim_device *pdev)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	TIM_SelectHallSensor(tim, ENABLE);
	TIM_Cmd(tim, ENABLE);
	return MINI_OK;
}

/**
 * @brief 设置当前计数器值 (CNT)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 直接写入硬件 CNT 寄存器。
 *        - 不应做: 不得修改 ARR/PSC 等周期参数。
 */
mt_err_t hal_tim_set_counter(hal_tim_device *pdev, uint32_t value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_SetCounter((TIM_TypeDef *)pdev->host->tim_handle, (uint16_t)value);
	return MINI_OK;
}

/**
 * @brief 设置自动重装载值 (ARR)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 写入 ARR 寄存器。
 *        - 不应做: 不得强行改变预装载开关状态 (由 enable/disable_arr_preload 单独控制)。
 */
mt_err_t hal_tim_set_autoreload(hal_tim_device *pdev, uint32_t value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_SetAutoreload((TIM_TypeDef *)pdev->host->tim_handle, (uint16_t)value);
	return MINI_OK;
}

/**
 * @brief 读取自动重装载值 (ARR)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 从硬件 ARR 寄存器读取。
 *        - 不应做: 不得修改硬件状态。
 */
mt_err_t hal_tim_get_autoreload(const hal_tim_device *pdev, uint32_t *value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U) ||
	    (value == NULL))
		return MINI_ERR_INVAL;

	*value = (uint32_t)((TIM_TypeDef *)pdev->host->tim_handle)->ATRLR;
	return MINI_OK;
}

/**
 * @brief 设置预分频器值 (PSC)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 写入 PSC 寄存器。
 *        - 不应做: 不得在未要求时停止计数器。
 */
mt_err_t hal_tim_set_prescaler(hal_tim_device *pdev, uint32_t value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	/* 立即重装分频值, 无需等下次溢出更新事件才生效 */
	TIM_PrescalerConfig((TIM_TypeDef *)pdev->host->tim_handle, (uint16_t)value,
			    TIM_PSCReloadMode_Immediate);
	return MINI_OK;
}

/**
 * @brief 读取预分频器值 (PSC)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 从硬件 PSC 寄存器读取。
 *        - 不应做: 不得修改硬件状态。
 */
mt_err_t hal_tim_get_prescaler(const hal_tim_device *pdev, uint32_t *value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U) ||
	    (value == NULL))
		return MINI_ERR_INVAL;

	*value = (uint32_t)TIM_GetPrescaler((TIM_TypeDef *)pdev->host->tim_handle);
	return MINI_OK;
}

/**
 * @brief 设置时钟分频因子 (CKD)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 写入控制寄存器 CKD 位域。
 *        - 不应做: 不得误改计数器使能或计数方向位。
 */
mt_err_t hal_tim_set_clock_division(hal_tim_device *pdev, uint32_t value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_SetClockDivision((TIM_TypeDef *)pdev->host->tim_handle, (uint16_t)value);
	return MINI_OK;
}

/**
 * @brief 读取时钟分频因子 (CKD)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 读取控制寄存器 CKD 位域。
 *        - 不应做: 不得修改硬件状态。
 */
mt_err_t hal_tim_get_clock_division(const hal_tim_device *pdev, uint32_t *value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U) ||
	    (value == NULL))
		return MINI_ERR_INVAL;

	*value = (uint32_t)(((TIM_TypeDef *)pdev->host->tim_handle)->CTLR1 &
			    (TIM_CKD_DIV2 | TIM_CKD_DIV4));
	return MINI_OK;
}

/**
 * @brief 设置计数模式 (向上/向下/中心对齐)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 更新控制寄存器 DIR/CMS 位域。
 *        - 不应做: 不得误清其它配置位域。
 */
mt_err_t hal_tim_set_counter_mode(hal_tim_device *pdev, uint32_t value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_CounterModeConfig((TIM_TypeDef *)pdev->host->tim_handle, (uint16_t)value);
	return MINI_OK;
}

/**
 * @brief 读取计数模式
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 读取控制寄存器 DIR/CMS 位域。
 *        - 不应做: 不得修改硬件状态。
 */
mt_err_t hal_tim_get_counter_mode(const hal_tim_device *pdev, uint32_t *value)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U) ||
	    (value == NULL))
		return MINI_ERR_INVAL;

	*value = (uint32_t)(((TIM_TypeDef *)pdev->host->tim_handle)->CTLR1 & (TIM_CMS | TIM_DIR));
	return MINI_OK;
}

/**
 * @brief 使能 ARR 预装载缓冲 (ARPE=1)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 置位 ARPE。
 *        - 不应做: 不得重置当前 CNT。
 */
mt_err_t hal_tim_enable_arr_preload(hal_tim_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_ARRPreloadConfig((TIM_TypeDef *)pdev->host->tim_handle, ENABLE);
	return MINI_OK;
}

/**
 * @brief 禁用 ARR 预装载缓冲 (ARPE=0)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 清零 ARPE。
 *        - 不应做: 不得重置当前 CNT。
 */
mt_err_t hal_tim_disable_arr_preload(hal_tim_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_ARRPreloadConfig((TIM_TypeDef *)pdev->host->tim_handle, DISABLE);
	return MINI_OK;
}

/**
 * @brief 启动/恢复基础定时器计数 (suspend 恢复与 ioctl resume 共用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 置位 CEN 启动/恢复计数。
 *        - 不应做: 不得重置 CNT/PSC/ARR (恢复场景需保持挂起前状态)。
 */
mt_err_t hal_tim_base_start(hal_tim_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_Cmd((TIM_TypeDef *)pdev->host->tim_handle, ENABLE);
	return MINI_OK;
}

/**
 * @brief 暂停基础定时器计数 (suspend 挂起与 ioctl pause 共用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 清零 CEN 暂停计数。
 *        - 不应做: 不得清零 CNT 或销毁配置 (后续会通过 base_start 恢复)。
 */
mt_err_t hal_tim_base_stop(hal_tim_device *pdev)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	TIM_Cmd((TIM_TypeDef *)pdev->host->tim_handle, DISABLE);
	return MINI_OK;
}

/**
 * @brief 清除定时器更新中断标志 (UIF)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 写 0/清零状态寄存器 UIF 位。
 *        - 不应做: 不得误清其它通道捕获/比较标志 (CCxIF)。
 */
mt_err_t hal_tim_clear_update_flag(hal_tim_device *pdev)
{
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (TIM_GetFlagStatus(tim, TIM_FLAG_Update) == RESET)
		return MINI_ERR_IO;

	TIM_ClearFlag(tim, TIM_FLAG_Update);
	return MINI_OK;
}
