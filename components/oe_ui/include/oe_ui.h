#pragma once

#include "oe_ui_core.h"
#include "oe_gfx.h"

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

// Render a full screen into an offscreen PSRAM surface (for zero-copy slide transitions)
void oe_ui_render_screen_full(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen, oe_gfx_surface_t *s);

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
