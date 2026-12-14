# Keil / IDE & Compiler Support

> The primary workflow is **CMake + clangd + modern IDEs** (VS Code / Cursor / CLion, etc.). **Keil Studio (Keil 6)** is also supported; **classic Keil µVision (Keil 5) and ARMCC v5 are not supported**.

---

## 1. Supported Toolchains & IDEs

| Tool / Compiler | Status | Notes |
| :--- | :---: | :--- |
| **GCC / Clang** + CMake + Ninja | **Recommended** | Primary build flow with full configure-time codegen and weak-symbol override |
| **ARMCLANG (AC6)** + CMake | **Supported** | Works with **Keil Studio (Keil 6)** (VS Code + CMSIS-Toolbox/CMake) |
| **VS Code / Cursor / CLion + clangd** | **Recommended** | Full navigation and diagnostics via `compile_commands.json` |
| **Classic Keil µVision (Keil 5)** | **Not supported** | See reasons below |
| **ARMCC v5** | **Not supported** | See reasons below |

---

## 2. Why Classic Keil 5 and ARMCC v5 Are Not Supported

- **Classic Keil µVision (`.uvprojx`)**: Static XML project files have no native CMake configure phase, so they cannot cleanly run `dtc-lite` device-tree codegen, `genconfig` header generation, compile-time magic-number injection, or `OBJECT` library strong-symbol overrides.
- **ARMCC v5**: Legacy compiler lacking full C11/C++17 support and the GNU/Clang attributes used across the middleware (`_Static_assert`, weak/section/aligned attributes, etc.).

> If you need a Keil environment, use **Keil Studio (Keil 6) + ARMCLANG (AC6) + CMake**.

---

## Related Docs

- [getting_started.md](getting_started.md) · [design_decisions.md](design_decisions.md) · [faq.md](faq.md)
