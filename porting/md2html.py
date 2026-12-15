#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""PORTING_GUIDE.md -> 自包含单文件 HTML（零依赖，仅标准库）。

用法：python3 porting/md2html.py
产物：porting/PORTING_GUIDE.html —— 左侧目录、搜索、锚点跳转、代码高亮，
      无 CDN / 无外部字体，离线双击即用，可直接分享。
"""
import html
import re
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
SRC = HERE / "PORTING_GUIDE.md"
DST = HERE / "PORTING_GUIDE.html"

TOC = []


def slugify(text: str) -> str:
    """与 GitHub 标题锚点一致的简化规则，保证 md 里的 #锚点 能对上。"""
    t = text.lower()
    t = re.sub(r"[`*~]", "", t)  # 保留下划线：文件名里的 board_port.cmake 等需要它
    t = re.sub(r"[^\w\- ]", "", t, flags=re.UNICODE)
    return t.strip().replace(" ", "-")


def inline(text: str) -> str:
    codes = []

    def _code(m):
        codes.append(m.group(1))
        return f"\x00C{len(codes) - 1}\x00"

    s = re.sub(r"`([^`]+)`", _code, text)
    s = html.escape(s, quote=False)
    s = re.sub(
        r"\[([^\]]+)\]\(([^)]+)\)",
        lambda m: f'<a href="{html.escape(m.group(2), quote=True)}">{m.group(1)}</a>',
        s,
    )
    s = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", s)
    for i, c in enumerate(codes):
        s = s.replace(f"\x00C{i}\x00", f"<code>{html.escape(c)}</code>")
    return s


KEYWORDS = {
    "cmake": r"\b(if|endif|foreach|endforeach|set|message|add_library|target_link_libraries|add_executable|add_custom_command|file|get_target_property|include|add_subdirectory|project|cmake_minimum_required|COMMAND|TARGET|POST_BUILD|PARENT_SCOPE|PRIVATE|PUBLIC|OBJECT|STATIC|FATAL_ERROR|SEND_ERROR|MATCHES|STREQUAL|LESS|GREATER|NOT|AND|OR|EXISTS)\b",
    "bash": r"\b(nm|grep|cmake|python3|arm-none-eabi-nm|make|echo|cd)\b",
    "sh": r"\b(nm|grep|cmake|python3|make|echo|cd)\b",
    "c": r"\b(void|int|static|return|if|else|for|while|include|define|struct|const|unsigned|char|uint8_t|uint32_t)\b",
    "cpp": r"\b(void|int|static|return|if|else|for|while|class|struct|const|auto|namespace|template|using)\b",
}


def highlight(code: str, lang: str) -> str:
    e = html.escape(code, quote=False)
    pats = []
    if lang in ("c", "cpp", "c++", "cc"):
        pats.append((r"/\*.*?\*/|//[^\n]*", "cm"))
    elif lang in ("cmake", "bash", "sh", "shell"):
        pats.append((r"#[^\n]*", "cm"))
    pats.append((r'"(?:[^"\\]|\\.)*"', "st"))
    kw = KEYWORDS.get(lang)
    if kw:
        pats.append((kw, "kw"))
    if not pats:
        return e
    combined = "|".join(f"(?P<g{i}>{p})" for i, (p, _) in enumerate(pats))

    def rep(m):
        for i, (_, cls) in enumerate(pats):
            if m.group(f"g{i}") is not None:
                return f'<span class="{cls}">{m.group()}</span>'
        return m.group()

    return re.sub(combined, rep, e, flags=re.DOTALL)


def is_block_start(line: str) -> bool:
    s = line.strip()
    return (
        s.startswith("```")
        or s.startswith(">")
        or s.startswith("|")
        or bool(re.match(r"^#{1,6}\s", s))
        or bool(re.match(r"^([-*+]|\d+\.)\s", s))
        or bool(re.match(r"^---+\s*$", s))
    )


def render(lines):
    out = []
    i = 0
    n = len(lines)
    while i < n:
        line = lines[i]
        s = line.strip()
        if not s:
            i += 1
            continue

        # 代码块
        if s.startswith("```"):
            lang = s[3:].strip().lower()
            buf = []
            i += 1
            while i < n and not lines[i].strip().startswith("```"):
                buf.append(lines[i])
                i += 1
            i += 1
            label = f'<span class="langtag">{html.escape(lang or "text")}</span>' if lang else ""
            out.append(
                f'<div class="codewrap">{label}<pre><code class="lang-{html.escape(lang)}">'
                f"{highlight(chr(10).join(buf), lang)}</code></pre></div>"
            )
            continue

        # 标题
        m = re.match(r"^(#{1,6})\s+(.*)$", s)
        if m:
            lvl = len(m.group(1))
            title = m.group(2)
            sid = slugify(title)
            if lvl in (2, 3) and not title.startswith("目录"):
                TOC.append((lvl, re.sub(r"[`*~]", "", title), sid))
            out.append(
                f'<h{lvl} id="{sid}"><a class="selflink" href="#{sid}">#</a>{inline(title)}</h{lvl}>'
            )
            i += 1
            continue

        # 水平线
        if re.match(r"^---+\s*$", s):
            out.append("<hr>")
            i += 1
            continue

        # 表格
        if s.startswith("|") and i + 1 < n and re.match(r"^\s*\|[\s:|-]+\|\s*$", lines[i + 1]):
            header = [c.strip() for c in s.strip().strip("|").split("|")]
            aligns = []
            for c in lines[i + 1].strip().strip("|").split("|"):
                c = c.strip()
                if c.startswith(":") and c.endswith(":"):
                    aligns.append("center")
                elif c.endswith(":"):
                    aligns.append("right")
                else:
                    aligns.append("left")
            i += 2
            rows = []
            while i < n and lines[i].strip().startswith("|"):
                rows.append([c.strip() for c in lines[i].strip().strip("|").split("|")])
                i += 1
            ths = "".join(
                f'<th style="text-align:{aligns[k] if k < len(aligns) else "left"}">{inline(c)}</th>'
                for k, c in enumerate(header)
            )
            body = ""
            for r in rows:
                tds = "".join(
                    f'<td style="text-align:{aligns[k] if k < len(aligns) else "left"}">{inline(c)}</td>'
                    for k, c in enumerate(r)
                )
                body += f"<tr>{tds}</tr>"
            out.append(f'<div class="tablewrap"><table><thead><tr>{ths}</tr></thead><tbody>{body}</tbody></table></div>')
            continue

        # 引用块（支持内部再嵌套代码块 / 列表 / 段落）
        if s.startswith(">"):
            buf = []
            while i < n and lines[i].strip().startswith(">"):
                buf.append(re.sub(r"^\s*>\s?", "", lines[i]))
                i += 1
            inner = render(buf)
            out.append(f"<blockquote>{inner}</blockquote>")
            continue

        # 列表（含嵌套项、项内代码块 / 引用）
        m = re.match(r"^(\s*)([-*+]|\d+\.)\s+(.*)$", line)
        if m:
            ordered = not m.group(2) in ("-", "*", "+")
            items = []

            def new_item(content, level):
                return {"level": level, "parts": [inline(content)], "ordered": ordered}

            level = len(m.group(1)) // 2
            items.append(new_item(m.group(3), level))
            i += 1
            while i < n:
                cur = lines[i]
                if not cur.strip():
                    j = i + 1
                    while j < n and not lines[j].strip():
                        j += 1
                    if j >= n:
                        i = j
                        break
                    nx = lines[j].strip()
                    # 项内代码块
                    if nx.startswith("```") and (len(lines[j]) - len(nx)) >= 2:
                        lang = nx[3:].strip().lower()
                        k = j + 1
                        cb = []
                        while k < n and not lines[k].strip().startswith("```"):
                            cb.append(lines[k])
                            k += 1
                        items[-1]["parts"].append(
                            f'<pre><code class="lang-{html.escape(lang)}">{highlight(chr(10).join(cb), lang)}</code></pre>'
                        )
                        i = k + 1
                        continue
                    # 项内引用
                    if nx.startswith(">"):
                        qb = []
                        k = j
                        while k < n and lines[k].strip().startswith(">"):
                            qb.append(re.sub(r"^\s*>\s?", "", lines[k]))
                            k += 1
                        items[-1]["parts"].append(f"<blockquote>{render(qb)}</blockquote>")
                        i = k
                        continue
                    # 列表结束
                    if is_block_start(lines[j]) and (len(lines[j]) - len(nx)) < 2:
                        i = j
                        break
                    i = j
                    continue
                lm = re.match(r"^(\s*)([-*+]|\d+\.)\s+(.*)$", cur)
                if lm:
                    lv = len(lm.group(1)) // 2
                    items.append(new_item(lm.group(3), lv))
                    i += 1
                    continue
                if (len(cur) - len(cur.lstrip())) >= 2 and not is_block_start(cur):
                    items[-1]["parts"][-1] += " " + inline(cur.strip())
                    i += 1
                    continue
                break

            tag = "ol" if ordered else "ul"
            body = ""
            depth = 0
            for it in items:
                lv = it["level"]
                if lv > depth:
                    body += "<ul>" * (lv - depth)
                    depth = lv
                elif lv < depth:
                    body += "</ul>" * (depth - lv)
                    depth = lv
                body += "<li>" + "".join(it["parts"]) + "</li>"
            body += "</ul>" * depth
            out.append(f"<{tag}>{body}</{tag}>")
            continue

        # 段落
        buf = [s]
        i += 1
        while i < n and lines[i].strip() and not is_block_start(lines[i]):
            buf.append(lines[i].strip())
            i += 1
        out.append(f"<p>{inline(' '.join(buf))}</p>")

    return "\n".join(out)


def build_html(md: str) -> str:
    lines = md.splitlines()
    content = render(lines)

    toc_html = ""
    for lvl, title, sid in TOC:
        cls = "toc-h3" if lvl == 3 else ""
        toc_html += f'<a class="{cls}" href="#{sid}">{html.escape(title)}</a>'

    return TEMPLATE.replace("@@CONTENT@@", content).replace("@@TOC@@", toc_html)


TEMPLATE = r"""<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>mini-tree 移植指导 · 逐文件手册</title>
<style>
:root{
 --bg:#f9fcff;--fg:#33465c;--mut:#7b91a8;--bd:#dee9f4;--card:#f1f7fd;
 --code:#eff5fb;--accent:#4a90c2;--accent-bg:#e3f0fb;--warn-bg:#fdeff4;--warn-bd:#e9bdd0;
 --th:#e9f3fb;--kw:#c26180;--st:#3d7fa9;--cm:#98aec2;--link:#4a90c2;
}
[data-theme="dark"]{
 --bg:#111c2b;--fg:#dce7f2;--mut:#8fa4ba;--bd:#2a3d52;--card:#17273a;
 --code:#152438;--accent:#7bb4dd;--accent-bg:#1c3550;--warn-bg:#332334;--warn-bd:#a4657e;
 --th:#1b2f45;--kw:#e08fa8;--st:#9fcbe8;--cm:#7f96ab;--link:#7bb4dd;
}
*{box-sizing:border-box}
html{scroll-behavior:smooth}
body{margin:0;background:var(--bg);color:var(--fg);
 font-family:-apple-system,BlinkMacSystemFont,"Segoe UI","Noto Sans CJK SC","Microsoft YaHei",sans-serif;
 font-size:14px;line-height:1.7}
code,pre{font-family:ui-monospace,SFMono-Regular,Consolas,"Liberation Mono",monospace}
#sidebar{position:fixed;left:0;top:0;bottom:0;width:272px;overflow-y:auto;
 padding:20px 14px 40px;border-right:1px solid var(--bd);background:var(--card)}
.brand{font-weight:600;font-size:15px;padding:0 8px 14px;border-bottom:1px solid var(--bd);margin-bottom:12px}
.brand small{display:block;font-weight:400;color:var(--mut);font-size:12px;margin-top:3px}
#search{width:100%;padding:8px 10px;margin-bottom:10px;border:1px solid var(--bd);
 border-radius:8px;background:var(--bg);color:var(--fg);font-size:13px;outline:none}
#search:hover{border-color:var(--accent-bg)}
#search:focus{border-color:var(--accent)}
#toc{display:flex;flex-direction:column;gap:1px}
#toc a{display:block;padding:5px 9px;border-radius:6px;color:var(--mut);text-decoration:none;
 font-size:13px;line-height:1.45;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
#toc a:hover{background:var(--accent-bg);color:var(--accent)}
#toc a.active{background:var(--accent-bg);color:var(--accent);font-weight:500}
#toc a.toc-h3{padding-left:22px;font-size:12.5px}
.sidefoot{margin-top:18px;padding:10px 8px 0;border-top:1px solid var(--bd);color:var(--mut);font-size:11.5px}
#theme{position:fixed;right:18px;top:16px;z-index:5;padding:6px 11px;font-size:12px;
 border:1px solid var(--bd);border-radius:8px;background:var(--card);color:var(--fg);cursor:pointer}
#theme:hover{background:var(--accent-bg);border-color:var(--accent);color:var(--accent)}
main{margin-left:272px;padding:38px 52px 90px;max-width:1020px}
h1,h2,h3,h4{line-height:1.35;font-weight:600;margin:1.6em 0 .6em}
h1{font-size:27px;margin-top:0}h2{font-size:20px;border-bottom:1px solid var(--bd);padding-bottom:8px}
h3{font-size:16px}h4{font-size:14px}
.selflink{opacity:0;color:var(--accent);text-decoration:none;margin-right:8px;font-weight:400}
h1:hover .selflink,h2:hover .selflink,h3:hover .selflink,h4:hover .selflink{opacity:1}
p{margin:.6em 0}
a{color:var(--link)}
a:hover{color:var(--accent);text-decoration:underline}
code{background:var(--code);border:1px solid var(--bd);border-radius:5px;padding:1px 5px;font-size:.88em}
pre{background:var(--code);border:1px solid var(--bd);border-radius:10px;padding:14px 16px;
 overflow-x:auto;margin:12px 0 16px;font-size:12.5px;line-height:1.6}
pre code{background:none;border:0;padding:0;font-size:inherit}
.codewrap{position:relative}
.langtag{position:absolute;right:12px;top:-9px;background:var(--card);border:1px solid var(--bd);
 border-radius:5px;padding:0 7px;font-size:10.5px;color:var(--mut);font-family:ui-monospace,monospace}
.kw{color:var(--kw)}.st{color:var(--st)}.cm{color:var(--cm);font-style:italic}
ul,ol{padding-left:26px;margin:.5em 0}li{margin:4px 0}li>pre{margin:8px 0}
li>blockquote{margin:8px 0}
blockquote{margin:14px 0;padding:8px 16px;border-left:3px solid var(--warn-bd);
 background:var(--warn-bg);border-radius:0 10px 10px 0;color:var(--fg)}
blockquote p{margin:.4em 0}
blockquote strong{color:var(--kw)}
hr{border:0;border-top:1px solid var(--bd);margin:26px 0}
.tablewrap{overflow-x:auto;margin:14px 0}
table{border-collapse:collapse;width:100%;font-size:13px}
th,td{border:1px solid var(--bd);padding:8px 11px;vertical-align:top}
th{background:var(--th);font-weight:600;color:var(--accent)}
tbody tr:nth-child(even){background:var(--card)}
tbody tr:hover{background:var(--warn-bg)}
strong{font-weight:600}
@media(max-width:880px){
 #sidebar{position:static;width:auto;height:auto;max-height:280px;border-right:0;border-bottom:1px solid var(--bd)}
 main{margin-left:0;padding:24px 20px 70px}
 #theme{position:static;margin:10px 20px}
}
@media print{
 #sidebar,#theme{display:none}main{margin:0;padding:0;max-width:none}
 pre,table,blockquote{break-inside:avoid}
 body{font-size:11px}
}
</style>
</head>
<body>
<button id="theme" title="切换明暗主题">切换主题</button>
<aside id="sidebar">
 <div class="brand">mini-tree 移植指导<small>逐文件手册 · 离线单文件版</small></div>
 <input id="search" placeholder="搜索目录（输入即过滤）" autocomplete="off">
 <nav id="toc">@@TOC@@</nav>
 <div class="sidefoot">由 PORTING_GUIDE.md 生成 · 想改内容请改 md 后运行 <code>python3 porting/md2html.py</code></div>
</aside>
<main>@@CONTENT@@</main>
<script>
const search=document.getElementById('search');
search.addEventListener('input',()=>{
 const q=search.value.trim().toLowerCase();
 document.querySelectorAll('#toc a').forEach(a=>{
  a.style.display=(!q||a.textContent.toLowerCase().includes(q))?'':'none';
 });
});
const links=Array.from(document.querySelectorAll('#toc a'));
const obs=new IntersectionObserver(entries=>{
 entries.forEach(e=>{
  if(e.isIntersecting){
   const id='#'+e.target.id;
   links.forEach(a=>a.classList.toggle('active',a.getAttribute('href')===id));
  }
 });
},{rootMargin:'-8% 0px -82% 0px'});
document.querySelectorAll('main h2[id],main h3[id]').forEach(h=>obs.observe(h));
const themeBtn=document.getElementById('theme');
themeBtn.addEventListener('click',()=>{
 const cur=document.documentElement.dataset.theme||'light';
 document.documentElement.dataset.theme=(cur==='dark')?'light':'dark';
});
</script>
</body>
</html>
"""


def main() -> int:
    if not SRC.is_file():
        print(f"error: {SRC} not found", file=sys.stderr)
        return 1
    md = SRC.read_text(encoding="utf-8")
    TOC.clear()
    DST.write_text(build_html(md), encoding="utf-8")
    print(f"generated: {DST}")
    print(f"toc entries: {len(TOC)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
