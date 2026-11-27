// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 1 M3 — lv_anim_t, bezier paths & lv_anim_timeline_t (LVGL 9 API names).
// Clean-room implementation on the oe_ui anim engine; see docs/LVGL_PRO_PHASE1.md §1B.

#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM

#include <stdlib.h>
#include <string.h>

#if defined(__has_include)
#if __has_include("esp_heap_caps.h")
#include "esp_heap_caps.h"
#define OE_ANIM_HAVE_HEAP_CAPS 1
#endif
#endif

#define Q15_ONE   OE_UI_ANIM_Q15_ONE
#define LUT_N     64                     // Segments (65 points), sampled uniformly in the curve parameter

typedef enum : uint8_t { P_Q15 = 0, P_BEZIER, P_CUSTOM } path_kind_t;

// Bezier LUT: points sampled uniformly in the curve parameter s (dense where the curve is
// steep, unlike uniform-x sampling), so near-vertical easings stay within 1/512.
typedef struct {
    uint16_t xs[LUT_N + 1];   // Q15 x, monotonic
    int32_t  ys[LUT_N + 1];   // Q15 y (may overshoot)
    uint32_t inv_dx[LUT_N];   // Q16 reciprocal of each segment's x span (0 = vertical step)
} bez_lut_t;

// Resolved path: a built-in Q15 curve, a bezier LUT, or a user LVGL path_cb
typedef struct {
    uint8_t              kind;
    oe_ui_anim_path_cb_t q15;
    bez_lut_t            lut;
} path_t;

typedef struct {
    lv_anim_t a;          // Running copy handed back to the app (completed_cb, lv_anim_get)
    path_t    path;
    int16_t   slot;       // oe_ui anim slot, -1 = free
    uint32_t  gen;        // Matching oe_ui_anim_t::gen (R2-P0-1)
} anim_rec_t;

typedef struct {
    lv_anim_t a;
    path_t    path;
    uint32_t  start_ms;
    int32_t   last;
    bool      has_last;
} tl_child_t;

struct lv_anim_timeline_t {
    bool       in_use;
    bool       reverse;
    uint8_t    count;
    uint16_t   progress;
    int16_t    master_slot;                  // oe_ui slot of the playing master anim, -1 = paused
    uint32_t   master_gen;                   // Matching oe_ui_anim_t::gen (R2-P0-1)
    tl_child_t ch[OE_LVGL_TIMELINE_MAX_ANIMS];
};

typedef struct {
    anim_rec_t         recs[OE_UI_MAX_ANIMS];
    lv_anim_timeline_t tls[OE_LVGL_TIMELINE_MAX];
} anim_state_t;

static anim_state_t *s_st = NULL; // PSRAM, allocated once (bezier LUTs: ~650 B per anim slot)

// ---------------------------------------------------------------------------
// Bezier
// ---------------------------------------------------------------------------
static float bez_axis(float s, float p1, float p2) {
    float u = 1.0f - s;
    return 3.0f * u * u * s * p1 + 3.0f * u * s * s * p2 + s * s * s;
}

// y at x for a CSS-style cubic bezier (P0 = 0,0; P3 = 1,1). Start-time only (bisection).
static float bez_eval(float x, float x1, float y1, float x2, float y2) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    float lo = 0.0f, hi = 1.0f, s = x;
    for (int i = 0; i < 24; i++) {
        s = 0.5f * (lo + hi);
        if (bez_axis(s, x1, x2) < x) lo = s;
        else hi = s;
    }
    return bez_axis(0.5f * (lo + hi), y1, y2);
}

static void bez_params(const lv_anim_t *a, float *x1, float *y1, float *x2, float *y2) {
    const float k = 1.0f / (float)LV_BEZIER_VAL_MAX;
    float fx1 = a->parameter.bezier3.x1 * k, fx2 = a->parameter.bezier3.x2 * k;
    *x1 = fx1 < 0.0f ? 0.0f : (fx1 > 1.0f ? 1.0f : fx1);   // x must stay monotonic
    *x2 = fx2 < 0.0f ? 0.0f : (fx2 > 1.0f ? 1.0f : fx2);
    *y1 = a->parameter.bezier3.y1 * k;
    *y2 = a->parameter.bezier3.y2 * k;
}

int32_t oe_lvgl_bezier3_q15(int32_t x_q15, int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
    lv_anim_t tmp = {};
    lv_anim_set_bezier3_param(&tmp, x1, y1, x2, y2);
    float fx1, fy1, fx2, fy2;
    bez_params(&tmp, &fx1, &fy1, &fx2, &fy2);
    return (int32_t)(bez_eval((float)x_q15 / (float)Q15_ONE, fx1, fy1, fx2, fy2) * (float)Q15_ONE + 0.5f);
}

static void lut_build(bez_lut_t *l, float x1, float y1, float x2, float y2) {
    for (int i = 0; i <= LUT_N; i++) {
        float s = (float)i / (float)LUT_N;
        l->xs[i] = (uint16_t)(bez_axis(s, x1, x2) * (float)Q15_ONE + 0.5f);
        l->ys[i] = (int32_t)(bez_axis(s, y1, y2) * (float)Q15_ONE + (bez_axis(s, y1, y2) < 0 ? -0.5f : 0.5f));
    }
    for (int i = 0; i < LUT_N; i++) {
        uint32_t dx = (uint32_t)(l->xs[i + 1] - l->xs[i]);
        l->inv_dx[i] = dx ? (65536u + dx / 2) / dx : 0;
    }
}

// Per frame: 6-step binary search + one multiply (no divide, no float)
static int32_t lut_eval(const bez_lut_t *l, int32_t t) {
    if (t <= 0) return l->ys[0];
    if (t >= Q15_ONE) return l->ys[LUT_N];
    int lo = 0, hi = LUT_N;                 // Invariant: xs[lo] <= t < xs[hi]
    while (hi - lo > 1) {
        int mid = (lo + hi) >> 1;
        if ((int32_t)l->xs[mid] <= t) lo = mid;
        else hi = mid;
    }
    int32_t dy = l->ys[lo + 1] - l->ys[lo];
    int64_t f  = (int64_t)(t - l->xs[lo]) * l->inv_dx[lo];       // Q16 fraction of the segment
    return l->ys[lo] + (int32_t)(((int64_t)dy * f) >> 16);
}

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------
static inline int32_t lerp_q15(int32_t a, int32_t b, int32_t p) {
    return a + (int32_t)(((int64_t)(b - a) * p) >> 15);
}

// LVGL-semantics progress of a descriptor (direct path calls only; not used per frame)
static int32_t act_progress(const lv_anim_t *a) {
    if (a->duration <= 0) return Q15_ONE;
    int32_t t = a->act_time < 0 ? 0 : (a->act_time > a->duration ? a->duration : a->act_time);
    return (int32_t)(((int64_t)t << 15) / a->duration);
}

#define OE_LV_PATH(NAME, Q15FN)                                                         \
    int32_t NAME(const lv_anim_t *a) {                                                 \
        return lerp_q15(a->start_value, a->end_value, Q15FN(act_progress(a)));         \
    }
OE_LV_PATH(lv_anim_path_linear, oe_ui_anim_path_linear)
OE_LV_PATH(lv_anim_path_ease_in, oe_ui_anim_path_ease_in)
OE_LV_PATH(lv_anim_path_ease_out, oe_ui_anim_path_ease_out)
OE_LV_PATH(lv_anim_path_ease_in_out, oe_ui_anim_path_ease_in_out)
OE_LV_PATH(lv_anim_path_overshoot, oe_ui_anim_path_overshoot)
OE_LV_PATH(lv_anim_path_bounce, oe_ui_anim_path_bounce)
OE_LV_PATH(lv_anim_path_step, oe_ui_anim_path_step)
#undef OE_LV_PATH

int32_t lv_anim_path_custom_bezier3(const lv_anim_t *a) {
    const lv_anim_t *p = a;
    int32_t y = oe_lvgl_bezier3_q15(act_progress(a), p->parameter.bezier3.x1, p->parameter.bezier3.y1,
                                    p->parameter.bezier3.x2, p->parameter.bezier3.y2);
    return lerp_q15(a->start_value, a->end_value, y);
}

oe_ui_anim_path_cb_t oe_lvgl_anim_path_q15(lv_anim_path_cb_t cb) {
    static const struct { lv_anim_path_cb_t lv; oe_ui_anim_path_cb_t q15; } map[] = {
        { lv_anim_path_linear, oe_ui_anim_path_linear },     { lv_anim_path_ease_in, oe_ui_anim_path_ease_in },
        { lv_anim_path_ease_out, oe_ui_anim_path_ease_out }, { lv_anim_path_ease_in_out, oe_ui_anim_path_ease_in_out },
        { lv_anim_path_overshoot, oe_ui_anim_path_overshoot }, { lv_anim_path_bounce, oe_ui_anim_path_bounce },
        { lv_anim_path_step, oe_ui_anim_path_step },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (cb == map[i].lv) return map[i].q15;
    }
    return NULL;
}

static void path_setup(path_t *p, const lv_anim_t *a) {
    p->kind = P_Q15;
    p->q15  = oe_ui_anim_path_linear;
    if (!a->path_cb) return;
    oe_ui_anim_path_cb_t q15 = oe_lvgl_anim_path_q15(a->path_cb);
    if (q15) { p->q15 = q15; return; }
    if (a->path_cb == lv_anim_path_custom_bezier3) {
        float x1, y1, x2, y2;
        bez_params(a, &x1, &y1, &x2, &y2);
        lut_build(&p->lut, x1, y1, x2, y2);
        p->kind = P_BEZIER;
        return;
    }
    p->kind = P_CUSTOM;
}

static int32_t path_eval(const path_t *p, const lv_anim_t *a, int32_t t) {
    switch (p->kind) {
        case P_BEZIER: return lut_eval(&p->lut, t);
        case P_CUSTOM: {
            // User LVGL path: run it over a synthetic 0..32768 range so it yields Q15 progress
            lv_anim_t tmp = *a;
            tmp.start_value = 0;
            tmp.end_value   = Q15_ONE;
            tmp.duration    = Q15_ONE;
            tmp.act_time    = t;
            return a->path_cb(&tmp);
        }
        default: return p->q15(t);
    }
}

// ---------------------------------------------------------------------------
// Running anims
// ---------------------------------------------------------------------------
static bool ensure_state(void) {
    if (s_st) return true;
#if defined(OE_ANIM_HAVE_HEAP_CAPS)
    s_st = (anim_state_t *)heap_caps_calloc(1, sizeof(anim_state_t), MALLOC_CAP_SPIRAM);
    if (!s_st) s_st = (anim_state_t *)heap_caps_calloc(1, sizeof(anim_state_t), MALLOC_CAP_INTERNAL);
#else
    s_st = (anim_state_t *)calloc(1, sizeof(anim_state_t));
#endif
    if (!s_st) return false;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) s_st->recs[i].slot = -1;
    for (int i = 0; i < OE_LVGL_TIMELINE_MAX; i++) s_st->tls[i].master_slot = -1;
    return true;
}

// A record (or timeline master) is live only while its oe_ui slot still runs the same generation:
// oe_ui frees or recycles slots on completion, replacement or target deletion without telling us.
static bool slot_runs(oe_ui_ctx_t *ctx, int16_t slot, uint32_t gen, const void *user) {
    return ctx && slot >= 0 && slot < OE_UI_MAX_ANIMS && ctx->anims[slot].active &&
           ctx->anims[slot].gen == gen && ctx->anims[slot].user == user;
}

static bool rec_live(oe_ui_ctx_t *ctx, const anim_rec_t *r) { return slot_runs(ctx, r->slot, r->gen, r); }

static bool is_pool_obj(oe_ui_ctx_t *ctx, const void *var) {
    const oe_ui_obj_t *o = (const oe_ui_obj_t *)var;
    return ctx && o >= ctx->pool && o < ctx->pool + OE_UI_MAX_OBJECTS;
}

static void rec_exec(oe_ui_obj_t *obj, int32_t v, void *user) {
    (void)obj;
    anim_rec_t *r = (anim_rec_t *)user;
    r->a.current_value = v;
    if (r->a.exec_cb && r->a.var) r->a.exec_cb(r->a.var, v);
}

static int32_t rec_path(int32_t t, void *user) {
    anim_rec_t *r = (anim_rec_t *)user;
    return path_eval(&r->path, &r->a, t);
}

static void rec_done(oe_ui_obj_t *obj, void *user) {
    (void)obj;
    anim_rec_t *r = (anim_rec_t *)user;
    lv_anim_t done = r->a;   // The record may be reused if completed_cb starts a new anim
    r->slot = -1;
    if (done.completed_cb) done.completed_cb(&done);
}

void lv_anim_init(lv_anim_t *a) {
    if (!a) return;
    memset(a, 0, sizeof(*a));
    a->duration    = 500;
    a->repeat_cnt  = 1;
    a->early_apply = 1;
    a->path_cb     = lv_anim_path_linear;
}

lv_anim_t *lv_anim_start(const lv_anim_t *a) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !a || !a->exec_cb || !ensure_state()) return NULL;
    lv_anim_delete(a->var, a->exec_cb); // LVGL: same var + exec_cb replaces

    anim_rec_t *r = NULL;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        if (!rec_live(ctx, &s_st->recs[i])) { r = &s_st->recs[i]; break; }
    }
    if (!r) {                               // Every slot busy: never leave the UI mid-state
        if (a->var) a->exec_cb(a->var, a->end_value);
        return NULL;
    }
    r->a = *a;
    r->a.current_value = a->start_value;
    path_setup(&r->path, a);
    r->slot = -1;

    oe_ui_anim_cfg_t c = {};
    c.target               = is_pool_obj(ctx, a->var) ? (oe_ui_obj_t *)a->var : NULL; // Delete cancels
    c.exec_cb              = rec_exec;
    c.user                 = r;
    c.start                = a->start_value;
    c.end                  = a->end_value;
    c.duration_us          = (int64_t)a->duration * 1000;
    c.delay_us             = a->act_time < 0 ? (int64_t)(-a->act_time) * 1000 : 0;
    c.repeat_count         = a->repeat_cnt;
    c.repeat_delay_us      = (int64_t)a->repeat_delay * 1000;
    c.playback             = a->playback_duration > 0;
    c.skip_early_apply     = (a->early_apply == 0); // R2-P2-17
    c.playback_duration_us = (int64_t)a->playback_duration * 1000;
    c.playback_delay_us    = (int64_t)a->playback_delay * 1000;
    c.path_ex              = rec_path;
    c.done_cb              = rec_done;
    int slot = oe_ui_anim_start_ex(ctx, &c, ctx->now_us);
    if (slot < 0) return NULL;              // Ran to completion synchronously (duration 0) or cancelled
    r->slot = (int16_t)slot;
    r->gen  = ctx->anims[slot].gen;
    return &r->a;
}

bool lv_anim_delete(void *var, lv_anim_exec_xcb_t exec_cb) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !s_st) return false;
    bool any = false;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        anim_rec_t *r = &s_st->recs[i];
        if (!rec_live(ctx, r) || r->a.var != var || (exec_cb && r->a.exec_cb != exec_cb)) continue;
        ctx->anims[r->slot].active = false; // No completed_cb (LVGL semantics)
        r->slot = -1;
        any = true;
    }
    return any;
}

void lv_anim_delete_all(void) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !s_st) return;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        anim_rec_t *r = &s_st->recs[i];
        if (rec_live(ctx, r)) ctx->anims[r->slot].active = false;
        r->slot = -1;
    }
}

lv_anim_t *lv_anim_get(void *var, lv_anim_exec_xcb_t exec_cb) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !s_st) return NULL;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        anim_rec_t *r = &s_st->recs[i];
        if (rec_live(ctx, r) && r->a.var == var && (!exec_cb || r->a.exec_cb == exec_cb)) return &r->a;
    }
    return NULL;
}

uint16_t lv_anim_count_running(void) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !s_st) return 0;
    uint16_t n = 0;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) n += rec_live(ctx, &s_st->recs[i]) ? 1 : 0;
    return n;
}

// ---------------------------------------------------------------------------
// Timelines
// ---------------------------------------------------------------------------
lv_anim_timeline_t *lv_anim_timeline_create(void) {
    if (!ensure_state()) return NULL;
    for (int i = 0; i < OE_LVGL_TIMELINE_MAX; i++) {
        lv_anim_timeline_t *at = &s_st->tls[i];
        if (!at->in_use) {
            memset(at, 0, sizeof(*at));
            at->in_use      = true;
            at->master_slot = -1;
            return at;
        }
    }
    return NULL;
}

void lv_anim_timeline_delete(lv_anim_timeline_t *at) {
    if (!at || !at->in_use) return;
    lv_anim_timeline_pause(at);
    at->in_use = false;
}

void lv_anim_timeline_add(lv_anim_timeline_t *at, uint32_t start_time, const lv_anim_t *a) {
    if (!at || !at->in_use || !a || at->count >= OE_LVGL_TIMELINE_MAX_ANIMS) return;
    tl_child_t *c = &at->ch[at->count++];
    c->a        = *a;
    c->start_ms = start_time;
    c->has_last = false;
    path_setup(&c->path, a);
}

uint32_t lv_anim_timeline_get_playtime(lv_anim_timeline_t *at) {
    if (!at || !at->in_use) return 0;
    uint32_t end = 0;
    for (uint8_t i = 0; i < at->count; i++) {
        uint32_t e = at->ch[i].start_ms + (uint32_t)(at->ch[i].a.duration > 0 ? at->ch[i].a.duration : 0);
        if (e > end) end = e;
    }
    return end;
}

static void tl_apply(lv_anim_timeline_t *at) {
    uint32_t playtime = lv_anim_timeline_get_playtime(at);
    int64_t  t_us = ((int64_t)at->progress * playtime * 1000) / LV_ANIM_TIMELINE_PROGRESS_MAX;
    for (uint8_t i = 0; i < at->count; i++) {
        tl_child_t *c = &at->ch[i];
        if (!c->a.var || !c->a.exec_cb) continue;   // Target deleted: no longer driven
        int64_t s_us = (int64_t)c->start_ms * 1000;
        int64_t d_us = (int64_t)(c->a.duration > 0 ? c->a.duration : 0) * 1000;
        int32_t v;
        if (t_us < s_us) {
            if (!c->a.early_apply) continue;        // R2-P2-17: honor early_apply == 0
            v = c->a.start_value;
        } else if (t_us >= s_us + d_us) {
            v = c->a.end_value;
        } else {
            int32_t q = (int32_t)(((t_us - s_us) << 15) / d_us);
            v = lerp_q15(c->a.start_value, c->a.end_value, path_eval(&c->path, &c->a, q));
        }
        if (!c->has_last || v != c->last) {
            c->last = v;
            c->has_last = true;
            c->a.current_value = v;
            c->a.exec_cb(c->a.var, v);
            if (!at->in_use) return;                // R2-P2-17: callback deleted the timeline
        }
    }
}

void lv_anim_timeline_set_progress(lv_anim_timeline_t *at, uint16_t progress) {
    if (!at || !at->in_use) return;
    at->progress = progress;
    tl_apply(at);
}

uint16_t lv_anim_timeline_get_progress(lv_anim_timeline_t *at) { return (at && at->in_use) ? at->progress : 0; }

static void tl_master_exec(oe_ui_obj_t *obj, int32_t v, void *user) {
    (void)obj;
    lv_anim_timeline_set_progress((lv_anim_timeline_t *)user, (uint16_t)v);
}

static void tl_master_done(oe_ui_obj_t *obj, void *user) {
    (void)obj;
    ((lv_anim_timeline_t *)user)->master_slot = -1;
}

bool lv_anim_timeline_is_running(lv_anim_timeline_t *at) {
    return at && at->in_use && slot_runs(oe_lvgl_get_ctx(), at->master_slot, at->master_gen, at);
}

void lv_anim_timeline_pause(lv_anim_timeline_t *at) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!at || !at->in_use) return;
    if (slot_runs(ctx, at->master_slot, at->master_gen, at)) ctx->anims[at->master_slot].active = false;
    at->master_slot = -1;
}

uint32_t lv_anim_timeline_start(lv_anim_timeline_t *at) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !at || !at->in_use) return 0;
    lv_anim_timeline_pause(at);
    uint32_t playtime = lv_anim_timeline_get_playtime(at);
    int32_t from = at->progress;
    int32_t to   = at->reverse ? 0 : LV_ANIM_TIMELINE_PROGRESS_MAX;
    int64_t dur_us = ((int64_t)playtime * 1000 * (from > to ? from - to : to - from)) / LV_ANIM_TIMELINE_PROGRESS_MAX;

    oe_ui_anim_cfg_t c = {};
    c.target      = NULL;               // Children invalidate through their own setters
    c.exec_cb     = tl_master_exec;
    c.user        = at;
    c.start       = from;
    c.end         = to;
    c.duration_us = dur_us;
    c.done_cb     = tl_master_done;
    int slot = oe_ui_anim_start_ex(ctx, &c, ctx->now_us);
    at->master_slot = (int16_t)(slot < 0 ? -1 : slot);
    at->master_gen  = (slot >= 0) ? ctx->anims[slot].gen : 0;
    return playtime;
}

void lv_anim_timeline_set_reverse(lv_anim_timeline_t *at, bool reverse) {
    if (at && at->in_use) at->reverse = reverse;
}
bool lv_anim_timeline_get_reverse(lv_anim_timeline_t *at) { return at && at->in_use && at->reverse; }

// ---------------------------------------------------------------------------
// Fan-out
// ---------------------------------------------------------------------------
void oe_lvgl_anim_reset(void) {
    if (!s_st) return;  // Allocated lazily on first use
    memset(s_st, 0, sizeof(*s_st));
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) s_st->recs[i].slot = -1;
    for (int i = 0; i < OE_LVGL_TIMELINE_MAX; i++) s_st->tls[i].master_slot = -1;
}

void oe_lvgl_anim_on_delete(const lv_obj_t *obj) {
    // oe_ui already cancelled anims whose target is `obj`; timelines just stop driving it
    if (!s_st || !obj) return;
    for (int i = 0; i < OE_LVGL_TIMELINE_MAX; i++) {
        lv_anim_timeline_t *at = &s_st->tls[i];
        if (!at->in_use) continue;
        for (uint8_t k = 0; k < at->count; k++) {
            if (at->ch[k].a.var == obj) at->ch[k].a.var = NULL;
        }
    }
}

#endif // OE_LVGL_EXT_ANIM
