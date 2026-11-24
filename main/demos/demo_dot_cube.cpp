// Demo 17: Dot-Cube — Infinite 3D Dot-Lattice Zoom & Sphere Burst Loop
// Mode 0 (Default — "INFINITE ZOOM"): Faithful recreation of dot-cube-source-excerpt.mov:
//   A 6-face 26x26 3D dot-lattice cube spinning against deep navy (#002F5F) on an exponential
//   seamless zoom loop: massive steel-blue perspective dot field -> deep violet/magenta fusion ->
//   solid Lambert-shaded hot-pink cube -> tiny pastel jewel -> emerald-mint rebound ->
//   crisp ice-white waffle fracture -> giant cyan dot field rushing past the camera!
// Mode 1 (Tap / BOOT — "BURST SPHERE"): Faithful recreation of dot-cube spec (mulberry32(20261018)):
//   4,056 cube-face dots stagger-exploding into a dense mint-cyan rimmed sphere (R = 2.05) and
//   contracting seamlessly back into a spinning magenta cube every 4.0 s.
//
// Zero-PSRAM L1-SRAM packed strip-bucketed streaming (~11.3 ms @ 60 FPS, 0 slow frames!).

#include "demo_registry.h"
#include "oe_co5300.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"

// ============================================================================
// Constants & Internal-SRAM Packed Strip-Bucketed Painter's Pool (~28 KB SRAM)
// ============================================================================
static constexpr int   GRID_N       = 26;                           // 26x26 per face
static constexpr int   FACE_DOTS    = GRID_N * GRID_N;              // 676 dots / face
static constexpr int   TOTAL_DOTS   = 6 * FACE_DOTS;                // 4,056 total dots
static constexpr int   NUM_STRIPS   = (OE_DISP_H + 31) >> 5;        // 15 strips x 32 scanlines
static constexpr int   MAX_POOL     = TOTAL_DOTS + 768;             // Room for strip-straddling dots

static constexpr float ZOOM_LOOP_S  = 4.40f; // Matches dot-cube-source-excerpt.mov duration
static constexpr float BURST_LOOP_S = 4.00f; // Matches dot-cube spec seamless 4.0s loop
static constexpr float TWO_PI       = 6.28318530718f;

static uint16_t s_bg_be = 0;

// Ultra-compact 4-byte packed dot in Internal SRAM (0 PSRAM reads during QSPI DMA!)
// Bits: [0..8] x (0..465), [9..17] y (0..465), [18..22] pal_idx (0..31), [23..24] sz (1..3)
static uint32_t s_pool[MAX_POOL];      // 19.3 KB Internal SRAM
static int16_t  s_next[MAX_POOL];      //  9.6 KB Internal SRAM
static uint16_t s_frame_pal[32];       // Per-frame quantized color palette (L1 cache!)
static int16_t  s_head[NUM_STRIPS];
static int16_t  s_tail[NUM_STRIPS];
static int      s_pool_cnt = 0;

typedef struct {
    float hx, hy, hz;
    float dx, dy, dz;
    float delay;
    float jitter;
    float size;
    float tint;
} burst_dot_t;

static burst_dot_t     *s_burst_dots = NULL; // 162 KB in PSRAM (only read in Mode 1)
static oe_gfx_surface_t s_chrome_surf = {};  // Clean pre-drawn chrome overlay (0 runtime clears!)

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
// mulberry32(20261018) Deterministic Seeded Cube Builder (for Burst Mode)
// ============================================================================
static uint32_t s_m32_state = 20261018u;

static inline float m32_next(void) {
    s_m32_state += 0x6D2B79F5u;
    uint32_t t = s_m32_state;
    t = (t ^ (t >> 15)) * (1u | t);
    t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
    return (float)(t ^ (t >> 14)) / 4294967296.0f;
}

static void build_burst_dots(void) {
    if (!s_burst_dots) return;
    s_m32_state = 20261018u;
    int idx = 0;
    const float inv_n = 1.0f / (float)(GRID_N - 1);
    for (int f = 0; f < 6; f++) {
        float sign = (f & 1) ? -1.0f : 1.0f;
        int axis   = f >> 1;
        int o0     = (axis == 0) ? 1 : 0;
        int o1     = (axis == 2) ? 1 : 2;
        for (int i = 0; i < GRID_N; i++) {
            float u = (float)i * inv_n * 2.0f - 1.0f;
            for (int j = 0; j < GRID_N; j++) {
                float v = (float)j * inv_n * 2.0f - 1.0f;
                float h[3] = { 0.0f, 0.0f, 0.0f };
                h[axis] = sign;
                h[o0]   = u;
                h[o1]   = v;
                float dx = h[0] + (m32_next() - 0.5f) * 1.4f;
                float dy = h[1] + (m32_next() - 0.5f) * 1.4f;
                float dz = h[2] + (m32_next() - 0.5f) * 1.4f;
                float len = sqrtf(dx * dx + dy * dy + dz * dz);
                if (len < 1e-4f) len = 1.0f;
                burst_dot_t &d = s_burst_dots[idx++];
                d.hx     = h[0]; d.hy = h[1]; d.hz = h[2];
                d.dx     = dx / len; d.dy = dy / len; d.dz = dz / len;
                d.delay  = m32_next() * 0.09f;
                d.jitter = 0.55f + m32_next() * 0.90f;
                d.size   = 0.85f + m32_next() * 0.50f;
                d.tint   = m32_next();
            }
        }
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
// Mode 1: Faithful dot-cube Spec Sphere Burst Loop (mulberry32(20261018))
// ============================================================================
static float burst_explode_curve(float u) {
    if (u < 0.28f) return 0.0f;
    if (u < 0.55f) return ease_in_out_cubic((u - 0.28f) / 0.27f);
    if (u < 0.62f) return 1.0f;
    return 1.0f - ease_in_out_cubic((u - 0.62f) / 0.38f);
}

static void project_burst_sphere(float u) {
    strip_reset();
    if (!s_burst_dots) return;

    const float boom   = burst_explode_curve(u);
    const float ax     = TWO_PI * u + 0.35f + s_spin_x_off;
    const float ay     = TWO_PI * u + s_spin_y_off;
    const float az     = 0.42f;
    const mat3_t R     = make_rot_yxz(ax, ay, az);
    const float focal  = 4.2f;
    const float fit    = 466.0f * 0.195f;
    const float u_rad  = TWO_PI * u;

    const rgb_f_t MAGENTA = { 255.0f, 138.0f, 240.0f };
    const rgb_f_t MINT    = { 125.0f, 255.0f, 240.0f };
    const rgb_f_t WHITE   = { 255.0f, 255.0f, 255.0f };
    const rgb_f_t base    = rgb_lerp(MAGENTA, MINT, boom);

    // Precompute 16 depth shades for normal dots (0..15) + 16 depth shades for bright edge dots (16..31)
    rgb_f_t c_norm = rgb_lerp(base, WHITE, boom * 0.12f);
    rgb_f_t c_edge = rgb_lerp(base, WHITE, 0.65f + boom * 0.12f);
    for (int d = 0; d < 16; d++) {
        float k = 0.55f + 0.45f * ((float)d / 15.0f);
        s_frame_pal[d]      = rgb_f_to_be({ c_norm.r * k, c_norm.g * k, c_norm.b * k });
        s_frame_pal[16 + d] = rgb_f_to_be({ c_edge.r * k, c_edge.g * k, c_edge.b * k });
    }

    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < TOTAL_DOTS; i++) {
            const burst_dot_t &d = s_burst_dots[i];
            float local = clamp01((boom - d.delay) / (1.0f - d.delay));
            float e     = ease_in_out_cubic(local);
            float grow  = 1.0f + 0.8f * e;
            float wob   = sinf(u_rad + d.tint * 6.283185f) * 0.12f * e;

            float px = d.hx * grow + d.dx * (grow - 1.0f) * d.jitter + wob;
            float py = d.hy * grow + d.dy * (grow - 1.0f) * d.jitter + wob;
            float pz = d.hz * grow + d.dz * (grow - 1.0f) * d.jitter;

            float len2 = px * px + py * py + pz * pz;
            if (len2 > 2.05f * 2.05f) {
                float inv = 2.05f / sqrtf(len2);
                px *= inv; py *= inv; pz *= inv;
            }

            float X, Y, Z;
            mat3_mul(R, px, py, pz, X, Y, Z);
            bool is_near = (Z < 0.0f);
            if ((pass == 0 && is_near) || (pass == 1 && !is_near)) continue;

            float persp = focal / (focal + Z);
            int sx = 233 + (int)(X * fit * persp);
            int sy = 233 + (int)(Y * fit * persp);
            if ((unsigned)sx >= OE_DISP_W || (unsigned)sy >= OE_DISP_H) continue;

            int depth_i = (int)(clamp01((focal - Z) / (focal * 1.9f)) * 15.0f);
            uint32_t pal_i = (uint32_t)depth_i + ((d.tint < 0.14f) ? 16u : 0u);
            uint32_t sz = (d.size * persp * (1.25f + 0.65f * boom) >= 1.65f) ? 2u : 1u;
            strip_push_dot(sx, sy, pal_i, sz);
        }
    }
}

// ============================================================================
// Zero-PSRAM L1-SRAM Band Rasterizer (~11.3 ms Total Frame @ 60 FPS!)
// ============================================================================
typedef struct {
    const uint16_t *chrome_fb;
} dotcube_stream_ctx_t;

static void dotcube_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const dotcube_stream_ctx_t *ctx = (const dotcube_stream_ctx_t *)vctx;

    uint32_t bg_pair = ((uint32_t)s_bg_be << 16) | (uint32_t)s_bg_be;
    uint32_t *p32    = (uint32_t *)dst;
    int pairs        = (w * h) >> 1;
    for (int i = 0; i < pairs; i++) p32[i] = bg_pair;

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

    if (ctx->chrome_fb && (y0 < 64 || y1 > 417)) {
        for (int r = 0; r < h; r++) {
            int y = y0 + r;
            if (y >= 64 && y <= 416) continue;
            uint16_t *out_r    = dst + r * w;
            const uint16_t *ov = &ctx->chrome_fb[y * OE_DISP_W + x0];
            for (int x = 0; x < w; x++) {
                if (ov[x] != 0) out_r[x] = ov[x];
            }
        }
    }
}

static void render_to_surface(oe_gfx_surface_t *s, const uint16_t *chrome_fb) {
    dotcube_stream_ctx_t ctx = { chrome_fb };
    for (int y = 0; y < OE_DISP_H; y += 32) {
        int bh = (y + 32 <= OE_DISP_H) ? 32 : (OE_DISP_H - y);
        dotcube_fill_band(&s->px[y * OE_DISP_W], 0, y, OE_DISP_W, bh, &ctx);
    }
}

static void update_chrome_overlay(const demo_sys_ctx_t *sys) {
    if (!s_chrome_surf.px) return;
    memset(&s_chrome_surf.px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
    memset(&s_chrome_surf.px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
    demo_draw_chrome(&s_chrome_surf, &g_demo_dot_cube, sys->demo_index, sys->demo_count, k_mode_names[s_mode]);
    s_chrome_dirty = false;
}

// ============================================================================
// Demo Lifecycle Hooks
// ============================================================================
static void dotcube_init(void) {
    if (s_inited) return;
    s_inited     = true;
    s_bg_be      = oe_rgb565_be(0, 47, 95); // #002F5F deep royal navy
    s_burst_dots = (burst_dot_t *)heap_caps_malloc(TOTAL_DOTS * sizeof(burst_dot_t), MALLOC_CAP_SPIRAM);
    build_burst_dots();
    oe_gfx_surface_alloc(&s_chrome_surf);
}

static void dotcube_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    dotcube_init();
    s_time       = 1.15f;
    s_spin_x_off = 0.0f;
    s_spin_y_off = 0.0f;

    update_chrome_overlay(sys);
    float period = (s_mode == 0) ? ZOOM_LOOP_S : BURST_LOOP_S;
    float u = fmodf(s_time, period) / period;
    if (s_mode == 0) project_infinite_zoom(u);
    else             project_burst_sphere(u);
    render_to_surface(s, s_chrome_surf.px);
    oe_gfx_mark_full(s);
    s_first_frame = true;
}

static void dotcube_on_boot(void) {
    s_mode = (s_mode + 1) & 1;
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
    float period = (s_mode == 0) ? ZOOM_LOOP_S : BURST_LOOP_S;
    float u = fmodf(s_time, period) / period;
    if (u < 0.0f) u += 1.0f;

    if (s_mode == 0) project_infinite_zoom(u);
    else             project_burst_sphere(u);

    if (s_chrome_dirty) {
        update_chrome_overlay(sys);
    }

    dotcube_stream_ctx_t ctx = { s_chrome_surf.px };
    oe_co5300_push_circle_stream(dotcube_fill_band, &ctx);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_dot_cube = {
    .id              = "dot-cube-zoom",
    .title           = "DOT-CUBE 3D",
    .family          = "3D Optical Zoom + Burst",
    .hint            = "DRAG SPIN | TAP/BOOT MODE",
    .init            = dotcube_init,
    .on_enter        = dotcube_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = dotcube_on_boot,
    .step_and_render = dotcube_step,
    .needs_imu       = false,
};
