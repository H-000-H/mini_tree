# 外设与设备矩阵

> 中间件提供的可用硬件抽象层（HAL / VFS / bus）清单，与 `board/` 设备模型、dtc-lite 编译期探针的关系。新增外设需配套 HAL + 设备树绑定，详见 [driver_guide.md](driver_guide.md)。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 选外设 / 写驱动 |
| **相关** | [architecture.md](architecture.md)（§2.1 覆盖）· [driver_guide.md](driver_guide.md) |

---

## 1. 设备树绑定与编译期探针

所有外设经 dtc-lite 在编译期用设备树节点匹配，框架 `board_driver_probe_all` 仅在设备树存在对应 `compatible` 时注册驱动。无设备树节点 = 不编对应驱动。详见 [driver_guide.md](driver_guide.md) §2。

| 类别 | 绑定路径 `dt-bindings/` | 说明 |
| :--- | :--- | :--- |
| GPIO | `board/dt-bindings/gpio/gpio-parameter.h` | 引脚号 / 极性的通用宏 |
| SPI | `board/dt-bindings/spi/spi-parameter.h` | 帧格式 / 时钟极性的通用宏 |
| UART | `board/dt-bindings/uart/uart-parameter.h` | 波特率 / 流控的通用宏 |
| TIM | `board/dt-bindings/tim/tim-parameter.h` | 定时器分频 / 通道的通用宏 |

---

## 2. HAL 矩阵

| 外设 | HAL 路径 | 后端 / 依赖 |
| :--- | :--- | :--- |
| GPIO | `hal/gpio/hal_gpio.{h,c}` | 经 `vfs/gpio` 暴露 |
| UART | `hal/uart/hal_uart.{h,c}` | 依赖 `bus/uart` |
| SPI | `hal/spi/hal_spi.{h,c}` | 依赖 `bus/spi` |
| I2C | `hal/i2c/hal_i2c.{h,c}` | 依赖 `bus/i2c` |
| CAN | `hal/can/hal_can.{h,c}` | 依赖 `bus/can` |
| I2S | `hal/i2s/hal_i2s.{h,c}` | 依赖 `bus/i2s` |
| USB | `hal/usb/hal_usb.{h,c}` | 无 `bus/usb`；板级 4 个硬件钩子 + 默认内置 TinyUSB Device 后端 (`hal_usb_tusb.c`) |
| TIM / PWM | `hal/tim/hal_tim.{h,c}` | 经 `vfs/tim` 暴露 |
| ADC / DAC / OPA | `hal/{adc,dac,opa}/hal_*.{h,c}` | 经 `vfs/{adc,dac,opa}` 暴露 |
| RTC / IWDG / WWDG | `hal/{rtc,iwdg,wwdg}/hal_*.{h,c}` | 经 `vfs/{rtc,iwdg,wwdg}` 暴露 |
| Flash | `hal/flash/hal_flash.{h,c}` | 经 `vfs/flash` + `system/flash_bridge` 服务日志/OTA |
| Ethernet | `hal/eth/hal_eth.{h,c}` | 经 `vfs/eth`（二层帧），lwIP 走 `net/port/ethif` |
| RNG / CRC | `hal/{rng,crc}/hal_*.{h,c}` | **HAL-Only**（不走 VFS；TLS 自动优先调用 `hal_rng_read`） |
| AMP / Platform Safety | `hal/amp/hal_amp.{h,c}` · `hal/system/hal_platform_safety.{h,c}` | **HAL-Only**（多核/中断/安全停机） |

> 所有 HAL 提供 weak 空实现，无板级即可编过；且每份 HAL `.c` 函数内均附 `@note 平台内部约定`。

---

## 3. VFS 矩阵

| 外设 | VFS 路径 | 依赖 |
| :--- | :--- | :--- |
| GPIO / TIM / RTC / IWDG / WWDG | `vfs/{gpio,tim,rtc,iwdg,wwdg}/` | 对应 `hal/*` |
| ADC / DAC / OPA | `vfs/{adc,dac,opa}/` | 对应 `hal/*`（`vfs-opa` 演示可选 `open`/`close` = `NULL`） |
| Flash | `vfs/flash/vfs-flash.{c,h}` | `hal/flash`（并由 `flash_bridge` 桥接 `mini-log` / `mini-ota`） |
| Ethernet | `vfs/eth/vfs-eth.{c,h}` | `hal/eth`（零 lwIP 依赖） |
| UART / SPI / I2C / CAN / I2S | `vfs/{uart,spi,i2c,can,i2s}/` | `hal/*` + `bus/*`（O(1) 客户端句柄） |
| USB Device（CDC-ACM / ECM-RNDIS-NCM / HID） | `vfs/usb/vfs-usb.{c,h}` | `hal/usb`（默认内置 TinyUSB 后端；可关闭 `CONFIG_USB_TINYUSB` 改用原厂栈覆盖） |

---

## 4. Bus 矩阵

> 所有总线共用的池分配、类型校验、引用计数与异步桥接统一收敛在 [board/src/bus.c](../../board/src/bus.c)，对外暴露强类型 `struct xxx_bus_client *` 句柄。

| 总线 | Bus 路径 | 说明 |
| :--- | :--- | :--- |
| UART / SPI / I2C / CAN / I2S / USB | `bus/{uart,spi,i2c,can,i2s,usb}/` | 统一挂载 `board/src/bus.c` 生命周期，无虚表与 `strcmp` |

---

## 5. 添加新外设

1. 加 `dt-bindings/<name>.h` 参数宏（中间件通用）。
2. 写 `hal/<name>/hal_<name>.{h,c}`（含 weak 空实现）。
3. 写 `vfs/<name>/vfs-<name>.{c,h}`（如经 VFS 暴露）。
4. 写 `drivers/<chip>/` 产品驱动（`DRIVER_REGISTER` + dtc-lite 探针）。
5. 板级 `dtsi/` 加节点（或平台用 `mini_tree_register(DTSI ...)` 指向）。
6. 跑 `dtc-lite` 验证编译期探针命中。

详见 [driver_guide.md](driver_guide.md)。

---

## 相关文档

- [architecture.md](architecture.md) · [driver_guide.md](driver_guide.md) · [file_index.md](file_index.md)
