#include "uart-irq.hh"

#include <cstddef>

namespace
{
constexpr std::size_t kMaxUartIrqSlots = 4U;

struct UartRxSlot
{
    std::uintptr_t           uart_base = 0U;
    app::irq::UartRxCallback cb        = nullptr;
    void*                    ctx       = nullptr;
};

UartRxSlot g_uart_rx_slots[kMaxUartIrqSlots]{};
} // namespace

namespace app::irq
{

bool register_uart_rx(std::uintptr_t uart_base, UartRxCallback cb, void* ctx) noexcept
{
    if (uart_base == 0U || cb == nullptr)
        return false;

    UartRxSlot* free_slot = nullptr;
    for (UartRxSlot& slot : g_uart_rx_slots)
    {
        const std::uintptr_t base = __atomic_load_n(&slot.uart_base, __ATOMIC_ACQUIRE);
        if (base == uart_base)
        {
            const UartRxCallback cur_cb  = __atomic_load_n(&slot.cb, __ATOMIC_ACQUIRE);
            void* const          cur_ctx = __atomic_load_n(&slot.ctx, __ATOMIC_RELAXED);
            if (cur_cb != nullptr && cur_ctx != ctx)
                return false;

            __atomic_store_n(&slot.ctx, ctx, __ATOMIC_RELAXED);
            __atomic_store_n(&slot.cb, cb, __ATOMIC_RELEASE);
            return true;
        }
        if (free_slot == nullptr && base == 0U)
            free_slot = &slot;
    }

    if (free_slot == nullptr)
        return false;

    /* 先写 base 与 ctx, 最后 release 发布 cb, 保证 ISR 看到非空 cb 时字段已就绪 */
    __atomic_store_n(&free_slot->uart_base, uart_base, __ATOMIC_RELAXED);
    __atomic_store_n(&free_slot->ctx, ctx, __ATOMIC_RELAXED);
    __atomic_store_n(&free_slot->cb, cb, __ATOMIC_RELEASE);
    return true;
}

void unregister_uart_rx(std::uintptr_t uart_base, void* ctx) noexcept
{
    if (uart_base == 0U)
        return;

    for (UartRxSlot& slot : g_uart_rx_slots)
    {
        if (__atomic_load_n(&slot.uart_base, __ATOMIC_ACQUIRE) == uart_base &&
            __atomic_load_n(&slot.ctx, __ATOMIC_RELAXED) == ctx)
        {
            /* 先清 cb 再清 ctx 与 base, 避免 ISR 读到空 ctx */
            __atomic_store_n(&slot.cb, nullptr, __ATOMIC_RELEASE);
            __atomic_store_n(&slot.ctx, nullptr, __ATOMIC_RELAXED);
            __atomic_store_n(&slot.uart_base, static_cast<std::uintptr_t>(0U), __ATOMIC_RELEASE);
            return;
        }
    }
}

void dispatch_uart_rx_byte(std::uintptr_t uart_base, std::uint8_t byte,
                           BaseType_t* higher_priority_task_woken) noexcept
{
    for (const UartRxSlot& slot : g_uart_rx_slots)
    {
        if (__atomic_load_n(&slot.uart_base, __ATOMIC_ACQUIRE) != uart_base)
            continue;

        const UartRxCallback cb  = __atomic_load_n(&slot.cb, __ATOMIC_ACQUIRE);
        void* const          ctx = __atomic_load_n(&slot.ctx, __ATOMIC_RELAXED);
        if (cb != nullptr)
            cb(ctx, byte, higher_priority_task_woken);
        return;
    }
}

} // namespace app::irq

/*
 * 注意: 每个芯片的 UART 中断写法都不一样 (如向量名、中断属性、是否切 ISR 栈、
 * RXNE/ORE 标志清除顺序等), 这里只是浅抽象一层字节回调分发, 硬件 ISR 需按具体芯片自行编写:
 *
 *   extern "C" void USART1_IRQHandler(void) {
 *       BaseType_t woken = pdFALSE;
 *       while (uart_has_rx_or_ore(USART1)) {
 *           uint8_t ch = uart_read_dr(USART1);
 *           app::irq::dispatch_uart_rx_byte(USART1_BASE, ch, &woken);
 *       }
 *       portYIELD_FROM_ISR(woken);
 *   }
 */
