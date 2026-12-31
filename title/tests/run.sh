#!/usr/bin/env bash
# Host tests for the title's GPU-free core (title/examples/debridmanager/core), built with the Mac's clang++.
#
#   bash title/tests/run.sh                    every test
#   bash title/tests/run.sh test_daemon ...    only these (while working on one part)
#
# The HTTP and worker tests talk to fake_daemon.py on 127.0.0.1, so this needs local port binding: run it
# outside the command sandbox. Builds go to title/build/host-tests/.
#
# Copyright (C) 2026 JohninNL
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
title=$(dirname "$here")
repo=$(dirname "$title")
core="$title/examples/debridmanager/core"
out="$title/build/host-tests"
cxx=${CXX:-/usr/bin/clang++}
[[ -x $cxx ]] || cxx=$(command -v clang++)
mkdir -p "$out"

flags=(-std=c++20 -Wall -Wextra -Wno-unused-parameter -g -O1 -I"$core" -I"$here" -DDM_APP_H="\"$repo/src/app.h\"")
case "$(uname -s)" in Linux) flags+=(-pthread) ;; esac

pids=()
cleanup() { for p in "${pids[@]:-}"; do [[ -n $p ]] && kill "$p" 2>/dev/null || true; done; }
trap cleanup EXIT

# Fake services: the right one, an older one, another program, and one that accepts and never answers
# Not in $(...): the pid must reach this shell's pids, or the EXIT trap kills nothing
start_fake() { # variable, name, args...
    local var=$1 name=$2; shift 2
    python3 -I "$here/fake_daemon.py" "$@" >"$out/$name.port" 2>"$out/$name.err" &
    pids+=($!)
    for _ in $(seq 1 100); do
        grep -q '^PORT ' "$out/$name.port" 2>/dev/null && break
        sleep 0.05
    done
    export "$var=$(grep '^PORT ' "$out/$name.port" | cut -d' ' -f2)"
}
# The right one reports the version this build has (src/app.h's APP_VERSION), so that a version bump needs no edit here
start_fake FAKE_DAEMON_PORT dm --version "$(sed -n 's/^#define APP_VERSION "\(.*\)"/\1/p' "$repo/src/app.h")"
start_fake FAKE_OLD_PORT old --version 1.9.0
start_fake FAKE_FOREIGN_PORT foreign --app "Some Other Server"
start_fake FAKE_SILENT_PORT silent --app silent
for v in FAKE_DAEMON_PORT FAKE_OLD_PORT FAKE_FOREIGN_PORT FAKE_SILENT_PORT; do
    [[ -n ${!v} ]] || { echo "run.sh: fake_daemon.py did not start ($v)" >&2; exit 2; }
done

# debrid-manager: the shell's pure logic joins the list: model, data sources, PNG reader, mark geometry,
# and (Task 6) the provider library model and hub, (Task 7) the downloads model, speed history and toasts
core_sources=("$core"/json.cpp "$core"/http.cpp "$core"/daemon.cpp "$core"/client.cpp "$core"/worker.cpp
    "$core"/shell_model.cpp "$core"/rail.cpp "$core"/source.cpp "$core"/pngdecode.cpp "$core"/mark_geometry.cpp
    "$core"/library.cpp "$core"/library_hub.cpp
    "$core"/downloads.cpp "$core"/speed_history.cpp "$core"/transitions.cpp "$core"/downloads_monitor.cpp)
# debrid-manager: Task 8: settings and accounts (QR code, sign-in, settings, folder browser, preferences, burst, notes).
# The QR library is C: its own object.
"${CC:-/usr/bin/clang}" -O1 -w -c "$title/third_party/qrcodegen/qrcodegen.c" -o "$out/qrcodegen.o"
core_sources+=("$core"/qr.cpp "$out/qrcodegen.o" "$core"/accounts.cpp "$core"/signin.cpp "$core"/download_settings.cpp
    "$core"/folder_browser.cpp "$core"/preferences.cpp "$core"/amber_burst.cpp "$core"/text_doc.cpp)
# debrid-manager: Task 9: the title's own update
core_sources+=("$core"/title_update.cpp)
# debrid-manager: Task 10b: the Install section's model, the requests it sends, and its picture cache
core_sources+=("$core"/installs.cpp "$core"/image_cache.cpp)
# debrid-manager: smart space: what the service says about the room and the offer of another drive
core_sources+=("$core"/space_offer.cpp)
# debrid-manager: live search: hits, reply parsing, quick filters, order
core_sources+=("$core"/search.cpp)
# shelf6: the title's languages (English, Czech)
core_sources+=("$core"/i18n.cpp)
mkdir -p "$out/tmp"
export DM_FIXTURES="$here/fixtures" DM_ART="$title/art" DM_TMP="$out/tmp" DM_REPO="$repo"
status=0
names=()
for t in "$here"/test_*.cpp; do
    name=$(basename "$t" .cpp)
    if [[ $# -gt 0 ]]; then
        wanted=0
        for w in "$@"; do [[ $w == "$name" || $w == "$name.cpp" ]] && wanted=1; done
        [[ $wanted == 1 ]] || continue
    fi
    names+=("$name")
done
# The core is compiled once, for every test, and the tests beside it: as many at a time as there are processors. Nothing is
# reused from an earlier run.
objects=() sources=()
rm -rf "$out/obj"
mkdir -p "$out/obj"
for s in "${core_sources[@]}"; do
    case $s in
    *.cpp) sources+=("$s"); objects+=("$out/obj/$(basename "$s" .cpp).o") ;;
    *) objects+=("$s") ;;
    esac
done
for name in ${names[@]+"${names[@]}"}; do sources+=("$here/$name.cpp"); done
jobs=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
printf '%s\0' "${sources[@]}" | xargs -0 -n 1 -P "$jobs" bash -c \
    'src=${@: -1}; set -- "${@:1:$#-1}"; out=$1; shift; "$@" -c "$src" -o "$out/$(basename "$src" .cpp).o" || exit 255' \
    compile "$out/obj" "$cxx" "${flags[@]}"
# One after another: they share the fake services
for name in ${names[@]+"${names[@]}"}; do
    echo "== $name"
    "$cxx" "${flags[@]}" "$out/obj/$name.o" "${objects[@]}" -o "$out/$name"
    "$out/$name" || status=1
done
[[ $status -eq 0 ]] && echo "all host tests passed" || echo "HOST TESTS FAILED"
exit $status
