// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 2, M6: tileview (lv_tileview, and lv_tabview's content pager). SM-17.
//
// Tiles are the tileview's size on a col x row grid. The active tile sits at the origin; motion
// is an offset `d` (data.anim_val, px) along one axis, + toward the next column / row.
//
//   IDLE --press+drag along an allowed axis--> DRAG (d follows the finger; rubber band where
//   there is no tile) --release--> SETTLE (critically damped spring onto the incoming tile or
//   back) --> IDLE (VALUE_CHANGED if a gesture changed the tile). A press during SETTLE catches
//   it (DRAG from where it is).
//
// Two ways to show the motion:
//   * Plain: the layout slides the tiles by d and the normal dirty-rect renderer repaints them.
//   * Swipe composite (a back surface is set and the tileview is on screen): the front surface
//     already holds the current screen; the incoming tile is rendered once into the back surface
//     (PREP, one band per frame) and every frame pushes one composite of the two at offset d
//     straight to the panel (RUN). A frame then costs one composite push however busy the tiles
//     are. Dirt inside the tileview while swiping waits; dirt outside is painted as usual. When
//     the motion ends the last composite is pushed and the front repaints the new tile (DONE).
#include "oe_ui.h"
#include "oe_co5300.h"

#include <math.h>
#include <string.h>

namespace {

constexpr float kRubber     = 0.35f;  // Drag past the last tile
constexpr float kFlingPxS   = 350.0f; // A flick this fast changes tile even if short
constexpr float kSpringK    = 320.0f; // Snap spring (critically damped: c = 2 sqrt(k))
constexpr float kSpringC    = 36.0f;
constexpr float kMaxVel     = 4000.0f;

inline int axis_len(const oe_ui_obj_t *tv) { return tv->data.tv_axis == 2 ? tv->h : tv->w; }

oe_ui_obj_t *tile_at(const oe_ui_obj_t *tv, int col, int row) {
    if (col < 0 || row < 0) return nullptr;
    for (uint8_t i = 0; i < tv->child_count; i++) {
        oe_ui_obj_t *t = tv->children[i];
        if (t->in_use && t->data.min_val == col && t->data.max_val == row) return t;
    }
    return nullptr;
}

// The tile reached by leaving the active one toward `dir` (+1 / -1) on `axis`, if allowed
oe_ui_obj_t *neighbour(const oe_ui_obj_t *tv, int axis, int dir, int *col, int *row) {
    const oe_ui_obj_t *cur = tile_at(tv, tv->data.tv_col, tv->data.tv_row);
    if (!cur || dir == 0) return nullptr;
    uint8_t need = axis == 1 ? (dir > 0 ? OE_UI_DIR_RIGHT : OE_UI_DIR_LEFT)
                             : (dir > 0 ? OE_UI_DIR_BOTTOM : OE_UI_DIR_TOP);
    if (!(cur->data.value & need)) return nullptr;
    int c = tv->data.tv_col + (axis == 1 ? dir : 0), r = tv->data.tv_row + (axis == 2 ? dir : 0);
    oe_ui_obj_t *t = tile_at(tv, c, r);
    if (t) { *col = c; *row = r; }
    return t;
}

// Visible part of the tileview: its box clipped by the screen and every clipping ancestor
bool visible_rect(const oe_ui_ctx_t *ctx, const oe_ui_obj_t *tv, oe_gfx_rect_t *r) {
    int x0 = tv->abs_x, y0 = tv->abs_y, x1 = tv->abs_x + tv->w - 1, y1 = tv->abs_y + tv->h - 1;
    const oe_ui_obj_t *p = tv;
    for (; p; p = p->parent) {
        if (!(p->flags & OE_UI_FLAG_VISIBLE) || (p->flags & OE_UI_FLAG_HIDDEN)) return false;
        if (p != tv && (p->flags & OE_UI_FLAG_CLIP_CHILD)) {
            if (p->abs_x > x0) x0 = p->abs_x;
            if (p->abs_y > y0) y0 = p->abs_y;
            if (p->abs_x + p->w - 1 < x1) x1 = p->abs_x + p->w - 1;
            if (p->abs_y + p->h - 1 < y1) y1 = p->abs_y + p->h - 1;
        }
        if (p == ctx->active_screen) break;
    }
    if (!p) return false; // Not on the active screen
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > ctx->dirty.width - 1) x1 = ctx->dirty.width - 1;
    if (y1 > ctx->dirty.height - 1) y1 = ctx->dirty.height - 1;
    x0 &= ~1; y0 &= ~1; // CO5300 windows are 2-px aligned
    x1 |= 1;  y1 |= 1;
    if (x1 > ctx->dirty.width - 1) x1 = ctx->dirty.width - 1;
    if (y1 > ctx->dirty.height - 1) y1 = ctx->dirty.height - 1;
    if (x0 > x1 || y0 > y1) return false;
    *r = oe_gfx_rect_t{ (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1 };
    return true;
}

bool can_composite(const oe_ui_ctx_t *ctx) {
    const oe_gfx_surface_t *b = ctx->back_surface;
    return b && b->px && b->height >= ctx->dirty.height && !ctx->active_keyboard &&
           !(ctx->active_dropdown && ctx->active_dropdown->data.dd_open) && !oe_ui_screen_trans_busy(ctx);
}

void begin_swipe(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv) {
    oe_ui_swipe_t &sw = ctx->swipe;
    if (sw.obj == tv) return;
    if (sw.obj || !can_composite(ctx)) return;
    oe_gfx_rect_t r;
    if (!visible_rect(ctx, tv, &r)) return;
    memset(&sw, 0, sizeof(sw));
    sw.obj   = tv;
    sw.phase = OE_UI_SWIPE_SYNC;
    sw.axis  = tv->data.tv_axis;
    sw.r     = r;
    ctx->layout_dirty = true; // The composite owns the motion: tiles go back to rest positions
}

// Pick the incoming tile for the current direction; a new direction re-renders the back surface
void aim(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, int dir) {
    oe_ui_swipe_t &sw = ctx->swipe;
    if (sw.obj != tv || dir == 0 || dir == sw.dir) return;
    int c = 0, r = 0;
    sw.dir    = (int8_t)dir;
    sw.has_in = neighbour(tv, tv->data.tv_axis, dir, &c, &r) != nullptr;
    sw.in_col = (int16_t)c;
    sw.in_row = (int16_t)r;
    if (sw.phase == OE_UI_SWIPE_PREP || sw.phase == OE_UI_SWIPE_RUN) {
        sw.phase  = OE_UI_SWIPE_PREP;
        sw.prep_y = sw.r.y0;
    }
}

void set_offset(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, float d) {
    if (d == tv->data.anim_val) return;
    tv->data.anim_val = d;
    if (ctx->swipe.obj != tv) { // Plain mode: slide the tiles
        ctx->layout_dirty = true;
        oe_ui_invalidate(ctx, tv);
    }
    aim(ctx, tv, d > 0.0f ? 1 : (d < 0.0f ? -1 : 0));
}

void finish(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv) {
    oe_ui_data_t &d = tv->data;
    const int len = axis_len(tv);
    const bool moved = d.tv_target != 0.0f;
    const bool user  = d.tv_user;
    oe_ui_swipe_t &sw = ctx->swipe;
    if (sw.obj == tv) {
        sw.axis      = d.tv_axis;
        sw.committed = moved;
        sw.final_d   = d.tv_target;
        sw.phase     = (sw.phase == OE_UI_SWIPE_RUN) ? OE_UI_SWIPE_DONE : OE_UI_SWIPE_NONE;
        if (sw.phase == OE_UI_SWIPE_NONE) { // Never got to show it: the front repaints instead
            if (sw.has_deferred) oe_dirty_mark(&ctx->dirty, sw.deferred.x0, sw.deferred.y0, sw.deferred.x1, sw.deferred.y1);
            if (moved) oe_ui_invalidate(ctx, tv);
            sw.obj = nullptr;
        }
    }
    if (moved) {
        d.tv_col = d.tv_to_col;
        d.tv_row = d.tv_to_row;
    }
    (void)len;
    d.anim_val = 0.0f;
    d.anim_vel = 0.0f;
    d.tv_state = OE_UI_TILE_IDLE;
    d.tv_axis  = 0;
    d.tv_user  = false;
    if (ctx->moving_tile == tv) ctx->moving_tile = nullptr;
    ctx->layout_dirty = true;
    if (!ctx->swipe.obj) oe_ui_invalidate(ctx, tv);
    if (moved && user) oe_ui_emit_value_changed(ctx, tv, (int32_t)(d.tv_row * 256 + d.tv_col));
}

// ---- ops ----

bool can_leave(const oe_ui_obj_t *tv, int16_t dx, int16_t dy) {
    const oe_ui_obj_t *cur = tile_at(tv, tv->data.tv_col, tv->data.tv_row);
    if (!cur) return false;
    uint8_t dirs = (uint8_t)cur->data.value;
    if (dx < 0 && (dirs & OE_UI_DIR_RIGHT)) return true; // Finger left: the tile to the right
    if (dx > 0 && (dirs & OE_UI_DIR_LEFT)) return true;
    if (dy < 0 && (dirs & OE_UI_DIR_BOTTOM)) return true;
    if (dy > 0 && (dirs & OE_UI_DIR_TOP)) return true;
    return false;
}

void press(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv) {
    oe_ui_data_t &d = tv->data;
    d.tv_base  = d.anim_val;
    d.anim_vel = 0.0f;
    d.tv_state = OE_UI_TILE_DRAG; // Axis is set by the first drag (or kept from a caught motion)
    d.tv_user  = true;
    ctx->moving_tile = tv;
}

void drag(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, int16_t dx, int16_t dy) {
    oe_ui_data_t &d = tv->data;
    if (d.tv_axis == 0) {
        d.tv_axis = (abs(dx) >= abs(dy)) ? 1 : 2;
        begin_swipe(ctx, tv);
    }
    const int len = axis_len(tv);
    float raw = d.tv_base - (float)(d.tv_axis == 1 ? dx : dy); // Finger left / up: + offset
    int dir = raw > 0.0f ? 1 : (raw < 0.0f ? -1 : 0);
    int c = 0, r = 0;
    bool has = dir != 0 && neighbour(tv, d.tv_axis, dir, &c, &r);
    float off = has ? raw : raw * kRubber;
    if (off > len) off = (float)len;
    if (off < -len) off = (float)-len;
    if (has) { d.tv_to_col = (int16_t)c; d.tv_to_row = (int16_t)r; }
    set_offset(ctx, tv, off);
}

void release(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, float vx, float vy) {
    oe_ui_data_t &d = tv->data;
    if (d.tv_state != OE_UI_TILE_DRAG) return;
    if (d.tv_axis == 0) { // Caught and let go without moving: settle where it is
        d.tv_axis = 1;
    }
    const int len = axis_len(tv);
    float v = -(d.tv_axis == 1 ? vx : vy); // Content speed, + toward the next tile
    if (v > kMaxVel) v = kMaxVel;
    if (v < -kMaxVel) v = -kMaxVel;
    const float off = d.anim_val;
    int dir = off > 0.0f ? 1 : (off < 0.0f ? -1 : 0);
    int c = 0, r = 0;
    bool has = dir != 0 && neighbour(tv, d.tv_axis, dir, &c, &r);
    bool go = has && (fabsf(off) > len * 0.5f || (fabsf(v) > kFlingPxS && (v > 0.0f) == (dir > 0)));
    if (go) { d.tv_to_col = (int16_t)c; d.tv_to_row = (int16_t)r; }
    d.tv_target = go ? (float)(dir * len) : 0.0f;
    d.anim_vel  = v;
    d.tv_state  = OE_UI_TILE_SETTLE;
    (void)ctx;
}

bool tick(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, float dt) {
    oe_ui_data_t &d = tv->data;
    if (d.tv_state == OE_UI_TILE_DRAG && !(ctx->captured_obj == tv && ctx->ptr_state == OE_UI_PTR_DRAGGING)) {
        release(ctx, tv, 0.0f, 0.0f);
    }
    if (d.tv_state != OE_UI_TILE_SETTLE) return d.tv_state == OE_UI_TILE_DRAG;
    if (dt > 0.05f) dt = 0.05f;
    const float diff = d.tv_target - d.anim_val;
    d.anim_vel += (kSpringK * diff - kSpringC * d.anim_vel) * dt;
    float nd = d.anim_val + d.anim_vel * dt;
    if (fabsf(d.tv_target - nd) < 0.5f && fabsf(d.anim_vel) < 30.0f) {
        set_offset(ctx, tv, d.tv_target);
        finish(ctx, tv);
        return true; // The final frame still draws
    }
    set_offset(ctx, tv, nd);
    return true;
}

// ---- swipe composite ----

struct compose_ctx_t {
    const uint16_t *front, *back; // back NULL = black beyond the tile
    oe_gfx_rect_t   r;
    int             d;            // Offset (px), + toward the incoming tile
    int             dir;          // Side the incoming tile enters from
    int             axis;
};

// Fill screen columns xa..xb of row y with the composite: the current tile shifted by d and the
// incoming tile next to it, both clipped to r (outside r the front shows unchanged).
void compose_row(uint16_t *dst, int xa, int xb, int y, const compose_ctx_t *c) {
    const int W = OE_DISP_W;
    const oe_gfx_rect_t &r = c->r;
    if (y < r.y0 || y > r.y1) { memcpy(dst, c->front + (size_t)y * W + xa, (size_t)(xb - xa + 1) * 2); return; }
    if (c->axis == 2) { // Vertical: pick the source row
        const int len = r.y1 - r.y0 + 1;
        int v = y - r.y0 + c->d;
        const uint16_t *src = nullptr;
        int sy = 0;
        if (v >= 0 && v < len) { src = c->front; sy = r.y0 + v; }
        else if (c->back && v - c->dir * len >= 0 && v - c->dir * len < len) { src = c->back; sy = r.y0 + v - c->dir * len; }
        for (int x = xa; x <= xb;) { // Columns outside r come from the front's own row
            if (x < r.x0 || x > r.x1) {
                int e = x < r.x0 ? (r.x0 - 1 < xb ? r.x0 - 1 : xb) : xb;
                memcpy(dst + (x - xa), c->front + (size_t)y * W + x, (size_t)(e - x + 1) * 2);
                x = e + 1;
                continue;
            }
            int e = r.x1 < xb ? r.x1 : xb;
            if (src) memcpy(dst + (x - xa), src + (size_t)sy * W + x, (size_t)(e - x + 1) * 2);
            else memset(dst + (x - xa), 0, (size_t)(e - x + 1) * 2);
            x = e + 1;
        }
        return;
    }
    const int len = r.x1 - r.x0 + 1;
    const uint16_t *frow = c->front + (size_t)y * W;
    const uint16_t *brow = c->back ? c->back + (size_t)y * W : nullptr;
    for (int x = xa; x <= xb;) {
        if (x < r.x0 || x > r.x1) {
            int e = x < r.x0 ? (r.x0 - 1 < xb ? r.x0 - 1 : xb) : xb;
            memcpy(dst + (x - xa), frow + x, (size_t)(e - x + 1) * 2);
            x = e + 1;
            continue;
        }
        int u = x - r.x0 + c->d; // Position in the strip [current | incoming]
        int e = r.x1 < xb ? r.x1 : xb;
        if (u >= 0 && u < len) { // Current tile
            int n = len - u;
            if (x + n - 1 < e) e = x + n - 1;
            memcpy(dst + (x - xa), frow + r.x0 + u, (size_t)(e - x + 1) * 2);
        } else {
            int ub = u - c->dir * len; // Position in the incoming tile
            if (brow && ub >= 0 && ub < len) {
                int n = len - ub;
                if (x + n - 1 < e) e = x + n - 1;
                memcpy(dst + (x - xa), brow + r.x0 + ub, (size_t)(e - x + 1) * 2);
            } else { // Beyond the last tile (rubber band) or not yet entered
                int stop = e;
                if (u < 0 && -u - 1 < stop - x) stop = x + (-u) - 1;
                if (stop < x) stop = x;
                e = stop;
                memset(dst + (x - xa), 0, (size_t)(e - x + 1) * 2);
            }
        }
        x = e + 1;
    }
}

void compose_cb(uint16_t *dst_be, int x0, int y0, int w, int h, void *user) {
    const compose_ctx_t *c = (const compose_ctx_t *)user;
    for (int j = 0; j < h; j++) compose_row(dst_be + (size_t)j * w, x0, x0 + w - 1, y0 + j, c);
}

void push_composite(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front, float d) {
    oe_ui_swipe_t &sw = ctx->swipe;
    compose_ctx_t c;
    c.front = front->px;
    c.back  = sw.has_in ? ctx->back_surface->px : nullptr;
    c.r     = sw.r;
    c.d     = (int)lroundf(d);
    c.dir   = sw.dir ? sw.dir : 1;
    c.axis  = sw.axis ? sw.axis : 1;
    const bool full = sw.r.x0 == 0 && sw.r.y0 == 0 && sw.r.x1 == OE_DISP_W - 1 && sw.r.y1 == OE_DISP_H - 1;
    if (full) oe_co5300_push_circle_stream(compose_cb, &c);   // Skips the round panel's corners
    else      oe_co5300_push_rect_stream(sw.r.x0, sw.r.y0, sw.r.x1, sw.r.y1, compose_cb, &c);
}

bool rects_meet(const oe_gfx_rect_t &a, const oe_gfx_rect_t &b) {
    return !(a.x1 < b.x0 || b.x1 < a.x0 || a.y1 < b.y0 || b.y1 < a.y0);
}

void defer(oe_ui_swipe_t &sw, const oe_gfx_rect_t &d) {
    if (!sw.has_deferred) { sw.deferred = d; sw.has_deferred = true; return; }
    if (d.x0 < sw.deferred.x0) sw.deferred.x0 = d.x0;
    if (d.y0 < sw.deferred.y0) sw.deferred.y0 = d.y0;
    if (d.x1 > sw.deferred.x1) sw.deferred.x1 = d.x1;
    if (d.y1 > sw.deferred.y1) sw.deferred.y1 = d.y1;
}

// Dirt inside the swiped area waits for the end; dirt outside is painted into the front now
// (the caller flushes it beside the composite)
void handle_dirt(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front) {
    oe_ui_swipe_t &sw = ctx->swipe;
    oe_ui_update_layout(ctx);
    oe_dirty_state_t st = oe_dirty_get_state(&ctx->dirty);
    if (st == OE_DIRTY_FULL) {
        defer(sw, oe_gfx_rect_t{ 0, 0, (int16_t)(ctx->dirty.width - 1), (int16_t)(ctx->dirty.height - 1) });
    } else if (st == OE_DIRTY_RECTS) {
        oe_gfx_rect_t rects[OE_GFX_MAX_DIRTY_RECTS];
        int n = ctx->dirty.count;
        memcpy(rects, ctx->dirty.rects, sizeof(oe_gfx_rect_t) * (size_t)n);
        for (int i = 0; i < n; i++) {
            if (rects_meet(rects[i], sw.r)) defer(sw, rects[i]);
            else oe_ui_paint_rect(ctx, front, &rects[i]);
        }
    }
    oe_dirty_clear(&ctx->dirty);
}

// Paint the next band of the incoming tile into the back surface (the tileview at rest on it)
bool prep_band(oe_ui_ctx_t *ctx, oe_gfx_surface_t *back) {
    oe_ui_swipe_t &sw = ctx->swipe;
    oe_ui_obj_t *tv = sw.obj;
    if (!sw.has_in) return true;
    const int w = sw.r.x1 - sw.r.x0 + 1;
    const long budget = (long)OE_DISP_W * ((OE_DISP_H + OE_UI_FULL_REPAINT_BANDS - 1) / OE_UI_FULL_REPAINT_BANDS);
    int rows = (int)((budget / w + 1) & ~1);
    int y1 = sw.prep_y + rows - 1;
    if (y1 > sw.r.y1) y1 = sw.r.y1;
    oe_ui_data_t &d = tv->data;
    int16_t col = d.tv_col, row = d.tv_row;
    oe_ui_swipe_t saved = sw;
    // Lay the tileview out at rest on the incoming tile, paint, put it back. The swipe is
    // detached meanwhile so layout uses the plain offset (0 here).
    float av = d.anim_val;
    // The round trip below moves the tiles and back: keep its layout marks out of the dirt
    const oe_dirty_tracker_t dirt = ctx->dirty;
    sw.obj = nullptr;
    d.tv_col = sw.in_col;
    d.tv_row = sw.in_row;
    d.anim_val = 0.0f;
    ctx->layout_dirty = true;
    oe_ui_update_layout(ctx);
    oe_gfx_rect_t band = { sw.r.x0, sw.prep_y, sw.r.x1, (int16_t)y1 };
    oe_ui_paint_rect(ctx, back, &band);
    d.tv_col = col;
    d.tv_row = row;
    d.anim_val = av;
    sw = saved;
    ctx->layout_dirty = true;
    oe_ui_update_layout(ctx);
    ctx->dirty = dirt;
    sw.prep_y = (int16_t)(y1 + 1);
    return sw.prep_y > sw.r.y1;
}

bool frame(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front) {
    oe_ui_swipe_t &sw = ctx->swipe;
    oe_ui_obj_t *tv = sw.obj;
    if (!tv || !front || !front->px) return false;
    switch (sw.phase) {
        case OE_UI_SWIPE_SYNC:
            // The front must hold the whole current screen before the composite reads it
            if (oe_ui_render_pending(ctx) || oe_dirty_is_dirty(&ctx->dirty)) return false;
            sw.phase  = OE_UI_SWIPE_PREP;
            sw.prep_y = sw.r.y0;
            if (sw.dir == 0) return true; // Direction not known yet (no offset): wait
            // fall through
        case OE_UI_SWIPE_PREP:
            if (sw.dir == 0) return true;
            handle_dirt(ctx, front);
            if (prep_band(ctx, ctx->back_surface)) {
                oe_gfx_clear_dirty(ctx->back_surface); // Its pixels reach the panel through composites
                sw.phase = OE_UI_SWIPE_RUN;
            }
            return true; // The panel keeps the last frame meanwhile
        case OE_UI_SWIPE_RUN:
            handle_dirt(ctx, front);
            push_composite(ctx, front, tv->data.anim_val);
            return true;
        case OE_UI_SWIPE_DONE: {
            handle_dirt(ctx, front);
            push_composite(ctx, front, sw.final_d);
            const bool committed = sw.committed;
            oe_gfx_rect_t r = sw.r;
            bool had = sw.has_deferred;
            oe_gfx_rect_t dd = sw.deferred;
            memset(&sw, 0, sizeof(sw));
            ctx->layout_dirty = true;
            // The panel shows the end state; bring the front surface up to date (a committed
            // swipe repaints the new tile into it: identical pixels reach the panel)
            if (committed) oe_dirty_mark(&ctx->dirty, r.x0, r.y0, r.x1, r.y1);
            if (had) oe_dirty_mark(&ctx->dirty, dd.x0, dd.y0, dd.x1, dd.y1);
            return true;
        }
        default:
            return false;
    }
}

void cancel(oe_ui_ctx_t *ctx) {
    oe_ui_swipe_t &sw = ctx->swipe;
    if (!sw.obj) return;
    oe_ui_obj_t *tv = sw.obj;
    oe_gfx_rect_t r = sw.r;
    memset(&sw, 0, sizeof(sw));
    if (tv->in_use) { // Snap to the nearest tile without animation
        oe_ui_data_t &d = tv->data;
        if (d.tv_state != OE_UI_TILE_IDLE) {
            d.tv_target = 0.0f; // Aborted: back to the current tile
            d.tv_user   = false;
            finish(ctx, tv);
        }
    }
    ctx->layout_dirty = true;
    oe_dirty_mark(&ctx->dirty, r.x0, r.y0, r.x1, r.y1);
}

const oe_ui_tile_ops_t k_ops = { tick, press, drag, release, can_leave, frame, cancel };

} // namespace

oe_ui_obj_t *oe_ui_tileview_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h) {
    oe_ui_obj_t *tv = oe_ui_obj_alloc(ctx, OE_UI_TYPE_TILEVIEW, parent);
    if (!tv) return NULL;
    oe_ui_tile_ops = &k_ops;
    tv->w = w;
    tv->h = h;
    tv->flags |= OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_CLIP_CHILD;
    tv->style.has_bg = false;
    return tv;
}

oe_ui_obj_t *oe_ui_tileview_add_tile(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint8_t col, uint8_t row,
                                     uint8_t dirs, bool scrollable) {
    if (!ctx || !tv || tv->type != OE_UI_TYPE_TILEVIEW || tile_at(tv, col, row)) return NULL;
    oe_ui_obj_t *t = scrollable ? oe_ui_scroll_create(ctx, tv, tv->w, tv->h) : oe_ui_card_create(ctx, tv, tv->w, tv->h);
    if (!t) return NULL;
    t->x = (int16_t)(col * tv->w);
    t->y = (int16_t)(row * tv->h);
    t->layout = OE_UI_LAYOUT_NONE;
    t->style.has_bg = false;
    t->style.border_width = 0;
    t->style.radius = 0;
    t->style.pad_x = t->style.pad_y = 0;
    t->flags |= OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_CLIP_CHILD; // Presses on empty tile areas start swipes
    t->data.value   = dirs;
    t->data.min_val = col;
    t->data.max_val = row;
    if (tv->child_count == 1) { tv->data.tv_col = col; tv->data.tv_row = row; } // First tile is active
    ctx->layout_dirty = true;
    return t;
}

oe_ui_obj_t *oe_ui_tileview_get_tile(const oe_ui_obj_t *tv, uint8_t col, uint8_t row) {
    return (tv && tv->type == OE_UI_TYPE_TILEVIEW) ? tile_at(tv, col, row) : NULL;
}

oe_ui_obj_t *oe_ui_tileview_get_active(const oe_ui_obj_t *tv) {
    return (tv && tv->type == OE_UI_TYPE_TILEVIEW) ? tile_at(tv, tv->data.tv_col, tv->data.tv_row) : NULL;
}

bool oe_ui_tileview_set_tile(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint8_t col, uint8_t row, bool animate) {
    if (!ctx || !tv || tv->type != OE_UI_TYPE_TILEVIEW || !tile_at(tv, col, row)) return false;
    oe_ui_data_t &d = tv->data;
    if (ctx->swipe.obj == tv) cancel(ctx);
    if (d.tv_state != OE_UI_TILE_IDLE) { d.tv_user = false; d.tv_target = 0.0f; finish(ctx, tv); }
    int dc = col - d.tv_col, dr = row - d.tv_row;
    if (dc == 0 && dr == 0) return true;
    bool adjacent = (abs(dc) + abs(dr)) == 1;
    if (!animate || !adjacent) {
        d.tv_col = col;
        d.tv_row = row;
        ctx->layout_dirty = true;
        oe_ui_invalidate(ctx, tv);
        return true;
    }
    d.tv_axis   = dc ? 1 : 2;
    d.tv_to_col = col;
    d.tv_to_row = row;
    d.tv_user   = false;
    d.anim_vel  = 0.0f;
    const int len = axis_len(tv);
    d.tv_target = (float)((dc + dr) * len);
    begin_swipe(ctx, tv);
    // The incoming tile is the target: a programmatic move may go where a swipe cannot
    oe_ui_swipe_t &sw = ctx->swipe;
    if (sw.obj == tv) {
        sw.dir    = (int8_t)(dc + dr);
        sw.has_in = true;
        sw.in_col = col;
        sw.in_row = row;
    }
    d.tv_state = OE_UI_TILE_SETTLE;
    ctx->moving_tile = tv;
    set_offset(ctx, tv, (dc + dr) * 0.01f); // Starts the motion (and aims plain mode)
    return true;
}
