/**
 * @file hal_rtc.c
 * @brief CH32V307 实时时钟 RTC HAL (基于 WCH SPL ch32v30x_rtc / bkp / pwr)
 * @note  CH32V307 移植要点:
 *        - CH32 为 F1 型 32 位秒计数器 (单级 20 位预分频), 内部用 Unix 纪元 (1970) 互转日历
 *        - BKP_DR10==0xA5A5 时保留掉电走时; 无独立 WUT 寄存器, wakeup_timer 返回 NOTSUPP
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

#include "ch32v30x_bkp.h"
#include "ch32v30x_pwr.h"
#include "ch32v30x_rcc.h"
#include "ch32v30x_rtc.h"
#include "core_riscv.h"
#include "mini_time.h"
#include "status.h"
#include <stdbool.h>

#define RTC_BKP_INIT_REG BKP_DR10
#define RTC_BKP_INIT_MAGIC 0xA5A5U
#define RTC_CLK_TIMEOUT_MS 500U
#define RTC_OP_TIMEOUT_MS 100U

/* 判断公历闰年 */
static bool rtc_is_leap_year(uint16_t y)
{
	return ((y % 4U) == 0U) && (((y % 100U) != 0U) || ((y % 400U) == 0U));
}

/* 返回指定年月的天数 */
static uint8_t rtc_days_in_month(uint16_t y, uint8_t m)
{
	static const uint8_t days[12] = {31U, 28U, 31U, 30U, 31U, 30U,
					 31U, 31U, 30U, 31U, 30U, 31U};

	if ((m < 1U) || (m > 12U))
		return 0U;
	if ((m == 2U) && rtc_is_leap_year(y))
		return 29U;
	return days[m - 1U];
}

/* 校验日历结构体各字段范围合法性 */
static bool rtc_time_is_valid(const struct hal_rtc_time *t)
{
	if ((t->year < 1970U) || (t->year > 2105U))
		return false;
	if ((t->month < 1U) || (t->month > 12U))
		return false;
	if ((t->day < 1U) || (t->day > rtc_days_in_month(t->year, t->month)))
		return false;
	if ((t->hour > 23U) || (t->minute > 59U) || (t->second > 59U))
		return false;
	return true;
}

/* 将日历时间转换为 1970 纪元秒数 */
static uint32_t rtc_time_to_epoch(const struct hal_rtc_time *t)
{
	uint32_t days = 0U;

	for (uint16_t y = 1970U; y < t->year; y++)
		days += rtc_is_leap_year(y) ? 366U : 365U;

	for (uint8_t m = 1U; m < t->month; m++)
		days += rtc_days_in_month(t->year, m);

	days += (uint32_t)(t->day - 1U);
	return days * 86400U + (uint32_t)t->hour * 3600U + (uint32_t)t->minute * 60U +
	       (uint32_t)t->second;
}

/* 将 1970 纪元秒数解包为日历时间与星期 */
static void rtc_epoch_to_time(uint32_t sec, struct hal_rtc_time *t)
{
	uint32_t days	  = sec / 86400U;
	uint32_t rem	  = sec % 86400U;
	uint16_t year	  = 1970U;
	uint8_t	 month	  = 1U;
	uint32_t weekday0 = (days + 3U) % 7U; /* 1970-01-01 为周四, +3 后 mod 7 得周一=0..周日=6 */

	while (true)
	{
		uint32_t ydays = rtc_is_leap_year(year) ? 366U : 365U;
		if (days < ydays)
			break;
		days -= ydays;
		year++;
	}

	while (month <= 12U)
	{
		uint32_t mdays = rtc_days_in_month(year, month);
		if (days < mdays)
			break;
		days -= mdays;
		month++;
	}

	t->year	   = year;
	t->month   = month;
	t->day	   = (uint8_t)(days + 1U);
	t->hour	   = (uint8_t)(rem / 3600U);
	t->minute  = (uint8_t)((rem % 3600U) / 60U);
	t->second  = (uint8_t)(rem % 60U);
	t->weekday = (uint8_t)(weekday0 + 1U);
}

/* 有界等待上一次 RTC 寄存器写操作完成 (RTOFF) */
static mt_err_t rtc_wait_last_task(void)
{
	uint32_t start = mini_time_ms();

	while (RTC_GetFlagStatus(RTC_FLAG_RTOFF) == RESET)
	{
		if ((uint32_t)(mini_time_ms() - start) >= RTC_OP_TIMEOUT_MS)
			return MINI_ERR_TIMEOUT;
	}
	return MINI_OK;
}

/* 有界等待 RTC 影子寄存器与 APB 时钟同步 (RSF) */
static mt_err_t rtc_wait_synchro(void)
{
	uint32_t start = mini_time_ms();

	RTC_ClearFlag(RTC_FLAG_RSF);
	while (RTC_GetFlagStatus(RTC_FLAG_RSF) == RESET)
	{
		if ((uint32_t)(mini_time_ms() - start) >= RTC_OP_TIMEOUT_MS)
			return MINI_ERR_TIMEOUT;
	}
	return MINI_OK;
}

/* 启动指定 RTC 时钟源 (LSE/LSI) 并有界等待就绪 */
static mt_err_t rtc_start_osc(uint32_t clk_src)
{
	uint32_t start = mini_time_ms();

	if (clk_src == RCC_RTCCLKSource_LSI)
	{
		RCC_LSICmd(ENABLE);
		while (RCC_GetFlagStatus(RCC_FLAG_LSIRDY) == RESET)
		{
			if ((uint32_t)(mini_time_ms() - start) >= RTC_CLK_TIMEOUT_MS)
				return MINI_ERR_TIMEOUT;
		}
	}
	else if (clk_src == RCC_RTCCLKSource_LSE)
	{
		RCC_LSEConfig(RCC_LSE_ON);
		while (RCC_GetFlagStatus(RCC_FLAG_LSERDY) == RESET)
		{
			if ((uint32_t)(mini_time_ms() - start) >= RTC_CLK_TIMEOUT_MS)
				return MINI_ERR_TIMEOUT;
		}
	}
	return MINI_OK;
}

/**
 * @brief 初始化 RTC 对象 (probe 阶段调用, 仅绑定与缓存配置)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL; 缓存 cfg 到 pdev。
 *        - 不应做: 不得在此重置已有备份域时间 (如果上电前 RTC 已在走时, 应保留掉电走时连续性)。
 */
mt_err_t hal_rtc_init(struct hal_rtc_dev *pdev, const struct hal_rtc_config *cfg)
{
	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;

	while (pdev->hw_open > 0)
		(void)hal_rtc_close(pdev);

	pdev->cfg	 = *cfg;
	pdev->hw_open	 = 0;
	pdev->alarm_cb	 = NULL;
	pdev->alarm_user = NULL;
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
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	while (pdev->hw_open > 0)
		(void)hal_rtc_close(pdev);

	pdev->hw_open	 = 0;
	pdev->alarm_cb	 = NULL;
	pdev->alarm_user = NULL;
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
	uint32_t clk_src;
	uint32_t prescaler;
	mt_err_t ret;

	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (pdev->hw_open > 0)
	{
		pdev->hw_open++;
		return MINI_OK;
	}

	RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR | RCC_APB1Periph_BKP, ENABLE);
	PWR_BackupAccessCmd(ENABLE);

	/* 备份域已有初始化魔数则保留掉电走时, 跳过复位仅做影子寄存器同步 */
	if (BKP_ReadBackupRegister(RTC_BKP_INIT_REG) != RTC_BKP_INIT_MAGIC)
	{
		BKP_DeInit();

		/* DTS 直投时钟源优先, 0 回落 LSE */
		clk_src = (pdev->cfg.clk_source != 0U) ? pdev->cfg.clk_source
						       : RCC_RTCCLKSource_LSE;
		ret	= rtc_start_osc(clk_src);
		if (ret != MINI_OK)
			return ret;

		RCC_RTCCLKConfig(clk_src);
		RCC_RTCCLKCmd(ENABLE);

		ret = rtc_wait_last_task();
		if (ret != MINI_OK)
			return ret;
		ret = rtc_wait_synchro();
		if (ret != MINI_OK)
			return ret;

		/* CH32 为单级 20 位预分频: DTS 给了直接用, 都没给默认 32767 (LSE 1Hz) */
		if ((pdev->cfg.async_prediv != 0U) && (pdev->cfg.sync_prediv != 0U))
			prescaler = (pdev->cfg.async_prediv + 1U) * (pdev->cfg.sync_prediv + 1U) - 1U;
		else if (pdev->cfg.async_prediv != 0U)
			prescaler = pdev->cfg.async_prediv;
		else if (pdev->cfg.sync_prediv != 0U)
			prescaler = pdev->cfg.sync_prediv;
		else
			prescaler = 32767U;

		RTC_EnterConfigMode();
		RTC_SetPrescaler(prescaler);
		RTC_ExitConfigMode();

		ret = rtc_wait_last_task();
		if (ret != MINI_OK)
			return ret;

		BKP_WriteBackupRegister(RTC_BKP_INIT_REG, RTC_BKP_INIT_MAGIC);
	}
	else
	{
		ret = rtc_wait_synchro();
		if (ret != MINI_OK)
			return ret;
	}

	if (pdev->cfg.irqn >= 0)
	{
		NVIC_SetPriority((IRQn_Type)pdev->cfg.irqn, (uint8_t)pdev->cfg.irq_priority);
		NVIC_EnableIRQ((IRQn_Type)pdev->cfg.irqn);
	}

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
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (pdev->hw_open <= 0)
		return MINI_OK;

	pdev->hw_open--;
	if (pdev->hw_open == 0)
	{
		if (pdev->cfg.irqn >= 0)
			NVIC_DisableIRQ((IRQn_Type)pdev->cfg.irqn);
		RTC_ITConfig(RTC_IT_ALR, DISABLE);
	}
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
	mt_err_t ret;

	if ((pdev == NULL) || (time == NULL) || !rtc_time_is_valid(time))
		return MINI_ERR_INVAL;

	RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR | RCC_APB1Periph_BKP, ENABLE);
	PWR_BackupAccessCmd(ENABLE);

	ret = rtc_wait_last_task();
	if (ret != MINI_OK)
		return ret;

	/* 写 CNT/ALR/PRL 必须在 RTOFF=1 后进 CNF 模式, 退出后等 RTOFF 确认落盘 */
	RTC_EnterConfigMode();
	RTC_SetCounter(rtc_time_to_epoch(time));
	RTC_ExitConfigMode();

	ret = rtc_wait_last_task();
	if (ret != MINI_OK)
		return ret;

	BKP_WriteBackupRegister(RTC_BKP_INIT_REG, RTC_BKP_INIT_MAGIC);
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
	mt_err_t ret;

	if ((pdev == NULL) || (time == NULL))
		return MINI_ERR_INVAL;

	ret = rtc_wait_synchro();
	if (ret != MINI_OK)
		return ret;

	rtc_epoch_to_time(RTC_GetCounter(), time);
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
	mt_err_t ret;

	if ((pdev == NULL) || (alarm == NULL) || !rtc_time_is_valid(alarm))
		return MINI_ERR_INVAL;

	RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR | RCC_APB1Periph_BKP, ENABLE);
	PWR_BackupAccessCmd(ENABLE);

	ret = rtc_wait_last_task();
	if (ret != MINI_OK)
		return ret;

	RTC_ClearFlag(RTC_FLAG_ALR);
	RTC_EnterConfigMode();
	RTC_SetAlarm(rtc_time_to_epoch(alarm));
	RTC_ExitConfigMode();

	ret = rtc_wait_last_task();
	if (ret != MINI_OK)
		return ret;

	pdev->alarm_cb	 = cb;
	pdev->alarm_user = user;
	RTC_ITConfig(RTC_IT_ALR, ENABLE);
	return rtc_wait_last_task();
}

/**
 * @brief 取消 RTC 闹钟
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭闹钟使能与中断并清除挂起标志。
 *        - 不应做: 不得停掉 RTC 主计时器。
 */
mt_err_t hal_rtc_cancel_alarm(struct hal_rtc_dev *pdev)
{
	mt_err_t ret;

	if (pdev == NULL)
		return MINI_ERR_INVAL;

	ret = rtc_wait_last_task();
	if (ret != MINI_OK)
		return ret;

	RTC_ITConfig(RTC_IT_ALR, DISABLE);
	RTC_ClearFlag(RTC_FLAG_ALR);
	RTC_ClearITPendingBit(RTC_IT_ALR);
	pdev->alarm_cb	 = NULL;
	pdev->alarm_user = NULL;
	return rtc_wait_last_task();
}

/**
 * @brief 设置周期性唤醒定时器
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 seconds==0 返回 MINI_ERR_INVAL; 先关唤醒定时器、清标志、写重载值并重新使能唤醒中断。
 *        - 不应做: 不得在未关闭 WUTE 前直接改写重载寄存器。
 */
mt_err_t hal_rtc_set_wakeup_timer(struct hal_rtc_dev *pdev, uint32_t seconds)
{
	if ((pdev == NULL) || (seconds == 0U))
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 取消周期性唤醒定时器
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭唤醒定时器使能与中断并清标志。
 *        - 不应做: 不得影响 RTC 主日历走时或闹钟配置。
 */
mt_err_t hal_rtc_cancel_wakeup_timer(struct hal_rtc_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 安全停机路径强制停止 RTC 闹钟/唤醒输出
 * @note  平台内部约定:
 *        - 应做: 在安全停机/低功耗异常路径下立即屏蔽 RTC 闹钟与唤醒中断输出。
 *        - 不应做: 不得擦除日历时间或阻塞等待外部晶振稳定。
 */
mt_err_t hal_rtc_force_stop(void)
{
	RTC_ITConfig(RTC_IT_ALR | RTC_IT_SEC | RTC_IT_OW, DISABLE);
	RTC_ClearFlag(RTC_FLAG_ALR | RTC_FLAG_SEC | RTC_FLAG_OW);
	RTC_ClearITPendingBit(RTC_IT_ALR | RTC_IT_SEC | RTC_IT_OW);
	return MINI_OK;
}
