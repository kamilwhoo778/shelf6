#version 450
// Debrid Manager - the atmosphere: everything behind the screens, in one cheap full-screen pass.
//
// The landscape (dimmed, drifting a little), slow fog that moves over it, the amber light that follows the focus
// (a wide faint glow, the bloom that spills out of the focused card's edge, and a little scattering in the fog and soft shafts),
// the graphite calm areas behind the rail and the top strip, and a triangular dither so the gradients do not band on a TV. Writes
// opaque colour as it should look. The cards are drawn over it: the bloom is what leaks out around them (core/light.hpp).
// Everything in virtual pixels of the 1920x1080 canvas; the target is that size, so gl_FragCoord is the position.
//
// Cost: no loops, no branches. The fog is one noise of 3 octaves and one of 2 (20 hashes), the shafts one more (4 hashes),
// the dither two hashes, the soft boxes, and the bloom (one rounded-box distance, two exp, three smoothsteps: about 30 instructions):
// 845 SPIR-V instructions (spirv-dis lines of the module) after spirv-opt -O, straight-line, and one texture fetch per pixel, at 1920x1080. It replaces the
// kit's aurora backdrop (about 5 noises of 5 octaves at the surface's resolution) and four large blurred shapes.
// Copyright (C) 2026 JohninNL
// SPDX-License-Identifier: GPL-3.0-or-later

layout(push_constant) uniform Push
{
    vec4 a; // time (stops under Reduce motion), light x, light y (the lit item's centre), strength (0.9 .. 1.1 with the breathing)
    vec4 b; // shell 0..1 (the calm areas), reduced motion 0/1, landscape drift x, drift y (pixels)
    vec4 c; // target width, height, unused, unused
    vec4 d; // the lit item (the focused card): x, y, width, height in canvas pixels
    vec4 e; // its corner radius, reach (1 a card .. 0.45 a chip), bloom (0 none .. 1.1), unused
}
pc;

layout(set = 0, binding = 0) uniform sampler2D u_land;
layout(location = 0) out vec4 out_color;

const vec3 kAmber = vec3(0.9098, 0.7216, 0.4275);   // tokens().accent, #e8b86d
const vec3 kPage = vec3(0.0627, 0.0706, 0.0824);    // #101215
const vec3 kHaze = vec3(0.100, 0.118, 0.145);       // graphite-slate, a touch cooler than the cards
const vec3 kTop = vec3(0.043, 0.051, 0.063);        // the page gradient's two ends (the old backdrop, 12% of the picture)
const vec3 kBottom = vec3(0.078, 0.090, 0.110);
const float kBloom = 0.30;                          // how much amber the bloom mixes in at the lit item's edge (of 1)

// Hash without sin(): the same on every GPU (MoltenVK and RADV)
float hash(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float vnoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), u.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), u.x), u.y);
}

float fbm3(vec2 p)
{
    float s = 0.5 * vnoise(p);
    p = p * 2.03 + vec2(17.1, 9.2);
    s += 0.25 * vnoise(p);
    p = p * 2.03 + vec2(17.1, 9.2);
    return (s + 0.125 * vnoise(p)) / 0.875;
}

float fbm2(vec2 p)
{
    float s = 0.6 * vnoise(p);
    return (s + 0.4 * vnoise(p * 2.03 + vec2(17.1, 9.2))) ;
}

float round_box(vec2 p, vec2 b, float r)
{
    vec2 q = abs(p) - b + r;
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

// The kit's soft rounded rectangle (what list.shadow draws): 1 inside, falling to 0 over +-softness of the edge
float soft_box(vec2 p, vec4 rect, float radius, float softness)
{
    vec2 half_size = 0.5 * rect.zw;
    float d = round_box(p - (rect.xy + half_size), half_size, min(radius, min(half_size.x, half_size.y)));
    return 1.0 - smoothstep(-softness, softness, d);
}

void main()
{
    vec2 p = gl_FragCoord.xy;
    const float W = 1920.0;
    const float H = 1080.0;
    float t = pc.a.x;
    vec2 light = pc.a.yz;
    float strength = pc.a.w;
    float shell = pc.b.x;
    bool reduced = pc.b.y > 0.5;

    // the landscape: about 35% bright, over the page's own gradient
    vec2 uv = (p - vec2(-0.02 * W + pc.b.z, -0.02 * H + pc.b.w)) / vec2(1.04 * W, 1.04 * H);
    vec3 land = texture(u_land, uv).rgb;
    vec3 col = land * 0.3168 + 0.12 * mix(kTop, kBottom, smoothstep(0.0, 1.0, p.y / H));

    // fog: two slow layers of noise, drifting a few pixels a second, pulling the picture toward graphite-slate
    vec2 q = p / 640.0;
    float n1 = fbm3(q + vec2(t * 0.010, t * 0.004));
    float n2 = fbm2(q * 1.7 + vec2(-t * 0.014, t * 0.009) + n1 * 0.6 + 11.0);
    float haze = smoothstep(0.30, 0.80, n1 * 0.55 + n2 * 0.45);
    col = mix(col, kHaze, 0.20 * haze);

    // the calm areas for text: graphite behind the rail column and the top strip
    float m1 = soft_box(p, vec4(0.0, -40.0, 560.0, H + 80.0), 0.0, 190.0);
    float m2 = soft_box(p, vec4(300.0, -150.0, W - 300.0, 330.0), 0.0, 150.0);
    col = mix(col, kPage, 0.94 * shell * m1);
    col = mix(col, kPage, 0.90 * shell * m2);

    // The header band (the status line, the counts, the tabs) is text straight on the backdrop: the light fades out over it, so that text
    // stays at 4.5:1 or better however close the first row's bloom comes (not on the startup screen, which has no header)
    float safe = mix(1.0, smoothstep(175.0, 230.0, p.y), shell);

    // the amber light that follows the focus: a wide, faint glow around it ...
    float l1 = 0.105 * strength * safe * soft_box(p, vec4(light.x - 470.0, light.y - 290.0, 940.0, 580.0), 290.0, 330.0);
    col = mix(col, kAmber, l1);
    // ... and the bloom: the light of the focused card spilling out of its edge into the gaps, the margins and the backdrop. It is
    // strongest at the edge and falls off over about 250 px (a tight and a wide fall-off together, so it has a bright seam and a
    // long tail); the cards are drawn over it, so what shows is what leaks out around them. Mixed toward amber, so it can
    // never be brighter than the accent itself.
    vec2 fh = 0.5 * pc.d.zw;
    float fd = max(round_box(p - (pc.d.xy + fh), fh, min(pc.e.x, min(fh.x, fh.y))), 0.0);
    float reach = pc.e.y;
    float tight = exp(-fd / (70.0 * reach));
    float wide = exp(-(fd * fd) / (2.0 * 125.0 * 125.0 * reach * reach));
    float bloom = (0.60 * tight + 0.40 * wide) * (1.0 - smoothstep(190.0 * reach, 270.0 * reach, fd));
    col = mix(col, kAmber, kBloom * pc.e.z * safe * bloom);
    // ... and a little of it scattered in the fog and along soft shafts, never over the calm areas
    vec2 dl = p - light;
    float dist = length(dl);
    float shafts = reduced ? 0.5 : vnoise(dl / max(dist, 1.0) * 1.8 + vec2(t * 0.02, 3.0));
    float scatter = (0.55 * haze + 0.30 * shafts) * exp(-dist / 520.0);
    col += kAmber * (0.065 * strength * scatter * (1.0 - shell * m1) * (1.0 - shell * m2));

    // a triangular dither of one 8-bit step, so the slow gradients do not band
    float dither = hash(p + 0.5) + hash(p + vec2(37.0, 91.0)) - 1.0;
    col += dither / 255.0;
    out_color = vec4(col, 1.0);
}
