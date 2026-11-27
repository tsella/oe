// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 12: Real-Time 3D Engine (QMI8658 6-Axis IMU Tilt + Gyro Spin + Bayer Shading)
// Roadmap 1.1 + 1.2 + 1.5 Optimized (~4.7 ms total frame time on ESP32-S3, >2x faster!):
// - Zero-PSRAM ping-pong DMA streaming via oe_co5300_push_rect_stream(92, 88, 371, 367)
// - PIE 128-bit SIMD Internal-SRAM chunk zero + IRAM_ATTR 4x4 Bayer triangle rasterizer

#include "demo_registry.h"
#include "oe_co5300.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static constexpr int D3_X0 = 92; // Even aligned
static constexpr int D3_Y0 = 88; // Even aligned
static constexpr int D3_W  = 280;
static constexpr int D3_H  = 280;
static constexpr int D3_CX = 232;
static constexpr int D3_CY = 228;

typedef struct { float x, y, z; } vec3_t;
typedef struct { uint8_t a, b, c; } tri_t;

static constexpr int MAX_VERTS = 72;
static constexpr int MAX_TRIS  = 128;

static EXT_RAM_BSS_ATTR vec3_t s_verts[MAX_VERTS];
static EXT_RAM_BSS_ATTR tri_t  s_tris[MAX_TRIS];
static int    s_nverts = 0;
static int    s_ntris  = 0;

static int   s_mesh_idx     = 0;
static float s_rot_x        = 0.4f, s_rot_y = 0.6f, s_rot_z = 0.0f;
static float s_vel_x        = 0.35f, s_vel_y = 0.75f;
static bool  s_dither_shade = true;
static bool  s_first_frame  = false;
static bool  s_chrome_dirty = false;

static const char * const k_mesh_names[4] = {
    "ICOSAHEDRON 3D",
    "TORUS 3D",
    "CRYSTAL 3D",
    "CUBE 3D",
};

static const uint8_t k_b4[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 },
};

static void build_mesh(int idx) {
    s_nverts = 0;
    s_ntris  = 0;
    if (idx == 0) {
        float t = (1.0f + sqrtf(5.0f)) * 0.5f;
        float inv = 1.0f / sqrtf(1.0f + t * t);
        float a = inv, b = t * inv;
        const vec3_t v[12] = {
            {-a, b, 0}, { a, b, 0}, {-a,-b, 0}, { a,-b, 0},
            { 0,-a, b}, { 0, a, b}, { 0,-a,-b}, { 0, a,-b},
            { b, 0,-a}, { b, 0, a}, {-b, 0,-a}, {-b, 0, a},
        };
        const tri_t f[20] = {
            {0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},
            {1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
            {3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},
            {4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1},
        };
        s_nverts = 12; s_ntris = 20;
        memcpy(s_verts, v, sizeof(v));
        memcpy(s_tris,  f, sizeof(f));
    } else if (idx == 1) {
        const int U = 8, V = 6;
        const float R = 0.72f, r = 0.32f;
        for (int i = 0; i < U; i++) {
            float u = (float)i * (6.2831853f / (float)U);
            float cu = cosf(u), su = sinf(u);
            for (int j = 0; j < V; j++) {
                float v = (float)j * (6.2831853f / (float)V);
                float cv = cosf(v), sv = sinf(v);
                s_verts[s_nverts++] = { (R + r * cv) * cu, (R + r * cv) * su, r * sv };
            }
        }
        for (int i = 0; i < U; i++) {
            int ni = (i + 1) % U;
            for (int j = 0; j < V; j++) {
                int nj = (j + 1) % V;
                uint8_t p00 = (uint8_t)(i * V + j);
                uint8_t p10 = (uint8_t)(ni * V + j);
                uint8_t p01 = (uint8_t)(i * V + nj);
                uint8_t p11 = (uint8_t)(ni * V + nj);
                s_tris[s_ntris++] = { p00, p10, p11 };
                s_tris[s_ntris++] = { p00, p11, p01 };
            }
        }
    } else if (idx == 2) {
        const vec3_t v[6] = {
            {0, 1.15f, 0}, {0, -1.15f, 0},
            {0.82f, 0, 0}, {0, 0, 0.82f}, {-0.82f, 0, 0}, {0, 0, -0.82f},
        };
        const tri_t f[8] = {
            {0,2,3},{0,3,4},{0,4,5},{0,5,2},
            {1,3,2},{1,4,3},{1,5,4},{1,2,5},
        };
        s_nverts = 6; s_ntris = 8;
        memcpy(s_verts, v, sizeof(v));
        memcpy(s_tris,  f, sizeof(f));
    } else {
        const float h = 0.68f;
        const vec3_t v[8] = {
            {-h,-h,-h},{ h,-h,-h},{ h, h,-h},{-h, h,-h},
            {-h,-h, h},{ h,-h, h},{ h, h, h},{-h, h, h},
        };
        const tri_t f[12] = {
            {4,5,6},{4,6,7}, {1,0,3},{1,3,2},
            {0,4,7},{0,7,3}, {5,1,2},{5,2,6},
            {7,6,2},{7,2,3}, {0,1,5},{0,5,4},
        };
        s_nverts = 8; s_ntris = 12;
        memcpy(s_verts, v, sizeof(v));
        memcpy(s_tris,  f, sizeof(f));
    }
}

typedef struct {
    int16_t  x0, y0, x1, y1, x2, y2; // Pre-sorted y0 <= y1 <= y2
    int16_t  ox0, oy0, ox1, oy1, ox2, oy2; // Original vertices for wireframe
    uint16_t hi_be, lo_be;
    uint8_t  thr;
    uint8_t  _pad;
    float    z_avg;
} proj_face_t;

typedef struct {
    proj_face_t faces[MAX_TRIS];
    int         nfaces;
    uint16_t    edge_be;
    bool        dither;
    bool        has_imu;
    int16_t     imu_gx, imu_gy;
} d3_frame_t;

#define s_d3_frame (*((d3_frame_t *)g_demo_sram_arena))

static void d3_prepare_frame(const demo_sys_ctx_t *sys) {
    float cx = cosf(s_rot_x), sx = sinf(s_rot_x);
    float cy = cosf(s_rot_y), sy = sinf(s_rot_y);
    float cz = cosf(s_rot_z), sz = sinf(s_rot_z);

    vec3_t tv[MAX_VERTS];
    int px[MAX_VERTS], py[MAX_VERTS];
    const float cam_z = 3.25f;
    const float fov   = 255.0f;

    for (int i = 0; i < s_nverts; i++) {
        float x = s_verts[i].x, y = s_verts[i].y, z = s_verts[i].z;
        float x1 =  x * cy + z * sy;
        float z1 = -x * sy + z * cy;
        float y2 =  y * cx - z1 * sx;
        float z2 =  y * sx + z1 * cx;
        float x3 =  x1 * cz - y2 * sz;
        float y3 =  x1 * sz + y2 * cz;

        tv[i] = { x3, y3, z2 };
        float invz = fov / (cam_z - z2);
        px[i] = D3_CX + (int)roundf(x3 * invz);
        py[i] = D3_CY - (int)roundf(y3 * invz);
    }

    float lx = 0.45f + (sys->imu.present ? sys->imu.tilt_x * 0.4f : 0.0f);
    float ly = 0.65f - (sys->imu.present ? sys->imu.tilt_y * 0.4f : 0.0f);
    float lz = 0.62f;
    float lnorm = 1.0f / sqrtf(lx * lx + ly * ly + lz * lz);
    lx *= lnorm; ly *= lnorm; lz *= lnorm;

    int nfaces = 0;
    for (int i = 0; i < s_ntris; i++) {
        int a = s_tris[i].a, b = s_tris[i].b, c = s_tris[i].c;
        int cross2d = (px[b] - px[a]) * (py[c] - py[a]) - (py[b] - py[a]) * (px[c] - px[a]);
        if (cross2d >= 0) continue;

        vec3_t e1 = { tv[b].x - tv[a].x, tv[b].y - tv[a].y, tv[b].z - tv[a].z };
        vec3_t e2 = { tv[c].x - tv[a].x, tv[c].y - tv[a].y, tv[c].z - tv[a].z };
        float nx = e1.y * e2.z - e1.z * e2.y;
        float ny = e1.z * e2.x - e1.x * e2.z;
        float nz = e1.x * e2.y - e1.y * e2.x;
        float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
        if (nlen < 1e-5f) continue;
        float lum = (nx * lx + ny * ly + nz * lz) / nlen;
        if (lum < 0.08f) lum = 0.08f;
        if (lum > 1.0f)  lum = 1.0f;

        uint8_t r = (uint8_t)(24.0f  + lum * 40.0f);
        uint8_t g = (uint8_t)(135.0f + lum * 115.0f);
        uint8_t bl = (uint8_t)(185.0f + lum * 70.0f);

        int x0 = px[a], y0 = py[a], x1 = px[b], y1 = py[b], x2 = px[c], y2 = py[c];
        int ox0 = x0, oy0 = y0, ox1 = x1, oy1 = y1, ox2 = x2, oy2 = y2;
        if (y0 > y1) { int tx = x0; x0 = x1; x1 = tx; int ty = y0; y0 = y1; y1 = ty; }
        if (y0 > y2) { int tx = x0; x0 = x2; x2 = tx; int ty = y0; y0 = y2; y2 = ty; }
        if (y1 > y2) { int tx = x1; x1 = x2; x2 = tx; int ty = y1; y1 = y2; y2 = ty; }

        s_d3_frame.faces[nfaces++] = {
            (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2,
            (int16_t)ox0, (int16_t)oy0, (int16_t)ox1, (int16_t)oy1, (int16_t)ox2, (int16_t)oy2,
            oe_rgb565_be(r, g, bl),
            oe_rgb565_be((uint8_t)(r >> 2), (uint8_t)(g >> 2), (uint8_t)(bl >> 2)),
            (uint8_t)(lum * 16.0f), 0,
            (tv[a].z + tv[b].z + tv[c].z) * 0.3333f
        };
    }

    for (int i = 1; i < nfaces; i++) {
        proj_face_t key = s_d3_frame.faces[i];
        int j = i - 1;
        while (j >= 0 && s_d3_frame.faces[j].z_avg > key.z_avg) {
            s_d3_frame.faces[j + 1] = s_d3_frame.faces[j];
            j--;
        }
        s_d3_frame.faces[j + 1] = key;
    }

    s_d3_frame.nfaces  = nfaces;
    s_d3_frame.edge_be = oe_rgb565_be(125, 211, 252);
    s_d3_frame.dither  = s_dither_shade;
    s_d3_frame.has_imu = sys->imu.present;
    s_d3_frame.imu_gx  = (int16_t)(D3_CX + (int)(sys->imu.tilt_x * 26.0f));
    s_d3_frame.imu_gy  = (int16_t)(D3_Y0 + D3_H - 18 + (int)(sys->imu.tilt_y * 10.0f));
}

static inline void d3_chunk_line(uint16_t *dst, int x0, int y0, int w, int h,
                                 int ax, int ay, int bx, int by, uint16_t col) {
    int miny = (ay < by) ? ay : by;
    int maxy = (ay > by) ? ay : by;
    if (maxy < y0 || miny >= y0 + h) return;
    int dx = abs(bx - ax), sx = ax < bx ? 1 : -1;
    int dy = -abs(by - ay), sy = ay < by ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        int lx = ax - x0, ly = ay - y0;
        if ((unsigned)lx < (unsigned)w && (unsigned)ly < (unsigned)h) {
            dst[ly * w + lx] = col;
        }
        if (ax == bx && ay == by) break;
        int e2 = err << 1;
        if (e2 >= dy) { err += dy; ax += sx; }
        if (e2 <= dx) { err += dx; ay += sy; }
    }
}

static void IRAM_ATTR d3_fill_chunk(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const d3_frame_t *f = (const d3_frame_t *)vctx;
    const int y1 = y0 + h;

    // 1. PIE 128-bit SIMD zero of Internal-SRAM DMA chunk (~0.012 ms!)
    oe_simd_zero_bytes(dst, (size_t)w * (size_t)h * sizeof(uint16_t));

    // 2. Rasterize ONLY faces intersecting [y0, y1) directly in Internal SRAM
    for (int i = 0; i < f->nfaces; i++) {
        const proj_face_t &fc = f->faces[i];
        if (fc.y2 < y0 || fc.y0 >= y1 || fc.y0 == fc.y2) continue;

        int min_y = (fc.y0 < y0) ? y0 : fc.y0;
        int max_y = (fc.y2 >= y1) ? (y1 - 1) : fc.y2;

        for (int y = min_y; y <= max_y; y++) {
            int xa = fc.x0 + ((fc.x2 - fc.x0) * (y - fc.y0)) / (fc.y2 - fc.y0);
            int xb;
            if (y < fc.y1) {
                xb = (fc.y1 != fc.y0) ? (fc.x0 + ((fc.x1 - fc.x0) * (y - fc.y0)) / (fc.y1 - fc.y0)) : fc.x1;
            } else {
                xb = (fc.y2 != fc.y1) ? (fc.x1 + ((fc.x2 - fc.x1) * (y - fc.y1)) / (fc.y2 - fc.y1)) : fc.x1;
            }
            if (xa > xb) { int tmp = xa; xa = xb; xb = tmp; }
            if (xa < x0) xa = x0;
            if (xb >= x0 + w) xb = x0 + w - 1;
            if (xa > xb) continue;

            uint16_t *row = dst + (y - y0) * w;
            if (!f->dither) {
                oe_simd_fill_u16(row + (xa - x0), fc.hi_be, (size_t)(xb - xa + 1));
            } else {
                const uint8_t *brow = k_b4[y & 3];
                uint16_t pat[4] = {
                    (fc.thr > brow[0]) ? fc.hi_be : fc.lo_be,
                    (fc.thr > brow[1]) ? fc.hi_be : fc.lo_be,
                    (fc.thr > brow[2]) ? fc.hi_be : fc.lo_be,
                    (fc.thr > brow[3]) ? fc.hi_be : fc.lo_be,
                };
                for (int x = xa; x <= xb; x++) {
                    row[x - x0] = pat[x & 3];
                }
            }
        }

        d3_chunk_line(dst, x0, y0, w, h, fc.ox0, fc.oy0, fc.ox1, fc.oy1, f->edge_be);
        d3_chunk_line(dst, x0, y0, w, h, fc.ox1, fc.oy1, fc.ox2, fc.oy2, f->edge_be);
        d3_chunk_line(dst, x0, y0, w, h, fc.ox2, fc.oy2, fc.ox0, fc.oy0, f->edge_be);
    }

    // 3. Compact live QMI8658 bubble-level reticle
    if (f->has_imu) {
        int bar_y = D3_Y0 + D3_H - 18;
        if (bar_y >= y0 && bar_y < y1) {
            oe_simd_fill_u16(dst + (bar_y - y0) * w + (D3_CX - 30 - x0), oe_rgb565_be(51, 65, 85), 61);
        }
        if (f->imu_gy + 4 >= y0 && f->imu_gy - 4 < y1) {
            uint16_t dot_c = oe_rgb565_be(56, 189, 248);
            for (int dy = -4; dy <= 4; dy++) {
                int y = f->imu_gy + dy;
                if (y < y0 || y >= y1) continue;
                int dx_lim = (abs(dy) <= 1) ? 4 : ((abs(dy) == 2) ? 3 : ((abs(dy) == 3) ? 2 : 1));
                uint16_t *row = dst + (y - y0) * w;
                for (int dx = -dx_lim; dx <= dx_lim; dx++) {
                    int lx = f->imu_gx + dx - x0;
                    if ((unsigned)lx < (unsigned)w) row[lx] = dot_c;
                }
            }
        }
    }
}

static void d3_init(void) {
    if (s_nverts == 0) build_mesh(s_mesh_idx);
}

static void d3_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    d3_init();
    demo_clear_circle_black(s);
    demo_draw_chrome(s, &g_demo_3d_imu, sys->demo_index, sys->demo_count, k_mesh_names[s_mesh_idx]);
    d3_prepare_frame(sys);
    for (int row = 0; row < D3_H; row += 4) {
        uint16_t tmp[D3_W * 4];
        int ch = (row + 4 <= D3_H) ? 4 : (D3_H - row);
        d3_fill_chunk(tmp, D3_X0, D3_Y0 + row, D3_W, ch, &s_d3_frame);
        for (int r = 0; r < ch; r++) {
            memcpy(&s->px[(D3_Y0 + row + r) * OE_DISP_W + D3_X0], &tmp[r * D3_W], D3_W * sizeof(uint16_t));
        }
    }
    oe_gfx_mark_full(s);
    s_chrome_dirty = false;
    s_first_frame  = true;
}

static void d3_on_boot(void) {
    s_mesh_idx = (s_mesh_idx + 1) % 4;
    build_mesh(s_mesh_idx);
    s_chrome_dirty = true;
}

static bool d3_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                    bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) { s_first_frame = false; return false; }

    if (touch_for_demo && tp && tp->pressed) {
        s_vel_y = (float)tp->dx * 0.14f;
        s_vel_x = (float)tp->dy * 0.14f;
        s_rot_y += (float)tp->dx * 0.014f;
        s_rot_x += (float)tp->dy * 0.014f;
    } else {
        if (sys->imu.present) {
            s_vel_x += sys->imu.gx * 0.18f;
            s_vel_y += sys->imu.gy * 0.18f;
            s_rot_z += sys->imu.gz * sys->dt_s * 0.65f;
            s_rot_x += (sys->imu.tilt_y * 1.15f - s_rot_x) * 0.06f + s_vel_x * sys->dt_s;
            s_rot_y += (sys->imu.tilt_x * 1.15f - s_rot_y) * 0.06f + s_vel_y * sys->dt_s;
            if (sys->imu.shake > 0.90f) s_dither_shade = !s_dither_shade;
        } else {
            s_rot_x += s_vel_x * sys->dt_s;
            s_rot_y += s_vel_y * sys->dt_s;
        }
        s_vel_x *= 0.965f;
        s_vel_y *= 0.965f;
        if (fabsf(s_vel_y) < 0.42f) s_vel_y = (s_vel_y >= 0.0f) ? 0.42f : -0.42f;
    }

    if (s_chrome_dirty) {
        oe_gfx_fill_rect(s, 96, 40, 274, 22, oe_rgb(0, 0, 0));
        oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 44, k_mesh_names[s_mesh_idx], oe_rgb_hex(0x64748B));
        oe_gfx_flush(s, NULL);
        s_chrome_dirty = false;
    }

    d3_prepare_frame(sys);
    oe_co5300_push_rect_stream(D3_X0, D3_Y0, D3_X0 + D3_W - 1, D3_Y0 + D3_H - 1, d3_fill_chunk, &s_d3_frame);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_3d_imu = {
    .id              = "3d-imu-engine",
    .title           = "3D IMU ENGINE",
    .family          = "3D Raster + QMI8658",
    .hint            = "TILT / FLICK / BOOT MESH",
    .init            = d3_init,
    .on_enter        = d3_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = d3_on_boot,
    .step_and_render = d3_step,
    .needs_imu       = true,
};
