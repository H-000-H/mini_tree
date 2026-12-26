# Memory and Flash Footprint (Staged × Optimization-Level Measurements)

> Static memory baseline across four project stages — minimal, basic, normal, large — measured under `-O0` / `-O2` / `Release(-O3)` optimization levels, marking **architecture-internal** versus **project-external mandatory** usage.
> All numbers come from a self-contained app built inside this repository; no external projects are referenced.

| Item | Content |
| :--- | :--- |
| **Audience** | Estimate RAM/Flash for new projects, review memory budgets, pick a build optimization level, locate large static objects |
| **Prerequisites** | [architecture.md](architecture.md) · [device_tree_porting.md](device_tree_porting.md) |
| **Related** | [getting_started.md](getting_started.md) · [net.md](net.md) · [design_decisions.md](design_decisions.md) |

---

## 1. Scope and Method

- **Measured binaries**: small standalone apps (no test harness/fixtures). `main()` only calls `mini_tree_init()` + backend start (plus `lwip_init()` in the large stage), linked with this repository's `test/board` startup and full strong-symbol HAL. Target STM32H743 (Cortex-M7, hard-float), `arm-none-eabi-gcc 16.2.0`, newlib-nano + `--gc-sections`. Every stage/level was rebuilt from a clean build directory.
- **Metrics**: `Flash = text + data`, `RAM = data + bss` (`size`'s bss column includes the `.severe_fault_log` NOLOAD dump area, 176 B). **ELF file size includes debug sections and does not occupy target Flash/RAM** — listed for reference only.
- **Attribution** (via linker map object sources):
  - **Architecture-internal**: static objects owned by mini-tree itself — system core/backend glue, device table & device locks, VFS/bus pools and driver private pools, mini-log buffers, EventBus/work queue, DTS-counted peripheral pools, lwIP adaptation lock pools; tunable via Kconfig / DTS / size macros.
  - **Project-external mandatory**: static RAM not owned by mini-tree but required by the project — RTOS kernel (static heap/tables/idle stack), third-party stack (lwIP), board HAL & peripheral DMA/virtual peripheral buffers, toolchain libc (newlib-nano stdio/reent).
  - The small gap between attributed sums and `size` totals is linker alignment padding ("Alignment/residual").

### 1.1 Build Optimization Levels

| Level | Actual flags | Purpose |
| :--- | :--- | :--- |
| **Debug (`-O0`)** | `-O0 -g3` | Full debug info, no optimization; debugging only |
| **`-O2`** | `-O2 -g` | Normal optimization, symbols kept for troubleshooting |
| **Release (`-O3`)** | `-O3 -DNDEBUG` | Release build, assertions/debug info off, speed first |
| `-Os` (baseline) | `-Os -g` | Size-first, listed as a comparison baseline |

> **Finding 1**: `RAM (data+bss)` is **almost independent** of optimization level — the largest difference across all four stages is 28 B (alignment noise). Static pool/buffer sizes are set by macros and the device tree; the optimizer does not change them.
>
> **Finding 2**: `Flash (text)` **strongly depends** on optimization level, and `-O3` is *not* smaller than `-O2` — aggressive inlining/unrolling grows code. For memory-constrained MCUs prefer `-Os`.

---

## 2. Four Stage Definitions

| Stage | Configuration | Device tree | Optional modules enabled |
| :--- | :--- | :--- | :--- |
| **S1 Minimal** | `bare` + `xtask` cooperative scheduler + `SYSTEM` + mini-log (template `bare.config`, 17 `CONFIG_*` macros) | No devices (`DEV_ID_COUNT=1` root only, 0 lock slots) | None |
| **S2 Basic** | Same as S1 (identical config) | 6 nodes / 5 lock slots: GPIO×2, UART + UART client, TIM | None |
| **S3 Normal** | `FreeRTOS` + `SYSTEM` + mini-log (with flash sink) + EventBus + bottom-half work queue + USB Device (virtual HAL: HID, CDC×2, NET), 50 `CONFIG_*` macros | 22 nodes / 21 lock slots: GPIO, UART, SPI, I2C, ADC, CAN, DAC, TIM, IWDG, RTC, ETH, USB and clients | USB, EventBus, BH (no lwIP) |
| **S4 Large** | S3 + `lwIP` (NO_SYS=0, TCP/UDP/IPv4/ARP/ICMP, `MEM_SIZE=32768`, `PBUF_POOL_SIZE=16×592`), 112 `CONFIG_*` macros | Same as S3 (22 nodes / 21 lock slots) | S3 + lwIP + `mutex_pool`/`sem_pool` |

---

## 3. Optimization-Level Measurement Matrix

### 3.1 Flash (text + data)

| Stage | `-O0 -g3` | `-O2 -g` | `Release -O3` | `-Os -g` (baseline) | O0/Os ratio |
| :--- | ---: | ---: | ---: | ---: | ---: |
| S1 Minimal | 29,208 B | 19,672 B | 20,248 B | **17,284 B** | 1.69× |
| S2 Basic | 56,664 B | 35,440 B | 36,192 B | **31,372 B** | 1.81× |
| S3 Normal | 163,184 B | 97,980 B | 105,164 B | **87,156 B** | 1.87× |
| S4 Large | 243,476 B | 150,572 B | 168,404 B | **131,128 B** | 1.86× |

- `-O0` uses ~**80% more Flash** than `-Os` on average; `-O2` uses **12–15% more**; `-O3` Release uses **7–28% more than `-O2`** (most visible in S4).
- If Flash is tight, prefer `-Os`; if speed matters and Flash allows, use `-O2`/`-O3` and budget per the table above.

### 3.2 RAM (data + bss)

| Stage | `-O0 -g3` | `-O2 -g` | `Release -O3` | `-Os -g` (baseline) | Max spread |
| :--- | ---: | ---: | ---: | ---: | ---: |
| S1 Minimal | 1,508 B | 1,496 B | 1,496 B | 1,492 B | 16 B |
| S2 Basic | 3,352 B | 3,356 B | 3,356 B | 3,344 B | 12 B |
| S3 Normal | 62,260 B | 62,248 B | 62,248 B | 62,232 B | 28 B |
| S4 Large | 108,584 B | 108,572 B | 108,572 B | 108,556 B | 28 B |

> Differences come from a few constants/alignment positions and are negligible. **Only one RAM figure is needed for budgeting** (the tables below use the `-Os -g` baseline).

### 3.3 ELF File Size (host file only, not flashed)

| Stage | `-O0 -g3` | `-O2 -g` | `-Os -g` | Release (no `-g`) |
| :--- | ---: | ---: | ---: | ---: |
| S3 Normal | 1,077,628 B | 1,118,120 B | 1,039,672 B | **324,500 B** |
| S4 Large | 1,484,608 B | 1,579,344 B | 1,414,912 B | **446,000 B** |

> Removing `-g` shrinks the ELF by 60–70%, but **does not change target Flash/RAM** (debug sections are not flashed). Release builds drop `-g` only to shrink the image file and avoid leaking debug info.

---

## 4. Overview (`-Os -g` baseline)

| Stage | Flash (text+data) | RAM (data+bss) | Architecture-internal | Project-external mandatory | Align/residual |
| :--- | ---: | ---: | ---: | ---: | ---: |
| S1 Minimal | 17,284 B | **1,492 B** | **1,046 B (70.1%)** | 430 B (28.8%) | 16 B |
| S2 Basic | 31,372 B | **3,344 B** | **2,882 B (86.2%)** | 430 B (12.9%) | 32 B |
| S3 Normal | 87,156 B | **62,232 B** | **12,599 B (20.2%)** | 49,512 B (79.6%) | 121 B |
| S4 Large | 131,128 B | **108,556 B** | **13,539 B (12.5%)** | 94,869 B (87.4%) | 148 B |

> **Takeaway**: in minimal/basic builds RAM is nearly all architecture-internal (mini-log and scheduler dominate); once RTOS/lwIP enter, external-mandatory footprints (RTOS heap, board DMA buffers, lwIP pools) dominate. In S4 mini-tree itself is only 12.5% (~13.2 KiB); the remaining 87.4% must be budgeted outside the library.

---

## 5. Per-Stage Breakdown (`-Os -g`)

### 5.1 S1 Minimal — RAM 1,492 B

| Item | Category | Size | Notes |
| :--- | :--- | ---: | :--- |
| `ring_buf` | Architecture-internal | 512 B | mini-log output ring (`MINI_LOG_RING_SIZE`) |
| Fault dump area `.severe_fault_log` | Architecture-internal | 176 B | mini-log Cortex-M exception snapshot (NOLOAD) |
| `scheduler` (xtask) | Architecture-internal | 272 B | bare cooperative scheduler task table/state |
| `devices` | Architecture-internal | 44 B | Device table (1 root node) |
| Other small objects | Architecture-internal | ~42 B | `coop_priv`, `ring`, `mini_log_*` state, etc. |
| newlib-nano static state | External-mandatory | 422 B | `__sf` 312, `_impure_data` 76, `__sglue` 12, etc. |
| Board startup | External-mandatory | 4 B | `board.c` glue |
| Alignment/residual | — | 16 B | Linker padding |

### 5.2 S2 Basic (bare + GPIO/UART/TIM) — RAM 3,344 B

| Item | Category | Size | Notes |
| :--- | :--- | ---: | :--- |
| `uart_hosts` | Architecture-internal | 736 B | UART bus host pool (1 host, includes 512 B RX ring) |
| `ring_buf` + fault dump | Architecture-internal | 688 B | mini-log output ring 512 + fault dump 176 |
| `tim_priv_pool` | Architecture-internal | 480 B | TIM VFS private pool (1 node) |
| `devices` | Architecture-internal | 264 B | 6 nodes × 44 B |
| `gpio_priv_pool` | Architecture-internal | 176 B | GPIO 2 nodes |
| `device_lock_storage` | Architecture-internal | 60 B | 5 lock slots × 12 B (bare mutex) |
| Other VFS/bus pools & controls | Architecture-internal | ~292 B | `uart_vfs_pool`/client/host pools, slot controls, `ring` |
| `scheduler` (xtask) | Architecture-internal | 272 B | Task table/state |
| newlib-nano static state | External-mandatory | 422 B | Same as S1 |
| Board startup | External-mandatory | 4 B | — |
| Alignment/residual | — | 32 B | — |

> S1 → S2: five peripheral nodes add ~1.8 KB of architecture-internal RAM (mostly the UART host RX ring and driver/VFS pools); external cost is almost unchanged.

### 5.3 S3 Normal (FreeRTOS + full peripherals + USB/EventBus/BH) — RAM 62,232 B

**External-mandatory 49,512 B (79.6%)**

| Item | Category | Size | Notes |
| :--- | :--- | ---: | :--- |
| FreeRTOS static heap `ucHeap` | External-mandatory | 32,768 B | `CONFIG_FREERTOS_HEAP_SIZE`; source for tasks/queues/locks |
| FreeRTOS kernel tables & idle task | External-mandatory | ~840 B | `pxReadyTasksLists` 640, `idle_stack` 512, `idle_tcb` 88, etc. |
| ETH `tx_bufs` / `rx_bufs` | External-mandatory | 12,288 B | Board `hal_eth_stm32h7.c` DMA descriptor buffers: 6×1024 B × 2 |
| Virtual USB HAL buffers | External-mandatory | ~3,190 B | `hal_usb_virtual.c`: `g_net_rx_frame` 1,536, `g_cdc_rx` 1,024, `g_hid_rx` 256, `g_cbs` 192, etc. |
| newlib-nano static state | External-mandatory | 422 B | `__sf` 312, `_impure_data` 76, etc. |

**Architecture-internal 12,599 B (20.2%)**

| Item | Size | Notes |
| :--- | ---: | :--- |
| `device_lock_storage` | 1,596 B | 21 slots × 76 B (FreeRTOS recursive mutex static objects; redundant handle removed) |
| `client_items` | 1,504 B | USB VFS client pool (CDC×2, HID, ECM) |
| `devices` | 968 B | 22 nodes × 44 B |
| mini-log related (`ring_buf`/`ring_flash_buf`/`flash_frame_buf`/`flash_line_buf`/fault dump) | ~1,466 B | Console ring 512 + flash ring 512 + single-frame staging 138 + line buffer 128 + fault area 176 |
| `uart_hosts` | 736 B | 1 UART host (includes 512 B RX ring) |
| EventBus `bus` | 648 B | Subscription table/queue/embedded lock (off by default; enabled in this stage) |
| ADC pools `adc_priv_pool` + `adc_dma_pool` | 992 B | 576 B private object + 416 B DMA buffer per ADC node (`DMA_BUFFER_SIZE` now defaults to 64) |
| `tim_priv_pool` / `dac_priv_pool` | 480 / 480 B | TIM 1 node, DAC 1 node |
| SPI pools `spi_hosts` + `spi_clients` + bridge | ~504 B | 1 host + 1 client + async bridge |
| I2C pools `i2c_hosts` + `i2c_clients` | ~404 B | 1 host + 1 client |
| `gpio_priv_pool` / `can_hosts` / `can_priv_pool` / `iwdg_priv` | 540 B | Driver private pools |
| Work queue `s_wq` (BH) | 188 B | Bottom-half work queue (off by default; enabled in this stage) |
| Other pool controls / small objects | ~2,075 B | `*_pool_ctrl`, `ctrl_items`, `client_pool`, USB small buffers, system state, etc. |

### 5.4 S4 Large (S3 + lwIP) — RAM 108,556 B

**External-mandatory 94,869 B (87.4%)**

| Item | Category | Size | Notes |
| :--- | :--- | ---: | :--- |
| lwIP `ram_heap` | External-mandatory | 32,787 B | `CONFIG_MEM_SIZE=32768` heap |
| lwIP `memp_memory_*` pools | External-mandatory | ~12,022 B | `PBUF_POOL` 9,731 (16×592), `TCP_PCB` 783, `TCP_SEG` 323, `PBUF`/`TCPIP_MSG_*` 259 each, `SYS_TIMEOUT` 163, `UDP_PCB` 131, `TCP_PCB_LISTEN` 115 |
| lwIP other statics (ARP table, netif) | External-mandatory | ~548 B | `arp_table` 240, `loop_netif` 60, etc. |
| FreeRTOS heap + kernel tables | External-mandatory | 33,608 B | Same as S3 |
| Board ETH DMA + virtual USB HAL buffers | External-mandatory | 15,478 B | Same as S3 |
| newlib-nano static state | External-mandatory | 422 B | Same as S3 |

**Architecture-internal 13,539 B (12.5%)**

- The 12,599 B from S3;
- Plus lwIP adaptation lock pools: `mutex_pool` 640 B (8 slots), `sem_pool` 304 B (4 slots) + controls, about **940 B** (`CONFIG_OS_MUTEX_POOL_SIZE=8` / `OS_SEM_POOL_SIZE=4`, default only under `LWIP && !SYS`).

---

## 6. Internal vs External: Inventory and Trimming Guide

### 6.1 Architecture-internal (tunable / trimmable)

| Item | Default / measured | How to adjust |
| :--- | :--- | :--- |
| Device table `devices` | 44 B × node count (32 B with `DEV_LC_NONE`, 40 B with `VFS_LOCK_NONE`, 28 B with both) | `status = "disabled"` removes the node at dtc-lite generation time; or select `DEV_LC_NONE` / `VFS_LOCK_NONE` in Kconfig (no concurrency protection, see §8) |
| Device locks `device_lock_storage` | Per backend: bare 12 B (AMP 16 B) / mini-os 64 B default (`FIND_BY_NAME=0, PERMISSION=0, MPU=0`; 80 B with by-name registry; up to 100 B with `PERMISSION` + `MPU`) / RT-Thread 56 B / FreeRTOS 76 B × lock slots; only `okay`, non-`direct`, driver-bound nodes get slots | Disable nodes / remove drivers; shrink mini-os `SEMAPHORE_NAME_LEN` or disable `FIND_BY_NAME`/`PERMISSION`/`MPU`; FreeRTOS lock's redundant handle field removed; or select `VFS_LOCK_NONE` in Kconfig to remove entirely (no concurrency protection, see §8) |
| Peripheral VFS/bus pools | Scale with `DTC_GEN_COUNT_*`; UART host 736 B (512 B RX ring), ADC ~992 B/node, DAC 480 B/node, USB VFS client ~376 B/client | Keep only used DTS nodes; shrink large buffers with `-D` (`DMA_BUFFER_SIZE`/`DAC_DMA_BUFFER_SIZE` now default 64, `HAL_UART_RX_RING_SIZE` default 512) |
| mini-log | Console ring 512 + fault area 176 + flash sink ~778 (ring 512 + frame 138 + line 128 + header) | Disable flash sink (~0.6 KB); tune `MINI_LOG_RING_SIZE` / `MINI_LOG_FLASH_RING_SIZE`; CRC bitwise by default (saves 1 KB table) |
| EventBus / bottom half | S3: `bus` 648 + `s_wq` 188, ~0.8 KB | Off by default for new projects (ESP-IDF path also only compiles with explicit `=y`) |
| Lock/semaphore pools | Non-network RTOS default 0 (block omitted); only `LWIP && !SYS` defaults to 8/4 (+940 B measured) | Set `OS_MUTEX_POOL_SIZE` / `OS_SEM_POOL_SIZE` to 0 or match tcp_client count |
| Driver static buffers | ST7789 fill block 512 B/panel (only `CLEAR`/`FILL_RECT`, not a ring buffer); `mini_slot_t` drops ESP-only mutex storage on non-ESP platforms | `ST7789_BLOCK_BUF_SIZE`, etc. |
| Bare scheduler xtask | `scheduler` 272 B | `XTASK_*` options |

### 6.2 Project-external mandatory (budget outside the library)

| Item | Notes / measured reference in this repo |
| :--- | :--- |
| RTOS kernel | FreeRTOS static heap 32 KB (`FREERTOS_HEAP_SIZE`) + kernel tables/idle stack ~0.8 KB; RT-Thread heap default 8 KB; task stacks/queues/semaphores come from heap/static pools |
| lwIP | `MEM_SIZE` default 16 KB (32 KB in this test), `PBUF_POOL_SIZE×PBUF_POOL_BUFSIZE` (16×592=9.7 KB), `MEMP_NUM_*`, TCP windows/buffers; S4 totals ~45 KB static RAM |
| Board HAL / peripheral DMA | This repo's test board: ETH `tx_bufs`/`rx_bufs` 12 KB, virtual USB HAL ~3.2 KB; size board buffers from its own DTS node counts and `-D` macros |
| Toolchain libc | newlib-nano `__sf`/`_impure_data` etc. ~422 B (fixed presence with stdio/printf) |
| Linker padding | Section alignment/fill, usually <0.2% |

---

## 7. Quick Inspection Commands

```sh
# Section totals (Flash = text+data, RAM = data+bss)
arm-none-eabi-size -A fw.elf
# Largest static RAM symbols
arm-none-eabi-nm -S --size-sort fw.elf | tail -40
# Link with a map to attribute symbols to objects
#   add -Wl,-Map=fw.map
# Struct holes (build with -g)
pahole -H 1 fw.elf
# When comparing optimization levels, compare text/data/bss only — not ELF file size
```

> Kconfig defaults are not "everything on": `EVENT_BUS` / `BH_WORK_QUEUE` / `USB` default off and compile only with explicit `CONFIG_*=y`; optional lwIP protocols (DHCP/DNS/Netconn/Socket/fragmentation/callbacks) default off; `OS_MUTEX_POOL_SIZE` / `OS_SEM_POOL_SIZE` default 0 outside network RTOS builds. Check `.config` for pinned old `=y` lines before judging footprint.

---

## 8. Empty No-Op Branches for `lc` and `vfs` Locks (Kconfig Trimming)

> Two opt-in empty-implementation branches are available under `Runtime Capacity` in `Kconfig.mini_tree` (both default to full protection):
> - `DEV_LC_NONE` (default `DEV_LC_ATOMIC`): removes `struct device::lc` and inlines all `dev_lc_*` APIs as minimal no-op stubs (`dev_lifecycle.c` emits zero code); all devices share a single 1 B placeholder.
> - `VFS_LOCK_NONE` (default `VFS_LOCK_MUTEX`): removes `struct device::lock`, `device_lock_storage`, and `vfs-usb.c` `rx_lock`/`tx_lock` (event semaphores `rx_sem`/`tx_sem` remain); `device_lock*` inline to no-ops.
> - **Warning**: these branches provide NO concurrency, mutual-exclusion, or teardown-drain protection. Use only when concurrent access is guaranteed not to occur.

### 8.1 ARM Cortex-M4 (`-mcpu=cortex-m4 -mthumb -Os`) Object-Level Comparison

Configuration: `mt-mini_os` generated headers (22 device nodes / 21 lock slots / 4 USB clients, `MINI_MUTEX_STORAGE_SIZE=64 B`).

| Object / Struct | Default (`ATOMIC` + `MUTEX`) | `DEV_LC_NONE` only | `VFS_LOCK_NONE` only | Both `NONE` | Total savings (both) |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `sizeof(struct dev_lifecycle)` | 12 B | 1 B | 12 B | **1 B** | -11 B (shared 1 B stub) |
| `sizeof(struct device)` | 44 B | 32 B | 40 B | **28 B** | **-16 B / node** |
| `board_device.o` (text / bss) | 2,398 / 2,312 B | 2,302 / 2,049 B | 1,898 / 880 B | **1,814 / 617 B** | **-584 / -1,695 B** |
| `dev_lifecycle.o` (text / bss) | 550 / 0 B | 0 / 0 B | 550 / 0 B | **0 / 0 B** | **-550 / 0 B** |
| `vfs-usb.o` (text / bss) | 3,141 / 1,296 B | 3,057 / 1,296 B | 2,909 / 752 B | **2,777 / 752 B** | **-364 / -544 B** |
| **Combined (text / bss)** | **6,089 / 3,608 B** | 5,359 / 3,345 B | 5,357 / 1,632 B | **4,591 / 1,369 B** | **-1,498 / -2,239 B** |

> Note: `vfs-usb.o` carries `data = 4 B` across all four configurations. Single-core non-preemptive bare-metal (`CONFIG_OS_BARE && !CONFIG_XTASK_PREEMPT`) already elides VFS locks automatically; enabling `DEV_LC_NONE` on top saves an extra 12 B per device plus 550 B of `dev_lifecycle.o` text.

---

## 9. `mini-os` Kernel UP & SMP Footprint Baseline

> With SMP multi-core scheduling (per-core ready queues/wheels, IPI, striped locks), per-core lock-free workqueues, object ACL whitelists with hardware MPU sandboxing, the O(1) 23-bin segregated allocator, and O(popcount) event `bit_refs[32]` tracking, earlier single-core minimal-kernel numbers (`6.9 KB / 634 B`) no longer represent the full configuration space.
> Measured below with `arm-none-eabi-gcc 16.2.0` (`-std=c11 -Os -ffunction-sections -fdata-sections --specs=nano.specs -nostartfiles`, `-Wl,--gc-sections`); the kernel heap still lives in its own linker region (`0 B` in `.bss`; full per-module & `sizeof` tables in [mini-os.md](../../lib/mini-os/docs/mini-os.md) §9):

| Build Profile | `libmini-os.a` Archive (`text / data / bss`) | Full Active FW (`text / data / bss`) | Flash / Static RAM | Scaling / Cost Notes |
| :--- | :--- | :--- | :--- | :--- |
| `M0 UP` Minimal (`TICK_WHEEL_OPT=0`, core only) | `12199 / 8 / 958` | `6964 / 8 / 960` | `6,972 B / 968 B` | 23-bin `s_system_memory` uses `264 B` (`+180 B`) |
| `M0 UP` Default Core (`TICK_WHEEL_OPT=1`, core only) | `12987 / 8 / 1086` | `7676 / 8 / 1088` | `7,684 B / 1,096 B` | Includes 31-slot prime time wheel cache |
| `M3 UP` Full (`MPU=0`, Timer/Event/IPC/WQ) | `31811 / 32 / 2641` | `21240 / 32 / 2668` | `21,272 B / 2,700 B` | Soft-timer service thread/wheel adds `1,409 B` `.bss` |
| `M4F UP` Full + `MPU` | `36605 / 40 / 2794` | `25668 / 40 / 2824` | `25,708 B / 2,864 B` | Hardware MPU + `.mini_os_syscalls` gate adds `~4.4 KB` Flash |
| `M7 UP` Minimal Core (optional modules off) | `12681 / 12 / 1086` | `7544 / 12 / 1088` | `7,556 B / 1,100 B` | Matches M0 RAM floor + M7 Cache/FPU port |
| `M7 UP` Full + `MPU` | `37011 / 40 / 2794` | `26080 / 40 / 2824` | `26,120 B / 2,864 B` | QEMU kernel verification config |
| `M7 SMP` 2-Core Minimal (optional modules off) | `16747 / 12 / 2186` | `10676 / 12 / 2104` | `10,688 B / 2,116 B` | **`+3,132 B Flash / +1,016 B RAM`** vs `M7 UP` Minimal |
| `M7 SMP` 2-Core Full + `MPU` (coherent) | `42799 / 40 / 4119` | `30576 / 40 / 4128` | `30,616 B / 4,168 B` | **`+4,496 B Flash / +1,304 B RAM`** vs `M7 UP` Full |
| `M7 SMP` 4-Core Full + `MPU` (coherent) | `42759 / 40 / 5913` | `30508 / 40 / 5912` | `30,548 B / 5,952 B` | 2→4 cores adds **`+1,784 B RAM`** (`~892 B/core`), `0 B` Flash |
| `M7 SMP` 4-Core Full + `MPU` (`SMP_CACHE_COHERENT=0`) | `43047 / 40 / 5913` | `30728 / 40 / 5912` | `30,768 B / 5,952 B` | Explicit cross-core M7 D-Cache ops add `+220 B` Flash / `0 B` RAM |

- **Allocator & per-core scaling**: `mini_os_memory_t` (`s_system_memory`, shared by `OS_BARE_MINI_OS_MEM`) takes `264 B` UP / `280 B` SMP in `.bss`; each SMP core adds `~892 B` `.bss` (`688 B` `g_cpu_sched[c]` + `172 B` `s_wq[c]` + IPI/spinlock slots).
- **Instance sizes (`sizeof`)**: `mini_os_thread_t` is `156 B` (UP Min) / `172 B` (SMP Min) up to `368 B` (UP Full+MPU) / `380 B` (SMP Full+MPU); `mini_os_event_t` is `96 B` (`bit_refs[32]` adds `+64 B`); `mini_os_mutex_t` / `mini_os_semaphore_t` range from `64 / 48 B` (defaults) to `100 / 64 B` (when `FIND_BY_NAME`, `PERMISSION`, and `MPU` are all enabled — reflected in `core/include/mini_backend.h`).
