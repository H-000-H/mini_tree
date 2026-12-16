/**
 * @file hal_adc.c
 * @brief STM32F407ZGT6 ADC HAL 强实现 (100% LL_ADC / LL_DMA / LL_GPIO)
 *
 * 修复旧版 F407 移植中的关键 Bug:
 *   1. 修复全文件 12 处 `!pdev || !pdev->host->adc_handle` 漏判 `!pdev->host` 导致的空指针解引用崩溃。
 *   2. 修复 DMA 初始化漏开 DMA2 时钟、未校验 private_cfg、未等 Stream EN 清零与未清 5 个 DMA 标志的 Bug。
 *   3. 修复 hal_adc_dma_start / dma_it_start 在 Stream 可能仍使能时直接改 NDTR 的违例。
 *   4. 修复 hal_adc_deinit_all_adcx 引脚恢复时误写原 cfg.mode 而非 LL_GPIO_MODE_ANALOG 的问题。
 *   5. 修复 hal_adc_dma_read_value 未判空 / 越界的风险，并移除与 hal_adc.h 冲突的 DMA_BUFFER_SIZE 重复定义。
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

#include "f407_hal_common.h"
#include "stm32f4xx_ll_adc.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"

#define F407_ADC_INST_MAX 3U

static ADC_TypeDef *s_adc_fast_tbl[F407_ADC_INST_MAX];

static uint32_t adc_seq_len_from_count(uint32_t count)
{
	if (count <= 1U)
	{
		return LL_ADC_REG_SEQ_SCAN_DISABLE;
	}
	if (count > 16U)
	{
		count = 16U;
	}
	return ((count - 1U) << ADC_SQR1_L_Pos);
}

static mt_err_t adc_config_gpio_pin(const hal_adc_gpio_config *gpio)
{
	if (!gpio || !gpio->port || !gpio->pin)
	{
		return MINI_OK; /* 允许内部通道 (VREFINT/Temp/VBAT) 不配外部 GPIO */
	}

	LL_GPIO_InitTypeDef init;
	LL_GPIO_StructInit(&init);
	init.Pin	= gpio->pin;
	init.Mode	= gpio->mode ? gpio->mode : LL_GPIO_MODE_ANALOG;
	init.Pull	= gpio->pull;
	init.Speed	= gpio->speed;
	init.OutputType = gpio->output_type;
	if (init.Mode == LL_GPIO_MODE_ALTERNATE)
	{
		init.Alternate = gpio->af;
	}

	f407_gpio_clk_enable(gpio->port, gpio->clk_bus);
	return (LL_GPIO_Init((GPIO_TypeDef *)gpio->port, &init) == SUCCESS) ? MINI_OK
									    : MINI_ERR_INVAL;
}

static void adc_enable_periph_clk(uintptr_t adc_base, int32_t clk_bus)
{
	uint32_t bit = (uint32_t)clk_bus;
	if (bit == 0U)
	{
		switch (adc_base)
		{
		case ADC1_BASE:
			bit = LL_APB2_GRP1_PERIPH_ADC1;
			break;
		case ADC2_BASE:
			bit = LL_APB2_GRP1_PERIPH_ADC2;
			break;
		case ADC3_BASE:
			bit = LL_APB2_GRP1_PERIPH_ADC3;
			break;
		default:
			break;
		}
	}
	if (bit != 0U)
	{
		LL_APB2_GRP1_EnableClock(bit);
	}
}

static mt_err_t adc_dma_init_static(hal_adc_device *pdev)
{
	if (!pdev->host->dma_cfg.dma_handle || !pdev->host->private_cfg)
	{
		return MINI_ERR_INVAL;
	}

	ADC_TypeDef *adc    = (ADC_TypeDef *)pdev->host->adc_handle;
	DMA_TypeDef *dma    = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
	uint32_t     stream = pdev->host->dma_cfg.dma_stream;

	f407_dma_clk_enable(pdev->host->dma_cfg.dma_handle);
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);

	LL_DMA_InitTypeDef init;
	LL_DMA_StructInit(&init);
	uint32_t reg_mode = pdev->host->config.dma_reg_mode ? pdev->host->config.dma_reg_mode
							    : LL_ADC_DMA_REG_REGULAR_DATA;
	init.PeriphOrM2MSrcAddress = LL_ADC_DMA_GetRegAddr(adc, reg_mode);
	init.MemoryOrM2MDstAddress = (uint32_t)(uintptr_t)pdev->host->private_cfg->dma_raw_data_buf;
	init.Direction = pdev->host->dma_cfg.dma_direction ? pdev->host->dma_cfg.dma_direction
							   : LL_DMA_DIRECTION_PERIPH_TO_MEMORY;
	init.Mode      = pdev->host->dma_cfg.dma_mode;
	init.PeriphOrM2MSrcIncMode  = pdev->host->dma_cfg.dma_periph_inc;
	init.MemoryOrM2MDstIncMode  = pdev->host->dma_cfg.dma_mem_inc
					      ? pdev->host->dma_cfg.dma_mem_inc
					      : LL_DMA_MEMORY_INCREMENT;
	init.PeriphOrM2MSrcDataSize = pdev->host->dma_cfg.dma_periph_data_size
					      ? pdev->host->dma_cfg.dma_periph_data_size
					      : LL_DMA_PDATAALIGN_HALFWORD;
	init.MemoryOrM2MDstDataSize = pdev->host->dma_cfg.dma_memory_size
					      ? pdev->host->dma_cfg.dma_memory_size
					      : LL_DMA_MDATAALIGN_HALFWORD;
	init.NbData		    = DMA_BUFFER_SIZE;
	init.Channel		    = pdev->host->dma_cfg.dma_channel;
	init.Priority		    = pdev->host->dma_cfg.dma_priority;
	init.FIFOMode		    = pdev->host->dma_cfg.dma_fifo_mode;
	init.FIFOThreshold	    = pdev->host->dma_cfg.dma_fifo_threshold;
	init.MemBurst		    = pdev->host->dma_cfg.dma_mem_burst;
	init.PeriphBurst	    = pdev->host->dma_cfg.dma_periph_burst;

	LL_DMA_Init(dma, stream, &init);
	return MINI_OK;
}

/**
 * @brief 绑定 ADC 设备与平台配置/主机配置 (vfs_adc probe 最先调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、unique_cfg==NULL 或 host==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->host 与 pdev->unique。
 *        - 不应做: 不得在此操作 ADC 硬件寄存器或开启转换 (硬件初始化由紧随其后的 hal_adc_init 负责)。
 */
mt_err_t hal_adc_device_init(hal_adc_device *pdev, hal_adc_platform_unique_config *unique_cfg,
			     hal_adc_host_config *host)
{
	if (!pdev || !host)
	{
		return MINI_ERR_INVAL;
	}
	pdev->host   = host;
	pdev->unique = unique_cfg;
	return MINI_OK;
}

/**
 * @brief 解绑 ADC 设备 (vfs_adc remove/probe 失败回滚时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 置 pdev->host=NULL。
 *        - 不应做: 不得在未停止转换或 DMA 的情况下直接释放总线句柄。
 */
mt_err_t hal_adc_device_deinit(hal_adc_device *pdev)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host && pdev->host->adc_handle)
	{
		ADC_TypeDef *adc = (ADC_TypeDef *)pdev->host->adc_handle;
		if (LL_ADC_IsEnabled(adc) != 0U)
			LL_ADC_Disable(adc);
		if (pdev->host->dma_cfg.dma_enable != 0U && pdev->host->dma_cfg.dma_handle != 0U)
		{
			DMA_TypeDef *dma = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
			LL_DMA_DisableIT_TC(dma, pdev->host->dma_cfg.dma_stream);
			f407_dma_disable_wait(dma, pdev->host->dma_cfg.dma_stream);
			f407_dma_clear_all_flags(dma, pdev->host->dma_cfg.dma_stream);
		}
		MINI_IGNORE_RESULT(LL_ADC_DeInit(adc));
		if (pdev->host->dev_index < F407_ADC_INST_MAX)
			s_adc_fast_tbl[pdev->host->dev_index] = NULL;
	}
	pdev->host   = NULL;
	pdev->unique = NULL;
	return MINI_OK;
}

/**
 * @brief 初始化 ADC 硬件控制器与通道序列 (vfs_adc probe 阶段调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、pdev->host==NULL 或 host->adc_handle==0 返回 MINI_ERR_INVAL;
 *          开启 ADC 时钟、配置模拟引脚与分辨率/采样时间/扫描序列, 使能 ADC 外设 (如 ADEN)。
 *        - 不应做: 不得在 init 中直接启动转换 (转换由 open/start 触发)。
 */
mt_err_t hal_adc_init(hal_adc_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle || !pdev->host->channels)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->dev_index >= F407_ADC_INST_MAX)
	{
		return MINI_ERR_INVAL;
	}

	ADC_TypeDef *adc = (ADC_TypeDef *)pdev->host->adc_handle;
	adc_enable_periph_clk(pdev->host->adc_handle, pdev->host->config.adc_clk_bus);

	if (LL_ADC_IsEnabled(adc) != 0U)
	{
		LL_ADC_Disable(adc);
	}
	MINI_IGNORE_RESULT(LL_ADC_DeInit(adc));

	LL_ADC_InitTypeDef adc_init;
	LL_ADC_StructInit(&adc_init);
	adc_init.DataAlignment	    = (uint32_t)pdev->host->config.align;
	adc_init.Resolution	    = (uint32_t)pdev->host->config.resolution;
	adc_init.SequencersScanMode = (uint32_t)pdev->host->config.sequencer_mode;
	if (LL_ADC_Init(adc, &adc_init) != SUCCESS)
	{
		return MINI_ERR_IO;
	}

	uint32_t convert_count = (pdev->host->config.channel_num > 0)
					 ? (uint32_t)pdev->host->config.channel_num
					 : 1U;
	if (convert_count > HAL_ADC_MAX_CHANNELS)
	{
		convert_count = HAL_ADC_MAX_CHANNELS;
	}

	LL_ADC_REG_InitTypeDef reg_init;
	LL_ADC_REG_StructInit(&reg_init);
	reg_init.TriggerSource	  = (uint32_t)pdev->host->config.trigger_src;
	reg_init.ContinuousMode	  = (uint32_t)pdev->host->config.continuous_mode;
	reg_init.DMATransfer	  = (uint32_t)pdev->host->config.dma_mode;
	reg_init.SequencerLength  = pdev->host->config.SequencerLength
					    ? (uint32_t)pdev->host->config.SequencerLength
					    : adc_seq_len_from_count(convert_count);
	reg_init.SequencerDiscont = (uint32_t)pdev->host->config.SequencerDiscont;
	if (LL_ADC_REG_Init(adc, &reg_init) != SUCCESS)
	{
		return MINI_ERR_IO;
	}

	LL_ADC_REG_SetFlagEndOfConversion(adc, (uint32_t)pdev->host->config.EOC_flag);

	if (pdev->host->multi_cfg != NULL)
	{
		LL_ADC_CommonInitTypeDef common_init;
		LL_ADC_CommonStructInit(&common_init);
		common_init.CommonClock		  = pdev->host->multi_cfg->common_clock;
		common_init.MultiDMATransfer	  = pdev->host->multi_cfg->multi_dma;
		common_init.Multimode		  = pdev->host->multi_cfg->multimode;
		common_init.MultiTwoSamplingDelay = pdev->host->multi_cfg->sampling_delay;
		MINI_IGNORE_RESULT(LL_ADC_CommonInit(__LL_ADC_COMMON_INSTANCE(adc), &common_init));
	}

	for (uint32_t i = 0U; i < convert_count; i++)
	{
		LL_ADC_REG_SetSequencerRanks(adc, pdev->host->channels[i].rank,
					     pdev->host->channels[i].channel_id);
		LL_ADC_SetChannelSamplingTime(adc, pdev->host->channels[i].channel_id,
					      pdev->host->channels[i].sample_time);
	}

	mt_err_t ret = adc_config_gpio_pin(&pdev->host->gpio_cfg);
	if (ret != MINI_OK)
	{
		return ret;
	}

	if (pdev->host->config.internal_ch_enable != 0)
	{
		LL_ADC_SetCommonPathInternalCh(__LL_ADC_COMMON_INSTANCE(adc),
					       pdev->host->config.internal_ch_select);
	}

	s_adc_fast_tbl[pdev->host->dev_index] = adc;
	pdev->host->channel_count	      = convert_count;

	if (pdev->host->dma_cfg.dma_enable != 0U)
	{
		ret = adc_dma_init_static(pdev);
		if (ret != MINI_OK)
		{
			return ret;
		}
	}

	/* 契约: init 不提前启动转换 */
	return MINI_OK;
}

/**
 * @brief 关闭整个 ADC 控制器 (末次 close 与 remove 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止进行中的转换并关闭 ADC 使能位 (如清 ADEN)。
 *        - 不应做: 不得清空 pdev->host 指针 (close 后若再次 open 仍需使用原绑定)。
 */
mt_err_t hal_adc_deinit_all_adcx(hal_adc_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->dev_index >= F407_ADC_INST_MAX)
	{
		return MINI_ERR_INVAL;
	}

	ADC_TypeDef *adc = (ADC_TypeDef *)pdev->host->adc_handle;
	if (LL_ADC_IsEnabled(adc) != 0U)
	{
		LL_ADC_Disable(adc);
	}
	MINI_IGNORE_RESULT(LL_ADC_DeInit(adc));

	if (pdev->host->dma_cfg.dma_enable != 0U && pdev->host->dma_cfg.dma_handle != 0U)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
		LL_DMA_DisableIT_TC(dma, pdev->host->dma_cfg.dma_stream);
		f407_dma_disable_wait(dma, pdev->host->dma_cfg.dma_stream);
		f407_dma_clear_all_flags(dma, pdev->host->dma_cfg.dma_stream);
	}

	if (LL_ADC_DeInit(adc) != SUCCESS)
	{
		return MINI_ERR_IO;
	}

	if (pdev->host->config.adc_clk_bus != 0)
	{
		LL_APB2_GRP1_DisableClock((uint32_t)pdev->host->config.adc_clk_bus);
	}

	if (pdev->host->gpio_cfg.port != 0U && pdev->host->gpio_cfg.pin != 0U)
	{
		GPIO_TypeDef *port = (GPIO_TypeDef *)pdev->host->gpio_cfg.port;
		LL_GPIO_SetPinMode(port, pdev->host->gpio_cfg.pin, LL_GPIO_MODE_ANALOG);
		LL_GPIO_SetPinPull(port, pdev->host->gpio_cfg.pin, LL_GPIO_PULL_NO);
	}

	s_adc_fast_tbl[pdev->host->dev_index] = NULL;
	pdev->host->channel_count	      = 0U;
	/* 契约: 不清 pdev->host 指针与 config 配置快照 */
	return MINI_OK;
}

/**
 * @brief 移除并反初始化单个 ADC 通道
 * @note  平台内部约定:
 *        - 应做: 从通道配置表移除目标通道、递减通道计数, 并同步更新硬件扫描序列长度寄存器 (如 SQR1)。
 *        - 不应做: 不得在移除单通道时关闭整个 ADC 控制器或破坏剩余通道的顺序。
 */
mt_err_t hal_adc_deinit_adcx_channel(hal_adc_device *pdev, uint32_t channel_id)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle || !pdev->host->channels)
	{
		return MINI_ERR_INVAL;
	}

	ADC_TypeDef *adc	   = (ADC_TypeDef *)pdev->host->adc_handle;
	uint32_t     current_count = pdev->host->channel_count;
	if (current_count == 0U)
	{
		return MINI_ERR_INVAL;
	}

	int target = -1;
	for (uint32_t i = 0U; i < current_count; i++)
	{
		if (pdev->host->channels[i].channel_id == channel_id)
		{
			target = (int)i;
			break;
		}
	}
	if (target < 0)
	{
		return MINI_ERR_INVAL;
	}

	if (current_count == 1U)
	{
		pdev->host->channel_count      = 0U;
		pdev->host->config.channel_num = 0;
		if (LL_ADC_IsEnabled(adc) != 0U)
		{
			LL_ADC_Disable(adc);
		}
		return MINI_OK;
	}

	uint32_t was_enabled = LL_ADC_IsEnabled(adc);
	if (was_enabled != 0U)
	{
		LL_ADC_Disable(adc);
	}

	for (uint32_t i = (uint32_t)target; i < (current_count - 1U); i++)
	{
		pdev->host->channels[i].channel_id  = pdev->host->channels[i + 1U].channel_id;
		pdev->host->channels[i].sample_time = pdev->host->channels[i + 1U].sample_time;
	}

	LL_ADC_REG_SetSequencerRanks(adc, pdev->host->channels[current_count - 1U].rank,
				     LL_ADC_CHANNEL_0);
	pdev->host->channel_count--;
	pdev->host->config.channel_num = (int32_t)pdev->host->channel_count;

	LL_ADC_REG_SetSequencerLength(adc, adc_seq_len_from_count(pdev->host->channel_count));
	for (uint32_t i = 0U; i < pdev->host->channel_count; i++)
	{
		LL_ADC_REG_SetSequencerRanks(adc, pdev->host->channels[i].rank,
					     pdev->host->channels[i].channel_id);
		LL_ADC_SetChannelSamplingTime(adc, pdev->host->channels[i].channel_id,
					      pdev->host->channels[i].sample_time);
	}

	if (was_enabled != 0U)
	{
		LL_ADC_Enable(adc);
	}
	return MINI_OK;
}

/**
 * @brief 启动 ADC 转换 (轮询/单次/连续模式)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 置位启动转换 (如 ADSTART)。
 *        - 不应做: 不得在 start 内部死等转换结束 (等待由 poll_for_conversion 负责)。
 */
mt_err_t hal_adc_start(hal_adc_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle)
	{
		return MINI_ERR_INVAL;
	}

	ADC_TypeDef *adc = (ADC_TypeDef *)pdev->host->adc_handle;
	if (LL_ADC_IsEnabled(adc) == 0U)
	{
		LL_ADC_Enable(adc);
		/* STM32F4 ADC 稳定延时 tSTAB (~3us) */
		volatile uint32_t delay = 3U * (SystemCoreClock / 1000000U);
		while (delay-- > 0U)
		{
			__NOP();
		}
	}
	return MINI_OK;
}

/**
 * @brief 停止 ADC 转换
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止当前转换序列。
 *        - 不应做: 不得销毁通道序列配置或解绑 host。
 */
mt_err_t hal_adc_stop(hal_adc_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle)
	{
		return MINI_ERR_INVAL;
	}

	ADC_TypeDef *adc = (ADC_TypeDef *)pdev->host->adc_handle;
	if (LL_ADC_IsEnabled(adc) != 0U)
	{
		LL_ADC_Disable(adc);
	}
	MINI_IGNORE_RESULT(LL_ADC_DeInit(adc));
	if (pdev->host->dma_cfg.dma_enable != 0U && pdev->host->dma_cfg.dma_handle != 0U)
	{
		DMA_TypeDef *dma = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
		f407_dma_disable_wait(dma, pdev->host->dma_cfg.dma_stream);
	}
	return MINI_OK;
}

/**
 * @brief 读取指定通道序号的转换结果
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、out_val==NULL 或 channel_num 超出当前通道数返回 MINI_ERR_INVAL; 回传转换码值。
 *        - 不应做: 不得越界访问通道数组或返回未对齐的垃圾数据。
 */
mt_err_t hal_adc_read_value(hal_adc_device *pdev, uint32_t channel_num, uint16_t *out_val)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle || !out_val)
	{
		return MINI_ERR_INVAL;
	}

	ADC_TypeDef *adc = (ADC_TypeDef *)pdev->host->adc_handle;
	if (pdev->host->channel_count > 1U ||
	    (pdev->host->config.sw_trigger != 0U &&
	     (uint32_t)pdev->host->config.trigger_src != pdev->host->config.sw_trigger))
	{
		return MINI_ERR_NOTSUPP;
	}

	if (LL_ADC_IsEnabled(adc) == 0U)
	{
		return MINI_ERR_NODEV;
	}

	/* 若调用方显式指定单通道且与当前 Rank1 不同，切换 Rank1 通道 */
	if (channel_num != 0U && pdev->host->channels != NULL &&
	    pdev->host->channels[0].channel_id != channel_num)
	{
		LL_ADC_REG_SetSequencerRanks(adc, LL_ADC_REG_RANK_1, channel_num);
	}

	LL_ADC_ClearFlag_EOCS(adc);
	LL_ADC_REG_StartConversionSWStart(adc);

	uint32_t guard = 0x00100000U;
	while (LL_ADC_IsActiveFlag_EOCS(adc) == 0U)
	{
		if (--guard == 0U)
		{
			return MINI_ERR_TIMEOUT;
		}
	}

	*out_val = (uint16_t)LL_ADC_REG_ReadConversionData32(adc);
	return MINI_OK;
}

/**
 * @brief 轮询等待转换完成并回传状态
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 out_status==NULL 返回 MINI_ERR_INVAL; 转换就绪后将非零状态写入 *out_status。
 *        - 不应做: 不得在未就绪时返回 *out_status=0 却上报误导性的错误状态。
 */
mt_err_t hal_adc_poll_for_conversion(hal_adc_device *pdev, uint32_t *out_status)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle || !out_status)
	{
		return MINI_ERR_INVAL;
	}
	*out_status = LL_ADC_IsActiveFlag_EOCS((ADC_TypeDef *)pdev->host->adc_handle);
	return MINI_OK;
}

/**
 * @brief 获取当前有效通道数量
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 count==NULL 返回 MINI_ERR_INVAL; 回传当前活跃通道数。
 *        - 不应做: 不得修改硬件寄存器或通道配置。
 */
mt_err_t hal_adc_get_channel_count(hal_adc_device *pdev, uint32_t *count)
{
	if (!pdev || !pdev->host || !count)
	{
		return MINI_ERR_INVAL;
	}
	*count = pdev->host->channel_count;
	return MINI_OK;
}

/**
 * @brief 获取指定序号的通道 ID
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、channel_id==NULL、index<0 或 index>=channel_count 返回 MINI_ERR_INVAL; 回传对应通道 ID。
 *        - 不应做: 不得跳过负数与上界检查。
 */
mt_err_t hal_adc_get_channel_id(hal_adc_device *pdev, int index, uint32_t *channel_id)
{
	if (!pdev || !pdev->host || !pdev->host->channels || !channel_id || index < 0 ||
	    (uint32_t)index >= pdev->host->channel_count)
	{
		return MINI_ERR_INVAL;
	}
	*channel_id = pdev->host->channels[index].channel_id;
	return MINI_OK;
}

/**
 * @brief 获取指定序号的采样时间配置
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、sample_time==NULL、index<0 或 index>=channel_count 返回 MINI_ERR_INVAL; 回传采样时间宏值。
 *        - 不应做: 不得跳过负数与上界检查。
 */
mt_err_t hal_adc_get_channel_sample_time(hal_adc_device *pdev, int index, uint32_t *sample_time)
{
	if (!pdev || !pdev->host || !pdev->host->channels || !sample_time || index < 0 ||
	    (uint32_t)index >= pdev->host->channel_count)
	{
		return MINI_ERR_INVAL;
	}
	*sample_time = pdev->host->channels[index].sample_time;
	return MINI_OK;
}

/**
 * @brief 启动 ADC DMA 转换
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 时启动传输; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 未实现时不得返回 MINI_OK 假成功。
 */
mt_err_t hal_adc_dma_start(hal_adc_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->dma_cfg.dma_enable == 0U || !pdev->host->dma_cfg.dma_handle ||
	    !pdev->host->private_cfg)
	{
		return MINI_ERR_NOTSUPP;
	}

	ADC_TypeDef *adc    = (ADC_TypeDef *)pdev->host->adc_handle;
	DMA_TypeDef *dma    = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
	uint32_t     stream = pdev->host->dma_cfg.dma_stream;

	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	LL_DMA_SetDataLength(dma, stream, DMA_BUFFER_SIZE);
	LL_DMA_EnableStream(dma, stream);

	LL_ADC_REG_SetDMATransfer(adc, (uint32_t)pdev->host->config.dma_mode);
	return hal_adc_start(pdev);
}

/**
 * @brief 启动带中断的 ADC DMA 转换
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 中断时启动传输; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 未实现时不得返回 MINI_OK 假成功。
 */
mt_err_t hal_adc_dma_it_start(hal_adc_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->dma_cfg.dma_enable == 0U || !pdev->host->dma_cfg.dma_handle ||
	    !pdev->host->private_cfg)
	{
		return MINI_ERR_NOTSUPP;
	}

	ADC_TypeDef *adc    = (ADC_TypeDef *)pdev->host->adc_handle;
	DMA_TypeDef *dma    = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
	uint32_t     stream = pdev->host->dma_cfg.dma_stream;

	pdev->host->private_cfg->dma_it_enable = true;
	fifo_init(&pdev->host->private_cfg->dma_buffer_handle,
		  pdev->host->private_cfg->dma_data_buf, DMA_BUFFER_SIZE);

	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);
	LL_DMA_SetDataLength(dma, stream, DMA_BUFFER_SIZE);
	LL_DMA_EnableIT_TC(dma, stream);
	LL_DMA_EnableStream(dma, stream);

	LL_ADC_REG_SetDMATransfer(adc, (uint32_t)pdev->host->config.dma_mode);
	return hal_adc_start(pdev);
}

/**
 * @brief 读取 DMA 模式的 ADC 值
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 模式时读取结果; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时写入未初始化数据。
 */
mt_err_t hal_adc_dma_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	if (!pdev || !pdev->host || !out_val || pdev->host->dev_index >= F407_ADC_INST_MAX)
	{
		return MINI_ERR_INVAL;
	}
	ADC_TypeDef *adc = s_adc_fast_tbl[pdev->host->dev_index];
	if (!adc)
	{
		return MINI_ERR_NODEV;
	}
	*out_val = (uint16_t)adc->DR;
	return MINI_OK;
}

/**
 * @brief 读取 DMA 中断模式的 ADC 值
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 中断模式时读取结果; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时写入未初始化数据。
 */
mt_err_t hal_adc_dma_it_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	if (!pdev || !pdev->host || !pdev->host->adc_handle || !pdev->host->private_cfg || !out_val)
	{
		return MINI_ERR_INVAL;
	}

	fifo_data_type tmp = 0;
	if (fifo_read_data(&pdev->host->private_cfg->dma_buffer_handle, &tmp))
	{
		*out_val = (uint16_t)tmp;
		return MINI_OK;
	}
	return MINI_ERR_AGAIN;
}
