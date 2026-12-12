#!/usr/bin/env bash
# Debrid Manager title - compile the startup mark's shaders to the SPIR-V arrays kit/mark3d.cpp embeds.
#
#   bash title/tools/compile-mark-shaders.sh
#
# shaders/glsl/debridmanager/mark.{vert,frag} -> examples/debridmanager/kit/mark_{vert,frag}.inc. As the UI
# kit does for its own shaders, the generated arrays are committed beside the source: after changing a
# shader, run this and commit both. Needs glslangValidator (brew install glslang).
#
# Copyright (C) 2026 JohninNL
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
title=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
command -v glslangValidator > /dev/null || { echo "compile-mark-shaders.sh: glslangValidator was not found" >&2; exit 2; }
src="$title/shaders/glsl/debridmanager"
out="$title/examples/debridmanager/kit"
for stage in vert frag; do
    glslangValidator -V --target-env vulkan1.0 --vn "dm_mark_${stage}_spv" "$src/mark.$stage" -o "$out/mark_${stage}.inc" > /dev/null
    echo "$out/mark_${stage}.inc"
done
