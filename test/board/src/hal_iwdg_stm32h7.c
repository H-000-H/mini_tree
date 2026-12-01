/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 IWDG 实现
 * @note  超时 = (4 << PR) * (RLR + 1) / f_LSI，LSI 取 32 kHz；
 *        启动后硬件不可关闭，close 只释放上层引用
 */
#include "compiler_compat.h"
#include "hal_iwdg.h"
#include "status.h"

#define IWDG_BASE 0x58004800u
#define IWDG_KR   0x00u
#define IWDG_PR   0x04u
#define IWDG_RLR  0x08u
#define IWDG_SR   0x0Cu

#define IWDG_KEY_WRITE  0x5555u /* 解锁 PR/RLR */
#define IWDG_KEY_RELOAD 0xAAAAu /* 重装计数器 */
#define IWDG_KEY_START  0xCCCCu /* 启动 */

#define IWDG_LSI_HZ	    32000u
#define IWDG_TIMEOUT_MS_MAX 32768u
#define IWDG_PR_MAX	    6u
#define IWDG_RLR_MAX	    0xFFFu
#define IWDG_SR_BUSY	    0x7u /* PVU | RVU | WVU */
#define IWDG_WAIT_GUARD	    0x10000u

static inline volatile uint32_t* iwdg_reg (uint32_t off)
{
    return (volatile uint32_t*)(IWDG_BASE + off);
}

/* 等 PR/RLR 更新完成；模型不实现 SR 时读回恒 0，循环立即通过 */
static mt_err_t iwdg_wait_idle (void)
{
    uint32_t guard = IWDG_WAIT_GUARD;

    while ((*iwdg_reg(IWDG_SR) & IWDG_SR_BUSY) != 0u) {
        if (--guard == 0u)
            return MINI_ERR_TIMEOUT;
    }

    return MINI_OK;
}

/* 按目标毫秒挑误差最小的 PR/RLR；同等误差保留先命中的长超时档 */
static void iwdg_pick (uint32_t timeout_ms, uint32_t* pr, uint32_t* rlr)
{
    uint32_t best_pr  = IWDG_PR_MAX;
    uint32_t best_rlr = IWDG_RLR_MAX;
    uint32_t best_err = 0xFFFFFFFFu;
    uint32_t p;

    for (p = 0u; p <= IWDG_PR_MAX; p++) {
        uint32_t div  = 4u << p;
        uint32_t tick = (timeout_ms * IWDG_LSI_HZ) / (1000u * div);
        uint32_t real;
        uint32_t err;

        if (tick == 0u)
            tick = 1u;
        if (tick > (IWDG_RLR_MAX + 1u))
            continue;

        real = (tick * div * 1000u) / IWDG_LSI_HZ;
        err  = (real > timeout_ms) ? (real - timeout_ms) : (timeout_ms - real);
        if (err < best_err) {
            best_err = err;
            best_pr  = p;
            best_rlr = tick - 1u;
        }
    }

    *pr  = best_pr;
    *rlr = best_rlr;
}

/* 解锁后写入 PR/RLR 并重装计数器 */
static mt_err_t iwdg_apply (uint32_t pr, uint32_t rlr)
{
    mt_err_t ret;

    *iwdg_reg(IWDG_KR) = IWDG_KEY_WRITE;
    *iwdg_reg(IWDG_PR)  = pr & 0x7u;
    *iwdg_reg(IWDG_RLR) = rlr & IWDG_RLR_MAX;

    ret = iwdg_wait_idle();
    if (ret != MINI_OK)
        return ret;

    *iwdg_reg(IWDG_KR) = IWDG_KEY_RELOAD;

    return MINI_OK;
}

mt_err_t hal_iwdg_init (struct hal_iwdg_dev* pdev, const struct hal_iwdg_config* cfg)
{
    struct hal_iwdg_config local;

    if (!pdev || !cfg || cfg->timeout_ms == 0u)
        return MINI_ERR_INVAL;

    /* 调用方可能直接传 &pdev->cfg，必须先取出来再清对象 */
    local = *cfg;
    MINI_MEM_SET(pdev, 0, sizeof(*pdev));
    pdev->cfg               = local;
    pdev->normal_timeout_ms = local.timeout_ms;

    if (local.prer == 0xFFFFFFFFu || local.rlr == 0xFFFFFFFFu)
        iwdg_pick(local.timeout_ms, &pdev->cfg.prer, &pdev->cfg.rlr);
    else {
        pdev->cfg.prer &= 0x7u;
        pdev->cfg.rlr &= IWDG_RLR_MAX;
    }

    return MINI_OK;
}

mt_err_t hal_iwdg_start (struct hal_iwdg_dev* pdev)
{
    mt_err_t ret;

    if (!pdev)
        return MINI_ERR_INVAL;
    if (pdev->active)
        return MINI_OK;

    ret = iwdg_apply(pdev->cfg.prer, pdev->cfg.rlr);
    if (ret != MINI_OK)
        return ret;

    *iwdg_reg(IWDG_KR) = IWDG_KEY_START;
    pdev->active	   = 1;

    return MINI_OK;
}

mt_err_t hal_iwdg_feed (struct hal_iwdg_dev* pdev)
{
    if (!pdev || !pdev->active)
        return MINI_ERR_NODEV;

    *iwdg_reg(IWDG_KR) = IWDG_KEY_RELOAD;

    return MINI_OK;
}

mt_err_t hal_iwdg_set_timeout_ms (struct hal_iwdg_dev* pdev, uint32_t timeout_ms)
{
    uint32_t pr;
    uint32_t rlr;
    mt_err_t ret;

    if (!pdev || timeout_ms == 0u)
        return MINI_ERR_INVAL;

    if (timeout_ms > IWDG_TIMEOUT_MS_MAX)
        timeout_ms = IWDG_TIMEOUT_MS_MAX;

    iwdg_pick(timeout_ms, &pr, &rlr);
    pdev->cfg.timeout_ms = timeout_ms;
    pdev->cfg.prer	     = pr;
    pdev->cfg.rlr	     = rlr;

    if (!pdev->active)
        return MINI_OK;

    ret = iwdg_apply(pr, rlr);

    return ret;
}

mt_err_t hal_iwdg_set_long_timeout (struct hal_iwdg_dev* pdev)
{
    return hal_iwdg_set_timeout_ms(pdev, IWDG_TIMEOUT_MS_MAX);
}

mt_err_t hal_iwdg_restore_timeout (struct hal_iwdg_dev* pdev)
{
    if (!pdev || pdev->normal_timeout_ms == 0u)
        return MINI_ERR_INVAL;

    return hal_iwdg_set_timeout_ms(pdev, pdev->normal_timeout_ms);
}
