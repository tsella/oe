# `ws-optimi` (`optimi_embedded`) Usage Guide — Goal → Minimal Implementation

> **Copy-paste cookbook** for building bare-metal 60 FPS firmware on the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C** using `ws-optimi` components. Every snippet below is verified directly against the v0.1.0+ public headers — zero LVGL, zero `Arduino_GFX`, zero Waveshare BSP.

---

## Quick Jump (Goal → Recipe)

| # | Your Goal | Components Needed |
| :---: | :--- | :--- |
| [0](#0-wire-ws-optimi-into-your-esp-idf-project) | Wire `ws-optimi` components into a new ESP-IDF project | Any subset of `components/oe_*` |
| [1](#1-boot-hardware--draw-your-first-anti-aliased-frame) | Boot display & draw anti-aliased shapes/text | `oe_i2c_bus`, `oe_co5300`, `oe_gfx` |
| [2](#2-build-a-touch-ui-with-0-frame-idle--irq-wake) | Build a retained-mode touch UI with true 0-frame idle (`<15 µs` wake) | `oe_ui`, `oe_cst9217`, `oe_power` |
| [3](#3-add-multi-language--rtl-hebrew--arabic-keyboard-input) | Add multi-language & RTL (Hebrew / Connected Arabic / Custom) text input | `oe_ui`, `oe_gfx` (`oe_text_bidi.h`) |
| [4](#4-animate-a-zero-copy-60-fps-screen-swipe-transition) | Slide smoothly between two UI screens at 60 FPS (`~10.4 ms`) | `oe_ui`, `oe_co5300` |
| [5](#5-port-an-existing-lvgl-screen-drop-in--opt-in-extensions) | Port an LVGL screen without rewriting widgets (+ Grid/CSS/BMP/SVG) | `oe_lvgl_compat` |
| [6](#6-render-a-60-fps-full-screen-fragment-shader-zero-psram) | Stream a full-screen 466×466 fragment shader (`~11 ms`, 0 PSRAM FB) | `oe_shader`, `oe_co5300` |
| [7](#7-stream-a-custom-viewport-renderer-directly-to-dma-56-ms) | Render custom 3D/particles in Internal SRAM (`~4.5–6.1 ms`, PIE SIMD) | `oe_co5300`, `oe_gfx` (`oe_gfx_simd.h`) |
| [8](#8-drive-ui-or-physics-from-the-6-axis-imu) | Read smoothed tilt & shake from QMI8658 (`<350 µs` burst) | `oe_qmi8658`, `oe_i2c_bus` |
| [9](#9-play-pop-free-speaker-audio-pcm-chime-or-live-synth) | Play one-shot PCM/chime or stream real-time 16 kHz synth audio | `oe_es8311`, `oe_i2c_bus` |
| [10](#10-enable-battery-saver-auto-dim-aod--light-sleep) | Auto-dim, 30 FPS cap, CO5300 8-color AOD, IMU gate & Light Sleep | `oe_power`, `oe_co5300`, `oe_qmi8658` |
| [11](#11-connect-wi-fi-sync-ntp-time--sleep-radio-on-battery) | Connect WPA2/WPA3-transitional Wi-Fi, sync RTC via NTP, sleep on battery | `oe_wifi`, `oe_i2c_bus` |
| [12](#12-read-battery-telemetry--physical-boot--pwr-buttons) | Read LiPo voltage/SoC/USB status and `BOOT`/`PWR` button presses | `oe_i2c_bus` |
| [13](#13-add-a-new-demo-to-the-showcase-carousel) | Plug a new interactive demo into `ws-optimi`'s built-in carousel | `main/demos/` |
| [14](#14-unit-test-your-ui--state-machines-on-host-in--1-second) | Test UI/BiDi/FSM logic on macOS/Linux without flashing hardware | `tests/` |

---

## 0. Wire `ws-optimi` Into Your ESP-IDF Project

**Goal**: Reuse only the `oe_*` components you need in your own ESP-IDF v5.5+ project.

**Minimal Setup**:
1. Copy the desired folders from `components/oe_*` into your project's `components/` directory (or point `EXTRA_COMPONENT_DIRS` at `/path/to/ws-optimi/components` in your root `CMakeLists.txt`).
2. Declare only the components you use in `main/CMakeLists.txt`:

```cmake
idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES oe_i2c_bus oe_co5300 oe_cst9217 oe_gfx oe_ui oe_power esp_timer
)
```

3. Required `sdkconfig.defaults` lines for Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C:

```ini
CONFIG_IDF_TARGET="esp32s3"
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y
CONFIG_COMPILER_OPTIMIZATION_PERF=y
CONFIG_ESPTOOLPY_FLASHMODE_QIO=y
CONFIG_ESPTOOLPY_FLASHFREQ_80M=y
CONFIG_ESPTOOLPY_FLASHSIZE_32MB=y
CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_OCT=y
CONFIG_SPIRAM_SPEED_80M=y
CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y
CONFIG_SPI_MASTER_IN_IRAM=y
CONFIG_SPI_MASTER_ISR_IN_IRAM=y
CONFIG_PM_ENABLE=y
CONFIG_FREERTOS_USE_TICKLESS_IDLE=y
```

> **Init Order Rule**: Always call `oe_i2c_bus_init(&binfo)` **first** — it powers the AXP2101 3.3V peripheral rails and auto-detects `-1.75C` vs `-1.75` GPIOs (`binfo.lcd_rst_gpio`, `binfo.tp_rst_gpio`, `binfo.i2s_mclk_gpio`).

---

## 1. Boot Hardware & Draw Your First Anti-Aliased Frame

**Goal**: Initialize the 466×466 CO5300 AMOLED at 80 MHz QSPI and draw an anti-aliased ring, rounded card, and smooth text.

**`REQUIRES`**: `oe_i2c_bus oe_co5300 oe_gfx`

```cpp
#include "oe_i2c_bus.h"
#include "oe_co5300.h"
#include "oe_gfx.h"

extern "C" void app_main(void) {
    oe_board_info_t binfo = {};
    ESP_ERROR_CHECK(oe_i2c_bus_init(&binfo));
    ESP_ERROR_CHECK(oe_co5300_init(binfo.lcd_rst_gpio, 80));
    oe_co5300_set_brightness(215);

    oe_gfx_surface_t fb = {};
    oe_gfx_surface_alloc(&fb); // 466x466 RGB565-BE in PSRAM

    oe_gfx_clear(&fb, oe_rgb(0, 0, 0)); // Pure 0 mW OLED black (PIE SIMD)
    oe_gfx_draw_ring_aa(&fb, 233.0f, 233.0f, 218.0f, 6.0f, oe_rgb_hex(0x38BDF8));
    oe_gfx_fill_rounded_rect_aa(&fb, 113, 188, 240, 90, 18,
                                oe_rgb_hex(0x0F172A), oe_rgb_hex(0x334155), true);
    oe_gfx_draw_text_centered(&fb, &oe_font_ui_26, 233, 218, "HELLO OPTIMI", oe_rgb(255, 255, 255));

    int rects = 0;
    oe_gfx_flush(&fb, &rects); // Flushes dirty regions via 80 MHz QSPI ping-pong DMA
}
```

---

## 2. Build a Touch UI with 0-Frame Idle & IRQ Wake

**Goal**: Create interactive widgets (button, switch, slider) with flex layout, dirty-rect partial redraws, and **0 SPI bytes / 80 MHz eco clock** while untouched (`<15 µs` wake on touch).

**`REQUIRES`**: `oe_i2c_bus oe_co5300 oe_cst9217 oe_gfx oe_ui oe_power esp_timer`

```cpp
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "oe_i2c_bus.h"
#include "oe_co5300.h"
#include "oe_cst9217.h"
#include "oe_power.h"
#include "oe_ui.h"

static oe_ui_ctx_t *s_ui  = NULL;
static oe_ui_obj_t *s_lbl = NULL;

static void on_btn_click(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_CLICKED) {
        static int count = 0;
        oe_ui_label_set_text_fmt(s_ui, s_lbl, "TAPS: %d", ++count);
    }
}

extern "C" void app_main(void) {
    oe_board_info_t binfo = {};
    ESP_ERROR_CHECK(oe_i2c_bus_init(&binfo));
    ESP_ERROR_CHECK(oe_co5300_init(binfo.lcd_rst_gpio, 80));
    ESP_ERROR_CHECK(oe_cst9217_init(binfo.tp_rst_gpio, NULL));
    oe_cst9217_set_notify_task(xTaskGetCurrentTaskHandle()); // Instant TP_INT ISR wake
    ESP_ERROR_CHECK(oe_power_init());

    oe_gfx_surface_t fb = {};
    oe_gfx_surface_alloc(&fb);
    s_ui = (oe_ui_ctx_t *)heap_caps_calloc(1, sizeof(oe_ui_ctx_t), MALLOC_CAP_SPIRAM);
    oe_ui_ctx_init(s_ui, OE_DISP_W, OE_DISP_H);

    oe_ui_obj_t *scr = oe_ui_screen_create(s_ui);
    oe_ui_set_layout(s_ui, scr, OE_UI_LAYOUT_FLEX_COL, OE_UI_ALIGN_CENTER, OE_UI_ALIGN_CENTER, 14);

    s_lbl = oe_ui_label_create(s_ui, scr, "TAPS: 0");
    oe_ui_set_size(s_ui, s_lbl, 220, 32);
    s_lbl->style.font = &oe_font_ui_26;

    oe_ui_obj_t *btn = oe_ui_button_create(s_ui, scr, "TAP ME", 180, 48);
    oe_ui_set_event_cb(btn, on_btn_click, NULL);

    oe_ui_switch_create(s_ui, scr, true);
    oe_ui_screen_load(s_ui, scr);

    int64_t prev_us = esp_timer_get_time();
    while (true) {
        int64_t now_us = esp_timer_get_time();
        float dt_s = (float)(now_us - prev_us) / 1e6f;
        prev_us = now_us;

        oe_touch_sample_t tp = {};
        oe_cst9217_poll(&tp);

        if (oe_ui_step_and_render(s_ui, &fb, &tp, now_us, dt_s)) {
            oe_gfx_flush(&fb, NULL);
            vTaskDelay(pdMS_TO_TICKS(4));
        } else {
            // True 0-frame idle: drop 240 -> 80 MHz DFS and sleep until TP_INT edge!
            oe_power_set_cpu_boost(false);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
            oe_power_set_cpu_boost(true);
        }
    }
}
```

---

## 3. Add Multi-Language & RTL (Hebrew / Arabic) Keyboard Input

**Goal**: Provide a touch text field with built-in 5-language keyboard (`EN`, `HE` SI-1452 RTL, `AR` cursive RTL, `ES`, `RU`), automatic BiDi/RTL caret placement, or plug in a custom layout (e.g., German QWERTZ).

**`REQUIRES`**: `oe_ui oe_gfx`

```cpp
#include "oe_ui.h"

static void on_text_committed(const oe_ui_event_t *ev) {
    if (ev->code == OE_UI_EV_VALUE_CHANGED) {
        const char *utf8 = oe_ui_text_input_get_text(ev->target);
        // `utf8` contains clean UTF-8 (e.g. Hebrew "שלום" or Arabic "سلام"); ev->value = Unicode char count
        (void)utf8;
    }
}

void attach_multilang_input(oe_ui_ctx_t *ui, oe_ui_obj_t *scr) {
    // 1. Text input automatically opens `kb` on tap; AUTO detects RTL from text or active keyboard
    oe_ui_obj_t *inp = oe_ui_text_input_create(ui, scr, 280, 42, "TYPE HERE...");
    oe_ui_set_pos(ui, inp, 93, 180);
    oe_ui_set_text_dir(ui, inp, OE_TEXT_DIR_AUTO); // Or force OE_TEXT_DIR_RTL / OE_TEXT_DIR_LTR
    oe_ui_set_event_cb(inp, on_text_committed, NULL);

    // 2. Attach multi-language keyboard overlay (Row 3 LANG key cycles enabled languages)
    oe_ui_obj_t *kb = oe_ui_keyboard_create(ui, scr);
    oe_ui_keyboard_set_lang(ui, kb, OE_UI_KB_HE); // Optional: start directly in Hebrew RTL
    oe_ui_keyboard_set_lang_mask(ui, kb,
        (uint8_t)((1u << OE_UI_KB_EN) | (1u << OE_UI_KB_HE) | (1u << OE_UI_KB_AR)));

    // 3. Optional: plug in a custom layout (e.g. German QWERTZ)
    static const oe_ui_kb_layout_t k_de = {
        "DE", "DEUTSCH", false, { 10, 10, 9 },
        {
            { "Q","W","E","R","T","Z","U","I","O","P", NULL },
            { "A","S","D","F","G","H","J","K","L","\xC3\x9C", NULL }, // Ü
            { "123","Y","X","C","V","B","N","M","DEL", NULL, NULL },
        },
        { "\xC3\x84","\xC3\x96","\xC3\x9C","\xC3\x9F","-",".",":","!","?" } // Ä Ö Ü ß
    };
    // oe_ui_keyboard_set_custom_layout(ui, kb, &k_de);
    (void)k_de;
}
```

> **Tip**: `oe_gfx_draw_text_dir()` and `OE_UI_TYPE_LABEL` automatically apply UAX #9 BiDi reordering + Arabic cursive joining (including Lam-Alef ligatures), so you can pass raw UTF-8 like `"שלום 123"` or `"سلام"` directly to `oe_ui_label_set_text()`.

---

## 4. Animate a Zero-Copy 60 FPS Screen Swipe Transition

**Goal**: Slide smoothly from `scr_a` to `scr_b` in `220 ms` at 60 FPS (`~10.4 ms/frame`) without copying pixels between framebuffers.

**`REQUIRES`**: `oe_ui oe_co5300 oe_gfx esp_timer`

```cpp
#include "oe_ui.h"
#include "oe_co5300.h"
#include "esp_timer.h"

void swipe_to_screen(oe_ui_ctx_t *ui, oe_ui_obj_t *next_scr,
                     oe_gfx_surface_t *fb_cur, oe_gfx_surface_t *fb_next) {
    // 1. Pre-render destination screen into offscreen PSRAM surface
    oe_ui_render_screen_full(ui, next_scr, fb_next);

    // 2. Composite directly into CO5300's internal SRAM DMA bands (zero PSRAM-to-PSRAM copy!)
    int64_t t0 = esp_timer_get_time();
    const float dur_us = 220000.0f;
    while (true) {
        float t = (float)(esp_timer_get_time() - t0) / dur_us;
        if (t >= 1.0f) break;
        float inv  = 1.0f - t;
        float ease = 1.0f - inv * inv * inv; // Cubic ease-out
        int scroll_px = (int)(ease * (float)OE_DISP_W);
        oe_co5300_push_circle_swipe(fb_cur->px, fb_next->px, scroll_px, OE_DISP_H, NULL);
    }

    // 3. Swap framebuffer pointers & activate new screen
    oe_gfx_surface_t tmp = *fb_cur;
    *fb_cur  = *fb_next;
    *fb_next = tmp;
    oe_ui_screen_load(ui, next_scr);
    oe_co5300_push_circle_full(fb_cur->px);
    oe_gfx_clear_dirty(fb_cur);
}
```

---

## 5. Port an Existing LVGL Screen (Drop-In + Opt-In Extensions)

**Goal**: Compile standard LVGL v8/v9 screen code on top of `oe_ui` (zero LVGL library linked), optionally using `lv_style_t`, `LV_LAYOUT_GRID`, multi-callbacks, BMP decoding, or SVG paths.

**`REQUIRES`**: `oe_lvgl_compat oe_ui oe_gfx`

```cpp
#include "lvgl.h" // Provided by components/oe_lvgl_compat/include/lvgl.h!

static void on_click(lv_event_t *e) {
    lv_obj_t *lbl = (lv_obj_t *)lv_event_get_user_data(e);
    lv_label_set_text_fmt(lbl, "CLICKED!");
}

void build_lvgl_screen(oe_ui_ctx_t *ui) {
    oe_lvgl_bind_ctx(ui); // Bind your oe_ui_ctx_t once

    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);

    lv_obj_t *btn = lv_btn_create(scr);
    lv_obj_set_size(btn, 200, 52);
    lv_obj_align(btn, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, "PRESS ME");
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, on_click, LV_EVENT_CLICKED, lbl);

    // Optional extensions (toggle in `idf.py menuconfig` -> OE_LVGL_EXT_*):
#if defined(OE_LVGL_EXT_GRID) && OE_LVGL_EXT_GRID
    static const lv_coord_t cols[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
    static const lv_coord_t rows[] = { 48, LV_GRID_TEMPLATE_LAST };
    lv_obj_t *grid = lv_obj_create(scr);
    lv_obj_set_size(grid, 280, 60);
    lv_obj_align(grid, LV_ALIGN_BOTTOM_MID, 0, -60);
    lv_obj_set_grid_dsc_array(grid, cols, rows);
    lv_obj_t *c0 = lv_btn_create(grid);
    lv_obj_set_grid_cell(c0, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_STRETCH, 0, 1);
#endif

    lv_scr_load(scr);
}
```

---

## 6. Render a 60 FPS Full-Screen Fragment Shader (Zero PSRAM)

**Goal**: Stream a 466×466 real-time animated fragment shader directly into CO5300's Internal SRAM ping-pong DMA buffers (`~11.1 ms/frame`, zero PSRAM framebuffer traffic).

**`REQUIRES`**: `oe_shader oe_co5300 oe_gfx`

```cpp
#include "oe_shader.h"
#include "esp_attr.h"

static uint32_t s_pal[256];

// Executed once per scanline (117x/frame at scale=4) directly into L1 SRAM DMA buffer!
static void IRAM_ATTR my_plasma_row(uint32_t *dst_pairs, int gx0, int count, int gy,
                                    const oe_shader_uniforms_t *u) {
    const uint32_t *pal = u->u_pal32;
    const int t = u->u_time_i;
    const int wy = oe_sh_sin(gy * 3 + t);
    for (int i = 0; i < count; i++) {
        int gx = gx0 + i;
        int v = oe_sh_sin(gx * 3 - t) + wy + oe_sh_sin((gx + gy) * 2 + (t >> 1));
        dst_pairs[i] = pal[(uint8_t)(v + 128)];
    }
}

static const oe_shader_t s_my_shader = { "plasma", 4, my_plasma_row };

void shader_setup(void) {
    oe_shader_math_init(); // No-op since the LUTs became compile-time constants (safe to keep)
    oe_shader_build_cosine_palette(s_pal,
        0.5f, 0.5f, 0.5f,  0.5f, 0.5f, 0.5f,
        1.0f, 1.0f, 1.0f,  0.00f, 0.33f, 0.67f);
}

void shader_draw_frame(float elapsed_s) {
    oe_shader_uniforms_t u = {};
    u.u_time   = elapsed_s;
    u.u_time_i = (int16_t)(elapsed_s * 64.0f);
    u.u_pal32  = s_pal;
    oe_shader_render_stream(&s_my_shader, &u, NULL); // Streams straight to CO5300!
}
```

---

## 7. Stream a Custom Viewport Renderer Directly to DMA (~5–6 ms)

**Goal**: Render a custom 320×320 widget, gauge, or 3D viewport directly into L1 Internal SRAM DMA chunks (zero PSRAM clears/writes) accelerated by ESP32-S3 PIE 128-bit SIMD.

**`REQUIRES`**: `oe_co5300 oe_gfx`

```cpp
#include "oe_co5300.h"
#include "oe_gfx_simd.h"
#include "esp_attr.h"

typedef struct { int cx, cy, r2; uint16_t col_be; } my_vp_ctx_t;

// Called per ~28-row horizontal chunk directly on Internal SRAM DMA buffer `dst_be`
static void IRAM_ATTR fill_chunk(uint16_t *dst_be, int x0, int y0, int w, int h, void *vctx) {
    const my_vp_ctx_t *c = (const my_vp_ctx_t *)vctx;
    oe_simd_zero_bytes(dst_be, (size_t)w * (size_t)h * sizeof(uint16_t)); // 128-bit PIE clear!

    for (int row = 0; row < h; row++) {
        int dy = (y0 + row) - c->cy;
        int dy2 = dy * dy;
        if (dy2 >= c->r2) continue;
        uint16_t *out = dst_be + row * w;
        for (int col = 0; col < w; col++) {
            int dx = (x0 + col) - c->cx;
            if (dx * dx + dy2 <= c->r2) out[col] = c->col_be;
        }
    }
}

void render_viewport_fast(void) {
    my_vp_ctx_t ctx = { 233, 233, 90 * 90, oe_rgb565_be(56, 189, 248) };
    // Streams ONLY x=72..391, y=74..393 -> ~5.6 ms total frame time!
    oe_co5300_push_rect_stream(72, 74, 391, 393, fill_chunk, &ctx);
}
```

---

## 8. Drive UI or Physics from the 6-Axis IMU

**Goal**: Read smoothed screen-aligned tilt (`tilt_x`, `tilt_y` in `[-1..+1]`), gyro angular velocity (`rad/s`), and shake magnitude from the QMI8658 (`<350 µs` single 12-byte I²C burst), and standby (`<15 µA`) when unused.

**`REQUIRES`**: `oe_qmi8658 oe_i2c_bus`

```cpp
#include "oe_i2c_bus.h"
#include "oe_qmi8658.h"

void imu_example(void) {
    bool present = false;
    oe_qmi8658_init(&present); // Safe even on boards without QMI8658

    oe_imu_sample_t imu = {};
    if (oe_qmi8658_read(&imu)) {
        // Screen-aligned axes: +tilt_x = tilt right, +tilt_y = tilt down
        float vx = imu.tilt_x * 200.0f;
        float vy = imu.tilt_y * 200.0f;
        bool shaken = (imu.shake > 0.65f);
        (void)vx; (void)vy; (void)shaken;
    }

    // Drop IMU to <15 uA standby when leaving an IMU screen
    oe_qmi8658_set_active(false);
}
```

---

## 9. Play Pop-Free Speaker Audio (PCM, Chime, or Live Synth)

**Goal**: Play sound through the ES8311 DAC + NS4150B amplifier with guaranteed pop-free unmute/PA sequencing and automatic `GPIO 16` (`-1.75C`) vs `GPIO 42` (`-1.75`) MCLK selection.

**`REQUIRES`**: `oe_es8311 oe_i2c_bus`

```cpp
#include <atomic>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "oe_es8311.h"

// A. One-shot built-in Westminster chime (or custom 16 kHz mono int16_t PCM):
void play_ding(void) {
    oe_es8311_init(72); // Idempotent; requires oe_i2c_bus_init() first
    oe_es8311_play_chime(72);
    // Or custom buffer: oe_es8311_play_pcm_mono(my_pcm, sample_count, 70);
}

// B. Real-time continuous 16 kHz synthesizer stream (run in a dedicated FreeRTOS task):
static std::atomic<bool> s_playing{false};
static uint32_t s_phase = 0;

static size_t synth_cb(int16_t *out_mono, size_t max_samples, void *ctx) {
    (void)ctx;
    if (!s_playing.load(std::memory_order_acquire)) return 0; // Triggers pop-free teardown!
    for (size_t i = 0; i < max_samples; i++) {
        s_phase += (440u << 16) / 16000u; // 440 Hz square wave
        out_mono[i] = (s_phase & 0x8000u) ? 5000 : -5000;
    }
    return max_samples;
}

static void synth_task(void *arg) {
    (void)arg;
    oe_es8311_stream_run(synth_cb, NULL, 68); // Blocks until synth_cb returns 0
    vTaskDelete(NULL);
}

void start_synth(void) {
    s_playing.store(true, std::memory_order_release);
    xTaskCreatePinnedToCore(synth_task, "synth", 4096, NULL, 4, NULL, 0);
}
void stop_synth(void) {
    s_playing.store(false, std::memory_order_release);
}
```

---

## 10. Enable Battery Saver, Auto-Dim, AOD & Light Sleep

**Goal**: Automatically dim the AMOLED, enter CO5300 8-color Always-On idle (`0x39 IDMON`), cap FPS to 30 Hz, power-gate QMI8658, and drop to ESP32-S3 Light Sleep (`~1.5–3 mA`) on battery while keeping USB-Serial/JTAG alive when plugged in.

**`REQUIRES`**: `oe_power oe_co5300 oe_i2c_bus`

```cpp
#include "oe_power.h"
#include "oe_co5300.h"
#include "oe_i2c_bus.h"

void power_loop_step(bool had_touch_or_btn, bool screen_uses_imu) {
    // Call once at boot:
    //   oe_power_init();
    //   oe_power_set_profile(OE_PWR_PROFILE_SAVER); // Or PERFORMANCE / BALANCED

    if (had_touch_or_btn) {
        oe_power_notify_activity();
    }

    oe_pmic_status_t pmic = {};
    oe_pmic_read_status(&pmic); // Poll at 1 Hz in real apps

    uint32_t frame_budget_us = 16000; // Updated to 16000 (60Hz), 33333 (30Hz), or 50000 (20Hz dimmed)
    bool just_woke = oe_power_tick(pmic.usb_plugged, screen_uses_imu, &frame_budget_us);
    if (just_woke) {
        // Re-push current framebuffer after panel wake
    }

    // Optional manual AOD partial row window (e.g. show only clock band y=170..295):
    //   oe_co5300_set_idle_mode(true);
    //   oe_co5300_set_partial_rows(170, 295);
    // Restore full screen:
    //   oe_co5300_set_normal_mode();
}
```

---

## 11. Connect Wi-Fi, Sync NTP Time & Sleep Radio on Battery

**Goal**: Connect reliably even to WPA2/WPA3-transitional mesh APs (prevents `reason=15` EAPOL timeout), auto-sync UTC to the PCF85063 RTC via SNTP, and shut down the Wi-Fi radio for 6 hours on battery after syncing.

**`REQUIRES`**: `oe_wifi oe_i2c_bus nvs_flash`

```cpp
#include "nvs_flash.h"
#include "oe_i2c_bus.h"
#include "oe_wifi.h"

static void on_wifi_status(const oe_wifi_status_t *st, void *ctx) {
    (void)ctx;
    // st->connected, st->sleeping, st->ntp_synced, st->ip_str, st->rssi
}

void wifi_bringup(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    oe_wifi_init_cfg_t cfg = {};
    cfg.initial_ssid = "MyWiFi";
    cfg.initial_pass = "MyPassword";
    cfg.on_status    = on_wifi_status;
    ESP_ERROR_CHECK(oe_wifi_init(&cfg));

    // In your 1 Hz housekeeping timer:
    //   oe_pmic_status_t pmic; oe_pmic_read_status(&pmic);
    //   oe_wifi_poll_power_and_rssi(pmic.usb_plugged || pmic.charging);
}
```

---

## 12. Read Battery Telemetry & Physical `BOOT` / `PWR` Buttons

**Goal**: Query AXP2101 LiPo battery percentage/voltage/charging status and detect rising edges on physical `BOOT` (`GPIO 0`) and `PWR` (`GPIO 3` on `-1.75C` or `TCA9554 EXIO4` on `-1.75`).

**`REQUIRES`**: `oe_i2c_bus`

```cpp
#include "oe_i2c_bus.h"

void poll_hardware_controls(void) {
    if (oe_btn_boot_edge()) {
        // BOOT button just pressed!
    }
    if (oe_btn_pwr_edge()) {
        // PWR button just pressed! (Auto-routed for both -1.75C and -1.75)
    }

    oe_pmic_status_t pmic = {};
    oe_pmic_read_status(&pmic);
    // pmic.batt_percent (0..100), pmic.batt_mv (e.g. 4120), pmic.usb_plugged, pmic.charging
}
```

---

## 13. Add a New Demo to the Showcase Carousel

**Goal**: Plug a new 60 FPS interactive demo into `ws-optimi`'s 17-demo carousel.

**Minimal Implementation**:
1. Create `main/demos/demo_my_effect.cpp` implementing `oe_demo_t`:

```cpp
#include "demo_registry.h"

static void my_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    demo_clear_circle_black(s);
    demo_draw_chrome(s, &g_demo_my_effect, sys->demo_index, sys->demo_count, "MY BADGE");
    oe_gfx_mark_full(s);
}

static bool my_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                    bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (touch_for_demo && tp->pressed) {
        demo_disc_be(s->px, tp->x, tp->y, 8, oe_rgb565_be(56, 189, 248));
        oe_gfx_mark_dirty(s, tp->x - 8, tp->y - 8, tp->x + 8, tp->y + 8);
        return true; // Flush dirty rect
    }
    return false; // 0 SPI bytes when idle!
}

const oe_demo_t g_demo_my_effect = {
    .id              = "my-effect",
    .title           = "MY EFFECT",
    .family          = "Custom",
    .hint            = "TOUCH TO PAINT",
    .init            = NULL,
    .on_enter        = my_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = NULL,
    .step_and_render = my_step,
    .needs_imu       = false,
};
```

2. Register `extern const oe_demo_t g_demo_my_effect;` and increment `OE_DEMO_COUNT` in [`main/demos/demo_registry.h`](../main/demos/demo_registry.h), add `&g_demo_my_effect` to `g_demos[]` in [`main/demos/demo_common.cpp`](../main/demos/demo_common.cpp), and list `"demos/demo_my_effect.cpp"` in [`main/CMakeLists.txt`](../main/CMakeLists.txt).

---

## 14. Unit-Test Your UI & State Machines on Host in `< 1` Second

**Goal**: Verify UI gestures, layouts, UTF-8/BiDi/RTL, dirty-rect merging, and driver FSMs on macOS/Linux without flashing hardware.

```bash
./tests/run_tests.sh
```

Compiles real production C++ files (`oe_ui_core.cpp`, `oe_ui_widgets.cpp`, `oe_lvgl_compat.cpp`, `oe_lvgl_ext_*.cpp`, `oe_shader_math.cpp`, plus all portable `*_fsm.h`, `oe_gfx_dirty.h`, `oe_gfx_simd.h`, and `oe_text_bidi.h`) with `clang++ -std=c++20 -O2 -Wall -Wextra -Werror` and runs all **41** deterministic assertions (`T01`–`T41`) in `< 1 s`.

---

## Golden Rules & Gotchas Cheat Sheet

| Rule | Why It Matters |
| :--- | :--- |
| **Always call `oe_i2c_bus_init()` first** | Powers AXP2101 3.3V rails & detects `-1.75C` (`MCLK=16`, `LCD_RST=1`, `TP_RST=2`) vs `-1.75` (`42/39/40`). |
| **Use `oe_rgb565_be()` for raw pixels** | CO5300 expects big-endian RGB565; pre-swapping eliminates per-pixel byte swaps during QSPI DMA. |
| **Never allocate large static `.bss` buffers** | Preserves contiguous Internal DMA SRAM (`>155 KB`) for Wi-Fi RX buffers and QSPI ping-pong DMA; put framebuffers/UI contexts in `MALLOC_CAP_SPIRAM`. |
| **Wrap shared I²C access with `oe_i2c_lock()`** | Touch, IMU, PMIC, RTC, and ES8311 all share `I2C_NUM_0` (`SDA=15`, `SCL=14`). |
| **Return `false` from idle render loops** | Enables true 0-frame idle (`0` SPI bytes + `80 MHz` DFS + `TP_INT` ISR wake). |
| **Set `OE_TEXT_DIR_AUTO` for multi-language UIs** | Automatically handles LTR, Hebrew RTL, connected Arabic RTL + Lam-Alef, and mixed digits (`"שלום 123"`). |
