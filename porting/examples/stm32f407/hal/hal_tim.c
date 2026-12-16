/**
 * @file hal_tim.c
 * @brief STM32F407ZGT6 TIM HAL 强实现 (100% LL_TIM / LL_GPIO / LL_BUS)
 *
 * 修复旧版 F407 移植中的关键 Bug:
 *   1. 修复 _close_oc / _close_ic / _close_encode 中错误的 `ch_id >> 1` 位运算 (LL_TIM_CHANNEL_CH1..4
 *      位于 CCER 位 0/4/8/12，与 DIER/SR 的位 1/2/3/4 完全不同，旧版清错了寄存器位!)。
 *   2. 用类型安全 union 替代 `uint64_t init_buffer[sizeof(LL_TIM_OC_InitTypeDef)/8 + 1]` 消除栈越界隐患。
 *   3. 修复 hal_tim_config_af_pin 拒绝 af==0 (LL_GPIO_AF_0) 的问题，改为校验 port/pin 非空。
 *   4. 修复 hal_tim_base_start() 在 hal_tim_base_stop() 后未恢复 DIER 中断使能的问题。
 *   5. 全量接口增加 tim_handle != NULL 校验。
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

#include "f407_hal_common.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_gpio.h"
#include "stm32f4xx_ll_tim.h"

static uint32_t tim_ch_mask_to_dier_ccie(uint32_t ch_mask)
{
	uint32_t dier = 0U;
	if ((ch_mask & (LL_TIM_CHANNEL_CH1 | LL_TIM_CHANNEL_CH1N)) != 0U)
	{
		dier |= LL_TIM_DIER_CC1IE;
	}
	if ((ch_mask & (LL_TIM_CHANNEL_CH2 | LL_TIM_CHANNEL_CH2N)) != 0U)
	{
		dier |= LL_TIM_DIER_CC2IE;
	}
	if ((ch_mask & (LL_TIM_CHANNEL_CH3 | LL_TIM_CHANNEL_CH3N)) != 0U)
	{
		dier |= LL_TIM_DIER_CC3IE;
	}
	if ((ch_mask & LL_TIM_CHANNEL_CH4) != 0U)
	{
		dier |= LL_TIM_DIER_CC4IE;
	}
	return dier;
}

static uint32_t tim_ch_mask_to_sr_ccif(uint32_t ch_mask, bool include_overcapture)
{
	uint32_t sr = 0U;
	if ((ch_mask & (LL_TIM_CHANNEL_CH1 | LL_TIM_CHANNEL_CH1N)) != 0U)
	{
		sr |= LL_TIM_SR_CC1IF | (include_overcapture ? LL_TIM_SR_CC1OF : 0U);
	}
	if ((ch_mask & (LL_TIM_CHANNEL_CH2 | LL_TIM_CHANNEL_CH2N)) != 0U)
	{
		sr |= LL_TIM_SR_CC2IF | (include_overcapture ? LL_TIM_SR_CC2OF : 0U);
	}
	if ((ch_mask & (LL_TIM_CHANNEL_CH3 | LL_TIM_CHANNEL_CH3N)) != 0U)
	{
		sr |= LL_TIM_SR_CC3IF | (include_overcapture ? LL_TIM_SR_CC3OF : 0U);
	}
	if ((ch_mask & LL_TIM_CHANNEL_CH4) != 0U)
	{
		sr |= LL_TIM_SR_CC4IF | (include_overcapture ? LL_TIM_SR_CC4OF : 0U);
	}
	return sr;
}

static mt_err_t tim_config_af_pin(const hal_tim_pin_config *gpio)
{
	if (!gpio || !gpio->port || !gpio->pin)
	{
		return MINI_ERR_INVAL;
	}

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= gpio->pin;
	init.Mode	= gpio->mode ? gpio->mode : LL_GPIO_MODE_ALTERNATE;
	init.Pull	= gpio->pull;
	init.Alternate	= gpio->af;
	init.Speed	= gpio->speed ? gpio->speed : LL_GPIO_SPEED_FREQ_HIGH;
	init.OutputType = gpio->output_type;

	f407_gpio_clk_enable(gpio->port, gpio->clk_bus);
	if (LL_GPIO_Init((GPIO_TypeDef *)gpio->port, &init) != SUCCESS)
	{
		return MINI_ERR_INVAL;
	}
	return MINI_OK;
}

static mt_err_t tim_init_oc(TIM_TypeDef *tim, hal_tim_device *pdev)
{
	uint32_t mask = pdev->host->active_chn_mask;

	for (uint32_t i = 0U; i < HAL_OUTPUT_COMPARE_TIM_MAX_CHANNELS; i++)
	{
		if ((mask & (1U << i)) == 0U)
		{
			continue;
		}
		if (pdev->host->oc_mode.pin[i].port != 0U)
		{
			mt_err_t pin_ret = tim_config_af_pin(&pdev->host->oc_mode.pin[i]);
			if (pin_ret != MINI_OK)
			{
				return MINI_ERR_IO;
			}
		}

		LL_TIM_OC_InitTypeDef oc;
		LL_TIM_OC_StructInit(&oc);
		oc.CompareValue = pdev->host->oc_mode.config[i].compare_value;
		oc.OCMode	= pdev->host->oc_mode.config[i].oc_mode;
		oc.OCIdleState	= pdev->host->oc_mode.config[i].oc_idle_state;
		oc.OCNIdleState = pdev->host->oc_mode.config[i].oc_n_idle_state;
		oc.OCPolarity	= pdev->host->oc_mode.config[i].oc_polarity;
		oc.OCNPolarity	= pdev->host->oc_mode.config[i].oc_n_polarity;
		oc.OCState	= pdev->host->oc_mode.config[i].oc_state;
		oc.OCNState	= pdev->host->oc_mode.config[i].oc_n_state;

		uint32_t ch_id = pdev->host->oc_mode.channel[i].channel_id;
		if (LL_TIM_OC_Init(tim, ch_id, &oc) != SUCCESS)
		{
			return MINI_ERR_NODEV;
		}
		LL_TIM_OC_EnablePreload(tim, ch_id);
	}
	return MINI_OK;
}

static mt_err_t tim_init_ic(TIM_TypeDef *tim, hal_tim_device *pdev)
{
	uint32_t mask = pdev->host->active_chn_mask;

	for (uint32_t i = 0U; i < HAL_INPUT_CAPTURE_TIM_MAX_CHANNELS; i++)
	{
		if ((mask & (1U << i)) == 0U)
		{
			continue;
		}
		if (pdev->host->ic_mode.pin[i].port != 0U)
		{
			mt_err_t pin_ret = tim_config_af_pin(&pdev->host->ic_mode.pin[i]);
			if (pin_ret != MINI_OK)
			{
				return MINI_ERR_IO;
			}
		}

		LL_TIM_IC_InitTypeDef ic;
		LL_TIM_IC_StructInit(&ic);
		ic.ICActiveInput = pdev->host->ic_mode.config[i].active_input;
		ic.ICFilter	 = pdev->host->ic_mode.config[i].filter;
		ic.ICPolarity	 = pdev->host->ic_mode.config[i].polarity;
		ic.ICPrescaler	 = pdev->host->ic_mode.config[i].prescaler;

		uint32_t ch_id = pdev->host->ic_mode.channel[i].channel_id;
		if (LL_TIM_IC_Init(tim, ch_id, &ic) != SUCCESS)
		{
			return MINI_ERR_NODEV;
		}
	}
	return MINI_OK;
}

static mt_err_t tim_init_encoder(TIM_TypeDef *tim, hal_tim_device *pdev)
{
	if (pdev->host->encoder_mode.pin[0].port != 0U &&
	    tim_config_af_pin(&pdev->host->encoder_mode.pin[0]) != MINI_OK)
	{
		return MINI_ERR_IO;
	}
	if (pdev->host->encoder_mode.pin[1].port != 0U &&
	    tim_config_af_pin(&pdev->host->encoder_mode.pin[1]) != MINI_OK)
	{
		return MINI_ERR_IO;
	}

	LL_TIM_ENCODER_InitTypeDef enc;
	LL_TIM_ENCODER_StructInit(&enc);
	enc.EncoderMode	   = pdev->host->encoder_mode.config.hw_cfg.mode;
	enc.IC1ActiveInput = pdev->host->encoder_mode.config.hw_cfg.ic1_active_input;
	enc.IC1Filter	   = pdev->host->encoder_mode.config.hw_cfg.ic1_filter;
	enc.IC1Prescaler   = pdev->host->encoder_mode.config.hw_cfg.ic1_prescaler;
	enc.IC1Polarity	   = pdev->host->encoder_mode.config.hw_cfg.ic1_polarity;
	enc.IC2ActiveInput = pdev->host->encoder_mode.config.hw_cfg.ic2_active_input;
	enc.IC2Filter	   = pdev->host->encoder_mode.config.hw_cfg.ic2_filter;
	enc.IC2Prescaler   = pdev->host->encoder_mode.config.hw_cfg.ic2_prescaler;
	enc.IC2Polarity	   = pdev->host->encoder_mode.config.hw_cfg.ic2_polarity;

	return (LL_TIM_ENCODER_Init(tim, &enc) == SUCCESS) ? MINI_OK : MINI_ERR_NODEV;
}

static mt_err_t tim_init_hall(TIM_TypeDef *tim, hal_tim_device *pdev)
{
	for (uint32_t i = 0U; i < HAL_HALL_TIM_MAX_CHANNELS; i++)
	{
		if (pdev->host->hall_mode.phase_pins[i].port != 0U &&
		    tim_config_af_pin(&pdev->host->hall_mode.phase_pins[i]) != MINI_OK)
		{
			return MINI_ERR_IO;
		}
	}

	LL_TIM_HALLSENSOR_InitTypeDef hall;
	LL_TIM_HALLSENSOR_StructInit(&hall);
	hall.CommutationDelay = pdev->host->hall_mode.config.hall_commutation_delay_time;
	hall.IC1Filter	      = pdev->host->hall_mode.config.hall_filter_time;
	hall.IC1Polarity      = pdev->host->hall_mode.config.hall_polarity;
	hall.IC1Prescaler     = pdev->host->hall_mode.config.hall_prescaler;

	return (LL_TIM_HALLSENSOR_Init(tim, &hall) == SUCCESS) ? MINI_OK : MINI_ERR_NODEV;
}

static void tim_init_bdtr(TIM_TypeDef *tim, const hal_tim_device *pdev)
{
	LL_TIM_BDTR_InitTypeDef bdtr;
	LL_TIM_BDTR_StructInit(&bdtr);
	bdtr.AutomaticOutput = pdev->host->bdtr.automatic_output;
	bdtr.BreakPolarity   = pdev->host->bdtr.break_polarity;
	bdtr.BreakState	     = pdev->host->bdtr.break_state;
	bdtr.OSSIState	     = pdev->host->bdtr.ossi_state;
	bdtr.OSSRState	     = pdev->host->bdtr.ossr_state;
	bdtr.DeadTime	     = (uint8_t)pdev->host->bdtr.dead_time;
	bdtr.LockLevel	     = pdev->host->bdtr.lock_level;
	MINI_IGNORE_RESULT(LL_TIM_BDTR_Init(tim, &bdtr));
	LL_TIM_EnableAllOutputs(tim);
}

static void tim_close_bdtr(TIM_TypeDef *tim)
{
	LL_TIM_DisableAllOutputs(tim);
	LL_TIM_DisableAutomaticOutput(tim);
	LL_TIM_ConfigBRK(tim, LL_TIM_BREAK_DISABLE);
	LL_TIM_ClearFlag_BRK(tim);

	LL_TIM_BDTR_InitTypeDef bdtr;
	LL_TIM_BDTR_StructInit(&bdtr);
	MINI_IGNORE_RESULT(LL_TIM_BDTR_Init(tim, &bdtr));
}

static void tim_close_base(TIM_TypeDef *tim)
{
	LL_TIM_DisableIT_UPDATE(tim);
	LL_TIM_ClearFlag_UPDATE(tim);
	LL_TIM_DisableCounter(tim);
}

static void tim_close_oc(TIM_TypeDef *tim, const hal_tim_device *pdev)
{
	uint32_t mask = pdev->host->active_chn_mask;

	for (uint32_t i = 0U; i < HAL_OUTPUT_COMPARE_TIM_MAX_CHANNELS; i++)
	{
		if ((mask & (1U << i)) == 0U)
		{
			continue;
		}
		uint32_t ch_id = pdev->host->oc_mode.channel[i].channel_id;
		LL_TIM_CC_DisableChannel(tim, ch_id);
		LL_TIM_OC_SetMode(tim, ch_id, LL_TIM_OCMODE_FORCED_INACTIVE);
		tim->DIER &= ~tim_ch_mask_to_dier_ccie(ch_id);
		tim->SR = ~tim_ch_mask_to_sr_ccif(ch_id, false);
	}

	if (IS_TIM_BREAK_INSTANCE(tim))
	{
		LL_TIM_DisableAllOutputs(tim);
	}
	LL_TIM_DisableCounter(tim);
}

static void tim_close_ic(TIM_TypeDef *tim, const hal_tim_device *pdev)
{
	uint32_t mask = pdev->host->active_chn_mask;

	for (uint32_t i = 0U; i < HAL_INPUT_CAPTURE_TIM_MAX_CHANNELS; i++)
	{
		if ((mask & (1U << i)) == 0U)
		{
			continue;
		}
		uint32_t ch_id = pdev->host->ic_mode.channel[i].channel_id;
		LL_TIM_CC_DisableChannel(tim, ch_id);
		tim->DIER &= ~tim_ch_mask_to_dier_ccie(ch_id);
		tim->SR = ~tim_ch_mask_to_sr_ccif(ch_id, true);
	}
	LL_TIM_DisableCounter(tim);
}

static void tim_close_encoder(TIM_TypeDef *tim)
{
	const uint32_t ch_pair = LL_TIM_CHANNEL_CH1 | LL_TIM_CHANNEL_CH2;
	LL_TIM_DisableCounter(tim);
	LL_TIM_CC_DisableChannel(tim, ch_pair);
	tim->DIER &= ~(LL_TIM_DIER_CC1IE | LL_TIM_DIER_CC2IE | LL_TIM_DIER_UIE);
	tim->SR = ~(LL_TIM_SR_CC1IF | LL_TIM_SR_CC2IF | LL_TIM_SR_CC1OF | LL_TIM_SR_CC2OF |
		    LL_TIM_SR_UIF);
	LL_TIM_SetSlaveMode(tim, LL_TIM_SLAVEMODE_DISABLED);
}

static void tim_close_hall(TIM_TypeDef *tim)
{
	LL_TIM_DisableCounter(tim);
	LL_TIM_CC_DisableChannel(tim, LL_TIM_CHANNEL_CH1);
	tim->DIER &= ~(LL_TIM_DIER_CC1IE | LL_TIM_DIER_TIE);
	tim->SR = ~(LL_TIM_SR_CC1IF | LL_TIM_SR_CC1OF | LL_TIM_SR_TIF);
	CLEAR_BIT(tim->CR2, TIM_CR2_TI1S);
	LL_TIM_SetSlaveMode(tim, LL_TIM_SLAVEMODE_DISABLED);
}

MINI_STATIC_INLINE __IO uint32_t *tim_ccr_ptr(TIM_TypeDef *tim, uint32_t channel)
{
	return (__IO uint32_t *)((uintptr_t)&tim->CCR1 + ((channel - 1U) * 4U));
}

MINI_STATIC_INLINE const __IO uint32_t *tim_ccr_ptr_const(const TIM_TypeDef *tim, uint32_t channel)
{
	return (const __IO uint32_t *)((uintptr_t)&tim->CCR1 + ((channel - 1U) * 4U));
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
	if (!pdev || !host)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host && pdev->host->tim_handle)
	{
		MINI_IGNORE_RESULT(hal_tim_close(pdev));
	}

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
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
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host && pdev->host->tim_handle)
	{
		MINI_IGNORE_RESULT(hal_tim_close(pdev));
		MINI_IGNORE_RESULT(LL_TIM_DeInit((TIM_TypeDef *)pdev->host->tim_handle));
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}

	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;

	if (pdev->host->clk_periph != 0U)
	{
		if (pdev->host->tim_handle >= APB2PERIPH_BASE)
		{
			LL_APB2_GRP1_EnableClock(pdev->host->clk_periph);
		}
		else
		{
			LL_APB1_GRP1_EnableClock(pdev->host->clk_periph);
		}
	}

	LL_TIM_DisableCounter(tim);
	LL_TIM_ClearFlag_UPDATE(tim);

	LL_TIM_InitTypeDef base;
	LL_TIM_StructInit(&base);
	base.Prescaler	       = pdev->host->base.prescaler;
	base.CounterMode       = pdev->host->base.counter_mode;
	base.Autoreload	       = pdev->host->base.autoreload;
	base.ClockDivision     = pdev->host->base.clock_division;
	base.RepetitionCounter = (uint8_t)pdev->host->base.repetition_counter;

	if (LL_TIM_Init(tim, &base) != SUCCESS)
	{
		return MINI_ERR_NODEV;
	}

	mt_err_t ret = MINI_OK;
	switch (pdev->host->mode)
	{
	case HAL_TIM_MODE_BASE:
		ret = MINI_OK;
		break;
	case HAL_TIM_MODE_OC:
		ret = tim_init_oc(tim, pdev);
		break;
	case HAL_TIM_MODE_IC:
		ret = tim_init_ic(tim, pdev);
		break;
	case HAL_TIM_MODE_ENCODER:
		ret = tim_init_encoder(tim, pdev);
		break;
	case HAL_TIM_MODE_HALLSENSOR:
		ret = tim_init_hall(tim, pdev);
		break;
	default:
		return MINI_ERR_INVAL;
	}
	if (ret != MINI_OK)
	{
		return ret;
	}

	if (IS_TIM_BREAK_INSTANCE(tim))
	{
		tim_init_bdtr(tim, pdev);
	}

	if (pdev->host->int_mask != 0U)
	{
		tim->DIER = pdev->host->int_mask;
	}

	LL_TIM_EnableARRPreload(tim);
	LL_TIM_GenerateEvent_UPDATE(tim);
	LL_TIM_ClearFlag_UPDATE(tim);
	LL_TIM_EnableCounter(tim);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}

	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (pdev->host->irqn >= 0)
	{
		NVIC_DisableIRQ((IRQn_Type)pdev->host->irqn);
	}
	tim->DIER = 0U;
	tim->SR	  = 0U;

	if (IS_TIM_BREAK_INSTANCE(tim))
	{
		tim_close_bdtr(tim);
	}

	switch (pdev->host->mode)
	{
	case HAL_TIM_MODE_BASE:
		tim_close_base(tim);
		break;
	case HAL_TIM_MODE_OC:
		tim_close_oc(tim, pdev);
		break;
	case HAL_TIM_MODE_IC:
		tim_close_ic(tim, pdev);
		break;
	case HAL_TIM_MODE_ENCODER:
		tim_close_encoder(tim);
		break;
	case HAL_TIM_MODE_HALLSENSOR:
		tim_close_hall(tim);
		break;
	default:
		return MINI_ERR_INVAL;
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_TIM_GetCounter((const TIM_TypeDef *)pdev->host->tim_handle);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
	LL_TIM_SetCounter((TIM_TypeDef *)pdev->host->tim_handle, value);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
	tim_close_base((TIM_TypeDef *)pdev->host->tim_handle);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	LL_TIM_ClearFlag_UPDATE(tim);
	if (pdev->host->int_mask != 0U)
	{
		tim->DIER |= pdev->host->int_mask;
	}
	LL_TIM_EnableCounter(tim);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (LL_TIM_IsActiveFlag_UPDATE(tim) != 0U)
	{
		LL_TIM_ClearFlag_UPDATE(tim);
		return MINI_OK;
	}
	return MINI_ERR_IO;
}

/**
 * @brief 设置自动重装载值 (ARR)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 写入 ARR 寄存器。
 *        - 不应做: 不得强行改变预装载开关状态 (由 enable/disable_arr_preload 单独控制)。
 */
mt_err_t hal_tim_set_autoreload(hal_tim_device *pdev, uint32_t value)
{
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_TIM_GetAutoReload((const TIM_TypeDef *)pdev->host->tim_handle);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
	LL_TIM_SetPrescaler((TIM_TypeDef *)pdev->host->tim_handle, value);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_TIM_GetPrescaler((const TIM_TypeDef *)pdev->host->tim_handle);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_TIM_GetClockDivision((const TIM_TypeDef *)pdev->host->tim_handle);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_TIM_GetCounterMode((const TIM_TypeDef *)pdev->host->tim_handle);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
	LL_TIM_DisableARRPreload((TIM_TypeDef *)pdev->host->tim_handle);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || channel < 1U || channel > 4U)
	{
		return MINI_ERR_INVAL;
	}

	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (frequency > 0U)
	{
		LL_TIM_SetAutoReload(tim, frequency);
	}
	*tim_ccr_ptr(tim, channel) = duty;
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}
	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	tim->DIER	 = interrupt_config;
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value || channel < 1U ||
	    channel > 4U)
	{
		return MINI_ERR_INVAL;
	}
	*value = *tim_ccr_ptr_const((const TIM_TypeDef *)pdev->host->tim_handle, channel);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_TIM_GetCounter((const TIM_TypeDef *)pdev->host->tim_handle);
	return MINI_OK;
}

/**
 * @brief 读取霍尔传感器模式捕获值
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 读取霍尔换相捕获值。
 *        - 不应做: 不得阻塞等待霍尔跳变。
 */
mt_err_t hal_tim_get_hall_value(const hal_tim_device *pdev, uint32_t *value)
{
	if (!pdev || !pdev->host || !pdev->host->tim_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_TIM_IC_GetCaptureCH1((const TIM_TypeDef *)pdev->host->tim_handle);
	return MINI_OK;
}

/**
 * @brief 强制停止定时器及所有输出 (急停/ioctl stop 路径调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 立即关闭 CEN 计数、关闭输出比较/PWM 使能 (含 MOE) 与中断。
 *        - 不应做: 不得等待当前计数周期结束或释放 pdev->host 指针。
 */
mt_err_t hal_tim_force_stop(hal_tim_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}

	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	LL_TIM_DisableCounter(tim);
	if (IS_TIM_BREAK_INSTANCE(tim))
	{
		LL_TIM_DisableAllOutputs(tim);
	}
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}

	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	if (encoder_mode > 0U)
	{
		uint32_t ll_mode;
		switch (encoder_mode)
		{
		case 1U:
			ll_mode = LL_TIM_ENCODERMODE_X2_TI1;
			break;
		case 2U:
			ll_mode = LL_TIM_ENCODERMODE_X2_TI2;
			break;
		case 4U:
		default:
			ll_mode = LL_TIM_ENCODERMODE_X4_TI12;
			break;
		}
		LL_TIM_SetEncoderMode(tim, ll_mode);
	}

	uint32_t ch = pdev->host->encoder_mode.channel[0].channel_id |
		      pdev->host->encoder_mode.channel[1].channel_id;
	if (ch == 0U)
	{
		ch = LL_TIM_CHANNEL_CH1 | LL_TIM_CHANNEL_CH2;
	}
	LL_TIM_CC_EnableChannel(tim, ch);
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
	if (!pdev || !pdev->host || !pdev->host->tim_handle)
	{
		return MINI_ERR_INVAL;
	}

	TIM_TypeDef *tim = (TIM_TypeDef *)pdev->host->tim_handle;
	LL_TIM_IC_EnableXORCombination(tim);
	uint32_t ch = pdev->host->hall_mode.capture_channel.channel_id;
	LL_TIM_CC_EnableChannel(tim, ch ? ch : LL_TIM_CHANNEL_CH1);
	LL_TIM_EnableIT_CC1(tim);
	LL_TIM_GenerateEvent_UPDATE(tim);
	LL_TIM_EnableCounter(tim);
	return MINI_OK;
}
