#include "app-thread.hh"

#include <cstdint>

#include "console-thread.hh"
#include "led-thread.hh"

#include "FreeRTOS.h"
#include "task.h"

namespace
{
// FreeRTOS 的 xTaskCreate 栈深度以 StackType_t (字) 为单位
constexpr configSTACK_DEPTH_TYPE to_stack_words(std::uint32_t bytes) noexcept
{
    return static_cast<configSTACK_DEPTH_TYPE>(
        (bytes + sizeof(StackType_t) - 1U) / sizeof(StackType_t));
}
} // namespace

namespace app
{
void register_thread()
{
    static bool registered = false;
    if (registered)
        return;

    static LedThread s_led;
    const BaseType_t led_ok = xTaskCreate(LedThread::task_entry,
                                          s_led.get_task_name(),
                                          to_stack_words(s_led.get_task_stack()),
                                          &s_led,
                                          s_led.get_priority(),
                                          nullptr);
    if (led_ok != pdPASS)
        return;

    static ConsoleThread s_console;
    const BaseType_t     console_ok = xTaskCreate(ConsoleThread::task_entry,
                                                  s_console.get_task_name(),
                                                  to_stack_words(s_console.get_task_stack()),
                                                  &s_console,
                                                  s_console.get_priority(),
                                                  nullptr);
    if (console_ok != pdPASS)
        return;

    registered = true;
}
} // namespace app

extern "C" void app_thread_register(void)
{
    app::register_thread();
}
