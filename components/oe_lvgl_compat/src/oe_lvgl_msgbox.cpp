// LVGL Pro parity Phase 2, M5: lv_msgbox (LVGL 9 builder API and the LVGL 8 one-call form).
//
// Parts: msgbox (MODAL over the active screen when the parent is NULL, else a CARD in the
// parent) -> [header row: title, header buttons] [content column: text lines] [footer row:
// buttons]. Text wraps at word boundaries into one label per line. The box sizes itself to its
// parts and stays centred. LVGL 8 footer clicks send LV_EVENT_VALUE_CHANGED to the msgbox with
// lv_msgbox_get_active_btn() set.
#include "oe_lvgl_parts.h"

using namespace oe_parts;

namespace {

constexpr int16_t kW        = 300;
constexpr int16_t kHeaderH  = 40;
constexpr int16_t kFooterH  = 44;
constexpr int16_t kLineH    = 24;
constexpr int16_t kPad      = 14;
constexpr uint16_t kNoBtn   = 0xFFFF;

struct mb_t {
    oe_ui_obj_t *owner;
    oe_ui_obj_t *header, *title, *content, *footer, *close_btn;
    uint16_t     active;   // LVGL 8: last footer button clicked
    bool         v8;
};
EXT_RAM_BSS_ATTR pool<mb_t, 4> s_mb;

void on_delete(lv_obj_t *o) { s_mb.release(o); }

mb_t *get(lv_obj_t *mb) { return s_mb.find(mb); }

void fit(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb) {
    mb_t *m = get(mb);
    if (!m) return;
    if (m->content) oe_ui_set_size(ctx, m->content, m->content->w, column_fit_h(m->content));
    int16_t h = column_fit_h(mb);
    oe_ui_set_size(ctx, mb, mb->w, h);
    if (mb->type == OE_UI_TYPE_MODAL) { // Centred on the screen; the backdrop repaints with it
        oe_ui_set_pos(ctx, mb, (int16_t)((ctx->dirty.width - mb->w) / 2), (int16_t)((ctx->dirty.height - h) / 2));
        oe_ui_invalidate_all(ctx);
    }
}

oe_ui_obj_t *ensure_header(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, mb_t *m) {
    if (m->header) return m->header;
    m->header = box(ctx, mb, inner_w(mb), kHeaderH, OE_UI_LAYOUT_FLEX_ROW, 6);
    if (!m->header) return NULL;
    // The header is the first part even when it is added after the text
    for (uint8_t i = mb->child_count - 1; i > 0; i--) mb->children[i] = mb->children[i - 1];
    mb->children[0] = m->header;
    return m->header;
}

oe_ui_obj_t *ensure_content(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, mb_t *m) {
    if (m->content) return m->content;
    m->content = box(ctx, mb, inner_w(mb), 0, OE_UI_LAYOUT_FLEX_COL, 2);
    if (m->content && m->footer) { // Content goes above an existing footer
        uint8_t n = mb->child_count;
        mb->children[n - 1] = m->footer;
        mb->children[n - 2] = m->content;
    }
    return m->content;
}

oe_ui_obj_t *ensure_footer(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, mb_t *m) {
    if (m->footer) return m->footer;
    m->footer = box(ctx, mb, inner_w(mb), kFooterH, OE_UI_LAYOUT_FLEX_ROW, 8);
    if (m->footer) m->footer->align_main = OE_UI_ALIGN_END;
    return m->footer;
}

void on_close(lv_obj_t *btn, lv_event_code_t code, void *arg) {
    (void)btn;
    if (code == LV_EVENT_CLICKED) lv_msgbox_close((lv_obj_t *)arg);
}

void on_v8_btn(lv_obj_t *btn, lv_event_code_t code, void *arg) {
    if (code != LV_EVENT_CLICKED) return;
    oe_ui_obj_t *mb = (oe_ui_obj_t *)arg;
    mb_t *m = get(mb);
    if (!m || !m->footer) return;
    for (uint8_t i = 0; i < m->footer->child_count; i++) {
        if (m->footer->children[i] == btn) m->active = i;
    }
    lv_obj_send_event(mb, LV_EVENT_VALUE_CHANGED, NULL);
}

oe_ui_obj_t *header_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *txt) {
    mb_t *m = get(mb);
    if (!m) return NULL;
    oe_ui_obj_t *h = ensure_header(ctx, mb, m);
    if (!h) return NULL;
    oe_ui_obj_t *b = oe_ui_button_create(ctx, h, txt, 36, 32);
    if (!b) return NULL;
    b->style.bg_color     = ctx->theme.bg_card;
    b->style.border_width = 0;
    b->style.text_color   = ctx->theme.text_primary;
    if (m->title) { // The title takes what the buttons leave
        int16_t used = 0;
        for (uint8_t i = 0; i < h->child_count; i++)
            if (h->children[i] != m->title) used = (int16_t)(used + h->children[i]->w + h->style.gap);
        oe_ui_set_size(ctx, m->title, (int16_t)(h->w - used), kHeaderH);
    }
    return b;
}

} // namespace

lv_obj_t *oe_lv_msgbox_create1(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return NULL;
    oe_ui_obj_t *mb;
    if (!parent) { // LVGL: modal, on top of the active screen
        if (!ctx->active_screen) return NULL;
        mb = oe_ui_modal_create(ctx, ctx->active_screen, "", kW, 120);
        if (!mb) return NULL;
        oe_ui_modal_show(ctx, mb, true);
        mb->style.border_color = ctx->theme.border;
        mb->style.border_width = 1;
    } else {
        mb = oe_ui_card_create(ctx, parent, kW, 120);
        if (!mb) return NULL;
        mb->layout      = OE_UI_LAYOUT_FLEX_COL;
        mb->align_cross = OE_UI_ALIGN_CENTER;
        mb->style.bg_color = ctx->theme.bg_card_elevated;
    }
    mb->align_main   = OE_UI_ALIGN_START;
    mb->style.pad_x  = kPad;
    mb->style.pad_y  = 10;
    mb->style.gap    = 6;
    mb->style.radius = 18;
    mb_t *m = s_mb.take(mb, on_delete);
    if (!m) { oe_ui_obj_delete(ctx, mb); return NULL; }
    m->active = kNoBtn;
    fit(ctx, mb);
    return mb;
}

lv_obj_t *lv_msgbox_add_title(lv_obj_t *mb, const char *title) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    mb_t *m = get(mb);
    if (!ctx || !m) return NULL;
    if (m->title) { oe_ui_label_set_text(ctx, m->title, title ? title : ""); return m->title; }
    oe_ui_obj_t *h = ensure_header(ctx, mb, m);
    if (!h) return NULL;
    m->title = oe_ui_label_create(ctx, h, title ? title : "");
    if (!m->title) return NULL;
    m->title->style.font       = &oe_font_ui_20;
    m->title->style.text_align = OE_UI_TEXT_AUTO;
    int16_t used = 0;
    for (uint8_t i = 0; i < h->child_count; i++)
        if (h->children[i] != m->title) used = (int16_t)(used + h->children[i]->w + h->style.gap);
    oe_ui_set_size(ctx, m->title, (int16_t)(h->w - used), kHeaderH);
    // Title first, header buttons after it
    for (uint8_t i = h->child_count - 1; i > 0; i--) h->children[i] = h->children[i - 1];
    h->children[0] = m->title;
    fit(ctx, mb);
    return m->title;
}

lv_obj_t *lv_msgbox_add_header_button(lv_obj_t *mb, const void *icon) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return NULL;
    // Text icons draw as text; LV_SYMBOL_* (UTF-8 private use) and images need E3 support
    const char *s = (const char *)icon;
    const char *txt = (s && (uint8_t)s[0] >= 0x20 && (uint8_t)s[0] < 0x80) ? s : "";
    oe_ui_obj_t *b = header_button(ctx, mb, txt);
    if (b) fit(ctx, mb);
    return b;
}

lv_obj_t *lv_msgbox_add_close_button(lv_obj_t *mb) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    mb_t *m = get(mb);
    if (!ctx || !m) return NULL;
    if (m->close_btn) return m->close_btn;
    m->close_btn = header_button(ctx, mb, "X");
    if (!m->close_btn) return NULL;
    oe_lvgl_set_internal_cb(m->close_btn, on_close, mb);
    fit(ctx, mb);
    return m->close_btn;
}

lv_obj_t *lv_msgbox_add_text(lv_obj_t *mb, const char *text) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    mb_t *m = get(mb);
    if (!ctx || !m || !text) return NULL;
    oe_ui_obj_t *c = ensure_content(ctx, mb, m);
    if (!c) return NULL;
    const oe_bm_font_t *font = ctx->default_font ? ctx->default_font : &oe_font_ui_15;
    const int maxw = c->w;
    oe_ui_obj_t *first = NULL;
    char line[OE_UI_TEXT_MAX];
    const char *p = text;
    while (*p) { // Greedy word wrap; '\n' forces a break; a word wider than a line is split
        int n = 0, last_space = -1;
        const char *q = p;
        while (*q && *q != '\n' && n < OE_UI_TEXT_MAX - 1) {
            int cl = 1; // Copy one UTF-8 code point
            uint8_t b0 = (uint8_t)*q;
            if (b0 >= 0xF0) cl = 4; else if (b0 >= 0xE0) cl = 3; else if (b0 >= 0xC0) cl = 2;
            for (int k = 1; k < cl; k++) if (!q[k]) { cl = k; break; }
            if (n + cl > OE_UI_TEXT_MAX - 1) break;
            memcpy(line + n, q, (size_t)cl);
            line[n + cl] = 0;
            if (oe_gfx_text_width(font, line) > maxw && n > 0) { line[n] = 0; break; }
            if (*q == ' ') last_space = n;
            n += cl;
            q += cl;
        }
        if (*q && *q != '\n' && last_space > 0) { // Break at the last space
            n = last_space;
            q = p + last_space + 1;
        }
        line[n] = 0;
        oe_ui_obj_t *l = oe_ui_label_create(ctx, c, line);
        if (!l) break;
        oe_ui_set_size(ctx, l, (int16_t)maxw, kLineH);
        l->style.text_align = OE_UI_TEXT_AUTO;
        if (!first) first = l;
        p = q;
        if (*p == '\n') p++;
        if (p == q && n == 0 && *p) p++; // Never stall
    }
    fit(ctx, mb);
    return first;
}

lv_obj_t *lv_msgbox_add_footer_button(lv_obj_t *mb, const char *text) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    mb_t *m = get(mb);
    if (!ctx || !m) return NULL;
    oe_ui_obj_t *f = ensure_footer(ctx, mb, m);
    if (!f) return NULL;
    const oe_bm_font_t *font = ctx->default_font ? ctx->default_font : &oe_font_ui_15;
    int16_t w = (int16_t)(oe_gfx_text_width(font, text ? text : "") + 32);
    if (w < 72) w = 72;
    oe_ui_obj_t *b = oe_ui_button_create(ctx, f, text ? text : "", w, 38);
    if (!b) return NULL;
    if (m->v8) oe_lvgl_set_internal_cb(b, on_v8_btn, mb);
    fit(ctx, mb);
    return b;
}

lv_obj_t *lv_msgbox_get_header(lv_obj_t *mb)  { mb_t *m = get(mb); return m ? m->header : NULL; }
lv_obj_t *lv_msgbox_get_footer(lv_obj_t *mb)  { mb_t *m = get(mb); return m ? m->footer : NULL; }
lv_obj_t *lv_msgbox_get_content(lv_obj_t *mb) { mb_t *m = get(mb); return m ? m->content : NULL; }
lv_obj_t *lv_msgbox_get_title(lv_obj_t *mb)   { mb_t *m = get(mb); return m ? m->title : NULL; }
lv_obj_t *lv_msgbox_get_close_btn(lv_obj_t *mb) { mb_t *m = get(mb); return m ? m->close_btn : NULL; }
lv_obj_t *lv_msgbox_get_text(lv_obj_t *mb) {
    mb_t *m = get(mb);
    return (m && m->content && m->content->child_count) ? m->content->children[0] : NULL;
}

uint16_t lv_msgbox_get_active_btn(lv_obj_t *mb) { mb_t *m = get(mb); return m ? m->active : kNoBtn; }
const char *lv_msgbox_get_active_btn_text(lv_obj_t *mb) {
    mb_t *m = get(mb);
    if (!m || !m->footer || m->active >= m->footer->child_count) return NULL;
    return m->footer->children[m->active]->data.text;
}

void lv_msgbox_close(lv_obj_t *mb) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !mb || !mb->in_use) return;
    bool modal = mb->type == OE_UI_TYPE_MODAL;
    oe_ui_obj_delete(ctx, mb);
    if (modal) oe_ui_invalidate_all(ctx); // The dimmed backdrop goes with it
}

static void close_now(oe_ui_obj_t *obj, void *user) {
    (void)user;
    lv_msgbox_close(obj);
}
static void close_noop(oe_ui_obj_t *obj, int32_t v, void *user) { (void)obj; (void)v; (void)user; }

void lv_msgbox_close_async(lv_obj_t *mb) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !mb || !mb->in_use) return;
    oe_ui_anim_cfg_t a = {};
    a.exec_cb     = close_noop;
    a.start       = 0;
    a.end         = 1;
    a.duration_us = 1;
    a.done_cb     = close_now; // Deleted on the next frame, outside the caller's event callback
    a.target      = mb; // Deleting the msgbox first cancels the pending close

    if (oe_ui_anim_start_ex(ctx, &a, ctx->now_us) < 0) lv_msgbox_close(mb);
}

// LVGL 8: lv_msgbox_create(parent, title, txt, btn_txts, add_close_btn). btn_txts ends with ""
// (LVGL 8) or NULL.
lv_obj_t *oe_lv_msgbox_create5(lv_obj_t *parent, const char *title, const char *txt,
                               const char *btn_txts[], bool add_close_btn) {
    lv_obj_t *mb = oe_lv_msgbox_create1(parent);
    mb_t *m = get(mb);
    if (!m) return mb;
    m->v8 = true;
    if (title && title[0]) lv_msgbox_add_title(mb, title);
    if (add_close_btn) lv_msgbox_add_close_button(mb);
    if (txt && txt[0]) lv_msgbox_add_text(mb, txt);
    for (int i = 0; btn_txts && btn_txts[i] && btn_txts[i][0]; i++) lv_msgbox_add_footer_button(mb, btn_txts[i]);
    return mb;
}
