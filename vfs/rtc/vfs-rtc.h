/**
 * @file vfs-rtc.h
 * @author H-000-H
 * @brief vfs-rtc 头文件
 * @note RTC VFS — 实时时钟 VFS 层
 * @note 架构位置: [VFS Layer (本文件)] → HAL Layer (无 bus, 对齐 TIM)
 * @note 职责: file_operations + dev_lifecycle + DTS; ioctl 设置/读取时间、闹钟、唤醒定时器。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef VFS_RTC_H
#define VFS_RTC_H

#include "compiler_compat.h"
#include "hal_rtc.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RTC_CMD_BASE MINI_MAGIC_REGISTER(RTC)
#define RTC_CMD_SET_TIME (RTC_CMD_BASE + 0x01)	   /**< arg: rtc_time_arg */
#define RTC_CMD_GET_TIME (RTC_CMD_BASE + 0x02)	   /**< arg: rtc_time_arg */
#define RTC_CMD_SET_ALARM (RTC_CMD_BASE + 0x03)	   /**< arg: rtc_time_arg */
#define RTC_CMD_CANCEL_ALARM (RTC_CMD_BASE + 0x04)
#define RTC_CMD_SET_WAKEUP (RTC_CMD_BASE + 0x05)   /**< arg: rtc_wakeup_arg */
#define RTC_CMD_CANCEL_WAKEUP (RTC_CMD_BASE + 0x06)
#define RTC_CMD_FORCE_STOP (RTC_CMD_BASE + 0x07)
#define RTC_CMD_SET_ALARM_CB (RTC_CMD_BASE + 0x08) /**< arg: rtc_alarm_cb_arg */
#define RTC_CMD_IRQ_ENABLE (RTC_CMD_BASE + 0x09)   /**< 无参数: 使能闹钟/唤醒中断 */
#define RTC_CMD_IRQ_DISABLE (RTC_CMD_BASE + 0x0A)  /**< 无参数: 禁用闹钟/唤醒中断 */
#define RTC_CMD_COUNT 10

struct rtc_alarm_cb_arg {
	hal_rtc_alarm_cb_t cb;	 /**< 闹钟回调 (ISR 上下文) */
	void		  *user; /**< 回调用户数据 */
};

struct rtc_time_arg {
	struct hal_rtc_time time; /**< 时间值 (年月日时分秒) */
};

struct rtc_wakeup_arg {
	uint32_t seconds; /**< 唤醒倒计时秒数 */
};

struct device;
struct hal_rtc_dev *vfs_rtc_get_hal_dev(struct device *pdev);
mt_err_t	    vfs_rtc_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_rtc_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif

#endif /* VFS_RTC_H */
