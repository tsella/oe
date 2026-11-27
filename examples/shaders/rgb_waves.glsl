// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Direct RGB wave interference (vec3 output, no palette LUT)
vec3 mainImage(vec2 uv) {
    float d = length(uv);
    float r = 0.5 + 0.5 * sin(d * 9.0 - iTime * 3.0);
    float g = 0.5 + 0.5 * sin(uv.x * 6.0 + uv.y * 4.0 + iTime * 2.2);
    float b = 0.5 + 0.5 * cos(d * 6.0 - uv.y * 5.0 + iTime * 2.7);
    float mask = 1.0 - smoothstep(0.82, 1.0, d);
    return vec3(r, g, b) * mask;
}
