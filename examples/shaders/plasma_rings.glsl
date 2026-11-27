// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Concentric neon plasma rings reacting to time & touch (palette output)
vec3 mainImage(vec2 uv) {
    vec2 p = uv - iMouse * iTouch * 0.6;
    float d = length(p);
    float w1 = sin(d * 10.0 - iTime * 3.5);
    float w2 = cos(p.x * 5.0 + sin(p.y * 4.0 + iTime * 1.8));
    float t = (w1 + w2) * 0.25 + 0.5 + iTime * 0.12;
    return palette(t);
}
