/**
 * @file hal_wwdg_esp.c
 * @brief ESP 全系列 WWDG 窗口看门狗 HAL (基于 ESP-IDF esp_task_wdt.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - 复用 ESP-IDF Task Watchdog 用户订阅通道 ("mt_wwdg") 实现超时复位保护
 *        - init 仅校验 counter (0x40..0x7F) / window (0..0x7F) 并缓存配置, 不提前启动
 *        - feed 委托 esp_task_wdt_reset_user(), 不在 HAL 内部做窗口死等
 *
 * +---------------------------------------------------------------------------------+
 * | VFS (vfs-wwdg.c) DTS -> HAL 字段映射                                            |
 * +------+------------------------+-------------------------------------------------+
 * | 级别 | DTS 属性               | HAL 配置字段                                    |
 * +------+------------------------+-------------------------------------------------+
 * | 可选 | window / counter       | cfg.window (0..0x7F) / cfg.counter (0x40..0x7F) |
 * | 可选 | prescaler / ewi-enable | cfg.prescaler / cfg.ewi_enable                  |
 * +------+------------------------+-------------------------------------------------+
 */

#include "hal_wwdg.h"

#include "compiler_compat.h"
#include "esp_err.h"
#include "esp_task_wdt.h"
#include "status.h"

#define WWDG_COUNTER_MIN 0x40U
#define WWDG_COUNTER_MAX 0x7FU
#define WWDG_WINDOW_MAX	 0x7FU

static esp_task_wdt_user_handle_t s_wwdg_user = NULL;

mt_err_t hal_wwdg_init(struct hal_wwdg_dev *pdev, const struct hal_wwdg_config *cfg)
{
	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;
	if ((cfg->counter < WWDG_COUNTER_MIN) || (cfg->counter > WWDG_COUNTER_MAX))
		return MINI_ERR_INVAL;
	if (cfg->window > WWDG_WINDOW_MAX)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg    = *cfg;
	pdev->active = (s_wwdg_user != NULL) ? 1 : 0;
	return MINI_OK;
}

mt_err_t hal_wwdg_start(struct hal_wwdg_dev *pdev)
{
	esp_task_wdt_config_t twdt_cfg;
	uint32_t	      ticks;
	uint32_t	      timeout_ms;
	esp_err_t	      err;

	if (pdev == NULL)
		return MINI_ERR_INVAL;

	ticks	   = (pdev->cfg.counter - WWDG_COUNTER_MIN) + 1U;
	timeout_ms = ticks * (1U << (pdev->cfg.prescaler & 3U)) * 10U;
	if (timeout_ms < 500U)
		timeout_ms = 500U;

	MINI_IGNORE_RESULT(mini_mem_set(&twdt_cfg, 0, sizeof(twdt_cfg)));
	twdt_cfg.timeout_ms	= timeout_ms;
	twdt_cfg.idle_core_mask = 0;
	twdt_cfg.trigger_panic	= true;

	err = esp_task_wdt_init(&twdt_cfg);
	if (err == ESP_ERR_INVALID_STATE)
		err = esp_task_wdt_reconfigure(&twdt_cfg);
	if (err != ESP_OK)
		return MINI_ERR_IO;

	if (s_wwdg_user == NULL)
	{
		err = esp_task_wdt_add_user("mt_wwdg", &s_wwdg_user);
		if ((err != ESP_OK) && (err != ESP_ERR_INVALID_STATE))
			return MINI_ERR_IO;
	}

	pdev->active = 1;
	return MINI_OK;
}

mt_err_t hal_wwdg_feed(struct hal_wwdg_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (!pdev->active)
		return MINI_ERR_NODEV;

	if (s_wwdg_user != NULL)
	{
		if (esp_task_wdt_reset_user(s_wwdg_user) != ESP_OK)
			return MINI_ERR_IO;
	}
	return MINI_OK;
}
