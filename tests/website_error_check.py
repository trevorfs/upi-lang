#!/usr/bin/env python3
"""Handler runtime error must be a 500, and the server must stay up."""
import socket
import subprocess
import sys
import tempfile
import time
import os

bin_path = sys.argv[1]
extra = sys.argv[2:]
src = """
to handle request:
    when field "path" of request == "/boom":
        let x be 1 / 0
        give "never"
    give "ok"

serve website on port 0 with handle
"""
with tempfile.NamedTemporaryFile("w", suffix=".upi", delete=False) as f:
    f.write(src)
    path = f.name
proc = subprocess.Popen([bin_path] + extra + [path],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                        text=True)
try:
    line = proc.stdout.readline()
    port = int(line.rsplit(":", 1)[1].strip().strip("/"))

    def get(p):
        with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
            s.sendall(f"GET {p} HTTP/1.1\r\nHost: x\r\n\r\n".encode())
            data = b""
            while True:
                chunk = s.recv(4096)
                if not chunk:
                    break
                data += chunk
        return data.decode(errors="replace")

    def raw(data):
        with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
            s.sendall(data)
            out = b""
            while True:
                chunk = s.recv(4096)
                if not chunk:
                    break
                out += chunk
        return out.decode(errors="replace")

    boom = get("/boom")
    assert "500" in boom.splitlines()[0], boom
    assert "division by zero" in boom, boom
    # A long header name, a long header value, and too many headers
    # are each a 400. None of them may kill the server.
    for data in (
        b"GET / HTTP/1.1\r\nHost: x\r\n" + b"X" * 2000 + b": v\r\n\r\n",
        b"GET / HTTP/1.1\r\nHost: x\r\nX-A: " + b"a" * 20000 + b"\r\n\r\n",
        b"GET / HTTP/1.1\r\nHost: x\r\n"
        + b"".join(b"X-H%d: v\r\n" % i for i in range(1100)) + b"\r\n",
    ):
        reply = raw(data)
        assert "400" in reply.splitlines()[0], reply
        assert proc.poll() is None, "server died on a bad header"
    ok = get("/")
    assert "200" in ok.splitlines()[0] and ok.endswith("ok"), ok
    print("website handler error ok")
finally:
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
    os.unlink(path)
