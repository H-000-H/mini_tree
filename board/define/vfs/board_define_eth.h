/**
 * @file board_define_eth.h
 * @author H-000-H
 * @brief board define eth 头文件
 * @note Ethernet VFS / netif 板级配置宏 — 中间件默认值 + 板级覆盖入口
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARD_DEFINE_ETH_H
#define BOARD_DEFINE_ETH_H

#if defined(__has_include)
#if __has_include("dt_config_gen.h")
#include "dt_config_gen.h"
#endif
#endif
#ifndef DTC_GEN_COUNT_MT_ETH
#define DTC_GEN_COUNT_MT_ETH 1
#endif
#ifndef ETH_VFS_POOL
#define ETH_VFS_POOL DTC_GEN_COUNT_MT_ETH
#endif

#endif /* BOARD_DEFINE_ETH_H */
