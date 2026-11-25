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

#ifdef __cplusplus
}
#endif
