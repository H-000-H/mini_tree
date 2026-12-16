#ifndef CONSOLE_THREAD_HH
#define CONSOLE_THREAD_HH

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "FreeRTOS.h"
#include "task.h"

#include "console.hh"

namespace app
{
inline constexpr std::string_view kConsoleDefaultLabel       = "console";
inline constexpr std::uint32_t    kConsoleDefaultTxTimeoutMs = 100U;
inline constexpr std::size_t      kConsoleLineBufSize        = 64U;

/**
 * @brief Console 线程: 组合持有 app::Console, 中断事件驱动收发交互
 * @note 任务参数 (栈/优先级/名称) 保存在对象内; handle 由 thread() 启动后内部保存, 外部只读
 */
class ConsoleThread
{
    public:
        struct Config
        {
            std::string_view lable         = kConsoleDefaultLabel;
            std::uint32_t    tx_timeout_ms = kConsoleDefaultTxTimeoutMs;
            bool             echo          = true;
        };

        /* 构造即打开设备 (在注册阶段、调度器启动前完成, 走主栈) */
        ConsoleThread();
        explicit ConsoleThread(const Config& cfg);
        ~ConsoleThread() = default;

        /* FreeRTOS 任务入口 */
        static void task_entry(void* parameter);

        /* 任务主循环 (中断唤醒, 无轮询/延时) */
        void thread();

        /* 访问组合持有的 Console 设备对象 */
        Console&       console() noexcept;
        const Console& console() const noexcept;

        TaskHandle_t  get_task_handle() const noexcept;
        std::uint32_t get_task_stack() const noexcept; /* 字节 */
        const char*   get_task_name() const noexcept;
        std::uint16_t get_priority() const noexcept;
        void          set_priority(std::uint16_t priority);

    private:
        bool console_system_init();
        void handle_line(std::string_view line);

        Console       console_;
        Config        config_{};
        char          line_buf_[kConsoleLineBufSize]{};
        const char*   task_name_   = "console-thread";
        TaskHandle_t  task_handle_ = nullptr;
        std::uint16_t priority_    = 4U;
        std::uint32_t task_stack_  = 1024U; /* 字节 */
};
} // namespace app

#endif /* CONSOLE_THREAD_HH */
