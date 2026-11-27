// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 2, M2: images and image buttons.
//
// Descriptors are the C arrays LVGL 8 and LVGL 9 image converters emit (one superset struct,
// oe_ui_img_dsc_t). Pixels are fetched straight from the descriptor (flash), so nothing is
// decoded or copied ahead of time. The renderer marks painted regions dirty, so this file only
// writes pixels and never calls oe_gfx (it also links into the host FSM suite).
//
// Per-pixel rules (AGENTS.md §4): no integer divide or modulo and no sqrtf in pixel loops;
// opaque pixels are written without reading the framebuffer.
#include "oe_ui_props.h"
#include "oe_ui.h"

#include <math.h>
#include <string.h>

namespace {

enum Kind : uint8_t {
    K_NONE = 0,
    K_565_BE,       // LVGL 8 TRUE_COLOR (LV_COLOR_16_SWAP = 1), LVGL 9 RGB565_SWAPPED
    K_565_BE_KEY,   // LVGL 8 TRUE_COLOR_CHROMA_KEYED (key = pure green)
    K_565_BE_A8I,   // LVGL 8 TRUE_COLOR_ALPHA: 2 bytes colour (BE) + 1 byte alpha
    K_565_LE,       // RGB565
    K_565_LE_A8I,   // ARGB8565 / RGBA5658: 2 bytes colour (LE) + 1 byte alpha
    K_565_LE_A8P,   // RGB565A8: colour plane, then alpha plane
    K_RGB888,       // B, G, R
    K_ARGB8888,     // B, G, R, A
    K_XRGB8888,     // B, G, R, X
    K_L8,
    K_AL88,
    K_A,            // Alpha only, 1/2/4/8 bits (drawn in the recolour colour)
    K_I,            // Indexed 1/2/4/8 bits, palette of B, G, R, A
};

struct Img {
    Kind           k = K_NONE;
    uint8_t        bits = 0;
    bool           premul = false;
    int            w = 0, h = 0;
    uint32_t       stride = 0;  // Bytes per row of `px`
    const uint8_t *px = nullptr;
    const uint8_t *ap = nullptr; // Alpha plane (K_565_LE_A8P)
    uint32_t       astride = 0;
    const uint8_t *pal = nullptr;
};

constexpr uint16_t kChromaKey565 = 0x07E0; // LV_COLOR_CHROMA_KEY = lv_color_hex(0x00FF00)
constexpr uint16_t kFlagPremultiplied = 0x0001;
constexpr uint16_t kFlagCompressed    = 0x0008;

inline uint16_t bswap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
inline uint16_t rd16be(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
inline uint16_t rd16le(const uint8_t *p) { return (uint16_t)((p[1] << 8) | p[0]); }
inline uint16_t c565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

bool decode(const oe_ui_img_dsc_t *d, Img *m) {
    if (!d || !d->data || d->header.w == 0 || d->header.h == 0) return false;
    const bool v9 = d->header.magic == OE_UI_IMG_MAGIC;
    if (v9 && (d->header.flags & kFlagCompressed)) return false;
    Img o;
    o.w = d->header.w;
    o.h = d->header.h;
    o.premul = v9 && (d->header.flags & kFlagPremultiplied);
    uint32_t bpp_bits = 0; // Bits per pixel of the main plane
    switch (d->header.cf) {
        case 0x04: if (v9) return false; o.k = K_565_BE;     bpp_bits = 16; break; // v8 TRUE_COLOR
        case 0x05: if (v9) return false; o.k = K_565_BE_A8I; bpp_bits = 24; break; // v8 TRUE_COLOR_ALPHA
        case 0x06:
            if (v9) { o.k = K_L8; bpp_bits = 8; }                                  // v9 L8
            else    { o.k = K_565_BE_KEY; bpp_bits = 16; }                         // v8 CHROMA_KEYED
            break;
        case 0x07: o.k = K_I; o.bits = 1; break;
        case 0x08: o.k = K_I; o.bits = 2; break;
        case 0x09: o.k = K_I; o.bits = 4; break;
        case 0x0A: o.k = K_I; o.bits = 8; break;
        case 0x0B: o.k = K_A; o.bits = 1; break;
        case 0x0C: o.k = K_A; o.bits = 2; break;
        case 0x0D: o.k = K_A; o.bits = 4; break;
        case 0x0E: o.k = K_A; o.bits = 8; break;
        case 0x0F: o.k = K_RGB888;     bpp_bits = 24; break;
        case 0x10: o.k = K_ARGB8888;   bpp_bits = 32; break;
        case 0x11: o.k = K_XRGB8888;   bpp_bits = 32; break;
        case 0x12: o.k = K_565_LE;     bpp_bits = 16; break;
        case 0x13: o.k = K_565_LE_A8I; bpp_bits = 24; break;
        case 0x14: o.k = K_565_LE_A8P; bpp_bits = 16; break;
        case 0x15: if (!v9) return false; o.k = K_AL88; bpp_bits = 16; break;
        case 0x1B: if (!v9) return false; o.k = K_565_BE; bpp_bits = 16; break;
        default: return false; // RAW, YUV, files, unknown
    }
    if (o.bits) bpp_bits = o.bits;
    uint32_t packed = ((uint32_t)o.w * bpp_bits + 7) >> 3;
    o.stride = (v9 && d->header.stride) ? d->header.stride : packed;
    if (o.stride < packed) return false;
    uint32_t pal_bytes = (o.k == K_I) ? (4u << o.bits) : 0;
    uint64_t need = pal_bytes + (uint64_t)o.stride * (uint32_t)o.h;
    if (o.k == K_565_LE_A8P) {
        o.astride = (v9 && d->header.stride) ? (uint32_t)d->header.stride / 2 : (uint32_t)o.w;
        if (o.astride < (uint32_t)o.w) return false;
        need += (uint64_t)o.astride * (uint32_t)o.h;
    }
    if (d->data_size && d->data_size < need) return false; // Truncated: draw nothing
    o.pal = (o.k == K_I) ? d->data : nullptr;
    o.px  = d->data + pal_bytes;
    if (o.k == K_565_LE_A8P) o.ap = o.px + (size_t)o.stride * (uint32_t)o.h;
    *m = o;
    return true;
}

// Sub-byte sample (MSB first, rows byte-aligned)
inline uint32_t sub_px(const uint8_t *row, int x, int bits) {
    uint32_t bit = (uint32_t)x * (uint32_t)bits;
    uint32_t sh  = 8u - (uint32_t)bits - (bit & 7u);
    return ((uint32_t)row[bit >> 3] >> sh) & ((1u << bits) - 1u);
}
inline uint8_t expand_alpha(uint32_t v, int bits) {
    switch (bits) {
        case 1:  return v ? 255 : 0;
        case 2:  return (uint8_t)(v * 85);
        case 4:  return (uint8_t)(v * 17);
        default: return (uint8_t)v;
    }
}

// Native RGB565 colour of pixel (x, y) (in range); alpha in *a. Specialised per format at
// compile time: ESP-IDF builds with -fno-jump-tables, so a runtime switch per sample would be a
// compare chain in the innermost loop.
// Row-pointer form: `row` = start of the pixel row, `arow` = start of the alpha-plane row
// (RGB565A8 only), `bits` / `pal` for sub-byte formats. Callers compute rows once per row (plain)
// or once per pixel pair of rows (bilinear), never per tap.
template <Kind K>
inline __attribute__((always_inline)) uint16_t fetch_row(const uint8_t *row, const uint8_t *arow, int bits,
                                                         const uint8_t *pal, int x, uint8_t *a);

// Rare formats share one instantiation that switches at run time (keeps Flash small)
inline uint16_t fetch_row_any(Kind k, const uint8_t *row, const uint8_t *arow, int bits, const uint8_t *pal,
                              int x, uint8_t *a) {
    switch (k) {
        case K_565_BE:     return fetch_row<K_565_BE>(row, arow, bits, pal, x, a);
        case K_565_BE_KEY: return fetch_row<K_565_BE_KEY>(row, arow, bits, pal, x, a);
        case K_565_BE_A8I: return fetch_row<K_565_BE_A8I>(row, arow, bits, pal, x, a);
        case K_565_LE:     return fetch_row<K_565_LE>(row, arow, bits, pal, x, a);
        case K_565_LE_A8I: return fetch_row<K_565_LE_A8I>(row, arow, bits, pal, x, a);
        case K_565_LE_A8P: return fetch_row<K_565_LE_A8P>(row, arow, bits, pal, x, a);
        case K_RGB888:     return fetch_row<K_RGB888>(row, arow, bits, pal, x, a);
        case K_ARGB8888:   return fetch_row<K_ARGB8888>(row, arow, bits, pal, x, a);
        case K_XRGB8888:   return fetch_row<K_XRGB8888>(row, arow, bits, pal, x, a);
        case K_L8:         return fetch_row<K_L8>(row, arow, bits, pal, x, a);
        case K_AL88:       return fetch_row<K_AL88>(row, arow, bits, pal, x, a);
        case K_A:          return fetch_row<K_A>(row, arow, bits, pal, x, a);
        case K_I:          return fetch_row<K_I>(row, arow, bits, pal, x, a);
        default:           *a = 0; return 0;
    }
}

template <Kind K>
inline __attribute__((always_inline)) uint16_t fetch_row(const uint8_t *row, const uint8_t *arow, int bits,
                                                         const uint8_t *pal, int x, uint8_t *a) {
    if constexpr (K == K_565_BE)     { *a = 255; return rd16be(row + 2 * x); }
    if constexpr (K == K_565_BE_KEY) { uint16_t c = rd16be(row + 2 * x); *a = (c == kChromaKey565) ? 0 : 255; return c; }
    if constexpr (K == K_565_BE_A8I) { const uint8_t *p = row + 3 * x; *a = p[2]; return rd16be(p); }
    if constexpr (K == K_565_LE)     { *a = 255; return rd16le(row + 2 * x); }
    if constexpr (K == K_565_LE_A8I) { const uint8_t *p = row + 3 * x; *a = p[2]; return rd16le(p); }
    if constexpr (K == K_565_LE_A8P) { *a = arow[x]; return rd16le(row + 2 * x); }
    if constexpr (K == K_RGB888)     { const uint8_t *p = row + 3 * x; *a = 255; return c565(p[2], p[1], p[0]); }
    if constexpr (K == K_ARGB8888)   { const uint8_t *p = row + 4 * x; *a = p[3]; return c565(p[2], p[1], p[0]); }
    if constexpr (K == K_XRGB8888)   { const uint8_t *p = row + 4 * x; *a = 255; return c565(p[2], p[1], p[0]); }
    if constexpr (K == K_L8)         { uint8_t l = row[x]; *a = 255; return c565(l, l, l); }
    if constexpr (K == K_AL88)       { const uint8_t *p = row + 2 * x; *a = p[1]; return c565(p[0], p[0], p[0]); }
    if constexpr (K == K_A)          { *a = expand_alpha(sub_px(row, x, bits), bits); return 0; }
    if constexpr (K == K_I) {
        const uint8_t *e = pal + 4 * sub_px(row, x, bits);
        *a = e[3];
        return c565(e[2], e[1], e[0]);
    }
    (void)arow; (void)bits; (void)pal;
    *a = 0;
    return 0;
}

struct Shade {
    uint8_t  opa;        // Whole-image opacity
    uint8_t  ropa;       // Recolour strength
    uint16_t recolor;    // Native RGB565
    bool     alpha_only; // A1..A8: colour = recolour
    bool     premul;
    bool     plain() const { return opa >= 255 && ropa == 0 && !alpha_only && !premul; }
};

inline __attribute__((always_inline)) uint16_t mix565(uint16_t a, uint16_t b, int t) { // t: 0 = a .. 256 = b
    constexpr uint32_t kM = 0x07E0F81Fu;
    uint32_t t5 = (uint32_t)(t + 4) >> 3; // 0..32
    uint32_t pa = ((uint32_t)a | ((uint32_t)a << 16)) & kM;
    uint32_t pb = ((uint32_t)b | ((uint32_t)b << 16)) & kM;
    uint32_t mix = ((pa * (32u - t5) + pb * t5 + 0x02008010u) >> 5) & kM;
    return (uint16_t)(mix | (mix >> 16));
}

// Write one pixel without shading (opacity 255, no recolour, straight alpha): the common case
inline __attribute__((always_inline)) void put_plain(uint16_t *dst, uint16_t c, int a) {
    if (a >= 255) { *dst = bswap16(c); return; } // Opaque: no framebuffer read
    if (a <= 0) return;
    *dst = bswap16(mix565(bswap16(*dst), c, a + (a >> 7)));
}

// Shade and write one pixel into the RGB565-BE framebuffer
inline __attribute__((always_inline)) void put(uint16_t *dst, uint16_t c, int a, const Shade &sh) {
    if (sh.alpha_only) c = sh.recolor;
    else if (sh.ropa) c = mix565(c, sh.recolor, sh.ropa + (sh.ropa >> 7));
    if (sh.opa < 255) a = (a * (sh.opa + 1)) >> 8;
    if (a <= 0) return;
    if (a >= 255) { *dst = bswap16(c); return; }        // Opaque: no framebuffer read
    uint16_t b = bswap16(*dst);
    if (sh.premul && !sh.alpha_only) {
        int sr = c >> 11, sg = (c >> 5) & 63, sb = c & 31;
        if (sh.opa < 255) { // R2-P2-16: scale premultiplied RGB by whole-image opacity
            int sc = sh.opa + 1;
            sr = (sr * sc) >> 8;
            sg = (sg * sc) >> 8;
            sb = (sb * sc) >> 8;
        }
        int ia = 255 - a;
        int r = sr + (((b >> 11) * ia) >> 8);
        int g = sg + ((((b >> 5) & 63) * ia) >> 8);
        int bl = sb + (((b & 31) * ia) >> 8);
        if (r > 31) r = 31;
        if (g > 63) g = 63;
        if (bl > 31) bl = 31;
        *dst = bswap16((uint16_t)((r << 11) | (g << 5) | bl));
    } else {
        *dst = bswap16(mix565(b, c, a + (a >> 7)));
    }
}

struct Place {
    int   ox, oy;        // Screen position of the untransformed image's top-left
    int   sx, sy;        // Effective scale, 256 = 1x
    int   rot;           // 0.1 degree
    int   px, py;        // Pivot in image pixels
    bool  tile;
    bool  xform;         // Scale or rotation active
    bool  crop;          // Clip to the object's box (untransformed or align-scaled)
};

int clamp_i(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Where and how the image is drawn inside the object (mirrors LVGL 9 lv_image layout)
Place place(const oe_ui_obj_t *o, int iw, int ih) {
    Place p{};
    if (iw <= 0 || ih <= 0) { // R2-P0-3: guard against zero-size descriptors
        p.sx = p.sy = 256;
        p.crop = true;
        return p;
    }
    const oe_ui_data_t &d = o->data;
    p.sx = d.img_scale_x ? d.img_scale_x : 256;
    p.sy = d.img_scale_y ? d.img_scale_y : 256;
    p.rot = d.img_rot;
    p.px = (d.img_pivot_x == OE_UI_IMG_PIVOT_CENTER) ? iw / 2 : d.img_pivot_x;
    p.py = (d.img_pivot_y == OE_UI_IMG_PIVOT_CENTER) ? ih / 2 : d.img_pivot_y;
    p.crop = true;
    const int W = o->w, H = o->h;
    int ax = (W - iw) / 2, ay = (H - ih) / 2; // CENTER
    switch ((oe_ui_img_align_t)d.img_align) {
        case OE_UI_IMG_ALIGN_TOP_LEFT:     ax = 0;      ay = 0;      break;
        case OE_UI_IMG_ALIGN_TOP_MID:                   ay = 0;      break;
        case OE_UI_IMG_ALIGN_TOP_RIGHT:    ax = W - iw; ay = 0;      break;
        case OE_UI_IMG_ALIGN_BOTTOM_LEFT:  ax = 0;      ay = H - ih; break;
        case OE_UI_IMG_ALIGN_BOTTOM_MID:                ay = H - ih; break;
        case OE_UI_IMG_ALIGN_BOTTOM_RIGHT: ax = W - iw; ay = H - ih; break;
        case OE_UI_IMG_ALIGN_LEFT_MID:     ax = 0;                   break;
        case OE_UI_IMG_ALIGN_RIGHT_MID:    ax = W - iw;              break;
        case OE_UI_IMG_ALIGN_TILE:         ax = 0;      ay = 0; p.tile = true; break;
        case OE_UI_IMG_ALIGN_STRETCH:
        case OE_UI_IMG_ALIGN_AUTO_TRANSFORM:
        case OE_UI_IMG_ALIGN_CONTAIN:
        case OE_UI_IMG_ALIGN_COVER: {
            // The align scale replaces the user scale; the image stays centred (pivot = centre)
            int fx = (W << 8) / iw, fy = (H << 8) / ih; // Once per paint, not per pixel
            if (d.img_align == OE_UI_IMG_ALIGN_CONTAIN)    fx = fy = (fx < fy ? fx : fy);
            else if (d.img_align == OE_UI_IMG_ALIGN_COVER) fx = fy = (fx > fy ? fx : fy);
            p.sx = fx > 0 ? fx : 1;
            p.sy = fy > 0 ? fy : 1;
            p.px = iw / 2;
            p.py = ih / 2;
            break;
        }
        default: break; // DEFAULT, CENTER
    }
    p.ox = o->abs_x + ax + (p.tile ? 0 : d.img_ofs_x);
    p.oy = o->abs_y + ay + (p.tile ? 0 : d.img_ofs_y);
    p.xform = p.sx != 256 || p.sy != 256 || (p.rot % 3600) != 0;
    // A user transform may draw past the box (LVGL ext draw size); align scaling stays inside it
    bool user_xform = (d.img_scale_x && d.img_scale_x != 256) || (d.img_scale_y && d.img_scale_y != 256) ||
                      (d.img_rot % 3600) != 0;
    if (user_xform) p.crop = false;
    if (p.xform) p.tile = false;
    return p;
}

inline int16_t clamp_i16f(float v) {
    if (!(v > (float)INT16_MIN)) return INT16_MIN;
    if (v >= (float)INT16_MAX) return INT16_MAX;
    return (int16_t)v;
}

// Screen bounding box of the transformed image
oe_gfx_rect_t xform_bbox(const Place &p, int iw, int ih) {
    float a = (float)p.rot * 0.00174532925f;
    float c = cosf(a), s = sinf(a);
    float fx = (float)p.sx / 256.0f, fy = (float)p.sy / 256.0f;
    float Px = (float)(p.ox + p.px), Py = (float)(p.oy + p.py);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    const float cx[4] = { 0.0f, (float)iw, 0.0f, (float)iw };
    const float cy[4] = { 0.0f, 0.0f, (float)ih, (float)ih };
    for (int i = 0; i < 4; i++) {
        float dx = (cx[i] - (float)p.px) * fx, dy = (cy[i] - (float)p.py) * fy;
        float X = Px + c * dx - s * dy, Y = Py + s * dx + c * dy;
        if (X < x0) x0 = X;
        if (X > x1) x1 = X;
        if (Y < y0) y0 = Y;
        if (Y > y1) y1 = Y;
    }
    oe_gfx_rect_t r = { clamp_i16f(floorf(x0 - 1.0f)), clamp_i16f(floorf(y0 - 1.0f)),
                        clamp_i16f(ceilf(x1 + 1.0f)),  clamp_i16f(ceilf(y1 + 1.0f)) };
    return r;
}

bool intersect(const oe_gfx_rect_t &a, const oe_gfx_rect_t &b, oe_gfx_rect_t *o) {
    o->x0 = a.x0 > b.x0 ? a.x0 : b.x0;
    o->y0 = a.y0 > b.y0 ? a.y0 : b.y0;
    o->x1 = a.x1 < b.x1 ? a.x1 : b.x1;
    o->y1 = a.y1 < b.y1 ? a.y1 : b.y1;
    return o->x0 <= o->x1 && o->y0 <= o->y1;
}

// Untransformed (optionally tiled) blit of `m` with its top-left at (ox, oy), inside `r`
#define FETCH(...) \
    ((K == K_NONE) ? fetch_row_any(m.k, __VA_ARGS__) : fetch_row<(K == K_NONE ? K_565_BE : K)>(__VA_ARGS__))

template <Kind K, bool Plain>
void draw_plain_kp(uint16_t *fb, int fb_w, const Img &m, int ox, int oy, bool tile, const oe_gfx_rect_t &r,
                   const Shade &sh_in) {
    // Locals, not references: framebuffer stores could otherwise alias the int16 rect / shade
    // fields and force reloads + spills every pixel
    const Shade sh = sh_in;
    const int w = m.w, h = m.h, bits = m.bits, ry0 = r.y0, ry1 = r.y1, rx0 = r.x0, rx1 = r.x1;
    const uint32_t stride = m.stride, astride = m.astride;
    const uint8_t *const px = m.px, *const ap = m.ap, *const pal = m.pal;
    const bool copy = (K == K_565_BE) && Plain;
    for (int y = ry0; y <= ry1; y++) {
        int sy = y - oy;
        if (tile) { sy %= h; if (sy < 0) sy += h; } // Once per row
        else if (sy < 0 || sy >= h) continue;
        int x0 = rx0, x1 = rx1;
        if (!tile) {
            if (x0 < ox) x0 = ox;
            if (x1 > ox + w - 1) x1 = ox + w - 1;
            if (x0 > x1) continue;
        }
        int sx = x0 - ox;
        if (tile) { sx %= w; if (sx < 0) sx += w; } // Once per row
        uint16_t *__restrict d = fb + (size_t)y * fb_w + x0;
        int n = x1 - x0 + 1;
        const uint8_t *row  = px + (size_t)sy * stride;
        const uint8_t *arow = ap ? ap + (size_t)sy * astride : nullptr;
        if (copy) {
            while (n > 0) { // Big-endian source == framebuffer format: straight copies
                int run = w - sx;
                if (run > n) run = n;
                memcpy(d, row + 2 * sx, (size_t)run * 2);
                d += run; n -= run; sx = 0;
            }
            continue;
        }
        for (; n > 0; n--, d++) {
            uint8_t a;
            uint16_t c = FETCH(row, arow, bits, pal, sx, &a);
            if constexpr (Plain) put_plain(d, c, a);
            else                 put(d, c, a, sh);
            if (++sx == w) sx = 0;
        }
    }
}

// Shading decided once per call, not per pixel
template <Kind K>
void draw_plain_k(uint16_t *fb, int fb_w, const Img &m, int ox, int oy, bool tile, const oe_gfx_rect_t &r,
                  const Shade &sh) {
    if (sh.plain()) draw_plain_kp<K, true>(fb, fb_w, m, ox, oy, tile, r, sh);
    else            draw_plain_kp<K, false>(fb, fb_w, m, ox, oy, tile, r, sh);
}

// Clip integer span [k_lo, k_hi] to where f(k) = f0 + k * df stays within [lo, hi] (once per row)
static inline bool clip_span_i64(int64_t f0, int64_t df, int64_t lo, int64_t hi, int *k_lo, int *k_hi) {
    if (df == 0) return f0 >= lo && f0 <= hi;
    int64_t a, b;
    if (df > 0) {
        if (f0 > hi) return false;
        a = (f0 < lo) ? (lo - f0 + df - 1) / df : 0;
        b = (hi - f0) / df;
    } else {
        int64_t adf = -df;
        if (f0 < lo) return false;
        a = (f0 > hi) ? (f0 - hi + adf - 1) / adf : 0;
        b = (f0 - lo) / adf;
    }
    if (a > *k_lo) *k_lo = (a > *k_hi) ? (*k_hi + 1) : (int)a;
    if (b < *k_hi) *k_hi = (b < *k_lo) ? (*k_lo - 1) : (int)b;
    return *k_lo <= *k_hi;
}

// Inverse-mapped transformed blit (16.16 fixed point; nearest or bilinear)
template <Kind K>
void draw_xform_k(uint16_t *fb, int fb_w, const Img &m, const Place &p, bool aa, const oe_gfx_rect_t &r,
                  const Shade &sh_in) {
    if (m.w <= 0 || m.h <= 0 || m.w > 16384 || m.h > 16384 || p.sx <= 0 || p.sy <= 0) return;
    const Shade sh = sh_in;
    const bool Plain = sh.plain(); // Runtime: one copy of this loop per format keeps Flash small
    const int w = m.w, h = m.h, bits = m.bits, wm1 = w - 1, hm1 = h - 1;
    const int ry0 = r.y0, ry1 = r.y1, rx0 = r.x0, rx1 = r.x1;
    const uint32_t stride = m.stride, astride = m.astride;
    const uint8_t *const px = m.px, *const ap = m.ap, *const pal = m.pal;
    float a = (float)p.rot * 0.00174532925f;
    float c = cosf(a), s = sinf(a);
    float isx = 256.0f / (float)p.sx, isy = 256.0f / (float)p.sy;
    // Image coords u, v of screen pixel centre (X + 0.5, Y + 0.5), relative to the pivot.
    // Row setup & span clipping run in int64_t so tiny scales never signed-overflow the 32-bit
    // inner loop (R2-P1-13), while keeping the inner loop 100% 32-bit integer.
    const int64_t du64 = llroundf(c * isx * 65536.0f), dv64 = llroundf(-s * isy * 65536.0f);
    const int32_t du_dx = (int32_t)du64, dv_dx = (int32_t)dv64;
    const float Px = (float)(p.ox + p.px), Py = (float)(p.oy + p.py);
    const int32_t W16 = w << 16, H16 = h << 16;
    const int64_t pu = (int64_t)p.px << 16, pv = (int64_t)p.py << 16;
    const int64_t lo_uv = aa ? -0x10000LL : 0LL;
    const int64_t hi_u  = (int64_t)W16 + (aa ? 0x10000LL : -1LL);
    const int64_t hi_v  = (int64_t)H16 + (aa ? 0x10000LL : -1LL);
    const int row_n = rx1 - rx0;
    for (int y = ry0; y <= ry1; y++) {
        float dx = (float)rx0 + 0.5f - Px, dy = (float)y + 0.5f - Py;
        int64_t u0 = llroundf((c * dx + s * dy) * isx * 65536.0f) + pu;
        int64_t v0 = llroundf((-s * dx + c * dy) * isy * 65536.0f) + pv;
        int k_lo = 0, k_hi = row_n;
        if (!clip_span_i64(u0, du64, lo_uv, hi_u, &k_lo, &k_hi)) continue;
        if (!clip_span_i64(v0, dv64, lo_uv, hi_v, &k_lo, &k_hi)) continue;
        int32_t u = (int32_t)(u0 + (int64_t)k_lo * du64);
        int32_t v = (int32_t)(v0 + (int64_t)k_lo * dv64);
        uint16_t *__restrict d = fb + (size_t)y * fb_w + rx0 + k_lo;
        for (int x = rx0 + k_lo; x <= rx0 + k_hi; x++, d++, u += du_dx, v += dv_dx) {
            if (!aa) {
                if ((uint32_t)u >= (uint32_t)W16 || (uint32_t)v >= (uint32_t)H16) continue;
                int iv = v >> 16;
                uint8_t al;
                uint16_t col = FETCH(px + (size_t)iv * stride, ap ? ap + (size_t)iv * astride : nullptr,
                                            bits, pal, u >> 16, &al);
                if (Plain) put_plain(d, col, al);
                else       put(d, col, al, sh);
                continue;
            }
            // Bilinear around (u - 0.5, v - 0.5)
            int32_t uu = u - 0x8000, vv = v - 0x8000;
            int iu = uu >> 16, iv = vv >> 16;
            if (iu < -1 || iv < -1 || iu > wm1 || iv > hm1) continue;
            uint32_t fu = (uint32_t)(uu >> 8) & 0xFF, fv = (uint32_t)(vv >> 8) & 0xFF;
            uint8_t a0, a1, a2, a3;
            uint16_t c0, c1, c2, c3;
            if (iu >= 0 && iv >= 0 && iu < wm1 && iv < hm1) { // Interior: all four taps inside
                const uint8_t *r0 = px + (size_t)iv * stride, *r1 = r0 + stride;
                const uint8_t *q0 = ap ? ap + (size_t)iv * astride : nullptr, *q1 = q0 ? q0 + astride : nullptr;
                c0 = FETCH(r0, q0, bits, pal, iu, &a0);
                c1 = FETCH(r0, q0, bits, pal, iu + 1, &a1);
                c2 = FETCH(r1, q1, bits, pal, iu, &a2);
                c3 = FETCH(r1, q1, bits, pal, iu + 1, &a3);
            } else { // Edge: outside taps are transparent and borrow the nearest edge colour
                int x0 = clamp_i(iu, 0, wm1), x1 = clamp_i(iu + 1, 0, wm1);
                int y0 = clamp_i(iv, 0, hm1), y1 = clamp_i(iv + 1, 0, hm1);
                const uint8_t *r0 = px + (size_t)y0 * stride, *r1 = px + (size_t)y1 * stride;
                const uint8_t *q0 = ap ? ap + (size_t)y0 * astride : nullptr;
                const uint8_t *q1 = ap ? ap + (size_t)y1 * astride : nullptr;
                c0 = fetch_row_any(m.k, r0, q0, bits, pal, x0, &a0); // Outline pixels only: generic fetch
                c1 = fetch_row_any(m.k, r0, q0, bits, pal, x1, &a1);
                c2 = fetch_row_any(m.k, r1, q1, bits, pal, x0, &a2);
                c3 = fetch_row_any(m.k, r1, q1, bits, pal, x1, &a3);
                bool inx0 = iu >= 0, inx1 = iu + 1 <= wm1, iny0 = iv >= 0, iny1 = iv + 1 <= hm1;
                if (!(inx0 && iny0)) a0 = 0;
                if (!(inx1 && iny0)) a1 = 0;
                if (!(inx0 && iny1)) a2 = 0;
                if (!(inx1 && iny1)) a3 = 0;
            }
            // 5-bit weights; colour lerps on packed lanes (G | R | B spread in one word): 6 multiplies
            const uint32_t f5u = fu >> 3, f5v = fv >> 3;
            uint32_t al;
            if ((a0 & a1 & a2 & a3) == 255) {
                al = 255; // Opaque interior: no alpha maths
            } else {
                uint32_t t0 = (a0 * (32 - f5u) + a1 * f5u) >> 5, t1 = (a2 * (32 - f5u) + a3 * f5u) >> 5;
                al = (t0 * (32 - f5v) + t1 * f5v) >> 5;
                if (al == 0) continue;
            }
            uint16_t col;
            if (c0 == c1 && c0 == c2 && c0 == c3) {
                col = c0; // Flat area: no colour maths
            } else {
                constexpr uint32_t kM = 0x07E0F81Fu;
                uint32_t p0 = (c0 | ((uint32_t)c0 << 16)) & kM, p1 = (c1 | ((uint32_t)c1 << 16)) & kM;
                uint32_t p2 = (c2 | ((uint32_t)c2 << 16)) & kM, p3 = (c3 | ((uint32_t)c3 << 16)) & kM;
                uint32_t top = ((p0 * (32 - f5u) + p1 * f5u) >> 5) & kM;
                uint32_t bot = ((p2 * (32 - f5u) + p3 * f5u) >> 5) & kM;
                uint32_t mix = ((top * (32 - f5v) + bot * f5v) >> 5) & kM;
                col = (uint16_t)(mix | (mix >> 16));
            }
            if (Plain) put_plain(d, col, (int)al);
            else       put(d, col, (int)al, sh);
        }
    }
    (void)h;
}


// One switch per draw call picks the specialised loop: the formats image converters emit by default
// get their own loops; the rest share the K_NONE loop (fetch_row_any)
#define OE_IMG_DISPATCH(FN, ...)                                     \
    switch (m.k) {                                                   \
        case K_565_BE:     FN<K_565_BE>(__VA_ARGS__); break;         \
        case K_565_BE_A8I: FN<K_565_BE_A8I>(__VA_ARGS__); break;     \
        case K_565_LE:     FN<K_565_LE>(__VA_ARGS__); break;         \
        case K_565_LE_A8P: FN<K_565_LE_A8P>(__VA_ARGS__); break;     \
        case K_ARGB8888:   FN<K_ARGB8888>(__VA_ARGS__); break;       \
        case K_NONE:       break;                                    \
        default:           FN<K_NONE>(__VA_ARGS__); break;           \
    }

void draw_plain(uint16_t *fb, int fb_w, const Img &m, int ox, int oy, bool tile, const oe_gfx_rect_t &r,
                const Shade &sh) {
    OE_IMG_DISPATCH(draw_plain_k, fb, fb_w, m, ox, oy, tile, r, sh)
}

void draw_xform(uint16_t *fb, int fb_w, const Img &m, const Place &p, bool aa, const oe_gfx_rect_t &r,
                const Shade &sh) {
    OE_IMG_DISPATCH(draw_xform_k, fb, fb_w, m, p, aa, r, sh)
}

Shade shade_of(const oe_ui_obj_t *o, const Img &m) {
    Shade sh;
    sh.opa = o->data.img_opa;
    sh.ropa = o->data.img_recolor_opa;
    sh.recolor = c565(o->data.img_recolor.r, o->data.img_recolor.g, o->data.img_recolor.b);
    sh.alpha_only = m.k == K_A;
    sh.premul = m.premul;
    return sh;
}

void invalidate_img(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) { oe_ui_invalidate(ctx, o); }

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
bool oe_ui_img_dsc_valid(const oe_ui_img_dsc_t *d) {
    Img m;
    return decode(d, &m);
}

void oe_ui_img_blit_buf(uint16_t *dst_be, int dst_w, int dst_h, int x, int y, const oe_ui_img_dsc_t *d) {
    Img m;
    if (!dst_be || dst_w <= 0 || dst_h <= 0 || !decode(d, &m)) return;
    oe_gfx_rect_t r = { (int16_t)(x < 0 ? 0 : x), (int16_t)(y < 0 ? 0 : y),
                        (int16_t)(x + m.w - 1 < dst_w - 1 ? x + m.w - 1 : dst_w - 1),
                        (int16_t)(y + m.h - 1 < dst_h - 1 ? y + m.h - 1 : dst_h - 1) };
    if (r.x0 > r.x1 || r.y0 > r.y1) return;
    Shade sh{ 255, 0, 0, m.k == K_A, m.premul };
    draw_plain(dst_be, dst_w, m, x, y, false, r, sh);
}

int oe_ui_image_ext(const oe_ui_obj_t *o) {
    if (!o || o->type != OE_UI_TYPE_IMAGE || !o->data.img_src) return 0;
    const oe_ui_img_header_t &h = o->data.img_src->header;
    if (!h.w || !h.h) return 0;
    Place p = place(o, h.w, h.h);
    if (p.crop) return 0;
    oe_gfx_rect_t b = xform_bbox(p, h.w, h.h);
    int e = 0;
    e = e > o->abs_x - b.x0 ? e : o->abs_x - b.x0;
    e = e > o->abs_y - b.y0 ? e : o->abs_y - b.y0;
    e = e > b.x1 - (o->abs_x + o->w - 1) ? e : b.x1 - (o->abs_x + o->w - 1);
    e = e > b.y1 - (o->abs_y + o->h - 1) ? e : b.y1 - (o->abs_y + o->h - 1);
    return e > 0 ? e + 1 : 0;
}

int oe_ui_image_px_weight(const oe_ui_obj_t *o) {
    if (!o || o->type != OE_UI_TYPE_IMAGE || !o->data.img_src) return 0;
    const oe_ui_img_header_t &h = o->data.img_src->header;
    if (!h.w || !h.h) return 0;
    Place p = place(o, h.w, h.h);
    if (!p.xform) return 0;
    return o->data.img_antialias ? OE_UI_IMG_COST_BILINEAR : OE_UI_IMG_COST_NEAREST;
}

static void ops_paint(void *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    if (o->type == OE_UI_TYPE_IMAGE) oe_ui_image_paint((oe_gfx_surface_t *)s, o, clip);
    else                             oe_ui_imgbtn_paint((oe_gfx_surface_t *)s, o, clip);
}
static const oe_ui_img_ops_t k_img_ops = { oe_ui_image_ext, oe_ui_image_px_weight, ops_paint };

oe_ui_obj_t *oe_ui_image_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_img_ops = &k_img_ops;
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_IMAGE, parent);
    if (!o) return NULL;
    o->flags |= OE_UI_FLAG_SIZE_CONTENT;
    o->data.img_scale_x   = 256;
    o->data.img_scale_y   = 256;
    o->data.img_pivot_x   = OE_UI_IMG_PIVOT_CENTER;
    o->data.img_pivot_y   = OE_UI_IMG_PIVOT_CENTER;
    o->data.img_align     = OE_UI_IMG_ALIGN_DEFAULT;
    o->data.img_antialias = true;
    o->data.img_opa       = 255;
    o->data.img_recolor   = oe_ui_rgb(0, 0, 0);
    return o;
}

// Each setter invalidates the old extent (incl. transformed overflow), changes, then the new one
#define IMG_SETTER_BEGIN(o) \
    if (!ctx || !(o) || (o)->type != OE_UI_TYPE_IMAGE) return; \
    invalidate_img(ctx, (o))

void oe_ui_image_set_src(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, const oe_ui_img_dsc_t *src) {
    IMG_SETTER_BEGIN(img);
    img->data.img_src = src;
    if ((img->flags & OE_UI_FLAG_SIZE_CONTENT) && src) {
        img->w = (int16_t)src->header.w;
        img->h = (int16_t)src->header.h;
        ctx->layout_dirty = true;
    }
    invalidate_img(ctx, img);
}

void oe_ui_image_set_scale(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, uint16_t scale_x, uint16_t scale_y) {
    IMG_SETTER_BEGIN(img);
    img->data.img_scale_x = scale_x ? scale_x : 1;
    img->data.img_scale_y = scale_y ? scale_y : 1;
    invalidate_img(ctx, img);
}

void oe_ui_image_set_rotation(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, int16_t angle) {
    IMG_SETTER_BEGIN(img);
    img->data.img_rot = (int16_t)(angle % 3600);
    invalidate_img(ctx, img);
}

void oe_ui_image_set_pivot(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, int16_t x, int16_t y) {
    IMG_SETTER_BEGIN(img);
    img->data.img_pivot_x = x;
    img->data.img_pivot_y = y;
    invalidate_img(ctx, img);
}

void oe_ui_image_set_offset(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, int16_t x, int16_t y) {
    IMG_SETTER_BEGIN(img);
    img->data.img_ofs_x = x;
    img->data.img_ofs_y = y;
    invalidate_img(ctx, img);
}

void oe_ui_image_set_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, oe_ui_img_align_t align) {
    IMG_SETTER_BEGIN(img);
    img->data.img_align = (uint8_t)align;
    invalidate_img(ctx, img);
}

void oe_ui_image_set_antialias(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, bool en) {
    IMG_SETTER_BEGIN(img);
    img->data.img_antialias = en;
    invalidate_img(ctx, img);
}

void oe_ui_image_set_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, uint8_t opa) {
    IMG_SETTER_BEGIN(img);
    img->data.img_opa = opa;
    invalidate_img(ctx, img);
}

void oe_ui_image_set_recolor(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, oe_ui_color_t c, uint8_t opa) {
    IMG_SETTER_BEGIN(img);
    img->data.img_recolor     = c;
    img->data.img_recolor_opa = opa;
    invalidate_img(ctx, img);
}

void oe_ui_image_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    Img m;
    if (!s || !s->px || !o || !clip || !decode(o->data.img_src, &m)) return;
    Place p = place(o, m.w, m.h);
    oe_gfx_rect_t lim = *clip, scr = { 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(s->height - 1) };
    if (!intersect(lim, scr, &lim)) return;
    if (p.crop) {
        oe_gfx_rect_t box = { o->abs_x, o->abs_y, (int16_t)(o->abs_x + o->w - 1), (int16_t)(o->abs_y + o->h - 1) };
        if (!intersect(lim, box, &lim)) return;
    }
    Shade sh = shade_of(o, m);
    if (!p.xform) {
        oe_gfx_rect_t r = lim;
        if (p.tile) {
            // Offset scrolls the tiling with wrap-around (LVGL 8 lv_img_set_offset_x/y)
            int ox = p.ox + o->data.img_ofs_x, oy = p.oy + o->data.img_ofs_y;
            draw_plain(s->px, OE_DISP_W, m, ox, oy, true, r, sh);
        } else {
            draw_plain(s->px, OE_DISP_W, m, p.ox, p.oy, false, r, sh);
        }
        return;
    }
    oe_gfx_rect_t r;
    if (!intersect(lim, xform_bbox(p, m.w, m.h), &r)) return;
    draw_xform(s->px, OE_DISP_W, m, p, o->data.img_antialias, r, sh);
}

// ---------------------------------------------------------------------------
// Image button
// ---------------------------------------------------------------------------
static int imgbtn_state_of(const oe_ui_obj_t *o) {
    bool chk = (o->state & OE_UI_STATE_CHECKED) != 0;
    int st = (o->state & OE_UI_STATE_DISABLED) ? OE_UI_IMGBTN_DISABLED
           : (o->state & OE_UI_STATE_PRESSED)  ? OE_UI_IMGBTN_PRESSED : OE_UI_IMGBTN_RELEASED;
    return chk ? st + OE_UI_IMGBTN_CHECKED_RELEASED : st;
}

static bool imgbtn_has(const oe_ui_obj_t *o, int st) {
    return o->data.ib_src[st][0] || o->data.ib_src[st][1] || o->data.ib_src[st][2];
}

// LVGL fallback: a missing checked state uses CHECKED_RELEASED, anything else RELEASED
static int imgbtn_resolve(const oe_ui_obj_t *o, int st) {
    if (imgbtn_has(o, st)) return st;
    if (st >= OE_UI_IMGBTN_CHECKED_RELEASED && imgbtn_has(o, OE_UI_IMGBTN_CHECKED_RELEASED))
        return OE_UI_IMGBTN_CHECKED_RELEASED;
    return OE_UI_IMGBTN_RELEASED;
}

static void imgbtn_fit(oe_ui_ctx_t *ctx, oe_ui_obj_t *b) {
    if (!(b->flags & OE_UI_FLAG_SIZE_CONTENT)) return;
    const oe_ui_img_dsc_t *const *src = b->data.ib_src[OE_UI_IMGBTN_RELEASED];
    int w = 0, h = 0;
    for (int i = 0; i < 3; i++) {
        if (!src[i]) continue;
        w += src[i]->header.w;
        if (src[i]->header.h > h) h = src[i]->header.h;
    }
    if (w > 0 && h > 0 && (w != b->w || h != b->h)) {
        b->w = (int16_t)w;
        b->h = (int16_t)h;
        ctx->layout_dirty = true;
    }
}

oe_ui_obj_t *oe_ui_imgbtn_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_img_ops = &k_img_ops;
    oe_ui_obj_t *b = oe_ui_obj_alloc(ctx, OE_UI_TYPE_IMGBTN, parent);
    if (!b) return NULL;
    b->flags |= OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_SIZE_CONTENT;
    return b;
}

void oe_ui_imgbtn_set_src(oe_ui_ctx_t *ctx, oe_ui_obj_t *b, oe_ui_imgbtn_state_t st,
                          const oe_ui_img_dsc_t *left, const oe_ui_img_dsc_t *mid,
                          const oe_ui_img_dsc_t *right) {
    if (!ctx || !b || b->type != OE_UI_TYPE_IMGBTN || (unsigned)st >= OE_UI_IMGBTN_NUM) return;
    oe_ui_invalidate(ctx, b);
    b->data.ib_src[st][0] = left;
    b->data.ib_src[st][1] = mid;
    b->data.ib_src[st][2] = right;
    imgbtn_fit(ctx, b);
    oe_ui_invalidate(ctx, b);
}

void oe_ui_imgbtn_set_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *b, oe_ui_imgbtn_state_t st) {
    if (!ctx || !b || b->type != OE_UI_TYPE_IMGBTN) return;
    uint16_t before = b->state;
    b->state &= (uint16_t)~(OE_UI_STATE_PRESSED | OE_UI_STATE_CHECKED | OE_UI_STATE_DISABLED);
    if (st >= OE_UI_IMGBTN_CHECKED_RELEASED) b->state |= OE_UI_STATE_CHECKED;
    int base = st >= OE_UI_IMGBTN_CHECKED_RELEASED ? st - OE_UI_IMGBTN_CHECKED_RELEASED : st;
    if (base == OE_UI_IMGBTN_PRESSED)  b->state |= OE_UI_STATE_PRESSED;
    if (base == OE_UI_IMGBTN_DISABLED) b->state |= OE_UI_STATE_DISABLED;
    if (b->state != before) {
        oe_ui_notify_state(ctx, b);
        oe_ui_invalidate(ctx, b);
    }
}

void oe_ui_imgbtn_paint(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    if (!s || !s->px || !o || !clip) return;
    const oe_ui_img_dsc_t *const *src = o->data.ib_src[imgbtn_resolve(o, imgbtn_state_of(o))];
    oe_gfx_rect_t box = { o->abs_x, o->abs_y, (int16_t)(o->abs_x + o->w - 1), (int16_t)(o->abs_y + o->h - 1) };
    oe_gfx_rect_t scr = { 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(s->height - 1) }, lim;
    if (!intersect(*clip, box, &lim) || !intersect(lim, scr, &lim)) return;
    Img l, mid, r;
    bool hl = decode(src[0], &l), hm = decode(src[1], &mid), hr = decode(src[2], &r);
    Shade sh{ 255, 0, 0, false, false };
    int x_mid0 = o->abs_x + (hl ? l.w : 0);
    int x_mid1 = o->abs_x + o->w - 1 - (hr ? r.w : 0);
    if (hl) {
        oe_gfx_rect_t part = { o->abs_x, lim.y0, (int16_t)(x_mid0 - 1), lim.y1 }, q;
        sh.alpha_only = l.k == K_A; sh.premul = l.premul;
        if (intersect(lim, part, &q)) draw_plain(s->px, OE_DISP_W, l, o->abs_x, o->abs_y, false, q, sh);
    }
    if (hm && x_mid1 >= x_mid0) { // Mid tiles horizontally, LVGL-style
        oe_gfx_rect_t part = { (int16_t)x_mid0, lim.y0, (int16_t)x_mid1, (int16_t)(o->abs_y + mid.h - 1) }, q;
        sh.alpha_only = mid.k == K_A; sh.premul = mid.premul;
        if (intersect(lim, part, &q)) draw_plain(s->px, OE_DISP_W, mid, x_mid0, o->abs_y, true, q, sh);
    }
    if (hr) {
        oe_gfx_rect_t part = { (int16_t)(x_mid1 + 1), lim.y0, box.x1, lim.y1 }, q;
        sh.alpha_only = r.k == K_A; sh.premul = r.premul;
        if (intersect(lim, part, &q)) draw_plain(s->px, OE_DISP_W, r, x_mid1 + 1, o->abs_y, false, q, sh);
    }
}

// oe_ui_props.h: image properties live here so they link only with the image widget
void oe_ui_prop_image_recolor(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_color_t c) {
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE) oe_ui_image_set_recolor(ctx, o, c, o->data.img_recolor_opa);
}
void oe_ui_prop_image_recolor_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t opa) {
    if (ctx && o && o->type == OE_UI_TYPE_IMAGE) oe_ui_image_set_recolor(ctx, o, o->data.img_recolor, opa);
}
void oe_ui_prop_image_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t opa) {
    if (ctx && o) oe_ui_image_set_opa(ctx, o, opa);
}
