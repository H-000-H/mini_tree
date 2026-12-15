/**
 * @file board_config.h
 * @author H-000-H
 * @brief 板级配置聚合层 (DTS + Kconfig + 默认值 fallback)
 * @copyright SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

/* 配置源: board.dts/dtsi → dt_config_gen.h → config.h (Kconfig) */

#include "dt_config_gen.h"

#if defined(__has_include)
#if __has_include("config.h")
#include "config.h"
#endif
#endif

#ifndef BOARD_MAX_SAFETY_PINS
#ifdef CONFIG_BOARD_MAX_SAFETY_PINS
#define BOARD_MAX_SAFETY_PINS CONFIG_BOARD_MAX_SAFETY_PINS
#else
#define BOARD_MAX_SAFETY_PINS 8
#endif
#endif

#ifndef BOARD_SAFETY_MAX_CALLBACKS
#ifdef CONFIG_BOARD_SAFETY_MAX_CALLBACKS
#define BOARD_SAFETY_MAX_CALLBACKS CONFIG_BOARD_SAFETY_MAX_CALLBACKS
#else
#define BOARD_SAFETY_MAX_CALLBACKS 4
#endif
#endif

#ifndef BOARD_SAFE_STATE_BUZZER_PIN
#define BOARD_SAFE_STATE_BUZZER_PIN 0
#endif
#ifndef BOARD_SAFE_STATE_FAULT_LED_PIN
#define BOARD_SAFE_STATE_FAULT_LED_PIN 0
#endif

/* 池化互斥锁/二值信号量: 仅供拿不出静态存储的调用方 (lwIP sys_mutex_new /
 * sys_sem_new) 使用。默认 0 → 静态池整块不编入 (0 B RAM)；只有显式配置
 * （Kconfig 在 LWIP && !SYS 的网络构建里默认 8 / 4）或构建脚本强定义才分配。 */
#ifndef MINI_MUTEX_POOL_SIZE
#ifdef CONFIG_OS_MUTEX_POOL_SIZE
#define MINI_MUTEX_POOL_SIZE CONFIG_OS_MUTEX_POOL_SIZE
#else
#define MINI_MUTEX_POOL_SIZE 0
#endif
#endif

#ifndef MINI_SEM_POOL_SIZE
#ifdef CONFIG_OS_SEM_POOL_SIZE
#define MINI_SEM_POOL_SIZE CONFIG_OS_SEM_POOL_SIZE
#else
#define MINI_SEM_POOL_SIZE 0
#endif
#endif

#endif /* BOARD_CONFIG_H */
