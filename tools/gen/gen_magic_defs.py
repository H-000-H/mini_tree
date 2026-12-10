#!/usr/bin/env python3
"""扫描 MINI_MAGIC_REGISTER(...) 注册并生成 CMake 编译定义.

用法:
    python3 tools/gen/gen_magic_defs.py <scan_path>... --output <file.cmake>

注册形式:
    MINI_MAGIC_REGISTER(NAME)         # 组内号自动分配
    MINI_MAGIC_REGISTER(NAME, GROUP)  # 组内号显式指定

生成:
    MINI_IOTCAL_MAGIC_<NAME>=<value>
数值 = (所属文件名的 ASCII 折叠值 << 8) + 组内号。
同一文件内未写组内号的注册从 0 开始找第一个空位依次插入；
文件折叠值冲突时再递增高位，保证全局唯一。
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path
from typing import Dict, List, NamedTuple, Optional, Set, Tuple

_SCAN_SUFFIXES = {".h", ".c", ".hpp", ".cpp", ".hh", ".cc", ".cxx"}
_SKIP_NAMES = {"compiler_compat.h"}

_COMMENT_OR_STRING_RE = re.compile(
    r'"(?:[^"\\]|\\.)*"'
    r"|'(?:[^'\\]|\\.)*'"
    r"|//[^\n]*"
    r"|/\*[\s\S]*?\*/",
)

_REGISTER_RE = re.compile(
    r"MINI_MAGIC_REGISTER\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)"
    r"\s*(?:,\s*(\d+))?\s*\)"
)


class Entry(NamedTuple):
    out_name: str
    group: Optional[int]
    source: str


def _strip_comments(text: str) -> str:
    """把注释替换为空格, 保留字符串/字符字面量与换行."""
    def repl(m: re.Match) -> str:
        token = m.group(0)
        if token.startswith("//") or token.startswith("/*"):
            return re.sub(r"[^\n]", " ", token)
        return token

    return _COMMENT_OR_STRING_RE.sub(repl, text)


def _iter_files(paths: List[str]) -> List[Path]:
    files: List[Path] = []
    seen = set()
    for raw in paths:
        path = Path(raw)
        if not path.exists():
            print(f"[magic] warning: scan path not found: {path}", file=sys.stderr)
            continue
        candidates = [path] if path.is_file() else path.rglob("*")
        for item in candidates:
            if not item.is_file() or item.suffix not in _SCAN_SUFFIXES:
                continue
            if item.name in _SKIP_NAMES:
                continue
            key = item.resolve()
            if key in seen:
                continue
            seen.add(key)
            files.append(item)
    return files


def _collect(paths: List[str]) -> List[Entry]:
    entries: Dict[str, Entry] = {}
    for file_path in _iter_files(paths):
        try:
            text = file_path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        text = _strip_comments(text)
        for m in _REGISTER_RE.finditer(text):
            out_name = m.group(1)
            group = int(m.group(2)) if m.group(2) is not None else None
            entry = Entry(out_name, group, str(file_path))
            previous = entries.get(out_name)
            if previous is not None:
                print(
                    f"[magic] error: duplicate register '{out_name}' in "
                    f"{previous.source} and {file_path}",
                    file=sys.stderr,
                )
                raise SystemExit(1)
            entries[out_name] = entry
    return [entries[name] for name in sorted(entries)]


def _ascii_fold(name: str) -> int:
    """FNV-1a 折叠 ASCII 字节到 24 位, 最后 <<8 后不会越过 uint32."""
    value = 0x811C9DC5
    for byte in name.encode("ascii", errors="ignore"):
        value ^= byte
        value = (value * 0x01000193) & 0xFFFFFFFF
    fold = (value & 0xFFFFFF) or 1
    # 预留 0xFFFFFF00 给命令偏移，避免 +0x18 越过 uint32。
    return fold if fold < 0xFFFFFF else 0xFFFFFE


def _file_key(source: str, root: Optional[str]) -> str:
    """生成可复现的文件标识: 优先用相对 root 的路径, 否则退回文件名."""
    if root:
        try:
            return os.path.relpath(source, root)
        except ValueError:
            pass
    return Path(source).name


def _assign_values(entries: List[Entry], root: Optional[str]) -> List[Tuple[str, int]]:
    used_values: Dict[int, str] = {}
    used_groups: Dict[str, Set[int]] = {}
    result: List[Tuple[str, int]] = []

    # 先登记显式组内号，自动分配时避开它们。
    for entry in entries:
        if entry.group is not None:
            if entry.group > 0xFF:
                raise SystemExit(
                    f"[magic] error: group out of range for '{entry.out_name}': {entry.group}"
                )
            used_groups.setdefault(entry.source, set()).add(entry.group)

    for entry in entries:
        groups = used_groups.setdefault(entry.source, set())
        if entry.group is None:
            group = 0
            while group in groups:
                group += 1
            if group > 0xFF:
                raise SystemExit(f"[magic] error: no free group in {entry.source}")
            groups.add(group)
        else:
            group = entry.group

        fold = _ascii_fold(_file_key(entry.source, root))
        while True:
            value = ((fold & 0xFFFFFF) << 8) | (group & 0xFF)
            if value not in used_values:
                break
            # 文件名折叠值冲突时递增高位，低字节组内号保持不变。
            fold = ((fold + 1) & 0xFFFFFF) or 1
        used_values[value] = entry.out_name
        result.append((entry.out_name, value))

    return result


def _build_cmake(entries: List[Tuple[str, int]]) -> str:
    lines = [
        "# Auto-generated by tools/gen/gen_magic_defs.py — DO NOT EDIT",
        "set(MINI_MAGIC_DEFINITIONS",
    ]
    for name, value in entries:
        lines.append(f'    "MINI_IOTCAL_MAGIC_{name}=0x{value:08X}u"')
    lines.append(")")
    lines.append("")
    return "\n".join(lines)


def _write_if_changed(path: Path, content: str) -> None:
    if path.exists() and path.read_text(encoding="utf-8") == content:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(content, encoding="utf-8", newline="\n")
    tmp.replace(path)


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="扫描 MINI_MAGIC_REGISTER 并生成 CMake 定义")
    parser.add_argument("scan_paths", nargs="+", help="扫描目录或文件")
    parser.add_argument("--output", required=True, help="输出 CMake 片段路径")
    parser.add_argument("--root", default=None, help="文件路径相对该目录折叠 (保证跨机器可复现)")
    args = parser.parse_args(argv)

    entries = _collect(args.scan_paths)
    if not entries:
        print("[magic] error: no MINI_MAGIC_REGISTER(...) found", file=sys.stderr)
        return 1

    values = _assign_values(entries, args.root)
    _write_if_changed(Path(args.output), _build_cmake(values))
    print(f"[magic] {len(values)} registrations -> {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
