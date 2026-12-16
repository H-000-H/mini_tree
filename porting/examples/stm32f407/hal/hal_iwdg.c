/**
 * @file hal_iwdg.c
 * @brief STM32F407ZGT6 IWDG HAL 强实现 (LL_RCC LSI + CMSIS IWDG, 含框架启动期钩子)
 *
 * +------------------------------------------------------------------------+
 * | VFS (vfs-iwdg.c) DTS -> HAL 字段映射                                   |
 * +------+------------+----------------------------------------------------+
 * | 级别 | DTS 属性   | HAL 配置字段                                       |
 * +------+------------+----------------------------------------------------+
 * | 可选 | timeout-ms | cfg.timeout_ms (prer/rlr 缺省 0xFFFFFFFF 自动推算) |
 * +------+------------+----------------------------------------------------+
 */
#include "hal_iwdg.h"

#include "compiler_compat.h"
#include "stm32f4xx.h"
#include "stm32f4xx_ll_rcc.h"

#define F407_IWDG_KEY_RELOAD 0xAAAAU
#define F407_IWDG_KEY_ENABLE 0xCCCCU
#define F407_IWDG_KEY_WRITE 0x5555U
#define F407_IWDG_MAX_MS 32768U /* LSI ≈ 32kHz, PR=6 (/256), RLR=0xFFF */
#define F407_IWDG_SR_GUARD 100000U

static struct hal_iwdg_dev s_boot_iwdg;
static bool		   s_boot_iwdg_started;

static void iwdg_compute(uint32_t timeout_ms, uint32_t *prer, uint32_t *rlr)
{
	uint32_t best_pr  = 6U;
	uint32_t best_rl  = 0xFFFU;
	uint32_t best_err = 0xFFFFFFFFU;

	for (uint32_t pr = 0U; pr <= 6U; pr++)
	{
		uint32_t presc = 4U << pr;
		uint64_t ticks = ((uint64_t)timeout_ms * 32ULL) / (uint64_t)presc;
		if (ticks == 0ULL)
		{
			ticks = 1ULL;
		}
		if (ticks > 0x1000ULL)
		{
			continue;
		}

		uint32_t actual = (uint32_t)((ticks * (uint64_t)presc) / 32ULL);
		uint32_t err =
			(actual > timeout_ms) ? (actual - timeout_ms) : (timeout_ms - actual);
		if (err < best_err)
		{
			best_err = err;
			best_pr	 = pr;
			best_rl	 = (uint32_t)ticks - 1U;
		}
	}

	*prer = best_pr;
	*rlr  = best_rl;
}

static void iwdg_wait_sr_clear(uint32_t mask)
{
	uint32_t guard = F407_IWDG_SR_GUARD;
	while ((IWDG->SR & mask) != 0U)
	{
		if (--guard == 0U)
		{
			break;
		}
	}
}

static void iwdg_apply_regs(uint32_t prer, uint32_t rlr, bool enable)
{
	/* 确保 LSI 已开启 */
	if (!LL_RCC_LSI_IsReady())
	{
		LL_RCC_LSI_Enable();
		uint32_t guard = F407_IWDG_SR_GUARD;
		while (!LL_RCC_LSI_IsReady() && (--guard > 0U))
		{
		}
	}

	if (enable)
	{
		IWDG->KR = F407_IWDG_KEY_ENABLE;
	}
	IWDG->KR = F407_IWDG_KEY_WRITE;
	iwdg_wait_sr_clear(IWDG_SR_PVU);
	IWDG->PR = prer & 0x7U;
	iwdg_wait_sr_clear(IWDG_SR_RVU);
	IWDG->RLR = rlr & 0xFFFU;
	iwdg_wait_sr_clear(IWDG_SR_PVU | IWDG_SR_RVU);
	IWDG->KR = F407_IWDG_KEY_RELOAD;
}

/**
 * @brief 初始化独立看门狗参数 (probe 阶段调用, 暂不启动计数)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL; 缓存 cfg 及正常超时时间 (normal_timeout_ms),
 *          若 cfg->prer/rlr 为 0xFFFFFFFFU 则按 cfg->timeout_ms 自动换算分频与重载值。
 *        - 不应做: 不得在 init 内提前启动看门狗 (IWDG 一旦启动通常不可硬件停止, 启动时机由 vfs_iwdg_open 触发 hal_iwdg_start 控制)。
 */
mt_err_t hal_iwdg_init(struct hal_iwdg_dev *pdev, const struct hal_iwdg_config *cfg)
{
	if (!pdev || !cfg || cfg->timeout_ms == 0U)
	{
		return MINI_ERR_INVAL;
	}

	int was_active = pdev->active;
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg		= *cfg;
	pdev->normal_timeout_ms = cfg->timeout_ms;
	pdev->active		= was_active;
	if (cfg->prer == 0xFFFFFFFFU || cfg->rlr == 0xFFFFFFFFU)
	{
		iwdg_compute(cfg->timeout_ms, &pdev->cfg.prer, &pdev->cfg.rlr);
	}
	return MINI_OK;
}

/**
 * @brief 启动独立看门狗
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 解锁写保护、写入预分频与重载值、重载计数器并启动看门狗。
 *        - 不应做: 不得在启动后阻塞等待喂狗; 注意 VFS 仅在首次 open 时调用一次本函数, close 时不会停止硬件。
 */
mt_err_t hal_iwdg_start(struct hal_iwdg_dev *pdev)
{
	if (!pdev || pdev->cfg.timeout_ms == 0U)
	{
		return MINI_ERR_INVAL;
	}

	iwdg_apply_regs(pdev->cfg.prer, pdev->cfg.rlr, true);
	pdev->active = 1;
	return MINI_OK;
}

/**
 * @brief 喂狗 (重载计数器)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 直接写硬件重载键寄存器刷新计数。
 *        - 不应做: 不得在此重新修改分频/重载配置或关闭中断过长时间。
 */
mt_err_t hal_iwdg_feed(struct hal_iwdg_dev *pdev)
{
	if (!pdev || !pdev->active)
	{
		return MINI_ERR_NODEV;
	}
	IWDG->KR = F407_IWDG_KEY_RELOAD;
	return MINI_OK;
}

/**
 * @brief 运行期修改 IWDG 超时时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 timeout_ms==0 返回 MINI_ERR_INVAL; 重新计算分频/重载并写入硬件, 随后喂狗使其立即生效。
 *        - 不应做: 不得覆盖 pdev 缓存的初始 normal_timeout_ms (后续 restore_timeout 需要恢复该基准值), 除非明确设计为更新基准。
 */
mt_err_t hal_iwdg_set_timeout_ms(struct hal_iwdg_dev *pdev, uint32_t timeout_ms)
{
	if (!pdev || timeout_ms == 0U)
	{
		return MINI_ERR_INVAL;
	}

	pdev->cfg.timeout_ms = timeout_ms;
	iwdg_compute(timeout_ms, &pdev->cfg.prer, &pdev->cfg.rlr);
	if (pdev->active)
	{
		iwdg_apply_regs(pdev->cfg.prer, pdev->cfg.rlr, false);
	}
	return MINI_OK;
}

/**
 * @brief 切换为长超时模式 (如 OTA/擦写 Flash 前调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 将超时调整为硬件支持的最大安全值并刷新计数。
 *        - 不应做: 不得丢失原先的 normal_timeout_ms 以便后续恢复。
 */
mt_err_t hal_iwdg_set_long_timeout(struct hal_iwdg_dev *pdev)
{
	if (!pdev)
	{
		return MINI_ERR_INVAL;
	}
	return hal_iwdg_set_timeout_ms(pdev, F407_IWDG_MAX_MS);
}

/**
 * @brief 恢复正常超时时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 恢复到 normal_timeout_ms 并立即喂狗防止切回瞬间复位。
 *        - 不应做: 不得在未喂狗的情况下直接把重载值改小 (否则可能立即触发复位)。
 */
mt_err_t hal_iwdg_restore_timeout(struct hal_iwdg_dev *pdev)
{
	if (!pdev || pdev->normal_timeout_ms == 0U)
	{
		return MINI_ERR_INVAL;
	}
	return hal_iwdg_set_timeout_ms(pdev, pdev->normal_timeout_ms);
}

/* ---- 框架启动期看门狗强实现 ---- */
mt_err_t hal_iwdg_boot(uint32_t timeout_ms)
{
	if (timeout_ms == 0U)
	{
		return MINI_ERR_INVAL;
	}
	if (s_boot_iwdg_started)
	{
		return MINI_OK;
	}

	struct hal_iwdg_config cfg = {
		.timeout_ms = timeout_ms,
		.prer	    = 0xFFFFFFFFU,
		.rlr	    = 0xFFFFFFFFU,
	};
	mt_err_t ret = hal_iwdg_init(&s_boot_iwdg, &cfg);
	if (ret != MINI_OK)
	{
		return ret;
	}
	ret = hal_iwdg_start(&s_boot_iwdg);
	if (ret != MINI_OK)
	{
		return ret;
	}
	s_boot_iwdg_started = true;
	return MINI_OK;
}

void hal_iwdg_boot_feed(void)
{
	if (s_boot_iwdg_started)
	{
		MINI_IGNORE_RESULT(hal_iwdg_feed(&s_boot_iwdg));
	}
}

void hal_iwdg_boot_extend(void)
{
	if (s_boot_iwdg_started)
	{
		MINI_IGNORE_RESULT(hal_iwdg_set_long_timeout(&s_boot_iwdg));
	}
}

void hal_iwdg_boot_restore(void)
{
	if (s_boot_iwdg_started)
	{
		MINI_IGNORE_RESULT(hal_iwdg_restore_timeout(&s_boot_iwdg));
	}
}
