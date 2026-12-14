/**
 * @file board_define_opa.h
 * @author H-000-H
 * @brief board define opa 头文件
 * @note OPA VFS 板级配置宏 (vfs/opa) — 中间件默认值 + 板级覆盖入口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARD_DEFINE_OPA_H
#define BOARD_DEFINE_OPA_H

#if defined(__has_include)
#if __has_include("dt_config_gen.h")
#include "dt_config_gen.h"
#endif
#endif
#ifndef DTC_GEN_COUNT_MT_OPA
#define DTC_GEN_COUNT_MT_OPA 1
#endif
#ifndef OPA_VFS_POOL
#define OPA_VFS_POOL DTC_GEN_COUNT_MT_OPA
#endif

#endif /* BOARD_DEFINE_OPA_H */
