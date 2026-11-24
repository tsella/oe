#include "oe_shader_math.h"

#include <math.h>

int8_t   g_oe_sh_sin[256];
uint16_t g_oe_sh_inv_r[256];
uint16_t g_oe_sh_inv_r2[256];
uint8_t  g_oe_sh_log_r[256];

static bool s_math_inited = false;

void oe_shader_math_init(void) {
    if (s_math_inited) return;
    s_math_inited = true;

    for (int i = 0; i < 256; i++) {
        float a = (float)i * (6.283185307f / 256.0f);
        g_oe_sh_sin[i] = (int8_t)roundf(sinf(a) * 127.0f);

        int r = (i < 1) ? 1 : i;
        g_oe_sh_inv_r[i] = (uint16_t)(2048 / r);

        uint32_t den = (uint32_t)(r * r) / 3u;
        if (den < 1u) den = 1u;
        uint32_t v2 = 36000u / den;
        g_oe_sh_inv_r2[i] = (v2 > 65535u) ? 65535u : (uint16_t)v2;

        float lr = log2f((float)i + 1.0f) * 32.0f;
        if (lr > 255.0f) lr = 255.0f;
        g_oe_sh_log_r[i] = (uint8_t)lr;
    }
}

static inline uint8_t clamp_u8(float v) {
    if (v <= 0.0f) return 0;
    if (v >= 255.0f) return 255;
    return (uint8_t)v;
}

void oe_shader_build_cosine_palette(uint32_t out_pal32[256],
                                    float ar, float ag, float ab,
                                    float br, float bg, float bb,
                                    float cr, float cg, float cb,
                                    float dr, float dg, float db) {
    if (!out_pal32) return;
    for (int i = 0; i < 256; i++) {
        float t = (float)i / 255.0f;
        float rf = ar + br * cosf(6.2831853f * (cr * t + dr));
        float gf = ag + bg * cosf(6.2831853f * (cg * t + dg));
        float bf = ab + bb * cosf(6.2831853f * (cb * t + db));
        uint8_t r = clamp_u8(rf * 255.0f);
        uint8_t g = clamp_u8(gf * 255.0f);
        uint8_t b = clamp_u8(bf * 255.0f);
        uint16_t c565 = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        uint16_t c_be = (uint16_t)((c565 >> 8) | (c565 << 8));
        out_pal32[i] = ((uint32_t)c_be << 16) | c_be;
    }
}
