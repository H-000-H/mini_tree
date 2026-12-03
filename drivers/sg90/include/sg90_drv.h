/**
 * @file sg90_drv.h
 * @author H-000-H
 * @brief SG90 舵机驱动 ioctl 命令
 * @note 挂在 TIM（PWM）下的 VFS 设备驱动；
 * @note 业务经 device_open/ioctl/close 访问。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef SG90_DRV_H
#define SG90_DRV_H
#include "compiler_compat.h"
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/** ioctl 命令基址（MINI_MAGIC 魔数，防跨模块冲突） */
#define SG90_CMD_BASE MINI_MAGIC_REGISTER(SG90)
/** 设置角度（arg: int*，0..180 度） */
#define SG90_CMD_SET_ANGLE (SG90_CMD_BASE + 0x01)
/** 命令总数 */
#define SG90_CMD_COUNT 1
#ifdef __cplusplus
}
#endif
#endif /* SG90_DRV_H */
