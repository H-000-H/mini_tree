/**
 * @file hal_rtc.c
 * @author H-000-H
 * @brief hal rtc 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
 *
 * +--------------------------------------------------------------------------------------------+
 * | VFS (vfs-rtc.c) DTS -> HAL 字段映射                                                        |
 * +------+----------------------------------+--------------------------------------------------+
 * | 级别 | DTS 属性                         | HAL 配置字段                                     |
 * +------+----------------------------------+--------------------------------------------------+
 * | 必选 | hw-instance                      | cfg.rtc                                          |
 * | 可选 | clk-source                       | cfg.clk_source (0 回落 LSE)                      |
 * | 可选 | async-prediv / sync-prediv       | cfg.{async_prediv,sync_prediv} (均 0 回落 32767) |
 * | 可选 | format-24h / irqn / irq-priority | cfg.{format_24h,irqn,irq_priority}               |
 * +------+----------------------------------+--------------------------------------------------+
 */

#include "hal_rtc.h"

#include "compiler_compat.h"
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化 RTC 对象 (probe 阶段调用, 仅绑定与缓存配置)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL; 缓存 cfg 到 pdev。
 *        - 不应做: 不得在此重置已有备份域时间 (如果上电前 RTC 已在走时, 应保留掉电走时连续性)。
 */
MINI_WEAK mt_err_t hal_rtc_init(struct hal_rtc_dev *pdev, const struct hal_rtc_config *cfg)
{
	(void)pdev;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 反初始化 RTC 对象
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 清理软件状态/回调绑定。
 *        - 不应做: 不得抹除备份域日历或强制复位整个备份域。
 */
MINI_WEAK mt_err_t hal_rtc_deinit(struct hal_rtc_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 打开并使能 RTC 外设 (vfs_rtc 首次 open 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 解锁备份域、按配置使能 RTC 时钟源 (LSE/LSI) 与分频器并等待同步。
 *        - 不应做: 若备份域标志显示 RTC 已初始化走时, 不得覆盖现有时间归零。
 */
MINI_WEAK mt_err_t hal_rtc_open(struct hal_rtc_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 关闭 RTC 句柄 (vfs_rtc 末次 close 时调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 撤销本句柄关联的中断/唤醒使能等运行时资源。
 *        - 不应做: 不得停掉 RTC 硬件计时时钟 (掉电/关闭后时间应继续走)。
 */
MINI_WEAK mt_err_t hal_rtc_close(struct hal_rtc_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 设置 RTC 当前日期与时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 time==NULL 返回 MINI_ERR_INVAL; 进入初始化模式写入时间/日期寄存器并退出, 必要时设置备份域已初始化标记。
 *        - 不应做: 不得在未解锁备份域写保护时直接写寄存器。
 */
MINI_WEAK mt_err_t hal_rtc_set_time(struct hal_rtc_dev *pdev, const struct hal_rtc_time *time)
{
	(void)pdev;
	(void)time;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 读取 RTC 当前日期与时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 time==NULL 返回 MINI_ERR_INVAL; 等待影子寄存器同步 (若需要) 并读取解包至 *time。
 *        - 不应做: 不得修改当前走时或清除闹钟/唤醒标志。
 */
MINI_WEAK mt_err_t hal_rtc_get_time(struct hal_rtc_dev *pdev, struct hal_rtc_time *time)
{
	(void)pdev;
	(void)time;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 设置 RTC 闹钟
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 alarm==NULL 返回 MINI_ERR_INVAL; 写入闹钟时间并使能闹钟中断; 注意 VFS 路径传入 cb 可能为 NULL, 必须允许 cb==NULL。
 *        - 不应做: 不得在 cb==NULL 时解引用空回调或拒绝设置闹钟。
 */
MINI_WEAK mt_err_t hal_rtc_set_alarm(struct hal_rtc_dev *pdev, const struct hal_rtc_time *alarm,
				     hal_rtc_alarm_cb_t cb, void *user)
{
	(void)pdev;
	(void)alarm;
	(void)cb;
	(void)user;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 取消 RTC 闹钟
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭闹钟使能与中断并清除挂起标志。
 *        - 不应做: 不得停掉 RTC 主计时器。
 */
MINI_WEAK mt_err_t hal_rtc_cancel_alarm(struct hal_rtc_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 设置周期性唤醒定时器
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 seconds==0 返回 MINI_ERR_INVAL; 先关唤醒定时器、清标志、写重载值并重新使能唤醒中断。
 *        - 不应做: 不得在未关闭 WUTE 前直接改写重载寄存器。
 */
MINI_WEAK mt_err_t hal_rtc_set_wakeup_timer(struct hal_rtc_dev *pdev, uint32_t seconds)
{
	(void)pdev;
	(void)seconds;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 取消周期性唤醒定时器
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 关闭唤醒定时器使能与中断并清标志。
 *        - 不应做: 不得影响 RTC 主日历走时或闹钟配置。
 */
MINI_WEAK mt_err_t hal_rtc_cancel_wakeup_timer(struct hal_rtc_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 安全停机路径强制停止 RTC 闹钟/唤醒输出
 * @note  平台内部约定:
 *        - 应做: 在安全停机/低功耗异常路径下立即屏蔽 RTC 闹钟与唤醒中断输出。
 *        - 不应做: 不得擦除日历时间或阻塞等待外部晶振稳定。
 */
MINI_WEAK mt_err_t hal_rtc_force_stop(void)
{
	return MINI_OK;
}

/**
 * @brief 使能或禁用 RTC 闹钟/唤醒硬件中断
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 开关 RTC CR 闹钟中断位及对应 EXTI/NVIC。
 *        - 不应做: 不得在 HAL 内部写死 RTC_Alarm_IRQHandler。
 */
MINI_WEAK mt_err_t hal_rtc_irq_enable(struct hal_rtc_dev *pdev, bool enable)
{
	(void)pdev;
	(void)enable;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
