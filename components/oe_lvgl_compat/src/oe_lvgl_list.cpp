// LVGL Pro parity Phase 2, M5: lv_list (LVGL 8 and 9) on an oe_ui scroll container.
// Text rows are muted labels; button rows are full-width buttons with left-aligned text and an
// optional image icon. The list is a SCROLL, so long lists scroll with inertia and rubber band.
#include "oe_lvgl_parts.h"

using namespace oe_parts;

static constexpr int16_t kTextRowH = 28;
static constexpr int16_t kBtnRowH  = 44;

lv_obj_t *lv_list_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx) return NULL;
    oe_ui_obj_t *l = oe_ui_scroll_create(ctx, parent, 260, 300);
    if (!l) return NULL;
    l->style.has_bg       = true;
    l->style.bg_color     = ctx->theme.bg_card;
    l->style.border_color = ctx->theme.border;
    l->style.border_width = 1;
    l->style.radius       = 12;
    l->style.pad_x        = 6;
    l->style.pad_y        = 6;
    l->style.gap          = 2;
    return l;
}

lv_obj_t *lv_list_add_text(lv_obj_t *list, const char *txt) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !list) return NULL;
    oe_ui_obj_t *t = oe_ui_label_create(ctx, list, txt ? txt : "");
    if (!t) return NULL;
    oe_ui_set_size(ctx, t, (int16_t)(inner_w(list) - 20), kTextRowH); // Centred: 10 px inset
    t->style.text_color = ctx->theme.text_muted;
    t->style.text_align = OE_UI_TEXT_AUTO;
    return t;
}

lv_obj_t *lv_list_add_button(lv_obj_t *list, const void *icon, const char *txt) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !list) return NULL;
    oe_ui_obj_t *b = oe_ui_button_create(ctx, list, txt ? txt : "", inner_w(list), kBtnRowH);
    if (!b) return NULL;
    b->style.bg_color     = list->style.bg_color;
    b->style.border_width = 0;
    b->style.radius       = 8;
    b->style.text_color   = ctx->theme.text_primary;
    b->style.text_align   = OE_UI_TEXT_AUTO;
    b->style.pad_x        = 14;
    // An image icon sits at the left and pushes the text over. LV_SYMBOL_* strings need an icon
    // font the shim does not have, so they are accepted and not drawn (deferred item E3).
    if (const oe_ui_img_dsc_t *d = oe_lv_img_src_dsc(icon)) {
        oe_ui_obj_t *img = oe_ui_image_create(ctx, b);
        if (img) {
            oe_ui_image_set_src(ctx, img, d);
            oe_ui_set_pos(ctx, img, 12, (int16_t)((kBtnRowH - img->h) / 2));
            b->style.pad_x = (int8_t)(12 + img->w + 10 > 127 ? 127 : 12 + img->w + 10);
        }
    }
    return b;
}

const char *lv_list_get_button_text(lv_obj_t *list, lv_obj_t *btn) {
    (void)list;
    return (btn && btn->in_use) ? btn->data.text : "";
}

void lv_list_set_button_text(lv_obj_t *list, lv_obj_t *btn, const char *txt) {
    (void)list;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && btn && txt) oe_ui_label_set_text(ctx, btn, txt);
}
