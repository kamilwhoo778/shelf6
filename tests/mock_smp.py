#!/usr/bin/env python3
"""A stand-in for ShadowMountPlus's JSON API, for the install host tests. It follows its docs/api.md and
docs/openapi.yaml: every API call is a POST with Content-Type application/json and a body of at most 4096 bytes, each
answer has a numeric "status" (zero, or a positive errno) and, for an error, "error" and "error_reason"; the listing
pages by "offset" and says "truncated" and "limit"; the install jobs are asynchronous and share one job slot.

    mock_smp.py PORT LOG_FILE ROOT

ROOT is the only folder it lists or reads (it is the test's play ground). LOG_FILE gets one line per request,
"<METHOD> <path> <body or query>". Only the calls the service may use are implemented; any other path is answered
with 404 and logged as "REFUSED ...".

What a package is: a file whose first line is `SMPMOCK {json}` (title_id, title_name, content_id, version, kind,
size_bytes, has_icon, icon_revision). A game folder has eboot.bin and sce_sys/param.json (titleId, titleName,
contentVersion). An image is a file ending in .exfat or .ffpkg.

Test control (not part of the real API):
    GET  /control?key=value&...   limit, install_ms, caps (comma list), version_status, mkdir_fail, copy_fail, no_register,
                                  drop_eboot, inplace (1: the game is registered from its source), fail (comma list of title ids
                                  whose install fails), skip_register (title ids that finish without being installed),
                                  patch_version (what an installed patch reports), no_icon, delay_ms (every answer waits),
                                  games_delay_ms (only the list of games waits),
                                  blank_base_version (an installed base reports no base_version, which SMP documents as possible),
                                  copy_file_mode, copy_dir_mode (octal: the modes the copy of a folder ends up with, as on a drive
                                  that keeps modes of its own), copy_modes (name:octal,name:octal: files of those names get
                                  their own mode instead of copy_file_mode)
    POST /control/queue           put an entry into the queue as another client would: {"path", "title_id", ...}
    POST /control/storage         the "mounts" and "destinations" of the storage listing, as JSON
    POST /control/image           an image file the images listing shows: {"path"}
    POST /control/manual          the manual list: {"paths": [...]}
                                  (GET /control also takes route_404 and route_500: comma lists of API routes, such as games,
                                  images or manual/list, that answer 404 "unknown API route" / 500)
    GET  /control/state           the games, the queue, the jobs started
    GET  /control/reset           forget everything
"""
import http.server
import json
import os
import shutil
import sys
import threading
import time
import urllib.parse

PORT, LOG, ROOT = int(sys.argv[1]), sys.argv[2], os.path.realpath(sys.argv[3])
LOCK = threading.RLock()
PNG = bytes.fromhex("89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d4944415478da63f8cfc0f01f0005000201a5f64ad60000000049454e44ae426082")
ALL_CAPS = ["web_ui", "storage_space", "list_images", "list_games", "game_info", "game_data_sizes", "pkg_install",
            "pkg_browser_stream", "game_icon", "install_game_source", "storage_job_status", "storage_job_cancel",
            "add_manual_source", "list_manual_sources", "rescan"]


class State:
    def __init__(self):
        self.reset()

    def reset(self):
        self.cfg = {"limit": 256, "install_ms": 600, "caps": ",".join(ALL_CAPS), "version_status": 200}
        self.games = {}          # title_id -> game dict
        self.queue = []          # entries (dicts)
        self.running = False
        self.completed = 0
        self.total = 0
        self.job = None
        self.next_job = 1
        self.jobs = {}
        self.started = []        # job_ids started, with what
        self.cancel = False
        self.storage = {"mounts": [], "destinations": []}
        self.images = []         # image files it lists on top of the games' own (as another client's would be)
        self.manual = []         # manual.lst


S = State()


def log(line):
    with open(LOG, "a") as f:
        f.write("%.2f %s\n" % (time.time() % 1000, line))


def inside_root(path):
    real = os.path.realpath(path)
    return real == ROOT or real.startswith(ROOT + os.sep)


def pkg_meta(path):
    try:
        with open(path, "rb") as f:
            head = f.read(2048)
    except OSError:
        return None
    if not head.startswith(b"SMPMOCK "):
        return None
    try:
        meta = json.loads(head[8:head.index(b"\n")].decode())
    except (ValueError, json.JSONDecodeError):
        return None
    meta.setdefault("kind", "base")
    meta.setdefault("version", "01.000.000")
    meta.setdefault("content_id", "")
    meta.setdefault("title_name", meta.get("title_id", ""))
    meta["size_bytes"] = meta.get("size_bytes", os.path.getsize(path))
    return meta


def param(folder):
    try:
        with open(os.path.join(folder, "sce_sys", "param.json")) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def is_game_folder(path):
    return os.path.isfile(os.path.join(path, "eboot.bin")) and param(path) is not None


def game_installed_pkg(title):
    g = S.games.get(title)
    return bool(g and g.get("installed_pkg"))


def base_queued(title):
    return any(e["title_id"] == title and e["kind"] == "base" for e in S.queue)


def entry_for(path):
    name = os.path.basename(path)
    base = {"name": name, "path": path, "directory": os.path.isdir(path), "installable": False, "can_delete": True, "size_bytes": 0}
    if os.path.isdir(path):
        if is_game_folder(path):
            p = param(path)
            tid = p.get("titleId", "")
            base.update(installable=True, source_type="folder", title_id=tid, title_name=p.get("titleName", name),
                        version=p.get("contentVersion", ""), sdk_version=0,
                        has_icon=os.path.isfile(os.path.join(path, "sce_sys", "icon0.png")) and not S.cfg.get("no_icon"),
                        icon_revision=str(int(os.path.getmtime(os.path.join(path, "sce_sys", "param.json")))),
                        base_installed=tid in S.games, base_queued=base_queued(tid))
        return base
    if name.endswith((".exfat", ".ffpkg")):
        base.update(installable=True, source_type="image", size_bytes=os.path.getsize(path))
        return base
    meta = pkg_meta(path) if name.endswith(".pkg") else None
    if meta:
        tid = meta["title_id"]
        base.update(installable=True, title_id=tid, title_name=meta["title_name"], content_id=meta["content_id"],
                    version=meta["version"], kind=meta["kind"], size_bytes=meta["size_bytes"], sdk_version=0,
                    installed=meta["kind"] == "base" and game_installed_pkg(tid), base_installed=tid in S.games,
                    base_queued=base_queued(tid), has_icon=bool(meta.get("has_icon")) and not S.cfg.get("no_icon"),
                    icon_revision=meta.get("icon_revision", "r1"))
    return base


def job_json(job):
    j = dict(job)
    j["status"] = 0
    return j


def blank_job(**kw):
    jid = S.next_job
    S.next_job += 1
    job = {"job_id": jid, "operation": "install", "state": "preparing", "active": True, "cancellable": True,
           "cancel_requested": False, "title_id": "", "title_name": "", "source_type": "", "source": "",
           "runtime_source": "", "destination": "", "delete_source": False, "total_bytes": 0, "processed_bytes": 0,
           "total_files": 0, "processed_files": 0, "progress_percent": 0.0, "speed_bytes_per_second": 0,
           "elapsed_ms": 0, "affected_titles": 0, "result_status": 0, "result_error": "", "result_error_reason": "",
           "scan_queued": False, "queue_count": 0, "queue_completed": 0, "queue_total": 0, "queue_running": False,
           "package_kind": "unknown"}
    job.update(kw)
    S.jobs[jid] = job
    S.job = job
    return job


def finish(job, state, status=0, error="", reason=""):
    job.update(state=state, active=False, cancellable=False, result_status=status, result_error=error,
               result_error_reason=reason, progress_percent=100.0 if state == "completed" else job["progress_percent"])


def sleep_steps(job, total_ms):
    steps = max(1, total_ms // 50)
    for i in range(steps):
        with LOCK:
            if S.cancel:
                return False
            job["progress_percent"] = round(100.0 * (i + 1) / steps, 1)
            job["processed_bytes"] = int(job["total_bytes"] * (i + 1) / steps)
            job["elapsed_ms"] = (i + 1) * 50
            job["speed_bytes_per_second"] = 1000000
        time.sleep(0.05)
    return True


def register_install(meta):
    tid = meta["title_id"]
    if tid in S.cfg.get("skip_register", "").split(","):
        return
    g = S.games.setdefault(tid, {"title_id": tid, "title_name": meta["title_name"], "version": meta["version"],
                                 "base_version": meta["version"], "installed": False, "installed_pkg": False,
                                 "path": "/user/app/%s/app.pkg" % tid, "source_type": "pkg", "patch": {"installed": False, "version": "", "size_bytes": 0},
                                 "dlc": []})
    if meta["kind"] == "base":
        g.update(installed=True, installed_pkg=True, version=meta["version"], base_version="" if S.cfg.get("blank_base_version") else meta["version"])
    elif meta["kind"] == "patch":
        g["patch"] = {"installed": True, "version": S.cfg.get("patch_version", meta["version"]), "size_bytes": 1}
    elif meta["kind"] == "dlc":
        g["dlc"].append({"content_id": meta["content_id"], "title_name": meta["title_name"], "version": meta["version"], "size_status": 0, "size_bytes": 1})


def batch_thread(job):
    while True:
        with LOCK:
            if not S.queue:
                S.running = False
                finish(job, "completed")
                job.update(queue_running=False, queue_count=0)
                return
            head = S.queue[0]
            job.update(title_id=head["title_id"], title_name=head["title_name"], package_kind=head["kind"], source_type="pkg",
                       source=head["path"], state="installing", total_bytes=head["size_bytes"], processed_bytes=0,
                       queue_count=len(S.queue), queue_completed=S.completed, queue_total=S.total, queue_running=True)
        ok = sleep_steps(job, int(S.cfg["install_ms"]))
        with LOCK:
            if not ok:
                S.running = False
                S.cancel = False
                finish(job, "cancelled", 125, "cancelled", "")
                job.update(queue_running=False, cancel_requested=True)
                return
            if head["title_id"] in S.cfg.get("fail", "").split(","):
                S.running = False
                finish(job, "failed", 5, "AppInstUtil failed (mock)", "")
                job.update(queue_running=False, native_status=0x80990001)
                return
            register_install(head)
            S.queue.pop(0)
            S.completed += 1
            job.update(queue_completed=S.completed, queue_count=len(S.queue))


def source_thread(job, src, dest, meta_title):
    ok = sleep_steps(job, int(S.cfg["install_ms"]))
    with LOCK:
        if not ok:
            S.cancel = False
            finish(job, "cancelled", 125, "cancelled")
            return
        if S.cfg.get("copy_fail"):
            finish(job, "failed", 28, "No space left on device (mock)")
            return
        target = os.path.join(dest, os.path.basename(src))
        try:
            if os.path.isdir(src):
                shutil.copytree(src, target)
                if S.cfg.get("drop_eboot"):
                    os.unlink(os.path.join(target, "eboot.bin"))
                fmode, dmode = S.cfg.get("copy_file_mode"), S.cfg.get("copy_dir_mode")
                named = dict(x.split(":") for x in S.cfg.get("copy_modes", "").split(",") if ":" in x)
                if fmode or dmode or named:
                    for r, dirs, files in os.walk(target):
                        for f in files:
                            m = named.get(f, fmode)
                            if m and not os.path.islink(os.path.join(r, f)):
                                os.chmod(os.path.join(r, f), int(m, 8))
                        if dmode:
                            os.chmod(r, int(dmode, 8))
            else:
                shutil.copy2(src, target)
        except OSError as e:
            finish(job, "failed", e.errno or 5, str(e))
            return
        if os.path.isdir(target) and not S.cfg.get("no_register"):
            p = param(target) or {}
            tid = p.get("titleId", "")
            path = src if S.cfg.get("inplace") else target
            S.games[tid] = {"title_id": tid, "title_name": p.get("titleName", ""), "version": p.get("contentVersion", ""),
                            "base_version": "", "installed": False, "installed_pkg": False, "path": path,
                            "source_type": "folder", "patch": {"installed": False, "version": "", "size_bytes": 0}, "dlc": []}
        job.update(scan_queued=True)
        finish(job, "completed")


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def send_json(self, status, obj, http=None):
        out = json.dumps(obj).encode()
        self.send_response(http or (200 if status == 0 else 400))
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(out)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(out)

    def err(self, http, errno, msg, reason=""):
        self.send_json(errno, {"status": errno, "error": msg, "error_reason": reason}, http)

    def log_message(self, *a):
        pass

    # ----- the real API -----
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n).decode() if n else ""
        path = urllib.parse.urlparse(self.path).path
        if path.startswith("/control/"):
            return self.control_post(path, raw)
        log("POST %s %s" % (path, raw))
        if n > 4096:
            return self.err(413, 90, "request body too large")
        if "application/json" not in (self.headers.get("Content-Type") or ""):
            return self.err(415, 22, "Content-Type must be application/json")
        try:
            body = json.loads(raw or "{}")
            assert isinstance(body, dict)
        except (ValueError, AssertionError):
            return self.err(400, 22, "bad JSON")
        if not path.startswith("/api/v1/"):
            return self.err(404, 2, "not found")
        name = path[len("/api/v1/"):]
        fn = {"version": self.version, "storage": self.storage, "packages": self.packages, "packages/queue": self.pqueue,
              "sources/install": self.sources_install, "games/info": self.games_info, "games/storage/status": self.job_status,
              "games/storage/cancel": self.job_cancel, "files/mkdir": self.mkdir, "scan": self.scan, "manual/add": self.manual_add,
              "games": self.games_list, "images": self.images_list, "manual/list": self.manual_list}.get(name)
        if not fn:
            log("REFUSED %s" % path)
            return self.err(404, 2, "not found")
        if name in S.cfg.get("route_404", "").split(","):  # an older ShadowMountPlus that does not know this call
            return self.err(404, 2, "unknown API route")
        if name in S.cfg.get("route_500", "").split(","):
            return self.err(500, 5, "mock failure")
        if int(S.cfg.get("delay_ms", 0)):
            time.sleep(int(S.cfg["delay_ms"]) / 1000.0)
        if name == "games" and int(S.cfg.get("games_delay_ms", 0)):  # only the list of games is slow
            time.sleep(int(S.cfg["games_delay_ms"]) / 1000.0)
        with LOCK:
            fn(body)

    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        if u.path.startswith("/control"):
            return self.control_get(u)
        log("GET %s?%s" % (u.path, u.query))
        if u.path == "/api/v1/packages/icon":
            q = urllib.parse.parse_qs(u.query)
            p = (q.get("path") or [""])[0]
            with LOCK:
                if not inside_root(p) or S.cfg.get("no_icon"):
                    return self.err(404, 2, "no icon")
                if (q.get("source_type") or [""])[0] == "folder":
                    f = os.path.join(p, "sce_sys", "icon0.png")
                    data = open(f, "rb").read() if os.path.isfile(f) else None
                else:
                    meta = pkg_meta(p)
                    data = PNG if meta and meta.get("has_icon") else None
            if data is None:
                return self.err(404, 2, "no icon")
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            return self.wfile.write(data)
        log("REFUSED %s" % u.path)
        self.err(404, 2, "not found")

    def version(self, body):
        if int(S.cfg["version_status"]) != 200:
            return self.err(int(S.cfg["version_status"]), 5, "mock failure")
        self.send_json(0, {"status": 0, "api_version": 1, "shadowmount_version": "1.7-mock",
                           "capabilities": [c for c in S.cfg["caps"].split(",") if c]})

    def storage(self, body):
        self.send_json(0, {"status": 0, "count": len(S.storage["mounts"]), "destination_count": len(S.storage["destinations"]),
                           "mounts": S.storage["mounts"], "destinations": S.storage["destinations"]})

    def mkdir(self, body):
        parent, name = body.get("path", ""), body.get("name", "")
        if S.cfg.get("mkdir_fail") or not inside_root(parent) or "/" in name or not os.path.isdir(parent):
            return self.err(400, 22, "cannot create the folder")
        full = os.path.join(parent, name)
        try:
            os.mkdir(full)
        except OSError as e:
            return self.err(409, e.errno or 17, e.strerror or "exists")
        for m in S.storage["mounts"]:  # a drive that now has its homebrew folder lists it as a destination
            if m.get("mount_point") == parent and name == "homebrew" and not any(d["path"] == full for d in S.storage["destinations"]):
                S.storage["destinations"].append(dict(m, path=full))
        self.send_json(0, {"status": 0, "path": full})

    def packages(self, body):
        path, offset = body.get("path", ""), int(body.get("offset", 0))
        if not path or not os.path.isdir(path) or not inside_root(path):
            return self.err(400, 22, "this path cannot be browsed")
        names = sorted(n for n in os.listdir(path) if not n.startswith(".") and not os.path.islink(os.path.join(path, n)))
        limit = int(S.cfg["limit"])
        page = names[offset:offset + limit]
        entries = [entry_for(os.path.join(path, n)) for n in page]
        self.send_json(0, {"status": 0, "path": path, "parent": os.path.dirname(path), "roots": [ROOT], "root_storage": [],
                           "offset": offset, "limit": limit, "can_create_directory": False,
                           "truncated": offset + limit < len(names), "entries": entries})

    def queue_json(self):
        return {"status": 0, "queue_running": S.running, "queue_completed": S.completed, "queue_total": S.total,
                "entries": [{k: e[k] for k in ("path", "title_id", "title_name", "content_id", "version", "kind", "size_bytes", "has_icon", "icon_revision")} for e in S.queue]}

    def pqueue(self, body):
        action = body.get("action", "status")
        p = body.get("path", "")
        if action == "status":
            return self.send_json(0, self.queue_json())
        if action == "add":
            if not inside_root(p) or not os.path.isfile(p):
                return self.err(400, 22, "not a package")
            meta = pkg_meta(p)
            if not meta:
                return self.err(400, 22, "not a package", "pkg_invalid")
            e = dict(meta, path=p, has_icon=bool(meta.get("has_icon")), icon_revision=meta.get("icon_revision", "r1"))
            tid = e["title_id"]
            if any(q["path"] == p for q in S.queue):
                return self.err(409, 17, "already queued", "pkg_queued")
            if e["kind"] == "base" and game_installed_pkg(tid):
                return self.err(409, 17, "already installed", "pkg_already_installed")
            if len(S.queue) >= 32:
                return self.err(409, 28, "queue full", "pkg_queue_full")
            if e["kind"] != "base" and tid not in S.games and not base_queued(tid):
                return self.err(409, 2, "base missing", "pkg_base_missing")
            S.queue.append(e)
            S.total += 1
            return self.send_json(0, self.queue_json())
        if action == "remove":
            before = len(S.queue)
            S.queue = [q for q in S.queue if q["path"] != p or (S.running and S.queue and q is S.queue[0])]
            return self.send_json(0, self.queue_json())
        if action == "clear":
            S.queue = S.queue[:1] if S.running else []
            return self.send_json(0, self.queue_json())
        if action == "start":
            if S.job and S.job["active"]:
                return self.err(409, 16, "storage job busy", "storage_busy")
            if not S.queue:
                return self.err(400, 22, "the queue is empty")
            S.cancel = False
            S.running = True
            S.total = len(S.queue)
            S.completed = 0
            job = blank_job(queue_count=len(S.queue), queue_total=S.total, queue_running=True)
            S.started.append({"job": job["job_id"], "queue": [q["path"] for q in S.queue]})
            threading.Thread(target=batch_thread, args=(job,), daemon=True).start()
            return self.send_json(0, job_json(job), 202)
        self.err(400, 22, "unknown action")

    def sources_install(self, body):
        src, dest = body.get("path", ""), body.get("destination_dir", "")
        if S.job and S.job["active"]:
            return self.err(409, 16, "storage job busy", "storage_busy")
        if not inside_root(src) or not (os.path.isdir(src) and is_game_folder(src) or src.endswith((".exfat", ".ffpkg"))):
            return self.err(400, 22, "not a game folder or image")
        if not inside_root(dest) or not os.path.isdir(dest):
            return self.err(400, 22, "the destination is not an existing directory")
        if os.path.exists(os.path.join(dest, os.path.basename(src))):
            return self.err(409, 17, "the target exists")
        p = param(src) or {}
        S.cancel = False
        size = 0
        for r, _, fs in os.walk(src) if os.path.isdir(src) else []:
            size += sum(os.path.getsize(os.path.join(r, f)) for f in fs)
        job = blank_job(source_type="folder" if os.path.isdir(src) else "image", source=src, destination=dest,
                        title_id=p.get("titleId", ""), title_name=p.get("titleName", ""), total_bytes=size or 1)
        S.started.append({"job": job["job_id"], "source": src, "destination": dest})
        threading.Thread(target=source_thread, args=(job, src, dest, p), daemon=True).start()
        self.send_json(0, job_json(job), 202)

    def games_info(self, body):
        g = S.games.get(body.get("title_id", ""))
        if not g:
            return self.err(404, 2, "unknown title")
        self.send_json(0, dict(g, status=0, size_status=0, size_bytes=1, patch_info_status=0, dlc_info_status=0,
                               dlc_info_truncated=False, system_content_size_status=0, patch_size_status=0))

    def games_list(self, body):
        games = [{"title_id": g["title_id"], "title_name": g.get("title_name", ""), "path": g.get("path", ""),
                  "runtime_path": "/system_ex/app/%s" % g["title_id"], "source_type": g.get("source_type", "folder"),
                  "backport_path": g.get("backport_path", ""), "version": g.get("version", "")} for g in S.games.values()]
        self.send_json(0, {"status": 0, "count": len(games), "games": games})

    def images_list(self, body):
        paths = list(S.images) + [g["path"] for g in S.games.values() if g.get("source_type") == "image" and g.get("path")]
        self.send_json(0, {"status": 0, "count": len(paths), "images": [{"path": p, "mounted": False} for p in paths]})

    def manual_list(self, body):
        self.send_json(0, {"status": 0, "count": len(S.manual), "paths": list(S.manual)})

    def job_status(self, body):
        jid = body.get("job_id")
        if jid is not None:
            job = S.jobs.get(int(jid))
            if not job:
                return self.err(404, 2, "no such job")
        else:
            job = S.job or {"job_id": 0, "operation": "", "state": "idle", "active": False}
        self.send_json(0, job_json(job))

    def job_cancel(self, body):
        job = S.job
        if not job or not job["active"] or not job["cancellable"]:
            return self.err(409, 16, "nothing to cancel")
        S.cancel = True
        job["cancel_requested"] = True
        self.send_json(0, job_json(job))

    def scan(self, body):
        self.send_json(0, {"status": 0, "scan_queued": True, "scan_deferred": False, "scan_deferred_reason": ""})

    def manual_add(self, body):
        self.send_json(0, {"status": 0, "changed": True, "scan_queued": True})

    # ----- test control -----
    def control_get(self, u):
        if u.path == "/control/reset":
            with LOCK:
                S.reset()
            open(LOG, "w").close()
            return self.send_json(0, {"status": 0})
        if u.path == "/control/state":
            with LOCK:
                return self.send_json(0, {"games": S.games, "queue": [q["path"] for q in S.queue], "running": S.running,
                                          "started": S.started, "job": S.job})
        with LOCK:
            for k, v in urllib.parse.parse_qsl(u.query, keep_blank_values=True):
                S.cfg[k] = v
        self.send_json(0, {"status": 0})

    def control_post(self, path, raw):
        if path == "/control/storage":
            with LOCK:
                S.storage = json.loads(raw)
        if path == "/control/queue":  # an entry in the queue that nothing of ours put there: {"path", "title_id", ...}
            with LOCK:
                e = json.loads(raw)
                e.setdefault("title_name", "Game " + e["title_id"])
                e.setdefault("content_id", "")
                e.setdefault("version", "01.000.000")
                e.setdefault("kind", "base")
                e.setdefault("size_bytes", 1)
                e.setdefault("has_icon", False)
                e.setdefault("icon_revision", "r1")
                S.queue.append(e)
                S.total += 1
        if path == "/control/image":  # an image file it lists: {"path"}
            with LOCK:
                S.images.append(json.loads(raw)["path"])
        if path == "/control/manual":  # manual.lst: {"paths": [...]}
            with LOCK:
                S.manual = list(json.loads(raw)["paths"])
        if path == "/control/game":  # a title that is installed already
            with LOCK:
                g = json.loads(raw)
                S.games[g["title_id"]] = g
        self.send_json(0, {"status": 0})


http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
