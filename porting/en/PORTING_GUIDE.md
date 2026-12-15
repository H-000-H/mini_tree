# mini-tree Porting Guide (File-by-File Manual)

> **Scope**: Dedicated porting guide under `porting/`, organized by "how to port each file". Copy `../template/` to your new project root and modify each file in order.
> **Companions**: Progress tracking in [CHECKLIST.md](CHECKLIST.md); Device Tree internals in [../../docs/en/device_tree_porting.md](../../docs/en/device_tree_porting.md); raw templates in [../template/](../template/).

---

## Contents (Click to Jump to Each File)

| # | File | Purpose | Required / Optional |
| :-- | :--- | :--- | :---: |
| 1 | [`CMakeLists.txt`](#1-cmakeliststxt--project-root) | Project root; integrates `mini-tree` and board HAL | Required |
| 2 | [`board/board_port.cmake`](#2-boardboard_portcmake--board-injection) | Declares DTS / libraries to the generator | Required |
| 3 | [`board/config/*.config`](#3-boardconfigconfig--kconfig-configuration) | Selects platform / OS / feature switches | Required |
| 4 | [`board/dts/board.dts`](#4-boarddtsboarddts--board-device-tree) | Board nodes and `status = "okay"` activation | Required |
| 5 | [`board/dtsi/<soc>.dtsi`](#5-boarddtsisocdtsi--soc-nodes) | SoC peripheral node skeleton | Optional |
| 6 | [`hal/CMakeLists.txt`](#6-halcmakeliststxt--hal-build) | HAL target type (`OBJECT`!) | Required |
| 7 | [`hal/hal_*.c`](#7-halhal_c--peripheral-strong-overrides) | Strong-symbol peripheral HAL implementations | Optional |
| 8 | [`hal/arch_tick_port.c`](#8-halarch_tick_portc--custom-tick-source) | Custom scheduler tick source | Optional |
| 9 | [`User/main.c`](#9-usermainc--main-entry--clock) | Main entry + system clock setup | Required |
| 10 | [`User/it_template.c`](#10-userit_templatec--exception-handlers) | NMI / HardFault exception hooks | Required |
| — | [Topic A: Three Silent Pitfalls](#topic-a-three-silent-pitfalls-fail-fast-hardening--debugging) | Common "builds fine, hardware dead" pitfalls + fail-fast guards | **Critical** |
| — | [Topic B: Porting Bring-Up Order](#topic-b-porting-bring-up-order) | Recommended layered bring-up sequence | Must Read |

### Project File Tree (After Copying Template)

```
<proj>/
├── CMakeLists.txt              <- 1
├── board/
│   ├── board_port.cmake        <- 2
│   ├── config/bare.config      <- 3
│   ├── dts/board.dts           <- 4 (inline SoC nodes; see Pitfall A)
│   ├── dtsi/<soc>.dtsi         <- 5 (optional, never put in -I)
│   └── dt-bindings/            <- macro headers for #include <dt-bindings/...>
├── hal/
│   ├── CMakeLists.txt          <- 6 (OBJECT library)
│   ├── hal_gpio.c ...          <- 7 (keep only used peripherals)
│   └── arch_tick_port.c        <- 8 (excluded from glob by default)
└── User/
    ├── main.c                  <- 9
    └── it_template.c           <- 10
```

---

## 1. `CMakeLists.txt` — Project Root

- **Purpose**: Add `mini-tree` to the project; inject board DTS / Kconfig **before** `add_subdirectory`; link `mini_tree` + `board_hal`.
- **Copy from**: [`../template/CMakeLists.txt`](../template/CMakeLists.txt).

**Required Variables**

| Variable | Value | What Fails If Wrong |
| :--- | :--- | :--- |
| `MINI_TREE_DIR` | Path to this repo (default `${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree`, overridable via `-DMINI_TREE_DIR=`) | `add_subdirectory` cannot find repo |
| `MINI_TREE_BOARD_PORT` | `${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake` | Board DTS ignored; falls back to middleware placeholder table |
| `KCONFIG_DOT` | `${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config` (or freertos/mini_os/rtthread config) | `genconfig` has no input; platform/backend unselected |

**Reference Skeleton** (order matters)

```cmake
cmake_minimum_required(VERSION 3.22)
project(my_board LANGUAGES C CXX ASM)

set(MINI_TREE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib/mini-tree" CACHE PATH "")
set(MINI_TREE_BOARD_PORT "${CMAKE_CURRENT_SOURCE_DIR}/board/board_port.cmake")
set(KCONFIG_DOT "${CMAKE_CURRENT_SOURCE_DIR}/board/config/bare.config")

# MUST inject DTS / Kconfig before add_subdirectory
add_subdirectory("${MINI_TREE_DIR}" mini_tree)
add_subdirectory(hal)

add_executable(${PROJECT_NAME}
    User/main.c
    User/it_template.c
    # Startup/startup_xxx.S       chip startup assembly
    # board/linker/xxx.ld         linker script, pass -T via target_link_options
)
target_link_libraries(${PROJECT_NAME} PRIVATE mini_tree board_hal)
```

- **Verify**: `cmake -S . -B build` finishes with 0 errors; build logs show `genconfig` and `dtc-lite` invocations (`genconfig` failure triggers `FATAL_ERROR`).

## 2. `board/board_port.cmake` — Board Injection

- **Purpose**: Inform the generator where the board DTS entry lives; `dtsi` and `dt-bindings` are inferred automatically from the directory containing `board.dts`.
- **Copy from**: [`../template/board/board_port.cmake`](../template/board/board_port.cmake).

**`mini_tree_register()` Full Parameters** (signature in `cmake/mini_tree.cmake:98`)

| Argument | Value | Description |
| :--- | :--- | :--- |
| `DTS` | File | Board `.dts` entry (first one takes effect if multiple) |
| `DTSI` | File or directory | External `.dtsi` fragments; directories auto-expand `*.dtsi` |
| `BINDINGS_DIR` | Directory | Root for `#include <dt-bindings/...>` |
| `DRIVERS` | Directory | Board-specific drivers scanned for `DRIVER_REGISTER` / `MINI_MAGIC_REGISTER` |
| `DRIVER_FILES` | File | Single driver file (same scanning) |
| `VENDOR_INC_DIRS` | Directory | **Pure vendor C macro headers ONLY**, passed as `-I` to `dtc-lite` (see Pitfall A) |
| `VENDOR_DEFINES` | Macro | Passed as `-D` to `dtc-lite` |
| `LIB` | `<name> <path>` pairs | Local path or git URL for OS / third-party libraries |

- May be called multiple times (lists accumulate). For RTOS backends, append e.g. `mini_tree_register(LIB freertos "/path/to/FreeRTOS-Kernel")`.
- **Verify**: CMake configure logs print the expected `dtc-lite` DTS path and extra `-I` directories.

## 3. `board/config/*.config` — Kconfig Configuration

- **Purpose**: Select CPU architecture `CONFIG_PLATFORM_*`, OS backend `CONFIG_OS_*`, and feature toggles.
- **Copy from**: [`../template/board/config/bare.config`](../template/board/config/bare.config); other backends in `test/board/config/{freertos,mini_os,rtthread}.config`.

**Platform (pick 1 of 6)**: `CONFIG_PLATFORM_ARM_CM7` / `ARM_CM4F` / `ARM_CM3` / `ARM_CM0` / `RISCV` / `ESP32`
**OS Backend (pick 1 of 4)**: `CONFIG_OS_BARE` / `OS_MINI_OS` / `OS_FREERTOS` / `OS_RTTHREAD`
**Multi-core**: `CONFIG_CPU_CORES=<N>` requires implementing `hal_cpu_get_id()` / `hal_cpu_emergency_stop_all_cores()`.

**Minimal Bare-Metal Config** (actual template contents)

```cmake
CONFIG_PLATFORM_ARM_CM4F=y
CONFIG_CPU_CORES=1
CONFIG_OS_BARE=y
CONFIG_OS_BARE_MAX_QUEUES=0
CONFIG_OS_BARE_QUEUE_BUF_SZ=2048
CONFIG_XTASK_COOP=y
CONFIG_XTASK_TICK_WHEEL=32
CONFIG_SYSTEM=y
CONFIG_SYS_LOG_USE_MINI_LOG=y
CONFIG_MINI_LOG_MAX_LEN=128
CONFIG_MINI_LOG_RING_SIZE=512
```

- For FreeRTOS, replace `CONFIG_OS_BARE=y` with `CONFIG_OS_FREERTOS=y` + `CONFIG_FREERTOS_HEAP_SIZE=32768`; for RT-Thread, use `CONFIG_OS_RTTHREAD=y` + `CONFIG_RTT_HEAP_SIZE=32768`.
- Keep `CONFIG_SYSTEM` and `CONFIG_SYS_LOG_USE_MINI_LOG` enabled as runtime/logging foundations.
- **Verify**: Generated `config.h` has exactly one `CONFIG_PLATFORM_*` and one `CONFIG_OS_*` set to `1`, and `CONFIG_CPU_CORES` matches the SoC.

## 4. `board/dts/board.dts` — Board Device Tree

- **Purpose**: Device Tree entry point — include SoC nodes, enable peripherals via `&label`, and fill real hardware values (base addresses / clocks / pins).
- **Copy from**: [`../template/board/dts/board.dts`](../template/board/dts/board.dts).

**Required Fields**

| Item | Value | Basis |
| :--- | :--- | :--- |
| `/cpus/cpu@0 clock-frequency` | Actual CPU clock in Hz (**must equal startup clock**) | See Pitfall C; declaring `cpu@0` without it triggers `#error` |
| `/chosen tick-rate` | Scheduler tick rate in Hz (typically `1000`) | Generates `DTC_GEN_TICK_RATE_HZ` |
| `/chosen scheduler-tim` | Points to `&timN` when RISC-V uses a hardware TIM | Otherwise provide strong `arch_tick_init` override |
| Peripheral `&label { status = "okay"; }` | Real register base / pins / baud rate | `label` must exist in a dtsi, otherwise silently creates an orphan node |

**Reference Skeleton** (inline SoC nodes — safest pattern)

```dts
/dts-v1/;

/ {
    compatible = "vendor,my-board";
    #address-cells = <1>;
    #size-cells = <0>;

    cpus {
        #address-cells = <1>;
        #size-cells = <0>;
        cpu0: cpu@0 {
            device_type = "cpu";
            compatible = "vendor,cpu";
            reg = <0>;
            clock-frequency = <72000000>;   /* Must match SystemCoreClock */
            status = "okay";
        };
    };

    chosen {
        tick-rate = <1000>;
        /* scheduler-tim = &tim0; */   /* Enable on RISC-V with hardware TIM */
    };

    soc: soc {
        compatible = "simple-bus";
        ranges;
        #address-cells = <1>;
        #size-cells = <0>;

        uart0: uart@0 {
            compatible = "mt-uart";
            reg = <0>;
            uart-base  = <0x40013800>;
            uart-clk   = <72000000>;
            uart-baud  = <115200>;
            data-width = <8>;
            parity     = <0>;
            stop-bits  = <1>;
            status = "okay";
        };
    };
};
```

- **Warning (Pitfall A)**: Inline SoC nodes directly into `board.dts`, or place `.dtsi` in a non-`-I` `DTSI` directory and include via `/include/`. **NEVER** put `.dtsi` into `-I` / `VENDOR_INC_DIRS` and `#include` it — `dtc-lite` extracts only macros and silently drops every device node with 0 errors.
- **Verify**: `<build>/generated/board/mini_tree/board_nodes.h` defines `DEV_ID_cpu0`, `DEV_ID_uart0`, and `DEV_ID_COUNT > 1`; `dt_config_gen.h` defines `DTC_GEN_CPU_CLOCK_HZ == 72000000` and `DTC_GEN_TICK_RATE_HZ == 1000`.

## 5. `board/dtsi/<soc>.dtsi` — SoC Nodes

- **Purpose**: Reusable SoC peripheral node skeleton overridden by `&label` in `board.dts`; needed only for real multi-board SoCs.
- **Copy from**: [`../template/board/dtsi/example-soc.dtsi`](../template/board/dtsi/example-soc.dtsi), renamed to `<soc>.dtsi`.

**Node Conventions**

| Convention | Description |
| :--- | :--- |
| `label: node@x { ... }` | Board `&label` only matches declared labels; missing labels silently spawn orphan nodes |
| `status = "disabled"` | Disabled by default in SoC dtsi; enabled via `&label { status = "okay"; }` in `board.dts` |
| `0` placeholders | Leave base address / pins / clocks as `0` or vendor macros; fill real values at board level |
| Vendor macros | Include via `/include/ "dt-bindings/..."` or `VENDOR_INC_DIRS` (macro-only headers) |

**Common Silent Mistakes**

| Symptom | Root Cause | Fix |
| :--- | :--- | :--- |
| `&cpu0 { status="okay" }` leaves node disabled and `clock-frequency` missing | dtsi defined `cpu@0` without `cpu0:` label; `dtc-lite` silently creates orphan `/soc/cpu0` | Add label `cpu0: cpu@0 { ... }` |
| Node count drops to 0 | Parent `status="disabled"` propagates down and prunes the entire subtree | Enable parent nodes along the chain |

- **Verify**: Inspect `<build>/generated/board/mini_tree/board_devtable.c` to confirm target nodes have `okay` status and expected properties.

## 6. `hal/CMakeLists.txt` — HAL Build

- **Purpose**: Compile board HAL strong symbols into the executable so they override framework weak stubs.
- **Copy from**: [`../template/hal/CMakeLists.txt`](../template/hal/CMakeLists.txt).

**Complete File**

```cmake
file(GLOB HAL_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/hal_*.c")

add_library(board_hal OBJECT ${HAL_SRCS})
target_link_libraries(board_hal PRIVATE mini_tree_usage)
add_dependencies(board_hal mini_tree_gen)
```

**Critical Constraints**

- **Must be `add_library(... OBJECT ...)`**. In a `STATIC` library, the linker only extracts `.o` files that satisfy an unresolved symbol; since `libmini_tree.a` already provides `MINI_WEAK` stubs, board strong symbols in a `STATIC` archive are skipped → **builds and links cleanly, hardware does nothing** (Pitfall B).
- `file(GLOB ... "hal_*.c")` collects only `hal_*.c`: delete unused peripherals; `arch_tick_port.c` is excluded by default.
- `ERR_BASE` is built into `status.h`; no extra `error_symbols.ld` is needed.
- **Verify**: After `cmake --build build`, inspect with `nm` that symbols come from board `.o` (`T`) rather than `libmini_tree.a` (`W`).

## 7. `hal/hal_*.c` — Peripheral Strong Overrides

- **Purpose**: Implement the `MINI_WEAK` interfaces declared by the framework for each peripheral used on your board.
- **Copy from**: [`../template/hal/`](../template/hal/) (strong-symbol templates without `MINI_WEAK`) or reference the complete CH32V307 example in [`../examples/ch32v307/hal/`](../examples/ch32v307/hal/).

**File List & Key Contracts**

| Category | File | Key Contract |
| :--- | :--- | :--- |
| Basic | `hal_gpio.c` | `init` sets mode/pull/initial level; `deinit` restores floating/analog; do not hijack business EXTI |
| Basic | `hal_tim.c` | `init` configures without starting; `start`/`stop` control enable; align PWM with `hal_tim.h` |
| Basic | `hal_iwdg.c` / `hal_wwdg.c` | IWDG `init` caches only, `start` runs on first `open`; WWDG feeds strictly within window |
| Basic | `hal_rtc.c` | `init`/`open` preserve backup-domain timekeeping; `close` keeps RTC running |
| Bus | `hal_uart.c` | Separate `dev_init` and `hw_open`; never cache stack pointers in `read`/`write`; return `MINI_ERR_NOTSUPP` if no DMA |
| Bus | `hal_spi.c` | Support TX-only / RX-only; keep CS high in `dev_hw_close` |
| Bus | `hal_i2c.c` | Gate clocks in `hw_open`/`close`; validate address & timeout; propagate bus errors |
| Bus | `hal_can.c` | Nest `hw_open`/`close` via shared refcount; empty FIFO + `timeout == 0` returns `MINI_ERR_AGAIN` |
| Bus | `hal_i2s.c` / `hal_usb.c` | I2S async callbacks must deliver completion; USB IRQ controlled via `hal_usb_irq_enable/disable` |
| Analog | `hal_adc.c` / `hal_dac.c` | ADC `init` does not start conversion; DAC `set_value` writes raw hardware code (`vfs-dac` handles scaling) |
| Storage | `hal_flash.c` | Serves `vfs-flash`/`mini-log`/`mini-ota`; `write` must never silently erase a page |
| Network | `hal_eth.c` | L2 raw frames + MDIO only; zero lwIP dependency |
| Compute | `hal_rng.c` / `hal_crc.c` | HAL-Only (no VFS); protect shared registers with a mutex |
| System | `hal_amp.c` | `hal_cpu_emergency_stop_all_cores`, `hal_cpu_get_id`; non-Cortex-M also overrides `hal_irq_*` and `hal_is_in_isr` |
| System | `hal_platform_safety.c` | `hal_platform_critical_hardware_lock`, `hal_pwm_force_stop_all`, `hal_platform_nmi_emergency_stamp` |

- **Optional**: Keep only the peripherals your board uses (glob tracks automatically).
- **Verify**: Enabled `CONFIG_*` peripherals probe cleanly and respond on hardware.

## 8. `hal/arch_tick_port.c` — Custom Tick Source

- **Purpose**: Strongly override tick initialization when not using default SysTick.
- **Copy from**: [`../template/hal/arch_tick_port.c`](../template/hal/arch_tick_port.c).

**When to Use**: RISC-V using `mtime` / 64-bit SysTick without `chosen { scheduler-tim }`; Cortex-M reserving SysTick for vendor HAL and using a hardware TIM instead. Delete this file if using DTS `scheduler-tim` or default SysTick.

**Complete Skeleton**

```c
#include "mini_arch.h"
#include "status.h"

mt_err_t arch_tick_init(uint32_t tick_hz)
{
    if (tick_hz == 0U)
        return MINI_ERR_INVAL;
    /* Configure & start hardware tick timer for tick_hz and enable its IRQ */
    /* Call arch_tick_irq_handler() inside the tick ISR */
    return MINI_OK;               /* TODO: replace with hardware config */
}

mt_err_t arch_tick_deinit(void)
{
    /* Stop timer and disable IRQ */
    return MINI_OK;
}
```

- **Warning**: Excluded from the `hal_*.c` glob by default; add it explicitly to `board_hal` only when implemented.
- **Verify**: Tick ISR fires at `DTC_GEN_TICK_RATE_HZ` and scheduler time slices advance normally.

## 9. `User/main.c` — Main Entry & Clock

- **Purpose**: Initialize board clocks + call `mini_tree_init()` + start scheduler.
- **Copy from**: [`../template/User/main.c`](../template/User/main.c).

**Complete Skeleton**

```c
#include "system_init.h"
#include "dt_config_gen.h"        /* DTC_GEN_CPU_CLOCK_HZ */

static void assert_clock_matches_dts(void)
{
    /* Call right after board_clock_init(); halt immediately on mismatch */
    if (SystemCoreClock != DTC_GEN_CPU_CLOCK_HZ)
        enter_safe_state("clock_mismatch");   /* reason is a string; see it_template.c */
}

int main(void)
{
    board_clock_init();            /* Board code: configure HSE/PLL to target clock */
    assert_clock_matches_dts();    /* Fail-fast guard (strongly recommended) */

    mini_tree_init();
    /* Create application threads / semaphores / queues, or event_bus_subscribe() here */
    mini_tree_start_with_schedule();
}
```

- For a custom main loop, use `mini_tree_init()` + `mini_tree_start()` + `while (1) { mini_tree_system_loop(); }`.
- **Warning (Pitfall C)**: Vendor startup templates often stay at power-on default clock (e.g., CubeF1 `SystemInit()` defaults to HSI 8 MHz). Without switching to HSE×9 → 72 MHz, all baud rates and timers are scaled off → "runs but garbled output". Always assert `SystemCoreClock == DTC_GEN_CPU_CLOCK_HZ`.

## 10. `User/it_template.c` — Exception Handlers

- **Purpose**: Mandatory board-level exception entry points.
- **Copy from**: [`../template/User/it_template.c`](../template/User/it_template.c).

**Reference Skeleton**

```c
#include "mini_arch.h"
#include "safe_state.h"

#if defined(__riscv)
#define BOARD_ISR_ATTR __attribute__((interrupt("machine")))
#else
#define BOARD_ISR_ATTR
#endif

/* NMI cannot call enter_safe_state() (requires Task context); stamp emergency flag only */
BOARD_ISR_ATTR void NMI_Handler(void)
{
    safe_state_nmi_emergency_stamp();
    while (1) { arch_nop(); }
}

/* Never returns; reason must be a string forwarded to user hook */
BOARD_ISR_ATTR void HardFault_Handler(void)
{
    enter_safe_state("HardFault");
}
```

**Key Conventions**

- On RISC-V (e.g., CH32V307), annotate ISR handlers with `__attribute__((interrupt("machine")))` or WCH fast interrupt attribute; Cortex-M uses standard C functions.
- Do **NOT** define `SysTick_Handler`: bare-metal provides a weak handler in `arch/arm/cortex-m/arch_tick.c`, and RT-Thread provides a strong handler in `mini_backend_rtthread.c`.
- `enter_safe_state()` takes a **string** `reason` (e.g., `"HardFault"`, `"clock_mismatch"`), not an error code.
- **Verify**: Trigger a HardFault and confirm safe-state shutdown runs instead of hanging silently.

---

## Topic A. Three Silent Pitfalls (Fail-Fast Hardening & Debugging)

> Common trait: **Generate, compile, and link all pass with 0 errors / 0 warnings, yet hardware does nothing**. Root causes lie in build/startup contracts rather than application logic. All three can be turned into fail-fast checks.

### A.1 Input Parsed as Wrong Type (`-I` / `.dtsi`)

| Aspect | Detail |
| :--- | :--- |
| **Mechanism** | `dtc-lite` runs `cpp -dM` (**macro extraction only**) on headers under `-I` (`VENDOR_INC_DIRS`), silently discarding all device nodes without error (`tools/dts/dtc_lite/compiler.py:117`). |
| **Symptom** | `DEV_ID_COUNT == 1` (root node only), `DTC_GEN_COUNT_* == 0`, no probes run; 0 build errors. |
| **Fastest Check** | Open `board_nodes.h` and check `DEV_ID_COUNT`; if `1`, fix include paths before debugging app code. |
| **Fix** | Inline SoC nodes into `board.dts` or place `.dtsi` in a non-`-I` `DTSI` directory via `/include/`; keep `-I` for pure C macro headers only. |

**Fail-Fast Guard** (add after generation in `board_port.cmake` or root `CMakeLists.txt`):

```cmake
file(READ "${GENERATED_BOARD_DIR}/mini_tree/board_nodes.h" _nodes_h)
if(_nodes_h MATCHES "DEV_ID_COUNT[ \t]+=\?[ \t]*([0-9]+)")
    if(CMAKE_MATCH_1 LESS 2)
        message(FATAL_ERROR
            "No DTS nodes generated (DEV_ID_COUNT=${CMAKE_MATCH_1}): "
            "check whether .dtsi was placed in -I / VENDOR_INC_DIRS; inline SoC nodes or use /include/.")
    endif()
endif()
```

### A.2 Override Silently Ignored (`OBJECT` vs `STATIC` Library)

| Aspect | Detail |
| :--- | :--- |
| **Mechanism** | Framework HAL stubs are `MINI_WEAK` in `libmini_tree.a`. Linkers pull `.o` files from `STATIC` archives only for unresolved symbols, so board strong symbols in a `STATIC` library are skipped and weak stubs win. |
| **Symptom** | Builds and links with 0 warnings; calls hit weak stubs, hardware does nothing or returns `MINI_ERR_NOTSUPP`. |
| **Fastest Check** | `arm-none-eabi-nm -C build/Debug/xxx.elf \| grep hal_uart_init` — expect `T` from board `.o`; `W` means swallowed by `STATIC`. |
| **Fix** | Use `add_library(board_hal OBJECT ...)` so `.o` files link unconditionally. |

**Fail-Fast Guard** (assert library type + post-build symbol check):

```cmake
get_target_property(_hal_type board_hal TYPE)
if(NOT _hal_type STREQUAL "OBJECT_LIBRARY")
    message(FATAL_ERROR
        "board_hal must be an OBJECT library (currently ${_hal_type}): "
        "strong symbols in STATIC libraries are skipped and MINI_WEAK stubs win.")
endif()

add_custom_command(TARGET <app> POST_BUILD
    COMMAND ${CMAKE_NM} $<TARGET_FILE:<app>>
    COMMAND grep -q " [Tt] hal_uart_init"
    COMMENT "Verify HAL strong symbols override weak stubs")
```

### A.3 Unestablished Clock Assumption (Default System Clock)

| Aspect | Detail |
| :--- | :--- |
| **Mechanism** | Baud rates, timers, and PWM all derive from the system clock, which vendor startup templates often leave at a conservative default (e.g., HSI 8 MHz). No compile error occurs — derived timings are simply off by a fixed ratio (e.g., 9× for 8 vs 72 MHz). |
| **Symptom** | Code runs, logic works, but UART output is garbled or timers drift by a constant factor. |
| **Fastest Check** | Measure an observable derived quantity (UART loopback baud rate or tick period) to infer actual CPU clock before debugging logic. |
| **Fix** | Explicitly configure HSE/PLL in `board_clock_init()` to match DTS `clock-frequency`, and assert `SystemCoreClock == DTC_GEN_CPU_CLOCK_HZ` at boot (see §9). |

### A.4 Summary & Debug Order

| Trait | A: Mis-parsed Input | B: Inactive Override | C: Missing Clock Premise |
| :--- | :--- | :--- | :--- |
| Manifestation | Entire devices missing | Hardware dead (runs stubs) | Works but scaled off by ratio |
| Why Silent | Channel keeps only macros | Linker extracts `.o` on demand | No error; derived values drift |
| Fastest Check | `DEV_ID_COUNT > 1` | `nm` shows `T` vs `W` | Measure baud / tick period |
| Fail-Fast Guard | Assert node count | Assert `OBJECT` + `nm` grep | Boot-time clock assertion |

**Debug order**: Check **A** (generated artifacts) → **B** (linked symbols) → **C** (clock premise).

## Topic B. Porting Bring-Up Order

Follow this layered sequence so silent pitfalls are caught at the earliest stage:

| # | Layer | Action | Pass Criteria |
| :-- | :--- | :--- | :--- |
| 1 | Build | `cmake -S . -B build && cmake --build build` | 0 errors / 0 warnings |
| 2 | Device Tree (A) | Open `board_nodes.h` | `DEV_ID_COUNT > 1`, target `DEV_ID_*` present |
| 3 | Link (B) | `nm` check `hal_*`; confirm `board_hal` is `OBJECT` | Board `T` strong symbols; no `W` stubs winning |
| 4 | Clock (C) | Power-on UART loopback | Baud rate accurate, `SystemCoreClock == DTC_GEN_CPU_CLOCK_HZ` |
| 5 | Runtime | `mini_tree_init()` → create objects → `mini_tree_start_with_schedule()` | Peripherals probe cleanly and respond on hardware |
| 6 | Exception | Trigger HardFault | Enters safe-state shutdown cleanly |

## Related Documents

- [README.md](README.md) — `porting/` entry & file index
- [CHECKLIST.md](CHECKLIST.md) — Interactive porting checklist
- [../../docs/en/device_tree_porting.md](../../docs/en/device_tree_porting.md) — Device Tree internals & pitfalls
- [../template/](../template/) — Ready-to-copy porting template
