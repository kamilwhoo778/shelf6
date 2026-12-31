#!/usr/bin/env python3
"""A stand-in for the Shelf6 Manager service, for the host tests of the title's core.

Binds 127.0.0.1 on a free port and prints "PORT <n>" as its first line. It answers /api/health like the
service does (--app and --version set what it claims to be), the endpoints the worker polls, and a set of
routes that frame their answers in awkward ways: chunked, cut short, slow, huge.

Copyright (C) 2026 JohninNL
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import json
import socketserver
import sys
import time
import urllib.parse


class Handler(socketserver.BaseRequestHandler):
    def send(self, data):
        try:
            self.request.sendall(data)
        except OSError:
            pass

    def reply(self, status, body, ctype="application/json", extra=""):
        if isinstance(body, (dict, list)):
            body = json.dumps(body)
        if isinstance(body, str):
            body = body.encode()
        head = "HTTP/1.1 %d X\r\nContent-Type: %s\r\nContent-Length: %d\r\nConnection: close\r\n%s\r\n" % (
            status, ctype, len(body), extra)
        self.send(head.encode() + body)

    def read_request(self):
        data = b""
        while b"\r\n\r\n" not in data:
            chunk = self.request.recv(4096)
            if not chunk:
                return None
            data += chunk
        head, _, rest = data.partition(b"\r\n\r\n")
        lines = head.decode("latin-1").split("\r\n")
        method, target, _ = lines[0].split(" ", 2)
        headers = {}
        for line in lines[1:]:
            name, _, value = line.partition(":")
            headers[name.strip().lower()] = value.strip()
        want = int(headers.get("content-length", "0"))
        while len(rest) < want:
            chunk = self.request.recv(4096)
            if not chunk:
                break
            rest += chunk
        return method, target, headers, rest[:want]

    def handle(self):
        self.request.settimeout(5)
        try:
            req = self.read_request()
        except (OSError, ValueError):
            return
        if req is None:
            return
        method, target, headers, body = req
        url = urllib.parse.urlparse(target)
        path = url.path
        query = urllib.parse.parse_qs(url.query)
        server = self.server
        server.log.append((method, target, headers, body))

        if path.startswith("/api/") and method == "POST" and "x-debrid-manager" not in headers:
            return self.reply(403, {"ok": False, "error": "missing X-Debrid-Manager header"})

        if path == "/api/health":
            if server.opts.app == "silent":
                time.sleep(3)
                return
            if server.opts.app != "Shelf6 Manager":
                return self.reply(200, "<html>hello</html>", "text/html")
            return self.reply(200, {
                "ok": True, "app": "Shelf6 Manager", "version": server.opts.version, "protocol": 1,
                "pid": 1234, "port": server.server_address[1], "mode": "payload", "uptime_s": 5,
                "title_seen_ms_ago": 100 if "x-debrid-manager-title" in headers else -1,
                "boot_id": server.boot_id})
        if path == "/control/boot":
            server.boot_id = query.get("id", [""])[0]
            return self.reply(200, {"ok": True})
        if path == "/api/hold":
            time.sleep(float(query.get("s", ["1"])[0]))
            return self.reply(200, {"ok": True})
        if path == "/api/echo":
            return self.reply(200, {"ok": True, "method": method, "target": target,
                                    "headers": headers, "body": body.decode()})
        if path == "/api/status":
            return self.reply(200, {"ok": True, "app": "Shelf6 Manager", "version": server.opts.version,
                                    "default_folder": "/data/downloads",
                                    "providers": {"torbox": {"logged_in": False}}})
        if path == "/api/jobs":
            return self.reply(200, {"parallel": 2, "connections": 4, "jobs": [
                {"id": 1, "state": "downloading", "speed": 2000000, "total": 100, "done": 10, "name": "a"},
                {"id": 2, "state": "done", "speed": 0, "total": 5, "done": 5, "name": "b"}]})
        if path == "/api/space":
            return self.reply(200, {"ok": True, "free": 123456789, "free_now": 123456789, "pending": 0, "need": 0, "fits": True,
                                    "why": "", "root": "/data"})
        if path == "/api/nope":
            return self.reply(409, {"ok": False, "error": "nope"})
        if path == "/api/torbox-error":
            return self.reply(401, {"success": False, "detail": "bad token", "error": "AUTH"})

        if path == "/length":
            return self.reply(200, "hello world", "text/plain")
        if path == "/chunked":
            self.send(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n")
            for part in (b"hel", b"lo ", b"world"):
                self.send(b"%x\r\n" % len(part))
                time.sleep(0.03)
                self.send(part + b"\r\n")
            self.send(b"0\r\n\r\n")
            return
        if path == "/chunked-ext":
            self.send(b"HTTP/1.1 200 OK\r\ntransfer-encoding: Chunked\r\n\r\n"
                      b"5;name=value\r\nhello\r\n6\r\n world\r\n0\r\nX-Trailer: 1\r\n\r\n")
            return
        if path == "/chunked-cut":
            self.send(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n")
            return
        if path == "/chunked-bad":
            self.send(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZZ\r\nhello\r\n0\r\n\r\n")
            return
        if path == "/close-delimited":
            self.send(b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nuntil the end")
            return
        if path == "/no-content":
            self.send(b"HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n")
            return
        if path == "/slow":
            time.sleep(2)
            return self.reply(200, "late", "text/plain")
        if path == "/stall-headers":
            self.send(b"HTTP/1.1 200 OK\r\nContent-Le")
            time.sleep(2)
            return
        if path == "/stall-body":
            self.send(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n0123456789")
            time.sleep(2)
            return
        if path == "/short":
            self.send(b"HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n0123456789")
            return
        if path == "/garbage":
            self.send(b"this is not http at all\r\n\r\n")
            return
        if path == "/bad-length":
            self.send(b"HTTP/1.1 200 OK\r\nContent-Length: twelve\r\n\r\nx")
            return
        if path in ("/big", "/bigchunked"):
            n = int(query.get("n", ["0"])[0])
            piece = b"x" * 65536
            if path == "/big":
                self.send(b"HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n" % n)
                sent = 0
                while sent < n:
                    take = min(len(piece), n - sent)
                    self.send(piece[:take])
                    sent += take
            else:
                self.send(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n")
                sent = 0
                while sent < n:
                    take = min(len(piece), n - sent)
                    self.send(b"%x\r\n" % take + piece[:take] + b"\r\n")
                    sent += take
                self.send(b"0\r\n\r\n")
            return
        if path == "/log":
            return self.reply(200, [{"method": m, "target": t} for m, t, _, _ in server.log])
        return self.reply(404, {"ok": False, "error": "unknown"})


class Server(socketserver.ThreadingMixIn, socketserver.TCPServer):
    allow_reuse_address = True
    daemon_threads = True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--app", default="Shelf6 Manager")
    parser.add_argument("--version", default="2.0.0")
    parser.add_argument("--boot-id", default="boot-1")
    opts = parser.parse_args()
    server = Server(("127.0.0.1", 0), Handler)
    server.opts = opts
    server.boot_id = opts.boot_id
    server.log = []
    print("PORT %d" % server.server_address[1], flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())
