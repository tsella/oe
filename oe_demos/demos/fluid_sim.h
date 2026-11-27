// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Portable neon fluid engine for Demo 11 (demo_fluid.cpp) and the host video renderer.
//
// Stable fluids (Stam) on two grids: velocity and pressure on a coarse 44x44 grid (the motion is
// smooth, and the pressure solve is the expensive part), dye and shading on a finer 66x66 grid (the
// detail you see). Semi-Lagrangian advection, vorticity confinement, Gauss-Seidel pressure
// projection, RGB dye, advected particles; the round screen is the container wall. Shading (neon
// tonemap, bloom, specular glints from the dye's height field) runs once per fine CELL into
// RGB565; the per-pixel renderer only interpolates those (2x2 blocks, packed lanes) and composites
// the particles, so it fits inside the CO5300 stream's DMA time.
//
// One frame of simulation is a list of jobs (row ranges of each pass); the device runs them on
// core 1 while core 0 streams the previous frame. The renderer only reads the FRONT colour and
// particle buffers, which swap when every job has run, so it never sees a half-updated state.
//
// No heap, no ESP-IDF: buffers come from the caller. Per-pixel rules (AGENTS.md §4): no divide,
// modulo, float or sqrt in the band renderer.

#include <math.h>
#include <stdint.h>
#include <string.h>

#ifdef ESP_PLATFORM
// Header inline functions in .iram1 trigger Xtensa COMDAT l32r literal relocations;
// always_inline places render_band directly inside demo_fluid.cpp's IRAM_ATTR callback.
#define FLUID_IRAM_ATTR __attribute__((always_inline))
#else
#define FLUID_IRAM_ATTR
#endif

#ifndef FLUID_PROF
#define FLUID_PROF(phase) // Optional timing hook
#endif

namespace fluid {

constexpr int N      = 44;          // Velocity / pressure grid (covers the 466x466 square)
constexpr int CELLS  = N * N;
constexpr int M      = 66;          // Dye / shading grid: 1.5x the velocity grid
constexpr int RQ     = M * 256 / N; // Fine cells per coarse cell, Q8 (384)
constexpr int DCELLS = M * M;
constexpr int NP     = 1024;        // Advected particles
constexpr int DISP   = 466;         // Display size
constexpr int BUCKET_SHIFT = 3;     // Particle row buckets of 8 px
constexpr int NBUCKET = (DISP >> BUCKET_SHIFT) + 1;
constexpr uint32_t LANES = 0x07E0F81Fu; // RGB565 spread: G in 21..26, R in 11..15, B in 0..4
constexpr int PRESSURE_ITERS = 10;  // Warm-started from the previous frame's pressure
constexpr int PART_JOBS = 4;

enum Mode { MODE_NEON = 0, MODE_LIQUID_METAL, MODE_INK, MODE_COUNT };

struct Particle {
    int32_t x, y;   // Q8 velocity-grid coordinates
    int16_t life;   // Frames left
    uint8_t seed;
};

// What the band renderer draws for particles (double-buffered)
struct ParticleDraw {
    int16_t  sx[NP], sy[NP];        // Screen position (-1 = hidden)
    uint16_t col[NP];               // BE RGB565
    uint16_t bucket_start[NBUCKET + 1];
    uint16_t bucket_idx[NP];
};

// Bulk state (~110 KB); the caller decides where it lives
struct Buffers {
    int16_t  u[CELLS], v[CELLS], u2[CELLS], v2[CELLS]; // Velocity, Q8 coarse cells/frame
    int16_t  curl[CELLS];
    uint16_t glow[3][CELLS];                           // Bloom at coarse resolution
    uint32_t dye[2][DCELLS];                           // Packed R | G << 8 | B << 16 (fine grid), ping-pong
    Particle part[NP];
    ParticleDraw draw[2];
};

struct State {
    Buffers  *bf;
    int32_t  *p;          // CELLS: pressure (hot: swept PRESSURE_ITERS times per frame)
    int16_t  *div;        // CELLS
    uint16_t *col[2];     // DCELLS each: shaded RGB565 (front = read by the renderer)
    int       front;      // Index of the displayed colour / particle buffers
    int       cur;        // Index of the current dye buffer
    int       mode;
    uint32_t  frame;
    uint32_t  rng;
    float     hue;
    int       bfx, bfy;   // Gravity for this frame: screen-plane tilt, Q8 (256 = held vertical)
    uint8_t   tm[256];    // Neon tonemap
    uint16_t  recip[512]; // 65535 / (i + 1): divides without dividing
    uint8_t   gauss[64];  // exp(-k / 8) * 255: splat brush falloff without expf
    int8_t    lo[N], hi[N];   // Fluid cells of each coarse row (round container)
    int8_t    dlo[M], dhi[M]; // ... and of each fine row
    uint8_t   g0[M], g1[M];        // Fine -> coarse interpolation: the two coarse neighbours
    uint16_t  gw[M];               // ... and the weight of g0 (Q8, 0..256)
    uint8_t   cf[N], cd[N];        // Coarse -> fine: nearest fine cell, 2x2 downsample origin
    uint8_t   ix[DISP / 2];        // Precomputed fine-cell index for each 2x2 render block
    uint8_t   fx[DISP / 2];        // Precomputed 5-bit lerp weight (0..31) for each 2x2 block
    // Shading scratch rows. Kept here, not on the stack: a >1 KB stack frame is beyond Xtensa's
    // load/store offset range, and every access then costs an extra movi + add (BLACKMAGIC.md)
    int16_t   lum[3][M];
    uint8_t   gl[3][M];
    uint16_t  gc[3][N];
};

inline int IX(int x, int y) { return y * N + x; }
// Packed dye word: one load per cell (one cache line per bilinear tap instead of three planes)
inline int dR(uint32_t w) { return (int)(w & 255); }
inline int dG(uint32_t w) { return (int)((w >> 8) & 255); }
inline int dB(uint32_t w) { return (int)((w >> 16) & 255); }
inline int dSum(uint32_t w) { return dR(w) + dG(w) + dB(w); }
inline int dLuma(uint32_t w) { return dR(w) + 2 * dG(w) + dB(w); } // Height field for glints
inline uint32_t dPack(int r, int g, int b) { return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16); }
inline int DX(int x, int y) { return y * M + x; }

inline uint32_t rnd(State &s) {
    s.rng ^= s.rng << 13; s.rng ^= s.rng >> 17; s.rng ^= s.rng << 5;
    return s.rng;
}

inline void hsv(float h, float sat, float val, float *r, float *g, float *b) {
    h -= floorf(h);
    float x = h * 6.0f;
    int   i = (int)x;
    float f = x - (float)i, p = val * (1 - sat), q = val * (1 - sat * f), t = val * (1 - sat * (1 - f));
    switch (i % 6) {
        case 0: *r = val; *g = t; *b = p; break;
        case 1: *r = q; *g = val; *b = p; break;
        case 2: *r = p; *g = val; *b = t; break;
        case 3: *r = p; *g = q; *b = val; break;
        case 4: *r = t; *g = p; *b = val; break;
        default: *r = val; *g = p; *b = q; break;
    }
}

// Inside-the-circle extents of each row of an n x n grid (cell centres within the screen circle)
inline void circle_rows(int n, int8_t *lo, int8_t *hi) {
    const float c = (float)(n - 1) * 0.5f, R = (float)n * 0.5f - 0.6f * (float)n / (float)N;
    for (int y = 0; y < n; y++) {
        float dy = (float)y - c, rem = R * R - dy * dy;
        int l = 1, h = 0;
        if (rem > 0.0f) {
            float half = sqrtf(rem); // Once, at init
            l = (int)ceilf(c - half);
            h = (int)floorf(c + half);
        }
        lo[y] = (int8_t)(l < 1 ? 1 : l);
        hi[y] = (int8_t)(h > n - 2 ? n - 2 : h);
    }
}

inline void init(State &s, Buffers *bf, uint16_t *col_a, uint16_t *col_b, int32_t *p, int16_t *div) {
    s.bf = bf;
    s.p = p;
    s.div = div;
    s.col[0] = col_a;
    s.col[1] = col_b;
    s.front = 0;
    s.cur = 0;
    s.mode = MODE_NEON;
    s.frame = 0;
    s.rng = 0x9E3779B9u;
    s.hue = 0.0f;
    s.bfx = s.bfy = 0;
    memset(bf, 0, sizeof(*bf));
    memset(p, 0, sizeof(int32_t) * CELLS);
    memset(div, 0, sizeof(int16_t) * CELLS);
    memset(col_a, 0, sizeof(uint16_t) * DCELLS);
    memset(col_b, 0, sizeof(uint16_t) * DCELLS);
    for (int i = 0; i < 256; i++) // 1 - exp(-k x): lifts faint dye, keeps dense dye from clipping
        s.tm[i] = (uint8_t)(255.0f * (1.0f - expf(-2.6f * (float)i / 255.0f)) / (1.0f - expf(-2.6f)));
    for (int i = 0; i < 512; i++) s.recip[i] = (uint16_t)(65535 / (i + 1));
    for (int i = 0; i < 64; i++) s.gauss[i] = (uint8_t)lroundf(expf(-(float)i / 8.0f) * 255.0f);
    circle_rows(N, s.lo, s.hi);
    circle_rows(M, s.dlo, s.dhi);
    for (int x = 0; x < M; x++) { // Fine cell centre in coarse coordinates (cell centres at i)
        float c = ((float)x + 0.5f) * (float)N / (float)M - 0.5f;
        int a = (int)floorf(c);
        float fr = c - (float)a;
        s.g0[x] = (uint8_t)(a < 0 ? 0 : a > N - 1 ? N - 1 : a);
        s.g1[x] = (uint8_t)(a + 1 < 0 ? 0 : a + 1 > N - 1 ? N - 1 : a + 1);
        s.gw[x] = (uint16_t)lroundf((1.0f - fr) * 256.0f);
    }
    for (int x = 0; x < N; x++) {
        float c = ((float)x + 0.5f) * (float)M / (float)N - 0.5f;
        int n = (int)lroundf(c), d = (int)floorf(c);
        s.cf[x] = (uint8_t)(n < 0 ? 0 : n > M - 1 ? M - 1 : n);
        s.cd[x] = (uint8_t)(d < 0 ? 0 : d > M - 2 ? M - 2 : d);
    }
    constexpr int32_t R_STEP = (int32_t)((2.0 * M / DISP) * 65536.0 + 0.5);
    constexpr int32_t R_BASE = (int32_t)((1.0 * M / DISP - 0.5) * 65536.0);
    for (int b = 0; b < DISP / 2; b++) {
        int32_t g = R_BASE + b * R_STEP;
        if (g < 0) g = 0;
        int idx = g >> 16, f = (g >> 11) & 31;
        if (idx >= M - 1) { idx = M - 2; f = 31; }
        s.ix[b] = (uint8_t)idx;
        s.fx[b] = (uint8_t)f;
    }
    for (int i = 0; i < NP; i++) {
        Particle &q = bf->part[i];
        q.x = (int32_t)(rnd(s) % ((N - 8) << 8)) + (4 << 8);
        q.y = (int32_t)(rnd(s) % ((N - 8) << 8)) + (4 << 8);
        q.life = (int16_t)(rnd(s) % 240);
        q.seed = (uint8_t)rnd(s);
        bf->draw[0].sx[i] = bf->draw[1].sx[i] = -1;
    }
}

// Add dye and momentum around coarse grid point (gx, gy) with a soft round brush of `rad` coarse
// cells. vx, vy in coarse cells/frame; rgb 0..1. Call between frames (before the next jobs).
inline void splat(State &s, float gx, float gy, float vx, float vy, float cr, float cg, float cb, float rad) {
    Buffers &f = *s.bf;
    float inv = 1.0f / (rad * rad);
    int x0 = (int)(gx - rad * 2.5f), x1 = (int)(gx + rad * 2.5f) + 1;
    int y0 = (int)(gy - rad * 2.5f), y1 = (int)(gy + rad * 2.5f) + 1;
    if (x0 < 1) x0 = 1;
    if (y0 < 1) y0 = 1;
    if (x1 > N - 2) x1 = N - 2;
    if (y1 > N - 2) y1 = N - 2;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - gx, dy = (float)y - gy;
            int k = (int)((dx * dx + dy * dy) * inv * 8.0f);
            if (k >= 32) continue; // exp(-4): below 2%
            float w = (float)s.gauss[k] * (1.0f / 255.0f);
            int i = IX(x, y);
            int nu = f.u[i] + (int)(vx * 256.0f * w), nv = f.v[i] + (int)(vy * 256.0f * w);
            f.u[i] = (int16_t)(nu > 1800 ? 1800 : nu < -1800 ? -1800 : nu);
            f.v[i] = (int16_t)(nv > 1800 ? 1800 : nv < -1800 ? -1800 : nv);
        }
    // Dye on the fine grid
    uint32_t *D = f.dye[s.cur];
    const float k = (float)M / (float)N;
    float fx = (gx + 0.5f) * k - 0.5f, fy = (gy + 0.5f) * k - 0.5f, frad = rad * k, finv = 1.0f / (frad * frad);
    int X0 = (int)(fx - frad * 2.5f), X1 = (int)(fx + frad * 2.5f) + 1;
    int Y0 = (int)(fy - frad * 2.5f), Y1 = (int)(fy + frad * 2.5f) + 1;
    if (X0 < 1) X0 = 1;
    if (Y0 < 1) Y0 = 1;
    if (X1 > M - 2) X1 = M - 2;
    if (Y1 > M - 2) Y1 = M - 2;
    for (int y = Y0; y <= Y1; y++)
        for (int x = X0; x <= X1; x++) {
            float dx = (float)x - fx, dy = (float)y - fy;
            int k = (int)((dx * dx + dy * dy) * finv * 8.0f);
            if (k >= 32) continue;
            float w = (float)s.gauss[k] * (1.0f / 255.0f);
            int i = DX(x, y);
            int nr = dR(D[i]) + (int)(cr * 255.0f * w), ng = dG(D[i]) + (int)(cg * 255.0f * w);
            int nb = dB(D[i]) + (int)(cb * 255.0f * w);
            D[i] = dPack(nr > 255 ? 255 : nr, ng > 255 ? 255 : ng, nb > 255 ? 255 : nb);
        }
}

// Two counter-orbiting emitters keep the fluid alive without touch. `strength` 0..1 (lower it
// while the user is painting); `t` in seconds.
// With gravity (tilt gx, gy) the emitters drift toward the high side, so the colour pours down.
inline void ambient(State &s, float t, float strength, float tilt_x = 0.0f, float tilt_y = 0.0f) {
    if (strength <= 0.0f) return;
    const float tm_ = sqrtf(tilt_x * tilt_x + tilt_y * tilt_y); // Per frame, not per pixel
    const float cx = (float)N * (0.5f - 0.22f * tilt_x), cy = (float)N * (0.5f - 0.22f * tilt_y);
    for (int e = 0; e < 2; e++) {
        float dir = e ? -1.0f : 1.0f;
        float a = t * 0.55f * dir + (float)e * 3.14159f;
        float rad = (float)N * (0.27f + 0.06f * sinf(t * 0.8f + (float)e)) * (1.0f - 0.45f * (tm_ > 1.0f ? 1.0f : tm_));
        float gx = cx + cosf(a) * rad, gy = cy + sinf(a) * rad;
        float tx = -sinf(a) * dir, ty = cosf(a) * dir; // Tangential jet with a slow inward wobble
        float in = 0.35f * sinf(t * 1.7f + (float)e);
        float vx = (tx - cosf(a) * in) * 1.8f * strength, vy = (ty - sinf(a) * in) * 1.8f * strength;
        float r, g, b;
        hsv(s.hue + (float)e * 0.5f, 0.85f, 1.0f, &r, &g, &b);
        float k = 0.40f * strength;
        splat(s, gx, gy, vx, vy, r * k, g * k, b * k, 2.2f);
    }
    s.hue += 0.0025f;
}

// Bilinear sample of an n-wide grid at Q8 position (sx, sy) (already clamped inside)
template <int STRIDE, typename T>
inline int bilerp(const T *a, int sx, int sy) {
    int x0 = sx >> 8, y0 = sy >> 8, fx = sx & 255, fy = sy & 255;
    int i = y0 * STRIDE + x0;
    int top = a[i] * (256 - fx) + a[i + 1] * fx;
    int bot = a[i + STRIDE] * (256 - fx) + a[i + STRIDE + 1] * fx;
    return (top * (256 - fy) + bot * fy) >> 16;
}

template <int n>
inline int clampq(int q) { // Keep a Q8 position where bilerp has both neighbours
    constexpr int lo = 128, hi = ((n - 1) << 8) - 129;
    return q < lo ? lo : q > hi ? hi : q;
}

// The screen circle is the container: velocity outside it is held at zero (penalisation), so
// the fluid swirls along the visible edge instead of leaking into the invisible corners
inline void walls(const State &s, int16_t *u, int16_t *v) {
    for (int y = 0; y < N; y++) {
        int16_t *ur = u + y * N, *vr = v + y * N;
        for (int x = 0; x < s.lo[y]; x++) ur[x] = vr[x] = 0;
        for (int x = s.hi[y] + 1; x < N; x++) ur[x] = vr[x] = 0;
    }
}

inline int iabs(int v) { return v < 0 ? -v : v; }

// ---------------------------------------------------------------------------
// Coarse passes (row ranges y0..y1 inclusive)
// ---------------------------------------------------------------------------
inline void pass_curl(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    for (int y = y0; y <= y1; y++)
        for (int x = s.lo[y]; x <= s.hi[y]; x++) {
            int i = IX(x, y);
            f.curl[i] = (int16_t)(((f.v[i + 1] - f.v[i - 1]) - (f.u[i + N] - f.u[i - N])) >> 1);
        }
}

// Vorticity confinement + body force: push fluid around its own swirls (keeps it lively)
inline void pass_vort(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    const uint32_t *D = f.dye[s.cur];
    if (y0 < 2) y0 = 2;
    if (y1 > N - 3) y1 = N - 3;
    for (int y = y0; y <= y1; y++)
        for (int x = s.lo[y] > 2 ? s.lo[y] : 2, xe = s.hi[y] < N - 3 ? s.hi[y] : N - 3; x <= xe; x++) {
            int i = IX(x, y);
            int gx = iabs(f.curl[i + 1]) - iabs(f.curl[i - 1]);
            int gy = iabs(f.curl[i + N]) - iabs(f.curl[i - N]);
            int ax = iabs(gx), ay = iabs(gy);
            int len = ax > ay ? ax + (ay >> 1) : ay + (ax >> 1); // |grad| without sqrt
            int inv = s.recip[len > 511 ? 511 : len];            // 65535 / (len + 1)
            int w = f.curl[i];
            int fx = (int)(((int64_t)gy * w * inv) >> 16), fy = (int)(((int64_t)-gx * w * inv) >> 16);
            int di = DX(s.cf[x], s.cf[y]); // Dye density from the fine grid (nearest)
            int dye = dSum(D[di]);
            // Gravity: dyed fluid is heavier than clear fluid, so it falls toward the low side
            // (a uniform force on all of an incompressible fluid would just become pressure)
            int nu = f.u[i] + ((fx * 5) >> 4) + ((s.bfx * dye * 30) >> 16);
            int nv = f.v[i] + ((fy * 5) >> 4) + ((s.bfy * dye * 30) >> 16);
            f.u[i] = (int16_t)(nu > 2000 ? 2000 : nu < -2000 ? -2000 : nu);
            f.v[i] = (int16_t)(nv > 2000 ? 2000 : nv < -2000 ? -2000 : nv);
        }
}

inline void pass_advect_vel(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    for (int y = y0; y <= y1; y++)
        for (int x = s.lo[y]; x <= s.hi[y]; x++) {
            int i = IX(x, y);
            int sx = clampq<N>((x << 8) - f.u[i]), sy = clampq<N>((y << 8) - f.v[i]);
            f.u2[i] = (int16_t)((bilerp<N>(f.u, sx, sy) * 253) >> 8);
            f.v2[i] = (int16_t)((bilerp<N>(f.v, sx, sy) * 253) >> 8);
        }
}

inline void pass_div(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    int16_t *D = s.div;
    for (int y = y0; y <= y1; y++)
        for (int x = s.lo[y]; x <= s.hi[y]; x++) {
            int i = IX(x, y);
            D[i] = (int16_t)(((f.u2[i + 1] - f.u2[i - 1]) + (f.v2[i + N] - f.v2[i - N])) >> 1);
        }
}

inline void pass_pressure(State &s) { // One Gauss-Seidel sweep + Neumann boundary
    int32_t *P = s.p;
    const int16_t *D = s.div;
    for (int y = 1; y < N - 1; y++) {
        const int lo = s.lo[y], hi = s.hi[y];
        if (lo > hi) continue;
        int32_t *row = P + y * N;
        const int16_t *drow = D + y * N;
        int32_t left = row[lo - 1];
        for (int x = lo; x <= hi; x++) {
            left = (left + row[x + 1] + row[x - N] + row[x + N] - drow[x]) >> 2;
            row[x] = left;
        }
    }
    for (int k = 0; k < N; k++) {
        P[IX(0, k)] = P[IX(1, k)];
        P[IX(N - 1, k)] = P[IX(N - 2, k)];
        P[IX(k, 0)] = P[IX(k, 1)];
        P[IX(k, N - 1)] = P[IX(k, N - 2)];
    }
}

inline void pass_subtract(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    const int32_t *P = s.p;
    for (int y = y0; y <= y1; y++)
        for (int x = s.lo[y]; x <= s.hi[y]; x++) {
            int i = IX(x, y);
            f.u[i] = (int16_t)(f.u2[i] - ((P[i + 1] - P[i - 1]) >> 1));
            f.v[i] = (int16_t)(f.v2[i] - ((P[i + N] - P[i - N]) >> 1));
        }
}

// ---------------------------------------------------------------------------
// Fine passes
// ---------------------------------------------------------------------------
// Dye rows y0..y1 of the fine grid: back-trace along the interpolated coarse velocity (one coarse
// cell = RQ / 256 fine cells). Reads dye[cur], writes dye[!cur].
inline void pass_advect_dye(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    // __restrict + locals: the uint8_t stores could otherwise alias everything (char type) and
    // force reloads of every pointer, table and bound after each store (BLACKMAGIC.md #3)
    const uint32_t *__restrict D = f.dye[s.cur];
    uint32_t *__restrict D2 = f.dye[s.cur ^ 1];
    const int16_t *__restrict U = f.u;
    const int16_t *__restrict V = f.v;
    const uint8_t *g0 = s.g0, *g1 = s.g1;
    const uint16_t *gw = s.gw;
    int16_t urow[M], vrow[M];
    for (int y = y0; y <= y1; y++) {
        const int row = y * M, lo = s.dlo[y], hi = s.dhi[y];
        for (int x = 0; x < lo; x++) D2[row + x] = 0; // Wall
        for (int x = hi + 1; x < M; x++) D2[row + x] = 0;
        // Coarse velocity at this fine row's cells (Q8 weights), in fine cells per frame
        const int ya = g0[y] * N, yb = g1[y] * N, wy = gw[y], wy1 = 256 - wy;
        int16_t cu[N], cv[N];
        for (int x = 0; x < N; x++) {
            cu[x] = (int16_t)((U[ya + x] * wy + U[yb + x] * wy1) >> 8);
            cv[x] = (int16_t)((V[ya + x] * wy + V[yb + x] * wy1) >> 8);
        }
        for (int x = lo; x <= hi; x++) {
            const int a = g0[x], b = g1[x], wx = gw[x], wx1 = 256 - wx;
            urow[x] = (int16_t)((((cu[a] * wx + cu[b] * wx1) >> 8) * RQ) >> 8);
            vrow[x] = (int16_t)((((cv[a] * wx + cv[b] * wx1) >> 8) * RQ) >> 8);
        }
        constexpr int qlo = 128, qhi = ((M - 1) << 8) - 129;
        for (int x = lo; x <= hi; x++) {
            int sx = (x << 8) - urow[x], sy = (y << 8) - vrow[x];
            sx = sx < qlo ? qlo : sx > qhi ? qhi : sx;
            sy = sy < qlo ? qlo : sy > qhi ? qhi : sy;
            const int i0 = (sy >> 8) * M + (sx >> 8), fx = sx & 255, fy = sy & 255;
            // Weights sum to 256 (8-bit), so R and B interpolate together in 16-bit lanes
            const uint32_t w00 = ((256 - fx) * (256 - fy)) >> 8, w10 = (fx * (256 - fy)) >> 8;
            const uint32_t w01 = ((256 - fx) * fy) >> 8, w11 = 256 - w00 - w10 - w01;
            const uint32_t a = D[i0], b = D[i0 + 1], c = D[i0 + M], d = D[i0 + M + 1];
            uint32_t rb = ((a & 0x00FF00FFu) * w00 + (b & 0x00FF00FFu) * w10 + (c & 0x00FF00FFu) * w01 +
                           (d & 0x00FF00FFu) * w11) >> 8;
            uint32_t g = (((a >> 8) & 255) * w00 + ((b >> 8) & 255) * w10 + ((c >> 8) & 255) * w01 +
                          ((d >> 8) & 255) * w11) >> 8;
            rb = (((rb & 0x00FF00FFu) * 255) >> 8) & 0x00FF00FFu; // Slow fade (x 255/256)
            g = (g * 255) >> 8;
            D2[row + x] = rb | (g << 8);
        }
    }
}

// Particles n0..n1-1 ride the coarse velocity; screen data goes to the BACK draw buffer
inline void pass_particles(State &s, int n0, int n1) {
    Buffers &f = *s.bf;
    ParticleDraw &d = f.draw[s.front ^ 1];
    const uint32_t *D = f.dye[s.cur];
    constexpr int SCALE = (int)(65536.0 * DISP / (N * 256.0)); // Q8 coarse grid -> px, in Q16
    for (int n = n0; n < n1; n++) {
        Particle &p = f.part[n];
        int vx = bilerp<N>(f.u, clampq<N>(p.x), clampq<N>(p.y));
        int vy = bilerp<N>(f.v, clampq<N>(p.x), clampq<N>(p.y));
        // Particles are bubbles: they ride the flow and rise against gravity, with a tiny jitter
        p.x += vx - ((s.bfx * 40) >> 8) + (((int)(p.seed & 15) - 7) >> 1);
        p.y += vy - ((s.bfy * 40) >> 8) + (((int)(p.seed >> 4) - 7) >> 1);
        p.seed = (uint8_t)(p.seed * 37 + 11);
        int cy = p.y >> 8;
        bool out = p.y < 256 || p.y > ((N - 2) << 8) || (p.x >> 8) < s.lo[cy] || (p.x >> 8) > s.hi[cy];
        if (--p.life <= 0 || out) { // Respawn inside the circle
            int ry = 2 + (int)(rnd(s) % (N - 4));
            int span = s.hi[ry] - s.lo[ry] + 1;
            p.y = (ry << 8) + (int32_t)(rnd(s) & 255);
            p.x = ((s.lo[ry] + (int)(rnd(s) % (uint32_t)(span > 0 ? span : 1))) << 8) + (int32_t)(rnd(s) & 255);
            p.life = (int16_t)(120 + rnd(s) % 200);
        }
        int px = (p.x * SCALE) >> 16, py = (p.y * SCALE) >> 16;
        int fxq = ((p.x * RQ) >> 8) + ((RQ - 256) >> 1), fyq = ((p.y * RQ) >> 8) + ((RQ - 256) >> 1);
        int cx = (fxq + 128) >> 8, cyf = (fyq + 128) >> 8; // Nearest fine dye cell
        int ci = DX(cx < 0 ? 0 : cx > M - 1 ? M - 1 : cx, cyf < 0 ? 0 : cyf > M - 1 ? M - 1 : cyf);
        const uint32_t dw = D[ci];
        int dye = dSum(dw);
        if (px < 0 || py < 0 || px >= DISP - 1 || py >= DISP || dye < 70) {
            d.sx[n] = -1;
            continue;
        }
        d.sx[n] = (int16_t)px;
        d.sy[n] = (int16_t)py;
        int sp = iabs(vx) + iabs(vy);
        int lum = 170 + (sp >> 2) + (dye >> 3);
        if (lum > 255) lum = 255;
        int rr = (dR(dw) + lum * 3) >> 2, gg = (dG(dw) + lum * 3) >> 2, bb = (dB(dw) + lum * 3) >> 2;
        if (s.mode == MODE_INK) { rr = gg = bb = 40 + (lum >> 2); }
        uint16_t c = (uint16_t)(((rr & 0xF8) << 8) | ((gg & 0xFC) << 3) | (bb >> 3));
        d.col[n] = (uint16_t)((c >> 8) | (c << 8));
    }
}

inline void pass_buckets(State &s) { // Counting sort of the back draw buffer by 8-px rows
    ParticleDraw &d = s.bf->draw[s.front ^ 1];
    for (int k = 0; k < NBUCKET + 1; k++) d.bucket_start[k] = 0;
    for (int n = 0; n < NP; n++)
        if (d.sx[n] >= 0) d.bucket_start[(d.sy[n] >> BUCKET_SHIFT) + 1]++;
    for (int k = 0; k < NBUCKET; k++) d.bucket_start[k + 1] += d.bucket_start[k];
    uint16_t fill[NBUCKET];
    for (int k = 0; k < NBUCKET; k++) fill[k] = d.bucket_start[k];
    for (int n = 0; n < NP; n++)
        if (d.sx[n] >= 0) d.bucket_idx[fill[d.sy[n] >> BUCKET_SHIFT]++] = (uint16_t)n;
}

// Coarse rows y0..y1: downsample the dye 2x2 into the bloom buffers and blur rows (5-tap running sums)
inline void pass_bloom_rows(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    const uint32_t *D = f.dye[s.cur];
    for (int y = y0; y <= y1; y++) {
        uint16_t ds[3][N];
        const uint32_t *a = D + s.cd[y] * M, *b = a + M;
        for (int x = 0; x < N; x++) { // 2x2 fine cells around the coarse centre; R and B in 16-bit lanes
            const int c = s.cd[x];
            uint32_t p = a[c], q = a[c + 1], r = b[c], t = b[c + 1];
            uint32_t rb = (p & 0x00FF00FFu) + (q & 0x00FF00FFu) + (r & 0x00FF00FFu) + (t & 0x00FF00FFu);
            ds[0][x] = (uint16_t)(rb & 0xFFFF);
            ds[2][x] = (uint16_t)(rb >> 16);
            ds[1][x] = (uint16_t)(dG(p) + dG(q) + dG(r) + dG(t));
        }
        for (int c = 0; c < 3; c++) {
            uint16_t *dst = f.glow[c] + y * N;
            const uint16_t *src = ds[c];
            int sum = 3 * src[0] + src[1] + src[2];
            for (int x = 0; x < N; x++) {
                dst[x] = (uint16_t)((sum * 41) >> 10); // / 25 (keeps the 4x of the downsample)
                sum += src[x + 3 < N ? x + 3 : N - 1] - src[x - 2 > 0 ? x - 2 : 0];
            }
        }
    }
}

inline void pass_bloom_cols(State &s, int x0, int x1) { // Coarse columns: vertical blur, /4 /25 overall
    Buffers &f = *s.bf;
    uint16_t col[N];
    for (int c = 0; c < 3; c++) {
        uint16_t *g = f.glow[c];
        for (int x = x0; x <= x1; x++) {
            for (int y = 0; y < N; y++) col[y] = g[y * N + x];
            int sum = 3 * col[0] + col[1] + col[2];
            for (int y = 0; y < N; y++) {
                g[y * N + x] = (uint16_t)((sum * 41) >> 12); // / 25 / 4: back to 0..255
                sum += col[y + 3 < N ? y + 3 : N - 1] - col[y - 2 > 0 ? y - 2 : 0];
            }
        }
    }
}

// Fine rows y0..y1: shading into the BACK colour buffer (tonemapped dye, bloom, specular glint).
// Luma (the glint height field) is computed once per cell into three rolling rows, bloom is
// interpolated once per row, and the mode is a template parameter (no per-cell branch).
template <int MODE>
inline void shade_rows(State &s, int y0, int y1) {
    Buffers &f = *s.bf;
    const uint32_t *__restrict D = f.dye[s.cur];
    uint16_t *__restrict out = s.col[s.front ^ 1];
    const uint8_t *__restrict tm = s.tm;
    const uint16_t *__restrict recip = s.recip;
    const uint8_t *g0 = s.g0, *g1 = s.g1;
    const uint16_t *gw = s.gw;
    int16_t (*lum)[M] = s.lum;
    auto fill_luma = [&](int16_t *dst, int y) {
        const uint32_t *r = D + (y < 0 ? 0 : y > M - 1 ? M - 1 : y) * M;
        for (int x = 0; x < M; x++) dst[x] = (int16_t)dLuma(r[x]);
    };
    int16_t *lt = lum[0], *lc = lum[1], *lb = lum[2];
    fill_luma(lt, y0 - 1);
    fill_luma(lc, y0);
    for (int y = y0; y <= y1; y++) {
        fill_luma(lb, y + 1);
        const int lo = s.dlo[y], hi = s.dhi[y];
        if (lo <= hi) {
            const int row = y * M;
            // Bloom for this fine row: coarse rows interpolated vertically, then per fine column
            const int ga = g0[y] * N, gb_ = g1[y] * N, wa = gw[y], wb = 256 - wa;
            const int c_lo = g0[lo], c_hi = g1[hi];
            uint16_t (*gc)[N] = s.gc;
            for (int c = 0; c < 3; c++)
                for (int x = c_lo; x <= c_hi; x++)
                    gc[c][x] = (uint16_t)((f.glow[c][ga + x] * wa + f.glow[c][gb_ + x] * wb) >> 8);
            uint8_t *__restrict glr = s.gl[0], *__restrict glg = s.gl[1], *__restrict glb = s.gl[2];
            for (int x = lo; x <= hi; x++) {
                const int h0 = g0[x], h1 = g1[x], hw = gw[x], hw1 = 256 - hw;
                int vr = (gc[0][h0] * hw + gc[0][h1] * hw1) >> 8;
                int vg = (gc[1][h0] * hw + gc[1][h1] * hw1) >> 8;
                int vb = (gc[2][h0] * hw + gc[2][h1] * hw1) >> 8;
                glr[x] = (uint8_t)(vr > 255 ? 255 : vr);
                glg[x] = (uint8_t)(vg > 255 ? 255 : vg);
                glb[x] = (uint8_t)(vb > 255 ? 255 : vb);
            }
            for (int x = lo; x <= hi; x++) {
                // circle_rows() guarantees 1 <= lo <= hi <= M - 2, so x - 1 and x + 1 are always in bounds
                // Light from the upper left: highlights on slopes facing it, squared for a tight glint
                int sl = -((lc[x + 1] - lc[x - 1]) + (lb[x] - lt[x]));
                sl = sl < 0 ? 0 : sl > 255 ? 255 : sl;
                const int spec = (sl * sl) >> 8;
                const uint32_t w = D[row + x];
                const int R = dR(w), G = dG(w), B = dB(w);
                int cr, cg, cb;
                if constexpr (MODE == MODE_LIQUID_METAL) { // Chrome: grey body, strong highlights, cool tint
                    int h = lc[x] >> 2;
                    int body = (tm[h > 255 ? 255 : h] * 3) >> 2;
                    cr = body + spec; cg = body + spec + (glg[x] >> 4); cb = body + (body >> 2) + spec + (glb[x] >> 3);
                } else if constexpr (MODE == MODE_INK) { // Ink on paper: darkens by density, keeps its hue
                    int l = R > G ? R : G;
                    l = B > l ? B : l;
                    int d = tm[l], inv = l ? recip[l - 1] : 0; // 65535 / l (per cell)
                    int keep = (d * 180) >> 8;                  // Dominant channel keeps 70%
                    cr = 232 - d + ((keep * R * inv) >> 16) + (spec >> 3);
                    cg = 232 - d + ((keep * G * inv) >> 16) + (spec >> 3);
                    cb = 238 - d + ((keep * B * inv) >> 16) + (spec >> 3);
                } else { // Neon: tonemapped dye + bloom halo + white glints
                    int gr = glr[x], gg = glg[x], gb = glb[x];
                    cr = tm[R] + gr + (gr >> 1) + spec;
                    cg = tm[G] + gg + (gg >> 1) + spec;
                    cb = tm[B] + gb + (gb >> 1) + spec + 6; // Deep blue floor
                }
                cr = cr < 0 ? 0 : cr > 255 ? 255 : cr;
                cg = cg < 0 ? 0 : cg > 255 ? 255 : cg;
                cb = cb < 0 ? 0 : cb > 255 ? 255 : cb;
                out[row + x] = (uint16_t)(((cr & 0xF8) << 8) | ((cg & 0xFC) << 3) | (cb >> 3));
            }
            if constexpr (MODE == MODE_INK) {
                constexpr uint16_t INK_BG = (uint16_t)(((232 & 0xF8) << 8) | ((232 & 0xFC) << 3) | (238 >> 3));
                if (lo > 0) out[row + lo - 1] = INK_BG;
                if (hi + 1 < M) out[row + hi + 1] = INK_BG;
            }
        } else if constexpr (MODE == MODE_INK) {
            constexpr uint16_t INK_BG = (uint16_t)(((232 & 0xF8) << 8) | ((232 & 0xFC) << 3) | (238 >> 3));
            const int row = y * M;
            for (int x = 0; x < M; x++) out[row + x] = INK_BG;
        }
        int16_t *t = lt; lt = lc; lc = lb; lb = t; // Roll the luma rows
    }
}

inline void pass_shade(State &s, int y0, int y1) {
    if (s.mode == MODE_LIQUID_METAL) shade_rows<MODE_LIQUID_METAL>(s, y0, y1);
    else if (s.mode == MODE_INK)     shade_rows<MODE_INK>(s, y0, y1);
    else                             shade_rows<MODE_NEON>(s, y0, y1);
}

// ---------------------------------------------------------------------------
// The frame's job list. Jobs run strictly in order.
// ---------------------------------------------------------------------------
constexpr int RJ = 4; // Row jobs per pass
constexpr int J_CURL = 0, J_VORT = J_CURL + RJ, J_WALLS1 = J_VORT + RJ, J_ADV = J_WALLS1 + 1,
              J_WALLS2 = J_ADV + RJ, J_DIV = J_WALLS2 + 1, J_PRES = J_DIV + RJ,
              J_SUB = J_PRES + PRESSURE_ITERS, J_WALLS3 = J_SUB + RJ, J_DYE = J_WALLS3 + 1,
              J_SWAP = J_DYE + RJ, J_PART = J_SWAP + 1, J_BUCKET = J_PART + PART_JOBS,
              J_BLOOM_R = J_BUCKET + 1, J_BLOOM_C = J_BLOOM_R + RJ, J_SHADE = J_BLOOM_C + RJ,
              JOB_COUNT = J_SHADE + RJ;

inline void rows_of(int k, int lo, int hi, int *y0, int *y1) { // Split lo..hi into RJ chunks
    int n = hi - lo + 1, per = (n + RJ - 1) / RJ;
    *y0 = lo + k * per;
    *y1 = *y0 + per - 1 > hi ? hi : *y0 + per - 1;
}

inline void run_job(State &s, int j) {
    int y0, y1;
    if (j < J_VORT)         { rows_of(j - J_CURL, 1, N - 2, &y0, &y1); pass_curl(s, y0, y1); }
    else if (j < J_WALLS1)  { rows_of(j - J_VORT, 1, N - 2, &y0, &y1); pass_vort(s, y0, y1); }
    else if (j == J_WALLS1) { walls(s, s.bf->u, s.bf->v); FLUID_PROF(0); }
    else if (j < J_WALLS2)  { rows_of(j - J_ADV, 1, N - 2, &y0, &y1); pass_advect_vel(s, y0, y1); }
    else if (j == J_WALLS2) { walls(s, s.bf->u2, s.bf->v2); FLUID_PROF(1); }
    else if (j < J_PRES)    { rows_of(j - J_DIV, 1, N - 2, &y0, &y1); pass_div(s, y0, y1); }
    else if (j < J_SUB)     { pass_pressure(s); }
    else if (j < J_WALLS3)  { rows_of(j - J_SUB, 1, N - 2, &y0, &y1); pass_subtract(s, y0, y1); }
    else if (j == J_WALLS3) { walls(s, s.bf->u, s.bf->v); FLUID_PROF(2); }
    else if (j < J_SWAP)    { rows_of(j - J_DYE, 0, M - 1, &y0, &y1); pass_advect_dye(s, y0, y1); }
    else if (j == J_SWAP)   { s.cur ^= 1; FLUID_PROF(3); }
    else if (j < J_BUCKET) {
        int k = j - J_PART, per = NP / PART_JOBS;
        pass_particles(s, k * per, (k + 1) * per);
    }
    else if (j == J_BUCKET) { pass_buckets(s); FLUID_PROF(4); }
    else if (j < J_BLOOM_C) { rows_of(j - J_BLOOM_R, 0, N - 1, &y0, &y1); pass_bloom_rows(s, y0, y1); }
    else if (j < J_SHADE)   { rows_of(j - J_BLOOM_C, 0, N - 1, &y0, &y1); pass_bloom_cols(s, y0, y1); }
    else if (j < JOB_COUNT) { rows_of(j - J_SHADE, 0, M - 1, &y0, &y1); pass_shade(s, y0, y1); }
}

// Start a frame's simulation (after this frame's splats). tilt_x / tilt_y: gravity in the screen
// plane (-1..1, the IMU's tilt; 0 = lying flat, no pull).
inline void begin(State &s, float tilt_x, float tilt_y) {
    s.bfx = (int)(tilt_x * 256.0f);
    s.bfy = (int)(tilt_y * 256.0f);
    s.frame++;
}

// All jobs done: the new colours and particles become the displayed ones
inline void publish(State &s) { s.front ^= 1; }

// Convenience: a whole frame at once (host renderer, warm-up)
inline void step_all(State &s, float body_fx, float body_fy) {
    begin(s, body_fx, body_fy);
    for (int j = 0; j < JOB_COUNT; j++) run_job(s, j);
    publish(s);
}

inline uint32_t FLUID_IRAM_ATTR lanes(uint16_t c) { return ((uint32_t)c | ((uint32_t)c << 16)) & LANES; }

// Render one stream band (x0..x0+w-1, y0..y0+h-1; even y0, h) from the FRONT buffers into
// `dst` (BE RGB565, stride w): 2x2 blocks bilinear-interpolating fine-cell colours on packed lanes.
inline void FLUID_IRAM_ATTR render_band(const State &s, uint16_t *dst, int x0, int y0, int w, int h) {
    if (w <= 0 || h <= 0) return;
    const ParticleDraw &d = s.bf->draw[s.front];
    const uint16_t *col = s.col[s.front];
    uint32_t vrow[M];
    const int bx0 = x0 >> 1, bx1 = (x0 + w - 1) >> 1;
    const int ix_lo = s.ix[bx0], ix_hi = s.ix[bx1] + 1;
    const uint8_t *__restrict bix = s.ix + bx0;
    const uint8_t *__restrict bfx = s.fx + bx0;
    const int nblocks = bx1 - bx0;
    for (int r = 0; r < h; r += 2) {
        int by = (y0 + r) >> 1;
        int iy = s.ix[by], fy = s.fx[by];
        const uint16_t *c0 = col + iy * M, *c1 = c0 + M;
        for (int i = ix_lo; i <= ix_hi; i++) // Vertical lerp once per block row
            vrow[i] = (((lanes(c0[i]) * (32 - fy) + lanes(c1[i]) * fy) >> 5) & LANES);
        uint32_t *row0 = (uint32_t *)(dst + r * w);
        uint32_t *row1 = (uint32_t *)(dst + (r + 1) * w);
        for (int k = 0; k <= nblocks; k++) {
            int ix = bix[k], fx = bfx[k];
            uint32_t m = ((vrow[ix] * (32 - fx) + vrow[ix + 1] * fx) >> 5) & LANES;
            uint16_t c = (uint16_t)(m | (m >> 16));
            uint16_t be = (uint16_t)((c >> 8) | (c << 8));
            uint32_t pair = ((uint32_t)be << 16) | be;
            row0[k] = pair;
            row1[k] = pair;
        }
    }
    int b0 = y0 >> BUCKET_SHIFT, b1 = (y0 + h - 1) >> BUCKET_SHIFT;
    for (int bk = b0; bk <= b1 && bk < NBUCKET; bk++)
        for (int q = d.bucket_start[bk]; q < d.bucket_start[bk + 1]; q++) {
            int n = d.bucket_idx[q];
            int px = d.sx[n] - x0, py = d.sy[n] - y0;
            if (px < 0 || px >= w - 1 || py < 0 || py >= h) continue;
            dst[py * w + px]     = d.col[n]; // 2x1 px glint
            dst[py * w + px + 1] = d.col[n];
        }
}

} // namespace fluid
