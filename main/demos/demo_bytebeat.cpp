// Demo 8: Bytebeat Formula Lab + Phosphor Oscilloscope & Live ES8311 Synth
// Optimized for < 6.5 ms total frame time on ESP32-S3:
// - Static pills & chrome drawn ONCE on on_enter() (or when formula/speaker toggles)
// - Clears & pushes ONLY the 340x208 phosphor scope viewport (x=62..401, y=96..303 -> 3.9 ms QSPI!)

#include "demo_registry.h"
#include "oe_es8311.h"

#include <atomic>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static constexpr int SCOPE_SAMPLES = 256;
static constexpr int SC_X0 = 62;
static constexpr int SC_Y0 = 96;
static constexpr int SC_W  = 342;
static constexpr int SC_H  = 208;
static constexpr int SC_CY = SC_Y0 + SC_H / 2; // 200

static std::atomic<bool>     s_audio_on{false};
static std::atomic<bool>     s_task_running{false};
static std::atomic<int>      s_formula{0};
static std::atomic<uint32_t> s_rate_q8{256};
static std::atomic<uint8_t>  s_mod_shift{0};

static uint32_t s_vis_t_q8 = 0;
static uint8_t  s_scope_ring[SCOPE_SAMPLES];
// Code Review P1-9: written by the Core 0 audio task, read by the Core 1 render loop.
// Writers publish with release; the renderer snapshots once per frame with acquire.
static std::atomic<int> s_scope_wr{0};
static bool     s_ui_dirty = true;

static const char *k_formula_names[4] = { "SIERPINSKI", "VISY CLASSIC", "CYBER ARP", "NEBULA DRONE" };
static const char *k_formula_code[4]  = {
    "t & (t >> 8)",
    "t * ((t>>5|t>>8) & 63 & t>>4)",
    "(t*(t>>8|t>>9)&46&t>>8)^(t&t>>13)",
    "((t>>7|t|t>>6)*10)+4*(t&t>>13)",
};

static inline uint8_t eval_bytebeat(uint32_t t, int f, uint8_t mod) {
    uint32_t m = t + ((uint32_t)mod << 5);
    switch (f & 3) {
        case 0: return (uint8_t)((m & (m >> 8)) ^ ((m >> 4) & (mod * 17u)));
        case 1: return (uint8_t)(m * (((m >> (5 + (mod & 1))) | (m >> 8)) & 63u & (m >> 4)));
        case 2: return (uint8_t)(((m * ((m >> 8) | (m >> (9 - (mod & 1)))) & 46u & (m >> 8)) ^
                                  ((m & (m >> 13)) | (m >> 6))));
        default: return (uint8_t)((((m >> 7) | m | (m >> 6)) * (10u + mod)) +
                                  4u * ((m & (m >> 13)) | (m >> 6)));
    }
}

static uint32_t s_aud_t_q8 = 0;

static size_t bytebeat_audio_cb(int16_t *out_mono, size_t max_samples, void *ctx) {
    (void)ctx;
    if (!s_audio_on.load(std::memory_order_acquire)) return 0;
    int f       = s_formula.load(std::memory_order_relaxed);
    uint32_t rq = s_rate_q8.load(std::memory_order_relaxed);
    uint8_t mod = s_mod_shift.load(std::memory_order_relaxed);
    uint32_t step_q8 = rq >> 1;
    if (step_q8 < 32) step_q8 = 32;

    int wr = s_scope_wr.load(std::memory_order_relaxed);
    for (size_t i = 0; i < max_samples; i++) {
        uint32_t t = s_aud_t_q8 >> 8;
        s_aud_t_q8 += step_q8;
        uint8_t b = eval_bytebeat(t, f, mod);
        s_scope_ring[wr] = b;
        wr = (wr + 1) & (SCOPE_SAMPLES - 1);
        out_mono[i] = (int16_t)(((int)b - 128) * 140);
    }
    s_scope_wr.store(wr, std::memory_order_release);
    return max_samples;
}

static void bytebeat_audio_task(void *arg) {
    (void)arg;
    oe_es8311_stream_run(bytebeat_audio_cb, NULL, 70);
    s_task_running.store(false, std::memory_order_release);
    vTaskDelete(NULL);
}

static void toggle_audio(void) {
    bool cur = s_audio_on.load(std::memory_order_acquire);
    if (cur) {
        s_audio_on.store(false, std::memory_order_release);
    } else if (!s_task_running.load(std::memory_order_acquire)) {
        s_audio_on.store(true, std::memory_order_release);
        s_task_running.store(true, std::memory_order_release);
        if (xTaskCreatePinnedToCore(bytebeat_audio_task, "oe_bytebeat", 4096, NULL, 4, NULL, 0) != pdPASS) {
            s_audio_on.store(false, std::memory_order_release);
            s_task_running.store(false, std::memory_order_release);
        }
    }
    s_ui_dirty = true;
}

static void draw_bytebeat_pills(oe_gfx_surface_t *s) {
    int f       = s_formula.load(std::memory_order_relaxed);
    uint32_t rq = s_rate_q8.load(std::memory_order_relaxed);
    uint8_t mod = s_mod_shift.load(std::memory_order_relaxed);
    bool aud_on = s_audio_on.load(std::memory_order_acquire);

    oe_gfx_fill_rect(s, 70, 310, 326, 24, oe_rgb(0, 0, 0));
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 314, k_formula_code[f], oe_rgb_hex(0x94A3B8));

    oe_gfx_fill_rounded_rect_aa(s, 96, 344, 130, 40, 16, oe_rgb_hex(0x0F172A), oe_rgb_hex(0x38BDF8), true);
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 161, 357, k_formula_names[f], oe_rgb_hex(0x38BDF8));

    oe_rgb_t spk_bg = aud_on ? oe_rgb_hex(0x059669) : oe_rgb_hex(0x1E293B);
    oe_rgb_t spk_fg = aud_on ? oe_rgb(0, 0, 0) : oe_rgb_hex(0xE2E8F0);
    oe_gfx_fill_rounded_rect_aa(s, 240, 344, 130, 40, 16, spk_bg, oe_rgb_hex(0x34D399), true);
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 305, 357, aud_on ? "SPEAKER: ON" : "SPEAKER: OFF", spk_fg);

    oe_gfx_fill_rect(s, 86, 40, 294, 22, oe_rgb(0, 0, 0));
    char badge[36];
    snprintf(badge, sizeof(badge), "RATE %.2fx  MOD %u  |  BOOT=AUDIO", (float)rq / 256.0f, (unsigned)mod);
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 44, badge, oe_rgb_hex(0x64748B));
    s_ui_dirty = false;
}

static void bytebeat_init(void) {
    memset(s_scope_ring, 128, sizeof(s_scope_ring));
}

static void bytebeat_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    s_audio_on.store(false, std::memory_order_release);
    s_rate_q8.store(256, std::memory_order_relaxed);
    s_mod_shift.store(0, std::memory_order_relaxed);

    demo_clear_circle_black(s);
    demo_draw_chrome(s, &g_demo_bytebeat, sys->demo_index, sys->demo_count, NULL);
    draw_bytebeat_pills(s);
    oe_gfx_mark_full(s);
}

static void bytebeat_on_exit(void) {
    s_audio_on.store(false, std::memory_order_release);
}

static void bytebeat_on_boot(void) {
    toggle_audio();
}

static bool bytebeat_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                          bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (touch_for_demo) {
        if (tp->just_released && abs(tp->x - tp->start_x) < 12 && abs(tp->y - tp->start_y) < 12) {
            if (tp->y >= 340 && tp->y <= 398 && tp->x >= 233) {
                toggle_audio();
            } else {
                s_formula.store((s_formula.load() + 1) & 3, std::memory_order_relaxed);
                s_ui_dirty = true;
            }
        } else if (tp->pressed && tp->y < 336) {
            int xc = tp->x < 60 ? 60 : (tp->x > 406 ? 406 : tp->x);
            uint32_t rq = 128u + (uint32_t)((xc - 60) * 384 / 346);
            int yc = tp->y < 80 ? 80 : (tp->y > 330 ? 330 : tp->y);
            uint8_t mod = (uint8_t)((yc - 80) * 4 / 250);
            if (rq != s_rate_q8.load() || mod != s_mod_shift.load()) {
                s_rate_q8.store(rq, std::memory_order_relaxed);
                s_mod_shift.store(mod, std::memory_order_relaxed);
                s_ui_dirty = true;
            }
        }
    }

    if (s_ui_dirty) draw_bytebeat_pills(s);

    int f       = s_formula.load(std::memory_order_relaxed);
    uint32_t rq = s_rate_q8.load(std::memory_order_relaxed);
    uint8_t mod = s_mod_shift.load(std::memory_order_relaxed);
    bool aud_on = s_audio_on.load(std::memory_order_acquire);

    if (!aud_on) {
        int n = (int)(sys->dt_s * 8000.0f);
        if (n < 64) n = 64;
        if (n > 256) n = 256;
        int wr = s_scope_wr.load(std::memory_order_relaxed);
        for (int i = 0; i < n; i++) {
            uint32_t t = s_vis_t_q8 >> 8;
            s_vis_t_q8 += rq;
            s_scope_ring[wr] = eval_bytebeat(t, f, mod);
            wr = (wr + 1) & (SCOPE_SAMPLES - 1);
        }
        s_scope_wr.store(wr, std::memory_order_release);
    }
    const int scope_wr = s_scope_wr.load(std::memory_order_acquire); // One consistent snapshot

    // Clear ONLY the 342x208 phosphor scope box (~0.9 ms PSRAM memset!)
    uint16_t *fb = s->px;
    for (int y = SC_Y0; y < SC_Y0 + SC_H; y++) {
        memset(&fb[y * OE_DISP_W + SC_X0], 0, SC_W * sizeof(uint16_t));
    }

    uint16_t grid_be = oe_rgb565_be(12, 46, 36);
    demo_hline_be(fb, SC_X0, SC_X0 + SC_W - 1, SC_CY, grid_be);
    demo_hline_be(fb, SC_X0 + 16, SC_X0 + SC_W - 17, SC_CY - 60, grid_be);
    demo_hline_be(fb, SC_X0 + 16, SC_X0 + SC_W - 17, SC_CY + 60, grid_be);
    for (int y = SC_Y0 + 6; y < SC_Y0 + SC_H - 6; y += 2) {
        demo_px_be(fb, 233, y, grid_be);
    }

    // Lissajous X-Y phase cloud
    uint16_t liss_be = oe_rgb565_be(16, 118, 92);
    for (int i = 0; i < SCOPE_SAMPLES; i += 2) {
        int idx0 = (scope_wr + i) & (SCOPE_SAMPLES - 1);
        int idx1 = (idx0 - 16) & (SCOPE_SAMPLES - 1);
        int lx = 233 + (((int)s_scope_ring[idx0] - 128) * 92) / 128;
        int ly = SC_CY + (((int)s_scope_ring[idx1] - 128) * 92) / 128;
        demo_px_be(fb, lx, ly, liss_be);
        demo_px_be(fb, lx + 1, ly, liss_be);
    }

    // Dual-layer phosphor trace
    uint16_t glow_be = aud_on ? oe_rgb565_be(52, 211, 153) : oe_rgb565_be(56, 189, 248);
    uint16_t core_be = oe_rgb565_be(224, 255, 244);

    int prev_x = SC_X0 + 2;
    int prev_y = SC_CY - (((int)s_scope_ring[scope_wr] - 128) * 82) / 128;
    for (int i = 1; i < 168; i++) {
        int idx = (scope_wr + i) & (SCOPE_SAMPLES - 1);
        int sx  = SC_X0 + 2 + i * 2;
        int sy  = SC_CY - (((int)s_scope_ring[idx] - 128) * 82) / 128;
        demo_line_be(fb, prev_x, prev_y + 1, sx, sy + 1, glow_be, false);
        demo_line_be(fb, prev_x, prev_y, sx, sy, core_be, false);
        prev_x = sx;
        prev_y = sy;
    }

    oe_gfx_mark_dirty(s, SC_X0, SC_Y0, SC_X0 + SC_W - 1, SC_Y0 + SC_H - 1);
    return true;
}

const oe_demo_t g_demo_bytebeat = {
    .id              = "bytebeat-phosphor-scope",
    .title           = "BYTEBEAT SCOPE",
    .family          = "08 AV + 21/22 Synths",
    .hint            = "DRAG BEND  |  TAP SPEAKER",
    .init            = bytebeat_init,
    .on_enter        = bytebeat_on_enter,
    .on_exit         = bytebeat_on_exit,
    .on_boot_btn     = bytebeat_on_boot,
    .step_and_render = bytebeat_step,
};
