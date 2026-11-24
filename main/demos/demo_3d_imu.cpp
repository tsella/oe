// Demo 12: Real-Time 3D Engine (QMI8658 6-Axis IMU Tilt + Gyro Spin + Bayer Shading)
// Software 3D pipeline: Icosahedron / Torus / Crystal / Cube with backface culling,
// Z-sort, Lambert directional lighting, 4x4 Bayer halftone triangle rasterizer, and
// glowing wireframe edges — strictly < 10 ms/frame on ESP32-S3!

#include "demo_registry.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static constexpr int D3_X0 = 93;
static constexpr int D3_Y0 = 88;
static constexpr int D3_W  = 280;
static constexpr int D3_H  = 280;
static constexpr int D3_CX = 233;
static constexpr int D3_CY = 228;

typedef struct { float x, y, z; } vec3_t;
typedef struct { uint8_t a, b, c; } tri_t;

static constexpr int MAX_VERTS = 72;
static constexpr int MAX_TRIS  = 128;

static vec3_t s_verts[MAX_VERTS];
static tri_t  s_tris[MAX_TRIS];
static int    s_nverts = 0;
static int    s_ntris  = 0;

static int   s_mesh_idx = 0; // 0=Icosahedron, 1=Torus, 2=Octahedron, 3=Cube
static float s_rot_x = 0.4f, s_rot_y = 0.6f, s_rot_z = 0.0f;
static float s_vel_x = 0.35f, s_vel_y = 0.75f;
static bool  s_dither_shade = true;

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
        // Regular Icosahedron (12 verts, 20 faces)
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
        // Low-poly Torus (8 major x 6 minor = 48 verts, 96 tris)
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
        // Elongated Octahedron Crystal (6 verts, 8 faces)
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
        // Cube (8 verts, 12 tris)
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

static void d3_init(void) {
    if (s_nverts == 0) build_mesh(s_mesh_idx);
}

static void d3_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    d3_init();
    demo_clear_circle_black(s);
    demo_draw_chrome(s, &g_demo_3d_imu, sys->demo_index, sys->demo_count, k_mesh_names[s_mesh_idx]);
    oe_gfx_mark_full(s);
}

static void d3_on_boot(void) {
    s_mesh_idx = (s_mesh_idx + 1) % 4;
    build_mesh(s_mesh_idx);
}

// Fast flat / 4x4 Bayer dithered scanline triangle rasterizer clipped to [D3_X0..D3_X0+D3_W-1]
static void fill_tri_bayer(uint16_t *fb, int x0, int y0, int x1, int y1, int x2, int y2,
                           uint16_t hi_be, uint16_t lo_be, int thr, bool dither) {
    // Sort vertices by Y ascending
    if (y0 > y1) { int tx = x0; x0 = x1; x1 = tx; int ty = y0; y0 = y1; y1 = ty; }
    if (y0 > y2) { int tx = x0; x0 = x2; x2 = tx; int ty = y0; y0 = y2; y2 = ty; }
    if (y1 > y2) { int tx = x1; x1 = x2; x2 = tx; int ty = y1; y1 = y2; y2 = ty; }
    if (y0 == y2) return;

    int min_y = (y0 < D3_Y0) ? D3_Y0 : y0;
    int max_y = (y2 >= D3_Y0 + D3_H) ? (D3_Y0 + D3_H - 1) : y2;

    for (int y = min_y; y <= max_y; y++) {
        int xa = x0 + ((x2 - x0) * (y - y0)) / (y2 - y0);
        int xb;
        if (y < y1) {
            xb = (y1 != y0) ? (x0 + ((x1 - x0) * (y - y0)) / (y1 - y0)) : x1;
        } else {
            xb = (y2 != y1) ? (x1 + ((x2 - x1) * (y - y1)) / (y2 - y1)) : x1;
        }
        if (xa > xb) { int tmp = xa; xa = xb; xb = tmp; }
        if (xa < D3_X0) xa = D3_X0;
        if (xb >= D3_X0 + D3_W) xb = D3_X0 + D3_W - 1;
        if (xa > xb) continue;

        uint16_t *row = &fb[y * OE_DISP_W];
        if (!dither) {
            demo_hline_be(fb, xa, xb, y, hi_be);
        } else {
            const uint8_t *brow = k_b4[y & 3];
            uint16_t pat[4] = {
                (thr > brow[0]) ? hi_be : lo_be,
                (thr > brow[1]) ? hi_be : lo_be,
                (thr > brow[2]) ? hi_be : lo_be,
                (thr > brow[3]) ? hi_be : lo_be,
            };
            for (int x = xa; x <= xb; x++) {
                row[x] = pat[x & 3];
            }
        }
    }
}

typedef struct {
    int   tri_idx;
    float z_avg;
    float ndotl;
} draw_face_t;

static bool d3_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                    bool touch_for_demo, const demo_sys_ctx_t *sys) {
    // 1. Update rotation from QMI8658 6-axis IMU + touch drag
    if (touch_for_demo && tp && tp->pressed) {
        s_vel_y = (float)tp->dx * 0.14f;
        s_vel_x = (float)tp->dy * 0.14f;
        s_rot_y += (float)tp->dx * 0.014f;
        s_rot_x += (float)tp->dy * 0.014f;
    } else {
        if (sys->imu.present) {
            // Gyro imparts spin impulse; accel tilt steers holographic viewing angle!
            s_vel_x += sys->imu.gx * 0.18f;
            s_vel_y += sys->imu.gy * 0.18f;
            s_rot_z += sys->imu.gz * sys->dt_s * 0.65f;
            // Gentle spring toward tilt pitch/roll + residual spin
            s_rot_x += (sys->imu.tilt_y * 1.15f - s_rot_x) * 0.06f + s_vel_x * sys->dt_s;
            s_rot_y += (sys->imu.tilt_x * 1.15f - s_rot_y) * 0.06f + s_vel_y * sys->dt_s;
            if (sys->imu.shake > 0.90f) {
                s_dither_shade = !s_dither_shade;
            }
        } else {
            s_rot_x += s_vel_x * sys->dt_s;
            s_rot_y += s_vel_y * sys->dt_s;
        }
        s_vel_x *= 0.965f;
        s_vel_y *= 0.965f;
        if (fabsf(s_vel_y) < 0.42f) s_vel_y = (s_vel_y >= 0.0f) ? 0.42f : -0.42f;
    }

    // 2. Clear ONLY the 280x280 active 3D viewport (zero full-frame clear!)
    uint16_t *fb = s->px;
    for (int y = D3_Y0; y < D3_Y0 + D3_H; y++) {
        memset(&fb[y * OE_DISP_W + D3_X0], 0, (size_t)D3_W * sizeof(uint16_t));
    }

    // 3. Transform vertices
    float cx = cosf(s_rot_x), sx = sinf(s_rot_x);
    float cy = cosf(s_rot_y), sy = sinf(s_rot_y);
    float cz = cosf(s_rot_z), sz = sinf(s_rot_z);

    vec3_t tv[MAX_VERTS];
    int px[MAX_VERTS], py[MAX_VERTS];
    const float cam_z = 3.25f;
    const float fov   = 255.0f;

    for (int i = 0; i < s_nverts; i++) {
        float x = s_verts[i].x, y = s_verts[i].y, z = s_verts[i].z;
        // Rotate Y
        float x1 =  x * cy + z * sy;
        float z1 = -x * sy + z * cy;
        // Rotate X
        float y2 =  y * cx - z1 * sx;
        float z2 =  y * sx + z1 * cx;
        // Rotate Z
        float x3 =  x1 * cz - y2 * sz;
        float y3 =  x1 * sz + y2 * cz;

        tv[i] = { x3, y3, z2 };
        float invz = fov / (cam_z - z2);
        px[i] = D3_CX + (int)roundf(x3 * invz);
        py[i] = D3_CY - (int)roundf(y3 * invz);
    }

    // 4. Backface cull + Lambert lighting + Z-sort
    draw_face_t faces[MAX_TRIS];
    int nfaces = 0;
    // Directional light shifts slightly with IMU tilt for dynamic metallic sheen!
    float lx = 0.45f + (sys->imu.present ? sys->imu.tilt_x * 0.4f : 0.0f);
    float ly = 0.65f - (sys->imu.present ? sys->imu.tilt_y * 0.4f : 0.0f);
    float lz = 0.62f;
    float lnorm = 1.0f / sqrtf(lx * lx + ly * ly + lz * lz);
    lx *= lnorm; ly *= lnorm; lz *= lnorm;

    for (int i = 0; i < s_ntris; i++) {
        int a = s_tris[i].a, b = s_tris[i].b, c = s_tris[i].c;
        // 2D screen-space signed area check (fast backface culling)
        int cross2d = (px[b] - px[a]) * (py[c] - py[a]) - (py[b] - py[a]) * (px[c] - px[a]);
        if (cross2d >= 0) continue;

        vec3_t e1 = { tv[b].x - tv[a].x, tv[b].y - tv[a].y, tv[b].z - tv[a].z };
        vec3_t e2 = { tv[c].x - tv[a].x, tv[c].y - tv[a].y, tv[c].z - tv[a].z };
        float nx = e1.y * e2.z - e1.z * e2.y;
        float ny = e1.z * e2.x - e1.x * e2.z;
        float nz = e1.x * e2.y - e1.y * e2.x;
        float nlen = sqrtf(nx * nx + ny * ny + nz * nz);
        if (nlen < 1e-5f) continue;
        float ndotl = (nx * lx + ny * ly + nz * lz) / nlen;
        if (ndotl < 0.08f) ndotl = 0.08f;
        if (ndotl > 1.0f)  ndotl = 1.0f;

        faces[nfaces++] = { i, (tv[a].z + tv[b].z + tv[c].z) * 0.3333f, ndotl };
    }

    // Insertion sort back-to-front (painter's algorithm, fast for <= 96 faces)
    for (int i = 1; i < nfaces; i++) {
        draw_face_t key = faces[i];
        int j = i - 1;
        while (j >= 0 && faces[j].z_avg > key.z_avg) {
            faces[j + 1] = faces[j];
            j--;
        }
        faces[j + 1] = key;
    }

    // 5. Rasterize faces (4x4 Bayer halftone shading + glowing wireframe rim)
    uint16_t edge_be = oe_rgb565_be(125, 211, 252);
    for (int i = 0; i < nfaces; i++) {
        const tri_t &t = s_tris[faces[i].tri_idx];
        float lum = faces[i].ndotl;
        uint8_t r = (uint8_t)(24.0f  + lum * 40.0f);
        uint8_t g = (uint8_t)(135.0f + lum * 115.0f);
        uint8_t b = (uint8_t)(185.0f + lum * 70.0f);
        uint16_t hi = oe_rgb565_be(r, g, b);
        uint16_t lo = oe_rgb565_be((uint8_t)(r >> 2), (uint8_t)(g >> 2), (uint8_t)(b >> 2));
        int thr = (int)(lum * 16.0f);
        fill_tri_bayer(fb, px[t.a], py[t.a], px[t.b], py[t.b], px[t.c], py[t.c],
                       hi, lo, thr, s_dither_shade);
        demo_line_be(fb, px[t.a], py[t.a], px[t.b], py[t.b], edge_be, false);
        demo_line_be(fb, px[t.b], py[t.b], px[t.c], py[t.c], edge_be, false);
        demo_line_be(fb, px[t.c], py[t.c], px[t.a], py[t.a], edge_be, false);
    }

    // 6. Compact live QMI8658 bubble-level reticle at bottom of 3D viewport
    if (sys->imu.present) {
        int gx = D3_CX + (int)(sys->imu.tilt_x * 26.0f);
        int gy = D3_Y0 + D3_H - 18 + (int)(sys->imu.tilt_y * 10.0f);
        demo_hline_be(fb, D3_CX - 30, D3_CX + 30, D3_Y0 + D3_H - 18, oe_rgb565_be(51, 65, 85));
        demo_disc_be(fb, gx, gy, 4, oe_rgb565_be(56, 189, 248));
    }

    oe_gfx_mark_dirty(s, D3_X0, D3_Y0, D3_X0 + D3_W - 1, D3_Y0 + D3_H - 1);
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
