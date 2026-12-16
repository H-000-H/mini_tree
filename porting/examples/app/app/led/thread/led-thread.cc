#include "led-thread.hh"

namespace app
{
LedThread::LedThread()
{
    (void)led_system_init();
}

LedThread::LedThread(const Config& cfg)
    : config_(cfg)
{
    (void)led_system_init();
}

void LedThread::task_entry(void* parameter)
{
    auto* self = static_cast<LedThread*>(parameter);
    if (self != nullptr)
        self->thread();
}

bool LedThread::led_system_init()
{
    if (config_.lable.empty())
        return false;

    return led_.init({config_.lable, config_.value});
}

void LedThread::thread()
{
    /* 任务启动后内部自取 handle, 外部只读 (get) */
    task_handle_ = xTaskGetCurrentTaskHandle();

    /* 设备已在构造时打开; 失败则任务自删 */
    if (!led_.is_open())
    {
        task_handle_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    for (;;)
    {
        (void)led_.toggle();
        vTaskDelay(pdMS_TO_TICKS(config_.delay_ms));
    }
}

Led& LedThread::led() noexcept
{
    return led_;
}

const Led& LedThread::led() const noexcept
{
    return led_;
}

TaskHandle_t LedThread::get_task_handle() const noexcept
{
    return task_handle_;
}

std::uint32_t LedThread::get_task_stack() const noexcept
{
    return task_stack_;
}

const char* LedThread::get_task_name() const noexcept
{
    return task_name_;
}

std::uint16_t LedThread::get_priority() const noexcept
{
    return priority_;
}

void LedThread::set_priority(std::uint16_t priority)
{
    priority_ = priority;
}

void LedThread::set_delay_ms(std::uint32_t delay) noexcept
{
    config_.delay_ms = delay;
}

std::uint32_t LedThread::get_delay_ms() const noexcept
{
    return config_.delay_ms;
}
} // namespace app