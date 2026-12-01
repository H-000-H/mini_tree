#!/bin/sh
# Build + run the kernel tests on QEMU, streaming output as it happens.
#   ./run.sh             all phases
#   ./run.sh 05 11       only those phases
#   ./run.sh --list      show the phase list
set -e
cd "$(dirname "$0")"

if [ "$1" = "--list" ]; then
    cat <<'MSG'
00  basics: tick/delay, sem, queue, mutex, PI, event, timer, heap, churn, wrap, FPU, cache
01  functional smoke
02  boundary (heap/queue/sem limits, recursive lock)
03  mini-os specific (PI, foreign unlock, kill)
04  vs FreeRTOS (delete held lock, suspend, absolute delay)
05  stress (6 threads x 120, churn)
06  lifecycle / leak
07  uncovered (binary sem, static create, registry, spinlock)
08  ISR variants, static variants, kill paths, fragmentation
09  time slice, EDF, memory pool
10  API boundary, event semantics, object pool, heap random, PI chain
11  abuse (over-give, bad unlock, mass create/delete, event/timer churn)
12  priority preempt, SOFT timer, delete semantics, cleanup
13  DEADLINE throttle/miss/finish, tick wrap
MSG
    exit 0
fi

SEL=""
for a in "$@"; do
    case "$a" in
        [0-9]|0[0-9]|1[0-3]) SEL="${SEL:+$SEL;}$(printf '%02d' "$a")" ;;
        *) echo "unknown phase: $a (use --list)"; exit 2 ;;
    esac
done

if ! cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DTEST_PHASES="$SEL" >/tmp/tst_cfg.log 2>&1; then
    echo "configure failed:"; tail -20 /tmp/tst_cfg.log; exit 1
fi
if ! cmake --build build -j >/tmp/tst_build.log 2>&1; then
    echo "build failed:"; tail -30 /tmp/tst_build.log; exit 1
fi

LOG=$(mktemp)
: > "$LOG"
qemu-system-arm -M mps2-an500 -cpu cortex-m7 -display none \
    -semihosting-config enable=on,target=native \
    -serial "file:$LOG" -kernel build/mini_os_qemu >/dev/null 2>&1 &
QPID=$!
tail -f --pid=$QPID "$LOG" 2>/dev/null | tr -d '\r'
wait $QPID || true

if grep -q 'RESULT: .* 0 fail' "$LOG"; then
    rm -f "$LOG"; exit 0
fi
echo "FAILED"; exit 1
