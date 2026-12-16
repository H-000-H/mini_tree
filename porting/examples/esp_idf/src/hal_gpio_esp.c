/**
 * @file hal_gpio_esp.c
 * @brief ESP 全系列 GPIO HAL (基于 ESP-IDF driver/gpio.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - ESP 全系列 无端口基地址/时钟概念, port/clk_bus 不使用, pin 直接承载 gpio_num_t (0..48)
 *        - 速度档映射至 gpio_set_drive_capability() / gpio_get_drive_capability() (0..3 -> GPIO_DRIVE_CAP_*)
 *        - fast_set_level / fast_get_level / fast_toggle 直接委托 gpio_set_level() / gpio_get_level()
 *        - deinit 仅复位目标单脚 (gpio_reset_pin 或 deinit_mode/deinit_pull), 不影响其他引脚
 *
 * +---------------------------------------------------------------------------------+
 * | VFS (vfs-gpio.c) DTS -> HAL 字段映射                                            |
 * +------+-------------------------------------+------------------------------------+
 * | 级别 | DTS 属性                            | HAL 配置字段                       |
 * +------+-------------------------------------+------------------------------------+
 * | 必选 | gpio-port / gpio-pin / gpio-clk     | pdev.{port,pin,clk_bus}            |
 * | 必选 | gpio-mode / gpio-pull               | cfg.{mode,pull}                    |
 * | 可选 | gpio-speed / gpio-otype / gpio-af   | cfg.{speed,output_type,af}         |
 * | 可选 | gpio-intr / gpio-deinit-{mode,pull} | cfg.{intr,deinit_mode,deinit_pull} |
 * | 可选 | default-level                       | VFS init 后自动设初始电平          |
 * +------+-------------------------------------+------------------------------------+
 */

#include "hal_gpio.h"

#include "compiler_compat.h"
#include "driver/gpio.h"
#include "status.h"

/* -------------------------------------------------------------------------- */
/* 内部辅助                                                                    */
/* -------------------------------------------------------------------------- */

static bool esp_gpio_valid(const hal_gpio_dev_t *pdev)
{
	return (pdev != NULL) && GPIO_IS_VALID_GPIO((gpio_num_t)pdev->pin);
}

/* -------------------------------------------------------------------------- */
/* fast path                                                                   */
/* -------------------------------------------------------------------------- */

mt_err_t hal_gpio_fast_set_level(hal_gpio_dev_t *pdev, int level)
{
	if (!esp_gpio_valid(pdev))
		return MINI_ERR_INVAL;

	if (gpio_set_level((gpio_num_t)pdev->pin, (level != HAL_GPIO_LOW_LEVEL) ? 1U : 0U) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

mt_err_t hal_gpio_fast_get_level(hal_gpio_dev_t *pdev, int *level_out)
{
	if (!esp_gpio_valid(pdev) || (level_out == NULL))
		return MINI_ERR_INVAL;

	*level_out = (gpio_get_level((gpio_num_t)pdev->pin) != 0) ? HAL_GPIO_HIGH_LEVEL
								  : HAL_GPIO_LOW_LEVEL;
	return MINI_OK;
}

mt_err_t hal_gpio_fast_toggle(hal_gpio_dev_t *pdev)
{
	int cur;

	if (!esp_gpio_valid(pdev))
		return MINI_ERR_INVAL;

	cur = gpio_get_level((gpio_num_t)pdev->pin);
	if (gpio_set_level((gpio_num_t)pdev->pin, (cur != 0) ? 0U : 1U) != ESP_OK)
		return MINI_ERR_IO;
	return MINI_OK;
}

/* -------------------------------------------------------------------------- */
/* 初始化与运行时配置                                                          */
/* -------------------------------------------------------------------------- */

mt_err_t hal_gpio_init(hal_gpio_dev_t *pdev)
{
	gpio_config_t io_conf;
	gpio_num_t    pin;

	if (!esp_gpio_valid(pdev) || !pdev->is_used)
		return MINI_ERR_INVAL;

	pin = (gpio_num_t)pdev->pin;
	MINI_IGNORE_RESULT(gpio_reset_pin(pin));

	MINI_IGNORE_RESULT(mini_mem_set(&io_conf, 0, sizeof(io_conf)));
	io_conf.intr_type    = (gpio_int_type_t)pdev->cfg.intr;
	io_conf.mode	     = (gpio_mode_t)pdev->cfg.mode;
	io_conf.pin_bit_mask = (1ULL << (uint32_t)pin);
	io_conf.pull_up_en   = GPIO_PULLUP_DISABLE;
	io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;

	if (gpio_config(&io_conf) != ESP_OK)
		return MINI_ERR_IO;

	if (gpio_set_pull_mode(pin, (gpio_pull_mode_t)pdev->cfg.pull) != ESP_OK)
		return MINI_ERR_IO;

	if ((pdev->cfg.speed > 0U) && (pdev->cfg.speed < (uint32_t)GPIO_DRIVE_CAP_MAX) &&
	    GPIO_IS_VALID_OUTPUT_GPIO(pin))
	{
		MINI_IGNORE_RESULT(gpio_set_drive_capability(pin, (gpio_drive_cap_t)pdev->cfg.speed));
	}

	return MINI_OK;
}

mt_err_t hal_gpio_deinit(hal_gpio_dev_t *pdev)
{
	gpio_num_t pin;

	if (!esp_gpio_valid(pdev) || !pdev->is_used)
		return MINI_ERR_INVAL;

	pin = (gpio_num_t)pdev->pin;
	if (pdev->cfg.deinit_mode != 0U)
	{
		if (gpio_set_direction(pin, (gpio_mode_t)pdev->cfg.deinit_mode) != ESP_OK)
			return MINI_ERR_IO;
	}
	else
	{
		MINI_IGNORE_RESULT(gpio_reset_pin(pin));
	}

	if (pdev->cfg.deinit_pull != 0U)
	{
		if (gpio_set_pull_mode(pin, (gpio_pull_mode_t)pdev->cfg.deinit_pull) != ESP_OK)
			return MINI_ERR_IO;
	}

	pdev->is_used = false;
	return MINI_OK;
}

mt_err_t hal_gpio_set_mode(hal_gpio_dev_t *pdev, uint32_t mode)
{
	if (!esp_gpio_valid(pdev) || !pdev->is_used)
		return MINI_ERR_INVAL;

	if (gpio_set_direction((gpio_num_t)pdev->pin, (gpio_mode_t)mode) != ESP_OK)
		return MINI_ERR_IO;
	pdev->cfg.mode = mode;
	return MINI_OK;
}

mt_err_t hal_gpio_get_mode(hal_gpio_dev_t *pdev, uint32_t *mode)
{
	if (!esp_gpio_valid(pdev) || (mode == NULL))
		return MINI_ERR_INVAL;

	*mode = pdev->cfg.mode;
	return MINI_OK;
}

mt_err_t hal_gpio_set_pull(hal_gpio_dev_t *pdev, uint32_t pull)
{
	if (!esp_gpio_valid(pdev) || !pdev->is_used)
		return MINI_ERR_INVAL;

	if (gpio_set_pull_mode((gpio_num_t)pdev->pin, (gpio_pull_mode_t)pull) != ESP_OK)
		return MINI_ERR_IO;
	pdev->cfg.pull = pull;
	return MINI_OK;
}

mt_err_t hal_gpio_get_pull(hal_gpio_dev_t *pdev, uint32_t *pull)
{
	if (!esp_gpio_valid(pdev) || (pull == NULL))
		return MINI_ERR_INVAL;

	*pull = pdev->cfg.pull;
	return MINI_OK;
}

mt_err_t hal_gpio_set_speed(hal_gpio_dev_t *pdev, uint32_t speed)
{
	if (!esp_gpio_valid(pdev) || !pdev->is_used)
		return MINI_ERR_INVAL;
	if (speed >= (uint32_t)GPIO_DRIVE_CAP_MAX)
		return MINI_ERR_INVAL;
	if (!GPIO_IS_VALID_OUTPUT_GPIO((gpio_num_t)pdev->pin))
		return MINI_ERR_NOTSUPP;

	if (gpio_set_drive_capability((gpio_num_t)pdev->pin, (gpio_drive_cap_t)speed) != ESP_OK)
		return MINI_ERR_IO;
	pdev->cfg.speed = speed;
	return MINI_OK;
}

mt_err_t hal_gpio_get_speed(hal_gpio_dev_t *pdev, uint32_t *speed)
{
	gpio_drive_cap_t cap = GPIO_DRIVE_CAP_DEFAULT;

	if (!esp_gpio_valid(pdev) || (speed == NULL))
		return MINI_ERR_INVAL;
	if (!GPIO_IS_VALID_OUTPUT_GPIO((gpio_num_t)pdev->pin))
		return MINI_ERR_NOTSUPP;

	if (gpio_get_drive_capability((gpio_num_t)pdev->pin, &cap) != ESP_OK)
		return MINI_ERR_IO;
	*speed = (uint32_t)cap;
	return MINI_OK;
}

mt_err_t hal_gpio_set_output_type(hal_gpio_dev_t *pdev, uint32_t output_type)
{
	gpio_mode_t mode;

	if (!esp_gpio_valid(pdev) || !pdev->is_used)
		return MINI_ERR_INVAL;

	mode = (output_type != 0U) ? GPIO_MODE_OUTPUT_OD : GPIO_MODE_OUTPUT;
	if (gpio_set_direction((gpio_num_t)pdev->pin, mode) != ESP_OK)
		return MINI_ERR_IO;
	pdev->cfg.output_type = output_type;
	pdev->cfg.mode	      = (uint32_t)mode;
	return MINI_OK;
}

mt_err_t hal_gpio_get_output_type(hal_gpio_dev_t *pdev, uint32_t *output_type)
{
	if (!esp_gpio_valid(pdev) || (output_type == NULL))
		return MINI_ERR_INVAL;

	*output_type = pdev->cfg.output_type;
	return MINI_OK;
}

mt_err_t hal_gpio_set_af(hal_gpio_dev_t *pdev, uint32_t af)
{
	if (!esp_gpio_valid(pdev) || !pdev->is_used)
		return MINI_ERR_INVAL;

	/* ESP 全系列 外设复用由各外设驱动经 GPIO Matrix 绑定, 此处仅缓存 af */
	pdev->cfg.af = af;
	return MINI_OK;
}

mt_err_t hal_gpio_get_af(hal_gpio_dev_t *pdev, uint32_t *af)
{
	if (!esp_gpio_valid(pdev) || (af == NULL))
		return MINI_ERR_INVAL;

	*af = pdev->cfg.af;
	return MINI_OK;
}

mt_err_t hal_gpio_set_af_mode(hal_gpio_dev_t *pdev, uint32_t af)
{
	return hal_gpio_set_af(pdev, af);
}
