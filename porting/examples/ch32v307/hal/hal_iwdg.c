/**
 * @file hal_iwdg.c
 * @brief CH32V307 独立看门狗 IWDG HAL (基于 WCH SPL ch32v30x_iwdg)
 * @note  CH32V307 移植要点:
 *        - LSI 标称 40kHz (上限约 26214ms): DTS 给定 prer/rlr (!=0xFFFFFFFF) 时直投, 否则按 timeout_ms 推算
 *        - init 不启动硬件 (start 后不可硬件停止); set_timeout/long_timeout 不覆盖 normal_timeout_ms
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

#include "ch32v30x_iwdg.h"
#include "mini_time.h"
#include "status.h"

#define IWDG_LSI_HZ 40000U
#define IWDG_AUTO_VAL 0xFFFFFFFFU
#define IWDG_PRER_MAX 6U
#define IWDG_RLR_MAX 0x0FFFU
#define IWDG_SYNC_TIMEOUT_MS 50U

/* 按 40kHz LSI 与目标毫秒数推算最合适的 PR/RLR 档位 */
static void iwdg_calc_params(uint32_t timeout_ms, uint32_t *prer_out, uint32_t *rlr_out)
{
	static const uint16_t divs[7] = {4U, 8U, 16U, 32U, 64U, 128U, 256U};

	for (uint32_t pr = 0U; pr <= IWDG_PRER_MAX; pr++)
	{
		/* ticks = timeout_ms * 40000 / (1000 * div) = timeout_ms * 40 / div */
		uint64_t ticks = ((uint64_t)timeout_ms * (IWDG_LSI_HZ / 1000U)) / divs[pr];
		if (ticks == 0U)
			ticks = 1U;
		if ((ticks - 1U) <= IWDG_RLR_MAX)
		{
			*prer_out = pr;
			*rlr_out  = (uint32_t)(ticks - 1U);
			return;
		}
	}

	/* 超出硬件上限 (~26214ms @ 40kHz): 钳位到最大档 */
	*prer_out = IWDG_PRER_MAX;
	*rlr_out  = IWDG_RLR_MAX;
}

/* 有界等待 IWDG 预分频/重载更新标志 (PVU/RVU) 清零 */
static mt_err_t iwdg_wait_flag_clear(uint16_t flag)
{
	uint32_t start = mini_time_ms();

	while (IWDG_GetFlagStatus(flag) != RESET)
	{
		if ((uint32_t)(mini_time_ms() - start) >= IWDG_SYNC_TIMEOUT_MS)
			return MINI_ERR_TIMEOUT;
	}
	return MINI_OK;
}

/* 解锁写保护并把 PR/RLR 写入硬件后重载计数 */
static mt_err_t iwdg_apply_hw(uint32_t prer, uint32_t rlr)
{
	mt_err_t ret;

	/* 硬件寄存器位于 LSI 异步时钟域, 修改 PR/RLR 前须确认上次更新同步完成 */
	ret = iwdg_wait_flag_clear(IWDG_FLAG_PVU);
	if (ret != MINI_OK)
		return ret;
	IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
	IWDG_SetPrescaler((uint8_t)prer);

	ret = iwdg_wait_flag_clear(IWDG_FLAG_RVU);
	if (ret != MINI_OK)
		return ret;
	IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
	IWDG_SetReload((uint16_t)rlr);

	IWDG_ReloadCounter();
	return MINI_OK;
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
	uint32_t prer;
	uint32_t rlr;

	if ((pdev == NULL) || (cfg == NULL))
		return MINI_ERR_INVAL;
	if ((cfg->timeout_ms == 0U) && ((cfg->prer == IWDG_AUTO_VAL) || (cfg->rlr == IWDG_AUTO_VAL)))
		return MINI_ERR_INVAL;

	if ((cfg->prer != IWDG_AUTO_VAL) && (cfg->rlr != IWDG_AUTO_VAL))
	{
		/* DTS 直投优先 */
		if ((cfg->prer > IWDG_PRER_MAX) || (cfg->rlr > IWDG_RLR_MAX))
			return MINI_ERR_INVAL;
		prer = cfg->prer;
		rlr  = cfg->rlr;
	}
	else
	{
		/* DTS 未指定寄存器值, 按 timeout_ms 推算 */
		iwdg_calc_params(cfg->timeout_ms, &prer, &rlr);
	}

	pdev->cfg.timeout_ms	= cfg->timeout_ms;
	pdev->cfg.prer		= prer;
	pdev->cfg.rlr		= rlr;
	pdev->normal_timeout_ms = cfg->timeout_ms;
	/* IWDG 一经启动不可硬件停止, 重复 init 时保留 active 标志以免拒绝喂狗 */
	if (pdev->active == 0)
		pdev->active = 0;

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
	mt_err_t ret;

	if (pdev == NULL)
		return MINI_ERR_INVAL;

	ret = iwdg_apply_hw(pdev->cfg.prer, pdev->cfg.rlr);
	if (ret != MINI_OK)
		return ret;

	IWDG_Enable();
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
	if (pdev == NULL)
		return MINI_ERR_INVAL;
	if (!pdev->active)
		return MINI_ERR_NODEV;

	IWDG_ReloadCounter();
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
	uint32_t prer;
	uint32_t rlr;

	if ((pdev == NULL) || (timeout_ms == 0U))
		return MINI_ERR_INVAL;

	iwdg_calc_params(timeout_ms, &prer, &rlr);
	pdev->cfg.timeout_ms = timeout_ms;
	pdev->cfg.prer	     = prer;
	pdev->cfg.rlr	     = rlr;

	if (pdev->active)
		return iwdg_apply_hw(prer, rlr);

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
	if (pdev == NULL)
		return MINI_ERR_INVAL;

	pdev->cfg.prer = IWDG_PRER_MAX;
	pdev->cfg.rlr  = IWDG_RLR_MAX;

	if (pdev->active)
		return iwdg_apply_hw(IWDG_PRER_MAX, IWDG_RLR_MAX);

	return MINI_OK;
}

/**
 * @brief 恢复正常超时时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 恢复到 normal_timeout_ms 并立即喂狗防止切回瞬间复位。
 *        - 不应做: 不得在未喂狗的情况下直接把重载值改小 (否则可能立即触发复位)。
 */
mt_err_t hal_iwdg_restore_timeout(struct hal_iwdg_dev *pdev)
{
	if ((pdev == NULL) || (pdev->normal_timeout_ms == 0U))
		return MINI_ERR_INVAL;

	return hal_iwdg_set_timeout_ms(pdev, pdev->normal_timeout_ms);
}
