// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 17: Dot-Cube - Infinite 3D Dot-Lattice Zoom & Burst Sphere
//
// Inspiration: the Amiga demoscene, in particular Kefrens' "Desert Dream" (Amiga 500, The
// Gathering 1993; https://microzeit.com/en-us/blogs/news/amiga-scene-desert-dream), and Tom
// Sella's dot-cube (MIT). The effects here are original; no art from those productions is used.
//
// Mode 0 ("INFINITE ZOOM"): a 6-face 26x26 3D dot-lattice cube spinning against deep navy
//   (#002F5F) on an exponential seamless zoom loop: massive steel-blue perspective dot field ->
//   deep violet/magenta fusion -> solid Lambert-shaded hot-pink cube -> tiny pastel jewel ->
//   emerald-mint rebound -> crisp ice-white waffle fracture -> giant cyan dot field rushing past.
// Mode 1 ("BURST SPHERE", tap / BOOT): 3,456 shaded bobs morph CUBE -> SPHERE -> TORUS on a
//   seamless 12 s loop: travelling ripples, a staggered detonation every 4 s with comet tails,
//   shockwave rings and a flash, an overshooting snap into the next shape, depth fog, cycling
//   cosine palettes, camera roll and dolly punch (engine: dot_burst.h, shared with the host
//   preview tools/dot_burst_video.cpp).
//
// Zero-PSRAM-framebuffer L1-SRAM strip-bucketed streaming straight into the CO5300 DMA bands.

#include "demo_registry.h"
#include "oe_co5300.h"
// Band-fill split (background vs sprites), two cycle-counter reads per band
static uint64_t s_cyc_bg = 0, s_cyc_spr = 0;
static uint32_t s_cyc_mark = 0;
#define DOTBURST_PROF(k) (s_cyc_mark = esp_cpu_get_cycle_count())
#include "esp_cpu.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "dot_burst.h"
#include "esp_timer.h"
#include "esp_log.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include <new>

// ============================================================================
// Constants & Internal-SRAM Packed Strip-Bucketed Painter's Pool (~28 KB SRAM)
// ============================================================================
static constexpr int   GRID_N       = 26;                           // 26x26 per face
static constexpr int   FACE_DOTS    = GRID_N * GRID_N;              // 676 dots / face
static constexpr int   TOTAL_DOTS   = 6 * FACE_DOTS;                // 4,056 total dots
static constexpr int   NUM_STRIPS   = (OE_DISP_H + 31) >> 5;        // 15 strips x 32 scanlines
static constexpr int   MAX_POOL     = TOTAL_DOTS + 768;             // Room for strip-straddling dots

static constexpr float ZOOM_LOOP_S  = 4.40f; // Matches dot-cube-source-excerpt.mov duration
static constexpr float TWO_PI       = 6.28318530718f;

static uint16_t s_bg_be = 0;

// Ultra-compact 4-byte packed dot in shared 32 KB Internal SRAM arena (0 extra static .bss!)
// Bits: [0..8] x (0..465), [9..17] y (0..465), [18..22] pal_idx (0..31), [23..24] sz (1..3)
static uint32_t * const s_pool = (uint32_t *)g_demo_sram_arena;                           // 19.3 KB
static int16_t  * const s_next = (int16_t *)(g_demo_sram_arena + MAX_POOL * sizeof(uint32_t)); // 9.6 KB
static uint16_t s_frame_pal[32];
static int16_t  s_head[NUM_STRIPS];
static int16_t  s_tail[NUM_STRIPS];
static int      s_pool_cnt = 0;

// Mode 1 engine: tables + per-frame LUTs in internal RAM (fill_band reads them per pixel),
// shapes and unsorted records in PSRAM, the sorted pool in the shared SRAM arena.
// Arena layout in Mode 1: [Hot: background / tone / sprite tables][sorted pool]. stage_dots()
// for frame k+1 runs on a core-1 worker while core 0 streams frame k (one hand-off each way).
static dotburst::Engine *s_burst = NULL;
static constexpr size_t BURST_HOT_BYTES = (sizeof(dotburst::Hot) + 15) & ~(size_t)15;
static constexpr int    BURST_POOL_CAP  = (int)((OE_DEMO_SRAM_ARENA_BYTES - BURST_HOT_BYTES) / sizeof(uint32_t));
static SemaphoreHandle_t s_go = NULL, s_done = NULL;
static volatile float s_work_t = 0.0f, s_work_sx = 0.0f, s_work_sy = 0.0f;
static volatile int   s_work_buf = 0;
static volatile int64_t s_work_us = 0;
static bool  s_pending = false;   // the worker owns buffer s_work_buf until s_done
static bool  s_resync  = true;    // timeline jumped (enter / mode switch): project synchronously
static oe_gfx_surface_t *s_chrome = NULL; // Shared overlay (demo_shared_chrome), P2-4

static bool         s_inited       = false;
static bool         s_first_frame  = false;
static bool         s_chrome_dirty = true;
static int          s_mode         = 0;     // 0 = INFINITE ZOOM, 1 = BURST SPHERE
static float        s_time         = 0.0f;
static float        s_spin_x_off   = 0.0f;
static float        s_spin_y_off   = 0.0f;

static const char * const k_mode_names[2] = { "INFINITE ZOOM", "BURST SPHERE" };

// ============================================================================
// Color & Math Helpers
// ============================================================================
static inline float clamp01(float x) {
    return (x < 0.0f) ? 0.0f : ((x > 1.0f) ? 1.0f : x);
}

static inline float ease_in_out_cubic(float x) {
    if (x < 0.5f) return 4.0f * x * x * x;
    float t = -2.0f * x + 2.0f;
    return 1.0f - 0.5f * t * t * t;
}

typedef struct { float r, g, b; } rgb_f_t;

static inline rgb_f_t rgb_lerp(rgb_f_t a, rgb_f_t b, float t) {
    t = clamp01(t);
    return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

static inline uint16_t rgb_f_to_be(rgb_f_t c) {
    int r = (int)c.r; if (r < 0) r = 0; else if (r > 255) r = 255;
    int g = (int)c.g; if (g < 0) g = 0; else if (g > 255) g = 255;
    int b = (int)c.b; if (b < 0) b = 0; else if (b > 255) b = 255;
    return oe_rgb565_be((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

static inline void strip_reset(void) {
    for (int i = 0; i < NUM_STRIPS; i++) {
        s_head[i] = -1;
        s_tail[i] = -1;
    }
    s_pool_cnt = 0;
}

static inline void strip_push_dot(int x, int y, uint32_t pal_idx, uint32_t sz) {
    if (x < 0 || x >= OE_DISP_W || y < 0 || y >= OE_DISP_H) return;
    int s0 = y >> 5;
    int y1 = y + (int)sz - 1;
    int s1 = (y1 >= OE_DISP_H) ? (NUM_STRIPS - 1) : (y1 >> 5);
    uint32_t packed = ((uint32_t)x & 0x1FFu) |
                      (((uint32_t)y & 0x1FFu) << 9) |
                      ((pal_idx & 0x1Fu) << 18) |
                      ((sz & 0x3u) << 23);
    for (int st = s0; st <= s1; st++) {
        if (s_pool_cnt >= MAX_POOL) return;
        int idx = s_pool_cnt++;
        s_pool[idx] = packed;
        s_next[idx] = -1;
        if (s_tail[st] >= 0) s_next[s_tail[st]] = (int16_t)idx;
        else                 s_head[st] = (int16_t)idx;
        s_tail[st] = (int16_t)idx;
    }
}

// ============================================================================
// 3x3 Rotation Matrix (Y -> X -> Z order)
// ============================================================================
typedef struct { float m[3][3]; } mat3_t;

static mat3_t make_rot_yxz(float ax, float ay, float az) {
    float cx = cosf(ax), sx = sinf(ax);
    float cy = cosf(ay), sy = sinf(ay);
    float cz = cosf(az), sz = sinf(az);
    mat3_t r;
    r.m[0][0] = cz * cy - sz * sx * sy;
    r.m[0][1] = -sz * cx;
    r.m[0][2] = cz * sy + sz * sx * cy;

    r.m[1][0] = sz * cy + cz * sx * sy;
    r.m[1][1] = cz * cx;
    r.m[1][2] = sz * sy - cz * sx * cy;

    r.m[2][0] = -cx * sy;
    r.m[2][1] = sx;
    r.m[2][2] = cx * cy;
    return r;
}

static inline void mat3_mul(const mat3_t &M, float x, float y, float z,
                            float &ox, float &oy, float &oz) {
    ox = M.m[0][0] * x + M.m[0][1] * y + M.m[0][2] * z;
    oy = M.m[1][0] * x + M.m[1][1] * y + M.m[1][2] * z;
    oz = M.m[2][0] * x + M.m[2][1] * y + M.m[2][2] * z;
}

// ============================================================================
// Mode 0: Faithful dot-cube-source-excerpt.mov Infinite 3D Dot-Lattice Zoom
// ============================================================================
static void project_infinite_zoom(float u) {
    strip_reset();

    float log_max = logf(13.5f);
    float log_min = logf(0.14f);
    float mid     = 0.5f * (log_max + log_min);
    float amp     = 0.5f * (log_max - log_min);
    float scale   = expf(mid + amp * cosf(TWO_PI * u));

    float ax = TWO_PI * u + 0.48f + s_spin_x_off;
    float ay = TWO_PI * u + 0.25f + s_spin_y_off;
    float az = 0.36f * sinf(TWO_PI * u);
    mat3_t R = make_rot_yxz(ax, ay, az);

    const rgb_f_t C_NAVY    = {   0.0f,  47.0f,  95.0f };
    const rgb_f_t C_STEEL   = { 118.0f, 184.0f, 244.0f };
    const rgb_f_t C_VIOLET  = { 126.0f,  36.0f, 198.0f };
    const rgb_f_t C_MAGENTA = { 255.0f, 102.0f, 242.0f };
    const rgb_f_t C_BLUSH   = { 255.0f, 232.0f, 250.0f };
    const rgb_f_t C_MINT    = {  76.0f, 252.0f, 210.0f };
    const rgb_f_t C_ICE     = { 236.0f, 254.0f, 255.0f };
    const rgb_f_t C_CYAN    = { 124.0f, 206.0f, 248.0f };

    rgb_f_t base_col;
    if (u < 0.20f)      base_col = rgb_lerp(C_NAVY, C_STEEL, 0.28f + 0.72f * (u / 0.20f));
    else if (u < 0.30f) base_col = rgb_lerp(C_STEEL, C_VIOLET, (u - 0.20f) / 0.10f);
    else if (u < 0.38f) base_col = rgb_lerp(C_VIOLET, C_MAGENTA, (u - 0.30f) / 0.08f);
    else if (u < 0.48f) base_col = rgb_lerp(C_MAGENTA, C_BLUSH, (u - 0.38f) / 0.10f);
    else if (u < 0.56f) base_col = rgb_lerp(C_BLUSH, C_MINT, (u - 0.48f) / 0.08f);
    else if (u < 0.68f) base_col = C_MINT;
    else if (u < 0.75f) base_col = rgb_lerp(C_MINT, C_ICE, (u - 0.68f) / 0.07f);
    else if (u < 0.84f) base_col = rgb_lerp(C_ICE, C_CYAN, (u - 0.75f) / 0.09f);
    else                base_col = rgb_lerp(C_CYAN, C_NAVY, 0.72f * ((u - 0.84f) / 0.16f));

    static const float k_n[6][3] = {
        { 1, 0, 0}, {-1, 0, 0}, { 0, 1, 0}, { 0,-1, 0}, { 0, 0, 1}, { 0, 0,-1}
    };
    static const float k_u[6][3] = {
        { 0, 1, 0}, { 0, 1, 0}, { 1, 0, 0}, { 1, 0, 0}, { 1, 0, 0}, { 1, 0, 0}
    };
    static const float k_v[6][3] = {
        { 0, 0, 1}, { 0, 0, 1}, { 0, 0, 1}, { 0, 0, 1}, { 0, 1, 0}, { 0, 1, 0}
    };

    const float focal    = 4.2f;
    const float proj_k   = 112.0f * focal;
    const float inv_step = 2.0f / (float)(GRID_N - 1);
    const float lx = -0.42f, ly = -0.52f, lz = -0.74f;

    uint32_t front_sz = (scale < 0.68f) ? 3u : 2u;
    bool draw_back    = (scale > 0.52f);

    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0 && !draw_back) continue;
        for (int f = 0; f < 6; f++) {
            float nx, ny, nz;
            mat3_mul(R, k_n[f][0], k_n[f][1], k_n[f][2], nx, ny, nz);
            float fcx = nx * scale, fcy = ny * scale, fcz = nz * scale;
            float view_dot = fcx * nx + fcy * ny + (fcz + focal) * nz;
            bool is_front  = (view_dot < 0.0f);
            if ((pass == 0 && is_front) || (pass == 1 && !is_front)) continue;

            rgb_f_t face_col;
            if (pass == 0) {
                face_col = rgb_lerp(C_NAVY, base_col, 0.34f);
            } else {
                float ndotl = nx * lx + ny * ly + nz * lz;
                if (ndotl < 0.0f) ndotl = 0.0f;
                float shade = 0.42f + 0.68f * ndotl;
                face_col = { base_col.r * shade, base_col.g * shade, base_col.b * shade };
            }
            uint32_t pal_i = (uint32_t)(pass * 6 + f);
            s_frame_pal[pal_i] = rgb_f_to_be(face_col);
            uint32_t dsz       = (pass == 0) ? 1u : front_sz;

            float ux, uy, uz, vx, vy, vz;
            mat3_mul(R, k_u[f][0], k_u[f][1], k_u[f][2], ux, uy, uz);
            mat3_mul(R, k_v[f][0], k_v[f][1], k_v[f][2], vx, vy, vz);

            float dux = ux * scale * inv_step, duy = uy * scale * inv_step, duz = uz * scale * inv_step;
            float dvx = vx * scale * inv_step, dvy = vy * scale * inv_step, dvz = vz * scale * inv_step;

            float rx0 = fcx - (ux + vx) * scale;
            float ry0 = fcy - (uy + vy) * scale;
            float rz0 = fcz - (uz + vz) * scale;

            for (int j = 0; j < GRID_N; j++) {
                float px = rx0, py = ry0, pz = rz0;
                for (int i = 0; i < GRID_N; i++) {
                    float cz = focal + pz;
                    if (cz > 0.25f) {
                        float inv_z = proj_k / cz;
                        int sx = 233 + (int)(px * inv_z) - (int)(dsz >> 1);
                        int sy = 233 + (int)(py * inv_z) - (int)(dsz >> 1);
                        if ((unsigned)sx < OE_DISP_W && (unsigned)sy < OE_DISP_H) {
                            strip_push_dot(sx, sy, pal_i, dsz);
                        }
                    }
                    px += dux; py += duy; pz += duz;
                }
                rx0 += dvx; ry0 += dvy; rz0 += dvz;
            }
        }
    }
}

// ============================================================================
// Mode 1: Burst Sphere (dot_burst.h) + profiling
// ============================================================================
static int64_t s_prof_proj_us = 0, s_prof_stream_us = 0, s_prof_max_us = 0;
static int     s_prof_worst_prep = 0, s_prof_worst_stream = 0;
static bool    s_prof_worst_burst = false, s_prof_worst_pending = false;
static int     s_prof_frames = 0, s_prof_slow = 0, s_prof_max_pool = 0, s_prof_drops = 0;

// ============================================================================
// Zero-PSRAM L1-SRAM Band Rasterizer (~11.3 ms Total Frame @ 60 FPS!)
// ============================================================================
typedef struct {
    const uint16_t *chrome_fb;
} dotcube_stream_ctx_t;

// Top / bottom HUD chrome (rows < 64 and > 416): non-zero overlay pixels win
static inline __attribute__((always_inline)) void overlay_chrome(uint16_t *dst, int x0, int y0, int w, int h,
                                                                 const uint16_t *chrome_fb) {
    const int y1 = y0 + h;
    if (!chrome_fb || !(y0 < 64 || y1 > 417)) return;
    for (int r = 0; r < h; r++) {
        int y = y0 + r;
        if (y >= 64 && y <= 416) continue;
        uint16_t *out_r    = dst + r * w;
        const uint16_t *ov = &chrome_fb[y * OE_DISP_W + x0];
        for (int x = 0; x < w; x++) {
            if (ov[x] != 0) out_r[x] = ov[x];
        }
    }
}

static void IRAM_ATTR dotcube_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const dotcube_stream_ctx_t *ctx = (const dotcube_stream_ctx_t *)vctx;

    oe_simd_fill_u16(dst, s_bg_be, (size_t)w * (size_t)h);

    int st0 = y0 >> 5;
    int st1 = (y0 + h - 1) >> 5;
    if (st1 >= NUM_STRIPS) st1 = NUM_STRIPS - 1;

    const int x1 = x0 + w;
    const int y1 = y0 + h;
    for (int st = st0; st <= st1; st++) {
        for (int idx = s_head[st]; idx >= 0; idx = s_next[idx]) {
            uint32_t p = s_pool[idx];
            int dx0    = (int)(p & 0x1FFu);
            int dy0    = (int)((p >> 9) & 0x1FFu);
            int sz     = (int)((p >> 23) & 0x3u);
            if (dx0 + sz <= x0 || dx0 >= x1 || dy0 + sz <= y0 || dy0 >= y1) continue;

            uint16_t c = s_frame_pal[(p >> 18) & 0x1Fu];
            if (sz == 1) {
                dst[(dy0 - y0) * w + (dx0 - x0)] = c;
            } else {
                int cx0 = (dx0 < x0) ? x0 : dx0;
                int cx1 = (dx0 + sz > x1) ? x1 : (dx0 + sz);
                int cy0 = (dy0 < y0) ? y0 : dy0;
                int cy1 = (dy0 + sz > y1) ? y1 : (dy0 + sz);
                for (int y = cy0; y < cy1; y++) {
                    uint16_t *row = dst + (y - y0) * w;
                    for (int x = cx0; x < cx1; x++) {
                        row[x - x0] = c;
                    }
                }
            }
        }
    }

    overlay_chrome(dst, x0, y0, w, h, ctx->chrome_fb);
}

// Mode 1: the engine's background + sprites, then the same chrome overlay
static void IRAM_ATTR burst_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const dotcube_stream_ctx_t *ctx = (const dotcube_stream_ctx_t *)vctx;
    uint32_t c0 = esp_cpu_get_cycle_count();
    s_burst->fill_band(dst, x0, y0, w, h);
    uint32_t c1 = esp_cpu_get_cycle_count();
    s_cyc_bg += (uint32_t)(s_cyc_mark - c0); s_cyc_spr += (uint32_t)(c1 - s_cyc_mark);
    overlay_chrome(dst, x0, y0, w, h, ctx->chrome_fb);
}

static bool burst_active(void) { return s_mode == 1 && s_burst != NULL; }

static void burst_worker(void *arg) {
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_go, portMAX_DELAY);
        int64_t t0 = esp_timer_get_time();
        s_burst->stage_dots(s_work_t, s_work_sx, s_work_sy, s_work_buf);
        s_work_us = esp_timer_get_time() - t0;
        xSemaphoreGive(s_done);
    }
}

// Waits for an outstanding worker frame (call before touching its buffer or the timeline)
static void burst_drain(void) {
    if (s_pending) { xSemaphoreTake(s_done, portMAX_DELAY); s_pending = false; }
}

// Mode 1 frame prep on core 0: take the frame the worker projected for this s_time (or project
// it here after a jump), finish it into the arena, and start the worker on the next frame.
static int64_t s_prof_wait_us = 0, s_prof_worker_us = 0;
static void burst_prepare(float dt_next) {
    int ready;
    if (s_pending && !s_resync) {
        int64_t w0 = esp_timer_get_time();
        xSemaphoreTake(s_done, portMAX_DELAY);
        s_prof_wait_us += esp_timer_get_time() - w0;
        s_prof_worker_us += s_work_us;
        s_pending = false;
        ready = s_work_buf;
    } else {
        burst_drain();
        ready = 0;
        s_burst->stage_dots(s_time, s_spin_x_off, s_spin_y_off, ready);
        s_resync = false;
    }
    s_burst->stage_finish(ready);
    if (s_go) {
        s_work_buf = ready ^ 1;
        s_work_t   = s_time + dt_next;              // predicted: the next frame's step adds the same dt
        s_work_sx  = s_spin_x_off;
        s_work_sy  = s_spin_y_off;
        s_pending  = true;
        xSemaphoreGive(s_go);
    }
}

static void render_to_surface(oe_gfx_surface_t *s, const uint16_t *chrome_fb) {
    if (burst_active()) {
        s_burst->fill_frame(s->px);
        overlay_chrome(s->px, 0, 0, OE_DISP_W, OE_DISP_H, chrome_fb);
        return;
    }
    dotcube_stream_ctx_t ctx = { chrome_fb };
    for (int y = 0; y < OE_DISP_H; y += 32) {
        int bh = (y + 32 <= OE_DISP_H) ? 32 : (OE_DISP_H - y);
        dotcube_fill_band(&s->px[y * OE_DISP_W], 0, y, OE_DISP_W, bh, &ctx);
    }
}

// Projects the current mode at s_time (dt_next: the expected next step, for the worker).
// A switch into Mode 1 does not project on core 0 (5-8 ms cold: a slow frame). That one frame
// pushes nothing: the worker starts at once and the panel keeps the previous image while the
// main loop's frame pacing gives core 1 the time. While a stream capture is armed (swipe
// snapshot, video recorder) the frame must be real, so it projects synchronously instead.
enum frame_kind_t { FRAME_ZOOM, FRAME_BURST, FRAME_SKIP };
static frame_kind_t project_current(float dt_next, bool allow_defer) {
    if (burst_active()) {
        if (allow_defer && s_resync && s_go && !oe_co5300_stream_capture_armed()) {
            burst_drain();
            s_resync   = false;
            s_work_buf = 0;
            s_work_t   = s_time + dt_next;
            s_work_sx  = s_spin_x_off;
            s_work_sy  = s_spin_y_off;
            s_pending  = true;
            xSemaphoreGive(s_go);
            return FRAME_SKIP;
        }
        burst_prepare(dt_next);
        return FRAME_BURST;
    }
    float u = fmodf(s_time, ZOOM_LOOP_S) / ZOOM_LOOP_S;
    if (u < 0.0f) u += 1.0f;
    project_infinite_zoom(u);
    return FRAME_ZOOM;
}

static void update_chrome_overlay(const demo_sys_ctx_t *sys) {
    if (!s_chrome || !s_chrome->px) return;
    memset(&s_chrome->px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
    memset(&s_chrome->px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
    demo_draw_chrome(s_chrome, &g_demo_dot_cube, sys->demo_index, sys->demo_count, k_mode_names[s_mode]);
    s_chrome_dirty = false;
}

// ============================================================================
// Demo Lifecycle Hooks
// ============================================================================
static void dotcube_init(void) {
    if (s_inited) return;
    s_inited     = true;
    s_bg_be      = oe_rgb565_be(0, 47, 95); // #002F5F deep royal navy
    // Mode 1 engine: tables in PSRAM (only ~11 KB of internal SRAM is free at this point; the
    // per-pixel tables go into the SRAM arena each frame), shapes and records in PSRAM.
    void *mem = heap_caps_malloc(sizeof(dotburst::Engine), MALLOC_CAP_SPIRAM);
    dotburst::Buffers bufs = {
        (dotburst::Pos *)heap_caps_malloc(3 * dotburst::ND * sizeof(dotburst::Pos), MALLOC_CAP_SPIRAM),
        (dotburst::Dir *)heap_caps_malloc(dotburst::ND * sizeof(dotburst::Dir), MALLOC_CAP_SPIRAM),
        (dotburst::Aux *)heap_caps_malloc(3 * dotburst::ND * sizeof(dotburst::Aux), MALLOC_CAP_SPIRAM),
        { (uint32_t *)heap_caps_malloc(dotburst::MAX_REC * sizeof(uint32_t), MALLOC_CAP_SPIRAM),
          (uint32_t *)heap_caps_malloc(dotburst::MAX_REC * sizeof(uint32_t), MALLOC_CAP_SPIRAM) },
        { (uint8_t *)heap_caps_malloc(dotburst::MAX_REC, MALLOC_CAP_SPIRAM),
          (uint8_t *)heap_caps_malloc(dotburst::MAX_REC, MALLOC_CAP_SPIRAM) },
        (dotburst::Hot *)g_demo_sram_arena,
        (uint32_t *)(g_demo_sram_arena + BURST_HOT_BYTES),
        BURST_POOL_CAP,
    };
    if (mem && bufs.pos && bufs.dir && bufs.aux && bufs.rec[0] && bufs.rec[1] && bufs.key[0] && bufs.key[1]) {
        s_burst = new (mem) dotburst::Engine();
        s_burst->bind(bufs);
        s_burst->build();
        // Core 1 worker; its stack lives in PSRAM (the loop keeps its state in registers)
        s_go   = xSemaphoreCreateBinary();
        s_done = xSemaphoreCreateBinary();
        if (!s_go || !s_done ||
            xTaskCreatePinnedToCoreWithCaps(burst_worker, "oe_dotburst", 3072, NULL, tskIDLE_PRIORITY + 5, NULL, 1,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            if (s_go)   { vSemaphoreDelete(s_go);   s_go   = NULL; }
            if (s_done) { vSemaphoreDelete(s_done); s_done = NULL; }
            ESP_LOGW("dotcube", "core 1 worker unavailable; projecting on core 0");
        }
        ESP_LOGI("dotcube", "burst engine %u B PSRAM, hot %u B + pool %d in SRAM arena, worker=%s",
                 (unsigned)sizeof(dotburst::Engine), (unsigned)BURST_HOT_BYTES, BURST_POOL_CAP,
                 s_go ? "core 1" : "core 0");
    } else {
        ESP_LOGE("dotcube", "burst engine allocation failed; BURST SPHERE disabled");
        heap_caps_free(mem);
        heap_caps_free(bufs.pos); heap_caps_free(bufs.dir); heap_caps_free(bufs.aux);
        heap_caps_free(bufs.rec[0]); heap_caps_free(bufs.rec[1]);
        heap_caps_free(bufs.key[0]); heap_caps_free(bufs.key[1]);
    }
    s_chrome = demo_shared_chrome();
}

static void dotcube_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    dotcube_init();
    s_time       = 1.15f;
    s_spin_x_off = 0.0f;
    s_spin_y_off = 0.0f;

    s_resync     = true;

    update_chrome_overlay(sys);
    project_current(sys->dt_s > 0.0f ? sys->dt_s : (1.0f / 60.0f), false);
    render_to_surface(s, (s_chrome ? s_chrome->px : NULL));
    oe_gfx_mark_full(s);
    s_first_frame = true;
}

static void dotcube_on_boot(void) {
    s_mode = (s_mode + 1) & 1;
    s_resync = true;
    s_chrome_dirty = true;
}

static bool dotcube_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                         bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) { s_first_frame = false; return false; }

    if (touch_for_demo && tp) {
        if (tp->just_released && abs(tp->x - tp->start_x) < 14 && abs(tp->y - tp->start_y) < 14) {
            dotcube_on_boot();
        } else if (tp->pressed) {
            s_spin_y_off += (float)tp->dx * 0.012f;
            s_spin_x_off += (float)tp->dy * 0.012f;
        }
    }

    s_time += sys->dt_s;
    if (s_time >= 132.0f) s_time -= 132.0f;    // lcm of both loops (4.4 s, 12 s): seamless wrap

    const int64_t t0 = esp_timer_get_time();
    const frame_kind_t kind = project_current(sys->dt_s, true);
    if (kind == FRAME_SKIP) {               // Mode 1 starts next frame; 0 bytes pushed now
        if (s_chrome_dirty) update_chrome_overlay(sys);   // the new mode name, off the next frame
        oe_gfx_clear_dirty(s);
        return true;                        // "drawn": keep frame pacing (core 1 needs the time)
    }
    const bool burst_frame = (kind == FRAME_BURST);
    if (s_chrome_dirty) {
        update_chrome_overlay(sys);
    }
    const int64_t t1 = esp_timer_get_time();

    dotcube_stream_ctx_t ctx = { (s_chrome ? s_chrome->px : NULL) };
    oe_co5300_push_circle_stream(burst_frame ? burst_fill_band : dotcube_fill_band, &ctx);
    oe_gfx_clear_dirty(s);

    const int64_t t2 = esp_timer_get_time();
    s_prof_proj_us   += t1 - t0;
    s_prof_stream_us += t2 - t1;
    if (t2 - t0 > s_prof_max_us) {
        s_prof_max_us = t2 - t0;
        s_prof_worst_prep = (int)(t1 - t0); s_prof_worst_stream = (int)(t2 - t1);
        s_prof_worst_burst = burst_frame; s_prof_worst_pending = s_pending;
    }
    if (t2 - t0 > 16000) s_prof_slow++;
    s_prof_frames++;
    if (burst_frame) {
        if (s_burst->n_pool > s_prof_max_pool) s_prof_max_pool = s_burst->n_pool;
        s_prof_drops += s_burst->fr.drops;
    }
    return true;
}

// Serial '@' (outside frame timing): this demo's own project / stream split since the last call
extern "C" void demo_dot_cube_print_stats(void) {
    const int n = s_prof_frames ? s_prof_frames : 1;
    ESP_LOGI("dotcube", "[DOTCUBE] mode=%s frames=%d prep=%.2fms (wait %.2f) stream=%.2fms (bg %.2f + sprites %.2f) "
             "max=%.2fms (%s prep %d + stream %d us%s) slow(>16ms)=%d core1=%.2fms pool_max=%d/%d drops=%d",
             k_mode_names[s_mode], s_prof_frames, (double)s_prof_proj_us / n / 1000.0,
             (double)s_prof_wait_us / n / 1000.0, (double)s_prof_stream_us / n / 1000.0,
             s_cyc_bg / 240000.0 / n, s_cyc_spr / 240000.0 / n, (double)s_prof_max_us / 1000.0,
             s_prof_worst_burst ? "burst" : "zoom", s_prof_worst_prep, s_prof_worst_stream,
             s_prof_worst_pending ? ", core 1 busy" : "", s_prof_slow,
             (double)s_prof_worker_us / n / 1000.0, s_prof_max_pool, BURST_POOL_CAP, s_prof_drops);
    s_cyc_bg = s_cyc_spr = 0;
    s_prof_wait_us = s_prof_worker_us = 0;
    s_prof_proj_us = s_prof_stream_us = s_prof_max_us = 0;
    s_prof_frames = s_prof_slow = s_prof_max_pool = s_prof_drops = 0;
}

const oe_demo_t g_demo_dot_cube = {
    .id              = "dot-cube-zoom",
    .title           = "DOT-CUBE 3D",
    .family          = "3D Optical Zoom + Burst",
    .hint            = "DRAG SPIN | TAP/BOOT MODE",
    .init            = dotcube_init,
    .on_enter        = dotcube_on_enter,
    .on_exit         = burst_drain,
    .on_boot_btn     = dotcube_on_boot,
    .step_and_render = dotcube_step,
    .needs_imu       = false,
};
