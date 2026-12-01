/**
 * @file minierr.h
 * @author H-000-H
 * @brief Kernel error codes.
 * @details Uses <status.h> aliases inside mini-tree and numerically identical
 *          standalone values (-1..-13) otherwise, so MINI_OS_ERR_* and MINI_ERR_*
 *          convert at zero cost. Kernel-private codes occupy slot -256..-287 and
 *          must stay synchronized with <status.h>.
 * @copyright SPDX-License-Identifier: Apache-2.0
 */
#ifndef MINI_OS_ERR_H
#define MINI_OS_ERR_H

#include <redef.h>
// clang-format off
#if __has_include(<config.h>) && __has_include(<compiler_compat.h>)
#include <status.h>
#define MINI_OS_OK MINI_OK
#define MINI_OS_ERR_INVAL MINI_ERR_INVAL       /**< invalid parameter */
#define MINI_OS_ERR_ISR MINI_ERR_ISR           /**< illegal call from ISR context */
#define MINI_OS_ERR_NOMEM MINI_ERR_NOMEM       /**< out of memory */
#define MINI_OS_ERR_IO MINI_ERR_IO             /**< physical I/O error */
#define MINI_OS_ERR_BUSY MINI_ERR_BUSY         /**< resource busy */
#define MINI_OS_ERR_AGAIN MINI_ERR_AGAIN       /**< resource unavailable, try again */
#define MINI_OS_ERR_NOSPC MINI_ERR_NOSPC       /**< no space or channel left */
#define MINI_OS_ERR_TIMEOUT MINI_ERR_TIMEOUT   /**< operation timed out */
#define MINI_OS_ERR_HW_FATAL MINI_ERR_HW_FATAL /**< unrecoverable hardware fault */
#define MINI_OS_ERR_DEFER MINI_ERR_DEFER       /**< dependency not ready, defer */
#define MINI_OS_ERR_NODEV MINI_ERR_NODEV       /**< device missing or removed */
#define MINI_OS_ERR_NOTSUPP MINI_ERR_NOTSUPP   /**< operation not supported */
#define MINI_OS_ERR_STATE MINI_ERR_STATE       /**< invalid state transition */

/* Kernel-private codes (mini-os slot: -256..-287) */
#define MINI_OS_ERR_DEAD (-256)        /**< thread terminated or sync object killed */
#define MINI_OS_ERR_NOTREADY (-257)    /**< scheduler not started or no ready thread */
#define MINI_OS_ERR_RANGE (-258)       /**< priority or parameter out of range */
#define MINI_OS_ERR_DESTROYED (-259)   /**< object destroyed or storage mismatch */
#define MINI_OS_ERR_OVERFLOW (-260)    /**< recursion depth or counter overflow */
#define MINI_OS_ERR_CORRUPT (-261)     /**< heap corruption, double free, or bad pointer */
#define MINI_OS_ERR_PERM (-262)        /**< caller is not the owner */
#define MINI_OS_ERR_NOT_STARTED (-263) /**< timer not running */
#define MINI_OS_ERR_REJECT (-264)      /**< destroy rejected: object still referenced */
#else
#define MINI_OS_OK 0
#define MINI_OS_ERR_INVAL -1           /**< invalid parameter */
#define MINI_OS_ERR_ISR -2             /**< illegal call from ISR context */
#define MINI_OS_ERR_NOMEM -3           /**< out of memory */
#define MINI_OS_ERR_IO -4              /**< physical I/O error */
#define MINI_OS_ERR_BUSY -5            /**< resource busy */
#define MINI_OS_ERR_AGAIN -6           /**< resource unavailable, try again */
#define MINI_OS_ERR_NOSPC -7           /**< no space or channel left */
#define MINI_OS_ERR_TIMEOUT -8         /**< operation timed out */
#define MINI_OS_ERR_HW_FATAL -9        /**< unrecoverable hardware fault */
#define MINI_OS_ERR_DEFER -10          /**< dependency not ready, defer */
#define MINI_OS_ERR_NODEV -11          /**< device missing or removed */
#define MINI_OS_ERR_NOTSUPP -12        /**< operation not supported */
#define MINI_OS_ERR_STATE -13          /**< invalid state transition */

/* Kernel-private codes (mini-os slot: -256..-287) */
#define MINI_OS_ERR_DEAD (-256)        /**< thread terminated or sync object killed */
#define MINI_OS_ERR_NOTREADY (-257)    /**< scheduler not started or no ready thread */
#define MINI_OS_ERR_RANGE (-258)       /**< priority or parameter out of range */
#define MINI_OS_ERR_DESTROYED (-259)   /**< object destroyed or storage mismatch */
#define MINI_OS_ERR_OVERFLOW (-260)    /**< recursion depth or counter overflow */
#define MINI_OS_ERR_CORRUPT (-261)     /**< heap corruption, double free, or bad pointer */
#define MINI_OS_ERR_PERM (-262)        /**< caller is not the owner */
#define MINI_OS_ERR_NOT_STARTED (-263) /**< timer not running */
#define MINI_OS_ERR_REJECT (-264)      /**< destroy rejected: object still referenced */
#endif
// clang-format on
#endif
