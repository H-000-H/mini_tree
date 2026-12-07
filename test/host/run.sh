#!/usr/bin/env bash
# 本机（Linux host）强压测试项目：直接编译仓库真实 .c，不依赖 Renode / QEMU。
#
#   ./run.sh                 # 全部
#   ./run.sh lifecycle       # dev_lifecycle
#   ./run.sh logic           # buffer / mini_slot / work_queue
#   ./run.sh network         # transport_glue 流量控制
#   SAN=thread ./run.sh      # ThreadSanitizer
#   SAN=address,undefined ./run.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
OUT="$HERE/build"
STUB="$HERE/common/stubs"
CC="${CC:-gcc}"
CXX="${CXX:-g++}"
SAN="${SAN:-}"
SELECT="${1:-all}"

mkdir -p "$OUT"

CFLAGS=(-std=c11 -O2 -g -Wall -Wextra -DALLOW_STDIO_OUTPUT -DALLOW_HEAP_ALLOC)
CXXFLAGS=(-std=c++17 -O2 -g -Wall -Wextra -pthread)
LDFLAGS=(-pthread)

if [ -n "$SAN" ]; then
	CFLAGS+=("-fsanitize=$SAN" -fno-omit-frame-pointer)
	CXXFLAGS+=("-fsanitize=$SAN" -fno-omit-frame-pointer)
	LDFLAGS+=("-fsanitize=$SAN")
fi

case "$SELECT" in
all | lifecycle | logic | network) ;;
*)
	echo "用法: $0 [all|lifecycle|logic|network]" >&2
	exit 2
	;;
esac

want() { [ "$SELECT" = "all" ] || [ "$SELECT" = "$1" ]; }
rc=0

# 两个 host 测试共用
"$CC" "${CFLAGS[@]}" -I"$STUB" -c "$HERE/common/mini_time_host.c" \
	-o "$OUT/mini_time_host.o"

if want lifecycle; then
	"$CC" "${CFLAGS[@]}" -I"$ROOT/board/include" -I"$ROOT/core/include" -I"$STUB" \
		-c "$ROOT/board/src/dev_lifecycle.c" -o "$OUT/dev_lifecycle.o"
	"$CXX" "${CXXFLAGS[@]}" -I"$HERE/common" -I"$ROOT/board/include" \
		-I"$ROOT/core/include" -I"$STUB" \
		"$HERE/lifecycle/lifecycle_stress.cc" "$OUT/dev_lifecycle.o" \
		"$OUT/mini_time_host.o" "${LDFLAGS[@]}" -o "$OUT/lifecycle_stress"
	"$OUT/lifecycle_stress" || rc=1
fi

if want logic || want network; then
	"$CC" "${CFLAGS[@]}" -I"$ROOT/algorithm/buffer" \
		-c "$ROOT/algorithm/buffer/circle_fifo_buffer.c" -o "$OUT/circle_fifo_buffer.o"
fi

if want logic; then
	LOGIC_INC=(-I"$ROOT/algorithm/buffer" -I"$ROOT/core/include" -I"$ROOT/hal/amp" -I"$ROOT/bh"
		-I"$HERE/common")
	"$CC" "${CFLAGS[@]}" "${LOGIC_INC[@]}" -c "$ROOT/algorithm/buffer/double_buffer.c" \
		-o "$OUT/double_buffer.o"
	"$CC" "${CFLAGS[@]}" "${LOGIC_INC[@]}" -c "$ROOT/core/src/mini_slot.c" \
		-o "$OUT/mini_slot.o"
	"$CC" "${CFLAGS[@]}" "${LOGIC_INC[@]}" -DCONFIG_OS_BARE -DCONFIG_XTASK_NONE \
		-c "$ROOT/bh/work_queue.c" -o "$OUT/work_queue.o"
	"$CXX" "${CXXFLAGS[@]}" "${LOGIC_INC[@]}" \
		"$HERE/logic/main.cc" "$HERE/logic/buffer_stress.cc" "$HERE/logic/slot_stress.cc" \
		"$HERE/logic/work_queue_stress.cc" "$OUT/circle_fifo_buffer.o" \
		"$OUT/double_buffer.o" "$OUT/mini_slot.o" "$OUT/work_queue.o" \
		"${LDFLAGS[@]}" -o "$OUT/logic_stress"
	"$OUT/logic_stress" || rc=1
fi

if want network; then
	NET_INC=(-I"$STUB" -I"$ROOT/net/port/transport_glue" -I"$ROOT/net/port"
		-I"$ROOT/algorithm/buffer" -I"$ROOT/core/include" -I"$HERE/common")
	"$CC" "${CFLAGS[@]}" "${NET_INC[@]}" -DNO_SYS=1 \
		-c "$ROOT/net/port/transport_glue/transport_glue.c" -o "$OUT/transport_glue.o"
	"$CXX" "${CXXFLAGS[@]}" "${NET_INC[@]}" -DNO_SYS=1 \
		"$HERE/network/transport_flow_stress.cc" "$OUT/transport_glue.o" \
		"$OUT/circle_fifo_buffer.o" "$OUT/mini_time_host.o" "${LDFLAGS[@]}" \
		-o "$OUT/transport_flow_stress"
	"$OUT/transport_flow_stress" || rc=1
fi

exit "$rc"
