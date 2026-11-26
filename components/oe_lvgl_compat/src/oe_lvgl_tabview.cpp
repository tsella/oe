// LVGL Pro parity Phase 2, M6: lv_tabview (LVGL 8 and 9).
//
// Parts: tabview (CARD, flex column) -> tab bar (row of buttons; the active one is checked) and
// content (a tileview with one scrollable page per tab, on one row). Swiping the content or
// tapping a button changes tab; both send LV_EVENT_VALUE_CHANGED to the tabview, programmatic
// lv_tabview_set_active does not. The bar sits on top or at the bottom; LVGL's left / right bars
// fall back to top / bottom on the round panel.
#include "oe_lvgl_parts.h"

using namespace oe_parts;

namespace {

constexpr int16_t kBarH = 48;

struct tabs_t {
    oe_ui_obj_t *owner;
    oe_ui_obj_t *bar, *content;
    uint8_t      count;
    lv_dir_t     pos;
    int16_t      bar_size;
};
EXT_RAM_BSS_ATTR pool<tabs_t, 4> s_tabs;

void on_delete(lv_obj_t *o) { s_tabs.release(o); }
tabs_t *get(const lv_obj_t *tv) { return s_tabs.find(tv); }

void mark_active(oe_ui_ctx_t *ctx, tabs_t *t) {
    const int active = t->content->data.tv_col;
    for (uint8_t i = 0; i < t->bar->child_count; i++) {
        oe_ui_obj_t *b = t->bar->children[i];
        bool on = i == active;
        if (((b->state & OE_UI_STATE_CHECKED) != 0) == on) continue;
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
    bool bottom = t->pos == LV_DIR_BOTTOM || t->pos == LV_DIR_RIGHT;
    if ((tv->children[0] == t->bar) == bottom) { tv->children[0] = bottom ? t->content : t->bar; tv->children[1] = bottom ? t->bar : t->content; }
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

void on_button(lv_obj_t *btn, lv_event_code_t code, void *arg) {
    if (code != LV_EVENT_CLICKED) return;
    oe_ui_obj_t *tv = (oe_ui_obj_t *)arg;
    tabs_t *t = get(tv);
    if (!t) return;
    for (uint8_t i = 0; i < t->bar->child_count; i++) {
        if (t->bar->children[i] != btn) continue;
        if (i == lv_tabview_get_tab_active(tv)) return;
        lv_tabview_set_active(tv, i, LV_ANIM_ON);
        lv_obj_send_event(tv, LV_EVENT_VALUE_CHANGED, NULL);
        return;
    }
}

void on_content(lv_obj_t *content, lv_event_code_t code, void *arg) { // A swipe changed the page
    if (code != LV_EVENT_VALUE_CHANGED) return;
    (void)content;
    oe_ui_obj_t *tv = (oe_ui_obj_t *)arg;
    tabs_t *t = get(tv);
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!t || !ctx) return;
    mark_active(ctx, t);
    lv_obj_send_event(tv, LV_EVENT_VALUE_CHANGED, NULL);
}

} // namespace

lv_obj_t *oe_lv_tabview_create1(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return NULL;
    int16_t w = parent ? parent->w : ctx->dirty.width, h = parent ? parent->h : ctx->dirty.height;
    oe_ui_obj_t *tv = oe_ui_card_create(ctx, parent, w, h); // LVGL: fills its parent
    if (!tv) return NULL;
    tv->layout        = OE_UI_LAYOUT_FLEX_COL;
    tv->align_main    = OE_UI_ALIGN_START;
    tv->align_cross   = OE_UI_ALIGN_CENTER;
    tv->style.pad_x   = tv->style.pad_y = 0;
    tv->style.gap     = 0;
    tv->style.has_bg  = false;
    tv->style.border_width = 0;
    tv->flags        |= OE_UI_FLAG_CLIP_CHILD;
    tabs_t *t = s_tabs.take(tv, on_delete);
    if (!t) { oe_ui_obj_delete(ctx, tv); return NULL; }
    t->pos = LV_DIR_TOP;
    t->bar = box(ctx, tv, w, kBarH, OE_UI_LAYOUT_FLEX_ROW, 0);
    t->content = oe_ui_tileview_create(ctx, tv, w, (int16_t)(h - kBarH));
    if (!t->bar || !t->content) { oe_ui_obj_delete(ctx, tv); return NULL; }
    t->bar->style.has_bg   = true;
    t->bar->style.bg_color = ctx->theme.bg_card;
    t->bar->align_main     = OE_UI_ALIGN_CENTER;
    oe_lvgl_set_internal_cb(t->content, on_content, tv);
    return tv;
}

lv_obj_t *oe_lv_tabview_create3(lv_obj_t *parent, lv_dir_t tab_pos, int32_t tab_size) {
    lv_obj_t *tv = oe_lv_tabview_create1(parent);
    tabs_t *t = get(tv);
    if (!t) return tv;
    t->pos = tab_pos;
    t->bar_size = (int16_t)tab_size;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    relayout(ctx, tv, t);
    return tv;
}

lv_obj_t *lv_tabview_add_tab(lv_obj_t *tv, const char *name) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    tabs_t *t = get(tv);
    if (!ctx || !t) return NULL;
    oe_ui_obj_t *pg = oe_ui_tileview_add_tile(ctx, t->content, t->count, 0, LV_DIR_HOR, true);
    if (!pg) return NULL;
    pg->style.pad_x = pg->style.pad_y = 0;
    oe_ui_obj_t *b = oe_ui_button_create(ctx, t->bar, name ? name : "", 60, (int16_t)(t->bar->h - 8));
    if (!b) { oe_ui_obj_delete(ctx, pg); return NULL; }
    b->style.border_width = 0;
    b->style.radius       = 10;
    b->style.bg_color     = t->bar->style.bg_color;
    b->style.text_color   = ctx->theme.text_muted;
    oe_lvgl_set_internal_cb(b, on_button, tv);
    t->count++;
    relayout(ctx, tv, t);
    mark_active(ctx, t);
    return pg;
}

void lv_tabview_rename_tab(lv_obj_t *tv, uint32_t idx, const char *new_name) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    tabs_t *t = get(tv);
    if (!ctx || !t || idx >= t->bar->child_count) return;
    oe_ui_label_set_text(ctx, t->bar->children[idx], new_name ? new_name : "");
}

void lv_tabview_set_active(lv_obj_t *tv, uint32_t idx, lv_anim_enable_t anim) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    tabs_t *t = get(tv);
    if (!ctx || !t || idx >= t->count) return;
    oe_ui_tileview_set_tile(ctx, t->content, (uint8_t)idx, 0, anim == LV_ANIM_ON);
    // The bar follows at once (an animated move ends on idx)
    for (uint8_t i = 0; i < t->bar->child_count; i++) {
        oe_ui_obj_t *b = t->bar->children[i];
        bool on = i == idx;
        if (on) b->state |= OE_UI_STATE_CHECKED;
        else b->state &= (uint16_t)~OE_UI_STATE_CHECKED;
        b->style.bg_color   = on ? ctx->theme.primary : t->bar->style.bg_color;
        b->style.text_color = on ? oe_ui_rgb(0, 0, 0) : ctx->theme.text_muted;
        oe_ui_invalidate(ctx, b);
    }
}

uint32_t lv_tabview_get_tab_active(lv_obj_t *tv) {
    tabs_t *t = get(tv);
    if (!t) return 0;
    const oe_ui_data_t &d = t->content->data;
    return (uint32_t)(d.tv_state == OE_UI_TILE_SETTLE && d.tv_target != 0.0f ? d.tv_to_col : d.tv_col);
}
uint32_t  lv_tabview_get_tab_count(lv_obj_t *tv) { tabs_t *t = get(tv); return t ? t->count : 0; }
lv_obj_t *lv_tabview_get_content(lv_obj_t *tv)   { tabs_t *t = get(tv); return t ? t->content : NULL; }
lv_obj_t *lv_tabview_get_tab_bar(lv_obj_t *tv)   { tabs_t *t = get(tv); return t ? t->bar : NULL; }

void lv_tabview_set_tab_bar_position(lv_obj_t *tv, lv_dir_t dir) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    tabs_t *t = get(tv);
    if (!ctx || !t) return;
    t->pos = dir;
    relayout(ctx, tv, t);
}

void lv_tabview_set_tab_bar_size(lv_obj_t *tv, int32_t size) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    tabs_t *t = get(tv);
    if (!ctx || !t) return;
    t->bar_size = (int16_t)size;
    relayout(ctx, tv, t);
}
