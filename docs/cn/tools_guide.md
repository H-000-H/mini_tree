# mini_tree 构建工具

> `dtc-lite`、`gen_compile_db`、`genconfig`、`menuconfig`、scrubber CRC stub 的用法与模块说明。
> Usage and module notes for `dtc-lite`, `gen_compile_db`, `genconfig`, `menuconfig`, and the scrubber CRC stub.

| 项 / Item | 内容 / Content |
| :--- | :--- |
| **读者 / Audience** | 集成构建或改工具链的人 / People integrating builds or changing the toolchain |
| **相关 / Related** | [driver_guide.md](../driver_guide.md) · [getting_started.md](../getting_started.md) |

## 目录

1. [dtc-lite / dtc-lite](#1-dtc-lite-dtc-lite)
2. [gen_compile_db.py / gen_compile_db.py](#2-gen_compiledbpy-gen_compiledbpy)
3. [genconfig.py / genconfig.py](#3-genconfigpy-genconfigpy)
4. [menuconfig.py / menuconfig.py](#4-menuconfigpy-menuconfigpy)
5. [scrubber CRC stub / Scrubber CRC Stub](#5-scrubber-crc-stub-scrubber-crc-stub)
6. [与 CMake 的关系 / Relationship with CMake](#6-与-cmake-的关系-relationship-with-cmake)

## 1. dtc-lite / dtc-lite

MCU **编译期** DeviceTree 编译器：把板级 DTS 变成 C 头/源，并扫描 `DRIVER_REGISTER`。
A **compile-time** DeviceTree compiler for MCUs: turns a board DTS into C headers/sources and scans for `DRIVER_REGISTER`.

```bash
python3 tools/dtc-lite.py <board.dts> <output_dir> [driver_source_dirs...] [-I <include_dir> ...] [-D NAME[=VALUE] ...]
```

`-I <dir>` 追加厂商头搜索目录（供 dtc 经 cpp 展开 `#include <dt-bindings/...>` 与芯片宏）；`-D NAME[=VALUE]` 追加预处理宏定义。二者与根 `CMakeLists.txt` 传入的 `VENDOR_INC_DIRS` / `VENDOR_DEFINES` 对应。

### 依赖

**无第三方依赖**：`dtc_lite` 自带手写递归下降解析器，只用 Python 标准库（`re` / `typing` / `pathlib`）。
历史上依赖的 `lark` 已移除，无需 `pip install`。

### 包结构（`tools/dtc_lite/`）/ Package Layout (`tools/dtc_lite/`)

| 模块 / Module | 职责 / Responsibility |
| :--- | :--- |
| `grammar.py` | 词法/常量表达式求值 / Tokenizer & C constant-expression evaluator |
| `parser.py` | parse tree → AST |
| `dts_ast.py` | `DtsNode` / `DtsProperty` |
| `compiler.py` | `#include`、overlay 合并、驱动扫描 / `#include`, overlay merging, driver scan |
| `generator.py` | 生成 `board_*` / `dt_config_gen.h` / Generates `board_*` / `dt_config_gen.h` |
| `platform.py` | 平台相关预处理 / 宏展开辅助 / Platform-specific preprocessing / macro-expansion helpers |
| `main.py` | CLI 入口 / CLI entry |

### 输出（常见）/ Outputs (Typical)

编写契约见 [driver_guide.md](../driver_guide.md)。

### 1.1 `gen_magic_defs.py` / 魔数生成器

扫描注册目录里的 `MINI_MAGIC_REGISTER(NAME[, GROUP])`，在 configure 期生成 CMake `-D` 定义
（`MINI_IOTCAL_MAGIC_<NAME>=<value>`）。数值用注册点文件路径的 ASCII 折叠值作高位、组内号作低字节，
冲突自动消解；不生成头文件。

```bash
python3 tools/gen_magic_defs.py vfs drivers --root . --output build/generated/magic/mini_magic_defs.cmake
```
See [driver_guide.md](../driver_guide.md) for the authoring contract.

## 2. gen_compile_db.py / gen_compile_db.py

从根 `compile_flags.txt` 生成 `compile_commands.json`（**含头文件条目**），供 clangd / clang-tidy 索引。
Generates `compile_commands.json` from the root `compile_flags.txt` (**including header entries**) for clangd / clang-tidy indexing.

```bash
python3 tools/gen_compile_db.py            # 在 mini_tree 根目录生成 / generate at the mini_tree root
python3 tools/gen_compile_db.py --clean    # 删除已生成的 compile_commands.json / remove the generated compile_commands.json
```

场景：mini_tree 作为子模块嵌入父项目时，父项目的 `compile_commands.json` 会覆盖本仓的 `compile_flags.txt`，导致 `hal/bus/vfs` 头文件找不到；本脚本在仓库根就近生成，clangd 优先使用它，无需父项目 configure 即可获得完整索引。
Use case: when mini_tree is embedded as a submodule, the parent's `compile_commands.json` shadows this repo's `compile_flags.txt`, so `hal/bus/vfs` headers go missing; this script generates a local copy at the repo root that clangd prefers, giving full indexing without a parent configure.

## 3. genconfig.py / genconfig.py

```bash
python3 tools/genconfig.py Kconfig <output_dir> --config .config
```

把 Kconfig 符号写成 `#define CONFIG_*` 的 `config.h`。需本机可用的 `kconfiglib`（或项目使用的兼容包）。
Writes Kconfig symbols into a `config.h` of `#define CONFIG_*` lines. Needs a usable `kconfiglib` (or a compatible package the project uses).

## 4. menuconfig.py / menuconfig.py

```bash
python tools/menuconfig.py                          # 终端全屏界面 (curses TUI, 同内核 make menuconfig)
python tools/_vendor/guiconfig.py Kconfig.non_esp   # 独立图形窗口 (Tkinter GUI, 同内核 make xconfig)
```

Kconfig 配置工具：交互式浏览/修改 `.config` 并保存，供 genconfig 消费。
A Kconfig configurator: interactively browse/edit `.config` and save it for genconfig to consume.

### 零依赖

两种界面都由仓库内置的 **官方 kconfiglib**（`tools/_vendor/`，ISC 许可，见 [../../tools/_vendor/README.md](../../tools/_vendor/README.md)）提供，**无需安装任何系统级 kconfig 包**，也不依赖 ESP-IDF 的 `esp_idf_kconfig`。GUI 仅需 Python 标准库 `tkinter`（Windows 官方安装器自带；Linux 需 `python3-tk`）。

两种界面共享解析器与同一套 Kconfig 语法：
- TUI：`from menuconfig import menuconfig` → `menuconfig(kconf)`
- GUI：`from guiconfig import menuconfig` → `menuconfig(kconf)`

> 备注 / Note：`tools/menuconfig.py` 是 **TUI 启动器**，本身不是图形界面 —— 它把 `tools/_vendor` 前置到 `sys.path`、固定顶层 `Kconfig.non_esp` 与 `.config`，再转调上游 kconfiglib 的 `menuconfig`。

### GUI 用法 / GUI usage

本仓只提供 TUI 启动器，**没有 GUI 启动器**：GUI 直接运行随仓的上游脚本即可。`tools/_vendor/guiconfig.py` 自身可执行（`tools/_vendor` 自动进入 `sys.path`），而顶层 `Kconfig.non_esp` 用的是 `rsource`，与 CWD 无关；`.config` 默认落在 CWD（可用 `KCONFIG_CONFIG` 指定）：

```bash
python tools/_vendor/guiconfig.py Kconfig.non_esp   # 从仓库根运行, 读写 ./.config
```

`tools/_vendor/` 下的 `kconfiglib.py` / `menuconfig.py` / `guiconfig.py` 与上游保持同步、不做修改（见 `tools/_vendor/README.md` 清单）。

## 5. scrubber CRC stub / Scrubber CRC Stub

`tools/system_scrubber_crc_stub.h` 在 CMake 中拷贝为生成目录里的 `system_scrubber_crc_gen.h`，提供：
`tools/system_scrubber_crc_stub.h` is copied by CMake into the generated directory as `system_scrubber_crc_gen.h`, providing:

```c
#define SYSTEM_SCRUBBER_CRC_BASELINE 0x00000000
#define SYSTEM_SCRUBBER_IMAGE_LEN    0U
```

链接后跑 `tools/post_build_crc.py --input <firmware.bin> --output <头文件>` 会同时刷新 CRC 基线**与镜像长度** `SYSTEM_SCRUBBER_IMAGE_LEN`（校验必须 CRC 与长度同源）。
After linking, `tools/post_build_crc.py --input <firmware.bin> --output <header>` refreshes both the CRC baseline **and** the image length `SYSTEM_SCRUBBER_IMAGE_LEN` (CRC and length must come from the same artifact).

## 6. 与 CMake 的关系

根 `CMakeLists.txt` 在构建 `mini_tree` 时自动：
The root `CMakeLists.txt` automatically, when building `mini_tree`:

1. 调用 genconfig / invokes genconfig
2. 调用 dtc-lite（扫描 `DRIVER_REGISTER`）/ invokes dtc-lite (scanning `DRIVER_REGISTER`)
3. 调用 `gen_magic_defs.py`（扫描 `MINI_MAGIC_REGISTER` 并注入 `-D` 定义）/ invokes `gen_magic_defs.py` (scanning `MINI_MAGIC_REGISTER` and injecting `-D` definitions)
3. 拷贝 scrubber stub / copies the scrubber stub

手动跑工具主要用于调试生成物或 IDE 预生成（如 `gen_compile_db.py`）。
Running tools manually is mainly for debugging generated artifacts or pre-generating for IDEs (e.g. `gen_compile_db.py`).

## 相关文档
