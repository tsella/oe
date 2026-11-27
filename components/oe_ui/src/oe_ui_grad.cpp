// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity M5 — gradient backgrounds: vertical, horizontal, linear (any angle), radial and
// conical, with PAD / REPEAT / REFLECT extend and an optional 4x4 Bayer ordered dither.
//
// Cost model (per call, per row, per pixel):
//   * colours: one 256-entry RGB565-BE LUT per call (RGB888 interpolation, quantised once);
//   * dither: done in LUT-index space. Each pixel's index gets a Bayer offset in [0, one RGB565
//     step of the gradient), so neighbouring quantised colours mix in proportion to the exact
//     position. Per pixel that is one add; no per-channel maths;
//   * linear: t is affine in x: one add + one LUT load per pixel, 4 pixels per loop with 32-bit
//     pair stores (constant rows, e.g. vertical gradients, become a 4-pixel pattern fill);
//   * radial: integer distance in half pixels, stepped incrementally (no sqrtf per pixel),
//     computed once per |dx| and shared by both halves of the row;
//   * conical: exact angle (one divide + a 257-entry flash atan table) near the centre and every
//     8 px further out, linearly interpolated in between (< 0.5 px error beyond r = 48 px),
//     mirrored for the left half.
// The extend mode is a template parameter of every per-entry and per-pixel loop.
#include "oe_ui.h"

#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS

#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif
#ifndef DRAM_ATTR
#define DRAM_ATTR
#endif

namespace {

constexpr int      LUT_N    = 256;
constexpr int      LUT_PAD  = 32;               // Max dither reach (LUT entries) past the ends
constexpr int32_t  T16_MAX  = (LUT_N - 1) << 16; // Last LUT entry, Q16 index units
// One gradient length = LUT_N entries, so REPEAT/REFLECT periods are exact (t = 1 wraps to
// entry 0); PAD clamps to the last entry, which still lands exactly on the end colour.
constexpr int64_t  T16_ONE  = (int64_t)LUT_N << 16;
constexpr int      ROW_N    = OE_DISP_W + 1;    // |dx| values one clipped span can need
constexpr uint32_t TURN     = 65536;            // Binary angle units per full turn
constexpr int      CONE_EXACT_R2 = 48 * 48;     // Exact conical angles inside this radius
constexpr int      CONE_STEP     = 8;           // Interpolation step (px) outside it

DRAM_ATTR const uint8_t k_bayer4[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 },
};

// atan(i / 256) in binary angle units (65536 per turn), i = 0..256
DRAM_ATTR const uint16_t k_atan[257] = {
       0,   41,   81,  122,  163,  204,  244,  285,  326,  367,  407,  448,  489,  529,  570,  610,
     651,  692,  732,  773,  813,  854,  894,  935,  975, 1015, 1056, 1096, 1136, 1177, 1217, 1257,
    1297, 1337, 1377, 1417, 1457, 1497, 1537, 1577, 1617, 1656, 1696, 1736, 1775, 1815, 1854, 1894,
    1933, 1973, 2012, 2051, 2090, 2129, 2168, 2207, 2246, 2285, 2324, 2363, 2401, 2440, 2478, 2517,
    2555, 2594, 2632, 2670, 2708, 2746, 2784, 2822, 2860, 2897, 2935, 2973, 3010, 3047, 3085, 3122,
    3159, 3196, 3233, 3270, 3307, 3344, 3380, 3417, 3453, 3490, 3526, 3562, 3599, 3635, 3670, 3706,
    3742, 3778, 3813, 3849, 3884, 3920, 3955, 3990, 4025, 4060, 4095, 4129, 4164, 4199, 4233, 4267,
    4302, 4336, 4370, 4404, 4438, 4471, 4505, 4539, 4572, 4605, 4639, 4672, 4705, 4738, 4771, 4803,
    4836, 4869, 4901, 4933, 4966, 4998, 5030, 5062, 5094, 5125, 5157, 5188, 5220, 5251, 5282, 5313,
    5344, 5375, 5406, 5437, 5467, 5498, 5528, 5559, 5589, 5619, 5649, 5679, 5708, 5738, 5768, 5797,
    5826, 5856, 5885, 5914, 5943, 5972, 6000, 6029, 6058, 6086, 6114, 6142, 6171, 6199, 6227, 6254,
    6282, 6310, 6337, 6365, 6392, 6419, 6446, 6473, 6500, 6527, 6554, 6580, 6607, 6633, 6660, 6686,
    6712, 6738, 6764, 6790, 6815, 6841, 6867, 6892, 6917, 6943, 6968, 6993, 7018, 7043, 7068, 7092,
    7117, 7141, 7166, 7190, 7214, 7238, 7262, 7286, 7310, 7334, 7358, 7381, 7405, 7428, 7451, 7475,
    7498, 7521, 7544, 7566, 7589, 7612, 7635, 7657, 7679, 7702, 7724, 7746, 7768, 7790, 7812, 7834,
    7856, 7877, 7899, 7920, 7942, 7963, 7984, 8005, 8026, 8047, 8068, 8089, 8110, 8131, 8151, 8172,
    8192,
};

struct setup_t {
    const uint16_t *lut0;   // &s_lut_data[LUT_PAD]: index 0
    int32_t   amp;    // Dither amplitude in LUT entries (0 = off)
    uint8_t   dir, extend;
    // Linear family: t(x, y) = ax*x + ay*y + c, in Q16 LUT-index units (absolute coordinates)
    int64_t   ax, ay, c;
    // Radial / conical
    int       cx, cy;
    float     r_kf;   // Radial: Q8.8 index per px of distance
    uint32_t  a_start, a_span, a_mid, a_k8; // Conical, binary angle units
};

// 1-entry static LUT cache keyed on actual gradient stop/extend/dither contents so banded
// repaints (3..6 bands/screen) don't recompute 256-entry build_lut() (768 divides) on every band.
static bool         s_lut_valid = false;
static oe_ui_grad_t s_lut_grad;
static int32_t      s_lut_amp = 0;
static uint16_t     s_lut_data[LUT_N + 2 * LUT_PAD];

// Row scratch, read once per pixel: internal DRAM (1.9 KB, only with CONFIG_OE_UI_GRADIENTS).
// In PSRAM it competes with the framebuffer stream for the data cache.
uint16_t s_row_r[ROW_N];
uint16_t s_row_l[ROW_N];

inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }

inline int resolve(int16_t v, int size) {
    return OE_UI_COORD_IS_PCT(v) ? (size * (v - OE_UI_COORD_PCT_BASE)) / 100 : v;
}

inline uint8_t mix8(int a, int b, int num, int span) {
    return (uint8_t)((a * (span - num) + b * num + span / 2) / span);
}

// LUT index (may lie in the pads) -> folded by extend mode
template <int EXT>
inline int fold(int v) {
    if (EXT == OE_UI_GRAD_EXTEND_REPEAT) return v & (LUT_N - 1);
    if (EXT == OE_UI_GRAD_EXTEND_REFLECT) {
        v &= 2 * LUT_N - 1;
        return (v ^ (-(v >> 8) & (2 * LUT_N - 1))) & (LUT_N - 1);
    }
    return v; // PAD: caller keeps v within the pads
}

bool lut_cache_hit(const oe_ui_grad_t *d) {
    if (!s_lut_valid) return false;
    if (d->stops_count != s_lut_grad.stops_count ||
        d->extend      != s_lut_grad.extend ||
        d->dither      != s_lut_grad.dither) {
        return false;
    }
    int n = d->stops_count;
    if (n < 1) n = 1;
    if (n > OE_UI_GRAD_MAX_STOPS) n = OE_UI_GRAD_MAX_STOPS;
    for (int i = 0; i < n; i++) {
        if (d->stops[i].frac != s_lut_grad.stops[i].frac ||
            d->stops[i].color.r != s_lut_grad.stops[i].color.r ||
            d->stops[i].color.g != s_lut_grad.stops[i].color.g ||
            d->stops[i].color.b != s_lut_grad.stops[i].color.b) {
            return false;
        }
    }
    return true;
}

void build_lut(setup_t *G, const oe_ui_grad_t *d) {
    uint16_t *lut0 = &s_lut_data[LUT_PAD];
    G->lut0 = lut0;
    if (lut_cache_hit(d)) {
        G->amp = s_lut_amp;
        return;
    }

    int n = d->stops_count;
    if (n < 1) n = 1;
    if (n > OE_UI_GRAD_MAX_STOPS) n = OE_UI_GRAD_MAX_STOPS;
    oe_ui_color_t col[OE_UI_GRAD_MAX_STOPS];
    int f[OE_UI_GRAD_MAX_STOPS];
    for (int i = 0; i < n; i++) {
        col[i] = d->stops[i].color;
        f[i]   = d->stops[i].frac;
        if (i > 0 && f[i] < f[i - 1]) f[i] = f[i - 1]; // Stops must not go backwards
    }
    int k = 0;
    for (int i = 0; i < LUT_N; i++) {
        oe_ui_color_t c;
        if (i <= f[0]) {
            c = col[0];
        } else if (i >= f[n - 1]) {
            c = col[n - 1];
        } else {
            while (k < n - 2 && i >= f[k + 1]) k++;
            int span = f[k + 1] - f[k];
            int num  = i - f[k];
            c.r = mix8(col[k].r, col[k + 1].r, num, span);
            c.g = mix8(col[k].g, col[k + 1].g, num, span);
            c.b = mix8(col[k].b, col[k + 1].b, num, span);
        }
        lut0[i] = oe_rgb565_be(c.r, c.g, c.b);
    }
    for (int p = 1; p <= LUT_PAD; p++) {
        uint16_t lo, hi;
        if (d->extend == OE_UI_GRAD_EXTEND_REPEAT) {
            lo = lut0[LUT_N - p];
            hi = lut0[p - 1];
        } else if (d->extend == OE_UI_GRAD_EXTEND_REFLECT) {
            lo = lut0[p - 1];
            hi = lut0[LUT_N - p];
        } else {
            lo = lut0[0];
            hi = lut0[LUT_N - 1];
        }
        lut0[-p]            = lo;
        lut0[LUT_N - 1 + p] = hi;
    }

    // Dither amplitude: LUT entries per RGB565 step (8 levels R/B, 4 levels G) of the finest
    // changing channel in a segment (the widest such step over all segments). Offsets cover
    // [0, amp) because RGB565 packing truncates: averaging floor((c + u) / step) over a uniform
    // u in [0, step) gives exactly c / step, so the dithered mean matches the RGB888 colour.
    int32_t final_amp = 0;
    if (d->dither) {
        int amp = 0;
        for (int s = 0; s + 1 < n; s++) {
            int span = f[s + 1] - f[s];
            if (span <= 0) continue;
            int dr = abs((int)col[s + 1].r - (int)col[s].r);
            int dg = abs((int)col[s + 1].g - (int)col[s].g);
            int db = abs((int)col[s + 1].b - (int)col[s].b);
            int seg = 0x7FFF;
            if (dr) seg = imin(seg, span * 8 / dr);
            if (dg) seg = imin(seg, span * 4 / dg);
            if (db) seg = imin(seg, span * 8 / db);
            if (seg != 0x7FFF) amp = imax(amp, imin(LUT_PAD, seg));
        }
        final_amp = amp >= 2 ? amp : 0; // A step per entry or less: nothing to hide
    }
    G->amp = final_amp;
    s_lut_amp = final_amp;
    s_lut_grad.stops_count = d->stops_count;
    s_lut_grad.extend      = d->extend;
    s_lut_grad.dither      = d->dither;
    for (int i = 0; i < n; i++) s_lut_grad.stops[i] = d->stops[i];
    s_lut_valid = true;
}

bool setup(setup_t *G, const oe_ui_grad_t *d, int x, int y, int w, int h) {
    G->dir    = d->dir;
    G->extend = d->extend <= (uint8_t)OE_UI_GRAD_EXTEND_REFLECT ? d->extend : (uint8_t)OE_UI_GRAD_EXTEND_PAD;
    build_lut(G, d);
    G->ax = G->ay = G->c = 0;
    const int64_t ONE = T16_ONE;
    switch (d->dir) {
        case OE_UI_GRAD_DIR_VER:
            G->ay = h > 1 ? ONE / (h - 1) : 0;
            G->c  = -(int64_t)y * G->ay;
            return true;
        case OE_UI_GRAD_DIR_HOR:
            G->ax = w > 1 ? ONE / (w - 1) : 0;
            G->c  = -(int64_t)x * G->ax;
            return true;
        case OE_UI_GRAD_DIR_LINEAR: {
            int64_t px = x + resolve(d->x0, w), py = y + resolve(d->y0, h);
            int64_t vx = resolve(d->x1, w) - resolve(d->x0, w);
            int64_t vy = resolve(d->y1, h) - resolve(d->y0, h);
            int64_t l2 = vx * vx + vy * vy;
            if (l2 < 4) l2 = 4; // Degenerate vector: keep the slope bounded
            G->ax = vx * ONE / l2;
            G->ay = vy * ONE / l2;
            G->c  = -(px * G->ax + py * G->ay);
            return true;
        }
        case OE_UI_GRAD_DIR_RADIAL: {
            G->cx = x + resolve(d->x0, w);
            G->cy = y + resolve(d->y0, h);
            float ex = (float)(resolve(d->x1, w) - resolve(d->x0, w));
            float ey = (float)(resolve(d->y1, h) - resolve(d->y0, h));
            float r = sqrtf(ex * ex + ey * ey); // Once per call
            G->r_kf  = 65536.0f / (r < 0.5f ? 0.5f : r);
            return true;
        }
        case OE_UI_GRAD_DIR_CONICAL: {
            G->cx = x + resolve(d->x0, w);
            G->cy = y + resolve(d->y0, h);
            int32_t a0   = (int32_t)d->start_angle % 360;
            int32_t span = (int32_t)d->end_angle - (int32_t)d->start_angle;
            if (a0 < 0) a0 += 360;
            span %= 360;
            if (span <= 0) span += 360;
            G->a_start = (uint32_t)a0 * TURN / 360u;
            G->a_span  = (uint32_t)span * TURN / 360u;
            if (G->a_span < 256) G->a_span = 256;
            G->a_mid = G->a_span + (TURN - G->a_span) / 2; // PAD gap: nearer the start or the end
            G->a_k8  = (uint32_t)((T16_ONE >> 8) * 256 / G->a_span); // diff * a_k8 fits 32 bits
            return true;
        }
        default:
            return false;
    }
}

// ---------------------------------------------------------------------------
// Span kernels. They run once per visible pixel, 4 pixels per iteration (one Bayer row, so the 4
// dither offsets stay in registers) with two 32-bit stores; flash-resident (I-cache).
// ---------------------------------------------------------------------------
void fill_pattern(uint16_t *row, int a, int b, const uint16_t p[4]) {
    if (p[0] == p[1] && p[1] == p[2] && p[2] == p[3]) {
        oe_simd_fill_u16(&row[a], p[0], (size_t)(b - a + 1));
        return;
    }
    int x = a;
    while ((x & 3) && x <= b) { row[x] = p[x & 3]; x++; }
    if (x + 3 <= b) {
        uint32_t w01 = ((uint32_t)p[1] << 16) | p[0];
        uint32_t w23 = ((uint32_t)p[3] << 16) | p[2];
        uint32_t *q  = (uint32_t *)(void *)&row[x];
        int quads    = (b - x + 1) >> 2;
        for (int i = 0; i < quads; i++) { q[0] = w01; q[1] = w23; q += 2; }
        x += quads << 2;
    }
    while (x <= b) { row[x] = p[x & 3]; x++; }
}

// Pixel source for the 4-wide loop: linear t (Q16, stepped by ax) or a |dx| buffer (Q8.8,
// walked forwards or backwards).
template <int EXT>
struct lin_src {
    uint32_t t, ax;
    const uint16_t *lut0;
    inline uint16_t px(int32_t d) { uint16_t c = lut0[fold<EXT>((int32_t)(t + (uint32_t)d) >> 16)]; t += ax; return c; }
};
template <int EXT, int STEP>
struct buf_src {
    const uint16_t *p;
    const uint16_t *lut0;
    inline uint16_t px(int32_t d) { uint16_t c = lut0[fold<EXT>(((int32_t)*p + d) >> 8)]; p += STEP; return c; }
};

template <typename SRC>
inline void span4(uint16_t *row, int a, int b, SRC src, const int32_t d[4]) {
    int x = a;
    for (; x <= b && (x & 3); x++) row[x] = src.px(d[x & 3]);
    const int32_t d0 = d[0], d1 = d[1], d2 = d[2], d3 = d[3];
    uint32_t *q = (uint32_t *)(void *)&row[x];
    for (; x + 3 <= b; x += 4) {
        uint32_t p0 = src.px(d0);
        uint32_t p1 = src.px(d1);
        uint32_t p2 = src.px(d2);
        uint32_t p3 = src.px(d3);
        q[0] = p0 | (p1 << 16);
        q[1] = p2 | (p3 << 16);
        q += 2;
    }
    for (; x <= b; x++) row[x] = src.px(d[x & 3]);
}

template <int EXT>
void span_linear(uint16_t *row, int a, int b, uint32_t t, uint32_t ax, const int32_t d16[4],
                 const uint16_t *lut0) {
    span4(row, a, b, lin_src<EXT>{ t, ax, lut0 }, d16);
}

template <int EXT>
void span_buffered(uint16_t *row, int a, int b, int cx,
                   const uint16_t *br, int br_lo, const uint16_t *bl, int bl_lo,
                   const int32_t d88[4], const uint16_t *lut0) {
    int xl1 = imin(b, cx - 1); // Left half: x < cx, |dx| = cx - x (walk the buffer backwards)
    if (a <= xl1) span4(row, a, xl1, buf_src<EXT, -1>{ &bl[cx - a - bl_lo], lut0 }, d88);
    int xr0 = imax(a, cx);     // Right half: x >= cx, |dx| = x - cx
    if (xr0 <= b) span4(row, xr0, b, buf_src<EXT, 1>{ &br[xr0 - cx - br_lo], lut0 }, d88);
}

// |dx| range [lo, hi] that row span [a, b] needs on one side of cx; false if none
inline bool side_range(int a, int b, int cx, bool right, int *lo, int *hi) {
    if (right) {
        if (b < cx) return false;
        *lo = imax(a, cx) - cx;
        *hi = b - cx;
    } else {
        if (a >= cx) return false;
        *lo = cx - imin(b, cx - 1);
        *hi = cx - a;
    }
    return true;
}

// Q8.8 index past the gradient end -> folded for REFLECT (REPEAT wraps by truncation)
template <int EXT>
inline uint16_t ext88(uint32_t t) {
    if (EXT == OE_UI_GRAD_EXTEND_REFLECT) {
        t &= 0x1FFFFu;
        return (uint16_t)((t & 0x10000u) ? (0x1FFFFu - t) : t);
    }
    if (EXT == OE_UI_GRAD_EXTEND_PAD) return (uint16_t)(t > 0xFFFFu ? 0xFFFFu : t);
    return (uint16_t)t;
}

// sqrt without libm: bit-trick reciprocal square root + 2 Newton steps (~1e-5 relative), multiplies
// only. Used at interpolation nodes, never per pixel.
inline float fast_sqrt(float x) {
    if (x <= 0.0f) return 0.0f;
    union { float f; uint32_t u; } v = { x };
    v.u = 0x5F375A86u - (v.u >> 1);
    float y = v.f;
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return x * y;
}

// Fill buf[m - lo] for m in [m0, m0 + n) by interpolating the raw Q8.8 index ua -> ub (exclusive)
template <int EXT>
inline void lerp_fill(uint16_t *buf, int at, int n, uint32_t ua, uint32_t ub) {
    // Q3 accumulator (CONE_STEP == 8): one add + shift per entry; uint32 wrap keeps REPEAT exact
    static_assert(CONE_STEP == 8, "lerp_fill steps in eighths");
    uint32_t du = ub - ua, acc = ua << 3;
    for (int k = 0; k < n; k++, acc += du) buf[at + k] = ext88<EXT>(acc >> 3);
}

// Radial: buf[m - lo] = Q8.8 index at |dx| = m, m in [lo, hi]. Distance is exact inside
// CONE_EXACT_R2 and at every CONE_STEP-th m beyond it, linear in between (the distance along a
// row is convex with curvature <= 1/r: < 0.2 px error there).
template <int EXT>
void radial_row(const setup_t *G, int dy, int lo, int hi, uint16_t *buf) {
    const float kf  = G->r_kf;
    const int   dy2 = dy * dy;
    auto u_at = [&](int m) { return (uint32_t)(fast_sqrt((float)(m * m + dy2)) * kf); };
    int m = lo;
    for (; m <= hi && m * m + dy2 < CONE_EXACT_R2; m++) buf[m - lo] = ext88<EXT>(u_at(m));
    if (m > hi) return;
    uint32_t ua = u_at(m);
    while (m <= hi) {
        if (EXT == OE_UI_GRAD_EXTEND_PAD && ua >= 0x10000u) { // Monotonic in m: the rest is the end
            for (; m <= hi; m++) buf[m - lo] = 0xFFFFu;
            return;
        }
        int n = imin(CONE_STEP, hi - m + 1);
        uint32_t ub = u_at(m + CONE_STEP);
        lerp_fill<EXT>(buf, m - lo, n, ua, ub);
        ua = ub;
        m += n;
    }
}

// Clockwise binary angle of (m, dy), m >= 0: 0 = +x, 16384 = +y (down). One divide.
inline uint32_t angle_exact(int m, int ay, bool neg) {
    if (m == 0 && ay == 0) return 0;
    uint32_t phi = (m >= ay) ? k_atan[((uint32_t)ay * 256u + (uint32_t)m / 2) / (uint32_t)m]
                             : (TURN / 4) - k_atan[((uint32_t)m * 256u + (uint32_t)ay / 2) / (uint32_t)ay];
    return neg ? (TURN - phi) & (TURN - 1) : phi;
}

// Offset from the start angle (0..65535) and its raw (unextended) Q8.8 index
inline uint32_t cone_diff(const setup_t *G, uint32_t th) { return (th - G->a_start) & (TURN - 1); }

template <int EXT>
inline uint16_t conical_t(const setup_t *G, uint32_t diff) {
    if (EXT == OE_UI_GRAD_EXTEND_PAD && diff > G->a_span) return diff < G->a_mid ? 0xFFFFu : 0;
    return ext88<EXT>((diff * G->a_k8) >> 8);
}

// Conical: exact angles near the centre and every CONE_STEP px beyond it; in between the index
// is interpolated, except across the start-angle seam or the PAD gap (exact per entry there).
template <int EXT>
void conical_row(const setup_t *G, int dy, int lo, int hi, bool left, uint16_t *buf) {
    const int  ay  = dy < 0 ? -dy : dy;
    const bool neg = dy < 0;
    auto diff_at = [&](int m) {
        uint32_t th = angle_exact(m, ay, neg);
        if (left) th = (TURN / 2 - th) & (TURN - 1); // Mirror about the vertical axis
        return cone_diff(G, th);
    };
    int m = lo;
    for (; m <= hi && m * m + dy * dy < CONE_EXACT_R2; m++) buf[m - lo] = conical_t<EXT>(G, diff_at(m));
    if (m > hi) return;
    uint32_t da = diff_at(m);
    while (m <= hi) {
        int n = imin(CONE_STEP, hi - m + 1);
        uint32_t db = diff_at(m + CONE_STEP);
        int32_t  dd = (int32_t)db - (int32_t)da;
        bool smooth = dd > -8192 && dd < 8192 &&                     // No seam inside
                      (EXT != OE_UI_GRAD_EXTEND_PAD || (da <= G->a_span && db <= G->a_span));
        if (smooth) {
            lerp_fill<EXT>(buf, m - lo, n, (da * G->a_k8) >> 8, (db * G->a_k8) >> 8);
        } else {
            for (int k = 0; k < n; k++) buf[m + k - lo] = conical_t<EXT>(G, diff_at(m + k));
        }
        da = db;
        m += n;
    }
}

template <int EXT>
void paint_buffered(const setup_t *G, uint16_t *row, int a, int b, int yy, const int32_t d88[4]) {
    int dy = yy - G->cy;
    int rlo = 0, rhi = -1, llo = 0, lhi = -1;
    bool has_r = side_range(a, b, G->cx, true, &rlo, &rhi);
    bool has_l = side_range(a, b, G->cx, false, &llo, &lhi);
    const uint16_t *bufr = s_row_r, *bufl = s_row_l;
    int br_lo = rlo, bl_lo = llo;
    if (G->dir == OE_UI_GRAD_DIR_RADIAL) {
        // |dx| is all that matters: one buffer covers both halves
        int lo = has_r ? rlo : llo, hi = has_r ? rhi : lhi;
        if (has_r && has_l) { lo = imin(rlo, llo); hi = imax(rhi, lhi); }
        radial_row<EXT>(G, dy, lo, hi, s_row_r);
        bufl  = s_row_r;
        br_lo = bl_lo = lo;
    } else {
        if (has_r) conical_row<EXT>(G, dy, rlo, rhi, false, s_row_r);
        if (has_l) conical_row<EXT>(G, dy, llo, lhi, true, s_row_l);
    }
    span_buffered<EXT>(row, a, b, G->cx, bufr, br_lo, bufl, bl_lo, d88, G->lut0);
}

void paint_span(const setup_t *G, uint16_t *row, int a, int b, int yy) {
    if (a > b) return;
    const uint8_t *br = k_bayer4[yy & 3];
    int32_t d16[4] = { 0, 0, 0, 0 }, d88[4] = { 0, 0, 0, 0 };
    if (G->amp) {
        for (int k = 0; k < 4; k++) {
            d88[k] = (2 * (int32_t)br[k] + 1) * G->amp * 8; // (b + 1/2) / 16 * amp entries, Q8.8
            d16[k] = d88[k] * 256;
        }
    }
    const uint16_t *lut0 = G->lut0;

    if (G->dir == OE_UI_GRAD_DIR_RADIAL || G->dir == OE_UI_GRAD_DIR_CONICAL) {
        switch (G->extend) {
            case OE_UI_GRAD_EXTEND_REPEAT:  paint_buffered<OE_UI_GRAD_EXTEND_REPEAT>(G, row, a, b, yy, d88); break;
            case OE_UI_GRAD_EXTEND_REFLECT: paint_buffered<OE_UI_GRAD_EXTEND_REFLECT>(G, row, a, b, yy, d88); break;
            default:                        paint_buffered<OE_UI_GRAD_EXTEND_PAD>(G, row, a, b, yy, d88); break;
        }
        return;
    }

    // Linear family
    int64_t t_a = G->c + G->ay * yy + G->ax * a;
    if (G->ax == 0) { // Constant along the row (vertical gradients): 4-pixel dither pattern
        uint16_t p[4];
        int32_t base;
        if (G->extend == OE_UI_GRAD_EXTEND_PAD) {
            base = (int32_t)(t_a < 0 ? 0 : (t_a > T16_MAX ? T16_MAX : t_a));
        } else {
            base = (int32_t)(uint32_t)t_a;
        }
        for (int k = 0; k < 4; k++) {
            int v = (int32_t)((uint32_t)base + (uint32_t)d16[k]) >> 16;
            switch (G->extend) {
                case OE_UI_GRAD_EXTEND_REPEAT:  v = fold<OE_UI_GRAD_EXTEND_REPEAT>(v); break;
                case OE_UI_GRAD_EXTEND_REFLECT: v = fold<OE_UI_GRAD_EXTEND_REFLECT>(v); break;
                default: break;
            }
            p[k] = lut0[v];
        }
        fill_pattern(row, a, b, p);
        return;
    }
    if (G->extend == OE_UI_GRAD_EXTEND_REPEAT) {
        span_linear<OE_UI_GRAD_EXTEND_REPEAT>(row, a, b, (uint32_t)t_a, (uint32_t)G->ax, d16, lut0);
        return;
    }
    if (G->extend == OE_UI_GRAD_EXTEND_REFLECT) {
        span_linear<OE_UI_GRAD_EXTEND_REFLECT>(row, a, b, (uint32_t)t_a, (uint32_t)G->ax, d16, lut0);
        return;
    }
    // PAD: solid end colours outside [0, 1], ramp inside (two divides per row, none per pixel)
    int64_t ax = G->ax;
    int64_t lo_n, hi_n; // Pixels from `a` to the first / last in-range pixel
    if (ax > 0) {
        lo_n = t_a >= 0 ? 0 : (-t_a + ax - 1) / ax;
        hi_n = t_a > T16_MAX ? -1 : (T16_MAX - t_a) / ax;
    } else {
        lo_n = t_a <= T16_MAX ? 0 : (t_a - T16_MAX + (-ax) - 1) / (-ax);
        hi_n = t_a < 0 ? -1 : t_a / (-ax);
    }
    int lo = (int)(a + (lo_n > b - a + 1 ? b - a + 1 : lo_n));
    int hi = (int)(hi_n < 0 ? a - 1 : (a + hi_n > b ? b : a + hi_n));
    uint16_t before = ax > 0 ? lut0[0] : lut0[LUT_N - 1];
    uint16_t after  = ax > 0 ? lut0[LUT_N - 1] : lut0[0];
    if (hi < lo) { // Whole span outside the ramp
        oe_simd_fill_u16(&row[a], (ax > 0) == (t_a < 0) ? before : after, (size_t)(b - a + 1));
        return;
    }
    if (lo > a) oe_simd_fill_u16(&row[a], before, (size_t)(lo - a));
    span_linear<OE_UI_GRAD_EXTEND_PAD>(row, lo, hi, (uint32_t)(t_a + ax * (lo - a)), (uint32_t)ax, d16, lut0);
    if (hi < b) oe_simd_fill_u16(&row[hi + 1], after, (size_t)(b - hi));
}

inline void solid_span(uint16_t *row, int a, int b, const oe_gfx_rect_t *clip, uint16_t c) {
    a = imax(a, clip->x0);
    b = imin(b, clip->x1);
    if (a <= b) oe_simd_fill_u16(&row[a], c, (size_t)(b - a + 1));
}

} // namespace

int oe_ui_grad_extra_bands(const oe_ui_grad_t *g) {
    if (!g || g->stops_count == 0) return 0;
    if (g->dir == OE_UI_GRAD_DIR_RADIAL) return 1;  // ~1.8x a solid clear per pixel (measured)
    if (g->dir == OE_UI_GRAD_DIR_CONICAL) return 2; // ~3.1x
    return 0;                                       // Linear family: ~1.05x
}

void oe_ui_set_bg_grad(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const oe_ui_grad_t *grad) {
    if (!ctx || !obj || obj->style.grad == grad) return;
    obj->style.grad = grad;
    if (obj == ctx->active_screen) oe_ui_invalidate_all(ctx);
    else oe_ui_invalidate(ctx, obj);
}

void oe_ui_grad_fill_rrect(oe_gfx_surface_t *s, const oe_ui_grad_t *g, int x, int y, int w, int h,
                           int radius, oe_ui_color_t border, bool has_border,
                           const oe_gfx_rect_t *clip) {
    if (!s || !s->px || !g || w <= 0 || h <= 0) return;
    oe_gfx_rect_t cl = { 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(s->height - 1) };
    if (clip) {
        cl.x0 = (int16_t)imax(cl.x0, clip->x0); cl.y0 = (int16_t)imax(cl.y0, clip->y0);
        cl.x1 = (int16_t)imin(cl.x1, clip->x1); cl.y1 = (int16_t)imin(cl.y1, clip->y1);
    }
    int x0 = imax(cl.x0, x), x1 = imin(cl.x1, x + w - 1);
    int y0 = imax(cl.y0, y), y1 = imin(cl.y1, y + h - 1);
    if (x0 > x1 || y0 > y1) return;

    setup_t G;
    if (!setup(&G, g, x, y, w, h)) return;
    uint16_t border_be = oe_rgb565_be(border.r, border.g, border.b);

    // Same integer rounded-rect geometry as oe_ui_render's draw_rrect_styled
    int r = imin(radius, imin(w / 2, h / 2));
    if (r < 0) r = 0;
    int r2 = r * r, ri = r > 1 ? r - 1 : 0, ri2 = ri * ri;
    for (int yy = y0; yy <= y1; yy++) {
        uint16_t *row = &s->px[yy * OE_DISP_W];
        bool in_top = yy < y + r, in_bot = yy > y + h - 1 - r;
        int lx = x, rx = x + w - 1;      // Outer extent of this row
        int glx = lx, grx = rx;          // Gradient (inner) extent
        if (in_top || in_bot) {
            int dy  = yy - (in_top ? y + r : y + h - 1 - r);
            int dy2 = dy * dy;
            int dxo = r;
            while (dxo > 0 && dxo * dxo + dy2 > r2) dxo--;
            lx = x + r - dxo;
            rx = x + w - 1 - r + dxo;
            glx = lx; grx = rx;
            if (has_border) {
                int dxi = ri;
                while (dxi > 0 && dxi * dxi + dy2 > ri2) dxi--;
                glx = x + r - dxi;
                grx = x + w - 1 - r + dxi;
            }
        } else if (has_border) {
            glx = lx + 1;
            grx = rx - 1;
        }
        if (has_border && (yy == y || yy == y + h - 1)) {
            solid_span(row, lx, rx, &cl, border_be);
            continue;
        }
        if (has_border) {
            solid_span(row, lx, glx - 1, &cl, border_be);
            solid_span(row, grx + 1, rx, &cl, border_be);
        }
        paint_span(&G, row, imax(glx, cl.x0), imin(grx, cl.x1), yy);
    }
}

#endif // OE_UI_GRADIENTS
