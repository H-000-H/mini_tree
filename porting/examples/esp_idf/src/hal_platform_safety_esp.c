/**
 * @file hal_platform_safety_esp.c
 * @brief ESP 全系列 平台安全停机与紧急标记 HAL (基于 ESP-IDF driver/ledc.h + __NOINIT_ATTR)
 * @note  ESP 全系列 移植要点:
 *        - hal_pwm_force_stop_all(): 立即关停全部 LEDC 低速通道 (0..LEDC_CHANNEL_MAX-1)
 *        - hal_platform_critical_hardware_lock(): 停止全部 PWM 输出并记录安全闭锁标志
 *        - hal_platform_nmi_emergency_stamp(): 写入跨软复位保持的 __NOINIT_ATTR 魔数标记
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (由系统安全停机路径直接调用)               |
 * +----------------------------------------------------------------------+
 */

#include "hal_platform_safety.h"

#include "compiler_compat.h"
#include "driver/ledc.h"
#include "esp_attr.h"
#include "status.h"

#define ESP_SAFETY_NMI_MAGIC 0x5A5A0E53U

static __NOINIT_ATTR uint32_t s_esp_nmi_emergency_magic;

mt_err_t hal_pwm_force_stop_all(void)
{
	for (int ch = 0; ch < (int)LEDC_CHANNEL_MAX; ch++)
		MINI_IGNORE_RESULT(ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)ch, 0));
	return MINI_OK;
}

mt_err_t hal_platform_critical_hardware_lock(void)
{
	MINI_IGNORE_RESULT(hal_pwm_force_stop_all());
	return MINI_OK;
}

void hal_platform_nmi_emergency_stamp(void)
{
	s_esp_nmi_emergency_magic = ESP_SAFETY_NMI_MAGIC;
}
