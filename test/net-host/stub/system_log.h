#ifndef SYSTEM_LOG_H
#define SYSTEM_LOG_H
/**
 * @file system_log.h
 * @brief host 侧 system_log 桩: 把 MT_LOG_* 映射到 stdio
 * @note  仅用于 test/net-host 把 net/port/tcp/tcp_client.c 编到 Linux 上。
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <stdio.h>

#define MT_LOG_ERROR(tag, fmt, ...) fprintf(stderr, "[E][%s] " fmt, tag, ##__VA_ARGS__)
#define MT_LOG_WARN(tag, fmt, ...) fprintf(stderr, "[W][%s] " fmt, tag, ##__VA_ARGS__)
#define MT_LOG_INFO(tag, fmt, ...) fprintf(stdout, "[I][%s] " fmt, tag, ##__VA_ARGS__)
#define MT_LOG_DEBUG(tag, fmt, ...) \
    do {                            \
    } while (0)

#endif /* SYSTEM_LOG_H */
