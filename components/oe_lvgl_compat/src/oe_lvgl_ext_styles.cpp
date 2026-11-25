#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES

#include <string.h>

typedef struct {
    const lv_style_t   *style;
    lv_style_selector_t sel;
} style_entry_t;

typedef struct {
    style_entry_t entries[OE_LVGL_MAX_STYLES_PER_OBJ];
    uint8_t       count;
} obj_style_list_t;

EXT_RAM_BSS_ATTR static obj_style_list_t s_obj_styles[OE_UI_MAX_OBJECTS];

void oe_lvgl_ext_styles_reset(void) {
    memset(s_obj_styles, 0, sizeof(s_obj_styles));
}

void oe_lvgl_ext_styles_clear_idx(uint16_t pool_idx) {
    if (pool_idx < OE_UI_MAX_OBJECTS) memset(&s_obj_styles[pool_idx], 0, sizeof(s_obj_styles[0]));
}

void lv_style_init(lv_style_t *style) {
    if (!style) return;
    memset(style, 0, sizeof(*style));
}

void lv_style_reset(lv_style_t *style) {
    lv_style_init(style);
}

void lv_style_set_bg_color(lv_style_t *s, lv_color_t c)        { if (!s) return; s->bg_color = c; s->mask |= OE_STY_BG_COLOR; }
void lv_style_set_bg_opa(lv_style_t *s, lv_opa_t opa)          { if (!s) return; s->bg_opa = opa; s->mask |= OE_STY_BG_OPA; }
void lv_style_set_border_color(lv_style_t *s, lv_color_t c)    { if (!s) return; s->border_color = c; s->mask |= OE_STY_BORDER_COLOR; }
void lv_style_set_border_width(lv_style_t *s, lv_coord_t w)    { if (!s) return; s->border_width = (uint8_t)(w < 0 ? 0 : w); s->mask |= OE_STY_BORDER_WIDTH; }
void lv_style_set_radius(lv_style_t *s, lv_coord_t r)          { if (!s) return; s->radius = (uint8_t)(r < 0 ? 0 : (r > 255 ? 255 : r)); s->mask |= OE_STY_RADIUS; }
void lv_style_set_text_color(lv_style_t *s, lv_color_t c)      { if (!s) return; s->text_color = c; s->mask |= OE_STY_TEXT_COLOR; }
void lv_style_set_text_font(lv_style_t *s, const lv_font_t *f) { if (!s) return; s->text_font = f; s->mask |= OE_STY_TEXT_FONT; }
void lv_style_set_text_align(lv_style_t *s, lv_text_align_t a) { if (!s) return; s->text_align = a; s->mask |= OE_STY_TEXT_ALIGN; }
void lv_style_set_pad_all(lv_style_t *s, lv_coord_t p)         { if (!s) return; s->pad_all = (int8_t)p; s->mask |= OE_STY_PAD_ALL; }
void lv_style_set_pad_row(lv_style_t *s, lv_coord_t g)         { if (!s) return; s->pad_gap = (int8_t)g; s->mask |= OE_STY_PAD_GAP; }
void lv_style_set_pad_column(lv_style_t *s, lv_coord_t g)      { lv_style_set_pad_row(s, g); }

static void apply_style_entry(lv_obj_t *o, const lv_style_t *s, lv_style_selector_t sel) {
    if (!o || !s) return;
    // Check state selector match (0 = LV_STATE_DEFAULT always applies; otherwise require state bit)
    uint16_t req_state = (uint16_t)(sel & 0xFFFFu);
    if (req_state != 0 && (o->state & req_state) != req_state) return;

    if (s->mask & OE_STY_BG_COLOR)     lv_obj_set_style_bg_color(o, s->bg_color, sel);
    if (s->mask & OE_STY_BG_OPA)       lv_obj_set_style_bg_opa(o, s->bg_opa, sel);
    if (s->mask & OE_STY_BORDER_COLOR) lv_obj_set_style_border_color(o, s->border_color, sel);
    if (s->mask & OE_STY_BORDER_WIDTH) lv_obj_set_style_border_width(o, s->border_width, sel);
    if (s->mask & OE_STY_RADIUS)       lv_obj_set_style_radius(o, s->radius, sel);
    if (s->mask & OE_STY_TEXT_COLOR)   lv_obj_set_style_text_color(o, s->text_color, sel);
    if (s->mask & OE_STY_TEXT_FONT)    lv_obj_set_style_text_font(o, s->text_font, sel);
    if (s->mask & OE_STY_TEXT_ALIGN)   lv_obj_set_style_text_align(o, s->text_align, sel);
    if (s->mask & OE_STY_PAD_ALL)      lv_obj_set_style_pad_all(o, s->pad_all, sel);
    if (s->mask & OE_STY_PAD_GAP)      lv_obj_set_style_pad_row(o, s->pad_gap, sel);
}

void lv_obj_refresh_style(lv_obj_t *obj) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    const obj_style_list_t *list = &s_obj_styles[idx];
    for (uint8_t i = 0; i < list->count; i++) {
        apply_style_entry(obj, list->entries[i].style, list->entries[i].sel);
    }
}

void lv_obj_add_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj || !style) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    obj_style_list_t *list = &s_obj_styles[idx];
    // Update selector if already attached, else append
    for (uint8_t i = 0; i < list->count; i++) {
        if (list->entries[i].style == style && list->entries[i].sel == sel) {
            lv_obj_refresh_style(obj);
            return;
        }
    }
    if (list->count < OE_LVGL_MAX_STYLES_PER_OBJ) {
        list->entries[list->count].style = style;
        list->entries[list->count].sel   = sel;
        list->count++;
    }
    lv_obj_refresh_style(obj);
}

void lv_obj_remove_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    obj_style_list_t *list = &s_obj_styles[idx];
    uint8_t out = 0;
    for (uint8_t i = 0; i < list->count; i++) {
        bool match_s   = (!style || list->entries[i].style == style);
        bool match_sel = (sel == 0xFFFFFFFFu || list->entries[i].sel == sel);
        if (!(match_s && match_sel)) {
            list->entries[out++] = list->entries[i];
        }
    }
    list->count = out;
    lv_obj_refresh_style(obj);
}

#endif // OE_LVGL_EXT_STYLES
