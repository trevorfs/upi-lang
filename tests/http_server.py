#!/usr/bin/env python3
"""Tiny local HTTP/HTTPS server for Upi's HTTP tests and example.

Binds 127.0.0.1 only. With no --port it picks a free port and prints it
on stdout (one line), then serves until killed. No external network.
With --tls-cert/--tls-key it serves HTTPS (TLS 1.2 or newer) instead;
the test runner generates a throwaway local CA and certificates.

    python3 tests/http_server.py --port 8765
    ./native/upi examples/http.upi
"""
import argparse
import ssl
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def send_body(self, status, body, content_type="text/plain; charset=utf-8",
                  extra=None):
        data = body.encode()
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        for name, value in (extra or {}).items():
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path == "/hello":
            self.send_body(200, "hello from http", extra={"X-Upi-Test": "yes"})
        elif self.path == "/json":
            self.send_body(200, '{"name":"lopan","age":30}',
                           "application/json")
        elif self.path == "/redirect":
            self.send_response(302)
            self.send_header("Location", "/hello")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif self.path == "/redirect-scheme-relative":
            # //host/path must keep the current scheme (https stays https)
            self.send_response(302)
            self.send_header("Location",
                             "//127.0.0.1:%d/hello"
                             % self.server.server_address[1])
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif self.path == "/downgrade":
            # Redirect to a plain http URL; an https client must refuse.
            self.send_response(302)
            self.send_header("Location", self.server.downgrade_target)
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif self.path == "/chunked":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for chunk in (b"chunked ", b"body"):
                self.wfile.write(b"%x\r\n%s\r\n" % (len(chunk), chunk))
            self.wfile.write(b"0\r\n\r\n")
        elif self.path == "/big":
            self.send_body(200, "x" * 300000)
        elif self.path == "/big-ok":
            self.send_body(200, "x" * 100000)
        elif self.path == "/headers":
            self.send_body(200, self.headers.get("X-From-Upi", "missing"))
        elif self.path.startswith("/query"):
            query = self.path.split("?", 1)[1] if "?" in self.path else ""
            self.send_body(200, query)
        else:
            self.send_body(404, "not here")

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode()
        content_type = self.headers.get("Content-Type", "")
        if self.path == "/echo":
            self.send_body(200, "POST " + content_type + " " + body)
        elif self.path == "/echo-json":
            self.send_body(201, body, "application/json")
        else:
            self.send_body(404, "not here")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", type=int, default=0)
    parser.add_argument("--tls-cert", default="")
    parser.add_argument("--tls-key", default="")
    parser.add_argument("--downgrade-target",
                        default="http://127.0.0.1/hello")
    args = parser.parse_args()
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    server.downgrade_target = args.downgrade_target
    if args.tls_cert or args.tls_key:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(args.tls_cert, args.tls_key)
        server.socket = context.wrap_socket(server.socket, server_side=True)
    print(server.server_address[1], flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
