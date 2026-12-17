/**
 * @file hal_wwdg.c
 * @brief STM32F103C8T6 窗口看门狗 WWDG HAL (纯 LL 实现: stm32f1xx_ll_wwdg.h)
 * @note  挂载 APB1; prescaler 兼容 0..3 索引与 LL_WWDG_PRESCALER_* 宏。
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

#include "status.h"
#include "stm32f1xx.h"
#include "stm32f1xx_ll_bus.h"
#include "stm32f1xx_ll_wwdg.h"

#define WWDG_COUNTER_MIN 0x40U
#define WWDG_COUNTER_MAX 0x7FU
#define WWDG_WINDOW_MAX 0x7FU

/**
 * @brief 初始化窗口看门狗配置 (probe 阶段调用, 暂不启动)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL (窗口值/初值合法性); 缓存配置到 pdev->cfg。
 *        - 不应做: 不得在 init 内置位 WDGA 启动看门狗 (WWDG 一旦使能通常只能复位解除, 启动由 vfs_wwdg_open 调 hal_wwdg_start 负责)。
 */
mt_err_t hal_wwdg_init(struct hal_wwdg_dev *pdev, const struct hal_wwdg_config *cfg)
{
	uint32_t prescaler;

	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;
	if ((cfg->counter < WWDG_COUNTER_MIN) || (cfg->counter > WWDG_COUNTER_MAX))
		return MINI_ERR_INVAL;
	if (cfg->window > WWDG_WINDOW_MAX)
		return MINI_ERR_INVAL;

	/* WDGTB[1:0] 在 CFR bit[8:7]: 兼容 0..3 索引与 LL_WWDG_PRESCALER_* 宏 */
	if (cfg->prescaler <= 3U)
		prescaler = cfg->prescaler << 7;
	else if ((cfg->prescaler == LL_WWDG_PRESCALER_2) ||
		 (cfg->prescaler == LL_WWDG_PRESCALER_4) || (cfg->prescaler == LL_WWDG_PRESCALER_8))
		prescaler = cfg->prescaler;
	else
		return MINI_ERR_INVAL;

	pdev->cfg	    = *cfg;
	pdev->cfg.prescaler = prescaler;
	/* WWDG 一经使能只能复位解除, 重复 init 时保留 active 标志以免拒绝喂狗 */
	if (pdev->active == 0)
		pdev->active = 0;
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
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_WWDG);
	LL_WWDG_SetPrescaler(WWDG, pdev->cfg.prescaler);
	LL_WWDG_SetWindow(WWDG, pdev->cfg.window);

	if (pdev->cfg.ewi_enable != 0U)
	{
		LL_WWDG_ClearFlag_EWKUP(WWDG);
		LL_WWDG_EnableIT_EWKUP(WWDG);
	}

	LL_WWDG_SetCounter(WWDG, pdev->cfg.counter);
	LL_WWDG_Enable(WWDG);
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
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (!pdev->active)
		return MINI_ERR_NODEV;

	LL_WWDG_SetCounter(WWDG, pdev->cfg.counter);
	return MINI_OK;
}
