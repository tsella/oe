// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 11: Neon Fluid - real-time Navier-Stokes fluid with touch, tilt, bloom and particles.
//
// The simulation (fluid_sim.h, shared with the host video renderer) runs stable fluids on two
// grids (44x44 velocity, 66x66 dye): advection, vorticity confinement, pressure projection, RGB dye
// and 1,024 advected particles; tilt is gravity on the (heavier) dyed fluid. Each cell is shaded once (neon tonemap, bloom, specular glints from the
// dye's height field); the pixels are synthesised straight into the CO5300 stream's SRAM DMA
// bands (2x2 blocks interpolated on packed RGB565 lanes), so there is no PSRAM framebuffer write
// and the shading overlaps the 80 MHz QSPI transfer.
//
// Touch drags paint dye and momentum, tilt is gravity (dye pours down, bubbles rise), a shake
// splashes it, BOOT cycles
// NEON / LIQUID METAL / INK. Replaces the earlier smoke-imu demo (same slot and serial key).

#include "demo_registry.h"
#include "esp_timer.h"
static int64_t s_prof_t[8];
#define FLUID_PROF(phase) (s_prof_t[phase] = esp_timer_get_time())
#include "fluid_sim.h"
#include "oe_co5300.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <math.h>
#include <string.h>

static fluid::State     s_fl;
static fluid::Buffers  *s_buf    = NULL;
static int32_t         *s_p      = NULL; // Pressure + divergence: internal SRAM when available
static int16_t         *s_div    = NULL;
static bool             s_inited = false;
static bool             s_first  = false;
static float            s_time   = 0.0f;
static int64_t          s_last_touch_us = -10000000LL;
static bool             s_was_down = false;
static float            s_touch_hue = 0.0f;
static const uint16_t  *s_chrome = NULL;
static bool             s_chrome_dirty = true;

static const char *const k_mode_names[fluid::MODE_COUNT] = { "NEON", "LIQUID METAL", "INK" };

// Per-cell colours (front + back): read for every 2x2 block of every band, so they live in SRAM
static uint16_t *const s_col_a = (uint16_t *)g_demo_sram_arena;
static uint16_t *const s_col_b = (uint16_t *)g_demo_sram_arena + fluid::DCELLS;
static_assert(2 * sizeof(uint16_t) * fluid::DCELLS <= OE_DEMO_SRAM_ARENA_BYTES, "fluid colours fit the arena");

// The next frame's simulation runs on core 1 while core 0 renders and streams this one (one
// semaphore hand-off each way per frame). Core 1 otherwise only runs the 1 Hz telemetry task.
static SemaphoreHandle_t s_go = NULL, s_done = NULL;
static int64_t s_sim_us = 0;    // Profiling: worker time for the last frame
static int64_t s_render_us = 0;

static void fluid_worker(void *arg) {
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_go, portMAX_DELAY);
        int64_t t0 = esp_timer_get_time();
        for (int j = 0; j < fluid::JOB_COUNT; j++) fluid::run_job(s_fl, j);
        int64_t t1 = esp_timer_get_time();
        s_sim_us = t1 - t0;
        static int n = 0;
        if (++n % 60 == 0)
            ESP_LOGD("fluid", "[SIM] vort %d | adv %d | proj %d | dye %d | part %d | shade %d us",
                     (int)(s_prof_t[0] - t0), (int)(s_prof_t[1] - s_prof_t[0]), (int)(s_prof_t[2] - s_prof_t[1]),
                     (int)(s_prof_t[3] - s_prof_t[2]), (int)(s_prof_t[4] - s_prof_t[3]), (int)(t1 - s_prof_t[4]));
        xSemaphoreGive(s_done);
    }
}

static void fluid_init(void) {
    if (s_inited) return;
    s_inited = true;
    // Allocate simulation buffers in PSRAM (BLACKMAGIC.md #10: pressure in SRAM vs PSRAM
    // measured identical 3.4 ms, and keeping 12.7 KB of internal SRAM free guarantees the
    // Core 1 fluid_worker task stack always allocates cleanly).
    s_buf = (fluid::Buffers *)heap_caps_malloc(sizeof(fluid::Buffers), MALLOC_CAP_SPIRAM);
    s_p   = (int32_t *)heap_caps_malloc(sizeof(int32_t) * fluid::CELLS, MALLOC_CAP_SPIRAM);
    s_div = (int16_t *)heap_caps_malloc(sizeof(int16_t) * fluid::CELLS, MALLOC_CAP_SPIRAM);
    if (!s_buf || !s_p || !s_div) {
        ESP_LOGW("fluid", "no memory for the fluid buffers (%u B)", (unsigned)sizeof(fluid::Buffers));
        free(s_buf); s_buf = NULL;
        free(s_p);   s_p   = NULL;
        free(s_div); s_div = NULL;
        return;
    }
    s_go = xSemaphoreCreateBinary();
    s_done = xSemaphoreCreateBinary();
    if (!s_go || !s_done ||
        xTaskCreatePinnedToCore(fluid_worker, "oe_fluid", 4096, NULL, tskIDLE_PRIORITY + 5, NULL, 1) != pdPASS) {
        if (s_go)   { vSemaphoreDelete(s_go);   s_go   = NULL; }
        if (s_done) { vSemaphoreDelete(s_done); s_done = NULL; }
        ESP_LOGW("fluid", "Core 1 worker unavailable; falling back to Core 0");
    }
    ESP_LOGI("fluid", "buffers %u B PSRAM; worker=%s", (unsigned)sizeof(fluid::Buffers),
             s_go ? "Core 1" : "Core 0");
}

typedef struct {
    const uint16_t *chrome;
} band_ctx_t;

static void IRAM_ATTR fluid_band(uint16_t *dst, int x0, int y0, int w, int h, void *user) {
    const band_ctx_t *c = (const band_ctx_t *)user;
#ifdef FLUID_PROFILE
    int64_t t0 = esp_timer_get_time();
#endif
    fluid::render_band(s_fl, dst, x0, y0, w, h);
    if (c->chrome && (y0 < 64 || y0 + h > 417)) {
        for (int r = 0; r < h; r++) { // Black-keyed carousel chrome in the top / bottom bezel rows
            int y = y0 + r;
            if (y >= 64 && y <= 416) continue;
            const uint16_t *ov = &c->chrome[y * OE_DISP_W + x0];
            uint16_t *out = dst + r * w;
            for (int x = 0; x < w; x++)
                if (ov[x]) out[x] = ov[x];
        }
    }
#ifdef FLUID_PROFILE
    s_render_us += esp_timer_get_time() - t0;
#endif
}

static void fluid_seed(void) {
    // A few splashes so the screen is never empty when the demo appears
    constexpr float mid = fluid::N * 0.5f;
    for (int k = 0; k < 5; k++) {
        float a = (float)k * 1.2566f, r, g, b;
        fluid::hsv((float)k * 0.2f, 0.85f, 1.0f, &r, &g, &b);
        fluid::splat(s_fl, mid + cosf(a) * 12.0f, mid + sinf(a) * 12.0f, -sinf(a) * 2.5f, cosf(a) * 2.5f,
                     r * 0.9f, g * 0.9f, b * 0.9f, 2.6f);
    }
    for (int k = 0; k < 20; k++) fluid::step_all(s_fl, 0.0f, 0.0f);
}

static void fluid_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    fluid_init();
    if (s_buf) {
        int mode = s_fl.mode;
        fluid::init(s_fl, s_buf, s_col_a, s_col_b, s_p, s_div);
        s_fl.mode = mode;
        fluid_seed();
        // Full frame into `s` for the carousel's zero-copy swipe-in
        for (int y = 0; y < OE_DISP_H; y += 32)
            fluid::render_band(s_fl, &s->px[y * OE_DISP_W], 0, y, OE_DISP_W, y + 32 > OE_DISP_H ? OE_DISP_H - y : 32);
    } else {
        demo_clear_circle_black(s);
    }
    demo_draw_chrome(s, &g_demo_fluid, sys->demo_index, sys->demo_count, k_mode_names[s_fl.mode]);
    oe_gfx_mark_full(s);
    s_first = true;
    s_chrome_dirty = true;
    s_was_down = false;
}

static void fluid_on_boot(void) {
    s_fl.mode = (s_fl.mode + 1) % fluid::MODE_COUNT;
    s_chrome_dirty = true;
}

static bool fluid_step_render(oe_gfx_surface_t *s, const oe_touch_sample_t *tp, bool touch_for_demo,
                              const demo_sys_ctx_t *sys) {
    if (!s_buf) return false;
    if (s_first) { // First call is the carousel's offscreen prep: `s` already holds the frame
        s_first = false;
        return false;
    }
    float dt = sys->dt_s > 0.05f ? 0.05f : sys->dt_s;
    s_time += dt;

    // Touch: paint dye + momentum along the drag; a new touch picks a new colour
    bool down = touch_for_demo && tp && tp->pressed;
    if (down) {
        if (!s_was_down) s_touch_hue += 0.27f;
        const float k = (float)fluid::N / (float)OE_DISP_W;
        float gx = (float)tp->x * k, gy = (float)tp->y * k;
        float vx = tp->vx * k / 60.0f, vy = tp->vy * k / 60.0f; // px/s -> cells/frame
        float r, g, b;
        fluid::hsv(s_touch_hue + s_time * 0.05f, 0.9f, 1.0f, &r, &g, &b);
        fluid::splat(s_fl, gx, gy, vx * 1.2f, vy * 1.2f, r * 0.55f, g * 0.55f, b * 0.55f, 1.9f);
        s_last_touch_us = sys->now_us;
    }
    s_was_down = down;
    // Gravity from the IMU: the tilt of the screen plane (flat on a desk = no pull). A small
    // dead zone keeps a resting watch still.
    float bx = 0.0f, by = 0.0f;
    if (sys->imu.present) {
        float tx = sys->imu.tilt_x, ty = sys->imu.tilt_y;
        float mag = sqrtf(tx * tx + ty * ty);
        if (mag > 0.08f) {
            float k = (mag - 0.08f) / mag;
            bx = tx * k;
            by = ty * k;
        }
        if (sys->imu.shake > 0.8f) { // A shake splashes the middle
            float r, g, b;
            fluid::hsv(s_time * 0.3f, 0.8f, 1.0f, &r, &g, &b);
            fluid::splat(s_fl, fluid::N * 0.5f, fluid::N * 0.5f, sinf(s_time * 13.0f) * 4.0f,
                         cosf(s_time * 11.0f) * 4.0f, r * 0.8f, g * 0.8f, b * 0.8f, 3.0f);
        }
    }
    // The ambient emitters fade out while the user paints and back in 3 s after; with gravity
    // they move up the slope so the colour pours down
    float since = (float)(sys->now_us - s_last_touch_us) * 1e-6f;
    float amb = since < 3.0f ? 0.25f : 1.0f;
    fluid::ambient(s_fl, s_time, amb, bx, by);

    if (s_chrome_dirty) { // Black-keyed chrome strips in shared chrome surface (top 0..63, bottom 417..465)
        oe_gfx_surface_t *cs = demo_shared_chrome();
        if (cs && cs->px) {
            memset(&cs->px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
            memset(&cs->px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
            demo_draw_chrome(cs, &g_demo_fluid, sys->demo_index, sys->demo_count, k_mode_names[s_fl.mode]);
            s_chrome = cs->px;
        } else {
            s_chrome = NULL;
        }
        s_chrome_dirty = false;
    }
    // This frame shows the last published state; core 1 computes the next one meanwhile
    int64_t t0 = esp_timer_get_time();
    fluid::begin(s_fl, bx, by);
    if (s_go) xSemaphoreGive(s_go);
    s_render_us = 0;
    band_ctx_t c = { s_chrome };
    oe_co5300_push_circle_stream(fluid_band, &c); // Synthesised into SRAM DMA bands, no PSRAM writes
    int64_t t1 = esp_timer_get_time();
    if (s_go) {
        xSemaphoreTake(s_done, portMAX_DELAY);
    } else {
        int64_t ts = esp_timer_get_time();
        for (int j = 0; j < fluid::JOB_COUNT; j++) fluid::run_job(s_fl, j);
        s_sim_us = esp_timer_get_time() - ts;
    }
    fluid::publish(s_fl);
    int64_t t2 = esp_timer_get_time();
    static int s_prof_n = 0;
    if (++s_prof_n % 60 == 0)
        ESP_LOGD("fluid", "[FLUID] stream %d us (render %d us) | sim %d us on core %d | waited %d us",
                 (int)(t1 - t0), (int)s_render_us, (int)s_sim_us, s_go ? 1 : 0, (int)(t2 - t1));
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_fluid = {
    .id              = "neon-fluid",
    .title           = "NEON FLUID",
    .family          = "Navier-Stokes + IMU",
    .hint            = "DRAG / TILT / SHAKE / BOOT",
    .init            = fluid_init,
    .on_enter        = fluid_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = fluid_on_boot,
    .step_and_render = fluid_step_render,
    .needs_imu       = true,
};
