# Memory and Flash Footprint

> Static footprint (`arm-none-eabi-size` / ELF sections) and default trim list.
> Rewritten for the current code: struct layout optimization, Kconfig default-off
> policy, and on-demand lock pool / device-lock allocation.

| Item | Content |
| :--- | :--- |
| **Audience** | Size/RAM cost estimation and firmware trimming |
| **Related** | [getting_started.md](getting_started.md) · [design_decisions.md](design_decisions.md) · [net.md](net.md) |

---

## 1. Sections and Accounting

| Section | Notes |
| :--- | :--- |
| `text` / `rodata` | Code and read-only data (Flash) |
| `data` | Initialized globals (Flash image + RAM) |
| `bss` | Zero-initialized globals (RAM only) |
| `*.noinit` | RAM not cleared at startup (watchdog/RTC) |
| `.log_*` | Log registry (removed when logging is off) |

- **Static RAM = `data` + `bss`**; static heaps count in `bss` (§4).
- Numbers come from `arm-none-eabi-size` / `nm -S` / `pahole`; compare **relative differences**, not absolute bytes across toolchains.

---

## 2. Default Trim (Kconfig Defaults)

All options live in `Kconfig.mini_tree` (`Kconfig.non_esp` / `Kconfig.projbuild` are entry points only; `Kconfig.local` was removed).

| Option | Default | Notes |
| :--- | :--- | :--- |
| `CONFIG_SYSTEM` | `y` | Core system runtime |
| `CONFIG_SYSTEM_WDT` / `CONFIG_SAFETY_SHUTDOWN` | `n` | Enable as needed |
| `CONFIG_EVENT_BUS` / `CONFIG_BH_WORK_QUEUE` / `CONFIG_SYS_CMD` | `n` | Only compiled with explicit `=y` (including ESP-IDF path) |
| `CONFIG_USB` | `n` | USB Device subsystem; `USB_TINYUSB` defaults to `y` when enabled |
| `CONFIG_USB_CDC` / `USB_HID` / `USB_NET` / `USB_MSC` / `USB_VENDOR` | `n` | Opt-in; enabling CDC/HID no longer pulls ECM/RNDIS or NIC nodes |
| `CONFIG_LWIP` | `n` | lwIP master switch |
| `LWIP_NETCONN` / `LWIP_SOCKET` | `n` | Socket/Netconn APIs off by default |
| `LWIP_DHCP` / `LWIP_DNS` / `IP_FRAG` / `IP_REASSEMBLY` / `LWIP_NETIF_*_CALLBACK` | `n` | Optional features off; only TCP/UDP/ARP/IPv4/ICMP/checksums stay on with `LWIP=y` |
| `LWIP_ALTCP*` / `NET_HTTP_USE_COREHTTP` / `NET_MQTTS_USE_COREMQTT` | `n` | Extended net modules (TLS/HTTP/HTTPS/MQTTS/Broker) off, all inside `if LWIP` in `Kconfig.mini_tree` |
| `CONFIG_OS_MUTEX_POOL_SIZE` / `CONFIG_OS_SEM_POOL_SIZE` | `0` | Pool emitted only when non-zero; `LWIP && !SYS` (NO_SYS=0) defaults to `8` / `4` |
| Device runtime locks `device_lock_storage` | DTS-driven | Only nodes that are enabled, non-`direct` and bound to a real driver get a slot (`BOARD_DEV_LOCK_COUNT`); created on driver probe success via `device_lock_bind()` |
| `CONFIG_BUILD_DISASM` | `y` | Post-build disassembly |

### 2.1 Lock/Semaphore Static Storage Size (per backend object size)

| Backend | `MINI_MUTEX_STORAGE_SIZE` | `MINI_SEM_STORAGE_SIZE` | Measured object size |
| :--- | :---: | :---: | :--- |
| bare (single core) | 12 B | 16 B (no sem) | `mini_mutex` 12 B (16 B when `CPU_CORES>1`) |
| mini-os | 64 B | 48 B | `mini_mutex` 64 B / `mini_sem` 48 B |
| RT-Thread | 56 B | 44 B | `mini_mutex` 56 B / `mini_sem` 44 B |
| FreeRTOS | 80 B | 76 B | `mini_mutex` 80 B / `mini_sem` 76 B (`StaticSemaphore_t` = 72 B on IDF and vanilla) |

> Every backend has `_Static_assert(sizeof(...) <= MINI_*_STORAGE_SIZE)`. If a FreeRTOS config enables queue sets / trace facility that grows `StaticSemaphore_t`, override the sizes with `-D`.

---

## 3. Struct Layout Optimizations (Applied)

Rules: **large aligned arrays first / scalars fill alignment gaps / drop meaningless forced cache-line alignment**.

| Struct | Before | After | Saved | Notes |
| :--- | ---: | ---: | ---: | :--- |
| `struct fifo_spsc` | 192 B | **12 B** | 180 B/handle | 32/64-byte forced alignment on `buf`/`w_ptr`/`r_ptr` left 100+ B holes; now natural alignment |
| `struct fifo_uni_spsc` | 192 B | **16 B** | 176 B/handle | Same (UART RX, TCP/TLS FIFOs, USB NIC queues) |
| `struct double_buffer_spsc` / `dual_buffer_spsc` | 192 / 320 B | 16 / 24 B (32-bit) | ~176 / ~296 B | Same forced-alignment holes |
| `struct hal_uart_bus_host` | 2496 B | **2252 B** | 244 B/instance | Removed FIFO holes + 64 B struct tail alignment; `rx_buf[2048]` remains (`-DHAL_UART_RX_RING_SIZE=` to shrink) |
| `struct uart_bus_host` | 2560 B | **2272 B** | 288 B/instance | Bus container wrapping the above |
| `struct hal_adc_private_cfg` | 1792 B | **1568 B** | 224 B/instance | Moved `bool` out of the lead slot, eliminating 31 B head hole + FIFO holes |
| `struct vfs_dac_priv` | 1536 B | **1248 B** | 288 B/instance | Scalars moved before 32 B-aligned DMA array to remove tail padding + FIFO holes |
| `struct vfs_usb_client` (FreeRTOS) | 460 B | **384 B** | 76 B/client | 4 embedded lock/sem buffers 96→80/76 B + field hole packing |
| `device_lock_storage` (21 slots) | 336 / 1344 / 1344 / 2016 B | **252 / 1344 / 1176 / 1680 B** | 84 / 0 / 168 / 336 B | Follows `MINI_*_STORAGE_SIZE` (bare / mini-os / RT-Thread / FreeRTOS) |
| `struct event_bus` (when enabled) | 708 B | **~652 B** | ~56 B | 3 embedded lock/sem storages shrink |
| `struct wq_ctrl` (when enabled) | 208 B | **188 B** | 20 B | Embedded `sem_storage` shrinks |
| bare `struct mini_queue` | 2304 B | **2080 B** | 224 B/queue | `buf[2048]` first, FIFO handle last; pool alignment 64→32 |

> `BUFF_SPSC_CACHE_ALIGN` defaults to `0`; multi-core platforms needing `w_ptr`/`r_ptr` on separate cache lines can compile with `-DBUFF_SPSC_CACHE_ALIGN=64` to restore the 192 B layout.
> `struct device` (44 B) has a 3-byte mid-struct hole but size stays a multiple of 4; total size cannot shrink and is left unchanged.

---

## 4. Why Test Firmware BSS Still Looks Large

**Test firmware is not the library default footprint.** `test/board/config/*.config` explicitly enables USB, EventBus, bottom-half and lwIP to cover all 9 backends and cases, and includes large test-fixture buffers. Most of `test/build/fw-*` BSS is test harness and static heaps.

FreeRTOS test firmware (latest full build, before struct layout optimization), `bss+data = 86,232 B`:

| Part | Size | Share | Examples |
| :--- | ---: | ---: | :--- |
| FreeRTOS static heap | 32,768 B | 38.0% | `ucHeap` |
| Test fixtures / case statics | 36,694 B | 42.6% | `tx_bufs`/`rx_bufs` 6 KB each, 4× ~2.5 KB UART hosts, `g_net_rx_frame`, ... |
| Core library + drivers | 5,174 B | 6.0% | `device_lock_storage`, `client_items`, `adc_dma_pool`, `dac_priv_pool`, `bus`, `s_wq` |
| libc / other | 11,596 B | 13.4% | newlib static state |

`net-mini_os` test firmware (103,697 B) has the same shape: `ram_heap` 32,787 B (31.7%) + `PBUF_POOL` 9,731 B (11.6%, test config `MEM_SIZE=32768` / `PBUF_POOL_SIZE=16`) + test harness 36 KB (34.8%).

**Real project static RAM (template bare config):**

1. `porting/template/board/config/bare.config` generates only **17** `CONFIG_*` macros — no lwIP/USB/EventBus/BH/lock pools/net extensions.
2. Unreferenced drivers/VFS are dropped by `--gc-sections`; device locks are created only after probe success.
3. Remaining fixed cost: `device` table (~44 B × nodes), `device_lock_storage` (~12–80 B × lock slots), a few system/log statics.
4. Driver pools scale with **DTS node counts** (`*_VFS_*_COUNT`); the 22-node test board enables every pool, production boards shrink automatically.
5. Two large buffer classes to watch:
   - `hal_uart_bus_host.rx_buf[HAL_UART_RX_RING_SIZE]` defaults to **2048 B per UART host**; override with `-DHAL_UART_RX_RING_SIZE=512` etc.
   - RTOS static heaps (`ucHeap` / `rtt_heap`, defaults 8 KB / 32 KB) — shrink them first if unused.
6. lwIP builds: `MEM_SIZE` (16 KB) and `PBUF_POOL_SIZE × PBUF_POOL_BUFSIZE` (16×592 B) dominate RAM; tune them and keep optional protocols/APIs off.

---

## 5. Quick Checklist

- `arm-none-eabi-size -A fw.elf` for totals; `arm-none-eabi-nm -S --size-sort fw.elf` for the biggest symbols;
- `pahole -H 1 fw.elf` on a `-g` build to find struct holes;
- Verify `.config` has no stale `CONFIG_EVENT_BUS=y` / `BH_WORK_QUEUE=y` / `USB_NET=y` / `LWIP_NETCONN=y`;
- If a new Kconfig default does not seem to apply, check whether the old `.config` still pins it with an explicit `=y` line.
