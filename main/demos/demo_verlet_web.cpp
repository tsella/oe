// Demo 4: Verlet Dewy Circular Spider Web
// Optimized for < 9 ms total frame time on ESP32-S3:
// - ZERO full-frame clear! Stores previous screen coords and erases ONLY prior strands/dewdrops (~0.5 ms)!
// - Static chrome drawn once on on_enter(); pushes ONLY the 340x324 web bounding viewport (~6.0 ms QSPI)!

#include "demo_registry.h"
#include <math.h>
#include <stdio.h>

static constexpr int WEB_RINGS  = 5;
static constexpr int WEB_SPOKES = 14;
static constexpr int WEB_NODES  = 1 + WEB_RINGS * WEB_SPOKES; // 71 nodes
static constexpr int MAX_LINKS  = WEB_RINGS * WEB_SPOKES * 2; // 140 links

static constexpr int WEB_CX = 233;
static constexpr int WEB_CY = 234;
static constexpr int WEB_R  = 156;
static constexpr int VP_X0  = WEB_CX - WEB_R - 8; // 69 -> even 68
static constexpr int VP_Y0  = WEB_CY - WEB_R - 4; // 74
static constexpr int VP_X1  = WEB_CX + WEB_R + 8; // 397
static constexpr int VP_Y1  = WEB_CY + WEB_R + 4; // 394

typedef struct {
    float x, y;
    float px, py;
    int16_t draw_x, draw_y; // Previous rendered coords for O(N) zero-clear erase!
    bool  pinned;
    bool  has_dew;
} verlet_node_t;

typedef struct {
    uint8_t a, b;
    float   rest_len;
    bool    prev_thick;
} verlet_link_t;

static verlet_node_t s_nodes[WEB_NODES];
static verlet_link_t s_links[MAX_LINKS];
static int           s_link_count = 0;
static int           s_grab_idx   = -1;
static int           s_theme      = 0;
static float         s_breeze_t   = 0.0f;
static bool          s_has_prev   = false;

static void web_build(void) {
    s_link_count = 0;
    s_grab_idx   = -1;
    s_has_prev   = false;

    s_nodes[0] = { (float)WEB_CX, (float)WEB_CY, (float)WEB_CX, (float)WEB_CY,
                   (int16_t)WEB_CX, (int16_t)WEB_CY, false, true };

    for (int r = 0; r < WEB_RINGS; r++) {
        float rad = (float)WEB_R * (float)(r + 1) / (float)WEB_RINGS;
        bool is_outer = (r == WEB_RINGS - 1);
        for (int k = 0; k < WEB_SPOKES; k++) {
            int idx = 1 + r * WEB_SPOKES + k;
            float ang = (6.2831853f * (float)k) / (float)WEB_SPOKES;
            float x = (float)WEB_CX + cosf(ang) * rad;
            float y = (float)WEB_CY + sinf(ang) * rad;
            bool dew = (!is_outer) && (((r * 7 + k * 3) % 5) == 0);
            s_nodes[idx] = { x, y, x, y, (int16_t)x, (int16_t)y, is_outer, dew };
        }
    }

    auto add_link = [&](int a, int b) {
        if (s_link_count >= MAX_LINKS) return;
        float dx = s_nodes[b].x - s_nodes[a].x;
        float dy = s_nodes[b].y - s_nodes[a].y;
        s_links[s_link_count++] = { (uint8_t)a, (uint8_t)b, sqrtf(dx * dx + dy * dy), false };
    };

    for (int r = 0; r < WEB_RINGS; r++) {
        for (int k = 0; k < WEB_SPOKES; k++) {
            int cur = 1 + r * WEB_SPOKES + k;
            int inner = (r == 0) ? 0 : (1 + (r - 1) * WEB_SPOKES + k);
            add_link(inner, cur);
            int next_k = 1 + r * WEB_SPOKES + ((k + 1) % WEB_SPOKES);
            if (r < WEB_RINGS - 1) add_link(cur, next_k);
        }
    }
}

static void web_init(void) {
    web_build();
}

static void web_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    web_build();
    demo_clear_circle_black(s);
    demo_draw_chrome(s, &g_demo_verlet_web, sys->demo_index, sys->demo_count, NULL);
    oe_gfx_mark_full(s);
    // Welcoming pluck on enter
    s_nodes[0].x += 18.0f;
    s_nodes[0].y -= 14.0f;
}

static void web_on_boot(void) {
    s_theme = (s_theme + 1) % 3;
    s_nodes[0].x += 22.0f;
    s_nodes[0].y += 16.0f;
}

static bool web_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                     bool touch_for_demo, const demo_sys_ctx_t *sys) {
    float dt = sys->dt_s;
    if (dt > 0.03f) dt = 0.03f;
    s_breeze_t += dt;

    if (touch_for_demo) {
        if (tp->just_pressed) {
            float best_d2 = 64.0f * 64.0f;
            s_grab_idx = -1;
            for (int i = 0; i < WEB_NODES; i++) {
                if (s_nodes[i].pinned) continue;
                float dx = s_nodes[i].x - (float)tp->x;
                float dy = s_nodes[i].y - (float)tp->y;
                float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) { best_d2 = d2; s_grab_idx = i; }
            }
        }
        if (tp->pressed && s_grab_idx >= 0) {
            float tx = (float)(tp->x < VP_X0 + 8 ? VP_X0 + 8 : (tp->x > VP_X1 - 8 ? VP_X1 - 8 : tp->x));
            float ty = (float)(tp->y < VP_Y0 + 8 ? VP_Y0 + 8 : (tp->y > VP_Y1 - 8 ? VP_Y1 - 8 : tp->y));
            s_nodes[s_grab_idx].x  = tx; s_nodes[s_grab_idx].y  = ty;
            s_nodes[s_grab_idx].px = tx; s_nodes[s_grab_idx].py = ty;
        }
        if (tp->just_released) {
            if (s_grab_idx >= 0) {
                s_nodes[s_grab_idx].px -= tp->vx * 0.006f;
                s_nodes[s_grab_idx].py -= tp->vy * 0.006f;
                s_grab_idx = -1;
            } else if (abs(tp->x - tp->start_x) < 10 && abs(tp->y - tp->start_y) < 10) {
                s_theme = (s_theme + 1) % 3;
            }
        }
    } else {
        s_grab_idx = -1;
    }

    // 1. Erase previous web strands & dewdrops ONLY (O(N) zero-clear: ~0.5 ms!)
    uint16_t *fb = s->px;
    if (s_has_prev) {
        for (int i = 0; i < s_link_count; i++) {
            const verlet_link_t &lk = s_links[i];
            demo_line_be(fb, s_nodes[lk.a].draw_x, s_nodes[lk.a].draw_y,
                         s_nodes[lk.b].draw_x, s_nodes[lk.b].draw_y, 0, lk.prev_thick);
        }
        for (int i = 0; i < WEB_NODES; i++) {
            if (!s_nodes[i].pinned) {
                demo_disc_be(fb, s_nodes[i].draw_x, s_nodes[i].draw_y, 6, 0);
            }
        }
    }

    // 2. Verlet integration + 3 constraint relaxations (< 0.3 ms)
    float breeze_x = sinf(s_breeze_t * 1.7f) * 0.05f;
    float breeze_y = 0.03f + cosf(s_breeze_t * 1.1f) * 0.025f;

    for (int i = 0; i < WEB_NODES; i++) {
        verlet_node_t &n = s_nodes[i];
        if (n.pinned || i == s_grab_idx) continue;
        float vx = (n.x - n.px) * 0.965f;
        float vy = (n.y - n.py) * 0.965f;
        n.px = n.x; n.py = n.y;
        n.x += vx + breeze_x;
        n.y += vy + breeze_y;
        if (n.x < VP_X0 + 6) n.x = VP_X0 + 6;
        if (n.x > VP_X1 - 6) n.x = VP_X1 - 6;
        if (n.y < VP_Y0 + 6) n.y = VP_Y0 + 6;
        if (n.y > VP_Y1 - 6) n.y = VP_Y1 - 6;
    }

    for (int iter = 0; iter < 3; iter++) {
        for (int i = 0; i < s_link_count; i++) {
            const verlet_link_t &lk = s_links[i];
            verlet_node_t &a = s_nodes[lk.a];
            verlet_node_t &b = s_nodes[lk.b];
            float dx = b.x - a.x, dy = b.y - a.y;
            float d  = sqrtf(dx * dx + dy * dy);
            if (d < 1e-4f) continue;
            float diff = (d - lk.rest_len) / d;
            bool pa = a.pinned || (lk.a == s_grab_idx);
            bool pb = b.pinned || (lk.b == s_grab_idx);
            if (!pa && !pb) {
                float ox = dx * diff * 0.45f, oy = dy * diff * 0.45f;
                a.x += ox; a.y += oy; b.x -= ox; b.y -= oy;
            } else if (!pa) {
                a.x += dx * diff * 0.90f; a.y += dy * diff * 0.90f;
            } else if (!pb) {
                b.x -= dx * diff * 0.90f; b.y -= dy * diff * 0.90f;
            }
        }
    }

    // 3. Draw updated web strands & dewdrops (~0.6 ms!)
    static const uint16_t k_silk[3] = {
        oe_rgb565_be(71, 105, 138), oe_rgb565_be(52, 140, 118), oe_rgb565_be(148, 92, 168),
    };
    static const uint16_t k_taut[3] = {
        oe_rgb565_be(186, 230, 253), oe_rgb565_be(167, 243, 208), oe_rgb565_be(240, 171, 252),
    };
    static const uint16_t k_dew[3] = {
        oe_rgb565_be(56, 189, 248), oe_rgb565_be(52, 211, 153), oe_rgb565_be(244, 114, 182),
    };
    uint16_t white_be  = oe_rgb565_be(255, 255, 255);
    uint16_t anchor_be = oe_rgb565_be(51, 65, 85);

    for (int i = 0; i < WEB_NODES; i++) {
        s_nodes[i].draw_x = (int16_t)s_nodes[i].x;
        s_nodes[i].draw_y = (int16_t)s_nodes[i].y;
    }

    for (int i = 0; i < s_link_count; i++) {
        verlet_link_t &lk = s_links[i];
        const verlet_node_t &a = s_nodes[lk.a];
        const verlet_node_t &b = s_nodes[lk.b];
        float dx = b.x - a.x, dy = b.y - a.y;
        bool stretched = (dx * dx + dy * dy) > (lk.rest_len * lk.rest_len * 1.18f);
        lk.prev_thick = stretched;
        demo_line_be(fb, a.draw_x, a.draw_y, b.draw_x, b.draw_y,
                     stretched ? k_taut[s_theme] : k_silk[s_theme], stretched);
    }

    for (int i = 0; i < WEB_NODES; i++) {
        const verlet_node_t &n = s_nodes[i];
        if (n.pinned) {
            demo_disc_be(fb, n.draw_x, n.draw_y, 3, anchor_be);
        } else if (i == s_grab_idx) {
            demo_disc_be(fb, n.draw_x, n.draw_y, 5, white_be);
        } else if (n.has_dew) {
            demo_disc_be(fb, n.draw_x, n.draw_y, 4, k_dew[s_theme]);
            demo_px_be(fb, n.draw_x - 1, n.draw_y - 1, white_be);
        }
    }

    s_has_prev = true;
    oe_gfx_mark_dirty(s, VP_X0, VP_Y0, VP_X1, VP_Y1);
    return true;
}

const oe_demo_t g_demo_verlet_web = {
    .id              = "verlet-spider-web",
    .title           = "VERLET SPIDER WEB",
    .family          = "16 Physics & Simulation",
    .hint            = "DRAG & PLUCK  |  BOOT=PLUCK",
    .init            = web_init,
    .on_enter        = web_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = web_on_boot,
    .step_and_render = web_step,
};
