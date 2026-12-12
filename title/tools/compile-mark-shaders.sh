#!/usr/bin/env bash
# Debrid Manager title - compile the title's own shaders (the startup mark's, the atmosphere's) to the SPIR-V arrays
# kit/mark3d.cpp and kit/atmosphere.cpp embed.
#
#   bash title/tools/compile-mark-shaders.sh
#
# shaders/glsl/debridmanager/{mark,atmosphere}.{vert,frag} -> examples/debridmanager/kit/{mark,atmosphere}_{vert,frag}.inc. As the UI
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
for name in mark atmosphere; do
    for stage in vert frag; do
        glslangValidator -V --target-env vulkan1.0 --vn "dm_${name}_${stage}_spv" "$src/$name.$stage" -o "$out/${name}_${stage}.inc" > /dev/null
        echo "$out/${name}_${stage}.inc"
    done
done
