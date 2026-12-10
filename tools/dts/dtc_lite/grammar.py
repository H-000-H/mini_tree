"""纯标准库 DTS 词法分词器与 C 整型常量表达式求值器.

功能:
  * tokenize(): 将 DTS 源码切分为带精确 (line, col) 的 Token 流，零第三方库依赖。
  * eval_c_expr(): 纯递归下降计算 C 整型常量表达式 (含三元、逻辑、比较、位运算、算术)，
    供 DTS cell `<(expr)>` 与预处理器 `#if`/`#define` 常量折叠共用，不使用内建 eval()。
注意:
  * 剥离注释时将非换行字符替换为空格，确保后续所有 Token 的行列号与源文件完全一致。
  * 单元地址独立词法化为 AT_ADDR (`@40004c00` / `@1,76`)，避免无 0x 前缀的十六进制地址被拆碎。
"""

from __future__ import annotations

import bisect
import re
from typing import List, NamedTuple, Optional


class Token(NamedTuple):
    kind: str
    value: str
    line: int
    col: int


# 保留字符串字面量原样，仅把 // 与 /* */ 注释中的非换行字符替换为空格以保持行列对齐
_COMMENT_CLEAN_RE = re.compile(
    r'"(?:[^"\\]|\\.)*"'
    r"|'(?:[^'\\]|\\.)*'"
    r'|(//[^\n]*|/\*[\s\S]*?\*/)',
)

_TOKEN_SPEC = [
    ('WS',           r'[ \t\r\n]+'),
    ('DIRECTIVE',    r'/(?:dts-v1|delete-node|delete-property|omit-if-no-ref|bits|memreserve|plugin)/'),
    ('PHANDLE_PATH', r'&\{\s*[^}\s]+\s*\}'),
    ('BYTESTRING',   r'\[[0-9a-fA-F\s]*\]'),
    ('STRING',       r'"(?:[^"\\]|\\.)*"'),
    ('CHAR',         r"'(?:[^'\\]|\\.)+'"),
    ('AT_ADDR',      r'@[0-9A-Za-z_,+.\-]+'),
    ('LSHIFT',       r'<<'),
    ('RSHIFT',       r'>>'),
    ('LE',           r'<='),
    ('GE',           r'>='),
    ('EQEQ',         r'=='),
    ('NE',           r'!='),
    ('LAND',         r'&&'),
    ('LOR',          r'\|\|'),
    ('INT',          r'(?:0[xX][0-9a-fA-F]+|0[bB][01]+|\d+)[uUlL]*'),
    ('IDENT',        r'#?[A-Za-z_](?:,[A-Za-z0-9_]|[A-Za-z0-9_+\-.])*'),
    ('LBRACE',       r'\{'),
    ('RBRACE',       r'\}'),
    ('LPAREN',       r'\('),
    ('RPAREN',       r'\)'),
    ('LANGLE',       r'<'),
    ('RANGLE',       r'>'),
    ('SEMI',         r';'),
    ('COLON',        r':'),
    ('COMMA',        r','),
    ('EQ',           r'='),
    ('AMP',          r'&'),
    ('PIPE',         r'\|'),
    ('CARET',        r'\^'),
    ('TILDE',        r'~'),
    ('BANG',         r'!'),
    ('PLUS',         r'\+'),
    ('MINUS',        r'-'),
    ('STAR',         r'\*'),
    ('SLASH',        r'/'),
    ('PERCENT',      r'%'),
    ('QUESTION',     r'\?'),
    ('POUND',        r'#'),
    ('MISMATCH',     r'.'),
]

_MASTER_RE = re.compile('|'.join(f'(?P<{name}>{pat})' for name, pat in _TOKEN_SPEC))

_C_CAST_RE = re.compile(
    r'\(\s*(?:u?int(?:8|16|32|64)_t|size_t|uintptr_t|intptr_t|'
    r'(?:unsigned|signed)\s+(?:long\s+long|long|short|char|int)|'
    r'unsigned|signed|long\s+long|long|short|char|int)\s*\)'
)


def strip_comments_keep_lines(text: str) -> str:
    """移除 C 行/块注释但保留换行与字符偏移."""
    def _repl(m: re.Match) -> str:
        comment = m.group(1)
        if comment is None:
            return m.group(0)
        return re.sub(r'[^\n]', ' ', comment)

    return _COMMENT_CLEAN_RE.sub(_repl, text)


def decode_c_escapes(raw: str) -> str:
    """解码字符串或字符字面量中的标准 C 转义序列."""
    out: List[str] = []
    idx = 0
    n = len(raw)
    mapping = {
        'n': '\n', 'r': '\r', 't': '\t', '0': '\0',
        '\\': '\\', '"': '"', "'": "'", 'a': '\a', 'b': '\b', 'f': '\f', 'v': '\v',
    }
    while idx < n:
        ch = raw[idx]
        if ch != '\\':
            out.append(ch)
            idx += 1
            continue
        idx += 1
        if idx >= n:
            break
        esc = raw[idx]
        if esc == 'x' and idx + 2 < n:
            hex_part = raw[idx + 1:idx + 3]
            if all(c in '0123456789abcdefABCDEF' for c in hex_part):
                out.append(chr(int(hex_part, 16)))
                idx += 3
                continue
        out.append(mapping.get(esc, esc))
        idx += 1
    return ''.join(out)


def parse_int_literal(raw: str) -> int:
    """解析带可选 U/L 后缀及十/十六/二/八进制的 C 整数字面量."""
    s = raw.rstrip('uUlL')
    if s.startswith(('0x', '0X')):
        return int(s, 16)
    if s.startswith(('0b', '0B')):
        return int(s, 2)
    if len(s) > 1 and s.startswith('0') and all(c in '01234567' for c in s):
        return int(s, 8)
    return int(s, 10)


def parse_char_literal(raw: str) -> int:
    """解析单引号字符字面量 (如 'A' 或 '\\n') 为整数码点."""
    decoded = decode_c_escapes(raw[1:-1])
    if len(decoded) != 1:
        raise ValueError(f"invalid character literal {raw!r}")
    return ord(decoded)


def tokenize(text: str, filename: str = '<dts>') -> List[Token]:
    """将 DTS 源码词法分析为末尾含 EOF 的 Token 列表."""
    cleaned = strip_comments_keep_lines(text)
    line_starts = [0]
    for m_nl in re.finditer(r'\n', cleaned):
        line_starts.append(m_nl.end())

    tokens: List[Token] = []
    for m in _MASTER_RE.finditer(cleaned):
        kind = m.lastgroup or 'MISMATCH'
        if kind == 'WS':
            continue
        pos = m.start()
        line_idx = bisect.bisect_right(line_starts, pos) - 1
        line = line_idx + 1
        col = pos - line_starts[line_idx] + 1
        val = m.group()

        if kind == 'MISMATCH':
            raise SyntaxError(f"{filename}:{line}:{col}: unexpected character {val!r}")
        if kind == 'PHANDLE_PATH':
            val = val[2:-1].strip()
        elif kind == 'BYTESTRING':
            val = val[1:-1]
        elif kind == 'AT_ADDR':
            val = val[1:]
        tokens.append(Token(kind, val, line, col))

    eof_line = len(line_starts)
    eof_col = len(cleaned) - line_starts[-1] + 1
    tokens.append(Token('EOF', '', eof_line, eof_col))
    return tokens


# ---------------------------------------------------------------------------
# 纯标准库 C 整型常量表达式递归下降求值器 (替代 eval)
# ---------------------------------------------------------------------------

class CExprEvaluator:
    """在给定的 Token 流区间上按 C99 运算符优先级求值整型常量表达式."""

    def __init__(self, tokens: List[Token], pos: int = 0) -> None:
        self.tokens = tokens
        self.pos = pos

    def _peek(self) -> Token:
        return self.tokens[self.pos]

    def _advance(self) -> Token:
        tok = self.tokens[self.pos]
        self.pos += 1
        return tok

    def parse_expr(self) -> int:
        return self._parse_ternary()

    def _parse_ternary(self) -> int:
        cond = self._parse_lor()
        if self._peek().kind == 'QUESTION':
            self._advance()
            true_val = self._parse_ternary()
            if self._peek().kind != 'COLON':
                t = self._peek()
                raise ValueError(f"expected ':' in ternary expression at {t.line}:{t.col}")
            self._advance()
            false_val = self._parse_ternary()
            return true_val if cond != 0 else false_val
        return cond

    def _parse_lor(self) -> int:
        left = self._parse_land()
        while self._peek().kind == 'LOR':
            self._advance()
            right = self._parse_land()
            left = 1 if (left != 0 or right != 0) else 0
        return left

    def _parse_land(self) -> int:
        left = self._parse_bitor()
        while self._peek().kind == 'LAND':
            self._advance()
            right = self._parse_bitor()
            left = 1 if (left != 0 and right != 0) else 0
        return left

    def _parse_bitor(self) -> int:
        left = self._parse_bitxor()
        while self._peek().kind == 'PIPE':
            self._advance()
            left |= self._parse_bitxor()
        return left

    def _parse_bitxor(self) -> int:
        left = self._parse_bitand()
        while self._peek().kind == 'CARET':
            self._advance()
            left ^= self._parse_bitand()
        return left

    def _parse_bitand(self) -> int:
        left = self._parse_equality()
        while self._peek().kind == 'AMP':
            self._advance()
            left &= self._parse_equality()
        return left

    def _parse_equality(self) -> int:
        left = self._parse_relational()
        while self._peek().kind in ('EQEQ', 'NE'):
            op = self._advance().kind
            right = self._parse_relational()
            left = int(left == right) if op == 'EQEQ' else int(left != right)
        return left

    def _parse_relational(self) -> int:
        left = self._parse_shift()
        while self._peek().kind in ('LANGLE', 'RANGLE', 'LE', 'GE'):
            op = self._advance().kind
            right = self._parse_shift()
            if op == 'LANGLE':
                left = int(left < right)
            elif op == 'RANGLE':
                left = int(left > right)
            elif op == 'LE':
                left = int(left <= right)
            else:
                left = int(left >= right)
        return left

    def _parse_shift(self) -> int:
        left = self._parse_additive()
        while self._peek().kind in ('LSHIFT', 'RSHIFT'):
            op = self._advance().kind
            right = self._parse_additive()
            if right < 0 or right > 64:
                raise ValueError("shift count out of range")
            left = (left << right) if op == 'LSHIFT' else (left >> right)
        return left

    def _parse_additive(self) -> int:
        left = self._parse_multiplicative()
        while self._peek().kind in ('PLUS', 'MINUS'):
            op = self._advance().kind
            right = self._parse_multiplicative()
            left = (left + right) if op == 'PLUS' else (left - right)
        return left

    def _parse_multiplicative(self) -> int:
        left = self._parse_unary()
        while self._peek().kind in ('STAR', 'SLASH', 'PERCENT'):
            op = self._advance().kind
            right = self._parse_unary()
            if op == 'STAR':
                left *= right
            else:
                if right == 0:
                    raise ZeroDivisionError("division by zero in constant expression")
                # 对齐 C 向零截断整除语义
                quot = int(left / right)
                left = quot if op == 'SLASH' else (left - quot * right)
        return left

    def _parse_unary(self) -> int:
        tok = self._peek()
        if tok.kind == 'PLUS':
            self._advance()
            return +self._parse_unary()
        if tok.kind == 'MINUS':
            self._advance()
            return -self._parse_unary()
        if tok.kind == 'TILDE':
            self._advance()
            return ~self._parse_unary()
        if tok.kind == 'BANG':
            self._advance()
            return 1 if self._parse_unary() == 0 else 0
        if tok.kind == 'LPAREN':
            self._advance()
            val = self.parse_expr()
            if self._peek().kind != 'RPAREN':
                t = self._peek()
                raise ValueError(f"unclosed '(' at {t.line}:{t.col}")
            self._advance()
            return val
        if tok.kind == 'INT':
            self._advance()
            return parse_int_literal(tok.value)
        if tok.kind == 'CHAR':
            self._advance()
            return parse_char_literal(tok.value)
        raise ValueError(f"unexpected token {tok.value!r} ({tok.kind}) in expression at {tok.line}:{tok.col}")


def eval_c_expr(expr: str) -> Optional[int]:
    """求值字符串形式的 C 整型常量表达式，含未展开符号或非法语法时返回 None."""
    if not expr:
        return None
    cleaned = strip_comments_keep_lines(expr)
    cleaned = _C_CAST_RE.sub(' ', cleaned).strip()
    if not cleaned:
        return None
    try:
        toks = tokenize(cleaned, '<expr>')
        if toks[0].kind == 'EOF':
            return None
        ev = CExprEvaluator(toks, 0)
        val = ev.parse_expr()
        if ev._peek().kind != 'EOF':
            return None
        return val
    except Exception:
        return None
