# Porting LVGL Projects to `oe_ui` (`oe_lvgl_compat`)

`components/oe_lvgl_compat/` is a **no-frills, zero-indirection LVGL v8/v9 → `oe_ui` compatibility layer** so existing LVGL screens compile and run on `optimi_embedded` with **zero refactoring of UI widget code**.

---

## 1. How It Works (Zero Overhead)

* **`lv_obj_t` IS `oe_ui_obj_t`**: No wrapper structs, no extra RAM, no heap allocations.
* **Drop-in `#include "lvgl.h"`**: `components/oe_lvgl_compat/include/lvgl.h` forwards directly to `oe_lvgl_compat.h`. Remove `lvgl` from `idf_component.yml` and add `oe_lvgl_compat` to `REQUIRES` in `main/CMakeLists.txt`.
* **2 lines in `app_main()`**: Allocate `oe_ui_ctx_t` in PSRAM, call `oe_lvgl_bind_ctx(ui)`, and run your existing LVGL UI creation functions untouched!

```cpp
// In app_main() — only setup changes once:
oe_ui_ctx_t *ui = (oe_ui_ctx_t *)heap_caps_calloc(1, sizeof(oe_ui_ctx_t), MALLOC_CAP_SPIRAM);
oe_ui_ctx_init(ui, OE_DISP_W, OE_DISP_H);
oe_lvgl_bind_ctx(ui);

// Optional OE-native superpowers (1 line each!):
lv_oe_set_dither(OE_UI_DITHER_BAYER4_GRAD);
lv_oe_set_default_font(&oe_font_mono_15);

// Your existing LVGL screen code compiles UNMODIFIED:
lv_obj_t *scr = lv_obj_create(NULL);
lv_obj_t *btn = lv_btn_create(scr);
lv_obj_set_size(btn, 160, 48);
lv_obj_align(btn, LV_ALIGN_CENTER, 0, -40);
lv_obj_t *lbl = lv_label_create(btn);
lv_label_set_text(lbl, "START");
lv_obj_center(lbl);
lv_obj_add_event_cb(btn, on_start_cb, LV_EVENT_CLICKED, NULL);

lv_obj_t *dd = lv_dropdown_create(scr);
lv_dropdown_set_options(dd, "MODE A\nMODE B\nMODE C");
lv_obj_align(dd, LV_ALIGN_CENTER, 0, 30);

lv_scr_load(scr);

// Main 60 FPS loop (0 SPI bytes pushed when idle!):
if (oe_ui_step_and_render(ui, &fb, &touch, now_us, dt_s)) {
    int rects = 0;
    oe_gfx_flush(&fb, &rects);
}
```

---

## 2. Supported LVGL v8 & v9 APIs

| Category | Supported APIs |
| :--- | :--- |
| **Screens & Objects** | `lv_init`, `lv_obj_create`, `lv_scr_load` / `lv_screen_load`, `lv_scr_act` / `lv_screen_active`, `lv_obj_del` / `lv_obj_delete`, `lv_obj_set_pos`, `lv_obj_set_size`, `lv_obj_set_width`, `lv_obj_set_height`, `lv_obj_get_width`, `lv_obj_get_height`, `lv_obj_align` (all 9 alignments), `lv_obj_center` |
| **Flags & States** | `lv_obj_add_flag`, `lv_obj_clear_flag` / `lv_obj_remove_flag`, `lv_obj_add_state`, `lv_obj_clear_state` / `lv_obj_remove_state`, `lv_obj_has_state` (`HIDDEN`, `CLICKABLE`, `SCROLLABLE`, `PRESSED`, `CHECKED`, `DISABLED`, `FOCUSED`) |
| **Styles & Flex** | `lv_color_hex`, `lv_color_make`, `lv_color_white`, `lv_color_black`, `lv_obj_set_style_bg_color` (supports `LV_PART_MAIN` + `LV_PART_INDICATOR` / `LV_PART_KNOB`), `lv_obj_set_style_bg_opa`, `border_color`, `border_width`, `radius`, `text_color`, `text_font` (with `lv_font_montserrat_12..48` aliases), `text_align`, `pad_all`, `pad_row`, `pad_column`, `lv_obj_set_flex_flow`, `lv_obj_set_flex_align` |
| **Widgets** | `lv_label_*`, `lv_btn_create` / `lv_button_create`, `lv_switch_create`, `lv_checkbox_*`, `lv_slider_*`, `lv_arc_*`, `lv_bar_*`, `lv_dropdown_*`, `lv_textarea_*`, `lv_keyboard_*`, `lv_chart_*` |
| **Events** | `lv_obj_add_event_cb`, `lv_event_get_code`, `lv_event_get_target`, `lv_event_get_user_data` (`ALL`, `PRESSED`, `RELEASED`, `CLICKED`, `LONG_PRESSED`, `VALUE_CHANGED`, `SCROLL`) |
| **OE Extensions** | `lv_oe_set_dither(mode)`, `lv_oe_set_default_font(font)` |

---

## 3. Honest Boundaries (Intentionally Omitted to Stay `< 28 KB` Flash)
To preserve `~24 KB` flash footprint, `0 B` internal DMA SRAM, and `< 16 ms` deterministic 60 FPS, `oe_lvgl_compat` intentionally does **not** emulate:
* Multi-part CSS style cascades (`lv_style_t` shared style sheets — use local `lv_obj_set_style_*` or `oe_ui_set_theme()`).
* SVG / Lottie / Canvas / Image decoders (PNG/JPEG/BMP).
* Grid layout (`LV_LAYOUT_GRID` — use `LV_FLEX_FLOW_ROW` / `LV_FLEX_FLOW_COLUMN`).
* Multiple simultaneous event callbacks per single widget (1 callback slot per widget via `s_lv_cbs[OE_UI_MAX_OBJECTS]`, matching `LV_EVENT_ALL` or a specific code).

Verified by host regression tests **`T25`–`T26`** in [tests/test_state_machines.cpp](../tests/test_state_machines.cpp) (`./tests/run_tests.sh`).
