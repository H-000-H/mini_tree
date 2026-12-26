# OS Backend Switching Notes

> Behavioral differences you must re-check when switching between mini-os / FreeRTOS / RT-Thread / bare-metal (NULL).

| Item | Description |
| :--- | :--- |
| **Audience** | People editing `.config` or maintaining multiple backends |
| **Prereq.** | [getting_started.md](getting_started.md) |
| **Related** | [faq.md](faq.md) · [architecture.md](architecture.md) |

---

## Table of Contents

1. [Backend Comparison](#1-backend-comparison)
2. [Switching Steps](#2-switching-steps)
3. [Priority and Scheduling](#3-priority-and-scheduling)
4. [Synchronization and ISR](#4-synchronization-and-isr)
5. [Startup Differences](#5-startup-differences)
6. [Capacity and Memory](#6-capacity-and-memory)
7. [Checklist](#7-checklist)

---

## 1. Backend Comparison

| Macro | Implementation | Link deps | Task model |
| :--- | :--- | :--- | :--- |
| Backend / registration | Implementation | Link dependency | Task model |
| :--- | :--- | :--- | :--- |
| Bare-metal (no RTOS registered) | `core/src/mini_backend_bare.c` | `time_slice/task` (`xtask_coop.c` or `xtask_preempt.c`, picked by the Kconfig bare-metal scheduler choice) | None / cooperative (default `XTASK_COOP`) / N+1 preemptive |
| `LIB mini-os <path>` | `core/src/mini_backend_mini_os.c` | `lib/mini-os` submodule or external path | Preemptive (32-level ready bitmap, O(1)) |
| `LIB freertos <path>` | `core/src/mini_backend_freertos.c` | external FreeRTOS-Kernel | Preemptive |
| `LIB rt-thread <path>` / `LIB rt-nano <path>` | `core/src/mini_backend_rtthread.c` | external RT-Thread or RT-Thread Nano | Preemptive |

The bare-metal backend (`CONFIG_OS_BARE`) picks one scheduler from the "bare-metal scheduler" choice in `Kconfig.mini_tree` (`XTASK_NONE` / `XTASK_COOP` / `XTASK_PREEMPT`); CMake injects `MINI_TREE_XTASK_*` macros to decide whether `xtask_coop.c` or `xtask_preempt.c` is compiled, with `#ifdef` as a second gate:
- **No scheduler** (`XTASK_NONE`) — nothing is compiled in; write your own `while(1)` loop. `CONFIG_XTASK_PREEMPT` is auto-disabled by Kconfig, and the core/system layer cannot link against xtask interfaces — the firmware degrades to a bare closure.
- **Cooperative** (default, `XTASK_COOP`) — `time_slice/task/xtask_coop.c`, round-robin time slices, non-preemptive.
- **Preemptive** (`XTASK_PREEMPT`) — `time_slice/task/xtask_preempt.c`, N+1 linked-list multi-priority (grouped priority + CLZ lookup; delayable / sleepable / preemptible; precise WFI to the earliest deadline when idle); **finished & compilable.**

`core/include/mini_backend.h` is an **internal portability layer**, not a public API: it only lets in-tree code (board / VFS / bus / core / system / net) be dispatched at compile time across the four backends. Application code should use the backend's native interface instead (xtask / mini-os / FreeRTOS / RT-Thread) — it is semantically complete and does not get flattened by a thin abstraction.

Current `lib/` state: only the **mini-os** and **mini-ota** git submodules remain. FreeRTOS, RT-Thread (including Nano) and every third-party library are registered by the board with `mini_tree_register(LIB <name> <local-path>)`; mini-tree does not bundle or fetch them.

---

## 2. Switching Steps

1. Register the target RTOS in the top-level `mini_tree_register(LIB ...)` call (`freertos` / `rt-thread` / `rt-nano` / `mini-os`); remove all registrations to return to bare-metal.
2. Re-run `genconfig.py` / re-run CMake.
3. **Full rebuild** (don't mix in a stale `config.h`).
4. Re-check priorities, startup, stacks, and ISRs per the sections below.
5. Exercise the critical peripherals and safety paths.

---

## 3. Priority and Scheduling

| Backend | Numeric semantics |
| :--- | :--- |
| FreeRTOS | **Higher** number = higher priority |
| RT-Thread | **Lower** number = higher priority |
| mini-os | **Lower** number = higher priority (same as RT-Thread, opposite of FreeRTOS) |
| NULL (cooperative, `XTASK_COOP`) | C API ignores priority arguments |
| NULL (preemptive, `XTASK_PREEMPT`) | N+1 linked-list multi-priority; higher number = higher priority |

Bare-metal task creation is controlled by `CONFIG_XTASK_PREEMPT` (part of the bare-metal scheduler choice, depends on `!XTASK_NONE`; the choice defaults to `XTASK_COOP`):
- **On (unified path)**: the C++ overload `mini_task_create` in `mini_backend.h`.
  - Cooperative: `period` is the task period in ms (bare metal has no priority concept — the argument is **reinterpreted** as period).
  - Preemptive: the same overload gains a `priority` parameter (higher = more urgent); `stack_size` is reused as the period on bare metal.
- **Off (raw xtask, or forced under `XTASK_NONE`)**: the wrapper is not compiled; call `xscheduler_task_create` / `x_scheduler_poll` directly.
- The bare-metal C API `mini_task_create` / `mini_task_create_handle` always returns `MINI_ERR_NOTSUPP`.

> **When `XTASK_PREEMPT=y`**: the C++ overload is still provided but switches to the `priority` branch (the cooperative/preemptive branches are split by `CONFIG_XTASK_PREEMPT` inside `（C++ 封装已移除）` — no caller change needed). You may also use `XTASK_NONE` and write a raw `while` loop.

The same business constants **must** be re-mapped when switching backends, or you get "high-priority starvation" or inverted priorities.

---

## 4. Synchronization and ISR

- Only use APIs in `mini_backend.h` marked ISR-safe (if any); when in doubt, assume mutexes are **not** safe in ISRs.
- mini-os spinlocks are unified under `inc/critical.h` / `inc/spinlock.h` and switch automatically with `CONFIG_MINI_OS_SMP` (reentrant IRQ masking on single-core; local IRQ mask + recursive atomic CAS lock under SMP); bare-metal AMP shared data still uses `MINI_ATOMIC_*`.
- **Never rely on thread priorities, non-preemptive equal-priority scheduling, or raw local IRQ masking as mutual exclusion under SMP ("priority mutual exclusion")**: on multi-core systems threads of any priority execute simultaneously and `MINI_OS_TIME_SLICE` defaults on under SMP, making priority-based exclusion fundamentally wrong. Always use explicit synchronization APIs (`mini_mutex_*`, `mini_sem_*`, `mini_os_spinlock_*`, `MINI_OS_ENTER_CRITICAL[_STRICT]()`, or `MINI_ATOMIC_*`). Unmodified legacy single-core (UP) code that depends on single-core priority serialization can remain intact only by pinning that collaborating thread group to one core via `mini_os_thread_create_affinity[_static]` / `mini_os_thread_set_affinity` and disabling time-slicing via `mini_os_thread_set_timeslice(thread, 0)`.
- Business code must not `#include` `semphr.h` / `rthw.h` directly.
- Switching to the mini-os backend needs the same board-wiring care: `SysTick_Handler` forwards to `mini_os_systick_handler()`, `PendSV_Handler` to `pendsv_handler()` (lowercase, symbol in port.S), and the linker script must include `lib/mini-os/mini-os-heap.ld`.

---

## 5. Startup Differences

| Backend | After `mini_tree_start` |
| :--- | :--- |
| NULL | `for(;;) mini_tree_system_loop();` |
| FreeRTOS | `vTaskStartScheduler();` |
| RT-Thread | `rt_system_scheduler_start();` |
| mini-os | `mini_os_schedule_start();` (inside `mini_scheduler_start`, the kernel is lazily booted first: `schedule_init` + idle thread + SysTick, then the scheduler starts) |

Don't link or call RTOS scheduler entry points under a NULL configuration.

---

## 6. Capacity and Memory

- **Bare-metal queue pool (OS_BARE only)**: `CONFIG_OS_BARE_MAX_QUEUES` is the **base queue count** (default 0, no RAM); enabling `CONFIG_EVENT_BUS` **auto-adds 1** (EventBus needs a queue). Manual `mini_queue_create` → set the base in Kconfig. Per-queue buffer `CONFIG_OS_BARE_QUEUE_BUF_SZ` (2048 B).
- `CONFIG_OS_MUTEX_POOL_SIZE` must cover `DEV_ID_COUNT` (device locks) plus business locks.
- **RTOS heaps are Kconfig-gated**: FreeRTOS dynamic heap `CONFIG_FREERTOS_HEAP_SIZE` (8 KB), RT-Thread static heap `CONFIG_RTT_HEAP_SIZE` (32 KB); mini-os uses an O(1) 23-bin segregated allocator with boundary-tag coalescing whose heap comes from a linker region (`__mini_os_heap_start`/`__mini_os_heap_end`, no Kconfig heap size, **does not count into bss** — only the `s_system_memory` descriptor uses `264 B` UP / `280 B` SMP; resize via the linker script).
- **mini-os UP vs SMP footprint scaling**: minimal single-core builds need `~7.0–7.7 KB Flash / 1.0–1.1 KB Static RAM` (`~26.1 KB / 2.9 KB` Full + MPU); enabling `CONFIG_MINI_OS_SMP=y` (2 cores) adds `~3.1–4.5 KB Flash / ~1.0–1.3 KB Static RAM`, and each additional core adds `~892 B` Static RAM (see [mini-os.md](../../lib/mini-os/docs/mini-os.md) §9 and [memory_footprint.md](memory_footprint.md)).
- Task stack size varies with backend stack overhead; re-measure headroom after switching.

---

## 7. Checklist

- [ ] `.config` and the generated `config.h` agree
- [ ] The registered RTOS matches the linked kernel target (no registration means bare-metal)
- [ ] No two 后端 `.c` files compiled at once
- [ ] Under bare-metal, the "bare-metal scheduler" choice matches expectations (`XTASK_NONE` / `XTASK_COOP` / `XTASK_PREEMPT`; `xtask_coop.c` and `xtask_preempt.c` are mutually exclusive)
- [ ] Priority table re-mapped for the backend (NULL preemptive: higher number = higher priority)
- [ ] Bare-metal task-creation path is as intended (`CONFIG_XTASK_PREEMPT`: unified C++ overload or raw xtask; forced off under `XTASK_NONE`; preemptive overload has the `priority` branch)
- [ ] Startup path matches the backend
- [ ] Log backend (PRINTF/ESP) still behaves as expected

---

## Related Docs

- [getting_started.md](getting_started.md) · [service_spec.md](service_spec.md)
- [mini-os.md](../../lib/mini-os/docs/mini-os.md) (mini-os kernel deep-dive) · [memory_footprint.md](memory_footprint.md) (four-backend memory benchmark)
- [design_decisions.md](design_decisions.md)
