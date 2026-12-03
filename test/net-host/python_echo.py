#!/usr/bin/env python3
"""极简 TCP echo server, 供 net_host 验证 lwIP 真实收发。

用法: python_echo.py [port] [bind_addr]
port 传 0 时由内核分配, 实际端口会打印到 stdout 第一行。
bind_addr 默认 0.0.0.0 (TAP 场景下可指定 192.168.99.1)。
"""
import socket
import sys


def main() -> int:
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 0
    bind_addr = sys.argv[2] if len(sys.argv) > 2 else "0.0.0.0"

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((bind_addr, port))
    srv.listen(1)

    print(srv.getsockname()[1], flush=True)

    conn, addr = srv.accept()
    with conn:
        while True:
            data = conn.recv(4096)
            if not data:
                break
            conn.sendall(data)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
