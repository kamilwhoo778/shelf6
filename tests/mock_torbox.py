#!/usr/bin/env python3
"""Mock TorBox, Real-Debrid, Premiumize and AllDebrid APIs plus a file server with HTTP Range support, for testing on the PC.

    mock_torbox.py [PORT]

API (same shapes as https://api.torbox.app/v1/api): user/me, {torrents,webdl,usenet}/mylist, .../requestdl.
The only accepted API key is "test-key-0000".
Real-Debrid (same shapes as https://api.real-debrid.com/rest/1.0) under /rest/1.0: user, torrents (paged, X-Total-Count),
torrents/info/<id>, downloads, unrestrict/link. Token "rd-test-token". Direct links /rdfile/<issued>/<size>/<name>
expire after RD["ttl"] seconds (403). /control?rd_ttl=N&rd_429=N sets the link lifetime and makes the next N API calls
answer 429; /control/stats gives counts of unrestrict calls per link.
Premiumize (same shapes as https://www.premiumize.me/api) under /api: account/info, folder/list, item/details,
transfer/list, transfer/directdl; its sign-in under /token. Tokens in PM_TOKENS (at first "pm-test-token").
Direct links /pmfile/<size>/<name>.
AllDebrid (same shapes as https://docs.alldebrid.com) under /ad: v4/user, v4.1/magnet/status, v4/magnet/files, v4/user/links,
v4/link/unlock, v4/link/delayed, v4/magnet/upload; its sign-in under v4.1/pin/get and v4/pin/check. Key
"ad-test-key". Every answer is HTTP 200, an error too: {"status":"error","error":{"code","message"}}. Only a call over the limit
is not. /control?ad_user=ok|free|trial says what the account is, =bad|blocked|banned refuses every call with AUTH_BAD_APIKEY,
AUTH_BLOCKED or AUTH_USER_BANNED; /control?ad_busy=N makes the next N calls answer HTTP 429 and 503 in turn;
ad_many=N adds N ready torrents; ad_slow=S makes its lists answer after S seconds; ad_files_down=1 makes v4/magnet/files fail.
Its direct links are /adfile/<when it was given>/<size or "local">/<name>, and answer 403 after ad_ttl seconds. ad_file=NAME: every link
is this file of MOCK_DIR; ad_link=<an error code>|streams|none: what unlocking answers instead of a link; ad_delay=N: a link has to be
prepared first, and is ready when it has been asked for N times (-1: that fails, 0: at once); ad_hiccup=N: the next N of those
questions get AllDebrid's general error. A magnet or hash that is uploaded becomes a torrent that downloads, the same one each time;
ad_upload=<an error code>|none: what an upload says of the magnet instead, inside an answer that is a success.
/control/stats counts the calls ("ad"), and gives the ids in each call for files ("ad_ids"), when each call came ("ad_times") and what was
uploaded ("ad_uploads").

Signing in with a device code (the only way the app accepts a key):
  TorBox:      GET /v1/api/user/auth/device/start, POST /v1/api/user/auth/device/token (JSON body)
  Real-Debrid: GET /oauth/v2/device/code, GET /oauth/v2/device/credentials, POST /oauth/v2/token
  Premiumize:  POST /token (response_type=device_code, then grant_type=device_code)
  AllDebrid:   GET /ad/v4.1/pin/get, POST /ad/v4/pin/check (check and pin)
A sign-in's polls answer "not yet" until /control?<tb|rd|pm|ad>_signin=approved (then the key or the tokens are
handed out), =denied, =expired or =slow_down (AllDebrid knows only expired); /control?<tb|rd|pm|ad>_signin_fail=1 makes asking
for a code fail. /control?ad_signin_evil=1 makes AllDebrid's address a foreign one carrying its secret "check".
/control?tb_signin_evil=1 makes TorBox's "complete" address a foreign one carrying the device code (the app must
not show it). /control?rd_expire=1 invalidates every Real-Debrid access token (the app then refreshes);
/control?rd_deny_refresh=1 makes that refresh refused; /control?rd_unrestrict_down=N makes the next N
unrestrict calls fail with a 503.
/control/stats gives counts of calls per link, of refreshes and the app name TorBox was shown.
Browse's catalogs, /browse/igdb/export.csv and /browse/gfs/export.csv, are filler that starts with "igdb" or "gfs":
  /control?browse_bytes=N sets their size, /control?browse_status=N makes them an error with that status (0 = back to normal)
GitHub (what the update check and the title update read), under /github so that /api stays Premiumize's:
  GET /github/repositories/<id>/releases[?per_page=N]  a JSON array, newest first, like GitHub's: [] without a release,
      else the release RELEASE["tag"] (/control?release=vX.Y.Z sets it, =none clears it), after a pre-release
      (/control?prerelease=vX.Y.Z, =none clears it) and with assets[] (name, size, digest, url, browser_download_url)
  /control?gh_status=403 makes that answer an error with that status (0 = back to normal)
  /control?gh_host=https://example.org says the release's files are there instead (none = here again)
  /control?gh_redirect=http://other.example:1/github makes the release asset addresses redirect to that base instead of
      this mock's own (none = here again); gh_redirect_name=<asset name> limits that to the asset of that name (none = all)
  /control?gh_hops=N makes each release asset address go through N more redirects first (the last one goes on to where
      the first would have: the file, or the gh_redirect address)
  /control?gh_signature=N makes the signature in the file's address N characters long (GitHub's whole address has 910 to 940)
  GET /github/johninnl-mirror/debrid-manager/releases/download/<tag>/<name>   302 to the file of that name, which is
  GET /github/release-asset/<id>/<hash>?sig=<signature>&filename=<name>   the file (with Range)
Title package: /control?title_zip=<file in MOCK_DIR> adds the PPSA98476.zip asset to that release, and
title_digest=sidecar (a PPSA98476.zip.sha256 asset, the default; SHA256SUMS is there too) | none (no checksum asset at all) |
badsidecar (a .sha256 that is not the zip's, with a right SHA256SUMS next to it) | sums (SHA256SUMS only) | badsums
(SHA256SUMS only, with a wrong line for the zip) | sumsother (SHA256SUMS only, with no line for the zip) says how its checksum is given.
Files: /files/<size>[?norange=1][&drop=<bytes>][&rate=<bytes/s>] serve <size> bytes whose byte i is i % 251.
  norange: ignore Range headers;  drop: close each connection after that many bytes (tests resume);
  rate: throttle each connection;  maxconn: answer 429 beyond that many parallel connections.
Packages: the hoster link https://real-debrid.com/d/PKG-<name> gives /rdpkg/<number>/<name>, the file <name> of MOCK_DIR
  (with "slow" in its name at 3 MB/s a connection). /control?rd_new_links=1 makes every one given so far answer 403;
  /control?rd_dead=<name> makes its link unavailable; /control/stats counts the requests for each file ("pkg").
"""
import errno
import json
import mmap
import os
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, quote, unquote, urlparse

KEY = "test-key-0000"
PATTERN = bytes(i % 251 for i in range(251 * 4096))
MIB = 1024 * 1024
ACTIVE = {}
ACTIVE_LOCK = threading.Lock()
TB_REQUESTDL = {}
TOKEN_BYTES = {}
ONCE_200 = set()

# ---------- live search (Knaben, BTDigg, cache probes, search adds) ----------
SH_CACHED = "a" * 40
SH_UNCACHED = "b" * 40
SH_DUP = "c" * 40
SH_BT_ONLY = "d" * 40
KN_HITS = [
    {"hash": SH_CACHED, "title": "[PS5] Test Game One (PPSA00001) (ffpfsc)", "bytes": 60 * MIB, "seeders": 12,
     "date": "2026-08-01", "tracker": "RuTracker.org",
     "details": "https://rutracker.org/forum/viewtopic.php?t=1",
     "magnetUrl": "magnet:?xt=urn:btih:" + SH_CACHED},
    {"hash": SH_DUP, "title": "[PS5] Shared Title (PPSA00002) (ffpkg)", "bytes": 80 * MIB, "seeders": 5,
     "date": "2026-07-15", "tracker": "1337x",
     "details": "https://1337x.to/torrent/2",
     "magnetUrl": "magnet:?xt=urn:btih:" + SH_DUP},
    {"hash": SH_UNCACHED, "title": "[PS5] Test Game Two (CUSA12345) (PKG)", "bytes": 70 * MIB, "seeders": 2,
     "date": "2026-06-01", "tracker": "RuTracker.org",
     "details": "https://rutracker.org/forum/viewtopic.php?t=3",
     "magnetUrl": "magnet:?xt=urn:btih:" + SH_UNCACHED},
]
BT_ROWS_0 = (
    '<div class="one_result"><p class="torrent_name"><a href="/%s/shared-title">Shared Title &amp; PS5 &#39;Edition&#39;</a></p>'
    '<div class="torrent_info"><span class="torrent_size">2 GB</span><span class="torrent_age">3 days</span></div></div>'
    '<div class="one_result"><p class="torrent_name"><a href="/%s/btdig-only">PS4 &amp; PS5 BT Only (ffpfsc)</a></p>'
    '<div class="torrent_info"><span class="torrent_size">512 MB</span><span class="torrent_age">5 days</span></div></div>'
    % (SH_DUP, SH_BT_ONLY))
SEARCH = {
    "calls": [],
    "knaben_status": 0, "btdig_status": 0, "tb_post_status": 0, "pm_status": 0, "rd_status": 0,
    "pm_invalid": 0, "tb_reject_create": 0,
    "late": 0,       # what is added from a search is listed as ready only from this many askings on
    "list_down": 0,  # the next N lists of what is in the cloud fail
    "browse_bytes": 1000, "browse_status": 0,  # the size of Browse's catalogs, and an error in place of them
    "tb_cached": {SH_CACHED: {"size": 61 * MIB, "files": ["PPSA00001-app.ffpfsc"]},
                  SH_DUP: {"size": 81 * MIB, "files": ["game.pkg"]},
                  "f0" * 20: {"size": 3 * MIB, "files": ["Tree Game/PPSA1-app/eboot.bin", "Tree Game/PPSA1-app/sce_sys/param.json",
                                                         "Tree Game/extra/param.json"]}},
    "pm_cached": {SH_CACHED: {"name": "PPSA00001-app.ffpfsc", "size": 61 * MIB},
                  SH_BT_ONLY: {"name": "game.pkg", "size": 512 * MIB}},
    "tb_next": 900, "pm_next": 1, "rd_next": 1,
}


def content(start, length):
    out = bytearray()
    pos = start
    while length > 0:
        off = pos % 251
        take = min(length, len(PATTERN) - off)
        out += PATTERN[off:off + take]
        pos += take
        length -= take
    return bytes(out)


def file_entry(fid, name, size):
    return {"id": fid, "md5": None, "hash": "h%d" % fid, "name": name, "size": size, "zipped": False,
            "s3_path": "x/" + name, "infected": False, "mimetype": "application/octet-stream",
            "short_name": name.split("/")[-1], "absolute_path": "/x/" + name, "opensubtitles_hash": None}


ITEMS = {
    "torrents": [
        {"id": 101, "hash": "abc", "name": "Big Buck Bunny (test)", "size": 60 * MIB + 3 * MIB, "active": False,
         "created_at": "2026-11-20T10:00:00Z", "download_state": "completed", "progress": 1, "download_speed": 0,
         "download_present": True, "download_finished": True, "cached": True,
         "files": [file_entry(0, "Big Buck Bunny (test)/movie.mkv", 60 * MIB),
                   file_entry(1, "Big Buck Bunny (test)/extras/poster.jpg", 3 * MIB)]},
        {"id": 102, "hash": "def", "name": "Still downloading", "size": 10 * MIB, "active": True,
         "created_at": "2026-11-21T10:00:00Z", "download_state": "downloading", "progress": 0.42,
         "download_present": False, "download_finished": False, "files": []},
        {"id": 103, "hash": "ghi", "name": "Stalled CDN rotate", "size": 20 * MIB, "active": False,
         "created_at": "2026-11-22T10:00:00Z", "download_state": "completed", "progress": 1, "download_speed": 0,
         "download_present": True, "download_finished": True, "cached": True,
         "files": [file_entry(0, "stalled-cdn.bin", 20 * MIB)]},
        {"id": 104, "hash": "jkl", "name": "HTTP 400 rotate", "size": 24 * MIB, "active": False,
         "created_at": "2026-11-23T10:00:00Z", "download_state": "completed", "progress": 1, "download_speed": 0,
         "download_present": True, "download_finished": True, "cached": True,
         "files": [file_entry(0, "http400-rotate.bin", 24 * MIB)]},
    ],
    "webdl": [
        {"id": 201, "name": "flaky-server.bin", "size": 40 * MIB, "created_at": "2026-11-22T10:00:00Z",
         "download_state": "completed", "progress": 1, "download_present": True, "download_finished": True,
         "files": [file_entry(5, "flaky-server.bin", 40 * MIB)]},
    ],
    "usenet": [],
}


RD_TOKEN = "rd-test-token"
RD = {"ttl": 600, "429": 0, "unrestrict": {}, "pkg": {}, "pkg_issued": 0, "pkg_from": 0, "dead": set()}
RDL = "https://real-debrid.com/d/"
# hoster link -> (file name, size, chunks, extra query for the direct link)
RD_LINKS = {
    RDL + "EPISODE1": ("e01.mkv", 20 * MIB, 4, ""),
    RDL + "SUBS1": ("e01.srt", 3 * MIB, 0, ""),
    RDL + "PACKED": ("Packed.rar", 5 * MIB, 0, ""),
    RDL + "SLOW": ("slow-rd.bin", 40 * MIB, 0, "?rate=1000000"),
    RDL + "HIST": ("history.iso", 9 * MIB, 0, ""),
}


def rd_torrent(i, name, status, files, links, progress=100):
    sel = sum(f["bytes"] for f in files if f["selected"])
    return {"id": "RDT%d" % i, "filename": name, "original_filename": name, "hash": "h%d" % i, "bytes": sel,
            "original_bytes": sum(f["bytes"] for f in files), "host": "real-debrid.com", "split": 2000,
            "progress": progress, "status": status, "added": "2026-11-2%dT10:00:00.000Z" % i, "files": files,
            "links": links, "ended": "2026-11-2%dT11:00:00.000Z" % i}


RD_TORRENTS = [
    rd_torrent(1, "Show S01", "downloaded", [
        {"id": 1, "path": "/Show S01/e01.mkv", "bytes": 20 * MIB, "selected": 1},
        {"id": 2, "path": "/Show S01/sample.txt", "bytes": 1000, "selected": 0},
        {"id": 3, "path": "/Show S01/Subs/e01.srt", "bytes": 3 * MIB, "selected": 1}],
        [RDL + "EPISODE1", RDL + "SUBS1"]),
    rd_torrent(2, "Packed", "downloaded", [
        {"id": 1, "path": "/a.bin", "bytes": MIB, "selected": 1},
        {"id": 2, "path": "/b.bin", "bytes": MIB, "selected": 1},
        {"id": 3, "path": "/c.bin", "bytes": MIB, "selected": 1}], [RDL + "PACKED"]),
    rd_torrent(3, "Still downloading", "downloading", [
        {"id": 1, "path": "/x.mkv", "bytes": 5 * MIB, "selected": 1}], [], 40),
    rd_torrent(4, "Slow one", "downloaded", [{"id": 1, "path": "/slow-rd.bin", "bytes": 40 * MIB, "selected": 1}],
               [RDL + "SLOW"]),
    rd_torrent(5, "Fifth", "downloaded", [{"id": 1, "path": "/five.bin", "bytes": MIB, "selected": 1}], [RDL + "FIVE"]),
]
RD_HISTORY = [{"id": "D1", "filename": "history.iso", "mimeType": "application/octet-stream", "filesize": 9 * MIB,
               "link": RDL + "HIST", "host": "real-debrid.com", "chunks": 16, "download": "https://expired.example/x",
               "generated": "2026-11-20T10:00:00.000Z"}]


RD_TOKEN = "rd-test-token"
RD["access"] = {RD_TOKEN}
RD["refresh"] = 0
RD_OAUTH = {"issued": 0}

# What the polls of each sign-in answer until /control changes it, and whether asking for a code fails.
SIGN = {"tb": "pending", "rd": "pending", "pm": "pending", "ad": "pending"}
SIGN_FAIL = {"tb": 0, "rd": 0, "pm": 0, "ad": 0}
SIGN_EXTRA = {"tb_evil": 0, "app": ""}
# What each service says when it is asked who the user is: 200, 401, 403 or "slow" (TorBox: after 4 s); renewing too busy (HTTP 503)
ACCOUNT = {"tb": "200", "rd": "200", "pm": "200", "rd_busy": 0, "rd_dud": 0}  # rd_dud: the tokens it gives are refused
TB_DEVICE = "tb-device-secret-1"
RD_DEVICE = "rd-device-secret-1"
RD_CLIENT = ("rd-client-1", "rd-secret-1")
PM_CLIENT = "pm-client-1"
PM_DEVICE = "pm-device-secret-1"

PM_TOKENS = {"pm-test-token"}
LOCAL = {"rate": 0, "host": "", "dead": "", "short": "", "missing": "", "crawl": 0, "servers": [], "total": 0, "most": 0, "open": 0, "refused": 0, "next": 0.0, "refuse": [0, 0, ""], "zero": 0, "asked": 0}
LOCAL_LOCK = threading.Lock()
LOCAL_LOG = []  # one [name, server asked, connection, first byte, last byte, begin, end] for each request of a file of $MOCK_DIR
LOCAL.update({"tb": "", "pm": ""})  # /control?tb_file=NAME, pm_file=NAME: every TorBox / Premiumize file is this one of $MOCK_DIR
PM = {"directdl": {}}
PML = "https://1fichier.com/?PM"
# hoster link -> [(path, size)] of what Premiumize would download for it
PM_HLINKS = {
    PML + "OVIE": [("Movie Pack/movie.mkv", 20 * MIB), ("Movie Pack/Extras/trailer.mp4", 4 * MIB)],
    PML + "AME": [("game.pkg", 16 * MIB)],
}
# file id -> (name, size)
PM_FILES = {"f1": ("movie.mkv", 20 * MIB), "f2": ("game.pkg", 16 * MIB), "f3": ("trailer.mp4", 4 * MIB)}
# folder id -> [("folder" or "file", id, name)]
PM_FOLDERS = {
    "": [("folder", "fpack", "Movie Pack"), ("file", "f1", "movie.mkv"), ("file", "f2", "game.pkg")],
    "fpack": [("file", "f3", "trailer.mp4")],
}
PM_FOLDERS["root"] = PM_FOLDERS[""]
PM_TRANSFERS = [
    {"id": "t1", "name": "Movie Pack", "status": "finished", "progress": 1.0, "message": "", "folder_id": "fpack",
     "file_id": None, "created_at": 1764000000},
    {"id": "t2", "name": "movie.mkv", "status": "finished", "progress": 1.0, "message": "", "folder_id": "root",
     "file_id": "f1", "created_at": 1764100000},
    {"id": "t3", "name": "Busy", "status": "running", "progress": 0.42, "message": "Downloading from server",
     "folder_id": None, "file_id": None, "created_at": 1764200000},
    {"id": "t4", "name": "Broken", "status": "error", "progress": 0.0, "message": "Host error", "folder_id": None,
     "file_id": None, "created_at": 1764300000},
]
AD_KEY, AD_PIN, AD_CHECK = "ad-test-key", "ADPN", "ad-check-secret-1"
AD = {"user": "ok", "busy": 0, "evil": 0, "many": 0, "slow": 0.0, "files_down": 0, "calls": {}, "ids": [], "times": [],
      "ttl": 600.0, "file": "", "link": "", "delay": 0, "hiccup": 0, "waiting": {}, "ready": set(), "unlock": {},  # waiting: id -> [link, times asked]
      "upload": "", "uploads": [], "added": {}}  # added: hash -> the torrent
ADL = "https://alldebrid.com/f/"


def ad_deep(levels):  # a file under that many folders
    node = {"n": "deep.bin", "s": 1, "l": ADL + "DEEP%d" % levels}
    for i in range(levels, 0, -1):
        node = {"n": "d%d" % i, "e": [node]}
    return node


# the last part of a link -> (file name, size, extra query for the direct link)
AD_LINKS = {"README": ("readme.txt", 1000, ""), "COVER": ("cover.jpg", 3 * MIB, ""), "GAME": ("game.pkg", 16 * MIB, ""),
            "ESCAPE": ("escape.bin", 3 * MIB, ""), "OUTSIDE": ("../../outside.bin", MIB, ""), "SLOW": ("slow-ad.bin", 24 * MIB, "?rate=1000000")}
# (id, name, size, status, statusCode, downloaded or None, uploadDate, completionDate, the tree of files or None: left out of the answer)
AD_MAGNETS = [
    (4001, "Pack", 5 * MIB, "Ready", 4, None, 1764000000, 1764000100, [
        {"n": "Pack", "e": [{"n": "readme.txt", "s": 1000, "l": ADL + "README"},
                            {"n": "Extras", "e": [{"n": "art", "e": [{"n": "cover.jpg", "s": 3 * MIB, "l": ADL + "COVER"}]}]}]}]),
    (4002, "Game One", 16 * MIB, "Ready", 4, 16 * MIB, 1764000000, 1764400000, [{"n": "game.pkg", "s": 16 * MIB, "l": ADL + "GAME"}]),
    (4003, "Busy", 1000000, "Downloading", 1, 430000, 1764300000, 0, None),
    (4004, "Broken", 2000000, "Download took more than 72h", 10, None, 1764200000, 0, None),
    (4005, "No files yet", 3 * MIB, "Ready", 4, 3 * MIB, 1764100000, 1764100100, None),
    (4006, "Odd names", 9, "Ready", 4, 9, 1763000000, 1763000100, [
        {"n": "..", "e": [{"n": "..", "e": [{"n": "escape.bin", "s": 3 * MIB, "l": ADL + "ESCAPE"}]}]},
        {"n": "a/b.txt", "s": 1, "l": ADL + "SLASH"}, {"n": "tab\there \"q\"", "s": 1, "l": ADL + "TAB"},
        ad_deep(31), ad_deep(32), ad_deep(60)]),
]
AD_SAVED = [
    {"link": "https://1fichier.com/?ADSAVED1", "filename": "older.zip", "size": 2 * MIB, "date": 1763900000, "host": "1fichier"},
    {"link": "https://example.com/d/some%20file+1.rar?x=1#y", "filename": "", "size": 3 * MIB, "date": 1764500000, "host": "example"},
]
AD_REFUSALS = {"bad": ("AUTH_BAD_APIKEY", "The auth apikey is invalid"),
               "blocked": ("AUTH_BLOCKED", "This apikey is geo-blocked or ip-blocked"),
               "banned": ("AUTH_USER_BANNED", "This account is banned")}
RELEASE = {"tag": "v9.9.9", "prerelease": "", "status": 0, "host": "", "redirect": "", "redirect_name": "", "hops": 0, "signature": 800}
GITHUB_PROJECT = "1519388643"
GITHUB_HITS = {"redirect": 0, "file": 0}  # the redirects followed and the files served, for the tests
# The release's title package: /control?title_zip=<file in MOCK_DIR>&title_digest=sidecar|none|badsidecar|sums|badsums|sumsother
TITLE = {"zip": "", "digest": "sidecar"}




def late(rows, pending):
    """The rows as they are listed now: one that was added a moment ago is not ready the first SEARCH["late"] times."""
    out = []
    for row in rows:
        left = LATE.get(row["id"], 0)
        if left > 0:
            LATE[row["id"]] = left - 1
            row = dict(row, **pending)
        out.append(row)
    return out


LATE = {}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        if "-v" in sys.argv:
            super().log_message(fmt, *args)

    def send_response_only_status(self, code, html):
        body = html.encode()
        self.send_response(code)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def send_json(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def fail(self, code, error, detail):
        self.send_json(code, {"success": False, "error": error, "detail": detail, "data": None})

    def rd_fail(self, code, error, error_code):
        self.send_json(code, {"error": error, "error_code": error_code})

    def rd_api(self, method, path, q, form):
        if RD["429"] > 0:
            RD["429"] -= 1
            return self.rd_fail(429, "too_many_requests", 34)
        auth = self.headers.get("Authorization", "")
        if not auth.startswith("Bearer ") or auth[7:] not in RD["access"]:
            return self.rd_fail(401, "bad_token", 8)
        if method == "GET" and path == "user":
            if ACCOUNT["rd"] == "403":
                return self.rd_fail(403, "permission_denied", 9)
            return self.send_json(200, {"id": 7, "username": "rdtester", "email": "rd@example.com", "points": 10,
                                        "locale": "en", "avatar": "", "type": "premium", "premium": 86400 * 30,
                                        "expiration": "2027-02-01T00:00:00.000Z"})
        if method == "GET" and path in ("torrents", "downloads"):
            items = RD_TORRENTS if path == "torrents" else RD_HISTORY
            limit = int(q.get("limit", 100))
            page = int(q.get("page", 1))
            chunk = items[(page - 1) * limit: page * limit]
            if path == "torrents":
                chunk = [{k: v for k, v in t.items() if k not in ("files", "original_filename", "original_bytes")}
                         for t in chunk]
            body = json.dumps(chunk).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("X-Total-Count", str(len(items)))
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        m = re.match(r"^torrents/info/(\w+)$", path)
        if method == "GET" and m:
            t = next((t for t in RD_TORRENTS if t["id"] == m.group(1)), None)
            return self.send_json(200, t) if t else self.rd_fail(404, "unknown_ressource", 7)
        if method == "POST" and path == "unrestrict/link":
            link = form.get("link", "")
            RD["unrestrict"][link] = RD["unrestrict"].get(link, 0) + 1
            if RD.get("unrestrict_down", 0) > 0: # the service is unreachable for now: not the link's fault
                RD["unrestrict_down"] -= 1
                return self.rd_fail(503, "service_unavailable", 25)
            if link.startswith("https://unsupported.example/"):
                return self.rd_fail(503, "hoster_unsupported", 16)
            if link.startswith(RDL + "PKG-"):
                name = link[len(RDL + "PKG-"):]
                path = os.path.join(os.environ["MOCK_DIR"], os.path.basename(name))
                if name in RD["dead"] or not os.path.exists(path):
                    return self.rd_fail(503, "unavailable_file", 24)
                RD["pkg_issued"] += 1
                return self.send_json(200, {"id": "U2", "filename": name, "filesize": os.path.getsize(path), "link": link,
                                            "host": "example.com", "chunks": 0, "download": "http://%s/rdpkg/%d/%s" % (
                                                self.headers.get("Host"), RD["pkg_issued"], quote(name))})
            if link not in RD_LINKS:
                return self.rd_fail(503, "unavailable_file", 24)
            name, size, chunks, extra = RD_LINKS[link]
            host = "http://%s" % self.headers.get("Host")
            return self.send_json(200, {"id": "U1", "filename": name, "mimeType": "application/octet-stream",
                                        "filesize": size, "link": link, "host": "example.com", "chunks": chunks,
                                        "crc": 1, "download": "%s/rdfile/%d/%d/%s%s" % (host, int(time.time()), size,
                                                                                          name, extra),
                                        "streamable": 0})
        if method == "POST" and path == "torrents/addMagnet":
            magnet = form.get("magnet", "")
            SEARCH["calls"].append({"src": "rd_add", "magnet": magnet})
            if SEARCH["rd_status"]:
                return self.rd_fail(SEARCH["rd_status"], "error", 0)
            rid = "rd%d" % SEARCH["rd_next"]
            SEARCH["rd_next"] += 1
            SEARCH["rd_last"] = rid
            RD_TORRENTS.insert(0, {"id": rid, "filename": "search magnet", "hash": "", "bytes": 0, "host": "",
                                   "split": 0, "progress": 0, "status": "waiting_files_selection",
                                   "added": "2026-12-26T00:00:00Z", "links": [], "files": []})
            return self.send_json(201, {"id": rid, "uri": magnet})
        m = re.match(r"^torrents/selectFiles/(\w+)$", path)
        if method == "POST" and m:
            SEARCH["calls"].append({"src": "rd_select", "id": m.group(1),
                                    "files": form.get("files", form.get("files[]", ""))})
            for t in RD_TORRENTS:
                if t["id"] == m.group(1):
                    t["status"] = "downloaded"
            return self.send_json(204, {})
        return self.rd_fail(404, "unknown_method", 3)

    def pm_ok(self, obj):
        self.send_json(200, dict({"status": "success"}, **obj))

    def pm_fail(self, code, message, http=200):
        self.send_json(http, {"status": "error", "code": code, "message": message})

    # The body of a POST: {value by field}, and the same as lists. A JSON body gives the JSON object.
    def read_body(self):
        n = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(n).decode()
        ctype = self.headers.get("Content-Type", "")
        if "json" in ctype:
            return json.loads(raw or "{}"), {}
        if "multipart/form-data" in ctype:
            m = re.search(r'boundary=([^;]+)', ctype)
            boundary = m.group(1).strip().strip('"') if m else ""
            parsed = {}
            for part in raw.split("--" + boundary):
                if "Content-Disposition" not in part:
                    continue
                head, _, val = part.partition("\r\n\r\n")
                nm = re.search(r'name="([^"]+)"', head)
                if nm:
                    parsed[nm.group(1)] = val[:-2] if val.endswith("\r\n") else val
            self.form_all = {k: [v] for k, v in parsed.items()}
            return parsed, self.form_all
        parsed = parse_qs(raw)
        self.form_all = parsed
        return {k: v[0] for k, v in parsed.items()}, parsed

    # ---------- signing in with a device code ----------
    # TorBox: the code to show, then (POST, JSON) the key once SIGN["tb"] is "approved".
    def tb_signin_get(self, ep, q):
        if ep != "user/auth/device/start":
            return self.fail(404, "ENDPOINT_NOT_FOUND", "Endpoint not found.")
        SIGN_EXTRA["app"] = q.get("app", "")
        if SIGN_FAIL["tb"]:
            return self.fail(500, "SERVER_ERROR", "Something went wrong.")
        app = q.get("app", "")
        code = "123456"
        complete = "https://torbox.app/oauth/device?app=%s&code=%s" % (app, code)
        if SIGN_EXTRA["tb_evil"]: # a foreign page that carries the device code: the app must not show it
            complete = "https://evil.example/link?c=%s" % TB_DEVICE
        return self.send_json(200, {
            "success": True, "error": None, "detail": "Successfully created your device code authorization.",
            "data": {"device_code": TB_DEVICE, "code": code, "interval": 5, "expires_in": 600,
                     "verification_url": "https://torbox.app/oauth/device?app=%s" % app,
                     "verification_url_complete": complete, "friendly_verification_url": "https://tor.box/link"}})

    def tb_signin_token(self, body):
        if body.get("device_code") != TB_DEVICE:
            return self.fail(404, "ITEM_NOT_FOUND", "The item you queried cannot be found.")
        state = SIGN["tb"]
        if state == "approved":
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": KEY})
        if state == "expired":
            return self.fail(404, "ITEM_NOT_FOUND", "The item you queried cannot be found.")
        if state == "denied":
            return self.fail(400, "ACCESS_DENIED", "The user denied the request.")
        if state == "slow_down":
            return self.fail(429, "RATE_LIMIT", "Slow down.")
        return self.fail(400, "DEVICE_CODE_NOT_USED", "The user has not authorized this device code yet. Keep polling.")

    # Real-Debrid: the codes; the user's own OAuth client once approved; then a token (or a new one for a refresh).
    def rd_signin(self, method, path, form):
        if path == "device/code":
            if SIGN_FAIL["rd"]:
                return self.rd_fail(503, "service_unavailable", 25)
            return self.send_json(200, {
                "device_code": RD_DEVICE, "user_code": "AB12C", "interval": 5, "expires_in": 900,
                "verification_url": "https://real-debrid.com/device",
                "direct_verification_url": "https://real-debrid.com/authorize?client_id=X&device_id=%s" % RD_DEVICE})
        if path == "device/credentials":
            if form.get("code") != RD_DEVICE:
                return self.rd_fail(404, "unknown_ressource", 7)
            if SIGN["rd"] != "approved": # seen on the service while the code waits
                return self.send_json(403, {"error": None, "error_code": None})
            return self.send_json(200, {"client_id": RD_CLIENT[0], "client_secret": RD_CLIENT[1]})
        if path == "token":
            if form.get("client_id") != RD_CLIENT[0] or form.get("client_secret") != RD_CLIENT[1]:
                return self.rd_fail(403, "bad_client", 12)
            if form.get("code") == RD_DEVICE: # the sign-in itself
                if SIGN["rd"] != "approved":
                    return self.rd_fail(400, "bad_token", 8)
            else: # a refresh: with the last refresh token issued
                if form.get("code") != "rd-refresh-%d" % RD_OAUTH["issued"]: # the last one issued
                    return self.rd_fail(400, "bad_token", 8)
                if ACCOUNT["rd_busy"]:
                    return self.rd_fail(503, "service_unavailable", 25)
                RD["refresh"] += 1
                if RD.get("deny_refresh"):
                    return self.rd_fail(400, "bad_token", 8)
            RD_OAUTH["issued"] += 1
            if not ACCOUNT["rd_dud"]:
                RD["access"].add("rd-access-%d" % RD_OAUTH["issued"])
            return self.send_json(200, {"access_token": "rd-access-%d" % RD_OAUTH["issued"],
                                        "refresh_token": "rd-refresh-%d" % RD_OAUTH["issued"],
                                        "expires_in": 3600, "token_type": "Bearer"})
        return self.rd_fail(404, "unknown_method", 3)

    # Premiumize: the codes, then the access token once approved. The client ID must be the build's.
    def pm_signin(self, form):
        if form.get("response_type") == "device_code":
            if SIGN_FAIL["pm"] or form.get("client_id") != PM_CLIENT:
                return self.send_json(400, {"error": "invalid_client", "error_description": "Wrong client"})
            return self.send_json(200, {"verification_uri": "https://www.premiumize.me/device", "user_code": "PMAB-1234",
                                        "device_code": PM_DEVICE, "expires_in": 600, "interval": 5})
        if form.get("grant_type") == "device_code":
            if form.get("code") != PM_DEVICE or form.get("client_id") != PM_CLIENT:
                return self.send_json(400, {"error": "invalid_grant"})
            state = SIGN["pm"]
            if state == "approved":
                PM_TOKENS.add("pm-test-token")
                return self.send_json(200, {"access_token": "pm-test-token", "token_type": "Bearer", "expires_in": 3600,
                                            "scope": "full"})
            if state in ("denied", "expired"):
                return self.send_json(400, {"error": "access_denied" if state == "denied" else "invalid_grant"})
            if state == "slow_down":
                return self.send_json(400, {"error": "slow_down"})
            return self.send_json(400, {"error": "authorization_pending"})
        return self.send_json(400, {"error": "unsupported_grant_type"})

    # ---------- Premiumize's API ----------
    def pm_api(self, method, path, q, form):
        auth = self.headers.get("Authorization", "")
        if not auth.startswith("Bearer ") or auth[7:] not in PM_TOKENS:
            return self.pm_fail("authentication_failed", "You are not logged in.", 401)
        host = "http://%s" % self.headers.get("Host")
        if path == "/api/account/info" and ACCOUNT["pm"] == "403":
            return self.pm_fail("permission_denied", "This account is locked.", 403)
        if path == "/api/account/info" and ACCOUNT["pm"] == "401":
            return self.pm_fail("authentication_failed", "Not logged in.") # with HTTP 200, as the service does
        if path == "/api/account/info":
            return self.pm_ok({"customer_id": "1234567", "premium_until": 1893456000, "limit_used": 0.42,
                               "booster_points": 0})
        if path == "/api/folder/list":
            fid = q.get("id", "")
            if fid not in PM_FOLDERS:
                return self.pm_fail("not_found", "Folder not found.")
            content = []
            for kind, i, name in PM_FOLDERS[fid]:
                entry = {"id": i, "name": name, "type": kind, "created_at": 1764000000}
                if kind == "file":
                    entry.update({"size": PM_FILES[i][1], "mime_type": "video/x-matroska",
                                   "link": "%s/pmfile/%d/%s" % (host, PM_FILES[i][1], name)})
                content.append(entry)
            root = fid in ("", "root")
            out = {"name": "My Files" if root else "Movie Pack", "parent_id": None, "folder_id": fid}
            if q.get("includebreadcrumbs") == "true":
                out["breadcrumbs"] = [{"id": "root", "name": "My Files"}] + (
                    [] if root else [{"id": "fpack", "name": "Movie Pack"}])
            out["content"] = content
            return self.pm_ok(out)
        if path == "/api/item/details":
            i = q.get("id", "")
            if i not in PM_FILES:
                return self.pm_fail("not_found", "File not found.")
            name, size = PM_FILES[i]
            if LOCAL["pm"]:
                return self.pm_ok({"id": i, "name": LOCAL["pm"], "size": os.path.getsize(os.path.join(os.environ["MOCK_DIR"], LOCAL["pm"])),
                                   "created_at": 1764000000, "folder_id": "root", "mime_type": "application/octet-stream",
                                   "link": "%s/local/%s" % (host, LOCAL["pm"])})
            return self.pm_ok({"id": i, "name": name, "size": size, "created_at": 1764000000, "folder_id": "root",
                               "mime_type": "video/x-matroska", "link": "%s/pmfile/%d/%s" % (host, PM_FILES[i][1], name)})
        if path == "/api/transfer/list":
            if SEARCH["list_down"] > 0:
                SEARCH["list_down"] -= 1
                return self.pm_fail("internal_error", "Try again.", 503)
            return self.pm_ok({"transfers": late(PM_TRANSFERS, {"status": "running", "progress": 0.5, "folder_id": None, "file_id": None})})
        if path == "/api/transfer/directdl":
            src = form.get("src", "")
            PM["directdl"][src] = PM["directdl"].get(src, 0) + 1
            if src.startswith("https://unsupported.example/"):
                return self.pm_fail("service_unsupported", "This host is not supported.")
            if src not in PM_HLINKS:
                return self.pm_fail("service_down", "The host is down.")
            return self.pm_ok({"content": [{"path": p, "size": sz, "link": "%s/pmfile/%d/%s" % (host, sz, p.split("/")[-1])}
                                          for p, sz in PM_HLINKS[src]]})
        if path == "/api/cache/check":
            items = list(getattr(self, "form_all", {}).get("items[]", []))
            SEARCH["calls"].append({"src": "pm_check", "items": items})
            if SEARCH["pm_status"]:
                return self.pm_fail("rate_limit_reached", "Too many requests.", SEARCH["pm_status"])
            resp, fn, fs = [], [], []
            for h in items:
                hit = SEARCH["pm_cached"].get(h.lower())
                resp.append(bool(hit))
                fn.append(hit["name"] if hit else None)
                fs.append(hit["size"] if hit else None)
            if SEARCH["pm_invalid"]:
                resp = resp[:-1]
            return self.pm_ok({"response": resp, "filename": fn, "filesize": fs})
        if path == "/api/transfer/create":
            src = form.get("src", "")
            SEARCH["calls"].append({"kind": "pm_create", "src": src})
            if SEARCH.get("pm_create_status"):
                return self.pm_fail("rate_limit_reached", "No.", SEARCH["pm_create_status"])
            tid = "p%d" % SEARCH["pm_next"]
            SEARCH["pm_next"] += 1
            fid = tid + "f"
            if "f0" * 20 in src or "f1" * 20 in src:  # a folder: with files only deeper down, or with none that can be installed
                deep = "f0" * 20 in src
                PM_FILES[tid + "a"] = ("eboot.bin", MIB)
                PM_FILES[tid + "b"] = ("param.json", 1000)
                PM_FOLDERS[tid + "d"] = [("folder", tid + "e", "PPSA1-app")] if deep else [("file", tid + "b", "param.json")]
                PM_FOLDERS[tid + "e"] = [("file", tid + "a", "eboot.bin"), ("folder", tid + "g", "sce_sys")]
                PM_FOLDERS[tid + "g"] = [("file", tid + "b", "param.json")]
                PM_TRANSFERS.append({"id": tid, "name": "search folder", "status": "finished", "progress": 1,
                                     "message": "", "folder_id": tid + "d", "file_id": None, "created_at": 1764000000})
                SEARCH["pm_last"] = tid
                LATE[tid] = SEARCH["late"]
                return self.pm_ok({"id": tid, "name": "search folder", "type": "torrent"})
            PM_FILES[fid] = ("game.pkg", 10 * MIB)
            PM_TRANSFERS.append({"id": tid, "name": "search transfer", "status": "finished", "progress": 1,
                                 "message": "", "folder_id": "", "file_id": fid, "created_at": 1764000000})
            SEARCH["pm_last"] = tid
            return self.pm_ok({"id": tid, "name": "search transfer", "type": "torrent"})
        return self.pm_fail("not_found", "Unknown endpoint.", 404)

    # ---------- AllDebrid's API ----------
    def ad_ok(self, data):
        self.send_json(200, {"status": "success", "data": data})

    def ad_fail(self, code, message):
        self.send_json(200, {"status": "error", "error": {"code": code, "message": message}})

    def ad_api(self, method, path, form, raw):
        AD["calls"][path] = AD["calls"].get(path, 0) + 1
        AD["times"].append(time.time())
        if AD["busy"] > 0:  # over the limit: a page of the server in front of the API, not JSON
            AD["busy"] -= 1
            self.send_response(503 if AD["busy"] % 2 == 0 else 429)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", "11")
            self.end_headers()
            return self.wfile.write(b"<p>busy</p>")
        if (method, path) == ("GET", "v4.1/pin/get"):
            if SIGN_FAIL["ad"]:
                return self.ad_fail("MAINTENANCE", "Alldebrid is under maintenance, please retry later")
            url = "https://evil.example/pin/?check=" + AD_CHECK if AD["evil"] else "https://alldebrid.com/pin/?pin=" + AD_PIN
            return self.ad_ok({"pin": AD_PIN, "check": AD_CHECK, "expires_in": 600, "user_url": url,
                               "base_url": "https://alldebrid.com/pin/"})
        if (method, path) == ("POST", "v4/pin/check"):
            if form.get("check") != AD_CHECK or form.get("pin") != AD_PIN:
                return self.ad_fail("PIN_INVALID", "The pin is invalid")
            if SIGN["ad"] == "expired":
                return self.ad_fail("PIN_EXPIRED", "The pin is expired")
            if SIGN["ad"] == "approved":
                return self.ad_ok({"apikey": AD_KEY, "activated": True, "expires_in": 590})
            return self.ad_ok({"activated": False, "expires_in": 590})
        auth = self.headers.get("Authorization", "")
        if not auth.startswith("Bearer ") or not auth[7:]:
            return self.ad_fail("AUTH_MISSING_APIKEY", "The auth apikey was not sent")
        refusal = AD_REFUSALS.get(AD["user"]) or (auth[7:] != AD_KEY and AD_REFUSALS["bad"])
        if refusal:
            return self.ad_fail(*refusal)
        if (method, path) == ("GET", "v4/user"):
            paid, trial = AD["user"] == "ok", AD["user"] == "trial"
            return self.ad_ok({"user": {
                "username": "adtester", "email": "ad@example.com", "isPremium": paid or trial, "isSubscribed": paid, "isTrial": trial,
                "premiumUntil": 1893456000 if paid or trial else 0, "lang": "en", "preferedDomain": "com", "fidelityPoints": 1000,
                "limitedHostersQuotas": {}, "notifications": []}})
        if (method, path) == ("POST", "v4.1/magnet/status"):
            time.sleep(AD["slow"])
            out = []
            for i, name, size, word, code, down, up, done, tree in self.ad_magnets():
                row = {"id": i, "filename": name, "size": size, "status": word, "statusCode": code, "uploadDate": up, "completionDate": done}
                if down is not None:  # not every entry has it
                    row.update({"downloaded": down, "uploaded": down, "seeders": 3, "downloadSpeed": 0, "uploadSpeed": 0})
                out.append(row)
            return self.ad_ok({"magnets": out})
        if (method, path) == ("POST", "v4/magnet/files"):
            ids = raw.get("id[]", [])
            AD["ids"].append(len(ids))
            if AD["files_down"]:
                return self.ad_fail("GENERIC", "An orror occured")
            trees = {str(m[0]): m[8] for m in self.ad_magnets()}
            out = [{"id": i, "files": trees[i]} for i in ids if trees.get(i)]  # what it has no files for is left out without a word
            if not out and ids and not any(i in trees for i in ids):
                return self.ad_ok({"magnets": [{"id": i, "error": {"code": "MAGNET_INVALID_ID", "message": "This magnet ID does not exists or is invalid"}} for i in ids]})
            return self.ad_ok({"magnets": out})
        if (method, path) == ("GET", "v4/user/links"):
            time.sleep(AD["slow"])
            return self.ad_ok({"links": AD_SAVED})
        if (method, path) == ("POST", "v4/magnet/upload"):
            AD["uploads"] += raw.get("magnets[]", [])
            if not raw.get("magnets[]"):
                return self.ad_fail("MAGNET_NO_URI", "No magnet sent")
            return self.ad_ok({"magnets": [self.ad_add(m) for m in raw["magnets[]"]]})
        if (method, path) == ("POST", "v4/link/unlock"):
            return self.ad_unlock(form.get("link", ""))
        if (method, path) == ("POST", "v4/link/delayed"):
            wait = AD["waiting"].get(form.get("id"))
            if not wait:
                return self.ad_fail("DELAYED_INVALID_ID", "This delayed link id is invalid")
            if AD["hiccup"] > 0:
                AD["hiccup"] -= 1
                return self.ad_fail("GENERIC", "An error occurred")
            wait[1] += 1
            if AD["delay"] < 0:
                return self.ad_ok({"status": 3, "time_left": 0})
            if wait[1] < AD["delay"]:
                return self.ad_ok({"status": 1, "time_left": 60})
            AD["ready"].add(wait[0])
            return self.ad_ok({"status": 2, "time_left": 0, "link": self.ad_direct(wait[0])[2]})
        return self.ad_fail("404", "Endpoint doesn't exist")

    def ad_direct(self, link):  # its name, its size and a direct link
        name, size, extra = AD_LINKS[link[len(ADL):]]
        place = "%d" % size
        if AD["file"]:
            name, extra, place = AD["file"], "", "local"
            size = os.path.getsize(os.path.join(os.environ["MOCK_DIR"], name))
        return name, size, "http://%s/adfile/%.3f/%s/%s%s" % (self.headers.get("Host"), time.time(), place, quote(name.split("/")[-1]), extra)

    def ad_unlock(self, link):
        AD["unlock"][link] = AD["unlock"].get(link, 0) + 1
        if AD["link"] not in ("", "streams"):
            return self.ad_fail(AD["link"], "Message of " + AD["link"])
        if not link.startswith(ADL) or link[len(ADL):] not in AD_LINKS:
            return self.ad_fail("LINK_HOST_NOT_SUPPORTED", "This host or link is not supported")
        name, size, direct = self.ad_direct(link)
        out = {"link": direct, "host": "alldebrid", "filename": name, "streaming": [], "paws": False, "filesize": size, "id": "ad1", "hostDomain": "alldebrid.com"}
        if AD["link"] == "streams":
            out.update({"link": "", "streams": [{"id": "137+140", "ext": "mp4", "quality": 1080, "filesize": size, "name": "", "link": ""},
                                                {"id": "22", "ext": "mp4", "quality": 720, "filesize": size, "name": "", "link": ""}]})
        elif AD["delay"] and link not in AD["ready"]:
            wid = 7000 + len(AD["waiting"])
            AD["waiting"][str(wid)] = [link, 0]
            out.update({"link": "", "delayed": wid})
        return self.ad_ok(out)

    def ad_add(self, magnet):
        m = re.match(r"(?:magnet:\?(?:.*&)?xt=urn:btih:)?([0-9A-Fa-f]{40}|[A-Za-z2-7]{32})(?:&|$)", magnet)
        code = AD["upload"] or ("" if m else "MAGNET_INVALID_URI")
        if code:
            return {"magnet": magnet, "error": {"code": code, "message": "Message of " + code}}
        name = parse_qs(magnet.partition("?")[2]).get("dn", ["noname"])[0]
        row = AD["added"].setdefault(m.group(1).lower(), (8001 + len(AD["added"]), name, 7 * MIB, "Downloading", 1, 0, int(time.time()), 0, None))
        return {"magnet": magnet, "hash": m.group(1).lower(), "name": row[1], "size": row[2], "ready": False, "id": row[0]}

    def ad_magnets(self):
        return AD_MAGNETS + list(AD["added"].values()) + [(9000 + i, "Many %d" % i, MIB, "Ready", 4, MIB, 1700000000 + i, 1700000000 + i,
                              [{"n": "many%d.bin" % i, "s": MIB, "l": ADL + "MANY%d" % i}]) for i in range(AD["many"])]

    def tb_search(self, q, body):
        if body is not None:
            hashes = body.get("hashes") if isinstance(body, dict) else None
            SEARCH["calls"].append({"src": "tb_check_post", "hashes": hashes})
            if SEARCH["tb_post_status"]:
                return self.fail(SEARCH["tb_post_status"], "HTTP_STATUS", "override")
            if not isinstance(hashes, list) or len(hashes) > 1000:
                return self.fail(400, "BAD_REQUEST", "hashes required")
        else:
            raw = q.get("hash") or ""
            hashes = raw.split(",") if raw else []
            SEARCH["calls"].append({"src": "tb_check_get", "hashes": hashes})
        if not all(isinstance(h, str) and re.fullmatch(r"[0-9a-f]{40}", h) for h in hashes):
            return self.fail(400, "BAD_REQUEST", "bad hash")
        data = {}
        for h in hashes:
            c = SEARCH["tb_cached"].get(h)
            if c:
                data[h] = {"size": c["size"],
                           "files": [{"name": n, "short_name": n.split("/")[-1]} for n in c["files"]]}
        return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": data})

    def tb_create(self, form):
        SEARCH["calls"].append({"src": "tb_create", "form": form})
        if SEARCH.get("tb_reject_create"):
            return self.fail(400, "DOWNLOAD_BAD", "Not cached.")
        magnet = form.get("magnet", "")
        m = re.search(r"btih:([0-9a-fA-F]{40})", magnet)
        if not m:
            return self.fail(400, "BAD_REQUEST", "bad magnet")
        h = m.group(1).lower()
        if form.get("add_only_if_cached") == "true" and h not in SEARCH["tb_cached"]:
            return self.fail(400, "DOWNLOAD_BAD", "Not cached.")
        SEARCH["tb_next"] += 1
        tid = SEARCH["tb_next"]
        c = SEARCH["tb_cached"].get(h, {"size": 10 * MIB, "files": ["game.pkg"]})
        files = [file_entry(i, n, c["size"] if len(c["files"]) == 1 else max(c["size"] // len(c["files"]), 1))
                 for i, n in enumerate(c["files"])]
        for f in files:
            f["short_name"] = f["name"].split("/")[-1]
        ITEMS["torrents"].append({
            "id": tid, "hash": h, "name": form.get("name") or "search torrent",
            "size": sum(f["size"] for f in files), "active": False, "created_at": "2026-12-26T10:00:00Z",
            "download_state": "cached", "progress": 1, "download_speed": 0, "download_present": True,
            "download_finished": True, "cached": True, "files": files})
        SEARCH["tb_last"] = tid
        LATE[tid] = SEARCH["late"]
        return self.send_json(200, {"success": True, "error": None, "detail": "ok",
                                    "data": {"hash": h, "torrent_id": tid, "auth_id": "mock"}})

    def do_POST(self):
        u = urlparse(self.path)
        form, raw = self.read_body()
        if u.path.startswith("/ad/"):
            return self.ad_api("POST", u.path[len("/ad/"):], form, raw)
        if u.path.startswith("/rest/1.0/"):
            return self.rd_api("POST", u.path[len("/rest/1.0/"):], {}, form)
        if u.path.startswith("/oauth/v2/"):
            return self.rd_signin("POST", u.path[len("/oauth/v2/"):], form)
        if u.path == "/token":
            return self.pm_signin(form)
        if u.path == "/knaben/v1":
            SEARCH["calls"].append({"src": "knaben", "body": form})
            if SEARCH["knaben_status"]:
                return self.send_json(SEARCH["knaben_status"], {"error": "down"})
            hits = KN_HITS
            if SEARCH.get("many_hits"):
                hits = [{"hash": "%040x" % (0x1000 + i), "title": "[PS5] Bulk Game %d (ffpfsc)" % i,
                         "bytes": (50 + i) * MIB, "seeders": i, "date": "2026-05-01",
                         "tracker": "RuTracker.org", "details": "https://rutracker.org/forum/viewtopic.php?t=%d" % i,
                         "magnetUrl": "magnet:?xt=urn:btih:%040x" % (0x1000 + i)} for i in range(1205)]
            start, size = int(form.get("from", 0)), int(form.get("size", 100))
            return self.send_json(200, {"hits": hits[start:start + size],
                                        "total": {"relation": "eq", "value": len(hits)}})
        if u.path.startswith("/api/"):
            return self.pm_api("POST", u.path, parse_qs(u.query), form)
        if u.path == "/v1/api/user/auth/device/token":
            return self.tb_signin_token(form)
        if u.path.startswith("/v1/api/"):
            ep = u.path[len("/v1/api/"):]
            auth = self.headers.get("Authorization", "")
            token = auth[7:] if auth.startswith("Bearer ") else ""
            if token != KEY:
                return self.fail(401, "BAD_TOKEN", "Your token is invalid or has expired.")
            if ep == "torrents/checkcached":
                return self.tb_search({}, form)
            if ep == "torrents/createtorrent":
                return self.tb_create(form)
            return self.fail(404, "ENDPOINT_NOT_FOUND", "Endpoint not found.")


    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        if u.path.startswith("/local/"):
            return self.serve_local(unquote(u.path[len("/local/"):]), int(q.get("rate", 0)), int(q.get("drop", 0)))
        if u.path.startswith("/files/"):
            return self.serve_file(u.path, q)
        if u.path.startswith("/rest/1.0/"):
            return self.rd_api("GET", u.path[len("/rest/1.0/"):], q, {})
        if u.path.startswith("/oauth/v2/"):
            return self.rd_signin("GET", u.path[len("/oauth/v2/"):], q)
        if u.path.startswith("/ad/"):
            return self.ad_api("GET", u.path[len("/ad/"):], q, {})
        if u.path.startswith("/github/"):
            return self.github(u.path[len("/github"):], q)
        if u.path.startswith("/api/"):
            return self.pm_api("GET", u.path, q, {})
        if u.path in ("/browse/igdb/export.csv", "/browse/gfs/export.csv"):
            if SEARCH["browse_status"]:
                return self.send_response_only_status(SEARCH["browse_status"], "<html>down</html>")
            return self.send_response_only_status(200, u.path.split("/")[2].ljust(SEARCH["browse_bytes"], "."))
        if u.path == "/btdig/search":
            SEARCH["calls"].append({"src": "btdig", "q": q.get("q", ""), "p": int(q.get("p", 0))})
            if SEARCH["btdig_status"]:
                return self.send_response_only_status(SEARCH["btdig_status"], "<html>down</html>")
            page = int(q.get("p", 0))
            body = ("<html><body>" + BT_ROWS_0 + "</body></html>") if page == 0 else "<html><body></body></html>"
            return self.send_response_only_status(200, body)
        if u.path == "/control/search":
            return self.send_json(200, {"calls": list(SEARCH["calls"])})
        if u.path == "/control/search_reset":
            SEARCH["calls"].clear()
            return self.send_json(200, {"ok": True})
        if u.path == "/v1/api/user/auth/device/start":
            return self.tb_signin_get(u.path[len("/v1/api/"):], q)
        m = re.match(r"^/adfile/([\d.]+)/(\d+|local)/(.+)$", u.path)
        if m:
            if time.time() - float(m.group(1)) > AD["ttl"]:
                return self.send_json(403, {"error": "link expired"})
            return self.serve_local(unquote(m.group(3))) if m.group(2) == "local" else self.serve_file("/files/" + m.group(2), q)
        m = re.match(r"^/pmfile/(\d+)/", u.path)
        if m:
            return self.serve_file("/files/" + m.group(1), q)
        if u.path == "/control":
            if "rd_new_links" in q:
                RD["pkg_from"] = RD["pkg_issued"]
            if "tb_file" in q:
                LOCAL["tb"] = q["tb_file"]
            if "pm_file" in q:
                LOCAL["pm"] = q["pm_file"]
            # Files of $MOCK_DIR: bytes a second for each connection; the server TorBox links name; the server that takes no
            # request any more; the one whose files are a byte short; the one that has none of them (404); what TorBox's server list says (HOST@LAT,LNG ..., nearest first)
            for key in ("host", "dead", "short", "missing"):
                if "local_" + key in q:
                    LOCAL[key] = q["local_" + key].replace("none", "")
            # ... bytes a second for all connections together; how many it answers at once (any more get HTTP 429); 0 = no limit.
            # crawl: the next big request gets this many bytes a second, and only that one
            for key in ("rate", "total", "most", "crawl"):
                if "local_" + key in q:
                    LOCAL[key] = int(q["local_" + key])
            if "local_most" in q:
                LOCAL["refused"] = 0
            # The next N requests get this HTTP status, CODE:N or CODE:N@SERVER (200: the whole file, whatever part was asked for)
            if "local_refuse" in q:
                what, _, server = q["local_refuse"].partition("@")
                LOCAL["refuse"] = [int(what.split(":")[0]), int(what.split(":")[1]), server]
                LOCAL["asked"] = 0
            if "local_zero" in q:  # 1: a request for the very first byte alone gets HTTP 400, as from some servers
                LOCAL["zero"] = int(q["local_zero"])
            if "tb_servers" in q:
                LOCAL["servers"] = q["tb_servers"].split()
            if "rd_dead" in q:
                RD["dead"].add(q["rd_dead"])
            if "title_zip" in q:
                TITLE["zip"] = q["title_zip"]
            if "title_digest" in q:
                TITLE["digest"] = q["title_digest"]
            if "release" in q:
                RELEASE["tag"] = q["release"] if q["release"] != "none" else ""
            if "prerelease" in q:
                RELEASE["prerelease"] = q["prerelease"] if q["prerelease"] != "none" else ""
            if "gh_host" in q:
                RELEASE["host"] = q["gh_host"] if q["gh_host"] != "none" else ""
            if "gh_status" in q:
                RELEASE["status"] = int(q["gh_status"])
            if "gh_redirect" in q:
                RELEASE["redirect"] = q["gh_redirect"] if q["gh_redirect"] != "none" else ""
            if "gh_redirect_name" in q:
                RELEASE["redirect_name"] = q["gh_redirect_name"] if q["gh_redirect_name"] != "none" else ""
            if "gh_hops" in q:
                RELEASE["hops"] = int(q["gh_hops"])
            if "gh_signature" in q:
                RELEASE["signature"] = int(q["gh_signature"])
            if "rd_ttl" in q:
                RD["ttl"] = int(q["rd_ttl"])
            if "rd_429" in q:
                RD["429"] = int(q["rd_429"])
            if "once_200" in q:
                with ACTIVE_LOCK:
                    ONCE_200.add(q["once_200"])
            for service in ("tb", "rd", "pm", "ad"):
                if service + "_signin" in q:
                    SIGN[service] = q[service + "_signin"]
                if service + "_signin_fail" in q:
                    SIGN_FAIL[service] = int(q[service + "_signin_fail"])
            for key, name in (("tb", "tb_me"), ("rd", "rd_user"), ("pm", "pm_info")):
                if name in q:
                    ACCOUNT[key] = q[name]
            if "ad_user" in q:
                AD["user"] = q["ad_user"]
            if "ad_busy" in q:
                AD["busy"] = int(q["ad_busy"])
            for key in ("many", "files_down", "delay", "hiccup"):
                if "ad_" + key in q:
                    AD[key] = int(q["ad_" + key])
            for key in ("file", "link", "upload"):
                if "ad_" + key in q:
                    AD[key] = q["ad_" + key].replace("none", "")
            if "ad_delay" in q:
                AD["ready"].clear()
            if "ad_ttl" in q:
                AD["ttl"] = float(q["ad_ttl"])
            if "ad_slow" in q:
                AD["slow"] = float(q["ad_slow"])
            if "ad_signin_evil" in q:
                AD["evil"] = int(q["ad_signin_evil"])
            if "rd_refresh_busy" in q:
                ACCOUNT["rd_busy"] = int(q["rd_refresh_busy"])
            if "rd_refresh_dud" in q:
                ACCOUNT["rd_dud"] = int(q["rd_refresh_dud"])
            if "tb_signin_evil" in q:
                SIGN_EXTRA["tb_evil"] = int(q["tb_signin_evil"])
            if "rd_expire" in q:
                RD["access"].clear()
            if "rd_unrestrict_down" in q:
                RD["unrestrict_down"] = int(q["rd_unrestrict_down"])
            if "rd_deny_refresh" in q:
                RD["deny_refresh"] = int(q["rd_deny_refresh"])
            for k in ("knaben_status", "btdig_status", "tb_post_status", "pm_status", "rd_status",
                      "pm_create_status"):
                if k in q:
                    SEARCH[k] = int(q[k])
            for k in ("pm_invalid", "tb_reject_create", "many_hits", "late", "list_down", "browse_bytes", "browse_status"):
                if k in q:
                    SEARCH[k] = int(q[k])
            return self.send_json(200, {"ok": True})
        if u.path == "/control/asked":  # requests for files of $MOCK_DIR since local_refuse was set
            return self.send_json(200, LOCAL["asked"])
        if u.path == "/control/refused":  # requests over local_most since it was set
            return self.send_json(200, LOCAL["refused"])
        if u.path == "/control/ranges":
            return self.send_json(200, {"ranges": [r for r in LOCAL_LOG if r[0] == q.get("name")]})
        if u.path == "/v1/api/speedtest":
            rows = []
            for i, row in enumerate(LOCAL["servers"]):
                server, at = row.split("@")
                lat, lng = map(float, at.split(","))
                rows.append({"region": "r%d" % i, "name": "s%d" % i, "domain": "http://" + server, "path": "/t.dat",
                             "url": "http://%s/t.dat" % server, "closest": i == 0, "coordinates": {"lat": lat, "lng": lng}})
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": rows})
        if u.path == "/control/stats":
            return self.send_json(200, {"unrestrict": RD["unrestrict"], "tb_requestdl": TB_REQUESTDL,
                                        "pm_directdl": PM["directdl"], "rd_refresh": RD["refresh"],
                                         "rd_access": sorted(RD["access"]), "tb_app": SIGN_EXTRA["app"],
                                        "github": GITHUB_HITS, "pkg": RD["pkg"], "ad": AD["calls"],
                                        "ad_ids": AD["ids"], "ad_times": AD["times"], "ad_unlock": AD["unlock"],
                                        "ad_uploads": AD["uploads"]})
        m = re.match(r"^/rdpkg/(\d+)/(.+)$", u.path)
        if m:
            name = unquote(m.group(2))
            RD["pkg"][name] = RD["pkg"].get(name, 0) + 1
            if int(m.group(1)) <= RD["pkg_from"]:
                return self.send_json(403, {"error": "link expired"})
            return self.serve_local(name, 500000 if "slower" in name else 3000000 if "slow" in name else 0)
        m = re.match(r"^/rdfile/(\d+)/(\d+)/", u.path)
        if m:
            if time.time() - int(m.group(1)) > RD["ttl"]:
                return self.send_json(403, {"error": "link expired"})
            return self.serve_file("/files/" + m.group(2), q)
        m = re.match(r"^/v1/api/(.*)$", u.path)
        if not m:
            return self.fail(404, "ENDPOINT_NOT_FOUND", "Endpoint not found.")
        ep = m.group(1)
        auth = self.headers.get("Authorization", "")
        token = q.get("token") or (auth[7:] if auth.startswith("Bearer ") else "")
        if not token:
            return self.fail(401, "NO_AUTH", "Please provide a valid API token.")
        if token != KEY:
            return self.fail(401, "BAD_TOKEN", "Your token is invalid or has expired.")
        if ep == "user/me" and ACCOUNT["tb"] == "slow":
            time.sleep(4)
        elif ep == "user/me" and ACCOUNT["tb"] == "401":
            return self.fail(401, "BAD_TOKEN", "Your token is invalid or has expired.")
        elif ep == "user/me" and ACCOUNT["tb"] == "403":
            return self.fail(403, "ACCOUNT_LOCKED", "This account is locked.")
        if ep == "torrents/checkcached":
            return self.tb_search(q, None)
        if ep == "user/me":
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": {
                "id": 1, "email": "tester@example.com", "plan": 2, "premium_expires_at": "2027-01-01T00:00:00Z"}})
        m = re.match(r"^(torrents|webdl|usenet)/(mylist|requestdl)$", ep)
        if not m:
            return self.fail(404, "ENDPOINT_NOT_FOUND", "Endpoint not found.")
        kind, op = m.groups()
        if op == "mylist":
            if SEARCH["list_down"] > 0:
                SEARCH["list_down"] -= 1
                return self.fail(500, "UNKNOWN_ERROR", "Try again.")
            data = late(ITEMS[kind], {"download_present": False, "download_finished": False, "download_state": "checkingDL", "files": []})
            if not data:
                return self.send_json(200, {"success": True, "error": None, "detail": "none", "data": []})
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": data})
        idname = {"torrents": "torrent_id", "webdl": "web_id", "usenet": "usenet_id"}[kind]
        item = next((i for i in ITEMS[kind] if str(i["id"]) == q.get(idname)), None)
        if not item:
            return self.fail(404, "DOWNLOAD_NOT_FOUND", "Download not found.")
        host = "http://%s" % self.headers.get("Host")
        if q.get("zip_link") == "true":
            size = item["size"]
        else:
            f = next((f for f in item["files"] if str(f["id"]) == q.get("file_id")), None)
            if not f:
                return self.fail(404, "FILE_NOT_FOUND", "File not found.")
            size = f["size"]
        if LOCAL["tb"]:
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": "%s/local/%s" % (LOCAL["host"] and "http://" + LOCAL["host"] or host, LOCAL["tb"])})
        extra = "&drop=%d" % (7 * MIB) if kind == "webdl" else ""
        if kind == "torrents":
            sid = str(item["id"])
            with ACTIVE_LOCK:
                n = TB_REQUESTDL.get(sid, 0) + 1
                TB_REQUESTDL[sid] = n
            if item["id"] == 103 and n == 1:
                extra += "&stall=1"
            if item["id"] == 104:
                extra += "&tok=t104_%d" % n
                if n == 1:
                    extra += "&drop=%d&http400_after=%d" % (2 * MIB, 4 * MIB)
        return self.send_json(200, {"success": True, "error": None, "detail": "ok",
                                    "data": "%s/files/%d?x=1%s" % (host, size, extra)})

    def github_release(self, tag, prerelease=False):
        """One release as GitHub's API gives it (the fields that matter and its nested objects, which the app must not
        mistake for the release's own: a login inside author, a url and a state inside every asset)."""
        import hashlib
        base = "http://" + self.headers.get("Host", "127.0.0.1") + "/github"
        files = RELEASE["host"] or base  # where the release says its files are (/control?gh_host=<address> moves them)
        author = {"login": "johninnl-mirror", "id": 1, "name": "Somebody Else", "type": "User", "html_url": base + "/somebody"}
        assets = []

        def asset(name, size=1234):
            assets.append({"url": "%s/repositories/%s/releases/assets/%d" % (base, GITHUB_PROJECT, 1000 + len(assets)),
                           "id": 1000 + len(assets), "name": name, "label": None, "uploader": author,
                           "content_type": "application/octet-stream", "state": "uploaded", "size": size,
                           "digest": "sha256:" + hashlib.sha256((tag + name).encode()).hexdigest(), "download_count": 7,
                           "created_at": "2026-11-30T00:00:00Z", "updated_at": "2026-11-30T00:00:00Z",
                           "browser_download_url": "%s/johninnl-mirror/debrid-manager/releases/download/%s/%s" % (files, tag, name)})

        for name in ("payloads.json", "debrid-manager.elf"):  # assets the update check ignores
            asset(name)
        if TITLE["zip"] and not prerelease:
            asset("PPSA98476.zip", os.path.getsize(os.path.join(os.environ["MOCK_DIR"], os.path.basename(TITLE["zip"]))))
            if TITLE["digest"] in ("sidecar", "badsidecar"):
                asset("PPSA98476.zip.sha256")
            if TITLE["digest"] != "none":  # a release lists every asset's checksum in SHA256SUMS, with or without a .sha256
                asset("SHA256SUMS")
        return {"url": base + "/repositories/%s/releases/1" % GITHUB_PROJECT, "id": 1, "author": author,
                "html_url": base + "/johninnl-mirror/debrid-manager/releases/tag/" + tag,
                "tag_name": tag, "target_commitish": "main", "name": "Debrid Manager " + tag[1:], "draft": False,
                "immutable": False, "prerelease": prerelease, "created_at": "2026-11-30T00:00:00Z",
                "updated_at": "2026-12-01T00:00:00Z", "published_at": "2026-12-01T00:00:00Z", "assets": assets,
                "tarball_url": base + "/tarball/" + tag, "zipball_url": base + "/zipball/" + tag,
                "body": "- Notes for " + tag + "."}

    def github(self, path, q):
        """GitHub's release list, its release-asset addresses (which redirect) and the files behind them."""
        if path.startswith("/repositories/"):
            if RELEASE["status"]:
                return self.send_json(RELEASE["status"], {"message": "refused"})
            if path != "/repositories/%s/releases" % GITHUB_PROJECT:
                return self.send_json(404, {"message": "Not Found"})
            releases = []
            if RELEASE["prerelease"]:
                releases.append(self.github_release(RELEASE["prerelease"], True))
            if RELEASE["tag"]:
                releases.append(self.github_release(RELEASE["tag"]))
            return self.send_json(200, releases[: int(q.get("per_page", 30))])
        m = re.match(r"^/johninnl-mirror/debrid-manager/releases/download/([^/]+)/([^/]+)$", path)
        hop = re.match(r"^/hop/(\d+)/([^/]+)/([^/]+)$", path)
        if m or hop:
            GITHUB_HITS["redirect"] += 1
            left = RELEASE["hops"] if m else int(hop.group(1)) - 1
            tag, name = m.groups() if m else hop.groups()[1:]
            if left:  # on through this many more redirects first
                return self.redirect_to("/github/hop/%d/%s/%s" % (left, tag, name))
            return self.redirect_to(self.asset_address(tag, name))
        name = q.get("filename", "") if path.startswith("/release-asset/") and TITLE["zip"] else ""
        if name in ("PPSA98476.zip", "PPSA98476.zip.sha256", "SHA256SUMS"):
            GITHUB_HITS["file"] += 1
            if name == "PPSA98476.zip":
                return self.serve_local(TITLE["zip"])
            return self.send_title_sha(TITLE["digest"]) if name.endswith(".sha256") else self.send_title_sums(TITLE["digest"])
        return self.send_json(404, {"message": "Not Found"})

    def asset_address(self, tag, name):
        """Where a release asset's address finally redirects to, a long signed one: here, or (gh_redirect) elsewhere."""
        import hashlib
        to = "/release-asset/%s/%s?sp=r&sig=%s&filename=%s" % (GITHUB_PROJECT, hashlib.md5((tag + name).encode()).hexdigest(),
                                                               "s" * RELEASE["signature"], name)
        if RELEASE["redirect"] and RELEASE["redirect_name"] in ("", name):
            return RELEASE["redirect"] + to
        return "/github" + to

    def redirect_to(self, where):
        self.send_response(302)
        self.send_header("Location", where)
        self.send_header("Content-Type", "text/html")
        body = b"<html><body>You are being redirected.</body></html>"  # a page of its own, which the app must not keep
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def send_title_sums(self, mode):
        """The SHA256SUMS asset: a line for each of the release's files; the zip's is a wrong one in the badsums mode."""
        import hashlib
        path = os.path.join(os.environ["MOCK_DIR"], os.path.basename(TITLE["zip"]))
        with open(path, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        if mode == "badsums":
            digest = "f" * 64
        zip_line = "" if mode == "sumsother" else "%s  PPSA98476.zip\n" % digest  # sumsother: no line for the zip
        body = ("%s  debrid-manager.elf\n%s%s  payloads.json\n" % ("1" * 64, zip_line, "2" * 64)).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def send_title_sha(self, mode):
        """The .sha256 asset: the zip's digest and its name, or (badsidecar) a digest that is not the zip's."""
        import hashlib
        path = os.path.join(os.environ["MOCK_DIR"], os.path.basename(TITLE["zip"]))
        with open(path, "rb") as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        if mode == "badsidecar":
            digest = "f" * 64
        body = (digest + "  PPSA98476.zip\n").encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def serve_local(self, name, rate=0, drop=0):
        """A real file from $MOCK_DIR (archives, packages), with Range support. rate: bytes a second; drop: the connection ends
        after that many bytes."""
        name, server, rate = os.path.basename(name), self.headers.get("Host", "").split(":")[0], rate or LOCAL["rate"]
        if server and server == LOCAL["dead"]:  # hangs up without a word
            self.close_connection = True
            return
        if server and server == LOCAL["missing"]:
            return self.send_json(404, {"message": "404 Not found"})
        if LOCAL["zero"] and self.headers.get("Range") == "bytes=0-0":
            return self.send_json(400, {"message": "bad range"})
        with LOCAL_LOCK:
            LOCAL["asked"] += 1
            code, left, only = LOCAL["refuse"]
            refuse = left > 0 and only in ("", server)
            if refuse:
                LOCAL["refuse"][1] -= 1
        if refuse and code == 200:
            self.headers.replace_header("Range", "none") if self.headers.get("Range") else None
        elif refuse:
            return self.send_json(code, {"message": "not now"})
        with LOCAL_LOCK:
            LOCAL["open"] += 1
            busy = LOCAL["most"] and LOCAL["open"] > LOCAL["most"]
            LOCAL["refused"] += bool(busy)
        try:
            if busy:
                self.send_response(429)
                self.send_header("Content-Length", "4")
                self.end_headers()
                self.wfile.write(b"busy")
            else:
                self.serve_local_range(name, server, rate, drop)
        finally:
            with LOCAL_LOCK:
                LOCAL["open"] -= 1

    def serve_local_range(self, name, server, rate, drop):
        with open(os.path.join(os.environ["MOCK_DIR"], name), "rb") as f:
            data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        size = len(data) - (server == LOCAL["short"])
        start, end, code = 0, size - 1, 200
        m = re.match(r"bytes=(\d*)-(\d*)$", self.headers.get("Range") or "")
        if m:
            start = int(m.group(1) or 0)
            end = min(int(m.group(2)) if m.group(2) else size - 1, size - 1)
            code = 206
        self.send_response(code)
        if code == 206:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        self.send_header("Content-Length", str(end - start + 1))
        self.end_headers()
        with LOCAL_LOCK:
            if LOCAL["crawl"] and end - start >= 8 << 20:
                rate, LOCAL["crawl"] = LOCAL["crawl"], 0
        row = [name, server, self.client_address[1], start, end, time.time(), 0]
        LOCAL_LOG.append(row)
        try:
            self.send_local(data, start, end, rate, drop)
        finally:
            row[6] = time.time()

    def push(self, data):
        """Sends all of it. A Mac that runs many tests at once has no network buffers left at times: wait then, as a real server does."""
        left = memoryview(data)
        while left:
            try:
                left = left[self.connection.send(left):]
            except OSError as e:
                if e.errno != errno.ENOBUFS:
                    raise
                time.sleep(0.005)

    def send_local(self, data, start, end, rate, drop):
        if drop and end - start + 1 > drop:
            end = start + drop - 1
            self.close_connection = True
        if LOCAL["total"]:  # every connection waits its turn for the next piece
            for at in range(start, end + 1, 65536):
                self.push(data[at : min(at + 65536, end + 1)])
                with LOCAL_LOCK:
                    LOCAL["next"] = max(LOCAL["next"], time.time() - 0.02) + 65536 / LOCAL["total"]
                    wait = LOCAL["next"] - time.time()
                time.sleep(max(0, wait))
            return
        if not rate:
            self.push(data[start : end + 1])
            return
        t0 = time.time()
        for at in range(start, end + 1, 65536):
            self.push(data[at : min(at + 65536, end + 1)])
            time.sleep(max(0, (at - start) / rate - (time.time() - t0)))

    def serve_file(self, path, q):
        limit = int(q.get("maxconn", 0))
        with ACTIVE_LOCK:
            busy = limit and ACTIVE.get(path, 0) >= limit
            if not busy:
                ACTIVE[path] = ACTIVE.get(path, 0) + 1
        if busy:
            ra = q.get("retry_after")
            body = json.dumps({"success": False, "error": "TOO_MANY", "detail": "too many connections", "data": None}).encode()
            self.send_response(429)
            self.send_header("Content-Type", "application/json")
            if ra:
                self.send_header("Retry-After", ra)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        try:
            self.serve_file_body(path, q)
        finally:
            with ACTIVE_LOCK:
                ACTIVE[path] -= 1

    def serve_file_body(self, path, q):
        if q.get("bad_if_range") and self.headers.get("If-Range"):
            self.send_response(400)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        tok = q.get("tok", "")
        cap400 = int(q.get("http400_after", 0))
        if tok and cap400:
            with ACTIVE_LOCK:
                if TOKEN_BYTES.get(tok, 0) >= cap400:
                    self.send_response(400)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
        if q.get("bad_probe_zero") and self.headers.get("Range") == "bytes=0-0":
            body = b"zero-byte range rejected"
            self.send_response(400)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        force_norange = bool(q.get("norange"))
        if q.get("tag"):
            with ACTIVE_LOCK:
                if q["tag"] in ONCE_200:
                    ONCE_200.discard(q["tag"])
                    force_norange = True
        size = int(path.split("/")[2])
        start, end, code = 0, size - 1, 200
        rng = self.headers.get("Range")
        if rng and not force_norange:
            m = re.match(r"bytes=(\d*)-(\d*)$", rng)
            if m:
                start = int(m.group(1) or 0)
                end = min(int(m.group(2)) if m.group(2) else size - 1, size - 1)
                if start >= size:
                    self.send_response(416)
                    self.send_header("Content-Range", "bytes */%d" % size)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                code = 206
        length = end - start + 1
        self.send_response(code)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(length))
        if q.get("etag"):
            tag = "flipped" if q.get("etag_flip") and start > 0 else q["etag"]
            self.send_header("ETag", '"%s"' % tag)
        if not force_norange:
            self.send_header("Accept-Ranges", "bytes")
        if code == 206:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        self.end_headers()
        if q.get("stall") and length > 1:
            try:
                self.wfile.write(content(start, 1))
                self.wfile.flush()
                time.sleep(30)
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            return
        drop = int(q.get("drop", 0))
        rate = int(q.get("rate", 0))
        sent, pos = 0, start
        t0 = time.time()
        try:
            while sent < length:
                n = min(256 * 1024, length - sent)
                if drop and sent + n > drop:
                    n = drop - sent
                    if n > 0:
                        self.wfile.write(content(pos, n))
                    self.close_connection = True
                    return
                self.wfile.write(content(pos, n))
                if tok:
                    with ACTIVE_LOCK:
                        TOKEN_BYTES[tok] = TOKEN_BYTES.get(tok, 0) + n
                sent += n
                pos += n
                if rate:
                    ahead = sent / rate - (time.time() - t0)
                    if ahead > 0:
                        time.sleep(ahead)
        except (BrokenPipeError, ConnectionResetError):
            pass


def main():
    port = int(next((a for a in sys.argv[1:] if a.isdigit()), "8765"))
    ThreadingHTTPServer.request_queue_size = 128  # as many connections at once as a real server takes
    srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    srv.daemon_threads = True
    print("mock TorBox on http://127.0.0.1:%d/v1/api" % port, flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
