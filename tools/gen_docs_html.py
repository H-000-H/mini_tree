#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""mini-tree 全仓库统一离线文档门户生成器（零第三方依赖，跨机器完全可移植）。

用法：
  python3 tools/gen_docs_html.py
  (或 python3 porting/md2html.py)

产物：
  docs/index.html  — 单文件自包含离线 HTML，无任何绝对路径或外部 CDN，
                     在任意电脑/系统双击或通过本地 HTTP 打开均可完整使用。

整合内容：
  1. 中文文档 & 全仓库文档 (README / CHANGELOG / CONTRIBUTING / docs/cn/* / porting/* / test/* / lib/* / mini-log / net)
  2. HAL 目录与示例 (porting/examples/ch32v307/hal/ — 20 模块 · 193 函数 + ch32_hal_dma.h)
  3. 交互式移植清单 (porting/CHECKLIST.md — 勾选持久化 + 实时进度条)
  4. English Docs (docs/en/*，支持中英文一键互切)

内置 4 套主题（localStorage 记忆）：
  - 淡紫蓝 (pastel, 默认): 淡蓝微紫底 + 粉红选中态
  - 浅蓝粉紫 (sky-orchid): 浅蓝底 + 淡紫偏粉红选中态
  - 亮色 (light) / 暗色 (dark)
"""

import html
import json
import os
import posixpath
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXAMPLE_HAL = ROOT / "porting" / "examples" / "ch32v307" / "hal"
OUT_HTML = ROOT / "docs" / "index.html"

HAL_EXAMPLES = [
    {
        "key": "ch32v307",
        "label": "CH32V307",
        "badge": "RISC-V · WCH SPL",
        "dir": ROOT / "porting" / "examples" / "ch32v307" / "hal",
        "path_prefix": "porting/examples/ch32v307/hal",
        "filename_fn": lambda f: f,
        "common_hdrs": [
            (
                "ch32_hal_dma.h",
                "CH32V307 共享 DMA 辅助头",
                "UART / SPI / I2C / I2S / ADC / DAC 共用的 CH32 DMA 通道与 AHB 时钟映射辅助。",
            )
        ],
    },
    {
        "key": "stm32f103",
        "label": "STM32F103",
        "badge": "ARM CM3 · LL + CAN/USB HAL",
        "dir": ROOT / "porting" / "examples" / "stm32f103" / "hal",
        "path_prefix": "porting/examples/stm32f103/hal",
        "filename_fn": lambda f: f,
        "common_hdrs": [
            (
                "f103_hal_common.h",
                "STM32F103 公共辅助头",
                "GPIO 时钟使能、AFIO/EXTI、DMA 通道与 NVIC 优先级公共辅助函数。",
            )
        ],
    },
    {
        "key": "stm32f407",
        "label": "STM32F407",
        "badge": "ARM CM4F · LL + CAN HAL",
        "dir": ROOT / "porting" / "examples" / "stm32f407" / "hal",
        "path_prefix": "porting/examples/stm32f407/hal",
        "filename_fn": lambda f: f,
        "common_hdrs": [
            (
                "f407_hal_common.h",
                "STM32F407 公共辅助头",
                "AHB/APB 时钟使能、GPIO AF 复用与 DMA Stream 映射公共辅助函数。",
            )
        ],
    },
    {
        "key": "esp_idf",
        "label": "ESP-IDF 全系列",
        "badge": "13 款 ESP32 通用 · 官方 IDF v6.1",
        "dir": ROOT / "porting" / "examples" / "esp_idf" / "src",
        "path_prefix": "porting/examples/esp_idf/src",
        "filename_fn": lambda f: f[:-2] + "_esp.c",
        "common_hdrs": [],
    },
]

EXCLUDED_DIRS = {".git", ".github", ".vscode", ".idea", "build", "third_party", "_vendor", "__pycache__"}

# 中文文档分组（遵循 docs/cn/SUMMARY.md 体系 + 全仓库文档）
CN_GROUPS = [
    ("项目总览", [
        ("README.md", ""),
        ("docs/cn/SUMMARY.md", "P0"),
        ("docs/cn/README.md", ""),
        ("CHANGELOG.md", ""),
        ("CONTRIBUTING.md", ""),
        ("test/TEST.md", ""),
    ]),
    ("入门与核心概念", [
        ("docs/cn/getting_started.md", "P0"),
        ("docs/cn/architecture.md", "P0"),
        ("docs/cn/ecosystem.md", "P0"),
        ("docs/cn/patterns.md", "P1"),
        ("docs/cn/usage.md", "P2"),
        ("docs/cn/faq.md", "P2"),
    ]),
    ("平台移植与设备树", [
        ("porting/README.md", ""),
        ("porting/PORTING_GUIDE.md", "P0"),
        ("docs/cn/device_tree_porting.md", "P0"),
        ("docs/cn/driver_guide.md", "P0"),
        ("docs/cn/peripherals.md", "P1"),
        ("docs/cn/usb_tusb_port.md", "P1"),
        ("docs/cn/backend_switching.md", "P1"),
        ("docs/cn/net.md", "P1"),
        ("docs/cn/amp.md", "P2"),
    ]),
    ("应用开发与规范", [
        ("docs/cn/service_spec.md", "P0"),
        ("docs/cn/coding_style.md", "P0"),
        ("docs/cn/fast_path.md", "P0"),
        ("docs/cn/runtime_services.md", "P1"),
        ("docs/cn/app_cpp_guide.md", "P1"),
        ("docs/cn/can_hook.md", "P2"),
        ("docs/cn/memory_footprint.md", "P2"),
        ("docs/cn/api_compatibility.md", "P2"),
    ]),
    ("调试、工具与设计", [
        ("docs/cn/tools_guide.md", "P0"),
        ("docs/cn/debug_monitor.md", "P1"),
        ("docs/cn/design_decisions.md", "P1"),
        ("docs/cn/file_index.md", "P1"),
        ("docs/cn/keil_integration.md", "P2"),
        ("docs/cn/board_linux_vs_device_model.md", "P2"),
        ("docs/cn/references.md", "P2"),
        ("docs/cn/problem_summary.md", "P2"),
        ("docs/cn/roadmap.md", "P2"),
    ]),
    ("子库与组件", [
        ("lib/mini-os/README.md", ""),
        ("lib/mini-os/docs/mini-os.md", "P1"),
        ("lib/mini-os/test/README.md", ""),
        ("lib/mini-ota/README.md", ""),
        ("lib/sys_cmd/README.md", ""),
        ("mini-log/README.md", ""),
        ("net/README.md", ""),
        ("file_auto_clean/v1.4.6-release.md", ""),
    ]),
]

# 英文文档分组（与中文 6 大分组 1:1 对齐，含仓库总览与子库文档）
EN_GROUPS = [
    ("Overview", [
        ("README.md", ""),
        ("docs/en/SUMMARY.md", "P0"),
        ("docs/en/README.md", ""),
        ("CHANGELOG.md", ""),
        ("CONTRIBUTING.md", ""),
        ("test/TEST.md", ""),
    ]),
    ("Getting Started & Concepts", [
        ("docs/en/getting_started.md", "P0"),
        ("docs/en/architecture.md", "P0"),
        ("docs/en/ecosystem.md", "P0"),
        ("docs/en/patterns.md", "P1"),
        ("docs/en/usage.md", "P2"),
        ("docs/en/faq.md", "P2"),
    ]),
    ("Porting & Device Tree", [
        ("porting/en/README.md", ""),
        ("porting/en/PORTING_GUIDE.md", "P0"),
        ("porting/en/CHECKLIST.md", ""),
        ("docs/en/device_tree_porting.md", "P0"),
        ("docs/en/driver_guide.md", "P0"),
        ("docs/en/peripherals.md", "P1"),
        ("docs/en/usb_tusb_port.md", "P1"),
        ("docs/en/backend_switching.md", "P1"),
        ("docs/en/net.md", "P1"),
        ("docs/en/amp.md", "P2"),
    ]),
    ("Application & Standards", [
        ("docs/en/service_spec.md", "P0"),
        ("docs/en/coding_style.md", "P0"),
        ("docs/en/fast_path.md", "P0"),
        ("docs/en/runtime_services.md", "P1"),
        ("docs/en/app_cpp_guide.md", "P1"),
        ("docs/en/can_hook.md", "P2"),
        ("docs/en/memory_footprint.md", "P2"),
        ("docs/en/api_compatibility.md", "P2"),
    ]),
    ("Debug, Tools & Design", [
        ("docs/en/tools_guide.md", "P0"),
        ("docs/en/debug_monitor.md", "P1"),
        ("docs/en/design_decisions.md", "P1"),
        ("docs/en/file_index.md", "P1"),
        ("docs/en/keil_integration.md", "P2"),
        ("docs/en/board_linux_vs_device_model.md", "P2"),
        ("docs/en/references.md", "P2"),
        ("docs/en/problem_summary.md", "P2"),
        ("docs/en/roadmap.md", "P2"),
    ]),
    ("Sub-Libraries & Components", [
        ("lib/mini-os/README.md", ""),
        ("lib/mini-os/docs/mini-os.md", "P1"),
        ("lib/mini-os/test/README.md", ""),
        ("lib/mini-ota/README.md", ""),
        ("lib/sys_cmd/README.md", ""),
        ("mini-log/README.md", ""),
        ("net/README.md", ""),
        ("file_auto_clean/v1.4.6-release.md", ""),
    ]),
]

HAL_GROUPS = [
    ("系统安全与中断", ["hal_amp.c", "hal_platform_safety.c"]),
    ("基础 IO / 定时 / 看门狗 / 时钟", ["hal_gpio.c", "hal_tim.c", "hal_iwdg.c", "hal_wwdg.c", "hal_rtc.c"]),
    ("通信总线", ["hal_uart.c", "hal_spi.c", "hal_i2c.c", "hal_i2s.c", "hal_can.c", "hal_usb.c"]),
    ("模拟外设", ["hal_adc.c", "hal_dac.c", "hal_opa.c"]),
    ("存储 / 网络 / 算力", ["hal_flash.c", "hal_eth.c", "hal_rng.c", "hal_crc.c"]),
]

KEYWORDS = {
    "cmake": r"\b(if|endif|foreach|endforeach|set|message|add_library|target_link_libraries|add_executable|add_custom_command|file|get_target_property|include|add_subdirectory|project|cmake_minimum_required|mini_tree_register|COMMAND|TARGET|POST_BUILD|PARENT_SCOPE|PRIVATE|PUBLIC|OBJECT|STATIC|FATAL_ERROR|SEND_ERROR|MATCHES|STREQUAL|LESS|GREATER|NOT|AND|OR|EXISTS)\b",
    "bash": r"\b(nm|grep|cmake|python3|arm-none-eabi-nm|make|echo|cd|git|ninja|ctest)\b",
    "sh": r"\b(nm|grep|cmake|python3|make|echo|cd|git|ninja|ctest)\b",
    "shell": r"\b(nm|grep|cmake|python3|make|echo|cd|git|ninja|ctest)\b",
    "c": r"\b(void|int|char|short|long|float|double|bool|true|false|NULL|uint8_t|uint16_t|uint32_t|uint64_t|int8_t|int16_t|int32_t|int64_t|size_t|uintptr_t|mt_err_t|static|inline|const|volatile|struct|enum|typedef|return|if|else|for|while|do|switch|case|default|break|continue|sizeof|include|define|ENABLE|DISABLE|SET|RESET|MINI_OK|MINI_ERR_[A-Z0-9_]+)\b",
    "cpp": r"\b(void|int|char|bool|true|false|nullptr|static|inline|const|constexpr|auto|class|struct|enum|namespace|template|typename|using|return|if|else|for|while|public|private|protected|virtual|override|noexcept)\b",
    "dts": r"\b(compatible|status|reg|interrupts|clocks|pinctrl|label|okay|disabled|include)\b",
    "kconfig": r"\b(config|menuconfig|menu|endmenu|choice|endchoice|bool|int|string|hex|default|depends|select|help|source|if|endif)\b",
    "python": r"\b(def|class|import|from|return|if|elif|else|for|while|in|not|and|or|with|as|try|except|raise|True|False|None)\b",
}


def slugify(text: str) -> str:
    t = text.lower()
    t = re.sub(r"[`*~]", "", t)
    t = re.sub(r"[^\w\- ]", "", t, flags=re.UNICODE)
    return re.sub(r"-+", "-", t.strip().replace(" ", "-"))


def make_doc_id(rel_path: str) -> str:
    s = rel_path.lower()
    if s.endswith(".md"):
        s = s[:-3]
    return "doc-" + re.sub(r"[^a-z0-9]+", "-", s).strip("-")


def extract_title(lines, rel_path: str) -> str:
    for ln in lines:
        m = re.match(r"^#\s+(.+)$", ln.strip())
        if m:
            t = re.sub(r"[`*~]", "", m.group(1)).strip()
            t = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", t)
            return t
    return Path(rel_path).stem


def discover_all_md():
    """扫描仓库全部非构建/非第三方 .md 文件，返回相对路径列表（POSIX 风格）。"""
    found = []
    for root, dirs, files in os.walk(ROOT):
        dirs[:] = [
            d for d in sorted(dirs)
            if d not in EXCLUDED_DIRS
            and not d.startswith(".")
            and not d.startswith("build")
            and not d.startswith("cmake-build")
        ]
        for f in sorted(files):
            if f.endswith(".md"):
                p = Path(root) / f
                rel = p.relative_to(ROOT).as_posix()
                found.append(rel)
    return found


def build_doc_registry():
    """构建全部文档的注册表：rel_path -> doc_id & tab。"""
    all_md = set(discover_all_md())
    reg = {}  # rel_path -> {id, tab, group, badge, path}

    cn_grouped = []
    seen = set()
    for gname, items in CN_GROUPS:
        g_list = []
        for rel, badge in items:
            if rel in all_md:
                did = make_doc_id(rel)
                info = {"rel": rel, "id": did, "tab": "cn", "group": gname, "badge": badge}
                reg[rel] = info
                g_list.append(info)
                seen.add(rel)
        if g_list:
            cn_grouped.append((gname, g_list))

    en_grouped = []
    for gname, items in EN_GROUPS:
        g_list = []
        for rel, badge in items:
            if rel in all_md:
                did = make_doc_id(rel)
                if rel in reg:
                    did = "en-" + did
                info = {"rel": rel, "id": did, "tab": "en", "group": gname, "badge": badge}
                if rel not in reg:
                    reg[rel] = info
                g_list.append(info)
                seen.add(rel)
        if g_list:
            en_grouped.append((gname, g_list))

    # 交互式移植清单独立标签
    if "porting/CHECKLIST.md" in all_md:
        reg["porting/CHECKLIST.md"] = {
            "rel": "porting/CHECKLIST.md",
            "id": "tab-checklist",
            "tab": "checklist",
            "group": "移植清单",
            "badge": "",
        }
        seen.add("porting/CHECKLIST.md")

    # 任何新增但未显式列出的 .md 自动归档，永不遗漏
    extra_cn, extra_en = [], []
    for rel in sorted(all_md - seen):
        did = make_doc_id(rel)
        if rel.startswith("docs/en/") or rel.startswith("porting/en/"):
            info = {"rel": rel, "id": did, "tab": "en", "group": "Other Docs", "badge": ""}
            reg[rel] = info
            extra_en.append(info)
        else:
            info = {"rel": rel, "id": did, "tab": "cn", "group": "其他文档", "badge": ""}
            reg[rel] = info
            extra_cn.append(info)
    if extra_cn:
        cn_grouped.append(("其他文档", extra_cn))
    if extra_en:
        en_grouped.append(("Other Docs", extra_en))

    return reg, cn_grouped, en_grouped


def rewrite_href(href: str, cur_rel: str, reg: dict, doc_id: str) -> tuple[str, bool]:
    """将 Markdown 中的链接重写为可移植的站内锚点或相对路径。返回 (new_href, is_external)。"""
    href = href.strip()
    if not href:
        return "#", False
    if re.match(r"^(https?|mailto):", href, re.I):
        return href, True
    if href.startswith("#"):
        # 页内锚点加 doc_id 前缀，避免不同文档间 id 冲突
        slug = slugify(href[1:])
        return f"#{doc_id}--{slug}" if doc_id else f"#{slug}", False

    path_part, frag = (href.split("#", 1) + [""])[:2]
    # 解析相对于当前 md 文件的仓库内路径
    cur_dir = posixpath.dirname(cur_rel)
    resolved = posixpath.normpath(posixpath.join(cur_dir, path_part)) if cur_dir else posixpath.normpath(path_part)
    resolved = resolved.lstrip("./")

    # 1. 指向 HAL 源码文件 -> 跳到 HAL 目录对应模块
    m_hal = re.search(r"(?:^|/)hal/(?:[^/]+/)?(hal_[a-z0-9_]+\.c)$", resolved)
    if m_hal:
        return "#mod-" + m_hal.group(1).replace(".", "_"), False
    if resolved.endswith("ch32_hal_dma.h"):
        return "#mod-ch32_hal_dma_h", False

    # 2. 指向仓库内其他已收录的 .md 文档（含常见相对层级偏差兜底，如 docs/README.md -> README.md）
    target = reg.get(resolved)
    if target is None and resolved.endswith(".md"):
        base = posixpath.basename(resolved)
        lang_prefix = "docs/en/" if cur_rel.startswith("docs/en/") else "docs/cn/"
        for cand in (base, lang_prefix + base, "docs/cn/" + base, "porting/" + base):
            if cand in reg:
                target = reg[cand]
                break
    if target is not None:
        if target["id"] == "tab-checklist":
            return "#tab-checklist", False
        if frag:
            return f"#{target['id']}--{slugify(frag)}", False
        return f"#{target['id']}", False

    # 3. 兼容指向 PORTING_GUIDE.html 的旧链接
    if resolved.endswith("PORTING_GUIDE.html"):
        return "#" + reg.get("porting/PORTING_GUIDE.md", {}).get("id", "doc-porting-porting-guide"), False

    # 4. 指向仓库内非 .md 文件（如源码 .c/.h/CMakeLists.txt）：转为相对于 docs/index.html 的相对路径（跨机器可移植）
    rel_from_html = posixpath.relpath(resolved, "docs")
    if frag:
        rel_from_html += "#" + frag
    return rel_from_html, True


def inline(text: str, cur_rel: str, reg: dict, doc_id: str) -> str:
    codes = []

    def _code(m):
        codes.append(m.group(1))
        return f"\x00C{len(codes) - 1}\x00"

    s = re.sub(r"`([^`]+)`", _code, text)
    s = html.escape(s, quote=False)

    def _link(m):
        label, raw_href = m.group(1), m.group(2)
        nhref, is_ext = rewrite_href(raw_href, cur_rel, reg, doc_id)
        ext_attr = ' target="_blank" rel="noopener"' if is_ext else ""
        return f'<a href="{html.escape(nhref, quote=True)}"{ext_attr}>{label}</a>'

    s = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", _link, s)
    s = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", s)
    s = re.sub(r"~~([^~]+)~~", r"<del>\1</del>", s)
    for i, c in enumerate(codes):
        s = s.replace(f"\x00C{i}\x00", f"<code>{html.escape(c)}</code>")
    return s


def highlight(code: str, lang: str) -> str:
    e = html.escape(code, quote=False)
    pats = []
    if lang in ("c", "cpp", "c++", "cc", "dts", "dtsi"):
        pats.append((r"/\*.*?\*/|//[^\n]*", "cm"))
    elif lang in ("cmake", "bash", "sh", "shell", "kconfig", "python", "py", "yaml", "yml"):
        pats.append((r"#[^\n]*", "cm"))
    pats.append((r'"(?:[^"\\]|\\.)*"', "st"))
    if lang in ("c", "cpp", "c++", "cc", "dts", "dtsi"):
        pats.append((r"\b0x[0-9a-fA-F]+U?\b|\b\d+U?\b", "nm"))
    kw = KEYWORDS.get("dts" if lang == "dtsi" else ("python" if lang == "py" else lang))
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


def render_md(lines, toc_list, cur_rel, reg, doc_id="", interactive_chk=False, chk_counter=None):
    if chk_counter is None:
        chk_counter = [0]
    used_ids = {}
    out = []
    i = 0
    n = len(lines)

    def unique_sid(title: str) -> str:
        base = slugify(title) or "sec"
        cnt = used_ids.get(base, 0)
        used_ids[base] = cnt + 1
        slug = base if cnt == 0 else f"{base}-{cnt}"
        return f"{doc_id}--{slug}" if doc_id else slug

    while i < n:
        line = lines[i]
        s = line.strip()
        if not s:
            i += 1
            continue

        if s.startswith("```"):
            lang = s[3:].strip().lower().split()[0] if s[3:].strip() else ""
            buf = []
            i += 1
            while i < n and not lines[i].strip().startswith("```"):
                buf.append(lines[i])
                i += 1
            i += 1
            label = f'<span class="langtag">{html.escape(lang)}</span>' if lang else ""
            out.append(
                f'<div class="codewrap">{label}<button class="copy-btn" onclick="copyCode(this)">复制</button>'
                f'<pre><code class="lang-{html.escape(lang)}">'
                f"{highlight(chr(10).join(buf), lang)}</code></pre></div>"
            )
            continue

        m = re.match(r"^(#{1,6})\s+(.*)$", s)
        if m:
            lvl = len(m.group(1))
            title = m.group(2)
            sid = unique_sid(title)
            clean_title = re.sub(r"[`*~]", "", title)
            clean_title = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", clean_title)
            if toc_list is not None and lvl in (2, 3) and not clean_title.startswith("目录"):
                toc_list.append((lvl, clean_title, sid))
            out.append(
                f'<h{lvl} id="{sid}"><a class="selflink" href="#{sid}">#</a>'
                f"{inline(title, cur_rel, reg, doc_id)}</h{lvl}>"
            )
            i += 1
            continue

        if re.match(r"^---+\s*$", s):
            out.append("<hr>")
            i += 1
            continue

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
                f'<th style="text-align:{aligns[k] if k < len(aligns) else "left"}">{inline(c, cur_rel, reg, doc_id)}</th>'
                for k, c in enumerate(header)
            )
            body = ""
            for r in rows:
                tds = "".join(
                    f'<td style="text-align:{aligns[k] if k < len(aligns) else "left"}">{inline(c, cur_rel, reg, doc_id)}</td>'
                    for k, c in enumerate(r)
                )
                body += f"<tr>{tds}</tr>"
            out.append(f'<div class="tablewrap"><table><thead><tr>{ths}</tr></thead><tbody>{body}</tbody></table></div>')
            continue

        if s.startswith(">"):
            buf = []
            while i < n and lines[i].strip().startswith(">"):
                buf.append(re.sub(r"^\s*>\s?", "", lines[i]))
                i += 1
            out.append(
                f"<blockquote>{render_md(buf, None, cur_rel, reg, doc_id, interactive_chk, chk_counter)}</blockquote>"
            )
            continue

        m = re.match(r"^(\s*)([-*+]|\d+\.)\s+(.*)$", line)
        if m:
            ordered = m.group(2) not in ("-", "*", "+")
            items = []

            def format_item(content):
                if interactive_chk:
                    cm = re.match(r"^\[([ xX])\]\s+(.*)$", content)
                    if cm:
                        cid = f"chk-{chk_counter[0]}"
                        chk_counter[0] += 1
                        checked = " checked" if cm.group(1).lower() == "x" else ""
                        return (
                            f'<label class="chk-label"><input type="checkbox" class="chk-box" '
                            f'data-chk="{cid}"{checked} onchange="onCheckChange(this)">'
                            f'<span class="chk-text">{inline(cm.group(2), cur_rel, reg, doc_id)}</span></label>'
                        )
                return inline(content, cur_rel, reg, doc_id)

            def new_item(content, level):
                return {
                    "level": level,
                    "parts": [format_item(content)],
                    "is_chk": bool(interactive_chk and re.match(r"^\[[ xX]\]\s+", content)),
                }

            items.append(new_item(m.group(3), len(m.group(1)) // 2))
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
                    if nx.startswith("```") and (len(lines[j]) - len(nx)) >= 2:
                        lang = nx[3:].strip().lower().split()[0] if nx[3:].strip() else ""
                        k = j + 1
                        cb = []
                        while k < n and not lines[k].strip().startswith("```"):
                            cb.append(lines[k])
                            k += 1
                        items[-1]["parts"].append(
                            f'<div class="codewrap"><button class="copy-btn" onclick="copyCode(this)">复制</button>'
                            f'<pre><code class="lang-{html.escape(lang)}">{highlight(chr(10).join(cb), lang)}</code></pre></div>'
                        )
                        i = k + 1
                        continue
                    if nx.startswith(">"):
                        qb = []
                        k = j
                        while k < n and lines[k].strip().startswith(">"):
                            qb.append(re.sub(r"^\s*>\s?", "", lines[k]))
                            k += 1
                        items[-1]["parts"].append(
                            f"<blockquote>{render_md(qb, None, cur_rel, reg, doc_id, interactive_chk, chk_counter)}</blockquote>"
                        )
                        i = k
                        continue
                    if is_block_start(lines[j]) and (len(lines[j]) - len(nx)) < 2:
                        i = j
                        break
                    i = j
                    continue
                lm = re.match(r"^(\s*)([-*+]|\d+\.)\s+(.*)$", cur)
                if lm:
                    items.append(new_item(lm.group(3), len(lm.group(1)) // 2))
                    i += 1
                    continue
                if (len(cur) - len(cur.lstrip())) >= 2 and not is_block_start(cur):
                    items[-1]["parts"][-1] += " " + inline(cur.strip(), cur_rel, reg, doc_id)
                    i += 1
                    continue
                break

            tag = "ol" if ordered else "ul"
            cls = ' class="chk-list"' if any(it["is_chk"] for it in items) else ""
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
                li_cls = ' class="chk-item"' if it["is_chk"] else ""
                body += f"<li{li_cls}>" + "".join(it["parts"]) + "</li>"
            body += "</ul>" * depth
            out.append(f"<{tag}{cls}>{body}</{tag}>")
            continue

        pbuf = [s]
        i += 1
        while i < n and lines[i].strip() and not is_block_start(lines[i]):
            pbuf.append(lines[i].strip())
            i += 1
        out.append(f"<p>{inline(' '.join(pbuf), cur_rel, reg, doc_id)}</p>")

    return "\n".join(out)


def parse_hal_header(txt: str):
    end = txt.find("*/")
    if end == -1:
        return "", [], "", []
    hdr = txt[:end]
    brief, notes, tbl_title, rows = "", [], "", []
    m = re.search(r"@brief\s+(.+)", hdr)
    if m:
        brief = m.group(1).strip()
    for line in hdr.splitlines():
        s = line.strip().lstrip("*").strip()
        if s.startswith("- "):
            notes.append(s[2:].strip())
        elif s.startswith("|") and s.endswith("|"):
            cells = [c.strip() for c in s.strip("|").split("|")]
            if len(cells) == 1:
                tbl_title = cells[0]
            elif len(cells) == 3 and cells[0] != "级别":
                rows.append(tuple(cells))
    return brief, notes, tbl_title, rows


def extract_hal_functions(txt: str):
    fn_re = re.compile(
        r"(?m)^(?P<sig>(?:MINI_WEAK\s+)?(?:mt_err_t|void|int|bool|size_t|uint16_t)\s+"
        r"(?:MINI_WARN_UNUSED_RESULT\s+)?(?P<name>hal_[a-zA-Z0-9_]+)\s*\([^;]*?\))\s*\n?\{"
    )
    funcs = []
    for m in fn_re.finditer(txt):
        name = m.group("name")
        sig = re.sub(r"\s+", " ", m.group("sig").strip())
        prefix = txt[: m.start()].rstrip()
        doc = ""
        if prefix.endswith("*/"):
            ds = prefix.rfind("/**")
            if ds != -1 and "*/" not in prefix[ds + 3 : -2]:
                doc = prefix[ds:]

        brace_start = txt.find("{", m.start())
        depth, pos, n = 0, brace_start, len(txt)
        while pos < n:
            ch = txt[pos]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    pos += 1
                    break
            pos += 1
        code = txt[m.start() : pos]

        fbrief, fnotes = "", []
        if doc:
            bm = re.search(r"@brief\s+(.+)", doc)
            if bm:
                fbrief = bm.group(1).strip()
            in_note = False
            for dl in doc.splitlines():
                ls = dl.strip().lstrip("/*").strip().rstrip("*/").strip()
                if not ls:
                    continue
                if ls.startswith("@note"):
                    in_note = True
                    rest = ls[5:].strip()
                    if rest and rest != "平台内部约定:":
                        fnotes.append(rest)
                elif ls.startswith("@"):
                    in_note = False
                elif in_note:
                    fnotes.append(ls)

        funcs.append({"name": name, "sig": sig, "brief": fbrief, "notes": fnotes, "code": code})
    return funcs


def render_hal_notes(notes):
    if not notes:
        return ""
    merged = []
    for ln in notes:
        if ln.startswith("- ") or ln.startswith("应做") or ln.startswith("不应做"):
            merged.append(ln.lstrip("- ").strip())
        elif merged:
            merged[-1] += " " + ln
        else:
            merged.append(ln)
    items = []
    for item in merged:
        esc = html.escape(item)
        if item.startswith("应做"):
            items.append(f'<li><span class="badge ok">应做</span> {esc[2:].lstrip(":： ")}</li>')
        elif item.startswith("不应做"):
            items.append(f'<li><span class="badge no">不应做</span> {esc[3:].lstrip(":： ")}</li>')
        else:
            items.append(f"<li>{esc}</li>")
    return '<ul class="note-list">' + "".join(items) + "</ul>"


def build_hal_section(search_index):
    # 预加载全部示例平台的函数实现与模块级元数据
    plat_funcs = {}
    plat_meta = {}
    plat_mod_counts = {}
    for ex in HAL_EXAMPLES:
        pkey = ex["key"]
        plat_funcs[pkey] = {}
        plat_meta[pkey] = {}
        cnt = 0
        for _, flist in HAL_GROUPS:
            for fname in flist:
                ex_fname = ex["filename_fn"](fname)
                ep = ex["dir"] / ex_fname
                if ep.exists():
                    cnt += 1
                    ex_txt = ep.read_text(encoding="utf-8")
                    brief_p, pnotes_p, _, _ = parse_hal_header(ex_txt)
                    plat_meta[pkey][fname] = {
                        "brief": brief_p,
                        "pnotes": pnotes_p,
                        "ex_fname": ex_fname,
                    }
                    plat_funcs[pkey][fname] = {
                        f["name"]: f["code"] for f in extract_hal_functions(ex_txt)
                    }
        plat_mod_counts[pkey] = cnt

    modules = {}
    total_funcs = 0
    for _, flist in HAL_GROUPS:
        for fname in flist:
            p = EXAMPLE_HAL / fname
            if not p.exists():
                continue
            txt = p.read_text(encoding="utf-8")
            brief, pnotes, tbl_title, rows = parse_hal_header(txt)
            funcs = extract_hal_functions(txt)
            total_funcs += len(funcs)
            modules[fname] = {
                "name": fname,
                "id": fname.replace(".", "_"),
                "brief": brief,
                "pnotes": pnotes,
                "tbl_title": tbl_title,
                "rows": rows,
                "funcs": funcs,
            }

    plat_btns = "".join(
        f'<button class="hal-plat-btn" data-plat="{ex["key"]}" onclick="setHalPlatform(\'{ex["key"]}\')">'
        f'<span class="plat-name">{html.escape(ex["label"])}</span>'
        f'<span class="plat-meta">{html.escape(ex["badge"])} · {plat_mod_counts[ex["key"]]}/{len(modules)}</span>'
        f"</button>"
        for ex in HAL_EXAMPLES
    )
    plat_bar_html = (
        '<div class="hal-plat-bar" id="hal-plat-bar">'
        '<div class="hal-plat-title">选择示例平台（同步切换下方所有 HAL 示例实现）</div>'
        f'<div class="hal-plat-btns">{plat_btns}</div>'
        "</div>"
    )

    nav_parts = []
    main_parts = [plat_bar_html]
    for gname, flist in HAL_GROUPS:
        nav_parts.append(f'<div class="nav-group-title">{html.escape(gname)}</div>')
        main_parts.append(f'<h2 class="group-heading">{html.escape(gname)}</h2>')
        for fname in flist:
            if fname not in modules:
                continue
            mod = modules[fname]
            dts_keys = " ".join(r[1] for r in mod["rows"])
            search_index.append({
                "t": fname,
                "s": mod["brief"] or gname,
                "k": (fname + " " + mod["brief"] + " " + dts_keys).lower(),
                "h": f"#mod-{mod['id']}",
                "c": "HAL",
            })
            for fn in mod["funcs"]:
                search_index.append({
                    "t": fn["name"],
                    "s": f"{fname} · {fn['brief']}" if fn["brief"] else fname,
                    "k": (fn["name"] + " " + fn["brief"] + " " + fname).lower(),
                    "h": f"#fn-{fn['name']}",
                    "c": "函数",
                })
            fn_links = "".join(
                f'<a class="nav-fn" href="#fn-{fn["name"]}">{html.escape(fn["name"])}</a>'
                for fn in mod["funcs"]
            )
            covered_plats = " ".join(
                ex["key"] for ex in HAL_EXAMPLES if fname in plat_funcs[ex["key"]]
            )
            nav_parts.append(
                f'<details class="nav-mod" data-plats="{covered_plats}">'
                f'<summary><a href="#mod-{mod["id"]}" class="nav-mod-link">{html.escape(fname)}</a>'
                f'<span class="cnt">{len(mod["funcs"])}</span></summary>'
                f'<div class="nav-fns">{fn_links}</div></details>'
            )

            plat_meta_blocks = []
            for ex in HAL_EXAMPLES:
                pkey = ex["key"]
                pm = plat_meta[pkey].get(fname)
                if not pm:
                    continue
                pm_brief = pm["brief"] or mod["brief"]
                pm_notes_html = (
                    f'<div class="port-notes"><strong>{html.escape(ex["label"])} 移植要点：</strong><ul>'
                    + "".join(f"<li>{html.escape(n)}</li>" for n in pm["pnotes"])
                    + "</ul></div>"
                    if pm["pnotes"]
                    else ""
                )
                plat_meta_blocks.append(
                    f'<div class="mod-plat-meta" data-plat="{pkey}">'
                    f'<div class="mod-file-bar"><code>{html.escape(ex["path_prefix"])}/{html.escape(pm["ex_fname"])}</code></div>'
                    f'<p class="mod-brief">{html.escape(pm_brief)}</p>'
                    f'{pm_notes_html}</div>'
                )

            missing_block = (
                f'<div class="mod-plat-missing hidden">'
                f'<div class="mod-missing-banner">当前所选平台未提供 <code>{html.escape(fname)}</code> 的独立示例文件，下方显示通用契约与可用参考实现。</div>'
                f'<p class="mod-brief">{html.escape(mod["brief"])}</p>'
                f'</div>'
            )

            if mod["rows"]:
                tr_html = "".join(
                    f'<tr><td><span class="lvl">{html.escape(r[0])}</span></td>'
                    f'<td><code>{html.escape(r[1])}</code></td>'
                    f'<td><code>{html.escape(r[2])}</code></td></tr>'
                    for r in mod["rows"]
                )
                vfs_html = (
                    f'<div class="vfs-box"><div class="vfs-title">{html.escape(mod["tbl_title"])}</div>'
                    f'<table class="vfs-tbl"><thead><tr><th>级别</th><th>DTS 属性</th><th>HAL 配置字段</th></tr></thead>'
                    f"<tbody>{tr_html}</tbody></table></div>"
                )
            else:
                vfs_html = f'<div class="vfs-box hal-only">{html.escape(mod["tbl_title"] or "HAL-Only: 无 VFS / 无 DTS")}</div>'

            # 该模块在各平台的可用状态徽章
            mod_plat_tags = "".join(
                f'<span class="mod-plat-tag {"ok" if fname in plat_funcs[ex["key"]] else "na"}" data-plat="{ex["key"]}">'
                f'{html.escape(ex["label"])}'
                + ("" if fname in plat_funcs[ex["key"]] else " (未覆盖)")
                + "</span>"
                for ex in HAL_EXAMPLES
            )

            fn_cards = []
            for fn in mod["funcs"]:
                brief_html = f'<p class="fn-brief">{html.escape(fn["brief"])}</p>' if fn["brief"] else ""
                ex_tabs = []
                ex_panes = []
                for ex in HAL_EXAMPLES:
                    pkey = ex["key"]
                    code = plat_funcs[pkey].get(fname, {}).get(fn["name"])
                    if code:
                        ex_fname = ex["filename_fn"](fname)
                        ex_tabs.append(
                            f'<button class="ex-tab" data-plat="{pkey}" onclick="pickFnPlat(this,\'{pkey}\')">'
                            f'{html.escape(ex["label"])}</button>'
                        )
                        ex_panes.append(
                            f'<div class="ex-pane" data-plat="{pkey}">'
                            f'<div class="ex-pane-meta">{html.escape(ex["path_prefix"])}/{html.escape(ex_fname)}</div>'
                            f'<div class="codewrap"><button class="copy-btn" onclick="copyCode(this)">复制</button>'
                            f'<pre><code>{highlight(code, "c")}</code></pre></div></div>'
                        )
                    else:
                        ex_tabs.append(
                            f'<button class="ex-tab na" data-plat="{pkey}" disabled title="该平台未包含此模块/函数">'
                            f'{html.escape(ex["label"])} (无)</button>'
                        )

                fn_cards.append(
                    f'<div class="fn-card" id="fn-{fn["name"]}">'
                    f'<div class="fn-head"><code class="fn-name">{html.escape(fn["name"])}</code>'
                    f'<a class="anchor" href="#fn-{fn["name"]}">#</a></div>'
                    f'<div class="fn-sig"><code>{html.escape(fn["sig"])}</code></div>'
                    f'{brief_html}{render_hal_notes(fn["notes"])}'
                    f'<details class="ex-box" data-fname="{html.escape(fname)}"><summary>查看示例实现 ({html.escape(fname)})</summary>'
                    f'<div class="ex-tabs">{"".join(ex_tabs)}</div>'
                    f'<div class="ex-fallback hidden">当前所选平台未实现此函数，已自动回退显示可用参考实现</div>'
                    f'{"".join(ex_panes)}</details></div>'
                )

            main_parts.append(
                f'<section class="mod-sec" id="mod-{mod["id"]}" data-plats="{covered_plats}">'
                f'<div class="mod-head"><h3>{html.escape(fname)}</h3>'
                f'<div class="mod-plats">{mod_plat_tags}</div></div>'
                f'{"".join(plat_meta_blocks)}{missing_block}{vfs_html}<div class="fn-list">{"".join(fn_cards)}</div></section>'
            )

    has_common = False
    for ex in HAL_EXAMPLES:
        for hdr_name, hdr_title, hdr_desc in ex.get("common_hdrs", []):
            hp = ex["dir"] / hdr_name
            if not hp.exists():
                continue
            if not has_common:
                nav_parts.append('<div class="nav-group-title">公共辅助</div>')
                has_common = True
            hid = "mod-" + hdr_name.replace(".", "_")
            nav_parts.append(f'<a class="nav-fn" href="#{hid}">{html.escape(hdr_name)}</a>')
            search_index.append({
                "t": hdr_name,
                "s": hdr_title,
                "k": f"{hdr_name} {hdr_title} {ex['label']} helper".lower(),
                "h": f"#{hid}",
                "c": "HAL",
            })
            main_parts.append(
                f'<section class="mod-sec mod-common" id="{hid}" data-common-plat="{ex["key"]}">'
                f'<div class="mod-head"><h3>{html.escape(hdr_name)} ({html.escape(hdr_title)})</h3>'
                f'<span class="mod-path">{html.escape(ex["path_prefix"])}/{html.escape(hdr_name)}</span></div>'
                f'<p class="mod-brief">{html.escape(hdr_desc)}</p>'
                f'<details class="ex-box" data-fname="{html.escape(hdr_name)}"><summary>查看 {html.escape(hdr_name)} 源码</summary>'
                '<div class="codewrap"><button class="copy-btn" onclick="copyCode(this)">复制</button>'
                f'<pre><code>{highlight(hp.read_text(encoding="utf-8"), "c")}</code></pre></div></details></section>'
            )

    return "".join(nav_parts), "".join(main_parts), len(modules), total_funcs


def build_doc_group_views(grouped, reg, search_index, tab_code):
    """构建中文或英文文档集合的侧栏树 + 单文档文章视图。"""
    flat_docs = []
    for gname, items in grouped:
        for it in items:
            flat_docs.append((gname, it))

    nav_parts = []
    articles_parts = []
    doc_meta = {}

    for idx, (gname, it) in enumerate(flat_docs):
        rel = it["rel"]
        did = it["id"]
        lines = (ROOT / rel).read_text(encoding="utf-8").splitlines()
        title = extract_title(lines, rel)
        it["title"] = title
        toc = []
        is_en_chk = rel == "porting/en/CHECKLIST.md"
        body_html = render_md(lines, toc, rel, reg, doc_id=did, interactive_chk=is_en_chk)

        # 查找中英文对应文档（支持 docs/cn <-> docs/en 与 porting/ <-> porting/en/）
        alt_id = ""
        alt_label = ""
        if rel.startswith("docs/cn/"):
            cand = "docs/en/" + rel[len("docs/cn/"):]
            if cand in reg:
                alt_id = reg[cand]["id"]
                alt_label = "EN 英文版"
        elif rel.startswith("docs/en/"):
            cand = "docs/cn/" + rel[len("docs/en/"):]
            if cand in reg:
                alt_id = reg[cand]["id"]
                alt_label = "中文版"
        elif rel.startswith("porting/en/"):
            cand = "porting/" + rel[len("porting/en/"):]
            if cand in reg:
                alt_id = reg[cand]["id"]
                alt_label = "中文版"
        elif rel.startswith("porting/"):
            cand = "porting/en/" + rel[len("porting/"):]
            if cand in reg:
                alt_id = reg[cand]["id"]
                alt_label = "EN 英文版"

        # 收集搜索索引（文档 + H2 章节；共享双语文档仅索引一次避免搜索重复）
        if not did.startswith("en-doc-"):
            heading_text = " ".join(t for _, t, _ in toc)
            search_index.append({
                "t": title,
                "s": f"{gname} · {rel}",
                "k": f"{title} {rel} {gname} {heading_text}".lower(),
                "h": f"#{did}",
                "c": "中文" if tab_code == "cn" else "EN",
            })
            for lvl, htitle, hsid in toc:
                if lvl == 2:
                    search_index.append({
                        "t": htitle,
                        "s": f"{title} ({rel})",
                        "k": f"{htitle} {title} {rel}".lower(),
                        "h": f"#{hsid}",
                        "c": "章节",
                    })

        # 上一篇 / 下一篇
        prev_html = ""
        next_html = ""
        if idx > 0:
            p_it = flat_docs[idx - 1][1]
            p_title = p_it.get("title") or extract_title((ROOT / p_it["rel"]).read_text(encoding="utf-8").splitlines(), p_it["rel"])
            prev_html = f'<a class="pager-btn prev" href="#{p_it["id"]}"><span class="pager-lbl">← 上一篇</span><span class="pager-title">{html.escape(p_title)}</span></a>'
        if idx + 1 < len(flat_docs):
            n_it = flat_docs[idx + 1][1]
            n_title = extract_title((ROOT / n_it["rel"]).read_text(encoding="utf-8").splitlines(), n_it["rel"])
            next_html = f'<a class="pager-btn next" href="#{n_it["id"]}"><span class="pager-lbl">下一篇 →</span><span class="pager-title">{html.escape(n_title)}</span></a>'

        badge_html = f'<span class="prio-badge {it["badge"].lower()}">{it["badge"]}</span>' if it["badge"] else ""
        alt_btn = f'<a class="alt-lang-btn" href="#{alt_id}">🌐 {alt_label}</a>' if alt_id else ""

        # 页内目录导航条
        toc_pills = ""
        if toc:
            links = "".join(
                f'<a class="ot-link lv{lvl}" href="#{sid}">{html.escape(ht)}</a>'
                for lvl, ht, sid in toc
            )
            toc_pills = f'<details class="page-toc" open><summary>本页目录 ({len(toc)})</summary><div class="page-toc-links">{links}</div></details>'

        articles_parts.append(
            f'<article class="doc-pane doc-article hidden" id="{did}" data-tab="{tab_code}">'
            f'<div class="doc-meta-bar">'
            f'<div class="doc-crumb"><span>{html.escape(gname)}</span><span class="sep">/</span>'
            f'<code>{html.escape(rel)}</code>{badge_html}</div>'
            f'<div class="doc-meta-actions">{alt_btn}</div>'
            f'</div>'
            f'{toc_pills}'
            f'<div class="doc-body">{body_html}</div>'
            f'<nav class="doc-pager">{prev_html}{next_html}</nav>'
            f'</article>'
        )
        doc_meta[did] = {"tab": tab_code, "rel": rel, "title": title}

    # 生成左侧分组目录
    for gname, items in grouped:
        links = []
        for it in items:
            b = f'<span class="nav-badge {it["badge"].lower()}">{it["badge"]}</span>' if it["badge"] else ""
            short = it["title"]
            links.append(
                f'<a class="nav-doc" href="#{it["id"]}" data-doc="{it["id"]}" title="{html.escape(it["rel"])}">'
                f'<span class="nav-doc-t">{html.escape(short)}</span>{b}</a>'
            )
        nav_parts.append(
            f'<details class="nav-group" open>'
            f'<summary class="nav-group-sum"><span>{html.escape(gname)}</span><span class="cnt">{len(items)}</span></summary>'
            f'<div class="nav-group-body">{"".join(links)}</div></details>'
        )

    return "".join(nav_parts), "".join(articles_parts), doc_meta, len(flat_docs)


def main():
    reg, cn_grouped, en_grouped = build_doc_registry()
    search_index = []

    cn_nav, cn_articles, cn_meta, cn_cnt = build_doc_group_views(cn_grouped, reg, search_index, "cn")
    en_nav, en_articles, en_meta, en_cnt = build_doc_group_views(en_grouped, reg, search_index, "en")

    # 交互式移植清单
    chk_toc = []
    chk_counter = [0]
    chk_rel = "porting/CHECKLIST.md"
    chk_html = render_md(
        (ROOT / chk_rel).read_text(encoding="utf-8").splitlines(),
        chk_toc,
        chk_rel,
        reg,
        doc_id="chk",
        interactive_chk=True,
        chk_counter=chk_counter,
    )
    chk_nav = "".join(
        f'<a class="nav-guide lv{lvl}" href="#{sid}">{html.escape(title)}</a>'
        for lvl, title, sid in chk_toc
    )
    search_index.append({
        "t": "移植验收清单 (CHECKLIST)",
        "s": f"porting/CHECKLIST.md · {chk_counter[0]} 项可交互勾选",
        "k": "checklist 移植清单 验收",
        "h": "#tab-checklist",
        "c": "清单",
    })

    # HAL 目录与 CH32V307 示例
    hal_nav, hal_main, mod_cnt, fn_cnt = build_hal_section(search_index)

    total_docs = len(reg)
    default_cn_id = reg["docs/cn/SUMMARY.md"]["id"] if "docs/cn/SUMMARY.md" in reg else next(iter(cn_meta))
    default_en_id = reg["docs/en/SUMMARY.md"]["id"] if "docs/en/SUMMARY.md" in reg else next(iter(en_meta))

    doc_tab_map = {**{k: v["tab"] for k, v in cn_meta.items()}, **{k: v["tab"] for k, v in en_meta.items()}}
    search_json = json.dumps(search_index, ensure_ascii=False).replace("</", "<\\/")
    doc_tab_json = json.dumps(doc_tab_map, ensure_ascii=False)

    page = f"""<!DOCTYPE html>
<html lang="zh-CN" data-theme="pastel">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>mini-tree 文档中心 · 全量文档 / HAL 示例 / 移植清单</title>
<style>
/* 1. 默认主题：淡蓝微紫底 + 粉红选中态 */
:root, [data-theme="pastel"] {{
  --bg:#edf1ff; --bg-grad:linear-gradient(135deg,#eaf1ff 0%,#f2edff 100%);
  --panel:#e6ebfc; --card:#f8f9ff; --card-alt:#eef1fe; --border:#cfd6f4;
  --text:#252a45; --heading:#1a1f36; --muted:#5c6488;
  --accent:#ec4899; --accent-hover:#db2777; --accent-soft:rgba(236,72,153,.14);
  --sel-bg:#fbcfe8; --sel-text:#831843;
  --ok-bg:rgba(22,163,74,.14); --ok-text:#15803d;
  --no-bg:rgba(225,29,72,.13); --no-text:#be123c;
  --code-bg:#f2f4fe; --code-text:#232842; --code-inline:#7c3aed;
  --toolbar-bg:rgba(237,241,255,.92); --lvl-bg:#dde3fb; --lvl-text:#312e81;
  --kw:#be185d; --cm:#7a82a6; --st:#0f766e; --nm:#b45309;
}}
/* 2. 浅蓝粉紫主题：清爽浅蓝底 + 淡紫偏粉红选中态 */
[data-theme="sky-orchid"] {{
  --bg:#e6f4ff; --bg-grad:linear-gradient(135deg,#e2f2ff 0%,#eef7ff 100%);
  --panel:#d9ecfe; --card:#f5faff; --card-alt:#e7f3fe; --border:#bddaf7;
  --text:#1d3048; --heading:#122338; --muted:#4f6b8a;
  --accent:#c86dd7; --accent-hover:#b452c5; --accent-soft:rgba(200,109,215,.16);
  --sel-bg:#f5d0fe; --sel-text:#701a75;
  --ok-bg:rgba(16,185,129,.15); --ok-text:#047857;
  --no-bg:rgba(225,29,72,.13); --no-text:#be123c;
  --code-bg:#edf6ff; --code-text:#1b2e44; --code-inline:#a21caf;
  --toolbar-bg:rgba(230,244,255,.92); --lvl-bg:#f3e0fa; --lvl-text:#7e22ce;
  --kw:#a855f7; --cm:#6884a3; --st:#0d9488; --nm:#c2410c;
}}
/* 3. 亮色主题 */
[data-theme="light"] {{
  --bg:#f8fafc; --bg-grad:none;
  --panel:#ffffff; --card:#ffffff; --card-alt:#f1f5f9; --border:#e2e8f0;
  --text:#1e293b; --heading:#0f172a; --muted:#64748b;
  --accent:#2563eb; --accent-hover:#1d4ed8; --accent-soft:rgba(37,99,235,.1);
  --sel-bg:#bfdbfe; --sel-text:#1e3a8a;
  --ok-bg:rgba(22,163,74,.12); --ok-text:#15803d;
  --no-bg:rgba(220,38,38,.12); --no-text:#b91c1c;
  --code-bg:#f8fafc; --code-text:#0f172a; --code-inline:#1d4ed8;
  --toolbar-bg:rgba(248,250,252,.94); --lvl-bg:#e2e8f0; --lvl-text:#0f172a;
  --kw:#7c3aed; --cm:#64748b; --st:#047857; --nm:#b45309;
}}
/* 4. 暗色主题 */
[data-theme="dark"] {{
  --bg:#0f172a; --bg-grad:none;
  --panel:#111827; --card:#1e293b; --card-alt:#172033; --border:#334155;
  --text:#e2e8f0; --heading:#f8fafc; --muted:#94a3b8;
  --accent:#38bdf8; --accent-hover:#7dd3fc; --accent-soft:rgba(56,189,248,.14);
  --sel-bg:#0369a1; --sel-text:#f0f9ff;
  --ok-bg:rgba(34,197,94,.18); --ok-text:#4ade80;
  --no-bg:rgba(248,113,113,.18); --no-text:#fca5a5;
  --code-bg:#0b1220; --code-text:#e2e8f0; --code-inline:#93c5fd;
  --toolbar-bg:rgba(15,23,42,.92); --lvl-bg:#334155; --lvl-text:#f8fafc;
  --kw:#c084fc; --cm:#64748b; --st:#86efac; --nm:#fbbf24;
}}
* {{ box-sizing:border-box; }}
::selection {{ background:var(--sel-bg); color:var(--sel-text); }}
html {{ scroll-behavior:smooth; }}
body {{
  margin:0;
  font-family:-apple-system,BlinkMacSystemFont,"SF Pro Text","SF Pro Display","PingFang SC","HarmonyOS Sans SC","Hiragino Sans GB","Microsoft YaHei","Segoe UI",Roboto,sans-serif;
  -webkit-font-smoothing:antialiased; -moz-osx-font-smoothing:grayscale; text-rendering:optimizeLegibility;
  font-variant-numeric:tabular-nums;
  background:var(--bg); background-image:var(--bg-grad); background-attachment:fixed;
  color:var(--text); min-height:100vh; display:flex; flex-direction:column;
}}
a {{ color:var(--accent); text-decoration:none; }}
a:hover {{ color:var(--accent-hover); text-decoration:underline; }}

/* 细滚动条 */
::-webkit-scrollbar {{ width:6px; height:6px; }}
::-webkit-scrollbar-track {{ background:transparent; }}
::-webkit-scrollbar-thumb {{ background:var(--border); border-radius:99px; }}
::-webkit-scrollbar-thumb:hover {{ background:var(--muted); }}

/* 顶部统一导航栏 */
.topbar {{
  position:sticky; top:0; z-index:30; height:58px; padding:0 20px;
  background:var(--toolbar-bg); backdrop-filter:saturate(180%) blur(16px); -webkit-backdrop-filter:saturate(180%) blur(16px);
  border-bottom:1px solid var(--border);
  display:flex; align-items:center; justify-content:space-between; gap:14px;
}}
.top-left, .top-center, .top-right {{ display:flex; align-items:center; gap:10px; }}
.top-left {{ min-width:0; }}
.side-toggle {{
  width:34px; height:34px; border-radius:10px; border:1px solid var(--border);
  background:var(--card); color:var(--text); font-size:15px; cursor:pointer;
  display:inline-flex; align-items:center; justify-content:center; flex-shrink:0;
  transition:all .18s ease;
}}
.side-toggle:hover {{ border-color:var(--accent); color:var(--accent); background:var(--accent-soft); }}
.brand-inline {{ display:flex; align-items:baseline; gap:10px; min-width:0; }}
.brand-inline h1 {{ margin:0; font-size:16px; font-weight:700; letter-spacing:-0.02em; color:var(--heading); white-space:nowrap; }}
.brand-inline .sub {{ font-size:12px; color:var(--muted); white-space:nowrap; overflow:hidden; text-overflow:ellipsis; }}

.app-shell {{ flex:1; display:flex; min-height:calc(100vh - 58px); }}

aside {{
  width:296px; min-width:250px; height:calc(100vh - 58px); position:sticky; top:58px;
  background:var(--panel); border-right:1px solid var(--border);
  display:flex; flex-direction:column; flex-shrink:0; transition:margin-left .18s ease;
}}
body.side-collapsed aside {{ display:none; }}

.search-wrap {{ padding:14px 12px 12px; border-bottom:1px solid var(--border); }}
.search-wrap input {{
  width:100%; padding:9px 13px; border-radius:11px; border:1px solid var(--border);
  background:var(--card); color:var(--text); font-size:13px; outline:none; transition:all .18s ease;
}}
.search-wrap input:focus {{ border-color:var(--accent); box-shadow:0 0 0 3px var(--accent-soft); }}
.nav-tools {{ display:flex; gap:6px; margin-top:8px; }}
.nav-tools button, .topbar button.act-btn {{
  padding:6px 11px; font-size:12px; font-weight:500; border-radius:9px; border:1px solid var(--border);
  background:var(--card); color:var(--text); cursor:pointer; transition:all .18s ease; white-space:nowrap;
}}
.nav-tools button {{ flex:1; }}
.nav-tools button:hover, .topbar button.act-btn:hover {{ border-color:var(--accent); color:var(--accent); }}
.nav-scroll {{ flex:1; overflow-y:auto; padding:8px 10px 32px; }}

/* 左侧文档分组树 */
.nav-group {{ margin:4px 0 8px; }}
.nav-group-sum {{
  list-style:none; cursor:pointer; padding:5px 8px; border-radius:6px;
  display:flex; align-items:center; justify-content:space-between;
  font-size:12px; font-weight:700; color:var(--muted); user-select:none;
}}
.nav-group-sum:hover {{ background:var(--accent-soft); color:var(--accent); }}
.nav-group-body {{ padding:2px 0 2px 6px; }}
.nav-doc {{
  display:flex; align-items:center; justify-content:space-between; gap:6px;
  padding:5px 8px; border-radius:6px; font-size:12.5px; color:var(--text); margin:1px 0;
}}
.nav-doc-t {{ overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }}
.nav-doc:hover {{ background:var(--accent-soft); color:var(--accent); text-decoration:none; }}
.nav-doc.active {{ background:var(--accent); color:#fff; font-weight:600; }}
.nav-doc.active .nav-badge {{ background:rgba(255,255,255,.25); color:#fff; border-color:transparent; }}
.nav-badge, .prio-badge {{
  font-size:10px; font-weight:700; padding:1px 5px; border-radius:4px; flex-shrink:0;
  background:var(--lvl-bg); color:var(--lvl-text);
}}
.nav-badge.p0, .prio-badge.p0 {{ background:var(--accent-soft); color:var(--accent); }}

/* 全局搜索结果 */
.search-res-head {{ font-size:11.5px; color:var(--muted); padding:4px 6px 8px; }}
.sr-item {{
  display:block; padding:7px 8px; border-radius:6px; margin-bottom:4px;
  background:var(--card); border:1px solid var(--border); color:var(--text);
}}
.sr-item:hover {{ border-color:var(--accent); background:var(--accent-soft); text-decoration:none; }}
.sr-top {{ display:flex; align-items:center; justify-content:space-between; gap:6px; }}
.sr-title {{ font-size:12.5px; font-weight:600; color:var(--heading); overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }}
.sr-cat {{ font-size:10px; padding:1px 5px; border-radius:4px; background:var(--lvl-bg); color:var(--lvl-text); flex-shrink:0; }}
.sr-sub {{ font-size:11px; color:var(--muted); margin-top:2px; overflow:hidden; text-overflow:ellipsis; white-space:nowrap; }}

.nav-guide {{ display:block; padding:5px 8px; border-radius:5px; font-size:13px; color:var(--text); margin:1px 0; }}
.nav-guide.lv2 {{ font-weight:600; margin-top:6px; color:var(--heading); }}
.nav-guide.lv3 {{ padding-left:20px; font-size:12.5px; color:var(--muted); }}
.nav-guide:hover {{ background:var(--accent-soft); color:var(--accent); text-decoration:none; }}
.nav-guide.active {{ background:var(--accent); color:#fff; font-weight:600; }}

.nav-group-title {{ font-size:11px; text-transform:uppercase; color:var(--muted); margin:12px 6px 4px; font-weight:600; }}
.nav-mod {{ margin:2px 0; }}
.nav-mod summary {{
  list-style:none; cursor:pointer; padding:5px 8px; border-radius:6px; display:flex;
  align-items:center; justify-content:space-between; font-size:13px;
}}
.nav-mod summary:hover, .nav-mod[open] > summary {{ background:var(--accent-soft); }}
.nav-mod-link {{ color:var(--heading); font-weight:600; }}
.nav-mod-link.active {{ color:var(--accent); }}
.cnt {{ font-size:11px; background:var(--card); color:var(--muted); padding:1px 6px; border-radius:10px; border:1px solid var(--border); }}
.nav-fns {{ padding:2px 0 4px 14px; border-left:1px solid var(--border); margin-left:10px; }}
.nav-fn {{ display:block; padding:3px 8px; font-size:12px; color:var(--muted); font-family:ui-monospace,SFMono-Regular,Consolas,monospace; border-radius:4px; white-space:nowrap; overflow:hidden; text-overflow:ellipsis; }}
.nav-fn:hover {{ background:var(--accent-soft); color:var(--accent); text-decoration:none; }}
.nav-fn.active {{ background:var(--accent); color:#fff; font-weight:600; }}

main {{ flex:1; min-width:0; padding:24px 36px 88px; }}
#view-cn, #view-en, #view-hal, #view-checklist {{ max-width:1020px; margin:0 auto; }}
.pill-tabs, .theme-switcher {{
  display:inline-flex; gap:3px; padding:3px; border:1px solid var(--border); border-radius:12px;
  background:var(--card-alt);
}}
.pill-tabs button, .theme-switcher button {{
  border:none; border-radius:9px; padding:6px 13px; font-size:12.5px; color:var(--muted);
  background:transparent; cursor:pointer; transition:all .18s ease; white-space:nowrap;
}}
.pill-tabs button {{ font-weight:600; }}
.pill-tabs button:hover, .theme-switcher button:hover {{ color:var(--heading); background:var(--accent-soft); }}
.pill-tabs button.active, .theme-switcher button.active {{
  background:var(--card); color:var(--accent); font-weight:600;
  box-shadow:0 1px 4px rgba(15,23,42,.08);
}}

/* 文档阅读区 */
.doc-pane {{
  background:var(--card); border:1px solid var(--border); border-radius:16px;
  padding:28px 34px; line-height:1.76; box-shadow:0 2px 14px rgba(15,23,42,.04);
}}
.doc-meta-bar {{
  display:flex; align-items:center; justify-content:space-between; gap:10px; flex-wrap:wrap;
  padding-bottom:12px; margin-bottom:14px; border-bottom:1px solid var(--border); font-size:12.5px; color:var(--muted);
}}
.doc-crumb {{ display:flex; align-items:center; gap:6px; flex-wrap:wrap; }}
.doc-crumb .sep {{ opacity:.5; }}
.alt-lang-btn {{
  padding:3px 10px; border-radius:6px; border:1px solid var(--border);
  background:var(--card); color:var(--accent); font-size:12px; font-weight:600;
}}
.alt-lang-btn:hover {{ background:var(--accent); color:#fff; border-color:var(--accent); text-decoration:none; }}

.page-toc {{
  background:var(--card); border:1px solid var(--border); border-radius:8px;
  margin-bottom:18px; padding:6px 12px;
}}
.page-toc summary {{ cursor:pointer; font-size:12.5px; font-weight:600; color:var(--muted); user-select:none; }}
.page-toc-links {{ display:flex; flex-wrap:wrap; gap:6px; margin-top:8px; padding-top:8px; border-top:1px solid var(--border); }}
.ot-link {{
  font-size:12px; padding:2px 8px; border-radius:5px; background:var(--card-alt); color:var(--text);
  border:1px solid var(--border);
}}
.ot-link.lv3 {{ font-size:11.5px; color:var(--muted); }}
.ot-link:hover {{ border-color:var(--accent); color:var(--accent); background:var(--accent-soft); text-decoration:none; }}

.doc-pane h1 {{ margin-top:0; font-size:24px; font-weight:700; letter-spacing:-0.02em; color:var(--heading); border-bottom:1px solid var(--border); padding-bottom:10px; }}
.doc-pane h2 {{ margin:28px 0 12px; font-size:18.5px; font-weight:700; letter-spacing:-0.015em; color:var(--accent); border-bottom:1px solid var(--border); padding-bottom:6px; scroll-margin-top:72px; }}
.doc-pane h3 {{ margin:20px 0 8px; font-size:15.5px; font-weight:600; color:var(--heading); scroll-margin-top:72px; }}
.doc-pane h4 {{ margin:14px 0 6px; font-size:14.5px; font-weight:600; color:var(--heading); scroll-margin-top:72px; }}
.doc-pane .selflink {{ color:var(--muted); margin-right:6px; opacity:.5; font-weight:400; }}
.doc-pane h2:hover .selflink, .doc-pane h3:hover .selflink {{ opacity:1; color:var(--accent); }}
.doc-pane p {{ margin:9px 0; font-size:14.5px; }}
.doc-pane ul, .doc-pane ol {{ margin:6px 0 14px; padding-left:22px; font-size:14.5px; }}
.doc-pane li {{ margin:4px 0; }}
.doc-pane blockquote {{ margin:12px 0; padding:10px 14px; background:var(--accent-soft); border-left:3px solid var(--accent); border-radius:6px; }}
.doc-pane blockquote p {{ margin:4px 0; }}
.doc-pane hr {{ border:none; border-top:1px solid var(--border); margin:20px 0; }}
.doc-pane code {{ font-family:ui-monospace,SFMono-Regular,Consolas,monospace; font-size:12.5px; background:var(--code-bg); color:var(--code-inline); padding:1px 5px; border-radius:4px; }}
.doc-pane pre code {{ background:none; color:var(--code-text); padding:0; }}
.tablewrap {{ overflow-x:auto; margin:12px 0 16px; border:1px solid var(--border); border-radius:8px; background:var(--card); }}
.tablewrap table {{ width:100%; border-collapse:collapse; font-size:13px; }}
.tablewrap th, .tablewrap td {{ padding:7px 11px; border-bottom:1px solid var(--border); }}
.tablewrap th {{ background:var(--card-alt); color:var(--heading); font-weight:600; text-align:left; }}
.tablewrap tbody tr:nth-child(even) {{ background:var(--code-bg); }}
.tablewrap tbody tr:hover {{ background:var(--accent-soft); }}

.doc-pager {{ display:flex; justify-content:space-between; gap:12px; margin-top:28px; padding-top:16px; border-top:1px solid var(--border); flex-wrap:wrap; }}
.pager-btn {{
  flex:1; min-width:200px; padding:10px 14px; border-radius:8px; border:1px solid var(--border);
  background:var(--card); display:flex; flex-direction:column; gap:3px;
}}
.pager-btn.next {{ text-align:right; }}
.pager-btn:hover {{ border-color:var(--accent); background:var(--accent-soft); text-decoration:none; }}
.pager-lbl {{ font-size:11.5px; color:var(--muted); }}
.pager-title {{ font-size:13.5px; font-weight:600; color:var(--heading); }}

/* 交互式移植清单 */
.chk-bar {{
  display:flex; align-items:center; justify-content:space-between; gap:14px; flex-wrap:wrap;
  background:var(--card); border:1px solid var(--border); border-radius:10px; padding:12px 16px; margin-bottom:16px;
}}
.chk-prog-wrap {{ flex:1; min-width:200px; }}
.chk-prog-text {{ font-size:13px; font-weight:600; color:var(--heading); margin-bottom:6px; }}
.chk-prog-track {{ height:8px; border-radius:99px; background:var(--card-alt); overflow:hidden; border:1px solid var(--border); }}
.chk-prog-fill {{ height:100%; width:0%; background:var(--accent); transition:width .2s ease; }}
.chk-list {{ list-style:none; padding-left:4px !important; }}
.chk-item {{ padding:8px 12px; margin:8px 0 !important; background:var(--card); border:1px solid var(--border); border-radius:8px; }}
.chk-label {{ display:flex; align-items:flex-start; gap:10px; cursor:pointer; }}
.chk-box {{ margin-top:4px; width:16px; height:16px; accent-color:var(--accent); cursor:pointer; flex-shrink:0; }}
.chk-box:checked + .chk-text {{ text-decoration:line-through; color:var(--muted); }}

/* HAL 目录卡片与多平台切换 */
.hal-plat-bar {{
  position:sticky; top:66px; z-index:15;
  background:var(--toolbar-bg); backdrop-filter:saturate(180%) blur(16px); -webkit-backdrop-filter:saturate(180%) blur(16px);
  border:1px solid var(--border); border-radius:16px;
  padding:14px 16px; margin-bottom:20px; box-shadow:0 4px 18px rgba(15,23,42,.06);
}}
.hal-plat-title {{ font-size:12px; font-weight:600; color:var(--muted); margin-bottom:10px; }}
.hal-plat-btns {{ display:grid; grid-template-columns:repeat(auto-fit, minmax(190px, 1fr)); gap:8px; }}
.hal-plat-btn {{
  display:flex; flex-direction:column; align-items:flex-start; gap:3px;
  padding:10px 14px; border-radius:12px; border:1px solid var(--border);
  background:var(--card); color:var(--text); cursor:pointer; text-align:left; transition:all .18s ease;
}}
.hal-plat-btn:hover {{ border-color:var(--accent); background:var(--accent-soft); transform:translateY(-1px); }}
.hal-plat-btn.active {{ border-color:var(--accent); background:var(--accent); color:#fff; box-shadow:0 4px 12px var(--accent-soft); }}
.plat-name {{ font-size:14px; font-weight:700; letter-spacing:-0.01em; }}
.plat-meta {{ font-size:11.5px; opacity:.84; }}

.group-heading {{ margin:28px 0 12px; font-size:18px; font-weight:700; letter-spacing:-0.015em; color:var(--accent); border-bottom:1px solid var(--border); padding-bottom:6px; scroll-margin-top:76px; }}
.mod-sec {{
  margin:18px 0 28px; background:var(--card); border:1px solid var(--border); border-radius:16px;
  padding:20px 24px; scroll-margin-top:76px; box-shadow:0 2px 12px rgba(15,23,42,.03); transition:opacity .2s ease;
}}
.mod-sec.mod-uncovered {{ opacity:.78; }}
.mod-head {{ display:flex; align-items:center; justify-content:space-between; gap:10px; flex-wrap:wrap; }}
.mod-head h3 {{ margin:0; font-size:19px; font-weight:700; letter-spacing:-0.01em; color:var(--heading); font-family:"SF Mono",ui-monospace,Consolas,monospace; }}
.mod-path {{ font-size:12px; color:var(--muted); font-family:"SF Mono",ui-monospace,Consolas,monospace; }}
.mod-file-bar {{ margin:8px 0 4px; font-size:12px; color:var(--muted); font-family:"SF Mono",ui-monospace,Consolas,monospace; }}
.mod-file-bar code {{ background:var(--code-bg); padding:2px 8px; border-radius:6px; border:1px solid var(--border); color:var(--code-inline); }}
.mod-missing-banner {{
  margin:10px 0 8px; padding:9px 13px; border-radius:10px; font-size:12.5px;
  background:var(--no-bg); color:var(--no-text); border:1px solid rgba(225,29,72,.2);
}}
.mod-plats {{ display:flex; flex-wrap:wrap; gap:5px; }}
.mod-plat-tag {{ font-size:11px; padding:2px 8px; border-radius:7px; border:1px solid var(--border); background:var(--card-alt); color:var(--text); transition:all .15s; }}
.mod-plat-tag.ok {{ border-color:var(--accent); color:var(--accent); background:var(--accent-soft); font-weight:600; }}
.mod-plat-tag.active-plat {{ background:var(--accent); color:#fff; border-color:var(--accent); }}
.mod-plat-tag.na {{ opacity:.48; }}
.nav-mod.mod-na > summary {{ opacity:.52; }}
.mod-brief {{ margin:6px 0 12px; color:var(--text); font-size:14px; line-height:1.65; }}
.port-notes {{ background:var(--accent-soft); border-left:3px solid var(--accent); padding:10px 14px; border-radius:10px; margin-bottom:14px; font-size:13px; }}
.port-notes ul {{ margin:6px 0 0; padding-left:18px; }}
.port-notes li {{ margin:3px 0; }}
.vfs-box {{ margin:12px 0 16px; border:1px solid var(--border); border-radius:12px; overflow:hidden; background:var(--card-alt); }}
.vfs-box.hal-only {{ padding:10px 14px; background:var(--code-bg); color:var(--muted); font-size:13px; }}
.vfs-title {{ background:var(--panel); padding:8px 12px; font-size:13px; font-weight:600; color:var(--heading); border-bottom:1px solid var(--border); }}
.vfs-tbl {{ width:100%; border-collapse:collapse; font-size:12.5px; }}
.vfs-tbl th, .vfs-tbl td {{ padding:7px 11px; border-bottom:1px solid var(--border); text-align:left; vertical-align:top; }}
.vfs-tbl th {{ background:var(--code-bg); color:var(--muted); font-weight:600; }}
.vfs-tbl code {{ font-family:"SF Mono",ui-monospace,Consolas,monospace; color:var(--code-inline); }}
.lvl {{ display:inline-block; padding:2px 7px; border-radius:6px; background:var(--lvl-bg); color:var(--lvl-text); font-size:11px; white-space:nowrap; }}

.fn-card {{ margin:12px 0; padding:16px 18px; background:var(--panel); border:1px solid var(--border); border-radius:12px; scroll-margin-top:72px; transition:border-color .18s, box-shadow .18s; }}
.fn-card:target {{ border-color:var(--accent); box-shadow:0 0 0 2px var(--accent-soft); }}
.fn-head {{ display:flex; align-items:center; gap:8px; }}
.fn-name {{ font-size:15px; font-weight:700; color:var(--accent); font-family:ui-monospace,Consolas,monospace; }}
.anchor {{ color:var(--muted); font-size:13px; }}
.fn-sig {{ margin:6px 0 8px; padding:6px 10px; background:var(--code-bg); border:1px solid var(--border); border-radius:6px; overflow-x:auto; font-size:12.5px; color:var(--code-text); }}
.fn-brief {{ margin:4px 0 8px; font-size:13.5px; color:var(--heading); }}
.note-list {{ margin:4px 0 10px; padding-left:18px; font-size:13px; color:var(--text); }}
.note-list li {{ margin:4px 0; line-height:1.5; }}
.badge {{ display:inline-block; padding:1px 6px; border-radius:4px; font-size:11px; font-weight:600; margin-right:4px; }}
.badge.ok {{ background:var(--ok-bg); color:var(--ok-text); }}
.badge.no {{ background:var(--no-bg); color:var(--no-text); }}

.ex-box {{ margin-top:8px; border:1px solid var(--border); border-radius:8px; background:var(--code-bg); overflow:hidden; }}
.ex-box summary {{ cursor:pointer; padding:8px 12px; font-size:12.5px; color:var(--accent); font-weight:600; user-select:none; }}
.ex-box summary:hover {{ background:var(--accent-soft); }}
.ex-tabs {{ display:flex; flex-wrap:wrap; gap:6px; padding:8px 12px; background:var(--card-alt); border-top:1px solid var(--border); border-bottom:1px solid var(--border); }}
.ex-tab {{
  padding:4px 10px; font-size:11.5px; font-weight:600; border-radius:6px;
  border:1px solid var(--border); background:var(--card); color:var(--text); cursor:pointer; transition:all .15s;
}}
.ex-tab:hover:not(:disabled) {{ border-color:var(--accent); color:var(--accent); }}
.ex-tab.active {{ background:var(--accent); color:#fff; border-color:var(--accent); }}
.ex-tab.na {{ opacity:.42; cursor:not-allowed; }}
.ex-fallback {{ font-size:11.5px; color:var(--muted); padding:6px 12px; background:var(--accent-soft); border-bottom:1px solid var(--border); }}
.ex-pane-meta {{ font-size:11px; color:var(--muted); font-family:ui-monospace,Consolas,monospace; padding:6px 12px 0; }}
.codewrap {{ position:relative; margin:10px 0; border:1px solid var(--border); border-radius:8px; background:var(--code-bg); overflow:hidden; }}
.ex-box .codewrap {{ margin:0; border:none; border-radius:0; }}
.langtag {{ position:absolute; top:6px; left:10px; font-size:10.5px; color:var(--muted); text-transform:uppercase; font-family:ui-monospace,Consolas,monospace; }}
.copy-btn {{
  position:absolute; top:6px; right:10px; z-index:2; padding:3px 8px; font-size:11px;
  border:1px solid var(--border); background:var(--card); color:var(--text); border-radius:4px; cursor:pointer;
}}
.copy-btn:hover {{ border-color:var(--accent); color:var(--accent); }}
pre {{ margin:0; padding:26px 14px 12px; overflow:auto; max-height:540px; font-size:12.5px; line-height:1.54; font-family:ui-monospace,SFMono-Regular,Consolas,monospace; color:var(--code-text); }}
.ex-box pre {{ padding-top:10px; max-height:460px; }}
.kw {{ color:var(--kw); font-weight:600; }} .cm {{ color:var(--cm); }} .st {{ color:var(--st); }} .nm {{ color:var(--nm); }}

.back-top {{
  position:fixed; right:22px; bottom:22px; width:40px; height:40px; border-radius:50%;
  border:1px solid var(--border); background:var(--card); color:var(--accent); font-size:16px;
  cursor:pointer; box-shadow:0 4px 14px rgba(0,0,0,.14); display:flex; align-items:center; justify-content:center; z-index:30;
  opacity:0; transform:translateY(10px); pointer-events:none; transition:opacity .2s, transform .2s, background .15s;
}}
.back-top.show {{ opacity:1; transform:translateY(0); pointer-events:auto; }}
.back-top:hover {{ background:var(--accent); color:#fff; border-color:var(--accent); }}
.hidden {{ display:none !important; }}
@media (max-width: 1120px) {{
  .brand-inline .sub {{ display:none; }}
}}
@media (max-width: 900px) {{
  .topbar {{ height:auto; padding:8px 12px; flex-wrap:wrap; }}
  aside {{
    position:fixed; left:0; top:56px; bottom:0; width:272px; z-index:35;
    box-shadow:6px 0 24px rgba(0,0,0,.18);
  }}
  body.side-collapsed aside {{ display:none; }}
  main {{ padding:14px 14px 60px; }}
  .hal-plat-bar {{ position:static; }}
}}
</style>
</head>
<body>
<header class="topbar">
  <div class="top-left">
    <button class="side-toggle" title="展开/收起侧栏" onclick="document.body.classList.toggle('side-collapsed')">☰</button>
    <div class="brand-inline">
      <h1>mini-tree 文档中心</h1>
      <span class="sub">{total_docs} 篇文档 · {mod_cnt} HAL / {fn_cnt} 函数</span>
    </div>
  </div>
  <div class="top-center">
    <div class="pill-tabs">
      <button data-tab="cn" onclick="switchTab('cn')">中文文档 ({cn_cnt})</button>
      <button data-tab="hal" onclick="switchTab('hal')">HAL 与示例 ({mod_cnt}/{fn_cnt})</button>
      <button data-tab="checklist" onclick="switchTab('checklist')">移植清单</button>
      <button data-tab="en" onclick="switchTab('en')">English ({en_cnt})</button>
    </div>
  </div>
  <div class="top-right">
    <button class="act-btn hidden" id="btn-ex-open" onclick="toggleExamples(true)">展开示例</button>
    <button class="act-btn hidden" id="btn-ex-close" onclick="toggleExamples(false)">折叠示例</button>
    <button class="act-btn hidden" id="btn-chk-reset" onclick="resetChecks()">重置勾选</button>
    <div class="theme-switcher" title="切换配色主题">
      <button data-t="pastel" onclick="setTheme('pastel')">淡紫蓝</button>
      <button data-t="sky-orchid" onclick="setTheme('sky-orchid')">浅蓝粉紫</button>
      <button data-t="light" onclick="setTheme('light')">亮色</button>
      <button data-t="dark" onclick="setTheme('dark')">暗色</button>
    </div>
  </div>
</header>

<div class="app-shell">
<aside id="sidebar">
  <div class="search-wrap">
    <input id="q" type="search" placeholder="全局搜索文档/章节/HAL/函数 (按 / 聚焦)..." oninput="onSearch(this.value)">
    <div class="nav-tools hidden" id="hal-nav-tools">
      <button onclick="toggleTree(true)">展开目录</button>
      <button onclick="toggleTree(false)">折叠目录</button>
    </div>
  </div>
  <div class="nav-scroll">
    <div id="search-results" class="hidden"></div>
    <div id="nav-cn">{cn_nav}</div>
    <div id="nav-hal" class="hidden">{hal_nav}</div>
    <div id="nav-checklist" class="hidden">{chk_nav}</div>
    <div id="nav-en" class="hidden">{en_nav}</div>
  </div>
</aside>

<main>
  <div id="view-cn">{cn_articles}</div>

  <div id="view-hal" class="hidden">{hal_main}</div>

  <div id="view-checklist" class="hidden">
    <div class="doc-pane">
      <div class="chk-bar">
        <div class="chk-prog-wrap">
          <div class="chk-prog-text" id="chk-prog-text">移植验收进度：0 / {chk_counter[0]} (0%)</div>
          <div class="chk-prog-track"><div class="chk-prog-fill" id="chk-prog-fill"></div></div>
        </div>
        <button onclick="resetChecks()">清空全部勾选</button>
        <a class="alt-lang-btn" href="#doc-porting-en-checklist">🌐 EN 英文版</a>
      </div>
      {chk_html}
    </div>
  </div>

  <div id="view-en" class="hidden">{en_articles}</div>
</main>
</div>

<button class="back-top" id="back-top" title="回到顶部" onclick="window.scrollTo({{top:0,behavior:'smooth'}})">↑</button>

<script>
const SEARCH_INDEX = {search_json};
const DOC_TAB = {doc_tab_json};
const DEFAULT_DOC = {{ cn: "{default_cn_id}", en: "{default_en_id}" }};
const THEME_KEY = 'minitree_docs_theme';
const CHK_KEY = 'minitree_porting_checks';
const HAL_PLAT_KEY = 'minitree_hal_plat';
let activeTab = 'cn';
let activeHalPlat = 'ch32v307';
let activeDoc = {{ cn: DEFAULT_DOC.cn, en: DEFAULT_DOC.en }};

function setTheme(t) {{
  document.documentElement.setAttribute('data-theme', t);
  try {{ localStorage.setItem(THEME_KEY, t); }} catch(e) {{}}
  document.querySelectorAll('.theme-switcher button').forEach(b => b.classList.toggle('active', b.dataset.t === t));
}}
(function() {{
  let t = 'pastel';
  try {{ const s = localStorage.getItem(THEME_KEY); if (s) t = s; }} catch(e) {{}}
  setTheme(t);
}})();

function showDoc(docId, scrollTop) {{
  const tab = DOC_TAB[docId];
  if (!tab) return;
  activeDoc[tab] = docId;
  document.querySelectorAll('#view-' + tab + ' .doc-article').forEach(a => a.classList.toggle('hidden', a.id !== docId));
  document.querySelectorAll('#nav-' + tab + ' .nav-doc').forEach(a => {{
    const on = a.dataset.doc === docId;
    a.classList.toggle('active', on);
    if (on) {{
      const g = a.closest('details.nav-group');
      if (g) g.open = true;
    }}
  }});
  if (scrollTop) window.scrollTo({{top: 0, behavior: 'instant'}});
}}

function switchTab(tab, opts) {{
  activeTab = tab;
  ['cn', 'hal', 'checklist', 'en'].forEach(t => {{
    document.getElementById('nav-' + t).classList.toggle('hidden', t !== tab || !!document.getElementById('q').value.trim());
    document.getElementById('view-' + t).classList.toggle('hidden', t !== tab);
  }});
  document.querySelectorAll('[data-tab]').forEach(b => b.classList.toggle('active', b.dataset.tab === tab));
  document.getElementById('hal-nav-tools').classList.toggle('hidden', tab !== 'hal');
  document.getElementById('btn-ex-open').classList.toggle('hidden', tab !== 'hal');
  document.getElementById('btn-ex-close').classList.toggle('hidden', tab !== 'hal');
  document.getElementById('btn-chk-reset').classList.toggle('hidden', tab !== 'checklist');
  if (tab === 'cn' || tab === 'en') showDoc(activeDoc[tab], !(opts && opts.keepScroll));
  if (!(opts && opts.keepScroll)) window.scrollTo({{top: 0, behavior: 'instant'}});
}}

function navigateHash(hash) {{
  if (!hash || hash === '#') return;
  const id = decodeURIComponent(hash.slice(1));
  if (id === 'tab-checklist') {{ switchTab('checklist'); return; }}
  if (id === 'tab-hal') {{ switchTab('hal'); return; }}
  if (id === 'tab-cn') {{ switchTab('cn'); return; }}
  if (id === 'tab-en') {{ switchTab('en'); return; }}

  // 1. HAL 模块或函数
  if (id.startsWith('mod-') || id.startsWith('fn-')) {{
    if (activeTab !== 'hal') switchTab('hal', {{keepScroll: true}});
    const el = document.getElementById(id);
    if (el) el.scrollIntoView({{behavior: 'smooth', block: 'start'}});
    document.querySelectorAll('.nav-fn,.nav-mod-link').forEach(x => x.classList.remove('active'));
    const navA = document.querySelector('#nav-hal a[href="#' + CSS.escape(id) + '"]');
    if (navA) {{
      navA.classList.add('active');
      const det = navA.closest('details.nav-mod');
      if (det) det.open = true;
    }}
    return;
  }}

  // 2. 文档页或文档内章节 (doc-xxx 或 doc-xxx--heading)
  const docId = id.includes('--') ? id.split('--')[0] : id;
  if (DOC_TAB[docId]) {{
    const tab = DOC_TAB[docId];
    activeDoc[tab] = docId;
    switchTab(tab, {{keepScroll: true}});
    showDoc(docId, !id.includes('--'));
    if (id.includes('--')) {{
      const el = document.getElementById(id);
      if (el) el.scrollIntoView({{behavior: 'smooth', block: 'start'}});
    }}
    return;
  }}

  // 3. 移植清单章节
  if (id.startsWith('chk--')) {{
    if (activeTab !== 'checklist') switchTab('checklist', {{keepScroll: true}});
    const el = document.getElementById(id);
    if (el) el.scrollIntoView({{behavior: 'smooth', block: 'start'}});
  }}
}}

function onSearch(raw) {{
  const s = raw.trim().toLowerCase();
  const box = document.getElementById('search-results');
  ['cn', 'hal', 'checklist', 'en'].forEach(t => {{
    document.getElementById('nav-' + t).classList.toggle('hidden', !!s || t !== activeTab);
  }});
  if (!s) {{
    box.classList.add('hidden');
    box.innerHTML = '';
    return;
  }}
  const terms = s.split(/\\s+/).filter(Boolean);
  const hits = [];
  for (let i = 0; i < SEARCH_INDEX.length; i++) {{
    const it = SEARCH_INDEX[i];
    let ok = true;
    for (let j = 0; j < terms.length; j++) {{
      if (!it.k.includes(terms[j])) {{ ok = false; break; }}
    }}
    if (ok) {{
      hits.push(it);
      if (hits.length >= 60) break;
    }}
  }}
  box.classList.remove('hidden');
  if (!hits.length) {{
    box.innerHTML = '<div class="search-res-head">无匹配结果</div>';
    return;
  }}
  const esc = str => str.replace(/[&<>"]/g, c => ({{'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}}[c]));
  box.innerHTML = '<div class="search-res-head">找到 ' + hits.length + (hits.length >= 60 ? '+' : '') + ' 条结果</div>' +
    hits.map(it =>
      '<a class="sr-item" href="' + esc(it.h) + '" onclick="clearSearchOnPick()">' +
      '<div class="sr-top"><span class="sr-title">' + esc(it.t) + '</span><span class="sr-cat">' + esc(it.c) + '</span></div>' +
      '<div class="sr-sub">' + esc(it.s) + '</div></a>'
    ).join('');
}}
function clearSearchOnPick() {{
  // 保留搜索框方便继续查找，仅滚动目标
}}

const HAL_PLAT_LABELS = {{
  ch32v307: 'CH32V307',
  stm32f103: 'STM32F103',
  stm32f407: 'STM32F407',
  esp_idf: 'ESP-IDF 全系列',
}};

function applyFnBoxPlat(box, pkey) {{
  const tabs = box.querySelectorAll('.ex-tab');
  const panes = box.querySelectorAll('.ex-pane');
  if (!panes.length) return;
  let target = pkey;
  let hasTarget = !!box.querySelector('.ex-pane[data-plat="' + pkey + '"]');
  const fb = box.querySelector('.ex-fallback');
  if (!hasTarget) {{
    target = panes[0].dataset.plat;
    if (fb) fb.classList.remove('hidden');
  }} else {{
    if (fb) fb.classList.add('hidden');
  }}
  tabs.forEach(t => t.classList.toggle('active', t.dataset.plat === target));
  panes.forEach(p => p.classList.toggle('hidden', p.dataset.plat !== target));
  const sum = box.querySelector('summary');
  const fname = box.dataset.fname || '';
  if (sum && fname) {{
    const lbl = HAL_PLAT_LABELS[target] || target;
    sum.textContent = '查看示例实现 · ' + lbl + (hasTarget ? '' : ' (回退)') + ' (' + fname + ')';
  }}
}}

function setHalPlatform(pkey) {{
  activeHalPlat = pkey;
  try {{ localStorage.setItem(HAL_PLAT_KEY, pkey); }} catch(e) {{}}
  document.querySelectorAll('.hal-plat-btn').forEach(b => b.classList.toggle('active', b.dataset.plat === pkey));
  document.querySelectorAll('#view-hal section.mod-sec[data-plats]').forEach(sec => {{
    const plats = (sec.dataset.plats || '').split(/\\s+/).filter(Boolean);
    const covered = plats.includes(pkey);
    sec.classList.toggle('mod-uncovered', !covered);
    sec.querySelectorAll('.mod-plat-meta').forEach(m => m.classList.toggle('hidden', m.dataset.plat !== pkey));
    const miss = sec.querySelector('.mod-plat-missing');
    if (miss) miss.classList.toggle('hidden', covered);
    sec.querySelectorAll('.mod-plat-tag').forEach(tag => {{
      tag.classList.toggle('active-plat', tag.dataset.plat === pkey && tag.classList.contains('ok'));
    }});
  }});
  document.querySelectorAll('#view-hal section.mod-common').forEach(sec => {{
    sec.classList.toggle('hidden', sec.dataset.commonPlat !== pkey);
  }});
  document.querySelectorAll('#nav-hal details.nav-mod').forEach(det => {{
    const plats = (det.dataset.plats || '').split(/\\s+/).filter(Boolean);
    det.classList.toggle('mod-na', !plats.includes(pkey));
  }});
  document.querySelectorAll('#view-hal details.ex-box').forEach(box => applyFnBoxPlat(box, pkey));
}}

function pickFnPlat(btn, pkey) {{
  const box = btn.closest('details.ex-box');
  if (box) applyFnBoxPlat(box, pkey);
}}

(function() {{
  let hp = 'ch32v307';
  try {{ const s = localStorage.getItem(HAL_PLAT_KEY); if (s) hp = s; }} catch(e) {{}}
  setHalPlatform(hp);
}})();

function toggleTree(open) {{ document.querySelectorAll('#nav-hal details.nav-mod').forEach(d => d.open = open); }}
function toggleExamples(open) {{ document.querySelectorAll('#view-hal details.ex-box').forEach(d => d.open = open); }}

function copyCode(btn) {{
  const code = btn.parentElement.querySelector('pre code').innerText;
  navigator.clipboard.writeText(code).then(() => {{
    const old = btn.textContent;
    btn.textContent = '已复制';
    setTimeout(() => btn.textContent = old, 1200);
  }});
}}

function updateCheckProgress() {{
  const boxes = document.querySelectorAll('#view-checklist .chk-box');
  let done = 0;
  boxes.forEach(b => {{ if (b.checked) done++; }});
  const total = boxes.length, pct = total ? Math.round(done * 100 / total) : 0;
  document.getElementById('chk-prog-text').textContent = '移植验收进度：' + done + ' / ' + total + ' (' + pct + '%)';
  document.getElementById('chk-prog-fill').style.width = pct + '%';
}}
function onCheckChange(el) {{
  const state = {{}};
  if (el && el.dataset && el.dataset.chk) {{
    document.querySelectorAll('.chk-box[data-chk="' + el.dataset.chk + '"]').forEach(b => {{ b.checked = el.checked; }});
  }}
  document.querySelectorAll('#view-checklist .chk-box').forEach(b => {{ state[b.dataset.chk] = b.checked; }});
  try {{ localStorage.setItem(CHK_KEY, JSON.stringify(state)); }} catch(e) {{}}
  updateCheckProgress();
}}
function resetChecks() {{
  document.querySelectorAll('.chk-box').forEach(b => b.checked = false);
  onCheckChange();
}}
(function() {{
  try {{
    const raw = localStorage.getItem(CHK_KEY);
    if (raw) {{
      const state = JSON.parse(raw);
      document.querySelectorAll('.chk-box').forEach(b => {{
        if (b.dataset.chk in state) b.checked = !!state[b.dataset.chk];
      }});
    }}
  }} catch(e) {{}}
  updateCheckProgress();
}})();

window.addEventListener('hashchange', () => {{
  navigateHash(location.hash);
  if (window.innerWidth <= 900) document.body.classList.add('side-collapsed');
}});
window.addEventListener('scroll', () => document.getElementById('back-top').classList.toggle('show', window.scrollY > 300));
document.addEventListener('keydown', e => {{
  const q = document.getElementById('q');
  if ((e.key === '/' || ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k')) && document.activeElement !== q && !/INPUT|TEXTAREA/.test(document.activeElement.tagName)) {{
    e.preventDefault(); q.focus(); q.select();
  }} else if (e.key === 'Escape') {{
    if (document.activeElement === q) {{ q.value = ''; onSearch(''); q.blur(); }}
    else if (window.innerWidth <= 900) {{ document.body.classList.add('side-collapsed'); }}
  }}
}});
if (window.innerWidth <= 900) document.body.classList.add('side-collapsed');

if (location.hash) {{
  navigateHash(location.hash);
}} else {{
  switchTab('cn');
}}
</script>
</body>
</html>
"""
    OUT_HTML.write_text(page, encoding="utf-8")
    print(
        f"Generated {OUT_HTML.relative_to(ROOT)} "
        f"({OUT_HTML.stat().st_size // 1024} KB, {total_docs} docs [CN:{cn_cnt}, EN:{en_cnt}, Checklist:1], "
        f"{mod_cnt} HAL modules, {fn_cnt} functions, {len(search_index)} search entries)"
    )


if __name__ == "__main__":
    main()
