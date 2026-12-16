/**
 * @file hal_tim_esp.c
 * @brief ESP 全系列 TIM HAL (基于 ESP-IDF driver/ledc.h + driver/gptimer.h + driver/pulse_cnt.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - HAL_TIM_MODE_OC:      走 LEDC (hw-instance=LEDC timer 0..3, clk-periph=PWM 频率 Hz,
 *                                autoreload=分辨率上限 1023->10-bit, ocN-channel-id=LEDC channel, ocN-pin[1]=GPIO)
 *        - HAL_TIM_MODE_BASE:    走 GPTimer (1 MHz 分辨率, 支持 base_start/stop, get/set_counter, autoreload)
 *        - HAL_TIM_MODE_ENCODER: 走 PCNT 硬件正交解码 (encoder_mode.pin[0/1].pin = A/B 相 GPIO)
 *
 * +---------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-tim.c) DTS -> HAL 字段映射                                                                     |
 * +----------+---------------------------------------------------+------------------------------------------+
 * | 级别     | DTS 属性                                          | HAL 配置字段                             |
 * +----------+---------------------------------------------------+------------------------------------------+
 * | 必选     | hw-instance / tim-mode                            | host->tim_handle / host->mode            |
 * | 必选     | prescaler / counter-mode / autoreload             | host->base.{prescaler,counter_mode,*}    |
 * | 可选     | clk-periph / irqn / irq-priority / interrupt-mask | host.{clk_periph,irqn,irq_priority,*}    |
 * | 可选     | clock-division / repetition-counter               | host->base.{clock_division,*}            |
 * | 可选     | active-chn-mask                                   | host->active_chn_mask                    |
 * | 模式专属 | oc / ic / encoder / hall 通道与引脚 / bdtr        | host->{oc_mode,ic_mode,encoder_mode,...} |
 * +----------+---------------------------------------------------+------------------------------------------+
 */

#include "hal_tim.h"

#include "compiler_compat.h"
#include "driver/gptimer.h"
#include "driver/ledc.h"
#include "soc/soc_caps.h"
#if SOC_PCNT_SUPPORTED
#include "driver/pulse_cnt.h"
#endif
#include "status.h"

#ifndef HAL_TIM_ESP_MAX
#define HAL_TIM_ESP_MAX 8
#endif

struct esp_tim_runtime
{
	int		   used;
	bool		   opened;
	uint32_t	   mode;
	/* LEDC (OC/PWM) */
	ledc_mode_t	   speed_mode;
	ledc_timer_t	   ledc_timer;
	ledc_channel_t	   ledc_channel;
	ledc_timer_bit_t   duty_res;
	uint32_t	   freq_hz;
	int		   gpio;
	/* GPTimer (BASE) */
	gptimer_handle_t   gpt;
	bool		   gpt_running;
#if SOC_PCNT_SUPPORTED
	/* PCNT (ENCODER) */
	pcnt_unit_handle_t pcnt_unit;
	pcnt_channel_handle_t pcnt_ch_a;
	pcnt_channel_handle_t pcnt_ch_b;
	bool		   pcnt_running;
#endif
	/* 通用缓存 */
	uint32_t	   arr;
	uint32_t	   psc;
	uint32_t	   clk_div;
	uint32_t	   cnt_mode;
};

static struct esp_tim_runtime s_tim_rt[HAL_TIM_ESP_MAX];

static ledc_timer_bit_t esp_tim_res_from_arr(uint32_t arr)
{
	if (arr >= 16383U)
		return LEDC_TIMER_14_BIT;
	if (arr >= 8191U)
		return LEDC_TIMER_13_BIT;
	if (arr >= 4095U)
		return LEDC_TIMER_12_BIT;
	if (arr >= 2047U)
		return LEDC_TIMER_11_BIT;
	if (arr >= 1023U)
		return LEDC_TIMER_10_BIT;
	if (arr >= 511U)
		return LEDC_TIMER_9_BIT;
	return LEDC_TIMER_8_BIT;
}

static struct esp_tim_runtime *esp_tim_rt_of(const hal_tim_device *pdev)
{
	if ((pdev == NULL) || (pdev->unique == NULL))
		return NULL;
	return (struct esp_tim_runtime *)pdev->unique->private_cfg;
}

/* -------------------------------------------------------------------------- */
/* 生命周期                                                                    */
/* -------------------------------------------------------------------------- */

mt_err_t hal_tim_device_init(hal_tim_device *pdev, hal_tim_platform_unique_config *unique,
			     hal_tim_host_config *host)
{
	if ((pdev == NULL) || (unique == NULL) || (host == NULL))
		return MINI_ERR_INVAL;

	/* 防止重复 init 泄漏已占用的 s_tim_rt 槽位与 gptimer/pcnt/ledc 资源 */
	for (int i = 0; i < HAL_TIM_ESP_MAX; i++)
	{
		if (s_tim_rt[i].used && (unique->private_cfg == (uintptr_t)&s_tim_rt[i]))
		{
			if (s_tim_rt[i].opened)
			{
				hal_tim_device tmp = *pdev;
				tmp.unique	   = unique;
				MINI_IGNORE_RESULT(hal_tim_close(&tmp));
			}
			MINI_IGNORE_RESULT(mini_mem_set(&s_tim_rt[i], 0, sizeof(s_tim_rt[i])));
			unique->private_cfg = 0U;
			break;
		}
	}

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->unique = unique;
	pdev->host   = host;

	for (int i = 0; i < HAL_TIM_ESP_MAX; i++)
	{
		if (!s_tim_rt[i].used)
		{
			MINI_IGNORE_RESULT(mini_mem_set(&s_tim_rt[i], 0, sizeof(s_tim_rt[i])));
			s_tim_rt[i].used    = 1;
			s_tim_rt[i].arr	    = host->base.autoreload ? host->base.autoreload : 1023U;
			s_tim_rt[i].psc	    = host->base.prescaler;
			s_tim_rt[i].clk_div = host->base.clock_division;
			s_tim_rt[i].cnt_mode = host->base.counter_mode;
			unique->private_cfg  = (uintptr_t)&s_tim_rt[i];
			return MINI_OK;
		}
	}
	return MINI_ERR_NOMEM;
}

mt_err_t hal_tim_device_deinit(hal_tim_device *pdev)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt != NULL)
	{
		MINI_IGNORE_RESULT(hal_tim_close(pdev));
		MINI_IGNORE_RESULT(mini_mem_set(rt, 0, sizeof(*rt)));
	}
	if (pdev != NULL)
	{
		if (pdev->unique != NULL)
			pdev->unique->private_cfg = 0;
		pdev->unique = NULL;
		pdev->host   = NULL;
	}
	return MINI_OK;
}

static mt_err_t esp_tim_open_oc(hal_tim_device *pdev, struct esp_tim_runtime *rt)
{
	ledc_timer_config_t   tcfg;
	ledc_channel_config_t ccfg;
	uint32_t	      ch_idx = 0U;

	for (uint32_t i = 0U; i < HAL_OUTPUT_COMPARE_TIM_MAX_CHANNELS; i++)
	{
		if ((pdev->host->active_chn_mask & (1U << i)) != 0U)
		{
			ch_idx = i;
			break;
		}
	}

	rt->speed_mode	 = LEDC_LOW_SPEED_MODE;
	rt->ledc_timer	 = (ledc_timer_t)((unsigned)pdev->host->tim_handle % LEDC_TIMER_MAX);
	rt->ledc_channel = (ledc_channel_t)(pdev->host->oc_mode.channel[ch_idx].channel_id %
					    LEDC_CHANNEL_MAX);
	rt->arr		 = pdev->host->base.autoreload ? pdev->host->base.autoreload : 1023U;
	rt->duty_res	 = esp_tim_res_from_arr(rt->arr);
	rt->freq_hz	 = pdev->host->clk_periph ? pdev->host->clk_periph : 5000U;
	rt->gpio	 = (int)pdev->host->oc_mode.pin[ch_idx].pin;

	MINI_IGNORE_RESULT(mini_mem_set(&tcfg, 0, sizeof(tcfg)));
	tcfg.speed_mode	     = rt->speed_mode;
	tcfg.duty_resolution = rt->duty_res;
	tcfg.timer_num	     = rt->ledc_timer;
	tcfg.freq_hz	     = rt->freq_hz;
	tcfg.clk_cfg	     = LEDC_AUTO_CLK;
	if (ledc_timer_config(&tcfg) != ESP_OK)
		return MINI_ERR_IO;

	MINI_IGNORE_RESULT(mini_mem_set(&ccfg, 0, sizeof(ccfg)));
	ccfg.gpio_num	= rt->gpio;
	ccfg.speed_mode = rt->speed_mode;
	ccfg.channel	= rt->ledc_channel;
	ccfg.timer_sel	= rt->ledc_timer;
	ccfg.duty	= pdev->host->oc_mode.config[ch_idx].compare_value;
	ccfg.hpoint	= 0;
	if (ledc_channel_config(&ccfg) != ESP_OK)
		return MINI_ERR_IO;

	return MINI_OK;
}

static mt_err_t esp_tim_open_base(hal_tim_device *pdev, struct esp_tim_runtime *rt)
{
	gptimer_config_t cfg;

	MINI_IGNORE_RESULT(mini_mem_set(&cfg, 0, sizeof(cfg)));
	cfg.clk_src	  = GPTIMER_CLK_SRC_DEFAULT;
	cfg.direction	  = GPTIMER_COUNT_UP;
	cfg.resolution_hz = 1000000U; /* 1 MHz = 1 us tick */

	if (gptimer_new_timer(&cfg, &rt->gpt) != ESP_OK)
		return MINI_ERR_IO;

	rt->arr = pdev->host->base.autoreload ? pdev->host->base.autoreload : 1000U;
	if (rt->arr > 0U)
	{
		gptimer_alarm_config_t acfg;
		MINI_IGNORE_RESULT(mini_mem_set(&acfg, 0, sizeof(acfg)));
		acfg.alarm_count		= (uint64_t)rt->arr;
		acfg.reload_count		= 0ULL;
		acfg.flags.auto_reload_on_alarm = true;
		MINI_IGNORE_RESULT(gptimer_set_alarm_action(rt->gpt, &acfg));
	}

	if (gptimer_enable(rt->gpt) != ESP_OK)
	{
		MINI_IGNORE_RESULT(gptimer_del_timer(rt->gpt));
		rt->gpt = NULL;
		return MINI_ERR_IO;
	}
	rt->gpt_running = false;
	return MINI_OK;
}

#if SOC_PCNT_SUPPORTED
static mt_err_t esp_tim_open_encoder(hal_tim_device *pdev, struct esp_tim_runtime *rt)
{
	pcnt_unit_config_t ucfg;
	pcnt_chan_config_t ccfg_a;
	pcnt_chan_config_t ccfg_b;
	int		   pin_a = (int)pdev->host->encoder_mode.pin[0].pin;
	int		   pin_b = (int)pdev->host->encoder_mode.pin[1].pin;

	MINI_IGNORE_RESULT(mini_mem_set(&ucfg, 0, sizeof(ucfg)));
	ucfg.low_limit	= -32768;
	ucfg.high_limit = 32767;
	if (pcnt_new_unit(&ucfg, &rt->pcnt_unit) != ESP_OK)
		return MINI_ERR_IO;

	MINI_IGNORE_RESULT(mini_mem_set(&ccfg_a, 0, sizeof(ccfg_a)));
	ccfg_a.edge_gpio_num  = pin_a;
	ccfg_a.level_gpio_num = pin_b;
	if (pcnt_new_channel(rt->pcnt_unit, &ccfg_a, &rt->pcnt_ch_a) != ESP_OK)
		goto err_del_unit;

	MINI_IGNORE_RESULT(mini_mem_set(&ccfg_b, 0, sizeof(ccfg_b)));
	ccfg_b.edge_gpio_num  = pin_b;
	ccfg_b.level_gpio_num = pin_a;
	if (pcnt_new_channel(rt->pcnt_unit, &ccfg_b, &rt->pcnt_ch_b) != ESP_OK)
		goto err_del_cha;

	MINI_IGNORE_RESULT(pcnt_channel_set_edge_action(rt->pcnt_ch_a,
							PCNT_CHANNEL_EDGE_ACTION_DECREASE,
							PCNT_CHANNEL_EDGE_ACTION_INCREASE));
	MINI_IGNORE_RESULT(pcnt_channel_set_level_action(rt->pcnt_ch_a,
							 PCNT_CHANNEL_LEVEL_ACTION_KEEP,
							 PCNT_CHANNEL_LEVEL_ACTION_INVERSE));
	MINI_IGNORE_RESULT(pcnt_channel_set_edge_action(rt->pcnt_ch_b,
							PCNT_CHANNEL_EDGE_ACTION_INCREASE,
							PCNT_CHANNEL_EDGE_ACTION_DECREASE));
	MINI_IGNORE_RESULT(pcnt_channel_set_level_action(rt->pcnt_ch_b,
							 PCNT_CHANNEL_LEVEL_ACTION_KEEP,
							 PCNT_CHANNEL_LEVEL_ACTION_INVERSE));

	if (pcnt_unit_enable(rt->pcnt_unit) != ESP_OK)
		goto err_del_chb;
	rt->pcnt_running = false;
	return MINI_OK;

err_del_chb:
	MINI_IGNORE_RESULT(pcnt_del_channel(rt->pcnt_ch_b));
	rt->pcnt_ch_b = NULL;
err_del_cha:
	MINI_IGNORE_RESULT(pcnt_del_channel(rt->pcnt_ch_a));
	rt->pcnt_ch_a = NULL;
err_del_unit:
	MINI_IGNORE_RESULT(pcnt_del_unit(rt->pcnt_unit));
	rt->pcnt_unit = NULL;
	return MINI_ERR_IO;
}

#endif /* SOC_PCNT_SUPPORTED */

mt_err_t hal_tim_open(hal_tim_device *pdev)
{
	struct esp_tim_runtime *rt;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->unique == NULL))
		return MINI_ERR_INVAL;

	rt = esp_tim_rt_of(pdev);
	if (rt == NULL)
		return MINI_ERR_INVAL;

	/* 必须先按旧 rt->mode 关闭已打开的定时器，再更新为新 mode */
	if (rt->opened)
		MINI_IGNORE_RESULT(hal_tim_close(pdev));

	rt->mode = pdev->host->mode;
	if (rt->mode == HAL_TIM_MODE_OC)
	{
		mt_err_t r = esp_tim_open_oc(pdev, rt);
		if (r == MINI_OK)
			rt->opened = true;
		return r;
	}
	if (rt->mode == HAL_TIM_MODE_BASE)
	{
		mt_err_t r = esp_tim_open_base(pdev, rt);
		if (r == MINI_OK)
			rt->opened = true;
		return r;
	}
#if SOC_PCNT_SUPPORTED
	if (rt->mode == HAL_TIM_MODE_ENCODER)
	{
		mt_err_t r = esp_tim_open_encoder(pdev, rt);
		if (r == MINI_OK)
			rt->opened = true;
		return r;
	}
#endif
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_close(hal_tim_device *pdev)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;

	if (!rt->opened)
		return MINI_OK;

	if (rt->mode == HAL_TIM_MODE_OC)
	{
		MINI_IGNORE_RESULT(ledc_stop(rt->speed_mode, rt->ledc_channel, 0));
	}
	else if (rt->gpt != NULL)
	{
		if (rt->gpt_running)
			MINI_IGNORE_RESULT(gptimer_stop(rt->gpt));
		MINI_IGNORE_RESULT(gptimer_disable(rt->gpt));
		MINI_IGNORE_RESULT(gptimer_del_timer(rt->gpt));
		rt->gpt		= NULL;
		rt->gpt_running = false;
	}
#if SOC_PCNT_SUPPORTED
	else if (rt->pcnt_unit != NULL)
	{
		if (rt->pcnt_running)
			MINI_IGNORE_RESULT(pcnt_unit_stop(rt->pcnt_unit));
		MINI_IGNORE_RESULT(pcnt_unit_disable(rt->pcnt_unit));
		if (rt->pcnt_ch_b != NULL)
			MINI_IGNORE_RESULT(pcnt_del_channel(rt->pcnt_ch_b));
		if (rt->pcnt_ch_a != NULL)
			MINI_IGNORE_RESULT(pcnt_del_channel(rt->pcnt_ch_a));
		MINI_IGNORE_RESULT(pcnt_del_unit(rt->pcnt_unit));
		rt->pcnt_unit	 = NULL;
		rt->pcnt_ch_a	 = NULL;
		rt->pcnt_ch_b	 = NULL;
		rt->pcnt_running = false;
	}
#endif
	rt->opened = false;
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* PWM / 计数 / 编码器 / 控制                                                  */
/* -------------------------------------------------------------------------- */

mt_err_t hal_tim_pwm_update(hal_tim_device *pdev, uint32_t channel, uint32_t frequency,
			    uint32_t duty)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);
	uint32_t		max_duty;

	MINI_UNUSED_PARAM(channel);
	if (rt == NULL)
		return MINI_ERR_INVAL;
	if (rt->mode != HAL_TIM_MODE_OC)
		return MINI_ERR_NOTSUPP;

	if ((frequency != 0U) && (frequency != rt->freq_hz))
	{
		if (ledc_set_freq(rt->speed_mode, rt->ledc_timer, frequency) == ESP_OK)
			rt->freq_hz = frequency;
	}

	max_duty = (1U << (unsigned)rt->duty_res) - 1U;
	if (duty > max_duty)
		duty = max_duty;

	if (ledc_set_duty(rt->speed_mode, rt->ledc_channel, duty) != ESP_OK)
		return MINI_ERR_IO;
	if (ledc_update_duty(rt->speed_mode, rt->ledc_channel) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_tim_interrupt_config(hal_tim_device *pdev, uint32_t interrupt_config)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(interrupt_config);
	return MINI_OK;
}

mt_err_t hal_tim_get_counter(const hal_tim_device *pdev, uint32_t *value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);
	uint64_t		cnt = 0ULL;

	if ((rt == NULL) || (value == NULL))
		return MINI_ERR_INVAL;
	if (rt->gpt == NULL)
		return MINI_ERR_NOTSUPP;

	if (gptimer_get_raw_count(rt->gpt, &cnt) != ESP_OK)
		return MINI_ERR_IO;
	*value = (uint32_t)cnt;
	return MINI_OK;
}

mt_err_t hal_tim_get_capture_value(const hal_tim_device *pdev, uint32_t channel, uint32_t *value)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(channel);
	MINI_UNUSED_PARAM(value);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_get_encoder_value(const hal_tim_device *pdev, uint32_t *value)
{
#if SOC_PCNT_SUPPORTED
	struct esp_tim_runtime *rt  = esp_tim_rt_of(pdev);
	int			cnt = 0;

	if ((rt == NULL) || (value == NULL))
		return MINI_ERR_INVAL;
	if (rt->pcnt_unit == NULL)
		return MINI_ERR_NOTSUPP;

	if (pcnt_unit_get_count(rt->pcnt_unit, &cnt) != ESP_OK)
		return MINI_ERR_IO;
	*value = (uint32_t)cnt;
	return MINI_OK;
#else
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(value);
	return MINI_ERR_NOTSUPP;
#endif
}

mt_err_t hal_tim_get_hall_value(const hal_tim_device *pdev, uint32_t *value)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(value);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_force_stop(hal_tim_device *pdev)
{
	return hal_tim_close(pdev);
}

mt_err_t hal_tim_encoder_start(hal_tim_device *pdev, uint32_t encoder_mode)
{
#if SOC_PCNT_SUPPORTED
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	MINI_UNUSED_PARAM(encoder_mode);
	if (rt == NULL)
		return MINI_ERR_INVAL;
	if (rt->pcnt_unit == NULL)
		return MINI_ERR_NOTSUPP;

	MINI_IGNORE_RESULT(pcnt_unit_clear_count(rt->pcnt_unit));
	if (pcnt_unit_start(rt->pcnt_unit) != ESP_OK)
		return MINI_ERR_IO;
	rt->pcnt_running = true;
	return MINI_OK;
#else
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(encoder_mode);
	return MINI_ERR_NOTSUPP;
#endif
}

mt_err_t hal_tim_hall_start(hal_tim_device *pdev)
{
	MINI_UNUSED_PARAM(pdev);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_set_counter(hal_tim_device *pdev, uint32_t value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	if (rt->gpt != NULL)
		return (gptimer_set_raw_count(rt->gpt, (uint64_t)value) == ESP_OK) ? MINI_OK
										   : MINI_ERR_IO;
#if SOC_PCNT_SUPPORTED
	if ((rt->pcnt_unit != NULL) && (value == 0U))
		return (pcnt_unit_clear_count(rt->pcnt_unit) == ESP_OK) ? MINI_OK : MINI_ERR_IO;
#endif
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_tim_set_autoreload(hal_tim_device *pdev, uint32_t value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	rt->arr = (value != 0U) ? value : rt->arr;
	if (rt->gpt != NULL)
	{
		gptimer_alarm_config_t acfg;
		MINI_IGNORE_RESULT(mini_mem_set(&acfg, 0, sizeof(acfg)));
		acfg.alarm_count		= (uint64_t)rt->arr;
		acfg.reload_count		= 0ULL;
		acfg.flags.auto_reload_on_alarm = true;
		MINI_IGNORE_RESULT(gptimer_set_alarm_action(rt->gpt, &acfg));
	}
	return MINI_OK;
}

mt_err_t hal_tim_get_autoreload(const hal_tim_device *pdev, uint32_t *value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if ((rt == NULL) || (value == NULL))
		return MINI_ERR_INVAL;
	*value = rt->arr;
	return MINI_OK;
}

mt_err_t hal_tim_set_prescaler(hal_tim_device *pdev, uint32_t value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	rt->psc = value;
	return MINI_OK;
}

mt_err_t hal_tim_get_prescaler(const hal_tim_device *pdev, uint32_t *value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if ((rt == NULL) || (value == NULL))
		return MINI_ERR_INVAL;
	*value = rt->psc;
	return MINI_OK;
}

mt_err_t hal_tim_set_clock_division(hal_tim_device *pdev, uint32_t value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	rt->clk_div = value;
	return MINI_OK;
}

mt_err_t hal_tim_get_clock_division(const hal_tim_device *pdev, uint32_t *value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if ((rt == NULL) || (value == NULL))
		return MINI_ERR_INVAL;
	*value = rt->clk_div;
	return MINI_OK;
}

mt_err_t hal_tim_set_counter_mode(hal_tim_device *pdev, uint32_t value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	rt->cnt_mode = value;
	return MINI_OK;
}

mt_err_t hal_tim_get_counter_mode(const hal_tim_device *pdev, uint32_t *value)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if ((rt == NULL) || (value == NULL))
		return MINI_ERR_INVAL;
	*value = rt->cnt_mode;
	return MINI_OK;
}

mt_err_t hal_tim_enable_arr_preload(hal_tim_device *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	return MINI_OK;
}

mt_err_t hal_tim_disable_arr_preload(hal_tim_device *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	return MINI_OK;
}

mt_err_t hal_tim_base_start(hal_tim_device *pdev)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	if (rt->gpt != NULL)
	{
		if (!rt->gpt_running)
		{
			if (gptimer_start(rt->gpt) != ESP_OK)
				return MINI_ERR_IO;
			rt->gpt_running = true;
		}
	}
	return MINI_OK;
}

mt_err_t hal_tim_base_stop(hal_tim_device *pdev)
{
	struct esp_tim_runtime *rt = esp_tim_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	if (rt->gpt != NULL)
	{
		if (rt->gpt_running)
		{
			MINI_IGNORE_RESULT(gptimer_stop(rt->gpt));
			rt->gpt_running = false;
		}
		return MINI_OK;
	}
	return hal_tim_close(pdev);
}

mt_err_t hal_tim_clear_update_flag(hal_tim_device *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	return MINI_OK;
}
