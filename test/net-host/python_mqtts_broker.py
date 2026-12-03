#!/usr/bin/env python3
"""MQTTS broker: 复用 python_mqtt_broker 的处理逻辑, 外面包一层 TLS。"""
import socket
import ssl
import sys
import threading

from python_mqtt_broker import handle

CERT = "/tmp/tls-cert.pem"
KEY = "/tmp/tls-key.pem"


def main() -> int:
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8883
    bind = sys.argv[2] if len(sys.argv) > 2 else "0.0.0.0"

    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(CERT, KEY)

    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((bind, port))
    srv.listen(4)
    print("listening", port, flush=True)

    while True:
        conn, _ = srv.accept()
        tls = ctx.wrap_socket(conn, server_side=True)
        threading.Thread(target=handle, args=(tls,), daemon=True).start()


if __name__ == "__main__":
    raise SystemExit(main())
