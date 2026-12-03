# Application-Layer C++ Restrictions Guide

> Restrictions and recommendations for writing C++ in the upper layers (app / business).
>
> This is a reference guide only.

| Item | Content |
| :--- | :--- |
| **Audience** | People writing business logic in C++ at the app / business layer |
| **Prereq** | [coding_style.md](coding_style.md) · [service_spec.md](service_spec.md) |
| **Related** | [fast_path.md](fast_path.md) · [runtime_services.md](runtime_services.md) |

---

## Contents

1. [Language Choice](#1-language-choice)
2. [Fixed-Size Standard-Library Building Blocks](#2-fixed-size-standard-library-building-blocks)
3. [Coding Rules by Tier](#3-coding-rules-by-tier)
   - [Recommended](#recommended)
   - [Use Sparingly](#use-sparingly)
   - [Avoid Unless Necessary](#avoid-unless-necessary)
   - [Forbidden (repo rules)](#forbidden-repo-rules)

---

## 1. Language Choice

Prefer C++ over C in the upper layers: C exposes more problems and friction at the business layer than the language itself, and C++ brings many implicit advantages (containers, type safety, RAII-style resource management).

---

## 2. Fixed-Size Standard-Library Building Blocks

The repo does not ship a third-party C++ template library. Use native `std::` types that never allocate, or build small fixed-capacity helpers on top of C arrays.

| # | Type | Example | Use |
|---|------|---------|-----|
| 1 | `std::array<T,N>` | `std::array<int,4> a{1,2,3,4};` | Fixed length, no heap, constexpr-friendly |
| 2 | `std::optional<T>` | `std::optional<int> o = 42; if(o) int v = *o;` | Explicit maybe-value; avoids sentinel values |
| 3 | `std::bitset<N>` | `std::bitset<8> bs; bs.set(0); bs.test(0);` | Fixed-capacity flags |
| 4 | `std::tuple` / `std::pair` | `auto t = std::make_pair(1, 2.0f);` | Small fixed aggregates |
| 5 | `std::string_view` | `std::string_view sv = "hi";` | Non-owning read-only view (C++17) |
| 6 | `std::chrono` | `std::chrono::milliseconds(1000);` | Typed time intervals; keep usage minimal |
| 7 | C array + length | `uint8_t buf[64]; size_t len;` | Simple buffer when ownership/lifetime is clear |
| 8 | Fixed-capacity project type | `struct ring { T buf[N]; uint16_t head, tail; };` | Queues/stacks/lists tailored to the device; no heap |

**Do not use dynamic containers** (`std::vector`, `std::map`, `std::string`, `std::list`, `std::deque`, `std::function`) in embedded code: they may allocate, fragment the heap, and pull in large runtime support. `std::function` is only acceptable on non-embedded host tools.

---

## 3. Coding Rules by Tier

### Recommended

- **Declare constants with `constexpr`** — compile-time eval, less mutable RAM, config errors surface earlier
- **Use references heavily** — avoid needless copies and fuzzy ownership; prefer `T&` / `const T&` for params
- **Use lambda expressions** — clear local callbacks, can capture context; keep capture lists short, avoid large by-value captures
- **Prefer containers over raw `char*` / `uint8_t*` in upper cpp** — containers carry length/bounds semantics, fewer overflows; prefer span/string_view for buffers
- **Prefer `std::optional<T>` return values over plain types** — explicit maybe-value, no -1/NULL sentinel ambiguity
- **Error codes / status, not exceptions** — consistent with middleware `MINI_ERR_*`, checkable, no EH dependency
- **Pass buffers as span/string_view** — length-carrying, zero-copy, no raw-pointer length loss
- **Use array or constexpr for fixed tables** — data in Flash, no heap, ready at boot
- **`enum class` over macro enums** — strong typing, scoped, less pollution
- **Uniform `{}` initialization** — less uninitialized UB, clear intent
- **ISR only sets flags / enqueues; business in bottom-half** — aligns with fast_path, no heavy work in interrupts
- **Explicit move semantics over copy when capable** — avoids needless copies; note: only when capable, don't overuse moves (high skill bar, easy leaks)

### Use Sparingly

- **Sparingly use template metaprogramming** — slow compiles, symbol bloat, hard to read/debug; only when reuse payoff is real
- **Sparingly use macros** — no type checking, hard to debug, hygiene issues; prefer constants and inline functions
- **Sparingly use virtual functions** — vtable costs Flash/RAM, hard to inline; prefer static dispatch/templates or function tables
- **Avoid dynamic std containers and `std::string`** — heap allocation and Flash bloat; use `std::array`, C arrays, or project fixed-capacity types
- **Sparingly use iostream/locale** — large, pointless on embedded
- **Sparingly use floats; prefer fixed-point** — slow and large without an FPU
- **Sparingly use global mutable state** — race-prone; module-static + explicit API
- **Sparingly use multiple/virtual inheritance** — complex layout, size and ambiguity

### Avoid Unless Necessary

- **Avoid `std::function` unless necessary** — it may allocate; prefer function pointers or short lambdas
- **Avoid recursion unless necessary** — small MCU stack, uncontrolled depth risks overflow; use iteration or explicit stack
- **Avoid deep copies unless necessary** — stack/time heavy; prefer refs, moves, string_view/span
- **Avoid overly complex cpp syntax unless necessary** — poor readability, toolchain variance, bloat; keep a simple, reviewable subset
- **Avoid shared_ptr and other heap smart pointers unless necessary** — can still heap; use refs/handles/object pools
- **Avoid std::function unless necessary** — easy heap/over-capacity; prefer function pointers or short lambdas
- **Avoid log spamming hot paths unless necessary** — jitter; ISR forbids heavy work and formatting
- **Avoid large thread_local objects unless necessary** — BSS/stack pressure, hard-to-control lifetime

### Forbidden (repo rules)

- **No exceptions** — exception tables cost Flash, embedded usually disables EH; use status/error codes uniformly
- **No rtti** — `typeid`/`dynamic_cast` cost space; use static types and variant/enums
- **No `goto` in application layer** — breaks structured control flow; use function拆分 and state machines
- **No `new`/`delete`** — uncertain heap, fragmentation; use static storage, `std::array`, or object pools
- **No `malloc`/`free`/`realloc`** — same heap issues; all static or pooled
- **No direct `hal_*` or vendor SDK calls in application layer** — breaks layering; business code should use device/VFS/EventBus, and use native kernel APIs directly when OS capabilities are needed (app layer is outside the middleware's hard requirements)
- **No mutex/malloc/print/heavy logic in ISR** — fast_path red line, deadlock and jitter prone
- **No ignoring `device_*` return values once `DEVICE_WARN_UNUSED_RESULT` is enabled** — off by default for a relaxed app style; when enabled, ignoring `device_open/read/write/ioctl` warns. Internal HAL/bus `MINI_WARN_UNUSED_RESULT` stays on by default; use `MINI_IGNORE_RESULT()` if intentionally discarded
- **No C-style VLA** — runtime-unbounded stack, overflow prone
- **No relying on undefined behavior** — uninitialized/out-of-bounds is hard to reproduce
- **No non-inline redefinition entities in headers** — ODR and code bloat
- **No direct `xTaskCreate` etc. kernel API in business** — use `mini_task_*` uniformly, eases OS backend switch
- **No scattered magic numbers** — use Kconfig/config.h or named constants

---

## Related Documents

- [coding_style.md](coding_style.md) · [service_spec.md](service_spec.md) · [fast_path.md](fast_path.md)
