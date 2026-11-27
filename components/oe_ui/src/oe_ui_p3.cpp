// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 2b: Priority-3 Widgets (Calendar, QR Code, Spangroup, Animated GIF).
//
// Architectural invariants:
// - 0 B extra internal DRAM: every widget pool & LZW scratch buffer uses EXT_RAM_BSS_ATTR.
// - Dead-code strippable: reached from oe_ui_core.cpp / oe_ui_render.cpp exclusively via
//   `oe_ui_p3_ops` (installed on first P3 widget create).
// - Host-compilable with -Wall -Wextra -Werror and ASan/UBSan clean.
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

// ============================================================================
// Extension Pool Structures (all placed in PSRAM via EXT_RAM_BSS_ATTR)
// ============================================================================

#define OE_CAL_MAX_HIGHLIGHT 16
#define OE_QR_MAX_SIZE       33 // QR Version 4 = 33x33 modules
#define OE_GIF_MAX_DIM       128

struct oe_ui_cal_ext_s {
    const oe_ui_obj_t *owner;
    oe_ui_cal_date_t   today;
    uint16_t           shown_year;
    uint8_t            shown_month;
    oe_ui_cal_date_t   selected;
    bool               has_selected;
    oe_ui_cal_date_t   highlighted[OE_CAL_MAX_HIGHLIGHT];
    uint8_t            highlighted_count;
};

struct oe_ui_qr_ext_s {
    const oe_ui_obj_t *owner;
    oe_ui_color_t      dark_color;
    oe_ui_color_t      light_color;
    uint8_t            size; // 0 = empty, else 21 / 25 / 29 / 33
    uint8_t            modules[OE_QR_MAX_SIZE * OE_QR_MAX_SIZE];
};

struct oe_ui_span_ext_s {
    const oe_ui_obj_t *owner;
    oe_ui_span_t       spans[OE_UI_SPANGROUP_MAX_SPANS];
    uint8_t            count;
};

struct oe_ui_gif_ext_s {
    const oe_ui_obj_t *owner;
    const uint8_t     *src;
    uint32_t           src_len;
    uint32_t           pos;
    uint32_t           first_frame_pos;
    uint16_t           w, h;
    uint16_t           gct[256];
    uint16_t           lct[256];
    uint16_t           gct_size;
    uint16_t           bg_be;
    bool               has_gct;
    bool               valid;
    bool               playing;
    uint8_t            prev_disposal;
    uint16_t           prev_x, prev_y, prev_w, prev_h;
    uint32_t           delay_ms;
    int64_t            next_frame_us;
    uint32_t           frame_count;
    uint16_t           fb[OE_GIF_MAX_DIM * OE_GIF_MAX_DIM];
};

namespace {

constexpr int kCalPool  = 4;
constexpr int kQrPool   = 4;
constexpr int kSpanPool = 8;
constexpr int kGifPool  = 2;

EXT_RAM_BSS_ATTR oe_ui_cal_ext_s  s_cal[kCalPool];
EXT_RAM_BSS_ATTR oe_ui_qr_ext_s   s_qr[kQrPool];
EXT_RAM_BSS_ATTR oe_ui_span_ext_s s_span[kSpanPool];
EXT_RAM_BSS_ATTR oe_ui_gif_ext_s  s_gif[kGifPool];

// Shared LZW decode scratch tables in PSRAM (used synchronously during frame decode)
struct gif_lzw_scratch_t {
    uint16_t prefix[4096];
    uint8_t  suffix[4096];
    uint8_t  stack[4096];
};
EXT_RAM_BSS_ATTR gif_lzw_scratch_t s_lzw;

// Shared QR encode scratch buffers in PSRAM (eliminates ~3.4 KB stack frame in qr_encode)
struct qr_enc_scratch_t {
    uint8_t cw[100];
    uint8_t base[OE_QR_MAX_SIZE * OE_QR_MAX_SIZE];
    uint8_t func[OE_QR_MAX_SIZE * OE_QR_MAX_SIZE];
    uint8_t trial[OE_QR_MAX_SIZE * OE_QR_MAX_SIZE];
};
EXT_RAM_BSS_ATTR qr_enc_scratch_t s_qr_scratch;

// ============================================================================
// Shared Drawing & Math Helpers
// ============================================================================

inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }
inline oe_rgb_t to_rgb(oe_ui_color_t c) { return oe_rgb(c.r, c.g, c.b); }
inline uint16_t to_be(oe_ui_color_t c) { return oe_rgb565_be(c.r, c.g, c.b); }
inline const oe_bm_font_t *font_of(const oe_ui_obj_t *o) {
    return (o && o->style.font) ? o->style.font : &oe_font_ui_15;
}

void fill_rect_clipped(oe_gfx_surface_t *s, int x0, int y0, int x1, int y1,
                       uint16_t be, const oe_gfx_rect_t *clip) {
    int cx0 = imax(imax(x0, clip->x0), 0);
    int cy0 = imax(imax(y0, clip->y0), 0);
    int cx1 = imin(imin(x1, clip->x1), OE_DISP_W - 1);
    int cy1 = imin(imin(y1, clip->y1), s->height - 1);
    if (cx0 > cx1 || cy0 > cy1) return;
    for (int y = cy0; y <= cy1; y++) {
        uint16_t *row = s->px + (size_t)y * OE_DISP_W;
        for (int x = cx0; x <= cx1; x++) row[x] = be;
    }
    oe_gfx_mark_dirty(s, cx0, cy0, cx1, cy1);
}

void stroke_rect_clipped(oe_gfx_surface_t *s, int x0, int y0, int x1, int y1,
                         uint16_t be, const oe_gfx_rect_t *clip) {
    if (x0 > x1 || y0 > y1) return;
    fill_rect_clipped(s, x0, y0, x1, y0, be, clip);
    fill_rect_clipped(s, x0, y1, x1, y1, be, clip);
    fill_rect_clipped(s, x0, y0, x0, y1, be, clip);
    fill_rect_clipped(s, x1, y0, x1, y1, be, clip);
}

void draw_text_centered_in(oe_gfx_surface_t *s, const oe_bm_font_t *f, const char *txt,
                           int x0, int y0, int w, int h, oe_rgb_t col,
                           const oe_gfx_rect_t *clip) {
    if (!txt || !*txt) return;
    int tw = oe_gfx_text_width(f, txt);
    int tx = x0 + (w - tw) / 2;
    int ty = y0 + (h - (int)f->line_height) / 2;
    oe_gfx_draw_text_clipped(s, f, tx, ty, txt, col, 255, clip);
}

bool intersect_obj_clip(const oe_ui_obj_t *o, const oe_gfx_rect_t *clip, oe_gfx_rect_t *out) {
    if (!o || !clip || !out || o->w <= 0 || o->h <= 0) return false;
    int x0 = imax(clip->x0, o->abs_x);
    int y0 = imax(clip->y0, o->abs_y);
    int x1 = imin(clip->x1, o->abs_x + o->w - 1);
    int y1 = imin(clip->y1, o->abs_y + o->h - 1);
    if (x0 > x1 || y0 > y1) return false;
    out->x0 = (int16_t)x0;
    out->y0 = (int16_t)y0;
    out->x1 = (int16_t)x1;
    out->y1 = (int16_t)y1;
    return true;
}

void p3_on_delete(oe_ui_obj_t *o) {
    if (!o) return;
    switch (o->type) {
        case OE_UI_TYPE_CALENDAR:
            if (o->data.cal && o->data.cal->owner == o) {
                o->data.cal->owner = nullptr;
                o->data.cal = nullptr;
            }
            break;
        case OE_UI_TYPE_QRCODE:
            if (o->data.qr && o->data.qr->owner == o) {
                o->data.qr->owner = nullptr;
                o->data.qr = nullptr;
            }
            break;
        case OE_UI_TYPE_SPANGROUP:
            if (o->data.span && o->data.span->owner == o) {
                o->data.span->owner = nullptr;
                o->data.span = nullptr;
            }
            break;
        case OE_UI_TYPE_GIF:
            if (o->data.gif && o->data.gif->owner == o) {
                o->data.gif->owner   = nullptr;
                o->data.gif->playing = false;
                o->data.gif->valid   = false;
                o->data.gif = nullptr;
            }
            break;
        default:
            break;
    }
}

// ============================================================================
// 1. CALENDAR (Howard Hinnant pure-integer date math)
// ============================================================================

bool cal_is_leap(uint16_t y) {
    return (y % 4u == 0u && y % 100u != 0u) || (y % 400u == 0u);
}

uint8_t cal_days_in_month(uint16_t y, uint8_t m) {
    static const uint8_t kDim[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m < 1 || m > 12) return 30;
    if (m == 2 && cal_is_leap(y)) return 29;
    return kDim[m - 1];
}

// Howard Hinnant days_from_civil: days since 1970-01-01 (Thursday = 4)
int32_t cal_days_from_civil(uint16_t y, uint8_t m, uint8_t d) {
    int32_t yr = (int32_t)y - (m <= 2 ? 1 : 0);
    int32_t era = (yr >= 0 ? yr : yr - 399) / 400;
    uint32_t yoe = (uint32_t)(yr - era * 400);
    uint32_t doy = (153u * (uint32_t)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (uint32_t)d - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

// 0 = Sunday, 1 = Monday, ..., 6 = Saturday
int cal_weekday(uint16_t y, uint8_t m, uint8_t d) {
    int32_t z = cal_days_from_civil(y, m, d);
    int32_t r = (z + 4) % 7;
    return (r < 0) ? (r + 7) : r;
}

oe_ui_cal_ext_s *cal_ext(const oe_ui_obj_t *o) {
    if (!o || !o->in_use || o->type != OE_UI_TYPE_CALENDAR) return nullptr;
    oe_ui_cal_ext_s *e = o->data.cal;
    return (e && e->owner == o) ? e : nullptr;
}

oe_ui_cal_ext_s *cal_take(oe_ui_obj_t *o) {
    if (oe_ui_cal_ext_s *e = cal_ext(o)) return e;
    oe_ui_add_delete_listener(p3_on_delete);
    for (int i = 0; i < kCalPool; i++) {
        const oe_ui_obj_t *ow = s_cal[i].owner;
        if (ow && ow->in_use && ow->type == OE_UI_TYPE_CALENDAR && ow->data.cal == &s_cal[i]) continue;
        memset(&s_cal[i], 0, sizeof(s_cal[i]));
        s_cal[i].owner       = o;
        s_cal[i].today       = { 2026, 1, 1 };
        s_cal[i].shown_year  = 2026;
        s_cal[i].shown_month = 1;
        o->data.cal          = &s_cal[i];
        return &s_cal[i];
    }
    return nullptr;
}

struct cal_geom_t {
    int pad;
    int gx, gy_hdr, hdr_h;
    int gy_dow, dow_h;
    int gy_grid, gw, gh;
    int cw, ch;
};

cal_geom_t cal_geometry(const oe_ui_obj_t *o) {
    cal_geom_t g = {};
    g.pad    = 6;
    g.gx     = o->abs_x + g.pad;
    g.gw     = imax(14, o->w - 2 * g.pad);
    int ih   = imax(48, o->h - 2 * g.pad);
    g.hdr_h  = imax(20, (ih * 18) / 100);
    g.dow_h  = imax(14, (ih * 13) / 100);
    g.gy_hdr = o->abs_y + g.pad;
    g.gy_dow = g.gy_hdr + g.hdr_h;
    g.gy_grid = g.gy_dow + g.dow_h;
    g.gh     = imax(12, o->abs_y + o->h - g.pad - g.gy_grid);
    g.cw     = imax(2, g.gw / 7);
    g.ch     = imax(2, g.gh / 6);
    return g;
}

void cal_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    const oe_ui_cal_ext_s *e = cal_ext(o);
    if (!e || o->w < 28 || o->h < 40) return;

    oe_gfx_rect_t wclip;
    if (!intersect_obj_clip(o, clip, &wclip)) return;

    const oe_bm_font_t *f = font_of(o);
    const cal_geom_t g = cal_geometry(o);
    const oe_rgb_t fg = to_rgb(o->style.text_color);
    const oe_rgb_t acc = to_rgb(o->style.accent_color);
    const oe_rgb_t muted = oe_rgb((uint8_t)((o->style.text_color.r + o->style.bg_color.r) / 2),
                                  (uint8_t)((o->style.text_color.g + o->style.bg_color.g) / 2),
                                  (uint8_t)((o->style.text_color.b + o->style.bg_color.b) / 2));
    const uint16_t acc_be = to_be(o->style.accent_color);

    // Header: "<  YYYY-MM  >"
    char hdr[16];
    snprintf(hdr, sizeof(hdr), "%04u-%02u", (unsigned)e->shown_year, (unsigned)e->shown_month);
    int arrow_w = imax(20, g.gw / 5);
    draw_text_centered_in(s, f, "<", g.gx, g.gy_hdr, arrow_w, g.hdr_h, acc, &wclip);
    draw_text_centered_in(s, f, hdr, g.gx + arrow_w, g.gy_hdr, g.gw - 2 * arrow_w, g.hdr_h, fg, &wclip);
    draw_text_centered_in(s, f, ">", g.gx + g.gw - arrow_w, g.gy_hdr, arrow_w, g.hdr_h, acc, &wclip);

    // Weekday strip
    static const char *const kDow[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
    for (int c = 0; c < 7; c++) {
        draw_text_centered_in(s, f, kDow[c], g.gx + c * g.cw, g.gy_dow, g.cw, g.dow_h, muted, &wclip);
    }

    // 6x7 day grid
    int first_dow = cal_weekday(e->shown_year, e->shown_month, 1);
    int dim = cal_days_in_month(e->shown_year, e->shown_month);
    for (int d = 1; d <= dim; d++) {
        int idx = first_dow + (d - 1);
        int row = idx / 7;
        int col = idx % 7;
        if (row >= 6) break;
        int cx = g.gx + col * g.cw;
        int cy = g.gy_grid + row * g.ch;

        bool is_sel = e->has_selected &&
                      e->selected.year == e->shown_year &&
                      e->selected.month == e->shown_month &&
                      e->selected.day == (uint8_t)d;
        bool is_today = e->today.year == e->shown_year &&
                        e->today.month == e->shown_month &&
                        e->today.day == (uint8_t)d;
        bool is_hl = false;
        for (int h = 0; h < e->highlighted_count; h++) {
            if (e->highlighted[h].year == e->shown_year &&
                e->highlighted[h].month == e->shown_month &&
                e->highlighted[h].day == (uint8_t)d) {
                is_hl = true;
                break;
            }
        }

        if (is_sel) {
            fill_rect_clipped(s, cx + 1, cy + 1, cx + g.cw - 2, cy + g.ch - 2, acc_be, &wclip);
        } else if (is_today) {
            stroke_rect_clipped(s, cx + 1, cy + 1, cx + g.cw - 2, cy + g.ch - 2, acc_be, &wclip);
        }

        char dbuf[4];
        snprintf(dbuf, sizeof(dbuf), "%d", d);
        oe_rgb_t dcol = is_sel ? oe_rgb(255, 255, 255) : fg;
        draw_text_centered_in(s, f, dbuf, cx, cy, g.cw, g.ch, dcol, &wclip);

        if (is_hl) {
            uint16_t dot_be = is_sel ? oe_rgb565_be(255, 255, 255) : acc_be;
            int dx = cx + g.cw / 2;
            int dy = cy + g.ch - 3;
            fill_rect_clipped(s, dx - 1, dy - 1, dx + 1, dy + 1, dot_be, &wclip);
        }
    }
}

void cal_tap(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y) {
    oe_ui_cal_ext_s *e = cal_ext(o);
    if (!e) return;
    const cal_geom_t g = cal_geometry(o);

    // Header navigation arrows (< / >)
    if (y >= g.gy_hdr && y < g.gy_hdr + g.hdr_h) {
        int third = g.gw / 3;
        if (x < g.gx + third) {
            if (e->shown_month > 1) {
                e->shown_month--;
            } else if (e->shown_year > 1) {
                e->shown_year--;
                e->shown_month = 12;
            }
            oe_ui_invalidate(ctx, o);
        } else if (x >= g.gx + g.gw - third) {
            if (e->shown_month < 12) {
                e->shown_month++;
            } else if (e->shown_year < 9999) {
                e->shown_year++;
                e->shown_month = 1;
            }
            oe_ui_invalidate(ctx, o);
        }
        return;
    }

    // 6x7 day grid hit-test
    if (y >= g.gy_grid && y < g.gy_grid + g.ch * 6 && x >= g.gx && x < g.gx + g.cw * 7) {
        int col = (x - g.gx) / g.cw;
        int row = (y - g.gy_grid) / g.ch;
        int first_dow = cal_weekday(e->shown_year, e->shown_month, 1);
        int dim = cal_days_in_month(e->shown_year, e->shown_month);
        int day = row * 7 + col - first_dow + 1;
        if (day >= 1 && day <= dim) {
            e->selected.year  = e->shown_year;
            e->selected.month = e->shown_month;
            e->selected.day   = (uint8_t)day;
            e->has_selected   = true;
            o->data.value     = (int32_t)e->shown_year * 10000 + (int32_t)e->shown_month * 100 + day;
            oe_ui_invalidate(ctx, o);
            oe_ui_emit_value_changed(ctx, o, o->data.value);
        }
    }
}

// ============================================================================
// 2. QR CODE (Clean-room ISO/IEC 18004 Version 1-4 Byte-Mode ECC-L)
// ============================================================================

oe_ui_qr_ext_s *qr_ext(const oe_ui_obj_t *o) {
    if (!o || !o->in_use || o->type != OE_UI_TYPE_QRCODE) return nullptr;
    oe_ui_qr_ext_s *e = o->data.qr;
    return (e && e->owner == o) ? e : nullptr;
}

oe_ui_qr_ext_s *qr_take(oe_ui_obj_t *o) {
    if (oe_ui_qr_ext_s *e = qr_ext(o)) return e;
    oe_ui_add_delete_listener(p3_on_delete);
    for (int i = 0; i < kQrPool; i++) {
        const oe_ui_obj_t *ow = s_qr[i].owner;
        if (ow && ow->in_use && ow->type == OE_UI_TYPE_QRCODE && ow->data.qr == &s_qr[i]) continue;
        memset(&s_qr[i], 0, sizeof(s_qr[i]));
        s_qr[i].owner       = o;
        s_qr[i].dark_color  = oe_ui_rgb(0, 0, 0);
        s_qr[i].light_color = oe_ui_rgb(255, 255, 255);
        o->data.qr          = &s_qr[i];
        return &s_qr[i];
    }
    return nullptr;
}

uint8_t qr_gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1u) r ^= a;
        bool hi = (a & 0x80u) != 0;
        a = (uint8_t)(a << 1);
        if (hi) a ^= 0x1Du; // Primitive polynomial 0x11D
        b >>= 1;
    }
    return r;
}

void qr_rs_compute(const uint8_t *data, int data_len, uint8_t *ec_out, int ec_len) {
    uint8_t gen[21];
    memset(gen, 0, sizeof(gen));
    gen[0] = 1;
    uint8_t root = 1;
    for (int i = 0; i < ec_len; i++) {
        for (int j = i + 1; j >= 1; j--) {
            gen[j] = (uint8_t)(gen[j] ^ qr_gf_mul(gen[j - 1], root));
        }
        root = qr_gf_mul(root, 2);
    }
    // gen[0..ec_len] has leading coeff 1 at gen[0], constant term at gen[ec_len]
    memset(ec_out, 0, (size_t)ec_len);
    for (int i = 0; i < data_len; i++) {
        uint8_t factor = (uint8_t)(data[i] ^ ec_out[0]);
        memmove(ec_out, ec_out + 1, (size_t)(ec_len - 1));
        ec_out[ec_len - 1] = 0;
        for (int j = 0; j < ec_len; j++) {
            ec_out[j] = (uint8_t)(ec_out[j] ^ qr_gf_mul(gen[j + 1], factor));
        }
    }
}

bool qr_mask_bit(int mask, int x, int y) {
    switch (mask) {
        case 0: return ((x + y) % 2) == 0;
        case 1: return (y % 2) == 0;
        case 2: return (x % 3) == 0;
        case 3: return ((x + y) % 3) == 0;
        case 4: return (((y / 2) + (x / 3)) % 2) == 0;
        case 5: return (((x * y) % 2) + ((x * y) % 3)) == 0;
        case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
        case 7: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
        default: return false;
    }
}

void qr_write_format(uint8_t *mods, int sz, int mask) {
    // EC level L = 01 (binary) -> 5-bit data = (1 << 3) | mask
    uint32_t d5 = (1u << 3) | (uint32_t)(mask & 7);
    uint32_t rem = d5 << 10;
    for (int i = 14; i >= 10; i--) {
        if (rem & (1u << i)) rem ^= (0x537u << (i - 10));
    }
    uint32_t fmt = ((d5 << 10) | rem) ^ 0x5412u;

    auto set = [&](int x, int y, uint32_t bit) { mods[y * sz + x] = (uint8_t)(bit ? 1 : 0); };
    for (int i = 0; i <= 5; i++) set(8, i, (fmt >> i) & 1u);
    set(8, 7, (fmt >> 6) & 1u);
    set(8, 8, (fmt >> 7) & 1u);
    set(7, 8, (fmt >> 8) & 1u);
    for (int i = 9; i <= 14; i++) set(14 - i, 8, (fmt >> i) & 1u);

    for (int i = 0; i <= 7; i++) set(sz - 1 - i, 8, (fmt >> i) & 1u);
    for (int i = 8; i <= 14; i++) set(8, sz - 15 + i, (fmt >> i) & 1u);
}

int qr_penalty(const uint8_t *mods, int sz) {
    int pen = 0;
    // Rule 1: adjacent modules in row/col of same color
    for (int y = 0; y < sz; y++) {
        int run = 1;
        for (int x = 1; x < sz; x++) {
            if (mods[y * sz + x] == mods[y * sz + x - 1]) {
                run++;
                if (run == 5) pen += 3;
                else if (run > 5) pen += 1;
            } else {
                run = 1;
            }
        }
    }
    for (int x = 0; x < sz; x++) {
        int run = 1;
        for (int y = 1; y < sz; y++) {
            if (mods[y * sz + x] == mods[(y - 1) * sz + x]) {
                run++;
                if (run == 5) pen += 3;
                else if (run > 5) pen += 1;
            } else {
                run = 1;
            }
        }
    }
    // Rule 2: 2x2 blocks of same color
    for (int y = 0; y < sz - 1; y++) {
        for (int x = 0; x < sz - 1; x++) {
            uint8_t v = mods[y * sz + x];
            if (v == mods[y * sz + x + 1] && v == mods[(y + 1) * sz + x] && v == mods[(y + 1) * sz + x + 1]) {
                pen += 3;
            }
        }
    }
    // Rule 4: dark/light balance
    int dark = 0;
    int total = sz * sz;
    for (int i = 0; i < total; i++) dark += mods[i] ? 1 : 0;
    int k = abs(dark * 20 - total * 10) / total;
    pen += k * 10;
    return pen;
}

bool qr_encode(oe_ui_qr_ext_s *e, const uint8_t *data, uint32_t len) {
    if (!e || (!data && len > 0) || len > 78u) return false;

    // Version 1..4 ECC-L single-block parameters (ISO/IEC 18004)
    static const struct {
        uint8_t size;
        uint8_t max_bytes;
        uint8_t data_cw;
        uint8_t ec_cw;
        uint8_t align_c; // 0 for V1, else center of single alignment pattern (c, c)
    } kVer[4] = {
        { 21, 17, 19,  7,  0 },
        { 25, 32, 34, 10, 18 },
        { 29, 53, 55, 15, 22 },
        { 33, 78, 80, 20, 26 },
    };

    int v = 0;
    while (v < 4 && len > kVer[v].max_bytes) v++;
    if (v >= 4) return false;

    const int sz      = kVer[v].size;
    const int data_cw = kVer[v].data_cw;
    const int ec_cw   = kVer[v].ec_cw;
    const int tot_cw  = data_cw + ec_cw;

    // Build byte-mode bitstream
    uint8_t *cw = s_qr_scratch.cw;
    memset(cw, 0, sizeof(s_qr_scratch.cw));
    int bit_pos = 0;
    auto push_bits = [&](uint32_t val, int nbits) {
        for (int i = nbits - 1; i >= 0; i--) {
            if ((val >> i) & 1u) cw[bit_pos >> 3] |= (uint8_t)(1u << (7 - (bit_pos & 7)));
            bit_pos++;
        }
    };
    push_bits(0x4u, 4); // Byte mode indicator
    push_bits(len, 8);  // Character count indicator (8 bits for V1-V9)
    for (uint32_t i = 0; i < len; i++) push_bits(data[i], 8);
    int rem_bits = data_cw * 8 - bit_pos;
    push_bits(0u, imin(4, rem_bits));
    while (bit_pos & 7) push_bits(0u, 1);
    int byte_idx = bit_pos >> 3;
    const uint8_t pad_bytes[2] = { 0xEC, 0x11 };
    int p = 0;
    while (byte_idx < data_cw) cw[byte_idx++] = pad_bytes[(p++) & 1];

    // Append Reed-Solomon ECC codewords
    qr_rs_compute(cw, data_cw, cw + data_cw, ec_cw);

    // Place function patterns
    uint8_t *base = s_qr_scratch.base;
    uint8_t *func = s_qr_scratch.func;
    memset(base, 0, sizeof(s_qr_scratch.base));
    memset(func, 0, sizeof(s_qr_scratch.func));

    auto set_func = [&](int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= sz || y >= sz) return;
        base[y * sz + x] = dark ? 1u : 0u;
        func[y * sz + x] = 1u;
    };

    // 3 Finder patterns + 1px separators
    const int fpos[3][2] = { { 0, 0 }, { sz - 7, 0 }, { 0, sz - 7 } };
    for (int f = 0; f < 3; f++) {
        int fx = fpos[f][0], fy = fpos[f][1];
        for (int dy = -1; dy <= 7; dy++) {
            for (int dx = -1; dx <= 7; dx++) {
                int ax = dx - 3, ay = dy - 3;
                int dist = imax(abs(ax), abs(ay));
                bool dark = (dx >= 0 && dx < 7 && dy >= 0 && dy < 7) && (dist != 2 && dist != 4);
                set_func(fx + dx, fy + dy, dark);
            }
        }
    }

    // Timing patterns
    for (int i = 8; i < sz - 8; i++) {
        set_func(i, 6, (i % 2) == 0);
        set_func(6, i, (i % 2) == 0);
    }

    // Alignment pattern (V2-V4)
    if (kVer[v].align_c > 0) {
        int c = kVer[v].align_c;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -2; dx <= 2; dx++) {
                int dist = imax(abs(dx), abs(dy));
                set_func(c + dx, c + dy, dist != 1);
            }
        }
    }

    // Reserve format info strips + dark module
    for (int i = 0; i <= 8; i++) {
        if (!func[8 * sz + i]) set_func(i, 8, false);
        if (!func[i * sz + 8]) set_func(8, i, false);
    }
    for (int i = 0; i < 8; i++) {
        set_func(sz - 1 - i, 8, false);
        set_func(8, sz - 1 - i, false);
    }
    set_func(8, sz - 8, true); // Dark module

    // Place data + ECC bits in standard 2-col zigzag
    int total_bits = tot_cw * 8;
    int bi = 0;
    bool upward = true;
    for (int right = sz - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5; // Skip vertical timing column
        for (int step = 0; step < sz; step++) {
            int y = upward ? (sz - 1 - step) : step;
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                if (func[y * sz + x]) continue;
                bool bit = false;
                if (bi < total_bits) {
                    bit = ((cw[bi >> 3] >> (7 - (bi & 7))) & 1u) != 0;
                    bi++;
                }
                base[y * sz + x] = bit ? 1u : 0u;
            }
        }
        upward = !upward;
    }

    // Evaluate masks 0..7 and pick lowest penalty
    uint8_t *trial = s_qr_scratch.trial;
    int best_mask = 0;
    int best_pen  = 0x7FFFFFFF;
    for (int m = 0; m < 8; m++) {
        for (int y = 0; y < sz; y++) {
            for (int x = 0; x < sz; x++) {
                int idx = y * sz + x;
                uint8_t vbit = base[idx];
                if (!func[idx] && qr_mask_bit(m, x, y)) vbit ^= 1u;
                trial[idx] = vbit;
            }
        }
        qr_write_format(trial, sz, m);
        int pen = qr_penalty(trial, sz);
        if (pen < best_pen) {
            best_pen  = pen;
            best_mask = m;
            memcpy(e->modules, trial, (size_t)(sz * sz));
        }
    }
    (void)best_mask;
    e->size = (uint8_t)sz;
    return true;
}

void qr_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    const oe_ui_qr_ext_s *e = qr_ext(o);
    if (!e || e->size == 0) return;

    oe_gfx_rect_t wclip;
    if (!intersect_obj_clip(o, clip, &wclip)) return;

    const int sz = e->size;
    int qz = 0;
    if (o->w >= sz + 8 && o->h >= sz + 8) qz = 4;      // ISO/IEC 18004 4-module quiet zone
    else if (o->w >= sz + 4 && o->h >= sz + 4) qz = 2; // Tight fallback
    const int total = sz + 2 * qz;
    const int avail = imin(o->w, o->h);
    const int scale = imax(1, avail / total);
    const int draw_px = total * scale;
    const int ox = o->abs_x + (o->w - draw_px) / 2;
    const int oy = o->abs_y + (o->h - draw_px) / 2;

    const uint16_t light_be = to_be(e->light_color);
    const uint16_t dark_be  = to_be(e->dark_color);

    // Light background (includes quiet zone)
    fill_rect_clipped(s, ox, oy, ox + draw_px - 1, oy + draw_px - 1, light_be, &wclip);

    // Dark modules
    for (int my = 0; my < sz; my++) {
        int py0 = oy + (qz + my) * scale;
        int py1 = py0 + scale - 1;
        if (py1 < wclip.y0 || py0 > wclip.y1) continue;
        for (int mx = 0; mx < sz; mx++) {
            if (!e->modules[my * sz + mx]) continue;
            int px0 = ox + (qz + mx) * scale;
            fill_rect_clipped(s, px0, py0, px0 + scale - 1, py1, dark_be, &wclip);
        }
    }
}

// ============================================================================
// 3. SPANGROUP (Rich inline multi-style wrapped text)
// ============================================================================

oe_ui_span_ext_s *span_ext(const oe_ui_obj_t *o) {
    if (!o || !o->in_use || o->type != OE_UI_TYPE_SPANGROUP) return nullptr;
    oe_ui_span_ext_s *e = o->data.span;
    return (e && e->owner == o) ? e : nullptr;
}

oe_ui_span_ext_s *span_take(oe_ui_obj_t *o) {
    if (oe_ui_span_ext_s *e = span_ext(o)) return e;
    oe_ui_add_delete_listener(p3_on_delete);
    for (int i = 0; i < kSpanPool; i++) {
        const oe_ui_obj_t *ow = s_span[i].owner;
        if (ow && ow->in_use && ow->type == OE_UI_TYPE_SPANGROUP && ow->data.span == &s_span[i]) continue;
        memset(&s_span[i], 0, sizeof(s_span[i]));
        s_span[i].owner = o;
        o->data.span    = &s_span[i];
        return &s_span[i];
    }
    return nullptr;
}

size_t utf8_char_len(const char *p) {
    uint8_t c = (uint8_t)*p;
    if (c == 0) return 0;
    if (c < 0x80u) return 1;
    if ((c & 0xE0u) == 0xC0u && p[1]) return 2;
    if ((c & 0xF0u) == 0xE0u && p[1] && p[2]) return 3;
    if ((c & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) return 4;
    return 1;
}

void span_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    const oe_ui_span_ext_s *e = span_ext(o);
    if (!e || e->count == 0) return;

    oe_gfx_rect_t wclip;
    if (!intersect_obj_clip(o, clip, &wclip)) return;

    const int pad_x = o->style.pad_x > 0 ? o->style.pad_x : 0;
    const int pad_y = o->style.pad_y > 0 ? o->style.pad_y : 0;
    const int x0    = o->abs_x + pad_x;
    const int y0    = o->abs_y + pad_y;
    const int max_w = imax(1, o->w - 2 * pad_x);
    const int max_y = o->abs_y + o->h - pad_y;

    int cur_x = x0;
    int cur_y = y0;
    int line_h = 0;

    for (int i = 0; i < e->count; i++) {
        const oe_ui_span_t &sp = e->spans[i];
        const oe_bm_font_t *f = sp.font ? sp.font : font_of(o);
        const oe_ui_color_t ucol = sp.has_color ? sp.color : o->style.text_color;
        const oe_rgb_t col = to_rgb(ucol);
        const uint16_t col_be = to_be(ucol);
        const int fh = (int)f->line_height;
        if (fh > line_h) line_h = fh;

        const char *p = sp.text;
        while (*p && cur_y < max_y) {
            if (*p == '\n') {
                cur_x = x0;
                cur_y += imax(line_h, fh) + 2;
                line_h = fh;
                p++;
                continue;
            }

            // Extract next word (or single UTF-8 char if word is wider than max_w)
            char tok[OE_UI_SPAN_TEXT_MAX];
            size_t tlen = 0;
            const char *q = p;
            if (*q == ' ') {
                tok[tlen++] = *q++;
            } else {
                while (*q && *q != ' ' && *q != '\n' && tlen + 4 < sizeof(tok)) {
                    size_t cl = utf8_char_len(q);
                    if (tlen + cl >= sizeof(tok)) break;
                    memcpy(tok + tlen, q, cl);
                    tlen += cl;
                    q += cl;
                }
            }
            tok[tlen] = '\0';

            int tw = oe_gfx_text_width(f, tok);
            if (cur_x > x0 && cur_x + tw > x0 + max_w) {
                cur_x = x0;
                cur_y += imax(line_h, fh) + 2;
                line_h = fh;
                if (cur_y >= max_y) break;
                if (tok[0] == ' ' && tlen == 1) { p = q; continue; } // Skip leading space on wrapped line
            }

            // If a single word still exceeds max_w, emit character by character
            if (tw > max_w && tlen > 1) {
                size_t cl = utf8_char_len(p);
                memcpy(tok, p, cl);
                tok[cl] = '\0';
                tw = oe_gfx_text_width(f, tok);
                q = p + cl;
                if (cur_x > x0 && cur_x + tw > x0 + max_w) {
                    cur_x = x0;
                    cur_y += imax(line_h, fh) + 2;
                    line_h = fh;
                    if (cur_y >= max_y) break;
                }
            }

            oe_gfx_draw_text_clipped(s, f, cur_x, cur_y, tok, col, 255, &wclip);
            if (sp.underline && tw > 0) {
                int uy = cur_y + fh - 1;
                fill_rect_clipped(s, cur_x, uy, cur_x + tw - 1, uy, col_be, &wclip);
            }
            if (sp.strikethrough && tw > 0) {
                int sy = cur_y + fh / 2;
                fill_rect_clipped(s, cur_x, sy, cur_x + tw - 1, sy, col_be, &wclip);
            }
            cur_x += tw;
            p = q;
        }
    }
}

// ============================================================================
// 4. ANIMATED GIF (Clean-room bounds-checked GIF87a / GIF89a LZW Decoder)
// ============================================================================

oe_ui_gif_ext_s *gif_ext(const oe_ui_obj_t *o) {
    if (!o || !o->in_use || o->type != OE_UI_TYPE_GIF) return nullptr;
    oe_ui_gif_ext_s *e = o->data.gif;
    return (e && e->owner == o) ? e : nullptr;
}

oe_ui_gif_ext_s *gif_take(oe_ui_obj_t *o) {
    if (oe_ui_gif_ext_s *e = gif_ext(o)) return e;
    oe_ui_add_delete_listener(p3_on_delete);
    for (int i = 0; i < kGifPool; i++) {
        const oe_ui_obj_t *ow = s_gif[i].owner;
        if (ow && ow->in_use && ow->type == OE_UI_TYPE_GIF && ow->data.gif == &s_gif[i]) continue;
        memset(&s_gif[i], 0, sizeof(s_gif[i]));
        s_gif[i].owner = o;
        o->data.gif    = &s_gif[i];
        return &s_gif[i];
    }
    return nullptr;
}

inline uint16_t rd16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

bool gif_skip_subblocks(const uint8_t *src, uint32_t len, uint32_t *pos) {
    while (*pos < len) {
        uint8_t n = src[(*pos)++];
        if (n == 0) return true;
        if ((uint32_t)n > len - *pos) return false;
        *pos += n;
    }
    return false;
}

bool gif_decode_next_frame(oe_ui_gif_ext_s *e) {
    if (!e || !e->valid || !e->src) return false;

    // Apply disposal method 2 (restore previous frame rect to background)
    if (e->prev_disposal == 2 && e->prev_w > 0 && e->prev_h > 0) {
        int y1 = imin((int)e->h, (int)e->prev_y + (int)e->prev_h);
        int x1 = imin((int)e->w, (int)e->prev_x + (int)e->prev_w);
        for (int y = e->prev_y; y < y1; y++) {
            uint16_t *row = e->fb + (size_t)y * e->w;
            for (int x = e->prev_x; x < x1; x++) row[x] = e->bg_be;
        }
    }

    bool has_trans = false;
    uint8_t trans_idx = 0;
    uint8_t disposal  = 0;
    uint32_t delay_ms = 100;
    bool looped = false;

    while (true) {
        if (e->pos >= e->src_len) {
            if (e->frame_count == 1u) {
                e->playing = false;
                return false;
            }
            if (looped) return false;
            looped = true;
            e->pos = e->first_frame_pos;
            e->prev_disposal = 0;
            const size_t n_px = (size_t)e->w * (size_t)e->h;
            for (size_t i = 0; i < n_px; i++) e->fb[i] = e->bg_be;
            continue;
        }

        uint8_t intro = e->src[e->pos++];
        if (intro == 0x3Bu) { // Trailer -> loop back to frame 0
            if (e->frame_count == 1u) {
                e->playing = false;
                return false;
            }
            if (looped) return false;
            looped = true;
            e->pos = e->first_frame_pos;
            e->prev_disposal = 0;
            const size_t n_px = (size_t)e->w * (size_t)e->h;
            for (size_t i = 0; i < n_px; i++) e->fb[i] = e->bg_be;
            continue;
        }

        if (intro == 0x21u) { // Extension block
            if (e->pos >= e->src_len) return false;
            uint8_t label = e->src[e->pos++];
            if (label == 0xF9u) { // Graphic Control Extension
                if (e->pos >= e->src_len) return false;
                uint8_t blk_sz = e->src[e->pos++];
                if (blk_sz < 4 || (uint32_t)blk_sz > e->src_len - e->pos) return false;
                uint8_t packed = e->src[e->pos];
                has_trans = (packed & 0x01u) != 0;
                disposal  = (uint8_t)((packed >> 2) & 0x07u);
                uint16_t cs = rd16_le(e->src + e->pos + 1);
                delay_ms  = (cs < 2) ? 100u : (uint32_t)cs * 10u;
                trans_idx = e->src[e->pos + 3];
                e->pos += blk_sz;
                if (!gif_skip_subblocks(e->src, e->src_len, &e->pos)) return false;
            } else {
                if (!gif_skip_subblocks(e->src, e->src_len, &e->pos)) return false;
            }
            continue;
        }

        if (intro != 0x2Cu) { // Invalid / unsupported block
            e->valid = false;
            return false;
        }

        // Image Descriptor (9 bytes remaining)
        if (9u > e->src_len - e->pos) { e->valid = false; return false; }
        uint16_t ix = rd16_le(e->src + e->pos + 0);
        uint16_t iy = rd16_le(e->src + e->pos + 2);
        uint16_t iw = rd16_le(e->src + e->pos + 4);
        uint16_t ih = rd16_le(e->src + e->pos + 6);
        uint8_t ipacked = e->src[e->pos + 8];
        e->pos += 9;

        if (iw == 0u || ih == 0u || iw > OE_GIF_MAX_DIM || ih > OE_GIF_MAX_DIM ||
            (uint32_t)iw * (uint32_t)ih > (uint32_t)OE_GIF_MAX_DIM * (uint32_t)OE_GIF_MAX_DIM) {
            e->valid = false;
            return false;
        }

        bool has_lct    = (ipacked & 0x80u) != 0;
        bool interlaced = (ipacked & 0x40u) != 0;
        const uint16_t *pal = e->gct;
        uint16_t pal_size   = e->gct_size;

        if (has_lct) {
            uint16_t lct_n = (uint16_t)(1u << ((ipacked & 0x07u) + 1u));
            if ((uint32_t)lct_n * 3u > e->src_len - e->pos) { e->valid = false; return false; }
            for (uint16_t i = 0; i < lct_n; i++) {
                uint8_t r = e->src[e->pos++];
                uint8_t g = e->src[e->pos++];
                uint8_t b = e->src[e->pos++];
                e->lct[i] = oe_rgb565_be(r, g, b);
            }
            pal = e->lct;
            pal_size = lct_n;
        }

        if (e->pos >= e->src_len) { e->valid = false; return false; }
        uint8_t min_cs = e->src[e->pos++];
        if (min_cs < 2 || min_cs > 11) { e->valid = false; return false; }

        const uint16_t clear_code = (uint16_t)(1u << min_cs);
        const uint16_t eoi_code   = (uint16_t)(clear_code + 1u);
        uint16_t code_size        = (uint16_t)(min_cs + 1u);
        uint16_t next_code        = (uint16_t)(eoi_code + 1u);
        uint16_t prev_code        = 0xFFFFu;
        uint8_t  first_char       = 0;

        for (uint16_t i = 0; i < clear_code; i++) {
            s_lzw.prefix[i] = 0;
            s_lzw.suffix[i] = (uint8_t)i;
        }

        // Bitstream reader over GIF sub-blocks
        uint32_t bit_buf = 0;
        int      bit_cnt = 0;
        uint8_t  blk_rem = 0;
        bool     sub_eof = false;

        auto read_code = [&](uint16_t *out) -> bool {
            while (bit_cnt < code_size) {
                if (blk_rem == 0) {
                    if (sub_eof || e->pos >= e->src_len) return false;
                    blk_rem = e->src[e->pos++];
                    if (blk_rem == 0) { sub_eof = true; return false; }
                    if ((uint32_t)blk_rem > e->src_len - e->pos) { e->valid = false; return false; }
                }
                bit_buf |= ((uint32_t)e->src[e->pos++] << bit_cnt);
                bit_cnt += 8;
                blk_rem--;
            }
            *out = (uint16_t)(bit_buf & ((1u << code_size) - 1u));
            bit_buf >>= code_size;
            bit_cnt -= code_size;
            return true;
        };

        // Interlace pass state
        static const uint8_t kIStart[4] = { 0, 4, 2, 1 };
        static const uint8_t kIStep[4]  = { 8, 8, 4, 2 };
        int px = 0, py = 0, ipass = 0;
        const uint32_t total_px = (uint32_t)iw * (uint32_t)ih;
        uint32_t written_px = 0;

        auto emit_pixel = [&](uint8_t cidx) {
            if (written_px >= total_px || iw == 0 || ih == 0) return;
            int dy = (int)iy + py;
            int dx = (int)ix + px;
            if (dx >= 0 && dx < (int)e->w && dy >= 0 && dy < (int)e->h) {
                if (!(has_trans && cidx == trans_idx) && cidx < pal_size) {
                    e->fb[(size_t)dy * e->w + (size_t)dx] = pal[cidx];
                }
            }
            written_px++;
            px++;
            if (px >= (int)iw) {
                px = 0;
                if (!interlaced) {
                    py++;
                } else {
                    py += kIStep[ipass];
                    while (py >= (int)ih && ipass < 3) {
                        ipass++;
                        py = kIStart[ipass];
                    }
                }
            }
        };

        const uint32_t max_codes = total_px + 256u;
        uint32_t codes_read = 0;
        uint16_t code = 0;
        while (written_px < total_px && read_code(&code)) {
            if (++codes_read > max_codes) {
                e->valid = false;
                return false;
            }
            if (code == clear_code) {
                code_size = (uint16_t)(min_cs + 1u);
                next_code = (uint16_t)(eoi_code + 1u);
                prev_code = 0xFFFFu;
                continue;
            }
            if (code == eoi_code) break;

            if (prev_code == 0xFFFFu) {
                if (code >= clear_code) { e->valid = false; return false; }
                emit_pixel((uint8_t)code);
                prev_code  = code;
                first_char = (uint8_t)code;
                continue;
            }

            uint16_t in_code = code;
            int sp = 0;
            if (code == next_code) {
                s_lzw.stack[sp++] = first_char;
                code = prev_code;
            } else if (code > next_code) {
                e->valid = false;
                return false;
            }

            while (code >= clear_code && sp < 4096) {
                s_lzw.stack[sp++] = s_lzw.suffix[code];
                code = s_lzw.prefix[code];
            }
            if (sp >= 4096 || code >= clear_code) { e->valid = false; return false; }
            first_char = (uint8_t)code;
            s_lzw.stack[sp++] = first_char;

            while (sp > 0) emit_pixel(s_lzw.stack[--sp]);

            if (next_code < 4096u) {
                s_lzw.prefix[next_code] = prev_code;
                s_lzw.suffix[next_code] = first_char;
                next_code++;
                if (next_code == (uint16_t)(1u << code_size) && code_size < 12u) {
                    code_size++;
                }
            }
            prev_code = in_code;
        }

        // Skip any remaining bytes in the current sub-block and trailing sub-blocks
        if (blk_rem > 0) {
            if ((uint32_t)blk_rem > e->src_len - e->pos) { e->valid = false; return false; }
            e->pos += blk_rem;
        }
        if (!sub_eof) {
            if (!gif_skip_subblocks(e->src, e->src_len, &e->pos)) {
                e->valid = false;
                return false;
            }
        }

        e->prev_disposal = disposal;
        e->prev_x        = ix;
        e->prev_y        = iy;
        e->prev_w        = iw;
        e->prev_h        = ih;
        e->delay_ms      = delay_ms;
        e->frame_count++;
        return true;
    }
}

void gif_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    const oe_ui_gif_ext_s *e = gif_ext(o);
    if (!e || !e->valid || e->w == 0 || e->h == 0) return;

    const int ox = o->abs_x + (o->w - (int)e->w) / 2;
    const int oy = o->abs_y + (o->h - (int)e->h) / 2;
    const int x0 = imax(imax(ox, clip->x0), 0);
    const int y0 = imax(imax(oy, clip->y0), 0);
    const int x1 = imin(imin(ox + (int)e->w - 1, clip->x1), OE_DISP_W - 1);
    const int y1 = imin(imin(oy + (int)e->h - 1, clip->y1), s->height - 1);
    if (x0 > x1 || y0 > y1) return;

    const int copy_w = x1 - x0 + 1;
    for (int y = y0; y <= y1; y++) {
        const uint16_t *src_row = e->fb + (size_t)(y - oy) * e->w + (size_t)(x0 - ox);
        uint16_t *dst_row = s->px + (size_t)y * OE_DISP_W + (size_t)x0;
        memcpy(dst_row, src_row, (size_t)copy_w * sizeof(uint16_t));
    }
    oe_gfx_mark_dirty(s, x0, y0, x1, y1);
}

bool gif_tick(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int64_t now_us) {
    oe_ui_gif_ext_s *e = gif_ext(o);
    if (!e || !e->valid || !e->playing) return false;
    if (e->next_frame_us == 0) {
        e->next_frame_us = now_us + (int64_t)e->delay_ms * 1000LL;
        return true;
    }
    if (now_us >= e->next_frame_us) {
        if (gif_decode_next_frame(e)) {
            oe_ui_invalidate(ctx, o);
            e->next_frame_us = now_us + (int64_t)e->delay_ms * 1000LL;
        } else {
            e->playing = false;
            return false;
        }
    }
    return e->playing;
}

// ============================================================================
// Hook Table (installed on first P3 widget create)
// ============================================================================

void p3_paint(void *surface, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    oe_gfx_surface_t *s = (oe_gfx_surface_t *)surface;
    if (!s || !o || !clip) return;
    switch (o->type) {
        case OE_UI_TYPE_CALENDAR:  cal_paint(s, o, clip);  break;
        case OE_UI_TYPE_QRCODE:    qr_paint(s, o, clip);   break;
        case OE_UI_TYPE_SPANGROUP: span_paint(s, o, clip); break;
        case OE_UI_TYPE_GIF:       gif_paint(s, o, clip);  break;
        default: break;
    }
}

void p3_tap(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y) {
    if (o && o->type == OE_UI_TYPE_CALENDAR) cal_tap(ctx, o, x, y);
}

bool p3_tick(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int64_t now_us) {
    if (o && o->type == OE_UI_TYPE_GIF) return gif_tick(ctx, o, now_us);
    return false;
}

const oe_ui_p3_ops_t kP3Ops = { p3_paint, p3_tap, p3_tick };

} // namespace

// ============================================================================
// Public C API
// ============================================================================

oe_ui_obj_t *oe_ui_calendar_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h) {
    oe_ui_p3_ops = &kP3Ops;
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_CALENDAR, parent);
    if (!o) return NULL;
    o->w                  = (w > 0) ? w : 240;
    o->h                  = (h > 0) ? h : 220;
    o->flags             |= OE_UI_FLAG_CLICKABLE;
    o->style.has_bg       = true;
    o->style.bg_color     = ctx->theme.bg_card;
    o->style.border_color = ctx->theme.border;
    o->style.border_width = 1;
    o->style.radius       = 12;
    o->style.accent_color = ctx->theme.primary;
    o->style.text_color   = ctx->theme.text_primary;
    if (!cal_take(o)) {
        oe_ui_obj_delete(ctx, o);
        return NULL;
    }
    return o;
}

void oe_ui_calendar_set_today(oe_ui_ctx_t *ctx, oe_ui_obj_t *cal, uint16_t year, uint8_t month, uint8_t day) {
    oe_ui_cal_ext_s *e = cal_ext(cal);
    if (!ctx || !e || month < 1 || month > 12 || day < 1 || day > cal_days_in_month(year, month)) return;
    e->today = { year, month, day };
    oe_ui_invalidate(ctx, cal);
}

void oe_ui_calendar_set_shown(oe_ui_ctx_t *ctx, oe_ui_obj_t *cal, uint16_t year, uint8_t month) {
    oe_ui_cal_ext_s *e = cal_ext(cal);
    if (!ctx || !e || month < 1 || month > 12) return;
    e->shown_year  = year;
    e->shown_month = month;
    oe_ui_invalidate(ctx, cal);
}

void oe_ui_calendar_set_highlighted(oe_ui_ctx_t *ctx, oe_ui_obj_t *cal,
                                    const oe_ui_cal_date_t *dates, uint16_t count) {
    oe_ui_cal_ext_s *e = cal_ext(cal);
    if (!ctx || !e) return;
    uint8_t n = (dates && count > 0) ? (uint8_t)imin((int)count, OE_CAL_MAX_HIGHLIGHT) : 0;
    if (n > 0) memcpy(e->highlighted, dates, (size_t)n * sizeof(oe_ui_cal_date_t));
    e->highlighted_count = n;
    oe_ui_invalidate(ctx, cal);
}

bool oe_ui_calendar_get_selected(const oe_ui_obj_t *cal, oe_ui_cal_date_t *out) {
    const oe_ui_cal_ext_s *e = cal_ext(cal);
    if (!e || !e->has_selected) return false;
    if (out) *out = e->selected;
    return true;
}

void oe_ui_calendar_get_shown(const oe_ui_obj_t *cal, uint16_t *year, uint8_t *month) {
    const oe_ui_cal_ext_s *e = cal_ext(cal);
    if (!e) return;
    if (year)  *year  = e->shown_year;
    if (month) *month = e->shown_month;
}

oe_ui_obj_t *oe_ui_qrcode_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size,
                                 oe_ui_color_t dark, oe_ui_color_t light) {
    oe_ui_p3_ops = &kP3Ops;
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_QRCODE, parent);
    if (!o) return NULL;
    o->w            = (size > 0) ? size : 120;
    o->h            = o->w;
    o->style.has_bg = false;
    oe_ui_qr_ext_s *e = qr_take(o);
    if (!e) {
        oe_ui_obj_delete(ctx, o);
        return NULL;
    }
    e->dark_color  = dark;
    e->light_color = light;
    return o;
}

void oe_ui_qrcode_set_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, int16_t size) {
    if (!ctx || !qr || qr->type != OE_UI_TYPE_QRCODE || size <= 0) return;
    oe_ui_set_size(ctx, qr, size, size);
}

void oe_ui_qrcode_set_colors(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, oe_ui_color_t dark, oe_ui_color_t light) {
    oe_ui_qr_ext_s *e = qr_ext(qr);
    if (!ctx || !e) return;
    e->dark_color  = dark;
    e->light_color = light;
    oe_ui_invalidate(ctx, qr);
}

void oe_ui_qrcode_set_dark_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, oe_ui_color_t dark) {
    oe_ui_qr_ext_s *e = qr_ext(qr);
    if (!ctx || !e) return;
    e->dark_color = dark;
    oe_ui_invalidate(ctx, qr);
}

void oe_ui_qrcode_set_light_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, oe_ui_color_t light) {
    oe_ui_qr_ext_s *e = qr_ext(qr);
    if (!ctx || !e) return;
    e->light_color = light;
    oe_ui_invalidate(ctx, qr);
}

bool oe_ui_qrcode_update(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, const void *data, uint32_t len) {
    oe_ui_qr_ext_s *e = qr_ext(qr);
    if (!ctx || !e) return false;
    bool ok = qr_encode(e, (const uint8_t *)data, len);
    if (ok) oe_ui_invalidate(ctx, qr);
    return ok;
}

int oe_ui_qrcode_get_module_count(const oe_ui_obj_t *qr) {
    const oe_ui_qr_ext_s *e = qr_ext(qr);
    return e ? (int)e->size : 0;
}

bool oe_ui_qrcode_get_module(const oe_ui_obj_t *qr, int x, int y) {
    const oe_ui_qr_ext_s *e = qr_ext(qr);
    if (!e || x < 0 || y < 0 || x >= (int)e->size || y >= (int)e->size) return false;
    return e->modules[y * e->size + x] != 0;
}

oe_ui_obj_t *oe_ui_spangroup_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h) {
    oe_ui_p3_ops = &kP3Ops;
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SPANGROUP, parent);
    if (!o) return NULL;
    o->w                = (w > 0) ? w : 200;
    o->h                = (h > 0) ? h : 80;
    o->style.has_bg     = false;
    o->style.text_color = ctx->theme.text_primary;
    if (!span_take(o)) {
        oe_ui_obj_delete(ctx, o);
        return NULL;
    }
    return o;
}

oe_ui_span_t *oe_ui_spangroup_new_span(oe_ui_ctx_t *ctx, oe_ui_obj_t *sg) {
    oe_ui_span_ext_s *e = span_ext(sg);
    if (!ctx || !e || e->count >= OE_UI_SPANGROUP_MAX_SPANS) return NULL;
    oe_ui_span_t *sp = &e->spans[e->count++];
    memset(sp, 0, sizeof(*sp));
    oe_ui_invalidate(ctx, sg);
    return sp;
}

oe_ui_obj_t *oe_ui_spangroup_owner_of(const oe_ui_span_t *span) {
    if (!span) return NULL;
    for (int i = 0; i < kSpanPool; i++) {
        const oe_ui_span_ext_s *e = &s_span[i];
        if (!e->owner || !e->owner->in_use || e->owner->type != OE_UI_TYPE_SPANGROUP || e->owner->data.span != e)
            continue;
        if (span >= &e->spans[0] && span < &e->spans[OE_UI_SPANGROUP_MAX_SPANS]) {
            return (oe_ui_obj_t *)e->owner;
        }
    }
    return NULL;
}

void oe_ui_span_set_text(oe_ui_ctx_t *ctx, oe_ui_span_t *span, const char *text) {
    if (!span) return;
    if (!text) {
        span->text[0] = '\0';
    } else {
        size_t n = strlen(text);
        if (n >= sizeof(span->text)) {
            n = sizeof(span->text) - 1;
            while (n > 0 && ((uint8_t)text[n] & 0xC0u) == 0x80u) n--;
        }
        memcpy(span->text, text, n);
        span->text[n] = '\0';
    }
    if (ctx) {
        oe_ui_obj_t *ow = oe_ui_spangroup_owner_of(span);
        if (ow) oe_ui_invalidate(ctx, ow);
    }
}

void oe_ui_span_set_color(oe_ui_ctx_t *ctx, oe_ui_span_t *span, oe_ui_color_t color) {
    if (!span) return;
    span->color     = color;
    span->has_color = true;
    if (ctx) {
        oe_ui_obj_t *ow = oe_ui_spangroup_owner_of(span);
        if (ow) oe_ui_invalidate(ctx, ow);
    }
}

void oe_ui_span_set_font(oe_ui_ctx_t *ctx, oe_ui_span_t *span, const oe_bm_font_t *font) {
    if (!span) return;
    span->font = font;
    if (ctx) {
        oe_ui_obj_t *ow = oe_ui_spangroup_owner_of(span);
        if (ow) oe_ui_invalidate(ctx, ow);
    }
}

void oe_ui_span_set_decor(oe_ui_ctx_t *ctx, oe_ui_span_t *span, bool underline, bool strikethrough) {
    if (!span) return;
    span->underline     = underline;
    span->strikethrough = strikethrough;
    if (ctx) {
        oe_ui_obj_t *ow = oe_ui_spangroup_owner_of(span);
        if (ow) oe_ui_invalidate(ctx, ow);
    }
}

void oe_ui_spangroup_refr_mode(oe_ui_ctx_t *ctx, oe_ui_obj_t *sg) {
    if (ctx && sg && sg->type == OE_UI_TYPE_SPANGROUP) oe_ui_invalidate(ctx, sg);
}

oe_ui_obj_t *oe_ui_gif_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_p3_ops = &kP3Ops;
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_GIF, parent);
    if (!o) return NULL;
    o->flags       |= OE_UI_FLAG_SIZE_CONTENT;
    o->style.has_bg = false;
    if (!gif_take(o)) {
        oe_ui_obj_delete(ctx, o);
        return NULL;
    }
    return o;
}

bool oe_ui_gif_set_src(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif, const void *data, uint32_t len) {
    oe_ui_gif_ext_s *e = gif_ext(gif);
    if (!ctx || !e) return false;

    const oe_ui_obj_t *owner = e->owner;
    memset(e, 0, sizeof(*e));
    e->owner = owner;
    oe_ui_invalidate(ctx, gif);

    const uint8_t *src = (const uint8_t *)data;
    if (!src || len < 13u) return false;
    if (memcmp(src, "GIF87a", 6) != 0 && memcmp(src, "GIF89a", 6) != 0) return false;

    uint16_t w = rd16_le(src + 6);
    uint16_t h = rd16_le(src + 8);
    if (w == 0 || h == 0 || w > OE_GIF_MAX_DIM || h > OE_GIF_MAX_DIM) return false;

    uint8_t packed = src[10];
    uint8_t bg_idx = src[11];
    uint32_t pos   = 13u;

    e->has_gct  = (packed & 0x80u) != 0;
    e->gct_size = e->has_gct ? (uint16_t)(1u << ((packed & 0x07u) + 1u)) : 0u;
    if (e->has_gct) {
        if ((uint32_t)e->gct_size * 3u > len - pos) return false;
        for (uint16_t i = 0; i < e->gct_size; i++) {
            uint8_t r = src[pos++];
            uint8_t g = src[pos++];
            uint8_t b = src[pos++];
            e->gct[i] = oe_rgb565_be(r, g, b);
        }
    }

    e->bg_be           = (e->has_gct && bg_idx < e->gct_size) ? e->gct[bg_idx] : 0u;
    e->w               = w;
    e->h               = h;
    e->src             = src;
    e->src_len         = len;
    e->first_frame_pos = pos;
    e->pos             = pos;
    e->valid           = true;
    e->playing         = true;
    e->delay_ms        = 100u;

    const size_t n_px = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n_px; i++) e->fb[i] = e->bg_be;

    if (!gif_decode_next_frame(e)) {
        e->valid   = false;
        e->playing = false;
        return false;
    }

    if (gif->flags & OE_UI_FLAG_SIZE_CONTENT) {
        gif->w = (int16_t)w;
        gif->h = (int16_t)h;
        ctx->layout_dirty = true;
    }
    oe_ui_invalidate(ctx, gif);
    return true;
}

void oe_ui_gif_restart(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif) {
    oe_ui_gif_ext_s *e = gif_ext(gif);
    if (!ctx || !e || !e->valid) return;
    e->pos           = e->first_frame_pos;
    e->prev_disposal = 0;
    e->next_frame_us = 0;
    e->frame_count   = 0;
    const size_t n_px = (size_t)e->w * (size_t)e->h;
    for (size_t i = 0; i < n_px; i++) e->fb[i] = e->bg_be;
    if (gif_decode_next_frame(e)) {
        e->playing = true;
        oe_ui_invalidate(ctx, gif);
    }
}

void oe_ui_gif_pause(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif) {
    (void)ctx;
    oe_ui_gif_ext_s *e = gif_ext(gif);
    if (e) e->playing = false;
}

void oe_ui_gif_resume(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif) {
    (void)ctx;
    oe_ui_gif_ext_s *e = gif_ext(gif);
    if (e && e->valid) {
        e->playing       = true;
        e->next_frame_us = 0;
    }
}

uint32_t oe_ui_gif_get_frame_count(const oe_ui_obj_t *gif) {
    const oe_ui_gif_ext_s *e = gif_ext(gif);
    return e ? e->frame_count : 0u;
}
