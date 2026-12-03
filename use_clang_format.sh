#!/bin/bash
# 对 mini_tree 仓库中除 lib/ 与构建产物之外的所有 .c/.h 运行 clang-format
# lib/ 是 vendored 第三方源码(含自带 .clang-format 的子模块)；
# 任意层级的 build/ (含 test/build) 与 dist/ 都是产物，一律不碰。
set -e

cd "$(dirname "$0")"

# 只保留真正的源码: 先剪掉 lib / build / dist / VCS / 缓存目录，再按扩展名收文件。
# 用 -prune 而不是 -not -path，避免 find 继续遍历产物目录（test/build 里有几千个
# 构建中间文件与 _deps 里的第三方头，逐个比较路径既慢又容易漏）。
find . \
    \( -type d \( -path ./lib -o -name build -o -name dist -o -name .git \
                  -o -name .workbuddy -o -name .venv -o -name .cache \) -prune \) -o \
    \( -type f \( -name "*.c" -o -name "*.h" \) -print0 \) |
    xargs -0 -r clang-format -i
