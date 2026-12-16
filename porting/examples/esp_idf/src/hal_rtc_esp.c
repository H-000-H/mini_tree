/**
 * @file hal_rtc_esp.c
 * @brief ESP 全系列 RTC HAL (基于 ESP-IDF sys/time.h + esp_timer.h + esp_sleep.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - 日历读写委托 ESP-IDF RTC 时钟后端 (gettimeofday / settimeofday + gmtime_r / mktime)
 *        - 闹钟由单次 esp_timer 驱动, 到点触发用户注册的 alarm_cb(pdev, user)
 *        - 唤醒定时器委托 esp_sleep_enable_timer_wakeup() / esp_sleep_disable_wakeup_source()
 *        - close 仅释放软件引用不停止系统 RTC 走时
 *
 * +---------------------------------------------------------------------+
 * | VFS (vfs-rtc.c) DTS -> HAL 字段映射                                 |
 * +------+----------------------------------------+---------------------+
 * | 级别 | DTS 属性                               | HAL 配置字段        |
 * +------+----------------------------------------+---------------------+
 * | 必选 | rtc-base                               | cfg.rtc             |
 * | 可选 | clk-source / async-prediv / sync-prediv| cfg.{clk_source,*}  |
 * | 可选 | format-24h / irqn / irq-priority       | cfg.{format_24h,*}  |
 * +------+----------------------------------------+---------------------+
 */

#include "hal_rtc.h"

#include "compiler_compat.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "status.h"
#include <sys/time.h>
#include <time.h>

static esp_timer_handle_t s_alarm_timer = NULL;
static struct hal_rtc_dev *s_alarm_dev	= NULL;

static void esp_rtc_alarm_cb(void *arg)
{
	struct hal_rtc_dev *pdev = (struct hal_rtc_dev *)arg;

	if ((pdev != NULL) && (pdev->alarm_cb != NULL))
		pdev->alarm_cb(pdev, pdev->alarm_user);
}

static bool esp_rtc_time_valid(const struct hal_rtc_time *t)
{
	if (t == NULL)
		return false;
	if ((t->year < 1970U) || (t->month < 1U) || (t->month > 12U))
		return false;
	if ((t->day < 1U) || (t->day > 31U))
		return false;
	if ((t->hour > 23U) || (t->minute > 59U) || (t->second > 59U))
		return false;
	return true;
}

static time_t esp_rtc_to_epoch(const struct hal_rtc_time *t)
{
	struct tm tm_val;

	MINI_IGNORE_RESULT(mini_mem_set(&tm_val, 0, sizeof(tm_val)));
	tm_val.tm_year = (int)t->year - 1900;
	tm_val.tm_mon  = (int)t->month - 1;
	tm_val.tm_mday = (int)t->day;
	tm_val.tm_hour = (int)t->hour;
	tm_val.tm_min  = (int)t->minute;
	tm_val.tm_sec  = (int)t->second;
	return mktime(&tm_val);
}

mt_err_t hal_rtc_init(struct hal_rtc_dev *pdev, const struct hal_rtc_config *cfg)
{
	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;

	if (s_alarm_dev == pdev)
		MINI_IGNORE_RESULT(hal_rtc_cancel_alarm(pdev));

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg = *cfg;
	return MINI_OK;
}

mt_err_t hal_rtc_deinit(struct hal_rtc_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (s_alarm_dev == pdev)
		MINI_IGNORE_RESULT(hal_rtc_cancel_alarm(pdev));

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	return MINI_OK;
}

mt_err_t hal_rtc_open(struct hal_rtc_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	pdev->hw_open++;
	return MINI_OK;
}

mt_err_t hal_rtc_close(struct hal_rtc_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (pdev->hw_open > 0)
		pdev->hw_open--;
	return MINI_OK;
}

mt_err_t hal_rtc_set_time(struct hal_rtc_dev *pdev, const struct hal_rtc_time *time_val)
{
	struct timeval tv;
	time_t	       sec;

	if ((pdev == NULL) || !esp_rtc_time_valid(time_val))
		return MINI_ERR_INVAL;

	sec = esp_rtc_to_epoch(time_val);
	if (sec < 0)
		return MINI_ERR_INVAL;

	tv.tv_sec  = sec;
	tv.tv_usec = 0;
	if (settimeofday(&tv, NULL) != 0)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_rtc_get_time(struct hal_rtc_dev *pdev, struct hal_rtc_time *time_val)
{
	struct timeval tv;
	struct tm      tm_val;

	if ((pdev == NULL) || (time_val == NULL))
		return MINI_ERR_INVAL;

	if (gettimeofday(&tv, NULL) != 0)
		return MINI_ERR_IO;
	if (gmtime_r(&tv.tv_sec, &tm_val) == NULL)
		return MINI_ERR_IO;

	time_val->year	  = (uint16_t)(tm_val.tm_year + 1900);
	time_val->month	  = (uint8_t)(tm_val.tm_mon + 1);
	time_val->day	  = (uint8_t)tm_val.tm_mday;
	time_val->hour	  = (uint8_t)tm_val.tm_hour;
	time_val->minute  = (uint8_t)tm_val.tm_min;
	time_val->second  = (uint8_t)tm_val.tm_sec;
	time_val->weekday = (uint8_t)((tm_val.tm_wday == 0) ? 7 : tm_val.tm_wday);
	return MINI_OK;
}

mt_err_t hal_rtc_set_alarm(struct hal_rtc_dev *pdev, const struct hal_rtc_time *alarm,
			   hal_rtc_alarm_cb_t cb, void *user)
{
	struct timeval now;
	time_t	       target;
	int64_t	       diff_sec;

	if ((pdev == NULL) || !esp_rtc_time_valid(alarm))
		return MINI_ERR_INVAL;

	if (gettimeofday(&now, NULL) != 0)
		return MINI_ERR_IO;

	target	 = esp_rtc_to_epoch(alarm);
	diff_sec = (int64_t)target - (int64_t)now.tv_sec;
	if (diff_sec <= 0)
		diff_sec = 1;

	MINI_IGNORE_RESULT(hal_rtc_cancel_alarm(pdev));

	pdev->alarm_cb	 = cb;
	pdev->alarm_user = user;
	s_alarm_dev	 = pdev;

	esp_timer_create_args_t args;
	MINI_IGNORE_RESULT(mini_mem_set(&args, 0, sizeof(args)));
	args.callback = esp_rtc_alarm_cb;
	args.arg      = pdev;
	args.name     = "mt_rtc_alarm";

	if (esp_timer_create(&args, &s_alarm_timer) != ESP_OK)
	{
		s_alarm_timer	 = NULL;
		s_alarm_dev	 = NULL;
		pdev->alarm_cb	 = NULL;
		pdev->alarm_user = NULL;
		return MINI_ERR_IO;
	}

	if (esp_timer_start_once(s_alarm_timer, (uint64_t)diff_sec * 1000000ULL) != ESP_OK)
	{
		MINI_IGNORE_RESULT(esp_timer_delete(s_alarm_timer));
		s_alarm_timer	 = NULL;
		s_alarm_dev	 = NULL;
		pdev->alarm_cb	 = NULL;
		pdev->alarm_user = NULL;
		return MINI_ERR_IO;
	}
	return MINI_OK;
}

mt_err_t hal_rtc_cancel_alarm(struct hal_rtc_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	if (s_alarm_timer != NULL)
	{
		MINI_IGNORE_RESULT(esp_timer_stop(s_alarm_timer));
		MINI_IGNORE_RESULT(esp_timer_delete(s_alarm_timer));
		s_alarm_timer = NULL;
	}
	pdev->alarm_cb	 = NULL;
	pdev->alarm_user = NULL;
	if (s_alarm_dev == pdev)
		s_alarm_dev = NULL;
	return MINI_OK;
}

mt_err_t hal_rtc_set_wakeup_timer(struct hal_rtc_dev *pdev, uint32_t seconds)
{
	if ((pdev == NULL) || (seconds == 0U))
		return MINI_ERR_INVAL;

	if (esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_rtc_cancel_wakeup_timer(struct hal_rtc_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER));
	return MINI_OK;
}

mt_err_t hal_rtc_force_stop(void)
{
	if (s_alarm_timer != NULL)
	{
		MINI_IGNORE_RESULT(esp_timer_stop(s_alarm_timer));
		MINI_IGNORE_RESULT(esp_timer_delete(s_alarm_timer));
		s_alarm_timer = NULL;
	}
	s_alarm_dev = NULL;
	MINI_IGNORE_RESULT(esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER));
	return MINI_OK;
}
