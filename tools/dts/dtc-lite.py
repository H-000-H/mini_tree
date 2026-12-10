#!/usr/bin/env python3
"""dtc-lite.py — MCU 编译期 DeviceTree 编译器启动脚本 (纯 Python 标准库, 零第三方依赖).

用法:
  python3 tools/dts/dtc-lite.py <board.dts> <output_dir> [driver_dirs...] [-I <dir>] [-D <macro>]
"""

from __future__ import annotations

import sys
from pathlib import Path

_TOOLS_DIR = Path(__file__).resolve().parent
if str(_TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR))

from dtc_lite.main import main  # noqa: E402

if __name__ == '__main__':
    main()
