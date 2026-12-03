#!/usr/bin/env bash
# 通用 host 网络测试: 自动选择链路并验证 lwIP + tcp_client 真实收发。
#
#   有线网卡 UP (en*/eth* 且 carrier=1)  -> AF_PACKET 绑真实网卡
#   没有可用有线                       -> 自动创建 TAP (192.168.99.0/24)
#
# 任意 Linux 机器可用, 不写死接口名或网段。需要 root (AF_PACKET / /dev/net/tun)。
#
#   sudo ./run.sh              # 自动选择
#   sudo ./run.sh enp3s0       # 强制用指定有线网卡
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
BUILD="$HERE/build"
WIRED_ARG="${1:-}"
PROTO="${2:-tcp-client}"
TAP_DEV="mttap0"
TAP_HOST_IP="192.168.99.1"
TAP_LWIP_IP="192.168.99.2"
TAP_PREFIX=24

die() { printf '\033[31m错误:\033[0m %s\n' "$*" >&2; exit 1; }
info() { printf '\033[36m==>\033[0m %s\n' "$*"; }

[ "$EUID" -eq 0 ] || die "需要 root: sudo $0 ${WIRED_ARG}"

TAP_CREATED=0
PORT_FILE=""

cleanup() {
    [ -n "$PORT_FILE" ] && rm -f "$PORT_FILE"
    if [ "${PEER_PID:-}" != "" ]; then
        kill "$PEER_PID" 2>/dev/null || true
        wait "$PEER_PID" 2>/dev/null || true
    fi
    if [ "$TAP_CREATED" = "1" ]; then
        ip link del "$TAP_DEV" 2>/dev/null || true
    fi
}
trap cleanup EXIT INT TERM

# ---------- 1. 选择链路 ----------
MODE=""
IFACE=""

if [ -n "$WIRED_ARG" ]; then
    IFACE="$WIRED_ARG"
    MODE="raw"
else
    for i in $(ls /sys/class/net); do
        case "$i" in
            en*|eth*)
                if [ "$(cat "/sys/class/net/$i/carrier" 2>/dev/null || echo 0)" = "1" ]; then
                    IFACE="$i"
                    MODE="raw"
                    break
                fi
                ;;
        esac
    done
fi

if [ "$MODE" = "raw" ]; then
    CIDR="$(ip -4 addr show dev "$IFACE" | awk '/inet /{print $2; exit}')"
    [ -n "$CIDR" ] || die "有线网卡 $IFACE 没有 IPv4 地址"

    HOST_IP="${CIDR%/*}"
    PREFIX="${CIDR#*/}"
    GW="$(ip route show default dev "$IFACE" | awk '{print $3; exit}')"
    [ -n "$GW" ] || GW="$(echo "$HOST_IP" | awk -F. '{print $1"."$2"."$3".1"}')"

    BASE="$(echo "$HOST_IP" | awk -F. '{print $1"."$2"."$3}')"
    MY_IP=""
    for last in $(seq 200 230); do
        cand="$BASE.$last"
        [ "$cand" = "$HOST_IP" ] && continue
        if ! ping -c1 -W1 "$cand" >/dev/null 2>&1; then
            MY_IP="$cand"
            break
        fi
    done
    [ -n "$MY_IP" ] || die "同网段找不到空闲 IP"
    BIND_ADDR="0.0.0.0"
    info "模式=raw(真实网卡) 接口=$IFACE host=$HOST_IP/$PREFIX lwip=$MY_IP 网关=$GW"
else
    MODE="tap"
    IFACE="$TAP_DEV"

    if ! ip link show "$TAP_DEV" >/dev/null 2>&1; then
        ip tuntap add dev "$TAP_DEV" mode tap || die "创建 TAP 失败 (内核有 tun 模块吗?)"
        TAP_CREATED=1
    fi
    ip addr flush dev "$TAP_DEV" 2>/dev/null || true
    ip addr add "$TAP_HOST_IP/$TAP_PREFIX" dev "$TAP_DEV"
    ip link set "$TAP_DEV" up

    HOST_IP="$TAP_HOST_IP"
    PREFIX="$TAP_PREFIX"
    GW="$TAP_HOST_IP"
    MY_IP="$TAP_LWIP_IP"
    BIND_ADDR="$TAP_HOST_IP"
    info "模式=tap(虚拟网卡) 设备=$TAP_DEV host=$HOST_IP lwip=$MY_IP"
fi

ip neigh del "$MY_IP" dev "$IFACE" 2>/dev/null || true

# ---------- 2. 对端: client 模式起 echo server, server 模式起 client ----------
PORT_FILE=""
if [ "$PROTO" = "tcp-server" ]; then
    PORT=19000
    info "协议=tcp-server  lwip 监听 $MY_IP:$PORT, Python 作为 client"
    python3 "$HERE/python_tcp_client.py" "$MY_IP" "$PORT" >/tmp/nh_peer.txt 2>&1 &
    PEER_PID=$!
elif [ "$PROTO" = "mqtt-client" ]; then
    PORT=1883
    info "协议=mqtt-client  Python broker 监听 $BIND_ADDR:$PORT, lwip 去连它"
    python3 "$HERE/python_mqtt_broker.py" "$PORT" "$BIND_ADDR" >/tmp/nh_peer.txt 2>&1 &
    PEER_PID=$!
    sleep 0.5
elif [ "$PROTO" = "tls-client" ]; then
    PORT=9443
    info "协议=tls-client  Python TLS echo 监听 $BIND_ADDR:$PORT"
    python3 "$HERE/python_tls_echo.py" "$PORT" "$BIND_ADDR" >/tmp/nh_peer.txt 2>&1 &
    PEER_PID=$!
    sleep 0.5
elif [ "$PROTO" = "mqtts-client" ]; then
    PORT=8883
    info "协议=mqtts-client  Python MQTTS broker 监听 $BIND_ADDR:$PORT"
    python3 "$HERE/python_mqtts_broker.py" "$PORT" "$BIND_ADDR" >/tmp/nh_peer.txt 2>&1 &
    PEER_PID=$!
    sleep 0.5
elif [ "$PROTO" = "https-client" ]; then
    PORT=9443
    info "协议=https-client  Python HTTPS 监听 $BIND_ADDR:$PORT"
    python3 "$HERE/python_https_server.py" "$PORT" "$BIND_ADDR" >/tmp/nh_peer.txt 2>&1 &
    PEER_PID=$!
    sleep 0.5
elif [ "$PROTO" = "http-client" ]; then
    PORT=19080
    info "协议=http-client  Python http.server 监听 $BIND_ADDR:$PORT"
    python3 -m http.server "$PORT" --bind "$BIND_ADDR" >/tmp/nh_peer.txt 2>&1 &
    PEER_PID=$!
    sleep 0.5
elif [ "$PROTO" = "mqtt-broker" ]; then
    PORT=1883
    info "协议=mqtt-broker  lwip 监听 $MY_IP:$PORT, Python 作为 MQTT client"
    python3 "$HERE/python_mqtt_client.py" "$MY_IP" "$PORT" >/tmp/nh_peer.txt 2>&1 &
    PEER_PID=$!
else
    PORT_FILE="$(mktemp)"
    python3 "$HERE/python_echo.py" 0 "$BIND_ADDR" >"$PORT_FILE" &
    PEER_PID=$!

    for _ in $(seq 1 50); do
        [ -s "$PORT_FILE" ] && break
        sleep 0.1
    done
    PORT="$(head -1 "$PORT_FILE" 2>/dev/null || true)"
    [ -n "$PORT" ] || die "Python echo server 没有启动"
    info "协议=tcp-client  echo server: $BIND_ADDR:$PORT"
fi

# ---------- 3. 编译 ----------
if [ ! -f "$HERE/../build/mt-net/_deps/mini_tree_fc_lwip-src/src/include/lwip/init.h" ]; then
    info "缺少 lwIP 源码，先跑一次测试构建生成"
    (cd "$HERE/.." && ./run.sh --os net 18 >/dev/null 2>&1) || true
fi

cmake -S "$HERE" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD" -j"$(nproc)" >/dev/null
info "编译完成"

# ---------- 4. 运行 ----------
info "开始验证"
set +e
if [ "$PROTO" = "mqtt-client" ] || [ "$PROTO" = "http-client" ] || [ "$PROTO" = "tls-client" ] || [ "$PROTO" = "https-client" ] || [ "$PROTO" = "mqtts-client" ]; then
    "$BUILD/net_host" "$MODE" "$PROTO" "$IFACE" "$MY_IP" "$PREFIX" "$GW" "$HOST_IP" "$PORT"
    rc=$?
elif [ "$PROTO" = "tcp-server" ] || [ "$PROTO" = "mqtt-broker" ]; then
    "$BUILD/net_host" "$MODE" "$PROTO" "$IFACE" "$MY_IP" "$PREFIX" "$GW" "$HOST_IP" "$PORT"
    rc=$?
    wait "$PEER_PID" 2>/dev/null
    peer_rc=$?
    [ -f /tmp/nh_peer.txt ] && sed 's/^/  peer: /' /tmp/nh_peer.txt
    [ "$peer_rc" -ne 0 ] && rc=1
else
    "$BUILD/net_host" "$MODE" tcp-client "$IFACE" "$MY_IP" "$PREFIX" "$GW" "$HOST_IP" "$PORT"
    rc=$?
fi
set -e

if [ "$rc" -eq 0 ]; then
    info "通过"
else
    die "失败 (exit=$rc)"
fi
