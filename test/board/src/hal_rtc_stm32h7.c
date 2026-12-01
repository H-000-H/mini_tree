/**
 * SPDX-License-Identifier: Apache-2.0
 * @brief STM32H7 RTC 实现
 * @note  备份域解锁 (PWR_DBPCR) + BDCR 选时钟 + WPR 写保护序列 + INIT 握手；
 *        日历寄存器按 BCD 存取，闹钟 A 与唤醒定时器都只置中断位，ISR 派发在上层
 */
#include "compiler_compat.h"
#include "hal_rtc.h"
#include "status.h"

#define RTC_TR	   0x00u
#define RTC_DR	   0x04u
#define RTC_CR	   0x08u
#define RTC_ISR	   0x0Cu
#define RTC_PRER   0x10u
#define RTC_WUTR   0x14u
#define RTC_ALRMAR 0x1Cu
#define RTC_WPR	   0x24u

#define RTC_CR_FMT	(1u << 6)  /* 1 = 12 小时制 */
#define RTC_CR_ALRAE	(1u << 8)
#define RTC_CR_ALRAIE	(1u << 12)
#define RTC_CR_WUTE	(1u << 10)
#define RTC_CR_WUTIE	(1u << 14)
#define RTC_CR_WUCKSEL	0x7u	   /* [2:0]，100b = ck_spre 1 Hz */
#define RTC_CR_WUCKSEL_1HZ 0x4u

#define RTC_ISR_ALRAWF	(1u << 0)
#define RTC_ISR_WUTWF	(1u << 2)
#define RTC_ISR_INITF	(1u << 6)
#define RTC_ISR_ALRAF	(1u << 8)
#define RTC_ISR_WUTF	(1u << 10)
#define RTC_ISR_INIT	(1u << 7)
/* rc_w0 位：写 0 会清标志，批量清某一个时要给其它位写 1 */
#define RTC_ISR_RC_W0	((1u << 5) | RTC_ISR_ALRAF | RTC_ISR_WUTF)

#define RTC_WPR_UNLOCK1 0xCAu
#define RTC_WPR_UNLOCK2 0x53u
#define RTC_WPR_LOCK	0xFFu

#define PWR_BASE   0x58024800u
#define PWR_DBPCR  0x10u
#define PWR_DBP	    (1u << 0)

#define RCC_BASE   0x58024400u
#define RCC_BDCR   0x70u
#define RCC_CSR	   0x74u
#define BDCR_RTCSEL_SHIFT 8u
#define BDCR_RTCSEL_MASK  (0x3u << BDCR_RTCSEL_SHIFT)
#define BDCR_RTCSEL_LSE	  1u
#define BDCR_RTCSEL_LSI	  2u
#define BDCR_RTCSEL_HSE	  3u
#define BDCR_RTCEN  (1u << 15)
#define CSR_LSION   (1u << 0)
#define CSR_LSIRDY  (1u << 1)

#define RTC_WAIT_GUARD 0x100000u

static inline volatile uint32_t* reg (uintptr_t base, uint32_t off)
{
    return (volatile uint32_t*)(base + off);
}

static void rtc_unlock (uint32_t base)
{
    *reg(base, RTC_WPR) = RTC_WPR_UNLOCK1;
    *reg(base, RTC_WPR) = RTC_WPR_UNLOCK2;
}

static void rtc_lock (uint32_t base)
{
    *reg(base, RTC_WPR) = RTC_WPR_LOCK;
}

/* 等标志置位或清零；返回 TIMEOUT 表示模型/硬件没有响应 */
static mt_err_t rtc_wait (uint32_t base, uint32_t bit, int want_set)
{
    uint32_t guard = RTC_WAIT_GUARD;

    while (((*reg(base, RTC_ISR) & bit) != 0u) != (want_set != 0)) {
        if (--guard == 0u)
            return MINI_ERR_TIMEOUT;
    }

    return MINI_OK;
}

static mt_err_t rtc_enter_init (uint32_t base)
{
    mt_err_t ret;

    *reg(base, RTC_ISR) |= RTC_ISR_INIT;

    ret = rtc_wait(base, RTC_ISR_INITF, 1);
    if (ret != MINI_OK)
        *reg(base, RTC_ISR) &= ~RTC_ISR_INIT;

    return ret;
}

static void rtc_exit_init (uint32_t base)
{
    *reg(base, RTC_ISR) &= ~RTC_ISR_INIT;
}

/* 时间 -> TR/DR：寄存器里存的是 BCD 的十位/个位两段；年份只保留两位（20xx） */
static void rtc_pack_time (const struct hal_rtc_time* t, uint32_t format_24h, uint32_t* tr,
                           uint32_t* dr)
{
    uint32_t h  = t->hour;
    uint32_t pm = 0u;
    uint32_t yy = (uint32_t)(t->year % 100u);

    if (!format_24h) {
        if (h >= 12u) {
            pm = 1u;
            if (h > 12u)
                h -= 12u;
        } else if (h == 0u) {
            h = 12u;
        }
    }

    *tr = ((pm & 1u) << 22) | (((h / 10u) & 0x3u) << 20) | (((h % 10u) & 0xFu) << 16) |
          (((t->minute / 10u) & 0x7u) << 12) | (((t->minute % 10u) & 0xFu) << 8) |
          (((t->second / 10u) & 0x7u) << 4) | ((t->second % 10u) & 0xFu);

    *dr = (((yy / 10u) & 0xFu) << 20) | (((yy % 10u) & 0xFu) << 16) |
          ((t->weekday & 0x7u) << 13) | (((t->month / 10u) & 0x1u) << 12) |
          (((t->month % 10u) & 0xFu) << 8) | (((t->day / 10u) & 0x3u) << 4) |
          ((t->day % 10u) & 0xFu);
}

static void rtc_unpack_time (uint32_t tr, uint32_t dr, uint32_t format_24h,
                             struct hal_rtc_time* t)
{
    uint32_t hour = (((tr >> 20) & 0x3u) * 10u) + ((tr >> 16) & 0xFu);

    if (!format_24h && (tr & (1u << 22)) != 0u)
        hour = (hour % 12u) + 12u;

    t->hour    = (uint8_t)hour;
    t->minute  = (uint8_t)((((tr >> 12) & 0x7u) * 10u) + ((tr >> 8) & 0xFu));
    t->second  = (uint8_t)((((tr >> 4) & 0x7u) * 10u) + (tr & 0xFu));
    t->weekday = (uint8_t)((dr >> 13) & 0x7u);
    t->month   = (uint8_t)((((dr >> 12) & 0x1u) * 10u) + ((dr >> 8) & 0xFu));
    t->day	   = (uint8_t)((((dr >> 4) & 0x3u) * 10u) + (dr & 0xFu));
    t->year    = (uint16_t)(2000u + (((dr >> 20) & 0xFu) * 10u) + ((dr >> 16) & 0xFu));
}

/* 备份域 + BDCR 选源，失败不阻断（仿真模型可能不实现 BDCR） */
static void rtc_clock_setup (const struct hal_rtc_config* cfg)
{
    uint32_t bdcr;
    uint32_t sel = BDCR_RTCSEL_LSI;
    uint32_t guard;

    *reg(PWR_BASE, PWR_DBPCR) |= PWR_DBP;

    if (cfg->clk_source == 1u) {
        sel = BDCR_RTCSEL_LSE;
    } else if (cfg->clk_source == 2u) {
        sel = BDCR_RTCSEL_HSE;
    } else {
        sel	   = BDCR_RTCSEL_LSI;
        guard = RTC_WAIT_GUARD;
        *reg(RCC_BASE, RCC_CSR) |= CSR_LSION;
        while ((*reg(RCC_BASE, RCC_CSR) & CSR_LSIRDY) == 0u) {
            if (--guard == 0u)
                break;
        }
    }

    bdcr = *reg(RCC_BASE, RCC_BDCR);
    bdcr &= ~BDCR_RTCSEL_MASK;
    bdcr |= (sel << BDCR_RTCSEL_SHIFT) | BDCR_RTCEN;
    *reg(RCC_BASE, RCC_BDCR) = bdcr;
}

mt_err_t hal_rtc_init (struct hal_rtc_dev* pdev, const struct hal_rtc_config* cfg)
{
    struct hal_rtc_config local;

    if (!pdev || !cfg || cfg->rtc == 0u)
        return MINI_ERR_INVAL;

    /* 调用方可能直接传 &pdev->cfg，必须先取出来再清对象 */
    local = *cfg;
    MINI_MEM_SET(pdev, 0, sizeof(*pdev));
    pdev->cfg = local;

    return MINI_OK;
}

mt_err_t hal_rtc_deinit (struct hal_rtc_dev* pdev)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    while (pdev->hw_open > 0)
        pdev->hw_open--;

    MINI_MEM_SET(pdev, 0, sizeof(*pdev));

    return MINI_OK;
}

mt_err_t hal_rtc_open (struct hal_rtc_dev* pdev)
{
    uint32_t base;
    uint32_t prer;
    mt_err_t ret;

    if (!pdev || pdev->cfg.rtc == 0u)
        return MINI_ERR_INVAL;
    if (pdev->hw_open > 0) {
        pdev->hw_open++;
        return MINI_OK;
    }

    base = (uint32_t)pdev->cfg.rtc;
    rtc_clock_setup(&pdev->cfg);

    rtc_unlock(base);

    ret = rtc_enter_init(base);
    if (ret != MINI_OK) {
        rtc_lock(base);
        return ret;
    }

    prer = ((pdev->cfg.async_prediv ? pdev->cfg.async_prediv : 127u) & 0x7Fu) << 16;
    prer |= (pdev->cfg.sync_prediv ? pdev->cfg.sync_prediv : 255u) & 0x7FFFu;
    *reg(base, RTC_PRER) = prer;

    if (pdev->cfg.format_24h)
        *reg(base, RTC_CR) &= ~RTC_CR_FMT;
    else
        *reg(base, RTC_CR) |= RTC_CR_FMT;

    rtc_exit_init(base);
    rtc_lock(base);

    pdev->hw_open = 1;

    return MINI_OK;
}

mt_err_t hal_rtc_close (struct hal_rtc_dev* pdev)
{
    if (!pdev)
        return MINI_ERR_INVAL;

    if (pdev->hw_open > 0)
        pdev->hw_open--;

    pdev->alarm_cb	= NULL;
    pdev->alarm_user = NULL;

    return MINI_OK;
}

mt_err_t hal_rtc_set_time (struct hal_rtc_dev* pdev, const struct hal_rtc_time* time)
{
    uint32_t base;
    uint32_t tr;
    uint32_t dr;
    mt_err_t ret;

    if (!pdev || !time || !pdev->hw_open)
        return MINI_ERR_INVAL;
    if (time->month < 1u || time->month > 12u || time->day < 1u || time->day > 31u ||
        time->hour > 23u || time->minute > 59u || time->second > 59u)
        return MINI_ERR_INVAL;

    base = (uint32_t)pdev->cfg.rtc;
    rtc_pack_time(time, pdev->cfg.format_24h, &tr, &dr);

    rtc_unlock(base);
    ret = rtc_enter_init(base);
    if (ret == MINI_OK) {
        *reg(base, RTC_TR) = tr;
        *reg(base, RTC_DR) = dr;
        rtc_exit_init(base);
    }
    rtc_lock(base);

    return ret;
}

mt_err_t hal_rtc_get_time (struct hal_rtc_dev* pdev, struct hal_rtc_time* time)
{
    uint32_t base;
    uint32_t tr;
    uint32_t dr;
    uint32_t tr2;
    int	     tries;

    if (!pdev || !time || !pdev->hw_open)
        return MINI_ERR_INVAL;

    base = (uint32_t)pdev->cfg.rtc;

    /* 秒边界上 TR 与 DR 可能不同步，读到变化就重来 */
    for (tries = 0; tries < 4; tries++) {
        tr  = *reg(base, RTC_TR);
        dr  = *reg(base, RTC_DR);
        tr2 = *reg(base, RTC_TR);
        if (tr == tr2)
            break;
    }
    if (tries == 4)
        return MINI_ERR_TIMEOUT;

    rtc_unpack_time(tr, dr, pdev->cfg.format_24h, time);

    return MINI_OK;
}

mt_err_t hal_rtc_set_alarm (struct hal_rtc_dev* pdev, const struct hal_rtc_time* alarm,
			    hal_rtc_alarm_cb_t cb, void* user)
{
    uint32_t base;
    uint32_t ar;
    mt_err_t ret;

    if (!pdev || !alarm || !pdev->hw_open)
        return MINI_ERR_INVAL;

    base	    = (uint32_t)pdev->cfg.rtc;
    pdev->alarm_cb  = cb;
    pdev->alarm_user = user;

    /* MSK4..MSK1 全 0：日期 + 时 + 分 + 秒都要匹配；WDSEL=0 表示按日期 */
    ar = (((alarm->day / 10u) & 0x3u) << 28) | (((alarm->day % 10u) & 0xFu) << 24) |
         (((alarm->hour / 10u) & 0x3u) << 20) | (((alarm->hour % 10u) & 0xFu) << 16) |
         (((alarm->minute / 10u) & 0x7u) << 12) | (((alarm->minute % 10u) & 0xFu) << 8) |
         (((alarm->second / 10u) & 0x7u) << 4) | ((alarm->second % 10u) & 0xFu);

    rtc_unlock(base);
    *reg(base, RTC_CR) &= ~RTC_CR_ALRAE;
    *reg(base, RTC_ISR) = RTC_ISR_RC_W0 & ~RTC_ISR_ALRAF;

    ret = rtc_wait(base, RTC_ISR_ALRAWF, 1);
    if (ret == MINI_OK) {
        *reg(base, RTC_ALRMAR) = ar;
        *reg(base, RTC_CR) |= RTC_CR_ALRAE | RTC_CR_ALRAIE;
    }
    rtc_lock(base);

    return ret;
}

mt_err_t hal_rtc_cancel_alarm (struct hal_rtc_dev* pdev)
{
    uint32_t base;

    if (!pdev || !pdev->hw_open)
        return MINI_ERR_INVAL;

    base = (uint32_t)pdev->cfg.rtc;

    rtc_unlock(base);
    *reg(base, RTC_CR) &= ~(RTC_CR_ALRAE | RTC_CR_ALRAIE);
    *reg(base, RTC_ISR) = RTC_ISR_RC_W0 & ~RTC_ISR_ALRAF;
    rtc_lock(base);

    pdev->alarm_cb   = NULL;
    pdev->alarm_user = NULL;

    return MINI_OK;
}

mt_err_t hal_rtc_set_wakeup_timer (struct hal_rtc_dev* pdev, uint32_t seconds)
{
    uint32_t base;
    uint32_t cr;
    mt_err_t ret;

    if (!pdev || !pdev->hw_open || seconds == 0u || seconds > 0x10000u)
        return MINI_ERR_INVAL;

    base = (uint32_t)pdev->cfg.rtc;

    rtc_unlock(base);
    *reg(base, RTC_CR) &= ~RTC_CR_WUTE;
    *reg(base, RTC_ISR) = RTC_ISR_RC_W0 & ~RTC_ISR_WUTF;

    ret = rtc_wait(base, RTC_ISR_WUTWF, 1);
    if (ret == MINI_OK) {
        *reg(base, RTC_WUTR) = seconds - 1u;
        cr		     = *reg(base, RTC_CR);
        cr &= ~RTC_CR_WUCKSEL;
        cr |= RTC_CR_WUCKSEL_1HZ | RTC_CR_WUTE | RTC_CR_WUTIE;
        *reg(base, RTC_CR) = cr;
    }
    rtc_lock(base);

    return ret;
}

mt_err_t hal_rtc_cancel_wakeup_timer (struct hal_rtc_dev* pdev)
{
    uint32_t base;

    if (!pdev || !pdev->hw_open)
        return MINI_ERR_INVAL;

    base = (uint32_t)pdev->cfg.rtc;

    rtc_unlock(base);
    *reg(base, RTC_CR) &= ~(RTC_CR_WUTE | RTC_CR_WUTIE);
    *reg(base, RTC_ISR) = RTC_ISR_RC_W0 & ~RTC_ISR_WUTF;
    rtc_lock(base);

    return MINI_OK;
}

mt_err_t hal_rtc_force_stop (void)
{
    *reg(PWR_BASE, PWR_DBPCR) |= PWR_DBP;
    *reg(RCC_BASE, RCC_BDCR) &= ~BDCR_RTCEN;

    return MINI_OK;
}
