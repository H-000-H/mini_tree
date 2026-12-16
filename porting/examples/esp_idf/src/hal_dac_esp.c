/**
 * @file hal_dac_esp.c
 * @brief ESP 全系列 DAC HAL (基于 ESP-IDF driver/dac_oneshot.h 官方库函数)
 * @note  ESP32 移植要点:
 *        - 支持双路 8-bit 电压 DAC (DAC_CHAN_0 = GPIO25, DAC_CHAN_1 = GPIO26)
 *        - hal_dac_set_value() 委托 dac_oneshot_output_voltage(), 值域 0..255 (超限钳位)
 *        - DMA 波形缓冲接口返回 MINI_ERR_NOTSUPP (oneshot 后端)
 *
 * +---------------------------------------------------------------------------------------------------------+
 * | VFS (vfs-dac.c) DTS -> HAL 字段映射                                                                     |
 * +------+----------------------------------------+---------------------------------------------------------+
 * | 级别 | DTS 属性                               | HAL 配置字段                                            |
 * +------+----------------------------------------+---------------------------------------------------------+
 * | 必选 | dac-base / channel                     | host->dac_handle / config.channel                       |
 * | 必选 | trigger-src / data-align / output-buf  | config.{trigger_source,data_align,output_buf}           |
 * | 可选 | dac-clk-periph / gpio-pin[8]           | config.dac_clk_periph / host->gpio_cfg.*                |
 * | 可选 | dma-cfg[16]                            | host->dma_cfg.*                                         |
 * +------+----------------------------------------+---------------------------------------------------------+
 */

#include "hal_dac.h"

#include "compiler_compat.h"
#include "soc/soc_caps.h"
#include "status.h"

#if SOC_DAC_SUPPORTED
#include "driver/dac_oneshot.h"

#define ESP_DAC_MAX_CHANNELS 2

struct esp_dac_runtime
{
	int		     used;
	dac_oneshot_handle_t handle;
	dac_channel_t	     chan_id;
	uint32_t	     last_value;
	bool		     started;
};

static struct esp_dac_runtime s_dac_rt[ESP_DAC_MAX_CHANNELS];

static struct esp_dac_runtime *esp_dac_rt_of(const hal_dac_device *pdev)
{
	if ((pdev == NULL) || (pdev->unique == NULL))
		return NULL;
	return (struct esp_dac_runtime *)pdev->unique->private_cfg;
}

mt_err_t hal_dac_device_init(hal_dac_device *pdev, hal_dac_host_config *host_cfg,
			     hal_dac_platform_unique_config *unique_cfg)
{
	if ((pdev == NULL) || (host_cfg == NULL) || (unique_cfg == NULL))
		return MINI_ERR_INVAL;

	/* 防止重复 init 泄漏已占用的 s_dac_rt 槽位与 dac_oneshot_handle_t */
	for (int i = 0; i < ESP_DAC_MAX_CHANNELS; i++)
	{
		if (s_dac_rt[i].used && (unique_cfg->private_cfg == (uintptr_t)&s_dac_rt[i]))
		{
			if (s_dac_rt[i].handle != NULL)
				MINI_IGNORE_RESULT(dac_oneshot_del_channel(s_dac_rt[i].handle));
			MINI_IGNORE_RESULT(mini_mem_set(&s_dac_rt[i], 0, sizeof(s_dac_rt[i])));
			unique_cfg->private_cfg = 0U;
			break;
		}
	}

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->host   = host_cfg;
	pdev->unique = unique_cfg;

	for (int i = 0; i < ESP_DAC_MAX_CHANNELS; i++)
	{
		if (!s_dac_rt[i].used)
		{
			MINI_IGNORE_RESULT(mini_mem_set(&s_dac_rt[i], 0, sizeof(s_dac_rt[i])));
			s_dac_rt[i].used	= 1;
			unique_cfg->private_cfg = (uintptr_t)&s_dac_rt[i];
			return MINI_OK;
		}
	}
	return MINI_ERR_NOMEM;
}

mt_err_t hal_dac_close(hal_dac_device *pdev)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);

	if (rt != NULL)
	{
		if (rt->handle != NULL)
			MINI_IGNORE_RESULT(dac_oneshot_del_channel(rt->handle));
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

mt_err_t hal_dac_init(hal_dac_device *pdev)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);
	dac_oneshot_config_t	cfg;

	if ((pdev == NULL) || (pdev->host == NULL) || (rt == NULL))
		return MINI_ERR_INVAL;

	if (rt->handle != NULL)
	{
		MINI_IGNORE_RESULT(dac_oneshot_del_channel(rt->handle));
		rt->handle = NULL;
	}

	rt->chan_id = (pdev->host->config.channel == 1U) ? DAC_CHAN_1 : DAC_CHAN_0;
	MINI_IGNORE_RESULT(mini_mem_set(&cfg, 0, sizeof(cfg)));
	cfg.chan_id = rt->chan_id;

	if (dac_oneshot_new_channel(&cfg, &rt->handle) != ESP_OK)
	{
		rt->handle = NULL;
		return MINI_ERR_IO;
	}
	rt->last_value = 0U;
	rt->started    = false;
	return MINI_OK;
}

mt_err_t hal_dac_start(hal_dac_device *pdev)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);

	if ((rt == NULL) || (rt->handle == NULL))
		return MINI_ERR_INVAL;
	rt->started = true;
	return MINI_OK;
}

mt_err_t hal_dac_dma_pause(hal_dac_device *pdev)
{
	MINI_UNUSED_PARAM(pdev);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_dac_base_pause(hal_dac_device *pdev)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	rt->started = false;
	return MINI_OK;
}

mt_err_t hal_dac_pause(hal_dac_device *pdev)
{
	return hal_dac_base_pause(pdev);
}

mt_err_t hal_dac_resume(hal_dac_device *pdev)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);

	if ((rt == NULL) || (rt->handle == NULL))
		return MINI_ERR_INVAL;
	rt->started = true;
	return MINI_OK;
}

mt_err_t hal_dac_set_value(hal_dac_device *pdev, uint32_t value)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);
	uint8_t			v;

	if ((rt == NULL) || (rt->handle == NULL))
		return MINI_ERR_INVAL;

	v = (value > 255U) ? 255U : (uint8_t)value;
	if (dac_oneshot_output_voltage(rt->handle, v) != ESP_OK)
		return MINI_ERR_IO;
	rt->last_value = (uint32_t)v;
	return MINI_OK;
}

mt_err_t hal_dac_get_value(hal_dac_device *pdev, uint32_t *value)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);

	if ((rt == NULL) || (value == NULL))
		return MINI_ERR_INVAL;
	*value = rt->last_value;
	return MINI_OK;
}

mt_err_t hal_dac_get_dma_progress(hal_dac_device *pdev, uint32_t *remaining)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(remaining);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_dac_write_dma_buffer(hal_dac_device *pdev, const uint16_t *data, uint32_t len)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(data);
	MINI_UNUSED_PARAM(len);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_dac_stop_dma(hal_dac_device *pdev)
{
	MINI_UNUSED_PARAM(pdev);
	return MINI_ERR_NOTSUPP;
}

mt_err_t hal_dac_base_stop(hal_dac_device *pdev)
{
	struct esp_dac_runtime *rt = esp_dac_rt_of(pdev);

	if (rt == NULL)
		return MINI_ERR_INVAL;
	rt->started = false;
	return MINI_OK;
}

mt_err_t hal_dac_force_stop(hal_dac_device *pdev)
{
	return hal_dac_close(pdev);
}

#else /* !SOC_DAC_SUPPORTED */

mt_err_t hal_dac_device_init(hal_dac_device *pdev, hal_dac_host_config *host_cfg,
			     hal_dac_platform_unique_config *unique_cfg)
{
	MINI_UNUSED_PARAM(pdev);
	MINI_UNUSED_PARAM(host_cfg);
	MINI_UNUSED_PARAM(unique_cfg);
	return MINI_ERR_NOTSUPP;
}
mt_err_t hal_dac_close(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_init(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_start(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_dma_pause(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_base_pause(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_pause(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_resume(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_set_value(hal_dac_device *p, uint32_t v) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(v); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_get_value(hal_dac_device *p, uint32_t *v) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(v); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_get_dma_progress(hal_dac_device *p, uint32_t *r) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(r); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_write_dma_buffer(hal_dac_device *p, const uint16_t *d, uint32_t l) { MINI_UNUSED_PARAM(p); MINI_UNUSED_PARAM(d); MINI_UNUSED_PARAM(l); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_stop_dma(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_base_stop(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }
mt_err_t hal_dac_force_stop(hal_dac_device *p) { MINI_UNUSED_PARAM(p); return MINI_ERR_NOTSUPP; }

#endif /* SOC_DAC_SUPPORTED */
