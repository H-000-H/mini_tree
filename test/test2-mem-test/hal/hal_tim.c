/**
 * @file hal_tim.c
 * @brief STM32F103C8T6 TIM HAL (纯 LL 实现: stm32f1xx_ll_tim.h / ll_gpio.h / ll_bus.h)
 * @note  STM32F103C8T6 定时器分布:
 *        - TIM1 挂载 APB2 且为高级定时器 (带 BDTR / MOE 互补输出)
 *        - TIM2 / TIM3 / TIM4 挂载 APB1 (通用定时器)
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

#include "f103_hal_common.h"
#include "status.h"
#include "stm32f1xx_ll_tim.h"

static bool tim_is_advanced(uintptr_t tim_base)
{
	return (tim_base == TIM1_BASE);
}

static void tim_clk_enable(uintptr_t tim_base, uint32_t clk_periph)
{
	if (tim_is_advanced(tim_base))
	{
		uint32_t mask = (clk_periph != 0U) ? clk_periph : LL_APB2_GRP1_PERIPH_TIM1;
		LL_APB2_GRP1_EnableClock(mask);
		return;
	}

	if (clk_periph != 0U)
	{
		LL_APB1_GRP1_EnableClock(clk_periph);
		return;
	}
	if (tim_base == TIM2_BASE)
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM2);
	else if (tim_base == TIM3_BASE)
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM3);
	else if (tim_base == TIM4_BASE)
		LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM4);
}

static void tim_pin_apply(const struct hal_tim_pin_cfg *pin, uint32_t fallback_mode)
{
	GPIO_TypeDef *port;
	uint32_t      ll_pin;
	uint32_t      mode;

	if ((pin->port == 0U) || (pin->pin == 0U))
		return;

	f103_gpio_enable_clk(pin->port, pin->clk_bus);
	port   = (GPIO_TypeDef *)pin->port;
	ll_pin = f103_gpio_to_ll_pin((uint32_t)pin->pin);
	mode   = (pin->mode != 0U) ? pin->mode : fallback_mode;

	LL_GPIO_SetPinMode(port, ll_pin, mode);
	if ((mode == LL_GPIO_MODE_OUTPUT) || (mode == LL_GPIO_MODE_ALTERNATE))
	{
		uint32_t speed = (pin->speed != 0U) ? pin->speed : LL_GPIO_SPEED_FREQ_HIGH;
		uint32_t otype = (pin->output_type != 0U) ? LL_GPIO_OUTPUT_OPENDRAIN
							  : LL_GPIO_OUTPUT_PUSHPULL;
		LL_GPIO_SetPinSpeed(port, ll_pin, speed);
		LL_GPIO_SetPinOutputType(port, ll_pin, otype);
	}
	else if (mode == LL_GPIO_MODE_INPUT)
	{
		LL_GPIO_SetPinPull(port, ll_pin,
				   (pin->pull != 0U) ? LL_GPIO_PULL_UP : LL_GPIO_PULL_DOWN);
	}

	if (pin->af != 0U)
		f103_afio_apply_remap(pin->af);
}

static uint32_t tim_ll_channel_from_id(uint32_t ch_id)
{
	switch (ch_id)
	{
	case 1U:
		return LL_TIM_CHANNEL_CH1;
	case 2U:
		return LL_TIM_CHANNEL_CH2;
	case 3U:
		return LL_TIM_CHANNEL_CH3;
	case 4U:
		return LL_TIM_CHANNEL_CH4;
	default:
		return 0U;
	}
}

static void tim_init_oc_channels(TIM_TypeDef *tim, const hal_tim_host_config *host)
{
	for (uint32_t i = 0U; i < HAL_OUTPUT_COMPARE_TIM_MAX_CHANNELS; i++)
	{
		uint32_t ch_id = host->oc_mode.channel[i].channel_id;
		uint32_t ch    = tim_ll_channel_from_id(ch_id);
		if (ch == 0U)
			continue;
		if ((host->active_chn_mask != 0U) &&
		    ((host->active_chn_mask & (1U << ch_id)) == 0U))
			continue;

		tim_pin_apply(&host->oc_mode.pin[i], LL_GPIO_MODE_ALTERNATE);

		LL_TIM_OC_InitTypeDef oc;
		LL_TIM_OC_StructInit(&oc);
		oc.OCMode	= (host->oc_mode.config[i].oc_mode != 0U)
					  ? host->oc_mode.config[i].oc_mode
					  : LL_TIM_OCMODE_PWM1;
		oc.OCState	= (host->oc_mode.config[i].oc_state != 0U)
					  ? host->oc_mode.config[i].oc_state
					  : LL_TIM_OCSTATE_ENABLE;
		oc.OCNState	= host->oc_mode.config[i].oc_n_state;
		oc.CompareValue = host->oc_mode.config[i].compare_value;
		oc.OCPolarity	= host->oc_mode.config[i].oc_polarity;
		oc.OCNPolarity	= host->oc_mode.config[i].oc_n_polarity;
		oc.OCIdleState	= host->oc_mode.config[i].oc_idle_state;
		oc.OCNIdleState = host->oc_mode.config[i].oc_n_idle_state;

		(void)LL_TIM_OC_Init(tim, ch, &oc);
		LL_TIM_OC_EnablePreload(tim, ch);
	}

	if (tim_is_advanced(host->tim_handle))
	{
		LL_TIM_BDTR_InitTypeDef bdtr;
		LL_TIM_BDTR_StructInit(&bdtr);
		bdtr.OSSRState	     = host->bdtr.ossr_state;
		bdtr.OSSIState	     = host->bdtr.ossi_state;
		bdtr.LockLevel	     = host->bdtr.lock_level;
		bdtr.DeadTime	     = (uint8_t)host->bdtr.dead_time;
		bdtr.BreakState	     = host->bdtr.break_state;
		bdtr.BreakPolarity   = host->bdtr.break_polarity;
		bdtr.AutomaticOutput = host->bdtr.automatic_output;
		(void)LL_TIM_BDTR_Init(tim, &bdtr);
		LL_TIM_EnableAllOutputs(tim);
	}
}

static void tim_init_ic_channels(TIM_TypeDef *tim, const hal_tim_host_config *host)
{
	for (uint32_t i = 0U; i < HAL_INPUT_CAPTURE_TIM_MAX_CHANNELS; i++)
	{
		uint32_t ch_id = host->ic_mode.channel[i].channel_id;
		uint32_t ch    = tim_ll_channel_from_id(ch_id);
		if (ch == 0U)
			continue;
		if ((host->active_chn_mask != 0U) &&
		    ((host->active_chn_mask & (1U << ch_id)) == 0U))
			continue;

		tim_pin_apply(&host->ic_mode.pin[i], LL_GPIO_MODE_FLOATING);

		LL_TIM_IC_InitTypeDef ic;
		LL_TIM_IC_StructInit(&ic);
		ic.ICPolarity	 = host->ic_mode.config[i].polarity;
		ic.ICActiveInput = (host->ic_mode.config[i].active_input != 0U)
					   ? host->ic_mode.config[i].active_input
					   : LL_TIM_ACTIVEINPUT_DIRECTTI;
		ic.ICPrescaler	 = host->ic_mode.config[i].prescaler;
		ic.ICFilter	 = host->ic_mode.config[i].filter;
		(void)LL_TIM_IC_Init(tim, ch, &ic);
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
		(void)LL_TIM_DeInit((TIM_TypeDef *)pdev->host->tim_handle);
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
	LL_TIM_InitTypeDef	   tb;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	host = pdev->host;
	tim  = (TIM_TypeDef *)host->tim_handle;

	tim_clk_enable(host->tim_handle, host->clk_periph);

	LL_TIM_StructInit(&tb);
	tb.Prescaler	     = (uint16_t)host->base.prescaler;
	tb.CounterMode	     = host->base.counter_mode;
	tb.Autoreload	     = host->base.autoreload;
	tb.ClockDivision     = host->base.clock_division;
	tb.RepetitionCounter = host->base.repetition_counter;
	(void)LL_TIM_Init(tim, &tb);
	LL_TIM_EnableARRPreload(tim);

	switch (host->mode)
	{
	case HAL_TIM_MODE_OC:
		tim_init_oc_channels(tim, host);
		break;
	case HAL_TIM_MODE_IC:
		tim_init_ic_channels(tim, host);
		break;
	case HAL_TIM_MODE_ENCODER:
	{
		LL_TIM_ENCODER_InitTypeDef enc;
		for (uint32_t i = 0U; i < HAL_ENCODER_TIM_MAX_CHANNELS; i++)
			tim_pin_apply(&host->encoder_mode.pin[i], LL_GPIO_MODE_FLOATING);

		LL_TIM_ENCODER_StructInit(&enc);
		enc.EncoderMode	   = host->encoder_mode.config.hw_cfg.mode;
		enc.IC1Polarity	   = host->encoder_mode.config.hw_cfg.ic1_polarity;
		enc.IC1ActiveInput = (host->encoder_mode.config.hw_cfg.ic1_active_input != 0U)
					     ? host->encoder_mode.config.hw_cfg.ic1_active_input
					     : LL_TIM_ACTIVEINPUT_DIRECTTI;
		enc.IC1Prescaler   = host->encoder_mode.config.hw_cfg.ic1_prescaler;
		enc.IC1Filter	   = host->encoder_mode.config.hw_cfg.ic1_filter;
		enc.IC2Polarity	   = host->encoder_mode.config.hw_cfg.ic2_polarity;
		enc.IC2ActiveInput = (host->encoder_mode.config.hw_cfg.ic2_active_input != 0U)
					     ? host->encoder_mode.config.hw_cfg.ic2_active_input
					     : LL_TIM_ACTIVEINPUT_DIRECTTI;
		enc.IC2Prescaler   = host->encoder_mode.config.hw_cfg.ic2_prescaler;
		enc.IC2Filter	   = host->encoder_mode.config.hw_cfg.ic2_filter;
		(void)LL_TIM_ENCODER_Init(tim, &enc);
		break;
	}
	case HAL_TIM_MODE_HALLSENSOR:
	{
		LL_TIM_HALLSENSOR_InitTypeDef hall;
		for (uint32_t i = 0U; i < HAL_HALL_TIM_MAX_CHANNELS; i++)
			tim_pin_apply(&host->hall_mode.phase_pins[i], LL_GPIO_MODE_FLOATING);

		LL_TIM_HALLSENSOR_StructInit(&hall);
		hall.IC1Polarity      = host->hall_mode.config.hall_polarity;
		hall.IC1Prescaler     = host->hall_mode.config.hall_prescaler;
		hall.IC1Filter	      = host->hall_mode.config.hall_filter_time;
		hall.CommutationDelay = host->hall_mode.config.hall_commutation_delay_time;
		(void)LL_TIM_HALLSENSOR_Init(tim, &hall);
		break;
	}
	default:
		break;
	}

	if (host->int_mask != 0U)
	{
		tim->SR = 0U;
		SET_BIT(tim->DIER, host->int_mask);
	}
	if (host->irqn >= 0)
	{
		NVIC_SetPriority((IRQn_Type)host->irqn, host->irq_priority);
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
	tim->DIER = 0U;
	tim->SR	  = 0U;
	tim->CCER = 0U;
	if (tim_is_advanced(pdev->host->tim_handle))
		LL_TIM_DisableAllOutputs(tim);
	LL_TIM_DisableCounter(tim);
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
		LL_TIM_SetAutoReload(tim, frequency);

	switch (channel)
	{
	case 1U:
		LL_TIM_OC_SetCompareCH1(tim, duty);
		break;
	case 2U:
		LL_TIM_OC_SetCompareCH2(tim, duty);
		break;
	case 3U:
		LL_TIM_OC_SetCompareCH3(tim, duty);
		break;
	case 4U:
		LL_TIM_OC_SetCompareCH4(tim, duty);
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
	if (interrupt_config != 0U)
	{
		CLEAR_BIT(tim->SR, interrupt_config);
		SET_BIT(tim->DIER, interrupt_config);
	}
	else
	{
		tim->DIER = 0U;
	}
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

	*value = LL_TIM_GetCounter((TIM_TypeDef *)pdev->host->tim_handle);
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
		*value = LL_TIM_IC_GetCaptureCH1(tim);
		break;
	case 2U:
		*value = LL_TIM_IC_GetCaptureCH2(tim);
		break;
	case 3U:
		*value = LL_TIM_IC_GetCaptureCH3(tim);
		break;
	case 4U:
		*value = LL_TIM_IC_GetCaptureCH4(tim);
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
	if (tim_is_advanced(pdev->host->tim_handle))
		LL_TIM_DisableAllOutputs(tim);
	tim->DIER = 0U;
	LL_TIM_DisableCounter(tim);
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
	LL_TIM_SetEncoderMode(tim, encoder_mode);
	LL_TIM_EnableCounter(tim);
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
	LL_TIM_IC_EnableXORCombination(tim);
	LL_TIM_EnableCounter(tim);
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

	LL_TIM_SetCounter((TIM_TypeDef *)pdev->host->tim_handle, value);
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

	LL_TIM_SetAutoReload((TIM_TypeDef *)pdev->host->tim_handle, value);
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

	*value = LL_TIM_GetAutoReload((TIM_TypeDef *)pdev->host->tim_handle);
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
	TIM_TypeDef *tim;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->tim_handle == 0U))
		return MINI_ERR_INVAL;

	tim = (TIM_TypeDef *)pdev->host->tim_handle;
	LL_TIM_SetPrescaler(tim, value);
	LL_TIM_GenerateEvent_UPDATE(tim);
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

	*value = LL_TIM_GetPrescaler((TIM_TypeDef *)pdev->host->tim_handle);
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

	LL_TIM_SetClockDivision((TIM_TypeDef *)pdev->host->tim_handle, value);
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

	*value = LL_TIM_GetClockDivision((TIM_TypeDef *)pdev->host->tim_handle);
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

	LL_TIM_SetCounterMode((TIM_TypeDef *)pdev->host->tim_handle, value);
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

	*value = LL_TIM_GetCounterMode((TIM_TypeDef *)pdev->host->tim_handle);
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

	LL_TIM_EnableARRPreload((TIM_TypeDef *)pdev->host->tim_handle);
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

	LL_TIM_DisableARRPreload((TIM_TypeDef *)pdev->host->tim_handle);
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

	LL_TIM_EnableCounter((TIM_TypeDef *)pdev->host->tim_handle);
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

	LL_TIM_DisableCounter((TIM_TypeDef *)pdev->host->tim_handle);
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
	if (LL_TIM_IsActiveFlag_UPDATE(tim) == 0U)
		return MINI_ERR_IO;

	LL_TIM_ClearFlag_UPDATE(tim);
	return MINI_OK;
}
