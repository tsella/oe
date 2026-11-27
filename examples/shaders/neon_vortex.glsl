// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Polar spiral vortex with radial depth rings (palette output)
vec3 mainImage(vec2 uv) {
    float r = length(uv);
    float a = atan(uv.y, uv.x);
    float spiral = sin(a * 3.0 + r * 8.0 - iTime * 4.0);
    float ring = cos(r * 12.0 - iTime * 2.5);
    return palette((spiral + ring) * 0.22 + r * 0.4 + iTime * 0.1);
}
