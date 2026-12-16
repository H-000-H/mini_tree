#ifndef LED_THREAD_HH
#define LED_THREAD_HH
#include <cstdint>
#include <string_view>
#include "FreeRTOS.h"
#include "task.h"
#include "app_led.hh"

namespace app
{
inline constexpr std::string_view kLedDefaultLabel   = "gpio-led0";
inline constexpr std::uint32_t    kLedDefaultDelayMs = 500U;
inline constexpr std::uint8_t     kLedDefaultValue   = 0U;

/**
 * @brief LED 线程: 组合持有 app::Led, 周期翻转电平
 * @note 任务参数 (栈/优先级/名称) 保存在对象内; handle 由 thread() 启动后内部保存, 外部只读
 */
class LedThread
{
    public:
        struct Config
        {
            std::string_view lable = kLedDefaultLabel;
            std::uint32_t    delay_ms = kLedDefaultDelayMs;
            std::uint8_t     value = kLedDefaultValue;
        };

        /* 构造即打开设备 (在注册阶段、调度器启动前完成, 走主栈);
         * 任务体只做翻转 + 延时, 因此任务栈可以很小 */
        LedThread();
        explicit LedThread(const Config& cfg);
        ~LedThread() = default;

        /* FreeRTOS 任务入口 */
        static void task_entry(void* parameter);

        /* 任务主循环 */
        void thread();

        /* 访问组合持有的 LED 设备对象 */
        Led& led() noexcept;
        const Led& led() const noexcept;

        TaskHandle_t get_task_handle() const noexcept;
        std::uint32_t get_task_stack() const noexcept; /* 字节 */
        const char* get_task_name() const noexcept;
        std::uint16_t get_priority() const noexcept;
        void set_priority(std::uint16_t priority);

        void set_delay_ms(std::uint32_t delay) noexcept;
        std::uint32_t get_delay_ms() const noexcept;

    private:
        bool led_system_init();

        Led          led_;
        Config       config_{};
        const char*  task_name_   = "led-thread";
        TaskHandle_t task_handle_ = nullptr;
        std::uint16_t priority_   = 3U;
        std::uint32_t task_stack_ = 512U; /* 字节: 仅 toggle + vTaskDelay */
};
} // namespace app
#endif