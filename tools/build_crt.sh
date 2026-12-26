#!/usr/bin/env bash
# Builds the payloads' startup code: tools/build_crt.sh <out dir>   -> <out dir>/crt1.o
# It is the payload SDK's own (crt/ of release v0.42, the one the SDK here is made of) with tools/sdk/*.patch, which add the
# firmware that release does not know. The SDK's crt1.o is left alone: other projects build with the same SDK.
# Needs LLVM 18 on PATH (clang, ld.lld, llvm-config). Kept between builds.
set -euo pipefail
out=$1
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
release=v0.42
url=https://github.com/ps5-payload-dev/sdk/archive/refs/tags/$release.tar.gz
sha=83bd06b5ca578b1d8bdeb1f4e9dcfe798a19a6f9fd31abc24801ea8859e113e0
llvm_config=$(command -v llvm-config-18 || command -v llvm-config) || { echo "build_crt.sh: no LLVM 18 llvm-config on PATH" >&2; exit 1; }
[[ $("$llvm_config" --version) == 18.* ]] || { echo "build_crt.sh: $llvm_config is not LLVM 18" >&2; exit 1; }
sha_of() { shasum -a 256 "$1" | cut -d' ' -f1; }
mkdir -p "$out"
out=$(cd -- "$out" && pwd)
settings="$("$llvm_config" --version) $(cat "${BASH_SOURCE[0]}" "$here"/sdk/*.patch)"
if [[ -f $out/crt1.o && -f $out/settings && $(<"$out/settings") == "$settings" ]]; then exit 0; fi
tarball=$out/ps5-payload-sdk-$release.tar.gz
if [[ ! -f $tarball || $(sha_of "$tarball") != "$sha" ]]; then
    curl -fsSL --retry 3 -o "$tarball.part" "$url"
    [[ $(sha_of "$tarball.part") == "$sha" ]] || { rm -f "$tarball.part"; echo "build_crt.sh: $url is not the expected file" >&2; exit 1; }
    mv "$tarball.part" "$tarball"
fi
rm -rf "$out/src" "$out/crt1.o"
mkdir -p "$out/src"
tar -xzf "$tarball" -C "$out/src" --strip-components=1
for p in "$here"/sdk/*.patch; do patch -s -p1 -F0 -d "$out/src" < "$p"; done
make -s -C "$out/src/crt" LLVM_CONFIG="$llvm_config" crt1.o
cp "$out/src/crt/crt1.o" "$out/crt1.o"
printf '%s' "$settings" > "$out/settings"
