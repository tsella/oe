// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe_ui_compose message box (lv_msgbox in oe_lvgl_compat, LVGL 9 builders and the LVGL 8 form).
//
// Parts: msgbox (MODAL over the active screen when the parent is NULL, else a CARD in the
// parent) -> [header row: title, header buttons] [content column: text lines] [footer row:
// buttons]. Text wraps at word boundaries into one label per line. The box sizes itself to its
// parts and stays centred. With footer events on, footer taps report OE_UI_EV_VALUE_CHANGED on
// the box with oe_ui_msgbox_active_button() set.
#include "oe_ui_compose_priv.h"

using namespace oe_compose;

namespace {

constexpr int16_t kW        = 300;
constexpr int16_t kHeaderH  = 40;
constexpr int16_t kFooterH  = 44;
constexpr int16_t kLineH    = 24;
constexpr int16_t kPad      = 14;
constexpr uint16_t kNoBtn   = 0xFFFF;

struct mb_t {
    oe_ui_obj_t *owner;
    oe_ui_ctx_t *ctx;
    oe_ui_obj_t *header, *title, *content, *footer, *close_btn;
    uint16_t     active;      // Last footer button tapped (footer events)
    bool         footer_events;
};
EXT_RAM_BSS_ATTR pool<mb_t, 4> s_mb;

void on_delete(oe_ui_obj_t *o) { s_mb.release(o); }

mb_t *get(const oe_ui_obj_t *mb) { return s_mb.find(mb); }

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

void on_close(oe_ui_obj_t *btn, oe_ui_event_code_t code, void *arg) {
    (void)btn;
    mb_t *m = get((oe_ui_obj_t *)arg);
    if (code == OE_UI_EV_CLICKED && m) oe_ui_msgbox_close(m->ctx, (oe_ui_obj_t *)arg);
}

void on_footer_btn(oe_ui_obj_t *btn, oe_ui_event_code_t code, void *arg) {
    if (code != OE_UI_EV_CLICKED) return;
    oe_ui_obj_t *mb = (oe_ui_obj_t *)arg;
    mb_t *m = get(mb);
    if (!m || !m->footer) return;
    for (uint8_t i = 0; i < m->footer->child_count; i++) {
        if (m->footer->children[i] == btn) m->active = i;
    }
    emit(m->ctx, mb, mb, OE_UI_EV_VALUE_CHANGED);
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

void close_now(oe_ui_obj_t *obj, void *user) {
    mb_t *m = get(obj);
    (void)user;
    if (m) oe_ui_msgbox_close(m->ctx, obj);
}
void close_noop(oe_ui_obj_t *obj, int32_t v, void *user) { (void)obj; (void)v; (void)user; }

} // namespace

oe_ui_obj_t *oe_ui_msgbox_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    if (!ctx) return NULL;
    oe_ui_obj_t *mb;
    if (!parent) { // Modal, on top of the active screen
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
    mb_t *m = s_mb.take(ctx, mb, on_delete);
    if (!m) { oe_ui_obj_delete(ctx, mb); return NULL; }
    m->ctx    = ctx;
    m->active = kNoBtn;
    fit(ctx, mb);
    return mb;
}

oe_ui_obj_t *oe_ui_msgbox_add_title(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *title) {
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

oe_ui_obj_t *oe_ui_msgbox_add_header_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *txt) {
    if (!ctx) return NULL;
    oe_ui_obj_t *b = header_button(ctx, mb, txt ? txt : "");
    if (b) fit(ctx, mb);
    return b;
}

oe_ui_obj_t *oe_ui_msgbox_add_close_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb) {
    mb_t *m = get(mb);
    if (!ctx || !m) return NULL;
    if (m->close_btn) return m->close_btn;
    m->close_btn = header_button(ctx, mb, "X");
    if (!m->close_btn) return NULL;
    hook<on_close>(ctx, m->close_btn, mb);
    fit(ctx, mb);
    return m->close_btn;
}

oe_ui_obj_t *oe_ui_msgbox_add_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *text) {
    mb_t *m = get(mb);
    if (!ctx || !m || !text) return NULL;
    oe_ui_obj_t *c = ensure_content(ctx, mb, m);
    if (!c) return NULL;
    const oe_bm_font_t *font = ctx->default_font ? ctx->default_font : &oe_font_ui_15;
    const int maxw = c->w;
    oe_ui_obj_t *first = NULL;
    char line[OE_UI_TEXT_MAX];
    const char *p = text;
    if (*p == '\0') {
        first = oe_ui_label_create(ctx, c, "");
        if (first) {
            oe_ui_set_size(ctx, first, (int16_t)maxw, kLineH);
            first->style.text_align = OE_UI_TEXT_AUTO;
        }
        fit(ctx, mb);
        return first;
    }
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

oe_ui_obj_t *oe_ui_msgbox_add_footer_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *text) {
    mb_t *m = get(mb);
    if (!ctx || !m) return NULL;
    oe_ui_obj_t *f = ensure_footer(ctx, mb, m);
    if (!f) return NULL;
    const oe_bm_font_t *font = ctx->default_font ? ctx->default_font : &oe_font_ui_15;
    int16_t w = (int16_t)(oe_gfx_text_width(font, text ? text : "") + 32);
    if (w < 72) w = 72;
    oe_ui_obj_t *b = oe_ui_button_create(ctx, f, text ? text : "", w, 38);
    if (!b) return NULL;
    if (m->footer_events) hook<on_footer_btn>(ctx, b, mb);
    fit(ctx, mb);
    return b;
}

void oe_ui_msgbox_set_footer_events(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, bool on) {
    (void)ctx;
    mb_t *m = get(mb);
    if (m) m->footer_events = on;
}

oe_ui_obj_t *oe_ui_msgbox_header(oe_ui_obj_t *mb)       { mb_t *m = get(mb); return m ? m->header : NULL; }
oe_ui_obj_t *oe_ui_msgbox_footer(oe_ui_obj_t *mb)       { mb_t *m = get(mb); return m ? m->footer : NULL; }
oe_ui_obj_t *oe_ui_msgbox_content(oe_ui_obj_t *mb)      { mb_t *m = get(mb); return m ? m->content : NULL; }
oe_ui_obj_t *oe_ui_msgbox_title(oe_ui_obj_t *mb)        { mb_t *m = get(mb); return m ? m->title : NULL; }
oe_ui_obj_t *oe_ui_msgbox_close_button(oe_ui_obj_t *mb) { mb_t *m = get(mb); return m ? m->close_btn : NULL; }
uint16_t     oe_ui_msgbox_active_button(oe_ui_obj_t *mb) { mb_t *m = get(mb); return m ? m->active : kNoBtn; }

void oe_ui_msgbox_close(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb) {
    if (!ctx || !mb || !mb->in_use) return;
    bool modal = mb->type == OE_UI_TYPE_MODAL;
    oe_ui_obj_delete(ctx, mb);
    if (modal) oe_ui_invalidate_all(ctx); // The dimmed backdrop goes with it
}

void oe_ui_msgbox_close_async(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb) {
    if (!ctx || !mb || !mb->in_use) return;
    oe_ui_anim_cfg_t a = {};
    a.exec_cb     = close_noop;
    a.start       = 0;
    a.end         = 1;
    a.duration_us = 1;
    a.done_cb     = close_now; // Deleted on the next frame, outside the caller's event callback
    a.target      = mb;        // Deleting the box first cancels the pending close
    if (oe_ui_anim_start_ex(ctx, &a, ctx->now_us) < 0) oe_ui_msgbox_close(ctx, mb);
}
