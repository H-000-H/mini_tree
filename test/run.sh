#!/bin/sh
# 构建 mini-tree 静态库 + 测试固件，并在 Renode 里跑。
#
#   ./run.sh                     全部（跳过 explicit 用例）
#   ./run.sh hal                 按组：hal / vfs / runtime / all
#   ./run.sh gpio 01-07          按标签 / 编号 / 区间（逗号也行）
#   ./run.sh 11                  破坏性用例（IWDG 复位）只能显式点名
#   ./run.sh --os mini_os 13     换后端 + 只跑 13
#   ./run.sh --list              用例清单
#   ./run.sh --help              全部选项
#
# 环境变量：RENODE / RUN_TIMEOUT / SIM_SECONDS / LOG / NO_COLOR
#
# 说明：Renode 1.17 的文件串口后端会把一段约 4KB 的内容重复写入，
# 屏幕只显示"实时进度 + 失败项 + 汇总"，逐条输出留在日志里。

cd "$(dirname "$0")" || exit 2
HERE=$(pwd)
MT_ROOT=$(cd "$HERE/.." && pwd)

if [ -t 1 ] && [ -z "${NO_COLOR:-}" ]; then
    C_RESET=$(printf '\033[0m'); C_BOLD=$(printf '\033[1m'); C_DIM=$(printf '\033[2m')
    C_RED=$(printf '\033[31m');  C_GREEN=$(printf '\033[32m'); C_YELLOW=$(printf '\033[33m')
    C_BLUE=$(printf '\033[36m')
else
    C_RESET=''; C_BOLD=''; C_DIM=''; C_RED=''; C_GREEN=''; C_YELLOW=''; C_BLUE=''
fi

die() { printf '%serror:%s %s\n' "$C_RED" "$C_RESET" "$*" >&2; exit 2; }

CPU_FLAGS="-mcpu=cortex-m7 -mthumb -mfloat-abi=hard -mfpu=fpv5-d16"

usage() {
    cat <<'MSG'
用法: ./run.sh [选择器...] [选项...]

选择器（逗号分隔多个；都不给 = 全部非 explicit 用例）
  all | hal | vfs | runtime     按组（CaseGroup）
  gpio / uart / vfs-core / ...  按 tag
  00 / 13 / 01-07               按编号或区间
  注意 11（IWDG 复位）是 explicit，只有显式点名才跑

选项
  --os NAME    后端: bare(默认) / bare-preempt / freertos / mini_os / rtthread / net
  --list       列出用例（不构建、不运行）
  --no-build   跳过编译，直接用已有固件
  -j N         并行编译线程数
  --timeout S  单次运行墙钟上限（默认 180）
  --sim S      Renode 模拟时长（默认 45）
  --fault      故障转储演示: 触发 UDF, 校验并打印异常现场寄存器
  --log FILE   串口日志路径（默认 /tmp/mini_tree_<后端>.log）
  -q, --quiet  不刷进度行
  -h, --help   这份帮助

例子
  ./run.sh                    # 全量
  ./run.sh hal                # HAL 组
  ./run.sh vfs 13             # VFS 组 + 多协程
  ./run.sh --os mini_os gpio

退出码: 0 全过 / 1 有失败 / 2 参数或构建错误 / 3 运行超时或无结果
MSG
}

# 用例清单从 cases/*/*/src/*.cc 里抓 id/tag/title（source 就是唯一真相）
list_cases() {
    for src in "$HERE"/cases/*/*.cc; do
        [ -f "$src" ] || continue
        awk '
            /id\(\) const noexcept override/ {
                s = $0; sub(/.*return /, "", s); sub(/u;.*/, "", s); id = s
            }
            /tag\(\) const noexcept override/ {
                s = $0; sub(/.*return "/, "", s); sub(/".*/, "", s); tag = s
            }
            /title\(\) const noexcept override/ {
                s = $0; sub(/.*return "/, "", s); sub(/".*/, "", s); title = s
            }
            /group\(\) const noexcept override/ {
                s = $0; sub(/.*CaseGroup::/, "", s); sub(/;.*/, "", s)
                if (id != "") printf "%02d|%s|%s|%s\n", id, s, tag, title
                id = ""
            }
        ' "$src"
    done | sort -u -t'|' -k1,1n | while IFS='|' read -r id grp tag title; do
        printf '  %s%s%s  %s%-8s%s %-12s %s\n' "$C_BLUE" "$id" "$C_RESET" "$C_DIM" "$grp" "$C_RESET" "$tag" "$title"
    done
}

OS_NAME="bare"; LIST=0; DO_BUILD=1; QUIET=0; JOBS=''
FAULT=0
RUN_TIMEOUT="${RUN_TIMEOUT:-180}"; SIM_SECONDS="${SIM_SECONDS:-45}"
LOG="${LOG:-}"; FILTER=''

while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help) usage; exit 0 ;;
        --list) LIST=1; shift ;;
        --no-build) DO_BUILD=0; shift ;;
        -q|--quiet) QUIET=1; shift ;;
        --os) [ $# -ge 2 ] || die "--os 后面要跟后端名"; OS_NAME="$2"; shift 2 ;;
        --os=*) OS_NAME="${1#--os=}"; shift ;;
        -j) [ $# -ge 2 ] || die "-j 后面要跟线程数"; JOBS="$2"; shift 2 ;;
        -j*) JOBS="${1#-j}"; shift ;;
        --timeout) [ $# -ge 2 ] || die "--timeout 后面要跟秒数"; RUN_TIMEOUT="$2"; shift 2 ;;
        --sim) [ $# -ge 2 ] || die "--sim 后面要跟秒数"; SIM_SECONDS="$2"; shift 2 ;;
        --fault) FAULT=1; shift ;;
        --log) [ $# -ge 2 ] || die "--log 后面要跟路径"; LOG="$2"; shift 2 ;;
        --) shift; break ;;
        -*) die "未知选项: $1（--help 看用法）" ;;
        *) FILTER="${FILTER:+$FILTER,}$1"; shift ;;
    esac
done
[ $# -gt 0 ] && FILTER="${FILTER:+$FILTER,}$*"

case "$OS_NAME" in
    bare|bare-preempt|freertos|mini_os|rtthread|net|net-freertos|net-rtthread|net-mini_os) ;;
    *) die "未知后端: $OS_NAME（bare/bare-preempt/freertos/mini_os/rtthread/net/net-freertos）" ;;
esac

[ -n "$LOG" ] || LOG="/tmp/mini_tree_${OS_NAME}.log"
CONFIG="$HERE/board/config/$OS_NAME.config"
[ -f "$CONFIG" ] || die "缺少后端配置: $CONFIG"

if [ "$LIST" = 1 ]; then
    printf '%s用例清单%s\n\n' "$C_BOLD" "$C_RESET"
    list_cases
    printf '\n  选中方式: ./run.sh hal | ./run.sh 01-07 | ./run.sh vfs-core\n\n'
    exit 0
fi

MT_PARENT=$(cd "$MT_ROOT/.." && pwd)
FREERTOS_SOURCE_DIR="${FREERTOS_SOURCE:-}"
if [ -z "$FREERTOS_SOURCE_DIR" ] && [ -f "$MT_PARENT/FreeRTOS/FreeRTOS/Source/tasks.c" ]; then
    FREERTOS_SOURCE_DIR="$MT_PARENT/FreeRTOS/FreeRTOS/Source"
fi
RTTHREAD_SOURCE_DIR="${RTTHREAD_SOURCE:-}"
if [ -z "$RTTHREAD_SOURCE_DIR" ] && [ -f "$MT_PARENT/rt-thread/src/thread.c" ]; then
    RTTHREAD_SOURCE_DIR="$MT_PARENT/rt-thread"
fi
LWIP_SOURCE_DIR="${LWIP_SOURCE:-}"
if [ -z "$LWIP_SOURCE_DIR" ] && [ -n "${IDF_PATH:-}" ] \
   && [ -f "$IDF_PATH/components/lwip/lwip/src/include/lwip/init.h" ]; then
    LWIP_SOURCE_DIR="$IDF_PATH/components/lwip/lwip"
fi
COREMQTT_SOURCE_DIR="${COREMQTT_SOURCE:-$MT_PARENT/coreMQTT}"
COREHTTP_SOURCE_DIR="${COREHTTP_SOURCE:-$MT_PARENT/coreHTTP}"
MBEDTLS_SOURCE_DIR="${MBEDTLS_SOURCE:-$MT_PARENT/mbedtls}"

MT_BUILD="$HERE/build/mt-$OS_NAME"
FW_BUILD="$HERE/build/fw-$OS_NAME"
ELF="$FW_BUILD/mini_tree_test.elf"
RENODE="${RENODE:-$HOME/tools/renode/renode}"
REPL="$HERE/board/renode/stm32h743.repl"
JOBS_ARG=''; [ -n "$JOBS" ] && JOBS_ARG="-j$JOBS"

step() { printf '%s==>%s %s\n' "$C_BLUE" "$C_RESET" "$*"; }

if [ "$DO_BUILD" = 1 ]; then
    step "配置 mini-tree 库（backend=$OS_NAME, board_port=board_port.cmake）"
    if ! cmake -S "$MT_ROOT" -B "$MT_BUILD" \
        -DCMAKE_C_COMPILER=arm-none-eabi-gcc \
        -DCMAKE_ASM_COMPILER=arm-none-eabi-gcc \
        -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
        -DKCONFIG_DOT="$CONFIG" \
        -DMINI_TREE_BOARD_PORT="$HERE/board_port.cmake" \
        -DMINI_TREE_TEST_OS="$OS_NAME" \
        -DMINI_TREE_TEST_FREERTOS_SOURCE="$FREERTOS_SOURCE_DIR" \
        -DMINI_TREE_TEST_RTTHREAD_SOURCE="$RTTHREAD_SOURCE_DIR" \
        -DMINI_TREE_TEST_LWIP_SOURCE="$LWIP_SOURCE_DIR" \
        -DMINI_TREE_TEST_COREMQTT_SOURCE="$COREMQTT_SOURCE_DIR" \
        -DMINI_TREE_TEST_COREHTTP_SOURCE="$COREHTTP_SOURCE_DIR" \
        -DMINI_TREE_TEST_MBEDTLS_SOURCE="$MBEDTLS_SOURCE_DIR" \
        -DCMAKE_C_FLAGS="$CPU_FLAGS -Os -g" \
        -DCMAKE_ASM_FLAGS="$CPU_FLAGS" > /tmp/mt_lib_cfg.log 2>&1; then
        printf '%s库配置失败：%s\n' "$C_RED" "$C_RESET"; tail -20 /tmp/mt_lib_cfg.log; exit 2
    fi
    if ! cmake --build "$MT_BUILD" --target mini_tree $JOBS_ARG > /tmp/mt_lib_build.log 2>&1; then
        printf '%s库构建失败：%s\n' "$C_RED" "$C_RESET"; tail -30 /tmp/mt_lib_build.log; exit 2
    fi

    step "配置测试固件（filter: ${FILTER:-默认}）"
    if ! cmake -S "$HERE" -B "$FW_BUILD" -DCMAKE_BUILD_TYPE=Release \
        -DMT_BUILD="$MT_BUILD" -DTEST_BACKEND="$OS_NAME" -DTEST_FILTER="$FILTER" \
        -DTEST_FAULT_DEMO="$FAULT" \
        > /tmp/mt_fw_cfg.log 2>&1; then
        printf '%s固件配置失败：%s\n' "$C_RED" "$C_RESET"; tail -20 /tmp/mt_fw_cfg.log; exit 2
    fi
    if ! cmake --build "$FW_BUILD" $JOBS_ARG > /tmp/mt_fw_build.log 2>&1; then
        printf '%s固件构建失败：%s\n' "$C_RED" "$C_RESET"; tail -30 /tmp/mt_fw_build.log; exit 2
    fi
else
    step "跳过构建（--no-build）"
fi

[ -f "$ELF" ] || die "找不到固件: $ELF（去掉 --no-build 重新编译）"
FILTER_DESC="${FILTER:-默认（跳过 explicit）}"
# 筛选器是编译期 -DTEST_FILTER 烘进固件的；--no-build 时改动不生效，别骗人
[ "$DO_BUILD" = 0 ] && FILTER_DESC="$FILTER_DESC（沿用固件里编译进去的，改筛选器要重建）"
printf '%s后端%s %s   %s筛选%s %s   %s超时%s %ss\n' \
    "$C_BOLD" "$C_RESET" "$OS_NAME" "$C_BOLD" "$C_RESET" "$FILTER_DESC" \
    "$C_DIM" "$C_RESET" "$RUN_TIMEOUT"
[ "$FAULT" = 1 ] && printf '%s故障转储演示%s 触发 UDF，校验并打印异常现场\n' \
    "$C_BOLD" "$C_RESET"
[ -x "$RENODE" ] || die "找不到 Renode: $RENODE（设 RENODE=/path/to/renode）"

rm -f "$LOG"
START_TS=$(date +%s)

# 故障转储: HARD_FAULT_Handler 直接按 "名字 = 0x值" 打印 21 行
fault_dump() {
    sed 's/\r//' "$LOG" 2>/dev/null | sed -n '/\[fault\] trigger/,$p' \
        | grep -E '^[A-Za-z0-9_]+ *= *0x[0-9A-Fa-f]{8}$'
}

# 从机回给主机的 4 个字节：Phase 03 期望的 A5 5A 3C 99
timeout "$RUN_TIMEOUT" "$RENODE" --disable-gui -P -1 --plain \
    -e 'mach create "m"' \
    -e "machine LoadPlatformDescription @$REPL" \
    -e "usart1 CreateFileBackend @$LOG" \
    -e 'emulation CreateCANHub "hub"' \
    -e 'connector Connect fdcan1 hub' \
    -e 'connector Connect fdcan2 hub' \
    -e 'emulation CreateUARTHub "uartHub"' \
    -e 'connector Connect sysbus.usart2 uartHub' \
    -e 'connector Connect sysbus.usart3 uartHub' \
    -e 'emulation CreateSwitch "ethSwitch"' \
    -e 'connector Connect ethernet ethSwitch' \
    -e 'emulation CreateNetworkServer "ethHost" "192.168.100.100"' \
    -e 'connector Connect ethHost ethSwitch' \
    -e 'sysbus.spi4.spiClient EnqueueValue 0xA5' \
    -e 'sysbus.spi4.spiClient EnqueueValue 0x5A' \
    -e 'sysbus.spi4.spiClient EnqueueValue 0x3C' \
    -e 'sysbus.spi4.spiClient EnqueueValue 0x99' \
    -e "sysbus LoadELF @$ELF" \
    -e 'start' -e "sleep $SIM_SECONDS" -e 'quit' > /tmp/mt_renode.log 2>&1 &
RENODE_PID=$!

cleanup() { kill "$RENODE_PID" 2>/dev/null; wait "$RENODE_PID" 2>/dev/null; }
trap 'cleanup; printf "\n中断\n" >&2; exit 130' INT TERM
trap cleanup EXIT

LAST=''
show_progress() {
    [ "$QUIET" = 1 ] && return 0
    [ -t 1 ] || return 0
    line=$(sed 's/\r//' "$LOG" 2>/dev/null | sed -n 's/.*== Phase \([0-9][0-9]\) \[\([^]]*\)\].*/\1 \2/p' | tail -1)
    [ -n "$line" ] || return 0
    cur=${line#* }
    n=$(sed 's/\r//' "$LOG" 2>/dev/null | grep -c '^== Phase' | tr -d ' ')
    ok=$(sed 's/\r//' "$LOG" 2>/dev/null | grep -c '\[ok\]' | tr -d ' ')
    bad=$(sed 's/\r//' "$LOG" 2>/dev/null | grep -c '\[FAIL\]' | tr -d ' ')
    now="$line|$n|$ok|$bad"; [ "$now" = "$LAST" ] && return 0; LAST="$now"
    [ "$bad" -gt 0 ] && bfmt="$C_RED" || bfmt="$C_DIM"
    printf '\r%s[%s]%s %s%s%s  %sok %s%s %sfail %s%s\033[K' \
        "$C_BOLD" "$n" "$C_RESET" "$C_BLUE" "$cur" "$C_RESET" \
        "$C_GREEN" "$ok" "$C_RESET" "$bfmt" "$bad" "$C_RESET"
}

LOOP_MAX=$((RUN_TIMEOUT * 5))
while kill -0 "$RENODE_PID" 2>/dev/null && [ "$LOOP_MAX" -gt 0 ]; do
    LOOP_MAX=$((LOOP_MAX - 1))
    show_progress
    # 拿到 RESULT 就收工：不喂狗时机器会自己重启再跑一遍，白等还会污染统计
    if sed 's/\r//' "$LOG" 2>/dev/null | grep -q 'RESULT:'; then
        kill "$RENODE_PID" 2>/dev/null
        break
    fi
    # 故障演示不会产生 RESULT: 拿到完整 21 字转储即可收工
    if [ "$FAULT" = 1 ] && [ "$(fault_dump | wc -l)" -ge 21 ]; then
        kill "$RENODE_PID" 2>/dev/null
        break
    fi
    sleep 0.3
done
wait "$RENODE_PID" 2>/dev/null
RENODE_PID=''
if [ -t 1 ] && [ "$QUIET" != 1 ]; then printf '\r\033[K'; fi

ELAPSED=$(( $(date +%s) - START_TS ))
HEAD_LOG=$(sed 's/\r//' "$LOG" 2>/dev/null | sed -n '1,/RESULT:/p')
FAILS=$(printf '%s\n' "$HEAD_LOG" | grep '\[FAIL\]' | awk '!seen[$0]++')
RESULT=$(printf '%s\n' "$HEAD_LOG" | grep -m1 'RESULT:' | tr -d '\r')

if [ -n "$FAILS" ]; then
    printf '\n%s失败项：%s\n' "$C_RED" "$C_RESET"
    printf '%s\n' "$FAILS" | sed 's/^/  /'
fi

if [ "$FAULT" = 1 ]; then
    DUMP=$(fault_dump | head -21)
    COUNT=$(printf '%s\n' "$DUMP" | grep -cE '^[A-Za-z0-9_]+ *= *0x[0-9A-Fa-f]{8}$')
    if [ "$COUNT" -eq 21 ]; then
        printf '\n%s故障现场（HARD_FAULT_Handler 转储）:%s\n' "$C_BOLD" "$C_RESET"
        printf '%s\n' "$DUMP" | sed 's/^/  /'

        EXC=$(printf '%s\n' "$DUMP" | sed -n '9p' | sed 's/.*0x//')
        PCV=$(printf '%s\n' "$DUMP" | sed -n '16p' | sed 's/.*0x//')
        if [ $((0x$EXC & 0xFFFFFFE0)) -eq $((0xFFFFFFE0)) ] \
           && [ $((0x$PCV)) -ge $((0x08000000)) ] && [ $((0x$PCV)) -le $((0x080FFFFF)) ]; then
            printf '%s故障转储通过%s（EXC_RETURN/PC 合法）(%ss)\n' \
                "$C_GREEN" "$C_RESET" "$ELAPSED"
            printf '%s日志:%s %s\n' "$C_DIM" "$C_RESET" "$LOG"
            exit 0
        fi
        printf '%s故障转储失败%s（EXC_RETURN=0x%s PC=0x%s 不合法）\n' \
            "$C_RED" "$C_RESET" "$EXC" "$PCV"
        exit 1
    fi

    printf '\n%s没有拿到完整的故障转储%s（期望 21 个字，实得 %s）\n' \
        "$C_RED" "$C_RESET" "$COUNT"
    printf '  Renode: /tmp/mt_renode.log\n  串口:   %s\n' "$LOG"
    tail -30 "$LOG" 2>/dev/null
    exit 1
fi

if [ -z "$RESULT" ]; then
    printf '\n%s没有拿到 RESULT 行%s —— 固件没跑起来或中途复位\n' "$C_YELLOW" "$C_RESET"
    printf '  Renode: /tmp/mt_renode.log\n  串口:   %s\n' "$LOG"
    exit 3
fi

printf '%s %s(%ss)%s\n' "$RESULT" "$C_DIM" "$ELAPSED" "$C_RESET"
printf '%s日志:%s %s\n' "$C_DIM" "$C_RESET" "$LOG"

case "$RESULT" in
    *' 0 fail'*) printf '%s通过%s\n' "$C_GREEN" "$C_RESET"; exit 0 ;;
    *) printf '%s有失败%s\n' "$C_RED" "$C_RESET"; exit 1 ;;
esac
