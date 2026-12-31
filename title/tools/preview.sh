#!/usr/bin/env bash
# Debrid Manager title - render a screen of it to a PNG on this Mac, without a console.
#
#   title/tools/preview.sh <scene> [--out file.png] [--frames N] [--input down,down,cross] [--daemon]
#   title/tools/preview.sh --list
#
# Builds the title's program for macOS (Apple Silicon) in title/build/preview/, with the same kit sources
# and the same VkRenderer, on MoltenVK (Homebrew's vulkan-loader and molten-vk), then runs it offscreen:
# the base framework's host reference path, with no window, pad or sound. The picture is frame N (default
# 120) of a run that steps time a fixed 1/60 s a frame, so it is the same every time: rendered at the
# console's 3840x2160 and halved, as the console's own screenshots are, to a 1920x1080 RGBA PNG.
#
#   <scene>      a name registered in examples/debridmanager/preview/scenes.cpp (--list prints them)
#   --out        where the PNG goes [title/build/preview/<scene>.png]
#   --frames     the frame to write [120, or long enough for --input, or the scene's own DM_SCENE_AT frame]
#   --input      pad presses, one every 6 frames from frame 150: up down left right cross circle triangle
#                square l1 r1 l2 r2 options, and waitN (N slots with no press) [the scene's own script from scenes.cpp]
#   --daemon     start tests/fake_daemon.py on 127.0.0.1 and pass its port to the scene
#                (DM_PREVIEW_DAEMON); scenes that read fixtures from tests/fixtures/ need no daemon
#
# The preview needs the title's assets (fonts, shaders): run title/tools/build-mac.sh once first. MoltenVK
# needs the GPU, so run it outside the command sandbox. Overridable from the environment:
#   VULKAN_PREFIX [/opt/homebrew/opt/vulkan-loader]   MOLTENVK_ICD [/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json]
#
# Copyright (C) 2026 JohninNL
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

title=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
repo=$(dirname "$title")
stack=$(cd -- "${PS5_STACK_DIR:-$repo/..}" && pwd)
build="$title/build/preview"
fail() { echo "preview.sh: $*" >&2; exit 2; }

scene="" out="" frames="" input="" daemon=false list=false
while (( $# )); do
    case "$1" in
        --out) out=${2:?--out needs a file}; shift 2 ;;
        --frames) frames=${2:?--frames needs a number}; shift 2 ;;
        --input) input=${2:?--input needs a list}; shift 2 ;;
        --daemon) daemon=true; shift ;;
        --list) list=true; shift ;;
        -h|--help) sed -n '2,22p' "${BASH_SOURCE[0]}"; exit 0 ;;
        -*) fail "unknown option $1" ;;
        *) [[ -z $scene ]] || fail "one scene at a time"; scene=$1; shift ;;
    esac
done
if $list; then
    sed -n 's/^[[:space:]]*DM_SCENE\(_AT\)\{0,1\}("\([^"]*\)", "\([^"]*\)".*/\2  \3/p' "$title/examples/debridmanager/preview/scenes.cpp"
    exit 0
fi
# a scene brings its own pad script (the third DM_SCENE argument) unless --input says otherwise
if [[ -z $input ]]; then
    input=$(sed -n 's/^[[:space:]]*DM_SCENE\(_AT\)\{0,1\}("'"$scene"'", "[^"]*", "\([^"]*\)".*/\2/p' "$title/examples/debridmanager/preview/scenes.cpp" | head -n 1)
fi
# a scene that must land mid-motion names its own frame (DM_SCENE_AT: the fourth argument), unless --frames says otherwise
# (debrid-manager: Polish P2: transition-section-mid, transition-panel-mid)
if [[ -z $frames ]]; then
    frames=$(sed -n 's/^[[:space:]]*DM_SCENE_AT("'"$scene"'", "[^"]*", "[^"]*", \([0-9][0-9]*\),.*/\1/p' "$title/examples/debridmanager/preview/scenes.cpp" | head -n 1)
fi
[[ -n $scene ]] || fail "usage: preview.sh <scene> [--out file.png] [--frames N] [--input list] [--daemon] (--list shows the scenes)"
if [[ -z $frames ]]; then
    frames=120
    if [[ -n $input ]]; then   # leave the pad time to press everything, then 40 frames for the springs to settle
        # (a wait20 word is twenty idle slots)
        presses=$(awk -F, '{ n = 0; for (i = 1; i <= NF; i++) { w = $i; gsub(/ /, "", w); if (w ~ /^wait[0-9]+$/) n += substr(w, 5) + 0; else if (w != "") n++ } print n }' <<<"$input")
        frames=$((150 + 6 * presses + 40))
    fi
fi
[[ $frames =~ ^[0-9]+$ && $frames -gt 0 ]] || fail "--frames wants a positive number"
[[ -n $out ]] || out="$build/$scene.png"
mkdir -p "$(dirname "$out")"
out=$(cd -- "$(dirname "$out")" && pwd)/$(basename "$out")

vulkan="${VULKAN_PREFIX:-/opt/homebrew/opt/vulkan-loader}"
icd="${MOLTENVK_ICD:-/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json}"
[[ -e $vulkan/lib/libvulkan.dylib ]] || fail "the Vulkan loader is missing: $vulkan/lib/libvulkan.dylib (brew install vulkan-loader)"
[[ -f $icd ]] || fail "the MoltenVK ICD is missing: $icd (brew install molten-vk)"
command -v cmake > /dev/null || fail "cmake is not on PATH"
command -v ninja > /dev/null || fail "ninja is not on PATH"

# The title's assets and shaders come from the console build's dist folder
assets="$title/dist/PPSA98476/assets"
[[ -d $assets/hui/fonts ]] || fail "no title assets at $assets: run title/tools/build-mac.sh first"

# Build the preview program. The kit is exported by ps5/ui/setup-kit.sh as for the console build.
export PS5_STACK_DIR="$stack"
export TMPDIR="$title/build/tmp"
mkdir -p "$TMPDIR" "$build"
if [[ ! -f $build/build.ninja ]]; then
    cmake -S "$title/ps5" -B "$build" -G Ninja -DPS5_HOST_REFERENCE=ON -DDM_PREVIEW=ON \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ \
        -DCMAKE_OSX_ARCHITECTURES=arm64 -DPS5_HOST_APP_ROOT="$build/app" > "$build/configure.log" 2>&1 \
        || { cat "$build/configure.log" >&2; rm -f "$build/build.ninja"; fail "cmake could not configure the preview"; }
fi
ninja -C "$build" ps5-samples-host > "$build/build.log" 2>&1 \
    || { grep -A 8 'error:' "$build/build.log" >&2 || tail -n 20 "$build/build.log" >&2; fail "the preview program did not build ($build/build.log)"; }
[[ -x $build/ps5-samples-host ]] || fail "the preview program did not build"

# The run's folder: the title's assets and shaders, and the test run the program reads and deletes
app="$build/app"
mkdir -p "$app"
ln -sfn "$assets" "$app/assets"
ln -sfn "$title/dist/PPSA98476/shaders" "$app/shaders"
# Settings > About reads the notices from the title's folder (debrid-manager: Task 8)
if [[ -d $title/dist/PPSA98476/licenses ]]; then ln -sfn "$title/dist/PPSA98476/licenses" "$app/licenses"; fi
# The title's preferences file of a preview run lives here (debrid-manager: Task 8); a run starts with none
rm -rf "$app/title-data"
rm -f "$out"
printf 'frames %s\nscreenshot\nsamples debridmanager\n' "$frames" > "$app/test-run.txt"

daemon_pid=""
cleanup() { [[ -n $daemon_pid ]] && kill "$daemon_pid" 2> /dev/null || true; }
trap cleanup EXIT
if $daemon; then
    python3 -I "$title/tests/fake_daemon.py" > "$build/daemon.out" 2> "$build/daemon.err" &
    daemon_pid=$!
    for _ in $(seq 1 100); do
        grep -q '^PORT ' "$build/daemon.out" 2> /dev/null && break
        sleep 0.05
    done
    port=$(grep '^PORT ' "$build/daemon.out" | cut -d' ' -f2 || true)
    [[ -n $port ]] || fail "tests/fake_daemon.py did not start (see $build/daemon.err)"
    export DM_PREVIEW_DAEMON=$port
fi

export DM_PREVIEW_SCENE="$scene" DM_PREVIEW_INPUT="$input" DM_PREVIEW_OUT="$out"
export DM_PREVIEW_FIXTURES="$title/tests/fixtures"
export VK_ICD_FILENAMES="$icd" VK_DRIVER_FILES="$icd"
export DYLD_FALLBACK_LIBRARY_PATH="$vulkan/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
status=0
"$build/ps5-samples-host" > "$build/run.log" 2>&1 || status=$?
grep -E "sample debridmanager|samples:|Fatal|FAILED|rror|no scene|DM_PREVIEW" "$build/run.log" | tail -n 8 || true
if [[ $status -ne 0 || ! -s $out ]]; then
    echo "preview.sh: the run failed (status $status); the log is $build/run.log" >&2
    tail -n 20 "$build/run.log" >&2
    exit 1
fi
echo "preview.sh: $out"
