// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Private helpers of the composite widgets (oe_ui_compose.h): layout boxes, state pools keyed by
// the owner object, and the part hooks / app reports that go through ctx->compose_ops.
#include "oe_ui_compose.h"
#include "oe_ui.h"

#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

namespace oe_compose {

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

// State per composite, released by a delete listener (registered on first use), so a recycled
// pool slot never inherits a dead widget's state. T must start with `oe_ui_obj_t *owner`.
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
    T *take(oe_ui_ctx_t *ctx, oe_ui_obj_t *owner, void (*on_delete)(oe_ui_obj_t *)) {
        if (!listening) listening = oe_ui_add_delete_listener(on_delete);
        if (T *t = find(owner)) return t;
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

// on_event form of an internal handler (no ops installed): user_data is its arg
template <oe_ui_compose_cb_t CB>
static void native_ev(const oe_ui_event_t *e) { CB(e->target, e->code, e->user_data); }

// Hook a part's events (NULL cb unhooks it)
template <oe_ui_compose_cb_t CB>
static inline void hook(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, void *arg) {
    if (!o) return;
    if (ctx->compose_ops && ctx->compose_ops->set_cb) ctx->compose_ops->set_cb(ctx, o, CB, arg);
    else oe_ui_set_event_cb(o, native_ev<CB>, arg);
}
static inline void unhook(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) {
    if (!o) return;
    if (ctx->compose_ops && ctx->compose_ops->set_cb) ctx->compose_ops->set_cb(ctx, o, NULL, NULL);
    else oe_ui_set_event_cb(o, NULL, NULL);
}

// Report code on owner to the app (target: the part it happened on)
static inline void emit(oe_ui_ctx_t *ctx, oe_ui_obj_t *owner, oe_ui_obj_t *target, oe_ui_event_code_t code) {
    if (!owner || !owner->in_use) return;
    if (ctx->compose_ops && ctx->compose_ops->emit) { ctx->compose_ops->emit(ctx, owner, target, code); return; }
    if (!owner->on_event) return;
    oe_ui_event_t ev = {};
    ev.code      = code;
    ev.target    = target ? target : owner;
    ev.x         = owner->abs_x;
    ev.y         = owner->abs_y;
    ev.user_data = owner->user_data;
    owner->on_event(&ev);
}

} // namespace oe_compose
