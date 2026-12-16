#pragma once

#include <cstdint>

#include "FreeRTOS.h"

namespace app::irq
{

/*
 * 说明: 不同芯片的中断机制差异很大 (向量名、中断函数属性、ISR 栈切换、状态/错误标志清除、
 * 优先级模型等均不相同)。本模块仅作为一层很浅的回调分发抽象, 用于隔离应用层业务与具体芯片
 * 的硬件 ISR, 并非大而全的跨芯片中断框架; 具体硬件 ISR 仍需按目标芯片自行实现。
 */

/**
 * @brief UART 接收字节中断回调 (运行在 ISR 上下文)
 * @param ctx                        注册时传入的上下文指针
 * @param byte                       接收到的字节
 * @param higher_priority_task_woken 如需任务切换由回调置 pdTRUE
 */
using UartRxCallback = void (*)(void* ctx, std::uint8_t byte,
                                BaseType_t* higher_priority_task_woken) noexcept;

/**
 * @brief 为指定 UART 外设基址注册 RX 中断回调 (芯片无关)
 * @param uart_base 外设基址或控制器标识 (来自 DTS uart-base)
 * @param cb        回调函数 (非空)
 * @param ctx       用户上下文指针
 * @return 成功返回 true; 槽位已被占用或槽位已满返回 false
 */
bool register_uart_rx(std::uintptr_t uart_base, UartRxCallback cb, void* ctx) noexcept;

/**
 * @brief 注销指定 UART 外设基址的 RX 中断回调
 * @param uart_base 外设基址或控制器标识
 * @param ctx       仅当与当前已注册上下文一致时才清除
 */
void unregister_uart_rx(std::uintptr_t uart_base, void* ctx) noexcept;

/**
 * @brief 供板级 UART ISR 调用的字节分发入口 (芯片无关)
 * @note  板级工程只需在对应芯片的 USARTx_IRQHandler / UART ISR 中读取接收字节并调用本函数,
 *        随后根据 higher_priority_task_woken 调用 portYIELD_FROM_ISR。
 */
void dispatch_uart_rx_byte(std::uintptr_t uart_base, std::uint8_t byte,
                           BaseType_t* higher_priority_task_woken) noexcept;

} // namespace app::irq
