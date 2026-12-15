/**
 * @file hal_rng.c
 * @brief CH32V307 硬件真随机数 RNG HAL (基于 WCH SPL ch32v30x_rng)
 * @note  CH32V307 移植要点:
 *        - 硬件全片共享: 读取期临界区保护, 有界超时等待 DRDY, 遇 SECS/CECS 自动复位恢复
 *        - 支持任意字节长度 (含非 4 字节尾字节), 不回退软件伪随机
 *
 * +----------------------------------------------------------------------+
 * | HAL-Only: 无 VFS / 无 DTS (全局无状态硬件真随机数入口)               |
 * +----------------------------------------------------------------------+
 */

#include "hal_rng.h"

#include "ch32v30x_rcc.h"
#include "ch32v30x_rng.h"
#include "mini_critical.h"
#include "mini_time.h"
#include "status.h"
#include <stdbool.h>
#include <string.h>

#define RNG_READY_TIMEOUT_MS 100U

static bool s_rng_inited = false;

/* 临界区内有界等待 DRDY 并读取 32 位随机数 (异常时复位恢复) */
static mt_err_t rng_read_word_locked(uint32_t *out)
{
	uint32_t start = mini_time_ms();

	while (RNG_GetFlagStatus(RNG_FLAG_DRDY) == RESET)
	{
		if ((RNG_GetFlagStatus(RNG_FLAG_SECS) != RESET) ||
		    (RNG_GetFlagStatus(RNG_FLAG_CECS) != RESET))
		{
			/* 种子/时钟异常: 复位 RNG 状态尝试恢复 */
			RNG_ClearFlag(RNG_FLAG_SECS | RNG_FLAG_CECS);
			RNG_Cmd(DISABLE);
			RNG_Cmd(ENABLE);
		}
		if ((uint32_t)(mini_time_ms() - start) >= RNG_READY_TIMEOUT_MS)
			return MINI_ERR_TIMEOUT;
	}

	*out = RNG_GetRandomNumber();
	return MINI_OK;
}

/**
 * @file hal_rng.c
 * @author H-000-H
 * @brief RNG HAL 弱桩实现 (供板级 OBJECT 库强符号覆盖)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#include "hal_rng.h"

/**
 * @note 平台内部约定:
 *       - 应做: 打开 TRNG 外设时钟与使能硬件随机数发生器, 等首次种子/就绪标志稳定。
 *       - 不应做: 不要在此阻塞过久; 若硬件初始化失败返回 MINI_ERR_IO/TIMEOUT。
 */
mt_err_t hal_rng_init(void)
{
	uint32_t	 dummy;
	mt_err_t	 ret;
	mini_irq_state_t irq;

	irq = mini_critical_enter();
	RCC_AHBPeriphClockCmd(RCC_AHBPeriph_RNG, ENABLE);
	RNG_Cmd(ENABLE);
	/* 丢弃首个样本并确认硬件就绪 */
	ret = rng_read_word_locked(&dummy);
	if (ret == MINI_OK)
		s_rng_inited = true;
	mini_critical_exit(irq);

	return ret;
}

/**
 * @note 平台内部约定:
 *       - 应做: 关闭 TRNG 外设并关闭时钟以省电。
 *       - 不应做: 未初始化时调用不得崩溃, 幂等返回 MINI_OK。
 */
mt_err_t hal_rng_deinit(void)
{
	mini_irq_state_t irq;

	irq = mini_critical_enter();
	if (s_rng_inited)
	{
		RNG_Cmd(DISABLE);
		RCC_AHBPeriphClockCmd(RCC_AHBPeriph_RNG, DISABLE);
		s_rng_inited = false;
	}
	mini_critical_exit(irq);

	return MINI_OK;
}

/**
 * @note 平台内部约定:
 *       - 应做: 按 32 位 DRDY 轮询或 FIFO 读取并按字节写入 buf (处理非 4 字节对齐尾字节),
 *               内部加临界区/锁保证多任务并发安全; 若硬件报错(如时钟/种子错误)复位恢复或报错。
 *       - 不应做: 不要回退到软件伪随机 (软件回退由上层决策); 必须检查 buf != NULL 且 len > 0。
 */
mt_err_t hal_rng_read(void *buf, size_t len)
{
	uint8_t		*dst = (uint8_t *)buf;
	size_t		 off = 0U;
	mt_err_t	 ret = MINI_OK;
	mini_irq_state_t irq;

	if ((buf == NULL) || (len == 0U))
		return MINI_ERR_INVAL;

	irq = mini_critical_enter();
	if (!s_rng_inited)
	{
		RCC_AHBPeriphClockCmd(RCC_AHBPeriph_RNG, ENABLE);
		RNG_Cmd(ENABLE);
		s_rng_inited = true;
	}

	while (off < len)
	{
		uint32_t word = 0U;
		size_t	 n    = ((len - off) >= sizeof(word)) ? sizeof(word) : (len - off);

		ret = rng_read_word_locked(&word);
		if (ret != MINI_OK)
			break;

		(void)memcpy(dst + off, &word, n);
		off += n;
	}
	mini_critical_exit(irq);

	return ret;
}

/**
 * @note 平台内部约定:
 *       - 应做: 读取单个 32 位硬件随机数 (默认委托 hal_rng_read, 也可直接读 DR 寄存器)。
 *       - 不应做: 不可对 NULL 指针解引用。
 */
mt_err_t hal_rng_u32(uint32_t *out)
{
	if (out == NULL)
		return MINI_ERR_INVAL;
	return hal_rng_read(out, sizeof(*out));
}
