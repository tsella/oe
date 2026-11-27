// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 20: Standalone oe-studio Native Target Showcase (examples/oe_xml/fitness/fitness.xml)
// Runs fitness_gen.c on its OWN EXT_RAM_BSS_ATTR oe_ui_ctx_t + PSRAM back surface:
//   - ZERO Internal DRAM .bss (ctx + back surface live in Octal PSRAM)
//   - ZERO oe_lvgl_compat dependency (pure oe_ui + oe_ui_props + oe_ui_compose)
//   - Full 0-frame idle when untouched; animated page transitions (today <-> settings)
//   - BOOT button cycles English / Hebrew (BiDi RTL) live via fitness_set_language()

#include "demo_registry.h"
#include "fitness_gen.h"
#include "oe_ui.h"
#include "oe_co5300.h"
#include "esp_attr.h"
#include "esp_log.h"

#include <string.h>

static const char *TAG = "xml_fit";

static EXT_RAM_BSS_ATTR oe_ui_ctx_t s_ctx;
static oe_gfx_surface_t             s_front_proxy = {};
static oe_gfx_surface_t             s_back        = {};
static bool                         s_ready       = false;
static bool                         s_first_frame = false;

// Bottom carousel nav strip only: leaves fitness.xml's own title at y=44 completely unobstructed.
static const oe_gfx_rect_t k_bot_chrome = { 0, 416, (int16_t)(OE_DISP_W - 1), (int16_t)(OE_DISP_H - 1) };

static void xml_fitness_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    if (!s || !s->px) return;
    if (!s_back.px && !oe_gfx_surface_alloc(&s_back)) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM back surface");
        return;
    }

    s_front_proxy.px     = s->px;
    s_front_proxy.height = s->height;
    oe_gfx_clear_dirty(&s_front_proxy);
    oe_gfx_clear_dirty(&s_back);

    oe_ui_ctx_init(&s_ctx, OE_DISP_W, OE_DISP_H);
    fitness_init(&s_ctx, &s_front_proxy, &s_back);
    s_ready = true;

    // Render the initial frame into s offscreen (main.cpp swipes it in, then pushes full)
    oe_ui_invalidate_all(&s_ctx);
    oe_ui_render(&s_ctx, &s_front_proxy);
    oe_gfx_clear_dirty(&s_front_proxy);
    demo_draw_chrome_clipped(s, &g_demo_xml_fitness, sys->demo_index, sys->demo_count, NULL, &k_bot_chrome);
    oe_gfx_mark_full(s);
    s_first_frame = true;
}

static void xml_fitness_on_exit(void) {
    if (!s_ready) return;
    if (!oe_ui_screen_trans_busy(&s_ctx)) return;
    oe_ui_obj_t *target = (s_ctx.scr_trans.has_pend && s_ctx.scr_trans.pend && s_ctx.scr_trans.pend->in_use)
                              ? s_ctx.scr_trans.pend
                              : s_ctx.scr_trans.to;
    memset(&s_ctx.scr_trans, 0, sizeof(s_ctx.scr_trans));
    if (target && target->in_use) {
        oe_ui_screen_load(&s_ctx, target);
    }
}

static void xml_fitness_on_boot(void) {
    if (!s_ready) return;
    const char *cur = fitness_language();
    const char *nxt = (cur && strcmp(cur, "en") == 0) ? "he" : "en";
    fitness_set_language(nxt);
    ESP_LOGI(TAG, "language -> %s", nxt);
}

static bool xml_fitness_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                             bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (!s_ready || !s || !s->px) return false;

    // start_transition() calls step_and_render() once on the offscreen s_fb_next right after on_enter().
    // Skip fitness_frame() on that pre-swipe call so it doesn't flush to CO5300 before the swipe starts.
    if (s_first_frame) {
        s_first_frame = false;
        return true;
    }

    // Swipe-out / wake capture: ensure s->px holds the exact live front surface pixels.
    if (oe_co5300_stream_capture_armed()) {
        oe_gfx_surface_t *front = fitness_front();
        if (front && front->px) {
            if (oe_ui_render_pending(&s_ctx)) {
                oe_ui_render_complete(&s_ctx, front);
                oe_gfx_clear_dirty(front);
            }
            if (front->px != s->px) {
                memcpy(s->px, front->px, (size_t)OE_DISP_W * OE_DISP_H * sizeof(uint16_t));
            }
        }
        return false;
    }

    oe_gfx_surface_t *prev_front = fitness_front();
    bool busy = fitness_frame(touch_for_demo ? tp : NULL, sys->now_us);
    oe_gfx_surface_t *cur_front = fitness_front();

    // If an animated page change just swapped front/back, restore the bottom carousel nav pill.
    if (cur_front && cur_front != prev_front) {
        demo_draw_chrome_clipped(cur_front, &g_demo_xml_fitness, sys->demo_index, sys->demo_count,
                                 NULL, &k_bot_chrome);
        oe_gfx_mark_dirty(cur_front, k_bot_chrome.x0, k_bot_chrome.y0, k_bot_chrome.x1, k_bot_chrome.y1);
        int rects = 0;
        oe_gfx_flush(cur_front, &rects);
    }

    return busy;
}

const oe_demo_t g_demo_xml_fitness = {
    .id              = "xml-fitness",
    .title           = "XML FITNESS",
    .family          = "oe-studio native",
    .hint            = "BOOT: LANG",
    .init            = NULL,
    .on_enter        = xml_fitness_on_enter,
    .on_exit         = xml_fitness_on_exit,
    .on_boot_btn     = xml_fitness_on_boot,
    .step_and_render = xml_fitness_step,
    .needs_imu       = false,
};
