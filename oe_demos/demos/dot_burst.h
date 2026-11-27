// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// dot_burst.h - "BURST SPHERE" engine for the dot-cube demo (Mode 1), shared with the host
// preview renderer (tools/dot_burst_video.cpp).
//
// 3,456 shaded "bobs" (lit ball sprites with a specular hot spot and a dark rim) morph through
// CUBE -> SPHERE -> TORUS on a seamless 12 s loop. Each shape breathes with a travelling ripple;
// every 4 s the dots detonate outward from a moving epicentre with comet tails, a shockwave ring
// and a flash across the background, and the cloud snaps (with overshoot) into the next shape.
// Colours cycle on cosine palettes, far dots sink into fog, the camera rolls and punches in.
//
// Per frame (no sqrtf, no integer / or % per dot or per pixel):
//   1. stage_dots() (core 1 on the board, pipelined one frame ahead): each dot -> one packed
//      32-bit record + a depth key, counted per (strip, depth). Shape blend, burst and ease curves
//      come from 256-entry LUTs; perspective, fog level and depth bucket from a 256-entry Z LUT.
//      Dots of a shape at rest that face away are culled; comet tails add two ghost records for
//      every other flying dot.
//      The frame's colour LUTs (background, tones) are built there too, into a staging copy.
//   2. stage_finish() (core 0): copies the colour LUTs into SRAM, then a counting sort scatters the records
//      into the SRAM pool strip-major, far-to-near: each 32-row strip is one contiguous,
//      painter-ordered run (4 bytes per entry, no linked lists).
//   3. fill_band(): the background is a radial LUT indexed by r^2 >> 8 (stepped incrementally, two
//      dither phases, two pixels per 32-bit store); it carries the glow, the flash and the shockwave
//      rings. Sprites are branch-free row spans of level -> colour lookups (no read-modify-write).
//
// Portable C++ (no ESP-IDF): the caller supplies the buffers (see Buffers / Engine::bind()).
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace dotburst {

static constexpr int   SCREEN     = 466;
static constexpr int   GRID       = 24;                   // 24x24 per cube face
static constexpr int   ND         = 6 * GRID * GRID;      // 3,456 dots
static constexpr int   MAX_REC    = ND * 2;               // dots + comet ghosts
static constexpr int   NSTRIP     = 16;                   // row strips (default: the CO5300 circle bands)
static constexpr int   NDEPTH     = 32;                   // painter buckets
static constexpr int   NHUE       = 4;                    // 3 shape hues + spark
static constexpr int   NTONE      = NHUE * 16;            // hue x 16 depth levels
static constexpr int   NSPR       = 8;
static constexpr int   SPR_MAXD   = 11;
static constexpr int   SPR_BYTES  = 4 + 9 + 16 + 25 + 36 + 49 + 81 + 121;   // 341
static constexpr int   BG_N       = 428;                  // (233^2 * 2) >> 8 = 424
static constexpr float LOOP_S     = 12.0f;
static constexpr float SEG_S      = 4.0f;
static constexpr float TWO_PI_F   = 6.28318530718f;

struct Pos   { int16_t x, y, z; };                         // Q12 (4096 = 1.0)
struct Dir   { int8_t x, y, z; uint8_t jit; };             // unit radial * 127, burst jitter
struct Aux   { uint8_t delay, phase, hue, size; int8_t nx, ny, nz, pad; };   // per dot and shape

// Sprite tables: built once into the engine, copied into Hot every frame (the SRAM arena is
// shared with Mode 0 and the other demos, so Hot never keeps anything across frames).
struct SprTab {
    uint8_t  spr[SPR_BYTES + 3];                           // sprite levels 0..15, D x D each
    uint16_t spr_off[NSPR];
    uint8_t  spr_d[NSPR];
    uint8_t  span[NSPR][SPR_MAXD][2];                      // opaque [a, b) per sprite row
};

// Everything fill_band() reads per pixel: lives in internal SRAM next to the pool.
struct Hot {
    uint16_t bg[2][BG_N];                                  // two dither phases
    uint16_t tone[NTONE * 16];                             // [tone][level] big-endian RGB565
    SprTab   st;
    int32_t  strip_beg[NSTRIP + 1];
};

// Buffers the caller provides. rec/key are double-buffered so stage_dots(buf) for the next frame
// can run while fill_band() streams the current one.
struct Buffers {
    Pos      *pos;      // [3][ND]          PSRAM ok
    Dir      *dir;      // [ND]             PSRAM ok
    Aux      *aux;      // [3][ND]          PSRAM ok
    uint32_t *rec[2];   // [MAX_REC]        PSRAM ok
    uint8_t  *key[2];   // [MAX_REC]        PSRAM ok
    Hot      *hot;      //                  internal SRAM
    uint32_t *pool;     // [pool_cap]       internal SRAM
    int       pool_cap;
};

// Packed record: x[0..8] y[9..17] tone[18..23] sprite[24..26]  (x, y = sprite top-left)
static inline uint32_t pack(int x, int y, int tone, int spr) {
    return (uint32_t)x | ((uint32_t)y << 9) | ((uint32_t)tone << 18) | ((uint32_t)spr << 24);
}

struct Frame {
    float t;                                               // loop time 0..12
    int   seg;                                             // 0 cube->sphere, 1 sphere->torus, 2 torus->cube
    float p;                                               // 0..1 within the segment
    float boom;                                            // global burst envelope 0..1
    float flash;                                           // background / dot flash 0..1
    int   nrec;                                            // records written
    int   total;                                           // pool slots they need
    int   drops;                                           // records dropped (pool full)
    int   culled;                                          // back-facing dots skipped
};

// Row strips the sort bins into. Matching them to the stream's bands means each sprite is
// visited by one band (two when it straddles). These are the CO5300 circle-stream band heights
// (oe_co5300.cpp init_circle_bands); any heights >= 11 rows that sum to 466 are correct.
static const uint8_t k_band_h[NSTRIP] = { 22, 26, 28, 30, 32, 32, 32, 32, 32, 32, 32, 32, 30, 28, 26, 20 };

class Engine {
public:
    // ---- static tables (built once; read by stage_dots, PSRAM is fine) ----
    uint8_t  row_strip[SCREEN];
    float    lut_burst[256], lut_morph[256], lut_sin[256];
    float    z_persp[256];
    uint8_t  z_key[256], z_light[256];
    uint8_t  size_spr[64];                                 // pixel diameter * 4 -> sprite
    uint8_t  spr_d[NSPR];
    SprTab   spr_master;

    // ---- per stage buffer ----
    uint16_t cnt[2][NSTRIP * NDEPTH];
    Frame    frs[2] {};
    Frame    fr {};                                        // the frame last finished (shown)
    int      n_pool = 0;

    Buffers  b {};
    // Colour LUTs staged per buffer by stage_dots(); stage_finish() copies them into Hot
    uint16_t bg_stage[2][2][BG_N];
    uint16_t tone_stage[2][NTONE * 16];

    void bind(const Buffers &bufs) { b = bufs; }

    // ------------------------------------------------------------------------------------------
    // Build: shapes, per-dot attributes, sprites and LUTs (init only; sqrtf/atan2f are fine here)
    // ------------------------------------------------------------------------------------------
    void build() {
        for (int s = 0, y = 0; s < NSTRIP; s++)
            for (int k = 0; k < k_band_h[s] && y < SCREEN; k++) row_strip[y++] = (uint8_t)s;
        build_sprites();
        build_luts();
        uint32_t rng = 20261018u;                          // mulberry32 seed of the original spec
        auto rnd = [&rng]() {
            rng += 0x6D2B79F5u;
            uint32_t t = rng;
            t = (t ^ (t >> 15)) * (1u | t);
            t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
            return (float)(t ^ (t >> 14)) * (1.0f / 4294967296.0f);
        };
        // Burst epicentres per segment (unit vectors): top-left-front, right, bottom-back
        const float ep[3][3] = { { -0.48f, -0.70f, -0.53f }, { 0.92f, 0.10f, -0.38f }, { -0.20f, 0.86f, 0.47f } };
        int i = 0;
        const float inv = 1.0f / (float)(GRID - 1);
        for (int f = 0; f < 6; f++) {
            const float sgn = (f & 1) ? -1.0f : 1.0f;
            const int axis = f >> 1, o0 = (axis == 0) ? 1 : 0, o1 = (axis == 2) ? 1 : 2;
            for (int a = 0; a < GRID; a++) {
                for (int c = 0; c < GRID; c++, i++) {
                    float u = (float)a * inv * 2.0f - 1.0f, v = (float)c * inv * 2.0f - 1.0f;
                    float h[3]; h[axis] = sgn; h[o0] = u; h[o1] = v;
                    float fn[3] = { 0, 0, 0 }; fn[axis] = sgn;
                    // Shape 0: cube (half size 1.02)
                    set_pos(0, i, h[0] * 1.02f, h[1] * 1.02f, h[2] * 1.02f);
                    // Shape 1: spherified cube -> near-uniform sphere, R = 1.62
                    float x = h[0], y = h[1], z = h[2];
                    float sx = x * sqrtf(1.0f - y * y * 0.5f - z * z * 0.5f + y * y * z * z / 3.0f);
                    float sy = y * sqrtf(1.0f - z * z * 0.5f - x * x * 0.5f + z * z * x * x / 3.0f);
                    float sz = z * sqrtf(1.0f - x * x * 0.5f - y * y * 0.5f + x * x * y * y / 3.0f);
                    const float R = 1.62f;
                    set_pos(1, i, sx * R, sy * R, sz * R);
                    // Shape 2: torus by the sphere point's angles (longitude -> ring, latitude -> tube),
                    // axis along Y: the camera's elevation peaks over the torus segment
                    float lon = atan2f(sz, sx);
                    float lat = asinf(fmaxf(-1.0f, fminf(1.0f, sy)));
                    float tube = lat * 2.0f;
                    const float RM = 1.22f, RT = 0.52f;
                    float ring = RM + RT * cosf(tube);
                    set_pos(2, i, ring * cosf(lon), RT * sinf(tube), ring * sinf(lon));
                    const float tn[3] = { cosf(tube) * cosf(lon), sinf(tube), cosf(tube) * sinf(lon) };

                    Dir &d = b.dir[i];
                    d.x = (int8_t)lrintf(sx * 127.0f); d.y = (int8_t)lrintf(sy * 127.0f); d.z = (int8_t)lrintf(sz * 127.0f);
                    d.jit = (uint8_t)(40 + (int)(rnd() * 215.0f));           // 0.27..1.0 of the burst radius

                    float rj[3] = { rnd(), rnd(), rnd() }, rs = rnd();
                    const float *nrm[3] = { fn, nullptr, tn };
                    const float sn[3] = { sx, sy, sz };
                    nrm[1] = sn;
                    for (int s = 0; s < 3; s++) {
                        Aux &ax = b.aux[s * ND + i];
                        float dd = 1.0f - (sx * ep[s][0] + sy * ep[s][1] + sz * ep[s][2]); // 0..2
                        ax.delay = (uint8_t)fminf(255.0f, (dd * 0.5f * 0.78f + rj[s] * 0.22f) * 255.0f);
                        ax.size  = (uint8_t)(170 + (int)(rs * 85.0f));                     // 0.67..1.0
                        ax.nx = (int8_t)lrintf(nrm[s][0] * 127.0f);
                        ax.ny = (int8_t)lrintf(nrm[s][1] * 127.0f);
                        ax.nz = (int8_t)lrintf(nrm[s][2] * 127.0f);
                        ax.pad = 0;
                    }
                    // Ripple phases and hue bands per shape
                    float fr0 = fmaxf(fabsf(u), fabsf(v));                                 // face rings
                    b.aux[0 * ND + i].phase = (uint8_t)((int)(fr0 * 384.0f) & 255);
                    b.aux[0 * ND + i].hue   = (uint8_t)axis;
                    b.aux[1 * ND + i].phase = (uint8_t)((int)((lon * 3.0f + lat * 5.0f) * 40.74f) & 255);
                    b.aux[1 * ND + i].hue   = (uint8_t)((int)((lat + 1.5708f) * 2.865f) % 3); // init only
                    b.aux[2 * ND + i].phase = (uint8_t)((int)(lon * 6.0f * 40.74f) & 255);
                    b.aux[2 * ND + i].hue   = (uint8_t)((int)((lon * 1.5f + tube) * 0.9549f + 30.0f) % 3);
                }
            }
        }
    }

    // One-shot (host tool, first frame): stage_dots + stage_finish on buffer 0
    void project(float t, float spin_x, float spin_y) {
        stage_dots(t, spin_x, spin_y, 0);
        stage_finish(0);
    }

    // ------------------------------------------------------------------------------------------
    // Stage 1: project every dot for loop time t into rec/key/cnt[buf]. Touches nothing that
    // fill_band() reads, so it can run on the other core while the previous frame streams.
    // ------------------------------------------------------------------------------------------
    void stage_dots(float t, float spin_x, float spin_y, int buf) {
        Frame &F = frs[buf];
        t = wrap_loop(t);
        F.t = t;
        F.seg = (t < SEG_S) ? 0 : ((t < 2.0f * SEG_S) ? 1 : 2);
        F.p = (t - SEG_S * (float)F.seg) * (1.0f / SEG_S);
        const float p = F.p;
        const int A = F.seg, B = (F.seg == 2) ? 0 : F.seg + 1;

        // Global envelopes: burst window p 0.50..0.96, per-dot tau = (p - 0.5 - delay*0.12) / 0.34
        F.boom  = lut(lut_burst, (p - 0.50f) * (1.0f / 0.34f));
        const float since = p - 0.50f;
        F.flash = (since >= 0.0f) ? expf(-since * 14.0f) : 0.0f;
        const float settle = smooth01((p - 0.50f) * (1.0f / 0.46f));   // spin kick 0..1 per burst

        // Camera: seamless 12 s loop (base spin 2 turns, + 1/3 turn per burst), roll + dolly punch
        const float ang = TWO_PI_F * t * (1.0f / LOOP_S);
        const float ay = 2.0f * ang + (TWO_PI_F / 3.0f) * ((float)F.seg + settle) + spin_y;
        const float ax = 0.55f + 0.35f * sinf(ang - 3.665f) + spin_x;  // steepest over the torus
        const float az = 0.22f * sinf(2.0f * ang) + 0.55f * sinf(3.14159265f * settle) * (1.0f - settle);
        float M[9];
        rot_yxz(ax, ay, az, M);
        const float zoom = 88.0f * (1.0f + 0.10f * F.boom - 0.05f * F.flash);

        // Ripple: amplitude rides down during flight; speed 1.5 cycles/s
        const int   tq      = (int)(t * 384.0f) & 255;
        const float rip_a   = 0.075f;
        const float inv_q   = 1.0f / 4096.0f;
        const float burst_r = 1.30f / 150.0f;              // jit/150 -> 0.27..1.0 * 1.30
        const float cull_z  = 0.30f * 127.0f;              // normal.z (int8 scale) facing away
        const Pos *PA = b.pos + A * ND, *PB = b.pos + B * ND;
        const Aux *XA = b.aux + A * ND, *XB = b.aux + B * ND;
        uint32_t *rec = b.rec[buf];
        uint8_t  *key = b.key[buf];
        uint16_t *C   = cnt[buf];
        const int cap = b.pool_cap;

        memset(C, 0, sizeof(cnt[0]));
        int nrec = 0, total = 0, drops = 0, culled = 0;
        const bool in_burst = (p >= 0.50f);

        for (int i = 0; i < ND; i++) {
            const Aux &xa = XA[i];
            float w = 0.0f, bo = 0.0f;
            int   ti = 0;
            if (in_burst) {
                float tau = (p - 0.50f - (float)xa.delay * (0.12f / 255.0f)) * (1.0f / 0.34f);
                ti = (tau <= 0.0f) ? 0 : ((tau >= 1.0f) ? 255 : (int)(tau * 255.0f));
                w  = lut_morph[ti];
                bo = lut_burst[ti];
            }
            // Cull back-facing dots of a shape at rest (the front surface hides them)
            if (bo < 0.02f && (w <= 0.0f || w >= 0.97f)) {
                const Aux &xn = (w <= 0.0f) ? xa : XB[i];
                float nZ = M[6] * (float)xn.nx + M[7] * (float)xn.ny + M[8] * (float)xn.nz;
                if (nZ > cull_z) { culled++; continue; }
            }
            const Dir &d  = b.dir[i];
            float px = (float)PA[i].x * inv_q, py = (float)PA[i].y * inv_q, pz = (float)PA[i].z * inv_q;
            float rip = lut_sin[(xa.phase + tq) & 255];
            int   hue = xa.hue;
            if (w != 0.0f) {
                const Aux &xb = XB[i];
                float qx = (float)PB[i].x * inv_q, qy = (float)PB[i].y * inv_q, qz = (float)PB[i].z * inv_q;
                px += (qx - px) * w; py += (qy - py) * w; pz += (qz - pz) * w;
                float rb = lut_sin[(xb.phase + tq) & 255];
                rip += (rb - rip) * (w > 1.0f ? 1.0f : w);
                if (w > 0.5f) hue = xb.hue;
            }
            const float dx = (float)d.x * (1.0f / 127.0f), dy = (float)d.y * (1.0f / 127.0f), dz = (float)d.z * (1.0f / 127.0f);
            const float fly = bo * burst_r * (float)d.jit;
            const float rad = fly + rip * rip_a * (1.0f - bo);
            px += dx * rad; py += dy * rad; pz += dz * rad;

            float X = M[0] * px + M[1] * py + M[2] * pz;
            float Y = M[3] * px + M[4] * py + M[5] * pz;
            float Z = M[6] * px + M[7] * py + M[8] * pz;
            int iz = zi(Z);
            float pr = z_persp[iz] * zoom;
            // diameter in px: world radius ~0.043 * size, shrinking to sparks while flying
            float diam = pr * 0.086f * (float)xa.size * (1.0f / 255.0f) * (1.0f - 0.22f * bo);
            int si = (int)(diam * 4.0f); si = (si > 63) ? 63 : si;
            int spr = size_spr[si];
            if (bo > 0.02f && spr > 4) spr = 4;                // flying: at most 6 px (sparks)
            int n = emit(rec, key, C, nrec, 233.0f + X * pr, 233.0f + Y * pr, spr, hue * 16 + z_light[iz],
                         z_key[iz], total, cap);
            nrec++;
            if (n >= 0) total += n; else drops++;

            // Comet tails: two ghosts behind every fourth flying dot, while the pool has headroom
            // for the dots still to come
            if (bo > 0.06f && !(i & 3) && ti > 4 && total + 4 < cap - ((ND - i) * 5 >> 2)) {
                float dX = M[0] * dx + M[1] * dy + M[2] * dz;
                float dY = M[3] * dx + M[4] * dy + M[5] * dz;
                float dZ = M[6] * dx + M[7] * dy + M[8] * dz;
                float vel = (bo - lut_burst[ti - 4]) * burst_r * (float)d.jit * 1.6f;  // trail length
                for (int g = 1; g <= 2; g++) {
                    float k = vel * (float)g;
                    float gX = X - dX * k, gY = Y - dY * k, gZ = Z - dZ * k;
                    int gz = zi(gZ);
                    float gp = z_persp[gz] * zoom;
                    int gs = spr - 1 - g; gs = (gs < 0) ? 0 : gs;
                    int gl = z_light[gz] - 3 * g; gl = (gl < 0) ? 0 : gl;
                    int gn = emit(rec, key, C, nrec, 233.0f + gX * gp, 233.0f + gY * gp, gs, 3 * 16 + gl,
                                  z_key[gz], total, cap);
                    nrec++;
                    if (gn >= 0) total += gn; else drops++;
                }
            }
        }
        F.nrec = nrec; F.total = total; F.drops = drops; F.culled = culled;

        // This frame's colours (background first: it sets the fog colour)
        float bg_core[3];
        build_bg_lut(F, t, bg_core, bg_stage[buf][0], bg_stage[buf][1]);
        build_tone_lut(F, t, A, B, bg_core, tone_stage[buf]);
    }

    // ------------------------------------------------------------------------------------------
    // Stage 2 (the core that streams, before streaming): colour LUTs into SRAM, sort into the pool.
    // ------------------------------------------------------------------------------------------
    void stage_finish(int buf) {
        fr = frs[buf];
        b.hot->st = spr_master;
        memcpy(b.hot->bg, bg_stage[buf], sizeof(b.hot->bg));
        memcpy(b.hot->tone, tone_stage[buf], sizeof(b.hot->tone));

        // Prefix sums (strip-major, far -> near) and stable scatter into the pool
        uint16_t *C = cnt[buf];
        int32_t *sb = b.hot->strip_beg;
        int off = 0;
        for (int s = 0; s < NSTRIP; s++) {
            sb[s] = off;
            for (int k = 0; k < NDEPTH; k++) {
                int c = C[s * NDEPTH + k];
                C[s * NDEPTH + k] = (uint16_t)off;
                off += c;
            }
        }
        sb[NSTRIP] = off;
        n_pool = off;
        const uint32_t *rec = b.rec[buf];
        const uint8_t  *key = b.key[buf];
        uint32_t *pool = b.pool;
        for (int r = 0, n = fr.nrec; r < n; r++) {
            int k = key[r];
            if (k == 0xFF) continue;
            uint32_t pk = rec[r];
            int y = (int)((pk >> 9) & 0x1FFu), dm = spr_d[(pk >> 24) & 7u];
            int s0 = row_strip[y], s1 = row_strip[y + dm - 1];
            pool[C[s0 * NDEPTH + k]++] = pk;
            if (s1 != s0) pool[C[s1 * NDEPTH + k]++] = pk;   // sprites <= 11 px straddle <= 2 strips
        }
    }

    // Whole frame into a 466x466 buffer, one full-width band per strip (host tool and tests)
    void fill_frame(uint16_t *fb) const {
        for (int s = 0, y = 0; s < NSTRIP; y += k_band_h[s], s++) fill_band(fb + y * SCREEN, 0, y, SCREEN, k_band_h[s]);
    }

    // ------------------------------------------------------------------------------------------
    // Band fill: background LUT + sprites. dst is w*h big-endian RGB565 at (x0, y0); x0 and w even.
    // Rows must be one strip (k_band_h): a band spanning two strips would paint the second strip's
    // far sprites over the first strip's near ones where they straddle.
    // ------------------------------------------------------------------------------------------
    __attribute__((always_inline)) inline void fill_band(uint16_t *__restrict dst, int x0, int y0, int w, int h) const {
        const Hot *__restrict H = b.hot;
        // Background at 4-px granularity: one LUT lookup per absolute 4-pixel group (x = 4g..4g+3,
        // r^2 sampled at its centre and stepped group to group), two 32-bit stores; the two
        // dither phases alternate by group and by row. Groups are absolute, so bands of any
        // x0 / width tile seamlessly. The gradient is smooth, so the 4-px steps are invisible.
        const int x1b = x0 + w;
        for (int r = 0; r < h; r++) {
            const int y = y0 + r, dy = y - 233;
            int g = x0 >> 2;
            int dx = 4 * g + 2 - 233;
            int r2 = dx * dx + dy * dy;
            uint32_t *o = (uint32_t *)(dst + r * w);
            int x = x0;
            if (x & 2) {                                   // leading half group
                const uint32_t v = H->bg[(g ^ y) & 1][r2 >> 8];
                *o++ = v | (v << 16);
                x += 2; g++;
                r2 += 8 * dx + 16; dx += 4;
            }
            const uint16_t *la = H->bg[(g ^ y) & 1], *lb = H->bg[((g ^ y) & 1) ^ 1];
            for (; x + 8 <= x1b; x += 8, o += 4) {        // two groups per iteration
                const uint32_t va = la[r2 >> 8];
                r2 += 8 * dx + 16; dx += 4;
                const uint32_t vb = lb[r2 >> 8];
                r2 += 8 * dx + 16; dx += 4;
                const uint32_t pa = va | (va << 16), pb = vb | (vb << 16);
                o[0] = pa; o[1] = pa; o[2] = pb; o[3] = pb;
            }
            if (x + 4 <= x1b) {                            // one more full group
                const uint32_t va = la[r2 >> 8], pa = va | (va << 16);
                o[0] = pa; o[1] = pa; o += 2;
                x += 4;
                r2 += 8 * dx + 16; dx += 4;
                la = lb;
            }
            if (x < x1b) {                                 // trailing half group
                const uint32_t v = la[r2 >> 8 < BG_N ? r2 >> 8 : BG_N - 1];
                *o = v | (v << 16);
            }
        }
#ifdef DOTBURST_PROF
        DOTBURST_PROF(0);
#endif
        // Sprites, in painter order per strip
        const int st0 = row_strip[y0], st1 = row_strip[y0 + h - 1];
        const int x1 = x0 + w, y1 = y0 + h;
        const uint32_t *pool = b.pool;
        for (int st = st0; st <= st1; st++) {
            const uint32_t *pp = pool + H->strip_beg[st], *pe = pool + H->strip_beg[st + 1];
            for (; pp < pe; pp++) {
                const uint32_t pk = *pp;
                const int sx = (int)(pk & 0x1FFu), sy = (int)((pk >> 9) & 0x1FFu);
                const int si = (int)((pk >> 24) & 7u), D = H->st.spr_d[si];
                if (sx + D <= x0 || sx >= x1 || sy + D <= y0 || sy >= y1) continue;
                const uint16_t *pal = H->tone + ((pk >> 18) & 63u) * 16;
                const int ry0 = (sy < y0) ? y0 - sy : 0, ry1 = (sy + D > y1) ? y1 - sy : D;
                const uint8_t *srow = H->st.spr + H->st.spr_off[si] + ry0 * D;
                const uint8_t (*span)[2] = H->st.span[si];
                uint16_t *o = dst + (sy + ry0 - y0) * w + (sx - x0);
                int rx0 = 0, rx1 = D;                            // x clipping (rare: top/bottom bands)
                if (sx < x0) rx0 = x0 - sx;
                if (sx + D > x1) rx1 = x1 - sx;
                for (int ry = ry0; ry < ry1; ry++, o += w, srow += D) {
                    int a = span[ry][0], e = span[ry][1];
                    if (a < rx0) a = rx0;
                    if (e > rx1) e = rx1;
#ifdef DOTBURST_COUNT
                    DOTBURST_COUNT(e - a);
#endif
                    span_copy(o + a, srow + a, pal, e - a);
                }
            }
        }
    }

private:
    // One pixel per iteration: GCC turns this into a zero-overhead `loop` of 6 instructions
    // (unrolling by two measured slower on the board: 4.4 -> 5.2+ ms of sprites per frame)
    static __attribute__((always_inline)) inline void span_copy(uint16_t *__restrict d, const uint8_t *__restrict s,
                                                                const uint16_t *__restrict pal, int n) {
        for (int i = 0; i < n; i++) d[i] = pal[s[i]];
    }

    static float wrap_loop(float t) {
        if (t >= 0.0f && t < LOOP_S) return t;
        t = fmodf(t, LOOP_S);
        return (t < 0.0f) ? t + LOOP_S : t;
    }
    static float smooth01(float x) { x = x < 0 ? 0 : (x > 1 ? 1 : x); return x * x * (3.0f - 2.0f * x); }
    static float lut(const float *l, float x) {
        int i = (x <= 0.0f) ? 0 : ((x >= 1.0f) ? 255 : (int)(x * 255.0f));
        return l[i];
    }
    static int zi(float Z) {                               // Z in [-4, 4) -> 0..255
        int i = (int)((Z + 4.0f) * 32.0f);
        return (i < 0) ? 0 : ((i > 255) ? 255 : i);
    }
    void set_pos(int s, int i, float x, float y, float z) {
        Pos &p = b.pos[s * ND + i];
        p.x = (int16_t)lrintf(x * 4096.0f); p.y = (int16_t)lrintf(y * 4096.0f); p.z = (int16_t)lrintf(z * 4096.0f);
    }

    // Writes record r; returns the pool slots it takes (0 off-screen, -1 dropped: pool full)
    int emit(uint32_t *rec, uint8_t *key, uint16_t *C, int r, float sxf, float syf, int spr, int tone,
             int k, int total, int cap) const {
        const int D = spr_d[spr];
        int sx = (int)sxf - (D >> 1), sy = (int)syf - (D >> 1);
        if (sx < 0 || sy < 0 || sx > SCREEN - D || sy > SCREEN - D) { key[r] = 0xFF; return 0; }
        const int s0 = row_strip[sy], s1 = row_strip[sy + D - 1], n = s1 - s0 + 1;
        if (total + n > cap) { key[r] = 0xFF; return -1; }
        rec[r] = pack(sx, sy, tone, spr);
        key[r] = (uint8_t)k;
        C[s0 * NDEPTH + k]++;
        if (s1 != s0) C[s1 * NDEPTH + k]++;
        return n;
    }

    static void rot_yxz(float ax, float ay, float az, float *m) {
        float cx = cosf(ax), sx = sinf(ax), cy = cosf(ay), sy = sinf(ay), cz = cosf(az), sz = sinf(az);
        m[0] = cz * cy - sz * sx * sy; m[1] = -sz * cx; m[2] = cz * sy + sz * sx * cy;
        m[3] = sz * cy + cz * sx * sy; m[4] = cz * cx;  m[5] = sz * sy - cz * sx * cy;
        m[6] = -cx * sy;               m[7] = sx;       m[8] = cx * cy;
    }

    void build_sprites() {
        static const uint8_t diam[NSPR] = { 2, 3, 4, 5, 6, 7, 9, 11 };
        // Light from the upper left, in front; half vector for a tight specular
        const float Lx = -0.45f, Ly = -0.58f, Lz = 0.68f;
        float hx = Lx, hy = Ly, hz = Lz + 1.0f, hl = sqrtf(hx * hx + hy * hy + hz * hz);
        hx /= hl; hy /= hl; hz /= hl;
        SprTab *H = &spr_master;
        memset(H, 0, sizeof(*H));
        int off = 0;
        for (int s = 0; s < NSPR; s++) {
            const int D = diam[s];
            spr_d[s] = (uint8_t)D;
            H->spr_d[s] = (uint8_t)D;
            H->spr_off[s] = (uint16_t)off;
            const float rad = (float)D * 0.5f;
            for (int y = 0; y < SPR_MAXD; y++) { H->span[s][y][0] = 0; H->span[s][y][1] = 0; }
            for (int y = 0; y < D; y++) {
                int a = -1, e = -1;
                for (int x = 0; x < D; x++) {
                    float u = ((float)x + 0.5f - rad) / rad, v = ((float)y + 0.5f - rad) / rad;
                    float r2 = u * u + v * v;
                    float r = sqrtf(r2);
                    float cov = (1.0f - r) * rad + 0.5f;                 // ~1 px AA band
                    if (cov <= 0.12f) continue;
                    if (cov > 1.0f) cov = 1.0f;
                    float nz = (r2 < 1.0f) ? sqrtf(1.0f - r2) : 0.0f;
                    float diff = u * Lx + v * Ly + nz * Lz; diff = diff < 0 ? 0 : diff;
                    float nh = u * hx + v * hy + nz * hz; nh = nh < 0 ? 0 : nh;
                    float spec = powf(nh, 22.0f);
                    float lev = (0.16f + 0.84f * diff) * 12.0f * cov;     // 0..12 body
                    if (D <= 3) lev = 10.0f * cov;                       // tiny dots: flat
                    else lev += spec * 3.4f * cov;                       // 13..15 specular
                    int li = (int)(lev + 0.5f);
                    li = li < 1 ? 1 : (li > 15 ? 15 : li);
                    H->spr[off + y * D + x] = (uint8_t)li;
                    if (a < 0) a = x;
                    e = x + 1;
                }
                if (a >= 0) { H->span[s][y][0] = (uint8_t)a; H->span[s][y][1] = (uint8_t)e; }
            }
            off += D * D;
        }
        // pixel diameter (x4) -> nearest sprite
        for (int i = 0; i < 64; i++) {
            float dm = (float)i * 0.25f;
            int best = 0; float bd = 1e9f;
            for (int s = 0; s < NSPR; s++) {
                float e = fabsf((float)diam[s] - dm);
                if (e < bd) { bd = e; best = s; }
            }
            size_spr[i] = (uint8_t)best;
        }
    }

    void build_luts() {
        for (int i = 0; i < 256; i++) {
            float x = (float)i / 255.0f;
            // Burst: fast ease-out kick (0..0.20), hang, then smooth fall to 0 by 0.74
            float bv;
            if (x < 0.20f)      { float s = x / 0.20f; bv = 1.0f - (1.0f - s) * (1.0f - s) * (1.0f - s); }
            else if (x < 0.30f) bv = 1.0f;
            else if (x < 0.74f) { float s = (x - 0.30f) / 0.44f; bv = 0.5f + 0.5f * cosf(3.14159265f * s); }
            else                bv = 0.0f;
            lut_burst[i] = bv;
            // Morph: hold A until 0.22, then ease-out-back into B (overshoot ~10%) by 0.92
            float mv;
            if (x < 0.22f)      mv = 0.0f;
            else if (x < 0.92f) {
                float s = (x - 0.22f) / 0.70f, c1 = 1.70158f, c3 = c1 + 1.0f, s1 = s - 1.0f;
                mv = 1.0f + c3 * s1 * s1 * s1 + c1 * s1 * s1;
            } else              mv = 1.0f;
            lut_morph[i] = mv;
            lut_sin[i] = sinf((float)i * (TWO_PI_F / 256.0f));
        }
        const float F = 6.2f;
        for (int i = 0; i < 256; i++) {
            float Z = (float)i / 32.0f - 4.0f + (1.0f / 64.0f);
            z_persp[i] = F / (F + Z);
            int k = (int)((4.0f - Z) * 4.0f);                    // near -> large key (drawn last)
            z_key[i] = (uint8_t)(k < 0 ? 0 : (k > NDEPTH - 1 ? NDEPTH - 1 : k));
            float l = (2.4f - Z) * (15.0f / 4.8f);                // Z -2.4 -> 15, +2.4 -> 0
            z_light[i] = (uint8_t)(l < 0 ? 0 : (l > 15 ? 15 : (int)l));
        }
    }

    // IQ-style cosine palette, rgb 0..1
    static void cospal(float x, const float *a, const float *bb, const float *c, const float *d, float *o) {
        for (int k = 0; k < 3; k++) o[k] = a[k] + bb[k] * cosf(TWO_PI_F * (c[k] * x + d[k]));
    }

    static inline uint16_t be565(float r, float g, float bl, float off) {
        int ri = (int)(r * 31.0f + off), gi = (int)(g * 63.0f + off), bi = (int)(bl * 31.0f + off);
        ri = ri < 0 ? 0 : (ri > 31 ? 31 : ri);
        gi = gi < 0 ? 0 : (gi > 63 ? 63 : gi);
        bi = bi < 0 ? 0 : (bi > 31 ? 31 : bi);
        uint16_t v = (uint16_t)((ri << 11) | (gi << 5) | bi);
        return (uint16_t)((v >> 8) | (v << 8));
    }

    void hue_rgb(int shape, int h, float t, float *o) const {
        // Per-shape palette families, slowly cycling over the 12 s loop (seamless)
        static const float A[3] = { 0.55f, 0.50f, 0.60f }, Bv[3] = { 0.45f, 0.45f, 0.40f };
        static const float C[3] = { 1.0f, 1.0f, 1.0f };
        static const float Dsh[3][3] = {
            { 0.82f, 0.10f, 0.30f },                       // cube: magenta / violet / hot pink
            { 0.50f, 0.20f, 0.25f },                       // sphere: mint / cyan / aqua
            { 0.00f, 0.15f, 0.35f },                       // torus: amber / coral / gold
        };
        float x = t * (1.0f / LOOP_S) + (float)h * 0.16f;
        cospal(x, A, Bv, C, Dsh[shape], o);
    }

    void build_tone_lut(const Frame &fm, float t, int A, int B, const float *bg_core, uint16_t *tone) {
        // Hue families morph with the shapes: weight = global morph progress
        const float wm = fm.p < 0.5f ? 0.0f : lut(lut_morph, (fm.p - 0.56f) * (1.0f / 0.34f));
        const float wc = wm < 0 ? 0 : (wm > 1 ? 1 : wm);
        float hc[NHUE][3];
        for (int h = 0; h < 3; h++) {
            float ca[3], cb[3];
            hue_rgb(A, h, t, ca); hue_rgb(B, h, t, cb);
            for (int k = 0; k < 3; k++) hc[h][k] = ca[k] + (cb[k] - ca[k]) * wc;
        }
        // Spark (comet tails): white-hot core tinted by the incoming shape
        { float cb[3]; hue_rgb(B, 1, t, cb); for (int k = 0; k < 3; k++) hc[3][k] = 0.55f + 0.45f * cb[k]; }
        const float fl = fm.flash * 0.65f;
        for (int h = 0; h < NHUE; h++) {
            float base[3];
            for (int k = 0; k < 3; k++) base[k] = hc[h][k] + (1.0f - hc[h][k]) * fl;   // flash bleach
            for (int dl = 0; dl < 16; dl++) {
                const float df  = 0.28f + 0.72f * (float)dl * (1.0f / 15.0f);    // depth brightness
                const float fog = 0.55f * (1.0f - (float)dl * (1.0f / 15.0f));   // far -> background
                float bd[3], fc[3];
                for (int k = 0; k < 3; k++) { bd[k] = base[k] * df; fc[k] = bg_core[k] * fog; }
                const float kf = 1.0f - fog;
                uint16_t *o = tone + (h * 16 + dl) * 16;
                o[0] = 0;
                for (int l = 1; l < 16; l++) {
                    float c[3];
                    for (int k = 0; k < 3; k++) {
                        float v = (l <= 12) ? bd[k] * ((float)l * (1.0f / 12.0f))
                                            : bd[k] + (1.0f - bd[k]) * ((float)(l - 12) * 0.30f);
                        c[k] = v * kf + fc[k];
                    }
                    o[l] = be565(c[0], c[1], c[2], 0.5f);
                }
            }
        }
    }

    void build_bg_lut(const Frame &fm, float t, float *bg_core, uint16_t *bg0, uint16_t *bg1) {
        // Deep space: indigo core glow fading to black at the bezel; flash + two shockwave rings
        float glow[3];
        { static const float A[3] = { 0.10f, 0.06f, 0.20f }, Bv[3] = { 0.06f, 0.05f, 0.10f };
          static const float C[3] = { 1, 1, 1 }, D[3] = { 0.55f, 0.75f, 0.10f };
          cospal(t * (1.0f / LOOP_S), A, Bv, C, D, glow); }
        float ring_c[3]; hue_rgb((fm.seg == 2) ? 0 : fm.seg + 1, 0, t, ring_c);
        const float since = (fm.p - 0.50f) * SEG_S;                   // seconds since detonation
        const float pulse = 1.0f + 0.9f * fm.flash + 0.35f * fm.boom;
        // ring radii in px (speed 520 px/s, second ring 0.14 s later), fade with time
        float rw2[2], inv2rw[2], ri[2];
        for (int k = 0; k < 2; k++) {
            float s = since - 0.14f * (float)k;
            float rw = (s > 0.0f) ? 40.0f + 520.0f * s : 1.0f;
            rw2[k] = rw * rw; inv2rw[k] = 1.0f / (2.0f * rw * 12.0f);
            ri[k] = (s > 0.0f && s < 0.9f) ? (1.0f - s / 0.9f) * (k ? 0.55f : 1.10f) : 0.0f;
        }
        float gk[3], fk[3], rk[3];
        for (int k = 0; k < 3; k++) {
            bg_core[k] = glow[k] * pulse * 0.9f;
            gk[k] = glow[k] * pulse; fk[k] = fm.flash * 0.10f * ring_c[k]; rk[k] = 0.35f + 0.65f * ring_c[k];
        }
        const float inv_r0 = 1.0f / (233.0f * 233.0f);
        for (int i = 0; i < BG_N; i++) {
            const float r2 = (float)(i * 256 + 128);
            const float rn2 = r2 * inv_r0;                                 // 0..2
            float g = 1.0f - rn2 * 1.05f; g = g < 0 ? 0 : g; g = g * g;     // soft core
            float vig = 1.0f - rn2 * 0.6f; vig = vig < 0 ? 0 : vig;
            const float gm = 0.25f + 1.3f * g;
            float c[3];
            for (int k = 0; k < 3; k++) c[k] = (gk[k] * gm + fk[k]) * vig;
            for (int k2 = 0; k2 < 2; k2++) {
                if (ri[k2] <= 0.0f) continue;
                // (r - rw) / 12 ~= (r^2 - rw^2) / (2 rw * 12): no sqrt
                float e = (r2 - rw2[k2]) * inv2rw[k2];
                const float lead = (e > 0.0f) ? 1.0f : 0.55f;             // bright leading edge
                e = 1.0f - e * e;
                if (e <= 0.0f) continue;
                e = e * e * ri[k2] * lead;
                for (int k = 0; k < 3; k++) c[k] += e * rk[k];
            }
            bg0[i] = be565(c[0], c[1], c[2], 0.25f);
            bg1[i] = be565(c[0], c[1], c[2], 0.75f);
        }
    }
};

} // namespace dotburst
