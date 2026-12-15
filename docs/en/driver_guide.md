# Device Tree and Drivers

> DTS layout, the dtc-lite pipeline, `DRIVER_REGISTER`, and the compatible/property contracts.

| Item | Description |
| :--- | :--- |
| **Audience** | People writing platform dtsi / VFS drivers |
| **Prereq.** | [getting_started.md](getting_started.md) · [device_tree_porting.md](device_tree_porting.md) |
| **Related** | [tools_guide.md](../tools_guide.md) · [architecture.md](architecture.md) |

---

## Table of Contents

- [Device Tree and Drivers](#device-tree-and-drivers)
  - [Table of Contents](#table-of-contents)
  - [1. File Layout](#1-file-layout)
    - [Middleware (this repo)](#middleware-this-repo)
    - [Platform project (recommended)](#platform-project-recommended)
  - [2. dtc-lite Pipeline](#2-dtc-lite-pipeline)
  - [3. DRIVER_REGISTER](#3-driver_register)
  - [4. Registered Drivers in This Repo (scan result)](#4-registered-drivers-in-this-repo-scan-result)
  - [5. Compatible Strings and Properties](#5-compatible-strings-and-properties)
    - [5.1 Naming Conventions](#51-naming-conventions)
    - [5.2 Property Injection](#52-property-injection)
    - [5.3 status / criticality / deps](#53-status-criticality-deps)
  - [6. Runtime API](#6-runtime-api)
  - [7. Remove Lifecycle](#7-remove-lifecycle)
  - [Related Docs](#related-docs)

---

## 1. File Layout

### Middleware (this repo)

| Path | Description |
| :--- | :--- |
| `board/dts/board.dts` | **Placeholder** root node (`mini-tree,placeholder` only, no peripherals); boards override via `mini_tree_register(DTS ...)` |
| `board/dtsi/` | **Node-template library**: `example-soc.dtsi` + `vfs/` + `drivers/` templates; all-0 placeholders; files under `board/dtsi/` are inferred automatically |
| `board/dt-bindings/{gpio,spi,uart,tim}/` | Generic `#define`s for dtsi `#include <dt-bindings/...>` |
| `drivers/<chip>/{include,src}` | Product drivers (39); GLOB-scanned by CMake / `dtc-lite` |

> **How to use the templates**: drivers templates mount on labels defined by the vfs templates (e.g. `&i2c0 { aht20: aht20@0 {...} }`). The board enables both the bus node and the device node (`status = "okay"`); the instance pool size auto-equals `DTC_GEN_COUNT_*` (count of same-compatible nodes, default 1) — no manual tuning.

### Platform project (recommended)

```text
# ESP reference: components/board_esp32s3/
dts/board.dts                      # DTS registration entry
dtsi/<soc>.dtsi                    # SoC / bus / product fragments
dtsi/<soc>-product-drivers.dtsi
…
# HAL strong symbols: components/hal_esp32s3/
```

> Above: the `DTS` registration entry, SoC/product dtsi fragments, HAL strong symbols, and the exception driver all live in the platform project.

`mini_tree_register(DTS ...)` registers the entry; dtsi under `board/dtsi/` is inferred, only external locations need explicit `DTSI`.

Product drivers and ESP wiring: see [getting_started.md](getting_started.md) §4.2.

---

## 2. dtc-lite Pipeline

```bash
python3 tools/dts/dtc-lite.py <board.dts> <out_dir> \
  vfs/spi vfs/uart … drivers/w25qxx … \
  -I <vendor_include_dir> … -D <NAME[=VALUE]> …
```

> Above: `<board.dts>` is the entry, `<out_dir>` the output dir, followed by the `DRIVER_REGISTER` scan dirs; `-I` adds vendor header search dirs, `-D` adds preprocessor macros (matching root `CMakeLists.txt`'s `VENDOR_INC_DIRS` / `VENDOR_DEFINES`).

The root `CMakeLists.txt` already passes the repo's relevant vfs/bus/drivers dirs.

| Step | Behavior |
| :--- | :--- |
| Preprocess | Resolves `#include`, may run cpp on vendor headers |
| Parse | Hand-written lexer + recursive-descent parser → AST |
| Merge | `/ { }`, `&label { }` overlay |
| Scan drivers | Finds `DRIVER_REGISTER` in the given source dirs |
| Generate | See the table below |

| Generated file | Content |
| :--- | :--- |
| `board_nodes.h` | `device_id_t`, `DEV_ID_*`, `DEV_ID_COUNT`, chosen macros |
| `board_devtable.h/.c` | `board_node_get` / `board_dev_find*` / cascade etc. |
| `board_probe.c` | probe/remove function table and order |
| `dt_config_gen.h` | `DTC_GEN_COUNT_*`, clock/capacity aggregation |
| `board_handles.h` | chosen handle-style macros |

---

## 3. DRIVER_REGISTER

Defined in `board/include/driver.h`:

```c
DRIVER_REGISTER(name, "compatible-string", probe_fn, remove_fn);
```

Expands to:

- `int board_driver_probe_<name>(struct device *dev);`
- `int board_driver_remove_<name>(struct device *dev);`

dtc-lite collects them into a static table; **no runtime `strcmp` matching of driver names** (the compatible is bound at generation time).

Rules:

- `name`: C identifier, globally unique
- `compatible`: **exactly** matches the DTS node's `compatible = "..."`
- `probe`/`remove`: return `MINI_OK` or `MINI_ERR_*`

### 3.1 MINI_MAGIC_REGISTER (ioctl command base)

Module headers declare their ioctl command base with a registration macro instead of a central table:

```c
#define SPI_CMD_BASE MINI_MAGIC_REGISTER(SPI)
#define SPI_CMD_TRANSFER (SPI_CMD_BASE + 0x01)
```

- `MINI_MAGIC_REGISTER(NAME)` — group number auto-assigned from 0 upward.
- `MINI_MAGIC_REGISTER(NAME, GROUP)` — explicit group number (low byte of the magic).
- The macro expands to `MINI_IOTCAL_MAGIC_<NAME>`; the real value is generated at CMake configure time by `tools/gen/gen_magic_defs.py` from the registration site's file path (ASCII fold, high bits) plus the group number (low byte). Conflicts are resolved automatically; the result is injected as `-DMINI_IOTCAL_MAGIC_<NAME>=<value>`, so no generated header is needed.
- External projects register their device tree and scan roots **before** `add_subdirectory(mini_tree)` with the same function:

```cmake
include(${MINI_TREE_DIR}/cmake/mini_tree.cmake)
mini_tree_register(
    DTS     ${CMAKE_CURRENT_SOURCE_DIR}/board.dts     # entry dts (may repeat)
    DTSI    ${CMAKE_CURRENT_SOURCE_DIR}/dtsi          # external dtsi files or dirs
    DRIVERS ${CMAKE_CURRENT_SOURCE_DIR}/my_vfs        # vfs and product drivers
            ${CMAKE_CURRENT_SOURCE_DIR}/my_drivers)
```

- `DTS` compiles the first file; any others are watched as dependencies. `DTSI` accepts files or directories (expanded to `*.dtsi`) and may live outside this repository.
- `DRIVERS` does not distinguish vfs from product drivers; both use the same `DRIVER_REGISTER` / `MINI_MAGIC_REGISTER` scan.

Identifiers are uniformly lowercase `snake_case` with **no `s_`/`g_`/`k_` prefixes** (Linux kernel naming, enforced by `.clang-tidy` `readability-identifier-naming`; functions carry the module name): `x_task` / `list_node` / `struct event`, etc. File-scope statics are named directly (`client_pool_ctrl`). The code style is **Linux kernel style** (tab = 8, 100 columns, function brace on its own line, pointer attached to the name); see [coding_style.md](coding_style.md). Recommended at `app`, mandatory below `app`.

---

## 4. Registered Drivers in This Repo (scan result)

| Area | Example compatible / registration |
| :--- | :--- |
| `vfs/spi` | `mt-spi-master` / `mt-spi-slave` / `mt-spi-{master,slave}-client` |
| `vfs/uart` | `mt-uart` / `mt-uart-client` |
| `vfs/i2c` · `vfs/i2s` | `mt-i2c-{master,slave}` / `mt-i2s-{master,slave}` + `*-client` |
| `vfs/can` | `mt-can-host` / `mt-can-client` |
| `vfs/usb` | `mt-usb-otg-host` / `mt-usb-cdc-acm` / `mt-usb-cdc-ecm` / `mt-usb-hid` |
| `vfs/gpio` · `adc` · `dac` · `tim` · `rtc` · `iwdg` · `wwdg` | Per-peripheral compatibles |
| `drivers/<chip>/` | 39 product drivers (GLOB-scanned); e.g. `winbond,w25qxx`, `sitronix,st7789`, `solomon,ssd1306`, `modbus,rtu-rs485`, … |
| `board` | `board,safety-hw` |

Product drivers follow `drivers/<chip>/{include,src}`. CMake / dtc-lite scan both `drivers/*/include` and `drivers/*/src` — **don't** maintain per-file lists.

The `DRIVER_REGISTER` entries in the source are authoritative; re-run dtc-lite after adding/removing drivers.

The **ioctl / read-write semantics summary** lives in [peripherals.md](peripherals.md).

ESP wiring details: see [getting_started.md](getting_started.md) §4.2.

---

## 5. Compatible Strings and Properties

### 5.1 Naming Conventions

All driver registrations use `mt-<peripheral-or-driver-name>` (no vendor prefix):

| Role | Style | Example |
| :--- | :--- | :--- |
| Controller host | `mt-<peripheral>` / `mt-*-master` / `mt-*-host` | `mt-spi-master`, `mt-can-host`, `mt-usb-otg-host` |
| Bus client | `mt-<…>-client` | `mt-spi-master-client` |
| Product driver | `mt-<chip/model>` | `mt-ads1115`, `mt-mpu6050` |
| Board special | `mt-board-…` | `mt-board-safety-hw` |

### 5.2 Property Injection

Common keys (per peripheral): `reg`, `interrupts`, `status`, `*-base`, `*-clk`, `tx-port`/`rx-pin`/`*-af`, `prescaler`, `dma-*`, `irqn`, `irq-priority`, `it-enable`, …

Values should be **expanded integers** (vendor macros), filled into `hal_*_config` / `hal_*_bus_config` by the VFS probe.

### 5.3 status / criticality / deps

- `status = "okay"/"disabled"` (baked into the node default state)
- criticality: IGNORE / WARNING / FATAL on probe failure (see `device.h`)
- `deps`: dependencies on other `device_id_t`s, checked before probe

---

## 6. Runtime API

| API | Purpose |
| :--- | :--- |
| `device_find` / `_by_label` / `_by_compatible` / `_by_id` | Lookup |
| `device_get_prop_int` / `_str` / `_bool` / `_int_array` | Read properties |
| `device_get_reg` / `device_get_irq` | Read reg/irq tables |
| `device_open` / `read` / `write` / `ioctl` / `close` | Locked I/O |
| `board_dev_get` / `board_probe_order` | Table access (generated headers) |

---

## 7. Remove Lifecycle

Drivers with fops should follow this order (`driver.h` comments):

1. `dev_lc_remove_start(device_lc(dev))`
2. `device_ops_unregister(dev)`
3. `dev_lc_remove_drain(..., MINI_WAIT_FOREVER)`
4. Release hardware / bus
5. `dev_lc_remove_finish(...)`

On the probe-success path: product drivers under `drivers/` don't call `device_lc_bind(dev)` manually (the framework's `device_tree_init` binds them all); VFS-layer drivers (`vfs/`) need an explicit re-bind after the pool resets.

---

## Related Docs

- [usb_tusb_port.md](usb_tusb_port.md) · [peripherals.md](peripherals.md) · [amp.md](amp.md)
- [tools_guide.md](../tools_guide.md)
- [service_spec.md](service_spec.md) · [faq.md](faq.md)
