// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity M5 — the simple gradient style props (bg_grad_color, bg_grad_dir, bg_main_stop,
// bg_grad_stop). LVGL keeps them as separate properties; oe_ui paints from one descriptor, so
// each object that uses them gets a two-stop descriptor in a PSRAM side table whose stop 0
// follows the object's live bg_color (OE_UI_GRAD_F_MAIN_IS_BG), which keeps bg_color transitions
// and pressed dimming working on gradient buttons.
#include "oe_lvgl_compat.h"

#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS

EXT_RAM_BSS_ATTR static oe_ui_grad_t s_grad[OE_UI_MAX_OBJECTS];

// The object's side-table descriptor, initialised (black end colour, vertical off) the first time
// a simple prop is set, or after the object last used a descriptor of its own.
static oe_ui_grad_t *simple_grad(lv_obj_t *o) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o) return NULL;
    ptrdiff_t idx = o - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return NULL;
    oe_ui_grad_t *g = &s_grad[idx];
    if (o->style.grad != g) {
        memset(g, 0, sizeof(*g));
        g->stops_count    = 2;
        g->stops[0].opa   = LV_OPA_COVER;
        g->stops[1].opa   = LV_OPA_COVER;
        g->stops[1].frac  = 255;
        g->stops[1].color = lv_color_black(); // LVGL's default bg_grad_color
        g->dir            = OE_UI_GRAD_DIR_NONE;
        g->dither         = 1;
        g->flags          = OE_UI_GRAD_F_MAIN_IS_BG;
    }
    return g;
}

static void commit(lv_obj_t *o, oe_ui_grad_t *g) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (o->style.grad != g) {
        oe_ui_set_bg_grad(ctx, o, g);
    } else if (o == ctx->active_screen) {
        oe_ui_invalidate_all(ctx);
    } else {
        oe_ui_invalidate(ctx, o);
    }
}

static uint8_t clamp_frac(int32_t f) { return (uint8_t)(f < 0 ? 0 : (f > 255 ? 255 : f)); }

void lv_obj_set_style_bg_grad_color(lv_obj_t *o, lv_color_t c, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_grad_t *g = simple_grad(o);
    if (!g) return;
    g->stops[1].color = c;
    commit(o, g);
}

void lv_obj_set_style_bg_grad_dir(lv_obj_t *o, lv_grad_dir_t dir, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_grad_t *g = simple_grad(o);
    if (!g) return;
    // Like LVGL, the simple props only describe vertical / horizontal gradients
    g->dir = (dir == LV_GRAD_DIR_VER || dir == LV_GRAD_DIR_HOR) ? (uint8_t)dir : (uint8_t)LV_GRAD_DIR_NONE;
    commit(o, g);
}

void lv_obj_set_style_bg_main_stop(lv_obj_t *o, int32_t frac, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_grad_t *g = simple_grad(o);
    if (!g) return;
    g->stops[0].frac = clamp_frac(frac);
    commit(o, g);
}

void lv_obj_set_style_bg_grad_stop(lv_obj_t *o, int32_t frac, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_grad_t *g = simple_grad(o);
    if (!g) return;
    g->stops[1].frac = clamp_frac(frac);
    commit(o, g);
}

#endif // OE_UI_GRADIENTS
