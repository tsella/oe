// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include "oe_ui_core.h"
#include "oe_gfx.h"
#include "oe_co5300_compose.h" // oe_co5300_layers_t (screen-load composites)

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Hardware-Integrated Rendering & Zero-Copy Screen Transitions (ESP32-S3)
// ============================================================================

// Render ONLY dirty regions of ctx->active_screen into surface `s`, completely, in one call
// (a full invalidation repaints every row; use for offscreen / transition prep).
// Returns true if `s` has dirty pixels ready to flush (false => 0-frame idle!).
bool oe_ui_render(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s);

// Frame-budgeted variant used by oe_ui_step_and_render(): a full invalidation is painted as
// OE_UI_FULL_REPAINT_BANDS horizontal bands on consecutive calls (one band per frame), so a full
// UI repaint never blows the 16 ms frame budget. Partial dirty rects are painted immediately.
// Returns true if pixels were painted or bands are still pending.
bool oe_ui_render_budgeted(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s);
// True while a banded full repaint still has rows left to paint.
bool oe_ui_render_pending(const oe_ui_ctx_t *ctx);
// Paint every remaining band now (e.g. before a swipe / wake captures the surface).
void oe_ui_render_complete(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s);

// Convenience one-call frame driver: on_frame hook -> input -> anims -> layout -> dirty render.
// Returns true if the surface was updated OR work is still pending (animation delay, hook
// queue); caller calls oe_gfx_flush(s, &rects) (a clean surface flushes 0 bytes). Returns false
// only when fully idle (0-frame idle law).
bool oe_ui_step_and_render(oe_ui_ctx_t *ctx,
                           oe_gfx_surface_t *s,
                           const oe_touch_sample_t *tp,
                           int64_t now_us,
                           float dt_s);

// Image / image-button painters (Phase 2 M2; called by the renderer, write only inside `clip`)
void oe_ui_image_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *img, const oe_gfx_rect_t *clip);
void oe_ui_imgbtn_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *btn, const oe_gfx_rect_t *clip);

// Render a full screen into an offscreen PSRAM surface (for zero-copy slide transitions)
void oe_ui_render_screen_full(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen, oe_gfx_surface_t *s);

// ============================================================================
// Animated screen loads (SM-14, LVGL Pro parity M6; LVGL 9 lv_screen_load_anim semantics)
// ============================================================================
// Request a transition to `scr`. `time_ms` 0 (with `delay_ms` 0) or OE_UI_SCR_ANIM_NONE loads it
// at once. Events: SCREEN_UNLOAD_START to the old screen now, SCREEN_LOAD_START to the new one
// when the delay ends, then SCREEN_LOADED / SCREEN_UNLOADED when it is fully shown; `auto_del`
// deletes the old screen after that. A request during a transition finishes the current one at
// the next frame and then starts (LVGL behaviour; one pending request, the newest wins).
// Returns false if `scr` is already active or already being loaded.
bool oe_ui_screen_load_anim(oe_ui_ctx_t *ctx, oe_ui_obj_t *scr, oe_ui_scr_anim_t anim,
                            uint32_t time_ms, uint32_t delay_ms, bool auto_del);

typedef enum {
    OE_UI_SCR_STEP_IDLE = 0, // No transition this frame: run the normal frame (step_and_render)
    OE_UI_SCR_STEP_BUSY,     // Frame consumed (a prep band or a composite push); skip the normal frame
    OE_UI_SCR_STEP_DONE,     // Finished: `back` holds the new screen and the panel shows it. Swap
                             // your front/back pointers; if you can't, call oe_ui_invalidate_all()
} oe_ui_scr_step_t;

// Drive a transition; call once per frame BEFORE oe_ui_step_and_render(). `front` holds the
// current screen (the surface you flush), `back` is a second full-height PSRAM surface. Without
// `back` transitions load instantly. Prep renders the new screen in budgeted bands (no push), then
// each frame pushes one oe_co5300 composite (~10.4 ms slides, crossfade for fades).
oe_ui_scr_step_t oe_ui_screen_trans_step(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front,
                                         oe_gfx_surface_t *back, int64_t now_us);
bool oe_ui_screen_trans_busy(const oe_ui_ctx_t *ctx);
// Layers / alpha for `anim` at linear progress t (Q15, 0..32768) from `old_px` to `new_px`
// (host-testable; used by oe_ui_screen_trans_step). Returns true for a crossfade (`*alpha`).
bool oe_ui_screen_trans_layers(oe_ui_scr_anim_t anim, const uint16_t *old_px, const uint16_t *new_px,
                               int32_t t_q15, oe_co5300_layers_t *out, uint32_t *alpha);

#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
// ============================================================================
// Gradient backgrounds (CONFIG_OE_UI_GRADIENTS, LVGL Pro parity M5)
// ============================================================================
// Paint cards, modals, buttons and screens with `grad` instead of style.bg_color (NULL = solid).
// `grad` is not copied: keep it alive (static/const) for as long as the object uses it.
void oe_ui_set_bg_grad(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const oe_ui_grad_t *grad);

// Fill the rounded rect (x, y, w, h, radius) of `s` with `g`, limited to `clip` (NULL = whole
// surface), with an optional 1 px border. Geometry in `g` is relative to (x, y) and (w, h).
// Per pixel this is one table lookup: colours are built once per call into a 256-entry RGB565
// LUT, radial distance is integer-incremental and conical angles come from a 257-entry atan
// table, both computed once per row for half the row and mirrored. Also usable to pre-render a
// static gradient into a PSRAM surface once.
void oe_ui_grad_fill_rrect(oe_gfx_surface_t *s, const oe_ui_grad_t *g, int x, int y, int w, int h,
                           int radius, oe_ui_color_t border, bool has_border,
                           const oe_gfx_rect_t *clip);
// Extra full-repaint bands a screen backdrop of `g` needs to keep each band inside the frame
// budget (0 for solid / linear, 1 radial, 2 conical); used by oe_ui_render_budgeted().
int  oe_ui_grad_extra_bands(const oe_ui_grad_t *g);
#endif

#ifdef __cplusplus
}
#endif
