// LVGL Pro parity Phase 2, M5: lv_menu (LVGL 8 and 9).
//
// Parts: menu (CARD) -> [header row: back button, title] [main box: one visible page at a time].
// Pages are scroll containers created hidden in the main box; lv_menu_set_page shows one and
// pushes the previous one on a history stack, the back button pops it. Containers and sections
// stack in a page's column; sections size themselves to their rows. Changing page sends
// LV_EVENT_VALUE_CHANGED to the menu; a back button click is forwarded to the menu as
// LV_EVENT_CLICKED with the button as target (LVGL bubbles it), so lv_menu_back_button_is_root()
// works in a menu callback. Page changes are instant, as in LVGL.
#include "oe_lvgl_parts.h"

using namespace oe_parts;

namespace {

constexpr int16_t kHeaderH = 44;
constexpr int16_t kContH   = 44;
constexpr int    kHistory  = 8;

struct menu_t {
    oe_ui_obj_t *owner;
    oe_ui_obj_t *header, *back, *title, *main;
    oe_ui_obj_t *cur;
    oe_ui_obj_t *hist[kHistory];
    uint8_t      n_hist;
    bool         root_back;   // LV_MENU_ROOT_BACK_BUTTON_ENABLED
};
EXT_RAM_BSS_ATTR pool<menu_t, 4> s_menu;

void on_delete(lv_obj_t *o) {
    s_menu.release(o);
    for (auto &m : s_menu.e) { // A deleted page leaves the history and the main slot
        if (!m.owner) continue;
        if (m.cur == o) m.cur = NULL;
        uint8_t k = 0;
        for (uint8_t i = 0; i < m.n_hist; i++) if (m.hist[i] != o) m.hist[k++] = m.hist[i];
        m.n_hist = k;
    }
}

menu_t *get(const lv_obj_t *menu) { return s_menu.find(menu); }

// The menu that owns page / container `o` (pages live in the menu's main box)
menu_t *owner_of(const lv_obj_t *o) {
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
    lv_obj_send_event(m->owner, LV_EVENT_VALUE_CHANGED, NULL);
}

void on_back(lv_obj_t *btn, lv_event_code_t code, void *arg) {
    if (code != LV_EVENT_CLICKED) return;
    oe_ui_obj_t *menu = (oe_ui_obj_t *)arg;
    menu_t *m = get(menu);
    if (!m) return;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (m->n_hist > 0) {
        oe_ui_obj_t *prev = m->hist[--m->n_hist];
        show(ctx, m, prev);
    }
    if (menu->in_use && btn->in_use) oe_lvgl_send_event_from(menu, btn, LV_EVENT_CLICKED, NULL);
}

void on_load_page(lv_obj_t *obj, lv_event_code_t code, void *arg) {
    if (code != LV_EVENT_CLICKED) return;
    oe_ui_obj_t *page = (oe_ui_obj_t *)arg;
    if (!page || !page->in_use) return;
    menu_t *m = owner_of(page);
    if (m && obj->in_use && page->parent == m->main && page->type == OE_UI_TYPE_SCROLL) {
        lv_menu_set_page(m->owner, page);
    }
}

} // namespace

lv_obj_t *lv_menu_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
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
    menu_t *m = s_menu.take(menu, on_delete);
    if (!m) { oe_ui_obj_delete(ctx, menu); return NULL; }
    m->header = box(ctx, menu, inner_w(menu), kHeaderH, OE_UI_LAYOUT_FLEX_ROW, 6);
    m->main   = box(ctx, menu, inner_w(menu), (int16_t)(inner_h(menu) - kHeaderH - menu->style.gap), OE_UI_LAYOUT_NONE, 0);
    if (!m->header || !m->main) { oe_ui_obj_delete(ctx, menu); return NULL; }
    m->back = oe_ui_button_create(ctx, m->header, "<", 44, 36);
    if (m->back) {
        m->back->style.bg_color     = ctx->theme.bg_card_elevated;
        m->back->style.border_width = 0;
        m->back->style.text_color   = ctx->theme.text_primary;
        oe_lvgl_set_internal_cb(m->back, on_back, menu);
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

lv_obj_t *lv_menu_page_create(lv_obj_t *menu, const char *title) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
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

void lv_menu_set_page_title(lv_obj_t *page, const char *title) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !page) return;
    snprintf(page->data.text, sizeof(page->data.text), "%s", title ? title : "");
    menu_t *m = owner_of(page);
    if (m && m->cur == page) update_header(ctx, m);
}

lv_obj_t *lv_menu_cont_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !parent) return NULL;
    oe_ui_obj_t *c = box(ctx, parent, inner_w(parent), kContH, OE_UI_LAYOUT_FLEX_ROW, 8);
    if (!c) return NULL;
    c->style.pad_x = 10;
    refit(ctx, parent);
    return c;
}

lv_obj_t *lv_menu_section_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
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

lv_obj_t *lv_menu_separator_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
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

void lv_menu_set_page(lv_obj_t *menu, lv_obj_t *page) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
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

void lv_menu_set_load_page_event(lv_obj_t *menu, lv_obj_t *obj, lv_obj_t *page) {
    (void)menu;
    if (!obj) return;
    obj->flags |= OE_UI_FLAG_CLICKABLE;
    oe_lvgl_set_internal_cb(obj, page ? on_load_page : NULL, page);
}

// Round 466 px panel: there is no room for LVGL's side-by-side sidebar. The sidebar page becomes
// the root page of the stack instead (deviation, documented).
void lv_menu_set_sidebar_page(lv_obj_t *menu, lv_obj_t *page) {
    menu_t *m = get(menu);
    if (!m) return;
    m->n_hist = 0;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) show(ctx, m, page);
}

void lv_menu_clear_history(lv_obj_t *menu) {
    menu_t *m = get(menu);
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!m || !ctx) return;
    m->n_hist = 0;
    update_header(ctx, m);
}

void lv_menu_set_mode_root_back_button(lv_obj_t *menu, lv_menu_mode_root_back_button_t mode) {
    menu_t *m = get(menu);
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!m || !ctx) return;
    m->root_back = mode == LV_MENU_ROOT_BACK_BUTTON_ENABLED;
    update_header(ctx, m);
}

void lv_menu_set_mode_header(lv_obj_t *menu, lv_menu_mode_header_t mode) { (void)menu; (void)mode; }

lv_obj_t *lv_menu_get_cur_main_page(lv_obj_t *menu)    { menu_t *m = get(menu); return m ? m->cur : NULL; }
lv_obj_t *lv_menu_get_cur_sidebar_page(lv_obj_t *menu) { (void)menu; return NULL; }
lv_obj_t *lv_menu_get_main_header(lv_obj_t *menu)      { menu_t *m = get(menu); return m ? m->header : NULL; }
lv_obj_t *lv_menu_get_main_header_back_button(lv_obj_t *menu) { menu_t *m = get(menu); return m ? m->back : NULL; }
lv_obj_t *lv_menu_get_sidebar_header(lv_obj_t *menu)   { (void)menu; return NULL; }
lv_obj_t *lv_menu_get_sidebar_header_back_button(lv_obj_t *menu) { (void)menu; return NULL; }

bool lv_menu_back_button_is_root(lv_obj_t *menu, lv_obj_t *obj) {
    menu_t *m = get(menu);
    return m && obj == m->back && m->n_hist == 0;
}
