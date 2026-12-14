# 调试与监控

> 日志、生成物检查、反汇编、clangd，以及建议的调试顺序。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 定位启动 / I/O 问题的人 |
| **相关** | [faq.md](faq.md) · [problem_summary.md](problem_summary.md) · [tools_guide.md](../tools_guide.md) |

---

## 目录

1. [日志](#1-日志)
2. [查看生成物](#2-查看生成物)
3. [反汇编](#3-反汇编)
4. [clangd](#4-clangd)
5. [建议调试顺序](#5-建议调试顺序)

---

## 1. 日志

| API | 头 | 说明 |
| :--- | :--- | :--- |
| `MT_LOG_ERROR/WARN/INFO` | `system_log.h` | 系统级；后端由 Kconfig 选择 |
| `MT_DRV_LOG_*` | 同左 | 驱动路径；注意池与性能 |

后端：

- `CONFIG_SYS_LOG_USE_MINI_LOG`（随仓库 mini-log, 默认；SPSC 环形缓冲 + 可选 flash 落盘）
- `CONFIG_SYS_LOG_USE_ESP`（ESP-IDF esp_log）
- （可选）ESP 路径仅在对应宏下编译

热路径不要刷 INFO；见 [fast_path.md](fast_path.md)。

---

## 2. 查看生成物

构建目录（名称因工程而异）中确认：

| 文件 | 看什么 |
| :--- | :--- |
| `config.h` | OS/SYSTEM/LOG 宏是否正确 |
| `board_nodes.h` | `DEV_ID_COUNT`、各 `DEV_ID_*`、chosen |
| `dt_config_gen.h` | `DTC_GEN_COUNT_*`、时钟容量 |
| `board_probe.c` | 是否包含你新写的 `board_driver_probe_*` |

IDE 无构建时用 `ide/stubs/*` 对齐符号名，但 **ID 数量是占位**，以生成物为准。

---

## 3. 反汇编

`CONFIG_BUILD_DISASM=y` 时配合 `cmake/disasm.cmake`（平台工程启用）生成 `.lst`，用于审查：

- 是否仍链到 weak 空 HAL
- ISR 是否意外拉入重量级函数

---

## 4. clangd

| 项 | 正确做法 |
| :--- | :--- |
| 工作区根 | mini_tree 仓库根 |
| 编译数据库 | 根 `compile_flags.txt`；或运行 `tools/gen/gen_compile_db.py` 生成 `compile_commands.json`（含头文件条目，便于 clang-tidy 单独检查头文件） |
| 建议避免 | 子目录再放 `compile_flags.txt` |
| 占位头 | `ide/stubs/` |
| 改配置后 | `Clangd: Restart language server` |

---

## 5. 建议调试顺序

1. `config.h` 宏
2. dtc-lite 是否重跑、compatible 是否匹配
3. 链接符号：`nm`/`objdump` 看 `hal_*` 归属
4. `board_driver_probe_all` 返回与日志
5. 单外设读写
6. 中断 / WDT / 复位场景

---

## 相关文档

- [faq.md](faq.md) · [device_tree_porting.md](device_tree_porting.md)
- [architecture.md](architecture.md)
