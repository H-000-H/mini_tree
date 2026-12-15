# mini-tree

> Platform-agnostic embedded C middleware featuring a Linux-style device tree (`dtc-lite`), zero-allocation static driver model, unified bus lifecycle, and four selectable OS backends (bare-metal / `mini-os` / FreeRTOS / RT-Thread) — without forcing an OS abstraction layer on user applications.

---

## English

### 1. Overview

`mini-tree` separates hardware adaptation from driver logic and application code:

- **Device Tree & Codegen (`tools/dts/dtc-lite.py`, `tools/kconfig/`)**: Parses board `.dts`/`.dtsi` files at configure time to generate `board_nodes.h`, `board_devtable.c`, `board_probe.c`, and Kconfig `config.h`, with zero runtime `strcmp` lookups.
- **Unified Device & Driver Model (`board/`)**:
  - Static device pool (`struct device` with `void *bus_host`) and lockless `dev_lifecycle` reference counting.
  - Optional `file_operations.open` / `init` / `close`: simple peripherals that initialize in `probe()` can leave `open` and `close` as `NULL` and become `DEVICE_STATUS_RUNNING` automatically.
  - Weak driver registration (`DRIVER_REGISTER_WEAK`) allows upper-layer boards to override or rename drivers without modifying in-tree VFS sources.
- **Unified Bus Lifecycle (`board/src/bus.c`, `bus/*`)**:
  - Shared host/client pool, parent-child bus type checks, idempotent pointer registration, exclusive/shared hardware refcounting, and critical-section-protected async bridges.
  - Protocol buses (`spi`, `i2c`, `uart`, `can`, `i2s`) expose O(1) typed `struct xxx_bus_client *` handles with no virtual-function table overhead.
- **USB Device Subsystem (`hal/usb/`, `vfs/usb/`)**: the built-in TinyUSB Device backend (`CONFIG_USB_TINYUSB`, default on) exposes CDC-ACM / HID / CDC-ECM-RNDIS-NCM through the VFS (`mt-usb`, `mt-usb-cdc-acm`, `mt-usb-cdc-ecm`, `mt-usb-hid`). A board only implements the 4 hardware hooks in `hal_usb.c` and calls `hal_usb_irq_handler()` from its USB ISR; disabling `CONFIG_USB_TINYUSB` lets it override `hal_usb_*` with a vendor stack.
- **Thin HAL & Architecture Layer (`hal/`, `arch/`)**:
  - Weak HAL stubs (`hal_*.c`) overridden by strong symbols in the board project.
  - Real assembly primitives (`arch/arm/cortex-m/`, `arch/riscv/`, `arch/esp/`, `arch/stub/`) for critical sections, WFI, and tick hooks.
- **Unified Flash Bridge (`system/include/flash_bridge.h`)**:
  - Board ports implement a single `hal_flash` driver + DTS `mt-flash` partitions.
  - `mini_log_flash_bind_dev()` and `mini_ota_flash_bind_devs()` forward `mini-log` and `mini-ota` operations directly through `vfs-flash` (`device_ioctl(FLASH_CMD_*)`).
- **Zero Linker-Script Hack (`core/include/status.h`)**:
  - `ERR_PTR` / `IS_ERR` / `PTR_ERR` encode errors in the top 4 KB via compile-time `ERR_BASE` (`(uintptr_t)(-(intptr_t)4096)`), requiring no `error_symbols.ld` or custom linker script symbols.

### 2. Directory Layout

| Directory | Responsibility |
| :--- | :--- |
| `arch/` | Architecture assembly (`arch_asm.S`) & tick sources (`arm/cortex-m`, `riscv`, `esp`, `stub`) |
| `core/` | Status codes (`status.h`), critical sections, time, slot bitmap (`mini_slot`), EventBus, and backend dispatch (`bare`, `mini_os`, `freertos`, `rtthread`) |
| `hal/` | Weak hardware HAL contracts (`gpio`, `spi`, `i2c`, `uart`, `can`, `i2s`, `usb`, `tim`, `adc`, `dac`, `opa`, `rtc`, `iwdg`, `wwdg`, `flash`, `eth`, `rng`, `crc`, `amp`, `system`) |
| `board/` | `device`, `dev_lifecycle`, `driver` probe/remove, unified `bus.c`, and DTS fragments (`board/dtsi/`) |
| `bus/` | Protocol bus layers (`spi`, `i2c`, `uart`, `can`, `i2s`) |
| `vfs/` | Device VFS drivers (`file_operations` + `ioctl`) |
| `system/` | Two-stage startup (`system_init`), safe shutdown (`safe_state`), and Flash bridge (`flash_bridge`) |
| `porting/` | Unified porting entry ([porting/README.md](porting/README.md)), ready-to-copy [template/](porting/template/), and [CHECKLIST.md](porting/CHECKLIST.md) |
| `lib/` | Optional in-tree submodules (`mini-os`, `mini-ota`, `sys_cmd`) |
| `mini-log/` | Crash/console/flash ring logger |
| `net/` | lwIP netif ports (`ethif`, `usbethif`, `pppif`), TCP, TLS, HTTP/HTTPS, MQTT/MQTTS/Broker glue |
| `tools/` | `dtc-lite.py`, `kconfig/`, `gen_compile_db.py`, `gen_magic_defs.py` |
| `docs/` | Detailed documentation ([English](docs/en/SUMMARY.md) / [Chinese](docs/cn/SUMMARY.md)) |

### 3. Quick Integration (CMake)

1. Copy [porting/template/](porting/template/) into your board project (`CMakeLists.txt`, `board/board_port.cmake`, `board/dts/board.dts`, `board/config/bare.config`, and required `hal/*.c` files).
2. In your project `CMakeLists.txt`, set `MINI_TREE_BOARD_PORT` and `KCONFIG_DOT`, then `add_subdirectory(<path/to/mini-tree> _mini_tree)` and link `mini_tree`.
3. In your `board_port.cmake`, register your DTS/DTSI and optional OS/libraries via `mini_tree_register(DTS ...)` / `mini_tree_register(LIB ...)`.
4. Follow [porting/CHECKLIST.md](porting/CHECKLIST.md) to track your board bring-up progress.

### 4. Documentation Index

- English docs: [docs/en/SUMMARY.md](docs/en/SUMMARY.md) · [docs/en/getting_started.md](docs/en/getting_started.md) · [docs/en/architecture.md](docs/en/architecture.md) · [docs/en/device_tree_porting.md](docs/en/device_tree_porting.md)
- Porting hub: [porting/README.md](porting/README.md) · [test/TEST.md](test/TEST.md)

---

## 中文

### 1. 概述

`mini-tree` 是一个平台无关的嵌入式 C 中间件，采用 Linux 风格设备树（`dtc-lite`）与静态驱动模型，支持 **裸机 / mini-os / FreeRTOS / RT-Thread** 四种后端，同时不向应用层强加 OS 抽象层，也不绑定任何厂商 SDK：

- **设备树与编译期代码生成（`tools/dts/dtc-lite.py`、`tools/kconfig/`）**：在 CMake 配置期解析板级 `.dts`/`.dtsi`，生成 `board_nodes.h`、`board_devtable.c`、`board_probe.c` 与 Kconfig `config.h`，运行期零 `strcmp` 查找。
- **统一设备与驱动模型（`board/`）**：
  - 静态设备池（`struct device` 内置 `void *bus_host` 宿主指针）与无锁 `dev_lifecycle` 引用计数。
  - `file_operations.open` / `init` / `close` 均为可选：在 `probe()` 内即可完成初始化的常驻外设可直接留 `NULL`，probe 成功后自动进入 `DEVICE_STATUS_RUNNING`。
  - 支持弱注册 `DRIVER_REGISTER_WEAK`，上层板级工程可随时强覆盖或自定义驱动名，无需改动库内 VFS 源码。
- **统一总线生命周期（`board/src/bus.c`、`bus/*`）**：
  - 公共的 host/client 池分配、父子总线类型校验、指针幂等注册、独占/共享硬件引用计数与临界区保护的异步桥接。
  - 五条总线（`spi`、`i2c`、`uart`、`can`、`i2s`）全部对外暴露强类型 O(1) 句柄 `struct xxx_bus_client *`，无虚表开销。
- **USB Device 子系统（`hal/usb/`、`vfs/usb/`）**：默认内置 TinyUSB Device 后端（`CONFIG_USB_TINYUSB`），经 VFS 暴露 CDC-ACM / HID / CDC-ECM-RNDIS-NCM（`mt-usb`、`mt-usb-cdc-acm`、`mt-usb-cdc-ecm`、`mt-usb-hid`）。板级只需实现 `hal_usb.c` 的 4 个硬件钩子并在 USB ISR 调用 `hal_usb_irq_handler()`；关闭 `CONFIG_USB_TINYUSB` 可用原厂栈/CherryUSB 强覆盖 `hal_usb_*`。
- **薄 HAL 与架构汇编层（`hal/`、`arch/`）**：
  - 全套弱符号 `hal_*.c` 供板级按需强覆盖。
  - 独立汇编与节拍层（`arch/arm/cortex-m/`、`arch/riscv/`、`arch/esp/`、`arch/stub/`）统一提供临界区、WFI 与系统节拍接入。
- **统一 Flash 转发层（`system/include/flash_bridge.h`）**：
  - 板级只需移植唯一一份 `hal_flash` 并在 DTS 中声明 `mt-flash` 分区节点。
  - 通过 `mini_log_flash_bind_dev()` 与 `mini_ota_flash_bind_devs()`，直接经由 `vfs-flash` 的 `device_ioctl(FLASH_CMD_*)` 转发给 `mini-log` 与 `mini-ota`。
- **零链接脚本侵入（`core/include/status.h`）**：
  - `ERR_PTR` / `IS_ERR` / `PTR_ERR` 直接在 C 头文件通过编译期常量 `ERR_BASE`（`((uintptr_t)(-(intptr_t)4096))`）编码，不再需要 `error_symbols.ld` 或外部链接符号。

### 2. 目录结构

| 目录 | 职责 |
| :--- | :--- |
| `arch/` | 架构汇编（`arch_asm.S`）与系统节拍源（`arm/cortex-m`、`riscv`、`esp`、`stub`） |
| `core/` | 状态码（`status.h`）、临界区、时间、槽位位图（`mini_slot`）、EventBus 与四后端适配（`bare`/`mini_os`/`freertos`/`rtthread`） |
| `hal/` | 弱符号硬件抽象契约（`gpio`、`spi`、`i2c`、`uart`、`can`、`i2s`、`usb`、`tim`、`adc`、`dac`、`opa`、`rtc`、`iwdg`、`wwdg`、`flash`、`eth`、`rng`、`crc`、`amp`、`system`） |
| `board/` | `device`、`dev_lifecycle`、`driver` probe/remove、统一 `bus.c` 及共享 DTSI 片段（`board/dtsi/`） |
| `bus/` | 协议总线层（`spi`、`i2c`、`uart`、`can`、`i2s`） |
| `vfs/` | 统一设备 VFS 驱动（`file_operations` + `ioctl`） |
| `system/` | 两段式启动（`system_init`）、安全停机（`safe_state`）与 Flash 转发层（`flash_bridge`） |
| `porting/` | 统一移植入口（[porting/README.md](porting/README.md)）、开箱模板（[template/](porting/template/)）与移植清单（[CHECKLIST.md](porting/CHECKLIST.md)） |
| `lib/` | 可选仓内子模块（`mini-os`、`mini-ota`、`sys_cmd`） |
| `mini-log/` | 故障/控制台/Flash 环形日志模块 |
| `net/` | lwIP 网卡适配（`ethif`、`usbethif`、`pppif`）、TCP、TLS、HTTP/HTTPS、MQTT/MQTTS/Broker 胶水层 |
| `tools/` | `dtc-lite.py`、`kconfig/`、`gen_compile_db.py`、`gen_magic_defs.py` |
| `docs/` | 详细文档（[中文导航](docs/cn/SUMMARY.md) / [英文导航](docs/en/SUMMARY.md)） |

### 3. 快速接入（CMake）

1. 将 [porting/template/](porting/template/) 复制到新工程根目录（包含 `CMakeLists.txt`、`board/board_port.cmake`、`board/dts/board.dts`、`board/config/bare.config` 及所需 `hal/*.c` 强覆盖模板）。
2. 在工程 `CMakeLists.txt` 中设置 `MINI_TREE_BOARD_PORT` 与 `KCONFIG_DOT`，`add_subdirectory(<mini-tree 路径> _mini_tree)` 并链接 `mini_tree`。
3. 在 `board_port.cmake` 中通过 `mini_tree_register(DTS ...)` / `mini_tree_register(LIB ...)` 注册设备树与可选 OS/第三方库。
4. 对照 [porting/CHECKLIST.md](porting/CHECKLIST.md) 逐项勾选推进移植。

### 4. 文档导航

- 中文文档：[docs/cn/SUMMARY.md](docs/cn/SUMMARY.md) · [docs/cn/getting_started.md](docs/cn/getting_started.md) · [docs/cn/architecture.md](docs/cn/architecture.md) · [docs/cn/device_tree_porting.md](docs/cn/device_tree_porting.md)
- 移植中心：[porting/README.md](porting/README.md) · [test/TEST.md](test/TEST.md)
