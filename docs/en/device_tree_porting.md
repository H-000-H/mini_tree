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

> **⚠ Silent pitfall 1: `-I` search paths are for macro extraction only, never for pulling in nodes.** Any header reached through `-I` (including `VENDOR_INC_DIRS`) is processed by dtc-lite via `cpp -dM` to extract **only `#define` / enum constants**; DTS nodes in that file are silently discarded with no error (decided by `_is_extra_header()` in `compiler.py`). So **never** put a `.dtsi` in an `-I` directory and `#include` it — that brings in its macros, not its nodes. Either **inline the SoC nodes directly into `board.dts`**, or keep them in a non-`-I` `DTSI` directory and include them with `/include/`. Typical symptom: `DEV_ID_COUNT == 1` (root node only) with a clean 0-error build. See §11.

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

## 9. Application Integration

The device tree only declares what hardware exists and how it is connected. HAL implementations, boot entry, exception handlers and build configuration all live under [`porting/`](../../porting/README.md):

- [`porting/template/`](../../porting/template/) — a ready-to-copy skeleton (CMake, board DTS/config, HAL strong-override templates, `main.c` / exception handlers).
- [`porting/CHECKLIST.md`](../../porting/CHECKLIST.md) — the complete bring-up checklist.
- [getting_started.md §6 boot sequence](getting_started.md#6-点火时序) — `mini_tree_init()` + `mini_tree_start_with_schedule()`.
- [driver_guide.md](driver_guide.md) — driver `DRIVER_REGISTER` and compatible binding.

**Application code itself is portable**: the DTS declares peripherals and properties, the HAL connects the hardware, and business tasks access devices only through `device_*` / VFS ioctls. Board strong-symbol implementations must live in an `OBJECT` library, otherwise they cannot override the `MINI_WEAK` stubs in `libmini_tree.a`.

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
| **`DEV_ID_COUNT == 1`, device tree reduced to a lone root node, yet 0 errors** | a `.dtsi` was put in `-I` / `VENDOR_INC_DIRS` and pulled in with `#include`: `compiler.py:_is_extra_header()` classifies it as an extra header, so it only runs `cpp -dM` to extract macros and **drops all nodes silently** | keep `.dtsi` out of `-I`; inline SoC nodes directly into `board.dts`, or place them in a non-`-I` `DTSI` dir and use `/include/`; reserve `-I` for pure C macro headers |

> **Debug hint**: generated artifacts are plain C tables — grep `<build>/generated/board/mini_tree/board_probe.c` for your driver's probe, or open `board_nodes.h` to inspect the ID enum. **`DEV_ID_COUNT` is the fastest health probe**: a value of 1 means nodes never arrived — check the include path first.

### 11.1 Generalization: three "builds clean, hardware dead" silent pitfalls

The expensive bugs in porting are not compile errors — they are cases where compilation, linking, and generation all succeed but the hardware does nothing. They share three traits: ① no error/warning is emitted; ② the symptom is "a whole feature is dead" rather than a single point failure; ③ the root cause lives in the **build system / startup contract**, not business logic. Generalize them into three classes and triage by class:

| Class | General mechanism | Quick self-check |
| :--- | :--- | :--- |
| **A. Input parsed as the wrong kind** (this section's `-I` / `.dtsi`) | the same file is routed into the wrong channel (header channel vs node channel); the parser takes only what that channel understands and **silently drops the rest** | inspect generated counts: node count / `DEV_ID_COUNT` / each `DTC_GEN_COUNT_*` against expectations |
| **B. Override that never takes effect** (`OBJECT` vs `STATIC` library) | a weak stub sits in a static library, from which the linker pulls only referenced `.o`s; if the board's strong implementation is also in a static library and unreferenced, it is never pulled in and the weak stub wins → "compiles but no response" | use `nm` / `.map` to see whether the symbol resolves to the board implementation or the `MINI_WEAK` stub in `libmini_tree.a` |
| **C. Implicit premise never established** (clock / default frequency) | peripherals depend on a global premise (the clock) that is never explicitly set in code; vendor startup templates default to a conservative value, and a wrong premise causes no error — it just scales every derived quantity wrong | after boot, measure one observable derived quantity (UART baud rate, tick period) and back-compute whether the premise is correct |

For the full triage flow, CLI/API self-check commands, and the "smallest observable loop" method, see [`porting/PORTING_GUIDE.md`](../../porting/PORTING_GUIDE.md) §4; for the itemized checklist see [`porting/CHECKLIST.md`](../../porting/CHECKLIST.md).

---

## 12. Interfaces for Board Override

Every interface a board may override is marked `MINI_WEAK` in its header and returns `MINI_ERR_NOTSUPP` when unimplemented:

| Layer | What to override | Template / location |
| :--- | :--- | :--- |
| `arch/` | Architecture primitives and system tick (selected by `CONFIG_PLATFORM_*`) | `arch/{arm/cortex-m,riscv,esp,stub}/` |
| `hal/` | Peripheral HAL (gpio/uart/spi/i2c/can/adc/dac/tim/…), `hal_amp` IRQ control, `hal_platform_safety` | [`porting/template/hal/`](../../porting/template/hal/) |
| Backend | RT-Thread `rt_hw_board_init`, mini-os `mini_tree_platform_mismatch` | `core/src/mini_backend_*.c` |

Scheduler tick: ARM defaults to SysTick (weak implementation in `arch/arm/cortex-m/arch_tick.c`); RISC-V uses `chosen { scheduler-tim }` or a strong `arch_tick_init`. The board only calls `arch_tick_irq_handler()` from its tick ISR — do not override it.

Strong board implementations must be in an `OBJECT` library or compiled directly into the executable; otherwise the weak stubs in the static library win. See [`porting/CHECKLIST.md`](../../porting/CHECKLIST.md).

## 13. Related docs

- [driver_guide.md](driver_guide.md) — driver authoring (probe/remove, dev_lifecycle, fops)
- [architecture.md](architecture.md) — layering & boot sequence
- [getting_started.md](getting_started.md) — build & integration
- [memory_footprint.md](memory_footprint.md) — memory/flash benchmarks and trim switches

> This document merges the former `board_devicetree.md` (device-tree pipeline overview) and `porting_guide.md` (porting checklist); their content is incorporated into the sections above. Examples follow the current `board/dtsi`, `tools/dts/dtc-lite.py`, and `drivers/bmp280` mechanisms.
