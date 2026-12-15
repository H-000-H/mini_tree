# Device-Tree Porting Guide (Consolidated)

> Boot with `mini_tree_init()` → create objects → `mini_tree_start()`; the step-by-step flow in this document is the implementation behind those calls. Full example: [getting_started.md §6.1](getting_started.md#61-csystem_inith).

> All device-tree (DTS/DTSI) porting steps for wiring mini_tree to a new SoC / new board are consolidated here — no longer scattered across architecture / porting_guide / getting_started. For HAL backends, OS backends and the overall CMake flow, see "Related Docs" at the end.
>
> Every example below is written against the current repo mechanisms (`tools/dts/dtc-lite.py`, `board/dtsi/*`, `drivers/bmp280`, etc.) and current APIs.

| Item | Content |
| :--- | :--- |
| **Audience** | Engineers porting to a new platform / board, or writing product drivers |
| **Prereq** | Basic Linux device-tree concepts (`compatible` / `reg` / `status` / `&label` override) |
| **Related** | [driver_guide.md](driver_guide.md) (driver authoring) · [architecture.md](architecture.md) (layering & boot) · [getting_started.md](getting_started.md) (build) |

---

## 1. Why device tree, and how it works here

mini_tree uses a **Linux-style device tree**, but does **not** depend on the kernel `dtc`: the self-authored `tools/dts/dtc-lite.py` (hand-written lexer + recursive-descent parser) parses `*.dts` / `*.dtsi` **at compile time** into plain C static tables (`board_nodes.h`, `dt_config_gen.h`, `board_devtable.c`, `board_probe.c`).

Key differences (vs Zephyr and others):

- Generated artifacts are **plain C static tables** — you can set breakpoints, inspect symbols, grep. Debug-friendly.
- Driver matching is done at **compile time** (`DRIVER_REGISTER` macro + dtc-lite scan): no `strcmp` matching and no dynamic registry at runtime.
- Pool sizes, host counts, etc. are **auto-derived from node counts** (`DTC_GEN_COUNT_*` macros) instead of hand-written magic numbers.

---

## 2. dtc-lite compile pipeline

```
board/dts/board.dts                ← board entry (/dts-v1/; includes; / { } ; &label overrides)
        │
        │  ① C preprocessor (#include / #define / #ifdef, system cpp; dt-bindings constants expand here)
        ▼
        │  ② recursive-descent parse → AST (node tree, properties, &label reference resolution)
        ▼
        │  ③ Transformer generates:
        ▼
   <build>/generated/board/mini_tree/
        ├── board_nodes.h       device-ID enum (device_id_t) + node struct declarations
        ├── dt_config_gen.h     DTC_GEN_COUNT_* / DTC_GEN_*_HZ / host MAX constants
        ├── board_devtable.c    device table (name / compatible / label / properties)
        └── board_probe.c       probe/remove fn table generated from DRIVER_REGISTER
```

CLI (normally invoked by CMake; no need to run by hand):

```bash
python3 tools/dts/dtc-lite.py board/dts/board.dts <build>/generated <driver_dirs...>
```

`driver_dirs` are the driver `.c` directories; dtc-lite scans their `DRIVER_REGISTER(...)` macros to build the probe table.

---

## 3. Where files live (three locations)

| Location | Path | Description |
| :--- | :--- | :--- |
| Middleware placeholder (this repo) | `board/dts/board.dts`, `board/dtsi/example-soc.dtsi`, `board/dtsi/drivers/*.dtsi`, `board/dtsi/vfs/*.dtsi` | generic templates, no real peripherals; `board.dts` with no nodes still runs the full pipeline |
| Platform project (formal) | pointed to via `mini_tree_register(DTS/DTSI ...)` / `MINI_TREE_BOARD_PORT` | **real SoC / board files live here**, overriding the middleware placeholders |
| dt-bindings constants | `board/dt-bindings/<bus>/*.h` | macros for `#include <dt-bindings/...>` (e.g. `DTS_GPIO_DEFAULT_INTR`) |

> **Core rule**: this repo keeps only placeholder examples; put real board files in the platform project and override via CMake variables. Do **not** stuff vendor-specific dtsi into `board/dtsi/` (use `VENDOR_INC_DIRS` for vendor macros).

---

## 4. Writing node templates (DTSI)

### 4.1 SoC skeleton template

`board/dtsi/example-soc.dtsi` shows the standard skeleton: `cpus` / `soc` (with `compatible = "simple-bus"`, `ranges`) / `gpio` / `uart`. Copy it as `<soc>.dtsi`, replace numbers with vendor macros, then point `mini_tree_register(DTSI ...)` at it.

```dts
// platform project my_soc.dtsi (copy of example-soc.dtsi, renamed)
/include/ "dt-bindings/gpio/gpio-parameter.h"

/ {
    compatible = "vendor,my-soc";
    #address-cells = <1>;
    #size-cells = <0>;

    soc: soc {
        compatible = "simple-bus";
        ranges;
        #address-cells = <1>;
        #size-cells = <0>;

        gpio: gpio@0 {
            compatible = "mt-gpios";
            reg = <0>;
            gpio-controller;
            #gpio-cells = <2>;
            status = "disabled";   // board turns on via &gpio { status = "okay"; }
        };

        i2c0: i2c@1 {
            compatible = "mt-i2c-master";
            reg = <1>;
            #address-cells = <1>;
            #size-cells = <0>;
            i2c-clk = <400000>;   // bus clock, overridable at board level
            status = "disabled";
        };
    };
};
```

### 4.2 Product-driver node template

One `board/dtsi/drivers/<chip>.dtsi` per product driver, attached to a bus via `&i2c0 { }`, **all numbers 0-placeholder + `status = "disabled"`**, then enabled at board level. Pool size auto = `DTC_GEN_COUNT_<COMPAT_UPPER>` (enabled node count; explicit `0` is emitted when all nodes are disabled, overriding the board default of 1).

```dts
// board/dtsi/drivers/bmp280.dtsi (existing repo template)
&i2c0 {
bmp280: bmp280@0 {
    compatible = "mt-bmp280";
    reg = <0>;          // I2C 7-bit address, typically 0x76/0x77
    status = "disabled";
};
};
```

### 4.3 `status` convention

- `status = "okay"`: device participates in compilation and probing.
- `status = "disabled"` (also `reserved` / `fail*`, inherited down the parent chain): dtc-lite **trims the node and its subtree at generation time** — omitted from `DEV_ID_*` / `DEV_ID_COUNT`, device tables, probe table, lock slots and `DTC_GEN_COUNT_*` (explicit `0` overrides the board default of 1); its driver source is excluded from `dt_used_drivers.txt`.
- The board turns it on and fills real values via `&label { status = "okay"; ...override... };`.

> **⚠ Override requires the `label` to be declared in some dtsi first (`label: node@x { }`).** If the `&label` reference points to a label that does not exist, dtc-lite does **not** error — it auto-*phantoms* an orphan node at `/soc/<label>` and attaches the `status`/overridden properties to it, leaving the real target node untouched. As a result the real node stays `disabled` and its properties (e.g. `clock-frequency`) are never overridden. Real case: `board.dts` uses `&cpu0`, but `cpu.dtsi` declares `cpu@0` with no `cpu0:` label, so `/cpus/cpu@0` stayed `disabled` while `status="okay"` and `clock-frequency=<72MHz>` went to a phantom node. Fix: label the node `cpu0: cpu@0 { ... }` so the reference hits.

---

## 5. Writing the board DTS (full example)

The board `board.dts` is the entry: it includes the SoC dtsi and turns on/overrides nodes:

```dts
// platform project boards/my_board/board.dts
/dts-v1/;

/include/ "my_soc.dtsi"          // platform SoC skeleton (DTSI registration points to boards/my_board/dtsi/)
/include/ "bmp280.dtsi"          // product-driver template (middleware board/dtsi/drivers/, or platform-local)

/ {
    compatible = "vendor,my-board";
    #address-cells = <1>;
    #size-cells = <0>;
};

/* Turn on the GPIO controller, fill real base address */
&gpio {
    status = "okay";
    reg = <0x40021000>;
};

/* Turn on I2C0 and attach BMP280 (real 7-bit addr 0x76) */
&i2c0 {
    status = "okay";
    i2c-clk = <400000>;

    bmp280@76 {
        compatible = "mt-bmp280";
        reg = <0x76>;
        status = "okay";
    };
};
```

> Note: as long as `&i2c0` is defined on this board (from `my_soc.dtsi`), the `&i2c0 { ... }` in `bmp280.dtsi` merges with the board-level one — the template's `status="disabled"` is overridden by the board's `status="okay"`. If the board already carries the bmp280 node itself, you need not include the template.

---

## 6. Generated artifacts explained

### 6.1 `board_nodes.h` — device-ID enum

Every `status="okay"` node (including `chosen` etc.) gets a `DEV_ID_<label>` enum value; business/driver code indexes devices by it, **not by string lookup**:

```c
typedef enum {
    DEV_ID_ = 0,
    DEV_ID_gpio = 1,
    DEV_ID_i2c0 = 2,
    DEV_ID_bmp280 = 3,
    DEV_ID_COUNT = 4
} device_id_t;
```

### 6.2 `dt_config_gen.h` — counts & host constants

Node count → `DTC_GEN_COUNT_<COMPAT_UPPER>`; also clocks, tick, host counts:

```c
#define DTC_GEN_COUNT_MT_BMP280  1     // bmp280 node count → driver static-pool size
#define DTC_GEN_COUNT_MT_I2C_MASTER    1
#define DTC_GEN_CPU_CLOCK_HZ        168000000
#define DTC_GEN_TICK_RATE_HZ        1000
#define DTC_GEN_I2C_HOST_MAX        3
```

Drivers use it to size static pools (see §8); pool size tracks node count automatically.

### 6.3 `board_devtable.c` / `board_probe.c`

- `board_devtable.c`: device table with name / compatible / label and parsed properties (int / str / bool / reg / irq).
- `board_probe.c`: the probe/remove function table dtc-lite generates from all `DRIVER_REGISTER` macros; `board_driver_probe_all()` iterates devices, matches drivers by compatible, and calls probe.

---

## 7. How a driver talks to DTS

### 7.1 Register the driver

`DRIVER_REGISTER(name, compat, probe_fn, remove_fn)` — `compat` must **exactly** match the dtsi node's `compatible` (comma-separated string):

```c
// drivers/bmp280/src/bmp280_drv.c
#include "driver.h"
#include "device.h"
#include "dt_config_gen.h"

static int bmp280_probe(struct device* pdev)
{
    /* full example in §8 */
}

static int bmp280_remove(struct device* pdev)
{
    /* standard dev_lifecycle remove sequence, see driver.h comments */
}

DRIVER_REGISTER(bmp280, "mt-bmp280", bmp280_probe, bmp280_remove);
```

> **No `strcmp` at runtime**: dtc-lite collects `DRIVER_REGISTER` into `board_probe.c` at compile time; `board_driver_probe_all()` calls the table directly. If you change `compatible`, rerun dtc-lite (CMake does it automatically).

### 7.2 Read properties in probe

`device_get_prop_int / _str / _bool / _int_array`, `device_get_reg / _irq` all read from the compile-time table:

```c
int reg_addr = device_get_prop_int(pdev, "reg", -1);          // I2C address
int clk      = device_get_prop_int(pdev, "i2c-clk", 400000);   // bus clock
const char* name = device_get_name(pdev);                     // node label/name
```

### 7.3 Get a dependency device (e.g. the I2C bus)

When a node is attached via `&i2c0`, the driver gets the bus device with `device_get_phandle_dev` or `board_dev_get`:

```c
struct device* bus = board_dev_get(DEV_ID_i2c0);   // compile-time enum, zero lookup
if (IS_ERR_OR_NULL(bus))
    return PTR_ERR(bus);
```

---

## 8. End-to-end porting example (compilable code)

A self-contained sensor driver + board dts + CMake injection forming the smallest closed loop.

### 8.1 Driver: `drivers/bmp280/src/bmp280_drv.c` (excerpt, real style)

```c
/* SPDX-License-Identifier: Apache-2.0 */
#include "bmp280_drv.h"
#include "bmp280_regs.h"
#include "compiler_compat.h"
#include "device.h"
#include "driver.h"
#include "dt_config_gen.h"
#include "mini_backend.h"
#include "status.h"
#include "system_log.h"
#include "vfs-i2c.h"
#include <stddef.h>
#include <stdint.h>

/* Pool size auto-generated from the DTS node count: more bmp280 nodes ⇒ bigger pool */
#define BMP280_POOL_COUNT  DTC_GEN_COUNT_MT_BMP280

struct bmp280_device {
    struct device* bus;       /* I2C bus device */
    int            addr;      /* 7-bit address */
    /* ... calibration coefficients, state ... */
};

/* Static pool: fixed size at compile time, no runtime heap allocation */
static struct bmp280_device bmp280_pool[BMP280_POOL_COUNT] MINI_ALIGNED(4);
static uint8_t bmp280_used[BMP280_POOL_COUNT] MINI_ALIGNED(4);

static struct bmp280_device* bmp280_claim(void)
{
    for (int i = 0; i < BMP280_POOL_COUNT; i++)
    {
        if (!bmp280_used[i])
        {
            bmp280_used[i] = 1u;
            return &bmp280_pool[i];
        }
    }
    return NULL;
}

static int bmp280_probe(struct device* pdev)
{
    struct bmp280_device* dev = bmp280_claim();
    if (dev == NULL)
        return MINI_ERR_NOMEM;

    /* 1. read board-level properties (reg = I2C address) */
    dev->addr = device_get_prop_int(pdev, "reg", -1);
    if (dev->addr < 0)
        return MINI_ERR_INVAL;

    /* 2. get the bus dependency (compile-time enum, zero lookup) */
    dev->bus = board_dev_get(DEV_ID_i2c0);
    if (IS_ERR_OR_NULL(dev->bus))
        return PTR_ERR(dev->bus);

    /* 3. bind lifecycle (register during probe only, see driver.h) */
    /* device_lc_bind(pdev); */

    MT_LOG_INFO("bmp280", "probed @0x%02x on i2c0", dev->addr);
    return MINI_OK;
}

static int bmp280_remove(struct device* pdev)
{
    /* dev_lc_remove_start / device_ops_unregister / dev_lc_remove_drain /
       dev_lc_remove_finish standard sequence, see driver.h comments */
    return MINI_OK;
}

DRIVER_REGISTER(bmp280, "mt-bmp280", bmp280_probe, bmp280_remove);
```

### 8.2 Board DTS: `boards/my_board/board.dts`

See §5 (copy as-is).

### 8.3 CMake injection (platform project)

The platform project calls the unified registration function before `add_subdirectory(mini_tree)`:

```cmake
include(${MINI_TREE_DIR}/cmake/mini_tree.cmake)
mini_tree_register(
    DTS             ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/board.dts
    DTSI            ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/dtsi
    DRIVERS         ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/drivers
    VENDOR_INC_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/boards/my_board/vendor_inc)
```

| Argument / variable | Effect |
| :--- | :--- |
| `DTS` | full board `.dts` entry (may repeat; the first is compiled) |
| `DTSI` | board `dtsi/` directory or files (SoC skeleton, etc.) |
| `DRIVERS` | platform-owned vfs / product-driver scan roots |
| `VENDOR_INC_DIRS` | extra `-I` for vendor headers (macros beyond dt-bindings) |
| `MINI_TREE_BOARD_PORT` | optional: `.cmake` file that calls `mini_tree_register()` |

---

## 9. Application-layer porting (getting your business running)

> Porting is **not just adding VFS/driver device nodes** — the goal is to get your **application code** running on the new platform. In practice this **usually needs only DTS + HAL changes**: the DTS declares peripherals & properties, the HAL hooks up the underlying hardware, and application code (business tasks, device access, framework services) is **cross-platform with zero changes**.

### 9.1 What the application layer needs

| Layer | What the new platform must do | Cross-platform? |
| :--- | :--- | :--- |
| Board entry `main` | clocks/heap/console + two-stage boot | **platform-specific** (change) |
| App task module `app/<module>/` | business logic: task callback + task registration | **zero change** (once DTS/HAL ready) |
| Device access | `device_find_by_label` / `device_open` / `device_ioctl` | zero change (via DTS label) |
| Framework services | the unified interface tasks / EventBus / scheduler | zero change (OS backends unify) |

### 9.2 API key points

- Boot: `mini_tree_pre_os_init()` → `mini_tree_start_tasks()` (**internally calls `board_driver_probe_all` to probe peripherals**) → `xscheduler_start()`.
- Task creation (**applications always go through the C++ class wrapper**, see §9.4):
  - Applications only do two things: implement the coroutine callback `void thread(x_task* self)` in the class, and the registration `bool thread_register()`.
  - `thread_register()` picks one of two backends internally — **a class-internal detail, not called directly by applications**:
    - Cooperative: `xscheduler_task_create(&tcb, name, cb, period_ms)` (TCB as a static class member)
    - Preemptive (`XTASK_PREEMPT`): `x_scheduler_task_create(name, period_ms, priority, cb, param)`
  - OS backends (FreeRTOS/RT-Thread/mini-os): `mini_task_create_handle(...)` (thread-entry model; returns `MINI_ERR_NOTSUPP` on bare metal)
- Main loop: bare metal `while(1) x_scheduler_poll()` (or `mini_tree_system_loop()`); OS backends start their own scheduler.

**Bare-metal scheduler tick source (`xscheduler_start()`) — two-level selection:**

| Platform | DTS has `chosen { scheduler-tim = &timN; }`? | Result |
| :--- | :--- | :--- |
| Cortex-M | Not set | **Default `arch_tick` (`arch/arm/cortex-m/arch_tick.c`)**, using core SysTick (architecture standard, zero-config out of the box) |
| Cortex-M | Set | **chosen TIM explicit override** (`CHOSEN_SCHEDULER_TIM` resolved at compile time; free up SysTick by using a generic TIM) |
| RISC-V / other | Not set | **Default `arch_tick_stub.c` returns `MINI_ERR_NOTSUPP`**; if the board strong-overrides `arch_tick_init/deinit` (e.g. 64-bit SysTick / `mtime`), uses board tick source |
| RISC-V / other | Set | **chosen TIM** (SoC timer as a normal `tim` node) |

> **Frequency via DTS**: `arch_tick`'s default SysTick path gets its tick frequency from `/chosen` `tick-rate` (`DTC_GEN_TICK_RATE_HZ`) and CPU clock from `/cpus/cpu@0` `clock-frequency` (`DTC_GEN_CPU_CLOCK_HZ`). RISC-V boards that do not strong-override `arch_tick_init` must set `scheduler-tim` in DTS, otherwise `arch_tick_init` returns `MINI_ERR_NOTSUPP` and the scheduler won't start.

#### 9.2.1 `arch_tick` / SysTick DTS configuration (no VFS layer; dtc-lite macro injection)

`arch_tick` is **not** a DTS device node (not on a bus, no `compatible`, no VFS/probe), but **frequency and timing are still configured in DTS**: `dtc-lite` reads attributes from non-device nodes and generates macros into `dt_config_gen.h`, which `arch_tick_init(DTC_GEN_TICK_RATE_HZ)` consumes. In your `<soc>.dtsi` (pointed to by the `DTSI` registration):

```dts
/ {
	chosen {
		tick-rate = <1000>;              /* tick frequency Hz: scheduler IRQ every 1ms (default) */
		heap-size = <32768>;             /* existing: heap size */
		/* Only for RISC-V, or to override SysTick with a generic TIM, add: */
		/* scheduler-tim = &tim0; */
	};

	cpus {
		#address-cells = <1>;
		#size-cells = <0>;
		cpu@0 {
			device_type = "cpu";
			compatible = "<vendor>,cpu";
			reg = <0>;
			clock-frequency = <72000000>;  /* CPU clock (HCLK), must be the real value! */
		};
	};
};
```

| DTS location | Property | Generated macro | SysTick purpose |
| :--- | :--- | :--- | :--- |
| `/cpus/cpu@0` | `clock-frequency` | `DTC_GEN_CPU_CLOCK_HZ` | Compute SysTick LOAD reload value |
| `/chosen` | `tick-rate` | `DTC_GEN_TICK_RATE_HZ` | SysTick IRQ frequency / `tick_delay` |
| `/chosen` | `scheduler-tim = &timN` | `CHOSEN_SCHEDULER_TIM` | RISC-V or explicit override to generic TIM |
| `/chosen` | `heap-size` | `DTC_GEN_HEAP_SIZE` | Unrelated to tick (existing config) |

> **Two constraints**
> 1. **`clock-frequency` must be a real value**: the repo's `board/dtsi/example-soc.dtsi` template uses placeholder `<0>`. If you explicitly write `cpus/cpu@0` with `clock-frequency` 0 or missing, `dtc-lite` emits `#error`, failing the build to force a fix (any non-ESP CPU must have a clock, SysTick uses it for LOAD). Only placeholder/ESP boards without `cpus` fall back to 16 MHz.
> 2. **`tick-rate` semantics**: the scheduler advances tick by `tick_delay = 1000 / DTC_GEN_TICK_RATE_HZ` (ms per IRQ). Default 1000 → +1ms per IRQ; 500 → +2ms per IRQ (keeps a 1ms logical tick, correct); >1000 falls back to 1ms. Keep 1000 recommended.

#### 9.2.2 ESP exception: no cpus / clock configuration needed

**ESP does not need `cpus` / `clock-frequency`; `arch_tick` only compiles the stub**:

1. **ESP compiles `arch_tick_stub.c`**: `cmake/esp_idf.cmake` does not compile the Cortex-M SysTick implementation.
2. **ESP forces `CONFIG_OS_FREERTOS`** (ties to the IDF kernel), so `xtask_coop/preempt` is not compiled and nothing calls `arch_tick_init`; tick belongs to **IDF's SYSTIMER + FreeRTOS** (`CONFIG_FREERTOS_HZ`).
3. **ESP's default board DTS has no `cpus`** → dtc-lite takes the fallback, no `#error`, builds normally.

> If an ESP board project explicitly writes `cpus/cpu@0` with `clock-frequency = <0>`, the `#error` fires — but ESP normally should not write `cpus` (it uses the IDF clock tree); keeping the constraint catches copying the placeholder template without fixing it.

#### 9.2.3 Why SysTick does not go through the VFS layer

The VFS layer serves **DTS device nodes** (probe, open/close, `get_hal_dev`, ioctl). SysTick is **not a device node**, hence no VFS:

| Dimension | Generic TIM (via VFS) | `arch_tick` (no VFS) |
| :--- | :--- | :--- |
| DTS role | Device node (`tim@...` + compatible + probe) | **Non-device node**: no compatible, not on a bus, no register table |
| Config source | Node properties, fetched via `device_get_prop_*` | DTS **macro** injection (`DTC_GEN_TICK_RATE_HZ` / `DTC_GEN_CPU_CLOCK_HZ`), consumed directly by the scheduler |
| Operations | Full open/close/ioctl set | Only `arch_tick_init / deinit / irq_handler` |
| IRQ routing | NVIC/PFIC + `interrupt_hw_enable` + VIRQ dispatch | Board/core exception calls `arch_tick_irq_handler()` directly (weak hook overridden by scheduler) |

Conclusion: `arch_tick` is minimal and overridable by Cortex-M SysTick or any board timer; forcing it into the VFS device model would be pure added complexity. **The scheduler calling `arch_tick_*` directly** best matches the "config via DTS macros, ops via arch/HAL direct" layering. `arch_tick` and `CHOSEN_SCHEDULER_TIM` are two complementary paths.

### 9.3 Board entry — C version (`main.c`)

```c
/* SPDX-License-Identifier: Apache-2.0 */
#include "system_init.h"
#include "xtask.h"          /* bare-metal scheduler (CONFIG_OS_BARE) */
#include "led.h"            /* app task module */

/* platform: clocks / heap / console init (HAL backend, platform-specific) */
static void platform_boot(void);

int main(void)
{
    platform_boot();                  /* platform-specific: clocks, SysTick, console */

    mini_tree_pre_os_init();          /* framework static init */
    mini_tree_start_tasks();          /* probe peripherals + start framework tasks */
    if (xscheduler_start() != MINI_OK) /* SysTick by default; DTS chosen overrides to generic TIM */
    {
        /* both tick sources unavailable: no tick, tasks never run */
    }

    App_Led_register();               /* register app task */

#if defined(CONFIG_OS_BARE)
    for (;;)
        x_scheduler_poll();           /* bare-metal time-slice poll (incl. preemptive) */
#elif defined(CONFIG_OS_FREERTOS)
    vTaskStartScheduler();
#elif defined(CONFIG_OS_RTTHREAD)
    rt_system_scheduler_start();
#endif
    return 0;
}
```

### 9.4 App task module — C++ version (**recommended**; `app/led/led.hpp` + `led.cpp`)

On the C++ side a task is wrapped in a singleton class: **coroutine callback `thread()`** plus registration `thread_register()`; the static TCB and config constants stay inside the class (nothing leaks to globals).

`led.hpp` (class declaration + static TCB):

```cpp
/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "xtask.h"
#include <cstdint>

struct device;   // forward declaration

namespace App_Led
{
    class Led
    {
    public:
        static Led& get_instance();

        // no copy / no move
        Led(const Led&) = delete;
        Led& operator=(const Led&) = delete;
        Led(Led&&) = delete;
        Led& operator=(Led&&) = delete;

        void thread(x_task* self);   // coroutine callback: toggle LED
        bool thread_register(void);  // register the task with the scheduler

    private:
        Led();

        ::device* m_dev = nullptr;

        static constexpr unsigned int kDelay = 500;
        static constexpr unsigned int kPriority = 5;
        static constexpr const char* kName = "Led_Task";
        static constexpr const char* kTag = "Led";

#ifndef CONFIG_XTASK_PREEMPT
        static x_task tcb;   // cooperative: static TCB
#endif
    };
} // namespace App_Led
```

`led.cpp` (device looked up by label in the ctor; the coroutine body yields via `PT_BEGIN`/`PT_DELAY`; registration branches on the scheduler backend):

```cpp
#include "led.hpp"
#include "device.h"
#include "status.h"
#include "system_log.h"
#include "vfs-gpio.h"

namespace App_Led
{
#ifndef CONFIG_XTASK_PREEMPT
    x_task Led::tcb;   // cooperative TCB definition
#endif

    Led& Led::get_instance()
    {
        static Led instance;
        return instance;
    }

    Led::Led()
    {
        ::device* pdev = device_find_by_label("led");
        if (IS_ERR_OR_NULL(pdev))
        {
            MT_LOG_WARN(kTag, "led device not found");
            return;
        }
        if (device_open(pdev, nullptr) != MINI_OK)
        {
            MT_LOG_ERROR(kTag, "device_open failed");
            return;
        }
        m_dev = pdev;
    }

    /* coroutine callback: PT_BEGIN / PT_DELAY yield (they expand to a bare `return`,
       so the return type must be void) */
    void Led::thread(x_task* self)
    {
        struct vfs_gpio_arg arg = {0};

        PT_BEGIN(self);
        while (true)
        {
            if (m_dev != nullptr)
            {
                int ret = device_ioctl(m_dev, GPIO_CMD_TOGGLE, &arg, sizeof(arg), 100);
                if (ret != MINI_OK)
                    MT_LOG_ERROR(kTag, "ioctl failed: %d", ret);
            }
            PT_DELAY(self, kDelay);
        }
        PT_END(self);
    }

    /* registration: preemptive (name, period, priority, cb, param) / cooperative (task, name, cb, period) */
    bool Led::thread_register(void)
    {
#ifdef CONFIG_XTASK_PREEMPT
        x_task_handle_t handle = x_scheduler_task_create(
            kName, kDelay, kPriority,
            [](x_task* self) { get_instance().thread(self); }, nullptr);
#else
        x_task_handle_t handle = xscheduler_task_create(
            &tcb, kName,
            [](x_task* self) { get_instance().thread(self); },
            kDelay);
#endif
        return handle != 0;
    }
} // namespace App_Led
```

> Key points:
> - **The callback must return `void`**: `PT_BEGIN` / `PT_DELAY` expand to a bare `return`, so any non-`void` return type fails to compile.
> - Preemptive backend: `x_scheduler_task_create(name, period_ms, priority, cb, param)`; cooperative backend: `xscheduler_task_create(&tcb, name, cb, period_ms)` — the latter needs a static TCB inside the class.
> - After a successful registration, `main` starts the scheduler (`xscheduler_start()`) and calls `xxx::get_instance().thread_register()` for each task.

---

### 9.5 App task module — C version (compatibility usage, not recommended for applications; `app/led/led.c` + `led.h`)

`led.h` (declaration + static TCB):

```c
/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "xtask.h"          /* x_task / xscheduler_task_create */

#define APP_LED_NAME      "Led_Task"
#define APP_LED_PERIOD_MS 500u

void App_Led_register(void);          /* task-registration entry (called from main) */
extern x_task led_task;             /* static TCB (caller-allocated for cooperative) */
```

`led.c` (business callback + registration, cooperative `XTASK_COOP`):

```c
/* SPDX-License-Identifier: Apache-2.0 */
#include "led.h"
#include "device.h"
#include "status.h"
#include "system_log.h"
#include "vfs-gpio.h"

static const char* const tag = "Led_Task";
x_task led_task;                    /* static TCB */

static struct device* led_dev = NULL;

/* task callback: toggle LED each deadline (no-op safely if DTS lacks a led node) */
static void led_task_cb(x_task* self)
{
    struct vfs_gpio_arg arg = {0};
    int ret;
    MINI_IGNORE_RESULT(self);

    if (led_dev == NULL)
    {
        struct device* pdev = device_find_by_label("led");
        if (IS_ERR_OR_NULL(pdev))
            return;
        if (device_open(pdev, NULL) != MINI_OK)
        {
            MT_LOG_ERROR(tag, "device_open(led) failed");
            return;
        }
        led_dev = pdev;
    }

    ret = device_ioctl(led_dev, GPIO_CMD_TOGGLE, &arg, sizeof(arg), 100);
    if (ret != MINI_OK)
        MT_LOG_ERROR(tag, "device_ioctl(TOGGLE) failed: %d", ret);
}

/* task registration: cooperative signature (task, name, cb, period_ms) */
void App_Led_register(void)
{
    if (xscheduler_task_create(&led_task, APP_LED_NAME, led_task_cb, APP_LED_PERIOD_MS) == 0)
        MT_LOG_ERROR(tag, "register failed");
}
```

---

## 10. Verification flow

1. **genconfig**: `.config` → `config.h`; confirm `CONFIG_*` matches your selection.
2. **dtc-lite**: runs automatically at build; check `<build>/generated/board/mini_tree/board_nodes.h` contains `DEV_ID_bmp280`, and `dt_config_gen.h` has `DTC_GEN_COUNT_MT_BMP280 >= 1`.
3. **Compile**: build the `mini_tree` static lib; confirm `board_driver_probe_bmp280` is collected and there are no undefined symbols (`board_dev_get` comes from the generated `board_devtable.c`).
4. **Run**: `board_driver_probe_all()` runs early in boot; the log should print `bmp280 probed @0x76 on i2c0`.
5. **Link**: use the platform linker script (`ERR_BASE` is built into `status.h`, no extra linker script needed).

---

## 11. Common pitfalls & troubleshooting

| Symptom | Cause | Fix |
| :--- | :--- | :--- |
| `DEV_ID_xxx` not generated | node `status="disabled"` or template not included | enable it at board level: `&label { status = "okay"; }` |
| `&label { status="okay" }` leaves the node `DISABLED` / frequency not applied | **label `label` was never declared in any dtsi**; dtc-lite silently *phantoms* an orphan node under `/soc`, so the override never reaches the target | add the label to the target node, e.g. `cpu0: cpu@0 { ... }`, so `&cpu0` resolves exactly; verify `.status` / properties via `git diff` on `board_devtable.c` |
| probe never called | `DRIVER_REGISTER` compat ≠ dtsi `compatible` (space/case) | make them exactly identical; rerun dtc-lite |
| pool overflow / `MINI_ERR_NOMEM` | more board nodes than expected | `DTC_GEN_COUNT_*` follows node count; check for un-enabled nodes |
| driver can't find bus | `board_dev_get(DEV_ID_i2c0)` errors | confirm `i2c0` is `status="okay"` and has an enum in `board_nodes.h` |
| changed dts not effective | incremental build didn't rerun dtc-lite | clean `<build>/generated` or trigger CMake reconfigure (dts / `.config` are `CONFIGURE_DEPENDS`) |
| vendor macros not found | dt-bindings path missing | put in `board/dt-bindings/` or use `VENDOR_INC_DIRS` |

> **Debug hint**: generated artifacts are plain C tables — grep `<build>/generated/board/mini_tree/board_probe.c` for your driver's probe, or open `board_nodes.h` to inspect the ID enum.

---

## 12. Weak Symbol Porting Map

All interfaces in `mini-tree` designed for board/platform strong-symbol overrides are marked `MINI_WEAK` (place board strong implementations in an `OBJECT` library or directly in the executable target so the linker overrides weak symbols in `libmini_tree.a`).

```text
mini-tree weak symbol map
├── 1. arch/ primitives & tick source (auto-selected by Kconfig PLATFORM)
│   ├── arch/arm/cortex-m/arch_asm.S + arch_tick.c   (M0/M3/M4/M7/M33)
│   ├── arch/riscv/arch_asm.S + stub/arch_tick_stub.c (RISC-V)
│   ├── arch/esp/arch_esp.c + stub/arch_tick_stub.c  (ESP-IDF)
│   └── arch/stub/arch_stub.c + arch_tick_stub.c     (Host / unported)
│       ├── arch_irq_save / restore / disable / enable / in_isr / wfi / nop
│       ├── arch_tick_init / deinit      ← strong-override for custom board tick source (or use chosen TIM on RISC-V)
│       └── arch_tick_irq_handler        ← overridden by scheduler (do not override in board; call it from tick ISR)
│
├── 2. hal/ peripheral & system HALs (all MINI_WEAK, default MINI_ERR_NOTSUPP)
│   ├── Peripheral HALs (copy hal/<mod>/hal_<mod>.c as board strong impl; see per-function @note 平台内部约定):
│   │   ├── hal_gpio.c  / hal_uart.c / hal_spi.c / hal_i2c.c / hal_can.c
│   │   ├── hal_adc.c   / hal_dac.c  / hal_tim.c / hal_i2s.c / hal_rtc.c
│   │   ├── hal_flash.c / hal_iwdg.c / hal_wwdg.c / hal_usb.c
│   │   └── hal_can.c also provides VFS protocol hooks: can_hook_on_open / pre_tx / post_tx / filter_match / on_rx / on_err
│   ├── hal_iwdg_boot* (hal_iwdg.c)      ← boot-time WDT helpers delegating to hal_iwdg_init/start/feed
│   ├── hal_amp.c                        ← AMP & IRQ controller: hal_cpu_* + hal_is_in_isr + hal_irq_enable/disable/priority
│   │                                       (RISC-V PFIC/PLIC must override hal_irq_* and hal_is_in_isr)
│   └── hal_platform_safety.c            ← safe-state hooks: hal_platform_critical_hardware_lock / hal_pwm_force_stop_all / nmi_emergency_stamp
│
└── 3. core/ & OS hooks
    ├── mini_backend_rtthread.c: rt_hw_board_init / board_systick_start
    └── mini_backend_mini_os.c:  mini_tree_platform_mismatch
```

---

## 13. Related docs

- [driver_guide.md](driver_guide.md) — driver authoring (probe/remove, dev_lifecycle, fops)
- [architecture.md](architecture.md) — layering & boot sequence
- [getting_started.md](getting_started.md) — build & integration
- [memory_footprint.md](memory_footprint.md) — memory/flash benchmarks and trim switches

> This document merges the former `board_devicetree.md` (device-tree pipeline overview) and `porting_guide.md` (porting checklist); their content is incorporated into the sections above. Examples follow the current `board/dtsi`, `tools/dts/dtc-lite.py`, and `drivers/bmp280` mechanisms.
