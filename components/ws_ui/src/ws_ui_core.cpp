#include "ws_ui_core.h"

#include <string.h>
#include <math.h>
#include <stdlib.h>

static constexpr int16_t DRAG_THRESH_PX     = 10;
static constexpr int64_t LONG_PRESS_US      = 550000LL;
static constexpr int64_t DOUBLE_CLICK_US    = 360000LL;

ws_ui_theme_t ws_ui_theme_amoled_dark(void) {
    ws_ui_theme_t t = {};
    t.bg_canvas        = ws_ui_rgb(0, 0, 0);          // Pure OLED 0 mW black
    t.bg_card          = ws_ui_hex(0x0F172A);         // Slate 900
    t.bg_card_elevated = ws_ui_hex(0x1E293B);         // Slate 800
    t.border           = ws_ui_hex(0x334155);         // Slate 700
    t.primary          = ws_ui_hex(0x38BDF8);         // Sky 400
    t.secondary        = ws_ui_hex(0x818CF8);         // Indigo 400
    t.success          = ws_ui_hex(0x34D399);         // Emerald 400
    t.warning          = ws_ui_hex(0xF59E0B);         // Amber 500
    t.danger           = ws_ui_hex(0xEF4444);         // Red 500
    t.text_primary     = ws_ui_hex(0xF8FAFC);         // Slate 50
    t.text_muted       = ws_ui_hex(0x94A3B8);         // Slate 400
    t.track            = ws_ui_hex(0x1E293B);
    return t;
}

ws_ui_theme_t ws_ui_theme_high_contrast(void) {
    ws_ui_theme_t t = ws_ui_theme_amoled_dark();
    t.bg_card          = ws_ui_rgb(0, 0, 0);
    t.border           = ws_ui_hex(0xE2E8F0);
    t.primary          = ws_ui_hex(0xFACC15);
    t.text_primary     = ws_ui_rgb(255, 255, 255);
    return t;
}

void ws_ui_ctx_init(ws_ui_ctx_t *ctx, int16_t width, int16_t height) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->theme = ws_ui_theme_amoled_dark();
    ws_dirty_init(&ctx->dirty, width, height);
    ctx->layout_dirty = true;
}

void ws_ui_set_theme(ws_ui_ctx_t *ctx, const ws_ui_theme_t *theme) {
    if (!ctx || !theme) return;
    ctx->theme = *theme;
    ws_ui_invalidate_all(ctx);
}

static bool is_obj_visible(const ws_ui_obj_t *obj) {
    return obj && obj->in_use && (obj->flags & WS_UI_FLAG_VISIBLE) && !(obj->flags & WS_UI_FLAG_HIDDEN);
}

static bool is_obj_enabled(const ws_ui_obj_t *obj) {
    return obj && !(obj->state & WS_UI_STATE_DISABLED);
}

static ws_gfx_rect_t obj_screen_rect(const ws_ui_obj_t *obj) {
    ws_gfx_rect_t r = {
        (int16_t)(obj->abs_x - 2),
        (int16_t)(obj->abs_y - 2),
        (int16_t)(obj->abs_x + obj->w + 1),
        (int16_t)(obj->abs_y + obj->h + 1),
    };
    return r;
}

static bool obj_in_active_screen(const ws_ui_ctx_t *ctx, const ws_ui_obj_t *obj) {
    if (!ctx || !ctx->active_screen || !obj) return false;
    const ws_ui_obj_t *p = obj;
    while (p) {
        if (p == ctx->active_screen) return true;
        p = p->parent;
    }
    return false;
}

void ws_ui_invalidate(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj) {
    if (!ctx || !obj || !obj->in_use) return;
    obj->dirty = true;
    if (!obj_in_active_screen(ctx, obj)) return;

    if (obj->type == WS_UI_TYPE_SCREEN) {
        ws_dirty_mark_full(&ctx->dirty);
        return;
    }
    if (obj->has_prev_bounds) {
        ws_dirty_mark(&ctx->dirty, obj->prev_bounds.x0, obj->prev_bounds.y0,
                      obj->prev_bounds.x1, obj->prev_bounds.y1);
    }
    ws_gfx_rect_t cur = obj_screen_rect(obj);
    ws_dirty_mark(&ctx->dirty, cur.x0, cur.y0, cur.x1, cur.y1);
}

void ws_ui_invalidate_all(ws_ui_ctx_t *ctx) {
    if (!ctx) return;
    ws_dirty_mark_full(&ctx->dirty);
}

ws_ui_obj_t *ws_ui_obj_alloc(ws_ui_ctx_t *ctx, ws_ui_type_t type, ws_ui_obj_t *parent) {
    if (!ctx) return NULL;
    ws_ui_obj_t *slot = NULL;
    uint16_t idx = 0;
    for (uint16_t i = 0; i < WS_UI_MAX_OBJECTS; i++) {
        if (!ctx->pool[i].in_use) {
            slot = &ctx->pool[i];
            idx  = i;
            break;
        }
    }
    if (!slot) return NULL;

    memset(slot, 0, sizeof(*slot));
    slot->in_use        = true;
    slot->id            = (uint16_t)(idx + 1);
    slot->type          = type;
    slot->flags         = WS_UI_FLAG_VISIBLE;
    slot->style.opacity = 255;
    slot->style.text_color   = ctx->theme.text_primary;
    slot->style.accent_color = ctx->theme.primary;
    slot->style.track_color  = ctx->theme.track;
    slot->style.border_color = ctx->theme.border;
    slot->parent        = parent;
    slot->dirty         = true;

    if (parent) {
        if (parent->child_count < WS_UI_MAX_CHILDREN) {
            parent->children[parent->child_count++] = slot;
        }
        ctx->layout_dirty = true;
    }
    return slot;
}

void ws_ui_obj_delete(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj) {
    if (!ctx || !obj || !obj->in_use) return;
    ws_ui_invalidate(ctx, obj);

    // Cancel any active animations or pointer capture referencing this widget
    for (int i = 0; i < WS_UI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].target == obj) {
            ctx->anims[i].active = false;
        }
    }
    if (ctx->captured_obj == obj) {
        ctx->captured_obj = NULL;
        ctx->ptr_state    = WS_UI_PTR_IDLE;
    }
    if (ctx->scroll_obj == obj) ctx->scroll_obj = NULL;
    if (ctx->last_click_obj == obj) ctx->last_click_obj = NULL;

    // Delete children recursively
    while (obj->child_count > 0) {
        ws_ui_obj_delete(ctx, obj->children[obj->child_count - 1]);
    }

    // Detach from parent
    if (obj->parent) {
        ws_ui_obj_t *p = obj->parent;
        for (uint8_t i = 0; i < p->child_count; i++) {
            if (p->children[i] == obj) {
                for (uint8_t j = i; j + 1 < p->child_count; j++) {
                    p->children[j] = p->children[j + 1];
                }
                p->child_count--;
                break;
            }
        }
        ctx->layout_dirty = true;
    }
    if (ctx->active_screen == obj) ctx->active_screen = NULL;
    obj->in_use = false;
}

void ws_ui_screen_load(ws_ui_ctx_t *ctx, ws_ui_obj_t *screen) {
    if (!ctx || !screen) return;
    ctx->active_screen = screen;
    ctx->captured_obj  = NULL;
    ctx->scroll_obj    = NULL;
    ctx->ptr_state     = WS_UI_PTR_IDLE;
    ctx->layout_dirty  = true;
    ws_ui_update_layout(ctx);
    ws_ui_invalidate_all(ctx);
}

void ws_ui_set_pos(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int16_t x, int16_t y) {
    if (!ctx || !obj) return;
    if (obj->x == x && obj->y == y) return;
    ws_ui_invalidate(ctx, obj);
    obj->x = x;
    obj->y = y;
    ctx->layout_dirty = true;
}

void ws_ui_set_size(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int16_t w, int16_t h) {
    if (!ctx || !obj) return;
    if (obj->w == w && obj->h == h) return;
    ws_ui_invalidate(ctx, obj);
    obj->w = w;
    obj->h = h;
    ctx->layout_dirty = true;
}

void ws_ui_set_visible(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, bool visible) {
    if (!ctx || !obj) return;
    bool cur = is_obj_visible(obj);
    if (cur == visible) return;
    ws_ui_invalidate(ctx, obj);
    if (visible) {
        obj->flags |= WS_UI_FLAG_VISIBLE;
        obj->flags &= (uint16_t)~WS_UI_FLAG_HIDDEN;
    } else {
        obj->flags |= WS_UI_FLAG_HIDDEN;
        obj->flags &= (uint16_t)~WS_UI_FLAG_VISIBLE;
        if (ctx->captured_obj == obj) {
            obj->state &= (uint16_t)~WS_UI_STATE_PRESSED;
            ctx->captured_obj = NULL;
            ctx->ptr_state    = WS_UI_PTR_IDLE;
        }
    }
    ctx->layout_dirty = true;
    ws_ui_invalidate(ctx, obj);
}

void ws_ui_set_enabled(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, bool enabled) {
    if (!ctx || !obj) return;
    bool cur = is_obj_enabled(obj);
    if (cur == enabled) return;
    if (enabled) obj->state &= (uint16_t)~WS_UI_STATE_DISABLED;
    else obj->state |= WS_UI_STATE_DISABLED;
    ws_ui_invalidate(ctx, obj);
}

void ws_ui_set_layout(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj,
                      ws_ui_layout_t layout, ws_ui_align_t main_align,
                      ws_ui_align_t cross_align, int8_t gap) {
    if (!ctx || !obj) return;
    obj->layout      = layout;
    obj->align_main  = main_align;
    obj->align_cross = cross_align;
    obj->style.gap   = gap;
    ctx->layout_dirty = true;
}

void ws_ui_set_padding(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int8_t pad_x, int8_t pad_y) {
    if (!ctx || !obj) return;
    obj->style.pad_x  = pad_x;
    obj->style.pad_y  = pad_y;
    ctx->layout_dirty = true;
}

void ws_ui_set_event_cb(ws_ui_obj_t *obj, ws_ui_event_cb_t cb, void *user_data) {
    if (!obj) return;
    obj->on_event  = cb;
    obj->user_data = user_data;
}

// ============================================================================
// Recursive Flex Layout & Absolute Coordinate Solver
// ============================================================================
static void layout_node(ws_ui_ctx_t *ctx, ws_ui_obj_t *node, int16_t origin_x, int16_t origin_y) {
    if (!node || !node->in_use) return;

    int16_t new_abs_x = (int16_t)(origin_x + node->x);
    int16_t new_abs_y = (int16_t)(origin_y + node->y);
    bool moved = (!node->has_prev_bounds || new_abs_x != node->abs_x || new_abs_y != node->abs_y);
    if (moved && node->has_prev_bounds && node->type != WS_UI_TYPE_SCREEN) {
        ws_dirty_mark(&ctx->dirty, node->prev_bounds.x0, node->prev_bounds.y0,
                      node->prev_bounds.x1, node->prev_bounds.y1);
    }
    node->abs_x = new_abs_x;
    node->abs_y = new_abs_y;

    const int16_t pad_x = node->style.pad_x;
    const int16_t pad_y = node->style.pad_y;
    const int16_t gap   = node->style.gap;
    const int16_t inner_w = (int16_t)(node->w - 2 * pad_x);
    const int16_t inner_h = (int16_t)(node->h - 2 * pad_y);

    // Count visible non-overlay children participating in flex flow
    int vis_count = 0;
    int total_main = 0;
    for (uint8_t i = 0; i < node->child_count; i++) {
        ws_ui_obj_t *ch = node->children[i];
        if (!is_obj_visible(ch)) continue;
        if (ch->type == WS_UI_TYPE_TOAST || ch->type == WS_UI_TYPE_MODAL) continue;
        vis_count++;
        total_main += (node->layout == WS_UI_LAYOUT_FLEX_COL) ? ch->h : ch->w;
    }
    if (vis_count > 1) total_main += (vis_count - 1) * gap;

    int16_t scroll_off = (node->type == WS_UI_TYPE_SCROLL) ? (int16_t)roundf(node->data.scroll_y) : 0;

    if (node->layout == WS_UI_LAYOUT_FLEX_COL) {
        int16_t cursor_y = pad_y;
        int16_t eff_gap  = gap;
        if (node->align_main == WS_UI_ALIGN_CENTER && total_main < inner_h) {
            cursor_y = (int16_t)(pad_y + (inner_h - total_main) / 2);
        } else if (node->align_main == WS_UI_ALIGN_END && total_main < inner_h) {
            cursor_y = (int16_t)(pad_y + (inner_h - total_main));
        } else if (node->align_main == WS_UI_ALIGN_SPACE_BETWEEN && vis_count > 1 && total_main < inner_h) {
            eff_gap = (int16_t)(gap + (inner_h - total_main) / (vis_count - 1));
        }

        for (uint8_t i = 0; i < node->child_count; i++) {
            ws_ui_obj_t *ch = node->children[i];
            if (!is_obj_visible(ch)) continue;
            if (ch->type == WS_UI_TYPE_TOAST || ch->type == WS_UI_TYPE_MODAL) {
                layout_node(ctx, ch, node->abs_x, node->abs_y);
                continue;
            }
            int16_t cx = pad_x;
            if (node->align_cross == WS_UI_ALIGN_CENTER) cx = (int16_t)(pad_x + (inner_w - ch->w) / 2);
            else if (node->align_cross == WS_UI_ALIGN_END) cx = (int16_t)(pad_x + (inner_w - ch->w));

            ch->x = cx;
            ch->y = cursor_y;
            layout_node(ctx, ch, node->abs_x, (int16_t)(node->abs_y - scroll_off));
            cursor_y = (int16_t)(cursor_y + ch->h + eff_gap);
        }
        if (node->type == WS_UI_TYPE_SCROLL) {
            node->data.content_h = (int16_t)(cursor_y + pad_y - eff_gap);
            if (node->data.content_h < node->h) node->data.content_h = node->h;
        }
    } else if (node->layout == WS_UI_LAYOUT_FLEX_ROW) {
        int16_t cursor_x = pad_x;
        int16_t eff_gap  = gap;
        if (node->align_main == WS_UI_ALIGN_CENTER && total_main < inner_w) {
            cursor_x = (int16_t)(pad_x + (inner_w - total_main) / 2);
        } else if (node->align_main == WS_UI_ALIGN_END && total_main < inner_w) {
            cursor_x = (int16_t)(pad_x + (inner_w - total_main));
        } else if (node->align_main == WS_UI_ALIGN_SPACE_BETWEEN && vis_count > 1 && total_main < inner_w) {
            eff_gap = (int16_t)(gap + (inner_w - total_main) / (vis_count - 1));
        }

        for (uint8_t i = 0; i < node->child_count; i++) {
            ws_ui_obj_t *ch = node->children[i];
            if (!is_obj_visible(ch)) continue;
            if (ch->type == WS_UI_TYPE_TOAST || ch->type == WS_UI_TYPE_MODAL) {
                layout_node(ctx, ch, node->abs_x, node->abs_y);
                continue;
            }
            int16_t cy = pad_y;
            if (node->align_cross == WS_UI_ALIGN_CENTER) cy = (int16_t)(pad_y + (inner_h - ch->h) / 2);
            else if (node->align_cross == WS_UI_ALIGN_END) cy = (int16_t)(pad_y + (inner_h - ch->h));

            ch->x = cursor_x;
            ch->y = cy;
            layout_node(ctx, ch, node->abs_x, (int16_t)(node->abs_y - scroll_off));
            cursor_x = (int16_t)(cursor_x + ch->w + eff_gap);
        }
    } else {
        int16_t max_bot = node->h;
        for (uint8_t i = 0; i < node->child_count; i++) {
            ws_ui_obj_t *ch = node->children[i];
            if (!is_obj_visible(ch)) continue;
            int16_t off = (ch->type == WS_UI_TYPE_TOAST || ch->type == WS_UI_TYPE_MODAL) ? 0 : scroll_off;
            layout_node(ctx, ch, node->abs_x, (int16_t)(node->abs_y - off));
            int16_t bot = (int16_t)(ch->y + ch->h + pad_y);
            if (bot > max_bot) max_bot = bot;
        }
        if (node->type == WS_UI_TYPE_SCROLL) {
            node->data.content_h = max_bot;
        }
    }

    node->prev_bounds     = obj_screen_rect(node);
    node->has_prev_bounds = true;
    if (moved && node->type != WS_UI_TYPE_SCREEN) {
        ws_dirty_mark(&ctx->dirty, node->prev_bounds.x0, node->prev_bounds.y0,
                      node->prev_bounds.x1, node->prev_bounds.y1);
    }
}

void ws_ui_update_layout(ws_ui_ctx_t *ctx) {
    if (!ctx || !ctx->active_screen || !ctx->layout_dirty) return;
    ctx->layout_dirty = false;
    layout_node(ctx, ctx->active_screen, 0, 0);
}

// ============================================================================
// Modal-Aware Hit Testing (Top-Most Z-Order + Clip Bounds)
// ============================================================================
static bool pt_in_rect(int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t rw, int16_t rh) {
    return (x >= rx && x < rx + rw && y >= ry && y < ry + rh);
}

static ws_ui_obj_t *hit_test_node(ws_ui_obj_t *node, int16_t x, int16_t y,
                                  const ws_gfx_rect_t *clip, bool *modal_blocked) {
    if (!is_obj_visible(node)) return NULL;

    // Respect clip region of any enclosing scroll container
    ws_gfx_rect_t cur_clip = *clip;
    if (node->flags & WS_UI_FLAG_CLIP_CHILD) {
        int16_t nx0 = node->abs_x, ny0 = node->abs_y;
        int16_t nx1 = (int16_t)(node->abs_x + node->w - 1);
        int16_t ny1 = (int16_t)(node->abs_y + node->h - 1);
        if (nx0 > cur_clip.x0) cur_clip.x0 = nx0;
        if (ny0 > cur_clip.y0) cur_clip.y0 = ny0;
        if (nx1 < cur_clip.x1) cur_clip.x1 = nx1;
        if (ny1 < cur_clip.y1) cur_clip.y1 = ny1;
    }

    // Search children in reverse paint order (top-most first)
    for (int i = (int)node->child_count - 1; i >= 0; i--) {
        ws_ui_obj_t *ch = node->children[i];
        if (!is_obj_visible(ch)) continue;

        bool is_modal = (ch->flags & WS_UI_FLAG_MODAL_TRAP) != 0;
        ws_ui_obj_t *hit = hit_test_node(ch, x, y, is_modal ? clip : &cur_clip, modal_blocked);
        if (hit) return hit;

        // INV-U5: Visible modal traps ALL pointer hits so background widgets can never be clicked!
        if (is_modal) {
            if (modal_blocked) *modal_blocked = true;
            return ch;
        }
    }

    if ((node->flags & (WS_UI_FLAG_CLICKABLE | WS_UI_FLAG_DRAGGABLE)) && is_obj_enabled(node)) {
        if (x >= clip->x0 && x <= clip->x1 && y >= clip->y0 && y <= clip->y1 &&
            pt_in_rect(x, y, node->abs_x, node->abs_y, node->w, node->h)) {
            return node;
        }
    }
    return NULL;
}

ws_ui_obj_t *ws_ui_hit_test(ws_ui_ctx_t *ctx, int16_t x, int16_t y) {
    if (!ctx || !ctx->active_screen) return NULL;
    ws_ui_update_layout(ctx);
    ws_gfx_rect_t full = { 0, 0, (int16_t)(ctx->dirty.width - 1), (int16_t)(ctx->dirty.height - 1) };
    bool blocked = false;
    return hit_test_node(ctx->active_screen, x, y, &full, &blocked);
}

// ============================================================================
// Event Dispatch & Interactive Value Mapping
// ============================================================================
static void dispatch_ev(ws_ui_obj_t *obj, ws_ui_event_code_t code, int32_t val, int16_t x, int16_t y) {
    if (!obj || !obj->on_event) return;
    ws_ui_event_t ev = {};
    ev.code      = code;
    ev.target    = obj;
    ev.value     = val;
    ev.x         = x;
    ev.y         = y;
    ev.user_data = obj->user_data;
    obj->on_event(&ev);
}

static ws_ui_obj_t *find_enclosing_scroll(ws_ui_obj_t *obj) {
    ws_ui_obj_t *p = obj;
    while (p) {
        if (p->type == WS_UI_TYPE_SCROLL && is_obj_visible(p)) return p;
        p = p->parent;
    }
    return NULL;
}

static void update_slider_from_x(ws_ui_ctx_t *ctx, ws_ui_obj_t *s, int16_t tx) {
    int16_t pad = 12;
    int16_t span = (int16_t)(s->w - 2 * pad);
    if (span < 4) span = 4;
    float frac = (float)(tx - (s->abs_x + pad)) / (float)span;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    int32_t nv = s->data.min_val + (int32_t)roundf(frac * (float)(s->data.max_val - s->data.min_val));
    if (nv != s->data.value) {
        s->data.value    = nv;
        s->data.anim_val = (float)nv;
        ws_ui_invalidate(ctx, s);
        dispatch_ev(s, WS_UI_EV_VALUE_CHANGED, nv, tx, s->abs_y);
    }
}

static void update_arc_from_pt(ws_ui_ctx_t *ctx, ws_ui_obj_t *a, int16_t tx, int16_t ty) {
    float cx = (float)a->abs_x + (float)a->w * 0.5f;
    float cy = (float)a->abs_y + (float)a->h * 0.5f;
    float dx = (float)tx - cx;
    float dy = (float)ty - cy;
    if (dx * dx + dy * dy < 64.0f) return; // Ignore dead center jitter

    // Angle where 0 deg = 12 o'clock, increasing clockwise [0..360)
    float deg = atan2f(dx, -dy) * 57.2957795f;
    if (deg < 0.0f) deg += 360.0f;

    float s_deg = (float)a->data.arc_start_deg;
    float sweep = (float)(a->data.arc_end_deg - a->data.arc_start_deg);
    if (sweep <= 1.0f) return;

    float rel = deg - s_deg;
    while (rel < 0.0f) rel += 360.0f;
    while (rel >= 360.0f) rel -= 360.0f;
    // Snap dead zone to nearest endpoint
    if (rel > sweep) {
        float dead = 360.0f - sweep;
        rel = (rel - sweep < dead * 0.5f) ? sweep : 0.0f;
    }

    float frac = rel / sweep;
    int32_t nv = a->data.min_val + (int32_t)roundf(frac * (float)(a->data.max_val - a->data.min_val));
    if (nv != a->data.value) {
        a->data.value    = nv;
        a->data.anim_val = (float)nv;
        ws_ui_invalidate(ctx, a);
        dispatch_ev(a, WS_UI_EV_VALUE_CHANGED, nv, tx, ty);
    }
}

// ============================================================================
// Explicit Pointer Capture & Gesture FSM (SM-7: INV-U1..U5)
// ============================================================================
bool ws_ui_process_input(ws_ui_ctx_t *ctx, const ws_touch_sample_t *tp, int64_t now_us) {
    if (!ctx || !tp || !ctx->active_screen) return false;
    ws_ui_update_layout(ctx);

    if (tp->just_pressed) {
        ws_ui_obj_t *hit = ws_ui_hit_test(ctx, tp->x, tp->y);
        ctx->press_x          = tp->x;
        ctx->press_y          = tp->y;
        ctx->press_t_us       = now_us;
        ctx->long_press_fired = false;
        ctx->captured_obj     = hit;
        ctx->scroll_obj       = find_enclosing_scroll(hit);

        if (hit) {
            hit->state |= WS_UI_STATE_PRESSED;
            ws_ui_invalidate(ctx, hit);
            dispatch_ev(hit, WS_UI_EV_PRESSED, hit->data.value, tp->x, tp->y);

            if (hit->type == WS_UI_TYPE_SLIDER) {
                ctx->ptr_state = WS_UI_PTR_DRAGGING;
                update_slider_from_x(ctx, hit, tp->x);
            } else if (hit->type == WS_UI_TYPE_ARC) {
                ctx->ptr_state = WS_UI_PTR_DRAGGING;
                update_arc_from_pt(ctx, hit, tp->x, tp->y);
            } else if (hit->type == WS_UI_TYPE_SCROLL) {
                ctx->ptr_state = WS_UI_PTR_SCROLLING;
                ctx->scroll_obj = hit;
                hit->data.scroll_vy = 0.0f;
            } else {
                ctx->ptr_state = WS_UI_PTR_PRESSED;
            }
        } else {
            ctx->ptr_state = WS_UI_PTR_IDLE;
        }
    } else if (tp->pressed) {
        if (ctx->ptr_state == WS_UI_PTR_PRESSED && ctx->captured_obj) {
            int16_t ddx = (int16_t)abs(tp->x - ctx->press_x);
            int16_t ddy = (int16_t)abs(tp->y - ctx->press_y);

            // INV-U2: Hand off vertical drag (> 10 px) to enclosing scroll container cleanly!
            if (ddy > DRAG_THRESH_PX && ctx->scroll_obj) {
                ctx->captured_obj->state &= (uint16_t)~WS_UI_STATE_PRESSED;
                ws_ui_invalidate(ctx, ctx->captured_obj);
                ctx->captured_obj          = NULL;
                ctx->ptr_state             = WS_UI_PTR_SCROLLING;
                ctx->scroll_obj->data.scroll_vy = 0.0f;
            } else if (ddx > DRAG_THRESH_PX || ddy > DRAG_THRESH_PX) {
                // Dragged off target -> clear visual PRESSED state immediately (INV-U1)
                bool inside = pt_in_rect(tp->x, tp->y,
                                         ctx->captured_obj->abs_x, ctx->captured_obj->abs_y,
                                         ctx->captured_obj->w, ctx->captured_obj->h);
                bool was_p = (ctx->captured_obj->state & WS_UI_STATE_PRESSED) != 0;
                if (inside != was_p) {
                    if (inside) ctx->captured_obj->state |= WS_UI_STATE_PRESSED;
                    else ctx->captured_obj->state &= (uint16_t)~WS_UI_STATE_PRESSED;
                    ws_ui_invalidate(ctx, ctx->captured_obj);
                }
            } else if (!ctx->long_press_fired && (now_us - ctx->press_t_us >= LONG_PRESS_US)) {
                // INV-U3: Fire LONG_PRESSED once and suppress CLICKED on lift
                ctx->long_press_fired = true;
                dispatch_ev(ctx->captured_obj, WS_UI_EV_LONG_PRESSED,
                            ctx->captured_obj->data.value, tp->x, tp->y);
            }
        } else if (ctx->ptr_state == WS_UI_PTR_DRAGGING && ctx->captured_obj) {
            if (ctx->captured_obj->type == WS_UI_TYPE_SLIDER) {
                update_slider_from_x(ctx, ctx->captured_obj, tp->x);
            } else if (ctx->captured_obj->type == WS_UI_TYPE_ARC) {
                update_arc_from_pt(ctx, ctx->captured_obj, tp->x, tp->y);
            }
        } else if (ctx->ptr_state == WS_UI_PTR_SCROLLING && ctx->scroll_obj) {
            ws_ui_obj_t *sc = ctx->scroll_obj;
            float max_s = (float)(sc->data.content_h - sc->h);
            if (max_s < 0.0f) max_s = 0.0f;
            float delta = -(float)tp->dy;
            // Rubber-band resistance past edges
            if ((sc->data.scroll_y < 0.0f && delta < 0.0f) ||
                (sc->data.scroll_y > max_s && delta > 0.0f)) {
                delta *= 0.35f;
            }
            if (delta != 0.0f) {
                sc->data.scroll_y += delta;
                ctx->layout_dirty = true;
                ws_ui_invalidate(ctx, sc);
                dispatch_ev(sc, WS_UI_EV_SCROLL, (int32_t)sc->data.scroll_y, tp->x, tp->y);
            }
        }
    } else if (tp->just_released) {
        if (ctx->ptr_state == WS_UI_PTR_SCROLLING && ctx->scroll_obj) {
            ctx->scroll_obj->data.scroll_vy = -tp->vy;
        } else if (ctx->captured_obj) {
            ws_ui_obj_t *obj = ctx->captured_obj;
            // INV-U1: Always clear PRESSED on captured target!
            if (obj->state & WS_UI_STATE_PRESSED) {
                obj->state &= (uint16_t)~WS_UI_STATE_PRESSED;
                ws_ui_invalidate(ctx, obj);
            }
            dispatch_ev(obj, WS_UI_EV_RELEASED, obj->data.value, tp->x, tp->y);

            bool inside = pt_in_rect(tp->x, tp->y, obj->abs_x, obj->abs_y, obj->w, obj->h);
            if (ctx->ptr_state == WS_UI_PTR_PRESSED && inside && !ctx->long_press_fired) {
                // Toggle interactive checked widgets automatically
                if (obj->type == WS_UI_TYPE_SWITCH || obj->type == WS_UI_TYPE_CHECKBOX) {
                    bool next = !(obj->state & WS_UI_STATE_CHECKED);
                    ws_ui_switch_set_checked(ctx, obj, next, true);
                    dispatch_ev(obj, WS_UI_EV_VALUE_CHANGED, next ? 1 : 0, tp->x, tp->y);
                }

                // Double-click detection
                if (ctx->last_click_obj == obj && (now_us - ctx->last_click_us) <= DOUBLE_CLICK_US) {
                    dispatch_ev(obj, WS_UI_EV_DOUBLE_CLICKED, obj->data.value, tp->x, tp->y);
                    ctx->last_click_obj = NULL;
                } else {
                    ctx->last_click_obj = obj;
                    ctx->last_click_us  = now_us;
                }
                dispatch_ev(obj, WS_UI_EV_CLICKED, obj->data.value, tp->x, tp->y);
            }
        }

        ctx->captured_obj = NULL;
        ctx->scroll_obj   = NULL;
        ctx->ptr_state    = WS_UI_PTR_IDLE;
    }

    return ws_dirty_is_dirty(&ctx->dirty);
}

// ============================================================================
// Property Tween, Spring & Inertial Scroll Animation Engine (INV-U4)
// ============================================================================
bool ws_ui_anim_start(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, float *field_ptr,
                      float from_val, float to_val, int64_t now_us, int64_t dur_us,
                      ws_ui_anim_ease_t ease) {
    if (!ctx || !obj || !field_ptr) return false;
    if (dur_us <= 0) {
        *field_ptr = to_val;
        ws_ui_invalidate(ctx, obj);
        return true;
    }

    // Reuse existing slot targeting the same field if present
    int slot = -1;
    for (int i = 0; i < WS_UI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].field_ptr == field_ptr) {
            slot = i;
            break;
        }
        if (!ctx->anims[i].active && slot < 0) slot = i;
    }
    if (slot < 0) {
        *field_ptr = to_val;
        ws_ui_invalidate(ctx, obj);
        return false;
    }

    ws_ui_anim_t *a = &ctx->anims[slot];
    a->active    = true;
    a->target    = obj;
    a->field_ptr = field_ptr;
    a->start_val = from_val;
    a->end_val   = to_val;
    a->start_us  = now_us;
    a->dur_us    = dur_us;
    a->ease      = ease;
    *field_ptr   = from_val;
    ws_ui_invalidate(ctx, obj);
    return true;
}

bool ws_ui_tick_anims(ws_ui_ctx_t *ctx, int64_t now_us, float dt_s) {
    if (!ctx || !ctx->active_screen) return false;
    if (dt_s <= 0.0f) dt_s = 0.016f;
    if (dt_s > 0.05f) dt_s = 0.05f;

    bool any_active = false;

    // 1. Explicit property tweens
    for (int i = 0; i < WS_UI_MAX_ANIMS; i++) {
        ws_ui_anim_t *a = &ctx->anims[i];
        if (!a->active) continue;
        float t = (float)(now_us - a->start_us) / (float)a->dur_us;
        if (t >= 1.0f) {
            *a->field_ptr = a->end_val;
            a->active     = false;
        } else {
            if (t < 0.0f) t = 0.0f;
            float e = t;
            if (a->ease == WS_UI_ANIM_EASE_OUT) {
                float inv = 1.0f - t;
                e = 1.0f - inv * inv * inv;
            }
            *a->field_ptr = a->start_val + (a->end_val - a->start_val) * e;
            any_active = true;
        }
        ws_ui_invalidate(ctx, a->target);
    }

    // 2. Built-in widget springs (Switch thumb, Bar smooth fill, Scroll inertia, Toast auto-hide)
    for (int i = 0; i < WS_UI_MAX_OBJECTS; i++) {
        ws_ui_obj_t *o = &ctx->pool[i];
        if (!is_obj_visible(o) || !obj_in_active_screen(ctx, o)) continue;

        if (o->type == WS_UI_TYPE_SWITCH || o->type == WS_UI_TYPE_BAR) {
            float target = (o->type == WS_UI_TYPE_SWITCH)
                               ? ((o->state & WS_UI_STATE_CHECKED) ? 1.0f : 0.0f)
                               : (float)o->data.value;
            float diff = target - o->data.anim_val;
            float tol  = (o->type == WS_UI_TYPE_SWITCH) ? 0.005f : 0.05f;
            if (fabsf(diff) > tol || fabsf(o->data.anim_vel) > tol) {
                // Critically damped spring
                float acc = 260.0f * diff - 28.0f * o->data.anim_vel;
                o->data.anim_vel += acc * dt_s;
                o->data.anim_val += o->data.anim_vel * dt_s;
                if (fabsf(target - o->data.anim_val) <= tol && fabsf(o->data.anim_vel) <= tol * 4.0f) {
                    o->data.anim_val = target;
                    o->data.anim_vel = 0.0f;
                } else {
                    any_active = true;
                }
                ws_ui_invalidate(ctx, o);
            }
        } else if (o->type == WS_UI_TYPE_SCROLL && ctx->scroll_obj != o) {
            float max_s = (float)(o->data.content_h - o->h);
            if (max_s < 0.0f) max_s = 0.0f;

            if (o->data.scroll_y < 0.0f || o->data.scroll_y > max_s) {
                float target = (o->data.scroll_y < 0.0f) ? 0.0f : max_s;
                float diff = target - o->data.scroll_y;
                o->data.scroll_y += diff * (1.0f - expf(-16.0f * dt_s));
                o->data.scroll_vy = 0.0f;
                if (fabsf(target - o->data.scroll_y) < 0.5f) {
                    o->data.scroll_y = target;
                } else {
                    any_active = true;
                }
                ctx->layout_dirty = true;
                ws_ui_invalidate(ctx, o);
            } else if (fabsf(o->data.scroll_vy) > 12.0f) {
                o->data.scroll_y  += o->data.scroll_vy * dt_s;
                o->data.scroll_vy *= expf(-6.5f * dt_s);
                if (o->data.scroll_y < -24.0f) { o->data.scroll_y = -24.0f; o->data.scroll_vy = 0.0f; }
                if (o->data.scroll_y > max_s + 24.0f) { o->data.scroll_y = max_s + 24.0f; o->data.scroll_vy = 0.0f; }
                ctx->layout_dirty = true;
                ws_ui_invalidate(ctx, o);
                any_active = true;
            } else {
                o->data.scroll_vy = 0.0f;
            }
        } else if (o->type == WS_UI_TYPE_TOAST && o->data.expire_us > 0) {
            if (now_us >= o->data.expire_us) {
                o->data.expire_us = 0;
                ws_ui_set_visible(ctx, o, false);
                dispatch_ev(o, WS_UI_EV_DISMISSED, 0, o->abs_x, o->abs_y);
            }
        }
    }

    if (ctx->layout_dirty) {
        ws_ui_update_layout(ctx);
    }
    return any_active || ws_dirty_is_dirty(&ctx->dirty);
}
