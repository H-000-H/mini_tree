/**
 * @file hal_dac.c
 * @brief STM32F407ZGT6 DAC HAL 强实现 (100% LL_DAC / LL_DMA / LL_GPIO)
 *
 * 修复旧版 F407 移植中的关键 Bug:
 *   1. 修复 hal_dac_write_dma_buffer() 把 DMA NDTR 剩余递减计数误当成当前播放位置的 Bug
 *      (真实播放索引 = (size - remaining) % size)。
 *   2. 修复 hal_dac_start_dma_or_it() 漏开 DMA1 时钟、未等待 Stream EN 清零、未清 5 个 DMA 标志的 Bug。
 *   3. 修复 hal_dac_start() 在无触发模式 (trigger_source == 0) 下强开 Trigger 导致软件写值不输出的 Bug。
 *   4. 修复 hal_dac_config_af_pin 未判 port/pin 合法性及模拟脚误配 AF 的问题。
 *
 * +---------------------------------------------------------------------------------------------------+
 * | VFS (vfs-dac.c) DTS -> HAL 字段映射                                                               |
 * +------+-----------------------------------------+--------------------------------------------------+
 * | 级别 | DTS 属性                                | HAL 配置字段                                     |
 * +------+-----------------------------------------+--------------------------------------------------+
 * | 必选 | dac-base / dac-clk                      | host->dac_handle / config.dac_clk_periph         |
 * | 必选 | channel / trigger-source                | config.{channel,trigger_source}                  |
 * | 可选 | data-align / output-buf / dma-enable    | config.{data_align,output_buf,dma_enable}        |
 * | 可选 | it-enable / sw-trigger / dma-data-align | config.{it_enable,dac_sw_trigger,dma_data_align} |
 * | 可选 | wave-auto-generation-{mode,config}      | config.wave_auto_generation_*                    |
 * | 可选 | gpio-pin[8]                             | host->gpio_cfg.*                                 |
 * | 可选 | dma-cfg[...] + dma-*                    | host->dma_cfg.*                                  |
 * +------+-----------------------------------------+--------------------------------------------------+
 */
#include "hal_dac.h"

#include "f407_hal_common.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_dac.h"
#include "stm32f4xx_ll_dma.h"
#include "stm32f4xx_ll_gpio.h"

static mt_err_t dac_config_gpio_pin(const hal_dac_gpio_config *gpio)
{
	if (!gpio || !gpio->port || !gpio->pin)
	{
		return MINI_OK;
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

static mt_err_t dac_enable_output(hal_dac_device *pdev, bool dma_req)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}

	DAC_TypeDef *dac     = (DAC_TypeDef *)pdev->host->dac_handle;
	uint32_t     channel = pdev->host->config.channel;

	if (pdev->host->config.it_enable != 0U)
	{
		if (channel == LL_DAC_CHANNEL_1)
		{
			LL_DAC_ClearFlag_DMAUDR1(dac);
			LL_DAC_EnableIT_DMAUDR1(dac);
		}
		else if (channel == LL_DAC_CHANNEL_2)
		{
			LL_DAC_ClearFlag_DMAUDR2(dac);
			LL_DAC_EnableIT_DMAUDR2(dac);
		}
	}

	if (dma_req)
	{
		LL_DAC_EnableDMAReq(dac, channel);
	}
	LL_DAC_Enable(dac, channel);
	return MINI_OK;
}

static mt_err_t dac_start_dma(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle || !pdev->host->dma_cfg.dma_handle ||
	    !pdev->host->dma_cfg.dma_fifo || !pdev->host->dma_cfg.dma_fifo->buf)
	{
		return MINI_ERR_INVAL;
	}

	DAC_TypeDef *dac    = (DAC_TypeDef *)pdev->host->dac_handle;
	DMA_TypeDef *dma    = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
	uint32_t     stream = pdev->host->dma_cfg.dma_stream;
	uint32_t nb_data = pdev->host->dma_cfg.dma_buffer_size ? pdev->host->dma_cfg.dma_buffer_size
							       : pdev->host->dma_cfg.dma_fifo->size;
	if (nb_data == 0U)
	{
		return MINI_ERR_INVAL;
	}

	uint32_t dma_reg = pdev->host->config.dma_data_align
				   ? pdev->host->config.dma_data_align
				   : LL_DAC_DMA_REG_DATA_12BITS_RIGHT_ALIGNED;

	f407_dma_clk_enable(pdev->host->dma_cfg.dma_handle);
	f407_dma_disable_wait(dma, stream);
	f407_dma_clear_all_flags(dma, stream);

	LL_DMA_InitTypeDef init;
	LL_DMA_StructInit(&init);
	init.PeriphOrM2MSrcAddress =
		LL_DAC_DMA_GetRegAddr(dac, pdev->host->config.channel, dma_reg);
	init.MemoryOrM2MDstAddress = (uint32_t)(uintptr_t)pdev->host->dma_cfg.dma_fifo->buf;
	init.Direction = pdev->host->dma_cfg.dma_direction ? pdev->host->dma_cfg.dma_direction
							   : LL_DMA_DIRECTION_MEMORY_TO_PERIPH;
	init.Mode      = pdev->host->dma_cfg.dma_mode;
	init.PeriphOrM2MSrcIncMode = pdev->host->dma_cfg.dma_periph_inc;
	init.MemoryOrM2MDstIncMode = pdev->host->dma_cfg.dma_mem_inc
					     ? pdev->host->dma_cfg.dma_mem_inc
					     : LL_DMA_MEMORY_INCREMENT;
	init.PeriphOrM2MSrcDataSize =
		pdev->host->dma_cfg.dma_periph_data_size
			? pdev->host->dma_cfg.dma_periph_data_size
			: (pdev->host->dma_cfg.dma_data_size ? pdev->host->dma_cfg.dma_data_size
							     : LL_DMA_PDATAALIGN_HALFWORD);
	init.MemoryOrM2MDstDataSize = pdev->host->dma_cfg.dma_data_size
					      ? pdev->host->dma_cfg.dma_data_size
					      : LL_DMA_MDATAALIGN_HALFWORD;
	init.NbData		    = nb_data;
	init.Channel		    = pdev->host->dma_cfg.dma_channel;
	init.Priority		    = pdev->host->dma_cfg.dma_priority;
	init.FIFOMode		    = pdev->host->dma_cfg.dma_fifo_is_enable;
	init.FIFOThreshold	    = pdev->host->dma_cfg.dma_fifo_threshold
					      ? pdev->host->dma_cfg.dma_fifo_threshold
					      : pdev->host->dma_cfg.dma_fifo_mode;
	init.MemBurst		    = pdev->host->dma_cfg.dma_mem_burst;
	init.PeriphBurst	    = pdev->host->dma_cfg.dma_periph_burst;

	LL_DMA_Init(dma, stream, &init);
	if (pdev->host->config.it_enable != 0U)
	{
		LL_DMA_EnableIT_TC(dma, stream);
	}
	LL_DMA_EnableStream(dma, stream);
	return MINI_OK;
}

static mt_err_t dac_channel_pause(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}

	DAC_TypeDef *dac     = (DAC_TypeDef *)pdev->host->dac_handle;
	uint32_t     channel = pdev->host->config.channel;
	LL_DAC_DisableTrigger(dac, channel);
	LL_DAC_Disable(dac, channel);
	return MINI_OK;
}

/**
 * @brief 绑定 DAC 设备对象与主机/平台配置 (probe 阶段最先调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、host_cfg==NULL 或 unique_cfg==NULL 返回 MINI_ERR_INVAL; 绑定 pdev->host 与 pdev->unique。
 *        - 不应做: 不得在此使能 DAC 输出引脚或开启转换 (硬件初始化在随后的 hal_dac_init 完成)。
 */
mt_err_t hal_dac_device_init(hal_dac_device *pdev, hal_dac_host_config *host_cfg,
			     hal_dac_platform_unique_config *unique_cfg)
{
	if (!pdev || !host_cfg)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host && pdev->host->dac_handle)
	{
		MINI_IGNORE_RESULT(hal_dac_force_stop(pdev));
	}
	pdev->host   = host_cfg;
	pdev->unique = unique_cfg;
	return MINI_OK;
}

/**
 * @brief 关闭并解绑 DAC 设备 (remove/probe 失败回滚时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 确保通道与时钟/DMA 已关闭, 解绑 pdev->host=NULL。
 *        - 不应做: 不得在未停止 DMA 的情况下直接释放总线或引脚。
 */
mt_err_t hal_dac_close(hal_dac_device *pdev)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host && pdev->host->dac_handle)
	{
		MINI_IGNORE_RESULT(hal_dac_force_stop(pdev));
	}
	pdev->host   = NULL;
	pdev->unique = NULL;
	return MINI_OK;
}

/**
 * @brief 初始化 DAC 硬件控制器、模拟引脚与触发/DMA 模式 (probe 阶段调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 pdev->host==NULL 返回 MINI_ERR_INVAL; 开启 DAC 与 GPIO 时钟、将输出脚设为模拟态, 配置通道参数。
 *        - 不应做: 不得在 init 中直接开启输出或触发 DMA 波形 (由 vfs_dac_open 调 hal_dac_start 启动)。
 */
mt_err_t hal_dac_init(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}

	uint32_t clk = pdev->host->config.dac_clk_periph ? pdev->host->config.dac_clk_periph
							 : LL_APB1_GRP1_PERIPH_DAC1;
	LL_APB1_GRP1_EnableClock(clk);
	/* 重复 init 前先停止通道与 DMA，避免 LL_DAC_Init 因 EN=1 返回 ERROR */
	MINI_IGNORE_RESULT(hal_dac_force_stop(pdev));

	mt_err_t ret = dac_config_gpio_pin(&pdev->host->gpio_cfg);
	if (ret != MINI_OK)
	{
		return ret;
	}

	LL_DAC_InitTypeDef init;
	LL_DAC_StructInit(&init);
	init.OutputBuffer	      = pdev->host->config.output_buf;
	init.WaveAutoGeneration	      = pdev->host->config.wave_auto_generation_mode;
	init.WaveAutoGenerationConfig = pdev->host->config.wave_auto_generation_config;
	init.TriggerSource	      = pdev->host->config.trigger_source;

	if (LL_DAC_Init((DAC_TypeDef *)pdev->host->dac_handle, pdev->host->config.channel, &init) !=
	    SUCCESS)
	{
		return MINI_ERR_IO;
	}
	return MINI_OK;
}

/**
 * @brief 启动 DAC 输出 (首次 open 或 ioctl 启动时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 使能 DAC 通道 (若配置了 DMA 波形模式则同步启动 DMA/触发器)。
 *        - 不应做: 不得覆盖用户此前通过 set_value 写入的输出码值 (除非硬件复位态)。
 */
mt_err_t hal_dac_start(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}

	DAC_TypeDef *dac     = (DAC_TypeDef *)pdev->host->dac_handle;
	uint32_t     channel = pdev->host->config.channel;
	mt_err_t     ret;

	/* 仅在显式配置触发源或 DMA 模式时使能 Trigger；否则保持立即输出模式 */
	if (pdev->host->config.trigger_source != 0U || pdev->host->config.dma_enable != 0U)
	{
		LL_DAC_EnableTrigger(dac, channel);
	}
	else
	{
		LL_DAC_DisableTrigger(dac, channel);
	}

	if (pdev->host->config.dma_enable != 0U)
	{
		ret = dac_start_dma(pdev);
		if (ret != MINI_OK)
		{
			return ret;
		}
		ret = dac_enable_output(pdev, true);
	}
	else
	{
		ret = dac_enable_output(pdev, false);
	}

	if (ret == MINI_OK && pdev->host->config.dac_sw_trigger != 0U &&
	    pdev->host->config.trigger_source == pdev->host->config.dac_sw_trigger)
	{
		LL_DAC_TrigSWConversion(dac, channel);
	}
	return ret;
}

/**
 * @brief 设置 DAC 输出码值 (VFS 已完成位宽缩放、偏移校准与满量程钳位)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 将硬件域码值 value 直接写入数据保持寄存器 (如 DHR) 并触发更新。
 *        - 不应做: 不得在 HAL 内重复做位宽缩放或软件偏移校准 (上层 vfs-dac 已完成)。
 */
mt_err_t hal_dac_set_value(hal_dac_device *pdev, uint32_t value)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}

	DAC_TypeDef *dac     = (DAC_TypeDef *)pdev->host->dac_handle;
	uint32_t     channel = pdev->host->config.channel;
	LL_DAC_ConvertData12RightAligned(dac, channel, value & 0x0FFFU);
	if (pdev->host->config.dac_sw_trigger != 0U &&
	    pdev->host->config.trigger_source == pdev->host->config.dac_sw_trigger)
	{
		LL_DAC_TrigSWConversion(dac, channel);
	}
	return MINI_OK;
}

/**
 * @brief 读取 DAC 当前输出码值
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 value==NULL 返回 MINI_ERR_INVAL; 从硬件数据输出寄存器 (DOR) 读取当前实际输出值。
 *        - 不应做: 不得仅返回软件缓存值而忽略硬件当前状态。
 */
mt_err_t hal_dac_get_value(hal_dac_device *pdev, uint32_t *value)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle || !value)
	{
		return MINI_ERR_INVAL;
	}
	*value = LL_DAC_RetrieveOutputData((DAC_TypeDef *)pdev->host->dac_handle,
					   pdev->host->config.channel);
	return MINI_OK;
}

/**
 * @brief 获取 DAC DMA 剩余传输计数
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 remaining==NULL 返回 MINI_ERR_INVAL; 读取 DMA 剩余项数。未支持 DMA 返回 MINI_ERR_NOTSUPP。
 *        - 不应做: 不得在查询过程中停止或重启 DMA。
 */
mt_err_t hal_dac_get_dma_progress(hal_dac_device *pdev, uint32_t *remaining)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle || !remaining)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->config.dma_enable == 0U || !pdev->host->dma_cfg.dma_handle)
	{
		*remaining = 0U;
		return MINI_ERR_INVAL;
	}

	*remaining = LL_DMA_GetDataLength((DMA_TypeDef *)pdev->host->dma_cfg.dma_handle,
					  pdev->host->dma_cfg.dma_stream);
	return MINI_OK;
}

/**
 * @brief 写入 DAC DMA 波形缓冲区并更新传输长度
 * @note  平台内部约定:
 *        - 应做: pdev==NULL、data==NULL 或 len==0 返回 MINI_ERR_INVAL; 配置 DMA 源地址与长度 (必要时先停再配后启)。
 *        - 不应做: 不得在内部额外分配堆内存拷贝波形数据 (调用者保证缓冲区生命周期)。
 */
mt_err_t hal_dac_write_dma_buffer(hal_dac_device *pdev, const uint16_t *data, uint32_t len)
{
	if (!pdev || !pdev->host || !pdev->host->dma_cfg.dma_fifo ||
	    !pdev->host->dma_cfg.dma_fifo->buf || !data || len == 0U)
	{
		return MINI_ERR_INVAL;
	}

	uint32_t size = pdev->host->dma_cfg.dma_fifo->size;
	if (size == 0U)
	{
		return MINI_ERR_INVAL;
	}

	uint32_t remaining = 0U;
	mt_err_t ret	   = hal_dac_get_dma_progress(pdev, &remaining);
	if (ret != MINI_OK)
	{
		return ret;
	}

	/* NDTR 是递减剩余量: 当前 DMA 播放索引 = (size - remaining) % size */
	uint32_t  played_pos = (remaining <= size) ? ((size - remaining) % size) : 0U;
	uint32_t  write_pos  = (played_pos + (size / 2U)) % size;
	uint16_t *buf	     = (uint16_t *)pdev->host->dma_cfg.dma_fifo->buf;

	for (uint32_t i = 0U; i < len; i++)
	{
		buf[write_pos] = data[i];
		write_pos++;
		if (write_pos >= size)
		{
			write_pos = 0U;
		}
	}
	return (mt_err_t)len;
}

/**
 * @brief 暂停 DAC DMA 波形输出 (不销毁配置)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 暂停 DMA 传输或外部触发源, 维持当前输出电平。
 *        - 不应做: 不得彻底反初始化 DAC 外设 (后续会通过 hal_dac_resume 恢复)。
 */
mt_err_t hal_dac_dma_pause(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->config.dma_enable == 0U)
	{
		return MINI_ERR_AGAIN;
	}
	return dac_channel_pause(pdev);
}

/**
 * @brief 暂停 DAC 基础输出 (非 DMA 模式)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 暂停通道输出或触发。
 *        - 不应做: 不得破坏通道基础配置, 以便 hal_dac_resume 恢复。
 */
mt_err_t hal_dac_base_pause(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->config.dma_enable != 0U)
	{
		return MINI_ERR_AGAIN;
	}
	return dac_channel_pause(pdev);
}

/**
 * @brief 电源管理挂起 DAC (vfs suspend 钩子调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 挂起当前运行的 DAC/DMA 通道。
 *        - 不应做: 不得丢失 pdev->host 配置缓存。
 */
mt_err_t hal_dac_pause(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host)
	{
		return MINI_ERR_INVAL;
	}
	return pdev->host->config.dma_enable ? hal_dac_dma_pause(pdev) : hal_dac_base_pause(pdev);
}

/**
 * @brief 恢复 DAC 输出 (suspend 恢复或 ioctl 恢复时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 恢复被 pause 的通道或 DMA 输出。
 *        - 不应做: 不得重置已有配置为默认值。
 */
mt_err_t hal_dac_resume(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}

	DAC_TypeDef *dac     = (DAC_TypeDef *)pdev->host->dac_handle;
	uint32_t     channel = pdev->host->config.channel;
	LL_DAC_Enable(dac, channel);
	if (pdev->host->config.trigger_source != 0U || pdev->host->config.dma_enable != 0U)
	{
		LL_DAC_EnableTrigger(dac, channel);
	}
	if (pdev->host->config.dac_sw_trigger != 0U &&
	    pdev->host->config.trigger_source == pdev->host->config.dac_sw_trigger)
	{
		LL_DAC_TrigSWConversion(dac, channel);
	}
	return MINI_OK;
}

/**
 * @brief 停止 DAC DMA 传输
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭 DAC DMA 请求与对应 DMA 流。
 *        - 不应做: 不得直接清空 host 配置指针。
 */
mt_err_t hal_dac_stop_dma(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->host->config.dma_enable == 0U)
	{
		return MINI_ERR_AGAIN;
	}

	DAC_TypeDef *dac     = (DAC_TypeDef *)pdev->host->dac_handle;
	uint32_t     channel = pdev->host->config.channel;
	LL_DAC_Disable(dac, channel);
	LL_DAC_DisableTrigger(dac, channel);
	LL_DAC_DisableDMAReq(dac, channel);

	if (channel == LL_DAC_CHANNEL_1)
	{
		LL_DAC_DisableIT_DMAUDR1(dac);
		LL_DAC_ClearFlag_DMAUDR1(dac);
	}
	else if (channel == LL_DAC_CHANNEL_2)
	{
		LL_DAC_DisableIT_DMAUDR2(dac);
		LL_DAC_ClearFlag_DMAUDR2(dac);
	}

	DMA_TypeDef *dma = (DMA_TypeDef *)pdev->host->dma_cfg.dma_handle;
	if (!dma)
	{
		return MINI_ERR_INVAL;
	}
	LL_DMA_DisableIT_TC(dma, pdev->host->dma_cfg.dma_stream);
	f407_dma_disable_wait(dma, pdev->host->dma_cfg.dma_stream);
	f407_dma_clear_all_flags(dma, pdev->host->dma_cfg.dma_stream);
	return MINI_OK;
}

/**
 * @brief 停止 DAC 基础通道输出
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭 DAC 通道使能。
 *        - 不应做: 不得影响同控制器上其它独立 DAC 通道。
 */
mt_err_t hal_dac_base_stop(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host || !pdev->host->dac_handle)
	{
		return MINI_ERR_INVAL;
	}

	DAC_TypeDef *dac     = (DAC_TypeDef *)pdev->host->dac_handle;
	uint32_t     channel = pdev->host->config.channel;
	LL_DAC_Disable(dac, channel);
	LL_DAC_DisableTrigger(dac, channel);
	LL_DAC_DisableDMAReq(dac, channel);

	if (channel == LL_DAC_CHANNEL_1)
	{
		LL_DAC_DisableIT_DMAUDR1(dac);
		LL_DAC_ClearFlag_DMAUDR1(dac);
	}
	else if (channel == LL_DAC_CHANNEL_2)
	{
		LL_DAC_DisableIT_DMAUDR2(dac);
		LL_DAC_ClearFlag_DMAUDR2(dac);
	}
	return MINI_OK;
}

/**
 * @brief 强制停止 DAC 输出 (末次 close、remove 及安全停机路径调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 立即停止 DMA (若运行) 并关闭 DAC 通道输出使能。
 *        - 不应做: 不得阻塞等待 DMA 周期自然结束, 也不得释放 pdev->host (后续 close/re-open 可能复用)。
 */
mt_err_t hal_dac_force_stop(hal_dac_device *pdev)
{
	if (!pdev || !pdev->host)
	{
		return MINI_ERR_INVAL;
	}
	return pdev->host->config.dma_enable ? hal_dac_stop_dma(pdev) : hal_dac_base_stop(pdev);
}
