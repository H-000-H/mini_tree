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
    │   ├── console.hh / .cc       # Console 串口封装 (VFS 写 + UART_CMD_SET_RX_CB 中断事件驱动读)
    │   └── thread/
    │       └── console-thread.hh/.cc # 命令行交互任务 (无轮询/延时)
    └── thread/
        └── app-thread.hh / .cc    # 应用层任务统一注册入口
```

## 中断与 VFS 配合方式

> `app/` 层**不写任何硬件 `IRQHandler` 或寄存器地址**。`Console` 在 `open()` 时通过 `device_ioctl(dev_, UART_CMD_SET_RX_CB, ...)` 挂载接收回调。
>
> 板级 `*_it.c` 中的串口中断函数负责清硬件标志、读取字节，并通过 `vfs_uart_get_hal_host()` 拿到主机句柄调用 `hal_uart_rx_put_isr(host, byte)` 即可自动喂入 `rx_fifo` 并唤醒 `Console`。

## 接入方式

1. 将 `main.cc` 与 `app/` 复制到板级工程目录，并在根 `CMakeLists.txt` 中 `add_subdirectory(app)`、链接 `app`。
2. 在板级 DTS 中声明 `gpio-led0`（`compatible = "mt-gpios"`）与 `console`（`compatible = "mt-uart-client"`，父节点 `compatible = "mt-uart"` 且使能中断）。
3. 在板级 `*_it.c` 对应芯片的 UART 中断服务函数中清标志、读出字节并调用 `hal_uart_rx_put_isr(vfs_uart_get_hal_host(dev), byte)`。
