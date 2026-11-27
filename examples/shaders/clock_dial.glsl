// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Native 466x466 (1:1) GLSL -> C++ Luxury Chronograph Dial Backdrop
// Compiled via: python3 tools/glslc.py examples/shaders/clock_dial.glsl --target cpp --scale 1 --name glsl_dial -o oe_demos/demos/glsl_clock_gen.h
// Baked once on_enter() at full 466x466 resolution (0.00 ms/frame runtime cost!).
vec3 mainImage(vec2 uv) {
    float r2 = dot(uv, uv);
    float r  = length(uv);
    float a  = atan(uv.y, uv.x) + 1.57;

    // Deep sunburst sapphire dial + crisp metallic outer bezel + inner chapter ring
    float dial   = 1.0 - smoothstep(0.86, 0.90, r2);
    float bezel  = smoothstep(0.87, 0.90, r2) * (1.0 - smoothstep(0.95, 0.98, r2));
    float inner  = smoothstep(0.55, 0.565, r2) * (1.0 - smoothstep(0.57, 0.585, r2));
    float gloss  = 0.5 + 0.5 * sin(uv.x * 2.2 - uv.y * 2.6);

    vec3 col = vec3(0.02, 0.05, 0.12) * (1.15 - r2 * 0.55) * dial
             + vec3(0.02, 0.05, 0.11) * gloss * dial
             + vec3(0.22, 0.34, 0.50) * bezel * (0.65 + 0.35 * gloss)
             + vec3(0.10, 0.18, 0.30) * inner;

    // 12 bold hour markers + luminous 12/3/6/9 indices (60 fine ticks baked 1:1 in C++)
    float h_ring = smoothstep(0.64, 0.66, r2) * (1.0 - smoothstep(0.81, 0.83, r2));
    float ax = abs(uv.x);
    float ay = abs(uv.y);
    float card  = (1.0 - smoothstep(0.014, 0.022, min(ax, ay))) * h_ring;
    float d30   = (1.0 - smoothstep(0.009, 0.015, abs(ax * 0.866 - ay * 0.500))) * h_ring;
    float d60   = (1.0 - smoothstep(0.009, 0.015, abs(ax * 0.500 - ay * 0.866))) * h_ring;

    col = col + vec3(0.55, 0.72, 0.90) * clamp(d30 + d60, 0.0, 1.0)
              + vec3(0.82, 0.93, 1.00) * card;
    return col;
}
