# 构建工具

> 所有工具都有统一入口：`python3 tools/build_tools.py --help` 列出全部命令，`python3 tools/build_tools.py <命令> --help` 看单个命令的参数。
> 文档只讲**手动调用**的场景；正常构建时 CMake 会自动跑 genconfig / dtc-lite / magic。

| 项 | 内容 |
| :--- | :--- |
| **读者** | 集成构建、改工具链、调试生成物的人 |
| **相关** | [driver_guide.md](driver_guide.md) · [getting_started.md](getting_started.md) |

---

## 1. 统一入口

| 命令 | 作用 |
| :--- | :--- |
| `genconfig` | Kconfig → `config.h`（构建期由 CMake 自动调用） |
| `menuconfig` | 终端 Kconfig 配置界面（curses TUI） |
| `guiconfig` | 图形 Kconfig 配置界面（tkinter GUI） |
| `dts` | 设备树编译：`*.dts` / `*.dtsi` → C 静态表 |
| `magic` | 扫描 `MINI_MAGIC_REGISTER` 生成 `-DMINI_IOTCAL_MAGIC_*` |
| `compile-db` | 生成 `compile_commands.json`（clangd / clang-tidy） |
| `deps` | 按 Git URL 拉取依赖到本地目录 |

```bash
python3 tools/build_tools.py dts board/dts/board.dts build/generated
python3 tools/build_tools.py menuconfig
python3 tools/build_tools.py compile-db --clean
```

下面各节也给出直接调用脚本的形式，效果相同。

---

## 2. dtc-lite（设备树编译）

把板级 DTS 编成 C 头/源，并扫描 `DRIVER_REGISTER`。**无第三方依赖**——手写递归下降解析器，只用 Python 标准库。

```bash
python3 tools/dts/dtc-lite.py <board.dts> <output_dir> \
    [driver_source_dirs...] [-I <include_dir> ...] [-D NAME[=VALUE] ...]
```

- `-I <dir>`：追加厂商头搜索目录（供 dtc 经 cpp 展开 `#include <dt-bindings/...>` 与芯片宏），对应 CMake 的 `VENDOR_INC_DIRS`。
- `-D NAME[=VALUE]`：追加预处理宏，对应 `VENDOR_DEFINES`。

### 2.1 模块结构

| 模块 | 职责 |
| :--- | :--- |
| `grammar.py` | 词法 / C 常量表达式求值 |
| `parser.py` | parse tree → AST |
| `dts_ast.py` | `DtsNode` / `DtsProperty` |
| `compiler.py` | `#include`、overlay 合并、驱动扫描、`status` 父链裁剪 |
| `generator.py` | 生成 `board_*` / `dt_config_gen.h` / `dt_used_drivers.txt` |
| `platform.py` | 平台预处理与宏展开辅助 |
| `main.py` | CLI 入口 |

### 2.2 生成物

| 文件 | 内容 |
| :--- | :--- |
| `board_nodes.h` | `device_id_t`、`DEV_ID_*`、`DEV_ID_COUNT`、chosen 宏 |
| `board_devtable.h/.c` | `board_node_get` / `board_dev_find*` / cascade |
| `board_probe.c` | probe/remove 函数表、顺序、`board_dev_lock_slot` |
| `board_handles.h` | chosen 句柄宏 |
| `dt_config_gen.h` | `DTC_GEN_*`（含显式 0）、CPU 主频、节拍率 |
| `dt_used_drivers.txt` | 实际用到的驱动源码列表，供 CMake 裁剪 |

`status = "disabled"` 的节点沿父链整棵裁掉：不进设备表、probe 表、锁槽，也不进驱动源码列表。

---

## 3. magic（魔数生成）

扫描注册目录里的 `MINI_MAGIC_REGISTER(NAME[, GROUP])`，在 configure 期生成 CMake `-D` 定义（`MINI_IOTCAL_MAGIC_<NAME>=<value>`）。数值用注册点文件路径的 ASCII 折叠值作高位、组内号作低字节，冲突自动消解；不生成头文件。

```bash
python3 tools/gen/gen_magic_defs.py vfs drivers \
    --root . --output build/generated/magic/mini_magic_defs.cmake
```

---

## 4. genconfig（Kconfig → config.h）

```bash
python3 tools/kconfig/genconfig.py Kconfig.non_esp <output_dir> --config .config --os bare
```

把 Kconfig 符号写成 `#define CONFIG_*` 的 `config.h`。使用仓库内置的 kconfiglib（`tools/kconfig/_vendor/`），无需安装系统包。

---

## 5. menuconfig / guiconfig（Kconfig 配置界面）

```bash
python3 tools/build_tools.py menuconfig   # 终端全屏（curses TUI）
python3 tools/build_tools.py guiconfig    # 图形窗口（tkinter GUI）
```

两种界面都由内置官方 kconfiglib 提供，共享解析器与 Kconfig 语法：

- TUI 启动器：`tools/kconfig/menuconfig.py`，固定顶层 `Kconfig.non_esp` 与 `.config`，再转调上游 kconfiglib。
- GUI 启动器：`tools/kconfig/guiconfig.py`，同样前置 vendor 路径，`.config` 默认读写仓库根（可用 `KCONFIG_CONFIG` 覆盖）；GUI 额外需要 Python 标准库 `tkinter`（Linux 上通常是 `python3-tk` 包）。

`_vendor/` 下的 `kconfiglib.py` / `menuconfig.py` / `guiconfig.py` 与上游保持同步、不做修改。

---

## 6. compile-db（clangd 索引）

```bash
python3 tools/gen/gen_compile_db.py          # 在仓库根生成 compile_commands.json
python3 tools/gen/gen_compile_db.py --clean  # 删除生成的文件
```

从根 `compile_flags.txt` 生成 `compile_commands.json`（**含头文件条目**），供 clangd / clang-tidy 索引。

场景：mini_tree 作为子目录嵌入父工程时，父项目的 `compile_commands.json` 会让本仓的 `compile_flags.txt` 失效，导致 `hal/bus/vfs` 头文件找不到；本脚本在仓库根就近生成，clangd 优先使用它，无需父工程 configure 即可获得完整索引。

---

## 7. 与 CMake 的关系

根 `CMakeLists.txt` 在配置期自动：

1. 跑 genconfig → `config.h`
2. 跑 dtc-lite → 设备表 / probe 表，并按 `dt_used_drivers.txt` 裁剪驱动源码
3. 跑 magic → 扫描 `MINI_MAGIC_REGISTER` 并注入 `-D`

手动跑主要用于调试生成物或 IDE 预生成（如 `compile-db`）。

---

## 相关文档

- [driver_guide.md](driver_guide.md) · [device_tree_porting.md](device_tree_porting.md) · [getting_started.md](getting_started.md)
