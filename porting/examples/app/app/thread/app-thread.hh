#ifndef APP_THREAD_HH
#define APP_THREAD_HH
/**
 * @file app-thread.hh
 * @brief 应用层任务统一注册入口
 */

#ifdef __cplusplus
namespace app
{
    void register_thread();
}

extern "C" {
#endif

/* 供 C 侧 main.c 调用的包装 */
void app_thread_register(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_THREAD_HH */