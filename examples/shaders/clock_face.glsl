// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// GLSL -> C++ Analog Watchface for 466x466 Round AMOLED (compiled via tools/glslc.py --target cpp)
// Zero-trig inner loop for hands: hand unit vectors are hoisted outside the pixel loop by glslc LICM,
// so each hand is just 2 dot products (along & perpendicular distance) + linear AA ramp!
vec3 mainImage(vec2 uv) {
    float r2 = dot(uv, uv);

    // Midnight sapphire dial + exact circular metallic bezel + IMU specular sheen
    float sheen  = clamp(dot(uv, iImu) * 0.5 + 0.5, 0.0, 1.0);
    float dial_m = step(r2, 0.90);
    float bezel  = step(0.84, r2) * step(r2, 0.95);
    vec3 col = vec3(0.03, 0.07, 0.16) * (1.05 - r2 * 0.45) * dial_m
             + vec3(0.18, 0.30, 0.46) * bezel
             + vec3(0.05, 0.11, 0.22) * sheen * dial_m;

    // 12 crisp radial ticks via polar fold (only 1 atan2, zero cubic smoothstep)
    float ring12 = step(0.60, r2) * step(r2, 0.77);
    float ax = abs(uv.x);
    float ay = abs(uv.y);
    // Cardinal 12/3/6/9 ticks (exact zero-trig!) + 30/60-deg diagonal hour ticks
    float card = step(min(ax, ay), 0.032) * ring12;
    float diag1 = step(abs(ax * 0.866 - ay * 0.500), 0.020) * ring12;
    float diag2 = step(abs(ax * 0.500 - ay * 0.866), 0.020) * ring12;
    col = col + vec3(0.45, 0.62, 0.82) * clamp(diag1 + diag2, 0.0, 1.0)
              + vec3(0.70, 0.88, 1.00) * card;

    // Hand unit vectors (HOISTED outside pixel loop by glslc.py LICM -> 0 trig per pixel!)
    float sec_a = iTime * 0.105;
    float min_a = 1.05 + iTime * 0.008;
    float hr_a  = 5.24 + iTime * 0.004;
    vec2 sd = vec2(sin(sec_a), -cos(sec_a));
    vec2 md = vec2(sin(min_a), -cos(min_a));
    vec2 hd = vec2(sin(hr_a),  -cos(hr_a));

    // Constant-width hands: along = dot(uv, dir), perp = |cross(uv, dir)| (zero trig, zero sqrt!)
    float ha = dot(uv, hd);
    float hp = abs(uv.x * hd.y - uv.y * hd.x);
    float h_hand = step(0.0, ha) * step(ha, 0.46) * clamp(1.0 - (hp - 0.024) * 50.0, 0.0, 1.0);

    float ma = dot(uv, md);
    float mp = abs(uv.x * md.y - uv.y * md.x);
    float m_hand = step(0.0, ma) * step(ma, 0.66) * clamp(1.0 - (mp - 0.017) * 60.0, 0.0, 1.0);

    float sa = dot(uv, sd);
    float sc = uv.x * sd.y - uv.y * sd.x;
    float sp = abs(sc);
    float s_hand = step(-0.10, sa) * step(sa, 0.75) * clamp(1.0 - (sp - 0.009) * 80.0, 0.0, 1.0);

    // Subtle luminous cyan wake behind the second hand (zero atan2: sc > 0 & sa > 0 quadrant glow!)
    float wake = step(0.0, sc) * clamp(1.0 - sc * 2.2, 0.0, 1.0) * step(0.0, sa) * step(r2, 0.56);

    // Glowing center hub pin
    float hub = step(r2, 0.0038);

    col = col + vec3(0.05, 0.28, 0.42) * wake;
    col = mix(col, vec3(0.92, 0.96, 1.00), clamp(h_hand + m_hand, 0.0, 1.0));
    col = mix(col, vec3(0.20, 0.90, 1.00), s_hand);
    col = mix(col, vec3(0.88, 0.98, 1.00), hub);
    return col;
}
