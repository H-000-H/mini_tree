/**
 * @file vfs-wwdg.h
 * @author H-000-H
 * @brief vfs-wwdg 头文件
 * @note WWDG VFS — 窗口看门狗 VFS 层
 * @note 架构位置: [VFS Layer (本文件)] → HAL Layer (无 bus)
 * @note 职责: file_operations + dev_lifecycle + DTS (window/counter/prescaler); open 首次 start,
 * ioctl
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef VFS_WWDG_H
#define VFS_WWDG_H
#include "compiler_compat.h"
#include "hal_wwdg.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define WWDG_CMD_BASE MINI_MAGIC_REGISTER(WWDG)
#define WWDG_CMD_FEED (WWDG_CMD_BASE + 0x01)	   /**< 窗口内喂狗 */
#define WWDG_CMD_SET_EWI_CB (WWDG_CMD_BASE + 0x02) /**< arg: struct wwdg_ewi_cb_arg */
#define WWDG_CMD_COUNT 2

struct wwdg_ewi_cb_arg {
	hal_wwdg_ewi_cb_t cb;	/**< EWI 早期唤醒回调 (ISR 上下文) */
	void		 *user; /**< 回调用户数据 */
};

struct device;
struct hal_wwdg_dev *vfs_wwdg_get_hal_dev(struct device *pdev);
mt_err_t	     vfs_wwdg_probe(struct device *pdev) MINI_WARN_UNUSED_RESULT;
mt_err_t vfs_wwdg_remove(struct device *pdev) MINI_WARN_UNUSED_RESULT;

#ifdef __cplusplus
}
#endif
#endif
