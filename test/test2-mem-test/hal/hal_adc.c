/**
 * @file hal_adc.c
 * @brief STM32F103C8T6 ADC HAL (纯 LL 实现: stm32f1xx_ll_adc.h / ll_dma.h / ll_gpio.h)
 * @note  ADC1 / ADC2 挂载 APB2; 上电初始化含硬件自校准 (有界超时);
 *        通道号/序列次序同时兼容裸编号 (0..17 / 1..16) 与 LL_ADC_CHANNEL_* / LL_ADC_REG_RANK_* 宏。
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

#include "f103_hal_common.h"
#include "mini_time.h"
#include "status.h"
#include "stm32f1xx_ll_adc.h"
#include "stm32f1xx_ll_rcc.h"

#define ADC_CAL_TIMEOUT_MS 50U
#define ADC_EOC_TIMEOUT_MS 50U

static uint32_t adc_to_ll_channel(uint32_t ch)
{
	static const uint32_t tbl[18] = {
		LL_ADC_CHANNEL_0,  LL_ADC_CHANNEL_1,  LL_ADC_CHANNEL_2,	 LL_ADC_CHANNEL_3,
		LL_ADC_CHANNEL_4,  LL_ADC_CHANNEL_5,  LL_ADC_CHANNEL_6,	 LL_ADC_CHANNEL_7,
		LL_ADC_CHANNEL_8,  LL_ADC_CHANNEL_9,  LL_ADC_CHANNEL_10, LL_ADC_CHANNEL_11,
		LL_ADC_CHANNEL_12, LL_ADC_CHANNEL_13, LL_ADC_CHANNEL_14, LL_ADC_CHANNEL_15,
		LL_ADC_CHANNEL_16, LL_ADC_CHANNEL_17,
	};

	if (ch < 18U)
		return tbl[ch];
	return ch;
}

static uint32_t adc_to_ll_rank(uint32_t rank)
{
	static const uint32_t tbl[16] = {
		LL_ADC_REG_RANK_1,  LL_ADC_REG_RANK_2,	LL_ADC_REG_RANK_3,  LL_ADC_REG_RANK_4,
		LL_ADC_REG_RANK_5,  LL_ADC_REG_RANK_6,	LL_ADC_REG_RANK_7,  LL_ADC_REG_RANK_8,
		LL_ADC_REG_RANK_9,  LL_ADC_REG_RANK_10, LL_ADC_REG_RANK_11, LL_ADC_REG_RANK_12,
		LL_ADC_REG_RANK_13, LL_ADC_REG_RANK_14, LL_ADC_REG_RANK_15, LL_ADC_REG_RANK_16,
	};

	if ((rank >= 1U) && (rank <= 16U))
		return tbl[rank - 1U];
	return rank;
}

static uint32_t adc_to_ll_seq_len(uint32_t count)
{
	static const uint32_t tbl[16] = {
		LL_ADC_REG_SEQ_SCAN_DISABLE,	    LL_ADC_REG_SEQ_SCAN_ENABLE_2RANKS,
		LL_ADC_REG_SEQ_SCAN_ENABLE_3RANKS,  LL_ADC_REG_SEQ_SCAN_ENABLE_4RANKS,
		LL_ADC_REG_SEQ_SCAN_ENABLE_5RANKS,  LL_ADC_REG_SEQ_SCAN_ENABLE_6RANKS,
		LL_ADC_REG_SEQ_SCAN_ENABLE_7RANKS,  LL_ADC_REG_SEQ_SCAN_ENABLE_8RANKS,
		LL_ADC_REG_SEQ_SCAN_ENABLE_9RANKS,  LL_ADC_REG_SEQ_SCAN_ENABLE_10RANKS,
		LL_ADC_REG_SEQ_SCAN_ENABLE_11RANKS, LL_ADC_REG_SEQ_SCAN_ENABLE_12RANKS,
		LL_ADC_REG_SEQ_SCAN_ENABLE_13RANKS, LL_ADC_REG_SEQ_SCAN_ENABLE_14RANKS,
		LL_ADC_REG_SEQ_SCAN_ENABLE_15RANKS, LL_ADC_REG_SEQ_SCAN_ENABLE_16RANKS,
	};

	if ((count >= 1U) && (count <= 16U))
		return tbl[count - 1U];
	return LL_ADC_REG_SEQ_SCAN_DISABLE;
}

static void adc_clk_enable(uintptr_t adc_base, int32_t clk_bus)
{
	if (clk_bus != 0)
	{
		LL_APB2_GRP1_EnableClock((uint32_t)clk_bus);
		return;
	}
	if (adc_base == ADC1_BASE)
		LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_ADC1);
	else if (adc_base == ADC2_BASE)
		LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_ADC2);
}

static mt_err_t adc_calibrate(ADC_TypeDef *adc)
{
	uint32_t start = mini_time_ms();

	/* F1 上电稳定后再启动校准 (STM32F1 RM 要求 tSTAB >= 1 us) */
	mini_delay_us(5U);
	LL_ADC_StartCalibration(adc);
	while (LL_ADC_IsCalibrationOnGoing(adc) != 0U)
	{
		if ((uint32_t)(mini_time_ms() - start) >= ADC_CAL_TIMEOUT_MS)
			return MINI_ERR_TIMEOUT;
	}
	return MINI_OK;
}

/**
 * @brief 绑定 ADC 设备与平台配置/主机配置 (vfs_adc probe 最先调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、unique_cfg==NULL 或 host==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->host 与 pdev->unique。
 *        - 不应做: 不得在此操作 ADC 硬件寄存器或开启转换 (硬件初始化由紧随其后的 hal_adc_init 负责)。
 */
static void adc_stop_dma_if_cfg(const hal_adc_host_config *host)
{
	if ((host != NULL) && (host->dma_cfg.dma_enable != 0U) && (host->dma_cfg.dma_handle != 0U))
	{
		uint32_t ch = f103_dma1_resolve_channel(
			(host->dma_cfg.dma_channel != 0U) ? host->dma_cfg.dma_channel
							  : host->dma_cfg.dma_stream);
		if (ch != 0U)
		{
			LL_DMA_DisableIT_TC(DMA1, ch);
			LL_DMA_DisableChannel(DMA1, ch);
			f103_dma1_clear_flags(ch);
		}
	}
}

mt_err_t hal_adc_device_init(hal_adc_device *pdev, hal_adc_platform_unique_config *unique_cfg,
			     hal_adc_host_config *host)
{
	if ((pdev == NULL) || (host == NULL))
		return MINI_ERR_INVAL;

	if ((pdev->host != NULL) && (pdev->host->adc_handle != 0U))
		adc_stop_dma_if_cfg(pdev->host);

	pdev->host   = host;
	pdev->unique = unique_cfg;
	if (host->private_cfg != NULL)
	{
		(void)fifo_init(&host->private_cfg->dma_buffer_handle,
				host->private_cfg->dma_data_buf, DMA_BUFFER_SIZE);
		host->private_cfg->dma_it_enable = (host->dma_cfg.dma_it_enable != 0U);
	}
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
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (pdev->host != NULL)
	{
		adc_stop_dma_if_cfg(pdev->host);
		if (pdev->host->adc_handle != 0U)
		{
			ADC_TypeDef *adc = (ADC_TypeDef *)pdev->host->adc_handle;
			LL_ADC_REG_SetDMATransfer(adc, LL_ADC_REG_DMA_TRANSFER_NONE);
			LL_ADC_Disable(adc);
			(void)LL_ADC_DeInit(adc);
		}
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
	hal_adc_host_config	*host;
	ADC_TypeDef		*adc;
	LL_ADC_InitTypeDef	 adc_init;
	LL_ADC_REG_InitTypeDef	 reg_init;
	LL_ADC_CommonInitTypeDef com_init;
	uint32_t		 ch_cnt;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U))
		return MINI_ERR_INVAL;

	host = pdev->host;
	adc  = (ADC_TypeDef *)host->adc_handle;

	adc_clk_enable(host->adc_handle, host->config.adc_clk_bus);
	if ((host->multi_cfg != NULL) && (host->multi_cfg->common_clock != 0U))
		LL_RCC_SetADCClockSource(host->multi_cfg->common_clock);

	if ((host->gpio_cfg.port != 0U) && (host->gpio_cfg.pin != 0U))
	{
		f103_gpio_enable_clk(host->gpio_cfg.port, host->gpio_cfg.clk_bus);
		LL_GPIO_SetPinMode((GPIO_TypeDef *)host->gpio_cfg.port,
				   f103_gpio_to_ll_pin((uint32_t)host->gpio_cfg.pin),
				   LL_GPIO_MODE_ANALOG);
	}

	ch_cnt = (host->channel_count > 0U) ? host->channel_count : 1U;
	(void)LL_ADC_DeInit(adc);

	LL_ADC_StructInit(&adc_init);
	adc_init.DataAlignment =
		(host->config.align != 0) ? LL_ADC_DATA_ALIGN_LEFT : LL_ADC_DATA_ALIGN_RIGHT;
	adc_init.SequencersScanMode = ((host->config.sequencer_mode != 0) || (ch_cnt > 1U))
					      ? LL_ADC_SEQ_SCAN_ENABLE
					      : LL_ADC_SEQ_SCAN_DISABLE;
	(void)LL_ADC_Init(adc, &adc_init);

	LL_ADC_CommonStructInit(&com_init);
	com_init.Multimode =
		(host->multi_cfg != NULL) ? host->multi_cfg->multimode : LL_ADC_MULTI_INDEPENDENT;
	(void)LL_ADC_CommonInit(__LL_ADC_COMMON_INSTANCE(adc), &com_init);

	LL_ADC_REG_StructInit(&reg_init);
	reg_init.TriggerSource	  = (host->config.trigger_src != 0)
					    ? (uint32_t)host->config.trigger_src
					    : LL_ADC_REG_TRIG_SOFTWARE;
	reg_init.SequencerLength  = adc_to_ll_seq_len(ch_cnt);
	reg_init.SequencerDiscont = (host->config.SequencerDiscont != 0)
					    ? (uint32_t)host->config.SequencerDiscont
					    : LL_ADC_REG_SEQ_DISCONT_DISABLE;
	reg_init.ContinuousMode	  = (host->config.continuous_mode != 0) ? LL_ADC_REG_CONV_CONTINUOUS
									: LL_ADC_REG_CONV_SINGLE;
	reg_init.DMATransfer	  = (host->config.dma_mode != 0) ? LL_ADC_REG_DMA_TRANSFER_UNLIMITED
								 : LL_ADC_REG_DMA_TRANSFER_NONE;
	(void)LL_ADC_REG_Init(adc, &reg_init);

	if ((host->channels != NULL) && (host->channel_count > 0U))
	{
		for (uint32_t i = 0U; i < host->channel_count; i++)
		{
			const hal_adc_channel_config *ch    = &host->channels[i];
			uint32_t		      ll_ch = adc_to_ll_channel(ch->channel_id);
			uint32_t ll_rank = adc_to_ll_rank((ch->rank != 0U) ? ch->rank : (i + 1U));
			LL_ADC_REG_SetSequencerRanks(adc, ll_rank, ll_ch);
			LL_ADC_SetChannelSamplingTime(adc, ll_ch, ch->sample_time);
		}
	}

	if (host->config.internal_ch_enable != 0)
	{
		uint32_t path = (host->config.internal_ch_select != 0U)
					? host->config.internal_ch_select
					: LL_ADC_PATH_INTERNAL_VREFINT;
		LL_ADC_SetCommonPathInternalCh(__LL_ADC_COMMON_INSTANCE(adc), path);
	}

	LL_ADC_Enable(adc);
	return adc_calibrate(adc);
}

/**
 * @brief 关闭整个 ADC 控制器 (末次 close 与 remove 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 停止进行中的转换并关闭 ADC 使能位 (如清 ADEN)。
 *        - 不应做: 不得清空 pdev->host 指针 (close 后若再次 open 仍需使用原绑定)。
 */
mt_err_t hal_adc_deinit_all_adcx(hal_adc_device *pdev)
{
	ADC_TypeDef *adc;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U))
		return MINI_ERR_INVAL;

	adc = (ADC_TypeDef *)pdev->host->adc_handle;
	adc_stop_dma_if_cfg(pdev->host);
	LL_ADC_REG_SetDMATransfer(adc, LL_ADC_REG_DMA_TRANSFER_NONE);
	LL_ADC_Disable(adc);
	(void)LL_ADC_DeInit(adc);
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
	hal_adc_host_config *host;
	ADC_TypeDef	    *adc;
	uint32_t	     found = 0U;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U) ||
	    (pdev->host->channels == NULL) || (pdev->host->channel_count == 0U))
		return MINI_ERR_INVAL;

	host = pdev->host;
	for (uint32_t i = 0U; i < host->channel_count; i++)
	{
		if (host->channels[i].channel_id == channel_id)
		{
			for (uint32_t j = i; (j + 1U) < host->channel_count; j++)
				host->channels[j] = host->channels[j + 1U];
			host->channel_count--;
			host->config.channel_num = (int32_t)host->channel_count;
			found			 = 1U;
			break;
		}
	}
	if (found == 0U)
		return MINI_ERR_INVAL;

	adc = (ADC_TypeDef *)host->adc_handle;
	LL_ADC_REG_SetSequencerLength(adc, adc_to_ll_seq_len(host->channel_count));
	for (uint32_t i = 0U; i < host->channel_count; i++)
	{
		uint32_t ll_ch = adc_to_ll_channel(host->channels[i].channel_id);
		LL_ADC_REG_SetSequencerRanks(adc, adc_to_ll_rank(i + 1U), ll_ch);
		LL_ADC_SetChannelSamplingTime(adc, ll_ch, host->channels[i].sample_time);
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
	ADC_TypeDef *adc;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U))
		return MINI_ERR_INVAL;

	adc = (ADC_TypeDef *)pdev->host->adc_handle;
	LL_ADC_Enable(adc);
	LL_ADC_ClearFlag_EOS(adc);
	LL_ADC_REG_StartConversionSWStart(adc);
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
	ADC_TypeDef *adc;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U))
		return MINI_ERR_INVAL;

	adc = (ADC_TypeDef *)pdev->host->adc_handle;
	LL_ADC_REG_SetDMATransfer(adc, LL_ADC_REG_DMA_TRANSFER_NONE);
	LL_ADC_Disable(adc);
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
	ADC_TypeDef *adc;
	uint32_t     start;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U) ||
	    (out_status == NULL))
		return MINI_ERR_INVAL;

	adc   = (ADC_TypeDef *)pdev->host->adc_handle;
	start = mini_time_ms();

	while (LL_ADC_IsActiveFlag_EOS(adc) == 0U)
	{
		if ((uint32_t)(mini_time_ms() - start) >= ADC_EOC_TIMEOUT_MS)
		{
			*out_status = 0U;
			return MINI_ERR_TIMEOUT;
		}
	}

	*out_status = 1U;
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
	ADC_TypeDef *adc;
	uint32_t     sample_time = LL_ADC_SAMPLINGTIME_55CYCLES_5;
	uint32_t     ll_ch;
	uint32_t     status = 0U;
	mt_err_t     ret;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U) ||
	    (out_val == NULL))
		return MINI_ERR_INVAL;

	adc = (ADC_TypeDef *)pdev->host->adc_handle;
	if (pdev->host->channels != NULL)
	{
		for (uint32_t i = 0U; i < pdev->host->channel_count; i++)
		{
			if (pdev->host->channels[i].channel_id == channel_num)
			{
				sample_time = pdev->host->channels[i].sample_time;
				break;
			}
		}
	}

	ll_ch = adc_to_ll_channel(channel_num);
	LL_ADC_REG_SetSequencerLength(adc, LL_ADC_REG_SEQ_SCAN_DISABLE);
	LL_ADC_REG_SetSequencerRanks(adc, LL_ADC_REG_RANK_1, ll_ch);
	LL_ADC_SetChannelSamplingTime(adc, ll_ch, sample_time);
	LL_ADC_ClearFlag_EOS(adc);
	LL_ADC_REG_StartConversionSWStart(adc);

	ret = hal_adc_poll_for_conversion(pdev, &status);
	if (ret != MINI_OK)
		return ret;

	*out_val = LL_ADC_REG_ReadConversionData12(adc);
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
	if ((pdev == NULL) || (pdev->host == NULL) || (count == NULL))
		return MINI_ERR_INVAL;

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
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->channels == NULL) ||
	    (channel_id == NULL) || (index < 0) || ((uint32_t)index >= pdev->host->channel_count))
		return MINI_ERR_INVAL;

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
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->channels == NULL) ||
	    (sample_time == NULL) || (index < 0) || ((uint32_t)index >= pdev->host->channel_count))
		return MINI_ERR_INVAL;

	*sample_time = pdev->host->channels[index].sample_time;
	return MINI_OK;
}

static mt_err_t adc_dma_start_impl(hal_adc_device *pdev, bool enable_it)
{
	hal_adc_host_config *host;
	ADC_TypeDef	    *adc;
	uint32_t	     ch;
	LL_DMA_InitTypeDef   dma_init;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->adc_handle == 0U))
		return MINI_ERR_INVAL;

	host = pdev->host;
	if ((host->dma_cfg.dma_enable == 0U) || (host->dma_cfg.dma_handle == 0U) ||
	    (host->private_cfg == NULL))
		return MINI_ERR_NOTSUPP;

	ch = f103_dma1_resolve_channel((host->dma_cfg.dma_channel != 0U)
					       ? host->dma_cfg.dma_channel
					       : host->dma_cfg.dma_stream);
	if (ch == 0U)
		return MINI_ERR_INVAL;

	LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_DMA1);
	adc = (ADC_TypeDef *)host->adc_handle;
	LL_DMA_DisableChannel(DMA1, ch);
	f103_dma1_clear_flags(ch);

	LL_DMA_StructInit(&dma_init);
	dma_init.PeriphOrM2MSrcAddress = LL_ADC_DMA_GetRegAddr(adc, LL_ADC_DMA_REG_REGULAR_DATA);
	dma_init.MemoryOrM2MDstAddress = (uint32_t)(uintptr_t)host->private_cfg->dma_raw_data_buf;
	dma_init.Direction	       = (host->dma_cfg.dma_direction != 0U)
						 ? host->dma_cfg.dma_direction
						 : LL_DMA_DIRECTION_PERIPH_TO_MEMORY;
	dma_init.Mode =
		(host->dma_cfg.dma_mode != 0U) ? host->dma_cfg.dma_mode : LL_DMA_MODE_CIRCULAR;
	dma_init.PeriphOrM2MSrcIncMode	= LL_DMA_PERIPH_NOINCREMENT;
	dma_init.MemoryOrM2MDstIncMode	= LL_DMA_MEMORY_INCREMENT;
	dma_init.PeriphOrM2MSrcDataSize = (host->dma_cfg.dma_periph_data_size != 0U)
						  ? host->dma_cfg.dma_periph_data_size
						  : LL_DMA_PDATAALIGN_HALFWORD;
	dma_init.MemoryOrM2MDstDataSize = (host->dma_cfg.dma_memory_size != 0U)
						  ? host->dma_cfg.dma_memory_size
						  : LL_DMA_MDATAALIGN_HALFWORD;
	dma_init.NbData			= DMA_BUFFER_SIZE;
	dma_init.Priority		= host->dma_cfg.dma_priority;
	(void)LL_DMA_Init(DMA1, ch, &dma_init);

	if (enable_it)
		LL_DMA_EnableIT_TC(DMA1, ch);

	LL_DMA_EnableChannel(DMA1, ch);
	LL_ADC_REG_SetDMATransfer(adc, LL_ADC_REG_DMA_TRANSFER_UNLIMITED);
	LL_ADC_Enable(adc);
	LL_ADC_REG_StartConversionSWStart(adc);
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
	return adc_dma_start_impl(pdev, false);
}

/**
 * @brief 启动带中断的 ADC DMA 转换
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 中断时启动传输; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 未实现时不得返回 MINI_OK 假成功。
 */
mt_err_t hal_adc_dma_it_start(hal_adc_device *pdev)
{
	return adc_dma_start_impl(pdev, true);
}

/**
 * @brief 读取 DMA 中断模式的 ADC 值
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 中断模式时读取结果; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时写入未初始化数据。
 */
mt_err_t hal_adc_dma_it_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	fifo_data_type val = 0;

	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->private_cfg == NULL) ||
	    (out_val == NULL))
		return MINI_ERR_INVAL;

	if (fifo_read_data(&pdev->host->private_cfg->dma_buffer_handle, &val) != BUFF_OK)
		return MINI_ERR_AGAIN;

	*out_val = (uint16_t)val;
	return MINI_OK;
}

/**
 * @brief 读取 DMA 模式的 ADC 值
 * @note  平台内部约定:
 *        - 应做: 支持 DMA 模式时读取结果; 未实现时必须返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在未实现时写入未初始化数据。
 */
mt_err_t hal_adc_dma_read_value(hal_adc_device *pdev, uint16_t *out_val)
{
	if ((pdev == NULL) || (pdev->host == NULL) || (pdev->host->private_cfg == NULL) ||
	    (out_val == NULL))
		return MINI_ERR_INVAL;

	*out_val = pdev->host->private_cfg->dma_raw_data_buf[0];
	return MINI_OK;
}
