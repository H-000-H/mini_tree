# Keil / IDE 与编译器支持说明

> 本仓库主路径是 **CMake + clangd + 现代 IDE**（VS Code / Cursor / CLion 等），也已验证 **Keil Studio（Keil 6）**；**不支持经典 Keil µVision（Keil 5）与 ARMCC v5**。

---

## 1. 支持的工具链与 IDE

| 工具 / 编译器 | 状态 | 说明 |
| :--- | :---: | :--- |
| **GCC / Clang** + CMake + Ninja | **推荐** | 主力构建链，完整支持配置期代码生成与弱符号覆盖 |
| **ARMCLANG (AC6)** + CMake | **支持** | 配合 **Keil Studio（Keil 6）**（基于 VS Code + CMSIS-Toolbox/CMake）可正常接入 |
| **VS Code / Cursor / CLion + clangd** | **推荐** | 配合 `compile_commands.json` 跳转与静态检查完整 |
| **经典 Keil µVision（Keil 5）** | **不支持** | 见下节原因 |
| **ARMCC v5** | **不支持** | 见下节原因 |

---

## 2. 不支持经典 Keil 5 与 ARMCC v5 的原因

- **经典 Keil µVision（`.uvprojx`）**：工程模型为静态 XML，没有原生 CMake 阶段，无法干净接入本仓配置期的 `dtc-lite` 设备树代码生成、`genconfig` 头文件生成、编译期魔数注入以及 `OBJECT` 库强符号覆盖机制；手工同步文件与宏极易出错且难以协作。
- **ARMCC v5**：已停止演进，缺乏完整的 C11/C++17 语义及本仓依赖的 GNU/Clang 属性扩展（如 `_Static_assert`、weak / section / aligned 属性等）。

> 如确需在 Keil 生态下开发，建议直接使用 **Keil Studio（Keil 6）+ ARMCLANG (AC6) + CMake**。

---

## 相关文档

- [getting_started.md](getting_started.md) · [design_decisions.md](design_decisions.md) · [faq.md](faq.md)
