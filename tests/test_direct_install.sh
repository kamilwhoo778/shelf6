#!/usr/bin/env bash
# Direct install: the service (host build), the installer helper it starts through the payload loader, the checks, the queue
# and the result. tests/fake_loader.py plays the loader and the console, tests/mock_torbox.py serves the packages. It uses
# its own ports and folders, so it can run beside tests/test_host.sh.
#
#   tests/test_direct_install.sh [PART...]    PART: start, queue, result, reads, away, speed, pace, servers, stall, tune, outage, held, sums (all of them without one)
#
# The parts do not depend on each other: they run at the same time, each with its own service, console and ports.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
bin=$here/build/host/debrid-manager
[[ -x $bin && -x $here/build/host/pkg-installer ]] || "$here/build.sh" host
if [[ ${DM_PART:-} == '' ]]; then
    (($#)) || set -- start queue result reads away speed pace servers stall tune outage held sums
    out=$(mktemp -d "${TMPDIR:-/tmp}/direct-install.XXXXXX")
    jobs=() failed=0
    for p; do DM_PART=$p bash "${BASH_SOURCE[0]}" > "$out/$p.log" 2>&1 & jobs+=($!); done
    trap 'kill ${jobs[@]} 2>/dev/null || true' INT TERM
    for i in "${!jobs[@]}"; do wait "${jobs[$i]}" || failed=$((failed + 1)); done
    for p; do echo "--- $p"; cat "$out/$p.log"; done
    rm -rf "$out"
    if ((failed)); then echo "$failed PART(S) FAILED"; exit 1; fi
    echo "all direct-install checks passed"
    exit 0
fi
case $DM_PART in start) n=0;; queue) n=1;; result) n=2;; reads) n=3;; away) n=4;; speed) n=5;; servers) n=6;; outage) n=7;; held) n=8;; tune) n=9;; stall) n=10;; sums) n=11;; pace) n=12;; *) echo "no part $DM_PART" >&2; exit 1;; esac
work=$(mktemp -d "${TMPDIR:-/tmp}/direct-install.XXXXXX")
[[ $DM_PART != tune ]] || tune_ms=1000
n=$((n + ${DM_PORT_SHIFT:-0})) # a second checkout that runs its tests at the same time takes other ports
mport=$((18865 + n)) port=$((18180 + n)) lport=$((18421 + n)) smpport=$((18441 + n))
base=http://127.0.0.1:$port
served=$work/served con=$work/console user=$work/user brew=$work/homebrew app=$work/app
pids=() app_pid=
cleanup() { for p in ${pids[@]+"${pids[@]}"} $app_pid; do kill "$p" 2>/dev/null || true; done; wait 2>/dev/null || true
    # a failed run keeps its logs, never its packages: they are gigabytes
    [[ -n ${DM_KEEP:-} ]] || find "${work:?}" -type f -size +20M -delete 2>/dev/null || true; }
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
data = data[: r.FULL_SIZE] + len(data).to_bytes(8, "big") + data[r.FULL_SIZE + 8:]
open(os.path.join(folder, name), "wb").write(data)
json.dump({"title_id": title, "kind": kind, "version": version, "content_id": cid}, open(os.path.join(folder, name + ".json"), "w"))
EOF
}
mkpkg5() { # NAME TITLE KIND VERSION END [SIZE]: one for the PS5, with a zip at its end (END: table, plain, huge or cut); its table in NAME.table
    python3 -I - "$here/tests" "$served" "$@" <<'EOF'
import json, os, sys
sys.path.insert(0, sys.argv[1])
import make_console_records as r
folder, name, title, kind, version, end = sys.argv[2:8]
data, cid, table = r.ps5_pkg(title, kind, version, int(sys.argv[8]) if len(sys.argv) > 8 else 200000, end)
open(os.path.join(folder, name), "wb").write(data)
open(os.path.join(folder, name + ".table"), "wb").write(table or b"")
json.dump({"title_id": title, "kind": kind, "version": version, "content_id": cid, "table": table and table.hex()}, open(os.path.join(folder, name + ".json"), "w"))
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
        PM_API_BASE=http://127.0.0.1:$mport PM_CLIENT_ID=pm-client-1 AD_API_BASE=http://127.0.0.1:$mport/ad AD_DELAYED_POLL_MS=500 DEBRID_SIGNIN_INTERVAL_MS=200 \
        TORBOX_UPDATE_URL=http://127.0.0.1:$mport/github/repositories/1515296719/releases?per_page=5 \
        TORBOX_APP_DIR="$app" TORBOX_DOWNLOADS="$work/dl" TORBOX_ROOTS="$work" TORBOX_PORT=$port TORBOX_LEGACY_PORT=0 \
        DEBRID_HOMEBREW_DIR="$brew" DEBRID_SMP_PORT=$smpport DEBRID_LOADER_PORT=$lport DEBRID_TEST_USER="$user" DEBRID_TEST_APP_DB="$work/app.db" \
        DEBRID_TEST_FREE_FILE="$work/free" TORBOX_TEST_NET_DOWN_FILE="$work/net-down" DEBRID_SPACE_RESERVE=0 DEBRID_INSTALL_ATTACH_MS=2000 DEBRID_TUNE_MS=${tune_ms:-10000} DEBRID_INSTALL_CALL_MS=2000 \
        DEBRID_INSTALL_CONFIRM_MS=2500 DEBRID_INSTALL_RETRY_MS=1000 DEBRID_INSTALL_PAUSED_MS=14000 DEBRID_INSTALL_HELD_MS=1000 TORBOX_INSTALL_QUIET_MS=1500 TORBOX_INSTALL_STALL_MS=6000 TORBOX_INSTALL_CANCEL_MS=2000 \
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

if [[ $DM_PART == start ]]; then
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
# What 2.0.4 left behind: its state 3 meant that the PS5 had taken every byte, not that it was installed.
old204=0123456789abcdef0123456789abcdef
printf '%s\trd\t200000\t1766000000000\told204.pkg\t%sold204.pkg\t3\t-\t200000\n' $old204 "$RDP" > "$app/streams.tsv"
start_app
old_view() { get streams | jq_ "[x['install'] + ' ' + x['error'] for x in d['streams'] if x['name']=='old204.pkg'][0]"; }
check "update from 2.0.4: a package it had sent is not called installed" test "$(old_view)" = 'unconfirmed Sent to the PS5, but the result could not be confirmed.'
post stream/remove -d id=${old204:0:8} > /dev/null
check "update from 2.0.4: ... and it can be taken off the list" lacks "$(get streams)" old204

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
head -c 100000 "$served/new.pkg" > "$served/new_0.pkg"; r=$(chk new_0.pkg)
check "check: the first part of a split package is refused" test "$(codes "$r") $(words "$r")" = '|not_a_package This file is not a whole package.'
python3 -I - "$served" <<'EOF'
import io, os, struct, sys, zipfile
data = open(os.path.join(sys.argv[1], "new.pkg"), "rb").read()
outer = bytearray(0x200); outer[0:4] = bytes.fromhex("7f464948"); struct.pack_into("<Q", outer, 0x58, 0x200 + 300000)
whole = bytes(outer) + bytes(300000) + data # as packages for the PS5 are: the part with the names comes last ...
end = io.BytesIO() # ... but for a zip
with zipfile.ZipFile(end, "w") as z: z.writestr("config/X/playgo-chunk.crc", bytes(400))
whole += end.getvalue()
open(os.path.join(sys.argv[1], "five.pkg"), "wb").write(whole)
open(os.path.join(sys.argv[1], "five_0.pkg"), "wb").write(whole[:250000])
EOF
r=$(chk five.pkg)
check "check: a whole package for the PS5 asks nothing" test "$(codes "$r")" = ""
r=$(chk five_0.pkg)
check "check: ... and its first part is refused" test "$(codes "$r")" = '|not_a_package'
mkpkg5 fiveplain.pkg PPSA70011 base 01.000 plain; r=$(chk fiveplain.pkg)
check "check: one that was made without checksums asks nothing: the PS5 installs it" test "$(codes "$r")" = ""
mkpkg5 fivecut.pkg PPSA70012 base 01.000 cut; r=$(chk fivecut.pkg)
check "check: one that misses its last bytes asks" test "$(codes "$r") $(words "$r")" = 'incomplete The end of this package is missing, so the PS5 will probably refuse it. Install anyway?'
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
# A server that is busy for a moment, or needs a moment to find a file that was only just added, is asked again.
con_ctl() { curl -s "http://127.0.0.1:$mport/control?$1" > /dev/null; }
error_of() { jq_ "d.get('error', '')" <<<"$1"; }
fine() { [[ $(jq_ "d['ok'], d.get('title_id')" <<<"$1") == "True PPSA70001" ]] || { echo "     $1"; return 1; }; }
for code in 404 429 503 200; do
    con_ctl local_refuse=$code:1; r=$(chk new.pkg)
    check "check: a server that answers HTTP $code once is asked again" fine "$r"
done
con_ctl local_refuse=503:2; r=$(chk new.pkg)
check "check: ... and one that does so twice" fine "$r"
con_ctl "local_refuse=0:0&local_zero=1"; r=$(chk new.pkg)
check "check: a server that does not take a request for one byte is asked for more" fine "$r"
con_ctl "local_zero=0&local_refuse=503:99"; t0=$SECONDS; r=$(chk new.pkg)
check "check: one that keeps refusing is an error that says so" test "$(error_of "$r")" = 'The file server did not give the file (HTTP 503). Try again in a minute.'
check "check: ... soon ($((SECONDS - t0)) s)" test $((SECONDS - t0)) -le 8
asked=$(curl -s "http://127.0.0.1:$mport/control/asked")
check "check: ... without asking it over and over ($asked)" test "$asked" -le 3
check "check: ... and the log says what the server answered" grep -q 'the file server 127.0.0.1 answered HTTP 503' "$work/app.log"
con_ctl local_refuse=200:99; r=$(chk new.pkg)
check "check: one that gives a file only as a whole is told apart" test "$(error_of "$r")" = 'The file server gives this file only as a whole, so it cannot be installed while it downloads. Download it instead.'
con_ctl local_refuse=0:0
fi

[[ $DM_PART == start ]] || start_loader
echo "/user 1000000000000" > "$work/free"


# ---------- the queue ----------
ctl() { curl -s "http://127.0.0.1:$mport/control?$1" > /dev/null; }
add() { # NAME [ACCEPTED CODES] [SHOWN NAME]: the answer, then its HTTP status on a line of its own
    post install -w '\n%{http_code}' -d kind=rd --data-urlencode "url=$RDP$1" --data-urlencode "name=${3:-$1}" -d "accept=${2:-}"
}
status_of() { tail -1 <<<"$1"; }
field_of() { head -1 <<<"$1" | jq_ "$2"; }
q() { get streams | python3 -I -c "import json,sys; d=json.load(sys.stdin); print(next((x[sys.argv[2]] for x in d['streams'] if x['name']==sys.argv[1]), 'none'))" "$1" "$2"; }
wait_q() { # NAME STATE SECONDS
    for _ in $(seq $(($3 * 10))); do [[ $(q "$1" install) == "$2" ]] && return 0; sleep 0.1; done
    echo "     $1 is $(q "$1" install) ($(q "$1" error)), not $2"; return 1
}
qid() { q "$1" id; }
began() { grep '^begin ' "$con/console.log" | cut -d' ' -f2- | tr '\n' ' '; } # what the console started, in order
one_at_a_time() { python3 -I - "$con/console.log" <<'EOF'
import sys
running, most = 0, 0
for l in open(sys.argv[1]):
    running += l.startswith("begin ") - l.startswith("end ")
    most = max(most, running)
sys.exit(0 if most == 1 else 1)
EOF
}
fresh() { : > "$con/console.log"; : > "$con/installs.txt"; for i in $(get streams | jq_ "' '.join(x['id'] for x in d['streams'])"); do post stream/remove -d id="$i" -d force=1 > /dev/null; done; }
S=4000000 # with "slow" in its name this takes over a second: time to add others behind it

if [[ $DM_PART == start ]]; then
# ---------- a link AllDebrid still has to prepare ----------
printf 'ad-test-key' > "$app/alldebrid-key.txt"
ad_form() { echo "-d kind=ad --data-urlencode url=https://alldebrid.com/f/GAME -d name=$1"; }
mkpkg adp.pkg PPSA70020 base 01.000; mkpkg slow-w.pkg PPSA70021 base 01.000 6000000; mkpkg next.pkg PPSA70022 base 01.000
ctl ad_file=adp.pkg; ctl ad_delay=99
r=$(post install -w '\n%{http_code} %{time_total}' $(ad_form adp.pkg))
check "start: a link AllDebrid still prepares answers within 14 s ($(status_of "$r"))" python3 -I -c 'import sys; c, t = sys.argv[1].split(); sys.exit(0 if c == "400" and 8 < float(t) < 14 else 1)' "$(status_of "$r")"
check "start: ... and says what to do" test "$(field_of "$r" "d['error']") $(q adp.pkg install)" = 'AllDebrid is still preparing this file. Try again in a minute. none'
preparing='waiting AllDebrid is preparing this file'
prepares() { for _ in $(seq 100); do [[ "$(q adp.pkg install) $(q adp.pkg error)" == "$preparing" ]] && return 0; sleep 0.1; done; echo "     it is $(q adp.pkg install) $(q adp.pkg error)"; return 1; }
ctl ad_delay=0
add slow-w.pkg > /dev/null
r=$(post install -w '\n%{http_code}' $(ad_form adp.pkg))
check "start: an AllDebrid package is added like any other" test "$(status_of "$r") $(field_of "$r" "d['state']")" = '200 waiting'
ctl ad_delay=6
check "start: one that waits in the queue says that AllDebrid prepares it" prepares
check "start: a queued install waits for it" wait_q adp.pkg installed 15
check "start: ... every byte right" grep -q '^adp.pkg ok 200000$' "$con/installs.txt"
fresh
ctl ad_delay=0; add slow-w.pkg already_installed > /dev/null; post install $(ad_form adp.pkg) -d accept=already_installed > /dev/null; add next.pkg > /dev/null
ctl ad_delay=9999
prepares || true
t=$(python3 -I -c 'import time; print(time.time())')
post stream/remove -d id="$(qid adp.pkg)" > /dev/null
check "start: taking it off the list ends the wait, and the next one goes" wait_q next.pkg installed 5
check "start: ... at once" python3 -I -c 'import sys,time; sys.exit(0 if time.time() - float(sys.argv[1]) < 5 else 1)' "$t"
fresh
ctl ad_delay=0; add slow-w.pkg already_installed > /dev/null; post install $(ad_form adp.pkg) -d accept=already_installed > /dev/null
ctl ad_delay=9999
prepares || true
t=$(python3 -I -c 'import time; print(time.time())')
stop_app
check "start: stopping the service ends the wait" python3 -I -c 'import sys,time; sys.exit(0 if time.time() - float(sys.argv[1]) < 3 else 1)' "$t"
ctl ad_delay=0
start_app
check "start: ... and the install still comes after the restart" wait_q adp.pkg installed 15
check "start: no direct link or key in the lists or the logs" bash -c "! grep -qE 'adfile|ad-test-key' '$app/install-queue.tsv' '$app/streams.tsv' '$app/log.txt' '$work/app.log' && ! curl -s $base/api/streams | grep -q adfile"
fi

if [[ $DM_PART == queue ]]; then
mkpkg slow-a.pkg PPSA71001 base 01.000 $S; mkpkg b.pkg PPSA71002 base 01.000; mkpkg c.pkg PPSA71003 base 01.000
r=$(add slow-a.pkg)
check "queue: an added package gets a token and waits its turn" test "$(status_of "$r") $(field_of "$r" "len(d['token']), d['state']")" = '200 32 waiting'
add b.pkg > /dev/null; add c.pkg > /dev/null
r=$(add b.pkg)
check "queue: the same package twice is refused (in_list)" test "$(status_of "$r") $(field_of "$r" "d['code'] + ' ' + d['error']")" = '409 in_list This package is already in the list.'
check "queue: the others wait while one installs" bash -c "[[ '$(q b.pkg install) $(q c.pkg install)' == 'waiting waiting' ]]"
check "queue: three added, all installed" bash -c "$(declare -f q get wait_q); base=$base; wait_q c.pkg installed 20 && wait_q b.pkg installed 1 && wait_q slow-a.pkg installed 1"
check "queue: three added, never two running at once" one_at_a_time
check "queue: first come, first served" test "$(began)" = 'slow-a.pkg b.pkg c.pkg '
check "result: finished and in the records is installed" test "$(q b.pkg install)" = installed
check "install: the PS5's reads were exact" test "$(grep -c ' ok ' "$con/installs.txt")" = 3

fresh
mkrec PPSA71010 base 01.000
mkpkg slower-d.pkg PPSA71004 base 01.000 $S; mkpkg u10.pkg PPSA71010 patch 01.005; mkpkg b10.pkg PPSA71010 base 01.001
mkpkg b11.pkg PPSA71011 base 01.000; mkpkg u11.pkg PPSA71011 patch 01.002; mkpkg l11.pkg PPSA71011 dlc 01.000
r=$(add u11.pkg)
check "queue: an update without its game is refused, and says what it is" test "$(status_of "$r") $(field_of "$r" "d['code'], d['needs_confirmation'], d['kind'], d['title_id']")" = '409 base_missing False patch PPSA71011'
r=$(add b10.pkg)
check "queue: a question comes back before anything is added" test "$(status_of "$r") $(field_of "$r" "d['code'], d['needs_confirmation'], [q['code'] for q in d['questions']]") $(q b10.pkg install)" = "409 replaces True ['replaces'] none"
add slower-d.pkg > /dev/null; add u10.pkg > /dev/null; add b10.pkg replaces > /dev/null; add b11.pkg > /dev/null
r=$(post install/check -d kind=rd --data-urlencode "url=${RDP}u11.pkg" -d name=u11.pkg)
check "queue: a base that is waiting: the check does not refuse its update" test "$(jq_ "d['refuse'], d['questions']" <<<"$r")" = 'None []'
r=$(add u11.pkg)
check "queue: a base that is waiting lets its update through" test "$(status_of "$r")" = 200
add l11.pkg > /dev/null
stop_app; start_app
check "queue: waiting entries survive a restart, in order" bash -c "[[ \$(curl -s $base/api/streams | python3 -I -c \"import json,sys; print(' '.join(x['name'] for x in json.load(sys.stdin)['streams']))\") == 'slower-d.pkg u10.pkg b10.pkg b11.pkg u11.pkg l11.pkg' ]]"
wait_q l11.pkg installed 30 || true
check "queue: a base added last still goes before its update" test "$(began)" = 'slower-d.pkg b10.pkg u10.pkg b11.pkg u11.pkg l11.pkg '
check "queue: ... and never two at once across the restart" one_at_a_time

fresh
mkpkg slow-e.pkg PPSA71020 base 01.000 $S; mkpkg f.pkg PPSA71021 base 01.000; mkpkg g.pkg PPSA71022 base 01.000; mkpkg h.pkg PPSA71023 base 01.000
add slow-e.pkg > /dev/null; add f.pkg > /dev/null; add g.pkg > /dev/null; add h.pkg > /dev/null
mkrec PPSA71021 base 01.000; mkrec PPSA71022 base 01.000 # installed some other way while they wait
check "queue: a new question at its turn holds it, and the next one goes" bash -c "$(declare -f q get wait_q); base=$base; wait_q h.pkg installed 20 && wait_q f.pkg needs_answer 1 && wait_q g.pkg needs_answer 1"
check "queue: ... with the question" test "$(get streams | jq_ "[x['questions'] for x in d['streams'] if x['name']=='f.pkg'][0][0]['code']")" = already_installed
r=$(post install/answer -d id="$(qid h.pkg)" -d go=1)
check "queue: an answer to one that asks nothing is refused" has "$r" '"ok":false'
post install/answer -d id="$(qid g.pkg)" -d go=0 > /dev/null
post install/answer -d id="$(qid f.pkg)" -d go=1 > /dev/null
check "queue: go=1 starts a held one" wait_q f.pkg installed 10
check "queue: ... go=0 removes it" test "$(q g.pkg install) $(began)" = 'none slow-e.pkg h.pkg f.pkg '

fresh
mkpkg slow-i.pkg PPSA71030 base 01.000 $S; mkpkg refuse-j.pkg PPSA71031 base 01.000; mkpkg uj.pkg PPSA71031 patch 01.002; mkpkg j.pkg PPSA71031 base 01.000; mkpkg k.pkg PPSA71032 base 01.000
add slow-i.pkg > /dev/null; add refuse-j.pkg > /dev/null; add uj.pkg > /dev/null; add k.pkg > /dev/null
check "queue: a failed base holds its update and not another game" bash -c "$(declare -f q get wait_q); base=$base; wait_q k.pkg installed 20 && wait_q uj.pkg held 1"
check "result: a refused install shows the PS5's code" test "$(q refuse-j.pkg install) $(q refuse-j.pkg error)" = 'failed The PS5 reported error 80B2116F.'
check "queue: ... and says why the update is held" test "$(q uj.pkg error)" = 'The base game was not installed.'
add j.pkg > /dev/null
check "queue: ... it goes on when that base is added again" wait_q uj.pkg installed 10
post jobs/clear -d id=0 > /dev/null
check "queue: Clear finished is about downloads: what is installed stays on the list" test "$(q k.pkg install) $(q uj.pkg install) $(q refuse-j.pkg install)" = 'installed installed failed'
post stream/clear -d "" > /dev/null
check "queue: Clear installed takes what is installed off the list, and nothing else" test "$(q k.pkg install) $(q uj.pkg install) $(q refuse-j.pkg install)" = 'none none failed'

fresh
mkpkg slower-m.pkg PPSA71040 base 01.000 $S; mkpkg dead.pkg PPSA71041 base 01.000; mkpkg n.pkg PPSA71042 base 01.000; mkpkg odd.pkg PPSA71043 base 01.000
odd=$'Sp\ti"l \xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0 '"'"'x'"'"'.pkg'; shown=$'Sp_i_l \xe3\x82\xb2\xe3\x83\xbc\xe3\x83\xa0 '"'"'x'"'"'.pkg'
python3 -I -c 'import json,sys; json.dump({sys.argv[2]: "odd.pkg"}, open(sys.argv[1], "w"))' "$served/names.json" "$shown"
add slower-m.pkg > /dev/null; add dead.pkg > /dev/null; add n.pkg > /dev/null; add odd.pkg "" "$odd" > /dev/null
ctl rd_dead=dead.pkg
stop_app; start_app
check "queue: a dead link at its turn fails with the provider's reason, and the next one goes" bash -c "$(declare -f q get wait_q); base=$base; wait_q n.pkg installed 20 && wait_q dead.pkg failed 1 && [[ -n \$(q dead.pkg error) ]]"
check "queue: a name with a tab, quotes and Japanese letters installs and survives a restart" wait_q "$shown" installed 10

fresh
mkpkg slower-o.pkg PPSA71050 base 01.000 $S; mkpkg p.pkg PPSA71051 base 01.000
add slower-o.pkg > /dev/null; add p.pkg > /dev/null
touch "$work/net-down" # the service also closes its socket now, until the network is back (rest mode)
for _ in $(seq 100); do grep -q '^end slower-o.pkg' "$con/console.log" && break; sleep 0.1; done
sleep 1
check "queue: without a network the next one waits, and nothing is started for it" test "$(began)" = 'slower-o.pkg '
check "queue: ... and it says what it waits for" grep -rq 'Waiting for the network\.' "$app" --include='*install*' --include='*stream*'
rm "$work/net-down"
check "queue: ... it starts by itself when the network is back" wait_q p.pkg installed 15

fi

if [[ $DM_PART == result ]]; then
# ---------- how the console says it went ----------
no_early_end() { # NAME: it is never called done, or nearly, before its bytes are there; then it installs
    local s end=$((SECONDS + 20))
    while ((SECONDS < end)); do
        s=$(get streams | python3 -I -c "import json,sys; print(next((x['install'] + ' ' + str(int(x['served'] >= x['size'] * 0.9)) for x in json.load(sys.stdin)['streams'] if x['name']==sys.argv[1]), 'none'))" "$1")
        case $s in 'installed 1') return 0;; 'installed 0' | 'finishing 0' | failed*) echo "     $s"; return 1;; esac
        sleep 0.05
    done
    echo "     $s"; return 1
}
fresh
mkpkg early-slow.pkg PPSA71050 base 01.000 $S; mkpkg norecord.pkg PPSA71051 base 01.000; mkpkg error.pkg PPSA71052 base 01.000
mkpkg stale-slow.pkg PPSA71053 base 01.000 $S; mkpkg gone.pkg PPSA71054 base 01.000
add early-slow.pkg > /dev/null
check "result: an early playable is not finished" no_early_end early-slow.pkg
mkrec PPSA71053 base 01.000
add stale-slow.pkg already_installed > /dev/null
check "result: a reinstall is not finished by the old copy's status" no_early_end stale-slow.pkg
add norecord.pkg > /dev/null
check "result: while it is being confirmed it is finishing" wait_q norecord.pkg finishing 5
check "result: finished and not in the records is unconfirmed" wait_q norecord.pkg unconfirmed 10
check "result: ... and says so" test "$(q norecord.pkg error)" = 'Sent to the PS5, but the result could not be confirmed.'
add error.pkg > /dev/null
check "result: an error shows its code" bash -c "$(declare -f q get wait_q); base=$base; wait_q error.pkg failed 10 && [[ \$(q error.pkg error) == 'The PS5 reported error 80990015.' ]]"
add gone.pkg > /dev/null
check "result: a task that is gone once it is done is installed" wait_q gone.pkg installed 10

# ---------- the helper and the service come and go ----------
fresh
mkpkg drop-slow.pkg PPSA71060 base 01.000 $S; mkpkg hang.pkg PPSA71061 base 01.000; mkpkg p.pkg PPSA71062 base 01.000; mkpkg hang2.pkg PPSA71063 base 01.000
n=$(lines "$con/loader.log")
add drop-slow.pkg > /dev/null
check "helper: a dropped connection is followed by a new helper, and the install finishes" wait_q drop-slow.pkg installed 15
check "helper: ... one new helper, one install" bash -c "[[ $(lines "$con/loader.log") == $((n + 1)) && \$(grep -c '^install ' '$con/console.log') == 1 ]]"
add hang.pkg > /dev/null; add p.pkg > /dev/null
check "helper: a hung call fails that install, and the next one goes" bash -c "$(declare -f q get wait_q); base=$base; wait_q p.pkg installed 15 && wait_q hang.pkg failed 1"
check "helper: ... in these words" test "$(q hang.pkg error)" = "The PS5's installer did not answer."
add hang2.pkg > /dev/null
wait_q hang2.pkg starting 5 || true
for _ in $(seq 30); do grep -q '^install hang2' "$con/console.log" && break; sleep 0.1; done
stop_app; start_app
check "restart: an install that was starting is not sent twice" bash -c "$(declare -f q get wait_q); base=$base; wait_q hang2.pkg failed 5 && sleep 1 && [[ \$(grep -c '^install hang2' '$con/console.log') == 1 ]]"
fresh
mkpkg slow-r.pkg PPSA71064 base 01.000 $S; mkpkg s.pkg PPSA71065 base 01.000
add slow-r.pkg > /dev/null; add s.pkg > /dev/null
wait_q slow-r.pkg installing 5 || true
stop_app; stop_loader; start_app
check "helper: without the loader the rest waits and says so" bash -c "for i in \$(seq 150); do [[ \$(curl -s $base/api/streams) == *'The payload loader (port 9021) is not running.'* ]] && exit 0; sleep 0.1; done; exit 1"
r=$(add p.pkg already_installed)
check "helper: without it nothing new is added, and it says so" test "$(status_of "$r") $(field_of "$r" "d['code']")" = '503 no_helper'
start_loader
check "helper: ... and goes on when the loader is back" wait_q s.pkg installed 40

# ---------- Stop ----------
fresh
mkrec PPSA71070 base 01.000
mkpkg slow-up.pkg PPSA71070 patch 01.002 $S; mkpkg slow-new.pkg PPSA71071 base 01.000 $S; mkpkg slow-again.pkg PPSA71070 base 01.000 $S; mkpkg t.pkg PPSA71072 base 01.000
gone_q() { for _ in $(seq 100); do [[ $(q "$1" install) == none ]] && return 0; sleep 0.1; done; return 1; }
stop_running() { # NAME [ACCEPT]
    add "$1" "${2:-}" > /dev/null
    wait_q "$1" installing 10 && post stream/remove -d id="$(qid "$1")" -d force=1 > /dev/null && gone_q "$1"
}
check "stop: a running update is stopped and leaves the list" stop_running slow-up.pkg
check "stop: a reinstall too" stop_running slow-again.pkg already_installed
check "stop: neither sends cancel, which can remove the installed game" bash -c "! grep -q '^cancel' '$con/console.log'"
check "stop: a new full game is stopped" stop_running slow-new.pkg
check "stop: ... and its task on the console is cancelled" bash -c "[[ \$(grep -c '^cancel UP0000-PPSA71071' '$con/console.log') == 1 ]]"
add t.pkg > /dev/null
check "stop: the next one installs after that" wait_q t.pkg installed 15

check "no link is in the queue's file or the logs beyond the hoster's own" bash -c "test -s '$app/install-queue.tsv' && ! grep -rq 'rdpkg' '$app' '$work/app.log'"
check "queue: its file has no leftover temporary one" test ! -e "$app/install-queue.tsv.tmp"

fi

if [[ $DM_PART == reads || $DM_PART == away || $DM_PART == speed || $DM_PART == pace || $DM_PART == servers || $DM_PART == stall || $DM_PART == tune ]]; then
# ---------- one install after another through every provider ----------
ins_state() { get streams | jq_ "[x['install']+' '+x['status']+' '+x['content_id']+' '+x['error'] for x in d['streams'] if x['id']=='${1:0:8}'][0]"; }
wait_install() { # token, wanted state prefix, seconds
    for _ in $(seq $(($3 * 5))); do [[ $(ins_state "$1") == $2* ]] && return 0; sleep 0.2; done
    ins_state "$1"; return 1
}
token() { jq_ 'd.get("token", "")' <<<"$1"; }
M=1048576
local_url() { echo "http://127.0.0.1:$mport/local/$1"; }
fi
if [[ $DM_PART == reads || $DM_PART == servers || $DM_PART == stall || $DM_PART == tune ]]; then
sign_in() { # PROVIDER, ITS NAME IN /control, THE FILE WITH ITS KEY: approved on the site at once
    post signin -d provider=$1 > /dev/null; sleep 0.5; ctl "$2_signin=approved"
    for _ in $(seq 50); do [[ -e $app/$3 ]] && return; sleep 0.1; done
    echo "no sign-in to $1" >&2; exit 1
}
sign_in premiumize pm premiumize-token.txt
sign_in torbox tb torbox-key.txt
fi
if [[ $DM_PART == reads ]]; then
mkpkg pmgame.pkg PPSA71101 base 01.000 $((16 * M)); ctl pm_file=pmgame.pkg
mtok=$(token "$(post install -d kind=pmfile --data-urlencode url=f2 -d name=pmgame.pkg)")
check "install: a Premiumize cloud file installs" wait_install "$mtok" installed 60
check "install: its bytes are exact" grep -q "^pmgame.pkg ok $((16 * M))$" "$con/installs.txt"
mkpkg game.pkg PPSA71102 base 01.000 $((60 * M))
itok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url game.pkg)?drop=3000000" -d name=game.pkg)")
check "install: a link of a server that keeps dropping installs" wait_install "$itok" installed 60
check "install: ... with every byte right" grep -q "^game.pkg ok $((60 * M))$" "$con/installs.txt"
check "install: content id from the console" has "$(ins_state "$itok")" 'UP0000-PPSA71102_00-FIXTURE000000000'
post stream/remove -d id="${itok:0:8}" > /dev/null
check "install: removed from the list" lacks "$(get streams)" "${itok:0:8}"
mkpkg movie.pkg PPSA71103 base 01.000 $((60 * M)); ctl tb_file=movie.pkg
ttok=$(token "$(post install -d kind=torrents -d id=101 -d file_id=0 -d name=movie.pkg)")
check "install: a TorBox file installs too" wait_install "$ttok" installed 60
check "install: TorBox bytes exact" grep -q "^movie.pkg ok $((60 * M))$" "$con/installs.txt"
# What was read ahead is a lot of memory: it goes when the install ends, and the next one has a place.
reader_gone() { for _ in $(seq 30); do grep -q "stream ${1:0:8}: read-ahead stopped" "$work/app.log" && return 0; sleep 0.1; done; return 1; }
check "install: one that has ended keeps nothing read ahead" reader_gone "$ttok"
for i in $(seq 12); do mkpkg many$i.pkg PPSA$((71300 + i)) base 01.000 $((3 * M)); add many$i.pkg > /dev/null; done
states() { get streams | jq_ "' '.join(sorted(x['install'] for x in d['streams'] if x['name'].startswith('$1')))"; }
settled() { for _ in $(seq 300); do [[ $(states $1) == *waiting* || $(states $1) == *ing* ]] || return 0; sleep 0.2; done; return 1; }
settled many || true
check "install: twelve packages in a row all install" test "$(states many)" = "$(printf 'installed %.0s' $(seq 12) | sed 's/ $//')"
# Every place taken by something else that is being read: the install waits for one.
fresh
mkpkg film.pkg PPSA71400 base 01.000 $((30 * M)); mkpkg late.pkg PPSA71401 base 01.000
films=()
for i in $(seq 8); do
    u=$(post stream -d kind=url --data-urlencode "url=$(local_url film.pkg)?rate=300000&n=$i" | jq_ 'd["url"]')
    curl -s -m 60 -o /dev/null "$u" & films+=($!)
done
sleep 1
add late.pkg > /dev/null
waits_for_a_place() { for _ in $(seq 40); do [[ "$(q late.pkg install) $(q late.pkg error)" == 'waiting Waiting for another stream to end.' ]] && return 0; sleep 0.2; done; return 1; }
check "install: without a free place it waits, and says so" waits_for_a_place
kill ${films[@]} 2>/dev/null || true
check "install: ... and goes when there is one" wait_q late.pkg installed 25
# Before an install: the server the link names has not got the file yet, another one has.
mkpkg se-tb.pkg PPSA71121 base 01.000; ctl tb_file=se-tb.pkg; ctl local_host=127.0.0.1:$mport
ctl "tb_servers=127.0.0.1:$mport@52.37,4.9+0.0.0.0:$mport@50.1,8.7&local_refuse=404:99@127.0.0.1"
r=$(post install/check -d kind=torrents -d id=101 -d file_id=0 -d name=se-tb.pkg)
check "install: a TorBox server that keeps saying 404 before an install is left for one that has the file" test "$(jq_ "d['ok'], d.get('title_id'), d.get('error')" <<<"$r")" = "True PPSA71121 None"
ctl local_refuse=0:0
fi

if [[ $DM_PART == servers || $DM_PART == stall || $DM_PART == tune ]]; then
saw() { # NAME WHAT: what the servers saw of the big requests for that file
    curl -s "http://127.0.0.1:$mport/control/ranges?name=$1" | python3 -I -c "
import json, sys
M = 1 << 20
rows = [r for r in json.load(sys.stdin)['ranges'] if r[4] - r[3] >= M]
# not the file's end, nor the 16 MiB before the installer's second read, asked for by themselves when that one comes first
sizes = sorted({(r[4] - r[3] + 1) // M for r in rows if 20 * M < r[4] < max(x[4] for x in rows)})
most = max(sum(1 for x in rows if x[5] <= r[5] < (x[6] or 9e99)) for r in rows)
connections = len({r[2] for r in rows})
print($2)"
}
size=$((300 * M))
saw_is() { # NAME WHAT WANTED
    local r; r=$(saw "$1" "$2"); [[ $r == "$3" ]] && return 0; echo "     $1: $r"; return 1
}
one_of() { # NAME FORM...: installs that package of a service, 60 MB/s a connection
    local name=$1 t; shift
    t=$(token "$(post install -d name="$name" "$@")")
    wait_install "$t" installed 60 && grep -q "^$name ok $size$" "$con/installs.txt"
}
fi

if [[ $DM_PART == servers ]]; then
# How each service's servers are asked: the connections and request sizes measured best for them (src/stream.c).
mkpkg sv-any.pkg PPSA71113 base 01.000 $size
ctl tb_file=sv-tb.pkg; ctl pm_file=sv-pm.pkg
size=$((1200 * M)); for n in tb:71110 pm:71111; do mkpkg sv-${n%:*}.pkg PPSA${n#*:} base 01.000 $size; done; ctl local_rate=40000000 # more than TorBox is asked for at once
check "servers: a TorBox package installs, every byte right" one_of sv-tb.pkg -d kind=torrents -d id=101 -d file_id=0
check "servers: TorBox gets 16 connections and requests of 32 to 64 MiB, the longer the further ahead" \
    saw_is sv-tb.pkg 'most, sizes[0], sizes[-1]' '16 32 64'
check "servers: a connection is kept for the next request" saw_is sv-tb.pkg 'connections, len(rows) > 20' '16 True'
check "servers: a Premiumize package installs, every byte right" one_of sv-pm.pkg -d kind=pmfile -d url=f2
check "servers: Premiumize gets 8 connections and requests of 128 MiB" saw_is sv-pm.pkg 'most, sizes' '8 [128]'
size=$((600 * M)); ctl local_rate=60000000; mkpkg sv-rd.pkg PPSA71112 base 01.000 $size
check "servers: a Real-Debrid package installs, every byte right" one_of sv-rd.pkg -d kind=rd -d url=${RDP}sv-rd.pkg
check "servers: Real-Debrid gets 8 connections and requests of 32 to 64 MiB, the longer the further ahead" \
    saw_is sv-rd.pkg 'most, sizes[0], sizes[-1], len(sizes) > 4' '8 32 64 True'
printf 'ad-test-key' > "$app/alldebrid-key.txt"; mkpkg sv-ad.pkg PPSA71117 base 01.000 $size; ctl ad_file=sv-ad.pkg
check "servers: an AllDebrid package installs, every byte right" one_of sv-ad.pkg -d kind=ad -d url=https://alldebrid.com/f/GAME
check "servers: AllDebrid starts with 4 connections, with requests of 32 to 64 MiB" saw_is sv-ad.pkg 'most, sizes[0], 32 < sizes[-1] <= 64' '4 32 True'
size=$((300 * M))
check "servers: a package of any other server installs, every byte right" one_of sv-any.pkg -d kind=url --data-urlencode "url=$(local_url sv-any.pkg)"
check "servers: any other gets 6 connections and requests from 4 MiB, longer further ahead, 32 at most" saw_is sv-any.pkg 'most, sizes[0], 4 < sizes[-1] <= 32' '6 4 True'

# Not one request more than TorBox takes: 32 at once, then two a second.
url=$(post stream -d kind=torrents -d url=101:0 | jq_ 'd["url"]')
asks=$(python3 -I - "$url" "$mport" <<'EOF'
import json, sys, time, urllib.request
from concurrent.futures import ThreadPoolExecutor
def read(i):
    at = i * 1000000
    urllib.request.urlopen(urllib.request.Request(sys.argv[1], headers={"Range": "bytes=%d-%d" % (at, at + 65535)}), timeout=30).read()
t0 = time.time()
with ThreadPoolExecutor(6) as pool: list(pool.map(read, range(38)))
rows = [r for r in json.load(urllib.request.urlopen("http://127.0.0.1:%s/control/ranges?name=sv-tb.pkg" % sys.argv[2]))["ranges"] if r[5] >= t0 and r[4] - r[3] == 65535]
at_once = sum(1 for r in rows if r[5] - rows[0][5] < 0.45)
print(len(rows), 28 <= at_once <= 33, 2 <= rows[-1][5] - rows[0][5] <= 5)
EOF
)
check "servers: 32 requests at once at most, then two a second ($asks)" test "$asks" = '38 True True'

# A TorBox server that takes no connection any more: the same file from the nearest other one that has it. These are all the
# one mock under other names: localhost is nearest but its file is a byte short, 127.0.0.1:2 is in Australia.
size=$((800 * M)) # more than is asked for at once
ctl local_rate=8000000; ctl local_host=127.0.0.1:$mport; ctl local_short=localhost
ctl "tb_servers=127.0.0.1:$mport@52.37,4.9+localhost:$mport@52.4,4.9+127.0.0.1:2@-33.9,151.2+0.0.0.0:$mport@50.1,8.7"
mkpkg sw-tb.pkg PPSA71114 base 01.000 $size; ctl tb_file=sw-tb.pkg
wtok=$(token "$(post install -d kind=torrents -d id=101 -d file_id=0 -d name=sw-tb.pkg)")
wait_install "$wtok" installing 10 || true
sleep 1; ctl local_dead=127.0.0.1
check "servers: a TorBox server that refuses is passed over for the nearest other one, and the install finishes" wait_install "$wtok" installed 30
check "servers: ... every byte right" grep -q "^sw-tb.pkg ok $size$" "$con/installs.txt"
check "servers: ... and one with a file of another size is not used" \
    saw_is sw-tb.pkg 'sorted({r[1] for r in rows}), sum(r[1] == "localhost" for r in rows) <= 16' "['0.0.0.0', '127.0.0.1', 'localhost'] True"
check "servers: ... never one on the other side of the world" lacks "$(cat "$work/app.log")" '127.0.0.1:2'
size=$((100 * M)); mkpkg sx-tb.pkg PPSA71115 base 01.000 $size; ctl tb_file=sx-tb.pkg
check "servers: a new link to the refused server goes to the other one at once" one_of sx-tb.pkg -d kind=torrents -d id=101 -d file_id=0
mkpkg sy-any.pkg PPSA71116 base 01.000 $size; ctl local_dead=none
ytok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url sy-any.pkg)" -d name=sy-any.pkg)")
wait_install "$ytok" installing 10 || true
sleep 0.5; ctl local_dead=127.0.0.1; sleep 2; ctl local_dead=none
check "servers: a link that is not TorBox's waits for its own server and finishes" wait_install "$ytok" installed 30
check "servers: ... no other server is asked for it" saw_is sy-any.pkg 'sorted({r[1] for r in rows})' "['127.0.0.1']"
fi

if [[ $DM_PART == stall ]]; then
# What went wrong on a console on 2026-12-26 in the middle of an install from TorBox.
size=$((800 * M)); ctl local_rate=8000000; ctl local_host=127.0.0.1:$mport
ctl "tb_servers=127.0.0.1:$mport@52.37,4.9+localhost:$mport@52.4,4.9+0.0.0.0:$mport@0,0"
# The server fails and the nearest other one does not have the file: on to the next, which has no place of its own (0,0).
mkpkg sm-tb.pkg PPSA71118 base 01.000 $size; ctl tb_file=sm-tb.pkg; ctl local_missing=localhost
mtok=$(token "$(post install -d kind=torrents -d id=101 -d file_id=0 -d name=sm-tb.pkg)")
wait_install "$mtok" installing 10 || true
sleep 1; ctl local_dead=127.0.0.1
check "stall: a TorBox server without the file is left for one that has it" wait_install "$mtok" installed 30
check "stall: ... every byte right" grep -q "^sm-tb.pkg ok $size$" "$con/installs.txt"
links=$(grep -c ': new direct link' "$work/app.log" || true)
check "stall: ... and TorBox is not asked for link after link ($links)" test "$links" -le 4
ctl local_dead=none; ctl local_missing=none
# One connection that crawls, among others that are fast: what it holds is asked for again, the rest does not wait for it.
mkpkg sb-tb.pkg PPSA71120 base 01.000 $size; ctl tb_file=sb-tb.pkg; ctl local_crawl=100000
check "stall: a connection that crawls at the start does not hold up the install" one_of sb-tb.pkg -d kind=torrents -d id=101 -d file_id=0
mkpkg sc-tb.pkg PPSA71119 base 01.000 $size; ctl tb_file=sc-tb.pkg
ctok=$(token "$(post install -d kind=torrents -d id=101 -d file_id=0 -d name=sc-tb.pkg)")
wait_install "$ctok" installing 10 || true
sleep 1; ctl local_crawl=100000
check "stall: ... nor one that crawls with the end of the file" wait_install "$ctok" installed 30
check "stall: ... every byte right" grep -q "^sc-tb.pkg ok $size$" "$con/installs.txt"
crawls=$(grep -c 'came to a crawl' "$work/app.log" || true)
check "stall: ... and only what those two held is asked for again ($crawls)" test $((crawls >= 2 && crawls <= 4)) = 1
fi

if [[ $DM_PART == tune ]]; then
# Never more connections than were measured without a refusal; fewer when the server does not take them, and then more again
# as long as that is faster.
tu() { size=$(($3 * M)); mkpkg tu-$1.pkg PPSA$2 base 01.000 $size; } # NAME TITLE MiB: well over the 1 GiB that is read ahead, to have time to tell
tu far 71120 1600
said() { grep -cE "$1" "$work/app.log" || true; } # how often the log says so
last() { # NAME: the most requests at once among the last of them
    curl -s "http://127.0.0.1:$mport/control/ranges?name=$1" | python3 -I -c "
import json, sys
rows = sorted((r for r in json.load(sys.stdin)['ranges'] if r[4] - r[3] >= 1 << 20), key=lambda r: r[5])
# The stand-in notes the end of a request a moment after its last byte: the next one may have started by then
print(max(sum(1 for x in rows if x is r or x[5] <= r[5] < (x[6] or 9e99) - .1) for r in rows[-4:]))"
}
ctl tb_file=tu-far.pkg; ctl local_rate=5000000
check "tune: a package installs over slow connections, every byte right" one_of tu-far.pkg -d kind=torrents -d id=101 -d file_id=0
check "tune: ... never with more of them than were measured to be safe, also where more would be faster" saw_is tu-far.pkg most 16
tu few 71122 900; ctl local_rate=20000000; ctl local_most=5; ctl pm_file=tu-few.pkg
check "tune: a server that takes 5 connections still gets the package across" one_of tu-few.pkg -d kind=pmfile -d url=f2
check "tune: ... with fewer than it starts with" test "$(last tu-few.pkg)" -le 5
refused=$(curl -s "http://127.0.0.1:$mport/control/refused")
check "tune: ... and it is not asked for more over and over (refused: $refused)" test "$refused" -le 12
# Small enough to end before the next try with more, which comes 12 rounds after one that brought nothing
tu one 71123 1300; ctl local_most=0; ctl local_rate=0; ctl local_total=90000000; ctl pm_file=tu-one.pkg
check "tune: the next package from there installs too" one_of tu-one.pkg -d kind=pmfile -d url=f2
check "tune: ... asked with that few at once (4 connections)" test "$(said 'read-ahead started, 4 connections to Premiumize')" = 1
check "tune: ... with more once, not again and again when that is no faster" test "$(said 'connections 4 -> 6: .* MB/s, no faster')" = 1
check "tune: ... and with as many as before after that" test "$(last tu-one.pkg)" -le 4
tu back 71124 1800; ctl local_total=0; ctl local_rate=15000000; ctl pm_file=tu-back.pkg
check "tune: a package installs from there when more is faster again" one_of tu-back.pkg -d kind=pmfile -d url=f2
check "tune: ... with more of them, step by step" test "$(said 'connections (4 -> 6|6 -> 8): .* MB/s, faster')" = 2
check "tune: ... and never more than were measured to be safe" saw_is tu-back.pkg most 8
fi

if [[ $DM_PART == speed ]]; then
# Progress and speed move while it installs (not only when each 18 MiB request ends).
mkpkg smooth.pkg PPSA71105 base 01.000 $((24 * M))
stok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url smooth.pkg)?rate=2000000" -d name=smooth.pkg)")
samples=""
for _ in $(seq 10); do
    sleep 0.5
    samples+="$(get streams | jq_ "[str(x['served'])+':'+str(int(x['speed'])) for x in d['streams'] if x['id']=='${stok:0:8}'][0]") "
done
smooth() {
    python3 -I - "$1" <<'EOF'
import sys
pts = [tuple(map(int, p.split(":"))) for p in sys.argv[1].split()]
served = [p[0] for p in pts]
steps = [b - a for a, b in zip(served, served[1:]) if b > a]
# counted while a request runs: steps smaller than one whole 18 MiB installer request, and a speed shown
sys.exit(0 if len(steps) >= 2 and any(x < 18 * 1048576 for x in steps) and any(p[1] > 0 for p in pts) else 1)
EOF
}
check "install: progress grows smoothly and speed is shown ($samples)" smooth "$samples"
check "install: slow one finishes" wait_install "$stok" installed 90
# What a slow install was waiting for, in the log: the server, the receive buffer, and how much of the time the thread worked,
# how much of that it had a processor, and whether the title was open.
measured() {
    local l; l=$(grep "stream ${stok:0:8}: read-ahead stopped" "$app/log.txt" | tail -1)
    [[ $l =~ from\ 127\.0\.0\.1,\ receive\ buffer\ [1-9][0-9]*\ KiB ]] && [[ $l =~ working\ ([0-9]+)%,\ on\ a\ processor\ ([0-9]+)% ]] &&
        ((BASH_REMATCH[1] <= 100 && BASH_REMATCH[2] <= 100)) && [[ $l =~ app\ (open|closed) ]]
}
for _ in $(seq 100); do grep -q "stream ${stok:0:8}: read-ahead stopped" "$app/log.txt" && break; sleep 0.1; done
check "install: the log says what its speed came from" measured
# A server restart in the middle: progress carries on from where it was, and the install still finishes.
mkpkg restart.pkg PPSA71106 base 01.000 $((70 * M))
rtok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url restart.pkg)?rate=4000000" -d name=restart.pkg)")
served_of() { get streams | jq_ "[x['served'] for x in d['streams'] if x['id']=='${1:0:8}'][0]"; }
for _ in $(seq 100); do (( $(served_of "$rtok") > 20 * M )) && break; sleep 0.2; done
sleep 1
before=$(served_of "$rtok")
stop_app; start_app
after=$(served_of "$rtok")
check "install: progress kept across a restart ($before -> $after)" test "$after" -ge $((before - 8 * M))
check "install: finishes after the restart" wait_install "$rtok" installed 120
check "install: bytes exact across the restart" grep -q "^restart.pkg ok $((70 * M))$" "$con/installs.txt"
check "restart: ... and it was sent once" test "$(grep -c '^install restart.pkg\|^install.*PPSA71106' "$con/console.log")" = 1
fi

if [[ $DM_PART == pace ]]; then
# How many connections are at work, and what an install waits for: the download, or the PS5.
said() { get streams | jq_ "[str(x.get('$2')) for x in d['streams'] if x['id']=='${1:0:8}'][0]"; } # TOKEN FIELD
measured() { for _ in $(seq 120); do [[ $(said "$1" speed_ok) == True ]] && return 0; sleep 0.25; done; return 1; }
busy() { local most=0 n; for _ in $(seq 8); do n=$(said "$1" conns_busy); ((n <= most)) || most=$n; sleep 0.15; done; echo "$most"; } # the most at once
gone() { for _ in $(seq 75); do [[ $(get streams) == *"${1:0:8}"* ]] || return 0; sleep 0.2; done; return 1; }
mkpkg slowline.pkg PPSA71601 base 01.000 $((400 * M))
dtok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url slowline.pkg)?rate=2000000" -d name=slowline.pkg)")
wait_install "$dtok" installing 20 || true
check "pace: nothing is said before it is measured" test "$(said "$dtok" pace)" = ""
measured "$dtok" || true
check "pace: a slow server: all of its connections are at work" test "$(busy "$dtok") of $(said "$dtok" conns)" = "6 of 6"
check "pace: ... and the install waits for the download" test "$(said "$dtok" pace)" = download
post stream/remove -d id="${dtok:0:8}" -d force=1 > /dev/null; gone "$dtok" || true
mkpkg slowpull.pkg PPSA71602 base 01.000 $((900 * M))
stok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url slowpull.pkg)" -d name=slowpull.pkg)")
wait_install "$stok" installing 20 || true
measured "$stok" || true
check "pace: a slow PS5: half of the connections or more have nothing to do" test "$(busy "$stok")" -le 3
check "pace: ... with a lot ready for it" test "$(said "$stok" ahead)" -ge $((256 * M))
check "pace: ... and the install waits for the PS5" test "$(said "$stok" pace)" = ps5
post stream/remove -d id="${stok:0:8}" -d force=1 > /dev/null; gone "$stok" || true
mkpkg over.pkg PPSA71603 base 01.000 $((8 * M))
otok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url over.pkg)" -d name=over.pkg)")
wait_install "$otok" installed 30 || true
idle() { for _ in $(seq 50); do [[ "$(said "$otok" conns) $(said "$otok" conns_busy) $(said "$otok" pace)" == "0 0 " ]] && return 0; sleep 0.2; done; return 1; }
check "pace: one that has ended has no connections and waits for nothing" idle
fi
if [[ $DM_PART == away ]]; then
mkpkg partial.pkg PPSA71104 base 01.000 $((8 * M))
ptok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url partial.pkg)" -d name=partial.pkg)")
check "install: a PS5 that stops pulling shows as failed" wait_install "$ptok" failed 60
check "install: the failure says why" has "$(get streams)" 'stopped downloading the package'
# Cancelled on the PS5: the installer hangs up mid-transfer and never comes back.
mkpkg cancel.pkg PPSA71107 base 01.000 $((80 * M))
ctok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url cancel.pkg)" -d name=cancel.pkg)")
check "install: a cancel on the PS5 shows as stopped" wait_install "$ctok" stopped 30
check "install: says it stopped on the PS5" has "$(get streams)" 'stopped on the PS5'
post stream/remove -d id="${ctok:0:8}" > /dev/null
check "install: a stopped one can be removed" lacks "$(get streams)" "${ctok:0:8}"
# Stop from the page: a running install is refused without force, stopped and removed with it.
mkpkg stopme.pkg PPSA71108 base 01.000 $((60 * M))
xtok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url stopme.pkg)?rate=500000" -d name=stopme.pkg)")
wait_install "$xtok" installing 20 || true
sleep 1
r=$(post stream/remove -d id="${xtok:0:8}")
check "install: a running one is not removed without Stop" has "$r" 'use Stop'
post stream/remove -d id="${xtok:0:8}" -d force=1 > /dev/null
gone_soon() { for _ in $(seq 75); do [[ $(get streams) == *"$1"* ]] || return 0; sleep 0.2; done; return 1; }
check "install: Stop removes it" gone_soon "${xtok:0:8}"
check "install: after Stop its URL is refused" test "$(curl -s -o /dev/null -w '%{http_code}' -r 0-99 "$base/stream/$xtok/stopme.pkg")" = 404
r=$(post install -d kind=nope --data-urlencode "url=http://x/y.pkg")
check "install: a bad kind is refused" has "$r" 'kind must be'
# A reinstall whose end nobody saw: the records show the copy that was there before.
mkrec PPSA71109 base 01.000
mkpkg again.pkg PPSA71109 base 01.000 $((30 * M))
atok=$(token "$(post install -d kind=url --data-urlencode "url=$(local_url again.pkg)?rate=4000000" -d name=again.pkg -d accept=already_installed)")
wait_install "$atok" installing 20 || true
stop_loader; pkill -9 -f "$con/helper-" || true
curl -s -o /dev/null -r 0-$((30 * M - 1)) "$base/stream/$atok/again.pkg" # the PS5 goes on pulling
check "result: a reinstall is not called installed when the PS5 never said so" wait_install "$atok" unconfirmed 30
fi

if [[ $DM_PART == outage ]]; then
M=1048576
local_url() { echo "http://127.0.0.1:$mport/local/$1"; }
answers() { for _ in $(seq 60); do curl -s -m 1 "$base/api/status" > /dev/null && return 0; sleep 0.2; done; return 1; }
# The network goes for longer than a quiet install may take (6 s here): rest mode, or a cable.
mkpkg slow-game.pkg PPSA71201 base 01.000 $((60 * M)); mkpkg game-upd.pkg PPSA71201 patch 01.002; mkpkg other.pkg PPSA71202 base 01.000 $((8 * M))
post install -d kind=url --data-urlencode "url=$(local_url slow-game.pkg)?rate=3000000" -d name=slow-game.pkg > /dev/null
add game-upd.pkg > /dev/null; add other.pkg > /dev/null
wait_q slow-game.pkg installing 10 || true
sleep 1
touch "$work/net-down"; sleep 14; rm "$work/net-down"
answers || true
check "outage: the running install goes on, and what waits for it follows" bash -c "$(declare -f q get wait_q); base=$base; wait_q other.pkg installed 40 && wait_q game-upd.pkg installed 1 && wait_q slow-game.pkg installed 1"
check "outage: ... never two at once" one_at_a_time
check "outage: ... each sent once, in order" test "$(began)" = 'slow-game.pkg game-upd.pkg other.pkg '

fresh
mkpkg pause.pkg PPSA71210 base 01.000 $((8 * M)); mkpkg after.pkg PPSA71211 base 01.000
add pause.pkg > /dev/null; add after.pkg > /dev/null
check "pause: an install the PS5 still works on is not given up" bash -c "$(declare -f q get wait_q); base=$base; wait_q after.pkg installed 40 && wait_q pause.pkg installed 1"
check "pause: ... and the next one waited for it" one_at_a_time

fresh
mkpkg norecord-z.pkg PPSA71220 base 01.000
add norecord-z.pkg > /dev/null
wait_q norecord-z.pkg finishing 10 || true
kill -STOP $app_pid; sleep 7; kill -CONT $app_pid # rest mode while it is being confirmed
sleep 1.2
answers || true
check "rest mode: the time asleep does not count for the confirmation" bash -c "! grep -q 'unconfirmed' '$work/app.log'"
check "rest mode: ... which goes on after it" wait_q norecord-z.pkg unconfirmed 15

fi

if [[ $DM_PART == held ]]; then
M=1048576
mkpkg comeback.pkg PPSA71230 base 01.000 $((8 * M)); mkpkg cb-upd.pkg PPSA71230 patch 01.002
add comeback.pkg > /dev/null; add cb-upd.pkg > /dev/null
check "held: a game that hangs up holds its update" wait_q cb-upd.pkg held 15
check "held: ... which goes when the PS5 went on with the game after all" bash -c "$(declare -f q get wait_q); base=$base; wait_q cb-upd.pkg installed 30 && wait_q comeback.pkg installed 1"
mkpkg slow-q.pkg PPSA71241 base 01.000 $S; mkpkg refuse-h.pkg PPSA71240 base 01.000; mkpkg h-upd.pkg PPSA71240 patch 01.002
add slow-q.pkg > /dev/null; add refuse-h.pkg > /dev/null; add h-upd.pkg > /dev/null
wait_q h-upd.pkg held 15 || true
stays() { sleep 2.5; [[ $(q "$1" install) == "$2" ]]; }
check "held: an update stays held while its game is not there" stays h-upd.pkg held
mkrec PPSA71240 base 01.000
check "held: ... and goes when its game was installed another way" wait_q h-upd.pkg installed 20
fi

if [[ $DM_PART == sums ]]; then
# ---------- the checksums of a package, which the PS5 can ask for as CONTENT-ID.crc beside it ----------
local_url() { echo "http://127.0.0.1:$mport/local/$1"; }
stream_of() { post stream -d kind=url --data-urlencode "url=$(local_url $1)" -d "name=$1" | jq_ 'd["url"]'; }
sums_url() { echo "${1%/*}/$(jq_ 'd["content_id"]' < "$served/$2.json").crc"; }
mkpkg5 whole.pkg PPSA71501 base 01.000 table; mkpkg5 plain.pkg PPSA71502 base 01.000 plain; mkpkg5 cut.pkg PPSA71503 base 01.000 cut; mkpkg5 huge.pkg PPSA71505 base 01.000 huge; mkpkg four.pkg PPSA71504 base 01.000
u=$(stream_of whole.pkg) c=$(sums_url "$u" whole.pkg) n=$(wc -c < "$served/whole.pkg.table" | tr -d ' ')
heads() { curl -s -m 20 -o "$work/got" -D - "$@" | tr -d '\r' | grep -iE '^(HTTP|content-(range|length))' | cut -d' ' -f2- | tr '\n' '|'; }
check "sums: the PS5 gets the table that is in the package" test "$(heads -r 0-$((n - 1)) "$c")" = "206 Partial Content|$n|bytes 0-$((n - 1))/$n|"
check "sums: ... and not a byte of anything else" cmp -s "$work/got" "$served/whole.pkg.table"
check "sums: ... whole when it asks for no part" test "$(heads "$c")" = "200 OK|$n|"
check "sums: ... and a part when it asks for one" bash -c "[[ \$(curl -s -r 4-7 '$c' | xxd -p) == \$(xxd -p -s 4 -l 4 '$served/whole.pkg.table') ]]"
check "sums: a part past its end is refused" test "$(heads -r $n-$((n + 9)) "$c")" = "416 Range Not Satisfiable|0|bytes */$n|"
check "sums: HEAD says how large it is" test "$(curl -s -m 20 -I "$c" | tr -d '\r' | grep -i '^content-length')" = "Content-Length: $n"
check "sums: the package itself is served as before" bash -c "curl -s '$u' | cmp -s - '$served/whole.pkg'"
served_of() { get streams | jq_ "next(x['served'] for x in d['streams'] if x['name']=='$1')"; }
was=$(served_of whole.pkg); curl -s -o /dev/null "$c"
check "sums: they do not count as progress of the install" test "$(served_of whole.pkg)" = "$was"
for p in plain cut huge four; do
    check "sums: a package without a table ($p) has no such file" test "$(curl -s -m 20 -o /dev/null -w '%{http_code}' -r 0-15 "$(sums_url "$(stream_of $p.pkg)" $p.pkg)")" = 404
done
check "sums: the log says what the PS5 asked for and what it got" bash -c "grep -q 'UP0000-PPSA71501_00-FIXTURE000000000.crc (bytes=0-$((n - 1))): $n bytes' '$app/log.txt' && grep -q 'UP0000-PPSA71502_00-FIXTURE000000000.crc (bytes=0-15): there are none in this package' '$app/log.txt'"
curl -s -r 0-15 -o "$work/got" "${u%/*}/other.json"
check "sums: any other name gets the package, and the log has that name" bash -c "cmp -s <(head -c 16 '$served/whole.pkg') '$work/got' && grep -q 'bytes=0-15 .*, for other.json' '$app/log.txt'"
check "sums: ... which it does not have for the package's own name" bash -c "! grep -q 'for whole.pkg' '$app/log.txt'"
stop_app; start_app
check "sums: they are there after a restart too" bash -c "curl -s '$c' | cmp -s - '$served/whole.pkg.table'"
rm "$served/whole.pkg"
check "sums: a link that does not work is not a package without a table" test "$(curl -s -m 60 -o /dev/null -w '%{http_code}' "$c")" = 502

fresh
mkpkg5 asks.pkg PPSA71511 base 01.000 table; mkpkg5 bare.pkg PPSA71512 base 01.000 plain; mkpkg5 torn.pkg PPSA71513 base 01.000 cut
add asks.pkg > /dev/null; add bare.pkg > /dev/null
check "sums: an install that asks for them goes on with the right ones" wait_q asks.pkg installed 20
check "sums: ... and one of a package without them goes on too" wait_q bare.pkg installed 20
check "sums: ... both did ask" test "$(grep -c '^asked for' "$con/console.log")" = 2
r=$(add torn.pkg)
check "sums: a package that misses its end is not added before the player says so" test "$(status_of "$r") $(field_of "$r" "d['code'], d['needs_confirmation']") $(q torn.pkg install)" = "409 incomplete True none"
mkpkg badsums.pkg PPSA71514 base 01.000
add badsums.pkg > /dev/null
wait_q badsums.pkg failed 20 || true
check "sums: when the PS5 finds them wrong it is said in words" test "$(q badsums.pkg error)" = 'The PS5 found wrong data in this package (error 80B211CD). The file is probably damaged or incomplete.'
fi

echo
if ((fails)); then echo "$fails FAILED (logs in $work)"; exit 1; fi
[[ -n ${DM_KEEP:-} ]] && echo "kept $work" || rm -rf "$work"
