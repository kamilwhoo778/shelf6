#version 450
// Debrid Manager - the startup mark's fragment shader. The D is dark brushed graphite lit by a cool key light
// and by the amber of the strands; the strands are amber light (hot in the middle of each face, deeper on
// the bevels) with a slow pulse running along them. Colours are written as they should look on screen.
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later

layout(push_constant) uniform Push
{
    mat4 view_proj;
    vec4 eye;
    vec4 params; // time, glow 0..1, moving 0/1, unused
    vec4 amber;  // light position, intensity
}
pc;

layout(location = 0) in vec3 v_pos;
layout(location = 1) in vec3 v_normal;
layout(location = 2) in vec2 v_uv;
layout(location = 3) in vec2 v_attr;
layout(location = 0) out vec4 out_color;

float hash(float n)
{
    return fract(sin(n * 127.1 + 31.7) * 43758.5453);
}

void main()
{
    vec3 N = normalize(v_normal);
    vec3 V = normalize(pc.eye.xyz - v_pos);
    if (dot(N, V) < -0.2 && !gl_FrontFacing)
        N = -N;
    float facing = clamp(dot(N, V), 0.0, 1.0);
    float glow = pc.params.y;
    const vec3 amber_hot = vec3(1.00, 0.74, 0.34);
    const vec3 amber_mid = vec3(0.96, 0.54, 0.13);
    const vec3 amber_edge = vec3(0.72, 0.26, 0.04);
    vec3 colour;

    if (v_attr.x < 0.5)
    {
        // ---- brushed graphite ----
        float streak = hash(floor(v_uv.y * 210.0));
        float fine = hash(floor(v_uv.y * 1100.0 + v_uv.x * 7.0));
        float grain = 0.80 + 0.30 * streak + 0.12 * fine;
        vec3 albedo = vec3(0.058, 0.062, 0.070) * grain;

        vec3 key_dir = normalize(vec3(-0.45, 0.85, 0.75));
        float key = max(dot(N, key_dir), 0.0);
        vec3 H = normalize(key_dir + V);
        float spec = pow(max(dot(N, H), 0.0), 40.0) * (0.45 + 0.9 * streak);
        vec3 ambient = mix(vec3(0.018, 0.020, 0.026), vec3(0.075, 0.082, 0.098), N.y * 0.5 + 0.5);

        // the strands light the metal: a point light in front of the bar
        vec3 to_light = pc.amber.xyz - v_pos;
        float dist2 = dot(to_light, to_light);
        vec3 L = to_light * inversesqrt(max(dist2, 1e-4));
        float reach = pc.amber.w / (1.0 + dist2 * 1.6);
        float lit = max(dot(N, L), 0.0);
        vec3 Ha = normalize(L + V);
        float aspec = pow(max(dot(N, Ha), 0.0), 26.0) * (0.5 + 0.8 * streak);

        // a soft reflection of the room: warm to the right, cool above
        vec3 R = reflect(-V, N);
        vec3 env = vec3(1.0, 0.62, 0.25) * pow(max(dot(R, normalize(vec3(1.0, -0.1, 0.4))), 0.0), 5.0) * 0.11 * glow
                 + vec3(0.45, 0.55, 0.75) * pow(max(R.y, 0.0), 3.0) * 0.10;

        float rim = pow(1.0 - facing, 3.0);
        colour = albedo * (ambient * 3.0 + key * vec3(0.62, 0.66, 0.74) * 1.4)
               + vec3(0.55, 0.60, 0.70) * spec * 0.55 * key
               + albedo * vec3(1.0, 0.55, 0.20) * lit * reach * 9.0
               + vec3(1.0, 0.60, 0.22) * aspec * reach * 1.3
               + env
               + vec3(1.0, 0.58, 0.20) * rim * (0.10 + 0.25 * glow);
    }
    else
    {
        // ---- amber strands ----
        float core = pow(facing, 1.6);
        vec3 body = mix(amber_edge, mix(amber_mid, amber_hot, core), smoothstep(0.0, 0.8, facing));
        float flow = 0.5 + 0.5 * sin(v_attr.y * 16.0 - pc.params.x * 3.2);
        float pulse = mix(0.92, 0.92 + 0.22 * flow, pc.params.z);
        float key = max(dot(N, normalize(vec3(-0.45, 0.85, 0.75))), 0.0);
        colour = body * (0.62 + 0.55 * key) * pulse * (0.35 + 0.95 * glow);
        // the bevel catches the light
        colour += vec3(1.0, 0.70, 0.32) * pow(1.0 - facing, 4.0) * 0.28 * glow;
    }
    // a gentle shoulder so the hottest amber keeps its colour instead of clipping to white
    colour = colour / (1.0 + max(colour - 0.82, 0.0) * 0.55);
    out_color = vec4(clamp(colour, 0.0, 1.0), 1.0);
}
