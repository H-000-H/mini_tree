# mini-tree 板级移植入口 (`porting/`)

> **逐文件移植指导（推荐入口）**：见 [PORTING_GUIDE.md](PORTING_GUIDE.md)——按"每个文件怎么移植"组织的左目录右方法手册，复制 `template/` 后逐项对照即可；含三类静默坑（`-I`/`.dtsi`、`OBJECT` 库、主频）的非静默加固代码。
> **离线文档中心**：[../docs/index.html](../docs/index.html)（用法与更新方式见根目录 [../README.md](../README.md)）。
> **移植检查清单**：见 [CHECKLIST.md](CHECKLIST.md)（分类清单形式，直接在编辑器中勾选 `[x]` 跟踪进度）。
> **开箱即用移植模板**：直接复制本目录下的 [template/](template/) 到新工程根目录（内含 `board/` 与去除了 `MINI_WEAK` 的全套 `hal_*.c` 强覆盖模板 + `CMakeLists.txt`），按需删留外设文件即可。
> **完整原理与设备树细节**：见 [../docs/cn/device_tree_porting.md](../docs/cn/device_tree_porting.md)。

外部工程接入 `mini-tree` 时，所有需要修改或复制的入口文件统一按下面 4 类索引查找（无需逐个翻目录）：

---

## 1. 工程接入与设备树（必改）

| 移植项 | 外部工程位置 | 说明 / 参考模板 |
| :--- | :--- | :--- |
| 根构建脚本 | `<proj>/CMakeLists.txt` | 参考 [template/CMakeLists.txt](template/CMakeLists.txt)（注入 `MINI_TREE_BOARD_PORT` / `KCONFIG_DOT` 并链接 `board_hal`） |
| 板级注入脚本 | `<proj>/board/board_port.cmake` | 参考 [template/board/board_port.cmake](template/board/board_port.cmake) |
| Kconfig 配置 | `<proj>/board/config/bare.config` | 参考 [template/board/config/bare.config](template/board/config/bare.config) |
| 板级 DTS | `<proj>/board/dts/board.dts` | 参考 [template/board/dts/board.dts](template/board/dts/board.dts) |
| 芯片 DTSI | `<proj>/board/dtsi/<soc>.dtsi` | 参考 [template/board/dtsi/example-soc.dtsi](template/board/dtsi/example-soc.dtsi)；其余 VFS/外设片段见 `../board/dtsi/` |
| 主入口与中断 | `<proj>/User/main.c`、`*_it.c` | 参考 [template/User/main.c](template/User/main.c) 与 [template/User/it_template.c](template/User/it_template.c)（`NMI` / `HardFault`；**不要**自带 `SysTick_Handler`，框架已提供） |
| 自定义节拍覆盖 | `<proj>/hal/arch_tick_port.c` | 参考 [template/hal/arch_tick_port.c](template/hal/arch_tick_port.c)（RISC-V 不用 `chosen TIM` 时按需保留；默认不在 `board_hal` 的 glob 里，需手动加入） |

---

## 2. 架构原语与节拍源（按芯片架构）

| 架构 | `mini-tree` 内置实现 | 外部需要做什么 |
| :--- | :--- | :--- |
| ARM Cortex-M | [../arch/arm/cortex-m/arch_asm.S](../arch/arm/cortex-m/arch_asm.S) + [arch_tick.c](../arch/arm/cortex-m/arch_tick.c) | 开箱即用；若改用通用 TIM 替换 SysTick，在 DTS 配 `chosen { scheduler-tim }` 或强覆盖 `arch_tick_init` |
| RISC-V | [../arch/riscv/arch_asm.S](../arch/riscv/arch_asm.S) + [arch_tick_stub.c](../arch/stub/arch_tick_stub.c) | 在 DTS 配 `chosen { scheduler-tim }`，或板级强覆盖 `arch_tick_init/deinit` 并在节拍 ISR 调用 `arch_tick_irq_handler()` |
| ESP-IDF | [../arch/esp/arch_esp.c](../arch/esp/arch_esp.c) + [arch_tick_stub.c](../arch/stub/arch_tick_stub.c) | 自动走 FreeRTOS / IDF 抽象，无需手写 |

---

## 3. 系统安全与多核中断（`hal/amp/`、`hal/system/`）

> 外部工程必须将强符号实现放在 **`OBJECT` 库** 或 **直接加入可执行目标** 中，才能覆盖 `libmini_tree.a` 里的 `MINI_WEAK` 弱符号。

| 模板文件 | 必改/关键符号 |
| :--- | :--- |
| [../hal/amp/hal_amp.c](../hal/amp/hal_amp.c) | `hal_cpu_emergency_stop_all_cores`、`hal_cpu_get_id`；RISC-V 等非 Cortex-M 须覆盖 `hal_irq_enable/disable/set_priority/get_priority` 与 `hal_is_in_isr` |
| [../hal/system/hal_platform_safety.c](../hal/system/hal_platform_safety.c) | 安全停机：`hal_platform_critical_hardware_lock`、`hal_pwm_force_stop_all`、`hal_platform_nmi_emergency_stamp` |

---

## 4. 外设 HAL 强覆盖（按板子用到的外设复制）

每个 `.c` 文件内的所有函数均已标注 `@note 平台内部约定`（写明了**应做 / 不应做**）：

- **基础 IO / 定时 / 看门狗**：
  - [../hal/gpio/hal_gpio.c](../hal/gpio/hal_gpio.c)
  - [../hal/tim/hal_tim.c](../hal/tim/hal_tim.c)
  - [../hal/iwdg/hal_iwdg.c](../hal/iwdg/hal_iwdg.c)
  - [../hal/wwdg/hal_wwdg.c](../hal/wwdg/hal_wwdg.c)
  - [../hal/rtc/hal_rtc.c](../hal/rtc/hal_rtc.c)
- **通信总线**：
  - [../hal/uart/hal_uart.c](../hal/uart/hal_uart.c)
  - [../hal/spi/hal_spi.c](../hal/spi/hal_spi.c)
  - [../hal/i2c/hal_i2c.c](../hal/i2c/hal_i2c.c)
  - [../hal/can/hal_can.c](../hal/can/hal_can.c)
  - [../hal/i2s/hal_i2s.c](../hal/i2s/hal_i2s.c)
  - [../hal/usb/hal_usb.c](../hal/usb/hal_usb.c)
- **模拟外设**：
  - [../hal/adc/hal_adc.c](../hal/adc/hal_adc.c)
  - [../hal/dac/hal_dac.c](../hal/dac/hal_dac.c)
  - [../hal/opa/hal_opa.c](../hal/opa/hal_opa.c)
- **片内存储、网络与加密算力（HAL-Only）**：
  - [../hal/flash/hal_flash.c](../hal/flash/hal_flash.c)（一份移植服务 `vfs-flash` / `mini-log` / `mini-ota`）
  - [../hal/eth/hal_eth.c](../hal/eth/hal_eth.c)（片内以太网 MAC/PHY；lwIP 侧通过 `net/port/ethif` 接入）
  - [../hal/rng/hal_rng.c](../hal/rng/hal_rng.c)（HAL-Only 真随机数，TLS 自动优先调用）
  - [../hal/crc/hal_crc.c](../hal/crc/hal_crc.c)（HAL-Only 硬件 CRC，内部互斥保护）

---

## 5. 官方移植示例（`examples/`）

| 示例目录 | 目标平台 / 架构 | 底层驱动路线 | 覆盖范围与亮点 |
| --- | --- | --- | --- |
| [`examples/ch32v307/`](examples/ch32v307/) | CH32V307（RISC-V） | WCH SPL | 完整 20 个 HAL 模块 + `ch32_hal_dma.h` 共享 DMA 辅助 |
| [`examples/stm32f103/`](examples/stm32f103/) | STM32F103C8T6（ARM Cortex-M3） | STM32 LL 为主 + CAN/USB 走 HAL | 15 个 HAL 模块 + `f103_hal_common.h` + `board/` DTS 与 CMake 接入 |
| [`examples/stm32f407/`](examples/stm32f407/) | STM32F407ZGT6（ARM Cortex-M4F） | STM32 LL 为主 + CAN 走 HAL | 19 个 HAL 模块 + `f407_hal_common.h` + `syscalls.c` + `board/` 完整配置 |
| [`examples/esp_idf/`](examples/esp_idf/) | ESP-IDF v6.1 全系列（13 款芯片通用） | ESP-IDF 官方组件驱动（`<soc/soc_caps.h>` 自动适配） | 一套组件覆盖 ESP32 / S2 / S3 / C2 / C3 / C5 / C6 / C61 / H2 / H21 / H4 / P4 / S31 |
| [`examples/app/`](examples/app/) | 全平台通用（芯片无关） | `mini-tree` VFS + FreeRTOS | 独立 C++ 应用层示例：`main.cc` + `Led` + 中断驱动 `Console` + 芯片无关 `app/interrupt/` 回调分发 |
