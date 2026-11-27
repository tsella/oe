// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe_ui_compose menu (lv_menu in oe_lvgl_compat).
//
// Parts: menu (CARD) -> [header row: back button, title] [main box: one visible page at a time].
// Pages are scroll containers created hidden in the main box; set_page shows one and pushes the
// previous one on a history stack, the back button pops it. Containers and sections stack in a
// page's column; sections size themselves to their rows. Changing page reports
// OE_UI_EV_VALUE_CHANGED on the menu; a back button tap is reported on the menu as
// OE_UI_EV_CLICKED with the button as target, so oe_ui_menu_back_is_root() works in a menu
// handler. Page changes are instant.
#include "oe_ui_compose_priv.h"

#include <stdio.h>

using namespace oe_compose;

namespace {

constexpr int16_t kHeaderH = 44;
constexpr int16_t kContH   = 44;
constexpr int    kHistory  = 8;

struct menu_t {
    oe_ui_obj_t *owner;
    oe_ui_ctx_t *ctx;
    oe_ui_obj_t *header, *back, *title, *main;
    oe_ui_obj_t *cur;
    oe_ui_obj_t *hist[kHistory];
    uint8_t      n_hist;
    bool         root_back;
};
EXT_RAM_BSS_ATTR pool<menu_t, 4> s_menu;

void on_delete(oe_ui_obj_t *o) {
    s_menu.release(o);
    for (auto &m : s_menu.e) { // A deleted page leaves the history and the main slot
        if (!m.owner) continue;
        if (m.cur == o) m.cur = NULL;
        uint8_t k = 0;
        for (uint8_t i = 0; i < m.n_hist; i++) if (m.hist[i] != o) m.hist[k++] = m.hist[i];
        m.n_hist = k;
    }
}

menu_t *get(const oe_ui_obj_t *menu) { return s_menu.find(menu); }

// The menu that owns page / container `o` (pages live in the menu's main box)
menu_t *owner_of(const oe_ui_obj_t *o) {
    for (const oe_ui_obj_t *p = o; p; p = p->parent)
        if (menu_t *m = get(p)) return m;
    return NULL;
}

void refit(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) { // Sections grow with their rows
    for (oe_ui_obj_t *p = o; p && p->type == OE_UI_TYPE_CARD && p->layout == OE_UI_LAYOUT_FLEX_COL && p->style.has_bg; p = p->parent)
        oe_ui_set_size(ctx, p, p->w, column_fit_h(p));
}

void update_header(oe_ui_ctx_t *ctx, menu_t *m) {
    if (!m->header) return;
    bool show_back = m->n_hist > 0 || (m->root_back && m->cur);
    oe_ui_set_visible(ctx, m->back, show_back);
    oe_ui_label_set_text(ctx, m->title, m->cur ? m->cur->data.text : "");
    ctx->layout_dirty = true;
    oe_ui_invalidate(ctx, m->header);
}

void show(oe_ui_ctx_t *ctx, menu_t *m, oe_ui_obj_t *page) {
    if (m->cur == page) return;
    if (m->cur) oe_ui_set_visible(ctx, m->cur, false);
    m->cur = page;
    if (page) {
        page->data.scroll_y = 0.0f;
        oe_ui_set_visible(ctx, page, true);
    }
    update_header(ctx, m);
    emit(ctx, m->owner, m->owner, OE_UI_EV_VALUE_CHANGED);
}

void on_back(oe_ui_obj_t *btn, oe_ui_event_code_t code, void *arg) {
    if (code != OE_UI_EV_CLICKED) return;
    oe_ui_obj_t *menu = (oe_ui_obj_t *)arg;
    menu_t *m = get(menu);
    if (!m) return;
    oe_ui_ctx_t *ctx = m->ctx;
    if (m->n_hist > 0) {
        oe_ui_obj_t *prev = m->hist[--m->n_hist];
        show(ctx, m, prev);
    }
    if (menu->in_use && btn->in_use) emit(ctx, menu, btn, OE_UI_EV_CLICKED);
}

void on_load_page(oe_ui_obj_t *obj, oe_ui_event_code_t code, void *arg) {
    if (code != OE_UI_EV_CLICKED || !obj->in_use) return;
    oe_ui_obj_t *page = (oe_ui_obj_t *)arg;
    menu_t *m = page && page->in_use ? owner_of(page) : NULL;
    if (m) oe_ui_menu_load_page(m->ctx, page);
}

} // namespace

oe_ui_obj_t *oe_ui_menu_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    if (!ctx || !parent) return NULL;
    oe_ui_obj_t *menu = oe_ui_card_create(ctx, parent, 300, 320);
    if (!menu) return NULL;
    menu->layout      = OE_UI_LAYOUT_FLEX_COL;
    menu->align_main  = OE_UI_ALIGN_START;
    menu->align_cross = OE_UI_ALIGN_CENTER;
    menu->style.pad_x = 8;
    menu->style.pad_y = 6;
    menu->style.gap   = 4;
    menu->flags      |= OE_UI_FLAG_CLIP_CHILD;
    menu_t *m = s_menu.take(ctx, menu, on_delete);
    if (!m) { oe_ui_obj_delete(ctx, menu); return NULL; }
    m->ctx    = ctx;
    m->header = box(ctx, menu, inner_w(menu), kHeaderH, OE_UI_LAYOUT_FLEX_ROW, 6);
    m->main   = box(ctx, menu, inner_w(menu), (int16_t)(inner_h(menu) - kHeaderH - menu->style.gap), OE_UI_LAYOUT_NONE, 0);
    if (!m->header || !m->main) { oe_ui_obj_delete(ctx, menu); return NULL; }
    m->back = oe_ui_button_create(ctx, m->header, "<", 44, 36);
    if (m->back) {
        m->back->style.bg_color     = ctx->theme.bg_card_elevated;
        m->back->style.border_width = 0;
        m->back->style.text_color   = ctx->theme.text_primary;
        hook<on_back>(ctx, m->back, menu);
        oe_ui_set_visible(ctx, m->back, false);
    }
    m->title = oe_ui_label_create(ctx, m->header, "");
    if (m->title) {
        oe_ui_set_size(ctx, m->title, (int16_t)(m->header->w - 50), kHeaderH);
        m->title->style.font       = &oe_font_ui_20;
        m->title->style.text_align = OE_UI_TEXT_AUTO;
    }
    return menu;
}

oe_ui_obj_t *oe_ui_menu_page_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, const char *title) {
    menu_t *m = get(menu);
    if (!ctx || !m) return NULL;
    oe_ui_obj_t *pg = oe_ui_scroll_create(ctx, m->main, m->main->w, m->main->h);
    if (!pg) return NULL;
    pg->style.pad_x = 0;
    pg->style.pad_y = 0;
    pg->style.gap   = 6;
    snprintf(pg->data.text, sizeof(pg->data.text), "%s", title ? title : "");
    oe_ui_set_visible(ctx, pg, false);
    return pg;
}

void oe_ui_menu_set_page_title(oe_ui_ctx_t *ctx, oe_ui_obj_t *page, const char *title) {
    if (!ctx || !page) return;
    snprintf(page->data.text, sizeof(page->data.text), "%s", title ? title : "");
    menu_t *m = owner_of(page);
    if (m && m->cur == page) update_header(ctx, m);
}

oe_ui_obj_t *oe_ui_menu_cont_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    if (!ctx || !parent) return NULL;
    oe_ui_obj_t *c = box(ctx, parent, inner_w(parent), kContH, OE_UI_LAYOUT_FLEX_ROW, 8);
    if (!c) return NULL;
    c->style.pad_x = 10;
    refit(ctx, parent);
    return c;
}

oe_ui_obj_t *oe_ui_menu_section_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    if (!ctx || !parent) return NULL;
    oe_ui_obj_t *s = oe_ui_card_create(ctx, parent, inner_w(parent), 8);
    if (!s) return NULL;
    s->layout          = OE_UI_LAYOUT_FLEX_COL;
    s->align_main      = OE_UI_ALIGN_START;
    s->align_cross     = OE_UI_ALIGN_CENTER;
    s->style.bg_color  = ctx->theme.bg_card_elevated;
    s->style.border_width = 0;
    s->style.radius    = 10;
    s->style.pad_x     = 0;
    s->style.pad_y     = 4;
    s->style.gap       = 0;
    return s;
}

oe_ui_obj_t *oe_ui_menu_separator_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    if (!ctx || !parent) return NULL;
    oe_ui_obj_t *s = oe_ui_card_create(ctx, parent, inner_w(parent), 1);
    if (!s) return NULL;
    s->style.bg_color     = ctx->theme.border;
    s->style.border_width = 0;
    s->style.radius       = 0;
    s->style.pad_x = s->style.pad_y = 0;
    refit(ctx, parent);
    return s;
}

void oe_ui_menu_set_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, oe_ui_obj_t *page) {
    menu_t *m = get(menu);
    if (!ctx || !m || page == m->cur) return;
    if (m->cur && page) { // History: drop the oldest when full
        if (m->n_hist == kHistory) { memmove(m->hist, m->hist + 1, sizeof(m->hist[0]) * (kHistory - 1)); m->n_hist--; }
        m->hist[m->n_hist++] = m->cur;
    } else if (!page) {
        m->n_hist = 0;
    }
    show(ctx, m, page);
}

void oe_ui_menu_set_root_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, oe_ui_obj_t *page) {
    menu_t *m = get(menu);
    if (!ctx || !m) return;
    m->n_hist = 0;
    show(ctx, m, page);
}

void oe_ui_menu_load_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *page) {
    if (!ctx || !page || !page->in_use) return;
    menu_t *m = owner_of(page);
    if (m && page->parent == m->main && page->type == OE_UI_TYPE_SCROLL) oe_ui_menu_set_page(ctx, m->owner, page);
}

void oe_ui_menu_set_load_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_obj_t *page) {
    if (!ctx || !obj) return;
    obj->flags |= OE_UI_FLAG_CLICKABLE;
    if (page) hook<on_load_page>(ctx, obj, page);
    else unhook(ctx, obj);
}

void oe_ui_menu_clear_history(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu) {
    menu_t *m = get(menu);
    if (!m || !ctx) return;
    m->n_hist = 0;
    update_header(ctx, m);
}

void oe_ui_menu_set_root_back(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, bool en) {
    menu_t *m = get(menu);
    if (!m || !ctx) return;
    m->root_back = en;
    update_header(ctx, m);
}

oe_ui_obj_t *oe_ui_menu_current(oe_ui_obj_t *menu)     { menu_t *m = get(menu); return m ? m->cur : NULL; }
oe_ui_obj_t *oe_ui_menu_header(oe_ui_obj_t *menu)      { menu_t *m = get(menu); return m ? m->header : NULL; }
oe_ui_obj_t *oe_ui_menu_back_button(oe_ui_obj_t *menu) { menu_t *m = get(menu); return m ? m->back : NULL; }

bool oe_ui_menu_back_is_root(oe_ui_obj_t *menu, const oe_ui_obj_t *obj) {
    menu_t *m = get(menu);
    return m && obj == m->back && m->n_hist == 0;
}
