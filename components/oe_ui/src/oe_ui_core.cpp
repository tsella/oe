// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_ui_core.h"

#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>

// Global delete listeners (oe_ui_add_delete_listener): component state keyed by an object
static void (*s_delete_listeners[8])(oe_ui_obj_t *obj);

static constexpr int16_t DRAG_THRESH_PX     = 10;
static constexpr int64_t LONG_PRESS_US      = 550000LL;
static constexpr int64_t DOUBLE_CLICK_US    = 360000LL;

oe_ui_theme_t oe_ui_theme_amoled_dark(void) {
    oe_ui_theme_t t = {};
    t.bg_canvas        = oe_ui_rgb(0, 0, 0);          // Pure OLED 0 mW black
    t.bg_card          = oe_ui_hex(0x0F172A);         // Slate 900
    t.bg_card_elevated = oe_ui_hex(0x1E293B);         // Slate 800
    t.border           = oe_ui_hex(0x334155);         // Slate 700
    t.primary          = oe_ui_hex(0x38BDF8);         // Sky 400
    t.secondary        = oe_ui_hex(0x818CF8);         // Indigo 400
    t.success          = oe_ui_hex(0x34D399);         // Emerald 400
    t.warning          = oe_ui_hex(0xF59E0B);         // Amber 500
    t.danger           = oe_ui_hex(0xEF4444);         // Red 500
    t.text_primary     = oe_ui_hex(0xF8FAFC);         // Slate 50
    t.text_muted       = oe_ui_hex(0x94A3B8);         // Slate 400
    t.track            = oe_ui_hex(0x1E293B);
    return t;
}

oe_ui_theme_t oe_ui_theme_high_contrast(void) {
    oe_ui_theme_t t = oe_ui_theme_amoled_dark();
    t.bg_card          = oe_ui_rgb(0, 0, 0);
    t.border           = oe_ui_hex(0xE2E8F0);
    t.primary          = oe_ui_hex(0xFACC15);
    t.text_primary     = oe_ui_rgb(255, 255, 255);
    return t;
}

void oe_ui_ctx_init(oe_ui_ctx_t *ctx, int16_t width, int16_t height) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->theme       = oe_ui_theme_amoled_dark();
    ctx->dither_mode = OE_UI_DITHER_NONE;
    oe_dirty_init(&ctx->dirty, width, height);
    ctx->layout_dirty = true;
}

void oe_ui_set_theme(oe_ui_ctx_t *ctx, const oe_ui_theme_t *theme) {
    if (!ctx || !theme) return;
    ctx->theme = *theme;
    oe_ui_invalidate_all(ctx);
}

void oe_ui_set_global_dither(oe_ui_ctx_t *ctx, oe_ui_dither_t mode) {
    if (!ctx) return;
    if (mode == OE_UI_DITHER_INHERIT) mode = OE_UI_DITHER_NONE;
    if (ctx->dither_mode == mode) return;
    ctx->dither_mode = mode;
    oe_ui_invalidate_all(ctx);
}

void oe_ui_set_dither(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_dither_t mode) {
    if (!ctx || !obj) return;
    if (obj->style.dither == mode) return;
    obj->style.dither = mode;
    oe_ui_invalidate(ctx, obj);
}

oe_ui_dither_t oe_ui_resolve_dither(const oe_ui_ctx_t *ctx, const oe_ui_obj_t *obj) {
    if (obj && obj->style.dither != OE_UI_DITHER_INHERIT) return obj->style.dither;
    return ctx ? ctx->dither_mode : OE_UI_DITHER_NONE;
}

void oe_ui_set_default_font(oe_ui_ctx_t *ctx, const oe_bm_font_t *font) {
    if (!ctx) return;
    ctx->default_font = font;
    oe_ui_invalidate_all(ctx);
}

// ============================================================================
// Multi-Language & RTL Keyboard Layouts (EN / HE / AR / ES / RU + Custom Hook)
// Designed to fit cleanly inside the 466x466 round AMOLED circular chords!
// ============================================================================
static const oe_ui_kb_layout_t k_kb_layouts[OE_UI_KB_LANG_COUNT] = {
    // 0: English QWERTY (LTR)
    {
        "EN", "ENGLISH", false,
        { 10, 9, 9 },
        {
            { "Q","W","E","R","T","Y","U","I","O","P", NULL },
            { "A","S","D","F","G","H","J","K","L", NULL, NULL },
            { "123","Z","X","C","V","B","N","M","DEL", NULL, NULL },
        },
        { NULL }
    },
    // 1: Hebrew SI-1452 Standard (RTL, all 27 letters including 5 sofit forms)
    {
        "\xD7\xA2\xD7\x91", "HEBREW (RTL)", true,
        { 9, 10, 10 },
        {
            { "\xD7\xA7","\xD7\xA8","\xD7\x90","\xD7\x98","\xD7\x95","\xD7\x9F","\xD7\x9D","\xD7\xA4","\xD7\xA5", NULL, NULL }, // ק ר א ט ו ן ם פ ץ
            { "\xD7\xA9","\xD7\x93","\xD7\x92","\xD7\x9B","\xD7\xA2","\xD7\x99","\xD7\x97","\xD7\x9C","\xD7\x9A","\xD7\xA3", NULL }, // ש ד ג כ ע י ח ל ך ף
            { "123","\xD7\x96","\xD7\xA1","\xD7\x91","\xD7\x94","\xD7\xA0","\xD7\x9E","\xD7\xA6","\xD7\xAA","DEL", NULL }, // ז ס ב ה נ מ צ ת
        },
        { NULL }
    },
    // 2: Arabic Standard Mobile (RTL, all 28 letters + أ ة ى, full cursive shaping)
    {
        "\xD8\xB9", "ARABIC (RTL)", true,
        { 11, 11, 11 },
        {
            { "\xD8\xB6","\xD8\xB5","\xD8\xAB","\xD9\x82","\xD9\x81","\xD8\xBA","\xD8\xB9","\xD9\x87","\xD8\xAE","\xD8\xAD","\xD8\xAC" }, // ض ص ث ق ف غ ع ه خ ح ج
            { "\xD8\xB4","\xD8\xB3","\xD9\x8A","\xD8\xA8","\xD9\x84","\xD8\xA7","\xD8\xAA","\xD9\x86","\xD9\x85","\xD9\x83","\xD8\xAF" }, // ش س ي ب ل ا ت ن م ك د
            { "123","\xD8\xB0","\xD8\xB1","\xD8\xB2","\xD8\xB7","\xD8\xB8","\xD9\x88","\xD8\xA9","\xD9\x89","\xD8\xA3","DEL" },           // ذ ر ز ط ظ و ة ى أ
        },
        { "\xD8\xA1","\xD8\xA2","\xD8\xA5","\xD8\xA4","\xD8\xA6","-",".","?","!" } // ء آ إ ؤ ئ - . ? !
    },
    // 3: Spanish / European Latin-Ext (LTR, Ñ + accented vowel row in 123 mode)
    {
        "ES", "ESPA\xC3\x91OL", false,
        { 10, 10, 9 },
        {
            { "Q","W","E","R","T","Y","U","I","O","P", NULL },
            { "A","S","D","F","G","H","J","K","L","\xC3\x91", NULL }, // Ñ
            { "123","Z","X","C","V","B","N","M","DEL", NULL, NULL },
        },
        { "\xC3\x81","\xC3\x89","\xC3\x8D","\xC3\x93","\xC3\x9A","\xC3\x9C","\xC3\x87","\xC2\xBF","\xC2\xA1" } // Á É Í Ó Ú Ü Ç ¿ ¡
    },
    // 4: Russian ЙЦУКЕН (LTR, Cyrillic)
    {
        "RU", "\xD0\xA0\xD0\xA3\xD0\xA1\xD0\xA1\xD0\x9A\xD0\x98\xD0\x99", false,
        { 11, 11, 11 },
        {
            { "\xD0\x99","\xD0\xA6","\xD0\xA3","\xD0\x9A","\xD0\x95","\xD0\x9D","\xD0\x93","\xD0\xA8","\xD0\xA9","\xD0\x97","\xD0\xA5" }, // Й Ц У К Е Н Г Ш Щ З Х
            { "\xD0\xA4","\xD0\xAB","\xD0\x92","\xD0\x90","\xD0\x9F","\xD0\xA0","\xD0\x9E","\xD0\x9B","\xD0\x94","\xD0\x96","\xD0\xAD" }, // Ф Ы В А П Р О Л Д Ж Э
            { "123","\xD0\xAF","\xD0\xA7","\xD0\xA1","\xD0\x9C","\xD0\x98","\xD0\xA2","\xD0\xAC","\xD0\x91","\xD0\xAE","DEL" },           // Я Ч С М И Т Ь Б Ю
        },
        { "\xD0\x81","\xD0\xAA","-","_",".",":","@","!","?" } // Ё Ъ - _ . : @ ! ?
    },
};

static const char * const k_kb_sym_row0[10] = { "1","2","3","4","5","6","7","8","9","0" };
static const char * const k_kb_sym_row1[9]  = { "-","_",".",":","/","@","#","!","?" };
static const char * const k_kb_sym_row2[9]  = { "ABC","+","=","(",")","*","&","%","DEL" };

const oe_ui_kb_layout_t *oe_ui_kb_get_layout(oe_ui_kb_lang_t lang, const oe_ui_kb_layout_t *custom) {
    if (custom) return custom;
    if ((int)lang < 0 || lang >= OE_UI_KB_LANG_COUNT) lang = OE_UI_KB_EN;
    return &k_kb_layouts[lang];
}

int oe_ui_kb_row_len_ex(oe_ui_kb_lang_t lang, const oe_ui_kb_layout_t *custom, bool symbols, int row) {
    if (row < 0 || row > 3) return 0;
    if (row == 3) return 4; // CLR, LANG, SPACE, OK
    if (symbols) {
        static const int sym_lens[3] = { 10, 9, 9 };
        return sym_lens[row];
    }
    const oe_ui_kb_layout_t *lay = oe_ui_kb_get_layout(lang, custom);
    int n = lay->row_lens[row];
    if (n < 1) n = 1;
    if (n > OE_UI_KB_MAX_COLS) n = OE_UI_KB_MAX_COLS;
    return n;
}

void oe_ui_kb_get_key_rect_ex(oe_ui_kb_lang_t lang, const oe_ui_kb_layout_t *custom, bool symbols,
                              int row, int col, int *x, int *y, int *w, int *h, const char **out_lbl) {
    const int row_y[4] = { 164, 214, 264, 314 };
    const int kh = 44;
    if (row < 0) row = 0;
    if (row > 3) row = 3;
    const oe_ui_kb_layout_t *lay = oe_ui_kb_get_layout(lang, custom);
    int rx = 0, rw = 36;
    const char *lbl = "";

    if (row == 3) {
        // Row 3 (fits cleanly inside y=314..358 circular chord x=68..398): CLR | LANG | SPACE | OK
        const int widths[4] = { 56, 54, 124, 66 };
        const int gap = 6;
        const int tot = 56 + 54 + 124 + 66 + 3 * gap; // 318 px -> x0 = 74
        rx = (OE_DISP_W - tot) / 2;
        if (col < 0) col = 0;
        if (col > 3) col = 3;
        for (int i = 0; i < col; i++) rx += widths[i] + gap;
        rw = widths[col];
        if (col == 0)      lbl = "CLR";
        else if (col == 1) lbl = (lay->code && lay->code[0]) ? lay->code : "EN";
        else if (col == 2) lbl = "SPACE";
        else               lbl = "OK";
    } else if (symbols) {
        if (row == 0) {
            rw = 35; int gap = 3; int tot = 10 * rw + 9 * gap;
            rx = (OE_DISP_W - tot) / 2 + col * (rw + gap);
            lbl = (col >= 0 && col < 10) ? k_kb_sym_row0[col] : "";
        } else if (row == 1) {
            rw = 38; int gap = 4; int tot = 9 * rw + 8 * gap;
            rx = (OE_DISP_W - tot) / 2 + col * (rw + gap);
            const char *custom_s = (col >= 0 && col < 9) ? lay->sym_row1[col] : NULL;
            lbl = custom_s ? custom_s : ((col >= 0 && col < 9) ? k_kb_sym_row1[col] : "");
        } else {
            const int widths[9] = { 50, 34, 34, 34, 34, 34, 34, 34, 50 };
            int gap = 3; int tot = 338 + 8 * gap;
            rx = (OE_DISP_W - tot) / 2;
            for (int i = 0; i < col && i < 9; i++) rx += widths[i] + gap;
            rw  = (col >= 0 && col < 9) ? widths[col] : 34;
            lbl = (col >= 0 && col < 9) ? k_kb_sym_row2[col] : "";
        }
    } else {
        int n = oe_ui_kb_row_len_ex(lang, custom, false, row);
        if (n < 1) n = 1;
        if (n > OE_UI_KB_MAX_COLS) n = OE_UI_KB_MAX_COLS;
        if (col < 0) col = 0;
        if (col >= n) col = n - 1;
        lbl = lay->rows[row][col];

        if (row == 0 || row == 1) {
            int max_span = (row == 0) ? 384 : 396;
            int gap = (n >= 11) ? 3 : (n == 10 ? 3 : 4);
            rw = (max_span - (n - 1) * gap) / n;
            if (rw > 40) rw = 40;
            int tot = n * rw + (n - 1) * gap;
            rx = (OE_DISP_W - tot) / 2 + col * (rw + gap);
        } else {
            // Row 2: wider 123 (first) & DEL (last) keys, evenly sized alphabet keys in middle
            int gap   = (n >= 11) ? 2 : 3;
            int end_w = (n >= 11) ? 44 : (n == 10 ? 46 : 50);
            int mid_n = (n > 2) ? (n - 2) : 0;
            int max_span = 378;
            int mid_w = (mid_n > 0) ? ((max_span - 2 * end_w - (n - 1) * gap) / mid_n) : 34;
            if (mid_w > 36) mid_w = 36;
            int tot = 2 * end_w + mid_n * mid_w + (n - 1) * gap;
            rx = (OE_DISP_W - tot) / 2;
            for (int i = 0; i < col; i++) {
                int kw = (i == 0 || i == n - 1) ? end_w : mid_w;
                rx += kw + gap;
            }
            rw = (col == 0 || col == n - 1) ? end_w : mid_w;
        }
    }

    if (x) *x = rx;
    if (y) *y = row_y[row];
    if (w) *w = rw;
    if (h) *h = kh;
    if (out_lbl) *out_lbl = lbl ? lbl : "";
}

int oe_ui_kb_row_len(int row) {
    return oe_ui_kb_row_len_ex(OE_UI_KB_EN, NULL, false, row);
}

void oe_ui_kb_get_key_rect(int row, int col, bool symbols, int *x, int *y, int *w, int *h, const char **out_lbl) {
    oe_ui_kb_get_key_rect_ex(OE_UI_KB_EN, NULL, symbols, row, col, x, y, w, h, out_lbl);
}

bool oe_ui_resolve_is_rtl(const oe_ui_obj_t *obj, const oe_ui_obj_t *kb) {
    if (obj) {
        if (obj->style.text_dir == OE_TEXT_DIR_RTL) return true;
        if (obj->style.text_dir == OE_TEXT_DIR_LTR) return false;
    }
    bool kb_rtl = false;
    if (kb) {
        const oe_ui_kb_layout_t *lay = oe_ui_kb_get_layout(kb->data.kb_lang, kb->data.kb_custom);
        kb_rtl = lay->is_rtl;
    }
    if (obj && obj->data.text[0] != '\0') {
        return oe_text_detect_rtl(obj->data.text, kb_rtl);
    }
    return kb_rtl;
}

void oe_ui_notify_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj) {
    if (ctx && obj && obj->in_use && ctx->on_state_change) {
        ctx->on_state_change(obj, ctx->on_state_change_ctx);
    }
}

static bool is_obj_visible(const oe_ui_obj_t *obj) {
    return obj && obj->in_use && (obj->flags & OE_UI_FLAG_VISIBLE) && !(obj->flags & OE_UI_FLAG_HIDDEN);
}

static bool is_obj_enabled(const oe_ui_obj_t *obj) {
    return obj && !(obj->state & OE_UI_STATE_DISABLED);
}

const oe_ui_img_ops_t *oe_ui_img_ops = NULL; // Set by oe_ui_image.cpp when images are used
const oe_ui_picker_ops_t *oe_ui_picker_ops = NULL; // Set by oe_ui_picker.cpp when pickers are used

static oe_gfx_rect_t obj_screen_rect(const oe_ui_obj_t *obj) {
    int e = oe_ui_obj_ext(obj);
    oe_gfx_rect_t r = {
        (int16_t)(obj->abs_x - 2 - e),
        (int16_t)(obj->abs_y - 2 - e),
        (int16_t)(obj->abs_x + obj->w + 1 + e),
        (int16_t)(obj->abs_y + obj->h + 1 + e),
    };
    return r;
}

static bool obj_in_active_screen(const oe_ui_ctx_t *ctx, const oe_ui_obj_t *obj) {
    if (!ctx || !ctx->active_screen || !obj) return false;
    const oe_ui_obj_t *p = obj;
    while (p) {
        if (p == ctx->active_screen) return true;
        p = p->parent;
    }
    return false;
}

void oe_ui_invalidate(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj) {
    if (!ctx || !obj || !obj->in_use) return;
    obj->dirty = true;
    if (!obj_in_active_screen(ctx, obj)) return;

    if (obj->type == OE_UI_TYPE_SCREEN) {
        oe_dirty_mark_full(&ctx->dirty);
        return;
    }
    if (obj->has_prev_bounds) {
        oe_dirty_mark(&ctx->dirty, obj->prev_bounds.x0, obj->prev_bounds.y0,
                      obj->prev_bounds.x1, obj->prev_bounds.y1);
    }
    oe_gfx_rect_t cur = obj_screen_rect(obj);
    oe_dirty_mark(&ctx->dirty, cur.x0, cur.y0, cur.x1, cur.y1);
}

// ---------------------------------------------------------------------------
// Value-only redraws for SLIDER / BAR / ARC. The geometry mirrors their painters in
// oe_ui_render.cpp: keep the two in sync.
// ---------------------------------------------------------------------------
static float value_frac(float v, int32_t min_v, int32_t max_v) {
    float span = (float)max_v - (float)min_v;
    if (!(span > 0.0f)) return 0.0f;
    float f = (v - (float)min_v) / span;
    return (f < 0.0f) ? 0.0f : (f > 1.0f ? 1.0f : f);
}

static void grow(oe_gfx_rect_t *r, int x, int y) {
    if (x < r->x0) r->x0 = (int16_t)x;
    if (x > r->x1) r->x1 = (int16_t)x;
    if (y < r->y0) r->y0 = (int16_t)y;
    if (y > r->y1) r->y1 = (int16_t)y;
}

// Advance width of an ASCII string from the font's glyph table (oe_ui_core does not link oe_gfx)
static int ascii_width(const oe_bm_font_t *f, const char *s) {
    int w = 0;
    for (; *s; s++) {
        int adv = f->line_height; // Unknown glyph: a safe upper bound
        for (uint16_t i = 0; i < f->glyph_count; i++) {
            if (f->glyphs[i].code == (uint8_t)*s) { adv = f->glyphs[i].adv; break; }
        }
        w += adv;
    }
    return w;
}

// Screen rect covering everything that differs between values a and b; false = unknown shape
// *extra (optional, n_extra set to 1) is a second small rect for the ARC's start cap.
static bool value_change_rect(const oe_ui_obj_t *o, float a, float b, oe_gfx_rect_t *out,
                              oe_gfx_rect_t *extra, int *n_extra) {
    *n_extra = 0;
    float fa = value_frac(a, o->data.min_val, o->data.max_val);
    float fb = value_frac(b, o->data.min_val, o->data.max_val);
    switch (o->type) {
        case OE_UI_TYPE_SLIDER: {
            const int pad = 12, knob = 14; // Pressed knob radius 13, +1 AA
            int span = o->w - 2 * pad;
            if (span < 4) span = 4;
            int ka = o->abs_x + pad + (int)roundf((float)span * fa);
            int kb = o->abs_x + pad + (int)roundf((float)span * fb);
            int cy = o->abs_y + o->h / 2;
            *out = { (int16_t)((ka < kb ? ka : kb) - knob), (int16_t)(cy - knob),
                     (int16_t)((ka > kb ? ka : kb) + knob), (int16_t)(cy + knob) };
            return true;
        }
        case OE_UI_TYPE_BAR: {
            int wa = (int)roundf((float)o->w * fa), wb = (int)roundf((float)o->w * fb);
            int lo = wa < wb ? wa : wb, hi = wa > wb ? wa : wb;
            int r  = o->style.radius;
            int x0 = (lo < 4 + r) ? o->abs_x : o->abs_x + lo - r - 2; // Rounded end + the 4 px cut-off
            *out = { (int16_t)x0, (int16_t)o->abs_y, (int16_t)(o->abs_x + hi + 2), (int16_t)(o->abs_y + o->h - 1) };
            return true;
        }
        case OE_UI_TYPE_ARC: {
            float cx = (float)o->abs_x + (float)o->w * 0.5f;
            float cy = (float)o->abs_y + (float)o->h * 0.5f;
            int   mn = o->w < o->h ? o->w : o->h;
            float r_mid = (float)(mn / 2) - (float)o->data.arc_thickness * 0.6f - 4.0f;
            float s_deg = (float)o->data.arc_start_deg, e_deg = (float)o->data.arc_end_deg;
            float da = s_deg + (e_deg - s_deg) * fa, db = s_deg + (e_deg - s_deg) * fb;
            float lo = da < db ? da : db, hi = da > db ? da : db;
            oe_gfx_rect_t r = { INT16_MAX, INT16_MAX, INT16_MIN, INT16_MIN };
            auto at = [&](float deg) {
                float rad = deg * 0.0174532925f;
                grow(&r, (int)roundf(cx + sinf(rad) * r_mid), (int)roundf(cy - cosf(rad) * r_mid));
            };
            at(lo);
            at(hi);
            for (float c = ceilf(lo / 90.0f) * 90.0f; c < hi; c += 90.0f) at(c); // Extremes in between
            int m = (int)o->data.arc_thickness / 2 + 2;
            if (m < 10) m = 10; // Pressed knob radius 9, +1 AA
            {   // The accent arc's start-cap AA depends slightly on its sweep: repaint the cap too
                float rad = s_deg * 0.0174532925f;
                int sx = (int)roundf(cx + sinf(rad) * r_mid), sy = (int)roundf(cy - cosf(rad) * r_mid);
                *extra   = { (int16_t)(sx - m), (int16_t)(sy - m), (int16_t)(sx + m), (int16_t)(sy + m) };
                *n_extra = 1;
            }
            r.x0 = (int16_t)(r.x0 - m); r.y0 = (int16_t)(r.y0 - m);
            r.x1 = (int16_t)(r.x1 + m); r.y1 = (int16_t)(r.y1 + m);
            // Centre number (old and new text)
            const oe_bm_font_t *f = o->style.font ? o->style.font : &oe_font_ui_26;
            char sa[16], sb[16];
            snprintf(sa, sizeof(sa), "%ld", (long)roundf(a));
            snprintf(sb, sizeof(sb), "%ld", (long)roundf(b));
            int tw = ascii_width(f, sa), tw2 = ascii_width(f, sb);
            if (tw2 > tw) tw = tw2;
            int tx = o->abs_x + (o->w - tw) / 2, ty = o->abs_y + (o->h - (int)f->line_height) / 2;
            grow(&r, tx - 3, ty - 3);
            grow(&r, tx + tw + 3, ty + (int)f->line_height + 3);
            *out = r;
            return true;
        }
        default:
            return false;
    }
}

void oe_ui_invalidate_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float old_v, float new_v) {
    if (!ctx || !obj || !obj->in_use) return;
    oe_gfx_rect_t cur = obj_screen_rect(obj);
    oe_gfx_rect_t rs[2];
    int n_extra = 0;
    bool settled = !ctx->layout_dirty && obj->has_prev_bounds && obj_in_active_screen(ctx, obj) &&
                   memcmp(&obj->prev_bounds, &cur, sizeof(cur)) == 0;
    if (!settled || !value_change_rect(obj, old_v, new_v, &rs[0], &rs[1], &n_extra)) {
        oe_ui_invalidate(ctx, obj);
        return;
    }
    obj->dirty = true;
    for (int i = 0; i <= n_extra; i++) {
        oe_gfx_rect_t r = rs[i];
        if (r.x0 < cur.x0) r.x0 = cur.x0; // Never outside the widget's own rect
        if (r.y0 < cur.y0) r.y0 = cur.y0;
        if (r.x1 > cur.x1) r.x1 = cur.x1;
        if (r.y1 > cur.y1) r.y1 = cur.y1;
        if (r.x0 <= r.x1 && r.y0 <= r.y1) oe_dirty_mark(&ctx->dirty, r.x0, r.y0, r.x1, r.y1);
    }
}

// Bounding box of the arc band from lo to hi degrees (clockwise from 12:00) at radius r_mid,
// grown by m on every side
static oe_gfx_rect_t arc_range_rect(float cx, float cy, float r_mid, float lo, float hi, int m) {
    oe_gfx_rect_t r = { INT16_MAX, INT16_MAX, INT16_MIN, INT16_MIN };
    auto at = [&](float deg) {
        float rad = deg * 0.0174532925f;
        grow(&r, (int)roundf(cx + sinf(rad) * r_mid), (int)roundf(cy - cosf(rad) * r_mid));
    };
    at(lo);
    at(hi);
    for (float c = ceilf(lo / 90.0f) * 90.0f; c < hi; c += 90.0f) at(c); // Extremes in between
    r.x0 = (int16_t)(r.x0 - m); r.y0 = (int16_t)(r.y0 - m);
    r.x1 = (int16_t)(r.x1 + m); r.y1 = (int16_t)(r.y1 + m);
    return r;
}

// Spinner geometry; mirrors the painter in oe_ui_render.cpp
static float spinner_r_mid(const oe_ui_obj_t *o) {
    int mn = o->w < o->h ? o->w : o->h;
    return (float)mn * 0.5f - (float)o->data.spin_thickness * 0.5f - 1.0f;
}

// Spinner moved from (t0, h0) to (t1, h1): repaint only the arc spans whose colour changed
static void spinner_invalidate_step(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int t0, int h0, int t1, int h1) {
    oe_gfx_rect_t cur = obj_screen_rect(o);
    bool settled = !ctx->layout_dirty && o->has_prev_bounds && obj_in_active_screen(ctx, o) &&
                   memcmp(&o->prev_bounds, &cur, sizeof(cur)) == 0;
    // Bring the new segment next to the old one (the tail wraps 360 -> 0 each turn)
    while (t1 - t0 > 180) { t1 -= 360; h1 -= 360; }
    while (t0 - t1 > 180) { t1 += 360; h1 += 360; }
    if (!settled || (h1 - h0) > 120 || (h0 - h1) > 120) { // Not drawn yet, or a big jump
        oe_ui_invalidate(ctx, o);
        return;
    }
    o->dirty = true;
    float cx = (float)o->abs_x + (float)o->w * 0.5f;
    float cy = (float)o->abs_y + (float)o->h * 0.5f;
    float rm = spinner_r_mid(o);
    int   m  = (int)o->data.spin_thickness / 2 + 3; // Half the stroke, round cap, AA
    oe_gfx_rect_t rs[2] = {
        arc_range_rect(cx, cy, rm, (float)(t0 < t1 ? t0 : t1), (float)(t0 < t1 ? t1 : t0), m),
        arc_range_rect(cx, cy, rm, (float)(h0 < h1 ? h0 : h1), (float)(h0 < h1 ? h1 : h0), m),
    };
    for (int i = 0; i < 2; i++) {
        oe_gfx_rect_t r = rs[i];
        if (r.x0 < cur.x0) r.x0 = cur.x0;
        if (r.y0 < cur.y0) r.y0 = cur.y0;
        if (r.x1 > cur.x1) r.x1 = cur.x1;
        if (r.y1 > cur.y1) r.y1 = cur.y1;
        if (r.x0 <= r.x1 && r.y0 <= r.y1) oe_dirty_mark(&ctx->dirty, r.x0, r.y0, r.x1, r.y1);
    }
}

void oe_ui_invalidate_all(oe_ui_ctx_t *ctx) {
    if (!ctx) return;
    oe_dirty_mark_full(&ctx->dirty);
}

oe_ui_obj_t *oe_ui_obj_alloc(oe_ui_ctx_t *ctx, oe_ui_type_t type, oe_ui_obj_t *parent) {
    if (!ctx) return NULL;
    oe_ui_obj_t *slot = NULL;
    uint16_t idx = 0;
    for (uint16_t i = 0; i < OE_UI_MAX_OBJECTS; i++) {
        if (!ctx->pool[i].in_use) {
            slot = &ctx->pool[i];
            idx  = i;
            break;
        }
    }
    if (!slot) return NULL;
    // Code Review P1-8: never allocate a zombie slot that cannot be attached to a full parent
    if (parent && parent->child_count >= OE_UI_MAX_CHILDREN) return NULL;

    memset(slot, 0, sizeof(*slot));
    slot->in_use        = true;
    slot->id            = (uint16_t)(idx + 1);
    slot->type          = type;
    slot->flags         = OE_UI_FLAG_VISIBLE;
    slot->style.opacity = 255;
    slot->style.text_color   = ctx->theme.text_primary;
    slot->style.accent_color = ctx->theme.primary;
    slot->style.track_color  = ctx->theme.track;
    slot->style.border_color = ctx->theme.border;
    slot->parent        = parent;
    slot->dirty         = true;

    if (parent) {
        parent->children[parent->child_count++] = slot;
        ctx->layout_dirty = true;
    }
    return slot;
}

void oe_ui_obj_delete(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj) {
    if (!ctx || !obj || !obj->in_use) return;
    oe_ui_invalidate(ctx, obj);

    // Cancel any active animations or pointer capture referencing this widget
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].target == obj) {
            ctx->anims[i].active = false;
        }
    }
    if (ctx->captured_obj == obj) {
        ctx->captured_obj = NULL;
        ctx->ptr_state    = OE_UI_PTR_IDLE;
    }
    if (ctx->scroll_obj == obj) ctx->scroll_obj = NULL;
    if (ctx->last_click_obj == obj) ctx->last_click_obj = NULL;
    if (ctx->moving_tile == obj) ctx->moving_tile = NULL;
    if (ctx->swipe.obj == obj && oe_ui_tile_ops) oe_ui_tile_ops->cancel(ctx); // SM-17

    // Code Review P0-7: never leave dangling overlay / keyboard-target pointers behind
    if (ctx->active_dropdown == obj) ctx->active_dropdown = NULL;
    if (ctx->active_keyboard == obj) ctx->active_keyboard = NULL;
    if (obj->type == OE_UI_TYPE_KEYBOARD && obj->data.kb_target) {
        obj->data.kb_target->state &= (uint16_t)~OE_UI_STATE_FOCUSED;
        oe_ui_notify_state(ctx, obj->data.kb_target);
        obj->data.kb_target = NULL;
    }
    for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) {
        oe_ui_obj_t *o = &ctx->pool[i];
        if (o->in_use && o->type == OE_UI_TYPE_KEYBOARD && o->data.kb_target == obj) {
            o->data.kb_target = NULL;
        }
    }

    // Delete children recursively
    while (obj->child_count > 0) {
        oe_ui_obj_delete(ctx, obj->children[obj->child_count - 1]);
    }

    // Detach from parent
    if (obj->parent) {
        oe_ui_obj_t *p = obj->parent;
        for (uint8_t i = 0; i < p->child_count; i++) {
            if (p->children[i] == obj) {
                for (uint8_t j = i; j + 1 < p->child_count; j++) {
                    p->children[j] = p->children[j + 1];
                }
                p->child_count--;
                break;
            }
        }
        ctx->layout_dirty = true;
    }
    oe_ui_screen_trans_forget(ctx, obj); // SM-14: a deleted screen never stays in a transition
    if (ctx->active_screen == obj) ctx->active_screen = NULL;
    for (auto fn : s_delete_listeners) if (fn) fn(obj);
    if (ctx->on_delete) ctx->on_delete(obj, (uint16_t)(obj - ctx->pool), ctx->on_delete_ctx);
    obj->in_use = false;
}

bool oe_ui_add_delete_listener(void (*fn)(oe_ui_obj_t *obj)) {
    if (!fn) return false;
    for (auto &l : s_delete_listeners) {
        if (l == fn) return true;
        if (!l) { l = fn; return true; }
    }
    return false;
}

void oe_ui_screen_load_raw(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen) {
    if (!ctx || !screen) return;
    if (ctx->swipe.obj && oe_ui_tile_ops) oe_ui_tile_ops->cancel(ctx); // SM-17: the screen changes under it
    if (ctx->moving_tile) {
        oe_ui_obj_t *mt = ctx->moving_tile;
        if (mt->in_use && mt->type == OE_UI_TYPE_TILEVIEW && mt->data.tv_state != OE_UI_TILE_IDLE) {
            mt->data.anim_val = 0.0f;
            mt->data.anim_vel = 0.0f;
            mt->data.tv_state = OE_UI_TILE_IDLE;
            mt->data.tv_axis  = 0;
            mt->data.tv_user  = false;
        }
        ctx->moving_tile = NULL;
    }
    // Code Review P0-7: close overlays owned by the outgoing screen so they cannot trap input
    if (ctx->active_dropdown) {
        ctx->active_dropdown->data.dd_open = false;
        ctx->active_dropdown = NULL;
    }
    if (ctx->active_keyboard) {
        oe_ui_obj_t *kb = ctx->active_keyboard;
        if (kb->data.kb_target) {
            kb->data.kb_target->state &= (uint16_t)~OE_UI_STATE_FOCUSED;
            oe_ui_notify_state(ctx, kb->data.kb_target);
            kb->data.kb_target = NULL;
        }
        kb->flags &= (uint16_t)~OE_UI_FLAG_VISIBLE;
        ctx->active_keyboard = NULL;
    }
    // R2-P2-18: release PRESSED state on captured widget before dropping pointer capture
    if (ctx->captured_obj && ctx->captured_obj->in_use && (ctx->captured_obj->state & OE_UI_STATE_PRESSED)) {
        ctx->captured_obj->state &= (uint16_t)~OE_UI_STATE_PRESSED;
        oe_ui_notify_state(ctx, ctx->captured_obj);
    }
    ctx->last_click_obj = NULL;
    ctx->active_screen = screen;
    ctx->captured_obj  = NULL;
    ctx->scroll_obj    = NULL;
    ctx->ptr_state     = OE_UI_PTR_IDLE;
    ctx->layout_dirty  = true;
    oe_ui_update_layout(ctx);
    oe_ui_invalidate_all(ctx);
}

void oe_ui_screen_load(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen) {
    if (!ctx || !screen) return;
    memset(&ctx->scr_trans, 0, sizeof(ctx->scr_trans)); // R2-P1-11: cancel any active transition
    oe_ui_screen_load_raw(ctx, screen);
}

void oe_ui_set_pos(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int16_t x, int16_t y) {
    if (!ctx || !obj) return;
    if (obj->x == x && obj->y == y) return;
    oe_ui_invalidate(ctx, obj);
    obj->x = x;
    obj->y = y;
    ctx->layout_dirty = true;
}

void oe_ui_set_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int16_t w, int16_t h) {
    if (!ctx || !obj) return;
    obj->flags &= (uint16_t)~OE_UI_FLAG_SIZE_CONTENT; // An explicit size wins over content size
    if (obj->w == w && obj->h == h) return;
    oe_ui_invalidate(ctx, obj);
    obj->w = w;
    obj->h = h;
    ctx->layout_dirty = true;
}

void oe_ui_set_visible(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, bool visible) {
    if (!ctx || !obj) return;
    bool cur = is_obj_visible(obj);
    if (cur == visible) return;
    oe_ui_invalidate(ctx, obj);
    if (visible) {
        obj->flags |= OE_UI_FLAG_VISIBLE;
        obj->flags &= (uint16_t)~OE_UI_FLAG_HIDDEN;
    } else {
        obj->flags |= OE_UI_FLAG_HIDDEN;
        obj->flags &= (uint16_t)~OE_UI_FLAG_VISIBLE;
        if (ctx->captured_obj == obj) {
            obj->state &= (uint16_t)~OE_UI_STATE_PRESSED;
            oe_ui_notify_state(ctx, obj);
            ctx->captured_obj = NULL;
            ctx->ptr_state    = OE_UI_PTR_IDLE;
        }
    }
    ctx->layout_dirty = true;
    oe_ui_invalidate(ctx, obj);
}

void oe_ui_set_enabled(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, bool enabled) {
    if (!ctx || !obj) return;
    bool cur = is_obj_enabled(obj);
    if (cur == enabled) return;
    if (enabled) obj->state &= (uint16_t)~OE_UI_STATE_DISABLED;
    else obj->state |= OE_UI_STATE_DISABLED;
    oe_ui_notify_state(ctx, obj);
    oe_ui_invalidate(ctx, obj);
}

void oe_ui_set_layout(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj,
                      oe_ui_layout_t layout, oe_ui_align_t main_align,
                      oe_ui_align_t cross_align, int8_t gap) {
    if (!ctx || !obj) return;
    obj->layout      = layout;
    obj->align_main  = main_align;
    obj->align_cross = cross_align;
    obj->style.gap   = gap;
    ctx->layout_dirty = true;
}

void oe_ui_set_padding(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int8_t pad_x, int8_t pad_y) {
    if (!ctx || !obj) return;
    obj->style.pad_x  = pad_x;
    obj->style.pad_y  = pad_y;
    ctx->layout_dirty = true;
}

void oe_ui_set_event_cb(oe_ui_obj_t *obj, oe_ui_event_cb_t cb, void *user_data) {
    if (!obj) return;
    obj->on_event  = cb;
    obj->user_data = user_data;
}

// ============================================================================
// Recursive Flex Layout & Absolute Coordinate Solver
// ============================================================================
int (*oe_ui_text_width_fn)(const oe_bm_font_t *font, const char *str) = NULL;
const oe_ui_tile_ops_t *oe_ui_tile_ops = NULL;
const oe_ui_grid_ops_t *oe_ui_grid_ops = NULL; // Set by oe_ui_grid.cpp (pay only if used)
const oe_ui_p3_ops_t   *oe_ui_p3_ops   = NULL; // Set by oe_ui_p3.cpp (pay only if used)

static inline bool is_grid(const oe_ui_obj_t *o) {
    return o->type == OE_UI_TYPE_BTNMATRIX || o->type == OE_UI_TYPE_SPINBOX || o->type == OE_UI_TYPE_TABLE;
}

void oe_ui_set_back_surface(oe_ui_ctx_t *ctx, oe_gfx_surface_t *back) {
    if (!ctx || ctx->back_surface == back) return;
    if (ctx->swipe.obj && oe_ui_tile_ops) oe_ui_tile_ops->cancel(ctx); // Its back pixels are gone
    ctx->back_surface = back;
}

static void layout_node(oe_ui_ctx_t *ctx, oe_ui_obj_t *node, int16_t origin_x, int16_t origin_y) {
    if (!node || !node->in_use) return;

    int16_t new_abs_x = (int16_t)(origin_x + node->x);
    int16_t new_abs_y = (int16_t)(origin_y + node->y);
    bool moved = (!node->has_prev_bounds || new_abs_x != node->abs_x || new_abs_y != node->abs_y);
    node->abs_x = new_abs_x;
    node->abs_y = new_abs_y;
    if (!moved) { // Resized (or its draw extent changed) in place: repaint the new area too
        oe_gfx_rect_t nb = obj_screen_rect(node);
        moved = memcmp(&nb, &node->prev_bounds, sizeof(nb)) != 0;
    }
    if (moved && node->has_prev_bounds && node->type != OE_UI_TYPE_SCREEN) {
        oe_dirty_mark(&ctx->dirty, node->prev_bounds.x0, node->prev_bounds.y0,
                      node->prev_bounds.x1, node->prev_bounds.y1);
    }

    const int16_t pad_x = node->style.pad_x;
    const int16_t pad_y = node->style.pad_y;
    const int16_t gap   = node->style.gap;
    const int16_t inner_w = (int16_t)(node->w - 2 * pad_x);
    const int16_t inner_h = (int16_t)(node->h - 2 * pad_y);

    // Count visible non-overlay children participating in flex flow
    int vis_count = 0;
    int total_main = 0;
    for (uint8_t i = 0; i < node->child_count; i++) {
        oe_ui_obj_t *ch = node->children[i];
        if (!is_obj_visible(ch)) continue;
        if (ch->type == OE_UI_TYPE_TOAST || ch->type == OE_UI_TYPE_MODAL || ch->type == OE_UI_TYPE_KEYBOARD) continue;
        if (ch->type == OE_UI_TYPE_LABEL && (ch->flags & OE_UI_FLAG_SIZE_CONTENT) && oe_ui_text_width_fn) {
            const oe_bm_font_t *f = ch->style.font ? ch->style.font : (ctx->default_font ? ctx->default_font : &oe_font_ui_15);
            ch->w = (int16_t)(oe_ui_text_width_fn(f, ch->data.text) + 2); // LVGL content width
        }
        vis_count++;
        total_main += (node->layout == OE_UI_LAYOUT_FLEX_COL) ? ch->h : ch->w;
    }
    if (vis_count > 1) total_main += (vis_count - 1) * gap;

    int16_t scroll_off = (node->type == OE_UI_TYPE_SCROLL) ? (int16_t)roundf(node->data.scroll_y) : 0;
    int16_t tile_ox = 0;
    if (node->type == OE_UI_TYPE_TILEVIEW) { // Active tile at the origin; while it moves (plain
        // mode) the offset slides the tiles; a swipe composite moves pixels, not the layout
        int16_t d = (ctx->swipe.obj == node) ? 0 : (int16_t)lroundf(node->data.anim_val);
        tile_ox      = (int16_t)(node->data.tv_col * node->w + (node->data.tv_axis == 1 ? d : 0));
        scroll_off   = (int16_t)(node->data.tv_row * node->h + (node->data.tv_axis == 2 ? d : 0));
    }

    if (node->layout == OE_UI_LAYOUT_FLEX_COL) {
        int16_t cursor_y = pad_y;
        int16_t eff_gap  = gap;
        if (node->align_main == OE_UI_ALIGN_CENTER && total_main < inner_h) {
            cursor_y = (int16_t)(pad_y + (inner_h - total_main) / 2);
        } else if (node->align_main == OE_UI_ALIGN_END && total_main < inner_h) {
            cursor_y = (int16_t)(pad_y + (inner_h - total_main));
        } else if (node->align_main == OE_UI_ALIGN_SPACE_BETWEEN && vis_count > 1 && total_main < inner_h) {
            eff_gap = (int16_t)(gap + (inner_h - total_main) / (vis_count - 1));
        }

        for (uint8_t i = 0; i < node->child_count; i++) {
            oe_ui_obj_t *ch = node->children[i];
            if (!is_obj_visible(ch)) continue;
            if (ch->type == OE_UI_TYPE_TOAST || ch->type == OE_UI_TYPE_MODAL || ch->type == OE_UI_TYPE_KEYBOARD) {
                layout_node(ctx, ch, node->abs_x, node->abs_y);
                continue;
            }
            int16_t cx = pad_x;
            if (node->align_cross == OE_UI_ALIGN_CENTER) cx = (int16_t)(pad_x + (inner_w - ch->w) / 2);
            else if (node->align_cross == OE_UI_ALIGN_END) cx = (int16_t)(pad_x + (inner_w - ch->w));

            ch->x = cx;
            ch->y = cursor_y;
            layout_node(ctx, ch, node->abs_x, (int16_t)(node->abs_y - scroll_off));
            cursor_y = (int16_t)(cursor_y + ch->h + eff_gap);
        }
        if (node->type == OE_UI_TYPE_SCROLL) {
            node->data.content_h = (int16_t)(cursor_y + pad_y - eff_gap);
            if (node->data.content_h < node->h) node->data.content_h = node->h;
        }
    } else if (node->layout == OE_UI_LAYOUT_FLEX_ROW) {
        int16_t cursor_x = pad_x;
        int16_t eff_gap  = gap;
        if (node->align_main == OE_UI_ALIGN_CENTER && total_main < inner_w) {
            cursor_x = (int16_t)(pad_x + (inner_w - total_main) / 2);
        } else if (node->align_main == OE_UI_ALIGN_END && total_main < inner_w) {
            cursor_x = (int16_t)(pad_x + (inner_w - total_main));
        } else if (node->align_main == OE_UI_ALIGN_SPACE_BETWEEN && vis_count > 1 && total_main < inner_w) {
            eff_gap = (int16_t)(gap + (inner_w - total_main) / (vis_count - 1));
        }

        for (uint8_t i = 0; i < node->child_count; i++) {
            oe_ui_obj_t *ch = node->children[i];
            if (!is_obj_visible(ch)) continue;
            if (ch->type == OE_UI_TYPE_TOAST || ch->type == OE_UI_TYPE_MODAL || ch->type == OE_UI_TYPE_KEYBOARD) {
                layout_node(ctx, ch, node->abs_x, node->abs_y);
                continue;
            }
            int16_t cy = pad_y;
            if (node->align_cross == OE_UI_ALIGN_CENTER) cy = (int16_t)(pad_y + (inner_h - ch->h) / 2);
            else if (node->align_cross == OE_UI_ALIGN_END) cy = (int16_t)(pad_y + (inner_h - ch->h));

            ch->x = cursor_x;
            ch->y = cy;
            layout_node(ctx, ch, node->abs_x, (int16_t)(node->abs_y - scroll_off));
            cursor_x = (int16_t)(cursor_x + ch->w + eff_gap);
        }
    } else {
        int16_t max_bot = node->h;
        for (uint8_t i = 0; i < node->child_count; i++) {
            oe_ui_obj_t *ch = node->children[i];
            if (!is_obj_visible(ch)) continue;
            bool overlay = (ch->type == OE_UI_TYPE_TOAST || ch->type == OE_UI_TYPE_MODAL);
            int16_t off  = overlay ? 0 : scroll_off;
            int16_t offx = overlay ? 0 : tile_ox;
            layout_node(ctx, ch, (int16_t)(node->abs_x - offx), (int16_t)(node->abs_y - off));
            int16_t bot = (int16_t)(ch->y + ch->h + pad_y);
            if (bot > max_bot) max_bot = bot;
        }
        if (node->type == OE_UI_TYPE_SCROLL) {
            node->data.content_h = max_bot;
        }
    }

    node->prev_bounds     = obj_screen_rect(node);
    node->has_prev_bounds = true;
    if (moved && node->type != OE_UI_TYPE_SCREEN) {
        oe_dirty_mark(&ctx->dirty, node->prev_bounds.x0, node->prev_bounds.y0,
                      node->prev_bounds.x1, node->prev_bounds.y1);
    }
}

void oe_ui_update_layout(oe_ui_ctx_t *ctx) {
    if (!ctx || !ctx->active_screen || !ctx->layout_dirty) return;
    ctx->layout_dirty = false;
    layout_node(ctx, ctx->active_screen, 0, 0);
}

// ============================================================================
// Modal-Aware Hit Testing (Top-Most Z-Order + Clip Bounds)
// ============================================================================
static bool pt_in_rect(int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t rw, int16_t rh) {
    return (x >= rx && x < rx + rw && y >= ry && y < ry + rh);
}

static oe_ui_obj_t *hit_test_node(oe_ui_obj_t *node, int16_t x, int16_t y,
                                  const oe_gfx_rect_t *clip, bool *modal_blocked) {
    if (!is_obj_visible(node)) return NULL;

    // Respect clip region of any enclosing scroll container
    oe_gfx_rect_t cur_clip = *clip;
    if (node->flags & OE_UI_FLAG_CLIP_CHILD) {
        int16_t nx0 = node->abs_x, ny0 = node->abs_y;
        int16_t nx1 = (int16_t)(node->abs_x + node->w - 1);
        int16_t ny1 = (int16_t)(node->abs_y + node->h - 1);
        if (nx0 > cur_clip.x0) cur_clip.x0 = nx0;
        if (ny0 > cur_clip.y0) cur_clip.y0 = ny0;
        if (nx1 < cur_clip.x1) cur_clip.x1 = nx1;
        if (ny1 < cur_clip.y1) cur_clip.y1 = ny1;
    }

    // Search children in reverse paint order (top-most first)
    for (int i = (int)node->child_count - 1; i >= 0; i--) {
        oe_ui_obj_t *ch = node->children[i];
        if (!is_obj_visible(ch)) continue;

        bool is_modal = (ch->flags & OE_UI_FLAG_MODAL_TRAP) != 0;
        oe_ui_obj_t *hit = hit_test_node(ch, x, y, is_modal ? clip : &cur_clip, modal_blocked);
        if (hit) return hit;

        // INV-U5: Visible modal traps ALL pointer hits so background widgets can never be clicked!
        if (is_modal) {
            if (modal_blocked) *modal_blocked = true;
            return ch;
        }
    }

    if ((node->flags & (OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_DRAGGABLE)) && is_obj_enabled(node)) {
        if (x >= clip->x0 && x <= clip->x1 && y >= clip->y0 && y <= clip->y1 &&
            pt_in_rect(x, y, node->abs_x, node->abs_y, node->w, node->h)) {
            return node;
        }
    }
    return NULL;
}

oe_ui_obj_t *oe_ui_hit_test(oe_ui_ctx_t *ctx, int16_t x, int16_t y) {
    if (!ctx || !ctx->active_screen) return NULL;
    oe_ui_update_layout(ctx);
    // Open keyboard or dropdown popup traps all pointer events on top of everything
    if (ctx->active_keyboard && is_obj_visible(ctx->active_keyboard)) {
        return ctx->active_keyboard;
    }
    if (ctx->active_dropdown && ctx->active_dropdown->data.dd_open) {
        return ctx->active_dropdown;
    }
    oe_gfx_rect_t full = { 0, 0, (int16_t)(ctx->dirty.width - 1), (int16_t)(ctx->dirty.height - 1) };
    bool blocked = false;
    return hit_test_node(ctx->active_screen, x, y, &full, &blocked);
}

// ============================================================================
// Event Dispatch & Interactive Value Mapping
// ============================================================================
static void dispatch_ev(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_event_code_t code, int32_t val, int16_t x, int16_t y);

static oe_ui_obj_t *find_screen_keyboard(oe_ui_obj_t *screen) {
    if (!screen) return NULL;
    for (uint8_t i = 0; i < screen->child_count; i++) {
        if (screen->children[i] && screen->children[i]->type == OE_UI_TYPE_KEYBOARD) {
            return screen->children[i];
        }
    }
    return NULL;
}

static void handle_dropdown_popup_tap(oe_ui_ctx_t *ctx, oe_ui_obj_t *dd, int16_t tx, int16_t ty) {
    int count = dd->data.dd_count;
    int row_h = 44;
    int pop_w = 276;
    int pop_h = count * row_h + 16;
    int pop_x = (ctx->dirty.width - pop_w) / 2;
    int pop_y = (ctx->dirty.height - pop_h) / 2;

    if (tx >= pop_x && tx < pop_x + pop_w && ty >= pop_y + 8 && ty < pop_y + 8 + count * row_h) {
        int idx = (ty - (pop_y + 8)) / row_h;
        if (idx >= 0 && idx < count) {
            dd->data.dd_selected = (uint8_t)idx;
            dd->data.value       = idx;
            dispatch_ev(ctx, dd, OE_UI_EV_VALUE_CHANGED, idx, tx, ty);
        }
    }
    dd->data.dd_open     = false;
    ctx->active_dropdown = NULL;
    oe_ui_invalidate_all(ctx);
}

static void handle_keyboard_tap(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, int16_t tx, int16_t ty) {
    oe_ui_obj_t *target = kb->data.kb_target;
    for (int r = 0; r < 4; r++) {
        int cols = oe_ui_kb_row_len_ex(kb->data.kb_lang, kb->data.kb_custom, kb->data.kb_symbols, r);
        for (int c = 0; c < cols; c++) {
            int kx, ky, kw, kh;
            const char *lbl = "";
            oe_ui_kb_get_key_rect_ex(kb->data.kb_lang, kb->data.kb_custom, kb->data.kb_symbols,
                                     r, c, &kx, &ky, &kw, &kh, &lbl);
            if (tx >= kx && tx < kx + kw && ty >= ky && ty < ky + kh) {
                if (r == 3 && c == 1) {
                    // Multi-language switcher key (cycles enabled built-in languages EN/HE/AR/ES/RU)
                    oe_ui_keyboard_cycle_lang(ctx, kb);
                } else if (strcmp(lbl, "123") == 0 || strcmp(lbl, "ABC") == 0) {
                    kb->data.kb_symbols = !kb->data.kb_symbols;
                    oe_dirty_mark(&ctx->dirty, 30, 48, 436, 366);
                } else if (strcmp(lbl, "OK") == 0) {
                    oe_ui_keyboard_close(ctx, kb);
                    if (target) {
                        dispatch_ev(ctx, target, OE_UI_EV_VALUE_CHANGED,
                                    (int32_t)oe_utf8_char_count(target->data.text), tx, ty);
                    }
                } else if (strcmp(lbl, "CLR") == 0) {
                    if (target) {
                        target->data.text[0] = '\0';
                        oe_dirty_mark(&ctx->dirty, 70, 88, 396, 148);
                    }
                } else if (strcmp(lbl, "DEL") == 0) {
                    if (target && oe_utf8_pop_back(target->data.text)) {
                        oe_dirty_mark(&ctx->dirty, 70, 88, 396, 148);
                    }
                } else if (strcmp(lbl, "SPACE") == 0) {
                    if (target && oe_utf8_append(target->data.text, OE_UI_TEXT_MAX, " ")) {
                        oe_dirty_mark(&ctx->dirty, 70, 88, 396, 148);
                    }
                } else if (lbl[0] != '\0' && target) {
                    if (oe_utf8_append(target->data.text, OE_UI_TEXT_MAX, lbl)) {
                        oe_dirty_mark(&ctx->dirty, 70, 88, 396, 148);
                    }
                }
                return;
            }
        }
    }
}

static void dispatch_ev(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_event_code_t code, int32_t val, int16_t x, int16_t y) {
    if (!obj) return;
    // LVGL Pro parity M2: user-driven value changes reach the ctx-level hook (two-way subject
    // binders) without claiming the widget's single on_event slot.
    if (code == OE_UI_EV_VALUE_CHANGED && ctx && ctx->on_value_change) {
        ctx->on_value_change(obj, val, ctx->on_value_change_ctx);
    }
    if (!obj->on_event) return;
    oe_ui_event_t ev = {};
    ev.code      = code;
    ev.target    = obj;
    ev.value     = val;
    ev.x         = x;
    ev.y         = y;
    ev.user_data = obj->user_data;
    obj->on_event(&ev);
}

void oe_ui_emit_value_changed(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t value) {
    if (ctx && obj && obj->in_use) dispatch_ev(ctx, obj, OE_UI_EV_VALUE_CHANGED, value, obj->abs_x, obj->abs_y);
}

// SM-14 (oe_ui_screen.cpp): called by oe_ui_obj_delete before a slot is recycled
void oe_ui_screen_trans_forget(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj) {
    oe_ui_scr_trans_t *tr = &ctx->scr_trans;
    if (tr->pend == obj) { tr->pend = NULL; tr->has_pend = false; }
    if (tr->state == OE_UI_SCR_IDLE) return;
    if (tr->from == obj) tr->from = NULL; // Composites read surfaces, not objects
    if (tr->to == obj) {
        bool shown = tr->state >= OE_UI_SCR_PREP; // active_screen already switched
        oe_ui_obj_t *from = tr->from;
        tr->state = OE_UI_SCR_IDLE;
        tr->to    = NULL;
        if (shown && from && from->in_use) oe_ui_screen_load_raw(ctx, from); // Back to the old screen
    }
}

void oe_ui_send_event(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_event_code_t code) {
    if (obj && obj->in_use) dispatch_ev(ctx, obj, code, 0, 0, 0);
}

static oe_ui_obj_t *find_enclosing_tileview(oe_ui_obj_t *obj) {
    for (oe_ui_obj_t *p = obj; p; p = p->parent)
        if (p->type == OE_UI_TYPE_TILEVIEW && is_obj_visible(p)) return p;
    return NULL;
}

static bool is_descendant(const oe_ui_obj_t *o, const oe_ui_obj_t *ancestor) {
    for (const oe_ui_obj_t *p = o; p; p = p->parent)
        if (p == ancestor) return true;
    return false;
}

static oe_ui_obj_t *find_enclosing_scroll(oe_ui_obj_t *obj) {
    oe_ui_obj_t *p = obj;
    while (p) {
        if (p->type == OE_UI_TYPE_SCROLL && is_obj_visible(p)) return p;
        p = p->parent;
    }
    return NULL;
}

static void update_slider_from_x(oe_ui_ctx_t *ctx, oe_ui_obj_t *s, int16_t tx) {
    int16_t pad = 12;
    int16_t span = (int16_t)(s->w - 2 * pad);
    if (span < 4) span = 4;
    float frac = (float)(tx - (s->abs_x + pad)) / (float)span;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    int32_t nv = s->data.min_val + (int32_t)roundf(frac * (float)(s->data.max_val - s->data.min_val));
    if (nv != s->data.value) {
        oe_ui_invalidate_value(ctx, s, (float)s->data.value, (float)nv);
        s->data.value    = nv;
        s->data.anim_val = (float)nv;
        dispatch_ev(ctx, s, OE_UI_EV_VALUE_CHANGED, nv, tx, s->abs_y);
    }
}

static void update_arc_from_pt(oe_ui_ctx_t *ctx, oe_ui_obj_t *a, int16_t tx, int16_t ty) {
    float cx = (float)a->abs_x + (float)a->w * 0.5f;
    float cy = (float)a->abs_y + (float)a->h * 0.5f;
    float dx = (float)tx - cx;
    float dy = (float)ty - cy;
    if (dx * dx + dy * dy < 64.0f) return; // Ignore dead center jitter

    // Angle where 0 deg = 12 o'clock, increasing clockwise [0..360)
    float deg = atan2f(dx, -dy) * 57.2957795f;
    if (deg < 0.0f) deg += 360.0f;

    float s_deg = (float)a->data.arc_start_deg;
    float sweep = (float)(a->data.arc_end_deg - a->data.arc_start_deg);
    if (sweep <= 1.0f) return;

    float rel = deg - s_deg;
    while (rel < 0.0f) rel += 360.0f;
    while (rel >= 360.0f) rel -= 360.0f;
    // Snap dead zone to nearest endpoint
    if (rel > sweep) {
        float dead = 360.0f - sweep;
        rel = (rel - sweep < dead * 0.5f) ? sweep : 0.0f;
    }

    float frac = rel / sweep;
    int32_t nv = a->data.min_val + (int32_t)roundf(frac * (float)(a->data.max_val - a->data.min_val));
    if (nv != a->data.value) {
        oe_ui_invalidate_value(ctx, a, (float)a->data.value, (float)nv);
        a->data.value    = nv;
        a->data.anim_val = (float)nv;
        dispatch_ev(ctx, a, OE_UI_EV_VALUE_CHANGED, nv, tx, ty);
    }
}

static bool has_visible_modal(const oe_ui_obj_t *node) {
    if (!is_obj_visible(node)) return false;
    if (node->flags & OE_UI_FLAG_MODAL_TRAP) return true;
    for (uint8_t i = 0; i < node->child_count; i++) {
        if (has_visible_modal(node->children[i])) return true;
    }
    return false;
}

// ============================================================================
// Explicit Pointer Capture & Gesture FSM (SM-7: INV-U1..U5)
// ============================================================================
bool oe_ui_process_input(oe_ui_ctx_t *ctx, const oe_touch_sample_t *tp, int64_t now_us) {
    if (!ctx || !tp || !ctx->active_screen) return false;
    oe_ui_update_layout(ctx);

    if (tp->just_pressed) {
        // SM-17: a press on a moving tileview catches it (its pixels are not where layout says)
        oe_ui_obj_t *mt = ctx->moving_tile;
        bool overlay_up = (ctx->active_keyboard && is_obj_visible(ctx->active_keyboard)) ||
                          (ctx->active_dropdown && ctx->active_dropdown->data.dd_open) ||
                          has_visible_modal(ctx->active_screen);
        if (mt && oe_ui_tile_ops && is_obj_visible(mt) && obj_in_active_screen(ctx, mt) && !overlay_up &&
            pt_in_rect(tp->x, tp->y, mt->abs_x, mt->abs_y, mt->w, mt->h)) {
            ctx->press_x = tp->x;
            ctx->press_y = tp->y;
            ctx->press_t_us = now_us;
            ctx->long_press_fired = true; // No click or long press from a catch
            ctx->captured_obj = mt;
            ctx->scroll_obj   = NULL;
            ctx->ptr_state    = OE_UI_PTR_DRAGGING;
            oe_ui_tile_ops->press(ctx, mt);
            return oe_dirty_is_dirty(&ctx->dirty);
        }
        oe_ui_obj_t *hit = oe_ui_hit_test(ctx, tp->x, tp->y);
        ctx->press_x          = tp->x;
        ctx->press_y          = tp->y;
        ctx->press_t_us       = now_us;
        ctx->long_press_fired = false;
        ctx->captured_obj     = hit;
        bool is_overlay_trap  = hit && (hit->type == OE_UI_TYPE_KEYBOARD ||
                                        (hit->type == OE_UI_TYPE_DROPDOWN && hit->data.dd_open));
        ctx->scroll_obj       = is_overlay_trap ? NULL : find_enclosing_scroll(hit);

        if (hit) {
            hit->state |= OE_UI_STATE_PRESSED;
            oe_ui_notify_state(ctx, hit);
            if (!is_overlay_trap && !is_grid(hit)) { // Grid widgets repaint just the touched button / cell
                oe_ui_invalidate(ctx, hit);
            }
            dispatch_ev(ctx, hit, OE_UI_EV_PRESSED, hit->data.value, tp->x, tp->y);
            // Code Review P1-8: callback may have deleted `hit` (delete clears captured_obj)
            if (!hit->in_use || ctx->captured_obj != hit) {
                ctx->ptr_state = OE_UI_PTR_IDLE;
                return oe_dirty_is_dirty(&ctx->dirty);
            }

            if (hit->type == OE_UI_TYPE_SLIDER) {
                ctx->ptr_state = OE_UI_PTR_DRAGGING;
                update_slider_from_x(ctx, hit, tp->x);
            } else if (hit->type == OE_UI_TYPE_ARC) {
                ctx->ptr_state = OE_UI_PTR_DRAGGING;
                update_arc_from_pt(ctx, hit, tp->x, tp->y);
            } else if (hit->type == OE_UI_TYPE_PICKER && oe_ui_picker_ops) {
                oe_ui_picker_ops->press(ctx, hit); // Catches a moving list; drag or tap decides next
                ctx->ptr_state = OE_UI_PTR_PRESSED;
            } else if (is_grid(hit) && oe_ui_grid_ops) {
                oe_ui_grid_ops->press(ctx, hit, tp->x, tp->y); // Button / cell under the finger
                ctx->ptr_state = OE_UI_PTR_PRESSED;
            } else if (hit->type == OE_UI_TYPE_SCROLL && find_enclosing_tileview(hit)) {
                ctx->ptr_state = OE_UI_PTR_PRESSED; // The drag's axis decides: scroll or swipe
                ctx->scroll_obj = hit;
                hit->data.scroll_vy = 0.0f;
            } else if (hit->type == OE_UI_TYPE_SCROLL) {
                ctx->ptr_state = OE_UI_PTR_SCROLLING;
                ctx->scroll_obj = hit;
                hit->data.scroll_vy = 0.0f;
            } else {
                ctx->ptr_state = OE_UI_PTR_PRESSED;
            }
        } else {
            ctx->ptr_state = OE_UI_PTR_IDLE;
        }
    } else if (tp->pressed) {
        if (ctx->ptr_state == OE_UI_PTR_PRESSED && ctx->captured_obj) {
            bool is_overlay = (ctx->captured_obj->type == OE_UI_TYPE_KEYBOARD ||
                               (ctx->captured_obj->type == OE_UI_TYPE_DROPDOWN && ctx->captured_obj->data.dd_open));
            if (is_overlay) {
                return oe_dirty_is_dirty(&ctx->dirty);
            }
            int16_t ddx = (int16_t)abs(tp->x - ctx->press_x);
            int16_t ddy = (int16_t)abs(tp->y - ctx->press_y);
            if (is_grid(ctx->captured_obj) && oe_ui_grid_ops) {
                oe_ui_grid_ops->move(ctx, ctx->captured_obj, tp->x, tp->y); // Slide between buttons
                if (!ctx->captured_obj || !ctx->captured_obj->in_use) return oe_dirty_is_dirty(&ctx->dirty);
            }

            oe_ui_obj_t *tv = (ddx > DRAG_THRESH_PX || ddy > DRAG_THRESH_PX) ? find_enclosing_tileview(ctx->captured_obj) : NULL;
            // SM-17: a tileview takes a drag along an axis it can move on; a scroll container inside
            // it keeps vertical drags, a picker its own
            bool tv_takes = false;
            if (tv && oe_ui_tile_ops && ctx->captured_obj->type != OE_UI_TYPE_PICKER) {
                int16_t sdx = (int16_t)(tp->x - ctx->press_x), sdy = (int16_t)(tp->y - ctx->press_y);
                bool horiz = ddx >= ddy;
                bool inner_scroll = ctx->scroll_obj && is_descendant(ctx->scroll_obj, tv);
                tv_takes = horiz ? oe_ui_tile_ops->can_leave(tv, sdx, 0)
                                 : (!inner_scroll && oe_ui_tile_ops->can_leave(tv, 0, sdy));
            }
            if (tv_takes) {
                if (ctx->captured_obj->state & OE_UI_STATE_PRESSED) {
                    ctx->captured_obj->state &= (uint16_t)~OE_UI_STATE_PRESSED;
                    oe_ui_notify_state(ctx, ctx->captured_obj);
                    oe_ui_invalidate(ctx, ctx->captured_obj);
                }
                if (is_grid(ctx->captured_obj) && oe_ui_grid_ops) {
                    oe_ui_grid_ops->release(ctx, ctx->captured_obj, INT16_MIN, INT16_MIN, false);
                }
                ctx->captured_obj = tv;
                ctx->scroll_obj   = NULL;
                ctx->ptr_state    = OE_UI_PTR_DRAGGING;
                oe_ui_tile_ops->press(ctx, tv);
                oe_ui_tile_ops->drag(ctx, tv, (int16_t)(tp->x - ctx->press_x), (int16_t)(tp->y - ctx->press_y));
            // A picker keeps its own vertical drags (it scrolls rows, not the page)
            } else if (ddy > DRAG_THRESH_PX && ctx->captured_obj->type == OE_UI_TYPE_PICKER && oe_ui_picker_ops) {
                ctx->captured_obj->state &= (uint16_t)~OE_UI_STATE_PRESSED;
                oe_ui_notify_state(ctx, ctx->captured_obj);
                ctx->ptr_state = OE_UI_PTR_DRAGGING;
                oe_ui_picker_ops->drag(ctx, ctx->captured_obj, (int16_t)(tp->y - ctx->press_y));
            // INV-U2: Hand off vertical drag (> 10 px) to enclosing scroll container cleanly!
            } else if (ddy > DRAG_THRESH_PX && ctx->scroll_obj) {
                ctx->captured_obj->state &= (uint16_t)~OE_UI_STATE_PRESSED;
                oe_ui_notify_state(ctx, ctx->captured_obj);
                oe_ui_invalidate(ctx, ctx->captured_obj);
                if (is_grid(ctx->captured_obj) && oe_ui_grid_ops) {
                    oe_ui_grid_ops->release(ctx, ctx->captured_obj, INT16_MIN, INT16_MIN, false);
                }
                ctx->captured_obj          = NULL;
                ctx->ptr_state             = OE_UI_PTR_SCROLLING;
                ctx->scroll_obj->data.scroll_vy = 0.0f;
            } else if (ddx > DRAG_THRESH_PX || ddy > DRAG_THRESH_PX) {
                // Dragged off target -> clear visual PRESSED state immediately (INV-U1)
                bool inside = pt_in_rect(tp->x, tp->y,
                                         ctx->captured_obj->abs_x, ctx->captured_obj->abs_y,
                                         ctx->captured_obj->w, ctx->captured_obj->h);
                bool was_p = (ctx->captured_obj->state & OE_UI_STATE_PRESSED) != 0;
                if (inside != was_p) {
                    if (inside) ctx->captured_obj->state |= OE_UI_STATE_PRESSED;
                    else ctx->captured_obj->state &= (uint16_t)~OE_UI_STATE_PRESSED;
                    oe_ui_notify_state(ctx, ctx->captured_obj);
                    if (!is_grid(ctx->captured_obj)) oe_ui_invalidate(ctx, ctx->captured_obj);
                }
            } else if (!ctx->long_press_fired && (now_us - ctx->press_t_us >= LONG_PRESS_US)) {
                // INV-U3: Fire LONG_PRESSED once and suppress CLICKED on lift
                ctx->long_press_fired = true;
                dispatch_ev(ctx, ctx->captured_obj, OE_UI_EV_LONG_PRESSED,
                            ctx->captured_obj->data.value, tp->x, tp->y);
            }
        } else if (ctx->ptr_state == OE_UI_PTR_DRAGGING && ctx->captured_obj) {
            if (ctx->captured_obj->type == OE_UI_TYPE_SLIDER) {
                update_slider_from_x(ctx, ctx->captured_obj, tp->x);
            } else if (ctx->captured_obj->type == OE_UI_TYPE_ARC) {
                update_arc_from_pt(ctx, ctx->captured_obj, tp->x, tp->y);
            } else if (ctx->captured_obj->type == OE_UI_TYPE_PICKER && oe_ui_picker_ops) {
                oe_ui_picker_ops->drag(ctx, ctx->captured_obj, (int16_t)(tp->y - ctx->press_y));
            } else if (ctx->captured_obj->type == OE_UI_TYPE_TILEVIEW && oe_ui_tile_ops) {
                oe_ui_tile_ops->drag(ctx, ctx->captured_obj, (int16_t)(tp->x - ctx->press_x), (int16_t)(tp->y - ctx->press_y));
            }
        } else if (ctx->ptr_state == OE_UI_PTR_SCROLLING && ctx->scroll_obj) {
            oe_ui_obj_t *sc = ctx->scroll_obj;
            float max_s = (float)(sc->data.content_h - sc->h);
            if (max_s < 0.0f) max_s = 0.0f;
            float delta = -(float)tp->dy;
            // Rubber-band resistance past edges
            if ((sc->data.scroll_y < 0.0f && delta < 0.0f) ||
                (sc->data.scroll_y > max_s && delta > 0.0f)) {
                delta *= 0.35f;
            }
            if (delta != 0.0f) {
                sc->data.scroll_y += delta;
                ctx->layout_dirty = true;
                oe_ui_invalidate(ctx, sc);
                dispatch_ev(ctx, sc, OE_UI_EV_SCROLL, (int32_t)sc->data.scroll_y, tp->x, tp->y);
            }
        }
    } else if (tp->just_released) {
        if (ctx->ptr_state == OE_UI_PTR_SCROLLING && ctx->scroll_obj) {
            ctx->scroll_obj->data.scroll_vy = -tp->vy;
        } else if (ctx->captured_obj) {
            oe_ui_obj_t *obj = ctx->captured_obj;
            bool is_overlay_trap = (obj->type == OE_UI_TYPE_KEYBOARD && ctx->active_keyboard == obj) ||
                                   (obj->type == OE_UI_TYPE_DROPDOWN && obj->data.dd_open && ctx->active_dropdown == obj);
            // INV-U1: Always clear PRESSED on captured target!
            if (obj->state & OE_UI_STATE_PRESSED) {
                obj->state &= (uint16_t)~OE_UI_STATE_PRESSED;
                oe_ui_notify_state(ctx, obj);
                if (!is_overlay_trap && !is_grid(obj)) oe_ui_invalidate(ctx, obj);
            }
            dispatch_ev(ctx, obj, OE_UI_EV_RELEASED, obj->data.value, tp->x, tp->y);
            if (!obj->in_use) goto release_done; // Code Review P1-8: deleted inside callback
            if (obj->type == OE_UI_TYPE_PICKER && oe_ui_picker_ops && ctx->ptr_state == OE_UI_PTR_DRAGGING) {
                oe_ui_picker_ops->release(ctx, obj, tp->vy); // Fling or snap (SM-16)
            }
            if (obj->type == OE_UI_TYPE_TILEVIEW && oe_ui_tile_ops && ctx->ptr_state == OE_UI_PTR_DRAGGING) {
                oe_ui_tile_ops->release(ctx, obj, tp->vx, tp->vy); // Snap to a tile (SM-17)
            }
            if (is_grid(obj) && oe_ui_grid_ops) {
                bool in = pt_in_rect(tp->x, tp->y, obj->abs_x, obj->abs_y, obj->w, obj->h);
                oe_ui_grid_ops->release(ctx, obj, tp->x, tp->y,
                                        ctx->ptr_state == OE_UI_PTR_PRESSED && in && !ctx->long_press_fired);
                if (!obj->in_use) goto release_done;
            }

            bool inside = pt_in_rect(tp->x, tp->y, obj->abs_x, obj->abs_y, obj->w, obj->h);
            if (obj->type == OE_UI_TYPE_KEYBOARD && ctx->active_keyboard == obj) {
                handle_keyboard_tap(ctx, obj, tp->x, tp->y);
            } else if (obj->type == OE_UI_TYPE_DROPDOWN && obj->data.dd_open && ctx->active_dropdown == obj) {
                handle_dropdown_popup_tap(ctx, obj, tp->x, tp->y);
            } else if (ctx->ptr_state == OE_UI_PTR_PRESSED && inside && !ctx->long_press_fired) {
                // Toggle interactive checked widgets automatically
                if (obj->type == OE_UI_TYPE_SWITCH || obj->type == OE_UI_TYPE_CHECKBOX) {
                    bool next = !(obj->state & OE_UI_STATE_CHECKED);
                    oe_ui_switch_set_checked(ctx, obj, next, true);
                    dispatch_ev(ctx, obj, OE_UI_EV_VALUE_CHANGED, next ? 1 : 0, tp->x, tp->y);
                    if (!obj->in_use) goto release_done;
                } else if (obj->flags & OE_UI_FLAG_CHECKABLE) { // LV_OBJ_FLAG_CHECKABLE on any widget
                    obj->state ^= OE_UI_STATE_CHECKED;
                    oe_ui_notify_state(ctx, obj);
                    oe_ui_invalidate(ctx, obj);
                    bool on = (obj->state & OE_UI_STATE_CHECKED) != 0;
                    dispatch_ev(ctx, obj, OE_UI_EV_VALUE_CHANGED, on ? 1 : 0, tp->x, tp->y);
                    if (!obj->in_use) goto release_done;
                } else if (obj->type == OE_UI_TYPE_DROPDOWN && obj->data.dd_count > 0) {
                    obj->data.dd_open    = true;
                    ctx->active_dropdown = obj;
                    oe_ui_invalidate_all(ctx);
                } else if (obj->type == OE_UI_TYPE_PICKER && oe_ui_picker_ops) {
                    oe_ui_picker_ops->tap(ctx, obj, tp->y); // Tapped a row: snap to it
                } else if (obj->type == OE_UI_TYPE_CALENDAR && oe_ui_p3_ops && oe_ui_p3_ops->tap) {
                    oe_ui_p3_ops->tap(ctx, obj, tp->x, tp->y);
                    if (!obj->in_use) goto release_done;
                } else if (obj->type == OE_UI_TYPE_TEXT_INPUT) {
                    oe_ui_obj_t *kb = find_screen_keyboard(ctx->active_screen);
                    if (kb) oe_ui_keyboard_open(ctx, kb, obj);
                }

                // Double-click detection
                if (ctx->last_click_obj == obj && (now_us - ctx->last_click_us) <= DOUBLE_CLICK_US) {
                    dispatch_ev(ctx, obj, OE_UI_EV_DOUBLE_CLICKED, obj->data.value, tp->x, tp->y);
                    ctx->last_click_obj = NULL;
                    if (!obj->in_use) goto release_done;
                } else {
                    ctx->last_click_obj = obj;
                    ctx->last_click_us  = now_us;
                }
                dispatch_ev(ctx, obj, OE_UI_EV_CLICKED, obj->data.value, tp->x, tp->y);
            }
        }

    release_done:
        ctx->captured_obj = NULL;
        ctx->scroll_obj   = NULL;
        ctx->ptr_state    = OE_UI_PTR_IDLE;
    }

    return oe_dirty_is_dirty(&ctx->dirty);
}

// ============================================================================
// Property Tween, Spring & Inertial Scroll Animation Engine (INV-U4)
// ============================================================================
bool oe_ui_anim_start(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float *field_ptr,
                      float from_val, float to_val, int64_t now_us, int64_t dur_us,
                      oe_ui_anim_ease_t ease) {
    if (!ctx || !obj || !field_ptr) return false;
    if (dur_us <= 0) {
        *field_ptr = to_val;
        oe_ui_invalidate(ctx, obj);
        return true;
    }

    // Reuse existing slot targeting the same field if present
    int slot = -1;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        if (ctx->anims[i].active && ctx->anims[i].field_ptr == field_ptr) {
            slot = i;
            break;
        }
        if (!ctx->anims[i].active && slot < 0) slot = i;
    }
    if (slot < 0) {
        *field_ptr = to_val;
        oe_ui_invalidate(ctx, obj);
        return false;
    }

    oe_ui_anim_t *a = &ctx->anims[slot];
    memset(a, 0, sizeof(*a));
    a->active    = true;
    a->gen       = ++ctx->anim_gen_seq;
    a->target    = obj;
    a->field_ptr = field_ptr;
    a->start_val = from_val;
    a->end_val   = to_val;
    a->start_us  = now_us;
    a->dur_us    = dur_us;
    a->inv_dur   = 1.0f / (float)dur_us;
    a->path      = (ease == OE_UI_ANIM_LINEAR) ? oe_ui_anim_path_linear : oe_ui_anim_path_ease_out;
    *field_ptr   = from_val;
    oe_ui_invalidate(ctx, obj);
    return true;
}

// ============================================================================
// Integer exec animations + Q15 easing paths (LVGL Pro parity M1)
// ============================================================================
static inline int32_t q15_mul(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 15); }

int32_t oe_ui_anim_path_linear(int32_t t) { return t; }
int32_t oe_ui_anim_path_ease_in(int32_t t) { return q15_mul(q15_mul(t, t), t); }
int32_t oe_ui_anim_path_ease_out(int32_t t) {
    int32_t inv = OE_UI_ANIM_Q15_ONE - t;
    return OE_UI_ANIM_Q15_ONE - q15_mul(q15_mul(inv, inv), inv);
}
int32_t oe_ui_anim_path_ease_in_out(int32_t t) {
    if (t < OE_UI_ANIM_Q15_ONE / 2) return 4 * q15_mul(q15_mul(t, t), t);
    int32_t u = 2 * OE_UI_ANIM_Q15_ONE - 2 * t;               // (2 - 2t), Q15
    return OE_UI_ANIM_Q15_ONE - q15_mul(q15_mul(u, u), u) / 2;
}
int32_t oe_ui_anim_path_overshoot(int32_t t) {
    // Back-out: 1 + c3 (t-1)^3 + c1 (t-1)^2, c1 = 1.70158, c3 = c1 + 1 (peaks ~1.10 at t ~ 0.57)
    const int32_t c1 = 55757;                                   // 1.70158 in Q15
    const int32_t c3 = c1 + OE_UI_ANIM_Q15_ONE;
    int32_t u  = t - OE_UI_ANIM_Q15_ONE;
    int32_t u2 = q15_mul(u, u);
    return OE_UI_ANIM_Q15_ONE + q15_mul(c3, q15_mul(u2, u)) + q15_mul(c1, u2);
}
int32_t oe_ui_anim_path_bounce(int32_t t) {
    // Standard bounce-out: n1 = 7.5625, d1 = 2.75 (piecewise parabolas)
    const int32_t n1 = 247808;                                  // 7.5625 in Q15
    const int32_t one = OE_UI_ANIM_Q15_ONE;
    if (t >= one) return one;                                   // Exact endpoint (Q15 truncation)
    if (t < one * 4 / 11) return q15_mul(n1, q15_mul(t, t));
    if (t < one * 8 / 11) { int32_t u = t - one * 6 / 11;   return q15_mul(n1, q15_mul(u, u)) + one * 3 / 4; }
    if (t < one * 10 / 11) { int32_t u = t - one * 9 / 11;  return q15_mul(n1, q15_mul(u, u)) + one * 15 / 16; }
    int32_t u = t - one * 21 / 22;
    return q15_mul(n1, q15_mul(u, u)) + one * 63 / 64;
}
int32_t oe_ui_anim_path_step(int32_t t) { return (t >= OE_UI_ANIM_Q15_ONE) ? OE_UI_ANIM_Q15_ONE : 0; }

static inline int32_t lerp_q15(int32_t a, int32_t b, int32_t p) {
    return a + (int32_t)(((int64_t)(b - a) * p) >> 15);
}

int oe_ui_anim_start_ex(oe_ui_ctx_t *ctx, const oe_ui_anim_cfg_t *cfg, int64_t now_us) {
    if (!ctx || !cfg || !cfg->exec_cb) return -1;
    if (cfg->duration_us <= 0) {
        cfg->exec_cb(cfg->target, cfg->playback ? cfg->start : cfg->end, cfg->user);
        if (cfg->target) oe_ui_invalidate(ctx, cfg->target);
        if (cfg->done_cb) cfg->done_cb(cfg->target, cfg->user);
        return -1;
    }
    // LVGL semantics: a new anim on the same target + setter replaces the running one
    int slot = -1;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        oe_ui_anim_t *a = &ctx->anims[i];
        if (a->active && a->target == cfg->target && a->exec_cb == cfg->exec_cb && a->user == cfg->user) {
            slot = i;
            break;
        }
        if (!a->active && slot < 0) slot = i;
    }
    if (slot < 0) {
        cfg->exec_cb(cfg->target, cfg->end, cfg->user);          // Never leave UI mid-state
        if (cfg->target) oe_ui_invalidate(ctx, cfg->target);
        return -1;
    }
    oe_ui_anim_t *a = &ctx->anims[slot];
    memset(a, 0, sizeof(*a));
    a->active          = true;
    a->gen             = ++ctx->anim_gen_seq;
    a->target          = cfg->target;
    a->exec_cb         = cfg->exec_cb;
    a->user            = cfg->user;
    a->start_i         = cfg->start;
    a->end_i           = cfg->end;
    a->last_i          = cfg->start;
    a->has_last        = !cfg->skip_early_apply;
    a->path            = cfg->path ? cfg->path : oe_ui_anim_path_linear;
    a->path_ex         = cfg->path_ex;
    a->done_cb         = cfg->done_cb;
    a->playback        = cfg->playback;
    a->repeats_left    = (cfg->repeat_count == OE_UI_ANIM_REPEAT_INFINITE)
                             ? OE_UI_ANIM_REPEAT_INFINITE
                             : (uint16_t)(cfg->repeat_count > 1 ? cfg->repeat_count - 1 : 0);
    a->dur_us          = cfg->duration_us;
    a->inv_dur         = 1.0f / (float)cfg->duration_us;
    a->pb_dur_us       = cfg->playback_duration_us > 0 ? cfg->playback_duration_us : cfg->duration_us;
    a->inv_pb_dur      = 1.0f / (float)a->pb_dur_us;
    a->pb_delay_us     = cfg->playback_delay_us > 0 ? cfg->playback_delay_us : 0;
    a->repeat_delay_us = cfg->repeat_delay_us > 0 ? cfg->repeat_delay_us : 0;
    a->start_us        = now_us + (cfg->delay_us > 0 ? cfg->delay_us : 0);
    if (!cfg->skip_early_apply) {
        uint32_t gen = a->gen;
        cfg->exec_cb(cfg->target, cfg->start, cfg->user);       // Early-apply the start value
        if (!a->active || a->gen != gen) return -1;             // Callback cancelled/replaced this slot
        if (cfg->target) oe_ui_invalidate(ctx, cfg->target);
    }
    return slot;
}

int oe_ui_anim_stop(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_anim_exec_cb_t exec_cb) {
    if (!ctx || !obj) return 0;
    int n = 0;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        oe_ui_anim_t *a = &ctx->anims[i];
        if (a->active && a->target == obj && (!exec_cb || a->exec_cb == exec_cb)) {
            a->active = false;
            n++;
        }
    }
    return n;
}

int oe_ui_anim_active_count(const oe_ui_ctx_t *ctx) {
    if (!ctx) return 0;
    int n = 0;
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) n += ctx->anims[i].active ? 1 : 0;
    return n;
}

// Apply progress p (Q15, eased) of the current phase to the anim's target.
// Returns false if a callback cancelled, deleted, or reused this slot (R2-P0-1).
static bool anim_apply(oe_ui_ctx_t *ctx, oe_ui_anim_t *a, int32_t p, uint32_t gen) {
    if (a->exec_cb) {
        int32_t from = a->reverse_phase ? a->end_i : a->start_i;
        int32_t to   = a->reverse_phase ? a->start_i : a->end_i;
        int32_t v    = lerp_q15(from, to, p);
        if (!a->has_last || v != a->last_i) {
            a->last_i   = v;
            a->has_last = true;
            oe_ui_obj_t *target = a->target;
            a->exec_cb(target, v, a->user);
            if (!a->active || a->gen != gen) return false;
            if (target) oe_ui_invalidate(ctx, target);
        }
    } else if (a->field_ptr) {
        *a->field_ptr = a->start_val + (a->end_val - a->start_val) * ((float)p * (1.0f / 32768.0f));
        oe_ui_invalidate(ctx, a->target);
    }
    return true;
}

// Advance one animation; returns true while it stays active (or was cancelled/reused in a callback).
static bool anim_step(oe_ui_ctx_t *ctx, oe_ui_anim_t *a, int64_t now_us, uint32_t gen) {
    for (int guard = 0; guard < 4; guard++) {       // Catch up at most a few phases per frame
        if (now_us < a->start_us) return true;      // In (repeat) delay: nothing changes, stay alive
        int64_t el  = now_us - a->start_us;
        int64_t dur = a->reverse_phase ? a->pb_dur_us : a->dur_us;
        if (el < dur) {
            float inv = a->reverse_phase ? a->inv_pb_dur : a->inv_dur;
            int32_t t = (int32_t)((float)el * inv * 32768.0f);
            int32_t p = a->path_ex ? a->path_ex(t, a->user) : a->path(t);
            if (!a->active || a->gen != gen) return true;
            anim_apply(ctx, a, p, gen);
            return true;
        }
        // Phase finished: land exactly on its end value
        int32_t p_end = a->path_ex ? a->path_ex(OE_UI_ANIM_Q15_ONE, a->user) : a->path(OE_UI_ANIM_Q15_ONE);
        if (!a->active || a->gen != gen) return true;
        if (!anim_apply(ctx, a, p_end, gen)) return true;
        int64_t phase_end = a->start_us + dur;
        if (a->playback && !a->reverse_phase) {
            a->reverse_phase = true;
            a->start_us      = phase_end + a->pb_delay_us; // Exact accounting: no drift across cycles
            continue;
        }
        if (a->repeats_left == 0) return false;
        if (a->repeats_left != OE_UI_ANIM_REPEAT_INFINITE) a->repeats_left--;
        a->reverse_phase = false;
        a->start_us      = phase_end + a->repeat_delay_us;
        if (a->exec_cb) {
            a->last_i   = a->start_i;
            a->has_last = true;
            oe_ui_obj_t *target = a->target;
            a->exec_cb(target, a->start_i, a->user);
            if (!a->active || a->gen != gen) return true;
            if (target) oe_ui_invalidate(ctx, target);
        }
    }
    return true;
}

// True if any of obj's box lies inside the display and inside every CLIP_CHILD ancestor
// (assumes layout is current; abs coordinates come from the last layout pass)
static bool obj_shows_pixels(const oe_ui_ctx_t *ctx, const oe_ui_obj_t *o) {
    int x0 = o->abs_x, y0 = o->abs_y, x1 = o->abs_x + o->w - 1, y1 = o->abs_y + o->h - 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > ctx->dirty.width - 1)  x1 = ctx->dirty.width - 1;
    if (y1 > ctx->dirty.height - 1) y1 = ctx->dirty.height - 1;
    for (const oe_ui_obj_t *p = o->parent; p && x0 <= x1 && y0 <= y1; p = p->parent) {
        if (!(p->flags & OE_UI_FLAG_CLIP_CHILD)) continue;
        if (p->abs_x > x0) x0 = p->abs_x;
        if (p->abs_y > y0) y0 = p->abs_y;
        if (p->abs_x + p->w - 1 < x1) x1 = p->abs_x + p->w - 1;
        if (p->abs_y + p->h - 1 < y1) y1 = p->abs_y + p->h - 1;
    }
    return x0 <= x1 && y0 <= y1;
}

bool oe_ui_tick_anims(oe_ui_ctx_t *ctx, int64_t now_us, float dt_s) {
    if (!ctx) return false;
    ctx->now_us = now_us;
    if (!ctx->active_screen) return false;
    if (dt_s <= 0.0f) dt_s = 0.016f;
    if (dt_s > 0.05f) dt_s = 0.05f;

    bool any_active = false;

    // 1. Explicit property animations (float tweens + integer exec anims with delay/repeat/
    //    playback). A slot is released before its done_cb runs, so the callback may start new
    //    animations (chaining) or delete the target safely.
    for (int i = 0; i < OE_UI_MAX_ANIMS; i++) {
        oe_ui_anim_t *a = &ctx->anims[i];
        if (!a->active) continue;
        uint32_t gen = a->gen;
        if (anim_step(ctx, a, now_us, gen)) {
            if (a->active) any_active = true;
        } else if (a->active && a->gen == gen) {
            oe_ui_anim_done_cb_t done_cb = a->done_cb;
            oe_ui_obj_t *target          = a->target;
            void *user                   = a->user;
            a->active = false;
            if (done_cb) done_cb(target, user);
        }
    }

    // 2. Built-in widget springs (Switch thumb, Bar smooth fill, Scroll inertia, Toast auto-hide)
    for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) {
        oe_ui_obj_t *o = &ctx->pool[i];
        if (!is_obj_visible(o) || !obj_in_active_screen(ctx, o)) continue;

        if (o->type == OE_UI_TYPE_SWITCH || o->type == OE_UI_TYPE_BAR) {
            float target = (o->type == OE_UI_TYPE_SWITCH)
                               ? ((o->state & OE_UI_STATE_CHECKED) ? 1.0f : 0.0f)
                               : (float)o->data.value;
            float diff = target - o->data.anim_val;
            float tol  = (o->type == OE_UI_TYPE_SWITCH) ? 0.005f : 0.05f;
            if (fabsf(diff) > tol || fabsf(o->data.anim_vel) > tol) {
                float prev_val = o->data.anim_val;
                // Critically damped spring
                float acc = 260.0f * diff - 28.0f * o->data.anim_vel;
                o->data.anim_vel += acc * dt_s;
                o->data.anim_val += o->data.anim_vel * dt_s;
                if (fabsf(target - o->data.anim_val) <= tol && fabsf(o->data.anim_vel) <= tol * 4.0f) {
                    o->data.anim_val = target;
                    o->data.anim_vel = 0.0f;
                } else {
                    any_active = true;
                }
                if (o->type == OE_UI_TYPE_BAR) oe_ui_invalidate_value(ctx, o, prev_val, o->data.anim_val);
                else                           oe_ui_invalidate(ctx, o);
            }
        } else if (o->type == OE_UI_TYPE_SCROLL && ctx->scroll_obj != o) {
            float max_s = (float)(o->data.content_h - o->h);
            if (max_s < 0.0f) max_s = 0.0f;

            if (o->data.scroll_y < 0.0f || o->data.scroll_y > max_s) {
                float target = (o->data.scroll_y < 0.0f) ? 0.0f : max_s;
                float diff = target - o->data.scroll_y;
                o->data.scroll_y += diff * (1.0f - expf(-16.0f * dt_s));
                o->data.scroll_vy = 0.0f;
                if (fabsf(target - o->data.scroll_y) < 0.5f) {
                    o->data.scroll_y = target;
                } else {
                    any_active = true;
                }
                ctx->layout_dirty = true;
                oe_ui_invalidate(ctx, o);
            } else if (fabsf(o->data.scroll_vy) > 12.0f) {
                o->data.scroll_y  += o->data.scroll_vy * dt_s;
                o->data.scroll_vy *= expf(-6.5f * dt_s);
                if (o->data.scroll_y < -24.0f) { o->data.scroll_y = -24.0f; o->data.scroll_vy = 0.0f; }
                if (o->data.scroll_y > max_s + 24.0f) { o->data.scroll_y = max_s + 24.0f; o->data.scroll_vy = 0.0f; }
                ctx->layout_dirty = true;
                oe_ui_invalidate(ctx, o);
                any_active = true;
            } else {
                o->data.scroll_vy = 0.0f;
            }
        } else if (o->type == OE_UI_TYPE_PICKER) {
            if (oe_ui_picker_ops && oe_ui_picker_ops->tick(ctx, o, dt_s)) any_active = true;
        } else if (o->type == OE_UI_TYPE_TILEVIEW) {
            if (oe_ui_tile_ops && oe_ui_tile_ops->tick(ctx, o, dt_s)) any_active = true;
        } else if (o->type == OE_UI_TYPE_GIF) {
            // Advances frames only while visible on the active screen (0 frames when hidden)
            if (oe_ui_p3_ops && oe_ui_p3_ops->tick && obj_shows_pixels(ctx, o)) {
                if (oe_ui_p3_ops->tick(ctx, o, now_us)) any_active = true;
            }
        } else if (o->type == OE_UI_TYPE_SPINNER) {
            // Runs only while some of it is on screen: hidden, off the active screen, or scrolled
            // out of every clipping ancestor (a scroll viewport) costs 0 frames
            if (!obj_shows_pixels(ctx, o)) continue;
            if (o->data.spin_t0_us == 0) o->data.spin_t0_us = now_us;
            uint32_t t_ms = (uint32_t)((now_us - o->data.spin_t0_us) / 1000);
            int16_t tail, head;
            oe_ui_spinner_angles(o->data.spin_period_ms, o->data.spin_arc_deg, t_ms, &tail, &head);
            if (tail != o->data.spin_tail_deg || head != o->data.spin_head_deg) {
                int t0 = o->data.spin_tail_deg, h0 = o->data.spin_head_deg;
                o->data.spin_tail_deg = tail;
                o->data.spin_head_deg = head;
                spinner_invalidate_step(ctx, o, t0, h0, tail, head);
            }
            any_active = true;
        } else if (o->type == OE_UI_TYPE_TOAST && o->data.expire_us > 0) {
            if (now_us >= o->data.expire_us) {
                o->data.expire_us = 0;
                oe_ui_set_visible(ctx, o, false);
                dispatch_ev(ctx, o, OE_UI_EV_DISMISSED, 0, o->abs_x, o->abs_y);
            }
        }
    }

    if (ctx->layout_dirty) {
        oe_ui_update_layout(ctx);
    }
    return any_active || oe_dirty_is_dirty(&ctx->dirty);
}
