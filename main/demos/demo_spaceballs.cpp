// Demo 16: Spaceballs "State of the Art" (1992) — Rotoscoped Polygon Vector Engine + 4-Ch Amiga ProTracker .MOD
// Authentic 1992 Amiga demoscene architecture at FULL NATIVE 466x466 (1:1) resolution:
//   - 350 rotoscoped 2D dancer polygon frames (44 KB Flash, resolution-independent) extracted via tools/rotoscope_pack.py
//   - 5-layer Amiga bitplane trail stack rasterized directly into oe_co5300's 32 KB Internal SRAM DMA bands
//     using a fast even-odd scanline polygon filler (handles interior holes automatically, ~11 ms @ 60 FPS!)
//   - Real 4-channel Amiga ProTracker ("M.K.") .MOD player (oe_mod.cpp) driving ES8311 at 16 kHz

#include "demo_registry.h"
#include "oe_co5300.h"
#include "oe_es8311.h"
#include "oe_mod.h"
#include "sota_roto_data.h"
#include "sota_mod_data.h"

#include <atomic>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *SOTA_TAG = "sota_mod";

// ============================================================================
// Authentic Palettes (Matched Directly to Spaceballs "State of the Art" 1992)
// ============================================================================
typedef struct {
    const char *name;
    bool        is_blocky_grad;
    bool        dark_chrome;
    uint16_t    bg_be;
    uint8_t     bg_grad[3][3];
    uint16_t    trails_be[5]; // Oldest echo (0) -> newest live silhouette (4)
} sota_palette_t;

static sota_palette_t s_pals[4];
static EXT_RAM_BSS_ATTR uint16_t s_acid_blocks[15][15];
static uint32_t       s_acid_seed_cached = 0xFFFFFFFFu;
static EXT_RAM_BSS_ATTR uint8_t  s_div32[OE_DISP_W];

static void init_palettes(void) {
    // 0: HEATWAVE — pure white bg, tangerine -> burnt orange -> rust -> dark espresso silhouette
    s_pals[0].name           = "HEATWAVE";
    s_pals[0].is_blocky_grad = false;
    s_pals[0].dark_chrome    = false;
    s_pals[0].bg_be          = oe_rgb565_be(255, 255, 255);
    s_pals[0].trails_be[0]   = oe_rgb565_be(246, 152, 56);
    s_pals[0].trails_be[1]   = oe_rgb565_be(216, 92, 24);
    s_pals[0].trails_be[2]   = oe_rgb565_be(142, 36, 12);
    s_pals[0].trails_be[3]   = oe_rgb565_be(72, 12, 6);
    s_pals[0].trails_be[4]   = oe_rgb565_be(36, 4, 2);

    // 1: CYBER ICE — pure OLED black bg, cobalt -> azure -> sky cyan -> glowing ice-white silhouette
    s_pals[1].name           = "CYBER ICE";
    s_pals[1].is_blocky_grad = false;
    s_pals[1].dark_chrome    = true;
    s_pals[1].bg_be          = oe_rgb565_be(0, 0, 0);
    s_pals[1].trails_be[0]   = oe_rgb565_be(22, 68, 196);
    s_pals[1].trails_be[1]   = oe_rgb565_be(56, 140, 244);
    s_pals[1].trails_be[2]   = oe_rgb565_be(124, 212, 255);
    s_pals[1].trails_be[3]   = oe_rgb565_be(182, 240, 255);
    s_pals[1].trails_be[4]   = oe_rgb565_be(216, 252, 255);

    // 2: MONO ASH — authentic light slate bg, charcoal echoes -> pure black silhouette
    s_pals[2].name           = "MONO ASH";
    s_pals[2].is_blocky_grad = false;
    s_pals[2].dark_chrome    = false;
    s_pals[2].bg_be          = oe_rgb565_be(152, 156, 152);
    s_pals[2].trails_be[0]   = oe_rgb565_be(118, 122, 118);
    s_pals[2].trails_be[1]   = oe_rgb565_be(86, 90, 86);
    s_pals[2].trails_be[2]   = oe_rgb565_be(54, 56, 54);
    s_pals[2].trails_be[3]   = oe_rgb565_be(26, 28, 26);
    s_pals[2].trails_be[4]   = oe_rgb565_be(0, 0, 0);

    // 3: ACID LIME BLOCKY — macroblock neon green -> cream -> electric yellow gradient + black silhouette
    s_pals[3].name           = "ACID LIME";
    s_pals[3].is_blocky_grad = true;
    s_pals[3].dark_chrome    = false;
    s_pals[3].bg_be          = oe_rgb565_be(220, 255, 190);
    s_pals[3].bg_grad[0][0]  = 56;  s_pals[3].bg_grad[0][1] = 248; s_pals[3].bg_grad[0][2] = 92;
    s_pals[3].bg_grad[1][0]  = 236; s_pals[3].bg_grad[1][1] = 252; s_pals[3].bg_grad[1][2] = 228;
    s_pals[3].bg_grad[2][0]  = 252; s_pals[3].bg_grad[2][1] = 250; s_pals[3].bg_grad[2][2] = 56;
    s_pals[3].trails_be[0]   = oe_rgb565_be(232, 232, 48);
    s_pals[3].trails_be[1]   = oe_rgb565_be(136, 150, 236);
    s_pals[3].trails_be[2]   = oe_rgb565_be(78, 88, 138);
    s_pals[3].trails_be[3]   = oe_rgb565_be(26, 30, 44);
    s_pals[3].trails_be[4]   = oe_rgb565_be(0, 0, 0);
}

static void refresh_acid_blocks(uint32_t seed) {
    if (seed == s_acid_seed_cached) return;
    s_acid_seed_cached = seed;
    const sota_palette_t *pal = &s_pals[3];
    for (int byi = 0; byi < 15; byi++) {
        int py = byi * 32 + 16;
        uint32_t by = (uint32_t)(byi * 32);
        for (int bxi = 0; bxi < 15; bxi++) {
            int px = bxi * 32 + 16;
            uint32_t bx = (uint32_t)(bxi * 32);
            int t256 = (px * 141) / OE_DISP_W + (py * 115) / OE_DISP_H;
            int r, g, b;
            if (t256 < 140) {
                int lt = (t256 * 256) / 140;
                r = pal->bg_grad[0][0] + (((pal->bg_grad[1][0] - pal->bg_grad[0][0]) * lt) >> 8);
                g = pal->bg_grad[0][1] + (((pal->bg_grad[1][1] - pal->bg_grad[0][1]) * lt) >> 8);
                b = pal->bg_grad[0][2] + (((pal->bg_grad[1][2] - pal->bg_grad[0][2]) * lt) >> 8);
            } else {
                int lt = ((t256 - 140) * 256) / 116;
                if (lt > 256) lt = 256;
                r = pal->bg_grad[1][0] + (((pal->bg_grad[2][0] - pal->bg_grad[1][0]) * lt) >> 8);
                g = pal->bg_grad[1][1] + (((pal->bg_grad[2][1] - pal->bg_grad[1][1]) * lt) >> 8);
                b = pal->bg_grad[1][2] + (((pal->bg_grad[2][2] - pal->bg_grad[1][2]) * lt) >> 8);
            }
            uint32_t h = bx * 374761393u + by * 668265263u + seed * 1442695041u;
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= (h >> 16);
            int delta = (h & 1u) ? 16 : -12;
            r += delta; g += delta; b += delta;
            if (r < 0) r = 0; else if (r > 255) r = 255;
            if (g < 0) g = 0; else if (g > 255) g = 255;
            if (b < 0) b = 0; else if (b > 255) b = 255;
            s_acid_blocks[byi][bxi] = oe_rgb565_be((uint8_t)r, (uint8_t)g, (uint8_t)b);
        }
    }
}

// ============================================================================
// 4-Channel Amiga ProTracker .MOD Audio Engine (16 kHz ES8311)
// ============================================================================
static constexpr uint32_t AUD_SR = 16000;

static EXT_RAM_BSS_ATTR oe_mod_player_t s_mod;
static std::atomic<bool>     s_audio_on{false};
static std::atomic<int>      s_mod_load_req{-1}; // >= 0: track index to load on audio worker
static int                   s_track_idx = 0;    // 0..SOTA_MOD_TRACK_COUNT-1

static size_t spaceballs_audio_cb(int16_t *out_mono, size_t max_samples, void *user) {
    (void)user;
    int req = s_mod_load_req.exchange(-1, std::memory_order_acq_rel);
    if (req >= 0 && req < SOTA_MOD_TRACK_COUNT) {
        oe_mod_load(&s_mod, k_sota_mod_tracks[req].data, k_sota_mod_tracks[req].size, AUD_SR);
    }
    if (!s_audio_on.load(std::memory_order_acquire) || !s_mod.loaded) {
        memset(out_mono, 0, max_samples * sizeof(int16_t));
        return max_samples;
    }
    oe_mod_render_i16(&s_mod, out_mono, max_samples);
    return max_samples;
}

static void start_music(int track_idx) {
    s_mod_load_req.store(track_idx, std::memory_order_release);
    if (s_audio_on.load(std::memory_order_acquire)) {
        ESP_LOGI(SOTA_TAG, "Switched MOD track -> %d/%d (%s)",
                 track_idx + 1, SOTA_MOD_TRACK_COUNT, k_sota_mod_tracks[track_idx].name);
        return;
    }
    s_audio_on.store(true, std::memory_order_release);
    esp_err_t err = oe_es8311_async_stream(spaceballs_audio_cb, NULL, 76);
    if (err != ESP_OK) {
        s_audio_on.store(false, std::memory_order_release);
        ESP_LOGE(SOTA_TAG, "oe_es8311_async_stream FAILED: %s (free_iram=%u)",
                 esp_err_to_name(err),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    } else {
        ESP_LOGI(SOTA_TAG, "Started MOD track %d/%d (%s) free_iram=%u",
                 track_idx + 1, SOTA_MOD_TRACK_COUNT, k_sota_mod_tracks[track_idx].name,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
}

static void stop_music(void) {
    if (s_audio_on.exchange(false, std::memory_order_acq_rel)) oe_es8311_stop();
}

// ============================================================================
// Native 466x466 Scanline Even-Odd Rotoscope Polygon Rasterizer (0 B Internal DRAM!)
// ============================================================================
static constexpr int MAX_LAYER_EDGES = 128;

typedef struct {
    int16_t y_min;
    int16_t y_max;
    int32_t x_q16;
    int32_t dx_dy_q16;
} roto_edge_t;

typedef struct {
    roto_edge_t edges[MAX_LAYER_EDGES];
    int16_t     n_edges;
    int16_t     y_lo, y_hi;
    uint16_t    col_be;
} roto_layer_t;

typedef struct {
    const sota_palette_t *pal;
    const uint16_t       *chrome;
    roto_layer_t         *layers;
    int                   n_layers;
    uint8_t               bg_mode;   // 0=pal default, 1=Amiga copper bars (Chips), 2=cosmic glow (Trance)
    uint8_t               energy;    // 0..255 live MOD RMS energy
    uint16_t              phase;     // animated raster phase
} sota_stream_ctx_t;

// Precomputed 466-row raster copper bar LUT (0 B internal DRAM via PSRAM)
static EXT_RAM_BSS_ATTR uint16_t s_copper_rows[OE_DISP_H];

static void build_copper_rows(uint8_t bg_mode, uint8_t energy, uint16_t phase) {
    const int pulse = (int)energy >> 2; // 0..63
    if (bg_mode == 1) {
        // Track 3 (CHIPS & CHORDS): Classic 1992 Amiga vibrant horizontal copper raster bars!
        for (int y = 0; y < OE_DISP_H; y++) {
            float a1 = (float)(y + phase) * 0.045f;
            float a2 = (float)(y - (phase >> 1)) * 0.022f;
            int bar = (int)((sinf(a1) * 0.5f + 0.5f) * 180.0f);
            int r = 24 + ((bar * (180 + pulse)) >> 8);
            int g = 18 + (int)((sinf(a2 + 2.0f) * 0.5f + 0.5f) * (110 + pulse));
            int b = 76 + ((bar * (150 + pulse)) >> 8);
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            s_copper_rows[y] = oe_rgb565_be((uint8_t)r, (uint8_t)g, (uint8_t)b);
        }
    } else {
        // Track 5 (CYBER TRANCE): Deep cosmic sapphire / indigo pulsing aura
        for (int y = 0; y < OE_DISP_H; y++) {
            int dy = y - 233;
            int glow = 233 - (dy < 0 ? -dy : dy); // 0 at edges -> 233 at equator
            int wave = (int)((sinf((float)(y + phase) * 0.028f) * 0.5f + 0.5f) * (24 + (pulse >> 1)));
            int r = 4 + ((glow * (14 + (pulse >> 2))) >> 8);
            int g = 8 + ((glow * (28 + (pulse >> 1))) >> 8) + (wave >> 1);
            int b = 22 + ((glow * (76 + pulse)) >> 8) + wave;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            s_copper_rows[y] = oe_rgb565_be((uint8_t)r, (uint8_t)g, (uint8_t)b);
        }
    }
}

// Placed in PSRAM (0 B internal DRAM!) — only ~3 KB of active edges touched/frame -> 100% L1 cached!
static EXT_RAM_BSS_ATTR roto_layer_t s_layers[5];

static void unpack_roto_frame(roto_layer_t *dst, int frame_idx, uint16_t col_be) {
    dst->n_edges = 0;
    dst->y_lo    = OE_DISP_H;
    dst->y_hi    = -1;
    dst->col_be  = col_be;

    if (frame_idx < 0 || frame_idx >= SOTA_ROTO_FRAMES) return;
    const sota_roto_frame_t *fr = &k_sota_roto_frames[frame_idx];
    const uint8_t *p = k_sota_roto_blob + fr->offset;

    int ne = 0;
    for (int c = 0; c < fr->n_contours; c++) {
        int nv = *p++;
        const uint8_t *verts = p;
        p += (size_t)nv * 2u;
        if (nv < 3) continue;

        for (int i = 0; i < nv; i++) {
            int j = (i + 1 == nv) ? 0 : (i + 1);
            // Scale [0..233] -> exact native [0..466]
            int x0 = (int)verts[i * 2]     << 1;
            int y0 = (int)verts[i * 2 + 1] << 1;
            int x1 = (int)verts[j * 2]     << 1;
            int y1 = (int)verts[j * 2 + 1] << 1;
            if (y0 == y1) continue; // Horizontal edges skipped in even-odd scanline fill
            if (y0 > y1) {
                int tx = x0; x0 = x1; x1 = tx;
                int ty = y0; y0 = y1; y1 = ty;
            }
            if (ne >= MAX_LAYER_EDGES) break;
            roto_edge_t *e = &dst->edges[ne++];
            e->y_min     = (int16_t)y0;
            e->y_max     = (int16_t)y1;
            e->x_q16     = (int32_t)x0 << 16;
            e->dx_dy_q16 = ((int32_t)(x1 - x0) << 16) / (int32_t)(y1 - y0);
            if (y0 < dst->y_lo) dst->y_lo = (int16_t)y0;
            if (y1 > dst->y_hi) dst->y_hi = (int16_t)y1;
        }
    }
    dst->n_edges = (int16_t)ne;
}

static inline void IRAM_ATTR fill_span_be(uint16_t *__restrict row, int xa, int xb, uint16_t col) {
    uint16_t *p = row + xa;
    int n = xb - xa + 1;
    if (((uintptr_t)p & 2u) && n > 0) {
        *p++ = col;
        n--;
    }
    uint32_t pair = ((uint32_t)col << 16) | col;
    uint32_t *p32 = (uint32_t *)p;
    while (n >= 2) {
        *p32++ = pair;
        n -= 2;
    }
    if (n > 0) {
        *(uint16_t *)p32 = col;
    }
}

static inline void IRAM_ATTR roto_fill_layer_row(uint16_t *__restrict row,
                                                 int x0, int x1, int y,
                                                 const roto_layer_t *L) {
    if (L->n_edges <= 0 || y < L->y_lo || y >= L->y_hi) return;

    int16_t xs[64];
    int nx = 0;
    const roto_edge_t *edges = L->edges;
    const int ne = L->n_edges;

    for (int i = 0; i < ne; i++) {
        const int16_t y0 = edges[i].y_min;
        if (y >= y0 && y < edges[i].y_max) {
            int16_t x = (int16_t)((edges[i].x_q16 + (int32_t)(y - y0) * edges[i].dx_dy_q16) >> 16);
            // Insertion sort on the fly (nx is typically 2..6!)
            int k = nx;
            if (nx < 64) nx++;
            else k = 63;
            while (k > 0 && xs[k - 1] > x) {
                xs[k] = xs[k - 1];
                k--;
            }
            xs[k] = x;
        }
    }

    const uint16_t col = L->col_be;
    for (int i = 0; i + 1 < nx; i += 2) {
        int xa = xs[i];
        int xb = xs[i + 1];
        if (xb < x0 || xa > x1) continue;
        if (xa < x0) xa = x0;
        if (xb > x1) xb = x1;
        if (xa <= xb) {
            fill_span_be(row, xa - x0, xb - x0, col);
        }
    }
}

static void IRAM_ATTR sota_fill_band(uint16_t *__restrict dst, int x0, int y0, int w, int h, void *user) {
    const sota_stream_ctx_t *ctx = (const sota_stream_ctx_t *)user;
    const sota_palette_t *pal = ctx->pal;
    const uint16_t *chrome = ctx->chrome;
    const int x1 = x0 + w - 1;
    const int y_end = y0 + h;

    // Pre-filter active edges ONCE per 32-row band -> inner row loop checks only ~4..14 edges!
    const roto_edge_t *band_edges[5][MAX_LAYER_EDGES];
    int band_ne[5];
    uint16_t band_col[5];
    int active_layers = 0;
    for (int li = 0; li < ctx->n_layers; li++) {
        const roto_layer_t *L = &ctx->layers[li];
        if (L->n_edges <= 0 || L->y_hi <= y0 || L->y_lo >= y_end) continue;
        int cnt = 0;
        const roto_edge_t *edges = L->edges;
        const int ne = L->n_edges;
        for (int i = 0; i < ne; i++) {
            if (edges[i].y_min < y_end && edges[i].y_max > y0) {
                band_edges[active_layers][cnt++] = &edges[i];
            }
        }
        if (cnt > 0) {
            band_ne[active_layers]  = cnt;
            band_col[active_layers] = L->col_be;
            active_layers++;
        }
    }

    for (int r = 0; r < h; r++) {
        const int y = y0 + r;
        uint16_t *__restrict row = dst + (size_t)r * (size_t)w;

        // 1. Background fill (copper raster bars, cosmic trance aura, 32px Acid Lime macroblocks, or solid)
        if (ctx->bg_mode != 0) {
            fill_span_be(row, 0, w - 1, s_copper_rows[y]);
        } else if (pal->is_blocky_grad) {
            const uint16_t *brow = s_acid_blocks[s_div32[y]];
            int x = x0;
            while (x <= x1) {
                int bx = s_div32[x];
                int bx_end = ((bx + 1) << 5) - 1;
                if (bx_end > x1) bx_end = x1;
                fill_span_be(row, x - x0, bx_end - x0, brow[bx]);
                x = bx_end + 1;
            }
        } else {
            fill_span_be(row, 0, w - 1, pal->bg_be);
        }

        // 2. Rasterize active Amiga bitplane trail layers using band-filtered edges
        for (int li = 0; li < active_layers; li++) {
            int16_t xs[64];
            int nx = 0;
            const roto_edge_t *const *be = band_edges[li];
            const int ne = band_ne[li];
            for (int i = 0; i < ne; i++) {
                const roto_edge_t *e = be[i];
                const int16_t ey0 = e->y_min;
                if (y >= ey0 && y < e->y_max) {
                    int16_t x = (int16_t)((e->x_q16 + (int32_t)(y - ey0) * e->dx_dy_q16) >> 16);
                    int k = nx;
                    if (nx < 64) nx++;
                    else k = 63;
                    while (k > 0 && xs[k - 1] > x) {
                        xs[k] = xs[k - 1];
                        k--;
                    }
                    xs[k] = x;
                }
            }
            const uint16_t col = band_col[li];
            for (int i = 0; i + 1 < nx; i += 2) {
                int xa = xs[i];
                int xb = xs[i + 1];
                if (xb < x0 || xa > x1) continue;
                if (xa < x0) xa = x0;
                if (xb > x1) xb = x1;
                if (xa <= xb) {
                    fill_span_be(row, xa - x0, xb - x0, col);
                }
            }
        }

        // 3. Composite black-keyed top/bottom gallery chrome
        if (chrome && (y < 64 || y >= 417)) {
            const uint16_t *cr = chrome + (size_t)y * OE_DISP_W + x0;
            if (pal->dark_chrome) {
                for (int x = 0; x < w; x++) {
                    if (cr[x]) row[x] = cr[x];
                }
            } else {
                // Dark ink chrome on bright white/acid/ash backgrounds
                static constexpr uint16_t INK_BE = 0x1008; // deep charcoal BE
                for (int x = 0; x < w; x++) {
                    if (cr[x]) row[x] = INK_BE;
                }
            }
        }
    }
}

// ============================================================================
// Demo Lifecycle & Playback State
// ============================================================================
static oe_gfx_surface_t *s_chrome       = NULL;
static bool              s_inited       = false;
static bool              s_chrome_dirty = true;
static bool              s_first_frame  = false;
static float             s_time         = 0.0f;
static int               s_pal_override = -1; // -1 = AUTO (authentic timeline), 0..3 = manual lock
static int               s_last_pal     = -1;

static void update_chrome_overlay(const demo_sys_ctx_t *sys, int pal_idx) {
    if (!s_chrome || !s_chrome->px) return;
    memset(&s_chrome->px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
    memset(&s_chrome->px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
    char status[48];
    if (s_audio_on.load(std::memory_order_relaxed)) {
        snprintf(status, sizeof(status), "%d/%d %s",
                 s_track_idx + 1, SOTA_MOD_TRACK_COUNT, k_sota_mod_tracks[s_track_idx].name);
    } else {
        snprintf(status, sizeof(status), "%s | MOD MUTE", s_pals[pal_idx].name);
    }
    demo_draw_chrome(s_chrome, &g_demo_spaceballs, sys->demo_index, sys->demo_count, status);
    s_chrome_dirty = false;
}

static void build_frame_ctx(sota_stream_ctx_t *ctx, int cur_fi, const uint16_t *chrome) {
    if (cur_fi < 0) cur_fi = 0;
    cur_fi %= SOTA_ROTO_FRAMES;

    const bool audio_live = s_audio_on.load(std::memory_order_relaxed) && s_mod.loaded;
    const uint8_t  energy = audio_live ? s_mod.energy : 96u;
    const uint32_t mrow   = audio_live ? s_mod.total_rows : (uint32_t)(cur_fi >> 1);
    const int      src_pal = k_sota_roto_frames[cur_fi].pal;

    // Signature per-MOD-track visual identity (when palette is AUTO)
    int pal_idx = src_pal;
    uint8_t bg_mode = 0;
    if (s_pal_override >= 0) {
        pal_idx = s_pal_override;
    } else if (audio_live) {
        switch (s_track_idx) {
            case 0: // 1: STATE OF THE ART — authentic 1992 timeline
                pal_idx = src_pal;
                bg_mode = 0;
                break;
            case 1: // 2: ACID PROPHECY — reactive Acid Lime macroblock strobe + Cyber Ice drops
                pal_idx = ((mrow & 31u) >= 24u) ? 1 : 3;
                bg_mode = 0;
                break;
            case 2: // 3: CHIPS & CHORDS — Amiga horizontal copper raster bars + dark ink echoes
                pal_idx = 2;
                bg_mode = 1;
                break;
            case 3: // 4: BREAKBEAT 92 — rapid beat-locked strobe cuts every 8 MOD rows!
                pal_idx = (int)((mrow >> 3) & 3u);
                bg_mode = 0;
                break;
            case 4: // 5: CYBER TRANCE — cosmic sapphire pulsing aura + luminous Cyber Ice dancer
                pal_idx = 1;
                bg_mode = 2;
                break;
            default:
                break;
        }
    }

    if (pal_idx != s_last_pal) {
        s_last_pal = pal_idx;
        s_chrome_dirty = true;
    }

    uint16_t phase = (uint16_t)(s_time * 95.0f);
    if (bg_mode != 0) {
        build_copper_rows(bg_mode, energy, phase);
    } else if (s_pals[pal_idx].is_blocky_grad) {
        // Acid Lime macroblock grid pulses on every MOD beat!
        refresh_acid_blocks(audio_live ? (mrow >> 1) : (uint32_t)(cur_fi >> 2));
    }

    // Audio-reactive 5-layer Amiga bitplane trail spread:
    // High MOD beat energy widens echo lag (1..3 frames/step) so silhouettes bloom on kicks!
    const int step = (energy > 175) ? 3 : ((energy > 95) ? 2 : 1);
    const int lags[5] = { step * 4, step * 3, step * 2, step, 0 };
    int nl = 0;
    for (int t = 0; t < 5; t++) {
        int fi = cur_fi - lags[t];
        if (fi < 0) continue;
        // Stop trails cleanly across authentic jump-cut boundaries
        bool crossed_cut = false;
        for (int j = fi + 1; j <= cur_fi; j++) {
            if (k_sota_roto_frames[j].cut || k_sota_roto_frames[j].pal != src_pal) {
                crossed_cut = true;
                break;
            }
        }
        if (crossed_cut) continue;
        unpack_roto_frame(&s_layers[nl], fi, s_pals[pal_idx].trails_be[t]);
        if (s_layers[nl].n_edges > 0) nl++;
    }

    ctx->pal      = &s_pals[pal_idx];
    ctx->chrome   = chrome;
    ctx->layers   = s_layers;
    ctx->n_layers = nl;
    ctx->bg_mode  = bg_mode;
    ctx->energy   = energy;
    ctx->phase    = phase;
}

static void render_to_surface(oe_gfx_surface_t *s, const sota_stream_ctx_t *ctx) {
    for (int y = 0; y < OE_DISP_H; y += 32) {
        int h = (y + 32 > OE_DISP_H) ? (OE_DISP_H - y) : 32;
        sota_fill_band(s->px + (size_t)y * OE_DISP_W, 0, y, OE_DISP_W, h, (void *)ctx);
    }
}

static void sota_init(void) {
    if (s_inited) return;
    s_inited = true;
    init_palettes();
    for (int i = 0; i < OE_DISP_W; i++) {
        int d = i >> 5;
        s_div32[i] = (uint8_t)((d > 14) ? 14 : d);
    }
    oe_mod_load(&s_mod, k_sota_mod_tracks[0].data, k_sota_mod_tracks[0].size, AUD_SR);
    s_chrome = demo_shared_chrome();
}

static void sota_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    sota_init();
    s_time         = 0.0f;
    s_pal_override = -1;
    s_last_pal     = -1;
    s_chrome_dirty = true;

    if (!sys->bench_mode) {
        start_music(s_track_idx);
    }

    sota_stream_ctx_t ctx;
    build_frame_ctx(&ctx, 18, NULL); // Start on an iconic active dancer pose
    update_chrome_overlay(sys, s_last_pal >= 0 ? s_last_pal : 0);
    ctx.chrome = s_chrome ? s_chrome->px : NULL;
    render_to_surface(s, &ctx);
    oe_gfx_mark_full(s);
    s_first_frame = true;
}

static void sota_on_exit(void) {
    stop_music();
}

static void sota_on_boot(void) {
    // Cycle Track 1 -> 2 -> 3 -> 4 -> 5 -> MUTE -> Track 1
    if (!s_audio_on.load(std::memory_order_acquire)) {
        s_track_idx = 0;
        start_music(s_track_idx);
    } else if (s_track_idx + 1 < SOTA_MOD_TRACK_COUNT) {
        s_track_idx++;
        start_music(s_track_idx);
    } else {
        stop_music();
    }
    s_chrome_dirty = true;
}

static bool sota_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                      bool touch_for_demo, const demo_sys_ctx_t *sys) {
    (void)s;
    if (s_first_frame) { s_first_frame = false; return false; }

    if (touch_for_demo && tp && tp->just_released &&
        abs(tp->x - tp->start_x) < 16 && abs(tp->y - tp->start_y) < 16) {
        if (tp->y < 233) {
            // Cycle AUTO (-1) -> HEATWAVE (0) -> CYBER ICE (1) -> MONO ASH (2) -> ACID LIME (3)
            s_pal_override = (s_pal_override >= 3) ? -1 : (s_pal_override + 1);
            s_chrome_dirty = true;
        } else {
            sota_on_boot();
        }
    }

    // Scale rotoscope dance tempo directly with the active MOD track's BPM (134 BPM = 1.0x)
    float bpm_scale = (s_audio_on.load(std::memory_order_relaxed) && s_mod.loaded && s_mod.bpm > 60)
                    ? ((float)s_mod.bpm / 134.0f) : 1.0f;
    s_time += sys->dt_s * bpm_scale;
    int cur_fi = (int)(s_time * (float)SOTA_ROTO_FPS) % SOTA_ROTO_FRAMES;

    sota_stream_ctx_t ctx;
    build_frame_ctx(&ctx, cur_fi, s_chrome ? s_chrome->px : NULL);
    if (s_chrome_dirty) {
        update_chrome_overlay(sys, s_last_pal >= 0 ? s_last_pal : 0);
        ctx.chrome = s_chrome ? s_chrome->px : NULL;
    }

    oe_co5300_push_circle_stream(sota_fill_band, &ctx);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_spaceballs = {
    .id              = "spaceballs-sota",
    .title           = "STATE OF THE ART",
    .family          = "Amiga Rotoscope + MOD",
    .hint            = "TAP TOP PAL | TAP BOT MOD",
    .init            = sota_init,
    .on_enter        = sota_on_enter,
    .on_exit         = sota_on_exit,
    .on_boot_btn     = sota_on_boot,
    .step_and_render = sota_step,
    .needs_imu       = false,
};
