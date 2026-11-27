// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 2, M7: grid widgets (lv_buttonmatrix, lv_spinbox, lv_table).
//
// Each is ONE oe_ui object with its own painter and hit test, so a 4x4 keypad or a 10x4 table
// costs one pool slot, not one per button / cell. Per-widget state that does not fit the object
// payload (button controls, table cells) lives in small PSRAM pools. The core reaches this file
// through oe_ui_grid_ops (set by the first create), so an app without grid widgets links none of
// it. Geometry divides per button / row / column, never per pixel.
#include "oe_ui.h"
#include "oe_fonts.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

struct oe_ui_bm_ext_s {
    const oe_ui_obj_t *owner;
    uint16_t ctrl[OE_UI_BM_MAX_BUTTONS];
    uint16_t count;              // Buttons (map entries other than "\n")
    uint8_t  rows;
    uint8_t  row_first[16];      // First button index of each row
    uint8_t  row_n[16];          // Buttons in each row
    const char *text[OE_UI_BM_MAX_BUTTONS];
};

struct oe_ui_table_ext_s {
    const oe_ui_obj_t *owner;
    uint16_t rows, cols;
    int16_t  col_w[OE_UI_TABLE_MAX_COLS];
    uint16_t off[OE_UI_TABLE_MAX_ROWS][OE_UI_TABLE_MAX_COLS]; // Text offset + 1 (0 = empty)
    uint8_t  ctrl[OE_UI_TABLE_MAX_ROWS][OE_UI_TABLE_MAX_COLS];
    uint16_t used;                                           // Arena bytes in use
    uint16_t sel_row, sel_col;                               // Last clicked cell
    uint16_t pr_row, pr_col;                                 // Cell under the finger
    char     arena[OE_UI_TABLE_TEXT_BYTES];
};

namespace {

constexpr int kBmPool = 4, kTbPool = 2;
EXT_RAM_BSS_ATTR oe_ui_bm_ext_s    s_bm[kBmPool];
EXT_RAM_BSS_ATTR oe_ui_table_ext_s s_tb[kTbPool];

// ---- shared drawing ----

inline oe_rgb_t rgb(oe_ui_color_t c) { return oe_rgb(c.r, c.g, c.b); }
inline const oe_bm_font_t *font_of(const oe_ui_obj_t *o) { return o->style.font ? o->style.font : &oe_font_ui_15; }
inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }

bool clip_to(const oe_gfx_rect_t &a, const oe_gfx_rect_t &b, oe_gfx_rect_t *out) {
    out->x0 = (int16_t)imax(a.x0, b.x0);
    out->y0 = (int16_t)imax(a.y0, b.y0);
    out->x1 = (int16_t)imin(a.x1, b.x1);
    out->y1 = (int16_t)imin(a.y1, b.y1);
    return out->x0 <= out->x1 && out->y0 <= out->y1;
}

// Filled rounded rect limited to clip; the corner inset is computed once per row
void fill_rrect(oe_gfx_surface_t *s, int x0, int y0, int x1, int y1, int r, uint16_t be, const oe_gfx_rect_t *clip) {
    if (r * 2 > x1 - x0 + 1) r = (x1 - x0 + 1) / 2;
    if (r * 2 > y1 - y0 + 1) r = (y1 - y0 + 1) / 2;
    const int cy0 = imax(y0, clip->y0), cy1 = imin(y1, clip->y1);
    for (int y = cy0; y <= cy1; y++) {
        int dy = y < y0 + r ? (y0 + r - y) : (y > y1 - r ? (y - (y1 - r)) : 0);
        int inset = dy > 0 ? r - (int)sqrtf((float)(r * r - dy * dy)) : 0; // Per row
        int a = imax(x0 + inset, clip->x0), b = imin(x1 - inset, clip->x1);
        uint16_t *row = s->px + (size_t)y * OE_DISP_W;
        for (int x = a; x <= b; x++) row[x] = be;
    }
}

void text_in(oe_gfx_surface_t *s, const oe_bm_font_t *f, const char *txt, int x0, int y0, int w, int h,
             oe_ui_text_align_t align, oe_rgb_t col, const oe_gfx_rect_t *clip) {
    if (!txt || !*txt) return;
    int tw = oe_gfx_text_width_dir(f, txt, OE_TEXT_DIR_AUTO);
    if (align == OE_UI_TEXT_AUTO) align = oe_text_detect_rtl(txt, false) ? OE_UI_TEXT_RIGHT : OE_UI_TEXT_LEFT;
    int x = align == OE_UI_TEXT_CENTER ? x0 + (w - tw) / 2 : (align == OE_UI_TEXT_RIGHT ? x0 + w - tw : x0);
    oe_gfx_draw_text_dir(s, f, x, y0 + (h - (int)f->line_height) / 2, txt, col, 255, clip, OE_TEXT_DIR_AUTO);
}

oe_ui_color_t dim(oe_ui_color_t c, int pct) {
    return oe_ui_rgb((uint8_t)(c.r * pct / 100), (uint8_t)(c.g * pct / 100), (uint8_t)(c.b * pct / 100));
}

// ---- button matrix ----

oe_ui_bm_ext_s *bm_ext(const oe_ui_obj_t *o) {
    oe_ui_bm_ext_s *e = o->data.bm_ext;
    return (e && e->owner == o) ? e : nullptr;
}

oe_ui_bm_ext_s *bm_take(oe_ui_obj_t *o) {
    if (oe_ui_bm_ext_s *e = bm_ext(o)) return e;
    for (auto &e : s_bm) {
        const oe_ui_obj_t *ow = e.owner;
        if (ow && ow->in_use && ow->type == OE_UI_TYPE_BTNMATRIX && ow->data.bm_ext == &e) continue;
        memset(&e, 0, sizeof(e));
        e.owner = o;
        o->data.bm_ext = &e;
        return &e;
    }
    return nullptr;
}

inline int bm_units(const oe_ui_bm_ext_s *e, int i) {
    int u = e->ctrl[i] & OE_UI_BM_CTRL_WIDTH_MASK;
    return u ? u : 1;
}

bool bm_rect(const oe_ui_obj_t *o, int idx, oe_gfx_rect_t *r) {
    const oe_ui_bm_ext_s *e = bm_ext(o);
    if (!e || idx < 0 || idx >= e->count || !e->rows) return false;
    const int pad_x = o->style.pad_x, pad_y = o->style.pad_y, gap = o->style.gap;
    const int iw = o->w - 2 * pad_x, ih = o->h - 2 * pad_y;
    int row = 0;
    while (row + 1 < e->rows && idx >= e->row_first[row + 1]) row++;
    const int rh = (ih - (e->rows - 1) * gap) / e->rows;
    const int n = e->row_n[row], first = e->row_first[row];
    int total = 0, before = 0;
    for (int i = 0; i < n; i++) {
        if (first + i < idx) before += bm_units(e, first + i);
        total += bm_units(e, first + i);
    }
    const int avail = iw - (n - 1) * gap;
    const int k = idx - first;
    int x0 = o->abs_x + pad_x + before * avail / total + k * gap;
    int x1 = o->abs_x + pad_x + (before + bm_units(e, idx)) * avail / total + k * gap - 1;
    int y0 = o->abs_y + pad_y + row * (rh + gap);
    *r = oe_gfx_rect_t{ (int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)(y0 + rh - 1) };
    return true;
}

int bm_hit(const oe_ui_obj_t *o, int x, int y) {
    const oe_ui_bm_ext_s *e = bm_ext(o);
    if (!e) return OE_UI_BM_NONE;
    for (int i = 0; i < e->count; i++) {
        oe_gfx_rect_t r;
        if (!bm_rect(o, i, &r)) continue;
        if (x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1) {
            uint16_t c = e->ctrl[i];
            return (c & (OE_UI_BM_CTRL_HIDDEN | OE_UI_BM_CTRL_DISABLED)) ? OE_UI_BM_NONE : i;
        }
    }
    return OE_UI_BM_NONE;
}

void bm_invalidate_btn(oe_ui_ctx_t *ctx, const oe_ui_obj_t *o, int idx) {
    oe_gfx_rect_t r;
    if (idx == OE_UI_BM_NONE || !bm_rect(o, idx, &r)) return;
    oe_dirty_mark(&ctx->dirty, r.x0, r.y0, r.x1, r.y1); // Only the button that changed
}

void bm_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    const oe_ui_bm_ext_s *e = bm_ext(o);
    if (!e) return;
    const oe_bm_font_t *f = font_of(o);
    for (int i = 0; i < e->count; i++) {
        const uint16_t c = e->ctrl[i];
        if (c & OE_UI_BM_CTRL_HIDDEN) continue;
        oe_gfx_rect_t r, cl;
        if (!bm_rect(o, i, &r) || !clip_to(r, *clip, &cl)) continue;
        const bool checked = c & OE_UI_BM_CTRL_CHECKED, disabled = c & OE_UI_BM_CTRL_DISABLED;
        const bool pressed = o->data.bm_pressed == i;
        oe_ui_color_t bg = checked ? o->style.accent_color : o->style.track_color;
        oe_ui_color_t fg = checked ? oe_ui_rgb(0, 0, 0) : o->style.text_color;
        if (pressed) bg = dim(bg, 70);
        if (disabled) { bg = dim(bg, 40); fg = dim(fg, 45); }
        fill_rrect(s, r.x0, r.y0, r.x1, r.y1, o->style.radius ? 8 : 0, oe_rgb_to_be(rgb(bg)), &cl);
        text_in(s, f, e->text[i], r.x0, r.y0, r.x1 - r.x0 + 1, r.y1 - r.y0 + 1, OE_UI_TEXT_CENTER, rgb(fg), &cl);
    }
}

void bm_press(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y) {
    oe_ui_bm_ext_s *e = bm_ext(o);
    int i = bm_hit(o, x, y);
    o->data.bm_pressed = (uint16_t)i;
    if (i == OE_UI_BM_NONE || !e) return;
    bm_invalidate_btn(ctx, o, i);
    o->data.bm_selected = (uint16_t)i;
    if (!(e->ctrl[i] & OE_UI_BM_CTRL_CLICK_TRIG)) oe_ui_emit_value_changed(ctx, o, i); // LVGL: on press
}

void bm_move(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y) {
    int i = bm_hit(o, x, y);
    if (i == o->data.bm_pressed) return;
    bm_invalidate_btn(ctx, o, o->data.bm_pressed);
    o->data.bm_pressed = (uint16_t)i; // Sliding to another button presses it (LVGL)
    bm_invalidate_btn(ctx, o, i);
    oe_ui_bm_ext_s *e = bm_ext(o);
    if (i != OE_UI_BM_NONE && e) {
        o->data.bm_selected = (uint16_t)i;
        if (!(e->ctrl[i] & OE_UI_BM_CTRL_CLICK_TRIG)) oe_ui_emit_value_changed(ctx, o, i);
    }
}

void bm_release(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y, bool click) {
    (void)x; (void)y;
    oe_ui_bm_ext_s *e = bm_ext(o);
    int i = o->data.bm_pressed;
    o->data.bm_pressed = OE_UI_BM_NONE;
    if (i == OE_UI_BM_NONE || !e) return;
    bm_invalidate_btn(ctx, o, i);
    if (!click || bm_hit(o, x, y) != i) return; // Released off the button or not a click
    if (e->ctrl[i] & OE_UI_BM_CTRL_CHECKABLE) {
        if (o->data.bm_one_check) { // Radio group: exactly this one
            for (int k = 0; k < e->count; k++) {
                if (k != i && (e->ctrl[k] & OE_UI_BM_CTRL_CHECKED)) {
                    e->ctrl[k] &= (uint16_t)~OE_UI_BM_CTRL_CHECKED;
                    bm_invalidate_btn(ctx, o, k);
                }
            }
            e->ctrl[i] |= OE_UI_BM_CTRL_CHECKED;
        } else {
            e->ctrl[i] ^= OE_UI_BM_CTRL_CHECKED;
        }
    }
    if (e->ctrl[i] & OE_UI_BM_CTRL_CLICK_TRIG) oe_ui_emit_value_changed(ctx, o, i);
}

// ---- spinbox ----

int32_t pow10i(int n) { int32_t p = 1; while (n-- > 0) p *= 10; return p; }

int sb_text(const oe_ui_obj_t *o, char *buf, int size) {
    const int digits = o->data.sb_digits, sep = o->data.sb_sep;
    int32_t v = o->data.value;
    int n = 0;
    char tmp[16];
    if (o->data.min_val < 0) tmp[n++] = v < 0 ? '-' : '+';
    uint32_t a = (uint32_t)(v < 0 ? -(int64_t)v : v);
    char d[12];
    for (int i = digits - 1; i >= 0; i--) { d[i] = (char)('0' + a % 10); a /= 10; } // Per digit
    for (int i = 0; i < digits; i++) {
        if (sep && i == sep) tmp[n++] = '.';
        tmp[n++] = d[i];
    }
    tmp[n] = 0;
    return snprintf(buf, (size_t)size, "%s", tmp);
}

// Character index of the cursor digit in the text
int sb_cursor_char(const oe_ui_obj_t *o) {
    const int digits = o->data.sb_digits, sep = o->data.sb_sep;
    int pos = 0; // Digit from the right
    for (int32_t s = o->data.sb_step; s > 1; s /= 10) pos++;
    int di = digits - 1 - pos; // Digit index from the left
    int ch = di + (o->data.min_val < 0 ? 1 : 0);
    if (sep && di >= sep) ch++;
    return ch;
}

void sb_fit(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) {
    char buf[20];
    sb_text(o, buf, sizeof(buf));
    oe_ui_invalidate(ctx, o);
    if (o->flags & OE_UI_FLAG_SIZE_CONTENT) {
        o->w = (int16_t)(oe_gfx_text_width(font_of(o), buf) + 2 * o->style.pad_x + 4);
        ctx->layout_dirty = true;
        oe_ui_invalidate(ctx, o);
    }
}

void sb_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    char buf[20];
    int n = sb_text(o, buf, sizeof(buf));
    const oe_bm_font_t *f = font_of(o);
    int tw = oe_gfx_text_width(f, buf);
    int x = o->abs_x + (o->w - tw) / 2;
    int y = o->abs_y + (o->h - (int)f->line_height) / 2;
    // Cursor digit: a highlight behind it
    int ci = sb_cursor_char(o);
    if (ci >= 0 && ci < n) {
        char pre[20];
        memcpy(pre, buf, (size_t)ci);
        pre[ci] = 0;
        char one[2] = { buf[ci], 0 };
        int cx = x + oe_gfx_text_width(f, pre), cw = oe_gfx_text_width(f, one);
        oe_gfx_rect_t hr = { (int16_t)cx, (int16_t)(y - 2), (int16_t)(cx + cw - 1), (int16_t)(y + f->line_height + 1) }, hc;
        if (clip_to(hr, *clip, &hc)) fill_rrect(s, hr.x0, hr.y0, hr.x1, hr.y1, 4, oe_rgb_to_be(rgb(o->style.accent_color)), &hc);
    }
    oe_gfx_draw_text_dir(s, f, x, y, buf, rgb(o->style.text_color), 255, clip, OE_TEXT_DIR_LTR);
    if (ci >= 0 && ci < n) { // The cursor digit again, dark on the highlight
        char pre[20];
        memcpy(pre, buf, (size_t)ci);
        pre[ci] = 0;
        char one[2] = { buf[ci], 0 };
        int cx = x + oe_gfx_text_width(f, pre);
        oe_gfx_rect_t cr = { (int16_t)cx, (int16_t)y, (int16_t)(cx + oe_gfx_text_width(f, one) - 1), (int16_t)(y + f->line_height) }, cc;
        if (clip_to(cr, *clip, &cc)) oe_gfx_draw_text_dir(s, f, cx, y, one, oe_rgb(0, 0, 0), 255, &cc, OE_TEXT_DIR_LTR);
    }
}

void sb_release(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y, bool click) {
    (void)y;
    if (!click) return;
    // LVGL: a click moves the cursor to the digit under it
    char buf[20];
    int n = sb_text(o, buf, sizeof(buf));
    const oe_bm_font_t *f = font_of(o);
    int tx = o->abs_x + (o->w - oe_gfx_text_width(f, buf)) / 2;
    char pre[20];
    int hit = -1;
    for (int i = 0; i < n; i++) {
        memcpy(pre, buf, (size_t)(i + 1));
        pre[i + 1] = 0;
        if (x < tx + oe_gfx_text_width(f, pre)) { hit = i; break; }
    }
    if (hit < 0 || buf[hit] < '0' || buf[hit] > '9') return;
    int di = 0; // Digit index from the left
    for (int i = 0; i < hit; i++) if (buf[i] >= '0' && buf[i] <= '9') di++;
    oe_ui_spinbox_set_step(ctx, o, pow10i(o->data.sb_digits - 1 - di));
}

// ---- table ----

oe_ui_table_ext_s *tb_ext(const oe_ui_obj_t *o) {
    oe_ui_table_ext_s *e = o->data.tb;
    return (e && e->owner == o) ? e : nullptr;
}

oe_ui_table_ext_s *tb_take(oe_ui_obj_t *o) {
    if (oe_ui_table_ext_s *e = tb_ext(o)) return e;
    for (auto &e : s_tb) {
        const oe_ui_obj_t *ow = e.owner;
        if (ow && ow->in_use && ow->type == OE_UI_TYPE_TABLE && ow->data.tb == &e) continue;
        memset(&e, 0, sizeof(e));
        e.owner = o;
        e.sel_row = e.sel_col = e.pr_row = e.pr_col = OE_UI_TABLE_NONE;
        for (auto &w : e.col_w) w = 100;
        o->data.tb = &e;
        return &e;
    }
    return nullptr;
}

int tb_row_h(const oe_ui_obj_t *o) { return (int)font_of(o)->line_height + 2 * o->style.pad_y; }

void tb_fit(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) {
    const oe_ui_table_ext_s *e = tb_ext(o);
    if (!e || !(o->flags & OE_UI_FLAG_SIZE_CONTENT)) { oe_ui_invalidate(ctx, o); return; }
    int w = 0;
    for (int c = 0; c < e->cols; c++) w += e->col_w[c];
    oe_ui_invalidate(ctx, o);
    o->w = (int16_t)(w > 0 ? w : 1);
    o->h = (int16_t)(e->rows ? e->rows * tb_row_h(o) : 1);
    ctx->layout_dirty = true;
    oe_ui_invalidate(ctx, o);
}

// Compact the arena (drop text no cell points at); offsets are rewritten in place
EXT_RAM_BSS_ATTR char s_tb_tmp[OE_UI_TABLE_TEXT_BYTES]; // Compaction scratch (PSRAM, not DRAM)

void tb_compact(oe_ui_table_ext_s *e) {
    char *tmp = s_tb_tmp;
    uint16_t used = 0;
    for (int r = 0; r < e->rows; r++)
        for (int c = 0; c < e->cols; c++) {
            uint16_t o = e->off[r][c];
            if (!o) continue;
            size_t n = strlen(e->arena + o - 1) + 1;
            memcpy(tmp + used, e->arena + o - 1, n);
            e->off[r][c] = (uint16_t)(used + 1);
            used = (uint16_t)(used + n);
        }
    memcpy(e->arena, tmp, used);
    e->used = used;
}

bool tb_cell_at(const oe_ui_obj_t *o, int x, int y, uint16_t *row, uint16_t *col) {
    const oe_ui_table_ext_s *e = tb_ext(o);
    if (!e || !e->rows || !e->cols) return false;
    const int rh = tb_row_h(o);
    int ry = y - o->abs_y;
    if (ry < 0) return false;
    int r = 0, acc = rh;
    while (r < e->rows && ry >= acc) { r++; acc += rh; } // Per row, no divide
    if (r >= e->rows) return false;
    int cx = o->abs_x, c = 0;
    for (; c < e->cols; c++) {
        int w = e->col_w[c];
        int cc = c;
        while (cc + 1 < e->cols && (e->ctrl[r][cc] & OE_UI_TABLE_CTRL_MERGE_RIGHT)) w += e->col_w[++cc];
        if (x >= cx && x < cx + w) { *row = (uint16_t)r; *col = (uint16_t)c; return true; }
        cx += w;
        c = cc;
    }
    return false;
}

void tb_cell_rect(const oe_ui_obj_t *o, const oe_ui_table_ext_s *e, int r, int c, oe_gfx_rect_t *out) {
    const int rh = tb_row_h(o);
    int x = o->abs_x;
    for (int k = 0; k < c; k++) x += e->col_w[k];
    int w = e->col_w[c];
    for (int cc = c; cc + 1 < e->cols && (e->ctrl[r][cc] & OE_UI_TABLE_CTRL_MERGE_RIGHT); cc++) w += e->col_w[cc + 1];
    *out = oe_gfx_rect_t{ (int16_t)x, (int16_t)(o->abs_y + r * rh), (int16_t)(x + w - 1), (int16_t)(o->abs_y + (r + 1) * rh - 1) };
}

void tb_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    const oe_ui_table_ext_s *e = tb_ext(o);
    if (!e) return;
    const oe_bm_font_t *f = font_of(o);
    const uint16_t line = oe_rgb_to_be(rgb(o->style.border_color));
    const int rh = tb_row_h(o);
    for (int r = 0; r < e->rows; r++) {
        int y0 = o->abs_y + r * rh;
        if (y0 > clip->y1) break;
        if (y0 + rh - 1 < clip->y0) continue;
        for (int c = 0; c < e->cols; c++) {
            oe_gfx_rect_t cr, cl;
            tb_cell_rect(o, e, r, c, &cr);
            int cc = c;
            while (cc + 1 < e->cols && (e->ctrl[r][cc] & OE_UI_TABLE_CTRL_MERGE_RIGHT)) cc++;
            if (clip_to(cr, *clip, &cl)) {
                bool pressed = e->pr_row == r && e->pr_col == c;
                if (pressed) fill_rrect(s, cr.x0, cr.y0, cr.x1, cr.y1, 0, oe_rgb_to_be(rgb(dim(o->style.accent_color, 45))), &cl);
                // Grid lines: bottom of every row but the last, right of every cell but the last
                if (r + 1 < e->rows && cr.y1 >= cl.y0 && cr.y1 <= cl.y1)
                    for (int x = cl.x0; x <= cl.x1; x++) s->px[(size_t)cr.y1 * OE_DISP_W + x] = line;
                if (cc + 1 < e->cols && cr.x1 >= cl.x0 && cr.x1 <= cl.x1)
                    for (int y = cl.y0; y <= cl.y1; y++) s->px[(size_t)y * OE_DISP_W + cr.x1] = line;
                uint16_t off = e->off[r][c];
                if (off) {
                    oe_gfx_rect_t tc = cl; // Text stays inside its cell (LVGL crops / wraps)
                    tc.x0 = (int16_t)imax(tc.x0, cr.x0 + o->style.pad_x);
                    tc.x1 = (int16_t)imin(tc.x1, cr.x1 - o->style.pad_x);
                    if (tc.x0 <= tc.x1)
                        text_in(s, f, e->arena + off - 1, cr.x0 + o->style.pad_x, cr.y0, cr.x1 - cr.x0 + 1 - 2 * o->style.pad_x,
                                rh, o->style.text_align, rgb(o->style.text_color), &tc);
                }
            }
            c = cc;
        }
    }
}

void tb_invalidate_cell(oe_ui_ctx_t *ctx, const oe_ui_obj_t *o, uint16_t r, uint16_t c) {
    const oe_ui_table_ext_s *e = tb_ext(o);
    if (!e || r >= e->rows || c >= e->cols) return;
    oe_gfx_rect_t cr;
    tb_cell_rect(o, e, r, c, &cr);
    oe_dirty_mark(&ctx->dirty, cr.x0, cr.y0, cr.x1, cr.y1);
}

// ---- ops ----

void paint(void *surface, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    oe_gfx_surface_t *s = (oe_gfx_surface_t *)surface;
    if (o->type == OE_UI_TYPE_BTNMATRIX) bm_paint(s, o, clip);
    else if (o->type == OE_UI_TYPE_SPINBOX) sb_paint(s, o, clip);
    else if (o->type == OE_UI_TYPE_TABLE) tb_paint(s, o, clip);
}

void press(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y) {
    if (o->type == OE_UI_TYPE_BTNMATRIX) bm_press(ctx, o, x, y);
    else if (o->type == OE_UI_TYPE_TABLE) {
        oe_ui_table_ext_s *e = tb_ext(o);
        uint16_t r, c;
        if (e && tb_cell_at(o, x, y, &r, &c)) { e->pr_row = r; e->pr_col = c; tb_invalidate_cell(ctx, o, r, c); }
    }
}

void move(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y) {
    if (o->type == OE_UI_TYPE_BTNMATRIX) bm_move(ctx, o, x, y);
}

void release(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y, bool click) {
    if (o->type == OE_UI_TYPE_BTNMATRIX) bm_release(ctx, o, x, y, click);
    else if (o->type == OE_UI_TYPE_SPINBOX) sb_release(ctx, o, x, y, click);
    else if (o->type == OE_UI_TYPE_TABLE) {
        oe_ui_table_ext_s *e = tb_ext(o);
        if (!e) return;
        uint16_t pr = e->pr_row, pc = e->pr_col;
        e->pr_row = e->pr_col = OE_UI_TABLE_NONE;
        tb_invalidate_cell(ctx, o, pr, pc);
        uint16_t r, c;
        if (click && pr != OE_UI_TABLE_NONE && tb_cell_at(o, x, y, &r, &c) && r == pr && c == pc) {
            e->sel_row = r;
            e->sel_col = c;
            oe_ui_emit_value_changed(ctx, o, (int32_t)(r * 256 + c)); // LVGL: the selected cell changed
        }
    }
}

const oe_ui_grid_ops_t k_ops = { paint, press, move, release };

void base(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) {
    oe_ui_grid_ops = &k_ops;
    o->flags |= OE_UI_FLAG_CLICKABLE;
    o->style.has_bg       = true;
    o->style.bg_color     = ctx->theme.bg_card;
    o->style.border_color = ctx->theme.border;
    o->style.border_width = 1;
    o->style.radius       = 12;
}

} // namespace

// ---- button matrix API ----

oe_ui_obj_t *oe_ui_btnmatrix_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_BTNMATRIX, parent);
    if (!o) return NULL;
    base(ctx, o);
    o->w = 280;
    o->h = 150;
    o->style.pad_x = o->style.pad_y = 6;
    o->style.gap   = 6;
    o->style.track_color = ctx->theme.bg_card_elevated; // Buttons (LV_PART_ITEMS)
    o->data.bm_pressed = o->data.bm_selected = OE_UI_BM_NONE;
    static const char *const k_default[] = { "Btn1", "Btn2", "Btn3", "\n", "Btn4", "Btn5", "" }; // LVGL's
    oe_ui_btnmatrix_set_map(ctx, o, k_default);
    return o;
}

bool oe_ui_btnmatrix_set_map(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const char *const *map) {
    if (!ctx || !o || o->type != OE_UI_TYPE_BTNMATRIX || !map) return false;
    oe_ui_bm_ext_s *e = bm_take(o);
    if (!e) return false;
    o->data.bm_map = map;
    uint16_t n = 0;
    uint8_t rows = 1;
    e->row_first[0] = 0;
    bool fits = true;
    for (int i = 0; map[i] && map[i][0]; i++) {
        if (strcmp(map[i], "\n") == 0) {
            if (rows >= 16) { fits = false; break; }
            e->row_n[rows - 1] = (uint8_t)(n - e->row_first[rows - 1]);
            e->row_first[rows++] = (uint8_t)n;
            continue;
        }
        if (n >= OE_UI_BM_MAX_BUTTONS) { fits = false; break; }
        e->text[n++] = map[i];
    }
    e->row_n[rows - 1] = (uint8_t)(n - e->row_first[rows - 1]);
    if (n > e->count) memset(e->ctrl + e->count, 0, sizeof(uint16_t) * (size_t)(n - e->count)); // LVGL keeps old ctrls
    e->count = n;
    e->rows  = n ? rows : 0;
    o->data.bm_pressed = OE_UI_BM_NONE;
    if (o->data.bm_selected >= n) o->data.bm_selected = OE_UI_BM_NONE;
    oe_ui_invalidate(ctx, o);
    return fits;
}

void oe_ui_btnmatrix_set_ctrl(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t idx, uint16_t ctrl, bool on) {
    oe_ui_bm_ext_s *e = (o && o->type == OE_UI_TYPE_BTNMATRIX) ? bm_ext(o) : nullptr;
    if (!ctx || !e || idx >= e->count) return;
    if (on && (ctrl & OE_UI_BM_CTRL_CHECKED) && o->data.bm_one_check) {
        for (int k = 0; k < e->count; k++) e->ctrl[k] &= (uint16_t)~OE_UI_BM_CTRL_CHECKED;
    }
    if (on) e->ctrl[idx] |= ctrl;
    else e->ctrl[idx] &= (uint16_t)~ctrl;
    oe_ui_invalidate(ctx, o);
}

void oe_ui_btnmatrix_set_ctrl_all(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t ctrl, bool on) {
    oe_ui_bm_ext_s *e = (o && o->type == OE_UI_TYPE_BTNMATRIX) ? bm_ext(o) : nullptr;
    if (!e) return;
    for (uint16_t i = 0; i < e->count; i++) {
        if (on) e->ctrl[i] |= ctrl;
        else e->ctrl[i] &= (uint16_t)~ctrl;
    }
    if (on && (ctrl & OE_UI_BM_CTRL_CHECKED) && o->data.bm_one_check) { // Radio: keep the first
        for (uint16_t i = 1; i < e->count; i++) e->ctrl[i] &= (uint16_t)~OE_UI_BM_CTRL_CHECKED;
    }
    oe_ui_invalidate(ctx, o);
}

uint16_t oe_ui_btnmatrix_get_ctrl(const oe_ui_obj_t *o, uint16_t idx) {
    const oe_ui_bm_ext_s *e = (o && o->type == OE_UI_TYPE_BTNMATRIX) ? bm_ext(o) : nullptr;
    return (e && idx < e->count) ? e->ctrl[idx] : 0;
}

void oe_ui_btnmatrix_set_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t idx, uint8_t width) {
    oe_ui_bm_ext_s *e = (o && o->type == OE_UI_TYPE_BTNMATRIX) ? bm_ext(o) : nullptr;
    if (!ctx || !e || idx >= e->count) return;
    if (width < 1) width = 1;
    if (width > 15) width = 15;
    e->ctrl[idx] = (uint16_t)((e->ctrl[idx] & ~OE_UI_BM_CTRL_WIDTH_MASK) | width);
    oe_ui_invalidate(ctx, o);
}

uint16_t oe_ui_btnmatrix_count(const oe_ui_obj_t *o) {
    const oe_ui_bm_ext_s *e = (o && o->type == OE_UI_TYPE_BTNMATRIX) ? bm_ext(o) : nullptr;
    return e ? e->count : 0;
}

const char *oe_ui_btnmatrix_text(const oe_ui_obj_t *o, uint16_t idx) {
    const oe_ui_bm_ext_s *e = (o && o->type == OE_UI_TYPE_BTNMATRIX) ? bm_ext(o) : nullptr;
    return (e && idx < e->count) ? e->text[idx] : NULL;
}

bool oe_ui_btnmatrix_rect(const oe_ui_obj_t *o, uint16_t idx, oe_gfx_rect_t *r) {
    if (!o || o->type != OE_UI_TYPE_BTNMATRIX || !r) return false;
    const oe_ui_bm_ext_s *e = bm_ext(o);
    if (!e || idx >= e->count || (e->ctrl[idx] & OE_UI_BM_CTRL_HIDDEN)) return false;
    return bm_rect(o, idx, r);
}

// ---- spinbox API ----

oe_ui_obj_t *oe_ui_spinbox_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SPINBOX, parent);
    if (!o) return NULL;
    base(ctx, o);
    o->h = 44;
    o->style.pad_x = 10;
    o->style.radius = 10;
    o->style.font = &oe_font_ui_20;
    o->flags |= OE_UI_FLAG_SIZE_CONTENT;
    o->data.sb_digits = 5; // LVGL defaults: 5 digits, range -99999..99999, step 1
    o->data.min_val = -99999;
    o->data.max_val = 99999;
    o->data.sb_step = 1;
    sb_fit(ctx, o);
    return o;
}

void oe_ui_spinbox_set_format(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t digits, uint8_t sep) {
    if (!ctx || !o || o->type != OE_UI_TYPE_SPINBOX) return;
    if (digits < 1) digits = 1;
    if (digits > 10) digits = 10;
    o->data.sb_digits = digits;
    o->data.sb_sep = sep >= digits ? 0 : sep;
    int32_t lim = digits >= 10 ? 2147483647 : pow10i(digits) - 1;
    if (o->data.max_val > lim) o->data.max_val = lim;
    if (o->data.min_val < -lim) o->data.min_val = -lim;
    if (o->data.sb_step > pow10i(digits - 1)) o->data.sb_step = pow10i(digits - 1);
    oe_ui_spinbox_set_value(ctx, o, o->data.value);
    sb_fit(ctx, o);
}

void oe_ui_spinbox_set_range(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t min, int32_t max) {
    if (!ctx || !o || o->type != OE_UI_TYPE_SPINBOX || min > max) return;
    o->data.min_val = min;
    o->data.max_val = max;
    const int64_t span = (int64_t)max - (int64_t)min;
    if (span > 0 && (int64_t)o->data.sb_step > span) { // LVGL: the step fits the range
        int64_t s = 1;
        while (s * 10 <= span) s *= 10;
        o->data.sb_step = (int32_t)s;
    }
    oe_ui_spinbox_set_value(ctx, o, o->data.value);
    sb_fit(ctx, o);
}

void oe_ui_spinbox_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t v) {
    if (!ctx || !o || o->type != OE_UI_TYPE_SPINBOX) return;
    if (v < o->data.min_val) v = o->data.min_val;
    if (v > o->data.max_val) v = o->data.max_val;
    if (v == o->data.value) return;
    o->data.value = v;
    oe_ui_invalidate(ctx, o);
}

void oe_ui_spinbox_set_step(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t step) {
    if (!ctx || !o || o->type != OE_UI_TYPE_SPINBOX || step < 1) return;
    const int64_t top = pow10i(o->data.sb_digits - 1);
    int64_t s = 1;
    while (s * 10 <= (int64_t)step && s < top) s *= 10; // A power of ten within the digits
    if ((int32_t)s == o->data.sb_step) return;
    o->data.sb_step = (int32_t)s;
    oe_ui_invalidate(ctx, o);
}

void oe_ui_spinbox_step_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int dir, bool user) {
    if (!ctx || !o || o->type != OE_UI_TYPE_SPINBOX || dir == 0) return;
    const int64_t v = o->data.value, s = o->data.sb_step;
    int64_t n = v + (dir > 0 ? s : -s);
    if (n > o->data.max_val) n = o->data.sb_rollover && v == o->data.max_val ? o->data.min_val : o->data.max_val;
    if (n < o->data.min_val) n = o->data.sb_rollover && v == o->data.min_val ? o->data.max_val : o->data.min_val;
    if (n == v) return;
    o->data.value = (int32_t)n;
    oe_ui_invalidate(ctx, o);
    if (user) oe_ui_emit_value_changed(ctx, o, (int32_t)n);
}

void oe_ui_spinbox_move_cursor(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int dir) {
    if (!ctx || !o || o->type != OE_UI_TYPE_SPINBOX) return;
    int32_t top = pow10i(o->data.sb_digits - 1);
    int32_t s = o->data.sb_step;
    if (dir < 0) s = s >= top ? top : s * 10; // Toward bigger digits; stops at the ends (LVGL)
    else s = s <= 1 ? 1 : s / 10;
    o->data.sb_step = s;
    oe_ui_invalidate(ctx, o);
}

int oe_ui_spinbox_text(const oe_ui_obj_t *o, char *buf, int size) {
    if (!o || o->type != OE_UI_TYPE_SPINBOX || !buf || size <= 0) return 0;
    return sb_text(o, buf, size);
}

// ---- table API ----

oe_ui_obj_t *oe_ui_table_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_TABLE, parent);
    if (!o) return NULL;
    base(ctx, o);
    o->style.radius = 0;
    o->style.border_width = 0; // Grid lines separate the cells
    o->style.pad_x = 8;
    o->style.pad_y = 8;
    o->style.text_align = OE_UI_TEXT_AUTO;
    o->flags |= OE_UI_FLAG_SIZE_CONTENT | OE_UI_FLAG_CLIP_CHILD;
    if (!tb_take(o)) { oe_ui_obj_delete(ctx, o); return NULL; }
    oe_ui_table_set_size(ctx, o, 1, 1); // LVGL: one empty cell
    return o;
}

bool oe_ui_table_set_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t rows, uint16_t cols) {
    oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    if (!ctx || !e) return false;
    bool fits = rows <= OE_UI_TABLE_MAX_ROWS && cols <= OE_UI_TABLE_MAX_COLS;
    if (rows > OE_UI_TABLE_MAX_ROWS) rows = OE_UI_TABLE_MAX_ROWS;
    if (cols > OE_UI_TABLE_MAX_COLS) cols = OE_UI_TABLE_MAX_COLS;
    for (int r = 0; r < OE_UI_TABLE_MAX_ROWS; r++) // Cells outside the new size are dropped
        for (int c = 0; c < OE_UI_TABLE_MAX_COLS; c++)
            if (r >= rows || c >= cols) { e->off[r][c] = 0; e->ctrl[r][c] = 0; }
    e->rows = rows;
    e->cols = cols;
    if (e->sel_row >= rows || e->sel_col >= cols) e->sel_row = e->sel_col = OE_UI_TABLE_NONE;
    tb_compact(e);
    tb_fit(ctx, o);
    return fits;
}

void oe_ui_table_set_col_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t col, int16_t w) {
    oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    if (!ctx || !e || col >= OE_UI_TABLE_MAX_COLS || w < 1) return;
    e->col_w[col] = w;
    tb_fit(ctx, o);
}

bool oe_ui_table_set_cell(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t row, uint16_t col, const char *txt) {
    oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    if (!ctx || !e || row >= OE_UI_TABLE_MAX_ROWS || col >= OE_UI_TABLE_MAX_COLS) return false;
    if (row >= e->rows || col >= e->cols) { // LVGL grows the table to fit
        oe_ui_table_set_size(ctx, o, (uint16_t)(row >= e->rows ? row + 1 : e->rows), (uint16_t)(col >= e->cols ? col + 1 : e->cols));
    }
    if (!txt) txt = "";
    const char *cur = e->off[row][col] ? e->arena + e->off[row][col] - 1 : "";
    if (strcmp(cur, txt) == 0) return true;
    size_t n = strlen(txt) + 1;
    e->off[row][col] = 0;
    if (e->used + n > sizeof(e->arena)) tb_compact(e);
    bool fits = e->used + n <= sizeof(e->arena);
    if (fits && n > 1) {
        memcpy(e->arena + e->used, txt, n);
        e->off[row][col] = (uint16_t)(e->used + 1);
        e->used = (uint16_t)(e->used + n);
    }
    tb_invalidate_cell(ctx, o, row, col);
    return fits;
}

const char *oe_ui_table_get_cell(const oe_ui_obj_t *o, uint16_t row, uint16_t col) {
    const oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    if (!e || row >= e->rows || col >= e->cols) return "";
    return e->off[row][col] ? e->arena + e->off[row][col] - 1 : "";
}

void oe_ui_table_set_cell_ctrl(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t row, uint16_t col, uint8_t ctrl, bool on) {
    oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    if (!ctx || !e || row >= e->rows || col >= e->cols) return;
    if (on) e->ctrl[row][col] |= ctrl;
    else e->ctrl[row][col] &= (uint8_t)~ctrl;
    oe_ui_invalidate(ctx, o);
}

uint8_t oe_ui_table_get_cell_ctrl(const oe_ui_obj_t *o, uint16_t row, uint16_t col) {
    const oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    return (e && row < e->rows && col < e->cols) ? e->ctrl[row][col] : 0;
}

uint16_t oe_ui_table_rows(const oe_ui_obj_t *o) { const oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr; return e ? e->rows : 0; }
uint16_t oe_ui_table_cols(const oe_ui_obj_t *o) { const oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr; return e ? e->cols : 0; }
int16_t  oe_ui_table_col_width(const oe_ui_obj_t *o, uint16_t col) {
    const oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    return (e && col < OE_UI_TABLE_MAX_COLS) ? e->col_w[col] : 0;
}
void oe_ui_table_selected(const oe_ui_obj_t *o, uint16_t *row, uint16_t *col) {
    const oe_ui_table_ext_s *e = (o && o->type == OE_UI_TYPE_TABLE) ? tb_ext(o) : nullptr;
    if (row) *row = e ? e->sel_row : OE_UI_TABLE_NONE;
    if (col) *col = e ? e->sel_col : OE_UI_TABLE_NONE;
}
int oe_ui_table_row_height(const oe_ui_obj_t *o) { return o ? tb_row_h(o) : 0; }
