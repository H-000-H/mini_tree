/**
 * @file hal_iwdg.c
 * @author H-000-H
 * @brief hal iwdg 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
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
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: HAL 主体编译为空 — hal_iwdg_* 由板级组件提供强实现, 缺失直接链接报错。
 * 框架钩子 (hal_iwdg_boot / hal_iwdg_boot_feed) 的默认实现保留在下方, 不随平台清空。 */
#else
/**
 * @brief 初始化独立看门狗参数 (probe 阶段调用, 暂不启动计数)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL; 缓存 cfg 及正常超时时间 (normal_timeout_ms),
 *          若 cfg->prer/rlr 为 0xFFFFFFFFU 则按 cfg->timeout_ms 自动换算分频与重载值。
 *        - 不应做: 不得在 init 内提前启动看门狗 (IWDG 一旦启动通常不可硬件停止, 启动时机由 vfs_iwdg_open 触发 hal_iwdg_start 控制)。
 */
MINI_WEAK mt_err_t hal_iwdg_init(struct hal_iwdg_dev *pdev, const struct hal_iwdg_config *cfg)
{
	(void)pdev;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 启动独立看门狗
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 解锁写保护、写入预分频与重载值、重载计数器并启动看门狗。
 *        - 不应做: 不得在启动后阻塞等待喂狗; 注意 VFS 仅在首次 open 时调用一次本函数, close 时不会停止硬件。
 */
MINI_WEAK mt_err_t hal_iwdg_start(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 喂狗 (重载计数器)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 直接写硬件重载键寄存器刷新计数。
 *        - 不应做: 不得在此重新修改分频/重载配置或关闭中断过长时间。
 */
MINI_WEAK mt_err_t hal_iwdg_feed(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 运行期修改 IWDG 超时时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 或 timeout_ms==0 返回 MINI_ERR_INVAL; 重新计算分频/重载并写入硬件, 随后喂狗使其立即生效。
 *        - 不应做: 不得覆盖 pdev 缓存的初始 normal_timeout_ms (后续 restore_timeout 需要恢复该基准值), 除非明确设计为更新基准。
 */
MINI_WEAK mt_err_t hal_iwdg_set_timeout_ms(struct hal_iwdg_dev *pdev, uint32_t timeout_ms)
{
	(void)pdev;
	(void)timeout_ms;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 切换为长超时模式 (如 OTA/擦写 Flash 前调用)
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 将超时调整为硬件支持的最大安全值并刷新计数。
 *        - 不应做: 不得丢失原先的 normal_timeout_ms 以便后续恢复。
 */
MINI_WEAK mt_err_t hal_iwdg_set_long_timeout(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 恢复正常超时时间
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 恢复到 normal_timeout_ms 并立即喂狗防止切回瞬间复位。
 *        - 不应做: 不得在未喂狗的情况下直接把重载值改小 (否则可能立即触发复位)。
 */
MINI_WEAK mt_err_t hal_iwdg_restore_timeout(struct hal_iwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */

/* -------------------------------------------------------------------------- */
/* 框架启动期钩子默认实现                                                     */
/* -------------------------------------------------------------------------- */
static struct hal_iwdg_dev boot_iwdg;
static bool		   boot_iwdg_active = false;

MINI_WEAK mt_err_t hal_iwdg_boot(uint32_t timeout_ms)
{
	struct hal_iwdg_config cfg;

	if (boot_iwdg_active)
		return MINI_OK;

	cfg.timeout_ms = timeout_ms;
	cfg.prer       = 0xFFFFFFFFU;
	cfg.rlr	       = 0xFFFFFFFFU;
	if (hal_iwdg_init(&boot_iwdg, &cfg) != MINI_OK)
		return MINI_ERR_IO;
	if (hal_iwdg_start(&boot_iwdg) != MINI_OK)
		return MINI_ERR_IO;

	boot_iwdg_active = true;
	return MINI_OK;
}

MINI_WEAK void hal_iwdg_boot_feed(void)
{
	if (boot_iwdg_active)
		MINI_IGNORE_RESULT(hal_iwdg_feed(&boot_iwdg));
}

MINI_WEAK void hal_iwdg_boot_extend(void)
{
	if (boot_iwdg_active)
		MINI_IGNORE_RESULT(hal_iwdg_set_long_timeout(&boot_iwdg));
}

MINI_WEAK void hal_iwdg_boot_restore(void)
{
	if (boot_iwdg_active)
		MINI_IGNORE_RESULT(hal_iwdg_restore_timeout(&boot_iwdg));
}
