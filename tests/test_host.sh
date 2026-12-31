#!/usr/bin/env bash
# End-to-end test of the host build against tests/mock_torbox.py: signing in with a device code to each service,
# lists, folder picker, downloads (multi-connection, single connection without Range, broken connections,
# pause/resume, cancel, restart resume), Real-Debrid (token renewal, unrestricted links), Premiumize (the cloud,
# transfers, direct links), AllDebrid (its sign-in and account, torrents with their files, saved links, links it has to prepare first), the update check, title updates (a swap, refusals, rollback, waiting for the title,
# recovery after a crash), installing finished downloads through a stand-in for ShadowMountPlus (classification,
# the queue, folders and images, guards, delete after install, auto-install, the allow-list, the console's own
# installer without it), deleting downloaded files at the user's request (an Install item, a whole finished download, and what is refused),
# the health endpoint, the title header, the 404 at / (no page) and the release package (tools/package_title.py).
# Installing packages straight from their links is in tests/test_direct_install.sh.
#
#   tests/test_host.sh [PART...]    PART: accounts, signins, alldebrid, updates, files, space, installs, records, nosmp, delete, search (all of them without one)
#
# The parts do not depend on each other: they run at the same time, each with its own services, folders and ports.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
bin=$here/build/host/debrid-manager
[[ -x $bin ]] || "$here/build.sh" host
if [[ ${DM_PART:-} == '' ]]; then
    (($#)) || set -- accounts signins alldebrid updates files space installs records nosmp delete search
    out=$(mktemp -d "${TMPDIR:-/tmp}/torbox-test.XXXXXX")
    jobs=() failed=0
    for p; do DM_PART=$p bash "${BASH_SOURCE[0]}" > "$out/$p.log" 2>&1 & jobs+=($!); done
    trap 'kill ${jobs[@]} 2>/dev/null || true' INT TERM
    for i in "${!jobs[@]}"; do wait "${jobs[$i]}" || failed=$((failed + 1)); done
    for p; do echo "--- $p"; cat "$out/$p.log"; done
    rm -rf "$out"
    if ((failed)); then echo "$failed PART(S) FAILED"; exit 1; fi
    echo "all host checks passed"
    exit 0
fi
case $DM_PART in accounts) off=0;; updates) off=1000;; files) off=2000;; space) off=3000;; installs) off=4000;; records) off=5000;; delete) off=6000;; nosmp) off=7000;; signins) off=9000;; alldebrid) off=10000;; search) off=8000;; *) echo "no part $DM_PART" >&2; exit 1;; esac
work=$(mktemp -d "${TMPDIR:-/tmp}/torbox-test.XXXXXX")
off=$((off + ${DM_PORT_SHIFT:-0})) # a second checkout that runs its tests at the same time takes other ports
mport=$((18765 + off)) port=$((18080 + off))
base=http://127.0.0.1:$port
version=$(sed -n 's/^#define APP_VERSION "\(.*\)"/\1/p' "$here/src/app.h")
pids=()
cleanup() { for p in ${pids[@]+"${pids[@]}"}; do kill "$p" 2>/dev/null || true; done; wait 2>/dev/null || true; }
trap cleanup EXIT

mkdir -p "$work/served"
MOCK_DIR=$work/served python3 -E "$here/tests/mock_torbox.py" $mport > "$work/mock.log" 2>&1 &
pids+=($!)
smpport=$((18341 + off)) # a stand-in for ShadowMountPlus (title updates ask it to scan again)
python3 -I "$here/tests/fake_smp.py" $smpport "$work/smp.log" > "$work/smp-server.log" 2>&1 &
pids+=($!)
lport=$((18323 + off)) # a stand-in for the payload loader and, behind it, the console's own installer
python3 -I "$here/tests/fake_loader.py" $lport "$work" "$work/served" "$work/inst/user" "$work/inst/app.db" \
    "$work/app-inst/installer.key:$work/app-x/installer.key:$work/app-m3/installer.key" > "$work/console-out.log" 2>&1 &
pids+=($!)
mkdir -p "$work/inst/brew/PPSA83626/assets"
cp "$here/build/host/pkg-installer" "$work/inst/brew/PPSA83626/assets/pkg-installer.elf"
for _ in $(seq 50); do curl -s -o /dev/null http://127.0.0.1:$mport/ && break; sleep 0.1; done
app_env=(TORBOX_API_BASE=http://127.0.0.1:$mport/v1/api RD_API_BASE=http://127.0.0.1:$mport/rest/1.0 RD_OAUTH_BASE=http://127.0.0.1:$mport/oauth/v2
    PM_API_BASE=http://127.0.0.1:$mport PM_CLIENT_ID=pm-client-1 AD_API_BASE=http://127.0.0.1:$mport/ad AD_DELAYED_POLL_MS=300 DEBRID_SIGNIN_INTERVAL_MS=200 DEBRID_ACCOUNT_RETRY_MS=500
    KNABEN_API_BASE=http://127.0.0.1:$mport/knaben/v1 BTDIG_BASE=http://127.0.0.1:$mport/btdig
    BROWSE_API_BASE=http://127.0.0.1:$mport/browse
    TORBOX_UPDATE_URL=http://127.0.0.1:$mport/github/repositories/1515296719/releases?per_page=5 TORBOX_APP_DIR=$work/app TORBOX_DOWNLOADS=$work/dl
    TORBOX_ROOTS=$work TORBOX_PORT=$port TORBOX_LOW_SPEED_TIME=2 TORBOX_STALL_MS=4000 TORBOX_RETRY_MAX_MS=500 TORBOX_LEGACY_PORT=0
    DEBRID_LOADER_PORT=$lport DEBRID_INSTALL_CONFIRM_MS=2500 TORBOX_INSTALL_QUIET_MS=1500 TORBOX_INSTALL_STALL_MS=6000 TORBOX_INSTALL_CANCEL_MS=2000 TORBOX_INSTALL_SAVE_MS=300
    TORBOX_TEST_NET_DOWN_FILE=$work/net-down DEBRID_TEST_KILL_SOCKET_FILE=$work/kill-socket
    DEBRID_TEST_FREE_FILE=$work/free DEBRID_TEST_FS_FILE=$work/fs DEBRID_SPACE_RESERVE=0 DEBRID_TEST_OTHER_DRIVE=$work/drive2
    DEBRID_HOMEBREW_DIR=$work/homebrew DEBRID_SMP_PORT=$smpport DEBRID_TEST_TITLE_FAIL_VERIFY=$work/fail-verify
    DEBRID_TEST_TITLE_FAIL_MOVE_STAGED=$work/fail-move-staged DEBRID_TEST_TITLE_FAIL_MOVE_LIVE=$work/fail-move-live)
start_app() { # [VAR=value ...]: starts the app with the test's settings (and these extra ones)
    env "${app_env[@]}" ${1+"$@"} "$bin" >> "$work/app.log" 2>&1 &
    app_pid=$!
    pids+=($app_pid)
    for _ in $(seq 50); do curl -s "$base/api/status" > /dev/null && return; sleep 0.1; done
    echo "app did not start" >&2; exit 1
}
start_app

fails=0
check() { # name, condition-command...
    local name=$1; shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fails=$((fails + 1)); fi
}
get() { curl -s "$base/api/$1"; }
post() { local p=$1; shift; curl -s -H 'X-Debrid-Manager: 1' "$@" "$base/api/$p"; }
jq_() { python3 -I -c "import json,sys; d=json.load(sys.stdin); print($1)"; }
file_mode() {
    if [[ $(uname -s) == Darwin ]]; then stat -f %Lp "$1"; else stat -c %a "$1"; fi
}
export -f file_mode
export base mport # the helpers that run inside "bash -c" need these too
export -f post jq_
torbox_logged() { curl -s "$base/api/status" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["providers"]["torbox"]["logged_in"])'; }
export -f torbox_logged
pm_user() { curl -s "$base/api/status" | python3 -I -c 'import json,sys; u=json.load(sys.stdin)["providers"]["premiumize"]["user"]; print(u["name"], u["premium"], u["premium_until"])'; }
export -f pm_user
tb_app_name() { curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["tb_app"]'; }
export -f tb_app_name

check "there is no page: / answers 404" bash -c "[[ \$(curl -s -o $work/root.txt -w '%{http_code}' $base/) == 404 && \$(cat $work/root.txt) == 'not found' && \$(curl -s -o /dev/null -w '%{http_code}' -X POST $base/) == 404 ]]"
check "no web file is served any more" bash -c "for f in index.html app.js style.css qrcodegen.js favicon.svg release-notes.txt; do [[ \$(curl -s -o /dev/null -w '%{http_code}' $base/\$f) == 404 ]] || exit 1; done"
check "four services" bash -c "[[ \$(curl -s $base/api/status | python3 -I -c 'import json,sys; print(sorted(json.load(sys.stdin)[\"providers\"]))') == \"['alldebrid', 'premiumize', 'realdebrid', 'torbox']\" ]]"
check "not logged in at start" bash -c "[[ \$(curl -s $base/api/status | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"providers\"][\"torbox\"][\"logged_in\"])') == False ]]"
check "POST without app header refused" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -d provider=torbox $base/api/signin) == 403 ]]"
check "health: identity, protocol, pid and port" bash -c "curl -s $base/api/health | python3 -I -c 'import json,sys; d=json.load(sys.stdin); assert d[\"ok\"] is True and d[\"app\"]==\"Debrid Manager\" and d[\"version\"]==\"$version\" and d[\"protocol\"]==1 and d[\"pid\"]==$app_pid and d[\"port\"]==$port and d[\"mode\"]==\"host\" and d[\"uptime_s\"]>=0'"
check "health: answers within 50 ms" bash -c "[[ \$(curl -s -o /dev/null -w '%{time_total}' $base/api/health | python3 -I -c 'import sys; print(float(sys.stdin.read()) < 0.05)') == True ]]"
check "health: no title seen yet" bash -c "[[ \$(curl -s $base/api/health | jq_ 'd[\"title_seen_ms_ago\"]') == -1 ]]"
curl -s -H 'X-Debrid-Manager-Title: 2.0.0' "$base/api/health" > /dev/null
check "health: a request with the title header is noted" bash -c "[[ \$(curl -s $base/api/health | jq_ '0 <= d[\"title_seen_ms_ago\"] < 2000') == True ]]"
sleep 1
check "health: the title's age grows" bash -c "[[ \$(curl -s $base/api/health | jq_ '900 <= d[\"title_seen_ms_ago\"] < 3000') == True ]]"
check "health: the plain app header is not the title header" bash -c "curl -s -H 'X-Debrid-Manager: 1' $base/api/health > /dev/null; [[ \$(curl -s $base/api/health | jq_ 'd[\"title_seen_ms_ago\"] >= 900') == True ]]"
check "health: a boot id, the same on every call" bash -c "a=\$(curl -s $base/api/health | jq_ 'd[\"boot_id\"]'); b=\$(curl -s $base/api/health | jq_ 'd[\"boot_id\"]'); [[ -n \$a && \$a == \$b ]]"
lan_ip=$(python3 -I -c 'import socket
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
try:
    s.connect(("192.0.2.1", 9)); print(s.getsockname()[0])
except OSError:
    pass' 2>/dev/null || true)
if [[ -n $lan_ip && $lan_ip != 127.* ]]; then
    check "loopback only: refused on the network address $lan_ip" bash -c "! curl -s -m 2 -o /dev/null http://$lan_ip:$port/api/health"
else echo "skip loopback-only check: no non-loopback address"; fi
check "no key login any more" bash -c "[[ \$(post login -d provider=torbox --data-urlencode key=test-key-0000 -o /dev/null -w '%{http_code}') == 404 ]]"
check "unknown provider refused" bash -c "[[ \$(post signin -d provider=nope -o /dev/null -w '%{http_code}') == 400 ]]"
ctl() { curl -s "http://127.0.0.1:$mport/control?$1" > /dev/null; }
fetch() { # folder name [more curl args]: queues a file served from $work/served, prints the job id
    local folder=$1 name=$2; shift 2
    post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/$name" -d "name=$name" \
        --data-urlencode "folder=$folder" "$@" | jq_ 'd.get("id", d.get("error"))'
}
job_field() { get jobs | jq_ "([j for j in d['jobs'] if j['id']==$1] or [{}])[0].get('$2')"; }
wait_job() { # id, state, seconds
    for _ in $(seq $(($3 * 10))); do [[ $(job_field "$1" state) == "$2" ]] && return 0; sleep 0.1; done
    echo "     job $1 is $(job_field "$1" state): $(job_field "$1" err)"; return 1
}
wait_jobs() { # until no job is queued/starting/downloading, max $1 s
    for _ in $(seq $(($1 * 5))); do
        local j; j=$(get jobs) || j= # no answer (the socket is being reopened) says nothing about the jobs
        [[ $j == *'"jobs"'* ]] && ! grep -q '"state":"\(queued\|starting\|downloading\|unpacking\|moving\)"' <<<"$j" && return 0
        sleep 0.2
    done
    return 1
}
verify() { # file size: byte i must be i % 251
    python3 -I - "$1" "$2" <<'EOF'
import sys
path, size = sys.argv[1], int(sys.argv[2])
data = open(path, "rb").read()
pat = bytes(i % 251 for i in range(251 * 4096))
ok = len(data) == size and all(data[o:o + len(pat)] == pat[:len(data[o:o + len(pat)])] for o in range(0, len(data), len(pat)))
sys.exit(0 if ok else 1)
EOF
}
verify_later() { for _ in $(seq $(($3 * 10))); do [[ -e $1 ]] && break; sleep 0.1; done; verify "$1" "$2"; } # file size seconds
wait_status() { for _ in $(seq 50); do curl -s "$base/api/status" | grep -q "$1" && return 0; sleep 0.1; done; return 1; } # until the status holds this text (5 s)
page_up() { curl -s -m 2 "$base/api/status" | grep -q providers; }
acc() { get status | jq_ "d['providers']['$1'].get('$2')"; } # provider, field
user_name() { get status | jq_ "(d['providers']['$1']['user'] or {}).get('name')"; }
wait_is() { # wanted, seconds, command...: until the command prints it
    local want=$1 n=$2; shift 2
    for _ in $(seq $((n * 10))); do [[ $("$@") == "$want" ]] && return 0; sleep 0.1; done
    echo "     it is $("$@"), not $want"; return 1
}
sign() { get "signin?provider=$1" | jq_ "d.get('$2')"; } # provider, field
is() { [[ $1 == "$2" ]] || { echo "     it is $1, not $2"; return 1; }; }
again() { kill "$app_pid"; wait "$app_pid" 2>/dev/null || true; start_app; } # a service that knows nothing yet
sign_in() { ctl "$2_signin=approved"; post signin -d provider="$1" > /dev/null; wait_is True 10 sign "$1" finished; ctl "$2_signin=pending"; }

if [[ $DM_PART == accounts ]]; then
# ---------- signing in with a device code ----------
sign_state() { curl -s "$base/api/signin?provider=$1"; }
wait_signin() { # provider, wanted phase (as of the start of the answer), seconds
    for _ in $(seq $(($3 * 10))); do [[ $(sign_state "$1" | jq_ 'd["phase"]') == "$2"* ]] && return 0; sleep 0.1; done
    return 1
}
signin_phase() { sign_state "$1" | jq_ 'd["phase"]'; }
signin_logged() { sign_state "$1" | jq_ 'd["logged_in"]'; }
export -f sign_state signin_phase signin_logged
post signin -d provider=torbox > /dev/null
check "sign-in: TorBox is asked for a code" wait_signin torbox waiting 10
r=$(sign_state torbox)
check "sign-in: the code and TorBox's own page (code filled in) are shown" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"user_code\"]==\"123456\" and d[\"verification_url\"]==\"https://torbox.app/oauth/device?app=DebridManager&code=123456\" and \"tb-device\" not in sys.argv[1]' '$r'"
check "sign-in: TorBox is told the app's name" bash -c "[[ \$(tb_app_name) == DebridManager ]]"
check "sign-in: not logged in while the code waits" bash -c "! test -e $work/app/torbox-key.txt && [[ \$(signin_logged torbox) == False ]]"
post signin -d provider=torbox > /dev/null
check "sign-in: a second start does not restart a running one" wait_signin torbox waiting 10
post signin/cancel -d provider=torbox > /dev/null
check "sign-in: cancel stops it" bash -c "[[ \$(signin_phase torbox) == idle ]]"
ctl tb_signin=approved
sleep 1
check "sign-in: an approval after a cancel is not stored" test ! -e "$work/app/torbox-key.txt"
ctl tb_signin=denied
post signin -d provider=torbox > /dev/null
wait_signin torbox waiting 10 || true
check "sign-in: a code declined on the site stops with a reason" wait_signin torbox failed 10
r=$(sign_state torbox)
check "sign-in: the reason is readable" bash -c "grep -q 'declined on TorBox' <<<'$r'"
ctl tb_signin=pending
ctl tb_signin_fail=1
post signin -d provider=torbox > /dev/null
check "sign-in: no code from the service stops with a reason" wait_signin torbox failed 10
r=$(sign_state torbox)
check "sign-in: that reason is readable" bash -c "grep -q 'could not start the sign-in' <<<'$r'"
ctl tb_signin_fail=0
ctl tb_signin_evil=1
post signin -d provider=torbox > /dev/null
check "sign-in: asks again after a failure" wait_signin torbox waiting 10
r=$(sign_state torbox)
check "sign-in: a foreign address carrying the device code is never shown" bash -c "! grep -q 'evil.example\|tb-device' <<<'$r' && grep -q '\"verification_url\":\"https://tor.box/link\"' <<<'$r'"
ctl tb_signin_evil=0
ctl tb_signin=approved
check "sign-in: approved on the site" wait_signin torbox idle 10
check "sign-in: the key is stored with mode 600" bash -c "[[ $(file_mode $work/app/torbox-key.txt) == 600 ]] && [[ \$(signin_logged torbox) == True ]]"
check "sign-in: the account is shown" wait_status tester@example.com
check "key never in status" bash -c "! curl -s $base/api/status | grep -q test-key-0000"
check "device code never leaves the console" bash -c "! grep -rq 'tb-device-secret' $work/app/log.txt $work/app.log"
mkdir -p "$work/dl/sub1" "$work/dl/sub2"
check "folder picker lists dirs" bash -c "curl -s '$base/api/dirs?path=$work/dl' | grep -q '\"dirs\":\[\"sub1\",\"sub2\"\]'"
check "folder picker refuses outside roots" bash -c "curl -s '$base/api/dirs?path=/etc' | grep -q outside"
check "folder picker refuses dot-dot" bash -c "curl -s '$base/api/dirs?path=$work/dl/../..' | grep -q outside"
check "mkdir works" bash -c "curl -s -H 'X-Debrid-Manager: 1' --data-urlencode 'path=$work/dl/new/deep' $base/api/mkdir | grep -q ok && test -d $work/dl/new/deep"

post settings -d connections=6 -d parallel=2 > /dev/null
# Whole torrent (2 files, with folder structure), multi-connection.
post download -d kind=torrents -d id=101 -d file_id=0 --data-urlencode "folder=$work/dl/a" \
    --data-urlencode "subdir=Big Buck Bunny (test)" -d name=movie.mkv > /dev/null
# The same file while it is still on its way: a slow one, because a quick one may have finished before the second request comes
dup() { post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/20000000?rate=400000" -d name=dup.bin --data-urlencode "folder=$work/dl/dup"; }
id=$(dup | jq_ "d['id']")
check "duplicate refused" bash -c "grep -q 'already in the queue' <<<'$(dup)'"
post jobs/cancel -d "id=$id" > /dev/null
wait_job "$id" cancelled 10
post jobs/remove -d "id=$id" > /dev/null
post download -d kind=torrents -d id=101 -d file_id=1 --data-urlencode "folder=$work/dl/a" \
    --data-urlencode "subdir=Big Buck Bunny (test)/extras" -d name=poster.jpg > /dev/null
# Web download whose server drops every connection after 7 MiB.
post download -d kind=webdl -d id=201 -d file_id=5 --data-urlencode "folder=$work/dl/b" -d name=flaky.bin > /dev/null
# Direct link without Range support (single stream).
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000?norange=1" \
    --data-urlencode "folder=$work/dl/c" -d name=norange.bin > /dev/null
r=$(post download -d kind=url --data-urlencode "url=ftp://x/y" --data-urlencode "folder=$work/dl/c")
check "non-http link refused" bash -c "grep -q 'must start' <<<'$r'"
r=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/10" --data-urlencode "folder=/etc")
check "download folder outside roots refused" bash -c "grep -q 'not allowed' <<<'$r'"

# Server that allows only 2 parallel connections (answers 429 beyond): the other segments wait their turn.
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((64 * 1048576))?maxconn=2&rate=20000000" \
    --data-urlencode "folder=$work/dl/f" -d name=limited.bin > /dev/null
check "downloads finish" wait_jobs 120
check "movie.mkv content (6 connections)" verify "$work/dl/a/Big Buck Bunny (test)/movie.mkv" $((60 * 1048576))
check "poster.jpg in subfolder" verify "$work/dl/a/Big Buck Bunny (test)/extras/poster.jpg" $((3 * 1048576))
check "flaky.bin survived broken connections" verify "$work/dl/b/flaky.bin" $((40 * 1048576))
check "norange.bin single stream" verify "$work/dl/c/norange.bin" 5000000
want=$(python3 -I -c "import hashlib; print(hashlib.sha256(bytes(i % 251 for i in range(5000000))).hexdigest())")
check "sha256 endpoint" bash -c "curl -s '$base/api/sha256?path=$work/dl/c/norange.bin' | grep -q $want"
check "picker lists files" bash -c "curl -s '$base/api/dirs?path=$work/dl/c' | grep -q '\"files\":\[{\"name\":\"norange.bin\",\"size\":5000000}'"
check "limited.bin with a 2-connection server limit" verify "$work/dl/f/limited.bin" $((64 * 1048576))
check "no .part left" bash -c "! find $work/dl -name '*.part*' | grep -q ."

# Queue order: only queued jobs change places, the running one keeps its place.
post settings -d parallel=1 > /dev/null
qa() { post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/20000000?rate=200000" -d name="$1" --data-urlencode "folder=$work/dl/order" | jq_ "d['id']"; }
oa=$(qa a.bin); wait_job "$oa" downloading 10 || true
ob=$(qa b.bin); oc=$(qa c.bin); od=$(qa d.bin)
order() { get jobs | jq_ "' '.join(str(j['id']) for j in d['jobs'] if j['id'] in ($oa,$ob,$oc,$od))"; }
check "queue order: to top" bash -c "post() { curl -s -H 'X-Debrid-Manager: 1' -d id=$od -d to=top $base/api/jobs/order; }; post | grep -q '\"ok\":true'"
check "queue order: the running job stays first" is "$(order)" "$oa $od $ob $oc"
post jobs/order -d id="$od" -d to=down > /dev/null
check "queue order: down" is "$(order)" "$oa $ob $od $oc"
post jobs/order -d id="$oc" -d to=up > /dev/null
check "queue order: up" is "$(order)" "$oa $ob $oc $od"
r=$(post jobs/order -d id="$oa" -d to=top)
check "queue order: a running job is refused" bash -c "grep -q '\"ok\":false' <<<'$r'"
r=$(post jobs/order -d id="$ob" -d to=sideways)
check "queue order: an unknown direction is refused" bash -c "grep -q '\"ok\":false' <<<'$r'"
check "queue order: saved in queue.tsv" bash -c "grep -o '[abcd]\.bin' $work/app/queue.tsv | tr '\n' ' ' | grep -q 'a.bin b.bin c.bin d.bin'"
for q in "$od" "$oc" "$ob" "$oa"; do post jobs/cancel -d "id=$q" > /dev/null; done
for q in "$oa" "$ob" "$oc" "$od"; do wait_job "$q" cancelled 10 || true; post jobs/remove -d "id=$q" > /dev/null; done
post settings -d parallel=2 > /dev/null

# Pause / resume with a throttled multi-connection download.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((48 * 1048576))?rate=1000000" \
    --data-urlencode "folder=$work/dl/d" -d name=slow.bin | jq_ 'd["id"]')
sleep 3
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
check "paused keeps partial + state" bash -c "get() { curl -s $base/api/jobs; }; get | grep -q '\"state\":\"paused\"' && test -f $work/dl/d/slow.bin.part && test -f $work/dl/d/slow.bin.part.state"
done1=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
check "some bytes before pause" test "$done1" -gt 1000000
post jobs/resume -d id="$id" > /dev/null
sleep 3
done2=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
check "resume continued (not restarted)" test "$done2" -gt "$done1"
# Restart the app in the middle of the download: the queue and the partial file survive.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
check "job restored after restart" bash -c "curl -s $base/api/jobs | grep -q slow.bin"
check "resumed download finishes" wait_jobs 120
check "slow.bin content after pause+restart" verify "$work/dl/d/slow.bin" $((48 * 1048576))

# Pause with 2 connections, resume with 8: idle connections split the remaining segments.
post settings -d connections=2 > /dev/null
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((64 * 1048576))?rate=1500000" \
    --data-urlencode "folder=$work/dl/g" -d name=steal.bin | jq_ 'd["id"]')
sleep 3
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
post settings -d connections=8 > /dev/null
post jobs/resume -d id="$id" > /dev/null
conns=0 # highest count seen: the download can finish within a few seconds
for _ in $(seq 20); do
    sleep 0.2
    c=$(get jobs | jq_ "[j['conns'] for j in d['jobs'] if j['id']==$id][0]")
    ((c > conns)) && conns=$c
    ((conns >= 6)) && break
done
check "resume with more connections splits segments ($conns)" test "$conns" -ge 6
check "split download finishes" wait_jobs 120
check "steal.bin content" verify "$work/dl/g/steal.bin" $((64 * 1048576))
post settings -d connections=6 > /dev/null

# ---------- Real-Debrid ----------
rdq() { curl -s "$base/api/rd/$1"; }
post signin -d provider=realdebrid > /dev/null
check "RD sign-in: waits for the code" wait_signin realdebrid waiting 10
r=$(sign_state realdebrid)
check "RD sign-in: the code and the plain device page (no device code) are shown" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"user_code\"]==\"AB12C\" and d[\"verification_url\"]==\"https://real-debrid.com/device\" and \"rd-device\" not in sys.argv[1]' '$r'"
check "RD sign-in: still waiting while the code was not entered" bash -c "[[ \$(signin_phase realdebrid) == waiting ]]"
check "RD sign-in: nothing stored while it waits" test ! -e "$work/app/realdebrid-token.txt"
ctl rd_signin=approved
check "RD sign-in: approved on the site" wait_signin realdebrid idle 10
check "RD: the token and what renews it are stored (600), TorBox kept" bash -c "[[ \$(file_mode $work/app/realdebrid-token.txt) == 600 ]] && [[ \$(file_mode $work/app/realdebrid-refresh.txt) == 600 ]] && test -e $work/app/torbox-key.txt"
check "RD: the account is shown" wait_status '"rdtester","type":"premium"'
r=$(curl -s $base/api/status)
check "RD: TorBox still logged in" bash -c "[[ \$(torbox_logged) == True ]]"
check "RD: tokens never in status" bash -c "! curl -s $base/api/status | grep -qE 'rd-access|rd-refresh|rd-secret'"
r=$(rdq "torrents?page=1&limit=2")
check "RD: paged torrents (page 1 of 5)" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"total\"]==5 and len(d[\"data\"])==2 and d[\"data\"][0][\"id\"]==\"RDT1\"' '$r'"
r=$(rdq "torrents?page=3&limit=2")
check "RD: last page" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert len(d[\"data\"])==1 and d[\"data\"][0][\"id\"]==\"RDT5\"' '$r'"
r=$(rdq "info?id=RDT1")
check "RD: selected files paired with links" bash -c "python3 -I -c '
import json,sys; d=json.loads(sys.argv[1]); f=d[\"files\"]
assert d[\"paired\"] and [x[\"id\"] for x in f]==[1,3], f
assert f[0][\"link\"].endswith(\"EPISODE1\") and f[1][\"link\"].endswith(\"SUBS1\") and d[\"links\"]==[]' '$r'"
r=$(rdq "info?id=RDT2")
check "RD: packed torrent gives its links apart" bash -c "python3 -I -c '
import json,sys; d=json.loads(sys.argv[1])
assert not d[\"paired\"] and len(d[\"files\"])==3 and all(x[\"link\"] is None for x in d[\"files\"]) and len(d[\"links\"])==1' '$r'"
check "RD: history" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'downloads?page=1' | grep -q history.iso"
check "RD: bad id refused" bash -c "curl -s '$base/api/rd/info?id=../x' | grep -q 'bad torrent id'"
curl -s "http://127.0.0.1:$mport/control?rd_429=2" > /dev/null
check "RD: 429 waited out" bash -c "curl -s -m 30 '$base/api/rd/torrents?page=1' | grep -q RDT1"
# The token of a sign-in runs out: it is renewed with the refresh token and the call is made again.
ctl rd_expire=1
check "RD: a token that ran out is renewed, the call still works" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q RDT1"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["rd_refresh"]')
check "RD: renewed once ($n refresh)" test "$n" -eq 1
# It runs out a second time: renewed again (the client secret and the new refresh token were kept).
ctl rd_expire=1
check "RD: a second time it is renewed again" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q RDT1"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["rd_refresh"]')
check "RD: renewed a second time ($n refreshes)" test "$n" -eq 2
check "RD: what renews the token keeps its four parts, none a copy of the token" bash -c "python3 -I - '$work/app/realdebrid-refresh.txt' '$work/app/realdebrid-token.txt' <<'PY'
import sys
lines = open(sys.argv[1]).read().split('\n')
token = open(sys.argv[2]).read().strip()
sys.exit(0 if len(lines) == 5 and all(lines[i] for i in range(4)) and token not in lines and lines[1] != token else 1)
PY"
post settings -d connections=6 > /dev/null
# Download all of RDT1 the way the page does: selected files with folder structure; one hoster link named by RD.
post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/EPISODE1" -d name=e01.mkv \
    --data-urlencode "subdir=Show S01" --data-urlencode "folder=$work/dl/rd" > /dev/null
post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/SUBS1" -d name=e01.srt \
    --data-urlencode "subdir=Show S01/Subs" --data-urlencode "folder=$work/dl/rd" > /dev/null
post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/PACKED" -d name= \
    --data-urlencode "folder=$work/dl/rd" > /dev/null
post download -d kind=rd --data-urlencode "url=https://unsupported.example/file/1" -d name= \
    --data-urlencode "folder=$work/dl/rd" > /dev/null
check "RD: downloads finish" wait_jobs 120
check "RD: e01.mkv content" verify "$work/dl/rd/Show S01/e01.mkv" $((20 * 1048576))
check "RD: e01.srt in Subs" verify "$work/dl/rd/Show S01/Subs/e01.srt" $((3 * 1048576))
check "RD: unnamed link named by Real-Debrid" verify "$work/dl/rd/Packed.rar" $((5 * 1048576))
check "RD: unsupported hoster fails readably" bash -c "curl -s $base/api/jobs | grep -q 'unsupported hoster'"
# A direct link that expires while the download is paused: resumed with a fresh unrestrict, not restarted.
curl -s "http://127.0.0.1:$mport/control?rd_ttl=4" > /dev/null
id=$(post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/SLOW" -d name=slow-rd.bin \
    --data-urlencode "folder=$work/dl/rd2" | jq_ 'd["id"]')
sleep 3
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
before=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
sleep 4
post jobs/resume -d id="$id" > /dev/null
check "RD: expired link download finishes" wait_jobs 120
check "RD: slow-rd.bin content" verify "$work/dl/rd2/slow-rd.bin" $((40 * 1048576))
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["unrestrict"]["https://real-debrid.com/d/SLOW"]')
check "RD: expired link unrestricted again ($n calls, $before bytes kept)" bash -c "test $n -ge 2 && test $before -gt 1000000"
curl -s "http://127.0.0.1:$mport/control?rd_ttl=600" > /dev/null
check "RD: queue file has no direct links" bash -c "! grep -q rdfile $work/app/queue.tsv"
ctl rd_expire=1
ctl rd_deny_refresh=1
check "RD: a refused renewal says to log in again" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q 'log in again'"
ctl rd_deny_refresh=0
check "RD: works again once renewed" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q RDT1"
check "RD: queue file has no direct links" bash -c "! grep -q rdfile $work/app/queue.tsv"
post logout -d provider=realdebrid > /dev/null
check "RD: logout removes the token and its renewal, keeps TorBox" bash -c "test ! -e $work/app/realdebrid-token.txt && test ! -e $work/app/realdebrid-refresh.txt && test -e $work/app/torbox-key.txt"
check "RD: lists refused after logout" bash -c "curl -s '$base/api/rd/torrents' | grep -q 'not logged in'"
check "RD: tokens and direct links not in logs" bash -c "! grep -rqE 'rd-access|rd-refresh|rd-secret|rdfile' $work/app/log.txt $work/app.log"

# ---------- Premiumize ----------
pmq() { curl -s "$base/api/pm/$1"; }
check "PM: lists refused before the sign-in" bash -c "curl -s '$base/api/pm/folder' | grep -q 'not logged in'"
post signin -d provider=premiumize > /dev/null
check "PM sign-in: waits for the code" wait_signin premiumize waiting 10
r=$(sign_state premiumize)
check "PM sign-in: the code and Premiumize's own page (code filled in) are shown" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"user_code\"]==\"PMAB-1234\" and d[\"verification_url\"]==\"https://www.premiumize.me/device?user_code=PMAB-1234\" and \"pm-device\" not in sys.argv[1]' '$r'"
ctl pm_signin=approved
check "PM sign-in: approved on the site" wait_signin premiumize idle 10
check "PM: the token is stored (600), the others kept" bash -c "[[ \$(file_mode $work/app/premiumize-token.txt) == 600 ]] && test -e $work/app/torbox-key.txt"
wait_status 1234567 || true
check "PM: the account is shown (customer id, premium and until when)" bash -c "[[ \$(pm_user) == '1234567 True 1893456000' ]]"
check "PM: token never in status" bash -c "! curl -s $base/api/status | grep -q pm-test-token"
check "PM: device code never leaves the console" bash -c "! grep -rq 'pm-device-secret' $work/app/log.txt $work/app/log"
r=$(pmq folder)
check "PM: the cloud's root lists its folders and files" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert [f[\"id\"] for f in d[\"folders\"]]==[\"fpack\"] and [f[\"name\"] for f in d[\"files\"]]==[\"movie.mkv\",\"game.pkg\"] and d[\"files\"][1][\"size\"]==16*1048576' '$r'"
check "PM: no download link goes to the browser" bash -c "! grep -q '/pmfile/' <<<'$r'"
r=$(pmq "folder?id=fpack")
check "PM: a folder lists what is in it" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"name\"]==\"Movie Pack\" and [f[\"name\"] for f in d[\"files\"]]==[\"trailer.mp4\"]' '$r'"
check "PM: bad folder id refused" bash -c "curl -s '$base/api/pm/folder?id=..%2Fx' | grep -q 'bad folder id'"
check "PM: unknown folder readable" bash -c "curl -s '$base/api/pm/folder?id=zzz' | grep -q 'not found on Premiumize'"
r=$(pmq transfers)
check "PM: transfers listed with their state" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); t=d[\"transfers\"]; assert [x[\"id\"] for x in t]==[\"t1\",\"t2\",\"t3\",\"t4\"] and t[2][\"progress\"]==0.42 and t[2][\"status\"]==\"running\"' '$r'"
r=$(pmq "unlock?url=https%3A%2F%2F1fichier.com%2F%3FPMOVIE")
check "PM: a hoster link shows what it would download" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert [c[\"path\"] for c in d[\"content\"]]==[\"Movie Pack/movie.mkv\",\"Movie Pack/Extras/trailer.mp4\"] and d[\"content\"][1][\"size\"]==4*1048576' '$r'"
check "PM: unsupported host readable" bash -c "curl -s '$base/api/pm/unlock?url=https%3A%2F%2Funsupported.example%2Fx' | grep -q 'unsupported host'"
# Downloads: a file of the cloud by its id, a hoster link through Premiumize (one entry of its answer), an unsupported host.
post download -d kind=pmfile --data-urlencode url=f1 -d name=movie.mkv --data-urlencode "subdir=Movie Pack" \
    --data-urlencode "folder=$work/dl/pm" > /dev/null
post download -d kind=pm --data-urlencode "url=https://1fichier.com/?PMOVIE" -d file_id=1 -d name=trailer.mp4 \
    --data-urlencode "subdir=Movie Pack/Extras" --data-urlencode "folder=$work/dl/pm" > /dev/null
post download -d kind=pm --data-urlencode "url=https://1fichier.com/?PMOVIE" -d file_id=0 -d name= \
    --data-urlencode "folder=$work/dl/pm2" > /dev/null
post download -d kind=pm --data-urlencode "url=https://unsupported.example/file/3" -d file_id=0 -d name= \
    --data-urlencode "folder=$work/dl/pm2" > /dev/null
check "PM: downloads finish" wait_jobs 120
check "PM: a cloud file downloads (movie.mkv)" verify "$work/dl/pm/Movie Pack/movie.mkv" $((20 * 1048576))
check "PM: a hoster link downloads its own file (trailer.mp4)" verify "$work/dl/pm/Movie Pack/Extras/trailer.mp4" $((4 * 1048576))
check "PM: an unnamed entry is named by Premiumize" verify "$work/dl/pm2/movie.mkv" $((20 * 1048576))
check "PM: unsupported host fails readably" bash -c "curl -s $base/api/jobs | grep -q 'unsupported host'"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["pm_directdl"].get("https://unsupported.example/file/3", 0)')
check "PM: unsupported host not retried ($n calls)" test "$n" -eq 1
check "PM: queue file has no direct links" bash -c "! grep -q /pmfile/ $work/app/queue.tsv"
conns_of() { grep -o "job $1: transfer .* conns=[0-9]*" "$work/app/log.txt" | grep -o '[0-9]*$' | tail -1; } # connections its last transfer may use
pm_conns() { # CONNECTIONS CHOSEN IN SETTINGS: what a file of the cloud and a hoster link then get
    post settings -d "connections=$1" > /dev/null
    local a b
    a=$(post download -d kind=pmfile --data-urlencode url=f1 -d "name=cap$1.mkv" --data-urlencode "folder=$work/dl/pm3" | jq_ 'd["id"]')
    b=$(post download -d kind=pm --data-urlencode "url=https://1fichier.com/?PMAME" -d file_id=0 -d "name=cap$1.bin" --data-urlencode "folder=$work/dl/pm3" | jq_ 'd["id"]')
    wait_job "$a" done 30 && wait_job "$b" done 30 && echo "$(conns_of "$a") $(conns_of "$b")"
}
was=$(get settings | jq_ 'd["connections"]')
check "PM: never more than 8 connections, also when 32 are chosen" is "$(pm_conns 32)" "8 8"
check "PM: ... and on Auto" is "$(pm_conns 0)" "8 8"
check "PM: a setting below the cap is kept" is "$(pm_conns 4)" "4 4"
post settings -d "connections=$was" > /dev/null
post logout -d provider=premiumize > /dev/null
check "PM: logout keeps TorBox" bash -c "test ! -e $work/app/premiumize-token.txt && test -e $work/app/torbox-key.txt"
check "PM: lists refused after logout" bash -c "curl -s '$base/api/pm/folder' | grep -q 'not logged in'"
check "PM: token and direct links not in logs" bash -c "! grep -rqE 'pm-test-token|pmfile' $work/app/log.txt $work/app/log"

# ---------- streaming to the PS5 package installer ----------
r=$(post stream -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((80 * 1048576))?drop=3000000")
surl=$(jq_ 'd.get("url", "")' <<<"$r")
check "stream: created with size" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"ok\"] and d[\"size\"]==80*1048576 and \"/stream/\" in d[\"url\"]' '$r'"
check "stream: no lan_url" bash -c "! grep -q lan_url <<<'$r'"
check "stream: HEAD gives size and ranges" bash -c "curl -s -I '$surl' | tr -d '\r' | grep -q 'Content-Length: $((80 * 1048576))' && curl -s -I '$surl' | grep -qi 'accept-ranges: bytes'"
check "stream: unknown token refused" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' $base/stream/0123456789abcdef0123456789abcdef/x.pkg) == 404 ]]"
stream_read() { # url: the installer's pattern (header, tail, then 18 MiB ranges two at a time) must give exact bytes
    python3 -I - "$1" "$2" <<'EOF'
import sys, threading, urllib.request
u, size = sys.argv[1], int(sys.argv[2])
def get(a, b):
    return urllib.request.urlopen(urllib.request.Request(u, headers={"Range": "bytes=%d-%d" % (a, b)})).read()
def ok(data, start):
    return all(data[i] == (start + i) % 251 for i in range(len(data)))
good = ok(get(0, 65535), 0) and ok(get(size - 65536, size - 1), size - 65536)
chunk = 18 << 20
starts, res = list(range(65536, size, chunk)), {}
def worker():
    while starts:
        try:
            a = starts.pop(0)
        except IndexError:
            return
        res[a] = get(a, min(a + chunk, size) - 1)
ts = [threading.Thread(target=worker) for _ in range(2)]
[t.start() for t in ts]
[t.join() for t in ts]
good = good and sum(len(v) for v in res.values()) == size - 65536 and all(ok(v, a) for a, v in res.items())
sys.exit(0 if good else 1)
EOF
}
check "stream: installer read pattern through a dropping server" stream_read "$surl" $((80 * 1048576))
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
check "stream: same URL works after a restart" bash -c "curl -s -r 1048576-2097151 '$surl' | python3 -I -c 'import sys; d=sys.stdin.buffer.read(); sys.exit(0 if len(d)==1048576 and all(d[i]==(1048576+i)%251 for i in range(len(d))) else 1)'"
check "stream: listed" bash -c "curl -s $base/api/streams | grep -q '\"requests\"'"

fi

if [[ $DM_PART == updates || $DM_PART == files ]]; then # signed in to TorBox already
    kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
    (umask 077; echo test-key-0000 > "$work/app/torbox-key.txt")
    start_app
fi

if [[ $DM_PART == updates ]]; then
# ---------- update check ----------
r=$(get update)
check "update: newer release offered (GitHub's array, its own name and date, not the author's)" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"newer\"] and d[\"latest\"]==\"v9.9.9\" and d[\"url\"]==\"https://github.com/johninnl-mirror/debrid-manager/releases/tag/v9.9.9\" and d[\"name\"]==\"Debrid Manager 9.9.9\" and d[\"published\"]==\"2026-12-01T00:00:00Z\" and d[\"error\"]==\"\"' '$r'"
cur=$(jq_ 'd["current"]' <<<"$r")
curl -s "http://127.0.0.1:$mport/control?release=v$cur" > /dev/null
r=$(get "update?fresh=1")
check "update: same version is not newer" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert not d[\"newer\"] and d[\"latest\"]==\"v$cur\"' '$r'"
curl -s "http://127.0.0.1:$mport/control?release=v0.9.0" > /dev/null
check "update: older release is not newer" bash -c "get() { curl -s $base/api/\$1; }; get 'update?fresh=1' | grep -q '\"newer\":false'"
curl -s "http://127.0.0.1:$mport/control?release=none" > /dev/null
check "update: no release yet readable" bash -c "curl -s '$base/api/update?fresh=1' | grep -q 'no release published yet'"
curl -s "http://127.0.0.1:$mport/control?release=v9.9.9&prerelease=v99.0.0" > /dev/null
check "update: a pre-release is skipped" bash -c "curl -s '$base/api/update?fresh=1' | grep -q '\"latest\":\"v9.9.9\"'"
curl -s "http://127.0.0.1:$mport/control?prerelease=none&gh_status=403" > /dev/null
check "update: GitHub's rate limit is readable, and the last release is kept" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert \"GitHub refused for now\" in d[\"error\"] and d[\"latest\"]==\"v9.9.9\"' \"\$(curl -s '$base/api/update?fresh=1')\""
curl -s "http://127.0.0.1:$mport/control?gh_status=500" > /dev/null
check "update: another GitHub error says GitHub and the status" bash -c "curl -s '$base/api/update?fresh=1' | grep -q 'GitHub answered HTTP 500'"
curl -s "http://127.0.0.1:$mport/control?gh_status=0" > /dev/null
check "update: and it recovers" bash -c "curl -s '$base/api/update?fresh=1' | grep -q '\"error\":\"\"'"

check "update: the service offers no install of its own (it comes with the title)" bash -c "[[ \$(post update -X POST -o /dev/null -w '%{http_code}') == 404 ]]"

# ---------- title updates ----------
# The service installs a new title (PPSA83626.zip from the release) into $brew by renaming folders, only while the
# title is closed (no request carrying the title's header for 5 seconds). $brew stands in for /data/homebrew.
brew=$work/homebrew
tget() { get "title/update?cached=1" | jq_ "d['$1']"; }
content_version() { local v=${1#v}; IFS=. read -r a b c <<<"$v"; printf '%02d.%03d.%03d' "$a" "$b" "$c"; }
make_live() { # contentVersion [older previous too]: a live title like the console's, marked with its version
    rm -rf "$brew"; mkdir -p "$brew/PPSA83626/sce_sys"
    echo "old title" > "$brew/PPSA83626/eboot.bin"
    printf '{"titleId":"PPSA83626","contentVersion":"%s"}' "$1" > "$brew/PPSA83626/sce_sys/param.json"
    echo "marker-$1" > "$brew/PPSA83626/marker.txt"
}
live_is() { [[ -f $brew/PPSA83626/marker.txt && $(cat "$brew/PPSA83626/marker.txt") == "marker-$1" ]]; }
scenario() { # release tag, package kind, digest mode: the release offers a package of that kind (its own version = the tag)
    curl -s "http://127.0.0.1:$mport/control?release=$1" > /dev/null
    python3 -I "$here/tests/make_title_zip.py" "$work/served/PPSA83626-$2.zip" "$2" "$(content_version "$1")"
    curl -s "http://127.0.0.1:$mport/control?title_zip=PPSA83626-$2.zip&title_digest=$3" > /dev/null
    get "title/update?fresh=1" > /dev/null
}
wait_tphase() { # phase, seconds
    for _ in $(seq $(($2 * 10))); do [[ $(tget phase) == "$1" ]] && return 0; sleep 0.1; done
    return 1
}
nothing_left_over() { [[ ! -e $brew/.PPSA83626.staged && ! -e $work/app/title-update ]]; }
export brew work
export -f get tget live_is nothing_left_over
title_pinger() { # starts a loop that sends the title's header every half second until $work/stop-pinger exists
    rm -f "$work/stop-pinger"
    # the first one before returning, so a request made right after it already finds the title open
    curl -s -H 'X-Debrid-Manager-Title: 2.0.0' "$base/api/title/update?cached=1" > /dev/null
    ( while [[ ! -e $work/stop-pinger ]]; do curl -s -H 'X-Debrid-Manager-Title: 2.0.0' "$base/api/title/update?cached=1" > /dev/null; sleep 0.5; done ) &
    pinger=$!
    pids+=($pinger)
}
stop_pinger() { touch "$work/stop-pinger"; wait "$pinger" 2>/dev/null || true; }
tfail_case() { # package kind, digest mode, text the error must contain
    make_live 02.000.000
    scenario v9.9.9 "$1" "$2"
    local code; code=$(post title/update -X POST -o /dev/null -w '%{http_code}')
    [[ $code == 200 ]] || { echo "     POST answered $code"; return 1; }
    wait_tphase failed 30 || { echo "     phase is $(tget phase)"; return 1; }
    [[ $(tget error) == *"$3"* ]] || { echo "     error: $(tget error)"; return 1; }
    live_is 02.000.000 && nothing_left_over && [[ ! -e $brew/.PPSA83626.previous ]]
}

make_live 02.000.000
mkdir -p "$brew/.PPSA83626.previous"; echo "older" > "$brew/.PPSA83626.previous/marker.txt" # an older previous version
check "title update: a release without a package offers none" bash -c "[[ \$(get 'title/update?fresh=1' | jq_ 'd[\"installed\"] + \" \" + str(d[\"asset\"]) + \" \" + str(d[\"available\"]) + \" \" + d[\"phase\"]') == '2.0.0 False False idle' ]]"
scenario v9.9.9 good sidecar
r=$(get "title/update?fresh=1")
check "title update: installed, latest, availability and the size the release gives" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"installed\"]==\"2.0.0\" and d[\"installed_content_version\"]==\"02.000.000\" and d[\"latest\"]==\"9.9.9\" and d[\"newer\"] and d[\"asset\"] and d[\"checksum\"] and d[\"available\"] and d[\"size\"]==$(wc -c < "$work/served/PPSA83626-good.zip") and d[\"phase\"]==\"idle\" and d[\"title_id\"]==\"PPSA83626\"' '$r'"
check "title update: POST needs the app header" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -X POST $base/api/title/update) == 403 ]]"

# A valid update: the folders are swapped and the old title is kept as the previous version.
: > "$work/smp.log"
check "title update: POST starts the job" bash -c "[[ \$(post title/update -X POST | jq_ 'd[\"ok\"]') == True ]]"
check "title update: it finishes" wait_tphase done 30
check "title update: the new title is live" bash -c "[[ \$(cat $brew/PPSA83626/assets/dm/hello.txt) == 'hello from 09.009.009' ]] && grep -q 09.009.009 $brew/PPSA83626/sce_sys/param.json && [[ \$(cat $brew/PPSA83626/shaders/a.spv | wc -c) -eq 10240 ]]"
check "title update: the old title is the previous version, the older previous is gone" bash -c "[[ \$(cat $brew/.PPSA83626.previous/marker.txt) == marker-02.000.000 ]]"
check "title update: the asset addresses redirected to the files and were followed" bash -c "curl -s http://127.0.0.1:$mport/control/stats | python3 -I -c 'import json,sys; g=json.load(sys.stdin)[\"github\"]; assert g[\"redirect\"]>=2 and g[\"file\"]>=2, g'"
check "title update: no staged or scratch folder is left" nothing_left_over
check "title update: files are created by the service, never set-uid" bash -c "[[ \$(file_mode $brew/PPSA83626/eboot.bin) == 755 && \$(file_mode $brew/PPSA83626/shaders/a.spv) == 644 && \$(file_mode $brew/PPSA83626/assets) == 755 ]]"
check "title update: ShadowMountPlus is asked to scan and forget its attempts" grep -qx 'POST /api/v1/scan {"reset_attempts":true}' "$work/smp.log"
r=$(get "title/update?cached=1")
check "title update: the answer after it" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"installed\"]==\"9.9.9\" and not d[\"available\"] and d[\"phase\"]==\"done\" and d[\"error\"]==\"\" and d[\"warning\"]==\"\" and d[\"version\"]==\"09.009.009\" and not d[\"running\"]' '$r'"
check "title update: already up to date is refused" bash -c "[[ \$(post title/update -X POST -o /dev/null -w '%{http_code}') == 409 ]] && post title/update -X POST | grep -q 'already up to date'"

# Refusals: each has its own words, and the live title and the folders around it stay as they were.
check "title update: a name with .. is refused" tfail_case traversal sidecar "unsafe file name"
check "title update: nothing was written outside the title's folders" bash -c "[[ ! -e $brew/evil.txt && ! -e $brew/../evil.txt ]]"
check "title update: an absolute name is refused" tfail_case absolute sidecar "unsafe file name"
check "title update: nothing was written to the absolute path" test ! -e /tmp/evil-absolute.txt
check "title update: a name outside PPSA83626/ is refused" tfail_case outside sidecar "outside the PPSA83626 folder"
check "title update: a symlink is refused" tfail_case symlink sidecar "links, which are not allowed"
check "title update: a package for another title is refused" tfail_case wrongid sidecar "different title"
check "title update: a package without eboot.bin is refused" tfail_case noeboot sidecar "no eboot.bin"
check "title update: a package without param.json is refused" tfail_case noparam sidecar "no sce_sys/param.json"
check "title update: a package that is not the release's version is refused" tfail_case badversion sidecar "is version 1.0.0 but the release is 9.9.9"
check "title update: a package that unpacks to more than 4 GiB is refused" tfail_case huge sidecar "more than 4 GiB"
check "title update: a .sha256 asset that is not the package's is refused (SHA256SUMS, which has the right one, is not a way round it)" tfail_case good badsidecar "does not match its checksum"
check "title update: SHA256SUMS (no .sha256 asset) with a wrong checksum for the package is refused" tfail_case good badsums "does not match its checksum"
check "title update: SHA256SUMS (no .sha256 asset) without a line for the package is refused" tfail_case good sumsother "no SHA-256 checksum for the title package"
make_live 02.000.000
scenario v9.9.9 good none
check "title update: no checksum at all is refused before anything is downloaded" bash -c "[[ \$(post title/update -X POST -o $work/nosum.json -w '%{http_code}') == 409 ]] && grep -q 'no checksum' $work/nosum.json"
check "title update: nothing was downloaded without a checksum" nothing_left_over
make_live 02.000.000
scenario v9.9.9 good sums
check "title update: with no .sha256 asset the package's line in SHA256SUMS is enough" bash -c "[[ \$(post title/update -X POST | jq_ 'd[\"ok\"]') == True ]]"
check "title update: ... and the update is installed" wait_tphase done 30
check "title update: ... and the old title is the previous version" bash -c "[[ \$(cat $brew/.PPSA83626.previous/marker.txt) == marker-02.000.000 ]]"
# The release says how big the package is: the free space is checked before it is downloaded.
printf '%s 1000000\n' "$work/app" > "$work/free"
check "title update: without room for the package it is refused" tfail_case good sidecar "not enough free space"
rm -f "$work/free"
# The console takes the release's files from GitHub only: github.com, which sends the download on to githubusercontent.com
# (DEBRID_TEST_GITHUB_ONLY makes the host build apply that rule, which the console's build always does). Files on the local
# mock, on another host or on a look-alike are refused before anything is fetched, and nothing is installed.
# The proxy that is not there keeps the two addresses that are allowed from being asked for real.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app DEBRID_TEST_GITHUB_ONLY=1 https_proxy=http://127.0.0.1:1 no_proxy=127.0.0.1
host_case() { # the address the release's files are said to be at, what the error has to say (without one: not allowed)
    make_live 02.000.000
    curl -s "http://127.0.0.1:$mport/control?gh_host=$1" > /dev/null
    scenario v9.9.9 good sidecar
    local code; code=$(post title/update -X POST -o /dev/null -w '%{http_code}')
    [[ $code == 200 ]] || { echo "     POST answered $code"; return 1; }
    wait_tphase failed 30 || { echo "     phase is $(tget phase)"; return 1; }
    [[ $(tget error) == *"${2:-not allowed}"* ]] || { echo "     error: $(tget error)"; return 1; }
    live_is 02.000.000 && nothing_left_over && [[ ! -e $brew/.PPSA83626.previous ]]
}
check "title update: (GitHub only) files on a host that is not GitHub's (here the mock, over http) are refused" host_case none
check "title update: ... a look-alike (github.com.example.org) is refused" host_case https://github.com.example.org
check "title update: ... a look-alike (evilgithub.com) is refused" host_case https://evilgithub.com
check "title update: ... a look-alike (evilgithubusercontent.com) is refused" host_case https://evilgithubusercontent.com
check "title update: ... a look-alike (githubusercontent.com.example.org) is refused" host_case https://githubusercontent.com.example.org
check "title update: ... github.com's name inside the path is refused" host_case https://example.org/github.com
check "title update: ... github.com as the user name of another host is refused" host_case "https://github.com@example.org"
check "title update: ... github.com over plain http is refused" host_case http://github.com
check "title update: ... the project's old home is refused" host_case https://gitlab.com
check "title update: ... github.com itself is asked" host_case https://github.com "connect"
check "title update: ... and so is the host GitHub sends its downloads on to" host_case https://release-assets.githubusercontent.com "connect"
curl -s "http://127.0.0.1:$mport/control?gh_host=none" > /dev/null
# Every address that a redirect sends the download on to is looked at too, not only the first. The mock cannot be
# github.com (it has no TLS), so "127.0.0.1" stands in for it here (DEBRID_TEST_GITHUB_ONLY=127.0.0.1, over http): the
# mock's own addresses are allowed, and "localhost" (the same server under another name) is not.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app DEBRID_TEST_GITHUB_ONLY=127.0.0.1
gh_stat() { curl -s "http://127.0.0.1:$mport/control/stats" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["github"][sys.argv[1]])' "$1"; }
gh_control() { curl -s -G "http://127.0.0.1:$mport/control" "$@" > /dev/null; }
redirect_case() { # where the asset addresses redirect to (none: the mock's own), which asset (none: all), more hops, the error text ("": installs)
    make_live 02.000.000
    gh_control --data-urlencode "gh_redirect=$1" --data-urlencode "gh_redirect_name=$2" --data-urlencode "gh_hops=$3"
    scenario v9.9.9 good sidecar
    local file0 redir0; file0=$(gh_stat file); redir0=$(gh_stat redirect)
    local code; code=$(post title/update -X POST -o /dev/null -w '%{http_code}')
    [[ $code == 200 ]] || { echo "     POST answered $code"; return 1; }
    if [[ -z $4 ]]; then
        wait_tphase done 30 || { echo "     phase is $(tget phase), error: $(tget error)"; return 1; }
        # the checksum file and the package: each went through all the redirects
        [[ $(( $(gh_stat redirect) - redir0 )) == $(( 2 * ($3 + 1) )) ]] || { echo "     redirects: $(( $(gh_stat redirect) - redir0 ))"; return 1; }
        grep -q 09.009.009 "$brew/PPSA83626/sce_sys/param.json"
        return
    fi
    wait_tphase failed 30 || { echo "     phase is $(tget phase)"; return 1; }
    [[ $(tget error) == *"$4"* ]] || { echo "     error: $(tget error)"; return 1; }
    live_is 02.000.000 && nothing_left_over && [[ ! -e $brew/.PPSA83626.previous ]] || return 1
    # nothing was fetched from the other address: with the package's own redirect only, the checksum file alone was served
    local files=0; [[ $2 == none ]] || files=1
    [[ $(( $(gh_stat file) - file0 )) == "$files" ]] || { echo "     served: $(( $(gh_stat file) - file0 )) files"; return 1; }
}
check "title update: (redirects) an address on the same host is followed, over several hops" redirect_case none none 4 ""
check "title update: ... a redirect to another host name is refused, and nothing was fetched from it" redirect_case "http://localhost:$mport/github" none 0 "sent on to an address that is not allowed"
check "title update: ... another host at the end of a chain of redirects is refused too" redirect_case "http://localhost:$mport/github" none 3 "sent on to an address that is not allowed"
check "title update: ... a redirect for the package alone (the checksum file was fine) is refused" redirect_case "http://localhost:$mport/github" PPSA83626.zip 0 "sent on to an address that is not allowed"
check "title update: ... a redirect to https when the rule is http is refused" redirect_case "https://127.0.0.1:$mport/github" none 0 "sent on to an address that is not allowed"
check "title update: ... the allowed name as only the user name of another host is refused" redirect_case "http://127.0.0.1@localhost:$mport/github" none 0 "sent on to an address that is not allowed"
check "title update: ... too many redirects are refused" redirect_case none none 5 "sent on too many times"
# GitHub signs the address it sends a download on to, which makes it 910 to 940 characters long today
gh_control --data-urlencode "gh_signature=3000"
check "title update: ... a much longer signed address than GitHub's of today is followed" redirect_case none none 0 ""
gh_control --data-urlencode "gh_signature=800"
gh_control --data-urlencode "gh_redirect=none" --data-urlencode "gh_redirect_name=none" --data-urlencode "gh_hops=0"
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
rm -rf "$brew"; scenario v9.9.9 good sidecar
r=$(get "title/update?cached=1")
check "title update: no title installed yet is offered the package" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"installed\"]==\"\" and d[\"available\"]' '$r'"
post title/update -X POST > /dev/null
check "title update: a first install works" wait_tphase done 30
check "title update: ... and the folders are as expected" bash -c "[[ -f $brew/PPSA83626/eboot.bin && ! -e $brew/.PPSA83626.previous ]]"

# The package ./build.sh title makes: a title folder laid out like title/tools/build-mac.sh's, packed by
# tools/package_title.py, offered with the checksum file it wrote, and installed through the same checks.
check "release package: tools/package_title.py and tools/check_client_id.py (tests/test_package_title.py)" bash -c "python3 -I '$here/tests/test_package_title.py' > $work/package-test.log 2>&1"
make_live 02.000.000
scenario v9.9.9 packaged sidecar
check "title update: the packaged title is offered with a checksum" bash -c "[[ \$(get 'title/update?cached=1' | jq_ 'str(d[\"available\"]) + str(d[\"checksum\"])') == TrueTrue ]]"
check "title update: its checksum file names the digest of the zip" python3 -I -c "
import hashlib, sys
z = '$work/served/PPSA83626-packaged.zip'
sys.exit(0 if open(z + '.sha256').read().split()[0] == hashlib.sha256(open(z, 'rb').read()).hexdigest() else 1)"
post title/update -X POST > /dev/null
check "title update: the packaged title installs" wait_tphase done 30
check "title update: ... with the service, the notes and the title's own files" python3 -I -c "
import os, sys
sys.path.insert(0, '$here/tests')
import title_fixture
live = '$brew/PPSA83626'
ok = open(live + '/assets/debrid-manager.elf', 'rb').read() == title_fixture.ELF
ok = ok and open(live + '/assets/dm/release-notes.txt', 'rb').read().startswith(b'Debrid Manager')
ok = ok and os.path.isfile(live + '/sce_module/libvk.prx') and os.path.isfile(live + '/assets/hui/fonts/x.huifont')
sys.exit(0 if ok else 1)"
check "title update: ... and the modes are the service's (executables 755 even when the build left none, the rest 644)" bash -c "[[ \$(file_mode $brew/PPSA83626/eboot.bin) == 755 && \$(file_mode $brew/PPSA83626/sce_module/libvk.prx) == 755 && \$(file_mode $brew/PPSA83626/assets/debrid-manager.elf) == 755 && \$(file_mode $brew/PPSA83626/assets/dm) == 755 && \$(file_mode $brew/PPSA83626/assets/script.sh) == 644 ]]"
check "title update: ... and the old title is the previous version" bash -c "[[ \$(cat $brew/.PPSA83626.previous/marker.txt) == marker-02.000.000 ]] && nothing_left_over"

# A package whose executables have no execute bit (the build's eboot.bin was made that way): they are installed 755 anyway,
# and the other files keep the rule they had (755 only when the package gives an execute bit).
make_live 02.000.000
scenario v9.9.9 noexec sidecar
post title/update -X POST > /dev/null
check "title update: a package whose eboot.bin is 644 installs" wait_tphase done 30
check "title update: ... eboot.bin, .prx, .sprx, .elf and .self are 755 whatever the package says" bash -c "[[ \$(file_mode $brew/PPSA83626/eboot.bin) == 755 && \$(file_mode $brew/PPSA83626/sce_module/libc.prx) == 755 && \$(file_mode $brew/PPSA83626/sce_module/Upper.SPRX) == 755 && \$(file_mode $brew/PPSA83626/assets/tool.elf) == 755 && \$(file_mode $brew/PPSA83626/assets/Tool.SELF) == 755 ]]"
check "title update: ... other files keep the current rule" bash -c "[[ \$(file_mode $brew/PPSA83626/assets/notes.txt) == 644 && \$(file_mode $brew/PPSA83626/assets/eboot.bin.txt) == 644 && \$(file_mode $brew/PPSA83626/sce_module/libfoo.prx.esbak) == 644 && \$(file_mode $brew/PPSA83626/shaders/a.spv) == 644 && \$(file_mode $brew/PPSA83626/assets/run.sh) == 755 ]]"

# A failed check after the swap puts the previous title back.
make_live 02.000.000
touch "$work/fail-verify"
scenario v9.9.9 good sidecar
post title/update -X POST > /dev/null
check "title update: a forced failed check ends as failed" wait_tphase failed 30
check "title update: ... says the previous version was restored" bash -c "[[ \$(tget error) == *'did not pass its check'*'previous version was restored'* ]]"
check "title update: ... the old title is live again and nothing is left over" bash -c "[[ ! -e $brew/.PPSA83626.previous ]] && live_is 02.000.000 && nothing_left_over"
rm -f "$work/fail-verify"
# The same with no old title: the bad new one is not left live.
rm -rf "$brew"; touch "$work/fail-verify"
get "title/update?fresh=1" > /dev/null
post title/update -X POST > /dev/null
check "title update: a failed check on a first install ends as failed" wait_tphase failed 30
check "title update: ... and no title is left live" bash -c "[[ ! -e $brew/PPSA83626 && ! -e $brew/.PPSA83626.staged ]]"
rm -f "$work/fail-verify"

# Staged -> live fails after live -> previous worked: previous is renamed back.
make_live 02.000.000
touch "$work/fail-move-staged"
get "title/update?fresh=1" > /dev/null
post title/update -X POST > /dev/null
check "title update: a failed move of the new folder ends as failed" wait_tphase failed 30
check "title update: ... says the previous version was restored" bash -c "[[ \$(tget error) == *'Could not put the new title in place'*'previous version was restored'* ]]"
check "title update: ... and it is live again, whole" bash -c "[[ \$(cat $brew/PPSA83626/marker.txt) == marker-02.000.000 && -f $brew/PPSA83626/eboot.bin && ! -e $brew/.PPSA83626.previous && ! -e $brew/.PPSA83626.staged ]]"
rm -f "$work/fail-move-staged"
touch "$work/fail-move-live"
make_live 02.000.000
get "title/update?fresh=1" > /dev/null
post title/update -X POST > /dev/null
check "title update: a failed move of the live folder ends as failed" wait_tphase failed 30
check "title update: ... and changes nothing" bash -c "[[ \$(tget error) == *'Nothing was changed'* ]] && live_is 02.000.000 && nothing_left_over"
rm -f "$work/fail-move-live"

# The swap waits while the title is open: requests with its header keep it open, and it starts a few seconds after they stop.
make_live 02.000.000
scenario v9.9.9 good sidecar
title_pinger
post title/update -X POST > /dev/null
check "title update: it waits for the title to close" wait_tphase waiting_for_title_exit 30
sleep 7
check "title update: ... and keeps waiting while the title is open" bash -c "[[ \$(tget phase) == waiting_for_title_exit ]]"
check "title update: ... the live title is untouched meanwhile" live_is 02.000.000
check "title update: a second update is refused while one runs" bash -c "post title/update -X POST | grep -q 'already in progress'"
t0=$SECONDS
stop_pinger
check "title update: it installs once the title has closed" wait_tphase done 30
waited=$((SECONDS - t0))
check "title update: ... within 5 s of the last request plus a moment ($waited s)" test "$waited" -le 12 -a "$waited" -ge 3
check "title update: ... the new title is live" bash -c "grep -q 09.009.009 $brew/PPSA83626/sce_sys/param.json"

# ShadowMountPlus lists the title from another folder (a USB drive): installing here would leave two copies, so it is refused.
make_live 02.000.000
scenario v9.9.9 good sidecar
echo "{\"status\":0,\"path\":\"$work/usb0/homebrew/PPSA83626\"}" > "$work/smp.log.info"
check "title update: a title that ShadowMountPlus lists from another folder is refused" bash -c "[[ \$(post title/update -X POST -o $work/other.json -w '%{http_code}') == 409 ]] && grep -q 'installed in another folder' $work/other.json"
check "title update: ... and nothing was changed" bash -c "live_is 02.000.000 && nothing_left_over"
echo "{\"status\":0,\"path\":\"$brew/PPSA83626/\"}" > "$work/smp.log.info"

# A request of the title that is still being answered keeps the title open however long it takes (a slow provider call makes
# the title silent for that time): the swap waits for it, and starts 5 s after it is answered.
title_slow_request() { # seconds: a request with the title's header that is answered only after that long
    python3 -I - "$port" "$1" <<'PY' &
import socket, sys, time
s = socket.create_connection(("127.0.0.1", int(sys.argv[1])))
s.sendall(b"GET /api/health HTTP/1.1\r\nHost: x\r\nX-Debrid-Manager-Title: 2.0.0\r\nContent-Length: 4\r\nConnection: close\r\n\r\nab")
time.sleep(float(sys.argv[2]))
s.sendall(b"cd")
while s.recv(4096):
    pass
PY
    slow=$!
    pids+=($slow)
}
log_count() { grep -c "$1" "$work/app/log.txt" || true; }
c_started=$(log_count 'the title would be started now')
title_pinger
post title/update -X POST > /dev/null
check "title update: (slow request) it waits for the title to close" wait_tphase waiting_for_title_exit 30
stop_pinger
title_slow_request 11
sleep 8
check "title update: a request of the title still being answered keeps the swap waiting (8 s, the window is 5 s)" bash -c "[[ \$(tget phase) == waiting_for_title_exit ]]"
check "title update: ... the live title is untouched meanwhile" live_is 02.000.000
wait "$slow" 2>/dev/null || true
t0=$SECONDS
check "title update: ... it installs once that request is answered and the window has passed" wait_tphase done 30
waited=$((SECONDS - t0))
check "title update: ... about 5 s after it was answered ($waited s)" test "$waited" -le 12
check "title update: ... the new title is live" bash -c "grep -q 09.009.009 $brew/PPSA83626/sce_sys/param.json"
check "title update: it was open when the update was asked for, so it is started again" test "$(log_count 'the title would be started now')" -eq $((c_started + 1))
rm -f "$work/smp.log.info"

# Not open when the update was asked for (the update was not started from the title): the new version is installed, nothing is started.
sleep 6
make_live 02.000.000
scenario v9.9.9 good sidecar
c_started=$(log_count 'the title would be started now')
c_not=$(log_count 'the title was not open when the update was asked for')
post title/update -X POST > /dev/null
check "title update: (not asked for from the title) it installs" wait_tphase done 30
check "title update: ... and the title is not started" test "$(log_count 'the title would be started now')" -eq "$c_started" -a "$(log_count 'the title was not open when the update was asked for')" -eq $((c_not + 1))

# Asked for from the title, which then closed long before the swap (the user went on to a game): not started over it.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app DEBRID_TITLE_RELAUNCH_MS=1000
make_live 02.000.000
scenario v9.9.9 good sidecar
c_started=$(log_count 'the title would be started now')
title_pinger
post title/update -X POST > /dev/null
check "title update: (closed early) it waits for the title to close" wait_tphase waiting_for_title_exit 30
stop_pinger
check "title update: ... it installs once the title is gone" wait_tphase done 30
check "title update: ... a title that was closed long before the swap is not started" bash -c "[[ \$(grep -c 'the title would be started now' $work/app/log.txt) == $c_started ]] && grep -q 'the title has been closed for a while' $work/app/log.txt"

# A title that stays open too long: the update is given up, nothing is installed.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app DEBRID_TITLE_WAIT_MS=3000
make_live 02.000.000
scenario v9.9.9 good sidecar
title_pinger
post title/update -X POST > /dev/null
check "title update: a title that stays open gives up the update" wait_tphase failed 30
stop_pinger
check "title update: ... with its reason" bash -c "[[ \$(tget error) == *'still open after 3 seconds'* ]]"
check "title update: ... and the live title and folders are as before" bash -c "live_is 02.000.000 && nothing_left_over && [[ ! -e $brew/.PPSA83626.previous ]]"

# A crash during the swap: the live folder is missing and the previous one is there. Starting puts it back.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
make_live 02.000.000
mv "$brew/PPSA83626" "$brew/.PPSA83626.previous"
mkdir -p "$brew/.PPSA83626.staged/junk" "$work/app/title-update"; echo x > "$brew/.PPSA83626.staged/junk/a"; echo x > "$work/app/title-update/PPSA83626.zip.part"
start_app
check "title update: after a crash the previous title is put back" bash -c "[[ -f $brew/PPSA83626/marker.txt && \$(cat $brew/PPSA83626/marker.txt) == marker-02.000.000 && ! -e $brew/.PPSA83626.previous ]]"
check "title update: ... and the leftovers are removed" nothing_left_over
check "title update: ... and it says so" grep -q "the previous title was put back" "$work/app.log"
# The live folder is there but does not look like a title (an FTP copy in progress, say): it is never touched, and
# neither is the previous one.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
make_live 02.000.000
mv "$brew/PPSA83626" "$brew/.PPSA83626.previous"
mkdir -p "$brew/PPSA83626"; echo mine > "$brew/PPSA83626/partial.txt"
start_app
check "title update: a live folder that is not a title is left alone at start" bash -c "[[ \$(cat $brew/PPSA83626/partial.txt) == mine && ! -e $brew/PPSA83626/marker.txt ]]"
check "title update: ... and so is the previous one" bash -c "[[ -f $brew/.PPSA83626.previous/marker.txt ]]"
check "title update: ... and the log says why" grep -q "does not look like a complete title" "$work/app.log"
check "title update: ... and no staged folder was made from it" bash -c "[[ ! -e $brew/.PPSA83626.staged ]]"
# Both are fine: nothing is touched.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
make_live 02.001.000
mkdir -p "$brew/.PPSA83626.previous/sce_sys"; echo "prev" > "$brew/.PPSA83626.previous/marker.txt"; echo x > "$brew/.PPSA83626.previous/eboot.bin"
start_app
check "title update: with a good live title the previous one is left alone" bash -c "[[ \$(cat $brew/PPSA83626/marker.txt) == marker-02.001.000 && \$(cat $brew/.PPSA83626.previous/marker.txt) == prev ]]"
curl -s "http://127.0.0.1:$mport/control?title_zip=&release=v9.9.9" > /dev/null
rm -rf "$brew"
get "update?fresh=1" > /dev/null

fi

if [[ $DM_PART == files ]]; then
post settings -d connections=6 -d parallel=2 > /dev/null
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000?norange=1" \
    --data-urlencode "folder=$work/dl/c" -d name=norange.bin > /dev/null
wait_jobs 20 || true

# ---------- rest mode ----------
# On the console the process keeps running through rest mode, but the system closes its listening socket and
# takes the network away until it wakes. Here: SIGCONT (what the console sends on waking) and "no network
# address" (a file the host build reads instead of the console's address).
netfile=$work/net-down
listens() { grep -c "listening on port $port" "$work/app/log.txt"; }
wake_app() { # the console resumes; returns when the page is served on its new socket
    local n; n=$(listens)
    kill -CONT "$app_pid"
    for _ in $(seq 75); do (( $(listens) > n )) && page_up && return 0; sleep 0.2; done
    return 1
}
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((48 * 1048576))?rate=1200000" \
    --data-urlencode "folder=$work/dl/rest" -d name=rest.bin | jq_ 'd["id"]')
sleep 2
woke=0
wake_app && woke=1
check "rest mode: a resume is noticed and the page's socket reopened" bash -c "[[ $woke == 1 ]] && grep -q 'console woke up: closing the page' $work/app.log"
touch "$netfile" # the network goes away
page_down() { ! curl -s -m 1 "$base/api/status" > /dev/null; }
for _ in $(seq 60); do page_down && break; sleep 0.2; done
check "rest mode: with no network the page stops answering" page_down
sleep 4
check "rest mode: the download kept running meanwhile" bash -c "! curl -s $base/api/jobs | grep -q 'rest.bin.*\"state\":\"failed\"'"
rm -f "$netfile" # the console wakes up and the network is back
for _ in $(seq 125); do page_up && break; sleep 0.2; done
check "rest mode: the page answers again on a new socket" page_up
check "rest mode: reopening was logged" bash -c "grep -q 'closing the page' $work/app/log.txt && [[ \$(grep -c 'listening on port $port' $work/app/log.txt) -ge 3 ]]"
check "rest mode: the download finishes" wait_jobs 120
check "rest mode: rest.bin content" verify "$work/dl/rest/rest.bin" $((48 * 1048576))

# A download that is waiting to retry when the console wakes up asks its service for a new link with a fresh
# signed-in request (the old session ended with rest mode), and finishes.
curl -s -H 'X-Debrid-Manager: 1' -d provider=realdebrid "$base/api/signin" > /dev/null
ctl rd_signin=approved
for _ in $(seq 40); do curl -s "$base/api/signin?provider=realdebrid" | grep -q '"logged_in":true' && break; sleep 0.3; done
ctl rd_unrestrict_down=6
id=$(post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/HIST" -d name=after-rest.iso \
    --data-urlencode "folder=$work/dl/rest2" | jq_ 'd["id"]')
sleep 1.2 # a few unanswered link requests: the download is waiting to try again
wake_app || true
check "rest mode: the download waiting to retry finishes after waking up" wait_jobs 60
check "rest mode: after-rest.iso content" verify "$work/dl/rest2/after-rest.iso" $((9 * 1048576))
check "rest mode: it asked for a new link on waking up" bash -c "grep -q 'the console was in rest mode, asking for a new link' $work/app/log.txt"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["unrestrict"]["https://real-debrid.com/d/HIST"]')
check "rest mode: each attempt made its own signed-in link request ($n calls)" test "$n" -eq 7
post logout -d provider=realdebrid > /dev/null

# The system can also kill the page's socket with no wake-up at all.
touch "$work/kill-socket"
for _ in $(seq 50); do [[ ! -e $work/kill-socket ]] && break; sleep 0.1; done
sleep 1
for _ in $(seq 50); do page_up && break; sleep 0.2; done
check "a dead socket is noticed and replaced" bash -c "grep -q 'socket stopped working' $work/app/log.txt && curl -s -m 2 $base/api/status | grep -q providers"

# ---------- shared settings, unpacking, disk space ----------
cp "$here"/tests/fixtures/old.part*.rar "$here/tests/fixtures/locked.zip" "$work/served/"
python3 -I - "$work/served" <<'PY'
import io, sys, zipfile
d = sys.argv[1]
inner = io.BytesIO()
with zipfile.ZipFile(inner, "w") as z:
    z.writestr("game.pkg", b"P" * 300000)
with zipfile.ZipFile(d + "/release.zip", "w") as z:
    z.writestr("cd1/inner.zip", inner.getvalue())
    z.writestr("info.txt", "hello")
PY
post jobs/clear > /dev/null
post settings --data-urlencode "folder=$work/dl/default" > /dev/null
check "settings: the download folder is saved and reported" bash -c \
    "[[ \$(curl -s $base/api/status | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"default_folder\"])') == $work/dl/default ]] && grep -q 'folder=$work/dl/default' $work/app/settings.txt"
check "settings: a folder outside the drives is refused" bash -c \
    "[[ \$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Debrid-Manager: 1' -d folder=/etc $base/api/settings) == 403 ]]"

u=$work/dl/unzip
id=$(fetch "$u" release.zip)
check "unpack: a zip inside a zip is unpacked after downloading" wait_job "$id" done 30
check "unpack: the files land in the download folder, the archives are gone" bash -c \
    "[[ \$(cd $u && find . -type f | LC_ALL=C sort | tr '\n' ' ') == './game.pkg ./info.txt ' ]]"

r=$work/dl/unrar
a=$(fetch "$r" old.part1.rar); wait_job "$a" done 20 || true
sleep 0.5
check "unpack: one part alone waits for the others" bash -c "[[ -f $r/old.part1.rar && \$(curl -s $base/api/jobs) == *'download all of them'* ]]"
b=$(fetch "$r" old.part2.rar); wait_job "$b" done 20 || true
c=$(fetch "$r" old.part3.rar); wait_job "$c" done 30 || true
check "unpack: the last part unpacks the set and removes it" bash -c \
    "[[ \$(cd $r && ls | tr '\n' ' ') == 'LibarchiveAddingTest.html ' ]]"

p=$work/dl/locked
id=$(fetch "$p" locked.zip)
check "password: a locked archive fails and is kept" wait_job "$id" failed 20
check "password: the page is told it needs one" test "$(job_field "$id" needpass)" = True
post jobs/password -d "id=$id" -d password=wrong > /dev/null
sleep 1
check "password: a wrong one asks again" bash -c "[[ \$(curl -s $base/api/jobs) == *'wrong password'* ]]"
# It still asks after a restart, and the password itself was never written down.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
id=$(get jobs | jq_ "[j['id'] for j in d['jobs'] if j['name'] == 'locked.zip'][0]") # numbers are new after a restart
check "password: still asked for after a restart" test "$(job_field "$id" needpass)" = True
check "password: never written to the queue or the log" bash -c "! grep -q 'wrong\b.*test\|password=' $work/app/queue.tsv $work/app/log.txt"
post jobs/password -d "id=$id" -d password=test > /dev/null
check "password: the right one unpacks" wait_job "$id" done 20
check "password: the file is there and the zip is gone" bash -c "[[ -s $p/secret.txt && ! -e $p/locked.zip ]]"

post settings -d unpack=0 > /dev/null
k=$work/dl/keep-zip
id=$(fetch "$k" release.zip); wait_job "$id" done 20 || true
check "unpack: switched off, the archive stays as it is" bash -c "[[ \$(ls $k) == release.zip ]]"
post settings -d unpack=1 > /dev/null

mkdir -p "$work/small" "$work/dl/big"
printf '%s 1000000\n%s 100000000000\n' "$work/small" "$work/dl/big" > "$work/free"
code=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000" -d name=big.bin -d size=5000000 \
    --data-urlencode "folder=$work/small" -o "$work/nospace.json" -w '%{http_code}')
check "space: a download that cannot fit is refused ($code)" bash -c "[[ $code == 507 ]] && grep -q '\"nospace\":true' $work/nospace.json"
check "space: an archive needs room to be unpacked too" bash -c \
    "[[ \$(curl -s '$base/api/space?folder=$work/small&need=600000&archive=600000') == *'\"fits\":false'* ]]"
check "space: what fits is accepted" bash -c "[[ \$(curl -s '$base/api/space?folder=$work/small&need=600000') == *'\"fits\":true'* ]]"

# Size not known beforehand: caught when the download starts, and it can go elsewhere.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000" -d name=late.bin \
    --data-urlencode "folder=$work/small" | jq_ 'd["id"]')
check "space: found when it starts" wait_job "$id" failed 20
check "space: the page is told it is the space" test "$(job_field "$id" nospace)" = True
post jobs/move -d "id=$id" --data-urlencode "folder=$work/dl/big" > /dev/null
check "space: moved to a folder with room, it downloads" wait_job "$id" done 30
check "space: moved download content" verify "$work/dl/big/late.bin" 5000000
rm -f "$work/free"

# A half-done download moves with what it has: on the same drive and to another one.
for target in "$work/dl/moved" "$work/drive2/moved"; do
    rm -rf "$work/dl/half"
    id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((40 * 1048576))?rate=2000000" \
        -d name=half.bin --data-urlencode "folder=$work/dl/half" | jq_ 'd["id"]')
    sleep 2.5
    post jobs/pause -d "id=$id" > /dev/null; wait_job "$id" paused 20 || true
    had=$(job_field "$id" done)
    post jobs/move -d "id=$id" --data-urlencode "folder=$target" > /dev/null
    check "move to ${target#"$work/"}: keeps what it had ($had bytes) and finishes" wait_job "$id" done 90
    check "move to ${target#"$work/"}: content whole, nothing left behind" bash -c \
        "[[ -z \$(ls $work/dl/half 2>/dev/null) ]] && grep -q 'resumed' $work/app/log.txt && [[ \$(wc -c < $target/half.bin) -eq $((40 * 1048576)) ]]"
    check "move to ${target#"$work/"}: bytes exact" verify "$target/half.bin" $((40 * 1048576))
    post jobs/clear > /dev/null
done

check "unpacking on real zip and rar files (tests/test_unpack.sh)" bash -c "'$BASH' '$here/tests/test_unpack.sh' > $work/unpack.log 2>&1"

# ---------- one copy at a time: sending the payload again replaces the running server ----------
# only unfinished downloads are kept in the queue, so one is still running when it is replaced
kid=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((64 * 1048576))?rate=500000" \
    --data-urlencode "folder=$work/dl/keep" -d name=keep.bin | jq_ 'd["id"]')
sleep 1
oldpid=$app_pid
env "${app_env[@]}" "$bin" >> "$work/app-replace.log" 2>&1 &
app_pid=$!
pids+=($app_pid)
for _ in $(seq 150); do kill -0 "$oldpid" 2>/dev/null || break; sleep 0.2; done
check "a new copy replaces the running one (the old one has exited)" bash -c "! kill -0 $oldpid 2>/dev/null"
for _ in $(seq 100); do page_up && break; sleep 0.2; done
check "the old copy stopped cleanly, with its queue saved" bash -c "grep -q 'server stopped' $work/app/log.txt && curl -s $base/api/jobs | grep -q keep.bin"
check "the new copy says what it replaced" grep -q "replacing the running copy (pid $oldpid)" "$work/app-replace.log"
check "the new copy serves the page" page_up
check "the lock file holds the new copy's pid" bash -c "[[ \$(cat $work/app/server.lock) == $app_pid ]]"

# The app used to be called TorBox for PS5: its data folder moves to the new one on the first start.
mkdir -p "$work/old-data" && echo kept > "$work/old-data/realdebrid-token.txt"
env "${app_env[@]}" TORBOX_APP_DIR="$work/new-data" DEBRID_OLD_APP_DIR="$work/old-data" TORBOX_PORT=$((port + 9)) \
    "$bin" >> "$work/app-move.log" 2>&1 &
move_pid=$!
pids+=($move_pid)
for _ in $(seq 50); do curl -s -m 1 "http://127.0.0.1:$((port + 9))/api/status" > /dev/null && break; sleep 0.1; done
check "the old data folder moves to the new name" bash -c "[[ \$(cat $work/new-data/realdebrid-token.txt) == kept && ! -e $work/old-data ]]"
kill $move_pid; wait $move_pid 2>/dev/null || true

post jobs/cancel -d id="$(get jobs | jq_ "[j['id'] for j in d['jobs'] if 'keep.bin' in json.dumps(j)][0]")" > /dev/null

# Another program holds the port: the server takes the next one and says which.
busy=$((18950 + off))
python3 -I -c 'import socket,time; s=socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("127.0.0.1",'$busy')); s.listen(); time.sleep(60)' &
holder=$!
pids+=($holder)
sleep 0.5
env "${app_env[@]}" TORBOX_APP_DIR="$work/busy-data" TORBOX_PORT=$busy "$bin" >> "$work/app-busy.log" 2>&1 &
busy_pid=$!
pids+=($busy_pid)
for _ in $(seq 50); do curl -s -m 1 "http://127.0.0.1:$((busy + 1))/api/status" > /dev/null && break; sleep 0.1; done
check "a busy port: the next one is used and reported" bash -c "curl -s -m 2 http://127.0.0.1:$((busy + 1))/api/status | grep '\"app\":\"Debrid Manager\"' | grep -q '\"port\":$((busy + 1))'"
check "no home-screen tile is created any more" bash -c "! grep -qi 'tile\|installer:' $work/app-busy.log"
kill $busy_pid $holder; wait $busy_pid $holder 2>/dev/null || true

# Cancel deletes the partial file.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((48 * 1048576))?rate=2000000" \
    --data-urlencode "folder=$work/dl/e" -d name=cancel.bin | jq_ 'd["id"]')
sleep 2
cancel_state() { get jobs | jq_ "[j['state']+' '+str(j['done']) for j in d['jobs'] if j['id']==$id][0]"; }
before=$(cancel_state)
r=$(post jobs/cancel -d id="$id")
for _ in $(seq 50); do [[ $(cancel_state) == cancelled* ]] && break; sleep 0.1; done
after=$(cancel_state)
check "cancel removes partial" bash -c "[[ '$after' == cancelled* ]] && ! ls $work/dl/e/cancel.bin.part* 2>/dev/null"
[[ $after == cancelled* ]] || echo "     before cancel: $before; cancel reply: $r; 5 s later: $after"

# Existing file is not downloaded again.
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000" \
    --data-urlencode "folder=$work/dl/c" -d name=norange.bin > /dev/null
wait_jobs 10 || true
check "existing file kept" bash -c "curl -s $base/api/jobs | grep -q 'already there'"

# Auto connections (0), Retry-After + ETag validation, and TorBox stalled CDN link rotation.
r=$(post settings -d connections=0 -d parallel=2)
check "Auto connections (0) accepted" bash -c "grep -q '\"connections\":0' <<<'$r'"
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((24 * 1048576))?maxconn=2&retry_after=1&etag=v1" \
    --data-urlencode "folder=$work/dl/h" -d name=retry-after.bin > /dev/null
post download -d kind=torrents -d id=103 -d file_id=0 --data-urlencode "folder=$work/dl/h" -d name=stalled-cdn.bin > /dev/null
check "Auto / Retry-After / TorBox CDN rotation finish" wait_jobs 60
check "retry-after.bin content" verify "$work/dl/h/retry-after.bin" $((24 * 1048576))
check "stalled-cdn.bin content" verify "$work/dl/h/stalled-cdn.bin" $((20 * 1048576))
tb_calls=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["tb_requestdl"]["103"]')
check "TorBox rotated stalled CDN link ($tb_calls calls)" test "$tb_calls" -ge 2

# Check /api/log returns telemetry and never leaks credentials or RD direct paths.
check "log endpoint works" bash -c "curl -s '$base/api/log' | grep -q 'rcvbuf='"
check "log has no secrets" bash -c "! curl -s '$base/api/log' | grep -qE 'test-key-0000|rd-test-token|rdfile'"

# HTTP 400 mid-download -> TorBox relink & resume without losing bytes.
post download -d kind=torrents -d id=104 -d file_id=0 --data-urlencode "folder=$work/dl/r400" -d name=http400-rotate.bin > /dev/null
check "HTTP 400 mid-download relinks and finishes" wait_jobs 60
check "http400-rotate.bin content" verify "$work/dl/r400/http400-rotate.bin" $((24 * 1048576))
tb400_calls=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["tb_requestdl"]["104"]')
check "TorBox rotated HTTP 400 link ($tb400_calls calls)" test "$tb400_calls" -ge 2
check "HTTP 400 resume logged" bash -c "curl -s '$base/api/log' | grep -q 'resumed'"

# Probe fallback (Range 0-0 -> 400 falls back to Range 0-1023).
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((16 * 1048576))?bad_probe_zero=1" \
    --data-urlencode "folder=$work/dl/pf" -d name=probe-fallback.bin > /dev/null
check "probe 0-0 -> 0-1023 fallback finishes" wait_jobs 60
check "probe-fallback.bin content" verify "$work/dl/pf/probe-fallback.bin" $((16 * 1048576))
check "probe fallback logged" bash -c "curl -s '$base/api/log' | grep -q 'retrying with Range 0-1023'"

# HTTP 400 on If-Range -> auto-disable If-Range and succeed.
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((16 * 1048576))?etag=v1&bad_if_range=1" \
    --data-urlencode "folder=$work/dl/ifr" -d name=bad-if-range.bin > /dev/null
check "bad If-Range download finishes" wait_jobs 60
check "bad-if-range.bin content" verify "$work/dl/ifr/bad-if-range.bin" $((16 * 1048576))
check "bad If-Range auto-disable logged" bash -c "curl -s '$base/api/log' | grep -q 'disabling If-Range'"

# Transient HTTP 200 (no Range) on retry NEVER deletes .part; also verify paused restart preserves progress.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))?rate=1500000&tag=keep200" \
    --data-urlencode "folder=$work/dl/k200" -d name=keep-partial.bin | jq_ 'd["id"]')
sleep 2.5
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
peek_done=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['name']=='keep-partial.bin'][0]")
peek_tot=$(get jobs | jq_ "[j['total'] for j in d['jobs'] if j['name']=='keep-partial.bin'][0]")
check "restarted paused job shows partial progress ($peek_done/$peek_tot)" test "$peek_done" -gt 1000000 -a "$peek_tot" -eq $((32 * 1048576))
id=$(get jobs | jq_ "[j['id'] for j in d['jobs'] if j['name']=='keep-partial.bin'][0]")
curl -s "http://127.0.0.1:$mport/control?once_200=keep200" > /dev/null
post jobs/resume -d id="$id" > /dev/null
check "transient HTTP 200 kept partial and recovered" wait_jobs 60
check "keep-partial.bin content" verify "$work/dl/k200/keep-partial.bin" $((32 * 1048576))
check "keeping partial logged" bash -c "curl -s '$base/api/log' | grep -q 'keeping partial'"

# jobs/remove keeps .part and .part.state on disk so re-queuing resumes.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))?rate=1500000" \
    --data-urlencode "folder=$work/dl/rem" -d name=remove-keeps.bin | jq_ 'd["id"]')
sleep 2.5
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
rem_done=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
post jobs/remove -d id="$id" > /dev/null
check "jobs/remove keeps partial + state ($rem_done bytes)" bash -c "test -f $work/dl/rem/remove-keeps.bin.part && test -f $work/dl/rem/remove-keeps.bin.part.state && test $rem_done -gt 1000000"
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))?rate=1500000" \
    --data-urlencode "folder=$work/dl/rem" -d name=remove-keeps.bin > /dev/null
check "re-queued job after remove finishes" wait_jobs 60
check "remove-keeps.bin content" verify "$work/dl/rem/remove-keeps.bin" $((32 * 1048576))

# USB sequential sliding-window mode + async writer latency decoupling test.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app TORBOX_FORCE_USB_MODE=1 TORBOX_TEST_REJECT_GAPS=1 TORBOX_TEST_WRITE_DELAY_MS=5
post settings -d connections=8 > /dev/null
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))" \
    --data-urlencode "folder=$work/dl/usb" -d name=usb-seq.bin > /dev/null
check "USB sequential download finishes with reject_gaps + write delay" wait_jobs 60
check "usb-seq.bin content" verify "$work/dl/usb/usb-seq.bin" $((32 * 1048576))
check "USB sequential telemetry logged" bash -c "curl -s $base/api/log | grep -q 'usb=seq'"

# Successful-completion cleanup is owned by the server, not an open web page.
check "cleanup: off by default" bash -c "[[ \$(curl -s $base/api/settings | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"auto_remove_completed\"])') == False ]]"
old_complete=$(get jobs | jq_ "[j['id'] for j in d['jobs'] if j['name']=='usb-seq.bin'][0]")
post settings -d auto_remove_completed=1 > /dev/null
check "cleanup: preference persisted" grep -q '^auto_remove_completed=1$' "$work/app/settings.txt"
auto_id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/1048576" --data-urlencode "folder=$work/dl/autoclean" -d name=keep-file.bin | jq_ 'd["id"]')
check "cleanup: a successful file becomes complete" wait_job "$auto_id" done 20
missing_id=$(fetch "$work/dl/autoclean-missing" old.part1.rar)
check "cleanup: missing parts stay visible" wait_job "$missing_id" done 20
locked_id=$(fetch "$work/dl/autoclean-locked" locked.zip)
check "cleanup: password failure stays visible" wait_job "$locked_id" failed 20
# A successful outer extraction with a locked inner archive is still unfinished postprocessing.
python3 -I - "$here/tests/fixtures/locked.zip" "$work/served/nested-password.zip" <<'PYINNER'
import sys,zipfile
with zipfile.ZipFile(sys.argv[2],"w") as z: z.write(sys.argv[1],"inner.zip")
PYINNER
nested_id=$(fetch "$work/dl/autoclean-nested" nested-password.zip)
check "cleanup: nested extraction warning is a retained failure" wait_job "$nested_id" failed 20
check "cleanup: nested extraction warning is not complete" test "$(job_field "$nested_id" complete)" = False
# Wait without a browser open; the production server tick is responsible for removal.
for _ in $(seq 70); do
    [[ $(job_field "$auto_id" state) == None ]] && break
    sleep 0.5
done
check "cleanup: success removed while files are retained" bash -c "[[ \$(curl -s $base/api/jobs | python3 -I -c 'import json,sys; print(any(j[\"id\"]==$auto_id for j in json.load(sys.stdin)[\"jobs\"]))') == False ]] && test -s $work/dl/autoclean/keep-file.bin"
check "cleanup: enabling does not sweep previous completions" test "$(job_field "$old_complete" state)" = done
check "cleanup: missing set remains ineligible" test "$(job_field "$missing_id" waiting_parts)" = True
check "cleanup: failed password remains" test "$(job_field "$locked_id" needpass)" = True
check "cleanup: nested warning remains after the cleanup interval" test "$(job_field "$nested_id" state)" = failed
post jobs/clear > /dev/null
check "cleanup: clear completed preserves incomplete sets" test "$(job_field "$missing_id" state)" = done
post settings -d auto_remove_completed=0 > /dev/null

check "logout removes key" bash -c "curl -s -H 'X-Debrid-Manager: 1' -X POST $base/api/logout -d provider=torbox | grep -q ok && test ! -e $work/app/torbox-key.txt"
check "list after logout refused" bash -c "curl -s '$base/api/list?kind=torrents' | grep -q 'not logged in'"
check "key not in log" bash -c "! grep -rq test-key-0000 $work/app/log.txt $work/app.log"

post quit -X POST > /dev/null
sleep 1
check "quit stops server" bash -c "! curl -s -m 2 $base/api/status > /dev/null"

# An older version still listening on its old port is stopped through its page before the new server loads the
# queue. It is from before the lock file, so it gets a data folder of its own (and with it, no shared lock).
oldport=$((18090 + off))
TORBOX_APP_DIR=$work/app-old TORBOX_DOWNLOADS=$work/dl TORBOX_ROOTS=$work TORBOX_PORT=$oldport TORBOX_LEGACY_PORT=0 \
    "$bin" >> "$work/app-old.log" 2>&1 &
pids+=($!)
for _ in $(seq 50); do curl -s "http://127.0.0.1:$oldport/api/status" > /dev/null && break; sleep 0.1; done
check "old server up on its port" bash -c "curl -s -m 2 http://127.0.0.1:$oldport/api/status | grep -q providers"
# The new server waits 2.5 s after the old one is gone. A second copy started meanwhile takes over from the
# first: the first stops at once, without loading the queue.
newenv=("${app_env[@]}" TORBOX_LEGACY_PORT=$oldport TORBOX_LEGACY_SETTLE_MS=2500)
env "${newenv[@]}" "$bin" >> "$work/app-legacy-a.log" 2>&1 &
apid=$!
pids+=($apid)
sleep 0.7
t0=$SECONDS
env "${newenv[@]}" "$bin" >> "$work/app.log" 2>&1 &
app_pid=$!
pids+=($app_pid)
for _ in $(seq 100); do kill -0 "$apid" 2>/dev/null || break; sleep 0.1; done
check "second copy during the wait takes over at once ($((SECONDS - t0)) s)" bash -c "! kill -0 $apid 2>/dev/null && test $((SECONDS - t0)) -le 5"
check "the first copy stopped without loading the queue" bash -c "! grep -q 'restored\|job ' $work/app-legacy-a.log && grep -q 'newer copy takes over' $work/app-legacy-a.log"
check "the second copy replaced it" grep -q "replacing the running copy (pid $apid)" "$work/app.log"
for _ in $(seq 100); do page_up && break; sleep 0.2; done
check "new server stopped the old one" bash -c "! curl -s -m 2 http://127.0.0.1:$oldport/api/status > /dev/null"
check "new server answers" page_up
check "stopping the old server was asked" bash -c "grep -q 'older TorBox server answers on port $oldport' $work/app/log.txt"
fi

if [[ $DM_PART == space ]]; then
# ---------- smart space: honest numbers before anything starts, the drives that fit ----------
# smart-space: begin
sq() { curl -s "$base/api/space?$1" | jq_ "$2"; } # query, expression over d: GET space
spc=$work/spc
mkdir -p "$spc/a" "$spc/b" "$spc/fat" "$spc/clus" "$spc/zs" "$spc/zbig" "$spc/zsmall"
space_free() { # the free file: what each folder pretends to have; clus is the argument
    printf '%s 100000000\n%s 30000000\n%s 100000000000000\n%s %s\n%s 1000000\n%s 100000000\n%s 2000000\n' \
        "$spc/a" "$spc/b" "$spc/fat" "$spc/clus" "$1" "$spc/zs" "$spc/zbig" "$spc/zsmall" > "$work/free"
}
space_free 1000000
# (the cluster of the drives that nothing says about is the test machine's own: 1 MiB on a Mac)
printf '%s msdosfs 32768\n%s exfat 131072\n' "$spc/fat" "$spc/clus" > "$work/fs"
for f in a b zs zbig zsmall; do printf '%s ufs 4096\n' "$spc/$f" >> "$work/fs"; done

# The free space now and the free space after the queue are two numbers.
r=$(sq "folder=$spc/a&need=0" '[d["free_now"], d["free"], d["pending"], d["why"], d["fits"]]')
check "smart space: nothing pending, free now and free after the queue are the same ($r)" test "$r" = "[100000000, 100000000, 0, '', True]"
slow=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/20000000?rate=400000" -d name=slow.bin -d size=20000000 \
    --data-urlencode "folder=$spc/a" | jq_ 'd["id"]')
sleep 1
r=$(sq "folder=$spc/a&need=0" '[d["free_now"], 0 < d["pending"] <= 20000000, d["free"] + d["pending"] == d["free_now"], d["root"] == "'"$work"'"]')
check "smart space: while it arrives free now stays and free after the queue is lower by what is still to come ($r)" test "$r" = "[100000000, True, True, True]"
post jobs/cancel -d "id=$slow" > /dev/null
wait_job "$slow" cancelled 10 || true # until it has ended, what it still had to write counts

# Queued jobs count against their drive; the answer says which limit stopped it.
first=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/20000000?rate=1000000" -d name=q1.bin -d size=20000000 \
    --data-urlencode "folder=$spc/b" | jq_ 'd["id"]')
code=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/20000000?rate=1000000" -d name=q2.bin -d size=20000000 \
    --data-urlencode "folder=$spc/b" -o "$work/spc-b.json" -w '%{http_code}')
check "smart space: a second download that no longer fits beside the queued one is refused ($code)" bash -c \
    "[[ $code == 507 ]] && grep -q 'not enough space' $work/spc-b.json"
r=$(sq "folder=$spc/b&need=5000000" '[d["fits"], d["why"]]')
check "smart space: what fits beside it fits ($r)" test "$r" = "[True, '']"
r=$(sq "folder=$spc/b&need=15000000" '[d["fits"], d["why"]]')
check "smart space: what does not says it is the space ($r)" test "$r" = "[False, 'space']"
post jobs/cancel -d "id=$first" > /dev/null

# FAT32 cannot hold a file of 4 GiB: refused before it is queued, whatever the free space; elsewhere the size is fine.
before=$(get jobs | jq_ 'len(d["jobs"])')
code=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/4294967296?rate=1000" -d name=huge.bin -d size=4294967296 \
    --data-urlencode "folder=$spc/fat" -o "$work/spc-fat.json" -w '%{http_code}')
r=$(jq_ '[d["nospace"], "FAT32" in d["error"]]' < "$work/spc-fat.json")
check "smart space: a file of 4 GiB on a FAT32 drive is refused before queueing, in words ($code $r)" test "$code $r" = "507 [True, True]"
check "smart space: ... and nothing was queued" test "$(get jobs | jq_ 'len(d["jobs"])')" = "$before"
r=$(sq "folder=$spc/fat&need=4294967296&largest=4294967296" '[d["fits"], d["why"], d["fat32"], d["cluster"]]')
check "smart space: space says fat32 rather than space, with room to spare ($r)" test "$r" = "[False, 'fat32', True, 32768]"
r=$(sq "folder=$spc/fat&need=4294967295&largest=4294967295" 'd["fits"]')
check "smart space: one byte under 4 GiB fits FAT32 ($r)" test "$r" = True
r=$(sq "folder=$spc/clus&need=100&largest=4294967296" 'd["fits"]')
check "smart space: the same big file fits a drive that is not FAT32 ($r)" test "$r" = True
# Its size not known beforehand: found out when it starts.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/4294967296?rate=1000" -d name=late-huge.bin \
    --data-urlencode "folder=$spc/fat" | jq_ 'd["id"]')
check "smart space: a file found to be 4 GiB when it starts stops on a FAT32 drive" wait_job "$id" failed 20
check "smart space: ... flagged as a space problem, with the reason, nothing written" bash -c \
    "[[ '$(job_field "$id" nospace)' == True && '$(job_field "$id" err)' == *FAT32* && ! -e $spc/fat/late-huge.bin.part ]]"
post jobs/cancel -d "id=$id" > /dev/null

# Small files take whole clusters: 100 bytes need a 128 KiB cluster, so 100000 bytes free are not enough.
space_free 100000
code=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/100" -d name=tiny.bin -d size=100 \
    --data-urlencode "folder=$spc/clus" -o "$work/spc-clus.json" -w '%{http_code}')
r=$(jq_ 'd["need"]' < "$work/spc-clus.json")
check "smart space: 100 bytes need a whole 128 KiB cluster, 100000 free is not enough ($code, needs $r)" test "$code $r" = "507 131072"
r=$(sq "folder=$spc/clus&need=100000&files=10" 'd["need"]')
check "smart space: ten files add half a cluster each to the need ($r)" test "$r" = "$((100000 + 10 * 65536))"
r=$(sq "folder=$spc/a&need=100000&files=10" 'd["need"] < 200000')
check "smart space: ... and on a drive with small clusters hardly anything ($r)" test "$r" = True

# The allocation unit is what the drive says it is (statvfs f_frsize), not its preferred I/O size (f_bsize: a Mac's 1 MiB on APFS). A
# folder the hook says nothing about is asked for real:
mkdir -p "$spc/real"
want=$(python3 -I -c 'import os, sys; print(os.statvfs(sys.argv[1]).f_frsize)' "$spc/real")
r=$(sq "folder=$spc/real&need=1" 'd["cluster"]')
check "smart space: with no hook the cluster is the drive's own allocation unit, f_frsize ($r, wanted $want)" test "$r" = "$want"

# Unpacking: the archive says how much comes out of it. A few KB of zeros that unpack to 5 MB do not fit 1 MB free;
# the download stays, and moved to a drive with room it unpacks there.
space_free 1000000
python3 -I - "$work/served" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1] + "/bomb.zip", "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("bomb.bin", b"\0" * 5000000)
PY
id=$(fetch "$spc/zs" bomb.zip)
check "smart space: an archive that unpacks to more than the room stops before unpacking" wait_job "$id" failed 30
check "smart space: ... flagged as space, with the real size in words, the archive kept" bash -c \
    "[[ '$(job_field "$id" nospace)' == True && '$(job_field "$id" err)' == *'needs 5 MB, 1 MB free'* && -f $spc/zs/bomb.zip && ! -e $spc/zs/bomb.bin ]]"
need=$(job_field "$id" need)
check "smart space: the job says what moving it takes: its size plus the 5 MB, not twice its size ($need)" test "$need" -ge 5000000 -a "$need" -lt 5100000
check "smart space: the jobs list names the folder the job is in (the title works the other drives out from it)" test "$(job_field "$id" folder)" = "$spc/zs"
code=$(post jobs/move -d "id=$id" --data-urlencode "folder=$spc/zsmall" -o "$work/spc-move.json" -w '%{http_code}')
r=$(jq_ '"needs 5 MB" in d["error"]' < "$work/spc-move.json")
check "smart space: a drive with 2 MB free is refused for it, in words ($code $r)" test "$code $r" = "507 True"
check "smart space: ... and the job is still where it was" test "$(job_field "$id" state)" = failed
post jobs/move -d "id=$id" --data-urlencode "folder=$spc/zbig" > /dev/null
check "smart space: moved to a drive with room it is unpacked there" wait_job "$id" done 30
check "smart space: ... the file is whole and nothing is left on the first drive" bash -c \
    "[[ \$(wc -c < $spc/zbig/bomb.bin) -eq 5000000 && -z \$(ls $spc/zs) ]]"
post jobs/clear > /dev/null
rm -f "$work/served/bomb.zip" "$work/free" "$work/fs"

# The other drives. A second copy of the service with three drives: ra, rb (another device as far as the accounting
# goes) and rc (FAT32).
mkdir -p "$spc/ra" "$spc/rb" "$spc/rc"
printf '%s 1000000\n%s 9000000\n%s 3000000\n' "$spc/ra" "$spc/rb" "$spc/rc" > "$work/free2"
printf '%s exfat 131072\n%s exfat 32768\n%s msdosfs 32768\n' "$spc/ra" "$spc/rb" "$spc/rc" > "$work/fs2"
dport=$((18095 + off))
env "${app_env[@]}" TORBOX_APP_DIR="$work/app-drives" TORBOX_ROOTS="$spc/ra:$spc/rb:$spc/rc" TORBOX_PORT=$dport \
    DEBRID_TEST_FREE_FILE="$work/free2" DEBRID_TEST_FS_FILE="$work/fs2" DEBRID_TEST_OTHER_DRIVE="$spc/rb" \
    TORBOX_DOWNLOADS="$spc/ra/debrid-downloads" "$bin" >> "$work/app-drives.log" 2>&1 &
drives_pid=$!
pids+=($drives_pid)
for _ in $(seq 50); do curl -s "http://127.0.0.1:$dport/api/status" > /dev/null && break; sleep 0.1; done
dq() { curl -s "http://127.0.0.1:$dport/api/space?$1" | jq_ "$2"; }
r=$(dq "folder=$spc/ra/debrid-downloads&need=5000000&drives=1" \
    '[d["root"].split("/")[-1], d["fits"], [(x["root"].split("/")[-1], "/".join(x["folder"].split("/")[-2:]), x["free"], x["fits"]) for x in d["drives"]]]')
check "smart space: drives: the folder's own drive named, the others listed with folder, free space and verdict ($r)" \
    test "$r" = "['ra', False, [('rb', 'rb/debrid-downloads', 9000000, True), ('rc', 'rc/debrid-downloads', 3000000, False)]]"
r=$(dq "folder=$spc/ra/x&need=100&largest=4294967296&drives=1" '[(x["root"].split("/")[-1], x["fits"]) for x in d["drives"]]')
check "smart space: drives: a FAT32 drive does not take a file of 4 GiB whatever its room ($r)" test "$r" = "[('rb', True), ('rc', False)]"
r=$(dq "folder=$spc/ra/Games/PS5&need=1&drives=1" '[x["folder"].replace("'"$spc"'", "") for x in d["drives"]]')
check "smart space: drives: the same relative folder on each ($r)" test "$r" = "['/rb/Games/PS5', '/rc/Games/PS5']"
r=$(dq "folder=$spc/ra&need=1&drives=1" '[x["folder"].replace("'"$spc"'", "") for x in d["drives"]]')
check "smart space: drives: a folder that is the drive itself gets the download folder's name ($r)" test "$r" = "['/rb/debrid-downloads', '/rc/debrid-downloads']"
r=$(dq "folder=$spc/ra/debrid-downloads&need=1" '"drives" in d')
check "smart space: drives are only listed when asked for ($r)" test "$r" = False
# A download queued on ra counts against ra (and rc, which shares its device here), not against rb.
code=$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Debrid-Manager: 1' -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/900000?rate=100000" \
    -d name=on-ra.bin -d size=900000 --data-urlencode "folder=$spc/ra/debrid-downloads" "http://127.0.0.1:$dport/api/download")
sleep 0.5
r=$(dq "folder=$spc/ra/debrid-downloads&need=0&drives=1" '[d["pending"] > 0, d["free"] < 1000000, [x["free"] for x in d["drives"]][0], [x["free"] for x in d["drives"]][1] < 3000000]')
check "smart space: drives: a queued download counts against its own drive ($code $r)" test "$code $r" = "200 [True, True, 9000000, True]"
kill "$drives_pid" 2>/dev/null || true
rm -f "$work/free2" "$work/fs2"

# What an archive will unpack to is room spoken for, and room that the other downloads of the drive were promised is not its to
# take. A third copy of the service holds an unpack for a few seconds (nothing is written in that time) so that it can be looked at:
# the drive has 20 MB, a 12 MB zip of zeros is in it, packed it weighs nothing. FAT32 files of 8 MB or more do not fit (the 4 GiB
# of the real thing, lowered so that small files can show it).
mkdir -p "$spc/h" "$spc/hf" "$spc/hf2"
printf '%s 20000000\n%s 100000000000\n%s 100000000000\n' "$spc/h" "$spc/hf" "$spc/hf2" > "$work/free3"
printf '%s ufs 4096\n%s msdosfs 4096\n%s msdosfs 4096\n' "$spc/h" "$spc/hf" "$spc/hf2" > "$work/fs3"
python3 -I - "$work/served" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1] + "/z12.zip", "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("z12.bin", b"\0" * 12000000)
PY
hport=$((18096 + off))
env "${app_env[@]}" TORBOX_APP_DIR="$work/app-hold" TORBOX_PORT=$hport TORBOX_DOWNLOADS="$spc/h" TORBOX_ROOTS="$spc/h:$spc/hf:$spc/hf2" \
    DEBRID_TEST_FREE_FILE="$work/free3" \
    DEBRID_TEST_FS_FILE="$work/fs3" DEBRID_TEST_UNPACK_HOLD_MS=3000 DEBRID_TEST_FAT32_LIMIT=8000000 "$bin" >> "$work/app-hold.log" 2>&1 &
hold_pid=$!
pids+=($hold_pid)
for _ in $(seq 50); do curl -s "http://127.0.0.1:$hport/api/status" > /dev/null && break; sleep 0.1; done
hp() { local p=$1; shift; curl -s -H 'X-Debrid-Manager: 1' "$@" "http://127.0.0.1:$hport/api/$p"; }
hg() { curl -s "http://127.0.0.1:$hport/api/$1"; }
hjob() { hg jobs | jq_ "([j for j in d['jobs'] if j['id']==$1] or [{}])[0].get('$2')"; }
hwait() { for _ in $(seq $(($3 * 10))); do [[ $(hjob "$1" state) == "$2" ]] && return 0; sleep 0.1; done; echo "     job $1 is $(hjob "$1" state): $(hjob "$1" err)"; return 1; }
hfetch() { local folder=$1 name=$2; shift 2
    hp download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/$name" -d "name=$name" --data-urlencode "folder=$folder" "$@" | jq_ 'd.get("id", d.get("error"))'; }
hp settings -d parallel=2 > /dev/null

# A download still to come on the drive takes room from the unpack: of 16 MB the first 4 are in (the mock sends a burst, then goes
# slow), 12 are to come, and the zip needs 12 of the 20.
slow=$(hp download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/16000000?rate=10000" -d name=slow16.bin -d size=16000000 \
    --data-urlencode "folder=$spc/h" | jq_ 'd["id"]')
sleep 1
z=$(hfetch "$spc/h" z12.zip)
check "smart space: an unpack leaves the room a download of the drive still has to fill: refused beside it" hwait "$z" failed 20
r=$(hjob "$z" err)
check "smart space: ... in words, with the room that is left for it ($r)" bash -c "[[ '$r' == *'needs 12 MB, '[0-9]*' MB free'* && '$(hjob "$z" nospace)' == True ]] && [[ -f $spc/h/z12.zip && ! -e $spc/h/z12.bin ]]"
hp jobs/cancel -d "id=$slow" > /dev/null
sleep 0.5
# Retried with the room clear it unpacks, and while it does (held) its 12 MB are not free any more: what would fit alone is refused.
hp jobs/resume -d "id=$z" > /dev/null
check "smart space: retried with nothing else on the drive it unpacks" hwait "$z" unpacking 20
r=$(hg "space?folder=$spc/h&need=0" | jq_ '[d["pending"], d["free"], d["free_now"]]')
check "smart space: while it unpacks the drive counts what comes out of it, not the 20 KB of the zip: pending, free after, free now ($r)" \
    test "$r" = "[12000000, 8000000, 20000000]"
code=$(hp download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/10000000?rate=100000" -d name=beside.bin -d size=10000000 \
    --data-urlencode "folder=$spc/h" -o "$work/spc-beside.json" -w '%{http_code}')
check "smart space: a 10 MB download that fits the 20 MB alone is refused beside the unpack ($code)" bash -c \
    "[[ $code == 507 ]] && grep -q 'not enough space' $work/spc-beside.json"
check "smart space: the unpack finishes" hwait "$z" done 30
check "smart space: ... whole" test "$(wc -c < "$spc/h/z12.bin" | tr -d ' ')" = 12000000
r=$(hg "space?folder=$spc/h&need=0" | jq_ '[d["pending"]]')
check "smart space: ... and its room is let go ($r)" test "$r" = "[0]"
rm -f "$spc/h/z12.bin"
hp jobs/clear > /dev/null

# FAT32: a file of the limit or more inside an archive, found in its headers: refused before anything is written, the archive kept, and
# no other FAT32 drive will do either; the drive that is not FAT32 takes it.
z=$(hfetch "$spc/hf" z12.zip)
check "smart space: a zip with a file over the FAT32 limit on a FAT32 drive is refused when it comes to unpacking" hwait "$z" failed 20
r=$(hjob "$z" err)
check "smart space: ... in the FAT32 words, flagged as space, nothing written ($r)" bash -c \
    "[[ '$r' == *'FAT32 and cannot hold a file of 4 GB or more'* && '$(hjob "$z" nospace)' == True ]] && [[ -f $spc/hf/z12.zip && ! -e $spc/hf/z12.bin ]]"
r=$(hjob "$z" largest)
check "smart space: the jobs list gives the biggest file, for asking the other drives ($r)" test "$r" = 12000000
r=$(hg "space?folder=$spc/hf&need=12000000&largest=$r&drives=1" | jq_ '[d["fits"], d["why"], [(x["root"].split("/")[-1], x["fits"]) for x in d["drives"]]]')
check "smart space: ... which says the FAT32 drive is out and the other is in ($r)" test "$r" = "[False, 'fat32', [('h', True), ('hf2', False)]]"
code=$(hp jobs/move -d "id=$z" --data-urlencode "folder=$spc/hf2" -o "$work/spc-hf2.json" -w '%{http_code}')
check "smart space: moved to another FAT32 drive it is refused for the file inside ($code)" bash -c \
    "[[ $code == 507 ]] && grep -q FAT32 $work/spc-hf2.json"
hp jobs/move -d "id=$z" --data-urlencode "folder=$spc/h" > /dev/null
check "smart space: moved to a drive that is not FAT32 it unpacks there" hwait "$z" done 30
check "smart space: ... whole" test "$(wc -c < "$spc/h/z12.bin" | tr -d ' ')" = 12000000
rm -f "$spc/h/z12.bin" "$work/served/z12.zip"
kill "$hold_pid" 2>/dev/null || true
rm -f "$work/free3" "$work/fs3"
# smart-space: end
fi

if [[ $DM_PART == installs || $DM_PART == records || $DM_PART == nosmp ]]; then
# ---------- installing finished downloads (ShadowMountPlus is played by tests/mock_smp.py) ----------
# A second copy of the app with a data folder of its own; the mock lists the real files below $work, and the drives
# are folders below $work/inst (DEBRID_TEST_DATA and DEBRID_TEST_MNT stand for /data and /mnt).
iport=$((18082 + off)) imock=$((18343 + off))
ibase=http://127.0.0.1:$iport
imockurl=http://127.0.0.1:$imock
idl=$work/inst/dl
idata=$work/inst/data imnt=$work/inst/mnt
mkdir -p "$idl" "$idata/homebrew" "$imnt/usb0" "$imnt/usb1" "$imnt/usb2/homebrew" "$work/inst/outside"
true > "$work/imock.log"
python3 -I "$here/tests/mock_smp.py" $imock "$work/imock.log" "$work" > "$work/imock-server.log" 2>&1 &
pids+=($!)
for _ in $(seq 50); do curl -s -o /dev/null "$imockurl/control/state" && break; sleep 0.1; done
echo "/user 1000000000000" > "$work/inst-free"
ienv=("${app_env[@]}" TORBOX_PORT=$iport TORBOX_APP_DIR=$work/app-inst TORBOX_DOWNLOADS=$idl DEBRID_SMP_PORT=$imock
    DEBRID_TEST_FREE_FILE=$work/inst-free DEBRID_TEST_DATA=$idata DEBRID_TEST_MNT=$imnt DEBRID_TEST_VERIFY_MS=3000 DEBRID_TEST_SETTLE_MS=2500 DEBRID_TEST_DESTS_TTL_MS=200 DEBRID_TEST_USER=$work/inst/user DEBRID_TEST_APP_DB=$work/inst/app.db
    DEBRID_HOMEBREW_DIR=$work/inst/brew DEBRID_TEST_CHMOD_FAIL_FILE=$work/chmod-fail)
env "${ienv[@]}" "$bin" >> "$work/app-inst.log" 2>&1 &
ipid=$!
pids+=($ipid)
for _ in $(seq 50); do curl -s "$ibase/api/status" > /dev/null && break; sleep 0.1; done

iget() { curl -s -m 20 "$ibase/api/$1"; }
ipost() { local p=$1; shift; curl -s -m 20 -H 'X-Debrid-Manager: 1' "$@" "$ibase/api/$p"; }
ictl() { curl -s -m 20 "$imockurl/control?$1" > /dev/null; }
imock_state() { curl -s "$imockurl/control/state"; }
ifield() { # path-suffix field: that field of the item whose path ends with the suffix
    iget installs | jq_ "([i for i in d['items'] if i['path'].endswith('$1')] or [{}])[0].get('$2')"
}
ipath() { iget installs | jq_ "[i['path'] for i in d['items'] if i['path'].endswith('$1')][0]"; }
wait_field() { # suffix field value seconds
    for _ in $(seq $(($4 * 10))); do [[ $(ifield "$1" "$2") == "$3" ]] && return 0; sleep 0.1; done
    echo "     $1 $2 is $(ifield "$1" "$2") (state $(ifield "$1" state): $(ifield "$1" error))"; return 1
}
wait_item() { # suffix seconds: the item is listed
    for _ in $(seq $(($2 * 10))); do [[ $(ifield "$1" path) != None ]] && return 0; sleep 0.1; done; return 1
}
ijob() { iget jobs | jq_ "([j for j in d['jobs'] if j['id']==$1] or [{}])[0].get('$2')"; }
mkpack() { python3 -I "$here/tests/make_install_pack.py" "$work/served/$1" "${@:2}"; }
ifetch() { # zip subdir [more form args]: downloads a pack into $idl/<subdir> and waits until it is unpacked
    local id
    id=$(ipost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/$1" -d "name=$1" \
        --data-urlencode "folder=$idl" --data-urlencode "subdir=$2" "${@:3}" | jq_ 'd.get("id", d.get("error"))')
    for _ in $(seq 300); do [[ $(ijob "$id" state) == done ]] && { sleep 0.3; return 0; }; sleep 0.1; done
    echo "     job $id is $(ijob "$id" state): $(ijob "$id" err)"; return 1
}
ireq() { # path-suffix form args...: POST installs/add for the item; prints "<http code> <json>"
    local p; p=$(ipath "$1"); shift
    ipost installs/add -w ' %{http_code}' --data-urlencode "path=$p" "$@"
}
icode() { ireq "$@" | python3 -I -c 'import sys; print(sys.stdin.read().rsplit(" ", 1)[1])'; }
ijson() { ireq "$@" | python3 -I -c 'import sys; print(sys.stdin.read().rsplit(" ", 1)[0])'; }
set_storage() { # free bytes of the internal drive, of usb0, then of usb2
    python3 -I - "$idata" "$imnt" "$1" "$2" "$3" <<'PY' | curl -s --data-binary @- "$imockurl/control/storage" > /dev/null
import json, sys
data, mnt, f_int, f_usb0, f_usb2 = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
def fs(free): return {"total_bytes": 1000 * 10**9, "free_bytes": free, "available_bytes": free, "used_bytes": 0, "read_only": False}
print(json.dumps({
    "mounts": [dict(fs(f_usb0), source="/dev/da0p1", mount_point=mnt + "/usb0", filesystem="exfatfs"),
               dict(fs(5 * 10**9), source="/dev/da1p1", mount_point=mnt + "/usb1", filesystem="exfatfs", read_only=True)],
    "destinations": [dict(fs(f_int), path=data + "/homebrew", mount_point=data, filesystem="ufs"),
                     dict(fs(f_usb2), path=mnt + "/usb2/homebrew", mount_point=mnt + "/usb2", filesystem="exfatfs"),
                     dict(fs(f_usb0), path=mnt + "/usb0/games", mount_point=mnt + "/usb0", filesystem="exfatfs")]}))
PY
}
export -f iget ipost ifield ipath wait_field wait_item ijob ireq icode ijson ictl
export ibase imockurl idl idata imnt
set_storage 500000000000 500000000000 500000000000
drives_refresh() { sleep 0.3; curl -s "$ibase/api/installs/destinations" > /dev/null; } # the list is trusted for 0.2 s here
reset_free() { echo "/user 1000000000000" > "$work/inst-free"; }
mkrec() { python3 -I "$here/tests/make_console_records.py" "$@"; }
iu=$work/inst/user
fi

if [[ $DM_PART == installs ]]; then
# --- the allow-list: one function builds every request, from a table of the endpoints that may be used
for ep in games/delete games/uninstall games/content/uninstall sources/delete storage/eject backports/delete packages/stream packages/install manual/add \
    games/unpack games/move games/copy "games/storage/status/../delete" "version/../games/delete" "../games/delete" "games/info/x" "Version" ""; do
    r=$(curl -s -G "$ibase/api/installs/selftest" --data-urlencode "what=call" --data-urlencode "endpoint=$ep" | jq_ 'd["http"]')
    check "allow-list: '$ep' is refused and not sent" test "$r" = 0
done
check "allow-list: nothing but the listed calls ever reached ShadowMountPlus" bash -c "! grep -q 'delete\|uninstall\|eject\|unpack\|move\|copy\|stream\|REFUSED' $work/imock.log"
check "allow-list: a listed endpoint goes through" bash -c "[[ \$(curl -s -G '$ibase/api/installs/selftest' --data-urlencode what=call --data-urlencode endpoint=version | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"http\"])') == 200 ]]"

# --- what ShadowMountPlus is, and the settings
iget installs > /dev/null; sleep 1.5 # the first look starts the detection and the polling
check "installs: ShadowMountPlus found with its version and capabilities" bash -c \
    "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; s=json.load(sys.stdin)[\"smp\"]; print(s[\"available\"], s[\"pkg_install\"], s[\"install_game_source\"], s[\"version\"])') == 'True True True 1.7-mock' ]]"
check "installs: nothing to install at first, no queue, no current job" bash -c \
    "curl -s $ibase/api/installs | python3 -I -c 'import json,sys; d=json.load(sys.stdin); assert d[\"items\"]==[] and d[\"current\"] is None and d[\"queue\"][\"entries\"]==[]'"
check "settings: install settings are off or /data/homebrew by default" bash -c \
    "curl -s $ibase/api/settings | python3 -I -c 'import json,sys; d=json.load(sys.stdin); assert d[\"auto_install\"] is False and d[\"delete_after_install\"] is False and d[\"install_destination\"]==\"/data/homebrew\"'"
check "settings: a destination outside the drives is refused" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Debrid-Manager: 1' -d install_destination=/etc $ibase/api/settings) == 403 ]]"
ipost settings -d auto_install=1 -d delete_after_install=1 --data-urlencode "install_destination=$imnt/usb2/homebrew" > /dev/null
check "settings: they are saved and reported" bash -c \
    "curl -s $ibase/api/settings | python3 -I -c 'import json,sys; d=json.load(sys.stdin); assert d[\"auto_install\"] is True and d[\"delete_after_install\"] is True and d[\"install_destination\"]==\"$imnt/usb2/homebrew\"' && grep -q '^auto_install=1\$' $work/app-inst/settings.txt && grep -q '^delete_after_install=1\$' $work/app-inst/settings.txt && grep -q '^install_destination=$imnt/usb2/homebrew\$' $work/app-inst/settings.txt"
ipost settings -d auto_install=0 -d delete_after_install=0 --data-urlencode "install_destination=$idata/homebrew" > /dev/null

# --- finding what can be installed: a PKG pack (base, patch, DLC), paged listing
mkpack pack1.zip "pkg,PPSA11111-base.pkg,PPSA11111,base,01.000.000,has_icon=1,icon_revision=r7" \
    "pkg,PPSA11111-patch.pkg,PPSA11111,patch,01.010.000" \
    "pkg,PPSA11111-dlc.pkg,PPSA11111,dlc,01.000.000,content_id=EP9999-PPSA11111_00-DLCAAAAAAAAAAAAA"
ictl limit=2
check "classify: the pack downloads and unpacks" ifetch pack1.zip pack1
check "classify: its three packages are listed through ShadowMountPlus (paged)" wait_item PPSA11111-dlc.pkg 15
check "classify: paging asked for the second page" bash -c "grep -q 'packages {\"path\": \"$idl/pack1\", \"offset\": 2}' $work/imock.log || grep -q 'packages {\"path\":\"$idl/pack1\",\"offset\":2}' $work/imock.log"
check "classify: base fields" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"PPSA11111-base.pkg\")][0]; print(i[\"title_id\"], i[\"kind\"], i[\"version\"], i[\"source_type\"], i[\"size\"], i[\"state\"], i[\"has_icon\"], i[\"icon_revision\"], i[\"classified_by\"])') == 'PPSA11111 base 01.000.000 pkg 100000 ready True r7 shadowmountplus' ]]"
check "classify: patch and DLC kinds, versions and content id" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; d=json.load(sys.stdin)[\"items\"]; print(sorted((x[\"kind\"], x[\"version\"], x[\"content_id\"]) for x in d))') == \"[('base', '01.000.000', ''), ('dlc', '01.000.000', 'EP9999-PPSA11111_00-DLCAAAAAAAAAAAAA'), ('patch', '01.010.000', '')]\" ]]"
ictl limit=256

# --- a download that is still going is never installed from
id=$(ipost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((6 * 1048576))?rate=1000000" \
    --data-urlencode "folder=$idl" -d subdir=busy1 -d name=busy.pkg | jq_ 'd["id"]')
sleep 1
check "busy source: the job runs" test "$(ijob "$id" state)" = downloading
r=$(ipost installs/add -w ' %{http_code}' --data-urlencode "path=$idl/busy1/busy.pkg.part")
check "busy source: a file of a running download is refused with the reason" bash -c "[[ '$r' == *'still downloading'* && '$r' == *409 ]]"
check "busy source: nothing of it is listed" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; print(any(\"busy1\" in i[\"path\"] for i in json.load(sys.stdin)[\"items\"]))') == False ]]"
ipost jobs/cancel -d id="$id" > /dev/null

# --- game folders, an image, and the art
mkpack pack2.zip "game,GameDir,PPSA22222,01.000.000" "image,disk.exfat"
check "classify: a game folder and an image" ifetch pack2.zip pack2
check "classify: the folder is listed with its measured size" wait_item GameDir 15
check "classify: folder fields" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"GameDir\")][0]; print(i[\"title_id\"], i[\"source_type\"], i[\"version\"], i[\"size\"] > 300000, i[\"has_icon\"])') == 'PPSA22222 folder 01.000.000 True True' ]]"
check "classify: the image is listed" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"disk.exfat\")][0]; print(i[\"source_type\"], i[\"size\"])') == 'image 100000' ]]"
# a pack with eboot.bin at its top: the output folder is itself the game
python3 -I - "$work/served/pack2c.zip" <<'PY'
import json, sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as z:
    z.writestr("eboot.bin", b"ELF" * 50)
    z.writestr("sce_sys/param.json", json.dumps({"titleId": "PPSA22224", "titleName": "Rooted", "contentVersion": "01.000.000"}))
PY
check "classify: the pack is unpacked" ifetch pack2c.zip pack2c
check "classify: the output folder that is itself the game is found through its parent's listing" wait_item pack2c 15
check "classify: that item is the output folder itself" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; print([x[\"path\"] for x in json.load(sys.stdin)[\"items\"] if \"pack2c\" in x[\"path\"]][0])') == '$idl/pack2c' ]]"

p2=$(ipath GameDir)
check "art: a package's icon comes through ShadowMountPlus" bash -c "curl -s -G '$ibase/api/installs/icon' --data-urlencode 'path=$(ipath PPSA11111-base.pkg)' | python3 -I -c 'import sys; d=sys.stdin.buffer.read(); sys.exit(0 if d[:8]==b\"\\x89PNG\\r\\n\\x1a\\n\" else 1)'"
check "art: the request carries the icon's revision" grep -q "packages/icon?path=.*PPSA11111-base.pkg&v=r7" "$work/imock.log"
check "art: a game folder's icon is asked with source_type=folder" bash -c "curl -s -G '$ibase/api/installs/icon' --data-urlencode 'path=$p2' | python3 -I -c 'import sys; d=sys.stdin.buffer.read(); sys.exit(0 if d[:8]==b\"\\x89PNG\\r\\n\\x1a\\n\" else 1)' && grep -q 'source_type=folder' $work/imock.log"
check "art: no icon, a 404" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -G '$ibase/api/installs/icon' --data-urlencode 'path=$(ipath PPSA11111-patch.pkg)') == 404 ]]"
check "art: pic0 and pic1 are read from the game folder" bash -c "[[ \$(curl -s -G '$ibase/api/installs/art' --data-urlencode 'path=$p2' -d kind=pic0 | tail -c 4) == pic0 && \$(curl -s -G '$ibase/api/installs/art' --data-urlencode 'path=$p2' -d kind=pic1 | tail -c 4) == pic1 ]]"
check "art: a package has no pic0" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -G '$ibase/api/installs/art' --data-urlencode 'path=$(ipath PPSA11111-base.pkg)' -d kind=pic0) == 404 ]]"
check "art: a missing .png is a 404 (the .dds fallback is not served)" bash -c "rm -f $p2/sce_sys/pic1.png; touch $p2/sce_sys/pic1.dds; [[ \$(curl -s -o /dev/null -w '%{http_code}' -G '$ibase/api/installs/art' --data-urlencode 'path=$p2' -d kind=pic1) == 404 ]]"
check "art: another kind is refused" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -G '$ibase/api/installs/art' --data-urlencode 'path=$p2' -d kind=x) == 400 ]]"

# --- paths from the client: only the output of a finished job
mkdir -p "$work/inst/outside/G/sce_sys"
cp "$p2/eboot.bin" "$work/inst/outside/G/"; cp "$p2/sce_sys/param.json" "$p2/sce_sys/icon0.png" "$p2/sce_sys/pic0.png" "$work/inst/outside/G/sce_sys/"
ln -s "$work/inst/outside" "$idl/pack1/linkdir"
for bad in "/etc/passwd" "$idl/pack1/../../../../etc/passwd" "$idl/pack1/linkdir/G" "$work/inst/outside/G" "$idl" "relative/path" ""; do
    c=$(ipost installs/add -o /dev/null -w '%{http_code}' --data-urlencode "path=$bad")
    check "paths: add refuses '$bad' ($c)" bash -c "[[ $c == 4* ]]"
done
c=$(ipost installs/add -o /dev/null -w '%{http_code}' --data-urlencode "path=$idl/pack1/../pack2/GameDir")
check "paths: a '..' path that is not the item's own path is refused ($c)" bash -c "[[ $c == 4* ]]"
c=$(curl -s -o /dev/null -w '%{http_code}' -G "$ibase/api/installs/icon" --data-urlencode "path=$idl/pack1/linkdir/G")
check "paths: icon refuses a path through a link ($c)" bash -c "[[ $c == 4* ]]"
c=$(curl -s -o /dev/null -w '%{http_code}' -G "$ibase/api/installs/art" -d kind=pic0 --data-urlencode "path=$idl/pack1/linkdir/G")
check "paths: art refuses a path through a link ($c)" bash -c "[[ $c == 4* ]]"
mkpack pack2x.zip "game,SwapDir,PPSA2X222,01.000.000"
ifetch pack2x.zip pack2x > /dev/null
wait_item SwapDir 15 || true
swap=$(ipath SwapDir)
rm -rf "$swap"; ln -s "$work/inst/outside/G" "$swap"
check "paths: a game folder swapped for a link out of the download is refused for add" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Debrid-Manager: 1' --data-urlencode 'path=$swap' $ibase/api/installs/add) == 403 ]]"
check "paths: ... and for its art and icon" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -G '$ibase/api/installs/art' --data-urlencode 'path=$swap' -d kind=pic0) == 403 && \$(curl -s -o /dev/null -w '%{http_code}' -G '$ibase/api/installs/icon' --data-urlencode 'path=$swap') == 403 ]]"
check "paths: nothing of this reached ShadowMountPlus as an install" bash -c "! grep -q 'sources/install.*outside\|sources/install.*SwapDir\|queue.*outside' $work/imock.log"
rm -f "$swap" "$idl/pack1/linkdir"

# --- the remover refuses what is not inside the download
mkdir -p "$idl/rm1/dir" "$work/inst/rm-outside"
echo secret > "$work/inst/rm-outside/secret"; echo item > "$idl/rm1/item.pkg"; echo x > "$idl/rm1/dir/a"
ln -s "$work/inst/rm-outside" "$idl/rm1/link"; ln -s "$work/inst/rm-outside" "$idl/rm1/dir/link2"
rm_try() { curl -s -G "$ibase/api/installs/selftest" -d what=remove --data-urlencode "folder=$1" --data-urlencode "root=$2" --data-urlencode "path=$3" | jq_ 'd["removed"]'; }
export -f rm_try
check "remove: a path outside the download is refused" bash -c "[[ \$(rm_try $idl $idl/rm1 $work/inst/rm-outside/secret) == False ]] && test -e $work/inst/rm-outside/secret"
check "remove: a link is refused and its target kept" bash -c "[[ \$(rm_try $idl $idl/rm1 $idl/rm1/link) == False ]] && test -e $work/inst/rm-outside/secret"
check "remove: a path that goes through a link is refused" bash -c "[[ \$(rm_try $idl $idl/rm1 $idl/rm1/link/secret) == False ]] && test -e $work/inst/rm-outside/secret"
check "remove: '..' out of the download is refused" bash -c "[[ \$(rm_try $idl $idl/rm1 $idl/rm1/../../inst/rm-outside/secret) == False ]] && test -e $work/inst/rm-outside/secret"
check "remove: a download outside the download folder is refused" bash -c "[[ \$(rm_try $idl $work/inst/rm-outside $work/inst/rm-outside/secret) == False ]] && test -e $work/inst/rm-outside/secret"
check "remove: the download folder itself is refused" bash -c "[[ \$(rm_try $idl $idl $idl) == False ]] && test -d $idl && test -e $idl/rm1/item.pkg"
check "remove: nothing that is not there" bash -c "[[ \$(rm_try $idl $idl/rm1 $idl/rm1/nothing) == False ]]"
check "remove: a file inside the download goes" bash -c "[[ \$(rm_try $idl $idl/rm1 $idl/rm1/item.pkg) == True ]] && test ! -e $idl/rm1/item.pkg"
check "remove: a folder goes, a link inside it is removed and not followed" bash -c "[[ \$(rm_try $idl $idl/rm1 $idl/rm1/dir) == True ]] && test ! -e $idl/rm1/dir && test -e $work/inst/rm-outside/secret"
rm -rf "$idl/rm1" "$work/inst/rm-outside"

# --- a game folder is made runnable (0777, as the console scene has it) before ShadowMountPlus copies it, as far as the drive
# allows: a mode it will not take, or a folder that is too deep, is logged and the install goes on (the copy decides, below).
# The walk never follows a link, stays inside the download, and stops at its depth limit (40 levels below the game folder).
mkdir -p "$work/inst/rn-outside/dir"
echo secret > "$work/inst/rn-outside/dir/secret"; chmod 600 "$work/inst/rn-outside/dir/secret"; chmod 700 "$work/inst/rn-outside/dir"
echo target > "$work/inst/rn-outside/file"; chmod 600 "$work/inst/rn-outside/file"
rn=$idl/rn1/G
mk_game() { # folder: the layout of two real games (before modes: files 0644 or 0666, a 0700 subfolder), links, a pipe
    local g=$1
    mkdir -p "$g/sce_module" "$g/prx" "$g/a/b/c" "$g/data" "$g/sub" "$g/up/level"
    for f in eboot.bin sce_module/libc.prx prx/eossdk-ps5-shipping.prx a/b/c/x.sprx sce_module/libfoo.prx.esbak data/blob.dat sub/x.bin up/level/y.sprx; do echo "$f" > "$g/$f"; done
    chmod 644 "$g/eboot.bin" "$g/a/b/c/x.sprx" "$g/sce_module/libfoo.prx.esbak"
    chmod 666 "$g/sce_module/libc.prx" "$g/prx/eossdk-ps5-shipping.prx" "$g/data/blob.dat"; chmod 600 "$g/sub/x.bin"; chmod 700 "$g/sub"
    chmod 555 "$g/up/level"; chmod 0 "$g/up/level/y.sprx"
    ln -s "$work/inst/rn-outside/dir" "$g/lnk"; ln -s "$work/inst/rn-outside/file" "$g/lnk2"; ln -s nowhere "$g/dangling"
    mkfifo -m 600 "$g/pipe"
}
export -f mk_game
mk_game "$rn"
deep=$rn; for _ in $(seq 39); do deep=$deep/d; done # the 40th level below the game folder holds the file: on the limit
mkdir -p "$deep"; echo l > "$deep/limit.prx"; chmod 644 "$deep/limit.prx"
run_try() { curl -s -G "$ibase/api/installs/selftest" -d what=runnable --data-urlencode "folder=$1" --data-urlencode "root=$2" --data-urlencode "path=$3" | jq_ 'd["ok"], d["why"]'; }
export -f run_try
check "runnable: a game folder is accepted" bash -c "[[ \$(run_try $idl $idl/rn1 $rn) == 'True ' ]]"
check "runnable: its files and folders are 777 (a 0 mode file, a closed folder, the file on the limit)" python3 -I - "$rn" "$deep" <<'PY'
import os, stat, sys
root, deep = sys.argv[1], sys.argv[2]
bad = []
for r, dirs, files in os.walk(root):
    for n in dirs + files:
        p = os.path.join(r, n)
        st = os.lstat(p)
        if stat.S_ISLNK(st.st_mode) or stat.S_ISFIFO(st.st_mode):
            continue
        if stat.S_IMODE(st.st_mode) != 0o777:
            bad.append((p, oct(stat.S_IMODE(st.st_mode))))
sys.exit(1 if bad or stat.S_IMODE(os.lstat(deep + "/limit.prx").st_mode) != 0o777 else 0)
PY
check "runnable: the real layouts: eboot.bin, both modules, the deep .sprx, the .prx.esbak and the data file are all 777" bash -c "cd $rn && [[ \$(file_mode eboot.bin)/\$(file_mode sce_module/libc.prx)/\$(file_mode prx/eossdk-ps5-shipping.prx)/\$(file_mode a/b/c/x.sprx)/\$(file_mode sce_module/libfoo.prx.esbak)/\$(file_mode data/blob.dat)/\$(file_mode sub) == 777/777/777/777/777/777/777 ]]"
check "runnable: links are not followed (their targets keep their modes) and stay links" bash -c "[[ -L $rn/lnk && -L $rn/lnk2 && -L $rn/dangling && \$(file_mode $work/inst/rn-outside/dir) == 700 && \$(file_mode $work/inst/rn-outside/dir/secret) == 600 && \$(file_mode $work/inst/rn-outside/file) == 600 && \$(cat $work/inst/rn-outside/file) == target && \$(readlink $rn/lnk) == $work/inst/rn-outside/dir ]]"
check "runnable: something that is not a file or folder is left alone" bash -c "[[ -p $rn/pipe && \$(file_mode $rn/pipe) == 600 ]]"
c1=$(python3 -I -c "import os; print(os.lstat('$rn/eboot.bin').st_ctime_ns)")
sleep 0.05
check "runnable: ... and a second pass changes nothing that is 777 already (no writes)" bash -c "[[ \$(run_try $idl $idl/rn1 $rn) == 'True ' && \$(python3 -I -c \"import os; print(os.lstat('$rn/eboot.bin').st_ctime_ns)\") == '$c1' ]]"
# a file one level too deep is not reached
mkdir -p "$idl/rn2/G"; deep2=$idl/rn2/G; for _ in $(seq 40); do deep2=$deep2/d; done
mkdir -p "$deep2"; echo l > "$deep2/toodeep.prx"; chmod 644 "$deep2/toodeep.prx"
check "runnable: a file below the depth limit is not reached and does not stop it (the copy decides)" bash -c "[[ \$(run_try $idl $idl/rn2 $idl/rn2/G) == 'True ' && \$(file_mode $deep2/toodeep.prx) == 644 && \$(file_mode $idl/rn2/G) == 777 ]]"
check "runnable: ... and the log says where it stopped, once" bash -c "[[ \$(grep -c 'downloaded files .*rn2/G: 41 set to 0777; it stopped at .*toodeep.prx: File name too long; going on, the copy is checked after the install' $work/app-inst/log.txt) == 1 ]]"
check "runnable: a path outside the download is refused and not changed" bash -c "[[ \$(run_try $idl $idl/rn1 $work/inst/rn-outside/dir) == False* && \$(file_mode $work/inst/rn-outside/dir) == 700 ]]"
check "runnable: a link is refused (its target keeps its mode)" bash -c "[[ \$(run_try $idl $idl/rn1 $rn/lnk) == False* && \$(file_mode $work/inst/rn-outside/dir) == 700 ]]"
check "runnable: a path that goes through '..' out of the download is refused" bash -c "[[ \$(run_try $idl $idl/rn1 $rn/../../../inst/rn-outside/dir) == False* && \$(file_mode $work/inst/rn-outside/dir) == 700 ]]"
check "runnable: a download outside the download folder is refused" bash -c "[[ \$(run_try $idl $work/inst/rn-outside $work/inst/rn-outside/dir) == False* && \$(file_mode $work/inst/rn-outside/dir) == 700 ]]"
check "runnable: the download folder itself as the download is refused" bash -c "[[ \$(run_try $idl $idl $rn) == False* ]]"
check "runnable: nothing that is not there, and no plain file, is accepted" bash -c "[[ \$(run_try $idl $idl/rn1 $rn/none) == False* && \$(run_try $idl $idl/rn1 $rn/eboot.bin) == False* ]]"
rm -rf "$idl/rn1" "$idl/rn2"

# --- the copy ShadowMountPlus made: made 0777 too, and read back. Only a folder, eboot.bin or a module that does not end up
# with its execute bits fails it, with the exact path; links are not followed and nothing outside the homebrew folder is touched.
rh=$work/inst/rn-home
copy_try() { curl -s -G "$ibase/api/installs/selftest" -d what=copy --data-urlencode "folder=$1" --data-urlencode "path=$2" | jq_ 'd["rc"], d["why"]'; }
all_777() { # folder: every file and folder below it that is not a link or a pipe is 0777
    python3 -I - "$1" <<'PY'
import os, stat, sys
bad = []
for r, dirs, files in os.walk(sys.argv[1]):
    for n in dirs + files:
        st = os.lstat(os.path.join(r, n))
        if not (stat.S_ISLNK(st.st_mode) or stat.S_ISFIFO(st.st_mode)) and stat.S_IMODE(st.st_mode) != 0o777:
            bad.append(os.path.join(r, n))
sys.exit(1 if bad or stat.S_IMODE(os.lstat(sys.argv[1]).st_mode) != 0o777 else 0)
PY
}
export -f copy_try all_777
mkdir -p "$rh"; mk_game "$rh/Game"
check "copy: a copy with files at 644 and 666 and a closed folder is repaired" bash -c "[[ \$(copy_try $rh Game) == '0 ' ]] && all_777 $rh/Game"
check "copy: ... its links were not followed, their targets keep their modes" bash -c "[[ -L $rh/Game/lnk && \$(file_mode $work/inst/rn-outside/dir) == 700 && \$(file_mode $work/inst/rn-outside/dir/secret) == 600 && \$(file_mode $work/inst/rn-outside/file) == 600 && \$(file_mode $rh/Game/pipe) == 600 ]]"
rm_game() { chmod -R u+rwx "$1" 2> /dev/null || true; rm -rf "$1"; } # a layout with closed folders and a file of mode 0
for m in "eboot.bin 644 eboot.bin" "libc.prx 666 sce_module/libc.prx" "eossdk-ps5-shipping.prx 666 prx/eossdk-ps5-shipping.prx" "x.sprx 644 a/b/c/x.sprx" "sub 700 sub"; do
    read -r hook_name hook_mode hook_rel <<<"$m"
    rm_game "$rh/Game"; mk_game "$rh/Game"; echo "copy $hook_name" > "$work/chmod-fail"
    check "copy: $hook_rel that keeps its mode $hook_mode fails it with its path" bash -c "[[ \$(copy_try $rh Game) == \"-1 Game/$hook_rel could not be made runnable: its mode is 0$hook_mode.\" ]]"
done
for m in "libfoo.prx.esbak sce_module/libfoo.prx.esbak 644" "blob.dat data/blob.dat 666"; do
    read -r hook_name hook_rel hook_mode <<<"$m"
    rm_game "$rh/Game"; mk_game "$rh/Game"; echo "copy $hook_name" > "$work/chmod-fail"
    check "copy: $hook_rel (an ordinary file, not a module) that keeps its mode does not fail it" bash -c "[[ \$(copy_try $rh Game) == '0 ' && \$(file_mode $rh/Game/$hook_rel) == $hook_mode ]]"
done
rm -f "$work/chmod-fail"
ln -s "$work/inst/rn-outside/dir" "$rh/linked"
check "copy: a copy that is a link is refused and its target is not touched" bash -c "[[ \$(copy_try $rh linked) == -1* && \$(file_mode $work/inst/rn-outside/dir) == 700 && \$(file_mode $work/inst/rn-outside/dir/secret) == 600 ]]"
check "copy: nothing there is not a failure (ShadowMountPlus may run the game from its source)" bash -c "[[ \$(copy_try $rh Nothing) == '1 ' ]]"
deep3=Deep; for _ in $(seq 40); do deep3=$deep3/d; done # a file on level 41 of the copy: more than a game has
mkdir -p "$rh/$deep3"; echo l > "$rh/$deep3/toodeep.prx"
check "copy: a copy that is too deep fails with the path of the first entry below the limit" bash -c "[[ \$(copy_try $rh Deep) == \"-1 $deep3/toodeep.prx could not be made runnable: File name too long.\" ]]"
rm_game "$rh"; rm -rf "$work/inst/rn-outside"

# --- guards: a patch without its base, then the base first
r=$(ireq PPSA11111-patch.pkg)
check "base: a patch whose base is not installed is refused with a warning" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1].rsplit(\" \",1)[0]); print(d[\"code\"], d[\"error\"], d[\"offer_base_first\"], d[\"base_path\"].endswith(\"PPSA11111-base.pkg\"))' '$r') == 'base_missing The base game is not installed. True True' ]]"
check "base: the item says so too" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"PPSA11111-patch.pkg\")][0]; print(i[\"base_missing\"], i[\"warning\"], i[\"base_path\"].endswith(\"-base.pkg\"))') == 'True The base game is not installed True' ]]"
ictl install_ms=1200
r=$(ireq PPSA11111-patch.pkg -d base_first=1)
check "base: asking for the base first is accepted" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "base: the base is installed" wait_field PPSA11111-base.pkg state installed 25
check "base: the patch is installed after it" wait_field PPSA11111-patch.pkg state installed 25
check "base: ShadowMountPlus got the base first" bash -c "python3 -I - '$imockurl' <<'PY'
import json, sys, urllib.request
d = json.load(urllib.request.urlopen(sys.argv[1] + '/control/state'))
g = d['games']['PPSA11111']
adds = [l for l in open('$work/imock.log') if 'queue' in l and '\"add\"' in l]
assert g['installed_pkg'] and g['patch']['version'] == '01.010.000', g
assert 'base.pkg' in adds[0] and 'patch.pkg' in adds[1], adds
PY"
check "base: the installed items are confirmed and nothing was deleted (the setting is off)" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"PPSA11111-base.pkg\")][0]; print(i[\"confirmed\"], i[\"cleanup\"], i[\"deleted_after_install\"])') == 'True off False' ]] && test -e $(ipath PPSA11111-base.pkg)"
check "queue: ShadowMountPlus started the queue only when it was idle" bash -c "[[ \$(grep -c 'queue.*\"start\"' $work/imock.log) -le 2 ]]"
ictl install_ms=600

# --- already installed, older, DLC
check "installed: the installed items are marked after a new listing" wait_field PPSA11111-base.pkg already_installed True 15
r=$(ireq PPSA11111-base.pkg)
check "installed: adding it again needs a confirmation" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1].rsplit(\" \",1)[0]); print(d[\"code\"], d[\"needs_confirmation\"], d[\"error\"])' '$r') == 'already_installed True Already installed.' ]]"
mkpack pack1o.zip "pkg,PPSA11111-patch-old.pkg,PPSA11111,patch,01.000.000"
check "installed: an older patch downloads" ifetch pack1o.zip pack1o
wait_item PPSA11111-patch-old.pkg 15 || true
check "installed: it is marked as older than what is installed" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"patch-old.pkg\")][0]; print(i[\"already_installed\"], i[\"newer_installed\"], i[\"installed_version\"])') == 'True True 01.010.000' ]]"
r=$(ireq patch-old.pkg)
check "installed: installing an older version needs an explicit confirmation" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1].rsplit(\" \",1)[0]); print(d[\"code\"], d[\"needs_confirmation\"], \"newer version 01.010.000\" in d[\"error\"])' '$r') == 'older True True' ]]"
r=$(ireq patch-old.pkg -d confirm=1)
check "installed: with the confirmation it goes ahead" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
r=$(ireq PPSA11111-dlc.pkg)
check "installed: DLC is accepted" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "installed: the DLC shows installed" wait_field PPSA11111-dlc.pkg state installed 25

# --- guards: room
reset_free
mkpack pack3s.zip "pkg,PPSA33000-big.pkg,PPSA33000,base,01.000.000,size_bytes=2000000000"
ifetch pack3s.zip pack3s > /dev/null
wait_item PPSA33000-big.pkg 15 || true
# 2,000,000,000 bytes plus 5 % plus 1 GiB is 3,173,741,824
echo "/user 3173741823" > "$work/inst-free"
r=$(ireq PPSA33000-big.pkg)
check "space: one byte short of the margin (size + 5 % + 1 GiB) is refused" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1].rsplit(\" \",1)[0]); print(d[\"code\"], d[\"error\"])' '$r') == 'space There is not enough room on the console to install this. It needs about 3.0 GB and 3.0 GB is free.' && '$r' == *' 507' ]]"
check "space: a refused install did not reach ShadowMountPlus" bash -c "! grep -q 'big.pkg' $work/imock.log"
echo "/user 3173741824" > "$work/inst-free"
r=$(ireq PPSA33000-big.pkg)
check "space: exactly the margin is accepted" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "space: ... and installs" wait_field PPSA33000-big.pkg state installed 20
reset_free
# a folder needs room on the chosen drive: ~300 KB plus the 1 GiB margin
set_storage 500000000000 1000000000 500000000000
drives_refresh
r=$(ireq GameDir -d "destination=$imnt/usb0/homebrew")
check "space: a drive with less than 1 GiB of room refuses a game folder, naming the drive" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1].rsplit(\" \",1)[0]); print(d[\"code\"], \"USB drive 1\" in d[\"error\"])' '$r') == 'space True' ]]"
set_storage 500000000000 500000000000 500000000000
drives_refresh

# --- the drives, and a folder installed to one
check "drives: the listed drives, with their homebrew folders, room and labels" bash -c "[[ \$(sleep 0.3; curl -s '$ibase/api/installs/destinations' | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print([(x[\"label\"], x[\"path\"].replace(\"$work/inst\",\"\"), x[\"exists\"], x[\"free\"]) for x in d[\"destinations\"]])') == \"[('Internal storage', '/data/homebrew', True, 500000000000), ('USB drive 1', '/mnt/usb0/homebrew', False, 500000000000), ('USB drive 3', '/mnt/usb2/homebrew', True, 500000000000)]\" ]]"
check "drives: a read-only drive and a scanned folder are not offered" bash -c "! curl -s $ibase/api/installs/destinations | grep -q 'usb1\|usb0/games'"
check "drives: the saved choice is reported as the selected one" bash -c "[[ \$(curl -s $ibase/api/installs/destinations | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"selected\"])') == '$idata/homebrew' ]]"
r=$(ireq GameDir -d "destination=/mnt/usb9/homebrew")
check "drives: a destination that is not listed is refused" bash -c "[[ '$r' == *destination* && '$r' == *400 ]]"
r=$(ireq GameDir -d "destination=$imnt/usb0/homebrew")
check "folder: Add to library is accepted" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "folder: the drive's missing homebrew folder is made through ShadowMountPlus" bash -c "grep -q 'files/mkdir' $work/imock.log && test -d $imnt/usb0/homebrew"
check "folder: it is copied and shows installed" wait_field GameDir state installed 25
check "folder: ShadowMountPlus got the folder and the drive's homebrew folder" bash -c "grep -q 'sources/install {\"path\": \"$idl/pack2/GameDir\", \"destination_dir\": \"$imnt/usb0/homebrew\"}\|sources/install {\"path\":\"$idl/pack2/GameDir\",\"destination_dir\":\"$imnt/usb0/homebrew\"}' $work/imock.log && test -f $imnt/usb0/homebrew/GameDir/eboot.bin"
check "folder: the confirmed copy is registered, not deleted (the setting is off)" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"pack2/GameDir\")][0]; print(i[\"confirmed\"], i[\"deleted_after_install\"])') == 'True False' ]] && test -d $p2"
check "folder: the chosen drive is the new default" grep -q "^install_destination=$imnt/usb0/homebrew\$" "$work/app-inst/settings.txt"
r=$(ireq disk.exfat)
check "image: an image goes to the saved drive" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "image: it is copied" wait_field disk.exfat state installed 25
check "image: an image has no title to check, so it is not confirmed" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"disk.exfat\")][0]; print(i[\"confirmed\"])') == False ]] && test -f $imnt/usb0/homebrew/disk.exfat"
# --- ... and through the install itself: what ShadowMountPlus copies is already runnable (the mock copies each file with
# its own mode, as ShadowMountPlus does), a link in the folder is not followed, a mode the source drive will not take is only
# logged, and what decides is the copy: repaired, read back, and the item fails with the path when a required file is wrong
mkpack pack2r.zip "game,RunDir,PPSA2R222,01.000.000" "game,FailDir,PPSA2S222,01.000.000" \
    "realgame,RealDir,PPSA2T222,01.000.000" "realgame,RealFail,PPSA2U222,01.000.000"
check "runnable install: the pack downloads" ifetch pack2r.zip pack2r
wait_item RunDir 15 || true; wait_item FailDir 15 || true
rd=$(ipath RunDir); sd=$(ipath FailDir)
echo target > "$work/inst/ri-target"; chmod 600 "$work/inst/ri-target"
chmod 644 "$rd/eboot.bin" "$rd/data.bin"; chmod 700 "$rd/sce_sys"; ln -s "$work/inst/ri-target" "$rd/link.bin"
chmod 644 "$sd/eboot.bin"
check "runnable install: the files are not runnable to begin with" bash -c "[[ \$(file_mode $rd/eboot.bin) == 644 && \$(file_mode $rd/sce_sys) == 700 ]]"
echo "source eboot.bin" > "$work/chmod-fail"
r=$(ireq FailDir -d "destination=$imnt/usb0/homebrew")
check "runnable install: a mode the source drive will not take is accepted by the button ..." bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "runnable install: ... and the install goes on (an exFAT drive refuses chmod): the copy decides" wait_field FailDir state installed 25
check "runnable install: the source file kept its mode, and the refusal is in the log once" bash -c "[[ \$(file_mode $sd/eboot.bin) == 644 && \$(grep -c 'downloaded files .*/FailDir: .* set to 0777; 1 could not be set (the first, .*/FailDir/eboot.bin: Operation not permitted); going on, the copy is checked after the install' $work/app-inst/log.txt) == 1 ]]"
check "runnable install: ShadowMountPlus copied it, and the copy is runnable" bash -c "grep -q 'sources/install.*FailDir' $work/imock.log && [[ \$(file_mode $imnt/usb0/homebrew/FailDir/eboot.bin) == 777 ]]"
rm -f "$work/chmod-fail"
r=$(ireq RunDir -d "destination=$imnt/usb0/homebrew")
check "runnable install: a game folder with files that do not run is accepted" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "runnable install: it is copied and shows installed" wait_field RunDir state installed 25
check "runnable install: its files and folders are 777 in the source" bash -c "[[ \$(file_mode $rd/eboot.bin) == 777 && \$(file_mode $rd/data.bin) == 777 && \$(file_mode $rd/sce_sys) == 777 && \$(file_mode $rd/sce_sys/param.json) == 777 ]]"
check "runnable install: ... and so are the copies on the drive" bash -c "[[ \$(file_mode $imnt/usb0/homebrew/RunDir/eboot.bin) == 777 && \$(file_mode $imnt/usb0/homebrew/RunDir/sce_sys) == 777 ]]"
check "runnable install: the link in the folder was not followed" bash -c "[[ -L $rd/link.bin && \$(file_mode $work/inst/ri-target) == 600 && \$(cat $work/inst/ri-target) == target ]]"
# the copy ends up with modes of its own (a drive that keeps them): it is repaired and read back before it counts as installed
wait_item RealDir 15 || true; wait_item RealFail 15 || true
rdir=$(ipath RealDir); rfail=$(ipath RealFail)
ictl "copy_file_mode=666&copy_dir_mode=700&copy_modes=eboot.bin:644,x.sprx:644,libfoo.prx.esbak:644"
r=$(ireq RealDir -d "destination=$imnt/usb0/homebrew")
check "copy install: a copy left at eboot.bin 644, the modules 666 and 644, folders 700 is installed" wait_field RealDir state installed 25
cp_=$imnt/usb0/homebrew/RealDir
check "copy install: ... the step was needed (the log says what it set)" bash -c "grep -q 'the copy .*/RealDir: [1-9][0-9]* set to 0777' $work/app-inst/log.txt"
check "copy install: ... eboot.bin, both modules, the deep .sprx and every folder are 777 now" bash -c "[[ \$(file_mode $cp_/eboot.bin)/\$(file_mode $cp_/sce_module/libc.prx)/\$(file_mode $cp_/prx/eossdk-ps5-shipping.prx)/\$(file_mode $cp_/a/b/c/x.sprx)/\$(file_mode $cp_/a/b)/\$(file_mode $cp_) == 777/777/777/777/777/777 ]] && all_777 $cp_"
check "copy install: ... and the .prx.esbak and the data file too (everything is 777)" bash -c "[[ \$(file_mode $cp_/sce_module/libfoo.prx.esbak) == 777 && \$(file_mode $cp_/data/blob.dat) == 777 ]]"
ipost settings -d delete_after_install=1 > /dev/null
echo "copy eossdk-ps5-shipping.prx" > "$work/chmod-fail"
r=$(ireq RealFail -d "destination=$imnt/usb0/homebrew")
check "copy install: a module that cannot be made executable on the copy fails the item" wait_field RealFail state failed 25
check "copy install: ... naming its path and the mode" bash -c "[[ \$(ifield RealFail error) == 'RealFail/prx/eossdk-ps5-shipping.prx could not be made runnable: its mode is 0666.' ]]"
check "copy install: ... it is not confirmed, and its downloaded files are not cleaned up" bash -c "[[ \$(ifield RealFail confirmed) == False && \$(ifield RealFail cleanup) == off && \$(ifield RealFail deleted_after_install) == False ]] && test -d $rfail && test -s $rfail/eboot.bin"
rm -f "$work/chmod-fail"
ipost settings -d delete_after_install=0 > /dev/null
ictl "copy_file_mode=&copy_dir_mode=&copy_modes="
ipost settings --data-urlencode "install_destination=$idata/homebrew" > /dev/null

# --- retry and cancel
mkpack pack3.zip "pkg,PPSA33333-base.pkg,PPSA33333,base,01.000.000" "pkg,PPSA33334-base.pkg,PPSA33334,base,01.000.000"
check "retry: the pack downloads" ifetch pack3.zip pack3
wait_item PPSA33333-base.pkg 15 || true
ictl fail=PPSA33333
r=$(ireq PPSA33333-base.pkg)
check "retry: the install is accepted" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "retry: a failed install says why" wait_field PPSA33333-base.pkg state failed 20
check "retry: the reason is shown and the files are kept" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"PPSA33333-base.pkg\")][0]; print(i[\"error\"], i[\"can_install\"])') == 'AppInstUtil failed (mock) True' ]] && test -s $(ipath PPSA33333-base.pkg)"
check "retry: the failed entry is taken out of the queue" bash -c "[[ \$(curl -s '$imockurl/control/state' | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"queue\"])') == '[]' ]]"
ictl fail=
r=$(ireq PPSA33333-base.pkg)
check "retry: Retry installs it" bash -c "[[ '$r' == *'\"ok\":true'* ]]"
check "retry: and it works" wait_field PPSA33333-base.pkg state installed 20
ictl install_ms=4000
r=$(ireq PPSA33334-base.pkg)
check "cancel: a slow install starts" wait_field PPSA33334-base.pkg state installing 10
check "cancel: it can be cancelled" bash -c "[[ \$(curl -s -H 'X-Debrid-Manager: 1' --data-urlencode 'path=$(ipath PPSA33334-base.pkg)' $ibase/api/installs/cancel) == *true* ]]"
check "cancel: it goes back to ready, cancelled, with its files" wait_field PPSA33334-base.pkg state ready 20
check "cancel: the queue is clean and the files are kept" bash -c "[[ \$(curl -s '$imockurl/control/state' | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"queue\"])') == '[]' && \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"PPSA33334-base.pkg\")][0]; print(i[\"note\"])') == 'Cancelled.' ]] && test -s $(ipath PPSA33334-base.pkg)"
ictl install_ms=600


# --- Delete after successful installation: only after a positive check, and only the item's own files
ipost settings -d auto_install=0 -d delete_after_install=1 --data-urlencode "install_destination=$idata/homebrew" > /dev/null
mkpack pack5.zip "pkg,PPSA55001-base.pkg,PPSA55001,base,01.000.000" "pkg,PPSA55001-patch.pkg,PPSA55001,patch,01.001.000" \
    "pkg,PPSA55001-dlc.pkg,PPSA55001,dlc,01.000.000,content_id=EP9999-PPSA55001_00-DLCBBBBBBBBBBBBB" "game,Del1,PPSA55002,01.000.000"
ifetch pack5.zip pack5 > /dev/null
wait_item PPSA55001-base.pkg 15 || true; wait_item Del1 15 || true
b5=$(ipath PPSA55001-base.pkg); p5=$(ipath PPSA55001-patch.pkg); d5=$(ipath PPSA55001-dlc.pkg); g5=$(ipath Del1)
ireq PPSA55001-base.pkg > /dev/null
check "delete: a base is installed" wait_field PPSA55001-base.pkg state installed 25
check "delete: it is confirmed through games/info, then its package is removed" wait_field PPSA55001-base.pkg cleanup deleted 25
check "delete: the record says so and the file is gone" bash -c "[[ \$(ifield PPSA55001-base.pkg deleted_after_install) == True && \$(ifield PPSA55001-base.pkg confirmed) == True ]] && test ! -e $b5"
check "delete: only that package went, the others of the download are still there" bash -c "test -s $p5 && test -s $d5 && test -d $g5"
check "delete: a removed item cannot be installed again" bash -c "[[ \$(icode PPSA55001-base.pkg) == 409 ]]"

# another install still needs these files: an entry in ShadowMountPlus's queue (put there by someone else) that lies inside
# the item's path keeps the item's files, with that reason, even though the install itself is confirmed
mkpack pack5b.zip "pkg,PPSA55101-base.pkg,PPSA55101,base,01.000.000" "pkg,PPSA55102-base.pkg,PPSA55102,base,01.000.000"
ifetch pack5b.zip pack5b > /dev/null
wait_item PPSA55101-base.pkg 15 || true
b51=$(ipath PPSA55101-base.pkg); b52=$(ipath PPSA55102-base.pkg)
ictl install_ms=2500
ireq PPSA55101-base.pkg > /dev/null
wait_field PPSA55101-base.pkg state installing 15 > /dev/null || true
curl -s -m 5 --data-binary "{\"path\":\"$b51/part.bin\",\"title_id\":\"PPSA55199\"}" "$imockurl/control/queue" > /dev/null
check "guard: the confirmed install keeps its package while another queue entry lies inside its path" wait_field PPSA55101-base.pkg cleanup kept 40
check "guard: ... with the reason 'Another install still needs these files.', confirmed, the file is there" bash -c "[[ \$(ifield PPSA55101-base.pkg kept_reason) == 'Another install still needs these files.' && \$(ifield PPSA55101-base.pkg confirmed) == True && \$(ifield PPSA55101-base.pkg deleted_after_install) == False ]] && test -s $b51"
check "guard: an unrelated package of the same download is not held by it" bash -c "test -s $b52"
ictl install_ms=600
ireq PPSA55001-patch.pkg > /dev/null
check "delete: a patch (its version equals the package's) is removed" wait_field PPSA55001-patch.pkg cleanup deleted 25
check "delete: the patch file is gone" test ! -e "$p5"
ireq PPSA55001-dlc.pkg > /dev/null
check "delete: DLC (its content id is in the title's list) is removed" wait_field PPSA55001-dlc.pkg cleanup deleted 25
ireq Del1 > /dev/null
check "delete: a game folder (eboot.bin and param.json match, listed from the destination) is removed" wait_field Del1 cleanup deleted 30
check "delete: the folder is gone and its copy is in place" bash -c "test ! -e $g5 && test -f $idata/homebrew/Del1/eboot.bin && test -f $idata/homebrew/Del1/sce_sys/param.json"
check "delete: the download folder itself is still there" test -d "$idl"
check "delete: ShadowMountPlus was never asked to delete or uninstall anything" bash -c "! grep -qi 'delete\|uninstall\|eject' $work/imock.log"

# what is kept: no positive check, no deletion
mkpack pack6.zip "pkg,PPSA66001-base.pkg,PPSA66001,base,01.000.000" "pkg,PPSA66002-base.pkg,PPSA66002,base,01.000.000" \
    "pkg,PPSA66002-patch.pkg,PPSA66002,patch,01.001.000" "pkg,PPSA66006-base.pkg,PPSA66006,base,01.000.000" \
    "game,Keep1,PPSA66003,01.000.000" "game,Keep2,PPSA66004,01.000.000" "game,Keep3,PPSA66005,01.000.000"
ifetch pack6.zip pack6 > /dev/null
wait_item Keep3 15 || true
ictl fail=PPSA66001
ireq PPSA66001-base.pkg > /dev/null
check "keep: an install that fails in the queue keeps its package" wait_field PPSA66001-base.pkg state failed 25
check "keep: ... which is there and not marked deleted" bash -c "test -s $(ipath PPSA66001-base.pkg) && [[ \$(ifield PPSA66001-base.pkg deleted_after_install) == False ]]"
ictl fail=
ireq PPSA66002-base.pkg > /dev/null
check "keep: (a base, to have something to patch)" wait_field PPSA66002-base.pkg cleanup deleted 25
ictl patch_version=09.009.009
ireq PPSA66002-patch.pkg > /dev/null
check "keep: a patch whose installed version differs from the package's is kept" wait_field PPSA66002-patch.pkg cleanup kept 25
check "keep: ... with its reason, not confirmed" bash -c "[[ \$(ifield PPSA66002-patch.pkg confirmed) == False && -n \$(ifield PPSA66002-patch.pkg kept_reason) ]] && test -s $(ipath PPSA66002-patch.pkg)"
ictl patch_version=
ictl skip_register=PPSA66006
ireq PPSA66006-base.pkg > /dev/null
check "keep: a package ShadowMountPlus did not register is kept (not confirmed)" wait_field PPSA66006-base.pkg cleanup kept 25
check "keep: ... and its file is there" test -s "$(ipath PPSA66006-base.pkg)"

# ShadowMountPlus answers but gives no patch version: the console's records may say, under the same rules
mkpack pack6b.zip "pkg,PPSA66011-base.pkg,PPSA66011,base,01.000.000" "pkg,PPSA66011-patch.pkg,PPSA66011,patch,01.001.000" \
    "pkg,PPSA66012-base.pkg,PPSA66012,base,01.000.000" "pkg,PPSA66012-patch.pkg,PPSA66012,patch,01.001.000"
ifetch pack6b.zip pack6b > /dev/null
wait_item PPSA66012-patch.pkg 15 || true
ireq PPSA66011-base.pkg > /dev/null
ireq PPSA66012-base.pkg > /dev/null
check "records fill in: (bases, to have something to patch)" bash -c "for _ in \$(seq 250); do [[ \$(ifield PPSA66011-base.pkg state) == installed && \$(ifield PPSA66012-base.pkg state) == installed ]] && exit 0; sleep 0.1; done; exit 1"
ictl patch_version=
mkrec install "$iu" PPSA66011 patch 01.001.000 size=100000
ireq PPSA66011-patch.pkg > /dev/null
check "records fill in: no patch version from ShadowMountPlus, the installed patch.pkg agrees and settled: removed" wait_field PPSA66011-patch.pkg cleanup deleted 40
check "records fill in: ... confirmed, the file is gone" bash -c "[[ \$(ifield PPSA66011-patch.pkg confirmed) == True ]] && test ! -e $(ipath PPSA66011-patch.pkg 2>/dev/null || echo /nonexistent)"
ireq PPSA66012-patch.pkg > /dev/null
check "records fill in: no patch version and nothing in the records: kept" wait_field PPSA66012-patch.pkg cleanup kept 40
check "records fill in: ... with 'The installed patch version could not be read.'" bash -c "[[ \$(ifield PPSA66012-patch.pkg kept_reason) == 'The installed patch version could not be read.' ]] && test -s $(ipath PPSA66012-patch.pkg)"
ictl skip_register=
ictl drop_eboot=1
ireq Keep1 > /dev/null
check "keep: a copy without eboot.bin is kept" wait_field Keep1 cleanup kept 25
check "keep: ... the downloaded folder is untouched" test -f "$(ipath Keep1)/eboot.bin"
ictl drop_eboot=
ictl inplace=1
ireq Keep2 > /dev/null
check "keep: a game that ShadowMountPlus uses from its source is kept" wait_field Keep2 cleanup kept 25
check "keep: ... with that reason" bash -c "[[ \$(ifield Keep2 kept_reason) == *'uses these files'* ]] && test -f $(ipath Keep2)/eboot.bin"
ictl inplace=
ictl no_register=1
ireq Keep3 > /dev/null
check "keep: a folder ShadowMountPlus does not list is kept" wait_field Keep3 cleanup kept 25
check "keep: ... files there" test -f "$(ipath Keep3)/eboot.bin"
ictl no_register=

# --- Auto-install (the title is closed: nothing asks the daemon, so it must carry on by itself)
ipost settings -d auto_install=1 -d delete_after_install=0 > /dev/null
curl -s -H 'Content-Type: application/json' --data '{"title_id":"PPSA77002","title_name":"Have","version":"01.000.000","base_version":"01.000.000","installed":true,"installed_pkg":true,"path":"/user/app/PPSA77002/app.pkg","source_type":"pkg","patch":{"installed":false,"version":"","size_bytes":0},"dlc":[]}' "$imockurl/control/game" > /dev/null
: > "$work/imock.log"
mkpack pack7.zip "pkg,PPSA77001-base.pkg,PPSA77001,base,01.000.000" "pkg,PPSA77001-dlc.pkg,PPSA77001,dlc,01.000.000,content_id=EP9999-PPSA77001_00-DLCCCCCCCCCCCCC" \
    "pkg,PPSA77001-patch.pkg,PPSA77001,patch,01.001.000" "pkg,PPSA77002-base.pkg,PPSA77002,base,01.000.000" "game,AutoGame,PPSA77003,01.000.000"
ifetch pack7.zip pack7 > /dev/null
sleep 3 # (the title polls the list only while it is open; nothing asks here)
for _ in $(seq 300); do
    imock_state | python3 -I -c 'import json,sys; g=json.load(sys.stdin)["games"].get("PPSA77001",{}); sys.exit(0 if g.get("dlc") and g.get("patch",{}).get("installed") else 1)' && break
    sleep 0.1
done
check "auto: the base, the patch and the DLC are all installed with nobody looking" bash -c "[[ \$(curl -s $imockurl/control/state | python3 -I -c 'import json,sys; g=json.load(sys.stdin)[\"games\"][\"PPSA77001\"]; print(g[\"installed\"], g[\"patch\"][\"installed\"], len(g[\"dlc\"]))') == 'True True 1' ]]"
check "auto: ... in the order base, patch, DLC" bash -c "[[ \$(grep 'packages/queue' $work/imock.log | grep '\"add\"' | python3 -I -c 'import sys; print(\" \".join(l.split(\"PPSA77001-\")[1].split(\".pkg\")[0] for l in sys.stdin if \"PPSA77001-\" in l))') == 'base patch dlc' ]]"
check "auto: a title that is installed already is not installed again" bash -c "! grep -q 'PPSA77002-base' $work/imock.log || ! grep 'packages/queue' $work/imock.log | grep -q 'PPSA77002-base'"
check "auto: a game folder is not copied by itself" bash -c "! grep -q 'sources/install' $work/imock.log"
check "auto: the items show installed, the files stay (the delete setting is off)" bash -c "[[ \$(ifield PPSA77001-base.pkg state) == installed && \$(ifield PPSA77001-dlc.pkg state) == installed ]] && test -s $(ipath PPSA77001-base.pkg)"
check "auto: the one already installed is marked" bash -c "[[ \$(ifield PPSA77002-base.pkg already_installed) == True && \$(ifield PPSA77002-base.pkg state) == ready ]]"
ipost settings -d auto_install=0 > /dev/null
: > "$work/imock.log"
mkpack pack8.zip "pkg,PPSA88001-base.pkg,PPSA88001,base,01.000.000"
ifetch pack8.zip pack8 > /dev/null
wait_item PPSA88001-base.pkg 15 || true
sleep 3
check "auto: with the setting off nothing is installed by itself" bash -c "! grep -q 'PPSA88001' <(grep 'packages/queue' $work/imock.log | grep '\"add\"') && [[ \$(ifield PPSA88001-base.pkg state) == ready ]]"
ipost settings -d auto_install=1 > /dev/null
sleep 3
check "auto: turning it on later does not install what was downloaded before" bash -c "[[ \$(ifield PPSA88001-base.pkg state) == ready ]] && ! grep 'packages/queue' $work/imock.log | grep -q PPSA88001"
ipost settings -d auto_install=0 > /dev/null

# --- the daemon answers the title from what it knows, never waiting for ShadowMountPlus
ictl delay_ms=1500
t0=$(python3 -c 'import time; print(time.time())')
iget installs > /dev/null; iget installs/destinations > /dev/null || true
t1=$(python3 -c 'import time; print(time.time())')
check "fast: the list is answered at once while ShadowMountPlus is slow" python3 -c "import sys; sys.exit(0 if $t1 - $t0 < 2.9 else 1)"
t0=$(python3 -c 'import time; print(time.time())'); iget installs > /dev/null; t1=$(python3 -c 'import time; print(time.time())')
check "fast: ... one request takes well under a second" python3 -c "import sys; sys.exit(0 if $t1 - $t0 < 0.5 else 1)"
ictl delay_ms=0
v0=$(grep -c 'api/v1/version' "$work/imock.log" || true)
for _ in $(seq 20); do iget installs > /dev/null; done
v1=$(grep -c 'api/v1/version' "$work/imock.log" || true)
check "caps: what ShadowMountPlus can do is cached (20 requests, $((v1 - v0)) version calls)" test $((v1 - v0)) -le 2

# --- without ShadowMountPlus's pkg_install: a PKG goes to the console's own installer, a folder or image can't be installed
mkdir -p "$idl/fbdir"
id=$(ipost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000" -d name=fb.pkg --data-urlencode "folder=$idl" -d subdir=fbdir | jq_ 'd["id"]')
for _ in $(seq 100); do [[ $(ijob "$id" state) == done ]] && break; sleep 0.1; done
ictl caps=web_ui,storage_space
ipost installs/rescan -X POST > /dev/null
for _ in $(seq 100); do [[ $(iget installs | jq_ 'd["smp"]["pkg_install"]') == False ]] && break; sleep 0.1; done
check "fallback: without pkg_install ShadowMountPlus is reported as unavailable for installing" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; s=json.load(sys.stdin)[\"smp\"]; print(s[\"pkg_install\"], s[\"install_game_source\"])') == 'False False' ]]"
check "fallback: the PKG is still found, by its extension" wait_item fb.pkg 15
check "fallback: ... and goes to the console's own installer" bash -c "[[ \$(ifield fb.pkg via) == console && \$(ifield fb.pkg can_install) == True ]]"
ipost settings -d delete_after_install=1 > /dev/null
: > "$work/imock.log"
ireq fb.pkg > /dev/null
check "fallback: the PKG is installed by it" wait_field fb.pkg state installed 40
check "fallback: the installer read every byte right" bash -c "grep -q '^fb.pkg ok 5000000$' $work/installs.txt"
check "fallback: nothing went to ShadowMountPlus's queue" bash -c "! grep -q 'packages/queue' $work/imock.log"
check "fallback: nothing proves it installed, so the file is kept and it says so" bash -c "[[ \$(ifield fb.pkg cleanup) == kept && \$(ifield fb.pkg confirmed) == False && \$(ifield fb.pkg kept_reason) == 'The installation could not be confirmed.' ]] && test -s $(ipath fb.pkg)"
r=$(ipost installs/add -w ' %{http_code}' --data-urlencode "path=$idl/pack2/GameDir")
check "fallback: a game folder says it needs ShadowMountPlus" bash -c "[[ '$r' == *'Installing game folders and images needs ShadowMountPlus'* && '$r' == *4* ]]"
r=$(ipost installs/add -w ' %{http_code}' --data-urlencode "path=$idl/pack2/disk.exfat")
check "fallback: and so does an image" bash -c "[[ '$r' == *'Installing game folders and images needs ShadowMountPlus'* ]]"

fi

if [[ $DM_PART == records ]]; then
# --- Without ShadowMountPlus: what is installed is read from the console's own records (app.db and the install folders)
ictl caps=web_ui,storage_space
iget installs > /dev/null
for _ in $(seq 100); do [[ $(iget installs | jq_ 'd["smp"]["pkg_install"]') == False ]] && break; sleep 0.1; done
mkdir -p "$work/inst/extra/PPSA84002"
mkrec install "$iu" PPSA84001 base 01.000
mkrec install "$iu" PPSA84001 patch 01.005
mkrec install "$iu" PPSA84001 dlc 01.000
mkrec pkg "$work/inst/extra/PPSA84002/app.pkg" PPSA84002 base 02.000
mkrec install "$iu" PPSA84003 base 01.000
mkrec db "$work/inst/app.db" "PPSA84001=$iu/appmeta/PPSA84001/sce_sys" "PPSA84002=$work/inst/extra/PPSA84002/sce_sys" "PPSA84005=$iu/appmeta/PPSA84005/sce_sys" \
    "PPSA85001=$iu/appmeta/PPSA85001/sce_sys" "PPSA85007=$iu/appmeta/PPSA85007/sce_sys" "PPSA85010=$iu/appmeta/PPSA85010/sce_sys" \
    "PPSA85011=$iu/appmeta/PPSA85011/sce_sys"
check "records: an installed base is found, with its version (app.db row and app.pkg)" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84001 -d kind=base | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d[\"state\"], d[\"version\"], d[\"source\"])') == 'installed 01.000 app.db and app.pkg' ]]"
check "records: the package is found where app.db says, outside the usual folders" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84002 -d kind=base | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d[\"state\"], d[\"version\"])') == 'installed 02.000' ]]"
check "records: a base with no row in app.db is found from its files" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84003 -d kind=base | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d[\"state\"], d[\"source\"])') == 'installed app.pkg' ]]"
check "records: no row and no files is not installed" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84004 -d kind=base | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == not_installed ]]"
check "records: a row without an installed package (a registered game folder) is not proof, unknown" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84005 -d kind=base | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == unknown ]]"
check "records: without a readable app.db and without files it is unknown, never 'not installed'" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84004 -d kind=base -d db=$work/inst/no-such.db | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == unknown ]]"
check "records: without app.db the files alone still show an installed base" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84001 -d kind=base -d db=$work/inst/no-such.db | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d[\"state\"], d[\"version\"], d[\"source\"])') == 'installed 01.000 app.pkg' ]]"
echo "this is not a database" > "$work/inst/bad.db"
check "records: an app.db that is not a database is unknown, the files still answer" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84004 -d kind=base -d db=$work/inst/bad.db | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == unknown ]]"
check "records: an installed patch and its version (patch.pkg)" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84001 -d kind=patch | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d[\"state\"], d[\"version\"])') == 'installed 01.005' ]]"
check "records: no patch is not installed" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84003 -d kind=patch | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == not_installed ]]"
check "records: an installed DLC (the folder named after its content id)" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84001 -d kind=dlc -d content_id=UP0000-PPSA84001_00-DLCAAAAAAAAAAAAA | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == installed ]]"
check "records: another DLC of the title is not installed" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84001 -d kind=dlc -d content_id=UP0000-PPSA84001_00-DLCBBBBBBBBBBBBB | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == not_installed ]]"
check "records: a DLC without a content id is unknown" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84001 -d kind=dlc | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == unknown ]]"
check "records: a package of another edition (content id) does not give its version" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=PPSA84001 -d kind=base -d content_id=EP0000-PPSA84001_00-OTHEREDITION0000 | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d[\"state\"], repr(d[\"version\"]))') == \"installed ''\" ]]"
check "records: a title id that is not one is unknown and looks at nothing" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=state -d title=ppsa84001 -d kind=base | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"state\"])') == unknown ]]"
check "records: nothing was written to app.db" bash -c "[[ \$(python3 -I -c 'import sqlite3; print(sqlite3.connect(\"file:$work/inst/app.db?mode=ro\", uri=True).execute(\"select count(*) from tbl_contentinfo\").fetchone()[0])') == 7 ]]"

# a package's own header tells what it is, with no help from ShadowMountPlus
mkpack pack9.zip "realpkg,b9.pkg,PPSA85001,base,01.000" "realpkg,d9.pkg,PPSA85001,dlc,01.000" \
    "realpkg,m9.pkg,PPSA85002,patch,01.002" "realpkg,q9.pkg,PPSA85003,patch,01.002" "realpkg,n9.pkg,PPSA85004,base,01.000" \
    "realpkg,h9.pkg,PPSA85005,base,01.000" "realpkg,x9.pkg,PPSA85006,patch,01.002"
mkrec install "$iu" PPSA85002 base 01.000
mkrec install "$iu" PPSA85003 base 01.000
mkrec install "$iu" PPSA85005 base 01.000
ifetch pack9.zip pack9 > /dev/null
wait_item x9.pkg 15 || true
check "records: a .pkg is classified from its header (title, kind, version), not by ShadowMountPlus" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; i=[x for x in json.load(sys.stdin)[\"items\"] if x[\"path\"].endswith(\"/b9.pkg\")][0]; print(i[\"title_id\"], i[\"kind\"], i[\"version\"], i[\"classified_by\"], i[\"content_id\"])') == 'PPSA85001 base 01.000 package header UP0000-PPSA85001_00-FIXTURE000000000' ]]"
check "records: patch and DLC are told apart" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; d={x[\"name\"]:x[\"kind\"] for x in json.load(sys.stdin)[\"items\"]}; print(d[\"m9.pkg\"], d[\"d9.pkg\"])') == 'patch dlc' ]]"
# the package reader on its own (installed.c): wrapped and delta containers, category over content type, damaged files
mkdir -p "$work/inst/variants"
pkgq() { # variant: "rc kind title_id" of what the reader makes of that variant (kind: 0 unknown, 1 base, 2 patch, 3 dlc)
    mkrec pkgvariant "$work/inst/variants/$1.pkg" "$1"
    curl -s -m 10 -G "$ibase/api/installs/selftest" -d what=pkg --data-urlencode "path=$work/inst/variants/$1.pkg" \
        | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d["rc"], d["kind"], d["title_id"], d["category"])'
}
pkg_is() { [[ $(pkgq "$1") == "$2" ]]; }
check "package reader: a header wrapped in an outer container (inner position at 0x58) is read" pkg_is wrapped "0 1 PPSA86001 gd"
check "package reader: ... a wrapped DLC is a DLC" pkg_is wrapped_dlc "0 3 PPSA86001 ac"
check "package reader: a delta container (inner position at 0x30) is read, and with no category it is a patch" pkg_is delta "0 2 PPSA86001 "
check "package reader: the category beats the content type (gp on a base type is a patch)" pkg_is cat_beats_type "0 2 PPSA86001 gp"
check "package reader: ... and the patch flags (gd with the patch flags is a base)" pkg_is cat_beats_flags "0 1 PPSA86001 gd"
check "package reader: ... a DLC category on a base content type is a DLC" pkg_is cat_dlc_over_base_type "0 3 PPSA86001 ac"
check "package reader: ps5dp is a patch" pkg_is ps5_patch_category "0 2 PPSA86001 ps5dp"
check "package reader: no category: content type 0x26 is a base" pkg_is type_base "0 1 PPSA86001 "
check "package reader: no category: content type 0x21 is a DLC" pkg_is type_dlc "0 3 PPSA86001 "
check "package reader: no category: the patch flag bit 0x00100000 marks a patch" pkg_is flags_patch "0 2 PPSA86001 "
check "package reader: no category: the patch flag bit 0x40000000 marks a patch" pkg_is flags_patch_low "0 2 PPSA86001 "
check "package reader: a category it does not know falls back to the content type" pkg_is unknown_category_uses_type "0 3 PPSA86001 zz"
check "package reader: no category and an unknown content type is unknown, still read" pkg_is unknown_type "0 0 PPSA86001 "
check "package reader: no param.sfo: the title id comes from the content id and the type decides" pkg_is no_sfo "0 3 PPSA86001 "
for v in truncated_header truncated_wrapped entry_table_out entry_count_huge sfo_pos_out sfo_size_out sfo_bad_magic sfo_value_out \
    wrapped_inner_out empty; do
    check "package reader: a damaged package ($v) is refused" pkg_is $v "-1 0  "
done
check "package reader: a file that is something else (wrong_magic) is told apart from a damaged package" pkg_is wrong_magic "-2 0  "
check "package reader: a file that is not there is refused" bash -c "[[ \$(curl -s -m 10 -G '$ibase/api/installs/selftest' -d what=pkg -d path=$work/inst/variants/none.pkg | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"rc\"])') == -1 ]]"

check "already installed without ShadowMountPlus: a title that is installed is marked" wait_field h9.pkg already_installed True 15
r=$(ireq h9.pkg)
check "already installed without ShadowMountPlus: adding it asks for a confirmation" bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1].rsplit(\" \",1)[0]); print(d[\"code\"], d[\"needs_confirmation\"])' '$r') == 'already_installed True' ]]"
check "already installed without ShadowMountPlus: a patch whose base is missing is warned about" wait_field x9.pkg base_missing True 15
r=$(ireq x9.pkg)
check "already installed without ShadowMountPlus: ... and refused: The base game is not installed." bash -c "[[ \$(python3 -I -c 'import json,sys; d=json.loads(sys.argv[1].rsplit(\" \",1)[0]); print(d[\"code\"], d[\"error\"])' '$r') == 'base_missing The base game is not installed.' ]]"

# installed by the console itself: confirmed from the records, then (with the setting on) removed; otherwise kept
ipost settings -d delete_after_install=1 > /dev/null
b9=$(ipath b9.pkg); d9=$(ipath d9.pkg); m9=$(ipath m9.pkg); q9=$(ipath q9.pkg); n9=$(ipath n9.pkg)
ireq b9.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85001 base 01.000
check "own installer: a base that shows in the records with its version is confirmed and removed" wait_field b9.pkg cleanup deleted 30
check "own installer: ... confirmed, its package gone, the others are still there" bash -c "[[ \$(ifield b9.pkg confirmed) == True && \$(ifield b9.pkg deleted_after_install) == True ]] && test ! -e $b9 && test -s $d9 && test -s $m9"
ipost installs/rescan -X POST > /dev/null; sleep 1.5
ireq d9.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85001 dlc 01.000
check "own installer: a DLC with its folder is confirmed and removed" wait_field d9.pkg cleanup deleted 30
check "own installer: ... file gone" test ! -e "$d9"
ipost installs/rescan -X POST > /dev/null; sleep 1
ireq q9.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85003 patch 01.002
check "own installer: a patch whose version equals the package's is confirmed and removed" wait_field q9.pkg cleanup deleted 30
ireq m9.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85002 patch 01.001
check "own installer: a patch with another version installed is kept" wait_field m9.pkg cleanup kept 40
check "own installer: ... with that reason, not confirmed, file there" bash -c "[[ \$(ifield m9.pkg kept_reason) == 'A different version is installed.' && \$(ifield m9.pkg confirmed) == False ]] && test -s $m9"
ireq n9.pkg > /dev/null
check "own installer: a package that never shows in the records is kept after the wait" wait_field n9.pkg cleanup kept 40
check "own installer: ... with the reason, file there" bash -c "[[ \$(ifield n9.pkg kept_reason) == 'The installation could not be confirmed.' ]] && test -s $n9"
# the records alone never make a delete: the installed package must be the download's size, app.db (when it can be read)
# must list a base, and the same answer must stand for the settle time (2.5 s here, 15 s on the console)
mkpack pack9c.zip "realpkg,z1.pkg,PPSA85010,base,01.000" "realpkg,z2.pkg,PPSA85011,base,01.000" "realpkg,z3.pkg,PPSA85012,base,01.000" \
    "realpkg,z4.pkg,PPSA85013,dlc,01.000" "realpkg,z5.pkg,PPSA85014,dlc,01.000"
mkrec install "$iu" PPSA85013 base 01.000
mkrec install "$iu" PPSA85014 base 01.000
ifetch pack9c.zip pack9c > /dev/null
ipost installs/rescan -X POST > /dev/null
wait_item z5.pkg 15 || true
z1=$(ipath z1.pkg); z2=$(ipath z2.pkg); z3=$(ipath z3.pkg); z4=$(ipath z4.pkg); z5=$(ipath z5.pkg)
ireq z1.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85010 base 01.000 size=60000
check "settle: an installed package of another size than the download is kept" wait_field z1.pkg cleanup kept 40
check "settle: ... with that reason, the file is there" bash -c "[[ \$(ifield z1.pkg kept_reason) == 'The installed package is not the same size as the download.' && \$(ifield z1.pkg confirmed) == False ]] && test -s $z1"
ireq z2.pkg > /dev/null
( for _ in $(seq 24); do mkrec install "$iu" PPSA85011 base 01.000 size=70000; sleep 0.6; mkrec install "$iu" PPSA85011 base 01.000 size=70001; sleep 0.6; done ) &
flip=$!
check "settle: a package whose size keeps changing never settles and is kept at the deadline" wait_field z2.pkg cleanup kept 40
kill $flip 2>/dev/null || true; wait $flip 2>/dev/null || true
check "settle: ... not confirmed, the file is there, with a reason" bash -c "[[ \$(ifield z2.pkg confirmed) == False && -n \$(ifield z2.pkg kept_reason) ]] && test -s $z2"
ireq z3.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85012 base 01.000
check "settle: a base with no row in a readable app.db is kept" wait_field z3.pkg cleanup kept 40
check "settle: ... with that reason, the file is there" bash -c "[[ \$(ifield z3.pkg kept_reason) == \"The system's app list has no entry for this game.\" ]] && test -s $z3"
ireq z4.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85013 dlc 01.000 junk=1
check "settle: a DLC folder without a package of that content id is kept" wait_field z4.pkg cleanup kept 40
check "settle: ... with that reason, the file is there" bash -c "[[ \$(ifield z4.pkg kept_reason) == 'No installed package with this content id was found.' ]] && test -s $z4"
ireq z5.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85014 dlc 01.000 size=50000
check "settle: a DLC package of another size than the download is kept" wait_field z5.pkg cleanup kept 40
check "settle: ... with that reason, the file is there" bash -c "[[ \$(ifield z5.pkg kept_reason) == 'The installed package is not the same size as the download.' ]] && test -s $z5"
fi

if [[ $DM_PART == nosmp ]]; then
# --- no ShadowMountPlus at all
mkrec db "$work/inst/app.db" "PPSA85007=$iu/appmeta/PPSA85007/sce_sys"
mkrec pkg "$work/served/d0.pkg" PPSA85000 base 01.000
ifetch d0.pkg d0 > /dev/null
ipost settings -d delete_after_install=1 > /dev/null
ictl version_status=500
ipost installs/rescan -X POST > /dev/null
for _ in $(seq 100); do [[ $(iget installs | jq_ 'd["smp"]["available"]') == False ]] && break; sleep 0.1; done
check "fallback: with ShadowMountPlus down the PKG is still offered" bash -c "[[ \$(curl -s $ibase/api/installs | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d[\"smp\"][\"available\"], d[\"queue\"], d[\"current\"])') == 'False None None' ]]"
# no ShadowMountPlus at all: there is no queue to ask, and the confirmed install is still cleaned up
mkpack pack9b.zip "realpkg,r9.pkg,PPSA85007,base,01.000" "realpkg,s9.pkg,PPSA85008,base,01.000"
ifetch pack9b.zip pack9b > /dev/null
ipost installs/rescan -X POST > /dev/null
wait_item r9.pkg 15 || true
r9=$(ipath r9.pkg); s9=$(ipath s9.pkg)
check "no ShadowMountPlus: the package is classified from its header" bash -c "[[ \$(ifield r9.pkg classified_by) == 'package header' && \$(ifield r9.pkg via) == console ]]"
ireq r9.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA85007 base 01.000
check "no ShadowMountPlus: a confirmed install is cleaned up (nothing to ask about a queue)" wait_field r9.pkg cleanup deleted 30
check "no ShadowMountPlus: ... confirmed, its package gone, the other one still there" bash -c "[[ \$(ifield r9.pkg confirmed) == True ]] && test ! -e $r9 && test -s $s9"

# a package that misses its last bytes: the PS5 would refuse it after all the work, so this is asked first
mkrec pkg5 "$work/served/cutend.pkg" PPSA85021 base 01.000 cut
mkrec pkg5 "$work/served/wholeend.pkg" PPSA85022 base 01.000 table
mkrec pkg5 "$work/served/cutagain.pkg" PPSA85023 base 01.000 cut
mkrec install "$iu" PPSA85023 base 01.000
mkrec db "$work/inst/app.db" "PPSA85007=$iu/appmeta/PPSA85007/sce_sys" "PPSA85023=$iu/appmeta/PPSA85023/sce_sys"
for f in cutend wholeend cutagain; do ifetch $f.pkg $f > /dev/null; done
ipost installs/rescan -X POST > /dev/null
wait_item cutend.pkg 15 || true; wait_item wholeend.pkg 15 || true; wait_field cutagain.pkg already_installed True 15 || true
asked() { python3 -I -c 'import json,sys; b,c=sys.argv[1].rsplit(" ",1); d=json.loads(b); print(c, d.get("code"), d.get("needs_confirmation"), d.get("error"))' "$1"; }
missing='The end of this package is missing, so the PS5 will probably refuse it.'
check "no end: a downloaded package that misses its end asks for a confirmation" test "$(asked "$(ireq cutend.pkg)")" = "409 incomplete True $missing"
check "no end: ... also when it is installed already" test "$(asked "$(ireq cutagain.pkg)")" = "409 already_installed True Already installed. $missing"
check "no end: a whole one asks nothing" test "$(icode wholeend.pkg)" = 200
check "no end: ... and the player can install it all the same" test "$(icode cutend.pkg -d confirm=1)" = 200
ipost installs/cancel -d path= > /dev/null

# ---------- the final review's fixes, without ShadowMountPlus ----------
mkrow() { # TITLE_ID: a row for it in the app database of the install tests
    python3 -I - "$work/inst/app.db" "$1" "$iu" <<'PY'
import sqlite3, sys
db = sqlite3.connect(sys.argv[1])
tid = sys.argv[2]
db.execute("INSERT INTO tbl_contentinfo VALUES (?,?,?,?,0,0)", (tid, "UP0000-%s_00-FIXTURE000000000" % tid, "Game " + tid, "%s/appmeta/%s/sce_sys" % (sys.argv[3], tid)))
db.commit()
PY
}
# delete after install takes the archives of the same download along only when they were unpacked: with unpacking off an
# archive holds files nobody has seen
ipost settings -d unpack=0 -d delete_after_install=1 -d auto_install=0 > /dev/null
mkrow PPSA86101
mkrec pkg "$work/served/f1game.pkg" PPSA86101 base 01.000
mkpack f1extras.zip "raw,extra.bin,3000"
ifetch f1game.pkg f1 > /dev/null
ifetch f1extras.zip f1 > /dev/null
ipost installs/rescan -X POST > /dev/null
wait_item f1game.pkg 15 || true
ireq f1game.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA86101 base 01.000
check "archives: the package is installed and its files removed" wait_field f1game.pkg cleanup deleted 40
sleep 1
check "archives: ... with unpacking off the archive of the same download is kept" bash -c "test -s $idl/f1/f1extras.zip && test ! -e $idl/f1/f1game.pkg"
ipost settings -d unpack=1 -d delete=0 > /dev/null
mkrow PPSA86102
mkpack f1b.zip "realpkg,f1b.pkg,PPSA86102,base,01.000"
ifetch f1b.zip f1b > /dev/null
ipost installs/rescan -X POST > /dev/null
wait_item f1b.pkg 15 || true
check "archives: (unpacking on, archives kept) the archive is there next to what it held" test -s "$idl/f1b/f1b.zip"
ireq f1b.pkg > /dev/null
sleep 2
mkrec install "$iu" PPSA86102 base 01.000
check "archives: the package is installed and its files removed (unpacked)" wait_field f1b.pkg cleanup deleted 40
for _ in $(seq 50); do [[ -e $idl/f1b/f1b.zip ]] || break; sleep 0.1; done
check "archives: ... an archive that was unpacked goes with it" test ! -e "$idl/f1b/f1b.zip"
ipost settings -d unpack=1 -d delete=1 -d delete_after_install=0 > /dev/null

# without ShadowMountPlus the console's own installer has a queue too: the base goes first, and its patch waits for it
rcode() { python3 -I -c "import json,sys; d=json.loads(sys.argv[1].rsplit(' ',1)[0]); print(d.get('code'), d.get('offer_base_first'), d['ok'])" "$1"; }
mkpack f2.zip "realpkg,f2base.pkg,PPSA86103,base,01.000" "realpkg,f2patch.pkg,PPSA86103,patch,01.001" \
    "realpkg,refuse-f3base.pkg,PPSA86104,base,01.000" "realpkg,f3patch.pkg,PPSA86104,patch,01.001" "realpkg,f4.pkg,PPSA86105,base,01.000"
ifetch f2.zip f2 > /dev/null
ipost installs/rescan -X POST > /dev/null
wait_item f3patch.pkg 15 || true
sleep 1
check "base first: without ShadowMountPlus the patch is refused, with the offer to install the base first" test "$(rcode "$(ireq f2patch.pkg)")" = 'base_missing True False'
check "base first: asking for it is accepted" test "$(rcode "$(ireq f2patch.pkg -d base_first=1)")" = 'None None True'
check "base first: the patch waits while its base installs" wait_field f2patch.pkg state queued 5
for _ in $(seq 50); do grep -q '^begin f2base.pkg' "$work/console.log" && break; sleep 0.1; done
mkrec install "$iu" PPSA86103 base 01.000
check "base first: ... and then installs" wait_field f2patch.pkg state installing 20
check "base first: ... in that order" test "$(grep '^begin f2' "$work/console.log" | tr '\n' ' ')" = 'begin f2base.pkg begin f2patch.pkg '
mkrec install "$iu" PPSA86103 patch 01.001
check "base first: a base the PS5 refuses fails its patch with it" bash -c "$(declare -f ireq ipost ipath iget ifield jq_ wait_field); ibase=$ibase; ireq f3patch.pkg -d base_first=1 > /dev/null; wait_field f3patch.pkg state failed 20"
check "base first: ... each says why" test "$(ifield refuse-f3base.pkg error) $(ifield f3patch.pkg error)" = 'The PS5 reported error 80B2116F. The base game was not installed.'
# Clear finished, pressed at the very moment an install ends: the Install screen still learns how it went
ireq f4.pkg > /dev/null
for _ in $(seq 50); do grep -q '^begin f4.pkg' "$work/console.log" && break; sleep 0.1; done
mkrec install "$iu" PPSA86105 base 01.000
for _ in $(seq 400); do
    ipost jobs/clear -d id=0 > /dev/null
    iget streams | grep -q '"name":"f4.pkg"' || break
    sleep 0.03
done
check "clear finished: an install that has just ended is not taken for a removed one" wait_field f4.pkg state installed 15

# a second copy of the app with a data folder of its own, to look at what stays on the Install screen
xport=$((18084 + off))
xbase=http://127.0.0.1:$xport
xdl=$work/inst/dl3
mkdir -p "$xdl"
xenv=("${ienv[@]}" TORBOX_PORT=$xport TORBOX_APP_DIR=$work/app-x TORBOX_DOWNLOADS=$xdl DEBRID_TEST_AUTO_REMOVE_MS=1500 TORBOX_INSTALL_QUIET_MS=5000)
x_start() { # [VAR=value ...]
    env "${xenv[@]}" ${1+"$@"} "$bin" >> "$work/app-x.log" 2>&1 &
    xpid=$!
    pids+=($xpid)
    for _ in $(seq 50); do curl -s "$xbase/api/status" > /dev/null && return 0; sleep 0.1; done
    return 1
}
x_stop() { kill "$xpid" 2>/dev/null || true; wait "$xpid" 2>/dev/null || true; }
xget() { curl -s -m 20 "$xbase/api/$1"; }
xpost() { local p=$1; shift; curl -s -m 20 -H 'X-Debrid-Manager: 1' "$@" "$xbase/api/$p"; }
xitems() { xget installs | jq_ "' '.join(sorted(i['name'] for i in d['items']))"; }
xfield() { xget installs | jq_ "([i for i in d['items'] if i['name']=='$1'] or [{}])[0].get('$2')"; }
xpath() { xget installs | jq_ "[i['path'] for i in d['items'] if i['name']=='$1'][0]"; }
x_wait_items() { # "names" seconds
    for _ in $(seq $(($2 * 10))); do [[ $(xitems) == "$1" ]] && return 0; sleep 0.1; done
    echo "     the Install screen lists: $(xitems)"; return 1
}
x_wait_field() { # name field value seconds
    for _ in $(seq $(($4 * 10))); do [[ $(xfield "$1" "$2") == "$3" ]] && return 0; sleep 0.1; done
    echo "     $1 $2 is $(xfield "$1" "$2")"; return 1
}
x_no_jobs() { for _ in $(seq $(($1 * 10))); do [[ $(xget jobs | jq_ 'len(d["jobs"])') == 0 ]] && return 0; sleep 0.1; done; return 1; }
x_fetch() { # zip subdir: downloads it into the second copy's folder and waits until it is done (or already removed)
    local id st
    id=$(xpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/$1" -d "name=$1" --data-urlencode "folder=$xdl" \
        --data-urlencode "subdir=$2" | jq_ 'd.get("id", d.get("error"))')
    for _ in $(seq 300); do
        st=$(xget jobs | jq_ "([j['state'] for j in d['jobs'] if j['id']==$id] or ['gone'])[0]")
        [[ $st == done || $st == gone ]] && return 0
        sleep 0.1
    done
    return 1
}
x_start
xpost settings -d auto_remove_completed=1 -d delete_after_install=0 -d auto_install=0 -d unpack=1 -d delete=1 > /dev/null
mkpack x1.zip "realpkg,x1.pkg,PPSA86201,base,01.000"
x_fetch x1.zip x1
check "kept: a finished download is on the Install screen" x_wait_items "x1.pkg" 15
check "kept: 'Automatically remove completed entries' removes the job from the Downloads list" x_no_jobs 15
xpost installs/rescan -X POST > /dev/null
sleep 3
check "kept: ... and it is still on the Install screen" x_wait_items "x1.pkg" 5
xpost settings -d auto_remove_completed=0 > /dev/null
mkpack x2.zip "realpkg,x2.pkg,PPSA86202,base,01.000"
x_fetch x2.zip x2
check "kept: a second download is listed too" x_wait_items "x1.pkg x2.pkg" 15
xpost jobs/clear -X POST > /dev/null
check "kept: 'Clear finished' empties the Downloads list" x_no_jobs 5
sleep 1.5
xpost installs/rescan -X POST > /dev/null
sleep 3
check "kept: ... and both are still on the Install screen" x_wait_items "x1.pkg x2.pkg" 5
check "kept: the list is written to the service's data folder, without a leftover temporary file" bash -c "test -s $work/app-x/installs.txt && test ! -e $work/app-x/installs.txt.tmp && grep -q 'x1' $work/app-x/installs.txt"
boot_before=$(xget health | jq_ 'd["boot_id"]')
x_stop
x_start
check "health: the boot id is new after a restart" bash -c "[[ -n '$boot_before' && \$(curl -s $xbase/api/health | jq_ 'd[\"boot_id\"]') != '$boot_before' ]]"
check "kept: a restart of the service (a title update brings one) keeps them" x_wait_items "x1.pkg x2.pkg" 15
# the install of a kept item works as before
mkrow PPSA86202
xpost settings -d delete_after_install=1 > /dev/null
check "kept: a kept item can be installed after the restart" bash -c "[[ \$(curl -s -m 20 -H 'X-Debrid-Manager: 1' --data-urlencode 'path=$(xpath x1.pkg)' $xbase/api/installs/add) == *'\"ok\":true'* ]]"
check "kept: ... by the console's own installer, and it runs" x_wait_field x1.pkg state installing 10
xpost installs/cancel -X POST > /dev/null
check "cancel all: stops an install of the console's own installer too (it is cancelled, not left to finish)" x_wait_field x1.pkg state ready 15
check "cancel all: ... with its note, and its files are kept" test "$(xfield x1.pkg note)" = "Cancelled." -a -s "$(xpath x1.pkg)"
# cleaned up after an install: it leaves the list
curl -s -m 20 -H 'X-Debrid-Manager: 1' --data-urlencode "path=$(xpath x2.pkg)" "$xbase/api/installs/add" > /dev/null
sleep 2
mkrec install "$iu" PPSA86202 base 01.000
check "kept: an installed item is confirmed and its files removed" x_wait_field x2.pkg cleanup deleted 60
sleep 1
x_stop
x_start
check "kept: ... and a cleaned-up item is not on the list after a restart" x_wait_items "x1.pkg" 15
# the list is rewritten a moment after the restart: wait for it instead of reading it once
check "kept: ... only what is left is written down" bash -c "for i in \$(seq 50); do ! grep -q 'x2' $work/app-x/installs.txt && grep -q 'x1' $work/app-x/installs.txt && exit 0; sleep 0.2; done; exit 1"
# dismissed: off the screen, files untouched, and it stays off
x1p=$(xpath x1.pkg)
check "dismiss: an item is taken off the Install screen" bash -c "[[ \$(curl -s -m 20 -H 'X-Debrid-Manager: 1' --data-urlencode 'path=$x1p' -w '%{http_code}' -o /dev/null $xbase/api/installs/dismiss) == 200 ]]"
check "dismiss: ... it is gone from the list" x_wait_items "" 5
check "dismiss: ... and its files are exactly where they were" test -s "$x1p"
xpost installs/rescan -X POST > /dev/null
sleep 3
check "dismiss: ... it does not come back with a new listing" x_wait_items "" 2
x_stop
x_start
sleep 3
check "dismiss: ... or after a restart" x_wait_items "" 2
check "dismiss: an item that is not on the list is refused" bash -c "[[ \$(curl -s -m 20 -H 'X-Debrid-Manager: 1' --data-urlencode 'path=$x1p' -w '%{http_code}' -o /dev/null $xbase/api/installs/dismiss) == 404 ]]"
# files gone: it leaves the list
mkpack x3.zip "realpkg,x3.pkg,PPSA86203,base,01.000"
x_fetch x3.zip x3
check "gone: another download is listed" x_wait_items "x3.pkg" 15
x3p=$(xpath x3.pkg)
xpost jobs/clear -X POST > /dev/null
rm -f "$x3p"
xpost installs/rescan -X POST > /dev/null
check "gone: when its files are gone it leaves the Install screen" x_wait_items "" 15
x_stop
x_start
sleep 3
check "gone: ... and it is not remembered after a restart" bash -c "! grep -q 'x3' $work/app-x/installs.txt"
check "gone: ... nothing is listed after the restart" x_wait_items "" 3
x_stop

ictl version_status=200
ictl "caps=$(python3 -I -c 'print(",".join(["web_ui","storage_space","list_images","list_games","game_info","game_data_sizes","pkg_install","pkg_browser_stream","game_icon","install_game_source","storage_job_status","storage_job_cancel","add_manual_source","rescan"]))')"

# ---------- the final review's fixes, with ShadowMountPlus ----------
# cancelling an item that is not being installed does not stop the install that runs
mkpack m1.zip "pkg,PPSA86301-base.pkg,PPSA86301,base,01.000.000" "pkg,PPSA86302-base.pkg,PPSA86302,base,01.000.000"
ifetch m1.zip m1 > /dev/null
ipost installs/rescan -X POST > /dev/null
wait_item PPSA86302-base.pkg 15 || true
sleep 1
ictl install_ms=6000
ireq PPSA86302-base.pkg > /dev/null
check "cancel: an install runs" wait_field PPSA86302-base.pkg state installing 10
ipost installs/cancel --data-urlencode "path=$(ipath PPSA86301-base.pkg)" > /dev/null
sleep 1.5
check "cancel: cancelling another item (not being installed) does not stop it" bash -c "[[ \$(ifield PPSA86302-base.pkg state) == installing ]]"
check "cancel: ... it finishes" wait_field PPSA86302-base.pkg state installed 30
check "cancel: ... and the other item is untouched" bash -c "[[ \$(ifield PPSA86301-base.pkg state) == ready && \$(ifield PPSA86301-base.pkg note) == '' ]]"
ictl install_ms=600

# a base that ShadowMountPlus lists as installed and then as not installed (it was uninstalled): the mark goes
mkpack m4.zip "pkg,PPSA86501-base.pkg,PPSA86501,base,01.000.000"
ifetch m4.zip m4 > /dev/null
curl -s -H 'Content-Type: application/json' --data '{"title_id":"PPSA86501","title_name":"Gone","version":"01.000.000","base_version":"01.000.000","installed":true,"installed_pkg":true,"path":"/user/app/PPSA86501/app.pkg","source_type":"pkg","patch":{"installed":false,"version":"","size_bytes":0},"dlc":[]}' "$imockurl/control/game" > /dev/null
ipost installs/rescan -X POST > /dev/null
wait_item PPSA86501-base.pkg 15 || true
check "uninstalled: a base that ShadowMountPlus lists as installed is marked" wait_field PPSA86501-base.pkg already_installed True 15
curl -s -H 'Content-Type: application/json' --data '{"title_id":"PPSA86501","title_name":"Gone","version":"01.000.000","base_version":"01.000.000","installed":false,"installed_pkg":false,"path":"/user/app/PPSA86501/app.pkg","source_type":"pkg","patch":{"installed":false,"version":"","size_bytes":0},"dlc":[]}' "$imockurl/control/game" > /dev/null
sleep 2.5
ipost installs/rescan -X POST > /dev/null
check "uninstalled: ... and the mark goes when it is listed as not installed any more" wait_field PPSA86501-base.pkg already_installed False 15
check "uninstalled: ... with no version left over" bash -c "[[ \$(ifield PPSA86501-base.pkg installed_version) == '' ]]"

# listing again is capped: ten requests in a second are not ten listings
sleep 2.5
: > "$work/imock.log"
for _ in $(seq 10); do ipost installs/rescan -X POST > /dev/null; sleep 0.1; done
sleep 6
check "rescan: ten requests in a second list a download at most twice" bash -c "[[ \$(grep -cE 'packages \{\"path\": ?\"$idl/m1\"' $work/imock.log) -le 2 ]]"
check "rescan: ... and it was listed again" bash -c "[[ \$(grep -cE 'packages \{\"path\": ?\"$idl/m1\"' $work/imock.log) -ge 1 ]]"

# a base whose installed version ShadowMountPlus does not give: the console's own records say (a copy of the app that
# waits long enough for them to settle)
x_stop 2>/dev/null || true
x_start DEBRID_TEST_VERIFY_MS=12000 DEBRID_TEST_SETTLE_MS=1500 TORBOX_APP_DIR=$work/app-m3 TORBOX_DOWNLOADS=$work/inst/dl4
xpost settings -d delete_after_install=1 -d auto_install=0 > /dev/null
ictl blank_base_version=1
mkpack m3.zip "pkg,PPSA86401-base.pkg,PPSA86401,base,01.000.000" "pkg,PPSA86402-base.pkg,PPSA86402,base,01.000.000"
xdl=$work/inst/dl4
x_fetch m3.zip m3
check "no base version: both are listed" x_wait_items "PPSA86401-base.pkg PPSA86402-base.pkg" 15
mkrow PPSA86402
mkrec install "$iu" PPSA86402 base 01.000.000 size=100000
curl -s -m 20 -H 'X-Debrid-Manager: 1' --data-urlencode "path=$(xpath PPSA86401-base.pkg)" "$xbase/api/installs/add" > /dev/null
check "no base version: nothing in the records: it is installed, but not confirmed" x_wait_field PPSA86401-base.pkg cleanup kept 60
check "no base version: ... with the reason, and its files kept" test "$(xfield PPSA86401-base.pkg confirmed)" = False -a "$(xfield PPSA86401-base.pkg kept_reason)" = "The installed version of the game could not be read." -a -s "$(xpath PPSA86401-base.pkg)"
curl -s -m 20 -H 'X-Debrid-Manager: 1' --data-urlencode "path=$(xpath PPSA86402-base.pkg)" "$xbase/api/installs/add" > /dev/null
check "no base version: the records agree: it is confirmed and removed, as a patch is" x_wait_field PPSA86402-base.pkg cleanup deleted 60
ictl blank_base_version=
x_stop

fi

if [[ $DM_PART == installs || $DM_PART == records || $DM_PART == nosmp ]]; then
ipost quit -X POST > /dev/null
sleep 1
check "installs: the second copy stopped" bash -c "! curl -s -m 2 $ibase/api/status > /dev/null"
fi

if [[ $DM_PART == delete ]]; then
# ---------- deleting downloaded files at the user's request (POST installs/delete) ----------
# Remove an Install item's files, or a whole finished download's, through the one safe remover. A copy of the app and of the
# ShadowMountPlus stand-in of their own (ports 38xxx), so no other section can disturb it. File and title names here avoid
# the words the allow-list test greps for.
cport=$((38082 + off)) cmock=$((38343 + off))
cbase=http://127.0.0.1:$cport
cmockurl=http://127.0.0.1:$cmock
cdl=$work/clean/dl cdata=$work/clean/data cmnt=$work/clean/mnt
cout=$work/clean/outside
mkdir -p "$cdl" "$cdata/homebrew" "$cmnt/usb0" "$cout/G"
echo secret > "$cout/secret"; echo game > "$cout/G/eboot.bin"
true > "$work/cmock.log"
python3 -I "$here/tests/mock_smp.py" $cmock "$work/cmock.log" "$work" > "$work/cmock-server.log" 2>&1 &
pids+=($!)
for _ in $(seq 50); do curl -s -o /dev/null "$cmockurl/control/state" && break; sleep 0.1; done
echo "/user 1000000000000" > "$work/clean-free"
cenv=("${app_env[@]}" TORBOX_PORT=$cport TORBOX_APP_DIR=$work/app-clean TORBOX_DOWNLOADS=$cdl DEBRID_SMP_PORT=$cmock
    DEBRID_TEST_FREE_FILE=$work/clean-free DEBRID_TEST_DATA=$cdata DEBRID_TEST_MNT=$cmnt DEBRID_TEST_VERIFY_MS=3000 DEBRID_TEST_SETTLE_MS=2500
    DEBRID_TEST_DESTS_TTL_MS=200 DEBRID_TEST_USER=$work/clean/user DEBRID_TEST_APP_DB=$work/clean/app.db DEBRID_HOMEBREW_DIR=$work/clean/brew
    DEBRID_TEST_DELETE_HOLD=$work/clean-hold)
env "${cenv[@]}" "$bin" >> "$work/app-clean.log" 2>&1 &
cpid=$!
pids+=($cpid)
for _ in $(seq 50); do curl -s "$cbase/api/status" > /dev/null && break; sleep 0.1; done

cget() { curl -s -m 20 "$cbase/api/$1"; }
cpost() { local p=$1; shift; curl -s -m 60 -H 'X-Debrid-Manager: 1' "$@" "$cbase/api/$p"; }
cctl() { curl -s -m 20 "$cmockurl/control?$1" > /dev/null; }
cfield() { # path-suffix field: that field of the item whose path ends with the suffix
    cget installs | jq_ "([i for i in d['items'] if i['path'].endswith('$1')] or [{}])[0].get('$2')"
}
cpath() { cget installs | jq_ "[i['path'] for i in d['items'] if i['path'].endswith('$1')][0]"; }
cwait_item() { for _ in $(seq $(($2 * 10))); do [[ $(cfield "$1" path) != None ]] && return 0; sleep 0.1; done; return 1; }
cwait_field() { # suffix field value seconds
    for _ in $(seq $(($4 * 10))); do [[ $(cfield "$1" "$2") == "$3" ]] && return 0; sleep 0.1; done
    echo "     $1 $2 is $(cfield "$1" "$2") ($(cfield "$1" error))"; return 1
}
cjob() { cget jobs | jq_ "([j for j in d['jobs'] if j['id']==$1] or [{}])[0].get('$2')"; }
cwait_job() { for _ in $(seq $(($3 * 10))); do [[ $(cjob "$1" state) == "$2" ]] && return 0; sleep 0.1; done; echo "     job $1 is $(cjob "$1" state)"; return 1; }
cmkpack() { python3 -I "$here/tests/make_install_pack.py" "$work/served/$1" "${@:2}"; }
cfetch() { # zip subdir [more form args]: downloads a pack into $cdl/<subdir>, waits until it is unpacked, prints the job id
    local id
    id=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/$1" -d "name=$1" \
        --data-urlencode "folder=$cdl" --data-urlencode "subdir=$2" "${@:3}" | jq_ 'd.get("id", d.get("error"))')
    cwait_job "$id" done 30 > /dev/null || return 1
    sleep 0.3
    echo "$id"
}
cexpect() { # name, what it should be, what it is
    if [[ $3 == "$2" ]]; then echo "ok   $1"; else echo "FAIL $1"; echo "     want: $2"; echo "     got:  $3"; fails=$((fails + 1)); fi
}
cquery() { # form args naming what (-d job=N, or --data-urlencode path=...): what a deletion would take, "<json> <code>"
    cpost installs/delete -w ' %{http_code}' -d preview=1 "$@"
}
cdelstate() { # id: the state of a deletion in the list the title polls
    cget installs | jq_ "([x for x in d['deletes'] if x['id']==$1] or [{}])[0].get('state')"
}
cwait_delete() { for _ in $(seq $(($2 * 10))); do [[ $(cdelstate "$1") == done || $(cdelstate "$1") == failed ]] && return 0; sleep 0.1; done; return 1; }
cresult() { # id: the finished deletion in the shape of an answer: "<json> 200"
    cget installs | python3 -I -c 'import json,sys
d = json.load(sys.stdin)
x = [x for x in d["deletes"] if x["id"] == int(sys.argv[1])][0]
print(json.dumps({"ok": x["state"] == "done", "freed": x["freed"], "removed_jobs": x["removed_jobs"], "code": x["code"], "error": x["error"], "state": x["state"]}), 200)' "$1"
}
cask() { # the same, then the deletion with the token, and a wait for its result; a refusal is printed as it came
    local r tok id
    r=$(cquery "$@")
    tok=$(rp "$r" 'd.get("token", "")'); tok=${tok#* }
    if [[ -z $tok ]]; then echo "$r"; return; fi
    r=$(cpost installs/delete -w ' %{http_code}' -d "token=$tok" "$@")
    if [[ $(rp "$r" 'd["ok"], d.get("deleting")') != "202 True True" ]]; then echo "$r"; return; fi
    id=$(rp "$r" 'd["id"]'); id=${id#* }
    cwait_delete "$id" 30 || echo "     deletion $id did not finish" >&2
    cresult "$id"
}
cdel() { cask --data-urlencode "path=$(cpath "$1")"; } # path-suffix: asks, then deletes that item
cdelp() { cask --data-urlencode "path=$1"; }           # a path as the client gives it
cdelj() { cask -d "job=$1"; }
ctoken() { # token, form args naming what: asks for the deletion with that token (not the one a question gave), waits for the result
    local r id tok=$1
    shift
    r=$(cpost installs/delete -w ' %{http_code}' -d "token=$tok" "$@")
    if [[ $(rp "$r" 'd["ok"], d.get("deleting")') != "202 True True" ]]; then echo "$r"; return; fi
    id=$(rp "$r" 'd["id"]'); id=${id#* }
    cwait_delete "$id" 30 || echo "     deletion $id did not finish" >&2
    cresult "$id"
}
cnodeleting() { cget installs | jq_ 'len([x for x in d["deletes"] if x["state"] == "deleting"])'; } # the deletions that have not ended
rp() { # "<json> <code>" expression: prints the code and the expression over the JSON d (a tuple: its parts)
    python3 -I -c 'import json,sys
body, code = sys.argv[1].rsplit(" ", 1)
d = json.loads(body)
v = eval(sys.argv[2])
print(code, *(v if isinstance(v, tuple) else (v,)))' "$1" "$2"
}
treehash() { # a folder: a hash of its names, kinds, sizes and links (not of what the files hold)
    python3 -I -c '
import hashlib, os, sys
h = hashlib.sha1()
for r, ds, fs in os.walk(sys.argv[1]):
    ds.sort()
    for n in sorted(ds + fs):
        p = os.path.join(r, n)
        st = os.lstat(p)
        h.update(os.path.relpath(p, sys.argv[1]).encode() + b"%d %o" % (0 if os.path.isdir(p) or os.path.islink(p) else st.st_size, st.st_mode & 0o170000))
        if os.path.islink(p): h.update(os.readlink(p).encode())
print(h.hexdigest())' "$1"
}
treebytes() { # the bytes of the regular files below a path (a file: its own size); links are not followed
    python3 -I -c '
import os, sys
p = sys.argv[1]
print(os.path.getsize(p) if os.path.isfile(p) else sum(os.lstat(os.path.join(r, f)).st_size for r, _, fs in os.walk(p) for f in fs if not os.path.islink(os.path.join(r, f))))' "$1"
}
export -f cget cpost cfield cpath cjob cdelstate cwait_item treehash treebytes rp cnodeleting
export cbase cdl cout cmockurl
cstorage() { # the drives the stand-in lists: the internal one with its homebrew folder
    python3 -I - "$cdata" "$cmnt" <<'PY' | curl -s --data-binary @- "$cmockurl/control/storage" > /dev/null
import json, sys
data, mnt = sys.argv[1], sys.argv[2]
def fs(free): return {"total_bytes": 1000 * 10**9, "free_bytes": free, "available_bytes": free, "used_bytes": 0, "read_only": False}
print(json.dumps({"mounts": [dict(fs(500 * 10**9), source="/dev/da0p1", mount_point=mnt + "/usb0", filesystem="exfatfs")],
                  "destinations": [dict(fs(500 * 10**9), path=data + "/homebrew", mount_point=data, filesystem="ufs")]}))
PY
}
cstorage
cpost settings -d unpack=1 -d delete=0 -d auto_install=0 -d delete_after_install=0 -d auto_remove_completed=0 \
    --data-urlencode "install_destination=$cdata/homebrew" > /dev/null
cget installs > /dev/null; cget installs/destinations > /dev/null; sleep 1.5 # the first look starts the detection and the polling

# --- one Install item: a package (nothing else of its download changes)
cmkpack clean1.zip "pkg,CLEAN1-A.pkg,PPSA9C101,base,01.000.000" "pkg,CLEAN1-B.pkg,PPSA9C102,base,01.000.000" \
    "pkg,CLEAN1-C.pkg,PPSA9C103,base,01.000.000"
c1job=$(cfetch clean1.zip clean1)
check "delete files: a pack of three packages is downloaded and listed" cwait_item CLEAN1-C.pkg 15
c1a=$(cpath CLEAN1-A.pkg)
c1_before=$(treehash "$cdl/clean1")
r=$(cdel CLEAN1-A.pkg)
check "delete files: a package goes, and the answer says the bytes freed (200, true, 100000, no job)" test "$(rp "$r" 'd["ok"], d["freed"], d["removed_jobs"]')" = "200 True 100000 0"
check "delete files: its file is gone, the other two and the archive are not" bash -c "test ! -e '$c1a' && test -s '$cdl/clean1/CLEAN1-B.pkg' && test -s '$cdl/clean1/CLEAN1-C.pkg' && test -s '$cdl/clean1/clean1.zip'"
check "delete files: it left the list, the others stayed, and the download is still on the Downloads list" bash -c \
    "[[ \$(cget installs | jq_ 'sorted(i[\"name\"] for i in d[\"items\"])') == \"['CLEAN1-B.pkg', 'CLEAN1-C.pkg']\" && \$(cjob $c1job state) == done ]]"
check "delete files: it is logged with its path and bytes" grep -q "installs: deleted $c1a at the user's request (100000 bytes, 0 downloads)" "$work/app-clean/log.txt"
cpost installs/rescan -X POST > /dev/null; sleep 2.5
check "delete files: a new listing does not bring it back" bash -c "[[ \$(cfield CLEAN1-A.pkg path) == None && \$(cfield CLEAN1-B.pkg path) != None ]]"
r=$(cdelp "$c1a")
check "delete files: asking again for what is gone is refused (404, not on the list)" test "$(rp "$r" 'd["ok"], d["code"]')" = "404 False not_listed"

# --- one Install item: a game folder (a link inside it is removed, never followed) and an image
cmkpack clean2.zip "game,CleanGame,PPSA9C201,01.000.000" "image,clean2.exfat"
cfetch clean2.zip clean2 > /dev/null
check "delete files: a game folder and an image are listed" cwait_item clean2.exfat 15
check "delete files: ... and the folder" cwait_item CleanGame 15
ln -s "$cout" "$cdl/clean2/CleanGame/extlink"
c2g=$(cpath CleanGame)
c2_bytes=$(treebytes "$c2g")
r=$(cdel CleanGame)
check "delete files: the folder goes with its link; the answer is the bytes of its files ($c2_bytes)" test "$(rp "$r" 'd["ok"], d["freed"]')" = "200 True $c2_bytes"
check "delete files: the folder is gone, the link's target is not, the image and the archive are" bash -c \
    "test ! -e '$c2g' && test ! -L '$c2g/extlink' && test -f '$cout/secret' && test -f '$cout/G/eboot.bin' && test -s '$cdl/clean2/clean2.exfat' && test -s '$cdl/clean2/clean2.zip'"
r=$(cdel clean2.exfat)
check "delete files: an image goes" test "$(rp "$r" 'd["ok"], d["freed"]')" = "200 True 100000"
check "delete files: only the archive is left of that download" bash -c "[[ \$(ls $cdl/clean2) == clean2.zip ]]"

# --- a whole finished download: its output, the archive with it, its job leaves the Downloads list
cmkpack clean3.zip "pkg,CLEAN3-A.pkg,PPSA9C301,base,01.000.000" "game,CleanTree,PPSA9C302,01.000.000"
c3job=$(cfetch clean3.zip clean3)
check "delete files: a download with a package and a game folder is listed" cwait_item CleanTree 15
c3_bytes=$(treebytes "$cdl/clean3")
c1_after=$(treehash "$cdl/clean1")
r=$(cdelj "$c3job")
check "delete files: its whole output is deleted and the answer is its bytes ($c3_bytes), one job" test "$(rp "$r" 'd["ok"], d["freed"], d["removed_jobs"]')" = "200 True $c3_bytes 1"
check "delete files: the output folder, the archive and the items are gone" bash -c \
    "test ! -e '$cdl/clean3' && [[ \$(cjob $c3job state) == None ]] && [[ \$(cfield CLEAN3-A.pkg path) == None && \$(cfield CleanTree path) == None ]]"
check "delete files: another download and the download folder are untouched" bash -c "[[ \$(treehash $cdl/clean1) == $c1_after ]] && test -d '$cdl'"
check "delete files: a download that is gone is not on the list (404)" test "$(rp "$(cdelj "$c3job")" 'd["code"]')" = "404 not_listed"

# --- the question comes first, and only what it said is deleted (two downloads share one output folder)
cmkpack clean4a.zip "pkg,CLEAN4-A.pkg,PPSA9C401,base,01.000.000"
cmkpack clean4b.zip "pkg,CLEAN4-B.pkg,PPSA9C402,base,01.000.000"
c4a=$(cfetch clean4a.zip clean4)
c4b=$(cfetch clean4b.zip clean4)
check "scope: two downloads share one folder" bash -c "test -s $cdl/clean4/CLEAN4-A.pkg && test -s $cdl/clean4/CLEAN4-B.pkg"
check "scope: (the first package is listed)" cwait_item CLEAN4-A.pkg 15
c4_bytes=$(treebytes "$cdl/clean4")
c4_before=$(treehash "$cdl/clean4")
c4_ndel=$(cget installs | jq_ 'len(d["deletes"])')   # the deletions of the tests before stay in the list for a while
r=$(cquery -d "job=$c4a")
check "scope: the question for one of them names the folder, its 4 files and bytes ($c4_bytes), unpacked, not installed" \
    test "$(rp "$r" "d['ok'], d['preview'], d['kind'], d['paths'] == ['$cdl/clean4'], d['path_count'], d['files'], d['folders'], d['bytes'], d['unpacked'], d['installed']")" = "200 True True job True 1 4 1 $c4_bytes True False"
check "scope: ... and both downloads that go with it, each with its name" \
    test "$(rp "$r" "d['job_count'], [j['id'] for j in d['jobs']] == [$c4a, $c4b], sorted(j['name'] for j in d['jobs'])")" = "200 2 True ['clean4a.zip', 'clean4b.zip']"
check "scope: asking deletes nothing and marks nothing" bash -c "[[ \$(treehash $cdl/clean4) == $c4_before && \$(cfield CLEAN4-A.pkg deleting) == False && \$(cjob $c4a state) == done && \$(cget installs | jq_ 'len(d[\"deletes\"])') == $c4_ndel ]]"
r=$(cquery -d "job=$c4b")
c4_tok_b=$(rp "$r" 'd["token"]'); c4_tok_b=${c4_tok_b#* }
r=$(cquery -d "job=$c4a")
c4_tok=$(rp "$r" 'd["token"]'); c4_tok=${c4_tok#* }
c4_tok_again=$(rp "$(cquery -d "job=$c4a")" 'd["token"]'); c4_tok_again=${c4_tok_again#* }
check "scope: a token is a fingerprint (the same question gives the same one, another thing another one)" test -n "$c4_tok" -a "$c4_tok" = "$c4_tok_again" -a "$c4_tok" != "$c4_tok_b"
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$c4a")
check "scope: a deletion without the token is refused (400, no_token)" test "$(rp "$r" 'd["ok"], d["code"]')" = "400 False no_token"
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$c4a" -d "token=not-a-token")
check "scope: a token that is not the shape of one is refused at once (409, changed, the plain words)" test "$(rp "$r" 'd["ok"], d["code"], d["error"]')" = "409 False changed What would be deleted has changed since you were asked. Ask again."
r=$(ctoken 0000000000000000 -d "job=$c4a")
check "scope: a token that does not fit: the deletion fails when it measures (changed, the plain words), nothing is taken" test "$(rp "$r" 'd["ok"], d["code"], d["error"], d["state"]')" = "200 False changed What would be deleted has changed since you were asked. Ask again. failed"
r=$(ctoken "$c4_tok_b" -d "job=$c4a")
check "scope: so is the token of another question (changed)" test "$(rp "$r" 'd["code"], d["state"]')" = "200 changed failed"
echo more > "$cdl/clean4/added-after-the-question.txt"
r=$(ctoken "$c4_tok" -d "job=$c4a")
check "scope: a file that came after the question changes the scope: nothing is deleted (changed)" test "$(rp "$r" 'd["code"], d["state"]')" = "200 changed failed"
check "scope: ... the file is still there" test -s "$cdl/clean4/added-after-the-question.txt"
rm -f "$cdl/clean4/added-after-the-question.txt"
check "scope: ... nothing was touched and nothing is marked" bash -c "[[ \$(treehash $cdl/clean4) == $c4_before && \$(cfield CLEAN4-A.pkg deleting) == False && \$(cjob $c4b state) == done && \$(cnodeleting) == 0 ]]"
r=$(cdelj "$c4a")
check "scope: asked again, the deletion takes the folder and both downloads off the list (2 jobs, all bytes)" test "$(rp "$r" 'd["ok"], d["removed_jobs"], d["freed"]')" = "200 True 2 $c4_bytes"
check "scope: the folder and both jobs are gone" bash -c "test ! -e '$cdl/clean4' && [[ \$(cjob $c4a state) == None && \$(cjob $c4b state) == None ]]"

# --- the deletion runs in the background: the request is answered at once, the list says "deleting", then the result
cmkpack cleanb.zip "pkg,CLEANB-A.pkg,PPSA9CB01,base,01.000.000" "pkg,CLEANB-B.pkg,PPSA9CB02,base,01.000.000"
cbjob=$(cfetch cleanb.zip cleanb)
check "async: (two packages to delete)" cwait_item CLEANB-B.pkg 15
cbA=$(cpath CLEANB-A.pkg)
true > "$work/clean-hold" # the deletion waits while this file exists
r=$(cquery --data-urlencode "path=$cbA")
cb_tok=$(rp "$r" 'd["token"]'); cb_tok=${cb_tok#* }
check "async: the question for an item names its file: 1 file, no folder goes (the other package stays in it)" \
    test "$(rp "$r" "d['kind'], d['paths'] == ['$cbA'], d['files'], d['folders'], d['job_count'], d['bytes'], d['unpacked']")" = "200 item True 1 0 0 100000 False"
t0=$(python3 -I -c 'import time; print(time.time())')
r=$(cpost installs/delete -w ' %{http_code}' --data-urlencode "path=$cbA" -d "token=$cb_tok")
t1=$(python3 -I -c 'import time; print(time.time())')
check "async: the request is answered at once with 202 and the deletion's id" test "$(rp "$r" 'd["ok"], d["deleting"], d["id"] > 0')" = "202 True True True"
check "async: ... within a second, while the deletion has not begun" python3 -I -c "import sys; sys.exit(0 if $t1 - $t0 < 1.0 else 1)"
cbid=$(rp "$r" 'd["id"]'); cbid=${cbid#* }
sleep 0.5
check "async: the file is still there; the list says the item is being deleted" bash -c "test -s '$cbA' && [[ \$(cfield CLEANB-A.pkg deleting) == True && \$(cdelstate $cbid) == deleting ]]"
cexpect "async: ... with its name and path, for the title to follow" "[('item', True, 0, '')]" \
    "$(cget installs | jq_ "[(x['kind'], x['path'] == '$cbA', x['freed'], x['error']) for x in d['deletes'] if x['id'] == $cbid]")"
r=$(cpost installs/add -w ' %{http_code}' --data-urlencode "path=$cbA")
check "async: it cannot be installed meanwhile (409, deleting)" test "$(rp "$r" 'd["code"]')" = "409 deleting"
r=$(cquery --data-urlencode "path=$cbA")
check "async: nor deleted twice (409, busy, 'already being deleted')" test "$(rp "$r" 'd["code"], d["error"]')" = "409 busy These files are already being deleted."
r=$(cquery -d "job=$cbjob")
check "async: nor is its whole download deleted from under it (409, busy)" test "$(rp "$r" 'd["code"]')" = "409 busy"
rm -f "$work/clean-hold"
check "async: it finishes: done, the bytes freed, the file is gone, the other package is not" bash -c \
    "$(declare -f cwait_delete); cwait_delete $cbid 20 && [[ \$(cdelstate $cbid) == done ]] && [[ \$(cget installs | jq_ 'd[\"deletes\"][0][\"freed\"]') == 100000 ]] && test ! -e '$cbA' && test -s '$cdl/cleanb/CLEANB-B.pkg' && [[ \$(cfield CLEANB-A.pkg path) == None ]]"
check "async: the result stays in the list for the title to read" bash -c "[[ \$(cget installs | jq_ '[x[\"state\"] for x in d[\"deletes\"] if x[\"id\"] == $cbid]') == \"['done']\" ]]"
# a whole download being deleted cannot be started again, moved or unlocked meanwhile
true > "$work/clean-hold"
r=$(cquery -d "job=$cbjob"); cb_tok=$(rp "$r" 'd["token"]'); cb_tok=${cb_tok#* }
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$cbjob" -d "token=$cb_tok")
check "async: a whole download is accepted (202)" test "$(rp "$r" 'd["ok"], d["deleting"]')" = "202 True True"
cbid2=$(rp "$r" 'd["id"]'); cbid2=${cbid2#* }
for act in resume move password; do
    r=$(cpost jobs/$act -w ' %{http_code}' -d "id=$cbjob" -d folder="$cdl/elsewhere" -d password=x)
    cexpect "async: ... meanwhile it cannot be asked to $act (409, being deleted)" "409 The downloaded files are being deleted." "$(rp "$r" 'd["error"]')"
done
rm -f "$work/clean-hold"
check "async: (it finishes)" cwait_delete "$cbid2" 20
cpost jobs/remove -d id="$cbjob" > /dev/null

# --- a partly downloaded job (paused): its half file goes too, with or without a folder of its own
for kind in file folder; do
    sub=""; [[ $kind == folder ]] && sub=cleanpart
    id=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((40 * 1048576))?rate=2000000" \
        --data-urlencode "folder=$cdl" --data-urlencode "subdir=$sub" -d name=cleanhalf-$kind.bin | jq_ 'd["id"]')
    sleep 2
    cpost jobs/pause -d "id=$id" > /dev/null
    check "delete files: a paused download ($kind) holds its half file" cwait_job "$id" paused 20
    check "delete files: ... as a .part file" bash -c "ls $cdl/${sub:+$sub/}cleanhalf-$kind.bin.part > /dev/null"
    r=$(cdelj "$id")
    check "delete files: a paused download ($kind) is deleted with its half file" test "$(rp "$r" 'd["ok"], d["freed"] > 0, d["removed_jobs"]')" = "200 True True 1"
    check "delete files: ... nothing of it is left and it left the list" bash -c "! ls $cdl/${sub:+$sub/}cleanhalf-$kind.bin* 2>/dev/null | grep -q . && [[ \$(cjob $id state) == None ]]"
done
check "delete files: the folder of a paused download goes with it" test ! -e "$cdl/cleanpart"

# --- refused: a download that is still going, alone or beside a finished one in the same folder
cmkpack clean5.zip "pkg,CLEAN5-A.pkg,PPSA9C501,base,01.000.000"
c5job=$(cfetch clean5.zip clean5)
busy=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((30 * 1048576))?rate=1000000" \
    --data-urlencode "folder=$cdl" -d subdir=clean5 -d name=CLEAN5-busy.bin | jq_ 'd["id"]')
sleep 1.5
check "refused: (a download still runs into the folder)" test "$(cjob "$busy" state)" = downloading
r=$(cdelj "$c5job")
check "refused: a finished download is kept while another into its folder still runs (409, busy)" test "$(rp "$r" 'd["ok"], d["code"], d["error"]')" = "409 False busy Another download into the same folder is still working."
r=$(cdelj "$busy")
check "refused: the running download itself (409, busy, 'still downloading', what to do)" test "$(rp "$r" 'd["code"], d["error"]')" = "409 busy It is still downloading. Cancel it first, or wait until it has finished."
r=$(cdelp "$cdl/clean5/CLEAN5-A.pkg")
check "refused: its item is not listed while its folder is not finished (404)" test "$(rp "$r" 'd["ok"]')" = "404 False"
check "refused: nothing of the finished download was deleted" bash -c "test -s $cdl/clean5/CLEAN5-A.pkg && test -s $cdl/clean5/clean5.zip && test -e $cdl/clean5/CLEAN5-busy.bin.part"
cpost jobs/cancel -d id="$busy" > /dev/null
check "refused: (the running download is cancelled)" cwait_job "$busy" cancelled 20
cpost jobs/remove -d id="$busy" > /dev/null

# --- refused: an install that runs, or waits in ShadowMountPlus's queue; ... and once it has finished the item may go, and
# the game stays installed (nothing is ever uninstalled)
cmkpack clean6.zip "pkg,CLEAN6-A.pkg,PPSA9C601,base,01.000.000" "pkg,CLEAN6-B.pkg,PPSA9C602,base,01.000.000"
c6job=$(cfetch clean6.zip clean6)
check "refused: (two packages to install)" cwait_item CLEAN6-B.pkg 15
cctl install_ms=6000
cpost installs/add --data-urlencode "path=$(cpath CLEAN6-A.pkg)" > /dev/null
check "refused: (an install runs)" cwait_field CLEAN6-A.pkg state installing 15
c6_before=$(treehash "$cdl/clean6")
r=$(cdel CLEAN6-A.pkg)
check "refused: the package that is being installed (409, busy, 'Cancel it first')" test "$(rp "$r" 'd["code"], d["error"]')" = "409 busy This is being installed. Cancel it first."
r=$(cdelj "$c6job")
check "refused: the whole download while an install of it runs (409, busy)" test "$(rp "$r" 'd["code"], d["error"]')" = "409 busy Another install still needs these files."
check "refused: nothing of it changed" test "$(treehash "$cdl/clean6")" = "$c6_before"
check "refused: (the install finishes)" cwait_field CLEAN6-A.pkg state installed 30
cctl install_ms=600
r=$(cdel CLEAN6-A.pkg)
check "installed: its package may go now" test "$(rp "$r" 'd["ok"], d["freed"]')" = "200 True 100000"
check "installed: ... and the game is still installed (ShadowMountPlus was not asked to remove it)" bash -c \
    "[[ \$(curl -s $cmockurl/control/state | jq_ 'd[\"games\"][\"PPSA9C601\"][\"installed\"]') == True ]] && test ! -e '$cdl/clean6/CLEAN6-A.pkg' && test -s '$cdl/clean6/CLEAN6-B.pkg'"
# another client's queue entry that lies inside the item's files
curl -s -m 5 --data-binary "{\"path\":\"$cdl/clean6/CLEAN6-B.pkg/part.bin\",\"title_id\":\"PPSA9C699\"}" "$cmockurl/control/queue" > /dev/null
r=$(cdel CLEAN6-B.pkg)
check "refused: an entry of ShadowMountPlus's queue inside the item keeps it (409, busy)" test "$(rp "$r" 'd["code"], d["error"]')" = "409 busy Another install still needs these files."
check "refused: ... its file is there" test -s "$cdl/clean6/CLEAN6-B.pkg"
check "no uninstall: (so far) ShadowMountPlus was never asked to delete, uninstall or eject anything" bash -c "! grep -qi 'delete\|uninstall\|eject\|REFUSED' $work/cmock.log"
curl -s -m 5 "$cmockurl/control/reset" > /dev/null # (this forgets the queue entry, the games, the drives and its log)
cstorage; sleep 0.5; cget installs/destinations > /dev/null

# --- refused: a game that ShadowMountPlus runs from the downloaded files (an in-place source)
cmkpack clean7.zip "game,CleanInPlace,PPSA9C701,01.000.000"
c7job=$(cfetch clean7.zip clean7)
check "in place: (a game folder to install)" cwait_item CleanInPlace 15
cctl inplace=1
cpost installs/add --data-urlencode "path=$(cpath CleanInPlace)" > /dev/null
check "in place: (it is installed, and the console runs it from the downloaded files)" cwait_field CleanInPlace state installed 40
cctl inplace=
c7_before=$(treehash "$cdl/clean7")
r=$(cdel CleanInPlace)
check "in place: the game folder is refused with the reason (409, in_place)" test "$(rp "$r" 'd["ok"], d["code"], d["error"]')" = "409 False in_place The console runs this game from these files, so they stay."
r=$(cdelj "$c7job")
check "in place: so is the whole download (409, in_place)" test "$(rp "$r" 'd["code"], d["error"]')" = "409 in_place The console runs this game from these files, so they stay."
check "in place: nothing of it changed" test "$(treehash "$cdl/clean7")" = "$c7_before"

# --- any doubt refuses: it must be shown that no game ShadowMountPlus registered runs from the files, or from inside them
cunchecked="Debrid Manager can't check that the console doesn't run a game from these files, so they stay."
cmkpack clean10.zip "game,CleanDoubt,PPSA9CA01,01.000.000" "image,clean10.exfat"
cmkpack clean14.zip "pkg,CLEAN14-A.pkg,PPSA9CE01,base,01.000.000"
c10job=$(cfetch clean10.zip clean10)
c14job=$(cfetch clean14.zip clean14)
check "doubt: (a game folder, an image and a package to delete)" bash -c "cwait_item CleanDoubt 15 && cwait_item clean10.exfat 15 && cwait_item CLEAN14-A.pkg 15"
c10g=$(cpath CleanDoubt); c10i=$(cpath clean10.exfat); c14=$(cpath CLEAN14-A.pkg)
c10_before=$(treehash "$cdl/clean10")
cdoubt() { # "what" "args..." : the answers for the folder, the image and the whole download (what is refused is not marked or touched)
    local r
    for x in "path=$c10g" "path=$c10i" "job=$c10job"; do
        r=$(cquery --data-urlencode "$x"); echo "$(rp "$r" 'd.get("code"), d.get("error")')"
    done
}
cdoubt_all() { cdoubt | sort -u | tr '\n' '|'; }
cctl version_status=500
cexpect "doubt: ShadowMountPlus is not running: a game folder, an image and the download stay (409, unchecked, try again once it runs)" \
    "409 unchecked $cunchecked Try again once ShadowMountPlus is running.|" "$(cdoubt_all)"
r=$(cdel CLEAN14-A.pkg)
check "doubt: ... but a package, which no game can run from, may go: nothing a game runs from is in it" test "$(rp "$r" 'd["ok"], d["freed"]')" = "200 True 100000"
c10_ndel=$(cget installs | jq_ 'len(d["deletes"])')   # (the deletions of the tests before stay in the list for a while)
cctl version_status=200
# (the items of a game folder and an image are read again once ShadowMountPlus answers)
check "doubt: (they are listed again once ShadowMountPlus answers)" bash -c "cwait_item CleanDoubt 20 && cwait_item clean10.exfat 20"
cctl route_404=games
cexpect "doubt: an older ShadowMountPlus that answers 404 'unknown API route' to games: they stay (409, unchecked, update it)" \
    "409 unchecked $cunchecked This ShadowMountPlus does not report its games. Update ShadowMountPlus and try again.|" "$(cdoubt_all)"
cctl route_404=
cctl route_404=manual/list
cexpect "doubt: ... the same for its manual list" \
    "409 unchecked $cunchecked This ShadowMountPlus does not report its games. Update ShadowMountPlus and try again.|" "$(cdoubt_all)"
cctl route_404=
cctl route_500=images
cexpect "doubt: its list of images fails (500): they stay (409, unchecked, try again)" \
    "409 unchecked $cunchecked ShadowMountPlus did not give its list of games. Try again in a moment.|" "$(cdoubt_all)"
cctl route_500=
cctl route_500=games
cexpect "doubt: ... the same for its list of games" \
    "409 unchecked $cunchecked ShadowMountPlus did not give its list of games. Try again in a moment.|" "$(cdoubt_all)"
cctl route_500=
cctl caps=web_ui,storage_space,list_images,list_manual_sources,game_info,pkg_install,install_game_source,storage_job_status,storage_job_cancel
cexpect "doubt: a ShadowMountPlus that does not say it can list its games: they stay (409, unchecked, update it)" \
    "409 unchecked $cunchecked This ShadowMountPlus does not report its games. Update ShadowMountPlus and try again.|" "$(cdoubt_all)"
cctl "caps=web_ui,storage_space,list_images,list_games,game_info,game_data_sizes,pkg_install,pkg_browser_stream,game_icon,install_game_source,storage_job_status,storage_job_cancel,add_manual_source,list_manual_sources,rescan"
check "doubt: nothing was deleted or marked by any of them" bash -c "[[ \$(treehash $cdl/clean10) == $c10_before && \$(cfield CleanDoubt deleting) == False && \$(cget installs | jq_ 'len(d[\"deletes\"])') == $c10_ndel ]]"

# a game it lists: from its games (a folder, an image), from its images alone (no title id), from its manual list
curl -s -m 5 --data-binary "{\"title_id\":\"PPSA9CA02\",\"title_name\":\"Listed\",\"source_type\":\"image\",\"path\":\"$c10i\"}" "$cmockurl/control/game" > /dev/null
cexpect "listed: an image that is one of its games: the image and the download stay (409, in_place), the game folder next to it may go" \
    "200 None None|409 in_place The console runs this game from these files, so they stay.|409 in_place The console runs this game from these files, so they stay.|" "$(cdoubt | tr '\n' '|')"
curl -s -m 5 "$cmockurl/control/reset" > /dev/null; cstorage
curl -s -m 5 --data-binary "{\"path\":\"$c10i\"}" "$cmockurl/control/image" > /dev/null
cexpect "listed: an image that only its list of images knows (no game, no title id): it stays all the same" \
    "200 None None|409 in_place The console runs this game from these files, so they stay.|409 in_place The console runs this game from these files, so they stay.|" "$(cdoubt | tr '\n' '|')"
curl -s -m 5 "$cmockurl/control/reset" > /dev/null; cstorage
curl -s -m 5 --data-binary "{\"paths\":[\"$c10g\"]}" "$cmockurl/control/manual" > /dev/null
cexpect "listed: a game folder on its manual list: the folder and the download stay, the image may go" \
    "409 in_place The console runs this game from these files, so they stay.|200 None None|409 in_place The console runs this game from these files, so they stay.|" "$(cdoubt | tr '\n' '|')"
curl -s -m 5 --data-binary "{\"paths\":[\"$cdl/clean10\"]}" "$cmockurl/control/manual" > /dev/null
cexpect "listed: a manual entry that holds the files (their folder): all of them stay" \
    "409 in_place The console runs this game from these files, so they stay.|" "$(cdoubt_all)"
curl -s -m 5 --data-binary "{\"paths\":[\"$c10g/sce_sys\"]}" "$cmockurl/control/manual" > /dev/null
cexpect "listed: a manual entry inside the files: the folder and the download stay" \
    "409 in_place The console runs this game from these files, so they stay.|200 None None|409 in_place The console runs this game from these files, so they stay.|" "$(cdoubt | tr '\n' '|')"
curl -s -m 5 "$cmockurl/control/reset" > /dev/null; cstorage
mkdir -p "$cdata/shadowmount"
printf '# games to run\n\n%s/\n' "$c10g" > "$cdata/shadowmount/manual.lst"
cexpect "listed: its manual.lst on disk names the folder (with a slash behind it): it stays, the image may go" \
    "409 in_place The console runs this game from these files, so they stay.|200 None None|409 in_place The console runs this game from these files, so they stay.|" "$(cdoubt | tr '\n' '|')"
rm -f "$cdata/shadowmount/manual.lst"
printf '[config]\nversion = 2\n\n[scan]\ndepth = 1\npath = %s\n' "$cdl/clean10" > "$cdata/shadowmount/config.ini"
cexpect "scanned: a folder it scans holds the game folder and the image one level down: it will run them, they stay (409, in_place)" \
    "409 in_place ShadowMountPlus scans this folder for games, so it runs a game from these files. They stay.|" "$(cdoubt_all)"
printf '[scan]\ndepth = 1\npath = %s\n' "$cdl" > "$cdata/shadowmount/config.ini"
cexpect "scanned: a scan folder with the downloads two levels down at depth 1: they are not reached, so they may go" \
    "200 None None|200 None None|200 None None|" "$(cdoubt | tr '\n' '|')"
printf '[scan]\ndepth = 2\npath = %s\n' "$cdl" > "$cdata/shadowmount/config.ini"
cexpect "scanned: ... but at depth 2 they are: they stay" \
    "409 in_place ShadowMountPlus scans this folder for games, so it runs a game from these files. They stay.|" "$(cdoubt_all)"
printf '[scan]\npath = relative/folder\n' > "$cdata/shadowmount/config.ini"
cexpect "scanned: a settings file that cannot be understood: they stay (409, unchecked)" \
    "409 unchecked $cunchecked Its settings could not be read.|" "$(cdoubt_all)"
printf '[scan]\npath = %s\n' "$cmnt/usb0" > "$cdata/shadowmount/config.ini"
cexpect "scanned: a scan folder elsewhere (custom folders replace the built-in ones): the downloads may go" \
    "200 None None|200 None None|200 None None|" "$(cdoubt | tr '\n' '|')"
rm -f "$cdata/shadowmount/config.ini"
check "doubt: after all that nothing was deleted, marked or changed" bash -c "[[ \$(treehash $cdl/clean10) == $c10_before && \$(cfield CleanDoubt deleting) == False && \$(cget installs | jq_ 'len(d[\"deletes\"])') == $c10_ndel ]]"
r=$(cdelp "$c10g")
check "doubt: with ShadowMountPlus answering and listing none of it, the game folder goes (the image stays in the folder)" \
    test "$(rp "$r" 'd["ok"], d["freed"] > 0')" = "200 True True" 
check "doubt: ... only the folder: the image and the archive are as they were" bash -c "test ! -e '$c10g' && test -s '$c10i' && test -s '$cdl/clean10/clean10.zip'"

# --- other work around the files: above them and below them
cmkpack clean15.zip "pkg,CLEAN15-A.pkg,PPSA9CF01,base,01.000.000"
c15job=$(cfetch clean15.zip nest15)
nest_below=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((30 * 1048576))?rate=1000000" \
    --data-urlencode "folder=$cdl" -d subdir=nest15/inner -d name=NEST-below.bin | jq_ 'd["id"]')
sleep 1.5
r=$(cdelj "$c15job")
check "nested: a download is running into a folder inside the output: the output stays (409, busy)" test "$(rp "$r" 'd["code"], d["error"]')" = "409 busy Another download into the same folder is still working."
cpost jobs/cancel -d id="$nest_below" > /dev/null
check "nested: (it is cancelled)" cwait_job "$nest_below" cancelled 20
cpost jobs/remove -d id="$nest_below" > /dev/null
cmkpack clean16.zip "pkg,CLEAN16-A.pkg,PPSA9CF02,base,01.000.000"
c16job=$(cfetch clean16.zip nest16/inner)
nest_above=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((30 * 1048576))?rate=1000000" \
    --data-urlencode "folder=$cdl" -d subdir=nest16 -d name=NEST-above.bin | jq_ 'd["id"]')
sleep 1.5
r=$(cdelj "$c16job")
check "nested: a download is running into the folder around the output: the output stays (409, busy)" test "$(rp "$r" 'd["code"]')" = "409 busy"
r=$(cdelp "$(cpath CLEAN16-A.pkg)")
check "nested: ... and its package (409, busy)" test "$(rp "$r" 'd["code"]')" = "409 busy"
check "nested: nothing of it was deleted" bash -c "test -s $cdl/nest16/inner/CLEAN16-A.pkg"
cpost jobs/cancel -d id="$nest_above" > /dev/null
check "nested: (it is cancelled)" cwait_job "$nest_above" cancelled 20
cpost jobs/remove -d id="$nest_above" > /dev/null
r=$(cdelj "$c16job")
check "nested: with nothing running around it the output goes, and its folder inside the other" test "$(rp "$r" 'd["ok"], d["removed_jobs"]')" = "200 True 1"
r=$(cdelj "$c15job")
check "nested: ... as does the one with an empty folder left inside it" test "$(rp "$r" 'd["ok"], d["removed_jobs"]')" = "200 True 1"
check "nested: both are gone" bash -c "test ! -e $cdl/nest15/CLEAN15-A.pkg && test ! -e $cdl/nest16/inner/CLEAN16-A.pkg"

# --- a deletion that can only take part of the files (a folder the system will not let go of what is in it): the rest stays, and
# what is left is not installed from. The game folder and its sce_sys cannot be written to, so eboot.bin and param.json stay (and with
# them what makes the folder a game) while the files in a writable folder of its own go. (Not as root: it can delete anyway.)
if [[ $(id -u) != 0 ]]; then
    cmkpack clean17.zip "game,CleanPart,PPSA9CG01,01.000.000"
    c17job=$(cfetch clean17.zip clean17)
    check "partial: (a game folder to delete)" cwait_item CleanPart 15
    c17=$(cpath CleanPart)
    mkdir -p "$c17/media"; echo "media" > "$c17/media/a.bin"; echo "media" > "$c17/media/b.bin"
    chmod 555 "$c17" "$c17/sce_sys"   # nothing can be removed from them: eboot.bin and param.json stay
    r=$(cdelp "$c17")
    check "partial: what cannot go keeps the rest from being taken either: the answer is a failure (409 kept)" test "$(rp "$r" 'd["ok"], d["code"], d["state"]')" = "200 False kept failed"
    check "partial: ... what could go went (the files in the folder of its own), what could not stays" bash -c "test ! -e '$c17/media/a.bin' && test -e '$c17/eboot.bin' && test -e '$c17/sce_sys/param.json'"
    cexpect "partial: ... the item says it is not complete, cannot be installed, and is not being deleted" "True failed False False" \
        "$(cfield CleanPart partial) $(cfield CleanPart state) $(cfield CleanPart can_install) $(cfield CleanPart deleting)"
    r=$(cpost installs/add -w ' %{http_code}' --data-urlencode "path=$c17")
    cexpect "partial: ... it is refused if someone tries to install it (409, partial)" "409 partial" "$(rp "$r" 'd["code"]')"
    check "partial: ... the service says that it deleted part of it" grep -q "could only be deleted in part" "$work/app-clean/log.txt"
    check "partial: ... and wrote down that it is not whole (it stays in installs.txt for a restart)" grep -q "^P	$c17\$" "$work/app-clean/installs.txt"
    # asked again while it still cannot go: the note is an X while the deletion runs (a restart in it is told), the files stay marked as
    # partly there, and when it takes nothing the note is the P it was
    true > "$work/clean-hold"
    r=$(cquery --data-urlencode "path=$c17"); c17_tok=$(rp "$r" 'd["token"]'); c17_tok=${c17_tok#* }
    r=$(cpost installs/delete -w ' %{http_code}' --data-urlencode "path=$c17" -d "token=$c17_tok")
    c17_id=$(rp "$r" 'd["id"]'); c17_id=${c17_id#* }
    check "partial: asked again, the note says that it may not end (the P becomes an X in the file)" bash -c "grep -q '^X	$c17\$' '$work/app-clean/installs.txt' && ! grep -q '^P	$c17\$' '$work/app-clean/installs.txt'"
    cpost installs/rescan -X POST > /dev/null; sleep 3
    cexpect "partial: ... while it runs the files are being deleted, and still partly there" "True True" "$(cfield CleanPart deleting) $(cfield CleanPart partial)"
    rm -f "$work/clean-hold"
    check "partial: (the deletion ends)" cwait_delete "$c17_id" 20
    cexpect "partial: ... it could not remove more (failed, kept)" "kept failed" "$(rp "$(cresult "$c17_id")" 'd["code"], d["state"]' | cut -d' ' -f2-)"
    check "partial: ... the note is the P it was, and the item still says it is partly there and is not being deleted" bash -c "grep -q '^P	$c17\$' '$work/app-clean/installs.txt' && ! grep -q '^X' '$work/app-clean/installs.txt' && [[ \$(cfield CleanPart partial) == True && \$(cfield CleanPart deleting) == False ]]"
    # a download into a folder inside it, accepted and then cancelled, does not make the game whole: the note stays the P it was, the
    # item stays partial and cannot be installed, and so it is after a restart
    chmod 755 "$c17"   # a download can make its folder in it now (sce_sys still keeps its files)
    c17new=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((40 * 1048576))?rate=2000000" \
        --data-urlencode "folder=$cdl" -d subdir=clean17/CleanPart/newer -d name=fresh.bin | jq_ 'd["id"]')
    check "partial: (a download into a folder inside it is accepted)" bash -c "[[ $c17new =~ ^[0-9]+\$ ]]"
    sleep 1
    check "partial: ... while it downloads, the note is still the P (installs.txt)" grep -q "^P	$c17\$" "$work/app-clean/installs.txt"
    cpost jobs/cancel -d id="$c17new" > /dev/null
    check "partial: (it is cancelled)" cwait_job "$c17new" cancelled 20
    cpost jobs/remove -d id="$c17new" > /dev/null
    cpost installs/rescan -X POST > /dev/null; sleep 3
    check "partial: a cancelled download inside it leaves the note the P it was" bash -c "grep -q '^P	$c17\$' '$work/app-clean/installs.txt' && ! grep -q '^X' '$work/app-clean/installs.txt'"
    cexpect "partial: ... the item is still partly there and cannot be installed" "True False" "$(cfield CleanPart partial) $(cfield CleanPart can_install)"
    r=$(cpost installs/add -w ' %{http_code}' --data-urlencode "path=$c17")
    cexpect "partial: ... and installing it is refused (409, partial)" "409 partial" "$(rp "$r" 'd["code"]')"
    kill "$cpid" 2>/dev/null || true
    wait "$cpid" 2>/dev/null || true
    env "${cenv[@]}" "$bin" >> "$work/app-clean.log" 2>&1 &
    cpid=$!
    pids+=($cpid)
    for _ in $(seq 50); do curl -s "$cbase/api/status" > /dev/null && break; sleep 0.1; done
    check "partial: (after a restart it is listed again)" cwait_item CleanPart 20
    check "partial: ... after a restart the note is still the P" grep -q "^P	$c17\$" "$work/app-clean/installs.txt"
    cexpect "partial: ... the item is still partly there and cannot be installed" "True False" "$(cfield CleanPart partial) $(cfield CleanPart can_install)"
    r=$(cpost installs/add -w ' %{http_code}' --data-urlencode "path=$c17")
    cexpect "partial: ... and installing it is still refused (409, partial)" "409 partial" "$(rp "$r" 'd["code"]')"
    # one that finishes there does not either: a new file in the folder does not bring back what is missing from it
    c17fin=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/2048" --data-urlencode "folder=$cdl" \
        -d subdir=clean17/CleanPart/newer -d name=fresh.bin | jq_ 'd["id"]')
    check "partial: (a download into a folder inside it finishes)" cwait_job "$c17fin" done 30
    sleep 1; cpost installs/rescan -X POST > /dev/null; sleep 3
    check "partial: ... the note is still the P: a finished download inside it is not the whole of it" grep -q "^P	$c17\$" "$work/app-clean/installs.txt"
    cexpect "partial: ... the item is still partly there and cannot be installed" "True False" "$(cfield CleanPart partial) $(cfield CleanPart can_install)"
    cpost jobs/remove -d id="$c17fin" > /dev/null
    chmod 755 "$c17/sce_sys"
    r=$(cdelp "$c17")
    cexpect "partial: once the folder can be written to, deleting again takes the rest" "200 True -" "$(rp "$r" 'd["ok"], d["error"] or "-"')"
    check "partial: ... and the folder is gone, and nothing is written down about it any more" bash -c "test ! -e '$c17' && ! grep -q 'CleanPart' '$work/app-clean/installs.txt'"
else
    echo "skip partial: as root every file can be removed"
fi

# --- a download that is paused, with its half file inside an item: it is named, and the files stay until it is dealt with
cmkpack clean18.zip "game,CleanPaused,PPSA9CH01,01.000.000"
c18job=$(cfetch clean18.zip clean18)
check "paused inside: (a game folder to delete)" cwait_item CleanPaused 15
c18=$(cpath CleanPaused)
c18half=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((40 * 1048576))?rate=2000000" \
    --data-urlencode "folder=$cdl" -d subdir=clean18/CleanPaused/extra -d name=half.bin | jq_ 'd["id"]')
sleep 2
cpost jobs/pause -d "id=$c18half" > /dev/null
check "paused inside: (it is paused)" cwait_job "$c18half" paused 20
check "paused inside: (its .part is inside the game folder)" ls "$c18/extra/half.bin.part"
c18_before=$(treehash "$cdl/clean18")
r=$(cdelp "$c18")
check "paused inside: the game folder stays, and the reason names the download (409, busy)" test "$(rp "$r" 'd["code"], d["error"]')" = "409 busy A download that is paused or failed keeps its files here (half.bin). Cancel it first, or let it finish."
r=$(cquery -d "job=$c18job")
check "paused inside: asked for the whole download, the question names both downloads (the paused one goes with the folder)" test "$(rp "$r" 'd["ok"], d["job_count"]')" = "200 True 2"
check "paused inside: nothing of it changed" test "$(treehash "$cdl/clean18")" = "$c18_before"
cpost jobs/cancel -d id="$c18half" > /dev/null
check "paused inside: (it is cancelled)" cwait_job "$c18half" cancelled 20
cpost jobs/remove -d id="$c18half" > /dev/null
r=$(cdelp "$c18")
check "paused inside: once it is dealt with the game folder goes" test "$(rp "$r" 'd["ok"]')" = "200 True"
cdelj "$c18job" > /dev/null

# --- while a deletion is queued or running nothing may start into its files, and what it takes is measured again when it runs
cmkpack clean19.zip "pkg,CLEAN19-A.pkg,PPSA9CJ01,base,01.000.000"
c19job=$(cfetch clean19.zip clean19)
check "during: (a download to delete)" cwait_item CLEAN19-A.pkg 15
true > "$work/clean-hold"
r=$(cquery -d "job=$c19job"); c19_tok=$(rp "$r" 'd["token"]'); c19_tok=${c19_tok#* }
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$c19job" -d "token=$c19_tok")
c19_id=$(rp "$r" 'd["id"]'); c19_id=${c19_id#* }
check "during: the deletion is accepted (202) and waits" test "$(rp "$r" 'd["deleting"]')" = "202 True"
r=$(cpost download -w ' %{http_code}' -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/2048" \
    --data-urlencode "folder=$cdl" -d subdir=clean19 -d name=late.bin)
check "during: a new download into its folder is refused with the reason (400, being deleted)" test "$(rp "$r" 'd["ok"], d["error"]')" = "400 False The downloaded files in that place are being deleted. Download it again once that has finished."
r=$(cpost download -w ' %{http_code}' -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/2048" \
    --data-urlencode "folder=$cdl" -d subdir=clean19 -d name=CLEAN19-A.pkg)
check "during: ... so is one that would be written where one of its files is (400)" test "$(rp "$r" 'd["ok"]')" = "400 False"
r=$(cpost download -w ' %{http_code}' -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/2048" \
    --data-urlencode "folder=$cdl" -d subdir=clean19b -d name=elsewhere.bin)
check "during: a download into another folder is not in its way (200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
c19b=$(rp "$r" 'd["id"]'); c19b=${c19b#* }
check "during: (it finishes)" cwait_job "$c19b" done 30
r=$(cpost installs/add -w ' %{http_code}' --data-urlencode "path=$(cpath CLEAN19-A.pkg)")
check "during: its package cannot be installed (409, deleting)" test "$(rp "$r" 'd["code"]')" = "409 deleting"
echo late > "$cdl/clean19/arrived-meanwhile.txt"
rm -f "$work/clean-hold"
check "during: (the deletion ends)" cwait_delete "$c19_id" 20
r=$(cresult "$c19_id")
check "during: a file that arrived while it waited: it measured again, found another scope and took nothing (failed, changed)" test "$(rp "$r" 'd["code"], d["state"]')" = "200 changed failed"
check "during: ... everything is still there, and the new download never came" bash -c "test -s $cdl/clean19/CLEAN19-A.pkg && test -s $cdl/clean19/arrived-meanwhile.txt && ! ls $cdl/clean19/late.bin* 2>/dev/null | grep -q . && [[ \$(cjob $c19job state) == done ]]"
check "during: ... and nothing is marked or written down any more" bash -c "[[ \$(cfield CLEAN19-A.pkg deleting) == False && \$(cnodeleting) == 0 ]] && ! grep -q '^X' '$work/app-clean/installs.txt'"
rm -f "$cdl/clean19/arrived-meanwhile.txt"
cpost jobs/remove -d id="$c19b" > /dev/null
r=$(cdelj "$c19job")
check "during: asked again, with nothing in the way, it goes" test "$(rp "$r" 'd["ok"]')" = "200 True"

# a link put where a file was, after the question: what the deletion would take is not what it was asked, so nothing is taken
cmkpack clean20.zip "pkg,CLEAN20-A.pkg,PPSA9CK01,base,01.000.000"
c20job=$(cfetch clean20.zip clean20)
echo "some bytes in a plain file" > "$cdl/clean20/swap.txt"
r=$(cquery -d "job=$c20job"); c20_tok=$(rp "$r" 'd["token"]'); c20_tok=${c20_tok#* }
rm -f "$cdl/clean20/swap.txt"; ln -s "$cout/secret" "$cdl/clean20/swap.txt"
r=$(ctoken "$c20_tok" -d "job=$c20job")
check "swapped: a file that became a link after the question: nothing is deleted (changed)" test "$(rp "$r" 'd["code"], d["state"]')" = "200 changed failed"
check "swapped: ... the link's target is untouched, and so is everything else" bash -c "test -f $cout/secret && test -L $cdl/clean20/swap.txt && test -s $cdl/clean20/CLEAN20-A.pkg"
rm -f "$cdl/clean20/swap.txt"
cdelj "$c20job" > /dev/null

# a game that ShadowMountPlus registered between the confirmation and the deletion: the deletion looks again and stops
cmkpack clean21.zip "game,CleanLate,PPSA9CL01,01.000.000"
c21job=$(cfetch clean21.zip clean21)
check "registered: (a game folder to delete)" cwait_item CleanLate 15
c21=$(cpath CleanLate); c21_before=$(treehash "$cdl/clean21")
true > "$work/clean-hold"
r=$(cquery --data-urlencode "path=$c21"); c21_tok=$(rp "$r" 'd["token"]'); c21_tok=${c21_tok#* }
check "registered: (the question is asked while none runs from it: 200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
r=$(cpost installs/delete -w ' %{http_code}' --data-urlencode "path=$c21" -d "token=$c21_tok")
c21_id=$(rp "$r" 'd["id"]'); c21_id=${c21_id#* }
curl -s -m 5 --data-binary "{\"title_id\":\"PPSA9CL01\",\"title_name\":\"Registered late\",\"source_type\":\"folder\",\"path\":\"$c21\"}" "$cmockurl/control/game" > /dev/null
rm -f "$work/clean-hold"
check "registered: (the deletion ends)" cwait_delete "$c21_id" 20
r=$(cresult "$c21_id")
check "registered: it was refused when it ran (failed, in_place, the console runs this game from these files)" \
    test "$(rp "$r" 'd["code"], d["state"], d["error"]')" = "200 in_place failed The console runs this game from these files, so they stay."
check "registered: ... nothing of it changed, and nothing is marked" bash -c "[[ \$(treehash $cdl/clean21) == $c21_before && \$(cfield CleanLate deleting) == False ]]"
curl -s -m 5 "$cmockurl/control/reset" > /dev/null; cstorage
cdelj "$c21job" > /dev/null

# what ShadowMountPlus runs from when nothing is set (its built-in scan folders), what a backport or an upper-case SCE_SYS is, and an old key
c22job=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/clean21.zip" -d name=clean22.zip \
    --data-urlencode "folder=$cdata/homebrew" -d subdir=clean22 | jq_ 'd.get("id", d.get("error"))')
check "default folders: (a download into the console's homebrew folder, with a game folder in it)" cwait_job "$c22job" done 30
c22=$cdata/homebrew/clean22
r=$(cquery -d "job=$c22job")
check "default folders: with no settings file the built-in folders are scanned, one level deep: a game two levels down is not reached (200)" test "$(rp "$r" 'd["ok"], d["unpacked"]')" = "200 True True"
printf '[config]\nrecursive_scan = 1\n' > "$cdata/shadowmount/config.ini" 2>/dev/null || { mkdir -p "$cdata/shadowmount"; printf '[config]\nrecursive_scan = 1\n' > "$cdata/shadowmount/config.ini"; }
r=$(cquery -d "job=$c22job")
check "default folders: the old recursive_scan key means two levels: now the game is within reach (409, in_place)" \
    test "$(rp "$r" 'd["code"], d["error"]')" = "409 in_place ShadowMountPlus scans this folder for games, so it runs a game from these files. They stay."
rm -f "$cdata/shadowmount/config.ini"
cpost jobs/remove -d id="$c22job" > /dev/null; rm -rf "$c22"

cmkpack clean23.zip "pkg,CLEAN23-A.pkg,PPSA9CM01,base,01.000.000"
c23job=$(cfetch clean23.zip clean23)
mkdir -p "$cdl/clean23/backports/PPSA9CM01/fakelib"; echo lib > "$cdl/clean23/backports/PPSA9CM01/fakelib/lib.prx"
curl -s -m 5 --data-binary "{\"title_id\":\"PPSA9CM01\",\"title_name\":\"Has a backport\",\"source_type\":\"folder\",\"path\":\"$cout/G\",\"backport_path\":\"$cdl/clean23/backports/PPSA9CM01\"}" "$cmockurl/control/game" > /dev/null
r=$(cquery -d "job=$c23job")
check "backport: a backport folder that ShadowMountPlus lays over a game is something the console runs from: the download stays (409, in_place)" \
    test "$(rp "$r" 'd["code"], d["error"]')" = "409 in_place The console runs this game from these files, so they stay."
curl -s -m 5 "$cmockurl/control/reset" > /dev/null; cstorage
r=$(cquery -d "job=$c23job")
check "backport: ... and with none registered it may go (200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
cdelj "$c23job" > /dev/null

cmkpack clean24.zip "game,CleanUpper,PPSA9CN01,01.000.000"
c24job=$(cfetch clean24.zip clean24)
check "upper case: (a game folder)" cwait_item CleanUpper 15
mv "$cdl/clean24/CleanUpper/sce_sys" "$cdl/clean24/CleanUpper/SCE_SYS.tmp" && mv "$cdl/clean24/CleanUpper/SCE_SYS.tmp" "$cdl/clean24/CleanUpper/SCE_SYS"
curl -s -m 5 --data-binary "{\"title_id\":\"PPSA9CN01\",\"title_name\":\"Upper\",\"source_type\":\"folder\",\"path\":\"$cdl/clean24/CleanUpper\"}" "$cmockurl/control/game" > /dev/null
r=$(cquery -d "job=$c24job")
check "upper case: a game folder whose sce_sys is spelled in capitals is still one the console runs (409, in_place)" \
    test "$(rp "$r" 'd["code"], d["error"]')" = "409 in_place The console runs this game from these files, so they stay."
curl -s -m 5 "$cmockurl/control/reset" > /dev/null; cstorage
cdelj "$c24job" > /dev/null

# --- the service stops in the middle of a deletion: it was written down first, so what is left is known afterwards
cmkpack clean25.zip "pkg,CLEAN25-A.pkg,PPSA9CP01,base,01.000.000" "pkg,CLEAN25-B.pkg,PPSA9CP02,base,01.000.000"
c25job=$(cfetch clean25.zip clean25)
check "restart: (two packages)" bash -c "cwait_item CLEAN25-A.pkg 15 && cwait_item CLEAN25-B.pkg 15"
c25a=$(cpath CLEAN25-A.pkg)
true > "$work/clean-hold"
r=$(cquery --data-urlencode "path=$c25a"); c25_tok=$(rp "$r" 'd["token"]'); c25_tok=${c25_tok#* }
r=$(cpost installs/delete -w ' %{http_code}' --data-urlencode "path=$c25a" -d "token=$c25_tok")
check "restart: (the deletion is accepted and waits)" test "$(rp "$r" 'd["deleting"]')" = "202 True"
c25_epoch=$(rp "$r" 'd["epoch"]'); c25_epoch=${c25_epoch#* }
check "restart: the answer says which run of the service the id belongs to" test "$c25_epoch" -gt 0
check "restart: it was written down before anything was removed (installs.txt, X and the path)" grep -q "^X	$c25a\$" "$work/app-clean/installs.txt"
kill -9 "$cpid" 2>/dev/null || true
wait "$cpid" 2>/dev/null || true
rm -f "$work/clean-hold"
env "${cenv[@]}" "$bin" >> "$work/app-clean.log" 2>&1 &
cpid=$!
pids+=($cpid)
for _ in $(seq 50); do curl -s "$cbase/api/status" > /dev/null && break; sleep 0.1; done
check "restart: (the files are as the crash left them, the package is listed again)" bash -c "cwait_item CLEAN25-A.pkg 20 && test -s '$c25a'"
cexpect "restart: what was being deleted is marked as only partly there: not installable, not being deleted" "True failed False False" \
    "$(cfield CLEAN25-A.pkg partial) $(cfield CLEAN25-A.pkg state) $(cfield CLEAN25-A.pkg can_install) $(cfield CLEAN25-A.pkg deleting)"
cexpect "restart: the other package is not" "False False" "$(cfield CLEAN25-B.pkg partial) $(cfield CLEAN25-B.pkg deleting)"
cexpect "restart: the list says a deletion did not finish (failed, interrupted), for the title to tell" "[('failed', 'interrupted', 'CLEAN25-A.pkg')]" \
    "$(cget installs | jq_ "[(x['state'], x['code'], x['name']) for x in d['deletes'] if x['code'] == 'interrupted']")"
c25_epoch2=$(cget installs | jq_ "[x['epoch'] for x in d['deletes'] if x['code'] == 'interrupted'][0]")
check "restart: the run after it has an epoch of its own, so that its ids never repeat the ids of the one before" test "$c25_epoch2" -gt 0 -a "$c25_epoch2" != "$c25_epoch"
r=$(cpost installs/add -w ' %{http_code}' --data-urlencode "path=$c25a")
cexpect "restart: it is refused if someone tries to install it (409, partial)" "409 partial" "$(rp "$r" 'd["code"]')"
r=$(cdelp "$c25a")
cexpect "restart: it can still be deleted" "200 True" "$(rp "$r" 'd["ok"]')"
check "restart: ... and then nothing is written down about it" bash -c "! grep -q 'CLEAN25-A' '$work/app-clean/installs.txt'"
r=$(cdel CLEAN25-B.pkg)
cexpect "restart: (the other package goes too)" "200 True" "$(rp "$r" 'd["ok"]')"

# --- a deletion that is queued or running must never leave whole files marked as partly deleted or being deleted, whatever becomes of
# it, and listing everything again while it waits (the Install screen opening does that) must not change it
cnonote() { ! grep -q "^[XP]$(printf '\t')" "$work/app-clean/installs.txt"; }
cmkpack clean26.zip "pkg,CLEAN26-A.pkg,PPSA9CQ01,base,01.000.000"
c26job=$(cfetch clean26.zip clean26)
check "marks: (a download to delete)" cwait_item CLEAN26-A.pkg 15
c26_state=$(cfield CLEAN26-A.pkg state)
true > "$work/clean-hold"
r=$(cquery -d "job=$c26job"); c26_tok=$(rp "$r" 'd["token"]'); c26_tok=${c26_tok#* }
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$c26job" -d "token=$c26_tok")
c26_id=$(rp "$r" 'd["id"]'); c26_id=${c26_id#* }
cpost installs/rescan -X POST > /dev/null; sleep 3
cexpect "marks: while it waits, listed again, its files are being deleted and are not partly deleted" "True False" "$(cfield CLEAN26-A.pkg deleting) $(cfield CLEAN26-A.pkg partial)"
echo late > "$cdl/clean26/arrived.txt"
rm -f "$work/clean-hold"
check "marks: (the deletion ends)" cwait_delete "$c26_id" 20
r=$(cresult "$c26_id")
check "marks: it was refused (failed, changed)" test "$(rp "$r" 'd["code"], d["state"]')" = "200 changed failed"
cpost installs/rescan -X POST > /dev/null; sleep 3
cexpect "marks: ... the files that stayed are not marked as being deleted or as partly deleted, and are what they were" "False False $c26_state" \
    "$(cfield CLEAN26-A.pkg deleting) $(cfield CLEAN26-A.pkg partial) $(cfield CLEAN26-A.pkg state)"
check "marks: ... and nothing is written down about it" cnonote
rm -f "$cdl/clean26/arrived.txt"
cdelj "$c26job" > /dev/null

# the same for a game folder that is around the files, with two deletions inside it: one refused, one done
cmkpack clean27.zip "game,CleanAround,PPSA9CR01,01.000.000"
c27job=$(cfetch clean27.zip clean27)
check "around: (a game folder)" cwait_item CleanAround 15
c27=$(cpath CleanAround)
for n in extra extra2; do
    c27n=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/2048" --data-urlencode "folder=$cdl" \
        -d "subdir=clean27/CleanAround/$n" -d name=n.bin | jq_ 'd["id"]')
    check "around: (a download into $n)" cwait_job "$c27n" done 30
    eval "c27_$n=$c27n"
done
sleep 1
true > "$work/clean-hold"
r=$(cquery -d "job=$c27_extra"); c27_tok1=$(rp "$r" 'd["token"]'); c27_tok1=${c27_tok1#* }
check "around: (the question for the first: 200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$c27_extra" -d "token=$c27_tok1")
c27_id1=$(rp "$r" 'd["id"]'); c27_id1=${c27_id1#* }
check "around: (the first is accepted and waits)" test "$(rp "$r" 'd["deleting"]')" = "202 True"
r=$(cquery -d "job=$c27_extra2"); c27_tok2=$(rp "$r" 'd["token"]'); c27_tok2=${c27_tok2#* }
check "around: a second deletion inside the same game folder may be asked for while the first waits (200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$c27_extra2" -d "token=$c27_tok2")
c27_id2=$(rp "$r" 'd["id"]'); c27_id2=${c27_id2#* }
check "around: ... and queued behind it (202)" test "$(rp "$r" 'd["deleting"]')" = "202 True"
cpost installs/rescan -X POST > /dev/null; sleep 3
cexpect "around: listed again, the game folder around them is being deleted from, and is not partly deleted" "True False" "$(cfield CleanAround deleting) $(cfield CleanAround partial)"
r=$(cpost installs/add -w ' %{http_code}' --data-urlencode "path=$c27")
check "around: ... and it is not installed meanwhile (409, deleting)" test "$(rp "$r" 'd["code"]')" = "409 deleting"
echo late > "$cdl/clean27/CleanAround/extra/arrived.txt"
rm -f "$work/clean-hold"
check "around: (the first ends)" cwait_delete "$c27_id1" 30
check "around: (the second ends)" cwait_delete "$c27_id2" 30
r=$(cresult "$c27_id1")
check "around: the first was refused, a file had come (failed, changed)" test "$(rp "$r" 'd["code"], d["state"]')" = "200 changed failed"
r=$(cresult "$c27_id2")
check "around: the second went (done)" test "$(rp "$r" 'd["ok"], d["state"]')" = "200 True done"
check "around: ... the first kept everything, the second took only its own, the game is whole" bash -c "test -s $cdl/clean27/CleanAround/extra/n.bin && test -s $cdl/clean27/CleanAround/extra/arrived.txt && test ! -e $cdl/clean27/CleanAround/extra2 && test -s $c27/sce_sys/param.json"
cpost installs/rescan -X POST > /dev/null; sleep 3
cexpect "around: ... and the game folder is not marked as being deleted or as partly deleted any more" "False False" "$(cfield CleanAround deleting) $(cfield CleanAround partial)"
check "around: ... and nothing is written down about them" cnonote
rm -f "$cdl/clean27/CleanAround/extra/arrived.txt"
cdelj "$c27job" > /dev/null

# a folder that ShadowMountPlus lays over every backported game (its global fakelib) is something the console uses, though no list names it
cmkpack clean28.zip "pkg,CLEAN28-A.pkg,PPSA9CS01,base,01.000.000"
c28job=$(cfetch clean28.zip clean28)
mkdir -p "$cdl/clean28/mylibs" "$cdata/shadowmount"; echo lib > "$cdl/clean28/mylibs/libkernel.sprx"
printf '[fakelib]\nglobal_enabled = on\nglobal_path = %s\n' "$cdl/clean28/mylibs" > "$cdata/shadowmount/config.ini"
r=$(cquery -d "job=$c28job")
check "fakelib: the files hold the folder it uses for its fakelib files: they stay (409, in_place)" \
    test "$(rp "$r" 'd["code"], d["error"]')" = "409 in_place ShadowMountPlus uses a folder in these files for its fakelib files, so they stay."
printf 'global_fakelib_path=%s\n' "$cdl/clean28/mylibs" > "$cdata/shadowmount/config.ini"
r=$(cquery -d "job=$c28job")
check "fakelib: ... the old key says the same (409, in_place)" test "$(rp "$r" 'd["code"]')" = "409 in_place"
printf '[fakelib]\nglobal_path = %s\n' "$cdl/elsewhere" > "$cdata/shadowmount/config.ini"
r=$(cquery -d "job=$c28job")
check "fakelib: ... when it uses another folder they may go (200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
rm -f "$cdata/shadowmount/config.ini"
r=$(cquery -d "job=$c28job")
check "fakelib: ... and with no settings its own folder is not in them (200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
printf '[fakelib]\nglobal_path = relative/libs\n' > "$cdata/shadowmount/config.ini"
r=$(cquery -d "job=$c28job")
check "fakelib: settings that cannot be read, and .sprx files in them: they stay (409, unchecked)" \
    test "$(rp "$r" 'd["code"], d["error"]')" = "409 unchecked Debrid Manager can't check that the console doesn't run a game from these files, so they stay. Its settings could not be read."
mv "$cdl/clean28/mylibs/libkernel.sprx" "$cdl/clean28/mylibs/libkernel.bin"
r=$(cquery -d "job=$c28job")
check "fakelib: ... a package with no such files may still go while they cannot be read (200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
rm -f "$cdata/shadowmount/config.ini"
cdelj "$c28job" > /dev/null

# what is measured last is what goes: a file that comes while ShadowMountPlus is being asked about the games is in the last measure
cmkpack clean29.zip "game,CleanSlow,PPSA9CT01,01.000.000"
c29job=$(cfetch clean29.zip clean29)
check "slow: (a game folder to delete)" cwait_item CleanSlow 15
c29=$(cpath CleanSlow)
r=$(cquery --data-urlencode "path=$c29"); c29_tok=$(rp "$r" 'd["token"]'); c29_tok=${c29_tok#* }
check "slow: (the question is asked while it answers at once: 200)" test "$(rp "$r" 'd["ok"]')" = "200 True"
cctl games_delay_ms=4000
r=$(cpost installs/delete -w ' %{http_code}' --data-urlencode "path=$c29" -d "token=$c29_tok")
c29_id=$(rp "$r" 'd["id"]'); c29_id=${c29_id#* }
check "slow: (the deletion is accepted, and waits for the list of games)" test "$(rp "$r" 'd["deleting"]')" = "202 True"
sleep 1.5
echo late > "$c29/written-while-it-asked.txt"
check "slow: (the deletion ends)" cwait_delete "$c29_id" 30
cctl games_delay_ms=0
r=$(cresult "$c29_id")
check "slow: the file written while it asked was in the last measure: nothing was taken (failed, changed)" test "$(rp "$r" 'd["code"], d["state"]')" = "200 changed failed"
check "slow: ... and the game is whole, the new file too" bash -c "test -s $c29/eboot.bin && test -s $c29/sce_sys/param.json && test -s $c29/written-while-it-asked.txt"
rm -f "$c29/written-while-it-asked.txt"
cdelj "$c29job" > /dev/null

# a paused download inside the files is resumed, and one is moved into the folder, while it is being deleted: neither goes
cmkpack clean30.zip "pkg,CLEAN30-A.pkg,PPSA9CU01,base,01.000.000"
c30job=$(cfetch clean30.zip clean30)
c30x=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((200 * 1048576))?rate=500000" \
    --data-urlencode "folder=$cdl" -d subdir=clean30/inner -d name=slow.bin | jq_ 'd["id"]')
mkdir -p "$cdl/mvsrc"
c30y=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((200 * 1048576))?rate=500000" \
    --data-urlencode "folder=$cdl/mvsrc" -d subdir=clean30 -d name=other.bin | jq_ 'd["id"]')
sleep 2
cpost jobs/pause -d "id=$c30x" > /dev/null; cpost jobs/pause -d "id=$c30y" > /dev/null
check "resume: (the download inside is paused)" cwait_job "$c30x" paused 20
check "resume: (the other one, in another folder, is paused)" cwait_job "$c30y" paused 20
true > "$work/clean-hold"
r=$(cquery -d "job=$c30job"); c30_tok=$(rp "$r" 'd["token"]'); c30_tok=${c30_tok#* }
check "resume: (the question names both downloads: 200, 2)" test "$(rp "$r" 'd["ok"], d["job_count"]')" = "200 True 2"
r=$(cpost installs/delete -w ' %{http_code}' -d "job=$c30job" -d "token=$c30_tok")
c30_id=$(rp "$r" 'd["id"]'); c30_id=${c30_id#* }
check "resume: (the deletion is accepted and waits)" test "$(rp "$r" 'd["deleting"]')" = "202 True"
r=$(cpost jobs/resume -w ' %{http_code}' -d "id=$c30x")
check "resume: the paused download inside is not resumed (409, being deleted)" test "$(rp "$r" 'd["error"]')" = "409 The downloaded files are being deleted."
r=$(cpost jobs/move -w ' %{http_code}' -d "id=$c30x" --data-urlencode "folder=$cdata/homebrew")
check "resume: ... nor moved away (409, being deleted)" test "$(rp "$r" 'd["error"]')" = "409 The downloaded files are being deleted."
r=$(cpost jobs/move -w ' %{http_code}' -d "id=$c30y" --data-urlencode "folder=$cdl")
check "resume: a download moved to where the files are being deleted is refused (409, being deleted)" test "$(rp "$r" 'd["error"]')" = "409 The downloaded files are being deleted. Move it once that has finished."
cexpect "resume: ... it stays where it was, paused" "paused $cdl/mvsrc" "$(cjob "$c30y" state) $(cjob "$c30y" folder)"
rm -f "$work/clean-hold"
check "resume: (the deletion ends)" cwait_delete "$c30_id" 30
r=$(cresult "$c30_id")
check "resume: it took both downloads of the folder (done, 2)" test "$(rp "$r" 'd["ok"], d["removed_jobs"]')" = "200 True 2"
cpost jobs/cancel -d "id=$c30y" > /dev/null; sleep 1; cpost jobs/remove -d "id=$c30y" > /dev/null
rm -rf "$cdl/mvsrc"

# --- a download whose own file is exactly where a deletion left a note: only one that finishes makes it whole again. A deletion of a
# package is stopped by a crash (its X note stays), and the package is gone as the crash left it.
cmkpack clean31.zip "pkg,CLEAN31-A.pkg,PPSA9CV01,base,01.000.000"
c31job=$(cfetch clean31.zip clean31)
check "renewed: (a package)" cwait_item CLEAN31-A.pkg 15
c31a=$(cpath CLEAN31-A.pkg)
cp "$c31a" "$work/served/clean31-a.pkg"   # the same package, to be downloaded again
true > "$work/clean-hold"
r=$(cquery --data-urlencode "path=$c31a"); c31_tok=$(rp "$r" 'd["token"]'); c31_tok=${c31_tok#* }
r=$(cpost installs/delete -w ' %{http_code}' --data-urlencode "path=$c31a" -d "token=$c31_tok")
check "renewed: (the deletion is accepted and waits)" test "$(rp "$r" 'd["deleting"]')" = "202 True"
kill -9 "$cpid" 2>/dev/null || true
wait "$cpid" 2>/dev/null || true
rm -f "$work/clean-hold"
env "${cenv[@]}" "$bin" >> "$work/app-clean.log" 2>&1 &
cpid=$!
pids+=($cpid)
for _ in $(seq 50); do curl -s "$cbase/api/status" > /dev/null && break; sleep 0.1; done
check "renewed: (after the crash the package is listed, partly there)" bash -c "cwait_item CLEAN31-A.pkg 20 && [[ \$(cfield CLEAN31-A.pkg partial) == True ]] && grep -q '^X	$c31a\$' '$work/app-clean/installs.txt'"
rm -f "$c31a"
# the same file downloaded again, cancelled before it ends: the note stays
c31x=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((40 * 1048576))?rate=2000000" \
    --data-urlencode "folder=$cdl" -d subdir=clean31 -d name=CLEAN31-A.pkg | jq_ 'd["id"]')
check "renewed: (a download of exactly that file is accepted)" bash -c "[[ $c31x =~ ^[0-9]+\$ ]]"
sleep 1
cpost jobs/cancel -d id="$c31x" > /dev/null
check "renewed: (it is cancelled)" cwait_job "$c31x" cancelled 20
cpost jobs/remove -d id="$c31x" > /dev/null
cpost installs/rescan -X POST > /dev/null; sleep 3
check "renewed: a cancelled download of exactly that file leaves the note (installs.txt)" grep -q "^X	$c31a\$" "$work/app-clean/installs.txt"
# downloaded again to the end: what is there is new, so the note goes and the package is whole
c31y=$(cpost download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/clean31-a.pkg" \
    --data-urlencode "folder=$cdl" -d subdir=clean31 -d name=CLEAN31-A.pkg | jq_ 'd["id"]')
check "renewed: (the download of exactly that file finishes)" cwait_job "$c31y" done 30
sleep 1; cpost installs/rescan -X POST > /dev/null
check "renewed: (the package is listed again)" cwait_item CLEAN31-A.pkg 20
check "renewed: one that finished drops the note (installs.txt)" bash -c "! grep -q 'CLEAN31-A' '$work/app-clean/installs.txt'"
cwait_field CLEAN31-A.pkg partial False 10 > /dev/null || true
cexpect "renewed: ... and the package is whole: not partial, installable, not being deleted" "False True False" \
    "$(cfield CLEAN31-A.pkg partial) $(cfield CLEAN31-A.pkg can_install) $(cfield CLEAN31-A.pkg deleting)"
cpost jobs/remove -d id="$c31y" > /dev/null
r=$(cdel CLEAN31-A.pkg)
check "renewed: (it can be deleted)" test "$(rp "$r" 'd["ok"]')" = "200 True"

# --- refused: what is not a download's file (a path outside, a link, the download folder itself, '..'), nothing changes
cmkpack clean8.zip "game,CleanSwap,PPSA9C801,01.000.000"
cfetch clean8.zip clean8 > /dev/null
cwait_item CleanSwap 15 > /dev/null || true
swap=$(cpath CleanSwap)
out_before=$(treehash "$cout"); dl_before=$(treehash "$cdl")
for bad in "/etc/passwd" "$cout/secret" "$cout/G" "$cdl" "$cdl/clean8" "$cdl/clean8/../clean1" "$cdl/../outside/secret" "relative/path"; do
    r=$(cdelp "$bad")
    check "refused: '${bad#"$work/"}' is not an item (404)" test "$(rp "$r" 'd["ok"]')" = "404 False"
done
check "refused: ... and nothing changed" bash -c "[[ \$(treehash $cout) == $out_before && \$(treehash $cdl) == $dl_before ]]"
rm -rf "$swap"; ln -s "$cout/G" "$swap"
r=$(cdelp "$swap")
check "refused: a game folder swapped for a link out of the download is refused (403)" test "$(rp "$r" 'd["ok"], d["code"]')" = "403 False not_a_download"
check "refused: ... the link and what it points to are as they were" bash -c "test -L '$swap' && test -f '$cout/G/eboot.bin' && [[ \$(treehash $cout) == $out_before ]]"
rm -f "$swap"

# --- the files are gone already, no job, no request
cmkpack clean9.zip "pkg,CLEAN9-A.pkg,PPSA9C901,base,01.000.000"
c9job=$(cfetch clean9.zip clean9)
rm -rf "$cdl/clean9"
r=$(cdelj "$c9job")
check "gone: a download whose files were removed by hand: 404 'no longer there', the job stays for Remove from list" test "$(rp "$r" 'd["code"], d["error"]')" = "404 missing The files are no longer there."
check "gone: ... it is still on the list until it is removed" test "$(cjob "$c9job" state)" = done
cpost jobs/remove -d id="$c9job" > /dev/null
check "request: neither path nor job is a 400" test "$(rp "$(cpost installs/delete -X POST -w ' %{http_code}')" 'd["code"]')" = "400 no_path"
check "request: a path and a job together are a 400 (bad_request)" test "$(rp "$(cpost installs/delete -w ' %{http_code}' -d job=1 --data-urlencode "path=$cdl/x")" 'd["code"]')" = "400 bad_request"
check "request: a job that is not a number is a 400 (bad_request)" test "$(rp "$(cpost installs/delete -w ' %{http_code}' -d job=12abc)" 'd["code"]')" = "400 bad_request"
check "request: a job that does not exist is a 404" test "$(rp "$(cdelj 99999)" 'd["code"]')" = "404 not_listed"
check "request: without the app header it is refused (403)" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -d job=1 $cbase/api/installs/delete) == 403 ]]"

# --- nothing but the allowed calls reached ShadowMountPlus, and the service lived through all of it
check "no uninstall: ShadowMountPlus was never asked to delete, uninstall or eject anything" bash -c "! grep -qi 'delete\|uninstall\|eject\|REFUSED' $work/cmock.log"
check "the app is still running" kill -0 "$cpid"
kill "$cpid" 2>/dev/null || true
wait "$cpid" 2>/dev/null || true
fi

if [[ $DM_PART == signins ]]; then
# What the status says about each account: at once, while a service does not answer, and when it no longer accepts the sign-in.
tbkey=$work/app/torbox-key.txt

ctl tb_me=slow
printf 'test-key-0000' > "$tbkey"
t=$(curl -s -o "$work/st.json" -w '%{time_total}' "$base/api/status")
check "status: answers within a second while a service does not answer ($t s)" python3 -I -c "import sys; sys.exit(0 if $t < 1 else 1)"
check "status: until then the service counts as signed in, with nothing said about the user" is \
    "$(python3 -I -c 'import json,sys; p=json.load(open(sys.argv[1]))["providers"]["torbox"]; print(p["logged_in"], p["user"], repr(p["user_error"]), p.get("refused"))' "$work/st.json")" "True None '' False"
check "status: the account follows by itself" wait_is tester@example.com 8 user_name torbox

# A sign-out while the service is still asked who the user is: the late answer brings nothing back.
again
get status > /dev/null; sleep 0.5
post logout -d provider=torbox > /dev/null
sleep 5
check "sign-out during an account check: the user does not come back" is "$(acc torbox logged_in) $(acc torbox user)" "False None"
printf 'test-key-0000' > "$tbkey"
ctl tb_me=200
check "status: a key stored after that is looked at again" wait_is tester@example.com 5 user_name torbox

ctl tb_me=401
again
check "status: TorBox 401 is a refused sign-in" wait_is True 5 acc torbox refused
check "status: a refused sign-in is still a stored one" is "$(acc torbox logged_in)" True
ctl tb_me=200
check "status: an answer that accepts the key clears it" wait_is False 5 acc torbox refused
ctl tb_me=403
again
check "status: TorBox 403 gives its own message" wait_is 'This account is locked. ACCOUNT_LOCKED' 5 acc torbox user_error
check "status: ... and is not a refused sign-in" is "$(acc torbox refused)" False
ctl tb_me=200

sign_in realdebrid rd
check "status: the Real-Debrid account follows a sign-in" wait_is rdtester 5 user_name realdebrid
ctl rd_refresh_busy=1; ctl rd_expire=1
check "Real-Debrid too busy to renew the token: the list says so" bash -c "curl -s '$base/api/rd/torrents' | grep -q 'busy'"
check "status: ... and that is not a refused sign-in" is "$(acc realdebrid refused)" False
ctl rd_refresh_busy=0; ctl rd_deny_refresh=1
get rd/torrents > /dev/null
check "status: Real-Debrid 401 after a refused renewal is a refused sign-in" is "$(acc realdebrid refused)" True
ctl rd_deny_refresh=0
check "status: renewed after all: accepted again" wait_is False 5 acc realdebrid refused
ctl rd_refresh_dud=1; ctl rd_expire=1
get rd/torrents > /dev/null
check "status: Real-Debrid refuses the renewed token too: a refused sign-in" is "$(acc realdebrid refused)" True
ctl rd_refresh_dud=0
check "status: ... until it gives one that works" wait_is False 5 acc realdebrid refused
ctl rd_user=403
again
check "status: Real-Debrid 403 says why" bash -c "for _ in \$(seq 50); do curl -s $base/api/status | jq_ 'd[\"providers\"][\"realdebrid\"][\"user_error\"]' | grep -q . && exit 0; sleep 0.1; done; exit 1"
check "status: ... and is not a refused sign-in" is "$(acc realdebrid refused)" False
ctl rd_user=200

sign_in premiumize pm
ctl pm_info=401
again
check "status: Premiumize's refusal (with HTTP 200) is a refused sign-in" wait_is True 5 acc premiumize refused
ctl pm_info=403
again
check "status: Premiumize 403 gives its own message" bash -c "for _ in \$(seq 50); do curl -s $base/api/status | jq_ 'd[\"providers\"][\"premiumize\"][\"user_error\"]' | grep -q 'not allowed' && exit 0; sleep 0.1; done; exit 1"
check "status: ... and is not a refused sign-in" is "$(acc premiumize refused)" False
ctl pm_info=200

# Signing in again over a key the service refuses: the old one stays until the new one is there.
printf 'old-key-1111' > "$tbkey"
again
check "sign-in again: the stored key is refused" wait_is True 5 acc torbox refused
post signin -d provider=torbox > /dev/null
check "sign-in again: a code is shown" wait_is waiting 5 sign torbox phase
check "sign-in again: a stored key does not look like a finished sign-in" is "$(sign torbox logged_in) $(sign torbox finished)" "True False"
check "sign-in again: the old key stays while the code waits" is "$(cat "$tbkey")" old-key-1111
post signin/cancel -d provider=torbox > /dev/null
check "sign-in again: cancel keeps the old key" is "$(cat "$tbkey") $(sign torbox finished)" "old-key-1111 False"
sign_in torbox tb
check "sign-in again: finished once approved, with the new key" is "$(cat "$tbkey") $(sign torbox finished)" "test-key-0000 True"
check "sign-in again: no longer refused" is "$(acc torbox refused)" False
check "sign-in again: the account is shown" wait_is tester@example.com 5 user_name torbox
post signin -d provider=torbox > /dev/null
check "sign-in: a new start is not finished" is "$(sign torbox finished)" False
post signin/cancel -d provider=torbox > /dev/null
check "no key in the status or the logs" bash -c "! curl -s $base/api/status | grep -qE 'test-key-0000|old-key-1111' && ! grep -rqE 'test-key-0000|old-key-1111|rd-access|pm-test-token' $work/app/log.txt $work/app.log"
fi

if [[ $DM_PART == alldebrid ]]; then
adkey=$work/app/alldebrid-key.txt
ad_about() { get status | jq_ "(lambda u: [u.get('name'), u.get('premium'), u.get('trial'), u.get('premium_until')])(d['providers']['alldebrid']['user'] or {})"; }
ad_calls() { curl -s "http://127.0.0.1:$mport/control/stats" | jq_ "sum(n for a, n in d['ad'].items() if '$1' in a)"; } # part of the address

# ---------- signing in with a PIN ----------
post signin -d provider=alldebrid > /dev/null
check "AD sign-in: waits for the PIN" wait_is waiting 5 sign alldebrid phase
check "AD sign-in: the PIN and AllDebrid's page with it" is "$(sign alldebrid user_code) $(sign alldebrid verification_url)" "ADPN https://alldebrid.com/pin/?pin=ADPN"
check "AD sign-in: the secret that goes with the PIN is not shown" bash -c "r=\$(curl -s '$base/api/signin?provider=alldebrid'); [[ \$r == *ADPN* && \$r != *ad-check* ]]"
check "AD sign-in: no key while the PIN waits" is "$(sign alldebrid logged_in) $(test -e "$adkey" && echo file)" "False "
ctl ad_signin=expired
check "AD sign-in: an expired PIN ends it" wait_is failed 5 sign alldebrid phase
check "AD sign-in: ... and says so" is "$(sign alldebrid message)" "the code expired: try again"
ctl ad_signin=pending; ctl ad_signin_evil=1
post signin -d provider=alldebrid > /dev/null
wait_is waiting 5 sign alldebrid phase || true
check "AD sign-in: another site's address is not shown" is "$(sign alldebrid verification_url)" "https://alldebrid.com/pin/"
post signin/cancel -d provider=alldebrid > /dev/null
ctl ad_signin_evil=0; ctl ad_signin_fail=1
post signin -d provider=alldebrid > /dev/null
check "AD sign-in: no PIN to be had: it fails" wait_is failed 5 sign alldebrid phase
check "AD sign-in: ... with AllDebrid's reason" is "$(sign alldebrid message)" "AllDebrid is being maintained: try again later"
ctl ad_signin_fail=0
sign_in alldebrid ad
check "AD sign-in: approved: the key is stored (600)" is "$(cat "$adkey") $(file_mode "$adkey") $(sign alldebrid finished)" "ad-test-key 600 True"

# ---------- the account ----------
check "AD: the account is shown" wait_is "['adtester', True, False, 1893456000]" 5 ad_about
ctl ad_user=trial; again
check "AD: a trial is told apart" wait_is "['adtester', True, True, 1893456000]" 5 ad_about
ctl ad_user=free; again
check "AD: a free account is not premium" wait_is "['adtester', False, False, 0]" 5 ad_about
ctl ad_user=ok; ctl ad_busy=2; again
check "AD: 429 and 503 are waited out" wait_is adtester 8 user_name alldebrid
ctl ad_user=bad; again
check "AD: a refused key (HTTP 200) is a refused sign-in" wait_is True 5 acc alldebrid refused
check "AD: ... and is still a stored one" is "$(acc alldebrid logged_in)" True
ctl ad_user=ok
check "AD: accepted again: no longer refused" wait_is False 5 acc alldebrid refused
ctl ad_user=blocked; again
check "AD: a new location says what to do" wait_is "AllDebrid wants you to confirm this new location. Open the e-mail it sent you, then try again." 5 acc alldebrid user_error
check "AD: a new location is not a refusal" is "$(acc alldebrid refused)" False
ctl ad_user=banned; again
check "AD: a banned account says so" wait_is "AllDebrid has blocked this account." 5 acc alldebrid user_error
check "AD: a banned account is not a refusal" is "$(acc alldebrid refused)" False
ctl ad_user=ok
printf 'ad-key-of-version-1-2' > "$adkey"; again
check "AD: a key from an old install that no longer works is shown as refused" wait_is "True True" 5 eval 'echo "$(acc alldebrid logged_in) $(acc alldebrid refused)"'
sign_in alldebrid ad
check "AD: signing in again puts it right" wait_is "adtester False" 5 eval 'echo "$(user_name alldebrid) $(acc alldebrid refused)"'

# ---------- the lists ----------
adq() { curl -s -m 20 "$base/api/ad/$1"; }
ad_code() { curl -s -m 20 -o /dev/null -w '%{http_code}' "$base/api/ad/$1"; }
ad_ids() { curl -s "http://127.0.0.1:$mport/control/stats" | jq_ "d['ad_ids'][${1:-0}:]"; } # how many torrents each call for files asked about
r=$(adq magnets)
check "AD: torrents, newest first, with their files flattened" python3 -I -c '
import json, sys
d = json.loads(sys.argv[1]); by = {t["id"]: t for t in d["data"]}
assert d["ok"] is True and (d["page"], d["total"]) == (1, 6), d
assert [t["id"] for t in d["data"]] == ["4002", "4003", "4004", "4005", "4001", "4006"], [t["id"] for t in d["data"]]
assert by["4002"]["filename"] == "Game One" and by["4002"]["bytes"] == 16 << 20 and by["4002"]["added"] == 1764400000
assert by["4002"]["files"] == [{"id": 0, "path": "game.pkg", "bytes": 16 << 20, "link": "https://alldebrid.com/f/GAME"}], by["4002"]
assert [(f["id"], f["path"], f["bytes"]) for f in by["4001"]["files"]] == [(0, "Pack/readme.txt", 1000), (1, "Pack/Extras/art/cover.jpg", 3 << 20)], by["4001"]
' "$r"
check "AD: states are told in Real-Debrid's words" python3 -I -c '
import json, sys
by = {t["id"]: (t["status"], t["progress"]) for t in json.loads(sys.argv[1])["data"]}
assert (by["4002"], by["4003"], by["4004"]) == (("downloaded", 100), ("downloading", 43), ("error", 0)), by' "$r"
check "AD: a name stays one name, and a tree that goes too deep is cut" python3 -I -c '
import json, sys
paths = [f["path"] for t in json.loads(sys.argv[1])["data"] if t["id"] == "4006" for f in t["files"]]
assert paths[:3] == ["../../escape.bin", "a_b.txt", "tab\there \"q\""], paths[:3]
assert [p.count("/") for p in paths[3:]] == [31], paths[3:]' "$r"
check "AD: a torrent AllDebrid gave no files for is listed without" python3 -I -c '
import json, sys
by = {t["id"]: t for t in json.loads(sys.argv[1])["data"]}
assert by["4005"]["status"] == "downloaded" and all("files" not in by[i] for i in ("4003", "4004", "4005")), by["4005"]' "$r"
check "AD: files are asked for in one call, for the ready torrents only" is "$(ad_ids)" "[4]"
check "AD: opening it asks for its files again, and says when there are none" is "$(ad_code 'files?id=4005') $(adq 'files?id=4005' | jq_ 'd["error"]') $(ad_ids 1)" \
    "404 AllDebrid gives no files for this torrent right now: try again later [1, 1]"
check "AD: the files of one torrent" is "$(adq 'files?id=4001' | jq_ '(d["ok"], d["id"], [f["path"] for f in d["files"]])') $(ad_ids 3)" \
    "(True, '4001', ['Pack/readme.txt', 'Pack/Extras/art/cover.jpg']) []"
check "AD: a torrent that is gone says so" is "$(adq 'files?id=77' | jq_ 'd["error"]')" "AllDebrid no longer has this torrent"
check "AD: a bad id is refused" is "$(ad_code 'files?id=..%2F1') $(ad_code 'files?id=') $(ad_code 'files?id=12345678901234567890123') $(ad_code nothing)" "400 400 400 404"

ctl ad_many=120; ctl ad_files_down=1
n=$(ad_ids | jq_ 'len(d)')
check "AD: files that cannot be had now: the torrents are listed all the same" is "$(adq 'magnets?limit=200' | jq_ '(d["total"], sum("files" in t for t in d["data"]))')" "(126, 3)"
ctl ad_files_down=0
check "AD: ... with one try, and asked for again with the next list" is "$(adq 'magnets?limit=200' | jq_ '(d["total"], sum("files" in t for t in d["data"]))') $(ad_ids "$n")" "(126, 123) [50, 50, 50, 20]"
n=$(ad_ids | jq_ 'len(d)') calls=$(ad_calls magnet/status)
get 'ad/magnets?limit=200' > /dev/null
check "AD: files are asked for 50 at a time and only once" is "$(ad_ids "$n") $(($(ad_calls magnet/status) - calls))" "[] 1"
n=$(ad_calls v4)
check "AD: page 2 does not ask AllDebrid again" is "$(adq 'magnets?page=2&limit=50' | jq_ '(d["page"], d["total"], len(d["data"]), d["data"][0]["id"], "files" in d["data"][0])') $(adq 'magnets?page=3&limit=50' | jq_ 'len(d["data"])') $(adq 'magnets?page=4&limit=50' | jq_ 'len(d["data"])') $(($(ad_calls v4) - n))" \
    "(2, 126, 50, '9075', True) 26 0 0"
ctl ad_many=0
r=$(adq links)
check "AD: saved links, newest first; one without a name gets the last part of its address" python3 -I -c '
import json, sys
def fnv(s):
    h = 14695981039346656037
    for c in s.encode(): h = (h ^ c) * 1099511628211 % 2**64
    return "%016x" % h
d = json.loads(sys.argv[1]); a, b = "https://example.com/d/some%20file+1.rar?x=1#y", "https://1fichier.com/?ADSAVED1"
assert (d["ok"], d["page"], d["total"]) == (True, 1, 2), d
assert d["data"] == [{"id": fnv(a), "filename": "some file+1.rar", "bytes": 3 << 20, "added": 1764500000, "link": a, "host": "example"},
                     {"id": fnv(b), "filename": "older.zip", "bytes": 2 << 20, "added": 1763900000, "link": b, "host": "1fichier"}], d["data"]' "$r"

# Many calls at once: in line, 120 ms apart, and none waits for the answer of another.
ctl ad_slow=1
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'len(d["ad_times"])')
lists=(); for _ in 1 2 3 4 5 6 7 8; do get ad/links > /dev/null & lists+=($!); done; wait "${lists[@]}"
span=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ "round(max(d['ad_times'][$n:]) - min(d['ad_times'][$n:]), 2)")
check "AD: calls are 120 ms apart and do not wait for each other's answers (8 in $span s)" python3 -I -c "import sys; sys.exit(0 if 0.75 <= $span < 2 else 1)"

# A sign-out while a list is on its way: the late answer is dropped, and nothing of the old account is left.
adq magnets > "$work/late.json" & late=$!
sleep 0.5
post logout -d provider=alldebrid > /dev/null
wait $late
ctl ad_slow=0
check "AD: a list that was on its way when the account was signed out is not shown" is "$(jq_ 'd.get("error")' < "$work/late.json")" "not logged in to AllDebrid"
check "AD: lists are refused after sign-out" is "$(ad_code magnets) $(ad_code links) $(ad_code 'files?id=4001') $(ad_code 'magnets?page=2')" "401 401 401 401"
sign_in alldebrid ad
n=$(ad_calls magnet/status) f=$(ad_ids | jq_ 'len(d)')
adq 'magnets?page=2&limit=2' > /dev/null
check "AD: ... and nothing is left of them: the next account's are asked for" is "$(($(ad_calls magnet/status) - n)) $(ad_ids "$f")" "1 [4]"
ctl ad_user=bad
check "AD: a list with a refused key" is "$(ad_code magnets) $(acc alldebrid refused)" "401 True"
ctl ad_user=ok
check "AD: ... which is accepted again" wait_is False 5 acc alldebrid refused

# ---------- downloads ----------
ad_get() { # LINK NAME [more curl args]: queues that file of AllDebrid's, prints the job id
    local link=$1 name=$2; shift 2
    post download -d kind=ad --data-urlencode "url=https://alldebrid.com/f/$link" --data-urlencode "name=$name" --data-urlencode "folder=$work/dl/ad" "$@" | jq_ 'd.get("id", d.get("error"))'
}
unlocks() { curl -s "http://127.0.0.1:$mport/control/stats" | jq_ "d['ad_unlock'].get('https://alldebrid.com/f/$1', 0)"; }
conns_of() { grep -o "job $1: transfer .* conns=[0-9]*" "$work/app/log.txt" | grep -o '[0-9]*$' | tail -1; } # connections its last transfer may use
preparing="AllDebrid is preparing this file"
id=$(ad_get COVER cover.jpg --data-urlencode "subdir=Pack/Extras/art")
check "AD: a file of a torrent downloads" wait_job "$id" done 20
check "AD: ... every byte right" verify "$work/dl/ad/Pack/Extras/art/cover.jpg" $((3 * 1048576))
id=$(ad_get GAME "")
check "AD: a link without a name is named by AllDebrid" wait_job "$id" done 20
check "AD: ... every byte right too" verify "$work/dl/ad/game.pkg" $((16 * 1048576))
for i in "$(ad_get ESCAPE escape1.bin --data-urlencode "subdir=../..")" "$(ad_get ESCAPE "../../escape2.bin")" "$(ad_get ESCAPE escape3.bin --data-urlencode $'subdir=/../a\\..\\../\x01b/')" "$(ad_get OUTSIDE "")"; do wait_job "$i" done 20 || true; done
check "AD: a name with ../ stays inside the chosen folder" is "$(cd "$work" && find . -name '*escape[0-9]*' -o -name '*outside*' | LC_ALL=C sort | tr '\n' ' ')" \
    "./dl/ad/_.._escape2.bin ./dl/ad/_.._outside.bin ./dl/ad/a/_b/escape3.bin ./dl/ad/escape1.bin "

ctl ad_ttl=1
id=$(ad_get SLOW slow-ad.bin)
sleep 1.5
post jobs/pause -d id="$id" > /dev/null
wait_job "$id" paused 5 || true
before=$(job_field "$id" done) n=$(unlocks SLOW)
sleep 1
post jobs/resume -d id="$id" > /dev/null
check "AD: an expired direct link is asked for again" wait_job "$id" done 30
check "AD: ... and the download goes on where it was ($before bytes, $n and then $(unlocks SLOW) links)" test "$before" -gt 1000000 -a "$(unlocks SLOW)" -gt "$n"
check "AD: ... every byte right as well" verify "$work/dl/ad/slow-ad.bin" $((24 * 1048576))
ctl ad_ttl=600

# Links AllDebrid has to prepare first.
ctl ad_delay=6
id=$(ad_get COVER delayed.jpg)
check "AD: a link that is prepared first says so" wait_is "$preparing" 5 job_field "$id" note
check "AD: a link that is prepared first downloads in the end" wait_job "$id" done 20
check "AD: ... and then no longer says that it is prepared ($(job_field "$id" note))" test "$(job_field "$id" note)" != "$preparing"
ctl ad_hiccup=2; ctl ad_delay=2; n=$(unlocks COVER)
id=$(ad_get COVER hiccup.jpg)
wait_job "$id" done 20 || true
check "AD: an error of AllDebrid's own does not end the wait for it" is "$(job_field "$id" state) $(($(unlocks COVER) - n))" "done 1"
ctl ad_delay=9999
soon() { python3 -I -c 'import sys,time; sys.exit(0 if time.time() - float(sys.argv[1]) < 1.5 else 1)' "$1"; } # since then no more than 1.5 s
id=$(ad_get COVER cancelled.jpg)
wait_is "$preparing" 5 job_field "$id" note || true
t=$(python3 -I -c 'import time; print(time.time())')
post jobs/cancel -d id="$id" > /dev/null
for _ in $(seq 50); do case $(job_field "$id" state) in cancelled|None) break;; esac; sleep 0.1; done
check "AD: cancel ends the wait for it" soon "$t"
sleep 0.5; n=$(ad_calls link/delayed); sleep 1
check "AD: ... and AllDebrid is not asked any more" is "$(ad_calls link/delayed)" "$n"
id=$(ad_get COVER paused.jpg)
wait_is "$preparing" 5 job_field "$id" note || true
t=$(python3 -I -c 'import time; print(time.time())')
post jobs/pause -d id="$id" > /dev/null
wait_job "$id" paused 5 || true
check "AD: pause ends the wait for it" soon "$t"
post jobs/resume -d id="$id" > /dev/null
wait_is "$preparing" 5 job_field "$id" note || true
t=$(python3 -I -c 'import time; print(time.time())')
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
check "AD: stopping the service ends the wait for it" soon "$t"
ctl ad_delay=0
start_app
check "AD: ... and it goes on after the restart" verify_later "$work/dl/ad/paused.jpg" $((3 * 1048576)) 10
ctl ad_delay=-1
id=$(ad_get COVER notprepared.jpg)
check "AD: a link AllDebrid could not prepare says so" wait_is "AllDebrid could not prepare this file: try again" 5 job_field "$id" err
ctl ad_delay=0
check "AD: ... and is asked for again" wait_job "$id" done 10
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app AD_DELAYED_POLL_MS=121000 # the two minutes are over before it could ask
ctl ad_delay=1; n=$(unlocks COVER)
id=$(ad_get COVER toolong.jpg)
check "AD: two minutes are the most a download waits for it" wait_job "$id" failed 10
check "AD: ... then it says what to do" is "$(job_field "$id" err) $(($(unlocks COVER) - n))" "AllDebrid is still preparing this file. Try again in a minute. 1"
ctl ad_delay=0
again

# What AllDebrid says instead of a link: the text, and whether it is asked again.
refused() { # WHAT IT ANSWERS: the job's text and the number of tries
    local n id; n=$(unlocks README); ctl "ad_link=$1"
    id=$(ad_get README "$1.txt")
    wait_job "$id" failed 10 && echo "$(job_field "$id" err) ($(($(unlocks README) - n)))"
    ctl ad_link=none
}
check "AD: a link that is gone fails once, readably" is "$(refused LINK_DOWN)" "This file is no longer available on its host (1)"
check "AD: a video with several qualities says so and is not retried" is "$(refused streams)" "AllDebrid offers this video in several qualities. Choose one on alldebrid.com. (1)"
check "AD: without premium it says so, once" is "$(refused MUST_BE_PREMIUM)" "This needs a premium AllDebrid account (1)"
check "AD: a VPN says so, once" is "$(refused NO_SERVER)" "AllDebrid does not allow this connection (VPN or server) (1)"
ctl ad_link=LINK_HOST_UNAVAILABLE
id=$(ad_get README later.txt)
check "AD: a host that is away for a moment says so" wait_is "This file's host is not available right now: try again later" 5 job_field "$id" err
ctl ad_link=none
check "AD: ... and is tried again" wait_job "$id" done 10

ad_conns() { # CONNECTIONS CHOSEN IN SETTINGS: what a download then gets
    post settings -d "connections=$1" > /dev/null
    local id; id=$(ad_get GAME "cap$1.bin"); wait_job "$id" done 20 && conns_of "$id"
}
check "AD: never more than 8 connections, also when 32 are chosen" is "$(ad_conns 32) $(ad_conns 0)" "8 8"
check "AD: a setting below the cap is kept" is "$(ad_conns 4)" 4
post settings -d connections=0 > /dev/null
ctl ad_ttl=0; id=$(ad_get GAME unfinished.bin); sleep 1 # one that stays in the queue file, with a direct link that does not work
check "AD: no direct link or key in the queue file or the logs" bash -c "grep -q 'alldebrid.com/f/GAME' $work/app/queue.tsv && ! grep -qE 'adfile|ad-test-key' $work/app/queue.tsv $work/app/log.txt $work/app.log && ! curl -s $base/api/jobs | grep -q adfile"
ctl ad_ttl=600
post jobs/cancel -d id="$id" > /dev/null

check "AD: key, PIN and its secret not in the logs or the status" bash -c "! curl -s $base/api/status | grep -qE 'ad-test-key|ad-key-of|ad-check|ADPN' && ! grep -qE 'ad-test-key|ad-key-of|ad-check|ADPN' $work/app/log.txt $work/app.log"
post logout -d provider=alldebrid > /dev/null
check "AD: signing out removes the key" is "$(acc alldebrid logged_in) $(test -e "$adkey" && echo file)" "False "
fi

if [[ $DM_PART == search ]]; then
# ---------- live game search (Knaben, BTDigg, cache probes, search/add) ----------
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
mkdir -p "$work/app"
(
    umask 077
    echo test-key-0000 > "$work/app/torbox-key.txt"
    echo pm-test-token > "$work/app/premiumize-token.txt"
    echo rd-test-token > "$work/app/realdebrid-token.txt"
)
start_app
scalls() { curl -s "http://127.0.0.1:$mport/control/search"; }
sreset() { curl -s "http://127.0.0.1:$mport/control/search_reset" > /dev/null; }
export -f scalls sreset
sfield() { scalls | jq_ "[c for c in d['calls'] if c.get('src')=='$1']"; }
count_src() { scalls | jq_ "len([c for c in d['calls'] if c.get('src')=='$1'])"; }
ctl knaben_status=0 btdig_status=0 tb_post_status=0 pm_status=0 rd_status=0 pm_invalid=0 tb_reject_create=0 many_hits=0 pm_create_status=0

# --- Browse's catalogs: passed on whole up to 32 MiB, and a larger one is told apart from a failed download
catalog() { post "browse/$1" -X POST -o "$work/catalog" -w '%{http_code} %{size_download}'; } # catalog|gfs: the status and the size
check "browse: both catalogs are passed on as they are" bash -c "[[ '$(catalog catalog) $(head -c 5 "$work/catalog")' == '200 1000 igdb.' && '$(catalog gfs) $(head -c 4 "$work/catalog")' == '200 1000 gfs.' ]]"
ctl browse_bytes=$((32 << 20))
r=$(catalog catalog)
check "browse: a catalog of 32 MiB is passed on ($r)" test "$r" = "200 $((32 << 20))"
ctl browse_bytes=$(((32 << 20) + 1))
r="$(catalog catalog | cut -d' ' -f1) $(jq_ 'd["error"]' < "$work/catalog" 2>/dev/null || true)"
check "browse: a larger one is refused as too large ($r)" test "$r" = "413 Catalog too large"
ctl "browse_bytes=1000&browse_status=500"
r="$(catalog catalog | cut -d' ' -f1) $(jq_ 'd["error"]' < "$work/catalog" 2>/dev/null || true)"
check "browse: a failed download is not called too large ($r)" test "$r" = "502 Catalog unavailable"
ctl browse_status=0

# --- empty query browse (TorBox probe)
sreset
r=$(get "search?q=&platform=&provider=torbox&fresh=1")
check "search: empty query browses Knaben for PS5 (size 300), not BTDigg" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); calls=json.loads(sys.argv[2])[\"calls\"]
kn=[c for c in calls if c.get(\"src\")==\"knaben\"]; bt=[c for c in calls if c.get(\"src\")==\"btdig\"]
assert len(kn)==1 and kn[0][\"body\"][\"query\"]==\"PS5\" and kn[0][\"body\"][\"size\"]==300 and kn[0][\"body\"][\"from\"]==0
assert kn[0][\"body\"][\"categories\"]==[7000000,7015000] and kn[0][\"body\"][\"order_by\"]==\"seeders\" and kn[0][\"body\"][\"order_direction\"]==\"desc\"
assert bt==[] and r[\"cached_from_cache\"] is False and r[\"sources\"]=={\"knaben\":\"ok\",\"btdig\":\"skipped\"}' '$r' \"\$(scalls)\""
check "search: empty query returns normalised hits with hashes, sizes, source and magnet" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); h={x[\"hash\"][0]:x for x in r[\"hits\"]}
assert len(r[\"hits\"])==3 and h[\"a\"][\"title\"]==\"[PS5] Test Game One (PPSA00001) (ffpfsc)\"
assert h[\"a\"][\"source\"]==\"knaben\" and h[\"a\"][\"origin\"]==\"RuTracker.org\" and h[\"a\"][\"seeders\"]==12
assert h[\"a\"][\"details\"].startswith(\"https://rutracker.org/forum/viewtopic.php?t=1\") and h[\"a\"][\"magnet\"].startswith(\"magnet:?\")
assert h[\"b\"][\"size_bytes\"]==70*1048576 and h[\"b\"][\"date\"]==\"2026-06-01\"' '$r'"
check "search: TorBox probe sends one POST batch of hashes" bash -c "python3 -I -c 'import json,sys
c=json.loads(sys.argv[1])[\"calls\"]; tb=[x for x in c if x.get(\"src\")==\"tb_check_post\"]
assert len(tb)==1 and tb[0][\"hashes\"]==[\"a\"*40,\"c\"*40,\"b\"*40]
assert not any(x.get(\"src\")==\"tb_check_get\" for x in c)' \"\$(scalls)\""
check "search: TorBox probe marks cached hits from its object reply incl. files and size" bash -c "python3 -I -c 'import json,sys
h={x[\"hash\"][0]:x for x in json.loads(sys.argv[1])[\"hits\"]}
assert h[\"a\"][\"cached\"] is True and h[\"a\"][\"checked\"] is True
assert h[\"a\"][\"files\"]==[\"PPSA00001-app.ffpfsc\"] and h[\"a\"][\"size_bytes\"]==61*1048576
assert h[\"c\"][\"cached\"] is True and h[\"c\"][\"checked\"] is True
assert h[\"b\"][\"cached\"] is False and h[\"b\"][\"checked\"] is True
assert h[\"c\"][\"files\"]==[\"game.pkg\"] and h[\"c\"][\"size_bytes\"]==81*1048576' '$r'"

# --- empty query for PS4
sreset
r=$(get "search?q=&platform=ps4&provider=&fresh=1")
check "search: platform=ps4 empty query asks Knaben for PS4 PKG (size 300), no probe when no provider" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
kn=[x for x in c if x.get(\"src\")==\"knaben\"]
assert len(kn)==1 and kn[0][\"body\"][\"query\"]==\"PS4 PKG\" and kn[0][\"body\"][\"size\"]==300 and kn[0][\"body\"][\"from\"]==0
assert not any(x.get(\"src\",\"\").startswith(\"tb_check\") or x.get(\"src\",\"\").startswith(\"pm_check\") for x in c)
assert all(h[\"checked\"] is False and h[\"cached\"] is None for h in r[\"hits\"])' '$r' \"\$(scalls)\""

# --- typed query across Knaben and BTDigg with dedupe
sreset
r=$(get "search?q=mafia%20ps5&provider=torbox&fresh=1")
check "search: typed query asks Knaben size 100 and BTDigg for ffpfsc, ffpkg and plain q (because PS5 is named)" bash -c "python3 -I -c 'import json,sys
c=json.loads(sys.argv[1])[\"calls\"]
kn=[x for x in c if x.get(\"src\")==\"knaben\"]
assert len(kn)==1 and kn[0][\"body\"][\"query\"]==\"mafia ps5\" and kn[0][\"body\"][\"size\"]==100
bq=[x[\"q\"] for x in c if x.get(\"src\")==\"btdig\"]
assert sorted(set(bq))==[\"mafia ps5\",\"mafia ps5 ffpfsc\",\"mafia ps5 ffpkg\"]
assert all(x[\"p\"] in (0,1) for x in c if x.get(\"src\")==\"btdig\")' \"\$(scalls)\""
check "search: BTDigg HTML parsed: entity-decoded title, hash from href, derived magnet, size and age" bash -c "python3 -I -c 'import json,sys
h={x[\"hash\"][0]:x for x in json.loads(sys.argv[1])[\"hits\"]}
d=h[\"d\"]; assert d[\"source\"]==\"btdig\" and d[\"title\"]==\"PS4 & PS5 BT Only (ffpfsc)\"
assert d[\"size_bytes\"]==512*1048576 and d[\"age_text\"]==\"5 days\" and d[\"magnet\"].startswith(\"magnet:?xt=urn:btih:\"+\"d\"*40)
assert d[\"origin\"]==\"BTDigg\" and (d[\"date\"] is None or d[\"date\"]==\"\") and d[\"details\"].endswith(\"/btdig-only\")' '$r'"
check "search: duplicate hash keeps Knaben row (title, origin, seeders)" bash -c "python3 -I -c 'import json,sys
h=json.loads(sys.argv[1])[\"hits\"]; cs=[x for x in h if x[\"hash\"]==\"c\"*40]
assert len(cs)==1 and cs[0][\"source\"]==\"knaben\" and cs[0][\"origin\"]==\"1337x\" and cs[0][\"title\"].startswith(\"[PS5] Shared Title\") and cs[0][\"seeders\"]==5
assert len(h)==4' '$r'"
sreset
r=$(get "search?q=mafia&provider=&fresh=1")
check "search: typed query without PS5 does not ask BTDigg for plain q" bash -c "python3 -I -c 'import json,sys
c=json.loads(sys.argv[1])[\"calls\"]; bq=[x[\"q\"] for x in c if x.get(\"src\")==\"btdig\"]
assert sorted(set(bq))==[\"mafia ffpfsc\",\"mafia ffpkg\"], sorted(set(bq))' \"\$(scalls)\""

# --- disk cache: fresh=0 answers from disk without upstream calls
sreset
r=$(get "search?q=mafia%20ps5&provider=torbox&fresh=0")
check "search: fresh=0 second call answers from disk cache without upstream requests" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
assert r[\"cached_from_cache\"] is True and len(r[\"hits\"])==4
assert {x[\"hash\"][0]:x[\"cached\"] for x in r[\"hits\"]}[\"a\"] is True
assert c==[]' '$r' \"\$(scalls)\""
check "search: disk cache stores lists/, verdicts.json and last.json under search/" bash -c "test -f $work/app/search/last.json && test -f $work/app/search/verdicts.json && ls $work/app/search/lists/*.json > /dev/null"
sreset
r=$(get "search?q=mafia%20ps5&provider=torbox&fresh=1")
check "search: fresh=1 hits upstream again" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
assert r[\"cached_from_cache\"] is False
assert any(x.get(\"src\")==\"knaben\" for x in c) and any(x.get(\"src\")==\"btdig\" for x in c)' '$r' \"\$(scalls)\""

# --- Knaben pagination and result cap
ctl many_hits=1
sreset
r=$(get "search?q=&platform=&provider=&fresh=1")
check "search: empty query paginates Knaben and caps results at 1200 hits (1205 offered)" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); assert len(r[\"hits\"])==1200 and all(h[\"hash\"][:4]==\"0000\" for h in r[\"hits\"])' '$r'"
check "search: Knaben requests pages from 0, 300, 600 and 900 with size 300 for the PS5 catalogue" bash -c "python3 -I -c 'import json,sys
kn=[x[\"body\"] for x in json.loads(sys.argv[1])[\"calls\"] if x.get(\"src\")==\"knaben\"]
assert [(x[\"from\"],x[\"size\"]) for x in kn]==[(0,300),(300,300),(600,300),(900,300)]
assert all(x[\"query\"]==\"PS5\" for x in kn)' \"\$(scalls)\""
ctl tb_post_status=405
sreset
r=$(get "search?q=&platform=&provider=torbox&fresh=1")
ctl tb_post_status=0
check "search: TorBox POST rejected 405 falls back to GET hash chunks of at most 100 for every page result" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
assert any(x.get(\"src\")==\"tb_check_post\" for x in c)
gets=[x[\"hashes\"] for x in c if x.get(\"src\")==\"tb_check_get\"]
assert [len(g) for g in gets]==[100]*12, [len(g) for g in gets]
assert all(h==h.lower() and len(h)==40 for g in gets for h in g)
assert len(r[\"hits\"])==1200 and all(h[\"checked\"] for h in r[\"hits\"])' '$r' \"\$(scalls)\""
ctl many_hits=0

# --- Premiumize probe
ctl pm_invalid=1
sreset
r=$(get "search?q=invalid-pm-reply&provider=premiumize&fresh=1")
ctl pm_invalid=0
check "search: Premiumize misaligned reply leaves hits unchecked rather than guessing" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
assert any(x.get(\"src\")==\"pm_check\" for x in c)
assert r[\"hits\"] and all(h[\"checked\"] is False and h[\"cached\"] is None for h in r[\"hits\"])' '$r' \"\$(scalls)\""
sreset
r=$(get "search?q=mafia%20ps5&provider=premiumize&fresh=1")
check "search: Premiumize probe sends items[] form with lowercase hashes, no TorBox probe" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
pm=[x for x in c if x.get(\"src\")==\"pm_check\"]
assert len(pm)==1 and pm[0][\"items\"]==[\"a\"*40,\"c\"*40,\"b\"*40,\"d\"*40]
assert not any(x.get(\"src\",\"\").startswith(\"tb_check\") for x in c)' '$r' \"\$(scalls)\""
check "search: Premiumize parallel arrays parsed (cached flag, filename as files, filesize as size)" bash -c "python3 -I -c 'import json,sys
h={x[\"hash\"][0]:x for x in json.loads(sys.argv[1])[\"hits\"]}
assert h[\"a\"][\"cached\"] is True and h[\"a\"][\"checked\"] is True and h[\"a\"][\"files\"]==[\"PPSA00001-app.ffpfsc\"] and h[\"a\"][\"size_bytes\"]==61*1048576
assert h[\"c\"][\"cached\"] is False and h[\"c\"][\"checked\"] is True
assert h[\"d\"][\"cached\"] is True and h[\"d\"][\"files\"]==[\"game.pkg\"] and h[\"d\"][\"size_bytes\"]==512*1048576
assert h[\"b\"][\"cached\"] is False and h[\"b\"][\"checked\"] is True' '$r'"

# --- Real-Debrid never probes
sreset
r=$(get "search?q=rd-no-probe&provider=realdebrid&fresh=1")
check "search: Real-Debrid sends no cache probe; hits stay unchecked" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
assert not any(x.get(\"src\",\"\").startswith(\"tb_check\") or x.get(\"src\",\"\").startswith(\"pm_check\") for x in c)
assert r[\"hits\"] and all(h[\"checked\"] is False and h[\"cached\"] is None for h in r[\"hits\"])' '$r' \"\$(scalls)\""

# --- source failures
ctl knaben_status=503
sreset
r=$(get "search?q=btdig-only-q&provider=torbox&fresh=1")
check "search: one failing source keeps the other source's hits, failure reported per source" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); assert r[\"ok\"] is True
assert r[\"sources\"][\"knaben\"]!=\"ok\" and r[\"sources\"][\"btdig\"]==\"ok\"
assert r[\"hits\"] and all(h[\"source\"]==\"btdig\" for h in r[\"hits\"])' '$r'"
ctl btdig_status=503
r=$(curl -s -o "$work/searchfail.json" -w '%{http_code}' "$base/api/search?q=all-down-q&provider=torbox&fresh=1")
check "search: all sources failing with no cache answers 502 JSON error" bash -c "[[ $r == 502 ]] && python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d[\"ok\"] is False and d[\"error\"]' $work/searchfail.json"
ctl knaben_status=0 btdig_status=0

# --- search/add
sreset
r=$(post search/add --data-urlencode provider=torbox --data-urlencode hash=$(printf 'a%.0s' {1..40}) --data-urlencode name=PPSA00001-app.ffpfsc --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'a%.0s' {1..40}) --data-urlencode cached=true --data-urlencode action=add)
check "search/add: TorBox add creates torrent with multipart magnet and add_only_if_cached=true" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
cr=[x for x in c if x.get(\"src\")==\"tb_create\"]
assert r[\"ok\"] is True and r[\"added\"] is True and r[\"provider\"]==\"torbox\" and r[\"id\"]
assert len(cr)==1 and cr[0][\"form\"][\"magnet\"].endswith(\"a\"*40) and cr[0][\"form\"][\"add_only_if_cached\"]==\"true\"
assert cr[0][\"form\"][\"name\"]==\"PPSA00001-app.ffpfsc\" and cr[0][\"form\"][\"details\"]==\"false\"' '$r' \"\$(scalls)\""
r=$(post search/add --data-urlencode provider=torbox --data-urlencode hash=$(printf 'b%.0s' {1..40}) --data-urlencode name='Uncached Title' --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'b%.0s' {1..40}) --data-urlencode cached=false --data-urlencode action=add)
check "search/add: TorBox uncached add does not pass add_only_if_cached=true" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
cr=[x for x in c if x.get(\"src\")==\"tb_create\"]
assert r[\"ok\"] is True and r[\"added\"] is True
assert cr[-1][\"form\"][\"add_only_if_cached\"]==\"false\"' '$r' \"\$(scalls)\""
sreset
r=$(post search/add --data-urlencode provider=torbox --data-urlencode hash=$(printf 'c%.0s' {1..40}) --data-urlencode name='Shared Title' --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'c%.0s' {1..40}) --data-urlencode cached=true --data-urlencode action=download)
check "search/add: TorBox cached hit download queues the resolved file through existing download path" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
cr=[x for x in c if x.get(\"src\")==\"tb_create\"]
assert r[\"ok\"] is True and r[\"queued\"] is True and isinstance(r[\"job_id\"], int) and r[\"job_id\"]>=0
assert len(cr)==1 and cr[0][\"form\"][\"add_only_if_cached\"]==\"true\"' '$r' \"\$(scalls)\""
r=$(get jobs)
check "search/add: queued TorBox download is listed in jobs" bash -c "python3 -I -c 'import json,sys
j=json.loads(sys.argv[1])[\"jobs\"]; assert any(x.get(\"kind\")==\"torrents\" for x in j)' '$r'"

sreset
r=$(post search/add --data-urlencode provider=premiumize --data-urlencode hash=$(printf 'a%.0s' {1..40}) --data-urlencode name='Test Game' --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'a%.0s' {1..40}) --data-urlencode cached=true --data-urlencode action=add)
check "search/add: Premiumize add calls transfer/create with src=magnet form" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
cr=[x for x in c if x.get(\"kind\")==\"pm_create\"]
assert r[\"ok\"] is True and r[\"added\"] is True and r[\"provider\"]==\"premiumize\" and r[\"id\"].startswith(\"p\")
assert len(cr)==1 and cr[0][\"src\"].endswith(\"a\"*40)' '$r' \"\$(scalls)\""
r=$(post search/add --data-urlencode provider=premiumize --data-urlencode hash=$(printf 'a%.0s' {1..40}) --data-urlencode name='Test Game' --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'a%.0s' {1..40}) --data-urlencode cached=true --data-urlencode action=download)
check "search/add: Premiumize cached hit download resolves its transfer file and queues it" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); assert r[\"ok\"] is True and r[\"queued\"] is True and r[\"job_id\"]>=0' '$r'"

sreset
r=$(post search/add --data-urlencode provider=realdebrid --data-urlencode hash=$(printf 'b%.0s' {1..40}) --data-urlencode name='RD Game' --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'b%.0s' {1..40}) --data-urlencode action=add)
check "search/add: Real-Debrid adds magnet then selects files=all in two requests" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); c=json.loads(sys.argv[2])[\"calls\"]
add=[x for x in c if x.get(\"src\")==\"rd_add\"]; sel=[x for x in c if x.get(\"src\")==\"rd_select\"]
assert r[\"ok\"] is True and r[\"added\"] is True and r[\"provider\"]==\"realdebrid\" and r[\"id\"].startswith(\"rd\")
assert len(add)==1 and add[0][\"magnet\"].endswith(\"b\"*40)
assert len(sel)==1 and sel[0][\"id\"]==r[\"id\"] and sel[0][\"files\"]==\"all\"' '$r' \"\$(scalls)\""
r=$(get rd/torrents)
check "search/add: Real-Debrid item appears in RD library listing" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); assert any(x.get(\"id\",\"\").startswith(\"rd\") for x in r[\"data\"])' '$r'"

# --- what is downloaded keeps its folders and its names
added() { # provider hash name action: adds what the service already has, and prints the paths of the jobs in the folder of that name
    post search/add -d "provider=$1" -d "hash=$2" --data-urlencode "name=$3" -d cached=true -d "action=$4" > "$work/sadd.json"
    wait_jobs 20 || true
    get jobs | jq_ "sorted(j['path'].split('/dl-search/')[1] for j in d['jobs'] if '/dl-search/$3/' in j['path'])"
}
tree=$(printf 'f0%.0s' {1..20})
mkdir -p "$work/dl-search"; post settings --data-urlencode "folder=$work/dl-search" > /dev/null
check "search/add: a game from TorBox keeps its folders" is "$(added torbox "$tree" 'Tree Game' download)" \
    "['Tree Game/PPSA1-app/eboot.bin', 'Tree Game/PPSA1-app/sce_sys/param.json', 'Tree Game/extra/param.json']"
check "search/add: a game from Premiumize keeps its folders" is "$(added premiumize "$tree" 'Tree Two' download)" \
    "['Tree Two/PPSA1-app/eboot.bin', 'Tree Two/PPSA1-app/sce_sys/param.json']"
check "search/add: a single file from Premiumize keeps its own name" is "$(added premiumize "$(printf 'a%.0s' {1..40})" 'One Game' download)" "['One Game/game.pkg']"
added premiumize "$(printf 'f1%.0s' {1..20})" 'No Package' install > /dev/null
check "search/add: nothing to install says so instead of a success" is "$(jq_ "d['ok'], d['added'], '.pkg' in d['error']" < "$work/sadd.json")" "False True True"

# --- a cached result opens like an item of the library: it is added, and the answer holds it with all its files
sopen() { post search/add -d "provider=$1" -d "hash=$2" --data-urlencode "name=$3" -d cached=true -d action=open -o "$work/sopen.json" -w '%{http_code}'; }
opened() { jq_ "$1" < "$work/sopen.json"; }
jobs_now=$(get jobs | jq_ "len(d['jobs'])") installs_now=$(get streams | jq_ "len(d['streams'])")
c=$(sopen torbox "$tree" 'Open Game')
check "search/add: open gives TorBox's item with every file, its size and its id" is "$c $(opened "d['ok'], d['added'], str(d['data']['id']) == d['id'], [(f['id'], f['name'], f['size'] > 0) for f in d['data']['files']]")" \
    "200 True True True [(0, 'Tree Game/PPSA1-app/eboot.bin', True), (1, 'Tree Game/PPSA1-app/sce_sys/param.json', True), (2, 'Tree Game/extra/param.json', True)]"
c=$(sopen premiumize "$tree" 'Open Two')
check "search/add: open gives Premiumize's transfer, which leads to its folder" is "$c $(opened "d['ok'], d['added'], [(t['id'] == d['id'], t['status'], t['folder_id'] == d['id'] + 'd') for t in d['transfers']]")" \
    "200 True True [(True, 'finished', True)]"
ctl late=2
c=$(sopen torbox "$(printf 'c%.0s' {1..40})" 'Late Game')
check "search/add: open waits a moment for TorBox to list the files" is "$c $(opened "d['added'], [f['name'] for f in d['data']['files']]")" "200 True ['game.pkg']"
ctl late=50
c=$(sopen torbox "$(printf 'c%.0s' {1..40})" 'Later Game')
check "search/add: files that are not listed yet: it is added, and that is a success" is "$c $(opened "d['ok'], d['added'], 'data' in d")" "200 True True False"
c=$(sopen premiumize "$tree" 'Later Two')
check "search/add: the same for a transfer Premiumize still works on" is "$c $(opened "d['ok'], d['added'], 'transfers' in d")" "200 True True False"
ctl "late=0&list_down=50"
c=$(sopen torbox "$tree" 'Unlisted Game')
check "search/add: a list that fails after the adding does not make it a failure" is "$c $(opened "d['ok'], d['added'], 'data' in d")" "200 True True False"
ctl list_down=0
c=$(sopen realdebrid "$tree" 'RD Open')
check "search/add: Real-Debrid has nothing to open yet: it is only added" is "$c $(opened "d['ok'], d['added'], 'data' in d, 'transfers' in d")" "200 True True False False"
check "search/add: the log says how an opening went" bash -c "grep -q 'search: added to torbox, 3 files listed after' '$work/app.log' && grep -q 'search: added to torbox, not listed with its files after' '$work/app.log'"
check "search/add: opening queues and installs nothing" is "$(get jobs | jq_ "len(d['jobs'])") $(get streams | jq_ "len(d['streams'])")" "$jobs_now $installs_now"

# --- AllDebrid: no cache checks, and an added torrent downloads in the account
(umask 077; printf 'ad-test-key' > "$work/app/alldebrid-key.txt")
adsearch() { post search/add --data-urlencode provider=alldebrid --data-urlencode "name=AD Game" --data-urlencode "$1" --data-urlencode "action=$2" -o "$work/sadd.json" -w '%{http_code}'; }
adsaid() { jq_ "$1" < "$work/sadd.json"; }
sreset
r=$(get "search?q=&platform=&provider=alldebrid&fresh=1")
check "search: AllDebrid gets the results without a cache verdict" is "$(jq_ "d['ok'], len(d['hits']) > 0, any(h['checked'] or h['cached'] for h in d['hits'])" <<< "$r")" "True True False"
admag="magnet:?xt=urn:btih:$(printf 'd%.0s' {1..40})&dn=AD+Game"
c=$(adsearch "magnet=$admag" add)
check "search/add: AllDebrid takes the magnet" is "$c $(adsaid "d['ok'], d['provider'], d['added'], int(d['id']) > 0")" "200 True alldebrid True True"
check "search/add: AllDebrid gets the whole magnet, once" is "$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ "d['ad_uploads'] == ['$admag']")" "True"
check "search/add: the torrent is in AllDebrid's list at once" is "$(get "ad/magnets?page=1" | jq_ "str($(adsaid "d['id']")) in [str(x['id']) for x in d['data']]")" "True"
adsearch "magnet=magnet:?xt=urn:btih:$(printf 'c%.0s' {1..40})&dn=Game+%F0%9F%8E%AE" add > /dev/null
check "search/add: an emoji in a name stays one" is "$(get "ad/magnets?page=1" | jq_ "any('Game ' + chr(0x1F3AE) in str(x) for x in d['data'])")" "True"
c=$(adsearch "hash=$(printf 'e%.0s' {1..40})" download)
check "search/add: a download from AllDebrid is added and waits in the library" is "$c $(adsaid "d['ok'], d['added'], d.get('next')")" "200 True True library"
ctl ad_upload=MAGNET_TOO_MANY_ACTIVE
c=$(adsearch "magnet=$admag" add)
check "search/add: AllDebrid not taking a torrent is an error with the reason" is "$c $(adsaid "d['ok'], '30 torrents' in d['error']")" "502 False True"
ctl ad_upload=none; ctl ad_user=bad
c=$(adsearch "magnet=$admag" add)
check "search/add: a sign-in AllDebrid no longer accepts is 401" is "$c $(adsaid "d['ok'], bool(d['error'])")" "401 False True"
ctl ad_user=ok
rm -f "$work/app/alldebrid-key.txt"
c=$(adsearch "magnet=$admag" add)
check "search/add: signed out of AllDebrid is 401" is "$c $(adsaid "d['ok']")" "401 False"

# --- search/add error statuses
code=$(post search/add --data-urlencode provider=nope --data-urlencode hash=$(printf 'a%.0s' {1..40}) --data-urlencode action=add -o "$work/sadd.json" -w '%{http_code}')
check "search/add: unknown provider is 400 JSON error" bash -c "[[ $code == 400 ]] && python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d[\"ok\"] is False and d[\"error\"]' $work/sadd.json"
code=$(post search/add --data-urlencode provider=torbox --data-urlencode hash=$(printf 'a%.0s' {1..40}) --data-urlencode action=bogus -o "$work/sadd.json" -w '%{http_code}')
check "search/add: invalid action is 400 JSON error" bash -c "[[ $code == 400 ]] && python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d[\"ok\"] is False and d[\"error\"]' $work/sadd.json"
code=$(post search/add --data-urlencode provider=torbox --data-urlencode action=add -o "$work/sadd.json" -w '%{http_code}')
check "search/add: neither magnet nor hash is 400 JSON error" bash -c "[[ $code == 400 ]] && python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d[\"ok\"] is False and d[\"error\"]' $work/sadd.json"
mv "$work/app/premiumize-token.txt" "$work/app/premiumize-token.txt.bak"
code=$(post search/add --data-urlencode provider=premiumize --data-urlencode hash=$(printf 'a%.0s' {1..40}) --data-urlencode action=add -o "$work/sadd.json" -w '%{http_code}')
mv "$work/app/premiumize-token.txt.bak" "$work/app/premiumize-token.txt"
check "search/add: signed-out provider is 401 JSON error" bash -c "[[ $code == 401 ]] && python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d[\"ok\"] is False and d[\"error\"]' $work/sadd.json"
ctl tb_reject_create=1
code=$(post search/add --data-urlencode provider=torbox --data-urlencode hash=$(printf 'b%.0s' {1..40}) --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'b%.0s' {1..40}) --data-urlencode cached=true --data-urlencode action=download -o "$work/sadd.json" -w '%{http_code}')
ctl tb_reject_create=0
check "search/add: TorBox refusing creation (e.g. not cached) is 502 JSON error with its detail" bash -c "[[ $code == 502 ]] && python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d[\"ok\"] is False and \"Not cached\" in d[\"error\"]' $work/sadd.json"
ctl pm_create_status=429
code=$(post search/add --data-urlencode provider=premiumize --data-urlencode hash=$(printf 'a%.0s' {1..40}) --data-urlencode magnet=magnet:?xt=urn:btih:$(printf 'a%.0s' {1..40}) --data-urlencode action=add -o "$work/sadd.json" -w '%{http_code}')
ctl pm_create_status=0
check "search/add: Premiumize transfer/create failure is 502 JSON error" bash -c "[[ $code == 502 ]] && python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d[\"ok\"] is False and d[\"error\"]' $work/sadd.json"

# --- after a restart the saved list and verdicts.json load (no spin on the last verdict member) and cached hits keep their verdict
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
r=$(curl -s --max-time 10 "$base/api/search?q=mafia%20ps5&provider=torbox&fresh=0")
check "search: saved results and verdicts load after a restart without hanging" bash -c "python3 -I -c 'import json,sys
r=json.loads(sys.argv[1]); h={x[\"hash\"][0]:x for x in r[\"hits\"]}
assert r[\"cached_from_cache\"] is True and len(r[\"hits\"])==4
assert h[\"a\"][\"checked\"] is True and h[\"a\"][\"cached\"] is True and h[\"b\"][\"checked\"] is True and h[\"b\"][\"cached\"] is False' '$r'"
fi

post quit -X POST > /dev/null
sleep 1
echo "$fails failure(s); work dir $work"
[[ $fails == 0 ]] && rm -rf "$work"
exit $((fails > 0))
