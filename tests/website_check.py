#!/usr/bin/env python3
"""Start a Upi website on an ephemeral local port and check it.

Usage: website_check.py <upi-binary> <program.upi> [--tree]

The program must serve on port 0 (or take port 0 as its first argument)
and print the usual "Upi website listening on http://127.0.0.1:PORT/"
line. Only 127.0.0.1 is contacted.
"""
import http.client
import re
import select
import subprocess
import sys


def request(port, method, path, body=None, headers=None):
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    conn.request(method, path, body=body, headers=headers or {})
    response = conn.getresponse()
    data = response.read().decode("utf-8")
    result = (response.status, response.getheader("Content-Type"), data)
    conn.close()
    return result


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    binary, program = sys.argv[1], sys.argv[2]
    tree = "--tree" in sys.argv[3:]
    cmd = [binary] + (["--tree"] if tree else []) + [program, "0"]
    proc = subprocess.Popen(
        cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True
    )
    try:
        ready, _, _ = select.select([proc.stdout], [], [], 5)
        if not ready:
            raise AssertionError("website did not print its listening line")
        line = proc.stdout.readline()
        match = re.search(r"http://127\.0\.0\.1:(\d+)/", line)
        if not match:
            raise AssertionError("bad listening line: " + line)
        port = int(match.group(1))

        status, ctype, body = request(port, "GET", "/")
        assert status == 200, (status, body)
        assert ctype.startswith("text/html"), ctype
        assert "Hello from Upi" in body, body

        status, ctype, body = request(port, "GET", "/about")
        assert status == 200 and "About Upi" in body, (status, body)

        status, ctype, body = request(port, "GET", "/api")
        assert status == 200, (status, body)
        assert ctype == "application/json", ctype
        assert body == '{"name":"upi","website":true}', body

        status, ctype, body = request(
            port, "POST", "/echo", body="hello website",
            headers={"Content-Type": "text/plain"},
        )
        assert status == 200 and body == "hello website", (status, body)

        status, _, body = request(port, "GET", "/missing")
        assert status == 404 and body == "not here", (status, body)

        status, ctype, body = request(port, "HEAD", "/")
        assert status == 200 and body == "", (status, body)

        status, _, body = request(port, "POST", "/echo", body="x" * 100000)
        assert status == 200 and body == "x" * 100000, status

        status, _, body = request(port, "POST", "/echo", body="x" * 600000)
        assert status == 200 and body == "x" * 600000, status
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
    print("website ok on port", port)


if __name__ == "__main__":
    main()
