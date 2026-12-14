# Roadmap & Todo List

> Mid-term planning and active engineering tasks (merged with former `todolist.md`). Known issues: [problem_summary.md](problem_summary.md). Quarters are rough windows, not commitments.

| Item | Content |
| :--- | :--- |
| **Audience** | Planning / task tracking |
| **Related** | [problem_summary.md](problem_summary.md) · [design_decisions.md](design_decisions.md) |

---

## 1. Near Term & Active Tasks

| ID | Task / Direction | Link | Status |
| :--- | :--- | :--- | :--- |
| T1 | Drop `error_symbols.ld`; compile-time `ERR_BASE` in `status.h` | P1 | **Done** |
| T2 | bare-metal C++ stack under `system` task manager | P2 | Todo (High) |
| T3 | dtc-lite pin a single `BOARD_DTSI_DIR` | P3 | Todo (High) |
| T4 | VFS pool-reset auto re-bind | P4 | Todo (Medium) |
| T5 | `ide/stubs/` regenerate via CMake configure hook | P9 | Todo (Low) |
| T6 | add GPIO / SPI / I2C HAL variants | — | In Progress (30%) |
| T7 | drop `LOG_*` symbols after logging off | P6 | In Progress (60%) |
| T9 | verify `hal/amp` excluded by default on single-core | P5 | Pending Verification |
| T10 | unified `bus.c` lifecycle + optional `open`/`close` + `flash_bridge` | — | **Done** |

---

## 2. Mid Term (Next 1–2 Quarters)

| Direction | Content |
| :--- | :--- |
| VFS pool-reset auto re-bind | handle uniformly at framework level (fix P4) |
| more HAL backends | add GPIO / SPI / I2C variants as needed |
| `ide/stubs/` sync | auto-regenerate via CMake configure hook (fix P9) |

---

## 3. Long Term (3+ Quarters)

| Direction | Content |
| :--- | :--- |
| network stack integration | expose lwIP via VFS with a standardized interface |
| Rust interop | experimental `cmake/rust.cmake` integration |
| Keil Studio validation | tried it and it works; just use Keil Studio if you want Keil (see [keil_integration.md](keil_integration.md)) |

---

## 4. Not Planned

| Direction | Reason |
| :--- | :--- |
| official classic Keil µVision support | architectural mismatch; this repo does not provide or follow it up, see [keil_integration.md](keil_integration.md) |
| ARMCC v5 support | ARMCLANG (AC6) only |

---

## Related Docs

- [problem_summary.md](problem_summary.md) · [design_decisions.md](design_decisions.md)
