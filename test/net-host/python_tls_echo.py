#!/usr/bin/env python3
"""TLS echo server, 供 tls_client 测试 (自签证书, 不校验客户端)。"""
import socket
import ssl
import sys

CERT = "/tmp/tls-cert.pem"
KEY = "/tmp/tls-key.pem"


def main() -> int:
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 9443
    bind = sys.argv[2] if len(sys.argv) > 2 else "0.0.0.0"

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(CERT, KEY)

    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((bind, port))
    srv.listen(1)
    print("listening", port, flush=True)

    conn, _ = srv.accept()
    tls = ctx.wrap_socket(conn, server_side=True)
    data = tls.recv(4096)
    print("recv", data, flush=True)
    tls.sendall(data)
    print("echoed", flush=True)
    tls.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
