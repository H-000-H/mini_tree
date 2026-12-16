#include "console.hh"

#include "status.h"
#include "uart-irq.hh"

namespace app
{

Console::Console(const Config& cfg)
{
    (void)init(cfg);
}

Console::~Console()
{
    (void)close();
}

bool Console::init(const Config& cfg)
{
    if (open_)
        return false;

    cfg_ = cfg;
    return open();
}

void Console::rx_isr_trampoline(void* ctx, std::uint8_t byte,
                                BaseType_t* higher_priority_task_woken) noexcept
{
    auto* self = static_cast<Console*>(ctx);
    if (self != nullptr)
        self->on_rx_isr(byte, higher_priority_task_woken);
}

bool Console::open()
{
    if (open_)
        return true;

    if (cfg_.lable.empty())
        return false;

    dev_ = device_find_by_label(cfg_.lable.data());
    if (IS_ERR_OR_NULL(dev_))
    {
        dev_ = nullptr;
        return false;
    }

    struct device* parent = device_get_parent(dev_);
    int            base   = 0;
    if (IS_ERR_OR_NULL(parent) || device_get_prop_int(parent, "uart-base", &base) != MINI_OK)
    {
        dev_ = nullptr;
        return false;
    }

    if (fifo_uni_init(&rx_fifo_, rx_buf_, 1U, static_cast<std::uint16_t>(kRxRingSize)) != BUFF_OK)
    {
        dev_ = nullptr;
        return false;
    }

    rx_dropped_  = 0U;
    last_was_cr_ = false;
    __atomic_store_n(&rx_waiter_, nullptr, __ATOMIC_RELEASE);
    uart_base_ = static_cast<std::uintptr_t>(static_cast<std::uint32_t>(base));

    /* 先在 app/interrupt 注册回调, 再打开设备 (device_open 会使能 RXNE 与 NVIC) */
    if (!irq::register_uart_rx(uart_base_, &Console::rx_isr_trampoline, this))
    {
        uart_base_ = 0U;
        dev_       = nullptr;
        return false;
    }

    if (device_open(dev_, 0) != MINI_OK)
    {
        irq::unregister_uart_rx(uart_base_, this);
        uart_base_ = 0U;
        dev_       = nullptr;
        return false;
    }

    open_ = true;
    return true;
}

bool Console::close()
{
    if (!open_)
        return true;

    const bool ok = (device_close(dev_) == MINI_OK);

    irq::unregister_uart_rx(uart_base_, this);
    __atomic_store_n(&rx_waiter_, nullptr, __ATOMIC_RELEASE);
    open_      = false;
    uart_base_ = 0U;
    dev_       = nullptr;

    return ok;
}

bool Console::is_open() const noexcept
{
    return open_ && (dev_ != nullptr);
}

bool Console::write(const void* data, std::size_t len, std::uint32_t timeout_ms)
{
    if (!is_open() || data == nullptr || len == 0U)
        return false;

    const std::uint32_t to = (timeout_ms != 0U) ? timeout_ms : cfg_.tx_timeout_ms;
    return device_write(dev_, data, len, to) == MINI_OK;
}

bool Console::write(std::string_view text)
{
    if (text.empty())
        return is_open();
    return write(text.data(), text.size(), cfg_.tx_timeout_ms);
}

bool Console::write_line(std::string_view line)
{
    if (!line.empty() && !write(line))
        return false;
    static constexpr char kCrlf[] = "\r\n";
    return write(kCrlf, sizeof(kCrlf) - 1U, cfg_.tx_timeout_ms);
}

bool Console::read_byte(std::uint8_t& out, TickType_t wait_ticks)
{
    if (!is_open())
        return false;

    if (fifo_uni_read_block(&rx_fifo_, &out, 1U, nullptr) == BUFF_OK)
        return true;

    if (wait_ticks == 0U)
        return false;

    const TickType_t start = xTaskGetTickCount();
    TaskHandle_t     self  = xTaskGetCurrentTaskHandle();

    for (;;)
    {
        /* 先登记等待者再二次检查 FIFO, 防止丢失中断唤醒 */
        __atomic_store_n(&rx_waiter_, self, __ATOMIC_RELEASE);

        if (fifo_uni_read_block(&rx_fifo_, &out, 1U, nullptr) == BUFF_OK)
        {
            __atomic_store_n(&rx_waiter_, nullptr, __ATOMIC_RELEASE);
            return true;
        }

        TickType_t remain = portMAX_DELAY;
        if (wait_ticks != portMAX_DELAY)
        {
            const TickType_t elapsed = xTaskGetTickCount() - start;
            if (elapsed >= wait_ticks)
            {
                __atomic_store_n(&rx_waiter_, nullptr, __ATOMIC_RELEASE);
                return false;
            }
            remain = wait_ticks - elapsed;
        }

        (void)ulTaskNotifyTake(pdTRUE, remain);
    }
}

std::size_t Console::read(std::uint8_t* buf, std::size_t max_len, TickType_t wait_ticks)
{
    if (!is_open() || buf == nullptr || max_len == 0U)
        return 0U;

    std::uint16_t actual = 0U;
    const std::uint16_t req = (max_len > 0xFFFFU) ? 0xFFFFU : static_cast<std::uint16_t>(max_len);

    if (fifo_uni_read_block(&rx_fifo_, buf, req, &actual) == BUFF_OK && actual > 0U)
        return static_cast<std::size_t>(actual);

    if (!read_byte(buf[0], wait_ticks))
        return 0U;

    std::size_t total = 1U;
    if (max_len > 1U)
    {
        const std::uint16_t rest = static_cast<std::uint16_t>(req - 1U);
        if (fifo_uni_read_block(&rx_fifo_, buf + 1U, rest, &actual) == BUFF_OK)
            total += static_cast<std::size_t>(actual);
    }
    return total;
}

std::size_t Console::read_line(char* buf, std::size_t buf_size, bool echo, TickType_t wait_ticks)
{
    if (!is_open() || buf == nullptr || buf_size < 2U)
        return 0U;

    std::size_t len = 0U;
    for (;;)
    {
        std::uint8_t ch = 0U;
        if (!read_byte(ch, wait_ticks))
            break;

        if (ch == '\n' && last_was_cr_)
        {
            last_was_cr_ = false;
            continue;
        }
        last_was_cr_ = (ch == '\r');

        if (ch == '\r' || ch == '\n')
        {
            if (echo)
                (void)write("\r\n");
            break;
        }

        if (ch == '\b' || ch == 0x7FU)
        {
            if (len > 0U)
            {
                --len;
                if (echo)
                    (void)write("\b \b");
            }
            continue;
        }

        if (len + 1U < buf_size)
        {
            buf[len++] = static_cast<char>(ch);
            if (echo)
                (void)write(&ch, 1U);
        }
    }

    buf[len] = '\0';
    return len;
}

std::uint32_t Console::rx_dropped() const noexcept
{
    return rx_dropped_;
}

void Console::on_rx_isr(std::uint8_t byte, BaseType_t* higher_priority_task_woken) noexcept
{
    if (fifo_uni_write_block(&rx_fifo_, &byte, 1U, nullptr) != BUFF_OK)
        rx_dropped_ = rx_dropped_ + 1U;

    TaskHandle_t waiter = __atomic_load_n(&rx_waiter_, __ATOMIC_ACQUIRE);
    if (waiter != nullptr)
        vTaskNotifyGiveFromISR(waiter, higher_priority_task_woken);
}

} // namespace app
