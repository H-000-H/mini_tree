#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""兼容入口：转调 tools/gen_docs_html.py 生成全仓库统一离线文档门户 docs/index.html。"""

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import gen_docs_html  # noqa: E402

if __name__ == "__main__":
    gen_docs_html.main()
