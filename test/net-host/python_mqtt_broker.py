#!/usr/bin/env python3
"""极简 MQTT 3.1.1 broker, 供 mqtt_client 测试用。

支持: CONNECT->CONNACK, SUBSCRIBE->SUBACK, PUBLISH->转发给匹配订阅者。
只处理单连接、QoS0, 够验证客户端链路。
"""
import socket
import sys
import threading

subs = []  # [(sock, topic_filter)]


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


def read_packet(sock):
    head = sock.recv(1)
    if not head:
        return None, None
    mult, value = 1, 0
    while True:
        b = sock.recv(1)
        if not b:
            return None, None
        value += (b[0] & 0x7F) * mult
        if not (b[0] & 0x80):
            break
        mult *= 128
    body = b""
    while len(body) < value:
        chunk = sock.recv(value - len(body))
        if not chunk:
            return None, None
        body += chunk
    return head[0], body


def match(filt: bytes, topic: bytes) -> bool:
    if filt == b"#":
        return True
    if filt.endswith(b"/#"):
        return topic.startswith(filt[:-2])
    return filt == topic


def handle(conn: socket.socket) -> None:
    while True:
        ptype, body = read_packet(conn)
        if ptype is None:
            break
        hi = ptype & 0xF0
        if hi == 0x10:  # CONNECT
            conn.sendall(bytes([0x20, 0x03, 0x00, 0x00, 0x00]))  # v5: 带 0 长度属性
            print("CONNECT -> CONNACK", flush=True)
        elif hi == 0x80:  # SUBSCRIBE
            pid = body[0:2]
            i = 2
            # v5: packet id 之后是变长属性长度, 客户端发 0 长度属性
            if i < len(body) and body[i] == 0x00:
                i += 1
            tlen = int.from_bytes(body[i:i + 2], "big")
            i += 2
            topic = body[i:i + tlen]
            subs.append((conn, topic))
            conn.sendall(bytes([0x90, 0x04]) + pid + bytes([0x00, 0x00]))  # v5: rc + 属性长度
            print("SUBSCRIBE", topic, "-> SUBACK", flush=True)
        elif hi == 0x30:  # PUBLISH
            qos = (ptype >> 1) & 3
            tlen = int.from_bytes(body[0:2], "big")
            topic = body[2:2 + tlen]
            i = 2 + tlen
            if qos > 0:
                i += 2
            # v5: topic/(pid) 之后是变长属性长度, 客户端发的是 0 长度属性
            if i < len(body):
                i += 1
            payload = body[i:]
            print("PUBLISH", topic, payload, flush=True)
            for s, f in subs:
                if match(f, topic):
                    # v5 PUBLISH: topic + 属性长度(0x00) + payload
                    pkt = bytes([0x30]) + enc_len(2 + len(topic) + 1 + len(payload))
                    pkt += len(topic).to_bytes(2, "big") + topic + bytes([0x00]) + payload
                    try:
                        s.sendall(pkt)
                    except OSError:
                        pass
        elif ptype == 0xC0:  # PINGREQ -> PINGRESP
            conn.sendall(bytes([0xD0, 0x00]))
        elif ptype == 0xE0:  # DISCONNECT
            break
        else:
            print("unhandled type", hex(ptype), flush=True)


def main() -> int:
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 1883
    bind = sys.argv[2] if len(sys.argv) > 2 else "0.0.0.0"
    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((bind, port))
    srv.listen(4)
    print("listening", port, flush=True)
    while True:
        conn, _ = srv.accept()
        threading.Thread(target=handle, args=(conn,), daemon=True).start()


if __name__ == "__main__":
    raise SystemExit(main())
