# mini_tree Architecture Overview

> Boot with `mini_tree_init()` → create objects → `mini_tree_start()`; the step-by-step flow in this document is the implementation behind those calls. Full example: [getting_started.md §6.1](getting_started.md#61-csystem_inith).

> Layering, startup, data flow, and safety model of the current middleware shelf. Not bound to any vendor SDK.

| Item | Content |
| :--- | :--- |
| **Audience** | Engineers modifying the middleware or doing deep porting |
| **Prerequisites** | Have read the terminology in [usage.md](usage.md) |
| **Related** | [design_decisions.md](design_decisions.md) · [file_index.md](file_index.md) · [driver_guide.md](driver_guide.md) · [ecosystem.md](ecosystem.md) |

---

## Table of Contents

1. [Layering Topology & Contracts](#1-layering-topology-contracts)
2. [Module Responsibilities](#2-module-responsibilities)
3. [Startup Sequence (Two-Phase Ignition)](#3-startup-sequence-two-phase-ignition)
4. [Core Data Flow](#4-core-data-flow)
5. [Configuration & Generated Artifacts](#5-configuration-generated-artifacts)
6. [Interrupt Model](#6-interrupt-model)
7. [Safety Architecture](#7-safety-architecture)
8. [Cross-Platform Boundary](#8-cross-platform-boundary)

---

## 1. Layering Topology & Contracts

Layer topology (top-down calls; horizontal bands are base capabilities):

```
┌─────────────────────────────────────────────────────────────┐
│ Application / 平台业务                                       │
│   device_open/read/write/ioctl · EventBus · mini_task_*     │
└────────────────────────────┬────────────────────────────────┘
                             │
┌────────────────────────────▼────────────────────────────────┐
│ board/   device · driver · bus.h · lifecycle · board_config │
│          device_tree_init · board_driver_probe_all          │
└────────────────────────────┬────────────────────────────────┘
                             │ DRIVER_REGISTER → dtc-lite 表
┌────────────────────────────▼────────────────────────────────┐
│ vfs/     外设 file_operations（持 device 锁 / lifecycle）    │
└────────────────────────────┬────────────────────────────────┘
                             │
┌────────────────────────────▼────────────────────────────────┐
│ bus/     host/client 池 · 引用计数 · 封装 hal_* 供上层调用  │
└────────────────────────────┬────────────────────────────────┘
                             │
┌────────────────────────────▼────────────────────────────────┐
│ hal/     平台无关头 + weak 空 .c                             │
└────────────────────────────┬────────────────────────────────┘
                             │ 仅平台 .c include 厂商头
┌────────────────────────────▼────────────────────────────────┐
│ 厂商 SDK / LL / 标准外设库 / ESP-IDF …（不在本仓库）           │
└─────────────────────────────────────────────────────────────┘

```

Horizontal: core · interrupt · system · time_slice · vfs/can · net · ui · tools

### 1.1 Inter-Layer Contracts

| Boundary | Recommended | Avoid |
| :--- | :--- | :--- |
| App → board | `device_*`, business ioctl | `hal_*`, vendor headers |
| vfs → bus | `*_bus_*` | direct `hal_*` (convention) |
| bus → hal | call HAL | leaking vendor types into public headers |
| HAL headers | `uintptr_t` / integer macro fields | typedefs like `SPI_HandleTypeDef` |

### 1.2 Hardware Pass-Through

In the DTSI, `#include <vendor_header>` → expanded by `cpp` → properties become integers → VFS fills `hal_*_config` → the platform HAL feeds them into the LL/driver. The middleware does **not** maintain a "Linux-style enum → vendor enum" mapping table.

---

## 2. Module Responsibilities

| Directory | Responsibility | Typical Symbols |
| :--- | :--- | :--- |
| `board/` | device instances, probe order, lifecycle, config aggregation | `device_find`, `DRIVER_REGISTER` |
| `vfs/` | drivers bound by compatible | `vfs_spi_probe`, uart/can/usb… |
| `bus/` | controller host + client sessions | `spi_bus_open`, `can_bus_transmit` |
| `hal/` | abstract register operations | `hal_gpio_fast_set_level`, `hal_uart_write` |
| `core/` | error codes, compat macros, events, logging | `MINI_ERR_*`, `event_bus_*` |
| `core/` | locks, queues, tasks, time | `mini_mutex_lock` |
| `bh/` | Interrupt bottom-half work queue (optional) | `bh_work_queue_submit` |
| `system/` | startup, WDT, safe_state (pure C) | `mini_tree_pre_os_init` |
| `time_slice/` | bare-metal scheduling — selected by the `Kconfig.mini_tree` tri-state choice (`XTASK_NONE` / `XTASK_COOP` / `XTASK_PREEMPT`); cooperative (`xtask_coop.c`, default) and preemptive (`xtask_preempt.c`, N+1 multi-priority) are mutually exclusive, sharing `xtask.h` API; dual-gated by CMake (`MINI_TREE_XTASK_*`) + `#ifdef`; only used under `OS_BARE` | `x_scheduler` / `x_task` |
| `drivers/<chip>/` | product drivers (39, `{include,src}` layout) | `DRIVER_REGISTER` / ioctl; dtc-lite compile-time probe |
| `vfs/can/vfs-can.{c,h}` | CAN VFS (can_hook call sites) | — |
| `net/` | Network protocol stack glue (MQTT client / PPP netif / USB netif), via lwIP + coreMQTT etc., hardware access only through device/VFS model | `mqtt_client_*`, `pppif_*`, `usbethif_*` |
| `ui/` | UI library glue layer (LVGL / u8g2 display bridge), hardware access only through device/VFS model (`DISPLAY_CMD_*`) | `display_lvgl_flush_callback`, `display_u8g2_flush_frame_buffer` |
| `lib/` (mini-os / mini-ota / sys_cmd etc. submodules) + `cmake/*.cmake` | external OS and third-party libraries are registered by the board with local paths | `mini_tree_register(LIB ...)` (see [ecosystem.md](ecosystem.md)) |

### 2.1 Peripheral Coverage (Current)

| Capability | HAL | Bus | VFS |
| :---: | :---: | :---: | :---: |
| GPIO | ✓ | — | ✓ |
| SPI / UART / I2C / I2S | ✓ | ✓ | ✓ |
| CAN / USB | ✓ | ✓ | ✓ |
| ADC / DAC / TIM | ✓ | — | ✓ |
| RTC / IWDG / WWDG / Flash | ✓ | — | ✓ |
| AMP / platform_safety | ✓ | — | — |

---

## 3. Startup Sequence (Two-Phase Ignition)

### 3.1 C API (`system/include/system_init.h`)

| Phase | API | Typical Work |
| :---: | :--- | :--- |
| 1 | `mini_tree_pre_os_init()` | disable global interrupts, EventBus, safe_state, optional WDT, `device_tree_init` |
| — | (optional) business/platform prep | static config, extra registrations |
| 2 | `mini_tree_start_tasks()` | `board_driver_probe_all`, EventBus start |
| 3 | `mini_tree_start()` | re-enable global interrupts |
| 4 | scheduler or bare-metal loop | `vTaskStartScheduler` / `rt_system_scheduler_start` / `mini_os_schedule_start` / `mini_tree_system_loop` |

### 3.2 Probe Cooperation

dtc-lite scans `DRIVER_REGISTER` and generates the probe/remove table; `board_driver_probe_all` executes in order:

```text
dtc-lite scans DRIVER_REGISTER
  → generates probe/remove table + board_probe_order()
board_driver_probe_all()
  → takes device in order → calls the matching probe_fn
  → on failure, warns or safe-stops by criticality
```

---

## 4. Core Data Flow

### 4.1 Peripheral I/O

```text
device_read/write/ioctl
  → take device->lock (framework wrapper)
  → ops->read/write/ioctl (vfs)
  → *_bus_* (peripherals with a bus)
  → hal_* (platform implementation)
```

### 4.2 EventBus

Publish/subscribe in `core`; module switch `CONFIG_EVENT_BUS` (off by default, depends on `SYSTEM`); capacity is set by `CONFIG_EVENT_BUS_QUEUE_LEN` and `CONFIG_EVENT_BUS_MAX_SUBSCRIBERS`.

### 4.3 algorithm / buffer

`algorithm/buffer` provides ring/double buffers and similar structures for reuse by drivers and business logic.

### 4.4 Errors & Pointers

- Return values: `int`, `MINI_OK` or negative `MINI_ERR_*`
- Special pointers: `ERR_PTR` / `IS_ERR` / `PTR_ERR` (compile-time `ERR_BASE` in `status.h`, no external linker script needed)

---

## 5. Configuration & Generated Artifacts

| Input | Tool | Output Directory (Typical) |
| :--- | :--- | :--- |
| `Kconfig` + `.config` | `tools/kconfig/genconfig.py` | `generated/kconfig/mini_tree/config.h` |
| `DTS` + `DTSI` + `VENDOR_INC_*` (registration args) | `tools/dts/dtc-lite.py` | `generated/board/mini_tree/*` |
| root `compile_flags.txt` | `tools/gen/gen_compile_db.py` | `compile_commands.json` (including header entries) |

Kconfig menus: Platform, Multi-core/AMP, the unified interface, Spinlock, System Log, System Runtime (`SYSTEM` master switch), Components (USB), Command Dispatcher (`sys_cmd`), Bootloader/OTA, Board Features (WDT, etc.), Runtime Capacity (`EVENT_BUS` master switch + capacity), Compiler, Build.

Key `mini_tree_register` arguments: `DTS`, `DTSI`, `LIB`, `VENDOR_INC_DIRS`, `VENDOR_DEFINES`.

---

## 6. Interrupt Model

`bh/work_queue.h` (gated by `CONFIG_BH_WORK_QUEUE`, default off):

- **Top half**: the platform ISR only reads/clears hardware flags, captures data lock-free, then calls `bh_work_queue_submit(handle)`.
- **Bottom half**:
  - Bare-metal / FreeRTOS / RT-Thread: backed by `bh/work_queue.c` static nodes + CLZ priority bitmap + FIFO; bare metal calls `bh_work_queue_poll()` from `mini_tree_system_loop()`, RTOS wakes a worker thread.
  - **mini-os backend (`CONFIG_OS_MINI_OS`)**: enabling `CONFIG_BH_WORK_QUEUE` automatically selects `MINI_OS_WORKQUEUE`, `bh/work_queue.h` forwards inline zero-overhead to the kernel's **per-core lock-free MPSC workqueue** (`src/workqueue.c`, supporting cross-core `MINI_OS_IPI_OP_WORK` wakeups), and `CMakeLists.txt` skips `bh/work_queue.c`.
- **Build gate**: `CONFIG_BH_WORK_QUEUE` on, and not "bare metal + `CONFIG_XTASK_NONE`" — without a scheduler or main loop nothing drives the queue.
- **Red line**: no printf / long-held locks / unbounded work inside ISRs (see [fast_path.md](fast_path.md)).

---

## 7. Safety Architecture

| Mechanism | Purpose |
| :--- | :--- |
| `safe_state` + `hal_platform_safety` / `hal_amp` | enter safe state, disable outputs |
| `board_safety_register_shutdown` | shutdown callbacks are registered only during probe |
| IWDG (Kconfig) | framework boot-time watchdog |
| `COMPAT_*` memory API | replacements for bare libc `mem*` calls |

---

## 8. Cross-Platform Boundary

| This Repository Provides | The Platform Repository Provides |
| :--- | :--- |
| middleware source, weak HAL, placeholder DTS, docs, IDE stubs | `hal_*_<soc>.c`, full dts/dtsi, vendor `-I`, board linker scripts and startup files |
| four OS backend skeletons | clocks, heap, SysTick/RTOS ports (if needed) |

On the generic CMake path, the platform injects its board via `MINI_TREE_BOARD_PORT` (absolute path) or a sibling `board_port.cmake`; the ESP-IDF path (triggered by `ESP_PLATFORM`, component mode) keeps its full build path in the `main` branch but requires special handling (see [getting_started.md](getting_started.md) §4.2). The validation matrix lives in each `platform/*/mini_tree` project; this shelf does not bind to a specific SoC.

---

## Related Documents

- [usage.md](usage.md) · [getting_started.md](getting_started.md) · [ecosystem.md](ecosystem.md)
- [device_tree_porting.md](device_tree_porting.md) · [driver_guide.md](driver_guide.md)
- [design_decisions.md](design_decisions.md) · [api_compatibility.md](api_compatibility.md)
