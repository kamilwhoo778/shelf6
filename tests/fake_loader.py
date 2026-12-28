#!/usr/bin/env python3
"""Plays the console for the direct-install tests: the payload loader, and the PS5's own package installer behind it.

    fake_loader.py LOADER_PORT WORK SERVED USER_ROOT APP_DB KEY_FILE[:KEY_FILE...]

The loader takes a program on LOADER_PORT until the connection ends and runs it, as elfldr does. What it runs is the helper
of the host build (build/host/pkg-installer): its stand-in for the console's install library asks this program, over a port
of its own, what the console would answer. The installer then pulls the package from the service with the pattern of the
real one: the header, the end, then 18 MiB ranges two at a time, and compares every byte with the file in SERVED.

WORK gets: loader.log (one line for each program taken), console.log (what the console was asked, in order; begin and end of
each package), installs.txt ("<name> ok|bad|cancelled <bytes>"). WORK/mode, when it holds "mute", makes the loader take a
program and not run it. When an install finishes, the console's own records are written (tests/make_console_records.py).

A package's name picks what happens: refuse (the call fails with 80B2116F), hang (the call never returns), drop (the helper
dies part-way), partial (the console stops pulling for good), pause (it stops for 9 s), cancel (it hangs up part-way),
comeback (it hangs up part-way and goes on 5 s later), slowpull (the console takes 25 MB/s at most), error (it reports 80990015), early (says
playable long before the end), stale (first says what the installed copy says), gone (the task is gone once it is done),
norecord (finishes without a record), badsums (the call fails with 80B211CD). Anything else installs. The words and their order (transferring, promoting, playable)
are what a PS5 on 13.60 said during a real install.

A package in an outer container, as those for the PS5 are, has its checksums read before the call answers: from the zip at its
end, or, when they are not there (or its name holds asks), from CONTENT-ID.crc beside the package. A 404 is fine: the console
installs without them. Anything that is not the package's own table is refused with 80B211CD.

A package without a file of its name in SERVED is installed too, from what the service gives: its content id comes from its
header, as on the console, and nothing is written in the records (tests/test_host.sh writes them itself). Without a package
header its bytes must be i % 251.
"""
import json
import os
import signal
import socketserver
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import make_console_records as records

LOADER_PORT, WORK, SERVED, USER_ROOT, APP_DB, KEY_FILES = int(sys.argv[1]), *sys.argv[2:6], sys.argv[6].split(":")
LOCK = threading.Lock()
HELPERS, TASKS = [], {}  # running helpers; content id -> task
CHUNK = 18 << 20


def note(name, text):
    with LOCK, open(os.path.join(WORK, name), "a") as f:
        f.write(text + "\n")


def mode():
    try:
        with open(os.path.join(WORK, "mode")) as f:
            return f.read().strip()
    except OSError:
        return ""


class Task:
    def __init__(self, url):
        self.url = url
        self.name = urllib.parse.unquote(url.rsplit("/", 1)[-1])
        self.data, self.meta = None, None
        if os.path.exists(os.path.join(SERVED, self.source() + ".json")):
            with open(os.path.join(SERVED, self.source()), "rb") as f:
                self.data = f.read()
            with open(os.path.join(SERVED, self.source() + ".json")) as f:
                self.meta = json.load(f)
            total, self.cid = len(self.data), self.meta["content_id"]
            self.type = {"base": 0, "dlc": 1, "patch": 2}[self.meta["kind"]]
        else:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"Range": "bytes=0-1023"}), timeout=60) as r:
                total, head = int(r.headers["Content-Range"].rsplit("/", 1)[1]), r.read()
            self.package = head[:4] == bytes.fromhex("7f434e54")
            self.cid = head[0x40:0x64].decode() if self.package else ""
            self.type = {0x1B: 1, 0x20: 2}.get(int.from_bytes(head[0x74:0x78], "big"), 0) if self.package else 0
        self.word, self.down, self.total, self.error, self.asked = "transferring", 0, total, 0, 0
        self.stale = 2 if "stale" in self.name else 0
        self.cancelled = False

    def source(self):
        """The served file: SERVED/names.json says which one a package shown under another name is."""
        path = os.path.join(SERVED, "names.json")
        names = json.load(open(path)) if os.path.exists(path) else {}
        return names.get(self.name, self.name)

    def wrong(self, got, a):
        if self.data is not None:
            return got != self.data[a:a + len(got)]
        return not self.package and got != (bytes(range(251)) * (len(got) // 251 + 2))[a % 251:a % 251 + len(got)]

    def get(self, a, b):
        last = None
        for _ in range(60):
            if self.cancelled:
                raise InterruptedError
            try:
                rq = urllib.request.Request(self.url, headers={"Range": "bytes=%d-%d" % (a, b)})
                with urllib.request.urlopen(rq, timeout=60) as r:
                    got = b""
                    while len(got) < b - a + 1:
                        part = r.read(1 << 18)
                        if not part:
                            raise ConnectionError("short read")
                        got += part
                        if "slowpull" in self.name:
                            time.sleep(0.02)
                        if self.cancelled:
                            raise InterruptedError
                if self.wrong(got, a):
                    raise ValueError("wrong bytes at %d" % a)
                with LOCK:
                    self.down = min(self.total, self.down + len(got))
                return
            except InterruptedError:
                raise
            except ValueError:
                raise
            except Exception as e:  # noqa: BLE001 - the console asks again too
                last = e
                time.sleep(0.3)
        raise last

    def sums_wrong(self):
        """What the console does with the checksums, as the requests of a PS5 on 9.60 show it (ps5upload's issue 319)."""
        if self.data is None or self.data[:4] != bytes.fromhex("7f464948"):
            return False
        table = self.meta.get("table")
        if table and "asks" not in self.name:
            return False
        asked = urllib.parse.urljoin(self.url, self.cid + ".crc")
        blocks = len(self.data) // 65536  # those before the zip, which is smaller than one
        note("console.log", "asked for " + self.cid + ".crc")
        try:
            rq = urllib.request.Request(asked, headers={"Range": "bytes=0-%d" % (4 * blocks - 1)})
            with urllib.request.urlopen(rq, timeout=60) as r:
                return r.read().hex() != table
        except urllib.error.HTTPError as e:
            return e.code != 404

    def run(self):
        note("console.log", "begin " + self.name)
        end, how = self.total - 1, "ok"
        try:
            self.get(0, min(65535, end))
            if "error" in self.name:
                self.word, self.error, how = "error", 0x80990015, "bad"
                return
            if end > 65535:
                self.get(max(65536, end - 65535), end)
            starts = list(range(65536, max(65536, end - 65535), CHUNK))
            if "partial" in self.name:
                how = "bad"
                return
            if "cancel" in self.name:
                rq = urllib.request.Request(self.url, headers={"Range": "bytes=65536-%d" % end})
                r = urllib.request.urlopen(rq, timeout=60)
                r.read(1 << 20)
                r.close()
                self.word, how = "none", "cancelled"
                return
            if "comeback" in self.name:
                rq = urllib.request.Request(self.url, headers={"Range": "bytes=65536-%d" % end})
                r = urllib.request.urlopen(rq, timeout=60)
                r.read(1 << 20)
                r.close()
                self.word = "none"
                time.sleep(5)
                self.word = "transferring"
            if "pause" in self.name:
                time.sleep(9)
            failed = []

            def worker():
                while starts and not failed:
                    try:
                        a = starts.pop(0)
                    except IndexError:
                        return
                    try:
                        self.get(a, min(a + CHUNK - 1, end - 65536))
                    except Exception as e:  # noqa: BLE001
                        failed.append(e)

            ts = [threading.Thread(target=worker) for _ in range(2)]
            [t.start() for t in ts]
            [t.join() for t in ts]
            if failed:
                raise failed[0]
            self.down = self.total
            self.word = "promoting"
            time.sleep(0.4)
            if self.meta and "norecord" not in self.name:
                record(self.meta)
            self.word = "none" if "gone" in self.name else "playable"
        except InterruptedError:
            how = "cancelled"
        except Exception as e:  # noqa: BLE001
            how = "bad"
            note("console.log", "failed %s: %s" % (self.name, e))
        finally:
            note("installs.txt", "%s %s %d" % (self.name, how, self.down))
            note("console.log", "end " + self.name)

    def state(self):
        self.asked += 1
        if "drop" in self.name and self.asked == 2:
            for p in HELPERS:
                if p.poll() is None:
                    p.send_signal(signal.SIGKILL)
        if self.stale:
            self.stale -= 1
            return "playable", self.total, self.total, 0
        if "early" in self.name and self.word == "transferring":
            return "playable", self.down, self.total, 0
        return self.word, self.down, self.total, self.error


def record(meta):
    """What the console keeps about an installed package."""
    data, cid = records.real_pkg(meta["title_id"], meta["kind"], meta["version"], meta["content_id"])
    if meta["kind"] == "dlc":
        d, f = os.path.join(USER_ROOT, "addcont", meta["title_id"], cid[20:]), "ac.pkg"
    else:
        base = meta["kind"] == "base"
        d, f = os.path.join(USER_ROOT, "app" if base else "patch", meta["title_id"]), "app.pkg" if base else "patch.pkg"
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, f), "wb") as out:
        out.write(data)


class Console(socketserver.StreamRequestHandler):
    """The stand-in library's questions: one line, one answer."""

    def handle(self):
        f = self.rfile.readline().decode().rstrip("\n").split("\t")
        if f[0] == "install":
            task = Task(f[1])
            note("console.log", "install %s [%s]" % (task.name, f[2]))
            if "hang" in task.name:
                time.sleep(600)
            if "refuse" in task.name:
                return self.wfile.write(b"80b2116f\n")
            if "badsums" in task.name or task.sums_wrong():
                return self.wfile.write(b"80b211cd\n")
            TASKS[task.cid] = task
            threading.Thread(target=task.run, daemon=True).start()
            self.wfile.write(("00000000\t%s\t%d\n" % (task.cid, task.type)).encode())
        elif f[0] == "status":
            task = TASKS.get(f[1])
            word, down, total, error = task.state() if task else ("none", 0, 0, 0)
            self.wfile.write(("00000000\t%s:%d:%d:0:0:%08x\n" % (word, down, total, error)).encode())
        elif f[0] == "cancel":
            note("console.log", "cancel " + f[1])
            if f[1] in TASKS:
                TASKS.pop(f[1]).cancelled = True
            self.wfile.write(b"00000000\n")


class Loader(socketserver.BaseRequestHandler):
    def handle(self):
        data = b""
        while part := self.request.recv(1 << 16):
            data += part
        note("loader.log", "%d bytes%s" % (len(data), "" if b"DM-PKG-INSTALLER/" in data else ", not a helper"))
        if mode() == "mute" or not data:
            return
        path = os.path.join(WORK, "helper-%d" % time.monotonic_ns())
        with open(path, "wb") as f:
            f.write(data)
        os.chmod(path, 0o755)
        key = next((k for k in KEY_FILES if os.path.exists(k)), KEY_FILES[0])  # the service that sent it has just written it
        p = subprocess.Popen([path], env={"DM_INSTALLER_KEY": key, "DM_FAKE_CONSOLE": str(CONSOLE_PORT), "DM_FAKE_EVERY_MS": "200"})
        HELPERS.append(p)
        threading.Thread(target=p.wait, daemon=True).start()  # so that one that ended is gone, not a leftover


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


console = Server(("127.0.0.1", 0), Console)
CONSOLE_PORT = console.server_address[1]
threading.Thread(target=console.serve_forever, daemon=True).start()


def stop(*_):
    for p in HELPERS:
        if p.poll() is None:
            p.kill()
    os._exit(0)


signal.signal(signal.SIGTERM, stop)
Server(("127.0.0.1", LOADER_PORT), Loader).serve_forever()
