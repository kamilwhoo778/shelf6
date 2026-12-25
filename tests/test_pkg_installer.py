#!/usr/bin/env python3
"""Tests of the installer helper (installer/main.c), built for the Mac with a stand-in for the console's install library
(./build.sh host makes build/host/pkg-installer). The test plays the service: it writes the key file, waits for the helper
to attach over HTTP, and then talks to it on the same connection.

The stand-in reads: DM_FAKE_INSTALL (the install call's answer, hex, 0 when unset), DM_FAKE_STATUS (answers of the status
call, "word:downloaded:total:copy_only:copy_percent:error", separated by commas; the last one repeats), DM_FAKE_TYPE (what
the call says the package is) and DM_FAKE_CALLS (a file that gets one line per library call).
"""
import os
import select
import socket
import subprocess
import tempfile
import time
import unittest
from pathlib import Path
from urllib.parse import parse_qs

HERE = Path(__file__).resolve().parent.parent
BIN = HERE / "build/host/pkg-installer"
KEY = "ab" * 32
CID = "EP0001-TEST00001_00-0000000000000000"


class Service:
    """The service's side: one listening port, one attached helper."""

    def __init__(self, **env):
        self.dir = tempfile.TemporaryDirectory()
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.listener.settimeout(5)
        self.port = self.listener.getsockname()[1]
        self.key = Path(self.dir.name) / "installer.key"
        self.calls = Path(self.dir.name) / "calls.txt"
        self.key.write_text(f"{self.port} {KEY}\n")
        self.env = {"DM_INSTALLER_KEY": str(self.key), "DM_FAKE_CALLS": str(self.calls), **env}
        self.conn = self.proc = None
        self.buf = b""

    def start(self):
        self.proc = subprocess.Popen([str(BIN)], env=self.env, stdin=subprocess.DEVNULL)
        return self

    def attach(self, answer=b"HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n"):
        self.start()
        self.conn, _ = self.listener.accept()
        self.conn.settimeout(5)
        data = b""
        while b"\r\n\r\n" not in data:
            data += self.conn.recv(4096)
        head, body = data.split(b"\r\n\r\n", 1)
        self.head = head.decode()
        length = int(next(x for x in self.head.split("\r\n") if x.lower().startswith("content-length")).split(":")[1])
        while len(body) < length:
            body += self.conn.recv(4096)
        self.form = {k: v[0] for k, v in parse_qs(body.decode()).items()}
        self.conn.sendall(answer)
        return self

    def send(self, *fields):
        self.conn.sendall("\t".join(fields).encode() + b"\n")

    def line(self, timeout=5):
        end = time.monotonic() + timeout
        while b"\n" not in self.buf:
            left = end - time.monotonic()
            if left <= 0 or not select.select([self.conn], [], [], left)[0]:
                raise AssertionError("no line from the helper in time")
            got = self.conn.recv(4096)
            if not got:
                raise AssertionError("the helper closed the connection")
            self.buf += got
        one, self.buf = self.buf.split(b"\n", 1)
        return one.decode().split("\t")

    def url(self, name="x.pkg", port=None):
        return f"http://127.0.0.1:{port or self.port}/stream/{'0' * 32}/{name}"

    def called(self):
        return self.calls.read_text().splitlines() if self.calls.exists() else []

    def close(self):
        for s in (self.conn, self.listener):
            if s:
                s.close()
        if self.proc:
            try:
                self.proc.wait(5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        self.dir.cleanup()


class Helper(unittest.TestCase):
    def service(self, **env):
        s = Service(**env)
        self.addCleanup(s.close)
        return s

    def test_attaches_with_key_version_and_pid(self):
        s = self.service().attach()
        self.assertTrue(s.head.startswith("POST /api/installer/attach HTTP/1.1\r\n"), s.head)
        self.assertIn("X-Debrid-Manager: 1", s.head)
        self.assertEqual(s.form, {"v": "1", "key": KEY, "pid": str(s.proc.pid)})

    def test_the_key_file_is_gone_once_attached(self):
        s = self.service().attach()
        self.assertFalse(s.key.exists())

    def test_install_reports_accepted_then_status(self):
        s = self.service(DM_FAKE_STATUS="downloading:5:10:0:0:0,playable:10:10:0:0:0").attach()
        s.send("install", "1", s.url(), "Game")
        self.assertEqual(s.line(), ["accepted", "1", CID, "0"])
        self.assertEqual(s.line(), ["status", "1", "downloading", "5", "10", "0", "0", "00000000"])
        self.assertEqual(s.line(), ["status", "1", "playable", "10", "10", "0", "0", "00000000"])

    def test_refusal_carries_the_code(self):
        s = self.service(DM_FAKE_INSTALL="80B2116F").attach()
        s.send("install", "1", s.url(), "Game")
        self.assertEqual(s.line(), ["refused", "1", "80b2116f"])

    def test_an_error_status_carries_its_code(self):
        s = self.service(DM_FAKE_STATUS="error:5:10:0:0:80990015").attach()
        s.send("install", "1", s.url(), "Game")
        s.line()
        self.assertEqual(s.line()[-1], "80990015")

    def test_foreign_urls_are_refused_without_a_call(self):
        s = self.service().attach()
        for url in ("http://10.0.0.1/stream/x/x.pkg", s.url(port=s.port + 1), f"http://127.0.0.1:{s.port}/api/status",
                    f"http://127.0.0.1:{s.port}@10.0.0.1/stream/x.pkg", "/data/x.pkg", ""):
            s.send("install", "7", url, "Game")
            self.assertEqual(s.line(), ["refused", "7", "00000000"], url)
        self.assertEqual([c for c in s.called() if c.startswith("install")], [])

    def test_name_with_quotes_and_utf8_arrives_whole(self):
        name = "Süper \"Spiel\" 'ゲーム' 100%"
        s = self.service().attach()
        s.send("install", "1", s.url(), name)
        s.line()
        self.assertIn(f"install {s.url()} {name}", s.called())

    def test_a_longer_name_than_the_console_takes_is_cut_between_letters(self):
        s = self.service().attach()
        s.send("install", "1", s.url(), "ゲ" * 200)
        s.line()
        sent = next(c for c in s.called() if c.startswith("install")).split(" ", 2)[2]
        self.assertTrue(sent and set(sent) == {"ゲ"}, sent)
        self.assertLess(len(sent.encode()), 256)

    def test_follow_reports_without_installing(self):
        s = self.service(DM_FAKE_STATUS="downloading:7:10:0:0:0").attach()
        s.send("follow", "3", CID, "0")
        self.assertEqual(s.line()[:4], ["status", "3", "downloading", "7"])
        self.assertEqual([c for c in s.called() if c.startswith("install")], [])

    def test_an_update_is_asked_for_as_an_update_first(self):
        s = self.service(DM_FAKE_TYPE="2", DM_FAKE_STATUS="downloading:1:2:0:0:0").attach()
        s.send("install", "1", s.url(), "Update")
        self.assertEqual(s.line(), ["accepted", "1", CID, "2"])
        s.line()
        self.assertEqual([c.split()[0] for c in s.called() if "status" in c][:1], ["patch_status"])

    def test_an_update_the_patch_status_does_not_know_uses_the_general_one(self):
        s = self.service(DM_FAKE_TYPE="2", DM_FAKE_PATCH_STATUS="none:0:0:0:0:0", DM_FAKE_STATUS="playable:2:2:0:0:0").attach()
        s.send("install", "1", s.url(), "Update")
        s.line()
        self.assertEqual(s.line()[2], "playable")

    def test_cancel_is_passed_on_and_ends_the_following(self):
        s = self.service(DM_FAKE_STATUS="downloading:1:2:0:0:0").attach()
        s.send("install", "1", s.url(), "Game")
        s.line()
        s.send("cancel", "1", CID)
        while (got := s.line())[0] == "status":
            pass
        self.assertEqual(got, ["cancelled", "1", "00000000"])
        self.assertIn(f"cancel {CID}", s.called())
        with self.assertRaisesRegex(AssertionError, "no line"):
            s.line(2.5)

    def test_done_ends_the_following(self):
        s = self.service(DM_FAKE_STATUS="playable:2:2:0:0:0").attach()
        s.send("install", "1", s.url(), "Game")
        s.line()
        s.line()
        s.send("done", "1")
        with self.assertRaisesRegex(AssertionError, "no line"):
            while True:
                s.line(2.5)
        self.assertIsNone(s.proc.poll())

    def test_a_status_that_cannot_be_read_says_so(self):
        s = self.service(DM_FAKE_STATUS_RC="80E90004").attach()
        s.send("follow", "1", CID, "0")
        self.assertEqual(s.line(), ["status", "1", "unreadable", "0", "0", "0", "0", "80e90004"])

    def test_unknown_and_broken_lines_are_passed_over(self):
        s = self.service().attach()
        s.conn.sendall(b"\n\t\t\nnonsense\t1\ninstall\t1\n" + b"x" * 20000 + b"\n")
        s.send("install", "2", s.url(), "Game")
        self.assertEqual(s.line()[:2], ["accepted", "2"])

    def test_exits_when_the_connection_closes(self):
        s = self.service(DM_FAKE_STATUS="downloading:1:2:0:0:0").attach()
        s.send("install", "1", s.url(), "Game")
        s.line()
        s.conn.close()
        self.assertEqual(s.proc.wait(3), 0)

    def test_exits_when_the_service_refuses_it(self):
        s = self.service().attach(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n")
        self.assertEqual(s.proc.wait(3), 1)
        self.assertEqual(s.called(), [])

    def test_no_key_file_exits_1(self):
        s = self.service()
        s.key.unlink()
        self.assertEqual(s.start().proc.wait(3), 1)

    def test_the_marker_is_in_the_program(self):
        self.assertEqual(BIN.read_bytes().count(b"DM-PKG-INSTALLER/1"), 1)


if __name__ == "__main__":
    if not BIN.is_file():
        raise SystemExit(f"{BIN} is missing: run ./build.sh host")
    unittest.main()
