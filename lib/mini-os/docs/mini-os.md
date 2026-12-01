# mini-os Kernel (lib/mini-os)

> Minimal, freestanding Cortex-M RTOS kernel for `mini_tree` with no `libc` dependency and the smallest footprint among the four OS backends. This document covers its scheduler, time wheels, threads and synchronization primitives, memory allocator, port layer, Kconfig options, and `mini_tree` integration.

| Item | Details |
| :--- | :--- |
| **Audience** | Developers debugging kernel behavior, wiring boards, or trimming footprint |
| **Prerequisites** | [architecture.md](../../../docs/en/architecture.md) (layering), [backend_switching.md](../../../docs/en/backend_switching.md) (OS backends), [getting_started.md](../../../docs/en/getting_started.md) (dual-track Kconfig) |
| **Source** | `lib/mini-os/` (`src/` kernel · `inc/` headers · `arch/arm/cortex-m/port/` port layer) |
| **License** | Apache-2.0 (inspired by FreeRTOS, RT-Thread, Zephyr, and Linux) |

---

## Table of Contents

1. [Positioning and Feature Overview](#1-positioning-and-feature-overview)
2. [Scheduler](#2-scheduler)
3. [Threads and Synchronization Primitives](#3-threads-and-synchronization-primitives)
4. [Timers](#4-timers)
5. [Memory Management](#5-memory-management)
6. [Port Layer](#6-port-layer)
7. [Configuration System](#7-configuration-system)
8. [Integration with mini_tree](#8-integration-with-mini_tree)
9. [Measured Memory Footprint](#9-measured-memory-footprint)
10. [Standalone Build](#10-standalone-build)

---

## 1. Positioning and Feature Overview

`mini-os` is the in-tree minimal RTOS kernel, built around four design goals:

- **Minimal footprint**: lowest `text` and `bss` among all four OS backends (see [memory_footprint.md](../../../docs/en/memory_footprint.md) §4).
- **Freestanding**: zero `libc` dependency (uses only compiler-provided `<stddef.h>`), with an in-tree heap and slab allocator.
- **ARM Cortex-M target**: supports M0/M0+/M3/M4/M7 (`arch/risc-v/` is an unimplemented stub; Xtensa/ESP32 is unsupported).
- **GCC / Clang toolchains**: relies on GNU extensions such as `__attribute__((constructor))`; Keil ARMCC is not supported.

| Subsystem | Capabilities |
| :--- | :--- |
| Scheduling | 32-level priority preemption, O(1) ready bitmap, same-priority rotation, optional round-robin time slicing, and optional deadline scheduling (same-priority EDF and global `SCHED_DEADLINE` with CBS + GRUB reclaiming + miss reporting) |
| Thread | Dynamic and static creation/deletion, suspend/resume, dynamic priority change (with PI rollback), cleanup callback, idle hook, and optional detach/join |
| Sync | Counting/binary semaphores, optional recursive mutexes with chained priority and deadline inheritance, and optional 32-bit event groups |
| Communication | Fixed-size message queues (blocking send/receive and ISR variants) |
| Timer | Optional `HARD` (tick/ISR context) and `SOFT` (dedicated service thread) timers on a separate timer wheel |
| Memory | First-fit heap (splitting, adjacent coalescing, dual-magic double-free detection) plus optional slab allocator over linker-defined heap bounds |
| Critical sections | `PRIMASK` full masking or `BASEPRI` threshold (`MINI_OS_IRQ_MAX_SYSCALL_PRIORITY`) |
| Portability | Freestanding builtins for GCC/Clang with an ISO C11 `_Generic` IRQ-masked atomic fallback |

---

## 2. Scheduler

Core implementation: `lib/mini-os/src/schedule.c`.

### 2.1 Ready Bitmap and O(1) Selection

- **32 priority levels**, where **smaller numbers mean higher priority** (`0` = highest, `MINI_OS_PRIORITY - 1` = `31` = idle; RT-Thread style, opposite of FreeRTOS).
- Ready bitmap `g_priority` fits in a single 32-bit word; `mini_os_get_highest_priority()` selects the highest ready level in O(1) via CTZ (count trailing zeros).
- Each level owns a circular sentinel-headed doubly linked list `g_ready_running_list[MINI_OS_PRIORITY]`; equal-priority threads rotate past the sentinel.

### 2.2 Thread Time Wheel

Thread delays and synchronization timeouts share a power-of-two time wheel (`s_wheel[MINI_OS_TICK_WHEEL]`, default 32 slots):

- **Insertion**: `slot = (current + ticks) & MASK`, `round = (ticks - 1) >> CTZ(WHEEL)`.
- **Dual-node parking**: `mini_os_sync_wait_park()` links `wait_node` onto the sync object's wait list and `list_node` onto the time wheel; waking unlinks both to prevent double wake-ups.
- **SysTick order**: mask IRQs → expire thread wheel → decrement time slice (if `MINI_OS_TIME_SLICE`) → increment tick → advance timer wheel (if `MINI_OS_TIMER`) → call `mini_os_schedule_yield_isr()`. **The trailing `yield_isr()` call is mandatory**: expiring a wait only moves the thread to a ready list, and Cortex-M exception return does not reschedule unless PendSV is explicitly pended.

### 2.3 Exception Priorities and Context Switch

| Exception | Priority | Role |
| :--- | :--- | :--- |
| PendSV | `0xFF` (lowest) | Context switch (`port.S`, Thread mode on PSP, privileged) |
| SysTick | `0xFE` | Tick processing (thread wheel, time slice, timer wheel) |

- **ISR wake-ups never switch context inline**: `mini_os_schedule_yield_isr()` checks the ready state and pends PendSV (tail-chained on exception exit) only when preemption is needed. Every ISR wake path—including `mini_os_systick_handler()`, `timer.c`, and all `*_isr` APIs (`mini_yield_from_isr()`)—must call it explicitly.
- **PSP transition via `EXC_RETURN`**: `mini_os_schedule_start()` stays on MSP so the first PendSV stacks onto a valid MSP. Before returning, `pendsv_handler` sets `EXC_RETURN` bit 2 to return to Thread mode on PSP, letting hardware update `CONTROL.SPSEL` atomically without exposing the initial `PSP = 0` marker.

### 2.4 System Threads and Constructor Order

| Entity | Priority | Notes |
| :--- | :--- | :--- |
| Idle thread | `MINI_OS_PRIORITY - 1` (31) | Lowest priority (`0..31` valid); reaps detached corpses and checks the MSP stack sentinel |
| `SOFT` timer thread | `MINI_OS_PRIORITY - 2` (30) | One step above idle so priority-based lookups never land in the idle loop; spawned lazily |
| FPU enable | ctor `100` | `0..100` reserved for system init; enables CP10/CP11 before any FP instruction |
| CPUID probe | ctor `101` | Verifies Cortex-M part number before threads are created (§6.2) |
| Stack sentinel | ctor `102` | Plants magic word at `__mini_os_heap_end` (§6.3) |
| Idle thread init | ctor `105` | Initializes idle TCB and stack |
| Name registries | ctor `110–112` | Thread, semaphore, and mutex registries (`MINI_OS_FIND_BY_NAME`) |
| Timer module init | ctor `113` | Initializes software timer wheel (`MINI_OS_TIMER`) |

### 2.5 Deadline Scheduling (Optional)

Two independent switches—both `0` (off) by default—add deadline scheduling. When both are disabled, all `dl_*` fields, lists, and CBS arithmetic compile out completely:

| Switch | Capability | Default |
| :--- | :--- | :--- |
| `MINI_OS_THREAD_EDF` | Same-priority earliest-deadline-first ordering for ordinary threads | `0` |
| `MINI_OS_THREAD_DEADLINE` | Global `SCHED_DEADLINE` class (EDF + CBS + GRUB reclaiming + miss/throttle/finish tracking) | `0` |

**A. Same-Priority EDF (`MINI_OS_THREAD_EDF`)**

- `mini_os_thread_set_deadline(thread, deadline)` sets or clears (`deadline = 0`) a relative deadline in ticks (stored as an absolute tick) on an ordinary thread.
- The thread stays at its assigned priority level, queued ahead of non-EDF peers in earliest-deadline order.
- Same-priority rotation and time-slice preemption (`mini_os_tick_slice_decrement`) are skipped while an EDF/DL thread leads; no budget or admission control is applied.

**B. `SCHED_DEADLINE` Class (`MINI_OS_THREAD_DEADLINE`, Linux-like)**

- **Creation and admission**: `mini_os_deadline_thread_create(_static)(name, stack_size, deadline, period, runtime, entry, param)` (`dl_period` is a full `mini_os_tick_t`) requires **`0 < runtime <= deadline <= period`** (otherwise returning `MINI_OS_NULL`, or `MINI_OS_ERR_INVAL` from `set_bandwidth`) and enforces global bandwidth admission **`Σ runtime/period <= 95%`** (returning `MINI_OS_NULL` / `MINI_OS_ERR_BUSY` on overflow; released on exit or delete).
- **Scheduling class**: `SCHED_DEADLINE` sits above all 32 fixed priorities on a dedicated global EDF list (`s_dl_ready_list`) outside `g_priority`. DL tasks carry placeholder `priority = 0` (highest) solely so mutex priority inheritance can boost lower-priority lock holders. Job deadlines are fixed (`now + deadline` at creation, advancing by `dl_period` per period—never dynamically postponed).
- **CBS budget and GRUB reclaiming**: `runtime` is the per-period budget. When other DL tasks are blocked (non-contending), a running DL task consumes budget at rate `running_bw / this_bw` (`this_bw` = admitted sum, `running_bw` = contending sum) using a `1/2^20` fixed-point accumulator (`dl_budget_frac`). Exhausting the budget increments `dl_throttle_count`, unlinks the task from `s_dl_ready_list`, and parks it on the thread time wheel until its absolute deadline.
- **Non-deferrable deadlines, replenishment, and miss accounting**: Blocking time counts against the deadline—waking before the deadline keeps residual budget, while waking past it refreshes a new job. Because GRUB reclaiming can leave residual budget at the deadline, every period boundary unconditionally starts a new job (`deadline += period`, budget refilled via `mini_os_dl_replenish_due`). Each tick sweeps `s_dl_all_list` (every live DL task, `+8 B` per TCB, `O(N_dl)` per tick, independent of `MINI_OS_TIMER`): any task—runnable, throttled, or parked—that reaches its deadline without calling `mini_os_deadline_job_finish()` increments `dl_miss_count` (hence every throttle also implies a miss) and invokes the optional `mini_os_dl_miss_hook_set(hook, param)` callback in SysTick ISR context (must be short and non-blocking).
- **Explicit job completion**: A DL task **must** end each job with `mini_os_deadline_job_finish()` and **must never** pace periods with `mini_os_thread_delay_*()`. If called before the deadline, it increments `dl_finish_count`, runs the thread-context `mini_os_dl_finish_hook_set()` callback, and blocks on a per-task binary activation semaphore until the time wheel (or an early `give`) releases the next job at the period boundary; if called past the deadline, it records a miss instead.
- **Counters, bandwidth updates, and lifecycle**:
  - Per-thread counters are read via `mini_os_thread_get_dl_miss_count()`, `_get_dl_finish_count()`, and `_get_dl_throttle_count()`.
  - `mini_os_deadline_thread_set_bandwidth(thread, runtime, period)` is permitted only while `BLOCKED` or `SUSPENDED` (`0` keeps the existing field), re-validates the 95% cap with rollback on failure, and applies at the next job without altering the current deadline.
  - `mini_os_thread_delete(_static)` frees the activation semaphore and bandwidth share; `suspend` freezes remaining time to the deadline in `resume_time` and `resume` restores it.

---

## 3. Threads and Synchronization Primitives

### 3.1 Threads (`thread.c`)

- **Dynamic and static creation / teardown**: `mini_os_thread_create()` allocates the TCB and stack from the kernel heap; `mini_os_thread_create_static()` uses caller-provided storage. Both `mini_os_thread_delete()` and `mini_os_thread_delete_static()` force-release held mutexes (`kill_held`) and drop in-flight sync references (`mini_os_wait_ref_t`); `delete_static` validates the caller buffers, handles both live threads and terminated corpses, and zeros the caller-owned TCB and stack so the storage can be reused immediately.
- **Suspend and resume**: `mini_os_thread_suspend()` freezes the remaining ticks of a plain thread delay so `mini_os_thread_resume()` sleeps for the residual duration; suspending a thread blocked on a synchronization object cancels that wait instead.
- **Cleanup callback**: `mini_os_thread_set_cleanup()` registers a per-thread callback invoked inside `mini_os_thread_exit()` (both on normal entry return and explicit `exit`).
- **Optional detach / join (`MINI_OS_THREAD_DETACH`)**: off by default, every thread runs detached and the idle reaper reclaims terminated dynamic TCBs/stacks automatically. When enabled, `mini_os_thread_set_joinable()`, `mini_os_thread_join()`, and `mini_os_thread_detach()` manage corpse lifetime: a joinable state (or active `join`) pins the terminated TCB and `exit_retval` until collected or detached, after which the idle thread reaps it.

### 3.2 Semaphore (`semaphore.c`)

- Counting and binary semaphores share one implementation, with `mini_os_semaphore_give_isr()` for ISR signaling.
- Destroying a semaphore wakes parked takers with `MINI_OS_ERR_DEAD` (matching queues and event groups) so callers can distinguish object destruction from `MINI_OS_ERR_TIMEOUT`.

### 3.3 Mutex (`mutex.c`) — Priority and Deadline Inheritance

`mini-os` tracks inheritance per owner thread:

- **Priority inheritance**: locking records `base_priority` and links `mutex->hold_node` into the owner's `hold_list`; effective priority is `min(base_priority, highest waiter priority across held mutexes)`.
- **Deadline inheritance (`MINI_OS_THREAD_EDF` / `MINI_OS_THREAD_DEADLINE`)**: the owner tracks the earliest waiter deadline in `dl_deadline_inherit` without modifying its own `dl_deadline_time` (preserving CBS accounting), ordering at `min(dl_deadline_time, dl_deadline_inherit)`.
- **DL class promotion (`MINI_OS_THREAD_DEADLINE`)**: because `SCHED_DEADLINE` outranks all 32 fixed priorities, an ordinary owner with `dl_deadline_inherit != 0` is temporarily queued on `s_dl_ready_list` (`mini_os_dl_scheduled()`) without a CBS reservation (never throttled or replenished).
- **Chained propagation and rollback**: priority and deadline boosts walk `wait_mutex` pointers up to `MINI_OS_MUTEX_PI_CHAIN_MAX` hops (bounding wait cycles); `mini_os_thread_set_priority()` and `mini_os_thread_set_deadline()` recompute effective values against `hold_list`.
- **Structure and deletion**: embeds a binary semaphore with optional recursion (`is_recursive` + depth); `mini_os_mutex_delete()` wakes waiters as timeout-equivalent and clears their `wait_mutex` pointers.

### 3.4 Event Group (`event.c`, Optional)

- 32-bit event flags supporting `OR` and `WHOLE` (all-bits) waits with optional auto-clear.
- Controlled by `MINI_OS_EVENT` (off by default; when disabled, `src/event.c` is excluded from the build).

---

## 4. Timers

Implementation: `lib/mini-os/src/timer.c`. Timers run on an **independent timer wheel** (`s_timer_wheel`, no TCB dependency), decoupled from the thread wheel in §2.2:

| Type | Callback Context | Notes |
| :--- | :--- | :--- |
| `HARD` | Tick / ISR context | Must be brief and non-blocking (see [fast_path.md](../../../docs/en/fast_path.md)) |
| `SOFT` | Dedicated service thread | Expired timers queue onto `s_soft_pending` |

- **Service thread**: uses a static TCB and stack (`MINI_OS_TIMER_THREAD_STACK_SIZE`, default 512 B) at priority `MINI_OS_PRIORITY - 2`, spawned lazily on the first `SOFT` timer start after the scheduler is up.
- **Wheel-insertion and re-arm order**: if the target slot equals the slot currently being serviced, the timer inserts at the **head** with an adjusted round to avoid firing twice in the same tick; timers are re-armed (periodic) or disarmed (one-shot) **before** invoking the callback so self-stop/delete inside the callback is safe.

---

## 5. Memory Management

Implementation: `lib/mini-os/src/memory.c` and `inc/mem_heap.h`.

- **Heap allocator**: first-fit search with block splitting (when remainder ≥ header + 16 B), full-list adjacent free-block coalescing on `free`, incremental O(1) `free_size` tracking, and dual-magic corruption/double-free detection (`0xA5A5A5A5` allocated, `0x5A5A5A5A` free).
- **Linker-defined region**: `lib/mini-os/mini-os-heap.ld` defines `__mini_os_heap_start` and `__mini_os_heap_end` between `.bss` and the MSP stack, so **the heap does not inflate `.bss`** (unlike FreeRTOS `ucHeap` or RT-Thread `rtt_heap`).
- **Optional slab allocator**: size classes 16/32/64/128/256 B (plus 512 B with `MINI_OS_SLAB_LONG`) in 2 KiB pages, backed either by `1 / MINI_OS_SLAB_PROPORTION` of the heap (default `1/4`) or a dedicated static buffer (`MINI_OS_SLAB_STATIC`); larger allocations fall back to the free list.
- **Standalone bare-metal reuse & ISR safety**: `memory.c` has no scheduler dependency and can back bare-metal `mini_malloc`/`mini_calloc`/`mini_free` via `CONFIG_OS_BARE_MINI_OS_MEM`, initializing lazily on first allocation (`mini_os_heap_ensure_init()`). Allocations and frees guard the free list with `mini_os_irq_save/restore` and are ISR-safe once initialized—ensure the very first allocation (or an explicit `mini_os_heap_ensure_init()` call) runs in startup/thread context, never from an ISR.

---

## 6. Port Layer

Location: `lib/mini-os/arch/arm/cortex-m/port/` (`port.c` and `port.S`; `arch/risc-v/port/` is an unimplemented stub).

### 6.1 SVC Dispatch

- `g_svc_cb` and `g_svc_arg` are non-static globals read directly by `port.S` and configured via `mini_os_svc_set_callback()`.
- `mini_os_svc_get_num()` extracts the 8-bit immediate from the stacked PC (`[pc - 2] = 0xDF`, `[pc - 1] = imm8`).

### 6.2 Fail-Fast CPUID Probe

Constructor `101` reads `SCB->CPUID` (`0xE000ED00`) bits `[15:4]` and halts immediately if the core does not match `MINI_OS_ARCH`:

| Part Number | Core |
| :--- | :--- |
| `0xC20` / `0xC60` | Cortex-M0 / M0+ (accepted together as ARMv6-M) |
| `0xC23` | Cortex-M3 |
| `0xC24` | Cortex-M4 |
| `0xC27` | Cortex-M7 |

### 6.3 FPU and MSP Stack Sentinel

- **FPU enable** (`MINI_OS_USE_FPU` on M4F/M7): constructor `100` enables full access to CP10/CP11 (`CPACR` + `dsb`/`isb`), and PendSV lazily saves/restores `s16–s31`.
- **MSP stack sentinel** (`MINI_OS_STACK_OVERFLOW_CHECK`, default off): constructor `102` writes `0x060815` at `__mini_os_heap_end`; the idle loop verifies it each pass and halts on corruption.

### 6.4 Critical Sections

Compile-time choice between `PRIMASK` (masks all maskable IRQs) and `BASEPRI` (M3/M4/M7; masks IRQs with NVIC priority ≥ `MINI_OS_IRQ_MAX_SYSCALL_PRIORITY`). Kernel and backend slot-pool critical sections use nestable `mini_os_irq_save/restore`.

---

## 7. Configuration System

All options resolve through the three-tier chain in `inc/mini_config.h`:

1. `CONFIG_<NAME>` — Kconfig output (`config.h`)
2. `MINI_OS_<NAME>` — external `-D` or parent-project definition
3. Built-in default

> Feature switches are always defined as `1` or `0`; test them with `#if`, never `#ifdef`.

### Kconfig Options (`Kconfig.mini_tree`, `depends on OS_MINI_OS`)

| Option | Type / Default | Notes |
| :--- | :--- | :--- |
| `MINI_OS_PRIORITY` | `int` / `32` | Priority count (multiple of 8, max 32; smaller = higher) |
| `MINI_OS_DEFAULT_SYSTICK` | `int` / `1000` | Tick rate in Hz |
| `MINI_OS_CPU_CLOCK_HZ` | `int` / `72000000` | CPU clock in Hz for SysTick reload calculation |
| `MINI_OS_TICK_WHEEL` | `int` / `32` | Thread time-wheel slots (power of two) |
| `MINI_OS_THREAD_MIN_STACK_SIZE` | `int` / `256` | Minimum thread stack size in bytes |
| `MINI_OS_DEFAULT_IDLE_STACK_SIZE` | `int` / `256` | Idle thread stack size in bytes |
| `MINI_OS_TIMER` | `bool` / `n` | Software timer module (`src/timer.c` and SysTick hook omitted when `n`) |
| `MINI_OS_TIMER_THREAD_STACK_SIZE` | `int` / `512` | `SOFT` timer thread stack (≥ min stack, 8-byte aligned; depends on `MINI_OS_TIMER`) |
| `MINI_OS_TIME_SLICE` | `bool` / `n` | Same-priority round-robin time slicing |
| `MINI_OS_EVENT` | `bool` / `n` | 32-bit event groups (`src/event.c` omitted when `n`) |
| `MINI_OS_THREAD_DETACH` | `bool` / `n` | Thread `detach`/`join` support (adds corpse fields to TCB) |
| `MINI_OS_THREAD_EDF` | `bool` / `n` | Same-priority EDF ordering (§2.5 A) |
| `MINI_OS_THREAD_DEADLINE` | `bool` / `n` | Global `SCHED_DEADLINE` class (§2.5 B) |
| `MINI_OS_FIND_BY_NAME` | `bool` / `n` | Name registries for threads, semaphores, and mutexes |
| `MINI_OS_LONG_TIME` | `bool` / `n` | 64-bit tick counter |
| `MINI_OS_STACK_OVERFLOW_CHECK` | `bool` / `n` | MSP stack sentinel (requires `mini-os-heap.ld`) |
| `MINI_OS_USE_FPU` | `bool` / `y` | Lazy FPU context save on CM4F/CM7 (keep enabled under hard-float ABI) |
| `MINI_OS_SPINLOCK` (+ `_ATOMIC`/`_YIELD`/`_NUM`) | `bool` / `y` | Header-only spinlock (falls back to IRQ masking when off; `_ATOMIC` is SMP-only) |
| `ARCH` | *(derived)* | Core ID (`0`=M0/M0+, `1`=M3, `2`=M4, `3`=M7) derived from `PLATFORM_ARM_*`; **do not set manually** |

---

## 8. Integration with mini_tree

### 8.1 Selecting the Backend

Enable `CONFIG_OS_MINI_OS=y` via `menuconfig` (or `.config` + reconfigure):

- `depends on !PLATFORM_RISCV && !PLATFORM_ESP32` (Cortex-M only).
- `select USB_TUSB_OS_NONE` (TinyUSB has no `mini-os` OSAL port yet).
- `MINI_OS_EVENT` and `MINI_OS_TIMER` default to `n` and are not auto-selected; enable them explicitly when needed.

### 8.2 Mandatory Board Wiring

| Hook | Requirement |
| :--- | :--- |
| `SysTick_Handler` | Forward to `mini_os_systick_handler()` |
| `PendSV_Handler` | Forward to `pendsv_handler()` (**lowercase**, defined in `port.S`) |
| Linker script | Include `lib/mini-os/mini-os-heap.ld` for `__mini_os_heap_start` / `__mini_os_heap_end` |
| Startup code | Run `.init_array` constructors (standard on GCC/Clang) for kernel self-initialization |

### 8.3 Backend Shim Notes (`core/src/mini_backend_mini_os.c`)

| Topic | Behavior |
| :--- | :--- |
| Priorities | Native `mini-os` numbering kept (`0` = highest, opposite of FreeRTOS) |
| Error codes | `MINI_OS_ERR_*` matches `MINI_ERR_*` bit-for-bit; only `MINI_OS_ERR_AGAIN` maps to `MINI_ERR_TIMEOUT` |
| ISR wake-ups | `*_isr` calls never switch context directly; `mini_yield_from_isr()` calls `mini_os_schedule_yield_isr()` |
| Object pool | Static kernel objects backed by a `mini_slot` pool guarded by `mini_os_irq_save/restore` |
| Scheduler start | `mini_scheduler_start()` lazily initializes the scheduler, idle thread, and SysTick before starting |
| Pre-scheduler locks | Kernel mutexes reject locks while `current == NULL`; the shim treats pre-scheduler lock/unlock as no-ops so early `device_lock` works uniformly across backends |
| Scheduler freeze | `mini_sched_freeze()` masks interrupts (one-way freeze, matching `mini_backend_bare`) |

### 8.4 Build Integration

When `OS_BACKEND=MINI_OS`, `lib/CMakeLists.txt` adds `lib/mini-os`, which declares `project(mini-os C ASM)` directly and conditionally compiles `src/event.c` and `src/timer.c` from `.config` (`CONFIG_MINI_OS_EVENT=y`, `CONFIG_MINI_OS_TIMER=y`).

---

## 9. Measured Memory Footprint

Benchmark setup and four-backend comparison: [memory_footprint.md](../../../docs/en/memory_footprint.md) §4 (`arm-none-eabi-gcc` 13.3.1, minimal firmware with `--gc-sections`, `text / data / bss` in bytes):

| Configuration | `newlib-nano` | Full `newlib` |
| :--- | :--- | :--- |
| `mini-os` | `14245 / 120 / 2620` | `38776 / 1772 / 2664` |

- **Smallest `text`**: ~3 KB smaller than FreeRTOS and ~3.6 KB smaller than RT-Thread (`newlib-nano`).
- **Smallest `bss`, independent of heap size**: the heap lives in its own linker region outside `.bss` (whereas FreeRTOS `ucHeap` and RT-Thread `rtt_heap` reside in `.bss`), leaving framework `.bss` at 2620 B.

---

## 10. Standalone Build

`mini-os` builds standalone as `libmini-os.a` (default `-mcpu=cortex-m3`, overridable via `-DMINI_OS_MCU=...`, GCC/Clang + Ninja):

```sh
cd lib/mini-os
cmake --preset Debug
cmake --build --preset Debug
```

Without a parent `.config`, optional modules (`event.c`, `timer.c`) compile into the archive and header switches fall back to `inc/mini_config.h` defaults.

---

## Related Documents

- [memory_footprint.md](../../../docs/en/memory_footprint.md) — four-backend memory benchmark (§4)
- [backend_switching.md](../../../docs/en/backend_switching.md) — OS backend switching and semantic differences
- [fast_path.md](../../../docs/en/fast_path.md) — `HARD` timer and ISR callback constraints
- [patterns.md](../../../docs/en/patterns.md) — `mini_tree` execution patterns
- [`README.md`](../README.md) — quick overview and three-tier configuration summary
