/**
 * @file hal_wwdg.c
 * @author H-000-H
 * @brief hal wwdg 实现
 * @note Weak empty HAL stub — board overrides.
 *       移植时直接复制本文件为板级强实现, 按各函数 Doxygen @note 平台内部约定实现。
 * @copyright SPDX-License-Identifier: Apache-2.0
 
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
#include "status.h"

#if defined(ESP_PLATFORM)
/* ESP-IDF 构建: 本文件编译为空 — hal_* 由板级组件 (如 hal_esp32s3) 提供 strong
 * 实现, 缺失直接链接报错, 杜绝静默 MINI_ERR_NOTSUPP。非 ESP 构建保留 weak stub 兜底。 */
#else
/**
 * @brief 初始化窗口看门狗配置 (probe 阶段调用, 暂不启动)
 * @note  平台内部约定:
 *        - 应做: 校验 pdev!=NULL 与 cfg!=NULL (窗口值/初值合法性); 缓存配置到 pdev->cfg。
 *        - 不应做: 不得在 init 内置位 WDGA 启动看门狗 (WWDG 一旦使能通常只能复位解除, 启动由 vfs_wwdg_open 调 hal_wwdg_start 负责)。
 */
MINI_WEAK mt_err_t hal_wwdg_init(struct hal_wwdg_dev *pdev, const struct hal_wwdg_config *cfg)
{
	(void)pdev;
	(void)cfg;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 启动窗口看门狗
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 开启 WWDG 时钟、配置预分频/窗口值/EWI, 写入初值并使能 WWDG。
 *        - 不应做: VFS 仅首次 open 调用本函数、close 时不会停止 WWDG, 勿假设存在对称的 stop 接口。
 */
MINI_WEAK mt_err_t hal_wwdg_start(struct hal_wwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}

/**
 * @brief 窗口内喂狗
 * @note  平台内部约定:
 *        - 应做: pdev==NULL 返回 MINI_ERR_INVAL; 向控制寄存器刷新 counter 初值。
 *        - 不应做: 不得在 HAL 内部通过死等/延时来等待进入窗口期 (由调用方/任务时序保证在窗口内喂狗)。
 */
MINI_WEAK mt_err_t hal_wwdg_feed(struct hal_wwdg_dev *pdev)
{
	(void)pdev;
	return MINI_ERR_NOTSUPP;
}
#endif /* ESP_PLATFORM */
