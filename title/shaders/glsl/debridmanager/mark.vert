#version 450
// Debrid Manager - the startup mark's vertex shader: positions are in emblem units, the matrix is the camera.
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later

layout(location = 0) in vec3 in_pos;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec2 in_attr; // kind (0 graphite, 1 amber strand), position along the path

layout(push_constant) uniform Push
{
    mat4 view_proj;
    vec4 eye;    // camera position in emblem units
    vec4 params; // time, glow 0..1, moving 0/1, unused
    vec4 amber;  // light position, intensity
}
pc;

layout(location = 0) out vec3 v_pos;
layout(location = 1) out vec3 v_normal;
layout(location = 2) out vec2 v_uv;
layout(location = 3) out vec2 v_attr;

void main()
{
    v_pos = in_pos;
    v_normal = in_normal;
    v_uv = in_uv;
    v_attr = in_attr;
    gl_Position = pc.view_proj * vec4(in_pos, 1.0);
}
