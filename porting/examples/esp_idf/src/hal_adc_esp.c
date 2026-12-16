/**
 * @file hal_adc_esp.c
 * @brief ESP 全系列 ADC HAL (基于 ESP-IDF esp_adc/adc_oneshot.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - adc_handle: 1 -> ADC_UNIT_1, 2 -> ADC_UNIT_2 (其余默认 ADC_UNIT_1)
 *        - channels[i].channel_id 对应 adc_channel_t; attenuation (0..3) 对应 ADC_ATTEN_DB_*
 *        - oneshot 读取直接调用 adc_oneshot_read(); STM32 风格 DMA FIFO 接口返回 NOTSUPP
 *
 * +---------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-adc.c) DTS -> HAL 字段映射                                                                     |
 * +--------+------------------------------------------+-----------------------------------------------------+
 * | 级别   | DTS 属性                                 | HAL 配置字段                                        |
 * +--------+------------------------------------------+-----------------------------------------------------+
 * | 必选   | adc-base / adc-clk-bus                   | host->adc_handle / config.adc_clk_bus               |
 * | 必选   | channel-num / resolution / align         | config.{channel_num,resolution,align}               |
 * | 必选   | sequencer-mode / continuous-mode         | config.{sequencer_mode,continuous_mode}             |
 * | 必选   | trigger-src / sequencer-{length,discont} | config.{trigger_src,SequencerLength,Discont}        |
 * | 必选   | eoc-flag / dma-mode / output-buf         | config.{EOC_flag,dma_mode,output_buf}               |
 * | 可选   | internal-ch-{enable,select} / sw-trigger | config.{internal_ch_*,sw_trigger}                   |
 * | 可选   | dma-reg-mode                             | config.dma_reg_mode                                 |
 * | 可选   | gpio-pin[8]                              | host->gpio_cfg.*                                    |
 * | 可选   | multi-cfg[4]                             | host->multi_cfg.*                                   |
 * | 可选   | dma-cfg[16]                              | host->dma_cfg.*                                     |
 * | 子节点 | channels[*]                              | host->channels[i].{channel_id,rank,sample_time,...} |
 * +--------+------------------------------------------+-----------------------------------------------------+
 */

#include "hal_adc.h"

#include "compiler_compat.h"
#include "esp_adc/adc_oneshot.h"
#include "status.h"

#ifndef HAL_ADC_ESP_MAX
#define HAL_ADC_ESP_MAX 2
#endif

struct esp_adc_runtime
{
	int			  used;
	adc_oneshot_unit_handle_t unit;
	adc_unit_t		  unit_id;
	uint32_t		  channel_count;
	adc_channel_t		  channels[HAL_ADC_MAX_CHANNELS];
};

static struct esp_adc_runtime s_adc_rt[HAL_ADC_ESP_MAX];

static adc_atten_t esp_adc_map_atten(uint32_t atten)
{
	switch (atten)
	{
	case 0U:
		return ADC_ATTEN_DB_0;
	case 1U:
		return ADC_ATTEN_DB_2_5;
	case 2U:
		return ADC_ATTEN_DB_6;
	case 3U:
	default:
		return ADC_ATTEN_DB_12;
	}
}

static struct esp_adc_runtime *esp_adc_rt_of(hal_adc_device *pdev)
{
	if ((pdev == NULL) || (pdev->unique == NULL))
		return NULL;
	return (struct esp_adc_runtime *)pdev->unique->private_cfg;
}

mt_err_t hal_adc_device_init(hal_adc_device *pdev, hal_adc_platform_unique_config *unique_cfg,
			     hal_adc_host_config *host)
{
	if ((pdev == NULL) || (unique_cfg == NULL) || (host == NULL))
		return MINI_ERR_INVAL;

	/* 防止重复 init 泄漏已占用的 s_adc_rt 槽位与 adc_oneshot_unit_handle_t */
	for (int i = 0; i < HAL_ADC_ESP_MAX; i++)
	{
		if (s_adc_rt[i].used && (unique_cfg->private_cfg == (uintptr_t)&s_adc_rt[i]))
		{
			if (s_adc_rt[i].unit != NULL)
				MINI_IGNORE_RESULT(adc_oneshot_del_unit(s_adc_rt[i].unit));
			MINI_IGNORE_RESULT(mini_mem_set(&s_adc_rt[i], 0, sizeof(s_adc_rt[i])));
			unique_cfg->private_cfg = 0U;
			break;
		}
	}

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->unique = unique_cfg;
	pdev->host   = host;

	for (int i = 0; i < HAL_ADC_ESP_MAX; i++)
	{
		if (!s_adc_rt[i].used)
		{
			MINI_IGNORE_RESULT(mini_mem_set(&s_adc_rt[i], 0, sizeof(s_adc_rt[i])));
			s_adc_rt[i].used	= 1;
			unique_cfg->private_cfg = (uintptr_t)&s_adc_rt[i];
			return MINI_OK;
		}
	}
	return MINI_ERR_NOMEM;
}

mt_err_t hal_adc_device_deinit(hal_adc_device *pdev)
{
	struct esp_adc_runtime *rt = esp_adc_rt_of(pdev);

	if (rt != NULL)
	{
		if (rt->unit != NULL)
			MINI_IGNORE_RESULT(adc_oneshot_del_unit(rt->unit));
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

mt_err_t hal_adc_init(hal_adc_device *pdev)
{
	struct esp_adc_runtime	   *rt;
	adc_oneshot_unit_init_cfg_t unit_cfg;

	if ((pdev == NULL) || (pdev->host == NULL))
		return MINI_ERR_INVAL;

	rt = esp_adc_rt_of(pdev);
	if (rt == NULL)
		return MINI_ERR_INVAL;

	if (rt->unit != NULL)
	{
		MINI_IGNORE_RESULT(adc_oneshot_del_unit(rt->unit));
		rt->unit = NULL;
	}

	rt->unit_id	  = (pdev->host->adc_handle == 2U) ? ADC_UNIT_2 : ADC_UNIT_1;
	rt->channel_count = pdev->host->channel_count;
	if ((rt->channel_count == 0U) || (rt->channel_count > HAL_ADC_MAX_CHANNELS))
		return MINI_ERR_INVAL;
	if (pdev->host->channels == NULL)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(mini_mem_set(&unit_cfg, 0, sizeof(unit_cfg)));
	unit_cfg.unit_id = rt->unit_id;
	if (adc_oneshot_new_unit(&unit_cfg, &rt->unit) != ESP_OK)
		return MINI_ERR_IO;

	for (uint32_t i = 0U; i < rt->channel_count; i++)
	{
		adc_oneshot_chan_cfg_t chan_cfg;
		adc_channel_t	       ch = (adc_channel_t)pdev->host->channels[i].channel_id;

		rt->channels[i] = ch;
		MINI_IGNORE_RESULT(mini_mem_set(&chan_cfg, 0, sizeof(chan_cfg)));
		chan_cfg.atten	  = esp_adc_map_atten(pdev->host->channels[i].attenuation);
		chan_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
		if (adc_oneshot_config_channel(rt->unit, ch, &chan_cfg) != ESP_OK)
		{
			MINI_IGNORE_RESULT(adc_oneshot_del_unit(rt->unit));
			rt->unit = NULL;
			return MINI_ERR_IO;
		}
	}

	return MINI_OK;
}

mt_err_t hal_adc_deinit_all_adcx(hal_adc_device *pdev)
{
	struct esp_adc_runtime *rt = esp_adc_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	if (rt->unit != NULL)
	{
		MINI_IGNORE_RESULT(adc_oneshot_del_unit(rt->unit));
		rt->unit = NULL;
	}
	return MINI_OK;
}

mt_err_t hal_adc_deinit_adcx_channel(hal_adc_device *pdev, uint32_t channel_id)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(channel_id);
	return MINI_OK;
}

mt_err_t hal_adc_start(hal_adc_device *pdev)
{
	struct esp_adc_runtime *rt = esp_adc_rt_of(pdev);

	if ((rt == NULL) || (rt->unit == NULL))
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_adc_stop(hal_adc_device *pdev)
{
	MINI_UNUSED_PARAM(pdev);
	return MINI_OK;
}

mt_err_t hal_adc_read_value(hal_adc_device *pdev, uint32_t channel_num, uint16_t *out_val)
{
	struct esp_adc_runtime *rt  = esp_adc_rt_of(pdev);
	int			raw = 0;

	if ((rt == NULL) || (rt->unit == NULL) || (out_val == NULL))
		return MINI_ERR_INVAL;

	if (adc_oneshot_read(rt->unit, (adc_channel_t)channel_num, &raw) != ESP_OK)
		return MINI_ERR_IO;

	*out_val = (uint16_t)raw;
	return MINI_OK;
}

mt_err_t hal_adc_poll_for_conversion(hal_adc_device *pdev, uint32_t *out_status)
{
	if ((pdev == NULL) || (out_status == NULL))
		return MINI_ERR_INVAL;
	*out_status = 1U;
	return MINI_OK;
}

mt_err_t hal_adc_get_channel_count(hal_adc_device *pdev, uint32_t *count)
{
	struct esp_adc_runtime *rt = esp_adc_rt_of(pdev);

	if ((rt == NULL) || (count == NULL))
		return MINI_ERR_INVAL;
	*count = rt->channel_count;
	return MINI_OK;
}

mt_err_t hal_adc_get_channel_id(hal_adc_device *pdev, int index, uint32_t *channel_id)
{
	struct esp_adc_runtime *rt = esp_adc_rt_of(pdev);

	if ((rt == NULL) || (channel_id == NULL) || (index < 0) ||
	    ((uint32_t)index >= rt->channel_count))
		return MINI_ERR_INVAL;
	*channel_id = (uint32_t)rt->channels[index];
	return MINI_OK;
}

mt_err_t hal_adc_get_channel_sample_time(hal_adc_device *pdev, int index, uint32_t *sample_time)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (sample_time == NULL) ||
	    (pdev->host->channels == NULL))
		return MINI_ERR_INVAL;
	if ((index < 0) || ((uint32_t)index >= pdev->host->channel_count))
		return MINI_ERR_INVAL;
	*sample_time = pdev->host->channels[index].sample_time;
	return MINI_OK;
}

mt_err_t hal_adc_dma_start(hal_adc_device *pdev)
{
	MINI_UNUSED_PARAM(pdev);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_adc_dma_it_start(hal_adc_device *pdev)
{
	MINI_UNUSED_PARAM(pdev);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_adc_dma_it_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(out_val);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_adc_dma_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(out_val);
	return MINI_ERR_NOTSUPP;
}
