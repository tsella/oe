// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 1 M6 — animated screen loads (SM-14).
//
// IDLE -> DELAY (old screen live) -> PREP (new screen rendered into the back surface, one
// budgeted band per frame, nothing pushed) -> RUN (one oe_co5300 composite per frame from the
// front and back surfaces; input ignored) -> IDLE (events, auto_del; the driver swaps surfaces).
// Both screens are snapshots while RUN pushes, so a frame costs one composite push (~10.4 ms
// for slides) regardless of how complex the screens are.
#include "oe_ui.h"
#include "oe_disp.h"

#include <string.h>

static constexpr int32_t Q15_ONE = 32768;

bool oe_ui_screen_trans_layers(oe_ui_scr_anim_t anim, const uint16_t *old_px, const uint16_t *new_px,
                               int32_t t_q15, oe_co5300_layers_t *out, uint32_t *alpha) {
    if (t_q15 < 0) t_q15 = 0;
    if (t_q15 > Q15_ONE) t_q15 = Q15_ONE;
    const int W = OE_DISP_W, H = OE_DISP_H;
    const int px = (W * t_q15) >> 15; // Distance travelled so far
    const int py = (H * t_q15) >> 15;
    oe_co5300_layers_t l = { old_px, 0, 0, NULL, 0, 0 };
    switch (anim) {
        case OE_UI_SCR_ANIM_FADE_IN:
        case OE_UI_SCR_ANIM_FADE_OUT:
            if (alpha) *alpha = (uint32_t)((t_q15 * 256) >> 15);
            if (out) *out = l;
            return true;
        case OE_UI_SCR_ANIM_OVER_LEFT:   l.top = new_px; l.tdx = (int16_t)(W - px);    break;
        case OE_UI_SCR_ANIM_OVER_RIGHT:  l.top = new_px; l.tdx = (int16_t)-(W - px); break;
        case OE_UI_SCR_ANIM_OVER_TOP:    l.top = new_px; l.tdy = (int16_t)(H - py);    break;
        case OE_UI_SCR_ANIM_OVER_BOTTOM: l.top = new_px; l.tdy = (int16_t)-(H - py); break;
        case OE_UI_SCR_ANIM_MOVE_LEFT:   l.bdx = (int16_t)-px; l.top = new_px; l.tdx = (int16_t)(W - px);    break;
        case OE_UI_SCR_ANIM_MOVE_RIGHT:  l.bdx = (int16_t)px;  l.top = new_px; l.tdx = (int16_t)-(W - px); break;
        case OE_UI_SCR_ANIM_MOVE_TOP:    l.bdy = (int16_t)-py; l.top = new_px; l.tdy = (int16_t)(H - py);    break;
        case OE_UI_SCR_ANIM_MOVE_BOTTOM: l.bdy = (int16_t)py;  l.top = new_px; l.tdy = (int16_t)-(H - py); break;
        // OUT: the old screen is the moving top layer, the new one waits underneath
        case OE_UI_SCR_ANIM_OUT_LEFT:   l = { new_px, 0, 0, old_px, (int16_t)-px, 0 }; break;
        case OE_UI_SCR_ANIM_OUT_RIGHT:  l = { new_px, 0, 0, old_px, (int16_t)px, 0 };  break;
        case OE_UI_SCR_ANIM_OUT_TOP:    l = { new_px, 0, 0, old_px, 0, (int16_t)-py }; break;
        case OE_UI_SCR_ANIM_OUT_BOTTOM: l = { new_px, 0, 0, old_px, 0, (int16_t)py };  break;
        default:                        l = { new_px, 0, 0, NULL, 0, 0 };               break;
    }
    if (out) *out = l;
    return false;
}

static void finish_events(oe_ui_ctx_t *ctx, oe_ui_obj_t *from, oe_ui_obj_t *to, bool auto_del) {
    if (to) oe_ui_send_event(ctx, to, OE_UI_EV_SCREEN_LOADED);
    if (from) oe_ui_send_event(ctx, from, OE_UI_EV_SCREEN_UNLOADED);
    if (auto_del && from && from->in_use && from != ctx->active_screen &&
        !(ctx->scr_trans.has_pend && from == ctx->scr_trans.pend)) {
        oe_ui_obj_delete(ctx, from);
    }
}

// Instant switch with LVGL's event order (UNLOAD_START was already sent by begin())
static void load_now(oe_ui_ctx_t *ctx, oe_ui_obj_t *to, oe_ui_obj_t *from, bool auto_del, bool send_start) {
    if (send_start) oe_ui_send_event(ctx, to, OE_UI_EV_SCREEN_LOAD_START);
    if (to && to->in_use) oe_ui_screen_load_raw(ctx, to);
    finish_events(ctx, from, to, auto_del);
}

static void start_pending(oe_ui_ctx_t *ctx);

static void begin(oe_ui_ctx_t *ctx, oe_ui_obj_t *scr, uint8_t anim, uint32_t time_ms, uint32_t delay_ms,
                  bool auto_del) {
    oe_ui_scr_trans_t *tr = &ctx->scr_trans;
    oe_ui_obj_t *from = ctx->active_screen;
    bool instant = anim >= OE_UI_SCR_ANIM_COUNT || (delay_ms == 0 && (time_ms == 0 || anim == OE_UI_SCR_ANIM_NONE));
    // Populate `tr` before UNLOAD_START so oe_ui_screen_trans_forget() tracks deletion of `from`/`to`
    // and any re-entrant oe_ui_screen_load_anim() queues cleanly into `tr->pend` (R2-P1-12).
    memset(tr, 0, sizeof(*tr));
    tr->state    = OE_UI_SCR_DELAY;
    tr->anim     = anim;
    tr->auto_del = auto_del;
    tr->from     = from;
    tr->to       = scr;
    tr->time_ms  = time_ms;
    tr->t_us     = ctx->now_us + (int64_t)delay_ms * 1000;

    if (from) oe_ui_send_event(ctx, from, OE_UI_EV_SCREEN_UNLOAD_START);
    if (tr->state != OE_UI_SCR_DELAY || !tr->to || !tr->to->in_use) return;
    if (instant) {
        oe_ui_obj_t *cur_from = tr->from;
        oe_ui_obj_t *cur_to   = tr->to;
        bool cur_ad           = tr->auto_del;
        tr->state = OE_UI_SCR_IDLE;
        tr->from  = NULL;
        tr->to    = NULL;
        load_now(ctx, cur_to, cur_from, cur_ad, true);
        start_pending(ctx);
    }
}

static void start_pending(oe_ui_ctx_t *ctx) {
    oe_ui_scr_trans_t *tr = &ctx->scr_trans;
    if (!tr->has_pend) return;
    oe_ui_obj_t *scr = tr->pend;
    uint8_t anim = tr->pend_anim;
    bool ad = tr->pend_auto_del;
    uint32_t tm = tr->pend_time_ms, dl = tr->pend_delay_ms;
    tr->has_pend = false;
    tr->pend     = NULL;
    if (scr && scr->in_use && scr != ctx->active_screen) begin(ctx, scr, anim, tm, dl, ad);
}

bool oe_ui_screen_load_anim(oe_ui_ctx_t *ctx, oe_ui_obj_t *scr, oe_ui_scr_anim_t anim,
                            uint32_t time_ms, uint32_t delay_ms, bool auto_del) {
    if (!ctx || !scr || !scr->in_use) return false;
    oe_ui_scr_trans_t *tr = &ctx->scr_trans;
    if (tr->state != OE_UI_SCR_IDLE) {
        if (tr->has_pend && tr->pend && tr->pend != scr &&
            tr->pend != ctx->active_screen && tr->pend != tr->from && tr->pend != tr->to) {
            if (tr->pend_auto_del) {
                oe_ui_obj_t *old_pend = tr->pend;
                tr->pend          = nullptr;
                tr->has_pend      = false;
                tr->pend_auto_del = false;
                oe_ui_obj_delete(ctx, old_pend);
                if (!scr->in_use) return false;
            }
        }
        if (scr == tr->to) {
            if (tr->has_pend) {
                oe_ui_obj_t *old_pend = tr->pend;
                bool old_ad           = tr->pend_auto_del;
                tr->has_pend          = false;
                tr->pend              = nullptr;
                tr->pend_auto_del     = false;
                if (old_ad && old_pend && old_pend != ctx->active_screen &&
                    old_pend != tr->from && old_pend != tr->to) {
                    oe_ui_obj_delete(ctx, old_pend);
                }
                return true;
            }
            return false;
        }
        tr->pend          = scr; // INV-SL2: one pending request, the newest wins
        tr->pend_anim     = (uint8_t)anim;
        tr->pend_auto_del = auto_del;
        tr->pend_time_ms  = time_ms;
        tr->pend_delay_ms = delay_ms;
        tr->has_pend      = true;
        return true;
    }
    if (scr == ctx->active_screen) return false;
    begin(ctx, scr, (uint8_t)anim, time_ms, delay_ms, auto_del);
    return true;
}

bool oe_ui_screen_trans_busy(const oe_ui_ctx_t *ctx) {
    return ctx && ctx->scr_trans.state != OE_UI_SCR_IDLE;
}

oe_ui_scr_step_t oe_ui_screen_trans_step(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front,
                                         oe_gfx_surface_t *back, int64_t now_us) {
    if (!ctx) return OE_UI_SCR_STEP_IDLE;
    oe_ui_scr_trans_t *tr = &ctx->scr_trans;
    switch (tr->state) {
        case OE_UI_SCR_DELAY: {
            if (tr->has_pend) { // LVGL: the waiting load completes at once, then the newer one starts
                oe_ui_obj_t *from = tr->from, *to = tr->to;
                bool ad = tr->auto_del;
                tr->state = OE_UI_SCR_IDLE;
                load_now(ctx, to, from, ad, true);
                start_pending(ctx);
                return OE_UI_SCR_STEP_IDLE;
            }
            if (now_us < tr->t_us) return OE_UI_SCR_STEP_IDLE;
            oe_ui_send_event(ctx, tr->to, OE_UI_EV_SCREEN_LOAD_START);
            if (tr->state != OE_UI_SCR_DELAY || !tr->to) return OE_UI_SCR_STEP_IDLE; // Callback changed things
            bool can_animate = tr->anim != OE_UI_SCR_ANIM_NONE && front && back && front->px && back->px &&
                               back->height >= OE_DISP_H && front->height >= OE_DISP_H;
            if (!can_animate) {
                oe_ui_obj_t *from = tr->from, *to = tr->to;
                bool ad = tr->auto_del;
                tr->state = OE_UI_SCR_IDLE;
                load_now(ctx, to, from, ad, false);
                start_pending(ctx);
                return OE_UI_SCR_STEP_IDLE;
            }
            ctx->now_us = now_us;
            oe_ui_render_complete(ctx, front); // Front = the old screen, nothing left pending
            oe_ui_screen_load_raw(ctx, tr->to); // Closes overlays, resets capture, full invalidation
            tr->state = OE_UI_SCR_PREP;
        }
        // fall through
        case OE_UI_SCR_PREP:
            oe_ui_render_budgeted(ctx, back);   // One band per frame: prep stays inside the budget
            if (oe_ui_render_pending(ctx)) return OE_UI_SCR_STEP_BUSY;
            oe_gfx_clear_dirty(back);           // Its pixels reach the panel through composites
            tr->state = OE_UI_SCR_RUN;
            tr->t_us  = now_us;
            return OE_UI_SCR_STEP_BUSY;
        case OE_UI_SCR_RUN: {
            int64_t dur = (int64_t)tr->time_ms * 1000;
            int32_t t = (tr->has_pend || dur <= 0) ? Q15_ONE
                                                   : (int32_t)(((now_us - tr->t_us) * Q15_ONE) / dur);
            if (t > Q15_ONE) t = Q15_ONE;
            if (t < 0) t = 0;
            oe_co5300_layers_t l;
            uint32_t alpha = 0;
            uint32_t pushed = 0;
            if (oe_ui_screen_trans_layers((oe_ui_scr_anim_t)tr->anim, front->px, back->px, t, &l, &alpha)) {
                // A full-screen blend reads both PSRAM surfaces (~27 ms): interlace it, half the
                // bands per frame (each refreshed at 30 Hz); the last frame is a single-read copy.
                uint32_t mask = (t >= Q15_ONE) ? OE_DISP_BANDS_ALL
                                               : ((tr->fade_phase ^= 1) ? OE_DISP_BANDS_ODD : OE_DISP_BANDS_EVEN);
                pushed = oe_disp_push_frame_crossfade(front->px, back->px, alpha, mask);
            } else {
                pushed = oe_disp_push_frame_compose(&l);
            }
            if (t < Q15_ONE) return OE_UI_SCR_STEP_BUSY;
            if (pushed == 0) {
                oe_gfx_mark_full(back); // Panel was sleeping/busy on final push -> flush after surface swap
            }
            oe_ui_obj_t *from = tr->from, *to = tr->to;
            bool ad = tr->auto_del;
            tr->state = OE_UI_SCR_IDLE;
            tr->from = tr->to = NULL;
            finish_events(ctx, from, to, ad); // INV-SL3: events, then auto_del, then a pending load
            start_pending(ctx);
            return OE_UI_SCR_STEP_DONE;
        }
        default:
            return OE_UI_SCR_STEP_IDLE;
    }
}
