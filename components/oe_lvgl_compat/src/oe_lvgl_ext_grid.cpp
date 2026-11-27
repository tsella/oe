// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_GRID) && OE_LVGL_EXT_GRID

#include <string.h>

typedef struct {
    bool        is_grid;
    uint8_t     col_count;
    uint8_t     row_count;
    lv_coord_t  col_dsc[OE_LVGL_GRID_MAX_TRACKS];
    lv_coord_t  row_dsc[OE_LVGL_GRID_MAX_TRACKS];
    // Per-child grid placement fields (used when parent is a grid container)
    bool            has_cell;
    lv_grid_align_t x_align;
    lv_grid_align_t y_align;
    uint8_t         col_pos;
    uint8_t         col_span;
    uint8_t         row_pos;
    uint8_t         row_span;
} grid_meta_t;

EXT_RAM_BSS_ATTR static grid_meta_t s_grid[OE_UI_MAX_OBJECTS];

void oe_lvgl_ext_grid_reset(void) {
    memset(s_grid, 0, sizeof(s_grid));
}

void oe_lvgl_ext_grid_clear_idx(uint16_t pool_idx) {
    if (pool_idx < OE_UI_MAX_OBJECTS) memset(&s_grid[pool_idx], 0, sizeof(s_grid[0]));
}

static void resolve_tracks(const lv_coord_t *dsc, uint8_t count, int avail, int gap,
                           int *out_pos, int *out_sz) {
    if (count == 0) return;
    int total_gap = (count > 1) ? ((count - 1) * gap) : 0;
    int fixed_sum = 0;
    int fr_sum    = 0;

    for (uint8_t i = 0; i < count; i++) {
        if (OE_GRID_IS_FR(dsc[i])) {
            int f = OE_GRID_FR_VAL(dsc[i]);
            fr_sum += (f > 0 ? f : 1);
        } else if (dsc[i] == LV_GRID_CONTENT) {
            fr_sum += 1; // Treat CONTENT as 1fr fallback
        } else {
            fixed_sum += dsc[i];
        }
    }

    int rem = avail - total_gap - fixed_sum;
    if (rem < 0) rem = 0;

    int cursor = 0;
    for (uint8_t i = 0; i < count; i++) {
        int sz = 0;
        if (OE_GRID_IS_FR(dsc[i])) {
            int f = OE_GRID_FR_VAL(dsc[i]);
            if (f <= 0) f = 1;
            sz = (fr_sum > 0) ? ((rem * f) / fr_sum) : 0;
        } else if (dsc[i] == LV_GRID_CONTENT) {
            sz = (fr_sum > 0) ? (rem / fr_sum) : 0;
        } else {
            sz = dsc[i];
        }
        out_pos[i] = cursor;
        out_sz[i]  = sz;
        cursor += sz + gap;
    }
}

void lv_obj_update_grid_layout(lv_obj_t *cont) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !cont) return;
    ptrdiff_t cidx = cont - ctx->pool;
    if (cidx < 0 || cidx >= OE_UI_MAX_OBJECTS) return;

    const grid_meta_t *gm = &s_grid[cidx];
    if (!gm->is_grid || gm->col_count == 0 || gm->row_count == 0) return;

    int pad_x   = cont->style.pad_x;
    int pad_y   = cont->style.pad_y;
    int gap     = cont->style.gap;
    int inner_w = cont->w - 2 * pad_x;
    int inner_h = cont->h - 2 * pad_y;
    if (inner_w < 0) inner_w = 0;
    if (inner_h < 0) inner_h = 0;

    int col_x[OE_LVGL_GRID_MAX_TRACKS] = {};
    int col_w[OE_LVGL_GRID_MAX_TRACKS] = {};
    int row_y[OE_LVGL_GRID_MAX_TRACKS] = {};
    int row_h[OE_LVGL_GRID_MAX_TRACKS] = {};

    resolve_tracks(gm->col_dsc, gm->col_count, inner_w, gap, col_x, col_w);
    resolve_tracks(gm->row_dsc, gm->row_count, inner_h, gap, row_y, row_h);

    for (uint8_t i = 0; i < cont->child_count; i++) {
        lv_obj_t *ch = cont->children[i];
        if (!ch) continue;
        ptrdiff_t k = ch - ctx->pool;
        if (k < 0 || k >= OE_UI_MAX_OBJECTS) continue;
        const grid_meta_t *cm = &s_grid[k];
        if (!cm->has_cell) continue;

        uint8_t c0 = cm->col_pos;
        uint8_t r0 = cm->row_pos;
        if (c0 >= gm->col_count || r0 >= gm->row_count) continue;
        uint8_t c1 = (uint8_t)(c0 + (cm->col_span ? cm->col_span : 1) - 1);
        uint8_t r1 = (uint8_t)(r0 + (cm->row_span ? cm->row_span : 1) - 1);
        if (c1 >= gm->col_count) c1 = (uint8_t)(gm->col_count - 1);
        if (r1 >= gm->row_count) r1 = (uint8_t)(gm->row_count - 1);

        int cell_x = pad_x + col_x[c0];
        int cell_y = pad_y + row_y[r0];
        int cell_w = (col_x[c1] + col_w[c1]) - col_x[c0];
        int cell_h = (row_y[r1] + row_h[r1]) - row_y[r0];

        int nw = ch->w;
        int nh = ch->h;
        if (cm->x_align == LV_GRID_ALIGN_STRETCH) nw = cell_w;
        if (cm->y_align == LV_GRID_ALIGN_STRETCH) nh = cell_h;

        int nx = cell_x;
        if (cm->x_align == LV_GRID_ALIGN_CENTER)      nx = cell_x + (cell_w - nw) / 2;
        else if (cm->x_align == LV_GRID_ALIGN_END)    nx = cell_x + (cell_w - nw);

        int ny = cell_y;
        if (cm->y_align == LV_GRID_ALIGN_CENTER)      ny = cell_y + (cell_h - nh) / 2;
        else if (cm->y_align == LV_GRID_ALIGN_END)    ny = cell_y + (cell_h - nh);

        oe_ui_set_size(ctx, ch, (int16_t)nw, (int16_t)nh);
        oe_ui_set_pos(ctx, ch, (int16_t)nx, (int16_t)ny);
    }
    oe_ui_update_layout(ctx);
}

void lv_obj_set_grid_dsc_array(lv_obj_t *cont, const lv_coord_t col_dsc[], const lv_coord_t row_dsc[]) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !cont || !col_dsc || !row_dsc) return;
    ptrdiff_t idx = cont - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    grid_meta_t *gm = &s_grid[idx];
    gm->is_grid   = true;
    gm->col_count = 0;
    gm->row_count = 0;
    while (gm->col_count < OE_LVGL_GRID_MAX_TRACKS && col_dsc[gm->col_count] != LV_GRID_TEMPLATE_LAST) {
        gm->col_dsc[gm->col_count] = col_dsc[gm->col_count];
        gm->col_count++;
    }
    while (gm->row_count < OE_LVGL_GRID_MAX_TRACKS && row_dsc[gm->row_count] != LV_GRID_TEMPLATE_LAST) {
        gm->row_dsc[gm->row_count] = row_dsc[gm->row_count];
        gm->row_count++;
    }
    // Disable flex on grid container so manual cell placement is never overwritten
    cont->layout = OE_UI_LAYOUT_NONE;
    lv_obj_update_grid_layout(cont);
}

void lv_obj_set_grid_cell(lv_obj_t *obj,
                          lv_grid_align_t x_align, uint8_t col_pos, uint8_t col_span,
                          lv_grid_align_t y_align, uint8_t row_pos, uint8_t row_span) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    grid_meta_t *cm = &s_grid[idx];
    cm->has_cell = true;
    cm->x_align  = x_align;
    cm->y_align  = y_align;
    cm->col_pos  = col_pos;
    cm->col_span = col_span;
    cm->row_pos  = row_pos;
    cm->row_span = row_span;

    if (obj->parent) {
        lv_obj_update_grid_layout(obj->parent);
    }
}

#endif // OE_LVGL_EXT_GRID
