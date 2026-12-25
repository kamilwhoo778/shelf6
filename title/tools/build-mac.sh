#!/usr/bin/env bash
# Debrid Manager title - build dist/PPSA83626/ natively on Apple Silicon.
#
#   bash title/tools/build-mac.sh
#
# Wraps the template's ps5/tools/setup-sdk.sh and ps5/tools/build.sh with what macOS lacks:
# GNU make 4 and GNU coreutils, a no-op flock, and a clang whose resource directory also holds the
# Linux x86-64 compiler-rt builtins the PS5 link needs. The shims are written to build/mac-shims/.
#
# Inputs, each overridable from the environment (defaults in brackets):
#   PS5_STACK_DIR          the directory that holds the PS5 sibling repositories [<repo>/..]
#   PS5_VULKAN_DIR         PS5_Vulkan: the RADV release archive, link recipe, libc.prx [<stack>/PS5_Vulkan]
#   PS5_PAYLOAD_SDK_FORK   PS5_PayloadSDK, the SDK fork the build installs into .deps/ [<stack>/PS5_PayloadSDK]
#   PS5_VKHOMEBREWUI_GIT   PS5_VKHomebrewUI, a git repository holding the pinned kit revision
#                          [<stack>/PS5_VKHomebrewUI, else the template's .deps copy]
#   PS5_MESA_FORK          PS5_Mesa, read for the notices [<stack>/PS5_Mesa]
#   COMPILER_RT_ROOT       compiler-rt 18.1.8 with lib/linux/libclang_rt.builtins-x86_64.a
#                          [~/Library/Caches/ps5vr-temporal-upscale/compiler-rt-18.1.8]
#   PS5_NATIVE_TOOL        the macOS ps5-native-tool (ELF to the console's fake SELF)
#                          [<stack>/PS5VR/app/tools/native-mac/ps5-native-tool]
#   LLVM_PREFIX            Homebrew LLVM 18 [/opt/homebrew/opt/llvm@18]
#   GNU_MAKE               GNU make 4 or newer [/opt/local/bin/gmake]
#   GNU_COREUTILS_BIN      GNU coreutils' gnubin [/opt/homebrew/opt/coreutils/libexec/gnubin]
#   DM_PAYLOAD_ELF         the service payload the title carries (assets/debrid-manager.elf) [<repo>/build/debrid-manager.elf]
#   DM_INSTALLER_ELF       the installer helper the title carries (assets/pkg-installer.elf) [<repo>/build/pkg-installer.elf]
#
# Copyright (C) 2026 JohninNL
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

title=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
repo=$(dirname "$title")
stack=$(cd -- "${PS5_STACK_DIR:-$repo/..}" && pwd)

fail() { echo "build-mac.sh: $*" >&2; exit 2; }

export PS5_STACK_DIR="$stack"
export PS5_VULKAN_DIR="${PS5_VULKAN_DIR:-$stack/PS5_Vulkan}"
export PS5_PAYLOAD_SDK_FORK="${PS5_PAYLOAD_SDK_FORK:-$stack/PS5_PayloadSDK}"
export PS5_MESA_FORK="${PS5_MESA_FORK:-$stack/PS5_Mesa}"
if [[ -z ${PS5_VKHOMEBREWUI_GIT:-} ]]; then
    PS5_VKHOMEBREWUI_GIT="$stack/PS5_VKHomebrewUI"
    [[ -e $PS5_VKHOMEBREWUI_GIT ]] || PS5_VKHOMEBREWUI_GIT="$stack/PS5_VulkanTemplate/.deps/PS5_VKHomebrewUI.git"
fi
export PS5_VKHOMEBREWUI_GIT
compiler_rt="${COMPILER_RT_ROOT:-$HOME/Library/Caches/ps5vr-temporal-upscale/compiler-rt-18.1.8}"
export PS5_NATIVE_TOOL="${PS5_NATIVE_TOOL:-$stack/PS5VR/app/tools/native-mac/ps5-native-tool}"
llvm="${LLVM_PREFIX:-/opt/homebrew/opt/llvm@18}"
gmake="${GNU_MAKE:-/opt/local/bin/gmake}"
gnubin="${GNU_COREUTILS_BIN:-/opt/homebrew/opt/coreutils/libexec/gnubin}"
builtins="$compiler_rt/lib/linux/libclang_rt.builtins-x86_64.a"
radv="$PS5_VULKAN_DIR/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a"

# One clear line for a missing input
[[ -f $radv ]] || fail "the RADV release archive is missing: $radv (build PS5_Vulkan, or set PS5_VULKAN_DIR)"
[[ -f $builtins ]] || fail "the compiler-rt builtins are missing: $builtins (set COMPILER_RT_ROOT)"
[[ -x $PS5_NATIVE_TOOL ]] || fail "the macOS ps5-native-tool is missing: $PS5_NATIVE_TOOL (set PS5_NATIVE_TOOL)"
[[ -d $PS5_PAYLOAD_SDK_FORK/.git || -f $PS5_PAYLOAD_SDK_FORK/HEAD ]] \
    || fail "the payload SDK fork is missing: $PS5_PAYLOAD_SDK_FORK (set PS5_PAYLOAD_SDK_FORK)"
[[ -x $llvm/bin/clang ]] || fail "Homebrew LLVM 18 is missing: $llvm/bin/clang (brew install llvm@18, or set LLVM_PREFIX)"
[[ -x $gmake ]] || fail "GNU make is missing: $gmake (set GNU_MAKE)"
[[ -x $gnubin/stat ]] || fail "GNU coreutils is missing: $gnubin (brew install coreutils, or set GNU_COREUTILS_BIN)"
[[ -e $PS5_VKHOMEBREWUI_GIT ]] \
    || fail "the UI kit repository is missing: $PS5_VKHOMEBREWUI_GIT (set PS5_VKHOMEBREWUI_GIT)"
for tool in cmake ninja python3; do
    command -v "$tool" > /dev/null || fail "$tool is not on PATH"
done

# The shims
shims="$title/build/mac-shims"
rm -rf -- "$shims"
mkdir -p "$shims/clang-resource/lib" "$title/build/tmp"

# macOS has no flock(1). A single-user build needs no lock: run the command if one is given.
cat > "$shims/flock" << 'EOF'
#!/bin/sh
while [ $# -gt 0 ]; do case "$1" in -*) shift;; [0-9]*) shift;; *) exec "$@";; esac; done
exit 0
EOF
chmod +x "$shims/flock"

# macOS make is 3.81; the SDK fork's regex build needs GNU make 4.
ln -s "$gmake" "$shims/make"

# Homebrew LLVM 18 has no Linux compiler-rt: a resource dir that adds it to LLVM's own.
llvm_resource=$("$llvm/bin/clang" --print-resource-dir)
ln -s "$llvm_resource/include" "$shims/clang-resource/include"
ln -s "$llvm_resource/lib/darwin" "$shims/clang-resource/lib/darwin"
ln -s "$compiler_rt/lib/linux" "$shims/clang-resource/lib/linux"
cat > "$shims/ps5-clang" << EOF
#!/bin/sh
if [ "\$1" = "--print-resource-dir" ]; then echo "$shims/clang-resource"; exit 0; fi
exec "$llvm/bin/clang" -resource-dir "$shims/clang-resource" "\$@"
EOF
chmod +x "$shims/ps5-clang"
export PS5_CLANG="$shims/ps5-clang"

export PATH="$shims:$gnubin:$llvm/bin:$PATH"
# mktemp in the default macOS temp directory fails in a sandbox: keep temporaries beside the build
export TMPDIR="$title/build/tmp"

cd "$title"
# The home-screen pictures (sce_sys/icon0.png, pic0-2.dds) are made from art/ when missing or older than it
for picture in ps5/sce_sys/icon0.png ps5/sce_sys/pic0.dds ps5/sce_sys/pic1.dds ps5/sce_sys/pic2.dds; do
    if [[ ! -f $picture || art/home-monolith.png -nt $picture || art/home-backdrop.png -nt $picture ]]; then
        python3 tools/make-home-art.py
        break
    fi
done
# Settings > About > What's new shows the release notes: the title ships a copy of the repository's release-notes.txt
# (ps5/assets.json: dm/release-notes.txt)
mkdir -p build
cp -f "$repo/release-notes.txt" build/release-notes.txt
# The title carries the service: the title starts it from assets/debrid-manager.elf (ps5/assets.json), so the ELF
# must be built first (./build.sh payload, or ./build.sh title for the whole release)
payload_elf=${DM_PAYLOAD_ELF:-$repo/build/debrid-manager.elf}
[[ -s $payload_elf ]] || fail "the service payload is missing: $payload_elf (run ./build.sh payload, or set DM_PAYLOAD_ELF)"
cp -f "$payload_elf" build/debrid-manager.elf
# ... and the installer helper, which the service starts from assets/pkg-installer.elf
installer_elf=${DM_INSTALLER_ELF:-$repo/build/pkg-installer.elf}
[[ -s $installer_elf ]] || fail "the installer helper is missing: $installer_elf (run ./build.sh payload, or set DM_INSTALLER_ELF)"
cp -f "$installer_elf" build/pkg-installer.elf
bash ps5/tools/setup-sdk.sh > /dev/null
bash ps5/tools/build.sh
echo "build-mac.sh: $title/dist/PPSA83626"
