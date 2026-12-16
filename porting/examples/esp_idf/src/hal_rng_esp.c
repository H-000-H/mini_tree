/**
 * @file hal_rng_esp.c
 * @brief ESP 全系列 硬件真随机数 RNG HAL (基于 ESP-IDF esp_random.h 官方库函数)
 * @note  ESP 全系列 移植要点:
 *        - 直接委托硬件 TRNG 官方函数 esp_random() / esp_fill_random()
 *        - Wi-Fi / BT 射频或 SAR ADC 启用时由芯片硬件熵源自动注入真随机熵
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件真随机数入口)               |
 * +----------------------------------------------------------------------+
 */

#include "hal_rng.h"

#include "compiler_compat.h"
#include "esp_random.h"
#include "status.h"

static bool s_rng_inited = false;

mt_err_t hal_rng_init(void)
{
	s_rng_inited = true;
	return MINI_OK;
}

mt_err_t hal_rng_deinit(void)
{
	s_rng_inited = false;
	return MINI_OK;
}

mt_err_t hal_rng_read(void *buf, size_t len)
{
	if ((buf == NULL) || (len == 0U))
		return MINI_ERR_INVAL;

	if (!s_rng_inited)
		s_rng_inited = true;

	esp_fill_random(buf, len);
	return MINI_OK;
}

mt_err_t hal_rng_u32(uint32_t *out)
{
	if (out == NULL)
		return MINI_ERR_INVAL;

	if (!s_rng_inited)
		s_rng_inited = true;

	*out = esp_random();
	return MINI_OK;
}
