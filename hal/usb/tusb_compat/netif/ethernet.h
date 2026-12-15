/**
 * @file ethernet.h
 * @brief 轻量兜底头: 仅在未启用 lwIP 时向 TinyUSB lib/networking/rndis_reports.c 提供 SIZEOF_ETH_HDR
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef MINI_TREE_TUSB_COMPAT_ETHERNET_H
#define MINI_TREE_TUSB_COMPAT_ETHERNET_H

#ifndef SIZEOF_ETH_HDR
#define SIZEOF_ETH_HDR 14
#endif

#endif /* MINI_TREE_TUSB_COMPAT_ETHERNET_H */
