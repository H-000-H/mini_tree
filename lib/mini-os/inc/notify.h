#ifndef __NOTIFY_H__
#define __NOTIFY_H__
#ifdef __cplusplus
extern "C" {
#endif
#include "redef.h"
#include "semaphore.h"
typedef struct mini_os_notify mini_os_notify_t;
/**
 * @brief Notification structure
 * @details bits is a bitmap of notification bits it's can be used to notify multiple things in one thread
 *  - or multiple thread 
 */
struct mini_os_notify 
{
    struct mini_os_semaphore sem;
    mini_os_uint32_t         bits;/**/
};

void mini_os_notify_init(mini_os_notify_t *notify, mini_os_uint32_t bits);
mini_os_err_t mini_os_notify_give(mini_os_notify_t *notify);
mini_os_err_t mini_os_notify_take(mini_os_notify_t *notify, mini_os_tick_t timeout);
#ifdef __cplusplus
}
#endif
#endif
