#!/usr/bin/env bash
# Builds Debrid Manager for PS5.
#
#   ./build.sh host      Linux build for testing on the PC        -> build/host/debrid-manager
#   ./build.sh payload   PS5 payload for elfldr (port 9021)       -> build/debrid-manager.elf
#                        and its installer helper                 -> build/pkg-installer.elf
#   ./build.sh package   payload + README in a zip               -> build/debrid-manager-<version>.zip
#   ./build.sh title     the release: the payload, then the title that carries it (macOS)
#                                                                 -> build/PPSA83626.zip + .sha256
#   ./build.sh all       host, payload and package, and the title where its inputs exist (macOS)
#
# Toolchains are used where they are (read-only, not copied into this repo):
#   PS5_PAYLOAD_SDK  payload SDK with curl/OpenSSL  (default ../deps/ps5-sdk-full, else the cached SDK below)
#   PS5_DEPS         the deps folder                (default ../deps)
#   PS5_HOMEBREW     libcurl/OpenSSL for the payload (default $PS5_PAYLOAD_SDK/target/user/homebrew)
#   CA_BUNDLE        CA certificates to embed       (default /etc/ssl/certs/ca-certificates.crt, else /etc/ssl/cert.pem)
#   HOST_CURL        libcurl prefix for the host build (default: linuxbrew's or Homebrew's, else the system's)
#   HOST_ARCHIVE     libarchive prefix for the host build (same defaults)
#   HOST_OPENSSL     OpenSSL prefix for the host build (same defaults)
#   PREMIUMIZE_CLIENT_ID   this app's Premiumize OAuth client ID for its sign-in (else PREMIUMIZE_CLIENT_ID in
#                    .env or ../PS5VR/.env). Only the client ID is used: Premiumize's device code sign-in sends no
#                    client secret, so the secret is never read, compiled in or printed. The ID is compiled into
#                    debrid-manager.elf only (never into the title's own code or the repository). A release
#                    (./build.sh title) stops when it is missing; developer builds only warn.
#   DEBRID_ENV_FILE  the one file to read the client ID from instead of .env and ../PS5VR/.env (empty: none; the tests
#                    use this to build without an ID)
#   PS5_STACK_DIR, PS5_VULKAN_DIR and the other settings of title/tools/build-mac.sh apply to ./build.sh title
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
deps=${PS5_DEPS:-$(cd -- "$here/.." && pwd)/deps}
sdk=${PS5_PAYLOAD_SDK:-$deps/ps5-sdk-full}
# The SDK that is cached on the Mac (curl, OpenSSL, libarchive): the default when none is named and ../deps has none
cached_sdk=$HOME/Library/Caches/ps5vr-temporal-upscale/ffmpeg-n9.1/ps5-payload-sdk
if [[ -z ${PS5_PAYLOAD_SDK:-} && ! -d $sdk && -x $cached_sdk/bin/prospero-clang ]]; then sdk=$cached_sdk; fi
if [[ -n ${CA_BUNDLE:-} ]]; then
    ca=$CA_BUNDLE
elif [[ -f /etc/ssl/certs/ca-certificates.crt ]]; then
    ca=/etc/ssl/certs/ca-certificates.crt
else
    ca=/etc/ssl/cert.pem
fi
out=$here/build
version=$(sed -n 's/^#define APP_VERSION "\(.*\)"/\1/p' "$here/src/app.h")

# Premiumize's sign-in needs this app's OAuth client ID (not the client secret, which its device code flow does not take
# and which is therefore never read here): PREMIUMIZE_CLIENT_ID in the environment, or else the project .env or
# ../PS5VR/.env. It is a build setting, not part of the repository. Without it Premiumize cannot be signed in to (the
# other services are not affected).
pm_id=${PREMIUMIZE_CLIENT_ID:-${DEBRID_PM_CLIENT_ID:-}}
env_files=("$here/.env" "$here/../PS5VR/.env")
if [[ -n ${DEBRID_ENV_FILE+set} ]]; then
    env_files=()
    [[ -z $DEBRID_ENV_FILE ]] || env_files=("$DEBRID_ENV_FILE")
fi
if [[ -z $pm_id ]]; then
    for pm_env in ${env_files[@]+"${env_files[@]}"}; do
        [[ -f $pm_env ]] || continue
        # Parse one public setting as data. Never source .env or load its client secret into the build environment.
        pm_id=$(python3 -I - "$pm_env" <<'PYCONFIG'
from pathlib import Path
import re, shlex, sys
with Path(sys.argv[1]).open(encoding="utf-8-sig") as config:
    for line in config:
        match = re.match(r"^\s*(?:export\s+)?PREMIUMIZE_CLIENT_ID\s*=\s*(.*)$", line)
        if not match:
            continue
        values = shlex.split(match.group(1), comments=True, posix=True)
        if not values:
            break
        if len(values) != 1 or not re.fullmatch(r"[A-Za-z0-9_-]+", values[0]):
            raise SystemExit("invalid Premiumize client ID in build configuration")
        print(values[0])
        break
PYCONFIG
)
        [[ -z $pm_id ]] || break
    done
fi
# The ID goes into a C string literal: letters, digits, "_" and "-" only, whichever way it was given
[[ -z $pm_id || $pm_id =~ ^[A-Za-z0-9_-]+$ ]] || { echo "build.sh: invalid Premiumize client ID in build configuration" >&2; exit 2; }
pm_define=(-DPM_CLIENT_ID="\"$pm_id\"")
# A release carries the ID: one line and nothing built when it is missing. Developer builds only warn.
require_pm_id() {
    [[ -n $pm_id ]] || { echo "build.sh: a release needs the Premiumize client ID (PREMIUMIZE_CLIENT_ID in the environment, .env or ../PS5VR/.env)" >&2; exit 2; }
}
if [[ -z $pm_id && ${1:-all} != title ]]; then
    echo "warning: no Premiumize client ID (PREMIUMIZE_CLIENT_ID, .env or ../PS5VR/.env): Premiumize cannot be signed in to" >&2
fi
srcs=("$here"/src/*.c) # and src/rar.cpp, built with the C++ compiler
warn=(-Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -Wno-format-truncation -Wno-unknown-warning-option)
# Links a payload with build/crt/crt1.o in the place of the SDK's own (tools/build_crt.sh). Only the SDK's wrapper reads the
# option, clang itself does not, hence the two around it.
own_crt=(--start-no-unused-arguments -nostartfiles --end-no-unused-arguments)

gen_assets() {
    mkdir -p "$out/gen"
    python3 -I "$here/tools/embed.py" "$ca" "$out/gen/assets.c"
}

build_host() {
    gen_assets
    local curl=${HOST_CURL:-}
    if [[ -z $curl ]]; then
        for candidate in /home/linuxbrew/.linuxbrew/opt/curl /opt/homebrew/opt/curl /usr/local/opt/curl; do
            if [[ -d $candidate ]]; then curl=$candidate; break; fi
        done
    fi
    local cflags=() ldflags=(-lcurl -lpthread)
    if [[ -n $curl && -d $curl ]]; then
        cflags+=(-I"$curl/include")
        ldflags=(-L"$curl/lib" -Wl,-rpath,"$curl/lib" -lcurl -lpthread)
    fi
    local la=${HOST_ARCHIVE:-}
    for candidate in /home/linuxbrew/.linuxbrew/opt/libarchive /opt/homebrew/opt/libarchive /usr/local/opt/libarchive; do
        [[ -n $la || ! -d $candidate ]] || la=$candidate
    done
    if [[ -n $la ]]; then
        cflags+=(-I"$la/include")
        ldflags+=(-L"$la/lib" -Wl,-rpath,"$la/lib")
    fi
    local ssl=${HOST_OPENSSL:-}
    for candidate in /home/linuxbrew/.linuxbrew/opt/openssl@3 /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3; do
        [[ -n $ssl || ! -d $candidate ]] || ssl=$candidate
    done
    if [[ -n $ssl ]]; then
        cflags+=(-I"$ssl/include")
        ldflags+=(-L"$ssl/lib" -Wl,-rpath,"$ssl/lib")
    fi
    mkdir -p "$out/host"
    # RAR support: src/rar.cpp and third_party/unrar are C++
    bash "$here/tools/build_unrar.sh" "$out/unrar-host" c++ ar
    c++ -O2 -g -std=c++17 -Wall -Wextra -c "$here/src/rar.cpp" -o "$out/host/rar.o"
    local objs=() src obj
    for src in "${srcs[@]}" "$out/gen/assets.c"; do
        obj=$out/host/$(basename "$src" .c).o
        cc -O2 -g "${warn[@]}" "${pm_define[@]}" -I"$here/src" "${cflags[@]}" -c "$src" -o "$obj"
        objs+=("$obj")
    done
    c++ "${objs[@]}" "$out/host/rar.o" "$out/unrar-host/libunrar.a" "${ldflags[@]}" -larchive -lsqlite3 -lcrypto -lz -o "$out/host/debrid-manager"
    # The installer helper (GPL, installer/), with a stand-in for the console's install library: tests/test_pkg_installer.py
    cc -O2 -g "${warn[@]}" -DDM_INSTALLER_FAKE "$here/installer/main.c" "$here/installer/console.c" -o "$out/host/pkg-installer"
    echo "host: $out/host/debrid-manager"
}

build_payload() {
    gen_assets
    local hb=${PS5_HOMEBREW:-$sdk/target/user/homebrew}
    [[ -x $sdk/bin/prospero-clang && -x $sdk/bin/prospero-clang++ ]] || { echo "PS5 payload SDK compiler not found: $sdk/bin" >&2; return 1; }
    rm -f "$out/debrid-manager.elf"
    local ppath=$PATH # macOS: the SDK's clang wrapper needs Homebrew's LLVM 18 on PATH
    for llvm in /opt/homebrew/opt/llvm@18/bin /usr/local/opt/llvm@18/bin; do
        if [[ -d $llvm ]]; then ppath="$llvm:$ppath"; break; fi
    done
    # RAR support is C++ (src/rar.cpp, third_party/unrar); zip is the SDK's prebuilt libarchive.
    local llvm_ar
    llvm_ar=$(PATH=$ppath command -v llvm-ar)
    # The console's CPU is fixed (AMD Zen 2: AES, AVX2), and the SDK has no runtime CPU detection to link.
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk bash "$here/tools/build_unrar.sh" "$out/unrar-ps5" "$sdk/bin/prospero-clang++" "$llvm_ar" \
        '-D__builtin_cpu_supports(x)=1' -march=znver2
    # The startup code, with the firmware the SDK's own does not know
    PATH=$ppath bash "$here/tools/build_crt.sh" "$out/crt"
    mkdir -p "$out/obj-ps5"
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang++" -O2 -std=c++17 -Wall -Wextra -c "$here/src/rar.cpp" \
        -o "$out/obj-ps5/rar.o"
    local objs=() src obj
    for src in "${srcs[@]}" "$out/gen/assets.c"; do
        obj=$out/obj-ps5/$(basename "$src" .c).o
        PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang" -O2 "${warn[@]}" "${pm_define[@]}" -DCURL_STATICLIB \
            -I"$here/src" -I"$hb/include" -c "$src" -o "$obj"
        objs+=("$obj")
    done
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang++" "${own_crt[@]}" "${objs[@]}" "$out/obj-ps5/rar.o" \
        "$out/unrar-ps5/libunrar.a" -L"$hb/lib" -larchive -lsqlite3 -lcurl -lpsl -lssl -lcrypto -llzma -lzstd -lbz2 -lz \
        -liconv -lpthread \
        -Wl,--no-as-needed -lSceNetCtl -lSceUserService -lSceSystemService -Wl,--as-needed "$out/crt/crt1.o" \
        -o "$out/debrid-manager.elf"
    PATH=$ppath "$sdk/bin/llvm-strip" --strip-debug "$out/debrid-manager.elf" 2>/dev/null || true
    echo "payload: $out/debrid-manager.elf ($(wc -c < "$out/debrid-manager.elf" | tr -d ' ') bytes)"
    build_installer
    # On a firmware the startup code does not know, a payload ends before main() without a word
    python3 -I "$here/tools/payload_firmware.py" "$out/debrid-manager.elf" "$out/pkg-installer.elf" || return 1
}

# The installer helper (GPL, installer/): a small program of its own that the service sends to the payload loader. It gets no
# client ID, and it is not linked to the console's install library (it would not start on firmware 12.70 and later).
build_installer() {
    local ppath=$PATH
    for llvm in /opt/homebrew/opt/llvm@18/bin /usr/local/opt/llvm@18/bin; do
        if [[ -d $llvm ]]; then ppath="$llvm:$ppath"; break; fi
    done
    rm -f "$out/pkg-installer.elf"
    PATH=$ppath bash "$here/tools/build_crt.sh" "$out/crt"
    PATH=$ppath PS5_PAYLOAD_SDK=$sdk "$sdk/bin/prospero-clang" "${own_crt[@]}" -O2 "${warn[@]}" "$here/installer/main.c" "$here/installer/console.c" \
        -Wl,--no-as-needed -lSceUserService -Wl,--as-needed "$out/crt/crt1.o" -o "$out/pkg-installer.elf"
    PATH=$ppath "$sdk/bin/llvm-strip" --strip-debug "$out/pkg-installer.elf" 2>/dev/null || true
    echo "installer: $out/pkg-installer.elf ($(wc -c < "$out/pkg-installer.elf" | tr -d ' ') bytes)"
}
package() {
    [[ -f $out/debrid-manager.elf ]] || build_payload
    local pkg=$out/debrid-manager-$version
    rm -rf "$pkg" "$pkg.zip"
    mkdir -p "$pkg"
    cp "$out/debrid-manager.elf" "$pkg/"
    cp "$here/README.md" "$pkg/"
    (cd "$out" && python3 -I -m zipfile -c "debrid-manager-$version.zip" "debrid-manager-$version")
    echo "package: $pkg.zip"
}

# The title and its package. macOS only: title/tools/build-mac.sh cross-builds it natively (its inputs are named there).
title_inputs() { # 0 when this machine can build the title: macOS, the template and the RADV archive
    local stack=${PS5_STACK_DIR:-$here/..}
    local vulkan=${PS5_VULKAN_DIR:-$stack/PS5_Vulkan}
    [[ $(uname -s) == Darwin && -f $here/title/tools/build-mac.sh && -f $vulkan/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a ]]
}

# Proves by count only that the release payload carries the client ID (the value is never printed).
check_payload_id() {
    DM_CHECK_VALUE=$pm_id python3 -I "$here/tools/check_client_id.py" DM_CHECK_VALUE present "$out/debrid-manager.elf" \
        || { echo "build.sh: the payload does not carry the Premiumize client ID" >&2; return 1; }
}

build_title() {
    require_pm_id
    [[ $(uname -s) == Darwin ]] || { echo "build.sh: the title is built on macOS" >&2; exit 2; }
    build_payload
    check_payload_id
    [[ -s $here/release-notes.txt ]] || { echo "build.sh: release-notes.txt is missing or empty" >&2; exit 2; }
    local dist=$here/title/dist/PPSA83626 zip=$out/PPSA83626.zip
    # A clean title folder: link-title.sh recreates it (signed eboot.bin, sce_sys, modules, shaders) once its output is gone
    rm -rf "$dist" "$zip" "$zip.sha256" "$here/title/build/ps5/eboot.elf"
    # build-mac.sh stages build/debrid-manager.elf and build/pkg-installer.elf (assets/) and release-notes.txt (assets/dm/) into the title
    DM_PAYLOAD_ELF=$out/debrid-manager.elf DM_INSTALLER_ELF=$out/pkg-installer.elf bash "$here/title/tools/build-mac.sh"
    cmp -s "$out/debrid-manager.elf" "$dist/assets/debrid-manager.elf" \
        || { echo "build.sh: the title does not carry this payload (assets/debrid-manager.elf)" >&2; return 1; }
    cmp -s "$out/pkg-installer.elf" "$dist/assets/pkg-installer.elf" \
        || { echo "build.sh: the title does not carry this installer helper (assets/pkg-installer.elf)" >&2; return 1; }
    cmp -s "$here/release-notes.txt" "$dist/assets/dm/release-notes.txt" \
        || { echo "build.sh: the title does not carry these release notes (assets/dm/release-notes.txt)" >&2; return 1; }
    python3 -I "$here/tools/package_title.py" "$dist" "$zip" --version "$version"
    # The client ID is in the payload only: no other file of the title, and not the package outside that one file
    DM_CHECK_VALUE=$pm_id python3 -I "$here/tools/check_client_id.py" DM_CHECK_VALUE absent "$zip" \
        --allow PPSA83626/assets/debrid-manager.elf \
        || { echo "build.sh: the Premiumize client ID is in more than the payload" >&2; return 1; }
    echo "title: $zip ($(wc -c < "$zip" | tr -d ' ') bytes), sha256 in $zip.sha256"
}

case ${1:-all} in
host) build_host ;;
payload) build_payload ;;
package) package ;;
title) build_title ;;
all)
    if title_inputs; then require_pm_id; fi
    build_host
    if title_inputs; then build_title # builds the payload too
    else build_payload; echo "title: skipped (it builds on macOS with the PS5 title inputs: see title/tools/build-mac.sh)"; fi
    package
    ;;
*) echo "usage: $0 host|payload|package|title|all" >&2; exit 2 ;;
esac
