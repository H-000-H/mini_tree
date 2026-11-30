"""纯标准库递归下降 DTS 解析器 — 构建 DtsNode AST.

功能:
  * 对外保持 `parse_dts(text, filename) -> DtsNode` 签名不变。
  * 支持标准及常见 Linux DTS 语法:
    - `/dts-v1/;`、`/plugin/;`、`/memreserve/ <addr> <size>;`、`/omit-if-no-ref/`
    - 根节点 `/ { }`、路径根 `/chosen { }`、overlay `&label { }` 与 `&{/path} { }`
    - 单节点多 label (`l1: l2: node@40004c00 { }`)、无 0x 十六进制及逗号单元地址 (`@1,76`)
    - 属性值: 字符串 (含相邻字面量自动拼接)、`<...>` cell 列表 (含 `(expr)` 算术/位运算、
      字符 `'A'`、`&label`、`&{/path}`)、`/bits/ 8|16|32|64 <...>`、`[00 11 aa]` 字节流
    - 顶层与节点/overlay 内部的 `/delete-node/` 和 `/delete-property/`
注意:
  * `<...>` 内出现未展开的裸标识符会立即抛出带行列号的 ValueError，防止漏配头文件时静默产出空值。
  * overlay 内的 `/delete-*` 会记录到节点 `deleted_*` 列表，待 compiler 合并至目标节点时生效。
"""

from __future__ import annotations

import re
from typing import Any, List, Optional, Tuple

from .dts_ast import DtsNode, DtsProperty
from .grammar import (
    CExprEvaluator,
    Token,
    decode_c_escapes,
    parse_char_literal,
    parse_int_literal,
    tokenize,
)


def merge_dts_node(target: DtsNode, src: DtsNode) -> None:
    """将 src 的删除指令、属性与子节点按顺序合并到 target."""
    for del_prop in src.deleted_props:
        target.props = [p for p in target.props if p.name != del_prop]
    for kind, val in src.deleted_nodes:
        apply_delete_node_local(target, kind, val)

    if src.label and not target.label:
        target.label = src.label
    for extra in src.extra_labels:
        if extra != target.label and extra not in target.extra_labels:
            target.extra_labels.append(extra)
    if src.label and target.label and src.label != target.label:
        if src.label not in target.extra_labels:
            target.extra_labels.append(src.label)

    for prop in src.props:
        existing = target.get_prop(prop.name)
        if existing:
            existing.strings = list(prop.strings)
            existing.ints = list(prop.ints)
            existing.phandles = list(prop.phandles)
            existing.line = prop.line
        else:
            target.props.append(prop)

    for child in src.children:
        existing_child = target.find_child(child.name)
        if existing_child:
            merge_dts_node(existing_child, child)
        else:
            child.parent = target
            target.children.append(child)


def apply_delete_node_local(parent: DtsNode, kind: str, value: Any) -> None:
    """在 parent 作用域执行单层或相对路径节点删除."""
    if kind == 'label':
        parent.children = [
            c for c in parent.children
            if c.label != value and value not in c.extra_labels
        ]
    elif kind == 'name':
        parent.children = [c for c in parent.children if c.name != value]
    elif kind == 'path':
        parts: List[str] = value if isinstance(value, list) else [p for p in str(value).split('/') if p]
        node: Optional[DtsNode] = parent
        for idx, part in enumerate(parts):
            if node is None:
                break
            if idx == len(parts) - 1:
                node.children = [c for c in node.children if c.name != part]
            else:
                node = node.find_child(part)


def _apply_delete_node_recursive(root: DtsNode, kind: str, value: Any) -> None:
    if kind == 'label':
        root.children = [
            c for c in root.children
            if c.label != value and value not in c.extra_labels
        ]
        for child in root.children:
            _apply_delete_node_recursive(child, kind, value)
    elif kind == 'name':
        root.children = [c for c in root.children if c.name != value]
        for child in root.children:
            _apply_delete_node_recursive(child, kind, value)
    elif kind == 'path':
        apply_delete_node_local(root, 'path', value)


def _delete_prop_recursive(node: DtsNode, name: str) -> None:
    node.props = [p for p in node.props if p.name != name]
    for child in node.children:
        _delete_prop_recursive(child, name)


class _DtsParser:
    """基于 LL(2) 向前看的递归下降解析器."""

    def __init__(self, tokens: List[Token], filename: str) -> None:
        self.tokens = tokens
        self.filename = filename
        self.pos = 0

    def _peek(self, offset: int = 0) -> Token:
        idx = self.pos + offset
        if idx >= len(self.tokens):
            return self.tokens[-1]
        return self.tokens[idx]

    def _advance(self) -> Token:
        tok = self.tokens[self.pos]
        if tok.kind != 'EOF':
            self.pos += 1
        return tok

    def _expect(self, kind: str) -> Token:
        tok = self._peek()
        if tok.kind != kind:
            raise SyntaxError(
                f"{self.filename}:{tok.line}:{tok.col}: expected {kind}, got {tok.value!r} ({tok.kind})"
            )
        return self._advance()

    def _eat_optional_semi(self) -> None:
        if self._peek().kind == 'SEMI':
            self._advance()

    def _parse_prop_or_ident_name(self) -> Tuple[str, int]:
        tok = self._peek()
        if tok.kind == 'POUND':
            self._advance()
            id_tok = self._expect('IDENT')
            return f'#{id_tok.value}', tok.line
        id_tok = self._expect('IDENT')
        return id_tok.value, id_tok.line

    def parse(self) -> DtsNode:
        root = DtsNode('', line=1)
        has_root = False

        while self._peek().kind != 'EOF':
            self._skip_omit_if_no_ref()
            tok = self._peek()
            if tok.kind == 'EOF':
                break

            if tok.kind == 'SEMI':
                self._advance()
                continue

            if tok.kind == 'DIRECTIVE':
                if tok.value in ('/dts-v1/', '/plugin/'):
                    self._advance()
                    self._eat_optional_semi()
                    continue
                if tok.value == '/memreserve/':
                    self._advance()
                    self._parse_memreserve_arg()
                    self._parse_memreserve_arg()
                    self._eat_optional_semi()
                    continue
                if tok.value == '/delete-node/':
                    self._advance()
                    kind, val = self._parse_delete_target()
                    self._eat_optional_semi()
                    _apply_delete_node_recursive(root, kind, val)
                    continue
                if tok.value == '/delete-property/':
                    self._advance()
                    pname, _ = self._parse_prop_or_ident_name()
                    self._eat_optional_semi()
                    _delete_prop_recursive(root, pname)
                    continue

            # 顶层可选 label 前缀 (如 my_alias: &spi0 { ... };)
            labels = self._collect_labels()
            tok = self._peek()

            if tok.kind == 'SLASH':
                self._advance()
                has_root = True
                if self._peek().kind == 'IDENT':
                    seg = self._advance().value
                    if self._peek().kind == 'AT_ADDR':
                        seg = f"{seg}@{self._advance().value}"
                    node = self._parse_node_block(seg, labels, tok.line)
                    existing = root.find_child(seg)
                    if existing:
                        merge_dts_node(existing, node)
                    else:
                        node.parent = root
                        root.children.append(node)
                else:
                    node = self._parse_node_block('', labels, tok.line)
                    merge_dts_node(root, node)
                continue

            if tok.kind in ('AMP', 'PHANDLE_PATH'):
                overlay_name = self._parse_overlay_ref()
                node = self._parse_node_block(overlay_name, labels, tok.line)
                node.parent = root
                root.children.append(node)
                continue

            raise SyntaxError(
                f"{self.filename}:{tok.line}:{tok.col}: unexpected top-level token {tok.value!r}"
            )

        if not has_root and not root.children:
            raise SyntaxError(f'{self.filename}: missing root or overlay node')
        return root

    def _parse_memreserve_arg(self) -> int:
        tok = self._peek()
        if tok.kind == 'LPAREN':
            return self._parse_paren_expr()
        if tok.kind == 'INT':
            return parse_int_literal(self._advance().value)
        raise SyntaxError(
            f"{self.filename}:{tok.line}:{tok.col}: invalid /memreserve/ argument {tok.value!r}"
        )

    def _skip_omit_if_no_ref(self) -> None:
        while self._peek().kind == 'DIRECTIVE' and self._peek().value == '/omit-if-no-ref/':
            self._advance()

    def _collect_labels(self) -> List[str]:
        labels: List[str] = []
        while True:
            self._skip_omit_if_no_ref()
            if self._peek().kind == 'IDENT' and self._peek(1).kind == 'COLON':
                lbl = self._advance().value
                self._advance()  # COLON
                labels.append(lbl)
            else:
                break
        self._skip_omit_if_no_ref()
        return labels

    def _parse_overlay_ref(self) -> str:
        tok = self._peek()
        if tok.kind == 'PHANDLE_PATH':
            path = self._advance().value
            return f'&{{{path}}}'
        self._expect('AMP')
        target = self._expect('IDENT').value
        return f'&{target}'

    def _parse_node_block(self, name: str, labels: List[str], line: int) -> DtsNode:
        primary = labels[0] if labels else None
        node = DtsNode(name, label=primary, line=line)
        if len(labels) > 1:
            node.extra_labels.extend(labels[1:])

        self._expect('LBRACE')
        while self._peek().kind not in ('RBRACE', 'EOF'):
            self._skip_omit_if_no_ref()
            tok = self._peek()
            if tok.kind == 'RBRACE':
                break
            if tok.kind == 'SEMI':
                self._advance()
                continue

            if tok.kind == 'DIRECTIVE':
                if tok.value == '/delete-node/':
                    self._advance()
                    kind, val = self._parse_delete_target()
                    self._eat_optional_semi()
                    apply_delete_node_local(node, kind, val)
                    node.deleted_nodes.append((kind, val))
                    continue
                if tok.value == '/delete-property/':
                    self._advance()
                    pname, _ = self._parse_prop_or_ident_name()
                    self._eat_optional_semi()
                    node.props = [p for p in node.props if p.name != pname]
                    if pname not in node.deleted_props:
                        node.deleted_props.append(pname)
                    continue

            item_labels = self._collect_labels()
            name_str, item_line = self._parse_prop_or_ident_name()

            # 判断子节点 vs 属性: 后跟 @addr 或 { 即为子节点
            if self._peek().kind == 'AT_ADDR':
                addr = self._advance().value
                child = self._parse_node_block(f'{name_str}@{addr}', item_labels, item_line)
                child.parent = node
                node.children.append(child)
                continue
            if self._peek().kind == 'LBRACE':
                child = self._parse_node_block(name_str, item_labels, item_line)
                child.parent = node
                node.children.append(child)
                continue

            # 属性: boolean (`prop;`) 或键值 (`prop = ...;`)
            prop = self._parse_property_tail(name_str, item_line)
            existing = node.get_prop(prop.name)
            if existing:
                existing.strings = prop.strings
                existing.ints = prop.ints
                existing.phandles = prop.phandles
                existing.line = prop.line
            else:
                node.props.append(prop)

        self._expect('RBRACE')
        self._eat_optional_semi()
        return node

    def _parse_property_tail(self, name: str, line: int) -> DtsProperty:
        prop = DtsProperty(name, line=line)
        if self._peek().kind == 'SEMI':
            self._advance()
            prop.strings = ['true']
            return prop

        self._expect('EQ')
        while True:
            self._parse_one_prop_value(prop)
            if self._peek().kind == 'COMMA':
                self._advance()
                continue
            break
        self._expect('SEMI')
        return prop

    def _parse_one_prop_value(self, prop: DtsProperty) -> None:
        tok = self._peek()

        # 1) 字符串字面量 (支持 C 风格相邻字符串自动拼接: "a" "b" -> "ab")
        if tok.kind == 'STRING':
            parts: List[str] = []
            while self._peek().kind == 'STRING':
                raw = self._advance().value
                parts.append(decode_c_escapes(raw[1:-1]))
            prop.strings.append(''.join(parts))
            return

        # 2) 可选 `/bits/ N` 修饰的 `< ... >` cell 数组
        bits = 32
        if tok.kind == 'DIRECTIVE' and tok.value == '/bits/':
            self._advance()
            b_tok = self._expect('INT')
            bits = parse_int_literal(b_tok.value)
            if bits not in (8, 16, 32, 64):
                raise SyntaxError(
                    f"{self.filename}:{b_tok.line}:{b_tok.col}: unsupported /bits/ width {bits}"
                )
            tok = self._peek()

        if tok.kind == 'LANGLE':
            self._advance()
            while self._peek().kind not in ('RANGLE', 'EOF'):
                self._parse_cell_item(prop, bits)
            self._expect('RANGLE')
            return

        # 3) 字节数组 `[ 00 11 aa ff ]` 或 `[0011aaff]`
        if tok.kind == 'BYTESTRING':
            raw_hex = re.sub(r'\s+', '', self._advance().value)
            if len(raw_hex) % 2 != 0:
                raise SyntaxError(
                    f"{self.filename}:{tok.line}:{tok.col}: bytestring must have an even number of hex digits"
                )
            for idx in range(0, len(raw_hex), 2):
                prop.ints.append(int(raw_hex[idx:idx + 2], 16))
            return

        # 4) 裸 phandle 引用 (`&label` 或 `&{/path}`)
        if tok.kind == 'PHANDLE_PATH':
            prop.phandles.append(self._advance().value)
            return
        if tok.kind == 'AMP':
            self._advance()
            prop.phandles.append(self._expect('IDENT').value)
            return

        # 5) 裸整数或括号表达式
        if tok.kind == 'LPAREN':
            prop.ints.append(self._parse_paren_expr())
            return
        if tok.kind in ('INT', 'PLUS', 'MINUS', 'TILDE'):
            prop.ints.append(self._parse_signed_int())
            return

        raise SyntaxError(
            f"{self.filename}:{tok.line}:{tok.col}: unexpected property value {tok.value!r}"
        )

    def _append_int_with_bits(self, prop: DtsProperty, val: int, bits: int) -> None:
        if bits == 64:
            u64 = val & 0xFFFFFFFFFFFFFFFF
            prop.ints.append((u64 >> 32) & 0xFFFFFFFF)
            prop.ints.append(u64 & 0xFFFFFFFF)
        elif bits in (8, 16):
            prop.ints.append(val & ((1 << bits) - 1))
        else:
            prop.ints.append(val)

    def _parse_cell_item(self, prop: DtsProperty, bits: int) -> None:
        tok = self._peek()
        if tok.kind == 'PHANDLE_PATH':
            prop.phandles.append(self._advance().value)
            return
        if tok.kind == 'AMP':
            self._advance()
            prop.phandles.append(self._expect('IDENT').value)
            return
        if tok.kind == 'LPAREN':
            val = self._parse_paren_expr()
            self._append_int_with_bits(prop, val, bits)
            return
        if tok.kind == 'CHAR':
            val = parse_char_literal(self._advance().value)
            self._append_int_with_bits(prop, val, bits)
            return
        if tok.kind in ('INT', 'PLUS', 'MINUS', 'TILDE'):
            val = self._parse_signed_int()
            self._append_int_with_bits(prop, val, bits)
            return
        if tok.kind == 'IDENT':
            raise ValueError(
                f"{self.filename}:{tok.line}:{tok.col}: unresolved identifier '{tok.value}' inside <...>; "
                f"macro not expanded — check #include <dt-bindings/...> and -I paths"
            )
        raise SyntaxError(
            f"{self.filename}:{tok.line}:{tok.col}: unexpected token {tok.value!r} inside <...>"
        )

    def _parse_signed_int(self) -> int:
        tok = self._peek()
        if tok.kind == 'PLUS':
            self._advance()
            return +self._parse_signed_int()
        if tok.kind == 'MINUS':
            self._advance()
            return -self._parse_signed_int()
        if tok.kind == 'TILDE':
            self._advance()
            return ~self._parse_signed_int()
        if tok.kind == 'LPAREN':
            return self._parse_paren_expr()
        int_tok = self._expect('INT')
        return parse_int_literal(int_tok.value)

    def _parse_paren_expr(self) -> int:
        start_tok = self._peek()
        try:
            ev = CExprEvaluator(self.tokens, self.pos)
            val = ev._parse_unary()  # 精确消费一对完整匹配的 (...)
            self.pos = ev.pos
            return val
        except (ValueError, ZeroDivisionError) as exc:
            raise SyntaxError(
                f"{self.filename}:{start_tok.line}:{start_tok.col}: invalid cell expression: {exc}"
            ) from exc

    def _parse_delete_target(self) -> Tuple[str, Any]:
        tok = self._peek()
        if tok.kind == 'PHANDLE_PATH':
            raw_path = self._advance().value
            return 'path', [p for p in raw_path.split('/') if p]
        if tok.kind == 'AMP':
            self._advance()
            return 'label', self._expect('IDENT').value
        if tok.kind == 'SLASH':
            parts: List[str] = []
            while self._peek().kind == 'SLASH':
                self._advance()
                if self._peek().kind != 'IDENT':
                    break
                seg = self._advance().value
                if self._peek().kind == 'AT_ADDR':
                    seg = f"{seg}@{self._advance().value}"
                parts.append(seg)
            return 'path', parts
        name = self._expect('IDENT').value
        if self._peek().kind == 'AT_ADDR':
            name = f"{name}@{self._advance().value}"
        return 'name', name


def parse_dts(text: str, filename: str = '<dts>') -> DtsNode:
    """将预处理后的 DTS 源码解析为 DtsNode 根节点."""
    tokens = tokenize(text, filename)
    return _DtsParser(tokens, filename).parse()
