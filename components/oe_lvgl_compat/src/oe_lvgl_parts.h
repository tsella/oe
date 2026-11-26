#pragma once
// Private helpers for widgets the shim builds from oe_ui parts (LVGL Pro parity Phase 2 M5/M6:
// list, msgbox, menu, tabview). Each such widget keeps a little state in a fixed pool keyed by the
// owner object; an entry is free again once its owner is deleted (pool slot reused or id changed),
// so no delete hook is needed.
#include "oe_lvgl_compat.h"

namespace oe_parts {

// A transparent layout box: no background, border or padding
static inline oe_ui_obj_t *box(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h,
                               oe_ui_layout_t layout, int8_t gap) {
    oe_ui_obj_t *b = oe_ui_card_create(ctx, parent, w, h);
    if (!b) return NULL;
    b->style.has_bg       = false;
    b->style.border_width = 0;
    b->style.radius       = 0;
    b->style.pad_x = b->style.pad_y = 0;
    b->style.gap   = gap;
    b->layout      = layout;
    b->align_main  = OE_UI_ALIGN_START;
    b->align_cross = OE_UI_ALIGN_CENTER;
    return b;
}

static inline int16_t inner_w(const oe_ui_obj_t *o) { return (int16_t)(o->w - 2 * o->style.pad_x); }
static inline int16_t inner_h(const oe_ui_obj_t *o) { return (int16_t)(o->h - 2 * o->style.pad_y); }

// Height of a flex column that fits its visible children (pads + children + gaps)
static inline int16_t column_fit_h(const oe_ui_obj_t *o) {
    int h = 2 * o->style.pad_y, n = 0;
    for (uint8_t i = 0; i < o->child_count; i++) {
        const oe_ui_obj_t *c = o->children[i];
        if (!c->in_use || (c->flags & OE_UI_FLAG_HIDDEN)) continue;
        h += c->h + (n ? o->style.gap : 0);
        n++;
    }
    return (int16_t)h;
}

// Entries are released by a delete listener (registered on first use), so a recycled pool slot
// never inherits a dead widget's state. T must start with `oe_ui_obj_t *owner`.
template <typename T, int N>
struct pool {
    T e[N];
    bool listening;
    T *find(const oe_ui_obj_t *owner) {
        if (!owner) return nullptr;
        for (int i = 0; i < N; i++)
            if (e[i].owner == owner) return &e[i];
        return nullptr;
    }
    T *take(oe_ui_obj_t *owner, void (*on_delete)(lv_obj_t *)) {
        if (!listening) { listening = oe_lvgl_add_delete_listener(on_delete); }
        if (T *t = find(owner)) return t;
        oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
        for (int i = 0; i < N; i++) {
            // Also free: owners that died without a delete (a re-initialised context)
            const oe_ui_obj_t *o = e[i].owner;
            bool live = o && ctx && o >= ctx->pool && o < ctx->pool + OE_UI_MAX_OBJECTS && o->in_use;
            if (live) continue;
            memset(&e[i], 0, sizeof(T));
            e[i].owner = owner;
            return &e[i];
        }
        return nullptr;
    }
    void release(const oe_ui_obj_t *obj) {
        for (int i = 0; i < N; i++)
            if (e[i].owner == obj) memset(&e[i], 0, sizeof(T));
    }
};

} // namespace oe_parts
