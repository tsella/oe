# `optimi_embedded` (`oe_*`) Usage Guide — Goal → Minimal Implementation

> **Multi-board copy-paste cookbook** for building bare-metal 60 FPS firmware with `oe_board` + `oe_hal` + `oe_*` components. All quoted frame times below (e.g. `~10.4 ms` swipe, `~4.5–6.1 ms` streamed viewports) were measured on the **Waveshare ESP32-S3-Touch-AMOLED-1.75C** reference board (`boards/waveshare_esp32s3_touch_amoled_175/`, ESP32-S3R8 @ 240 MHz, 466×466 round CO5300 @ 80 MHz QSPI). Select a board at build time with `idf.py -DOE_BOARD=<id> build` (or out-of-tree `CONFIG_OE_BOARD_CUSTOM=y` + `CONFIG_OE_BOARD_DIR=/path/to/board`), and use `oe_gfx_geom.h` (`dg::CX`, `dg::SAFE_*`, `dg::px()`) for resolution-independent layouts.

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
| [13](#13-add-a-new-demo-to-the-showcase-carousel) | Plug a new interactive demo into `ws-optimi`'s built-in carousel | `oe_demos/demos/` |
| [14](#14-unit-test-your-ui--state-machines-on-host-in--1-second) | Test UI/BiDi/FSM logic on macOS/Linux without flashing hardware | `tests/` |
| [15](#15-bind-widgets-to-shared-state-lvgl-9-subjects) | Keep sliders, arcs, labels and bars in sync with one value, including updates from other tasks | `oe_lvgl_compat` (`SUBJECTS`) |
| [16](#16-animate-properties-with-lv_anim_t--timelines) | Animate positions with easing, bezier paths, repeats and scrubbable timelines | `oe_lvgl_compat` (`ANIM`) |
| [17](#17-switch-the-ui-language-at-runtime-incl-rtl) | Switch every label between English, Hebrew, Arabic or Russian in one call (`~125 µs`) | `oe_lvgl_compat` (`TRANSLATION`) |
| [18](#18-gradient-backgrounds--animated-style-transitions) | Dithered vertical/linear/radial/conical gradients and state-change style transitions | `oe_ui` (`GRADIENTS`), `oe_lvgl_compat` (`STYLES` + `ANIM`) |
| [19](#19-animated-screen-loads-move--over--out--fade) | `lv_screen_load_anim` slides (`~10.4 ms`) and fades (`~14.3 ms`) between screens | `oe_ui`, `oe_co5300`, `oe_lvgl_compat` |
| [20](#20-swipeable-pages-tileview--tabview) | Swipe between full-screen pages or tabs at `~10.3 ms` per frame, however busy they are | `oe_ui`, `oe_co5300`, `oe_lvgl_compat` |
| [21](#21-settings-screens-roller-scale-button-matrix-spinbox-table-msgbox) | Rollers, gauges, keypads, spinboxes, tables and message boxes from LVGL 8 / 9 code; a key press repaints one key | `oe_lvgl_compat` |
| [22](#22-design-screens-in-oe-xml-studio-generator-mcp) | Design screens and flows in a browser (or let an agent do it over MCP), save versioned XML, export plain LVGL 9 C | `oe_lvgl_compat` |

---

## 0. Wire `ws-optimi` Into Your ESP-IDF Project

**Goal**: Reuse only the `oe_*` components you need in your own ESP-IDF v5.5+ project.

**Minimal Setup**:
1. Copy the desired folders from `components/oe_*` into your project's `components/` directory (or point `EXTRA_COMPONENT_DIRS` at `/path/to/ws-optimi/components` in your root `CMakeLists.txt`).
2. Declare only the components you use in `oe_demos/CMakeLists.txt`:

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

> **Since v0.3.0**: `oe_ui_screen_load_anim()` / `lv_screen_load_anim()` run this kind of transition for you, with every LVGL direction, fades, delays and screen events. See [§19](#19-animated-screen-loads-move--over--out--fade). The manual loop below is still useful for custom effects.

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
1. Create `oe_demos/demos/demo_my_effect.cpp` implementing `oe_demo_t`:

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

2. Register `extern const oe_demo_t g_demo_my_effect;` and increment `OE_DEMO_COUNT` in [`oe_demos/demos/demo_registry.h`](../oe_demos/demos/demo_registry.h), add `&g_demo_my_effect` to `g_demos[]` in [`oe_demos/demos/demo_common.cpp`](../oe_demos/demos/demo_common.cpp), and list `"demos/demo_my_effect.cpp"` in [`oe_demos/CMakeLists.txt`](../oe_demos/CMakeLists.txt).

---

## 14. Unit-Test Your UI & State Machines on Host in `< 1` Second

**Goal**: Verify UI gestures, layouts, UTF-8/BiDi/RTL, dirty-rect merging, and driver FSMs on macOS/Linux without flashing hardware.

```bash
./tests/run_tests.sh
```

Compiles real production C++ files (`oe_ui_core.cpp`, `oe_ui_widgets.cpp`, `oe_lvgl_compat.cpp`, `oe_lvgl_ext_*.cpp`, `oe_shader_math.cpp`, plus all portable `*_fsm.h`, `oe_gfx_dirty.h`, `oe_gfx_simd.h`, and `oe_text_bidi.h`) with `clang++ -std=c++20 -O2 -Wall -Wextra -Werror` and runs the FSM suite and the host render suite (`oe_gfx` + `oe_ui` render code, gradients, screen compositors and the LVGL extensions) — **90** deterministic tests (`T01`–`T90`) in about a second. `OE_SANITIZE=1 ./tests/run_tests.sh` reruns them under ASan + UBSan.

---

## 15. Bind Widgets to Shared State (LVGL 9 Subjects)

**Goal**: One value drives a slider, an arc, a label and a bar. A drag on either input updates the others; another task can publish values without locking the UI.

**`sdkconfig`**: `CONFIG_OE_LVGL_EXT_SUBJECTS=y` · **`REQUIRES`**: `oe_lvgl_compat`

```cpp
#include "lvgl.h"

static lv_subject_t s_brightness;
static lv_subject_t s_battery;

void build_bound_widgets(lv_obj_t *scr) {
    lv_subject_init_int(&s_brightness, 80);
    lv_subject_init_int(&s_battery, 0);

    lv_obj_t *slider = lv_slider_create(scr);
    lv_obj_t *arc    = lv_arc_create(scr);
    lv_obj_t *label  = lv_label_create(scr);
    lv_obj_t *bar    = lv_bar_create(scr);

    lv_slider_bind_value(slider, &s_brightness);                  // Two-way
    lv_arc_bind_value(arc, &s_brightness);                        // Two-way
    lv_label_bind_text(label, &s_brightness, "BRIGHTNESS %d%%");
    lv_bar_bind_value(bar, &s_battery);
}

// Any task (telemetry, Wi-Fi): lock-free queue, delivered on the next UI frame
void telemetry_task_report(int percent) {
    lv_subject_set_int_async(&s_battery, percent);
}
```

Notifications are coalesced to one per frame with the final value, so a fast sensor never floods the renderer, and an unchanged subject costs 0 frames. Observers on a deleted object are removed automatically. Pool size: `CONFIG_OE_LVGL_MAX_OBSERVERS` (48).

---

## 16. Animate Properties with `lv_anim_t` & Timelines

**Goal**: Staggered entrance animations with overshoot, and a repeating pulse, using LVGL 9 code unchanged.

**`sdkconfig`**: `CONFIG_OE_LVGL_EXT_ANIM=y` · **`REQUIRES`**: `oe_lvgl_compat`

```cpp
#include "lvgl.h"

void slide_in_chips(lv_obj_t *chips[3]) {
    lv_anim_timeline_t *tl = lv_anim_timeline_create();
    for (int i = 0; i < 3; i++) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, chips[i]);
        lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_x);
        lv_anim_set_values(&a, -120, 40);
        lv_anim_set_duration(&a, 500);
        lv_anim_set_path_cb(&a, lv_anim_path_overshoot);
        lv_anim_timeline_add(tl, (uint32_t)(120 * i), &a);  // Start offset in ms
    }
    lv_anim_timeline_start(tl);  // Also: _pause, _set_reverse, _set_progress (scrubbing)
}

void pulse(lv_obj_t *obj) {
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_values(&a, 200, 180);
    lv_anim_set_duration(&a, 400);
    lv_anim_set_playback_duration(&a, 400);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);  // Same var + exec_cb replaces a running anim, as in LVGL
}
```

Easing is integer Q15; `lv_anim_path_custom_bezier3` uses a 65-point LUT (≤ 1/512 error) with no per-frame divide. When the last animation ends, the loop returns to 0-frame idle. Animations are driven by `lv_timer_handler()` or `oe_ui_step_and_render()`.

---

## 17. Switch the UI Language at Runtime (incl. RTL)

**Goal**: Tag labels once, then switch every one of them between languages with one call. Hebrew and Arabic right-align automatically and the built-in keyboard switches layout.

**`sdkconfig`**: `CONFIG_OE_LVGL_EXT_TRANSLATION=y` · **`REQUIRES`**: `oe_lvgl_compat`

```cpp
#include "lvgl.h"

static const char *k_langs[] = { "en", "he", "ar", NULL };
static const char *k_tags[]  = { "title", "hello", NULL };
static const char *k_text[]  = {           // Row-major: one row per tag
    "SETTINGS", "הגדרות", "الإعدادات",
    "HELLO",    "שלום",   "مرحبا",
};

static void on_lang(lv_event_t *e) {
    const char *lang = (const char *)lv_event_get_param(e);  // The new language
    (void)lang;
}

void build_translated(lv_obj_t *scr) {
    lv_translation_add_static(k_langs, k_tags, k_text);       // Flash only, no RAM per language
    lv_translation_set_language("en");

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_translation_tag(title, "title");            // Re-resolved on every switch
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_AUTO, 0); // Right-aligned for RTL
    lv_obj_add_event_cb(title, on_lang, LV_EVENT_TRANSLATION_LANGUAGE_CHANGED, NULL);

    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, lv_tr("hello"));                  // One-shot lookup (falls back to the tag)
}

void on_language_button(const char *lang) { lv_translation_set_language(lang); }
```

A switch touches only tagged labels (about `125 µs` for the ui-kit card) and shows on the next frame. Run `python3 tools/check_translations.py` to find glyphs missing from the UI fonts. The bundled fonts carry Cyrillic capitals only, so write Russian strings in upper case.

---

## 18. Gradient Backgrounds & Animated Style Transitions

**Goal**: A dithered radial screen backdrop, a horizontal gradient button, and a press style whose colour, radius and border animate in and out.

**`sdkconfig`**: `CONFIG_OE_UI_GRADIENTS=y`, `CONFIG_OE_LVGL_EXT_STYLES=y`, `CONFIG_OE_LVGL_EXT_ANIM=y` · **`REQUIRES`**: `oe_lvgl_compat`

```cpp
#include "lvgl.h"

static lv_grad_dsc_t s_bg, s_btn_grad;          // Not copied: keep descriptors alive
static lv_style_transition_dsc_t s_trans;
static lv_style_t s_btn, s_btn_pr;
static const lv_style_prop_t k_props[] = {
    LV_STYLE_BG_COLOR, LV_STYLE_RADIUS, LV_STYLE_BORDER_WIDTH, LV_STYLE_PROP_INV,
};

void build_gradients(lv_obj_t *scr) {
    const lv_color_t bg[2] = { lv_color_hex(0x1D4ED8), lv_color_hex(0x020617) };
    lv_grad_init_stops(&s_bg, bg, NULL, NULL, 2);
    lv_grad_radial_init(&s_bg, LV_GRAD_CENTER, LV_PCT(35), LV_GRAD_RIGHT, LV_GRAD_BOTTOM, LV_GRAD_EXTEND_PAD);
    lv_obj_set_style_bg_grad(scr, &s_bg, 0);

    const lv_color_t warm[2] = { lv_color_hex(0xFFB020), lv_color_hex(0xFF3D7F) };
    lv_grad_init_stops(&s_btn_grad, warm, NULL, NULL, 2);
    lv_grad_horizontal_init(&s_btn_grad);

    lv_style_transition_dsc_init(&s_trans, k_props, lv_anim_path_ease_out, 250, 0, NULL);
    lv_style_init(&s_btn);
    lv_style_set_radius(&s_btn, 8);
    lv_style_set_transition(&s_btn, &s_trans);     // Used when returning to DEFAULT
    lv_style_init(&s_btn_pr);
    lv_style_set_bg_color(&s_btn_pr, lv_color_hex(0xEF4444));
    lv_style_set_radius(&s_btn_pr, 24);
    lv_style_set_border_width(&s_btn_pr, 3);
    lv_style_set_transition(&s_btn_pr, &s_trans);  // Used when entering PRESSED

    lv_obj_t *btn = lv_button_create(scr);
    lv_obj_set_size(btn, 200, 56);
    lv_obj_set_style_bg_grad(btn, &s_btn_grad, 0);
    lv_obj_add_style(btn, &s_btn, LV_STATE_DEFAULT);
    lv_obj_add_style(btn, &s_btn_pr, LV_STATE_PRESSED);
}
```

Full-screen dithered cost: vertical `9.4 ms`, linear `9.8 ms`, radial `15.9 ms`, conical `27.3 ms`. Banded full repaints add one band behind a radial screen backdrop and two behind a conical one, so every frame stays under 16 ms. Use conical gradients on small widgets, or pre-render a static one into a PSRAM surface with `oe_ui_grad_fill_rrect()`. Stop opacity and radial focal points are accepted and ignored (gradients render opaque and concentric). Transitions animate radius, bg colour/opacity, border width/colour and text colour of `LV_PART_MAIN`, and retarget mid-flight from the rendered value.

---

## 19. Animated Screen Loads (MOVE / OVER / OUT / FADE)

**Goal**: Load another screen with an LVGL 9 transition at 60 FPS: slides cost `~10.4 ms` per frame and fades `~14.3 ms`, independent of how complex the screens are.

**`REQUIRES`**: `oe_lvgl_compat` (LVGL API) or `oe_ui oe_co5300 oe_gfx` (native)

**LVGL API**: bind a second full-height PSRAM surface and drive frames with `lv_timer_handler()`:

```cpp
#include "lvgl.h"

static void on_loaded(lv_event_t *e) { /* The new screen is fully shown */ }

void go_to_settings(lv_obj_t *settings) {
    lv_obj_add_event_cb(settings, on_loaded, LV_EVENT_SCREEN_LOADED, NULL);
    lv_screen_load_anim(settings, LV_SCREEN_LOAD_ANIM_MOVE_LEFT, 300, 0, false); // auto_del = false
}

void lvgl_loop_setup(oe_gfx_surface_t *front, oe_gfx_surface_t *back) {
    oe_gfx_surface_alloc(front);
    oe_gfx_surface_alloc(back);            // Without `back`, loads are instant
    oe_lvgl_bind_display(front, back);     // lv_timer_handler() swaps them when a load finishes
    lv_tick_set_cb(ms_clock);              // Your uint32_t (*)(void) ms clock, e.g. esp_timer_get_time() / 1000
    // Per frame: oe_lvgl_feed_touch(&tp); uint32_t wait_ms = lv_timer_handler(); then sleep
    // wait_ms (LV_NO_TIMER_READY = idle: block on the touch IRQ)
}
```

**Native `oe_ui`**: call `oe_ui_screen_trans_step()` before the normal frame and swap your surfaces when it reports `DONE`:

```cpp
#include "oe_ui.h"

bool ui_frame(oe_ui_ctx_t *ui, oe_gfx_surface_t **front, oe_gfx_surface_t **back,
              const oe_touch_sample_t *tp, int64_t now_us, float dt_s) {
    switch (oe_ui_screen_trans_step(ui, *front, *back, now_us)) {
        case OE_UI_SCR_STEP_BUSY: return true;   // Prep band or composite push used this frame
        case OE_UI_SCR_STEP_DONE: {              // `back` holds the new screen and is on the panel
            oe_gfx_surface_t *t = *front; *front = *back; *back = t;
            return true;
        }
        default: break;                           // No transition: normal frame
    }
    if (!oe_ui_step_and_render(ui, *front, tp, now_us, dt_s)) return false; // 0-frame idle
    int rects = 0;
    oe_gfx_flush(*front, &rects);
    return true;
}

void open_detail(oe_ui_ctx_t *ui, oe_ui_obj_t *detail) {
    oe_ui_screen_load_anim(ui, detail, OE_UI_SCR_ANIM_FADE_IN, 300, 0, false);
}
```

The new screen is rendered into `back` in budgeted bands (nothing is pushed), then each frame sends one composite from both surfaces straight to the panel's DMA bands. Fades refresh half the circle bands per frame (each band at 30 Hz), because blending two PSRAM surfaces for the whole frame takes `27.3 ms`. Both screens are snapshots while the transition runs and input is ignored. A load requested mid-transition finishes the current one at the next frame and then starts, as in LVGL. Event order: `UNLOAD_START` (old) → `LOAD_START` (new, after the delay) → `LOADED` → `UNLOADED`, then `auto_del`. See SM-14 in [`STATE_MACHINES.md`](STATE_MACHINES.md).

---

## 20. Swipeable Pages (Tileview / Tabview)

**Goal**: Pages the user swipes between: a full-screen `lv_tileview` costs `~10.3 ms` per swipe frame and a tabview's page area `~3.3 ms`, whatever is on the pages.

**`REQUIRES`**: `oe_lvgl_compat` (LVGL API) or `oe_ui oe_co5300 oe_gfx` (native)

```cpp
#include "lvgl.h"

void build(lv_obj_t *scr) {
    lv_obj_t *tv = lv_tileview_create(scr);                       // Fills its parent
    lv_obj_t *home = lv_tileview_add_tile(tv, 0, 0, LV_DIR_RIGHT);  // Can be left to the right
    lv_obj_t *more = lv_tileview_add_tile(tv, 1, 0, LV_DIR_LEFT);
    lv_label_set_text(lv_label_create(home), "Home");
    lv_label_set_text(lv_label_create(more), "More");
    lv_obj_add_event_cb(tv, on_tile, LV_EVENT_VALUE_CHANGED, NULL); // A swipe changed the tile

    lv_obj_t *tabs = lv_tabview_create(lv_obj_create(scr));     // Tab bar + swipeable pages
    lv_obj_t *feed = lv_tabview_add_tab(tabs, "Feed");          // Pages scroll vertically
    lv_tabview_add_tab(tabs, "Stats");
}
```

Bind a back surface (`oe_lvgl_bind_display(front, back)`, or natively `oe_ui_set_back_surface(ui, &back)`; the screen-load transitions share it). A swipe then renders the incoming page into it once (about two budgeted frames) and every frame pushes one composite of the two surfaces straight to the panel, so a frame costs a composite push and not a repaint. Changes outside the tileview still render during the swipe; changes inside it wait until it ends. Without a back surface the pages slide by plain repaints, fine for small tileviews. A horizontal drag on a page goes to the tileview, a vertical one to a scrollable page inside it, and a press catches a moving tileview. `VALUE_CHANGED` is sent for user swipes and tab taps, not for `lv_tileview_set_tile` / `lv_tabview_set_active`. See SM-17 in [`STATE_MACHINES.md`](STATE_MACHINES.md).

---

## 21. Settings Screens: Roller, Scale, Button Matrix, Spinbox, Table, Msgbox

**Goal**: The LVGL widgets a watch settings or instrument screen needs, compiled unchanged from LVGL 9 or LVGL 8 code. A value change repaints only what moved: a needle's slice, one key, one cell (`~1.6 ms` per key press on the ui-kit card).

**`REQUIRES`**: `oe_lvgl_compat` (each family links only when you create one: grids 8.2 KB, scale 4.9 KB, roller 3.7 KB, msgbox 2.5 KB)

```cpp
#include "lvgl.h"

static const char *keys[] = { "1", "2", "3", "\n", "4", "5", "6", "\n", "C", "0", "OK", "" };

static void on_key(lv_event_t *e) {
    lv_obj_t *m = (lv_obj_t *)lv_event_get_target(e);
    uint32_t id = *(uint32_t *)lv_event_get_param(e);              // The pressed button
    const char *txt = lv_buttonmatrix_get_button_text(m, id);
    (void)txt;
}

static void on_ok(lv_event_t *e) { (void)e; }

void build_settings(lv_obj_t *scr) {
    lv_obj_t *r = lv_roller_create(scr);                             // Option picker
    lv_roller_set_options(r, "Off\n5 min\n15 min\n1 h", LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(r, 3);

    lv_obj_t *s = lv_scale_create(scr);                              // Round gauge + needle
    lv_obj_set_size(s, 200, 200);
    lv_scale_set_mode(s, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_range(s, 0, 100);
    lv_scale_set_total_tick_count(s, 21);
    lv_scale_set_major_tick_every(s, 5);
    lv_obj_t *needle = lv_line_create(s);
    lv_scale_set_line_needle_value(s, needle, 70, 42);

    lv_obj_t *pad = lv_buttonmatrix_create(scr);                     // One object, 12 keys
    lv_buttonmatrix_set_map(pad, keys);
    lv_buttonmatrix_set_button_width(pad, 10, 2);                    // "OK" is double width
    lv_buttonmatrix_set_button_ctrl(pad, 10, LV_BUTTONMATRIX_CTRL_CLICK_TRIG);
    lv_obj_add_event_cb(pad, on_key, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *sb = lv_spinbox_create(scr);                           // -99.9 .. 99.9
    lv_spinbox_set_digit_format(sb, 3, 2);
    lv_spinbox_set_range(sb, -999, 999);
    lv_spinbox_set_value(sb, 215);

    lv_obj_t *t = lv_table_create(scr);                              // Grows as cells are set
    lv_table_set_column_width(t, 0, 120);
    lv_table_set_cell_value(t, 0, 0, "Battery");
    lv_table_set_cell_value_fmt(t, 0, 1, "%d %%", 82);

    lv_obj_t *mb = lv_msgbox_create(NULL);                           // Modal over the screen
    lv_msgbox_add_title(mb, "Saved");
    lv_msgbox_add_text(mb, "Settings stored.");
    lv_obj_t *ok = lv_msgbox_add_footer_button(mb, "OK");
    lv_obj_add_event_cb(ok, on_ok, LV_EVENT_CLICKED, NULL);
}

// The same screen written for LVGL 8 compiles too:
void build_v8(lv_obj_t *scr) {
    lv_obj_t *pad = lv_btnmatrix_create(scr);
    lv_btnmatrix_set_map(pad, keys);
    lv_btnmatrix_set_btn_ctrl(pad, 10, LV_BTNMATRIX_CTRL_CHECKABLE);
    lv_obj_t *t = lv_table_create(scr);
    lv_table_set_col_cnt(t, 2);
    lv_table_set_col_width(t, 0, 120);
    lv_obj_t *m = lv_meter_create(scr);
    (void)m;
}
```

A button matrix, spinbox or table is **one** pool object however many keys or cells it has; the key map is not copied (keep it `static`), table text is. `VALUE_CHANGED` on a button matrix carries the button id as the event param and fires on press, or on release for `CLICK_TRIG` buttons. `lv_spinbox_increment` / `decrement` send `VALUE_CHANGED`, `lv_spinbox_set_value` does not. A msgbox created on `NULL` is modal: it dims the screen and traps taps until closed (`lv_msgbox_close` or `close_async`). What is accepted but not drawn (button repeat, RECOLOR, table cell wrapping) is listed in [`LVGL_PRO_PHASE2.md` §4](LVGL_PRO_PHASE2.md#4-deferred-items).

---

## 22. Design Screens in oe XML (Studio, Generator, MCP)

**Goal**: Lay out screens and the flows between them in a browser, against the real renderer, keep them as versioned XML, and build them as plain LVGL 9 C. Generated screen loads run at `~10 ms` per frame on the board, the same as hand-written ones.

**`REQUIRES`**: `oe_lvgl_compat` with subjects, styles, animations and translations as the project uses them. Node ≥ 20 and `clang` on the development machine.

```bash
node oe_studio/bin/oe-studio.js serve my_ui          # web studio + API; open the printed link
node oe_studio/bin/oe-studio.js validate my_ui/app/app.xml
node oe_studio/bin/oe-studio.js generate my_ui/app/app.xml   # → my_ui/app/gen/app_gen.c/.h
node oe_studio/bin/oe-studio.js mcp my_ui            # for agents (MCP over stdio)
```

```c
// oe_demos/CMakeLists.txt: SRCS "../my_ui/app/gen/app_gen.c"  INCLUDE_DIRS "../my_ui/app/gen"
#include "app_gen.h"

void ui_start(oe_gfx_surface_t *front, oe_gfx_surface_t *back) {
    oe_lvgl_bind_display(front, back);  // back surface: go: actions animate as composite pushes
    app_init();                         // state vars, styles, kept pages; loads the start page
}
void on_battery(int pct) { lv_subject_set_int_async(&app_vars.batt, pct); }  // any task: bound widgets follow
```

The XML is the source of truth: regenerate after every change and commit both. `app_gen.c` is overwritten each time; `app_events.c` keeps your `call:` callbacks. Pages without `keep` are created on each visit and deleted afterwards, so `app_ui.<id>` is `NULL` while its page is gone. The shim binds one `oe_ui` context, so put generated pages in the same context as any hand-written LVGL screens (the showcase's **XML APP** does that inside the ui-kit). Reference: [`OE_XML.md`](OE_XML.md), [`OE_STUDIO.md`](OE_STUDIO.md).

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
