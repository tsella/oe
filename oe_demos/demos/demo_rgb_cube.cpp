// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 18: RGB565 Palette Cube — every one of the 65,536 colors the CO5300 panel can show.
//
// The RGB565 color space IS a cube: R (5 bit) x G (6 bit) x B (5 bit). Each object-space point
// (x, y, z) in [0,1]^3 maps to exactly one panel color (R = x*32, G = y*64, B = z*32). We spin
// that cube and, in SWEEP mode, carve the white corner away with a cut depth `d` that sweeps
// 1 -> 0 -> 1. The three exposed inner faces (R = d, G = d, B = d planes) reveal the interior,
// so over one sweep every color appears on screen: a color shows up when d == min(R, G, B).
// A 64 Kbit "seen" bitmap counts distinct colors actually streamed to the panel (live badge).
//
// Rendering: orthographic projection keeps color an AFFINE function of screen (x, y) on each
// planar face, so faces rasterize with 3 fixed-point adds per pixel (no divides, no sqrt).
// Painter's order needs no z-buffer: inner (cavity) faces first, then front-facing outer hull
// faces, which can never be occluded on a convex hull. Bands are synthesized straight into the
// Internal-SRAM ping-pong DMA buffers via oe_co5300_push_circle_stream (zero PSRAM traffic).

#include "demo_registry.h"
#include "oe_co5300.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Geometry & state
// ---------------------------------------------------------------------------
static constexpr float CUBE_HALF   = 96.0f;   // Half edge (px): silhouette radius 96*sqrt(3) = 166
static constexpr float CENTER_X    = 233.0f;
static constexpr float CENTER_Y    = 238.0f;  // Keeps cube inside y = 72..404 (chrome-free rows)
static constexpr float SWEEP_S     = 7.0f;    // One-way cut sweep duration (1 -> 0 or 0 -> 1)
static constexpr int   MAX_FACES   = 12;
static constexpr int   CHROME_TOP  = 64;
static constexpr int   CHROME_BOT  = 417;

typedef struct {
    float sx[4], sy[4];      // Projected vertices (screen px)
    float ymin, ymax;
    // Affine color gradients in channel units (R/B 0..32, G 0..64); stepped as 16.16 fixed point
    float a0[3];             // Attribute value at (sx[0], sy[0])
    float dadx[3], dady[3];
} face_t;

typedef struct {
    face_t faces[MAX_FACES];
    int    n_faces;
    int    n_inner;          // faces[0 .. n_inner-1] are cavity faces (drawn first)
    int    y_top, y_bot;     // Cube vertical extent this frame (rows [y_top, y_bot))
    int    x_min, x_max;     // Cube horizontal extent this frame
    bool   count;            // Count distinct colors this frame
} cube_frame_t;

static cube_frame_t s_frame;
static float        s_time        = 0.0f;
static float        s_drag_x      = 0.0f;
static float        s_drag_y      = 0.0f;
static int          s_mode        = 0;      // 0 = SWEEP (palette coverage), 1 = SOLID tumble
static bool         s_first_frame = false;
static bool         s_chrome_dirty = true;
static int          s_sweep_idx   = -1;
static uint32_t     s_seen_count  = 0;
static uint32_t     s_shown_count = 0xFFFFFFFFu;
static int64_t      s_last_badge_us = 0;
static uint32_t    *s_seen_bits   = NULL;   // 65,536-bit bitmap (8 KB) in the shared SRAM arena
static bool         s_full_push   = true;   // Next frame re-streams the whole circle (chrome too)
static int          s_prev_x0 = 0, s_prev_y0 = 0, s_prev_x1 = -1, s_prev_y1 = -1;

// ---------------------------------------------------------------------------
// Math helpers
// ---------------------------------------------------------------------------
typedef struct { float m[3][3]; } mat3_t;

static mat3_t mat_mul(const mat3_t &a, const mat3_t &b) {
    mat3_t r;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        }
    }
    return r;
}

static mat3_t rot_axis(float ax, float ay, float az, float ang) {
    float c = cosf(ang), s = sinf(ang), t = 1.0f - c;
    mat3_t r = {{
        { t * ax * ax + c,      t * ax * ay - s * az, t * ax * az + s * ay },
        { t * ax * ay + s * az, t * ay * ay + c,      t * ay * az - s * ax },
        { t * ax * az - s * ay, t * ay * az + s * ax, t * az * az + c      },
    }};
    return r;
}

// ---------------------------------------------------------------------------
// Face setup: project an object-space parallelogram (corner p0, edges e1, e2; coords in [0,1])
// ---------------------------------------------------------------------------
static void add_face(cube_frame_t *f, const mat3_t &M,
                     const float p0[3], const float e1[3], const float e2[3], const float n[3]) {
    if (f->n_faces >= MAX_FACES) return;
    // Degenerate (zero-area) faces vanish when the cut depth hits 0 or 1
    float l1 = fabsf(e1[0]) + fabsf(e1[1]) + fabsf(e1[2]);
    float l2 = fabsf(e2[0]) + fabsf(e2[1]) + fabsf(e2[2]);
    if (l1 < 1e-4f || l2 < 1e-4f) return;
    // Back-face cull (viewer looks down -Z, so front faces have rotated normal z > 0)
    float nz = M.m[2][0] * n[0] + M.m[2][1] * n[1] + M.m[2][2] * n[2];
    if (nz <= 0.02f) return;

    float pts[4][3];
    for (int k = 0; k < 3; k++) {
        pts[0][k] = p0[k];
        pts[1][k] = p0[k] + e1[k];
        pts[2][k] = p0[k] + e1[k] + e2[k];
        pts[3][k] = p0[k] + e2[k];
    }
    face_t *fc = &f->faces[f->n_faces];
    fc->ymin = 1e9f;
    fc->ymax = -1e9f;
    for (int v = 0; v < 4; v++) {
        float ox = (pts[v][0] - 0.5f) * 2.0f * CUBE_HALF;
        float oy = (pts[v][1] - 0.5f) * 2.0f * CUBE_HALF;
        float oz = (pts[v][2] - 0.5f) * 2.0f * CUBE_HALF;
        fc->sx[v] = CENTER_X + M.m[0][0] * ox + M.m[0][1] * oy + M.m[0][2] * oz;
        fc->sy[v] = CENTER_Y + M.m[1][0] * ox + M.m[1][1] * oy + M.m[1][2] * oz;
        if (fc->sy[v] < fc->ymin) fc->ymin = fc->sy[v];
        if (fc->sy[v] > fc->ymax) fc->ymax = fc->sy[v];
        if ((int)fc->sx[v] - 1 < f->x_min) f->x_min = (int)fc->sx[v] - 1;
        if ((int)fc->sx[v] + 1 > f->x_max) f->x_max = (int)fc->sx[v] + 1;
    }
    // Screen-space edge vectors & affine attribute solve
    float e1x = fc->sx[1] - fc->sx[0], e1y = fc->sy[1] - fc->sy[0];
    float e2x = fc->sx[3] - fc->sx[0], e2y = fc->sy[3] - fc->sy[0];
    float det = e1x * e2y - e1y * e2x;
    if (fabsf(det) < 1.0f) return;
    float inv = 1.0f / det;
    static const float k_scale[3] = { 32.0f, 64.0f, 32.0f };
    for (int c = 0; c < 3; c++) {
        float da1 = e1[c] * k_scale[c];
        float da2 = e2[c] * k_scale[c];
        fc->a0[c]   = p0[c] * k_scale[c];
        fc->dadx[c] = (e2y * da1 - e1y * da2) * inv;
        fc->dady[c] = (-e2x * da1 + e1x * da2) * inv;
    }
    if ((int)fc->ymin < f->y_top) f->y_top = (int)fc->ymin;
    if ((int)fc->ymax + 1 > f->y_bot) f->y_bot = (int)fc->ymax + 1;
    f->n_faces++;
}

// Build all visible faces of the cube with its white (1,1,1) corner cut back to depth d.
static void build_frame(float d, const mat3_t &M, bool count) {
    cube_frame_t *f = &s_frame;
    f->n_faces = 0;
    f->y_top   = OE_DISP_H;
    f->y_bot   = 0;
    f->x_min   = OE_DISP_W;
    f->x_max   = -1;
    f->count   = count;
    float c = 1.0f - d; // Cut size

    // Inner cavity faces first (planes x=d, y=d, z=d facing +axis into the cavity)
    for (int a = 0; a < 3; a++) {
        int b = (a + 1) % 3, k = (a + 2) % 3;
        float p0[3] = {}, e1[3] = {}, e2[3] = {}, n[3] = {};
        p0[a] = d; p0[b] = d; p0[k] = d;
        e1[b] = c; e2[k] = c; n[a] = 1.0f;
        add_face(f, M, p0, e1, e2, n);
    }
    f->n_inner = f->n_faces;

    // Outer hull faces: low planes are full squares; high planes are L-shapes (2 rects)
    for (int a = 0; a < 3; a++) {
        int b = (a + 1) % 3, k = (a + 2) % 3;
        float p0[3] = {}, e1[3] = {}, e2[3] = {}, n[3] = {};
        // Low face (axis = 0)
        e1[b] = 1.0f; e2[k] = 1.0f; n[a] = -1.0f;
        add_face(f, M, p0, e1, e2, n);
        // High face (axis = 1): rect A covers b in [0, d), k in [0, 1]
        float pa[3] = {}, ea1[3] = {}, ea2[3] = {}, na[3] = {};
        pa[a] = 1.0f; ea1[b] = d; ea2[k] = 1.0f; na[a] = 1.0f;
        add_face(f, M, pa, ea1, ea2, na);
        // rect B covers b in [d, 1], k in [0, d)
        float pb[3] = {}, eb1[3] = {}, eb2[3] = {};
        pb[a] = 1.0f; pb[b] = d; eb1[b] = c; eb2[k] = d;
        add_face(f, M, pb, eb1, eb2, na);
    }
    if (f->y_top < CHROME_TOP) f->y_top = CHROME_TOP;
    if (f->y_bot > CHROME_BOT) f->y_bot = CHROME_BOT;
    if (f->x_min < 0) f->x_min = 0;
    if (f->x_max > OE_DISP_W - 1) f->x_max = OE_DISP_W - 1;
}

// ---------------------------------------------------------------------------
// Band rasterizer (runs in IRAM while the previous band DMAs out over QSPI)
// ---------------------------------------------------------------------------
static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Writes all faces covering row y. Returns the span covered by cavity (inner) faces in
// [*span_l, *span_r]: those faces alone contain every color, so the census only scans them.
static void IRAM_ATTR raster_row(uint16_t *out, int x0, int w, int y, int *span_l, int *span_r) {
    const cube_frame_t *f = &s_frame;
    const float yc = (float)y + 0.5f;
    for (int i = 0; i < f->n_faces; i++) {
        const face_t *fc = &f->faces[i];
        if (yc < fc->ymin || yc >= fc->ymax) continue;
        // Convex quad span: intersect the scanline with all 4 edges
        float xl = 1e9f, xr = -1e9f;
        for (int e = 0; e < 4; e++) {
            int e2 = (e + 1) & 3;
            float ya = fc->sy[e], yb = fc->sy[e2];
            if ((yc < ya) == (yc < yb)) continue;
            float t  = (yc - ya) / (yb - ya);
            float xi = fc->sx[e] + t * (fc->sx[e2] - fc->sx[e]);
            if (xi < xl) xl = xi;
            if (xi > xr) xr = xi;
        }
        int xs = (int)ceilf(xl - 0.5f);
        int xe = (int)floorf(xr - 0.5f);
        if (xs < x0) xs = x0;
        if (xe > x0 + w - 1) xe = x0 + w - 1;
        if (xs > xe) continue;
        if (i < f->n_inner) {
            if (xs < *span_l) *span_l = xs;
            if (xe > *span_r) *span_r = xe;
        }

        // Affine attributes at the first pixel center, then pure fixed-point stepping
        float px = (float)xs + 0.5f - fc->sx[0];
        float py = yc - fc->sy[0];
        int32_t ar = (int32_t)((fc->a0[0] + fc->dadx[0] * px + fc->dady[0] * py) * 65536.0f);
        int32_t ag = (int32_t)((fc->a0[1] + fc->dadx[1] * px + fc->dady[1] * py) * 65536.0f);
        int32_t ab = (int32_t)((fc->a0[2] + fc->dadx[2] * px + fc->dady[2] * py) * 65536.0f);
        const int32_t dr = (int32_t)(fc->dadx[0] * 65536.0f);
        const int32_t dg = (int32_t)(fc->dadx[1] * 65536.0f);
        const int32_t db = (int32_t)(fc->dadx[2] * 65536.0f);
        uint16_t *p = out + (xs - x0);
        const int n = xe - xs + 1;
        // Affine => if both span endpoints are in range, every pixel between is too:
        // take the clamp-free fast path (the common case; edges may round 1 LSB outside).
        const int32_t er = ar + dr * (n - 1), eg = ag + dg * (n - 1), eb = ab + db * (n - 1);
        const bool in_range = ar >= 0 && er >= 0 && ag >= 0 && eg >= 0 && ab >= 0 && eb >= 0 &&
                              (ar >> 16) < 32 && (er >> 16) < 32 && (ag >> 16) < 64 &&
                              (eg >> 16) < 64 && (ab >> 16) < 32 && (eb >> 16) < 32;
        if (in_range) {
            for (int k = 0; k < n; k++) {
                uint32_t v = ((uint32_t)(ar >> 16) << 11) | ((uint32_t)(ag >> 16) << 5) | (uint32_t)(ab >> 16);
                *p++ = (uint16_t)((v >> 8) | (v << 8)); // Big-endian for CO5300
                ar += dr; ag += dg; ab += db;
            }
        } else {
            for (int k = 0; k < n; k++) {
                int r = clampi(ar >> 16, 0, 31);
                int g = clampi(ag >> 16, 0, 63);
                int b = clampi(ab >> 16, 0, 31);
                uint16_t v = (uint16_t)((r << 11) | (g << 5) | b);
                *p++ = (uint16_t)((v >> 8) | (v << 8));
                ar += dr; ag += dg; ab += db;
            }
        }
    }
}

static void IRAM_ATTR count_row(const uint16_t *row, int n) {
    uint32_t *bits = s_seen_bits;
    uint32_t added = 0;
    for (int i = 0; i < n; i++) {
        uint16_t v    = row[i];
        uint32_t mask = 1u << (v & 31u);
        uint32_t w    = bits[v >> 5];
        if (!(w & mask)) {
            bits[v >> 5] = w | mask;
            added++;
        }
    }
    s_seen_count += added;
}

typedef struct {
    const uint16_t *chrome_fb;
} cube_stream_ctx_t;

static void IRAM_ATTR cube_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const cube_stream_ctx_t *ctx = (const cube_stream_ctx_t *)vctx;
    const cube_frame_t *f = &s_frame;
    const bool counting = f->count && s_seen_bits && s_seen_count < 65536u;
    for (int r = 0; r < h; r++) {
        int y = y0 + r;
        uint16_t *out = dst + r * w;
        if (ctx->chrome_fb && (y < CHROME_TOP || y >= CHROME_BOT)) {
            // Chrome rows are pre-rendered (black + text) in the demo surface: straight copy
            memcpy(out, &ctx->chrome_fb[y * OE_DISP_W + x0], (size_t)w * sizeof(uint16_t));
            continue;
        }
        oe_simd_zero_bytes(out, (size_t)w * sizeof(uint16_t));
        if (y < f->y_top || y >= f->y_bot) continue;
        int sl = x0 + w, sr = x0 - 1;
        raster_row(out, x0, w, y, &sl, &sr);
        if (counting && sl <= sr) count_row(out + (sl - x0), sr - sl + 1);
    }
}

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------
static float cut_depth(float t, int *sweep_idx) {
    // Triangle wave 1 -> 0 -> 1 with short holds at both ends (eased)
    float period = 2.0f * SWEEP_S;
    float u = fmodf(t, period) / period;
    if (sweep_idx) *sweep_idx = (int)(t / SWEEP_S);
    float tri = (u < 0.5f) ? (u * 2.0f) : (2.0f - u * 2.0f); // 0 -> 1 -> 0
    float e = tri * tri * (3.0f - 2.0f * tri);                 // smoothstep ease
    return 1.0f - e;
}

static mat3_t orientation(float t) {
    // Base: align the white (1,1,1) diagonal with the viewer so all three cavity faces stay visible
    const float inv_sqrt2 = 0.70710678f;
    mat3_t base = rot_axis(inv_sqrt2, -inv_sqrt2, 0.0f, 0.95531662f); // acos(1/sqrt(3))
    mat3_t spin = rot_axis(0.0f, 0.0f, 1.0f, t * 0.55f);
    float wob_x = (s_mode == 0 ? 0.30f : 0.9f) * sinf(t * 0.43f) + s_drag_y;
    float wob_y = (s_mode == 0 ? 0.30f : 1.3f) * sinf(t * 0.31f + 1.1f) + s_drag_x;
    mat3_t wx = rot_axis(1.0f, 0.0f, 0.0f, wob_x);
    mat3_t wy = rot_axis(0.0f, 1.0f, 0.0f, wob_y);
    return mat_mul(wy, mat_mul(wx, mat_mul(spin, base)));
}

static void prepare_frame(void) {
    int sweep = 0;
    float d = (s_mode == 0) ? cut_depth(s_time, &sweep) : 1.0f;
    if (s_mode == 0 && sweep != s_sweep_idx) {
        // New sweep: restart the distinct-color census so the 65,536 climb replays each pass
        s_sweep_idx = sweep;
        if (s_seen_bits) memset(s_seen_bits, 0, 65536 / 8);
        s_seen_count = 0;
    }
    build_frame(d, orientation(s_time), s_mode == 0);
}

// ---------------------------------------------------------------------------
// Chrome
// ---------------------------------------------------------------------------
static void format_badge(char *badge, size_t n_badge) {
    if (s_mode == 0) {
        uint32_t n = s_seen_count > 65536u ? 65536u : s_seen_count;
        if (n < 1000u) snprintf(badge, n_badge, "%lu / 65,536 COLORS", (unsigned long)n);
        else snprintf(badge, n_badge, "%lu,%03lu / 65,536 COLORS",
                      (unsigned long)(n / 1000u), (unsigned long)(n % 1000u));
    } else {
        snprintf(badge, n_badge, "SOLID RGB565 CUBE  |  TAP: SWEEP");
    }
}

// Census-only refresh: clear + redraw just the subtitle strip (rows 42..61) instead of all
// 113 chrome rows (full chrome redraw cost ~2.5 ms of PSRAM traffic -> SLOW_FRAME spikes).
static void redraw_badge(oe_gfx_surface_t *s) {
    char badge[48];
    format_badge(badge, sizeof(badge));
    for (int y = 42; y < 62; y++) {
        memset(&s->px[y * OE_DISP_W + 60], 0, (OE_DISP_W - 120) * sizeof(uint16_t));
    }
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 44, badge, oe_rgb_hex(0x64748B));
    s_shown_count = s_seen_count;
}

static void draw_chrome(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    char badge[48];
    format_badge(badge, sizeof(badge));
    memset(&s->px[0], 0, CHROME_TOP * OE_DISP_W * sizeof(uint16_t));
    memset(&s->px[CHROME_BOT * OE_DISP_W], 0, (OE_DISP_H - CHROME_BOT) * OE_DISP_W * sizeof(uint16_t));
    demo_draw_chrome(s, &g_demo_rgb_cube, sys->demo_index, sys->demo_count, badge);
    s_shown_count  = s_seen_count;
    s_chrome_dirty = false;
    s_full_push    = true;
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
static void cube_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    // 8 KB seen-bitmap lives in the shared 32 KB Internal SRAM demo arena (zero PSRAM)
    s_seen_bits  = (uint32_t *)g_demo_sram_arena;
    memset(s_seen_bits, 0, 65536 / 8);
    s_seen_count = 0;
    s_sweep_idx  = -1;
    s_time       = 0.0f;
    s_drag_x     = 0.0f;
    s_drag_y     = 0.0f;
    s_full_push  = true;

    prepare_frame();
    s_frame.count = false; // Census only counts pixels actually streamed to the panel
    cube_stream_ctx_t ctx = { NULL };
    for (int y = 0; y < OE_DISP_H; y += 32) {
        int bh = (y + 32 <= OE_DISP_H) ? 32 : (OE_DISP_H - y);
        cube_fill_band(&s->px[y * OE_DISP_W], 0, y, OE_DISP_W, bh, &ctx);
    }
    draw_chrome(s, sys);
    oe_gfx_mark_full(s);
    s_first_frame = true;
}

static void cube_on_boot(void) {
    s_mode = (s_mode + 1) & 1;
    s_sweep_idx = -1;
    s_chrome_dirty = true;
}

static bool cube_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                      bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) { s_first_frame = false; return false; }

    if (touch_for_demo && tp) {
        if (tp->just_released && abs(tp->x - tp->start_x) < 14 && abs(tp->y - tp->start_y) < 14) {
            cube_on_boot();
        } else if (tp->pressed) {
            s_drag_x += (float)tp->dx * 0.010f;
            s_drag_y -= (float)tp->dy * 0.010f;
            if (s_drag_x > 0.9f) s_drag_x = 0.9f;
            if (s_drag_x < -0.9f) s_drag_x = -0.9f;
            if (s_drag_y > 0.9f) s_drag_y = 0.9f;
            if (s_drag_y < -0.9f) s_drag_y = -0.9f;
        }
    }
    // Drag offsets relax back so the cavity always returns to face the viewer
    if (!(tp && tp->pressed)) {
        s_drag_x *= 0.96f;
        s_drag_y *= 0.96f;
    }

    s_time += sys->dt_s;
    prepare_frame();

    // Refresh the census badge at <= 8 Hz (text redraw is cheap but not free)
    bool badge_changed = false;
    if (s_chrome_dirty) {
        draw_chrome(s, sys);
    } else if (s_mode == 0 && s_seen_count != s_shown_count && (sys->now_us - s_last_badge_us) > 125000) {
        redraw_badge(s);
        s_last_badge_us = sys->now_us;
        badge_changed   = true;
    }

    cube_stream_ctx_t ctx = { s->px };
    const cube_frame_t *f = &s_frame;
    // A capture tee (swipe-out / wake) needs every pixel of the frame, not just the cube box
    if (s_full_push || f->x_min > f->x_max || oe_co5300_stream_capture_armed()) {
        // Mode switch / first frame: re-stream the whole circle including chrome rows
        oe_co5300_push_circle_stream(cube_fill_band, &ctx);
        s_full_push = false;
        s_prev_x1 = -1;
    } else {
        // Steady state: stream only the cube's bounding box UNION last frame's box (erases the
        // previous silhouette). Skips static chrome rows (~105 KB PSRAM reads) and empty black.
        int x0 = f->x_min, x1 = f->x_max, y0 = f->y_top, y1 = f->y_bot - 1;
        if (s_prev_x1 >= s_prev_x0) {
            if (s_prev_x0 < x0) x0 = s_prev_x0;
            if (s_prev_x1 > x1) x1 = s_prev_x1;
            if (s_prev_y0 < y0) y0 = s_prev_y0;
            if (s_prev_y1 > y1) y1 = s_prev_y1;
        }
        oe_co5300_push_rect_stream(x0, y0, x1, y1, cube_fill_band, &ctx);
        if (badge_changed) oe_co5300_push_rect(s->px, 60, 42, OE_DISP_W - 61, 61);
    }
    s_prev_x0 = f->x_min; s_prev_x1 = f->x_max;
    s_prev_y0 = f->y_top; s_prev_y1 = f->y_bot - 1;
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_rgb_cube = {
    .id              = "rgb-cube",
    .title           = "RGB565 PALETTE CUBE",
    .family          = "oe_co5300 stream raster",
    .hint            = "TAP / BOOT: SWEEP / SOLID",
    .init            = NULL,
    .on_enter        = cube_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = cube_on_boot,
    .step_and_render = cube_step,
    .needs_imu       = false,
};
