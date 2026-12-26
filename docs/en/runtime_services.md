# Runtime Services

> The normal boot sequence is `mini_tree_init()` → create objects → `mini_tree_start_with_schedule()`. This page covers the capabilities available after boot: EventBus, interrupt bottom halves, the system layer, and optional watchdog / safe-state modules.
> Layer overview: [architecture.md](architecture.md).

| Item | Content |
| :--- | :--- |
| **Audience** | Application task and driver bottom-half authors |
| **Prerequisites** | [getting_started.md §6 boot sequence](getting_started.md#6-点火时序) · [service_spec.md](service_spec.md) |
| **Related** | [fast_path.md](fast_path.md) · [memory_footprint.md](memory_footprint.md) |

---

## 1. Optional modules and defaults

The default configuration is **minimal**: the core (device model / VFS / BUS / HAL) is always compiled; everything else is opt-in.

| Module | Kconfig | Default | Effect when off |
| :--- | :--- | :---: | :--- |
| System layer | `SYSTEM` | **y** | `system/` not compiled; WDT / EventBus unavailable |
| EventBus | `EVENT_BUS` | **n** | `core/src/event_bus.c` not compiled; no `EVENT_SYS_*` broadcasts |
| Bottom-half work queue | `BH_WORK_QUEUE` | **n** | `bh/work_queue.c` not compiled; main loop does not poll |
| Boot watchdog | `SYSTEM_WDT` | **n** | Framework does not start / feed IWDG |
| Safe shutdown | `SAFETY_SHUTDOWN` | **n** | `system/src/safe_state.c` not compiled |
| USB | `USB` | **n** | USB HAL / VFS not compiled |
| OTA | `MINI_OTA` | **n** | `lib/mini-ota` not linked |
| Command parser | `SYS_CMD` | **n** | `lib/sys_cmd` not linked |
| lwIP | `LWIP` | **n** | `net/` not linked |

---

## 2. EventBus

Header: `core/include/event_bus.h`. Switch `CONFIG_EVENT_BUS` (default n, depends on `SYSTEM`).

### 2.1 Event IDs

| Range | Macro | Notes |
| :--- | :--- | :--- |
| Framework | `EVENT_SYS_BOOT` / `READY` / `FAULT` / `DEVICE_REMOVED` | Framework semantics; do not reuse |
| User | from `EVENT_USER_BASE` (`0x1000`) | `EVENT_USER_BASE + n` |

The framework only transports ID + `uintptr_t arg`; it does not interpret the payload.

### 2.2 API

| API | Notes |
| :--- | :--- |
| `event_bus_init()` | Called from `mini_tree_pre_os_init()` |
| `event_bus_subscribe(id_min, id_max, cb, user)` | Range subscription, returns `mt_err_t` |
| `event_bus_post(id, arg)` / `event_bus_post_from_isr(id, arg, *woken)` | Task / ISR posting |
| `event_bus_start()` / `event_bus_stop()` | Run control |
| `event_bus_start_poll()` / `event_bus_poll()` | Polling entry for bare metal without a scheduler |
| `event_bus_seal()` | Seal; further subscriptions are rejected |
| `event_bus_dropped_count()` | Dropped-event counter |

Notes:

1. Subscribe after `mini_tree_init()` returns and before `mini_tree_start*()` seals the table.
2. In an ISR, use only `post_from_isr()` and keep callbacks short ([fast_path.md](fast_path.md)).
3. If `arg` is a pointer, its lifetime must outlive the callback (static / pooled, never a stack pointer).

---

## 3. Interrupt bottom halves (BH work queue)

Header: `bh/work_queue.h`. Switch `CONFIG_BH_WORK_QUEUE` (default n).

```text
HW IRQ
  → platform ISR (keep short)
  → bh_work_queue_submit(handle) on a statically bound node
  → RTOS: bottom-half thread wakes / bare metal: main loop calls bh_work_queue_poll()
  → callback fn(arg) (device_ioctl / EventBus / protocol)
```

This is a static-node + priority-bitmap + FIFO implementation; under `CONFIG_OS_MINI_OS`, enabling `CONFIG_BH_WORK_QUEUE` automatically selects `MINI_OS_WORKQUEUE` and `bh/work_queue.h` forwards inline to the `mini-os` kernel per-core lock-free MPSC workqueue (`src/workqueue.c`, while `bh/work_queue.c` is omitted from compilation).

| API | Notes |
| :--- | :--- |
| `bh_work_queue_init()` | Initialize the node pool |
| `bh_work_queue_start()` | Start the worker (xtask on bare metal) |
| `bh_work_queue_bind(node, fn, arg, prio)` | Bind a static node into a handle |
| `bh_work_queue_submit(handle)` | Submit work, returns `mt_err_t` |
| `bh_work_queue_poll()` | Bare-metal stepping (already called by `mini_tree_system_loop()`) |
| `bh_work_queue_inited()` / `bh_work_queue_in_isr()` | State queries |

Build gate: `CONFIG_BH_WORK_QUEUE` must be on, and the combination “bare metal + `CONFIG_XTASK_NONE`” must be absent — with neither a scheduler nor a main loop there is nothing to drive the queue, so it is trimmed out.

No `printf`, long-held locks or unbounded work in an ISR.

---

## 4. System layer and boot API

Header: `system/include/system_init.h`. `system/` is pure C.

| API | Purpose |
| :--- | :--- |
| `mini_tree_init()` | Phase 1 + 2: disable IRQ → device tree → EventBus → probe → framework tasks; EventBus is still subscribable on return |
| `mini_tree_start_with_schedule()` | Seal + enable IRQ, then start the scheduler / bare-metal loop (normally does not return) |
| `mini_tree_start()` | Seal + enable IRQ and return; scheduling or `while(1)` is the caller's job |
| `mini_tree_pre_os_init()` / `mini_tree_start_tasks()` | Low-level primitives behind the two steps above |
| `mini_tree_system_loop()` | One bare-metal loop step: watchdog feed / bottom-half poll / EventBus / USB / xtask |
| `mini_task_create_handle()` | Unified task creation in `core/include/mini_backend.h` |

The command parser lives in `lib/sys_cmd`, gated by `CONFIG_SYS_CMD` (default n); the main body remains pure C.

---

## 5. Optional safety modules

| Module | Implementation | Kconfig | Default | Notes |
| :--- | :--- | :--- | :---: | :--- |
| Boot IWDG | `hal/iwdg` | `SYSTEM_WDT` | n | Framework starts / feeds during boot; application watchdogs use `vfs-iwdg` / `vfs-wwdg` |
| Safe shutdown | `system/src/safe_state.c` + `hal_platform_safety` | `SAFETY_SHUTDOWN` | n | `enter_safe_state(reason)` freezes scheduler, disables IRQ, locks hardware; NMI uses `safe_state_nmi_emergency_stamp()` |
| Cross-core emergency stop | `hal/amp` | `CPU_CORES > 1` | — | Dual-core AMP must stop output on all cores |

`enter_safe_state()` never returns and **requires a `reason` string**. It cannot be called from NMI (task context required) — use the emergency stamp instead.

---

## 6. Buffers

| Component | Path | Notes |
| :--- | :--- | :--- |
| SPSC FIFO / double buffer / ring | `algorithm/buffer/` | `fifo_spsc`, `double_buffer_spsc`, etc. |

`BUFF_SPSC_CACHE_ALIGN` defaults to 0 (natural alignment); use `-DBUFF_SPSC_CACHE_ALIGN=64` for multi-core false-sharing cases. Whether a component is ISR-safe is documented in its header.

---

## Related

- [architecture.md](architecture.md) · [getting_started.md](getting_started.md) · [fast_path.md](fast_path.md)
- [memory_footprint.md](memory_footprint.md) · [amp.md](amp.md)
