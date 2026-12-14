/**
 * @file board_define_flash.h
 * @author H-000-H
 * @brief board define flash 头文件
 * @note Flash VFS 板级配置宏 (vfs/flash) — 中间件默认值 + 板级覆盖入口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARD_DEFINE_FLASH_H
#define BOARD_DEFINE_FLASH_H

#if defined(__has_include)
#if __has_include("dt_config_gen.h")
#include "dt_config_gen.h"
#endif
#endif
#ifndef DTC_GEN_COUNT_MT_FLASH
#define DTC_GEN_COUNT_MT_FLASH 1
#endif
#ifndef FLASH_VFS_POOL
#define FLASH_VFS_POOL DTC_GEN_COUNT_MT_FLASH
#endif

#endif /* BOARD_DEFINE_FLASH_H */
