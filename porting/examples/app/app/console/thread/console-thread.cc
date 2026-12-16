#include "console-thread.hh"

namespace app
{
ConsoleThread::ConsoleThread()
{
    (void)console_system_init();
}

ConsoleThread::ConsoleThread(const Config& cfg)
    : config_(cfg)
{
    (void)console_system_init();
}

void ConsoleThread::task_entry(void* parameter)
{
    auto* self = static_cast<ConsoleThread*>(parameter);
    if (self != nullptr)
        self->thread();
}

bool ConsoleThread::console_system_init()
{
    if (config_.lable.empty())
        return false;

    return console_.init({config_.lable, config_.tx_timeout_ms});
}

void ConsoleThread::handle_line(std::string_view line)
{
    if (line.empty())
        return;

    if (line == "help")
    {
        (void)console_.write_line("commands: help, ping");
        return;
    }

    if (line == "ping")
    {
        (void)console_.write_line("pong");
        return;
    }

    (void)console_.write("echo: ");
    (void)console_.write_line(line);
}

void ConsoleThread::thread()
{
    /* 任务启动后内部自取 handle, 外部只读 (get) */
    task_handle_ = xTaskGetCurrentTaskHandle();

    /* 设备已在构造时打开; 失败则任务自删 */
    if (!console_.is_open())
    {
        task_handle_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    (void)console_.write_line("");
    (void)console_.write_line("[console] ready");

    for (;;)
    {
        (void)console_.write("> ");
        const std::size_t n =
            console_.read_line(line_buf_, sizeof(line_buf_), config_.echo, portMAX_DELAY);
        handle_line(std::string_view(line_buf_, n));
    }
}

Console& ConsoleThread::console() noexcept
{
    return console_;
}

const Console& ConsoleThread::console() const noexcept
{
    return console_;
}

TaskHandle_t ConsoleThread::get_task_handle() const noexcept
{
    return task_handle_;
}

std::uint32_t ConsoleThread::get_task_stack() const noexcept
{
    return task_stack_;
}

const char* ConsoleThread::get_task_name() const noexcept
{
    return task_name_;
}

std::uint16_t ConsoleThread::get_priority() const noexcept
{
    return priority_;
}

void ConsoleThread::set_priority(std::uint16_t priority)
{
    priority_ = priority;
}
} // namespace app
