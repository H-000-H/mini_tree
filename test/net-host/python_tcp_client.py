#!/usr/bin/env python3
"""连固件里的 tcp_server, 发固定串并校验回显。"""
import socket
import sys

PAYLOAD = b"hello-from-python"


def main() -> int:
    host, port = sys.argv[1], int(sys.argv[2])
    s = socket.create_connection((host, port), timeout=8)
    s.sendall(PAYLOAD)
    data = s.recv(256)
    s.close()
    print("client got:", data.decode(errors="replace"), flush=True)
    return 0 if data == PAYLOAD else 1


if __name__ == "__main__":
    raise SystemExit(main())
