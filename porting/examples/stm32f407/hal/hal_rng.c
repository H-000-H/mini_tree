/**
 * @file hal_rng.c
 * @brief STM32F407ZGT6 硬件真随机数 (TRNG) HAL 强实现 (LL AHB2 时钟 + CMSIS RNG)
 *
 * 注意:
 *   - STM32F407 RNG 由 PLL48CLK (48MHz) 驱动，需确保 PLLQ 已使能并稳定。
 *   - 遇到 SECS/CECS 故障时自动按 RM0090 恢复流程复位 RNGEN 并重试。
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件真随机数入口)               |
 * +----------------------------------------------------------------------+
 */
#include "hal_rng.h"

#include "mini_critical.h"
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"

#define F407_RNG_WAIT_LIMIT 200000U
#define F407_RNG_RETRY_MAX 3U

static bool	s_rng_inited;
static uint32_t s_last_word;
static bool	s_has_last_word;

static mt_err_t rng_read_word_locked(uint32_t *word_out)
{
	for (uint32_t attempt = 0U; attempt < F407_RNG_RETRY_MAX; attempt++)
	{
		uint32_t guard = F407_RNG_WAIT_LIMIT;
		while ((RNG->SR & (RNG_SR_DRDY | RNG_SR_CECS | RNG_SR_SECS)) == 0U)
		{
			if (--guard == 0U)
			{
				return MINI_ERR_TIMEOUT;
			}
		}

		uint32_t sr = RNG->SR;
		if ((sr & (RNG_SR_CECS | RNG_SR_SECS | RNG_SR_CEIS | RNG_SR_SEIS)) != 0U)
		{
			/* 清除错误中断标志并重启 RNGEN (RM0090 推荐恢复序列) */
			RNG->SR &= ~(RNG_SR_CEIS | RNG_SR_SEIS);
			RNG->CR &= ~RNG_CR_RNGEN;
			RNG->CR |= RNG_CR_RNGEN;
			continue;
		}

		if ((sr & RNG_SR_DRDY) != 0U)
		{
			uint32_t val = RNG->DR;
			/* FIPS 140-2 要求连续两字不得相同 */
			if (s_has_last_word && val == s_last_word)
			{
				continue;
			}
			s_last_word	= val;
			s_has_last_word = true;
			*word_out	= val;
			return MINI_OK;
		}
	}
	return MINI_ERR_IO;
}

/**
 * @note 平台内部约定:
 *       - 应做: 打开 TRNG 外设时钟与使能硬件随机数发生器, 等首次种子/就绪标志稳定。
 *       - 不应做: 不要在此阻塞过久; 若硬件初始化失败返回 MINI_ERR_IO/TIMEOUT。
 */
mt_err_t hal_rng_init(void)
{
	mini_irq_state_t st = mini_critical_enter();
	LL_AHB2_GRP1_EnableClock(LL_AHB2_GRP1_PERIPH_RNG);
	RNG->SR &= ~(RNG_SR_CEIS | RNG_SR_SEIS);
	RNG->CR |= RNG_CR_RNGEN;

	/* 丢弃首个上电种子字并校验 TRNG 就绪 */
	uint32_t seed	= 0U;
	s_has_last_word = false;
	mt_err_t ret	= rng_read_word_locked(&seed);
	if (ret == MINI_OK)
	{
		s_rng_inited = true;
	}
	mini_critical_exit(st);
	return ret;
}

mt_err_t hal_rng_deinit(void)
{
	mini_irq_state_t st = mini_critical_enter();
	if (s_rng_inited)
	{
		RNG->CR &= ~RNG_CR_RNGEN;
		LL_AHB2_GRP1_DisableClock(LL_AHB2_GRP1_PERIPH_RNG);
		s_rng_inited	= false;
		s_has_last_word = false;
	}
	mini_critical_exit(st);
	return MINI_OK;
}

mt_err_t hal_rng_read(void *buf, size_t len)
{
	if (!buf || len == 0U)
	{
		return MINI_ERR_INVAL;
	}

	if (!s_rng_inited)
	{
		mt_err_t init_ret = hal_rng_init();
		if (init_ret != MINI_OK)
		{
			return init_ret;
		}
	}

	uint8_t *dst = (uint8_t *)buf;
	size_t	 off = 0U;

	while (off < len)
	{
		uint32_t	 w   = 0U;
		mini_irq_state_t st  = mini_critical_enter();
		mt_err_t	 ret = rng_read_word_locked(&w);
		mini_critical_exit(st);
		if (ret != MINI_OK)
		{
			return ret;
		}

		size_t chunk = len - off;
		if (chunk > 4U)
		{
			chunk = 4U;
		}
		for (size_t i = 0U; i < chunk; i++)
		{
			dst[off + i] = (uint8_t)(w >> (i * 8U));
		}
		off += chunk;
	}
	return MINI_OK;
}

mt_err_t hal_rng_u32(uint32_t *out)
{
	if (!out)
	{
		return MINI_ERR_INVAL;
	}
	return hal_rng_read(out, sizeof(*out));
}
