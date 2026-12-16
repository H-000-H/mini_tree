/**
 * @file hal_wwdg.c
 * @brief STM32F407ZGT6 WWDG HAL 强实现 (LL_APB1 时钟 + CMSIS WWDG)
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
#include "stm32f4xx.h"
#include "stm32f4xx_ll_bus.h"

/**
 * @brief 初始化窗口看门狗配置 (probe 阶段调用, 暂不启动)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL (窗口值/初值合法性); 缓存配置到 pdev->cfg。
 *        - 不应做: 不得在 init 内置位 WDGA 启动看门狗 (WWDG 一旦使能通常只能复位解除, 启动由 vfs_wwdg_open 调 hal_wwdg_start 负责)。
 */
mt_err_t hal_wwdg_init(struct hal_wwdg_dev *pdev, const struct hal_wwdg_config *cfg)
{
	if (!pdev || !cfg)
	{
		return MINI_ERR_INVAL;
	}
	if (cfg->counter < 0x40U || cfg->counter > 0x7FU)
	{
		return MINI_ERR_INVAL;
	}
	if (cfg->window > 0x7FU || cfg->prescaler > 3U)
	{
		return MINI_ERR_INVAL;
	}

	int was_active = pdev->active;
	MINI_IGNORE_RESULT(mini_mem_set(pdev, 0, sizeof(*pdev)));
	pdev->cfg    = *cfg;
	pdev->active = was_active;
	return MINI_OK;
}

/**
 * @brief 启动窗口看门狗
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 开启 WWDG 时钟、配置预分频/窗口值/EWI, 写入初值并使能 WWDG。
 *        - 不应做: VFS 仅首次 open 调用本函数、close 时不会停止 WWDG, 勿假设存在对称的 stop 接口。
 */
mt_err_t hal_wwdg_start(struct hal_wwdg_dev *pdev)
{
	if (!pdev || pdev->cfg.counter < 0x40U || pdev->cfg.counter > 0x7FU)
	{
		return MINI_ERR_INVAL;
	}

	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_WWDG);

	uint32_t cfr = ((pdev->cfg.prescaler & 3U) << WWDG_CFR_WDGTB_Pos) |
		       (pdev->cfg.window & WWDG_CFR_W_Msk);
	if (pdev->cfg.ewi_enable != 0U)
	{
		cfr |= WWDG_CFR_EWI;
	}

	WWDG->CFR    = cfr;
	WWDG->CR     = WWDG_CR_WDGA | (pdev->cfg.counter & WWDG_CR_T_Msk);
	pdev->active = 1;
	return MINI_OK;
}

/**
 * @brief 窗口内喂狗
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 向控制寄存器刷新 counter 初值。
 *        - 不应做: 不得在 HAL 内部通过死等/延时来等待进入窗口期 (由调用方/任务时序保证在窗口内喂狗)。
 */
mt_err_t hal_wwdg_feed(struct hal_wwdg_dev *pdev)
{
	if (!pdev || !pdev->active)
	{
		return MINI_ERR_NODEV;
	}

	/* 不清除 EWI 状态标志 (WWDG->SR.EWIF 由早唤醒 ISR 处理) */
	WWDG->CR = WWDG_CR_WDGA | (pdev->cfg.counter & WWDG_CR_T_Msk);
	return MINI_OK;
}
