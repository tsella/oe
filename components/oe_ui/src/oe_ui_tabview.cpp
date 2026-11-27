// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe_ui_compose tab view (lv_tabview in oe_lvgl_compat).
//
// Parts: tabview (CARD, flex column) -> tab bar (row of buttons; the active one is checked) and
// content (a tileview with one scrollable page per tab, on one row). Swiping the content or
// tapping a button changes tab; both report OE_UI_EV_VALUE_CHANGED on the tabview, a
// programmatic set_active does not. The bar sits on top or at the bottom.
#include "oe_ui_compose_priv.h"

using namespace oe_compose;

namespace {

constexpr int16_t kBarH = 48;

struct tabs_t {
    oe_ui_obj_t *owner;
    oe_ui_ctx_t *ctx;
    oe_ui_obj_t *bar, *content;
    uint8_t      count;
    bool         bottom;
    int16_t      bar_size;
};
EXT_RAM_BSS_ATTR pool<tabs_t, 4> s_tabs;

void on_delete(oe_ui_obj_t *o) { s_tabs.release(o); }
tabs_t *get(const oe_ui_obj_t *tv) { return s_tabs.find(tv); }

void paint_buttons(oe_ui_ctx_t *ctx, tabs_t *t, int active, bool only_changed) {
    for (uint8_t i = 0; i < t->bar->child_count; i++) {
        oe_ui_obj_t *b = t->bar->children[i];
        bool on = i == active;
        if (only_changed && ((b->state & OE_UI_STATE_CHECKED) != 0) == on) continue;
        if (on) b->state |= OE_UI_STATE_CHECKED;
        else b->state &= (uint16_t)~OE_UI_STATE_CHECKED;
        b->style.bg_color   = on ? ctx->theme.primary : t->bar->style.bg_color;
        b->style.text_color = on ? oe_ui_rgb(0, 0, 0) : ctx->theme.text_muted;
        oe_ui_invalidate(ctx, b);
    }
}

void relayout(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, tabs_t *t) {
    const int16_t w = tv->w, h = tv->h;
    const int16_t bar = (int16_t)(t->bar_size > 0 ? t->bar_size : kBarH);
    oe_ui_set_size(ctx, t->bar, w, bar);
    // Bottom bar: content first
    if ((tv->children[0] == t->bar) == t->bottom) {
        tv->children[0] = t->bottom ? t->content : t->bar;
        tv->children[1] = t->bottom ? t->bar : t->content;
    }
    const int16_t ch = (int16_t)(h - bar);
    if (t->content->w != w || t->content->h != ch) {
        oe_ui_set_size(ctx, t->content, w, ch);
        for (uint8_t i = 0; i < t->content->child_count; i++) { // Pages follow the content size
            oe_ui_obj_t *pg = t->content->children[i];
            oe_ui_set_size(ctx, pg, w, ch);
            pg->x = (int16_t)(pg->data.min_val * w);
        }
    }
    const uint8_t n = t->bar->child_count;
    for (uint8_t i = 0; i < n; i++) oe_ui_set_size(ctx, t->bar->children[i], (int16_t)(w / n), (int16_t)(bar - 8));
    ctx->layout_dirty = true;
    oe_ui_invalidate(ctx, tv);
}

void on_button(oe_ui_obj_t *btn, oe_ui_event_code_t code, void *arg) {
    if (code != OE_UI_EV_CLICKED) return;
    oe_ui_obj_t *tv = (oe_ui_obj_t *)arg;
    tabs_t *t = get(tv);
    if (!t) return;
    oe_ui_ctx_t *ctx = t->ctx;
    for (uint8_t i = 0; i < t->bar->child_count; i++) {
        if (t->bar->children[i] != btn) continue;
        if (i == oe_ui_tabview_active(tv)) return;
        oe_ui_tabview_set_active(ctx, tv, i, true);
        emit(ctx, tv, tv, OE_UI_EV_VALUE_CHANGED);
        return;
    }
}

void on_content(oe_ui_obj_t *content, oe_ui_event_code_t code, void *arg) { // A swipe changed the page
    if (code != OE_UI_EV_VALUE_CHANGED) return;
    (void)content;
    oe_ui_obj_t *tv = (oe_ui_obj_t *)arg;
    tabs_t *t = get(tv);
    if (!t) return;
    oe_ui_ctx_t *ctx = t->ctx;
    paint_buttons(ctx, t, t->content->data.tv_col, true);
    emit(ctx, tv, tv, OE_UI_EV_VALUE_CHANGED);
}

} // namespace

oe_ui_obj_t *oe_ui_tabview_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    if (!ctx) return NULL;
    int16_t w = parent ? parent->w : ctx->dirty.width, h = parent ? parent->h : ctx->dirty.height;
    oe_ui_obj_t *tv = oe_ui_card_create(ctx, parent, w, h); // Fills its parent
    if (!tv) return NULL;
    tv->layout        = OE_UI_LAYOUT_FLEX_COL;
    tv->align_main    = OE_UI_ALIGN_START;
    tv->align_cross   = OE_UI_ALIGN_CENTER;
    tv->style.pad_x   = tv->style.pad_y = 0;
    tv->style.gap     = 0;
    tv->style.has_bg  = false;
    tv->style.border_width = 0;
    tv->flags        |= OE_UI_FLAG_CLIP_CHILD;
    tabs_t *t = s_tabs.take(ctx, tv, on_delete);
    if (!t) { oe_ui_obj_delete(ctx, tv); return NULL; }
    t->ctx = ctx;
    t->bar = box(ctx, tv, w, kBarH, OE_UI_LAYOUT_FLEX_ROW, 0);
    t->content = oe_ui_tileview_create(ctx, tv, w, (int16_t)(h - kBarH));
    if (!t->bar || !t->content) { oe_ui_obj_delete(ctx, tv); return NULL; }
    t->bar->style.has_bg   = true;
    t->bar->style.bg_color = ctx->theme.bg_card;
    t->bar->align_main     = OE_UI_ALIGN_CENTER;
    hook<on_content>(ctx, t->content, tv);
    return tv;
}

oe_ui_obj_t *oe_ui_tabview_add_tab(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, const char *name) {
    tabs_t *t = get(tv);
    if (!ctx || !t) return NULL;
    oe_ui_obj_t *pg = oe_ui_tileview_add_tile(ctx, t->content, t->count, 0, OE_UI_DIR_HOR, true);
    if (!pg) return NULL;
    pg->style.pad_x = pg->style.pad_y = 0;
    oe_ui_obj_t *b = oe_ui_button_create(ctx, t->bar, name ? name : "", 60, (int16_t)(t->bar->h - 8));
    if (!b) { oe_ui_obj_delete(ctx, pg); return NULL; }
    b->style.border_width = 0;
    b->style.radius       = 10;
    b->style.bg_color     = t->bar->style.bg_color;
    b->style.text_color   = ctx->theme.text_muted;
    hook<on_button>(ctx, b, tv);
    t->count++;
    relayout(ctx, tv, t);
    paint_buttons(ctx, t, t->content->data.tv_col, true);
    return pg;
}

void oe_ui_tabview_rename_tab(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint32_t idx, const char *name) {
    tabs_t *t = get(tv);
    if (!ctx || !t || idx >= t->bar->child_count) return;
    oe_ui_label_set_text(ctx, t->bar->children[idx], name ? name : "");
}

void oe_ui_tabview_set_active(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint32_t idx, bool animate) {
    tabs_t *t = get(tv);
    if (!ctx || !t || idx >= t->count) return;
    oe_ui_tileview_set_tile(ctx, t->content, (uint8_t)idx, 0, animate);
    paint_buttons(ctx, t, (int)idx, false); // The bar follows at once (an animated move ends on idx)
}

uint32_t oe_ui_tabview_active(oe_ui_obj_t *tv) {
    tabs_t *t = get(tv);
    if (!t) return 0;
    const oe_ui_data_t &d = t->content->data;
    return (uint32_t)(d.tv_state == OE_UI_TILE_SETTLE && d.tv_target != 0.0f ? d.tv_to_col : d.tv_col);
}
uint32_t     oe_ui_tabview_count(oe_ui_obj_t *tv)   { tabs_t *t = get(tv); return t ? t->count : 0; }
oe_ui_obj_t *oe_ui_tabview_content(oe_ui_obj_t *tv) { tabs_t *t = get(tv); return t ? t->content : NULL; }
oe_ui_obj_t *oe_ui_tabview_bar(oe_ui_obj_t *tv)     { tabs_t *t = get(tv); return t ? t->bar : NULL; }

void oe_ui_tabview_set_bar_bottom(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, bool bottom) {
    tabs_t *t = get(tv);
    if (!ctx || !t) return;
    t->bottom = bottom;
    relayout(ctx, tv, t);
}

void oe_ui_tabview_set_bar_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, int32_t size) {
    tabs_t *t = get(tv);
    if (!ctx || !t) return;
    t->bar_size = (int16_t)size;
    relayout(ctx, tv, t);
}
