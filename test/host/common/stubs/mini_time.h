#ifndef MINI_TIME_H
#define MINI_TIME_H
/**
 * @file mini_time.h
 * @brief host 侧 mini_time 桩声明
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t mini_time_ms(void);
void     mini_delay_ms(uint32_t ms);

#ifdef __cplusplus
}
#endif

#endif /* MINI_TIME_H */
