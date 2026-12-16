#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "FreeRTOS.h"
#include "task.h"

#include "buffer.h"
#include "vfs-uart.h"

namespace app
{

/**
 * @brief Console 串口设备封装: 打开 mt-uart-client 设备, VFS 写 + 中断驱动 RX
 */
class Console
{
    public:
        static constexpr std::size_t kRxRingSize = 256U; /* 必须是 2 的幂 */

        struct Config
        {
            std::string_view lable         = "console";
            std::uint32_t    tx_timeout_ms = 100U;
        };

        /* 静态/全局实例: 放在 .bss 零初始化, 不访问设备;
         * 必须在 mini_tree_init() 之后调用 init() 才能真正打开 */
        Console() = default;
        /* 便捷构造: 构造即 init() (用于函数内 static / 局部对象) */
        explicit Console(const Config& cfg);
        ~Console();

        Console(const Console&)            = delete;
        Console& operator=(const Console&) = delete;

        /* 配置 + 打开; 已打开时返回 false (先 close() 再 init()) */
        bool init(const Config& cfg);

        bool open();
        bool close();
        bool is_open() const noexcept;

        /* 同步发送 (走 VFS device_write) */
        bool write(const void* data, std::size_t len, std::uint32_t timeout_ms = 0U);
        bool write(std::string_view text);
        bool write_line(std::string_view line);

        /* 中断事件驱动接收 (基于 Task Notification 阻塞等待, 无轮询/延时) */
        bool        read_byte(std::uint8_t& out, TickType_t wait_ticks = portMAX_DELAY);
        std::size_t read(std::uint8_t* buf, std::size_t max_len,
                         TickType_t wait_ticks = portMAX_DELAY);
        std::size_t read_line(char* buf, std::size_t buf_size, bool echo = true,
                              TickType_t wait_ticks = portMAX_DELAY);

        std::uint32_t rx_dropped() const noexcept;

    private:
        static void rx_isr_trampoline(void* ctx, std::uint8_t byte,
                                      BaseType_t* higher_priority_task_woken) noexcept;
        void on_rx_isr(std::uint8_t byte, BaseType_t* higher_priority_task_woken) noexcept;

        Config               cfg_{};
        struct device*       dev_        = nullptr;
        std::uintptr_t       uart_base_  = 0U;
        struct fifo_uni_spsc rx_fifo_{};
        std::uint8_t         rx_buf_[kRxRingSize]{};
        TaskHandle_t         rx_waiter_  = nullptr;
        volatile std::uint32_t rx_dropped_ = 0U;
        bool                 last_was_cr_ = false;
        bool                 open_        = false;
};

} // namespace app
