/**
 * @file hal_iwdg_esp.c
 * @brief ESP 全系列 IWDG HAL (基于 ESP-IDF esp_task_wdt.h 官方 Task WDT 库函数)
 * @note  ESP 全系列 移植要点:
 *        - 直接对接 ESP-IDF Task Watchdog (esp_task_wdt_init / reconfigure / add_user / reset_user)
 *        - 若系统已于启动期初始化 TWDT，自动走 esp_task_wdt_reconfigure() 热更新超时
 *        - 同时完整实现框架启动期 4 个钩子 (hal_iwdg_boot / feed / extend / restore)
 *
 * +-----------------------------------------------------------------------+
 * | VFS (vfs-iwdg.c) DTS -> HAL 字段映射                                  |
 * +------+--------------------+-------------------------------------------+
 * | 级别 | DTS 属性           | HAL 配置字段                              |
 * +------+--------------------+-------------------------------------------+
 * | 可选 | timeout-ms         | cfg.timeout_ms (默认 1000ms)              |
 * | 可选 | prescaler / reload | cfg.prer / cfg.rlr (0xFFFFFFFF=自动推算)  |
 * +------+--------------------+-------------------------------------------+
 */

#include "hal_iwdg.h"

#include "compiler_compat.h"
#include "esp_err.h"
#include "esp_task_wdt.h"
#include "status.h"

#define ESP_IWDG_LONG_TIMEOUT_MS 30000U

static esp_task_wdt_user_handle_t s_twdt_user = NULL;
static struct hal_iwdg_dev	  s_boot_dev;
static bool			  s_boot_active = false;

static mt_err_t esp_iwdg_apply_timeout(uint32_t timeout_ms)
{
	esp_task_wdt_config_t twdt_cfg;
	esp_err_t	      err;

	MINI_IGNORE_RESULT(mini_mem_set(&twdt_cfg, 0, sizeof(twdt_cfg)));
	twdt_cfg.timeout_ms	= timeout_ms;
	twdt_cfg.idle_core_mask = 0;
	twdt_cfg.trigger_panic	= true;

	err = esp_task_wdt_init(&twdt_cfg);
	if (err == ESP_ERR_INVALID_STATE)
		err = esp_task_wdt_reconfigure(&twdt_cfg);

	return (err == ESP_OK) ? MINI_OK : MINI_ERR_IO;
}

mt_err_t hal_iwdg_init(struct hal_iwdg_dev *pdev, const struct hal_iwdg_config *cfg)
{
	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;
	if (cfg->timeout_ms == 0U)
		return MINI_ERR_INVAL;

	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg		= *cfg;
	pdev->normal_timeout_ms = cfg->timeout_ms;
	pdev->active		= (s_twdt_user != NULL) ? 1 : 0;
	return MINI_OK;
}

mt_err_t hal_iwdg_start(struct hal_iwdg_dev *pdev)
{
	mt_err_t ret;

	if ((pdev == NULL) || (pdev->cfg.timeout_ms == 0U))
		return MINI_ERR_INVAL;

	ret = esp_iwdg_apply_timeout(pdev->cfg.timeout_ms);
	if (ret != MINI_OK)
		return ret;

	if (s_twdt_user == NULL)
	{
		esp_err_t err = esp_task_wdt_add_user("mt_iwdg", &s_twdt_user);
		if ((err != ESP_OK) && (err != ESP_ERR_INVALID_STATE))
			return MINI_ERR_IO;
	}

	pdev->active = 1;
	return MINI_OK;
}

mt_err_t hal_iwdg_feed(struct hal_iwdg_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (!pdev->active)
		return MINI_ERR_NODEV;

	if (s_twdt_user != NULL)
	{
		if (esp_task_wdt_reset_user(s_twdt_user) != ESP_OK)
			return MINI_ERR_IO;
	}
	return MINI_OK;
}

mt_err_t hal_iwdg_set_timeout_ms(struct hal_iwdg_dev *pdev, uint32_t timeout_ms)
{
	if ((pdev == NULL) || (timeout_ms == 0U))
		return MINI_ERR_INVAL;

	pdev->cfg.timeout_ms = timeout_ms;
	if (pdev->active)
		return esp_iwdg_apply_timeout(timeout_ms);
	return MINI_OK;
}

mt_err_t hal_iwdg_set_long_timeout(struct hal_iwdg_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	return hal_iwdg_set_timeout_ms(pdev, ESP_IWDG_LONG_TIMEOUT_MS);
}

mt_err_t hal_iwdg_restore_timeout(struct hal_iwdg_dev *pdev)
{
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (pdev->normal_timeout_ms == 0U)
		return MINI_ERR_INVAL;
	return hal_iwdg_set_timeout_ms(pdev, pdev->normal_timeout_ms);
}

/* -------------------------------------------------------------------------- */
/* 框架启动期钩子                                                              */
/* -------------------------------------------------------------------------- */

mt_err_t hal_iwdg_boot(uint32_t timeout_ms)
{
	struct hal_iwdg_config cfg;
	mt_err_t	       ret;

	if (s_boot_active)
		return MINI_OK;

	cfg.timeout_ms = (timeout_ms != 0U) ? timeout_ms : 5000U;
	cfg.prer       = 0xFFFFFFFFU;
	cfg.rlr	       = 0xFFFFFFFFU;

	ret = hal_iwdg_init(&s_boot_dev, &cfg);
	if (ret != MINI_OK)
		return ret;

	ret = hal_iwdg_start(&s_boot_dev);
	if (ret == MINI_OK)
		s_boot_active = true;
	return ret;
}

void hal_iwdg_boot_feed(void)
{
	if (s_boot_active)
		MINI_IGNORE_RESULT(hal_iwdg_feed(&s_boot_dev));
}

void hal_iwdg_boot_extend(void)
{
	if (s_boot_active)
		MINI_IGNORE_RESULT(hal_iwdg_set_long_timeout(&s_boot_dev));
}

void hal_iwdg_boot_restore(void)
{
	if (s_boot_active)
		MINI_IGNORE_RESULT(hal_iwdg_restore_timeout(&s_boot_dev));
}
