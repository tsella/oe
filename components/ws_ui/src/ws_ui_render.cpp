#include "ws_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static inline ws_rgb_t to_rgb(ws_ui_color_t c) { return ws_rgb(c.r, c.g, c.b); }
static inline int min_i(int a, int b) { return a < b ? a : b; }
static inline int max_i(int a, int b) { return a > b ? a : b; }

static inline bool rect_intersect(const ws_gfx_rect_t *a, const ws_gfx_rect_t *b, ws_gfx_rect_t *out) {
    int16_t x0 = (int16_t)max_i(a->x0, b->x0);
    int16_t y0 = (int16_t)max_i(a->y0, b->y0);
    int16_t x1 = (int16_t)min_i(a->x1, b->x1);
    int16_t y1 = (int16_t)min_i(a->y1, b->y1);
    if (x0 > x1 || y0 > y1) return false;
    if (out) { out->x0 = x0; out->y0 = y0; out->x1 = x1; out->y1 = y1; }
    return true;
}

static inline ws_ui_color_t dim_color(ws_ui_color_t c, int pct) {
    return ws_ui_rgb((uint8_t)((c.r * pct) / 100),
                     (uint8_t)((c.g * pct) / 100),
                     (uint8_t)((c.b * pct) / 100));
}

static inline ws_ui_color_t lerp_uicol(ws_ui_color_t a, ws_ui_color_t b, float t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    return ws_ui_rgb((uint8_t)(a.r + (b.r - a.r) * t),
                     (uint8_t)(a.g + (b.g - a.g) * t),
                     (uint8_t)(a.b + (b.b - a.b) * t));
}

static inline void fill_span_clipped(ws_gfx_surface_t *s, int x0, int x1, int y,
                                     uint16_t c_be, const ws_gfx_rect_t *clip) {
    if (y < clip->y0 || y > clip->y1) return;
    if (x0 < clip->x0) x0 = clip->x0;
    if (x1 > clip->x1) x1 = clip->x1;
    if (x0 > x1) return;
    uint16_t *row = &s->px[y * WS_DISP_W];
    int x = x0;
    if ((x & 1) && x <= x1) row[x++] = c_be;
    uint32_t pair = ((uint32_t)c_be << 16) | c_be;
    uint32_t *p32 = (uint32_t *)(row + x);
    int pairs = (x1 - x + 1) >> 1;
    for (int i = 0; i < pairs; i++) p32[i] = pair;
    x += pairs << 1;
    if (x <= x1) row[x] = c_be;
}

// Fast clipped rounded rect (zero sqrtf in middle band; exact AA corners clipped to `clip`)
static void draw_rrect_clipped(ws_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                               ws_rgb_t fill, ws_rgb_t border, bool has_border,
                               const ws_gfx_rect_t *clip) {
    if (w <= 0 || h <= 0) return;
    int r = min_i(radius, min_i(w / 2, h / 2));
    if (r < 0) r = 0;

    int x0 = max_i(clip->x0, x);
    int y0 = max_i(clip->y0, y);
    int x1 = min_i(clip->x1, x + w - 1);
    int y1 = min_i(clip->y1, y + h - 1);
    if (x0 > x1 || y0 > y1) return;

    uint16_t fill_be   = ws_rgb_to_be(fill);
    uint16_t border_be = ws_rgb_to_be(border);
    int r2 = r * r;
    int ri = (r > 1) ? (r - 1) : 0;
    int ri2 = ri * ri;

    for (int yy = y0; yy <= y1; yy++) {
        bool in_top = (yy < y + r);
        bool in_bot = (yy > y + h - 1 - r);
        if (!in_top && !in_bot) {
            if (has_border) {
                if (x >= x0 && x <= x1) s->px[yy * WS_DISP_W + x] = border_be;
                if (x + w - 1 >= x0 && x + w - 1 <= x1) s->px[yy * WS_DISP_W + x + w - 1] = border_be;
                fill_span_clipped(s, x + 1, x + w - 2, yy, fill_be, clip);
            } else {
                fill_span_clipped(s, x, x + w - 1, yy, fill_be, clip);
            }
        } else {
            int cy = in_top ? (y + r) : (y + h - 1 - r);
            int dy = yy - cy;
            int dy2 = dy * dy;
            int dx_out = r;
            while (dx_out > 0 && dx_out * dx_out + dy2 > r2) dx_out--;

            int lx = x + r - dx_out;
            int rx = x + w - 1 - r + dx_out;
            if (!has_border) {
                fill_span_clipped(s, lx, rx, yy, fill_be, clip);
            } else if (yy == y || yy == y + h - 1) {
                fill_span_clipped(s, lx, rx, yy, border_be, clip);
            } else {
                int dx_in = ri;
                while (dx_in > 0 && dx_in * dx_in + dy2 > ri2) dx_in--;
                int ilx = x + r - dx_in;
                int irx = x + w - 1 - r + dx_in;
                fill_span_clipped(s, lx, ilx - 1, yy, border_be, clip);
                fill_span_clipped(s, ilx, irx, yy, fill_be, clip);
                fill_span_clipped(s, irx + 1, rx, yy, border_be, clip);
            }
        }
    }
}

static void draw_disc_clipped(ws_gfx_surface_t *s, int cx, int cy, int r, uint16_t c_be,
                              const ws_gfx_rect_t *clip) {
    int r2 = r * r;
    int y0 = max_i(clip->y0, cy - r);
    int y1 = min_i(clip->y1, cy + r);
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy;
        int dy2 = dy * dy;
        int dx = r;
        while (dx > 0 && dx * dx + dy2 > r2) dx--;
        fill_span_clipped(s, cx - dx, cx + dx, y, c_be, clip);
    }
}

static void draw_aligned_text(ws_gfx_surface_t *s, const ws_bm_font_t *font,
                              int rx, int ry, int rw, int rh,
                              const char *str, ws_rgb_t col, ws_ui_text_align_t align,
                              const ws_gfx_rect_t *clip) {
    if (!str || !*str) return;
    if (!font) font = &ws_font_ui_15;
    int tw = ws_gfx_text_width(font, str);
    int tx = rx;
    if (align == WS_UI_TEXT_CENTER) tx = rx + (rw - tw) / 2;
    else if (align == WS_UI_TEXT_RIGHT) tx = rx + rw - tw;
    int ty = ry + (rh - (int)font->line_height) / 2;
    ws_gfx_draw_text_clipped(s, font, tx, ty, str, col, 255, clip);
}

static void dim_surface_region(ws_gfx_surface_t *s, const ws_gfx_rect_t *clip) {
    for (int y = clip->y0; y <= clip->y1; y++) {
        uint16_t *row = &s->px[y * WS_DISP_W];
        for (int x = clip->x0; x <= clip->x1; x++) {
            uint16_t be = row[x];
            if (be == 0) continue;
            uint16_t v = (uint16_t)((be >> 8) | (be << 8));
            // Halve R, G, B cleanly in RGB565
            v = (uint16_t)((v >> 1) & 0x7BEF);
            row[x] = (uint16_t)((v >> 8) | (v << 8));
        }
    }
}

// ============================================================================
// Recursive Widget Paint (Strict Dirty-Rect Clipping)
// ============================================================================
static void paint_widget(const ws_ui_ctx_t *ctx, ws_gfx_surface_t *s,
                         const ws_ui_obj_t *o, const ws_gfx_rect_t *clip) {
    if (!o || !o->in_use || !(o->flags & WS_UI_FLAG_VISIBLE) || (o->flags & WS_UI_FLAG_HIDDEN)) {
        return;
    }

    // Modal overlay dims the clipped region behind it before rendering its card
    if (o->type == WS_UI_TYPE_MODAL) {
        dim_surface_region(s, clip);
    }

    ws_gfx_rect_t ob = {
        (int16_t)(o->abs_x - 2),
        (int16_t)(o->abs_y - 2),
        (int16_t)(o->abs_x + o->w + 1),
        (int16_t)(o->abs_y + o->h + 1),
    };
    ws_gfx_rect_t eff_clip;
    if (o->type != WS_UI_TYPE_SCREEN && !rect_intersect(&ob, clip, &eff_clip)) {
        return; // Completely outside dirty region -> culled!
    }
    if (o->type == WS_UI_TYPE_SCREEN) eff_clip = *clip;

    const bool pressed  = (o->state & WS_UI_STATE_PRESSED) != 0;
    const bool checked  = (o->state & WS_UI_STATE_CHECKED) != 0;
    const bool disabled = (o->state & WS_UI_STATE_DISABLED) != 0;
    const ws_bm_font_t *font = o->style.font ? o->style.font : &ws_font_ui_15;

    switch (o->type) {
        case WS_UI_TYPE_SCREEN:
            // Screen backdrop was already cleared for `clip`
            break;

        case WS_UI_TYPE_CARD:
        case WS_UI_TYPE_MODAL: {
            ws_ui_color_t bg = o->style.bg_color;
            ws_ui_color_t bd = o->style.border_color;
            draw_rrect_clipped(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                               to_rgb(bg), to_rgb(bd), o->style.border_width > 0, &eff_clip);
            if (o->type == WS_UI_TYPE_MODAL && o->data.text[0]) {
                draw_aligned_text(s, &ws_font_ui_20, o->abs_x + 10, o->abs_y + 12,
                                  o->w - 20, 26, o->data.text, to_rgb(ctx->theme.text_primary),
                                  WS_UI_TEXT_CENTER, &eff_clip);
            }
            break;
        }

        case WS_UI_TYPE_LABEL: {
            ws_ui_color_t fg = disabled ? dim_color(o->style.text_color, 45) : o->style.text_color;
            draw_aligned_text(s, font, o->abs_x, o->abs_y, o->w, o->h,
                              o->data.text, to_rgb(fg), o->style.text_align, &eff_clip);
            break;
        }

        case WS_UI_TYPE_BUTTON: {
            ws_ui_color_t bg = o->style.bg_color;
            ws_ui_color_t fg = o->style.text_color;
            if (disabled) { bg = dim_color(bg, 35); fg = dim_color(fg, 50); }
            else if (pressed) { bg = dim_color(bg, 72); }
            int inset = pressed ? 1 : 0;
            draw_rrect_clipped(s, o->abs_x + inset, o->abs_y + inset,
                               o->w - 2 * inset, o->h - 2 * inset, o->style.radius,
                               to_rgb(bg), to_rgb(o->style.border_color),
                               o->style.border_width > 0, &eff_clip);
            draw_aligned_text(s, o->style.font ? o->style.font : &ws_font_ui_15,
                              o->abs_x, o->abs_y, o->w, o->h,
                              o->data.text, to_rgb(fg), WS_UI_TEXT_CENTER, &eff_clip);
            break;
        }

        case WS_UI_TYPE_SWITCH: {
            float t = o->data.anim_val;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            ws_ui_color_t track = lerp_uicol(o->style.track_color, o->style.accent_color, t);
            if (disabled) track = dim_color(track, 40);
            draw_rrect_clipped(s, o->abs_x, o->abs_y, o->w, o->h, o->h / 2,
                               to_rgb(track), to_rgb(o->style.border_color), !checked, &eff_clip);
            int r_knob = (o->h / 2) - 4;
            int min_cx = o->abs_x + r_knob + 4;
            int max_cx = o->abs_x + o->w - r_knob - 4;
            int kx = min_cx + (int)roundf((float)(max_cx - min_cx) * t);
            int ky = o->abs_y + o->h / 2;
            draw_disc_clipped(s, kx, ky, r_knob, ws_rgb565_be(255, 255, 255), &eff_clip);
            break;
        }

        case WS_UI_TYPE_CHECKBOX: {
            int box = 24;
            int bx = o->abs_x;
            int by = o->abs_y + (o->h - box) / 2;
            ws_ui_color_t bg = checked ? o->style.accent_color : o->style.track_color;
            draw_rrect_clipped(s, bx, by, box, box, 6, to_rgb(bg),
                               to_rgb(checked ? o->style.accent_color : o->style.border_color),
                               true, &eff_clip);
            if (checked) {
                // Crisp checkmark tick inside checkbox
                ws_gfx_draw_line_aa(s, (float)(bx + 5), (float)(by + 12),
                                    (float)(bx + 10), (float)(by + 18), 2.5f, ws_rgb(0, 0, 0));
                ws_gfx_draw_line_aa(s, (float)(bx + 10), (float)(by + 18),
                                    (float)(bx + 19), (float)(by + 7), 2.5f, ws_rgb(0, 0, 0));
            }
            draw_aligned_text(s, font, bx + box + 10, o->abs_y, o->w - box - 10, o->h,
                              o->data.text, to_rgb(o->style.text_color), WS_UI_TEXT_LEFT, &eff_clip);
            break;
        }

        case WS_UI_TYPE_SLIDER: {
            int pad = 12;
            int track_h = 8;
            int ty = o->abs_y + (o->h - track_h) / 2;
            int span = o->w - 2 * pad;
            if (span < 4) span = 4;
            float frac = (float)(o->data.value - o->data.min_val) /
                         (float)(o->data.max_val - o->data.min_val);
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            int fill_w = (int)roundf((float)span * frac);

            draw_rrect_clipped(s, o->abs_x + pad, ty, span, track_h, track_h / 2,
                               to_rgb(o->style.track_color), to_rgb(o->style.track_color), false, &eff_clip);
            if (fill_w > 4) {
                draw_rrect_clipped(s, o->abs_x + pad, ty, fill_w, track_h, track_h / 2,
                                   to_rgb(o->style.accent_color), to_rgb(o->style.accent_color), false, &eff_clip);
            }
            int kx = o->abs_x + pad + fill_w;
            int ky = o->abs_y + o->h / 2;
            draw_disc_clipped(s, kx, ky, pressed ? 13 : 11, ws_rgb_to_be(to_rgb(o->style.accent_color)), &eff_clip);
            draw_disc_clipped(s, kx, ky, pressed ? 8 : 6, ws_rgb565_be(255, 255, 255), &eff_clip);
            break;
        }

        case WS_UI_TYPE_ARC: {
            float cx = (float)o->abs_x + (float)o->w * 0.5f;
            float cy = (float)o->abs_y + (float)o->h * 0.5f;
            float r_mid = (float)(min_i(o->w, o->h) / 2) - (float)o->data.arc_thickness * 0.6f - 4.0f;
            float s_deg = (float)o->data.arc_start_deg;
            float e_deg = (float)o->data.arc_end_deg;
            float frac = (float)(o->data.value - o->data.min_val) /
                         (float)(o->data.max_val - o->data.min_val);
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            float cur_deg = s_deg + (e_deg - s_deg) * frac;

            ws_gfx_draw_arc_aa(s, cx, cy, r_mid, (float)o->data.arc_thickness,
                               s_deg, e_deg, to_rgb(o->style.track_color), true);
            if (cur_deg - s_deg > 1.0f) {
                ws_gfx_draw_arc_aa(s, cx, cy, r_mid, (float)o->data.arc_thickness,
                                   s_deg, cur_deg, to_rgb(o->style.accent_color), true);
            }
            // Glowing handle knob at arc tip
            float rad = cur_deg * 0.0174532925f;
            int kx = (int)roundf(cx + sinf(rad) * r_mid);
            int ky = (int)roundf(cy - cosf(rad) * r_mid);
            draw_disc_clipped(s, kx, ky, pressed ? 9 : 7, ws_rgb565_be(255, 255, 255), &eff_clip);

            char vstr[16];
            snprintf(vstr, sizeof(vstr), "%ld", (long)o->data.value);
            draw_aligned_text(s, o->style.font ? o->style.font : &ws_font_ui_26,
                              o->abs_x, o->abs_y, o->w, o->h,
                              vstr, to_rgb(o->style.text_color), WS_UI_TEXT_CENTER, &eff_clip);
            break;
        }

        case WS_UI_TYPE_BAR: {
            float frac = (o->data.anim_val - (float)o->data.min_val) /
                         (float)(o->data.max_val - o->data.min_val);
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            int fill_w = (int)roundf((float)o->w * frac);
            draw_rrect_clipped(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                               to_rgb(o->style.track_color), to_rgb(o->style.track_color), false, &eff_clip);
            if (fill_w >= 4) {
                draw_rrect_clipped(s, o->abs_x, o->abs_y, fill_w, o->h, o->style.radius,
                                   to_rgb(o->style.accent_color), to_rgb(o->style.accent_color), false, &eff_clip);
            }
            break;
        }

        case WS_UI_TYPE_ROLLER: {
            draw_rrect_clipped(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                               to_rgb(o->style.bg_color), to_rgb(o->style.border_color),
                               o->style.border_width > 0, &eff_clip);
            const ws_bm_font_t *rf = o->style.font ? o->style.font : &ws_font_num_44;
            int tw = ws_gfx_text_width(rf, o->data.text);
            int tx = o->abs_x + (o->w - tw) / 2;
            int ty = o->abs_y + (o->h - (int)rf->line_height) / 2;
            ws_gfx_draw_rolling_digits(s, rf, tx, ty,
                                       o->data.prev_text, o->data.text, o->data.roll_progress,
                                       to_rgb(o->style.text_color), to_rgb(o->style.bg_color), true);
            break;
        }

        case WS_UI_TYPE_CHART: {
            draw_rrect_clipped(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                               to_rgb(o->style.bg_color), to_rgb(o->style.border_color),
                               o->style.border_width > 0, &eff_clip);
            int pad = 10;
            int gx0 = o->abs_x + pad;
            int gy_base = o->abs_y + o->h - pad;
            int gw = o->w - 2 * pad;
            int gh = o->h - 2 * pad;
            if (gw > 8 && gh > 8 && o->data.chart_count > 0) {
                float span = o->data.chart_max - o->data.chart_min;
                if (span < 1e-4f) span = 1.0f;
                // Optional warning threshold line
                if (o->data.chart_warn_val >= o->data.chart_min && o->data.chart_warn_val <= o->data.chart_max) {
                    int wy = gy_base - (int)((o->data.chart_warn_val - o->data.chart_min) / span * (float)gh);
                    fill_span_clipped(s, gx0, gx0 + gw - 1, wy, ws_rgb565_be(185, 28, 28), &eff_clip);
                }
                int n = o->data.chart_count;
                int slot_w = gw / WS_UI_CHART_MAX_PTS;
                if (slot_w < 2) slot_w = 2;
                int bar_w = (slot_w > 2) ? (slot_w - 2) : 1;
                uint16_t ok_be   = ws_rgb_to_be(to_rgb(o->style.accent_color));
                uint16_t warn_be = ws_rgb_to_be(to_rgb(ctx->theme.danger));
                int start_idx = (o->data.chart_head - n + WS_UI_CHART_MAX_PTS) % WS_UI_CHART_MAX_PTS;
                for (int i = 0; i < n; i++) {
                    float v = o->data.chart_pts[(start_idx + i) % WS_UI_CHART_MAX_PTS];
                    float frac = (v - o->data.chart_min) / span;
                    if (frac < 0.0f) frac = 0.0f;
                    if (frac > 1.0f) frac = 1.0f;
                    int bh = (int)(frac * (float)gh);
                    if (bh < 2) bh = 2;
                    int bx = gx0 + i * slot_w;
                    uint16_t col = (v >= o->data.chart_warn_val) ? warn_be : ok_be;
                    for (int y = gy_base - bh; y <= gy_base; y++) {
                        fill_span_clipped(s, bx, bx + bar_w, y, col, &eff_clip);
                    }
                }
            }
            break;
        }

        case WS_UI_TYPE_SCROLL:
            if (o->style.has_bg) {
                draw_rrect_clipped(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                                   to_rgb(o->style.bg_color), to_rgb(o->style.border_color),
                                   o->style.border_width > 0, &eff_clip);
            }
            break;

        case WS_UI_TYPE_TOAST: {
            draw_rrect_clipped(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                               to_rgb(o->style.bg_color), to_rgb(o->style.border_color), true, &eff_clip);
            draw_aligned_text(s, &ws_font_ui_15, o->abs_x + 12, o->abs_y, o->w - 24, o->h,
                              o->data.text, to_rgb(o->style.text_color), WS_UI_TEXT_CENTER, &eff_clip);
            break;
        }
    }

    // Paint children clipped to scroll viewport if WS_UI_FLAG_CLIP_CHILD is set
    ws_gfx_rect_t child_clip = *clip;
    if (o->flags & WS_UI_FLAG_CLIP_CHILD) {
        ws_gfx_rect_t inner = {
            o->abs_x, o->abs_y,
            (int16_t)(o->abs_x + o->w - 1),
            (int16_t)(o->abs_y + o->h - 1),
        };
        if (!rect_intersect(&inner, clip, &child_clip)) return;
    }

    for (uint8_t i = 0; i < o->child_count; i++) {
        const ws_ui_obj_t *ch = o->children[i];
        // Modals & toasts are always clipped to full dirty rect, not inner scroll rect
        const ws_gfx_rect_t *cc = (ch->type == WS_UI_TYPE_MODAL || ch->type == WS_UI_TYPE_TOAST)
                                      ? clip : &child_clip;
        paint_widget(ctx, s, ch, cc);
    }

    // Scrollbar indicator pill on right edge of WS_UI_TYPE_SCROLL when scrollable
    if (o->type == WS_UI_TYPE_SCROLL && o->data.content_h > o->h) {
        float ratio = (float)o->h / (float)o->data.content_h;
        int thumb_h = max_i(22, (int)((float)(o->h - 16) * ratio));
        float max_s = (float)(o->data.content_h - o->h);
        float frac  = (max_s > 0.0f) ? (o->data.scroll_y / max_s) : 0.0f;
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        int thumb_y = o->abs_y + 8 + (int)((float)(o->h - 16 - thumb_h) * frac);
        draw_rrect_clipped(s, o->abs_x + o->w - 6, thumb_y, 4, thumb_h, 2,
                           ws_rgb_hex(0x475569), ws_rgb_hex(0x475569), false, &eff_clip);
    }
}

bool ws_ui_render(ws_ui_ctx_t *ctx, ws_gfx_surface_t *s) {
    if (!ctx || !s || !s->px || !ctx->active_screen) return false;
    ws_ui_update_layout(ctx);

    ws_dirty_state_t st = ws_dirty_get_state(&ctx->dirty);
    if (st == WS_DIRTY_CLEAN) {
        return false; // 0-frame idle law! Zero CPU paint, zero SPI push!
    }

    ws_rgb_t bg = to_rgb(ctx->active_screen->style.bg_color);
    uint16_t bg_be = ws_rgb_to_be(bg);

    if (st == WS_DIRTY_FULL) {
        ws_gfx_clear(s, bg);
        ws_gfx_rect_t full = { 0, 0, (int16_t)(WS_DISP_W - 1), (int16_t)(s->height - 1) };
        paint_widget(ctx, s, ctx->active_screen, &full);
        ws_gfx_mark_full(s);
    } else {
        // Paint ONLY each dirty rectangle (zero full-frame PSRAM clear!)
        for (int i = 0; i < ctx->dirty.count; i++) {
            ws_gfx_rect_t dr = ctx->dirty.rects[i];
            for (int y = dr.y0; y <= dr.y1; y++) {
                fill_span_clipped(s, dr.x0, dr.x1, y, bg_be, &dr);
            }
            paint_widget(ctx, s, ctx->active_screen, &dr);
            ws_gfx_mark_dirty(s, dr.x0, dr.y0, dr.x1, dr.y1);
        }
    }

    ws_dirty_clear(&ctx->dirty);
    return ws_gfx_is_dirty(s);
}

bool ws_ui_step_and_render(ws_ui_ctx_t *ctx,
                           ws_gfx_surface_t *s,
                           const ws_touch_sample_t *tp,
                           int64_t now_us,
                           float dt_s) {
    if (!ctx || !s) return false;
    if (tp) ws_ui_process_input(ctx, tp, now_us);
    ws_ui_tick_anims(ctx, now_us, dt_s);
    return ws_ui_render(ctx, s);
}

void ws_ui_render_screen_full(ws_ui_ctx_t *ctx, ws_ui_obj_t *screen, ws_gfx_surface_t *s) {
    if (!ctx || !screen || !s) return;
    ws_ui_obj_t *prev = ctx->active_screen;
    ctx->active_screen = screen;
    ctx->layout_dirty  = true;
    ws_ui_update_layout(ctx);
    ws_dirty_mark_full(&ctx->dirty);
    ws_ui_render(ctx, s);
    ctx->active_screen = prev;
}
