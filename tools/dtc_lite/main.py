"""dtc-lite 命令行入口 — 纯标准库 DTS → C 编译期代码生成."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path
from typing import List, Optional

from .compiler import DTSCompiler
from .generator import CGenerator


def main(argv: Optional[List[str]] = None) -> None:
    parser = argparse.ArgumentParser(
        description='MCU 编译期 DeviceTree 编译器 — DTS → C 代码生成 (零外部依赖)',
    )
    parser.add_argument('dts_path', type=str, help='输入的 .dts 文件路径')
    parser.add_argument('output_dir', type=str, help='生成文件的输出目录')
    parser.add_argument(
        'driver_dirs', type=str, nargs='*', default=[],
        help='扫描 DRIVER_REGISTER 宏的驱动源码目录 (可多个)',
    )
    parser.add_argument(
        '-I', '--include', action='append', default=[], metavar='DIR',
        help='额外头文件搜索路径 (可多个, 命中时用 cpp 提取 #define 与 enum)',
    )
    parser.add_argument(
        '-D', '--define', action='append', default=[], metavar='NAME[=VAL]',
        help='预定义宏 (可多个, 同时对内置预处理与 cpp 生效)',
    )
    args = parser.parse_intermixed_args(argv)

    if not Path(args.dts_path).is_file():
        print(f'ERROR: DTS file not found: {args.dts_path}', file=sys.stderr)
        sys.exit(1)

    print(f'dtc-lite: {args.dts_path}')
    print(f'  output: {args.output_dir}')
    if args.driver_dirs:
        print(f'  driver scan: {", ".join(args.driver_dirs)}')
    if args.include:
        print(f'  extra -I: {", ".join(args.include)}')
    if args.define:
        print(f'  extra -D: {", ".join(args.define)}')

    compiler = DTSCompiler(
        args.dts_path,
        args.driver_dirs,
        extra_inc_dirs=args.include,
        extra_defines=args.define,
        out_dir=Path(args.output_dir),
    )
    compiler.compile()

    print(f'  devices: {len(compiler.device_list)}')
    for dev in compiler.device_list:
        compat = compiler.resolve_compatible(dev) or '(no compatible)'
        deps = compiler.get_device_deps(dev)
        dep_labels = ', '.join(deps) if deps else '(none)'
        print(f'    {dev.path:40s} compat={compat:25s} deps=[{dep_labels}]')

    print(f'  drivers matched: {len(compiler.driver_map)}')
    for compat, fn in sorted(compiler.driver_map.items()):
        print(f'    {compat:40s} → {fn}')

    CGenerator(compiler, Path(args.output_dir)).gen_all()
    print('dtc-lite: done')


if __name__ == '__main__':
    main()
