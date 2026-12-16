# 通用应用层示例 (`porting/examples/app/`)

本目录提供一个**不依赖任何具体芯片型号与厂商 SDK** 的 C++ 应用层参考实现（基于 `mini-tree` VFS 设备模型 + FreeRTOS），可直接复制到任意已完成 `mini-tree` HAL 移植的板级工程（CH32 / STM32 / ESP32 等）中复用。

## 目录结构

```text
porting/examples/app/
├── main.cc                        # 通用入口: mini_tree_init -> app::register_thread -> mini_tree_start_with_schedule
└── app/
    ├── CMakeLists.txt             # app 静态库 (仅依赖 mini_tree_usage 与 freertos_kernel)
    ├── led/
    │   ├── app_led.hh / .cc       # LED 设备封装 (VFS GPIO)
    │   └── thread/
    │       └── led-thread.hh/.cc  # LED 周期翻转任务
    ├── console/
    │   ├── console.hh / .cc       # Console 串口封装 (VFS 写 + 中断事件驱动读)
    │   └── thread/
    │       └── console-thread.hh/.cc # 命令行交互任务 (无轮询/延时)
    ├── interrupt/
    │   └── uart-irq.hh / .cc      # 芯片无关 UART RX 中断回调注册与分发层
    └── thread/
        └── app-thread.hh / .cc    # 应用层任务统一注册入口
```

## 关于 `app/interrupt/` 的定位说明

> **注意**：不同芯片与架构的中断机制差异很大（向量名、编译器中断属性如 WCH `WCH-Interrupt-fast`、是否需要手动切换中断栈 `GET_INT_SP`/`FREE_INT_SP`、状态/错误标志位清除序列、DMA/FIFO/中断优先级分组等各不相同）。
>
> 本示例中的 `app/interrupt/` **只是做了一层很浅的回调分发抽象**，用于把应用层对象（如 `Console`）和具体芯片的 `IRQHandler` 解耦，并非完整的跨芯片通用中断框架。实际移植到具体芯片时，请按目标芯片手册和 SDK 自行编写硬件 ISR（清标志、收数据、处理错误），再按需转发到 `app/interrupt/` 即可。

## 接入方式

1. 将 `main.cc` 与 `app/` 复制到板级工程目录，并在根 `CMakeLists.txt` 中 `add_subdirectory(app)`、链接 `app`。
2. 在板级 DTS 中声明 `gpio-led0`（`compatible = "mt-gpios"`）与 `console`（`compatible = "mt-uart-client"`，父节点 `compatible = "mt-uart"` 且使能中断）。
3. 在板级对应芯片的 UART 中断服务函数中读取接收字节并转发到 `app::irq::dispatch_uart_rx_byte(uart_base, byte, &woken)`，随后调用 `portYIELD_FROM_ISR(woken)`。
