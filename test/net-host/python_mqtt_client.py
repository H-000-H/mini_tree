#!/usr/bin/env python3
"""极简 MQTT 3.1.1 客户端, 用来验证固件里的 mqtt_broker。

流程: CONNECT -> 等 CONNACK -> SUBSCRIBE -> 等 SUBACK
      -> PUBLISH(test/topic, "hello-mqtt") -> 等 broker 转发回自己 -> 校验。
不依赖 paho 等第三方包。
"""
import socket
import sys
import time

TOPIC = b"test/topic"
PAYLOAD = b"hello-mqtt"


def enc_len(n: int) -> bytes:
    out = bytearray()
    while True:
        b = n % 128
        n //= 128
        if n > 0:
            b |= 0x80
        out.append(b)
        if n == 0:
            return bytes(out)


def utf8(s: bytes) -> bytes:
    return len(s).to_bytes(2, "big") + s


def read_packet(sock: socket.socket) -> bytes:
    head = sock.recv(1)
    if not head:
        return b""
    mult, value = 1, 0
    while True:
        b = sock.recv(1)
        if not b:
            return b""
        value += (b[0] & 0x7F) * mult
        if not (b[0] & 0x80):
            break
        mult *= 128
    body = b""
    while len(body) < value:
        chunk = sock.recv(value - len(body))
        if not chunk:
            break
        body += chunk
    return head + enc_len(value) + body


def main() -> int:
    host, port = sys.argv[1], int(sys.argv[2])
    s = socket.create_connection((host, port), timeout=8)

    # CONNECT (clean session, keepalive 60)
    vh = utf8(b"MQTT") + bytes([4, 0x02, 0, 60])
    payload = utf8(b"py-mqtt-client")
    s.sendall(bytes([0x10]) + enc_len(len(vh) + len(payload)) + vh + payload)

    pkt = read_packet(s)
    if not pkt or pkt[0] != 0x20 or len(pkt) < 4 or pkt[3] != 0:
        print("CONNACK failed:", pkt.hex(), flush=True)
        return 1
    print("CONNACK ok", flush=True)

    # SUBSCRIBE test/topic QoS0
    sub = (1).to_bytes(2, "big") + utf8(TOPIC) + bytes([0])
    s.sendall(bytes([0x82]) + enc_len(len(sub)) + sub)

    pkt = read_packet(s)
    if not pkt or pkt[0] != 0x90:
        print("SUBACK failed:", pkt.hex(), flush=True)
        return 1
    print("SUBACK ok", flush=True)

    # PUBLISH QoS0
    pub = utf8(TOPIC) + PAYLOAD
    s.sendall(bytes([0x30]) + enc_len(len(pub)) + pub)
    print("published", PAYLOAD, flush=True)

    # 等 broker 转发回来的 PUBLISH
    deadline = time.time() + 5
    s.settimeout(1.0)
    while time.time() < deadline:
        try:
            pkt = read_packet(s)
        except socket.timeout:
            continue
        if not pkt:
            break
        if pkt[0] & 0xF0 == 0x30:  # PUBLISH
            # 解析 topic 长度
            idx = 2 + (len(pkt) - 2) - len(pkt)  # placeholder
            # 重新解析: 固定头(1) + 变长长度 + topic
            i = 1
            mult, rl = 1, 0
            while pkt[i] & 0x80:
                rl += (pkt[i] & 0x7F) * mult
                mult *= 128
                i += 1
            rl += (pkt[i] & 0x7F) * mult
            i += 1
            tlen = int.from_bytes(pkt[i:i + 2], "big")
            topic = pkt[i + 2:i + 2 + tlen]
            body = pkt[i + 2 + tlen:]
            print("received PUBLISH", topic, body, flush=True)
            if topic == TOPIC and body == PAYLOAD:
                print("PASS", flush=True)
                return 0
    print("FAIL: no forwarded PUBLISH", flush=True)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
