# mini_tree

> 平台无关的嵌入式中间件：Linux 风格设备树与驱动模型，为裸机、mini-os、FreeRTOS、RT-Thread 提供一致的外设访问。OS 层不强制抽象，应用可直接使用各内核原生 API。

> Platform-agnostic embedded middleware with a Linux-style device tree and driver model, providing consistent peripheral access on bare-metal, mini-os, FreeRTOS and RT-Thread. The OS layer is not forced; applications may use each kernel's native API directly.

---

## 概述 / Overview

- **设备树**：DTS/DTSI 由 `dtc-lite` 在编译期生成静态探测表，运行时无字符串匹配、无解析开销。
- **硬件参数直注**：厂商宏直接展开进配置结构体，无中间枚举映射。
- **分层隔离**：`app → board → vfs → bus → hal(weak) → vendor SDK`。
- **两阶段启动**：`mini_tree_init()` 建立框架；随后二选一：
  - `mini_tree_start()` — 只广播就绪，调度器/主循环由应用自己启动；
  - `mini_tree_start_with_schedule()` — 框架接管：RTOS 后端自动启动内核调度器，裸机启动 xtask 并进入主循环。
- **Two-phase boot**: `mini_tree_init()` prepares the framework; then either `mini_tree_start()` (you start the scheduler / main loop) or `mini_tree_start_with_schedule()` (the framework starts the backend scheduler, or the bare-metal xtask + super-loop).
- **外部库全部显式注册**：内核和第三方库都由板级通过本地路径注册，mini-tree 不内置、不联网拉取。

- **Device tree**: DTS/DTSI compiled by `dtc-lite` into static probe tables; no runtime string matching.
- **Direct hardware injection**: vendor macros expand into config structs without intermediate enum mapping.
- **Layered isolation**: `app → board → vfs → bus → hal(weak) → vendor SDK`.
- **Two-phase boot**: `mini_tree_init()` prepares the framework, `mini_tree_start()` unmasks IRQs and starts the scheduler; bare-metal returns and keeps the main loop yours.
- **Explicit external libraries**: kernels and third-party libraries are registered by the board with local paths. Nothing is bundled or fetched.

---

## 外设覆盖 / Peripheral Coverage

| 总线外设 / Bus-Based | 非总线外设 / Bus-Less | 仅 HAL / HAL-Only |
|:---|:---|:---|
| SPI、I2C、I2S、UART、CAN、USB | GPIO、ADC、DAC、TIM、RTC、IWDG、WWDG | AMP/CPU、Storage、Platform Safety、SDIO |

---

## OS 后端 / OS Backends

| 后端 / Backend | 说明 / Notes |
|:---|:---|
| 裸机 / Bare-metal（默认） | 协调式时间片 `XTASK_COOP`（轮询），也可选 `XTASK_NONE` / `XTASK_PREEMPT` |
| mini-os | 仓内子模块 `lib/mini-os`（Cortex-M） |
| FreeRTOS | 外部 FreeRTOS-Kernel，使用其顶层 CMake |
| RT-Thread / RT-Thread Nano | 外部 RT-Thread 源码，自动识别标准版与 Nano |

OS 由 `mini_tree_register(LIB ...)` 显式选择；**没有注册任何 RTOS 就是裸机**。Kconfig 只保留所选内核的特性开关（堆大小、事件组等），不再负责选择后端。

The OS is selected explicitly with `mini_tree_register(LIB ...)`; **no registered RTOS means bare-metal**. Kconfig only configures features of the selected kernel (heap size, event groups, ...), not the backend choice.

---

## 构建与注册 / Build & Registration

`mini_tree_register()` 是唯一的注册入口，必须在 `add_subdirectory(mini_tree)`（ESP 下是 `project()`）之前调用。

```cmake
include("${MINI_TREE_DIR}/cmake/mini_tree.cmake")

mini_tree_register(
    # 设备树（DTS 必填；DTSI / BINDINGS_DIR 可省略，自动从 DTS 推导）
    DTS             "${CMAKE_CURRENT_SOURCE_DIR}/board/dts/board.dts"
    DTSI            "${CMAKE_CURRENT_SOURCE_DIR}/board/dtsi"
    BINDINGS_DIR    "${CMAKE_CURRENT_SOURCE_DIR}/board/dt-bindings"

    # OS 内核：注册哪个就用哪个；一个都不注册 = 裸机
    LIB freertos    "/opt/FreeRTOS-Kernel"

    # 其它第三方库：给出包含顶层 CMakeLists.txt 的本地目录
    LIB cjson       "/opt/cJSON"

    # 可选：额外驱动扫描目录 / 厂商头与宏
    DRIVERS         "${CMAKE_CURRENT_SOURCE_DIR}/drivers"
    VENDOR_INC_DIRS "/opt/vendor/include"
    VENDOR_DEFINES  SOC_MY_CHIP=1)

add_subdirectory("${MINI_TREE_DIR}" mini_tree)
target_link_libraries(your_firmware PUBLIC mini_tree)
```

| 参数 | 必填 | 说明 |
| :--- | :--- | :--- |
| `DTS` | 是 | 板级入口 `.dts`；可传多个，第一个生效，其余作为依赖 |
| `DTSI` | 否 | dtsi 文件或目录；缺省从 `DTS` 推导 `board/dtsi` 或同目录 |
| `BINDINGS_DIR` | 否 | `dt-bindings/` 根；缺省推导 `board/dt-bindings`，再退回 mini-tree 自带 |
| `LIB <name> <path-or-url>` | 否 | 可重复。本地目录直接使用；git URL 由 `tools/deps/fetch_deps.py` 在配置期拉取，`<url>#<ref>` 可指定分支 / 标签 / commit |
| `DRIVERS` | 否 | vfs + 产品驱动统一扫描目录（同一套 `DRIVER_REGISTER`） |
| `DRIVER_FILES` | 否 | 直接指定要扫描的源/头文件 |
| `VENDOR_INC_DIRS` | 否 | dtc-lite 的厂商头 `-I` |
| `VENDOR_DEFINES` | 否 | dtc-lite 的厂商宏 `-D` |

`LIB` 的规则：

- **OS 名称**：`freertos`、`rt-thread`、`rt-nano`、`mini-os`。没有注册任何 OS 就是裸机（默认 `XTASK_COOP` 轮询）。
- **其它库**：自动 `add_subdirectory(<path>)`，然后链接它定义的 `<name>` 或 `<name>::<name>` target；两个都没有会直接报错。
- **默认全本地**：不写 URL 时不联网、也不使用 FetchContent；只有显式传 git URL 才会拉取。
- **拉取位置**：默认 `<调用方项目>/lib/<name>`（调用 `mini_tree_register()` 的那个 CMakeLists 所在目录，没有 `lib/` 会自动创建）；配置前设 `-DMINI_TREE_DEPS_DIR=<路径>` 可改到 `~/deps`、`/opt/deps`（Linux）或任意 Windows 目录。已存在会跳过，失败会直接报错。
- 板级也可以把上面的调用写进一个文件，然后设置 `MINI_TREE_BOARD_PORT=<file.cmake>`。

Common uses:

```cmake
# 裸机 + 最小构造
mini_tree_register(DTS ".../board.dts")

# FreeRTOS + 第三方库
mini_tree_register(
    DTS ".../board.dts"
    LIB freertos "/opt/FreeRTOS-Kernel"
    LIB cjson    "/opt/cJSON")

# RT-Thread Nano
mini_tree_register(
    DTS ".../board.dts"
    LIB rt-nano  "/opt/rt-thread-nano")
```

---

## 默认配置 / Defaults

默认配置是最小构造：

- 裸机后端（不注册任何 RTOS）
- 协调式轮询调度器（`XTASK_COOP`）
- 系统运行时、事件总线、USB、OTA、lwIP 等可选功能全部关闭

---

## 内置内容 / What Stays In-Tree

- `board/`、`core/`、`vfs/`、`bus/`、`hal/`、`system/`、`mini-log/`、`net/`
- `lib/mini-os`、`lib/mini-ota`（git 子模块，特殊处理）
- `tools/`、`cmake/`、Kconfig

其它库（FreeRTOS、RT-Thread、lwIP、cJSON、LVGL、Mbed TLS、coreMQTT、coreHTTP、TinyUSB…）全部由板级注册本地路径。

---

## ESP-IDF

ESP-IDF 下由顶层工程直接注册，然后走组件构建：

```cmake
set(MINI_TREE_DIR "${CMAKE_CURRENT_LIST_DIR}/path/to/mini-tree")
set(EXTRA_COMPONENT_DIRS ... "${MINI_TREE_DIR}" ...)

include("${MINI_TREE_DIR}/cmake/mini_tree.cmake")
mini_tree_register(
    DTS "${CMAKE_CURRENT_LIST_DIR}/board/dts/board.dts")

project(your_app)
```

ESP 使用 IDF 自带 FreeRTOS；IDF 头路径与 `CONFIG_IDF_TARGET_*` 由 `cmake/esp_idf.cmake` 自动处理。

---

## 文档 / Documentation

| 我想… / I want to… | 阅读 / Read |
| :--- | :--- |
| 集成使用 / Integrate | [docs/en/getting_started.md](docs/en/getting_started.md) |
| 板级移植 / Port a board | [docs/en/device_tree_porting.md](docs/en/device_tree_porting.md) |
| 驱动指南 / Driver guide | [docs/en/driver_guide.md](docs/en/driver_guide.md) |
| 架构设计 / Architecture | [docs/en/architecture.md](docs/en/architecture.md) |
| 文件索引 / File index | [docs/en/file_index.md](docs/en/file_index.md) |
| 跑集成测试 / Run tests | [test/TEST.md](test/TEST.md) |

中文文档 / Chinese docs: [docs/cn/README.md](docs/cn/README.md)

---

## 许可证 / License

Apache-2.0（见 [LICENSE](LICENSE)）。外部库保留各自许可证；mini-os / mini-ota 见对应子模块。
