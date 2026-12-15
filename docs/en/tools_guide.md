# Build Tools

> Every tool has a unified entry point: `python3 tools/build_tools.py --help` lists all commands, and `python3 tools/build_tools.py <command> --help` shows arguments for one command.
> This page only covers **manual invocation**; a normal build runs genconfig / dtc-lite / magic automatically from CMake.

| Item | Content |
| :--- | :--- |
| **Audience** | People integrating builds, changing the toolchain, or debugging generated artifacts |
| **Related** | [driver_guide.md](driver_guide.md) · [getting_started.md](getting_started.md) |

---

## 1. Unified entry point

| Command | Purpose |
| :--- | :--- |
| `genconfig` | Kconfig → `config.h` (called automatically by CMake at build time) |
| `menuconfig` | Terminal Kconfig configurator (curses TUI) |
| `guiconfig` | Graphical Kconfig configurator (tkinter GUI) |
| `dts` | Device-tree compiler: `*.dts` / `*.dtsi` → C static tables |
| `magic` | Scan `MINI_MAGIC_REGISTER` and emit `-DMINI_IOTCAL_MAGIC_*` |
| `compile-db` | Generate `compile_commands.json` (clangd / clang-tidy) |
| `deps` | Fetch dependencies from a Git URL into a local directory |

```bash
python3 tools/build_tools.py dts board/dts/board.dts build/generated
python3 tools/build_tools.py menuconfig
python3 tools/build_tools.py compile-db --clean
```

Each section below also shows direct script invocation, with the same effect.

---

## 2. dtc-lite (device-tree compiler)

Compiles a board DTS into C headers/sources and scans for `DRIVER_REGISTER`. **No third-party dependencies** — a hand-written recursive-descent parser using only the Python standard library.

```bash
python3 tools/dts/dtc-lite.py <board.dts> <output_dir> \
    [driver_source_dirs...] [-I <include_dir> ...] [-D NAME[=VALUE] ...]
```

- `-I <dir>`: extra vendor-header search path (lets dtc expand `#include <dt-bindings/...>` and chip macros via cpp); maps to CMake's `VENDOR_INC_DIRS`.
- `-D NAME[=VALUE]`: extra preprocessor define; maps to `VENDOR_DEFINES`.

### 2.1 Module layout

| Module | Responsibility |
| :--- | :--- |
| `grammar.py` | Tokenizer / C constant-expression evaluator |
| `parser.py` | parse tree → AST |
| `dts_ast.py` | `DtsNode` / `DtsProperty` |
| `compiler.py` | `#include`, overlay merging, driver scan, `status` parent-chain trimming |
| `generator.py` | Generates `board_*` / `dt_config_gen.h` / `dt_used_drivers.txt` |
| `platform.py` | Platform preprocessing and macro-expansion helpers |
| `main.py` | CLI entry |

### 2.2 Outputs

| File | Content |
| :--- | :--- |
| `board_nodes.h` | `device_id_t`, `DEV_ID_*`, `DEV_ID_COUNT`, chosen macros |
| `board_devtable.h/.c` | `board_node_get`, `board_dev_find*`, cascade |
| `board_probe.c` | probe/remove tables, ordering, `board_dev_lock_slot` |
| `board_handles.h` | chosen handle macros |
| `dt_config_gen.h` | `DTC_GEN_*` (including explicit zeros), CPU clock, tick rate |
| `dt_used_drivers.txt` | Actually used driver sources, for CMake trimming |

Nodes with `status = "disabled"` are removed through the parent chain: they do not enter the device table, probe table, lock slots, or driver source list.

---

## 3. magic (magic-number generator)

Scans `MINI_MAGIC_REGISTER(NAME[, GROUP])` in the given directories and emits CMake `-D` definitions (`MINI_IOTCAL_MAGIC_<NAME>=<value>`) at configure time. The value folds the registering file path into the high bits and uses the in-group index as the low byte; collisions are resolved automatically. No header is generated.

```bash
python3 tools/gen/gen_magic_defs.py vfs drivers \
    --root . --output build/generated/magic/mini_magic_defs.cmake
```

---

## 4. genconfig (Kconfig → config.h)

```bash
python3 tools/kconfig/genconfig.py Kconfig.non_esp <output_dir> --config .config --os bare
```

Writes Kconfig symbols into a `config.h` of `#define CONFIG_*` lines. Uses the bundled kconfiglib under `tools/kconfig/_vendor/` — no system package needed.

---

## 5. menuconfig / guiconfig (Kconfig configurators)

```bash
python3 tools/build_tools.py menuconfig   # terminal full-screen (curses TUI)
python3 tools/build_tools.py guiconfig    # graphical window (tkinter GUI)
```

Both use the bundled official kconfiglib and share its parser and Kconfig syntax:

- TUI launcher: `tools/kconfig/menuconfig.py`, fixes the top-level `Kconfig.non_esp` and `.config`, then delegates to upstream kconfiglib.
- GUI launcher: `tools/kconfig/guiconfig.py`, also prepends the vendor path; `.config` defaults to the repo root (override with `KCONFIG_CONFIG`). The GUI additionally needs Python's `tkinter` (usually the `python3-tk` package on Linux).

`kconfiglib.py` / `menuconfig.py` / `guiconfig.py` under `_vendor/` are kept in sync with upstream and are not modified.

---

## 6. compile-db (clangd indexing)

```bash
python3 tools/gen/gen_compile_db.py          # generate compile_commands.json at the repo root
python3 tools/gen/gen_compile_db.py --clean  # remove the generated file
```

Generates `compile_commands.json` from the root `compile_flags.txt` (**including header entries**) for clangd / clang-tidy.

Use case: when mini_tree is embedded as a subdirectory in a parent project, the parent's `compile_commands.json` shadows this repo's `compile_flags.txt`, so `hal/bus/vfs` headers go missing. This script generates a local copy at the repo root that clangd prefers, giving full indexing without a parent configure.

---

## 7. Relationship with CMake

The root `CMakeLists.txt` automatically, at configure time:

1. Runs genconfig → `config.h`
2. Runs dtc-lite → device/probe tables and trims driver sources by `dt_used_drivers.txt`
3. Runs magic → scans `MINI_MAGIC_REGISTER` and injects `-D`

Manual runs are mainly for debugging generated artifacts or pre-generating for IDEs (e.g. `compile-db`).

---

## Related

- [driver_guide.md](driver_guide.md) · [device_tree_porting.md](device_tree_porting.md) · [getting_started.md](getting_started.md)
