#!/usr/bin/env bash
# Direct install: the service (host build), the installer helper it starts through the payload loader, the checks, the queue
# and the result. tests/fake_loader.py plays the loader and the console, tests/mock_torbox.py serves the packages. It uses
# its own ports and folders, so it can run beside tests/test_host.sh.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
bin=$here/build/host/debrid-manager
[[ -x $bin && -x $here/build/host/pkg-installer ]] || "$here/build.sh" host
work=$(mktemp -d "${TMPDIR:-/tmp}/direct-install.XXXXXX")
mport=18865 port=18180 lport=18421 smpport=18441
base=http://127.0.0.1:$port
served=$work/served con=$work/console user=$work/user brew=$work/homebrew app=$work/app
pids=() app_pid=
cleanup() { for p in ${pids[@]+"${pids[@]}"} $app_pid; do kill "$p" 2>/dev/null || true; done; wait 2>/dev/null || true; }
trap cleanup EXIT
mkdir -p "$served" "$con" "$user" "$brew/PPSA83626/assets" "$app"
cp "$here/build/host/pkg-installer" "$brew/PPSA83626/assets/pkg-installer.elf"
python3 -I "$here/tests/make_console_records.py" db "$work/app.db"
mkdir -p "$user/app" "$user/patch" "$user/addcont"
printf 'rd-test-token\n' > "$app/realdebrid-token.txt"
mkrec() { python3 -I "$here/tests/make_console_records.py" install "$user" "$@"; } # what the console keeps: TITLE KIND VERSION
mkpkg() { # NAME TITLE KIND VERSION [SIZE]: a package to serve, and what tests/fake_loader.py knows of it
    python3 -I - "$here/tests" "$served" "$@" <<'EOF'
import json, os, sys
sys.path.insert(0, sys.argv[1])
import make_console_records as r
folder, name, title, kind, version = sys.argv[2:7]
data, cid = r.real_pkg(title, kind, version, None, 20000)
size = int(sys.argv[7]) if len(sys.argv) > 7 else 200000
data += (bytes(range(256)) * (size // 256 + 1))[: max(0, size - len(data))]
open(os.path.join(folder, name), "wb").write(data)
json.dump({"title_id": title, "kind": kind, "version": version, "content_id": cid}, open(os.path.join(folder, name + ".json"), "w"))
EOF
}
RDP=https://real-debrid.com/d/PKG-
MOCK_DIR=$served python3 -E "$here/tests/mock_torbox.py" $mport > "$work/mock.log" 2>&1 &
pids+=($!)
start_loader() {
    python3 -I "$here/tests/fake_loader.py" $lport "$con" "$served" "$user" "$work/app.db" "$app/installer.key" >> "$work/loader-out.log" 2>&1 &
    loader_pid=$!
    pids+=($loader_pid)
    for _ in $(seq 50); do python3 -I -c "import socket; socket.create_connection(('127.0.0.1', $lport), 1).close()" 2>/dev/null && return; sleep 0.1; done
    echo "the loader did not start" >&2; exit 1
}
stop_loader() { kill $loader_pid; wait $loader_pid 2>/dev/null || true; }
start_app() {
    env TORBOX_API_BASE=http://127.0.0.1:$mport/v1/api RD_API_BASE=http://127.0.0.1:$mport/rest/1.0 RD_OAUTH_BASE=http://127.0.0.1:$mport/oauth/v2 \
        PM_API_BASE=http://127.0.0.1:$mport PM_CLIENT_ID=pm-client-1 DEBRID_SIGNIN_INTERVAL_MS=200 \
        TORBOX_UPDATE_URL=http://127.0.0.1:$mport/gitlab/api/v4/projects/90242554/releases?per_page=5 \
        TORBOX_APP_DIR="$app" TORBOX_DOWNLOADS="$work/dl" TORBOX_ROOTS="$work" TORBOX_PORT=$port TORBOX_LEGACY_PORT=0 \
        DEBRID_HOMEBREW_DIR="$brew" DEBRID_SMP_PORT=$smpport DEBRID_LOADER_PORT=$lport DEBRID_TEST_USER="$user" DEBRID_TEST_APP_DB="$work/app.db" \
        DEBRID_TEST_FREE_FILE="$work/free" DEBRID_SPACE_RESERVE=0 DEBRID_INSTALL_ATTACH_MS=2000 DEBRID_INSTALL_CALL_MS=2000 \
        DEBRID_INSTALL_CONFIRM_MS=2500 TORBOX_INSTALL_QUIET_MS=1500 TORBOX_INSTALL_STALL_MS=6000 TORBOX_INSTALL_CANCEL_MS=2000 \
        TORBOX_INSTALL_SAVE_MS=300 "$bin" >> "$work/app.log" 2>&1 &
    app_pid=$!
    for _ in $(seq 50); do curl -s "$base/api/status" > /dev/null && return; sleep 0.1; done
    echo "app did not start" >&2; exit 1
}
stop_app() { kill "$app_pid"; wait "$app_pid" 2>/dev/null || true; app_pid=; }
fails=0
check() { # name, condition-command...
    local name=$1; shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fails=$((fails + 1)); fi
}
get() { curl -s -m 20 "$base/api/$1"; }
post() { local p=$1; shift; curl -s -m 30 -H 'X-Debrid-Manager: 1' "$@" "$base/api/$p"; }
jq_() { python3 -I -c "import json,sys; d=json.load(sys.stdin); print($1)"; }
has() { [[ $1 == *"$2"* ]]; }
lacks() { [[ $1 != *"$2"* ]]; }
lines() { if [[ -f $1 ]]; then wc -l < "$1" | tr -d ' '; else echo 0; fi; }
ready() { get "install/selftest?what=ready"; }

start_app

# ---------- starting the helper ----------
r=$(ready)
check "helper: no loader says so and offers the download" has "$r" 'The payload loader (port 9021) is not running. Start it, or download the file instead.'
check "helper: ... and leaves no key behind" test ! -e "$app/installer.key"
start_loader
mv "$brew/PPSA83626/assets/pkg-installer.elf" "$work/helper.keep"
check "helper: missing from the app folder says to update Debrid Manager" has "$(ready)" 'Update Debrid Manager to install directly.'
printf '\x7fELF no marker in here' > "$brew/PPSA83626/assets/pkg-installer.elf"
: > "$con/loader.log"
check "helper: a file without the marker is not a helper" has "$(ready)" 'Update Debrid Manager to install directly.'
check "helper: ... and is never sent" test "$(lines "$con/loader.log")" = 0
LC_ALL=C sed 's|DM-PKG-INSTALLER/1|DM-PKG-INSTALLER/9|' "$work/helper.keep" > "$brew/PPSA83626/assets/pkg-installer.elf"
check "helper: one that speaks another version is passed over" has "$(ready)" 'Update Debrid Manager to install directly.'
cp "$work/helper.keep" "$brew/PPSA83626/assets/pkg-installer.elf"

echo mute > "$con/mode"
ready > "$work/mute.json" &
waiter=$!
for _ in $(seq 40); do [[ -s $app/installer.key ]] && break; sleep 0.05; done
key=$(cut -d' ' -f2 "$app/installer.key" 2>/dev/null || true)
check "helper: the key file is for the service's own user only" test "$(stat -f %Lp "$app/installer.key" 2>/dev/null || stat -c %a "$app/installer.key" 2>/dev/null)" = 600
check "helper: the key file names the service's port" test "$(cut -d' ' -f1 "$app/installer.key" 2>/dev/null)" = $port
code() { curl -s -m 1 -o /dev/null -w '%{http_code}' -H 'X-Debrid-Manager: 1' "$@" "$base/api/installer/attach"; }
check "helper: a wrong key is refused" test "$(code -d v=1 -d key=$(printf '0%.0s' $(seq 64)) -d pid=99999)" = 403
check "helper: no key is refused" test "$(code -d v=1 -d key= -d pid=99999)" = 403
check "helper: another version is refused" test "$(code -d v=2 -d key="$key" -d pid=99999)" = 403
wait $waiter || true
check "helper: one that never attaches is reported after the limit" has "$(cat "$work/mute.json")" 'The installer helper did not start. Try again, or download the file instead.'
check "helper: its key is worth nothing after that" test "$(code -d v=1 -d key="$key" -d pid=99999)" = 403
check "helper: the key is in no log" bash -c "! grep -rq '${key:-none}' '$app/log.txt' '$work/app.log'"
rm "$con/mode"

r=$(ready)
check "helper: starts and attaches" has "$r" '"ready":0'
check "helper: the key file is gone" test ! -e "$app/installer.key"
n=$(lines "$con/loader.log")
check "helper: one that is attached is used again" bash -c "[[ '$(ready)' == *'\"ready\":0'* && $n == $(lines "$con/loader.log") ]]"
helper=$(pgrep -f "$con/helper-" | head -1)
kill -9 "$helper"
sleep 0.5
check "helper: a new one starts when it is gone" bash -c "[[ '$(ready)' == *'\"ready\":0'* && $(lines "$con/loader.log") == $((n + 1)) ]]"
helper=$(pgrep -f "$con/helper-" | head -1)
stop_app
sleep 0.5
check "helper: it leaves with the service" bash -c "! kill -0 $helper 2>/dev/null"
start_app

# ---------- the check before an install ----------
chk() { post install/check -d kind=rd --data-urlencode "url=$RDP$1" --data-urlencode "name=$1"; }
codes() { jq_ "','.join(q['code'] for q in d['questions']) + ('|' + d['refuse']['code'] if d['refuse'] else '')" <<<"$1" 2>/dev/null || echo error; }
words() { jq_ "' '.join([q['text'] for q in d['questions']] + ([d['refuse']['text']] if d['refuse'] else []))" <<<"$1"; }
echo "/user 1000000000000" > "$work/free"
mkrec PPSA70002 base 01.000
mkrec PPSA70003 base 02.000
mkrec PPSA70003 patch 02.005
mkpkg new.pkg PPSA70001 base 01.000
r=$(chk new.pkg)
check "check: a new game asks nothing" test "$(codes "$r")" = ""
check "check: ... and says what it is" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); print(d[\"title_id\"], d[\"title\"], d[\"kind\"], d[\"package_version\"], d[\"size\"])' '$r') == 'PPSA70001 Game PPSA70001 base 01.000 200000' ]]"
check "check: the header is read in few requests" test "$(curl -s http://127.0.0.1:$mport/control/stats | jq_ 'd["pkg"]["new.pkg"]')" -le 8
check "check: nothing is added to the list" bash -c "[[ \$(curl -s $base/api/streams) == '{\"ok\":true,\"streams\":[]}' ]]"
check "check: no direct link is in the answer or the log" bash -c "! grep -rq rdpkg '$app/log.txt' <(echo '$r')"
mkpkg same.pkg PPSA70002 base 01.000; r=$(chk same.pkg)
check "check: the same version asks" test "$(codes "$r")" = already_installed
check "check: ... in these words" test "$(words "$r")" = 'This version is already installed. The PS5 removes the installed copy first.'
mkpkg older.pkg PPSA70003 base 01.000; r=$(chk older.pkg)
check "check: an older version asks and names both" test "$(codes "$r") $(words "$r")" = 'older Version 02.000 is installed. This package is the older version 01.000.'
mkpkg newer.pkg PPSA70002 base 01.004; r=$(chk newer.pkg)
check "check: a newer full game asks and names both" test "$(codes "$r") $(words "$r")" = 'replaces Version 01.000 is installed. This full game, version 01.004, replaces it.'
mkpkg up.pkg PPSA70003 patch 02.006; r=$(chk up.pkg)
check "check: an update newer than the installed one asks nothing" test "$(codes "$r")" = ""
mkpkg upold.pkg PPSA70003 patch 02.001; r=$(chk upold.pkg)
check "check: an older update asks" test "$(codes "$r")" = older
mkpkg dlc.pkg PPSA70003 dlc 01.000; r=$(chk dlc.pkg)
check "check: DLC of an installed game asks nothing" test "$(codes "$r")" = ""
mkpkg lone.pkg PPSA70009 patch 01.002; r=$(chk lone.pkg)
check "check: an update without its game is refused" test "$(codes "$r") $(words "$r")" = '|base_missing Install the base game first.'
mkpkg lonedlc.pkg PPSA70009 dlc 01.000; r=$(chk lonedlc.pkg)
check "check: DLC without its game is refused" test "$(codes "$r")" = '|base_missing'
echo "/user 100000" > "$work/free"; r=$(chk same.pkg)
check "check: installed and too little space gives two questions" test "$(codes "$r")" = already_installed,space
mkpkg big.pkg PPSA70001 base 01.000 3000000; echo "/user 3000000" > "$work/free"; r=$(chk big.pkg)
check "check: too little space asks and says how much" test "$(codes "$r") $(words "$r")" = 'space About 0.0 GB is needed and 0.0 GB is free on the console. It can still fit if the PS5 installs to another drive.'
echo "/user 1000000000000" > "$work/free"
echo "<html>not found</html>" > "$served/page.pkg"; r=$(chk page.pkg)
check "check: a page that is not a package is refused" test "$(codes "$r") $(words "$r")" = '|not_a_package This file is not a whole package.'
tail -c 100000 "$served/new.pkg" > "$served/new_1.pkg"; r=$(chk new_1.pkg)
check "check: a later part of a split package is refused" test "$(codes "$r")" = '|not_a_package'
head -c 400 "$served/new.pkg" > "$served/cut.pkg"; r=$(chk cut.pkg)
check "check: a package that cannot be read asks" test "$(codes "$r") $(words "$r")" = 'unreadable This package could not be checked. Install anyway?'
mv "$work/app.db" "$work/app.db.keep"; r=$(chk new.pkg)
check "check: without readable records it asks" test "$(codes "$r") $(words "$r")" = 'unknown_installed Debrid Manager could not check whether this is installed.'
r=$(chk lone.pkg)
check "check: ... and an update is asked about once, not refused" test "$(codes "$r")" = unknown_installed
mv "$work/app.db.keep" "$work/app.db"
r=$(chk nothere.pkg)
check "check: a dead link says why" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); print(d[\"ok\"], bool(d[\"error\"]))' '$r') == 'False True' ]]"
r=$(post install/check -d kind=nope -d url=http://x/y.pkg)
check "check: a bad kind is refused" has "$r" 'kind must be'

echo
if ((fails)); then echo "$fails FAILED (logs in $work)"; exit 1; fi
echo "all direct-install checks passed"
rm -rf "$work"
