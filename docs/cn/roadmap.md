# 路线图与待办清单

> 中间件中期规划与当前工程任务（原 `todolist.md` 已合并入本页）。已知问题见 [problem_summary.md](problem_summary.md)。季度为大致窗口，非承诺。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 规划 / 接任务 / 跟进 |
| **相关** | [problem_summary.md](problem_summary.md) · [design_decisions.md](design_decisions.md) |

---

## 1. 近期与待办

| 编号 | 任务 / 方向 | 关联 | 状态 |
| :--- | :--- | :--- | :--- |
| T1 | 移除 `error_symbols.ld`，`status.h` 改为编译期 `ERR_BASE` | P1 | **已完成** |
| T2 | 裸机 C++ 栈归 `system` 任务管理 | P2 | 待办（高） |
| T3 | dtc-lite 固定单一 `BOARD_DTSI_DIR` | P3 | 待办（高） |
| T4 | VFS 池重置自动再绑定 | P4 | 待办（中） |
| T5 | `ide/stubs/` CMake configure 钩子再生 | P9 | 待办（低） |
| T6 | 补 GPIO / SPI / I2C HAL 变体 | — | 进行中（30%） |
| T7 | `LOG_*` 关日志后去符号 | P6 | 进行中（60%） |
| T9 | `hal/amp` 单核默认不编验证 | P5 | 待验（需单核板） |
| T10 | 统一 `bus.c` 生命周期 + `open`/`close` 可选化 + `flash_bridge` | — | **已完成** |

---

## 2. 中期（下 1–2 季度）

| 方向 | 内容 |
| :--- | :--- |
| VFS 池重置自动再绑定 | 框架层统一处理（解决 P4） |
| 更多 HAL 后端 | 按需求补 GPIO / SPI / I2C 变体 |
| `ide/stubs/` 同步 | CMake configure 钩子自动再生（解决 P9） |

---

## 3. 远期（3+ 季度）

| 方向 | 内容 |
| :--- | :--- |
| 网络栈整合 | lwIP 经 VFS 暴露标准化接口 |
| Rust 互操作 | `cmake/rust.cmake` 实验性接入 |
| Keil Studio 验证 | 已试过能用，想用 Keil 直接上 Keil Studio 即可（见 [keil_integration.md](keil_integration.md)） |

---

## 4. 不做

| 方向 | 原因 |
| :--- | :--- |
| 经典 Keil µVision 官方支持 | 架构不契合，本仓库不提供、不跟进，见 [keil_integration.md](keil_integration.md) |
| ARMCC v5 支持 | 仅 ARMCLANG (AC6) |

---

## 相关文档

- [problem_summary.md](problem_summary.md) · [design_decisions.md](design_decisions.md)
