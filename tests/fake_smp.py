#!/usr/bin/env python3
"""A stand-in for ShadowMountPlus's JSON API, for the title update host tests.

    fake_smp.py PORT LOG_FILE

Every request is appended to LOG_FILE as one line: "<method> <path> <body>". It answers {"status":0}, except games/info
when the file LOG_FILE.info exists: that file's text is the answer (the host tests make SMP list a title from a folder).
"""
import http.server
import os
import sys

LOG = sys.argv[2]


class Handler(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        with open(LOG, "a") as f:
            f.write("POST %s %s\n" % (self.path, body))
        out = b'{"status":0}'
        info = LOG + ".info"
        if self.path.endswith("/games/info") and os.path.exists(info):
            with open(info, "rb") as f:
                out = f.read()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    def log_message(self, *args):
        pass


http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
