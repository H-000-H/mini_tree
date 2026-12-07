#ifndef SYSTEM_LOG_H
#define SYSTEM_LOG_H
/**
 * @file system_log.h
 * @brief host 测试用 system_log 桩（屏蔽固件日志后端）
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#define MT_LOG_ERROR(tag, fmt, ...) ((void)(tag), (void)0)
#define MT_LOG_WARN(tag, fmt, ...) ((void)(tag), (void)0)
#define MT_LOG_INFO(tag, fmt, ...) ((void)(tag), (void)0)
#endif /* SYSTEM_LOG_H */
