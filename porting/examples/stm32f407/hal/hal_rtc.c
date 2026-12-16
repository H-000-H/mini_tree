/**
 * @file hal_rtc.c
 * @brief STM32F407ZGT6 RTC HAL 强实现 (100% LL_RTC / LL_RCC / LL_PWR / LL_EXTI)
 *
 * 修复旧版 F407 移植缺陷:
 *   1. hal_rtc_force_stop() 返回类型修正为 mt_err_t (原为 void 签名不匹配)。
 *   2. hal_rtc_open() 遵循 CHECKLIST 保留已有备份域走时 (INITS 已置位时不重置日历)。
 *   3. 所有硬件等待循环 (LSI/LSE/INIT/ALRAWF/WUTW) 全部加有界超时，消除死循环风险。
 *   4. 补齐 EXTI Line17 + RTC_Alarm_IRQHandler 闹钟回调分发。
 *
 * +--------------------------------------------------------------------------------------------+
 * | VFS (vfs-rtc.c) DTS -> HAL 字段映射                                                        |
 * +------+----------------------------------+--------------------------------------------------+
 * | 级别 | DTS 属性                         | HAL 配置字段                                     |
 * +------+----------------------------------+--------------------------------------------------+
 * | 必选 | hw-instance                      | cfg.rtc                                          |
 * | 可选 | clk-source                       | cfg.clk_source (0 回落 LSE)                      |
 * | 可选 | async-prediv / sync-prediv       | cfg.{async_prediv,sync_prediv} (均 0 回落 32767) |
 * | 可选 | format-24h / irqn / irq-priority | cfg.{format_24h,irqn,irq_priority}               |
 * +------+----------------------------------+--------------------------------------------------+
 */
#include "hal_rtc.h"

#include "f407_hal_common.h"
#include "stm32f4xx_ll_bus.h"
#include "stm32f4xx_ll_exti.h"
#include "stm32f4xx_ll_pwr.h"
#include "stm32f4xx_ll_rcc.h"
#include "stm32f4xx_ll_rtc.h"

#define F407_RTC_GUARD_LIMIT 200000U

static struct hal_rtc_dev *s_active_rtc;

static mt_err_t rtc_enter_init_mode(RTC_TypeDef *rtc)
{
	uint32_t guard = F407_RTC_GUARD_LIMIT;
	if (LL_RTC_IsActiveFlag_INIT(rtc) != 0U)
	{
		return MINI_OK;
	}
	LL_RTC_EnableInitMode(rtc);
	while (LL_RTC_IsActiveFlag_INIT(rtc) == 0U)
	{
		if (--guard == 0U)
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

static mt_err_t rtc_wait_rsf(RTC_TypeDef *rtc)
{
	uint32_t guard = F407_RTC_GUARD_LIMIT;
	LL_RTC_ClearFlag_RS(rtc);
	while (LL_RTC_IsActiveFlag_RS(rtc) == 0U)
	{
		if (--guard == 0U)
		{
			return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

void f407_rtc_alarm_irq_dispatch(void)
{
	struct hal_rtc_dev *dev = s_active_rtc;
	RTC_TypeDef	   *rtc = (dev && dev->cfg.rtc) ? (RTC_TypeDef *)dev->cfg.rtc : RTC;

	if (LL_RTC_IsActiveFlag_ALRA(rtc) != 0U)
	{
		LL_RTC_ClearFlag_ALRA(rtc);
		LL_EXTI_ClearFlag_0_31(LL_EXTI_LINE_17);
		if (dev && dev->alarm_cb)
		{
			dev->alarm_cb(dev, dev->alarm_user);
		}
	}
}

/**
 * @brief 初始化 RTC 对象 (probe 阶段调用, 仅绑定与缓存配置)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL; 缓存 cfg 到 pdev。
 *        - 不应做: 不得在此重置已有备份域时间 (如果上电前 RTC 已在走时, 应保留掉电走时连续性)。
 */
mt_err_t hal_rtc_init(struct hal_rtc_dev *pdev, const struct hal_rtc_config *cfg)
{
	if (!pdev || !cfg || !cfg->rtc)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->hw_open != 0)
	{
		MINI_IGNORE_RESULT(hal_rtc_close(pdev));
	}
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg = *cfg;
	return MINI_OK;
}

/**
 * @brief 反初始化 RTC 对象
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 清理软件状态/回调绑定。
 *        - 不应做: 不得抹除备份域日历或强制复位整个备份域。
 */
mt_err_t hal_rtc_deinit(struct hal_rtc_dev *pdev)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->hw_open)
	{
		MINI_IGNORE_RESULT(hal_rtc_close(pdev));
	}
	if (s_active_rtc == pdev)
	{
		s_active_rtc = NULL;
	}
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	return MINI_OK;
}

/**
 * @brief 打开并使能 RTC 外设 (vfs_rtc 首次 open 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 解锁备份域、按配置使能 RTC 时钟源 (LSE/LSI) 与分频器并等待同步。
 *        - 不应做: 若备份域标志显示 RTC 已初始化走时, 不得覆盖现有时间归零。
 */
mt_err_t hal_rtc_open(struct hal_rtc_dev *pdev)
{
	if (!pdev || !pdev->cfg.rtc)
	{
		return MINI_ERR_INVAL;
	}
	if (pdev->hw_open)
	{
		return MINI_OK;
	}

	RTC_TypeDef *rtc = (RTC_TypeDef *)pdev->cfg.rtc;
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_PWR);
	LL_PWR_EnableBkUpAccess();

	/* 若 RTC 尚未配置时钟源或未运行，则按配置启动对应振荡器并初始化预分频 */
	if (LL_RCC_IsEnabledRTC() == 0U || LL_RTC_IsActiveFlag_INITS(rtc) == 0U)
	{
		uint32_t clk_src = pdev->cfg.clk_source;
		if (clk_src == 0U || clk_src == LL_RCC_RTC_CLKSOURCE_LSI)
		{
			uint32_t guard = F407_RTC_GUARD_LIMIT;
			LL_RCC_LSI_Enable();
			while (LL_RCC_LSI_IsReady() == 0U)
			{
				if (--guard == 0U)
				{
					return MINI_ERR_TIMEOUT;
				}
			}
			LL_RCC_SetRTCClockSource(LL_RCC_RTC_CLKSOURCE_LSI);
		}
		else if (clk_src == LL_RCC_RTC_CLKSOURCE_LSE)
		{
			uint32_t guard = F407_RTC_GUARD_LIMIT * 4U;
			LL_RCC_LSE_Enable();
			while (LL_RCC_LSE_IsReady() == 0U)
			{
				if (--guard == 0U)
				{
					return MINI_ERR_TIMEOUT;
				}
			}
			LL_RCC_SetRTCClockSource(LL_RCC_RTC_CLKSOURCE_LSE);
		}
		else
		{
			LL_RCC_SetRTCClockSource(clk_src);
		}

		LL_RCC_EnableRTC();

		LL_RTC_DisableWriteProtection(rtc);
		mt_err_t ret = rtc_enter_init_mode(rtc);
		if (ret != MINI_OK)
		{
			LL_RTC_EnableWriteProtection(rtc);
			return ret;
		}

		LL_RTC_SetAsynchPrescaler(rtc,
					  pdev->cfg.async_prediv ? pdev->cfg.async_prediv : 127U);
		LL_RTC_SetSynchPrescaler(rtc, pdev->cfg.sync_prediv ? pdev->cfg.sync_prediv : 249U);
		LL_RTC_SetHourFormat(rtc, pdev->cfg.format_24h ? LL_RTC_HOURFORMAT_24HOUR
							       : LL_RTC_HOURFORMAT_AMPM);

		LL_RTC_DisableInitMode(rtc);
		LL_RTC_EnableWriteProtection(rtc);
	}

	s_active_rtc  = pdev;
	pdev->hw_open = 1;
	return MINI_OK;
}

/**
 * @brief 关闭 RTC 句柄 (vfs_rtc 末次 close 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 撤销本句柄关联的中断/唤醒使能等运行时资源。
 *        - 不应做: 不得停掉 RTC 硬件计时时钟 (掉电/关闭后时间应继续走)。
 */
mt_err_t hal_rtc_close(struct hal_rtc_dev *pdev)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	/* 不关闭 RTC 时钟，保持日历持续走时，但须撤销中断与 EXTI 使能 */
	if (pdev->hw_open != 0)
	{
		if (pdev->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)pdev->cfg.irqn);
		LL_EXTI_DisableIT_0_31(LL_EXTI_LINE_17 | LL_EXTI_LINE_22);
		LL_RTC_DisableWriteProtection(RTC);
		LL_RTC_DisableIT_ALRA(RTC);
		LL_RTC_DisableIT_WUT(RTC);
		LL_RTC_EnableWriteProtection(RTC);
	}
	if (s_active_rtc == pdev)
		s_active_rtc = NULL;
	pdev->hw_open	 = 0;
	pdev->alarm_cb	 = NULL;
	pdev->alarm_user = NULL;
	return MINI_OK;
}

/**
 * @brief 设置 RTC 当前日期与时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 time==NULL 返回 MINI_ERR_INVAL; 进入初始化模式写入时间/日期寄存器并退出, 必要时设置备份域已初始化标记。
 *        - 不应做: 不得在未解锁备份域写保护时直接写寄存器。
 */
mt_err_t hal_rtc_set_time(struct hal_rtc_dev *pdev, const struct hal_rtc_time *time)
{
	if (!pdev || !time || !pdev->hw_open || !pdev->cfg.rtc)
	{
		return MINI_ERR_INVAL;
	}
	if (time->month < 1U || time->month > 12U || time->day < 1U || time->day > 31U ||
	    time->hour > 23U || time->minute > 59U || time->second > 59U)
	{
		return MINI_ERR_INVAL;
	}

	RTC_TypeDef *rtc = (RTC_TypeDef *)pdev->cfg.rtc;
	LL_RTC_DisableWriteProtection(rtc);
	mt_err_t ret = rtc_enter_init_mode(rtc);
	if (ret != MINI_OK)
	{
		LL_RTC_EnableWriteProtection(rtc);
		return ret;
	}

	uint8_t wd = (time->weekday >= 1U && time->weekday <= 7U) ? time->weekday
								  : LL_RTC_WEEKDAY_MONDAY;
	LL_RTC_TIME_Config(rtc, LL_RTC_TIME_FORMAT_AM_OR_24, __LL_RTC_CONVERT_BIN2BCD(time->hour),
			   __LL_RTC_CONVERT_BIN2BCD(time->minute),
			   __LL_RTC_CONVERT_BIN2BCD(time->second));
	LL_RTC_DATE_Config(rtc, wd, __LL_RTC_CONVERT_BIN2BCD(time->day),
			   __LL_RTC_CONVERT_BIN2BCD(time->month),
			   __LL_RTC_CONVERT_BIN2BCD((uint8_t)(time->year % 100U)));

	LL_RTC_DisableInitMode(rtc);
	if (LL_RTC_IsShadowRegBypassEnabled(rtc) == 0U)
	{
		MINI_IGNORE_RESULT(rtc_wait_rsf(rtc));
	}
	LL_RTC_EnableWriteProtection(rtc);
	return MINI_OK;
}

/**
 * @brief 读取 RTC 当前日期与时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 time==NULL 返回 MINI_ERR_INVAL; 等待影子寄存器同步 (若需要) 并读取解包至 *time。
 *        - 不应做: 不得修改当前走时或清除闹钟/唤醒标志。
 */
mt_err_t hal_rtc_get_time(struct hal_rtc_dev *pdev, struct hal_rtc_time *time)
{
	if (!pdev || !time || !pdev->hw_open || !pdev->cfg.rtc)
	{
		return MINI_ERR_INVAL;
	}

	RTC_TypeDef *rtc = (RTC_TypeDef *)pdev->cfg.rtc;
	/* 先读 TR 再读 DR (读 TR 锁存影子寄存器, 读 DR 解锁，保证原子一致) */
	uint32_t t = LL_RTC_TIME_Get(rtc);
	uint32_t d = LL_RTC_DATE_Get(rtc);

	time->hour    = (uint8_t)__LL_RTC_CONVERT_BCD2BIN(__LL_RTC_GET_HOUR(t));
	time->minute  = (uint8_t)__LL_RTC_CONVERT_BCD2BIN(__LL_RTC_GET_MINUTE(t));
	time->second  = (uint8_t)__LL_RTC_CONVERT_BCD2BIN(__LL_RTC_GET_SECOND(t));
	time->weekday = (uint8_t)__LL_RTC_GET_WEEKDAY(d);
	time->day     = (uint8_t)__LL_RTC_CONVERT_BCD2BIN(__LL_RTC_GET_DAY(d));
	time->month   = (uint8_t)__LL_RTC_CONVERT_BCD2BIN(__LL_RTC_GET_MONTH(d));
	time->year    = (uint16_t)(2000U + __LL_RTC_CONVERT_BCD2BIN(__LL_RTC_GET_YEAR(d)));
	return MINI_OK;
}

/**
 * @brief 设置 RTC 闹钟
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 alarm==NULL 返回 MINI_ERR_INVAL; 写入闹钟时间并使能闹钟中断; 注意 VFS 路径传入 cb 可能为 NULL, 必须允许 cb==NULL。
 *        - 不应做: 不得在 cb==NULL 时解引用空回调或拒绝设置闹钟。
 */
mt_err_t hal_rtc_set_alarm(struct hal_rtc_dev *pdev, const struct hal_rtc_time *alarm,
			   hal_rtc_alarm_cb_t cb, void *user)
{
	if (!pdev || !alarm || !pdev->hw_open || !pdev->cfg.rtc)
	{
		return MINI_ERR_INVAL;
	}
	if (alarm->hour > 23U || alarm->minute > 59U || alarm->second > 59U || alarm->day > 31U)
	{
		return MINI_ERR_INVAL;
	}

	RTC_TypeDef *rtc = (RTC_TypeDef *)pdev->cfg.rtc;
	pdev->alarm_cb	 = cb; /* 允许 cb == NULL */
	pdev->alarm_user = user;
	s_active_rtc	 = pdev;

	LL_RTC_DisableWriteProtection(rtc);
	LL_RTC_ALMA_Disable(rtc);

	uint32_t guard = F407_RTC_GUARD_LIMIT;
	while (LL_RTC_IsActiveFlag_ALRAW(rtc) == 0U)
	{
		if (--guard == 0U)
		{
			LL_RTC_EnableWriteProtection(rtc);
			return MINI_ERR_TIMEOUT;
		}
	}

	LL_RTC_ClearFlag_ALRA(rtc);
	LL_RTC_ALMA_ConfigTime(
		rtc, LL_RTC_ALMA_TIME_FORMAT_AM, __LL_RTC_CONVERT_BIN2BCD(alarm->hour),
		__LL_RTC_CONVERT_BIN2BCD(alarm->minute), __LL_RTC_CONVERT_BIN2BCD(alarm->second));
	if (alarm->day >= 1U)
	{
		LL_RTC_ALMA_DisableWeekday(rtc);
		LL_RTC_ALMA_SetDay(rtc, __LL_RTC_CONVERT_BIN2BCD(alarm->day));
		LL_RTC_ALMA_SetMask(rtc, LL_RTC_ALMA_MASK_NONE);
	}
	else
	{
		LL_RTC_ALMA_SetMask(rtc, LL_RTC_ALMA_MASK_DATEWEEKDAY);
	}

	LL_RTC_ALMA_Enable(rtc);
	LL_RTC_EnableIT_ALRA(rtc);
	LL_RTC_EnableWriteProtection(rtc);

	/* STM32F4 RTC Alarm 通过 EXTI Line 17 路由到 NVIC */
	LL_EXTI_ClearFlag_0_31(LL_EXTI_LINE_17);
	LL_EXTI_EnableRisingTrig_0_31(LL_EXTI_LINE_17);
	LL_EXTI_EnableIT_0_31(LL_EXTI_LINE_17);

	if (pdev->cfg.irqn >= 0)
	{
		NVIC_SetPriority((IRQn_Type)pdev->cfg.irqn, pdev->cfg.irq_priority);
		NVIC_EnableIRQ((IRQn_Type)pdev->cfg.irqn);
	}
	return MINI_OK;
}

/**
 * @brief 取消 RTC 闹钟
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭闹钟使能与中断并清除挂起标志。
 *        - 不应做: 不得停掉 RTC 主计时器。
 */
mt_err_t hal_rtc_cancel_alarm(struct hal_rtc_dev *pdev)
{
	if (!pdev || !pdev->hw_open || !pdev->cfg.rtc)
	{
		return MINI_ERR_INVAL;
	}

	RTC_TypeDef *rtc = (RTC_TypeDef *)pdev->cfg.rtc;
	LL_RTC_DisableWriteProtection(rtc);
	LL_RTC_DisableIT_ALRA(rtc);
	LL_RTC_ALMA_Disable(rtc);
	LL_RTC_ClearFlag_ALRA(rtc);
	LL_RTC_EnableWriteProtection(rtc);

	LL_EXTI_DisableIT_0_31(LL_EXTI_LINE_17);
	LL_EXTI_ClearFlag_0_31(LL_EXTI_LINE_17);
	pdev->alarm_cb	 = NULL;
	pdev->alarm_user = NULL;
	return MINI_OK;
}

/**
 * @brief 设置周期性唤醒定时器
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 seconds==0 返回 MINI_ERR_INVAL; 先关唤醒定时器、清标志、写重载值并重新使能唤醒中断。
 *        - 不应做: 不得在未关闭 WUTE 前直接改写重载寄存器。
 */
mt_err_t hal_rtc_set_wakeup_timer(struct hal_rtc_dev *pdev, uint32_t seconds)
{
	if (!pdev || !pdev->hw_open || !pdev->cfg.rtc || seconds == 0U || seconds > 65536U)
	{
		return MINI_ERR_INVAL;
	}

	RTC_TypeDef *rtc = (RTC_TypeDef *)pdev->cfg.rtc;
	LL_RTC_DisableWriteProtection(rtc);
	LL_RTC_WAKEUP_Disable(rtc);

	uint32_t guard = F407_RTC_GUARD_LIMIT;
	while (LL_RTC_IsActiveFlag_WUTW(rtc) == 0U)
	{
		if (--guard == 0U)
		{
			LL_RTC_EnableWriteProtection(rtc);
			return MINI_ERR_TIMEOUT;
		}
	}

	LL_RTC_WAKEUP_SetClock(rtc, LL_RTC_WAKEUPCLOCK_CKSPRE);
	LL_RTC_WAKEUP_SetAutoReload(rtc, seconds - 1U);
	LL_RTC_ClearFlag_WUT(rtc);
	LL_RTC_EnableIT_WUT(rtc);
	LL_RTC_WAKEUP_Enable(rtc);
	LL_RTC_EnableWriteProtection(rtc);

	LL_EXTI_ClearFlag_0_31(LL_EXTI_LINE_22);
	LL_EXTI_EnableRisingTrig_0_31(LL_EXTI_LINE_22);
	LL_EXTI_EnableIT_0_31(LL_EXTI_LINE_22);
	return MINI_OK;
}

/**
 * @brief 取消周期性唤醒定时器
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭唤醒定时器使能与中断并清标志。
 *        - 不应做: 不得影响 RTC 主日历走时或闹钟配置。
 */
mt_err_t hal_rtc_cancel_wakeup_timer(struct hal_rtc_dev *pdev)
{
	if (!pdev || !pdev->hw_open || !pdev->cfg.rtc)
	{
		return MINI_ERR_INVAL;
	}

	RTC_TypeDef *rtc = (RTC_TypeDef *)pdev->cfg.rtc;
	LL_RTC_DisableWriteProtection(rtc);
	LL_RTC_DisableIT_WUT(rtc);
	LL_RTC_WAKEUP_Disable(rtc);
	LL_RTC_ClearFlag_WUT(rtc);
	LL_RTC_EnableWriteProtection(rtc);

	LL_EXTI_DisableIT_0_31(LL_EXTI_LINE_22);
	LL_EXTI_ClearFlag_0_31(LL_EXTI_LINE_22);
	return MINI_OK;
}

/**
 * @brief 安全停机路径强制停止 RTC 闹钟/唤醒输出
 * @note  平台内部约定:
 *        - 应做: 在安全停机/低功耗异常路径下立即屏蔽 RTC 闹钟与唤醒中断输出。
 *        - 不应做: 不得擦除日历时间或阻塞等待外部晶振稳定。
 */
mt_err_t hal_rtc_force_stop(void)
{
	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_PWR);
	LL_PWR_EnableBkUpAccess();

	LL_RTC_DisableWriteProtection(RTC);
	LL_RTC_DisableIT_ALRA(RTC);
	LL_RTC_DisableIT_WUT(RTC);
	LL_RTC_ALMA_Disable(RTC);
	LL_RTC_WAKEUP_Disable(RTC);
	LL_RTC_ClearFlag_ALRA(RTC);
	LL_RTC_ClearFlag_WUT(RTC);
	LL_RTC_EnableWriteProtection(RTC);
	return MINI_OK;
}
