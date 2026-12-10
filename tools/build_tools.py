#!/usr/bin/env python3
"""mini_tree 构建工具统一入口（配置 / 设备树 / 代码生成 / 依赖拉取）。

用法:
    python3 tools/build_tools.py <command> [args...]

命令:
    genconfig    Kconfig -> config.h（构建期由 CMake 自动调用）
    menuconfig   终端 Kconfig 配置界面 (curses TUI)
    guiconfig    图形 Kconfig 配置界面 (tkinter GUI)
    dts          设备树编译: *.dts/*.dtsi -> C 静态表
    magic        扫描 MINI_MAGIC_REGISTER 生成 -DMINI_IOTCAL_MAGIC_*
    compile-db   生成 compile_commands.json（clangd / clang-tidy）
    deps         按 Git URL 拉取依赖到本地目录

示例:
    python3 tools/build_tools.py dts board/dts/board.dts build/generated
    python3 tools/build_tools.py menuconfig
    python3 tools/build_tools.py compile-db --clean

每个命令的详细参数:
    python3 tools/build_tools.py <command> --help
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

_TOOLS = Path(__file__).resolve().parent

# 命令 -> (脚本相对路径, 一句话说明)
_COMMANDS = {
    "genconfig": ("kconfig/genconfig.py", "Kconfig -> config.h"),
    "menuconfig": ("kconfig/menuconfig.py", "终端 Kconfig 配置界面 (curses TUI)"),
    "guiconfig": ("kconfig/guiconfig.py", "图形 Kconfig 配置界面 (tkinter GUI)"),
    "dts": ("dts/dtc-lite.py", "设备树编译: *.dts/*.dtsi -> C 静态表"),
    "magic": ("gen/gen_magic_defs.py", "扫描 MINI_MAGIC_REGISTER 生成 -D 定义"),
    "compile-db": ("gen/gen_compile_db.py", "生成 compile_commands.json"),
    "deps": ("deps/fetch_deps.py", "按 Git URL 拉取依赖"),
}


def _print_usage(stream=sys.stdout) -> None:
    print(__doc__.strip(), file=stream)


def main(argv: list[str] | None = None) -> int:
    args = list(sys.argv[1:] if argv is None else argv)

    if not args or args[0] in ("-h", "--help", "help"):
        _print_usage()
        return 0

    name = args[0]
    entry = _COMMANDS.get(name)
    if entry is None:
        print(f"未知命令: {name}\n", file=sys.stderr)
        _print_usage(sys.stderr)
        return 2

    script = _TOOLS / entry[0]
    if not script.exists():
        print(f"脚本缺失: {script}", file=sys.stderr)
        return 2

    # 独立进程执行: 子脚本的 sys.path[0] 自动指向其所在目录,
    # 与直接运行 `python3 tools/<sub>/<script>.py` 行为完全一致。
    return subprocess.run([sys.executable, str(script), *args[1:]]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
