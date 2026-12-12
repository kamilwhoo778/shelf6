#version 450
// Debrid Manager - the atmosphere's vertex shader: one triangle that covers the target, no vertex buffer.
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later

void main()
{
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
