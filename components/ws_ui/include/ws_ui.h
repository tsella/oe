#pragma once

#include "ws_ui_core.h"
#include "ws_gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Hardware-Integrated Rendering & Zero-Copy Screen Transitions (ESP32-S3)
// ============================================================================

// Render ONLY dirty regions of ctx->active_screen into surface `s`.
// Returns true if `s` has dirty pixels ready to flush (false => 0-frame idle!).
bool ws_ui_render(ws_ui_ctx_t *ctx, ws_gfx_surface_t *s);

// Convenience one-call frame driver: input -> anims -> layout -> dirty render.
// Returns true if surface was updated; caller calls ws_gfx_flush(s, &rects).
bool ws_ui_step_and_render(ws_ui_ctx_t *ctx,
                           ws_gfx_surface_t *s,
                           const ws_touch_sample_t *tp,
                           int64_t now_us,
                           float dt_s);

// Render a full screen into an offscreen PSRAM surface (for zero-copy slide transitions)
void ws_ui_render_screen_full(ws_ui_ctx_t *ctx, ws_ui_obj_t *screen, ws_gfx_surface_t *s);

#ifdef __cplusplus
}
#endif
