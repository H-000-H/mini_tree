"""DTS 编译器: 头文件/宏预处理、语义合并、中断/地址解析与驱动依赖拓扑排序.

功能:
  * 支持 `#include` / `/include/`、`#define` / `#undef`、`#if` / `#elif` / `#ifdef` / `#ifndef` / `#else` / `#endif` 及 `\\` 续行。
  * `-I` 搜索路径下的厂商/SDK C 头文件通过工具链 `cpp -E -P -dM` 提取 `#define` 与 `enum` 并做 `.dtc_cache` 持久化缓存。
  * 处理 `&label` 与 `&{/path}` overlay 合并 (含虚空节点自创生与 `/delete-*` 继承擦除)、多 `compatible` 列表回退匹配及 Kahn 拓扑排序。
注意:
  * dt-bindings 手写宏优先级高于厂商头文件提取宏，不会被覆盖。
  * `status` 为 `"disabled"` / `"reserved"` / `"fail*"` 时均视为禁用节点 (`"okay"` 与 `"ok"` 均为启用)。
"""

from __future__ import annotations

import glob
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from collections import deque
from pathlib import Path
from typing import Any, Dict, List, Optional, Set, Tuple

from .dts_ast import DtsNode, DtsProperty
from .grammar import eval_c_expr, strip_comments_keep_lines
from .parser import merge_dts_node, parse_dts
from .platform import is_platform_node


class DTSCompiler:
    """DTS 编译管线: 预处理 → AST 解析 → Overlay/引用消解 → 驱动匹配与拓扑建图."""

    _CPP_CANDIDATES: Tuple[str, ...] = ('arm-none-eabi-gcc', 'arm-none-eabi-cpp', 'gcc', 'cpp', 'clang')
    _DTS_SUFFIXES: Tuple[str, ...] = ('.dts', '.dtsi', '.overlay')
    _HEADER_SUFFIXES: Tuple[str, ...] = ('.h', '.hpp', '.hh', '.hxx')
    _CPP_ENV_VARS: Tuple[str, ...] = (
        'ARM_NONE_EABI_GCC_PATH',
        'GNUARM_TOOLCHAIN_PATH',
        'ARM_TOOLCHAIN_PATH',
        'GCC_ARM_TOOLCHAIN_DIR',
    )
    _ENUM_BLOCK_RE: re.Pattern = re.compile(r'\benum\b\s*(?:\w+\s*)?\{([^{}]*)\}')

    def __init__(
        self,
        dts_path: str,
        driver_dirs: Optional[List[str]] = None,
        extra_inc_dirs: Optional[List[str]] = None,
        extra_defines: Optional[List[str]] = None,
        out_dir: Optional[Path] = None,
    ) -> None:
        self.dts_path: str = dts_path
        self.out_dir: Optional[Path] = out_dir
        self.board_dir: Path = Path(dts_path).resolve().parent.parent
        self.mini_tree_board_dir: Path = Path(__file__).resolve().parents[2] / 'board'
        self.driver_dirs: List[str] = driver_dirs or []
        self.root: Optional[DtsNode] = None
        self.label_map: Dict[str, DtsNode] = {}
        self.alias_map: Dict[str, DtsNode] = {}
        self.chosen_map: Dict[str, DtsNode] = {}
        self.device_list: List[DtsNode] = []
        self.all_devices: List[DtsNode] = []
        self.driver_map: Dict[str, Tuple[str, str, str]] = {}
        self._driver_strength: Dict[str, bool] = {}
        self.interrupt_controllers: Dict[str, Tuple[DtsNode, int]] = {}
        self.device_irq_info: List[List[Tuple[int, int, int]]] = []
        self._macros: Dict[str, str] = {}
        self._visited: Set[Path] = set()
        self._macro_names: List[str] = []
        self._macro_names_key: Optional[Tuple[int, int]] = None
        self._cpp: Optional[str] = None
        self._cpp_cache_dir: Optional[Path] = None
        self._extra_inc_dirs: List[Path] = [Path(d) for d in (extra_inc_dirs or [])]
        self._extra_defines: List[str] = extra_defines or []
        self._cpp_headers_loaded: Set[Path] = set()
        self._dep_graph: Optional[List[List[int]]] = None
        self._topo_order: Optional[List[int]] = None
        self._deps_cache: Optional[List[List[str]]] = None

        # 预注入命令行 -D NAME[=VAL] 宏，供 DTS 自身 #if/#ifdef 直接消费
        for item in self._extra_defines:
            if '=' in item:
                k, v = item.split('=', 1)
                self._macros[k.strip()] = v.strip()
            elif item.strip():
                self._macros[item.strip()] = '1'

    @staticmethod
    def is_device_disabled(dev: DtsNode) -> bool:
        """按 Devicetree 规范判定节点是否处于非激活态 (disabled / reserved / fail*).

        同时沿父链继承: 任一祖先节点为 disabled/reserved/fail* 时, 整棵子树均视为禁用
        (即使子节点未写 status 或显式写了 okay)，保证禁用总线/父容器后子设备一并裁剪。
        """
        node: Optional[DtsNode] = dev
        while node is not None:
            status_prop = node.get_prop('status')
            if status_prop and status_prop.strings:
                st = status_prop.strings[0].strip().lower()
                if st in ('disabled', 'reserved') or st.startswith('fail'):
                    return True
            node = node.parent
        return False

    def resolve_compatible(self, dev: DtsNode) -> str:
        """从多值 compatible 列表中按序匹配首个已注册驱动，无匹配时返回首项."""
        compat_prop = dev.get_prop('compatible')
        if not compat_prop or not compat_prop.strings:
            return ''
        for c in compat_prop.strings:
            if c in self.driver_map:
                return c
        return compat_prop.strings[0]

    # ───────────────────────── 厂商/普通 C 头文件宏/枚举提取 ─────────────────────────

    @classmethod
    def _is_dts_file(cls, path: Path) -> bool:
        """Devicetree 源文件/片段 (.dts / .dtsi / .overlay)，绝不可送给 cpp -dM 吞掉节点。"""
        return path.suffix.lower() in cls._DTS_SUFFIXES

    @classmethod
    def _is_c_header(cls, path: Path) -> bool:
        """普通 C/C++ 头文件 (.h / .hpp / .hh / .hxx)，只提宏与枚举，不灌入 DTS 解析器。"""
        return path.suffix.lower() in cls._HEADER_SUFFIXES

    def _is_dt_bindings_header(self, path: Path) -> bool:
        """dt-bindings 手写宏头：由内置预处理器解析，优先级高于厂商头文件。"""
        return self._is_c_header(path) and ('dt-bindings' in path.resolve().parts)

    def _is_extra_header(self, path: Path) -> bool:
        return self._is_c_header(path) and not self._is_dt_bindings_header(path)

    def _cpp_inc_dirs_for(self, header_path: Path) -> List[Path]:
        """构造 cpp 搜索路径: 命令行 -I + 当前头文件目录 + board/mini_tree 根目录 (去重保序)."""
        dirs: List[Path] = []
        seen: Set[Path] = set()
        for d in (
            *self._extra_inc_dirs,
            header_path.parent,
            self.board_dir,
            self.mini_tree_board_dir,
        ):
            try:
                rd = d.resolve()
            except OSError:
                continue
            if rd.is_dir() and rd not in seen:
                seen.add(rd)
                dirs.append(rd)
        return dirs

    def _cpp_cache_path(self, header_path: Path, cpp_inc_dirs: List[Path]) -> Optional[Path]:
        if not self.out_dir:
            return None
        try:
            mtime = header_path.stat().st_mtime
        except OSError:
            return None
        if self._cpp_cache_dir is None:
            cache_dir = self.out_dir / '.dtc_cache'
            cache_dir.mkdir(parents=True, exist_ok=True)
            self._cpp_cache_dir = cache_dir
        key_data: Dict[str, Any] = {
            'path': str(header_path.resolve()),
            'mtime': mtime,
            'inc': sorted(str(d) for d in cpp_inc_dirs),
            'def': sorted(self._extra_defines),
            'cpp': self._cpp or '',
        }
        key = hashlib.sha256(json.dumps(key_data, sort_keys=True).encode('utf-8')).hexdigest()
        return self._cpp_cache_dir / f'{key}.json'

    def _load_c_header(self, header_path: Path) -> None:
        """加载 C 头文件: dt-bindings 走高优内置提宏; 其余 .h 走 cpp 提取 #define 与 enum."""
        if self._is_dt_bindings_header(header_path):
            text = header_path.read_text(encoding='utf-8')
            self._preprocess_lines(text, header_path.parent)
            self._extract_enums_from_text(text)
            return

        if not self._extract_header_macros(header_path):
            # 无外部 cpp 时退化为内置提宏 + 枚举提取，且丢弃 C 声明文本，避免污染 DTS 语法树
            text = header_path.read_text(encoding='utf-8')
            self._preprocess_lines(text, header_path.parent)
            self._extract_enums_from_text(text)

    def _extract_header_macros(self, header_path: Path) -> bool:
        """调用工具链 cpp 提取外部 C 头文件的全部 #define 与 enum 常量."""
        if header_path in self._cpp_headers_loaded:
            return True
        if self._cpp is None:
            self._cpp = self._find_cpp()
        cpp = self._cpp
        if cpp is None:
            return False

        cpp_inc_dirs = self._cpp_inc_dirs_for(header_path)
        define_text = ''
        enum_text = ''
        from_cache = False
        cache_path = self._cpp_cache_path(header_path, cpp_inc_dirs)
        if cache_path and cache_path.is_file():
            try:
                data: Dict[str, str] = json.loads(cache_path.read_text(encoding='utf-8'))
                define_text = data.get('define_text', '')
                enum_text = data.get('enum_text', '')
                from_cache = True
            except Exception:
                pass

        if not from_cache:
            inc_args = [f'-I{d}' for d in cpp_inc_dirs] + [f'-D{d}' for d in self._extra_defines]
            cmd_dm = [cpp, '-E', '-P', '-dM', '-x', 'c'] + inc_args + [str(header_path)]
            try:
                proc = subprocess.run(cmd_dm, capture_output=True, text=True, timeout=30, check=False)
                if proc.returncode == 0 or proc.stdout:
                    define_text = proc.stdout
            except (FileNotFoundError, subprocess.TimeoutExpired) as e:
                print(f"[dtc-lite] warning: cpp -dM failed on '{header_path}': {e}", file=sys.stderr)
                return False
            if proc.returncode != 0 and not define_text:
                print(f"[dtc-lite] warning: cpp -dM returned {proc.returncode} on '{header_path}'", file=sys.stderr)
                return False

            cmd_e = [cpp, '-E', '-P', '-x', 'c'] + inc_args + [str(header_path)]
            try:
                proc2 = subprocess.run(cmd_e, capture_output=True, text=True, timeout=30, check=False)
                if proc2.returncode == 0 or proc2.stdout:
                    enum_text = proc2.stdout
            except (FileNotFoundError, subprocess.TimeoutExpired):
                pass

            if cache_path and proc.returncode == 0:
                try:
                    cache_path.write_text(
                        json.dumps({'define_text': define_text, 'enum_text': enum_text}),
                        encoding='utf-8',
                    )
                except Exception:
                    pass

        for line in define_text.splitlines():
            if not line.startswith('#define'):
                continue
            rest = line[7:].lstrip()
            if not rest:
                continue
            i = 0
            while i < len(rest) and (rest[i].isalnum() or rest[i] == '_'):
                i += 1
            if i == 0 or rest[i:].startswith('('):
                continue
            name = rest[:i]
            value = strip_comments_keep_lines(rest[i:]).strip()
            folded = eval_c_expr(value)
            if folded is not None:
                value = f'0x{folded:X}' if folded >= 0 else str(folded)
            if name not in self._macros:
                self._macros[name] = value

        self._extract_enums_from_text(enum_text)
        self._cpp_headers_loaded.add(header_path)
        return True

    def _extract_enums_from_text(self, text: str) -> None:
        if 'enum' not in text:
            return
        t = strip_comments_keep_lines(text)
        for m in self._ENUM_BLOCK_RE.finditer(t):
            cur_val = -1
            for item in m.group(1).split(','):
                item = item.strip()
                if not item:
                    continue
                mm = re.match(r'(\w+)\s*(?:=\s*(.+))?$', item, re.S)
                if not mm:
                    continue
                ename = mm.group(1)
                eexpr = (mm.group(2) or '').strip()
                if eexpr:
                    val = eval_c_expr(self._expand_macro_text(eexpr))
                    cur_val = val if val is not None else (cur_val + 1)
                else:
                    cur_val += 1
                if ename not in self._macros:
                    self._macros[ename] = f'0x{cur_val:X}' if cur_val >= 0 else str(cur_val)

    @staticmethod
    def _cpp_usable(exe: str) -> bool:
        try:
            r = subprocess.run([exe, '--version'], capture_output=True, timeout=3, check=False)
            return r.returncode == 0
        except (OSError, subprocess.TimeoutExpired):
            return False

    @staticmethod
    def _common_toolchain_dirs() -> List[str]:
        dirs: List[str] = []
        if os.name == 'nt':
            roots = [
                os.environ.get('ProgramFiles', r'C:\Program Files'),
                os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
            ]
            for root in roots:
                dirs += glob.glob(os.path.join(root, 'GNU Arm Embedded Toolchain', '*', 'bin'))
                dirs += glob.glob(os.path.join(root, 'Arm GNU Toolchain*', '*', 'bin'))
            dirs += glob.glob(r'C:\ST\STM32CubeCLT*\GNU-tools-for-STM32\bin')
        else:
            dirs += glob.glob('/opt/gcc-arm-none-eabi*/bin')
            dirs += glob.glob('/opt/arm-gnu-toolchain*/bin')
            dirs += glob.glob(os.path.expanduser('~/opt/gcc-arm*/bin'))
        return sorted({d for d in dirs if os.path.isdir(d)}, reverse=True)

    @classmethod
    def _find_cpp(cls) -> Optional[str]:
        for var in cls._CPP_ENV_VARS:
            val = os.environ.get(var)
            if not val:
                continue
            p = Path(val)
            if p.is_file() and cls._cpp_usable(str(p)):
                return str(p)
            for d in (p, p / 'bin'):
                if not d.is_dir():
                    continue
                for c in cls._CPP_CANDIDATES:
                    exe = shutil.which(os.path.join(str(d), c))
                    if exe and cls._cpp_usable(exe):
                        return exe
        extra_dirs = cls._common_toolchain_dirs()
        for c in cls._CPP_CANDIDATES:
            exe = shutil.which(c)
            if exe and cls._cpp_usable(exe):
                return exe
            for d in extra_dirs:
                exe = shutil.which(os.path.join(d, c))
                if exe and cls._cpp_usable(exe):
                    return exe
        return None

    # ───────────────────────── DTS 预处理与宏求值 ─────────────────────────

    def _preprocess(self, text: str) -> str:
        base_dir = Path(self.dts_path).resolve().parent
        result = self._preprocess_lines(text, base_dir)
        return self._eval_angle_value('\n'.join(result))

    def _eval_if_expr(self, expr: str) -> bool:
        """按 C99 预处理器规则计算 #if / #elif 布尔条件 (未定义标识符按 0 处理)."""
        s = strip_comments_keep_lines(expr).strip()
        if not s:
            return False
        s = re.sub(r'\bdefined\s*\(\s*(\w+)\s*\)', lambda m: '1' if m.group(1) in self._macros else '0', s)
        s = re.sub(r'\bdefined\s+(\w+)\b', lambda m: '1' if m.group(1) in self._macros else '0', s)
        s = self._expand_macro_text(s)
        s = re.sub(
            r'\b([A-Za-z_]\w*)\b',
            lambda m: m.group(0) if m.group(1).lower().startswith(('0x', '0b')) else '0',
            s,
        )
        val = eval_c_expr(s)
        return bool(val) if val is not None else False

    def _preprocess_lines(self, text: str, base_dir: Path) -> List[str]:
        # 合并行尾反斜杠续行 (以空格替代续行符, 支持多行 #define)
        joined = re.sub(r'\\\r?\n', ' ', text)
        lines = joined.split('\n')
        out: List[str] = []
        # 栈帧: (this_skipped, parent_skipped, branch_taken)
        skip_stack: List[Tuple[bool, bool, bool]] = []

        def _skipping() -> bool:
            return any(s for s, _, _ in skip_stack)

        for line in lines:
            stripped = line.strip()

            # 1) #include "..." / #include <...> / /include/ "..."
            m_dts_inc = re.match(r'/include/\s+"([^"]+)"', stripped)
            m_c_inc = (
                re.match(r'#include\s+"([^"]+)"', stripped)
                or re.match(r'#include\s+<([^>]+)>', stripped)
            )
            m = m_dts_inc or m_c_inc
            if m and not _skipping():
                inc_path = self._resolve_inc(m.group(1), base_dir)
                if inc_path:
                    if m_dts_inc or self._is_dts_file(inc_path):
                        # Devicetree 片段 (.dts/.dtsi/.overlay 或 /include/): 始终展开进 DTS 文本流
                        out.extend(self._preprocess_lines(inc_path.read_text(encoding='utf-8'), inc_path.parent))
                    elif self._is_c_header(inc_path):
                        # C 头文件 (.h/.hpp): 提取宏与枚举，不污染 DTS 语法树
                        self._load_c_header(inc_path)
                    else:
                        out.extend(self._preprocess_lines(inc_path.read_text(encoding='utf-8'), inc_path.parent))
                continue

            # 2) C 预处理指令 (注意排除 DTS 的 `#address-cells` / `#gpio-cells` 等属性行)
            if stripped.startswith('#') and not re.match(r'^#[A-Za-z0-9_+\-.,]+\s*[=;]', stripped):
                if re.match(r'#\s*pragma\s+once\b', stripped):
                    continue

                m_def = re.match(r'#\s*define\s+(\w+)(?:\s+(.*))?$', stripped)
                if m_def is not None:
                    if not _skipping():
                        name = m_def.group(1)
                        value = strip_comments_keep_lines(m_def.group(2) or '').strip()
                        value = self._expand_macro_text(value)
                        folded = eval_c_expr(value)
                        if folded is not None:
                            value = f'0x{folded:X}' if folded >= 0 else str(folded)
                        self._macros[name] = value
                    continue

                m_und = re.match(r'#\s*undef\s+(\w+)', stripped)
                if m_und is not None:
                    if not _skipping():
                        self._macros.pop(m_und.group(1), None)
                    continue

                m_ifn = re.match(r'#\s*ifndef\s+(\w+)', stripped)
                if m_ifn is not None:
                    parent_sk = _skipping()
                    cond = (not parent_sk) and (m_ifn.group(1) not in self._macros)
                    skip_stack.append((not cond, parent_sk, cond))
                    continue

                m_ifd = re.match(r'#\s*ifdef\s+(\w+)', stripped)
                if m_ifd is not None:
                    parent_sk = _skipping()
                    cond = (not parent_sk) and (m_ifd.group(1) in self._macros)
                    skip_stack.append((not cond, parent_sk, cond))
                    continue

                m_if = re.match(r'#\s*if\b\s+(.*)$', stripped)
                if m_if is not None:
                    parent_sk = _skipping()
                    cond = False if parent_sk else self._eval_if_expr(m_if.group(1))
                    skip_stack.append((not cond, parent_sk, cond))
                    continue

                m_elif = re.match(r'#\s*elif\b\s+(.*)$', stripped)
                if m_elif is not None:
                    if skip_stack:
                        _, parent_sk, taken = skip_stack.pop()
                        if parent_sk or taken:
                            skip_stack.append((True, parent_sk, taken))
                        else:
                            cond = self._eval_if_expr(m_elif.group(1))
                            skip_stack.append((not cond, False, cond))
                    continue

                if re.match(r'#\s*else\b', stripped):
                    if skip_stack:
                        _, parent_sk, taken = skip_stack.pop()
                        if parent_sk or taken:
                            skip_stack.append((True, parent_sk, True))
                        else:
                            skip_stack.append((False, False, True))
                    continue

                if re.match(r'#\s*endif\b', stripped):
                    if skip_stack:
                        skip_stack.pop()
                    continue

                continue

            if _skipping():
                out.append('')
                continue

            out.append(self._replace_macros(line))

        return out

    @staticmethod
    def _replace_word(text: str, name: str, value: str) -> str:
        """整词替换，同时跳过双引号字符串字面量内部的内容."""
        n = len(name)
        if n == 0 or name not in text:
            return text
        out: List[str] = []
        i = 0
        length = len(text)
        while i < length:
            if text[i] == '"':
                j = i + 1
                while j < length:
                    if text[j] == '\\':
                        j += 2
                        continue
                    if text[j] == '"':
                        j += 1
                        break
                    j += 1
                out.append(text[i:j])
                i = j
                continue
            j = text.find(name, i)
            next_quote = text.find('"', i)
            if next_quote != -1 and (j == -1 or next_quote < j):
                out.append(text[i:next_quote])
                i = next_quote
                continue
            if j == -1:
                out.append(text[i:])
                break
            end = j + n
            if (j > 0 and (text[j - 1].isalnum() or text[j - 1] == '_')) or (
                end < length and (text[end].isalnum() or text[end] == '_')
            ):
                out.append(text[i:end])
                i = end
                continue
            out.append(text[i:j])
            out.append(value)
            i = end
        return ''.join(out)

    @staticmethod
    def _tokenize_identifiers(text: str) -> Set[str]:
        tokens: Set[str] = set()
        i = 0
        n = len(text)
        while i < n:
            ch = text[i]
            if ch == '"':
                i += 1
                while i < n:
                    if text[i] == '\\':
                        i += 2
                        continue
                    if text[i] == '"':
                        i += 1
                        break
                    i += 1
            elif ch.isalpha() or ch == '_':
                j = i + 1
                while j < n and (text[j].isalnum() or text[j] == '_'):
                    j += 1
                tokens.add(text[i:j])
                i = j
            elif ch.isdigit():
                j = i + 1
                while j < n and text[j].isalnum():
                    j += 1
                i = j
            else:
                i += 1
        return tokens

    def _expand_macro_text(self, text: str) -> str:
        if not text or not self._macros:
            return text
        key = (id(self._macros), len(self._macros))
        if key != self._macro_names_key:
            self._macro_names = sorted(self._macros, key=lambda n: -len(n))
            self._macro_names_key = key

        for _ in range(16):
            new_text = text
            tokens = self._tokenize_identifiers(new_text)
            for name in self._macro_names:
                val = self._macros.get(name, '')
                if name and val and name in tokens:
                    new_text = self._replace_word(new_text, name, val)
            if new_text == text:
                break
            text = new_text
        return text

    def _replace_macros(self, text: str) -> str:
        return self._eval_angle_value(self._expand_macro_text(text))

    @staticmethod
    def _split_top_level_spaces(s: str) -> List[str]:
        tokens: List[str] = []
        depth = 0
        start = 0
        for i, ch in enumerate(s):
            if ch == '(':
                depth += 1
            elif ch == ')' and depth > 0:
                depth -= 1
            elif ch in (' ', '\n', '\t', '\r') and depth == 0:
                tokens.append(s[start:i])
                start = i + 1
        tokens.append(s[start:])
        return tokens

    def _eval_angle_value(self, text: str) -> str:
        """预折叠 `<...>` 中宏展开产生的无外层括号算术项 (如 `0x10U | 0x01U`)."""
        if '<' not in text:
            return text

        def _replace(m: re.Match) -> str:
            expr = m.group(1).strip()
            if not expr:
                return m.group(0)
            result_tokens: List[str] = []
            for token in self._split_top_level_spaces(expr):
                token = token.strip()
                if not token:
                    continue
                if token.startswith('&'):
                    result_tokens.append(token)
                    continue
                val = eval_c_expr(token)
                if val is not None:
                    result_tokens.append(f'0x{val:X}' if val >= 0 else str(val))
                else:
                    result_tokens.append(token)
            return '<' + ' '.join(result_tokens) + '>' if result_tokens else m.group(0)

        return re.sub(r'<((?:(?:<<|>>)|[^<>])*)>', _replace, text)

    def _resolve_inc(self, name: str, base_dir: Path) -> Optional[Path]:
        candidates: List[Path] = [
            base_dir / name,
            Path.cwd() / name,
            self.board_dir / name,
            self.board_dir / 'dtsi' / name,
            self.mini_tree_board_dir / name,
            self.mini_tree_board_dir / 'dtsi' / name,
        ]
        if name.startswith('dt-bindings/'):
            candidates.insert(0, self.mini_tree_board_dir / name)
            candidates.insert(1, self.board_dir / name)
        for d in self._extra_inc_dirs:
            candidates.append(d / name)
        for p in candidates:
            p = p.resolve()
            if p.is_file():
                if p in self._visited:
                    return None
                self._visited.add(p)
                return p
        msg = (
            f"[dtc-lite] warning: include not found: '{name}' "
            f"(searched {base_dir}, {Path.cwd()}, board={self.board_dir}, "
            f"mini_tree_board={self.mini_tree_board_dir}"
        )
        if self._extra_inc_dirs:
            msg += ", extra -I dirs: " + ', '.join(str(d) for d in self._extra_inc_dirs)
        print(msg + ")", file=sys.stderr)
        return None

    # ───────────────────────── 树合并、引用消解与校验 ─────────────────────────

    def compile(self) -> 'DTSCompiler':
        text = Path(self.dts_path).read_text(encoding='utf-8')
        text = self._preprocess(text)
        self.root = parse_dts(text, self.dts_path)

        self._build_label_map(self.root)
        self._merge_overlays()

        self.label_map.clear()
        self._build_label_map(self.root)
        self._resolve_path_phandles(self.root)

        self._parse_special_nodes()
        self._scan_interrupt_controllers()
        self.device_list = self.root.collect_all_devices()
        self._deduplicate_devices()
        # 记录全量节点(含 disabled, 供 dt_config 生成显式 0 计数与 cpu@0 校验),
        # 但只把 active 节点交给后续表/probe/topological 生成, 实现编译期裁剪。
        self.all_devices = list(self.device_list)
        self.device_list = [d for d in self.device_list if not self.is_device_disabled(d)]
        self._resolve_interrupts()
        self._scan_drivers()
        self._validate_compatibles()
        return self

    def _build_label_map(self, node: DtsNode) -> None:
        if node.label:
            self.label_map[node.label] = node
        for extra in node.extra_labels:
            self.label_map[extra] = node
        for c in node.children:
            self._build_label_map(c)

    def _ensure_node_label(self, node: DtsNode) -> str:
        """为被 `&{/path}` 引用的无 label 节点自动分配唯一 label 以对接 C 表查询."""
        if node.label:
            return node.label
        base = re.sub(r'[^A-Za-z0-9_]', '_', node.path.strip('/')) or 'root'
        cand = f'_path_{base}'
        idx = 1
        while cand in self.label_map and self.label_map[cand] is not node:
            cand = f'_path_{base}_{idx}'
            idx += 1
        node.label = cand
        self.label_map[cand] = node
        return cand

    def _resolve_path_phandles(self, node: DtsNode) -> None:
        """将属性值中的 `&{/path/to/node}` 路径引用归一化为目标节点的 label."""
        if self.root is None:
            return
        for prop in node.props:
            if not prop.phandles:
                continue
            resolved: List[str] = []
            for ph in prop.phandles:
                if ph.startswith('/'):
                    target = self.root.find_node_by_path(ph)
                    if target is None:
                        raise ValueError(
                            f"{self.dts_path}:{prop.line}: unresolved path phandle '&{{{ph}}}'"
                        )
                    resolved.append(self._ensure_node_label(target))
                elif ph in self.label_map:
                    # 若引用的是节点的副 label，归一为主 label 以匹配 C 侧 nodes[i].label
                    target = self.label_map[ph]
                    resolved.append(target.label or ph)
                else:
                    resolved.append(ph)
            prop.phandles = resolved
        for child in node.children:
            self._resolve_path_phandles(child)

    def _merge_overlays(self) -> None:
        """合并 `&label` 与 `&{/path}` overlay 节点；未声明的 `&label` 自动挂入 `/soc`."""
        if self.root is None:
            return
        refs: List[DtsNode] = []
        self._collect_ref_nodes(self.root, refs)

        for ref in refs:
            target: Optional[DtsNode] = None
            if ref.name.startswith('&{') and ref.name.endswith('}'):
                path_str = ref.name[2:-1]
                target = self.root.find_node_by_path(path_str)
                if target is None:
                    raise ValueError(
                        f"{self.dts_path}:{ref.line}: overlay target path '{path_str}' not found"
                    )
            else:
                label = ref.name[1:]
                target = self.label_map.get(label)
                if target is None:
                    if label == 'soc':
                        target = DtsNode('soc', label='soc', parent=self.root, line=ref.line)
                        self.root.children.append(target)
                    else:
                        soc_node = self.root.find_node_by_path('/soc')
                        if not soc_node:
                            soc_node = DtsNode('soc', label='soc', parent=self.root, line=ref.line)
                            self.root.children.append(soc_node)
                        target = DtsNode(label, label=label, parent=soc_node, line=ref.line)
                        soc_node.children.append(target)
                    self.label_map[label] = target

            merge_dts_node(target, ref)
            if ref.parent:
                ref.parent.children = [c for c in ref.parent.children if c is not ref]
            self._build_label_map(target)

    def _collect_ref_nodes(self, node: DtsNode, refs: List[DtsNode]) -> None:
        if node.name.startswith('&'):
            refs.append(node)
        for child in node.children:
            self._collect_ref_nodes(child, refs)

    def _parse_special_nodes(self) -> None:
        if self.root is None:
            return
        for node_path, out_map in (('/aliases', self.alias_map), ('/chosen', self.chosen_map)):
            sp_node = self.root.find_node_by_path(node_path)
            if not sp_node:
                continue
            for prop in sp_node.props:
                if prop.phandles:
                    label = prop.phandles[0]
                    if label in self.label_map:
                        out_map[prop.name] = self.label_map[label]
                elif prop.strings:
                    target = self.root.find_node_by_path(prop.strings[0])
                    if target:
                        out_map[prop.name] = target

    def _deduplicate_devices(self) -> None:
        seen: Set[str] = set()
        unique: List[DtsNode] = []
        for dev in self.device_list:
            if dev.path not in seen:
                seen.add(dev.path)
                unique.append(dev)
        self.device_list = unique

    def _scan_interrupt_controllers(self) -> None:
        def _dfs(node: DtsNode) -> None:
            if node.get_prop('interrupt-controller'):
                cells_prop = node.get_prop('#interrupt-cells')
                cells = cells_prop.ints[0] if cells_prop and cells_prop.ints else 1
                if node.label:
                    self.interrupt_controllers[node.label] = (node, cells)
                for extra in node.extra_labels:
                    self.interrupt_controllers[extra] = (node, cells)
            for child in node.children:
                _dfs(child)

        if self.root:
            _dfs(self.root)

    def _resolve_interrupts(self) -> None:
        self.device_irq_info = [self._resolve_device_interrupts(dev) for dev in self.device_list]

    def _resolve_device_interrupts(self, dev: DtsNode) -> List[Tuple[int, int, int]]:
        prop = dev.get_prop('interrupts')
        if not prop or not prop.ints:
            return []

        parent_label: Optional[str] = None
        ip_prop = dev.get_prop('interrupt-parent')
        if ip_prop and ip_prop.phandles:
            parent_label = ip_prop.phandles[0]
        if not parent_label:
            p = dev.parent
            while p:
                ip_prop = p.get_prop('interrupt-parent')
                if ip_prop and ip_prop.phandles:
                    parent_label = ip_prop.phandles[0]
                    break
                p = p.parent

        cells = 1
        if parent_label and parent_label in self.interrupt_controllers:
            _, cells = self.interrupt_controllers[parent_label]

        ints = prop.ints
        result: List[Tuple[int, int, int]] = []
        for j in range(0, len(ints), cells):
            chunk = ints[j:j + cells]
            if len(chunk) < cells:
                break
            if cells == 1:
                result.append((chunk[0], 0, 0))
            elif cells == 2:
                result.append((chunk[0], chunk[1], 0))
            else:
                result.append((chunk[1], chunk[0], chunk[2]))
        return result

    def _scan_drivers(self) -> None:
        pattern = re.compile(
            r'(DRIVER_REGISTER_WEAK|DRIVER_REGISTER)\s*\(\s*(\w+)\s*,\s*"([^"]+)"\s*,\s*(\w+)\s*,\s*(\w+)\s*\)'
        )
        for drv_entry in self.driver_dirs:
            drv_root = Path(drv_entry)
            if drv_root.is_file():
                candidates = [drv_root]
            elif drv_root.is_dir():
                candidates = sorted(drv_root.rglob('*'))
            else:
                continue
            for path in candidates:
                if not path.is_file() or path.suffix not in ('.c', '.h', '.cpp', '.hpp'):
                    continue
                if path.stat().st_size > 1024 * 1024:
                    continue
                try:
                    content = strip_comments_keep_lines(path.read_text(encoding='utf-8'))
                    resolved_path = path.resolve().as_posix()
                    for m in pattern.finditer(content):
                        reg_macro, drv_name, compat = m.group(1), m.group(2), m.group(3)
                        is_strong = reg_macro == 'DRIVER_REGISTER'
                        prev_strong = self._driver_strength.get(compat)
                        # 强注册永远覆盖弱注册；同强度时后扫描者覆盖先扫描者（外部/上层目录排在内置之后）
                        if prev_strong is True and not is_strong:
                            continue
                        self._driver_strength[compat] = is_strong
                        self.driver_map[compat] = (
                            f"board_driver_probe_{drv_name}",
                            f"board_driver_remove_{drv_name}",
                            resolved_path,
                        )
                except Exception:
                    pass

    def _validate_compatibles(self) -> None:
        errors: List[str] = []
        for dev in self.device_list:
            if dev.parent is None or is_platform_node(dev) or self.is_device_disabled(dev):
                continue
            compat_prop = dev.get_prop('compatible')
            if compat_prop and compat_prop.strings:
                matched = self.resolve_compatible(dev)
                if matched not in self.driver_map:
                    joined = ', '.join(compat_prop.strings)
                    errors.append(
                        f"device '{dev.path}' (compatible=[{joined}]): "
                        f"no driver registered for any compatible string"
                    )
        if errors:
            for e in errors:
                print(f"ERROR: {e}", file=sys.stderr)
            if self.driver_dirs:
                sys.exit(1)

    def _resolve_address_cells(self, node: DtsNode) -> Tuple[int, int]:
        ac, sc = 1, 1
        parent = node.parent
        while parent:
            ac_prop = parent.get_prop('#address-cells')
            if ac_prop and ac_prop.ints:
                ac = ac_prop.ints[0]
                break
            parent = parent.parent
        parent = node.parent
        while parent:
            sc_prop = parent.get_prop('#size-cells')
            if sc_prop and sc_prop.ints:
                sc = sc_prop.ints[0]
                break
            parent = parent.parent
        return ac, sc

    def get_device_deps(self, dev: DtsNode) -> List[str]:
        deps: List[str] = []
        for pname in ('depends-on', 'depends_on'):
            prop = dev.get_prop(pname)
            if prop:
                deps.extend(prop.phandles)
        if dev.parent and dev.parent.name not in ('', 'soc', 'display', 'audio', 'input', 'leds', 'storage'):
            if dev.parent.label:
                deps.append(dev.parent.label)
        return deps

    def _get_deps_cached(self, idx: int) -> List[str]:
        if self._deps_cache is None:
            self._deps_cache = [self.get_device_deps(dev) for dev in self.device_list]
        return self._deps_cache[idx]

    def topological_sort(self) -> List[int]:
        if self._topo_order is not None:
            return self._topo_order

        n = len(self.device_list)
        label_to_idx: Dict[str, int] = {}
        for i, dev in enumerate(self.device_list):
            if dev.label:
                label_to_idx[dev.label] = i
            for extra in dev.extra_labels:
                label_to_idx[extra] = i

        graph: List[List[int]] = [[] for _ in range(n)]
        in_degree: List[int] = [0] * n

        for i in range(n):
            dep_indices = {label_to_idx[d] for d in self._get_deps_cached(i) if d in label_to_idx}
            for di in dep_indices:
                graph[di].append(i)
                in_degree[i] += 1

        self._dep_graph = graph
        queue: deque[int] = deque(i for i in range(n) if in_degree[i] == 0)
        result: List[int] = []

        while queue:
            node = queue.popleft()
            result.append(node)
            for neighbor in graph[node]:
                in_degree[neighbor] -= 1
                if in_degree[neighbor] == 0:
                    queue.append(neighbor)

        if len(result) != n:
            cycle_nodes = [self.device_list[i].path for i in range(n) if in_degree[i] > 0]
            raise RuntimeError(f"Circular dependency detected among devices: {cycle_nodes}")

        self._topo_order = result
        return result

    def _build_dep_graph(self) -> Tuple[List[List[int]], Dict[int, int]]:
        order = self.topological_sort()
        assert self._dep_graph is not None
        order_idx = {dev: pos for pos, dev in enumerate(order)}
        return self._dep_graph, order_idx

    def compute_direct_children_tables(self) -> Dict[int, List[int]]:
        graph, order_idx = self._build_dep_graph()
        return {
            i: sorted(direct, key=lambda x: order_idx.get(x, x))
            for i, direct in enumerate(graph)
            if direct
        }

    def compute_cascade_tables(self) -> Dict[int, List[int]]:
        graph, order_idx = self._build_dep_graph()
        n = len(self.device_list)
        order = self.topological_sort()

        cascade_sets: List[Optional[Set[int]]] = [None] * n
        for node in reversed(order):
            visited: Set[int] = set()
            for child in graph[node]:
                visited.add(child)
                child_cascade = cascade_sets[child]
                if child_cascade:
                    visited.update(child_cascade)
            cascade_sets[node] = visited

        return {
            i: sorted(s, key=lambda x: order_idx.get(x, x))
            for i, s in enumerate(cascade_sets)
            if s
        }
