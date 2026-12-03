#!/usr/bin/env python3
"""HTTPS 静态文件服务 (自签证书), 供 https_client 测试。"""
import http.server
import ssl
import sys

CERT = "/tmp/tls-cert.pem"
KEY = "/tmp/tls-key.pem"


def main() -> int:
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 9443
    bind = sys.argv[2] if len(sys.argv) > 2 else "0.0.0.0"

    httpd = http.server.HTTPServer((bind, port), http.server.SimpleHTTPRequestHandler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(CERT, KEY)
    httpd.socket = ctx.wrap_socket(httpd.socket, server_side=True)
    print("listening", port, flush=True)
    httpd.serve_forever()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
