# Porting LVGL Projects to `oe_ui` (`oe_lvgl_compat`)

`components/oe_lvgl_compat/` is a **no-frills, zero-indirection LVGL v8/v9 → `oe_ui` compatibility layer** so existing LVGL screens compile and run on `optimi_embedded` with **zero refactoring of UI widget code**.

---

## 1. How It Works (Zero Overhead)

* **`lv_obj_t` IS `oe_ui_obj_t`**: No wrapper structs, no extra RAM, no heap allocations.
* **Drop-in `#include "lvgl.h"`**: `components/oe_lvgl_compat/include/lvgl.h` forwards directly to `oe_lvgl_compat.h`. Remove `lvgl` from `idf_component.yml` and add `oe_lvgl_compat` to `REQUIRES` in `oe_demos/CMakeLists.txt`.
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
| **Styles & Flex** | `lv_color_hex`, `lv_color_make`, `lv_color_white`, `lv_color_black`, `lv_obj_set_style_bg_color` (supports `LV_PART_MAIN` + `LV_PART_INDICATOR` / `LV_PART_KNOB`), `lv_obj_set_style_bg_opa`, `border_color`, `border_width`, `radius`, `text_color`, `text_font` (with `lv_font_montserrat_12..48` aliases), `text_align` (`LV_TEXT_ALIGN_AUTO` right-aligns RTL text, as in LVGL), `pad_all`, `pad_row`, `pad_column`, `lv_obj_set_flex_flow`, `lv_obj_set_flex_align` |
| **Widgets** | `lv_label_*`, `lv_btn_create` / `lv_button_create`, `lv_switch_create`, `lv_checkbox_*`, `lv_slider_*`, `lv_arc_*`, `lv_bar_*`, `lv_dropdown_*`, `lv_textarea_*`, `lv_keyboard_*`, `lv_chart_*` (incl. LVGL 9 `lv_chart_add_series`; the chart draws one line, so every series feeds it), `lv_color_eq` / `lv_color_to_u32`, `lv_spinner_*` (v8 and v9 `create`), `lv_led_*`, `lv_line_*` (`lv_point_t` and `lv_point_precise_t` share one 32-bit layout), `lv_obj_set_style_arc_*` / `line_*` (incl. per-part `arc_rounded` and flat `line_rounded` ends), `lv_image_*` / `lv_img_*` and `lv_imagebutton_*` / `lv_imgbtn_*` with the C arrays of both LVGL image converters compiled unchanged (`lv_image_dsc_t` / `lv_img_dsc_t`, `LV_IMAGE_DECLARE`, `LV_COLOR_FORMAT_*`, `LV_IMG_CF_*`; a `lvgl/lvgl.h` forwarder covers the converters' default include), `image_recolor` / `image_opa` styles, `LV_OBJ_FLAG_CHECKABLE`, `lv_scale_*` (LVGL 9: modes, ticks, labels / text source, range, angle range, rotation, sections incl. `lv_scale_section_set_style`, line and image needles) and `lv_meter_*` (LVGL 8: one scale per meter, arcs, scale lines, line and image needles, indicator values), `lv_obj_set_style_length` and per-part `line_*` / `arc_*` on scales; `lv_style_set_line_*` / `arc_*` / `length`; `lv_roller_*` (LVGL 8 and 9: normal / infinite, visible rows, select by index or string, `get_option_cnt` / `get_option_count`, `LV_PART_SELECTED` colours, `text_line_space`, `lv_roller_bind_value`); `lv_list_*` / `lv_list_add_btn`, `lv_msgbox_*` (LVGL 9 builders and the LVGL 8 one-call form with `get_active_btn(_text)`), `lv_menu_*` (pages, history, sections, load-page events, root back button), `lv_event_get_current_target`, `lv_event_send`; `lv_tileview_*` (LVGL 8 `lv_obj_set_tile` / `set_tile_id` / `get_tile_act`) and `lv_tabview_*` (LVGL 9 and the LVGL 8 three-argument `create`, `set_act` / `get_tab_act` / `get_tab_btns`) with swipe composites when a back surface is bound, `lv_dir_t`; `lv_buttonmatrix_*` / `lv_btnmatrix_*` (LVGL 8 control bits translated), `lv_spinbox_*`, `lv_table_*` (LVGL 8 `_cnt` names, `get_selected_cell` with either pointer width) |
| **Events** | `lv_obj_add_event_cb`, `lv_obj_send_event` (returns `bool`, not `lv_result_t`), `lv_event_get_code`, `lv_event_get_target`, `lv_event_get_user_data`, `lv_event_get_param` (`ALL`, `PRESSED`, `RELEASED`, `CLICKED`, `LONG_PRESSED`, `VALUE_CHANGED`, `SCROLL`, `TRANSLATION_LANGUAGE_CHANGED`) |
| **Screens (animated)** | `lv_screen_load_anim` / `lv_scr_load_anim` with every `LV_SCREEN_LOAD_ANIM_*` / `LV_SCR_LOAD_ANIM_*` (`OVER_*`, `MOVE_*`, `FADE_IN`/`FADE_ON`/`FADE_OUT`, `OUT_*`), delay and `auto_del`; `LV_EVENT_SCREEN_UNLOAD_START` / `LOAD_START` / `LOADED` / `UNLOADED`. Needs a back surface: `oe_lvgl_bind_display(front, back)`; without one, loads are instant. Both screens are snapshots during the transition and input is ignored. Slides cost 10.4 ms per frame; fades 14.3 ms, interlaced (half the bands per frame) |
| **Tick & Main Loop** | `lv_tick_inc`, `lv_tick_set_cb`, `lv_tick_get`, `lv_tick_elaps`, `lv_timer_handler` / `lv_task_handler` (returns `16` ms while anything animates or a finger is down, `LV_NO_TIMER_READY` when fully idle). Bind surfaces with `oe_lvgl_bind_display(front, back)` (`oe_lvgl_get_front_surface()` / `_back_surface()` return them; they swap after an animated screen load) and feed touch with `oe_lvgl_feed_touch(&sample)`. |
| **Gradients** (`CONFIG_OE_UI_GRADIENTS`) | `lv_grad_dsc_t`, `lv_grad_init_stops`, `lv_grad_vertical_init` / `horizontal_init` / `linear_init` / `radial_init` / `conical_init` (`LV_GRAD_EXTEND_PAD/REPEAT/REFLECT`), `LV_GRAD_LEFT/RIGHT/TOP/BOTTOM/CENTER`, `lv_obj_set_style_bg_grad`, `lv_obj_set_style_bg_grad_color` / `bg_grad_dir` / `bg_main_stop` / `bg_grad_stop`, and the matching `lv_style_set_*` with styles. Up to 4 stops. Fill descriptors through the init functions (geometry is in flat fields, not LVGL's `params` union). Stop opacity and `lv_grad_radial_set_focal` are accepted and ignored; gradients are dithered by default (`oe_lvgl_grad_set_dither`). `LV_PCT(x)` / `lv_pct` work in gradient coordinates and in `lv_obj_set_size/width/height` |
| **Style transitions** (`STYLES` + `ANIM`) | `lv_style_transition_dsc_t`, `lv_style_transition_dsc_init`, `lv_style_set_transition`, `lv_obj_set_style_transition` (all states), `lv_style_prop_t` ids `LV_STYLE_RADIUS`, `BG_COLOR`, `BG_OPA`, `BORDER_WIDTH`, `BORDER_COLOR`, `TEXT_COLOR` (other ids are ignored), built-in `lv_anim_path_*` (custom paths run linear). `lv_obj_add_state` / `clear_state` re-cascade state styles, as in LVGL |
| **OE Extensions** | `lv_oe_set_dither(mode)`, `lv_oe_set_default_font(font)`, `oe_lvgl_grad_set_dither`, `oe_lvgl_transition_count` |

> **LVGL Pro parity, Phase 1 M1** (`oe_ui`, always on): integer `exec` animations via `oe_ui_anim_start_ex()` with delay, repeat (incl. infinite), playback, `done_cb`, LVGL replace semantics and Q15 easing paths (`linear`, `ease_in/out/in_out`, `overshoot`, `bounce`, `step`). `lv_anim_*` / `lv_anim_timeline_*` shims build on this in M3. Cost: **+446 B Flash** in `liboe_ui.a`, **0 B DRAM**; `oe_ui_ctx_t` grows 28,160 → 30,216 B on ESP32-S3 (88 B × `CONFIG_OE_UI_MAX_ANIMS` = 32 slots, PSRAM-resident). See [`LVGL_PRO_PHASE1.md`](LVGL_PRO_PHASE1.md).

---

## 3. Opt-In Modular Extensions & Exact ESP32-S3 Footprint

Every advanced LVGL feature is implemented as **independent, opt-in compilation units** inside `components/oe_lvgl_compat/`. Each extension is gated by its own Kconfig flag (`idf.py menuconfig` → `Optimi Embedded LVGL Compatibility Extensions`) and standalone preprocessor flag (`-DOE_LVGL_EXT_*=0|1`). Disabled extensions are excluded from `CMakeLists.txt` and cost **`0 B` Flash and `0 B` RAM**.

### Measured ESP32-S3 Xtensa ELF Footprint (`xtensa-esp32s3-elf-g++ 14.2.0`, `-O2`)

*Rows 1–4 are object-file sizes from v0.1.0. Rows 5–10 and the total are re-measured for v0.4.0 from the showcase link map (`python -m esp_idf_size --files build/oe_optimi.map`), so they exclude code the linker drops.*

Measured directly via `xtensa-esp32s3-elf-size -t build/esp-idf/oe_lvgl_compat/liboe_lvgl_compat.a`:

| Module / Extension | Kconfig Flag | Object File | Flash (`.text`+`.rodata`) | Static DRAM (`.bss`) | Net Delta vs. Baseline | What It Adds |
| :--- | :--- | :--- | :---: | :---: | :---: | :--- |
| **Core Shim (Baseline, all ext OFF)** | *(always on)* | `oe_lvgl_compat.cpp.obj` | `1,244 B` (`1.21 KB`) | `772 B` (`0.75 KB`) | — | Core widgets, flex, single event slot (`s_lv_cbs[64]`) |
| **1. Multi-Part CSS Style Cascades** | `CONFIG_OE_LVGL_EXT_STYLES` | `oe_lvgl_ext_styles.cpp.obj` | **`1,438 B`** (`1.40 KB`) | **`2,304 B`** (`2.25 KB`) | `+1,438 B` / `+2,304 B` | `lv_style_t` shared style sheets (up to 4/obj), bitmask cascade, `LV_PART_* \| LV_STATE_*` selectors, `lv_obj_add_style`, `lv_obj_remove_style`, `lv_obj_refresh_style` |
| **2. Grid Layout (`LV_LAYOUT_GRID`)** | `CONFIG_OE_LVGL_EXT_GRID` | `oe_lvgl_ext_grid.cpp.obj` | **`1,315 B`** (`1.28 KB`) | **`3,328 B`** (`3.25 KB`) | `+1,315 B` / `+3,328 B` | `lv_obj_set_grid_dsc_array`, `lv_obj_set_grid_cell`, `lv_obj_update_grid_layout`, fixed px + `LV_GRID_FR(x)` fractional tracks, multi-cell spans, `START`/`CENTER`/`END`/`STRETCH` |
| **3. Multi-Event Callbacks (4/widget)** | `CONFIG_OE_LVGL_EXT_MULTI_CB` | `oe_lvgl_ext_multicb.cpp.obj` | **`732 B`** (`0.71 KB`) | **`3,328 B`** (`3.25 KB`) | **`+462 B`** / **`+2,560 B`**\* | Up to 4 simultaneous filtered callbacks per widget + `lv_obj_remove_event_cb` / `lv_obj_remove_event_cb_with_user_data` |
| **4. Media (Canvas + Img + BMP + SVG)** | `CONFIG_OE_LVGL_EXT_MEDIA` | `oe_lvgl_ext_media.cpp.obj` | **`2,715 B`** (`2.65 KB`) | **`49 B`** (`0.05 KB`) | `+2,715 B` / `+49 B` | `oe_lv_canvas_*` (bind/fill/px/rect/line), `oe_lv_img_blit_buf` (any LVGL image descriptor since v0.4), zero-dep 24/32-bit Windows BMP decoder (`oe_bmp_decode_rgb565_be`), compact SVG `M/m/L/l/H/h/V/v/Z/z` vector path rasterizer (`oe_svg_draw_path_buf`) |
| **5. Subjects & Data Binding** | `CONFIG_OE_LVGL_EXT_SUBJECTS` | `oe_lvgl_ext_subjects.cpp.obj` | **`3,204 B`** linked (`3.13 KB`) | **`415 B`** + `1,536 B` PSRAM pool | `+3,204 B` / `+415 B` | LVGL 9 `lv_subject_*` (int/float/pointer/color/string, `previous`), `lv_subject_add_observer(_obj)`, `lv_observer_remove`, `lv_label/slider/arc/bar/dropdown_bind_*`, `lv_obj_bind_checked`, `lv_obj_bind_flag_if_*` / `lv_obj_bind_state_if_*`; per-frame coalescing; `lv_subject_set_*_async()` for other tasks (`CONFIG_OE_LVGL_MAX_OBSERVERS`, default 48) |
| **6. Animations & Timelines** | `CONFIG_OE_LVGL_EXT_ANIM` | `oe_lvgl_ext_anim.cpp.obj` | **`3,746 B`** linked (`3.66 KB`) | **`4 B`** + `46.6 KB` PSRAM (first use) | `+3,746 B` / `+4 B` | LVGL 9 `lv_anim_t` (`init/set_*/start/delete/get`, delay, repeat, playback duration + delay, `completed_cb`), `lv_anim_path_*` + `lv_anim_path_custom_bezier3` (65-point Q15 LUT, ≤ 1/512), `lv_anim_timeline_*` (offsets, start/pause/reverse, `set_progress` scrubbing; `CONFIG_OE_LVGL_TIMELINE_MAX` 4 × `_MAX_ANIMS` 8), `lv_obj_set_x/y` as exec callbacks |
| **7. Translations** | `CONFIG_OE_LVGL_EXT_TRANSLATION` | `oe_lvgl_ext_translation.cpp.obj` | **`1,575 B`** linked (`1.54 KB`) | **`3 B`** + `1,680 B` PSRAM `.bss` | `+1,575 B` / `+3 B` | LVGL 9.4 `lv_translation_add_static` (row-major by tag, NULL-terminated languages/tags), `lv_translation_set_language` / `get_language` / `get_language_index`, `lv_tr` / `lv_translation_get` (falls back to the tag), `lv_label_set_translation_tag`, `LV_EVENT_TRANSLATION_LANGUAGE_CHANGED` (param = language); sorted tag index (`CONFIG_OE_LVGL_TRANSLATION_MAX_TAGS` 256, `_MAX_PACKS` 4); switches matching built-in keyboards. Not provided: `lv_translation_add_dynamic` and its per-string setters. A tag that is in no pack must outlive its label. Check packs with `tools/check_translations.py` (missing glyphs, strings over 63 bytes) |
| **8. Style transitions** | `STYLES` + `ANIM` (`CONFIG_OE_LVGL_TRANSITION_MAX`, 16) | inside `oe_lvgl_ext_styles.cpp.obj` | **≈ `1.5 KB`** linked | **`0 B`** + `256 B` PSRAM | `+1.5 KB` / `+0 B` | `lv_style_transition_dsc_*`, `lv_style_set_transition`, `lv_obj_set_style_transition`: on a state change the listed props animate from the rendered value (RGB888 colour mixing, retarget mid-flight). See SM-13 |
| **9. Gradients** | `CONFIG_OE_UI_GRADIENTS` (an `oe_ui` option) | `oe_ui_grad.cpp.obj` + `oe_lvgl_ext_grad.cpp.obj` | **`12,873 B`** + `447 B` linked (`13.0 KB`) | **`3,081 B`** + `9.5 KB` PSRAM | `+13.0 KB` / `+3,081 B` | Vertical / horizontal / linear / radial / conical gradients with PAD / REPEAT / REFLECT and Bayer dither for cards, buttons, modals and screens. Full-screen dithered: vertical 9.4 ms, linear 9.8 ms, radial 15.9 ms, conical 27.3 ms; banded full repaints add bands behind radial / conical screen backdrops. The DRAM is two row buffers read once per pixel |
| **10. Animated screen loads** | *(always on)* | `oe_ui_screen.cpp.obj` + `oe_co5300` compositors | **`1,505 B`** + `≈ 1.1 KB` linked | **`0 B`** (+48 B in `oe_ui_ctx_t`) | `+2.6 KB` / `+0 B` | `lv_screen_load_anim` / `lv_scr_load_anim`, every `LV_SCREEN_LOAD_ANIM_*` direction, delay, `auto_del`, `LV_EVENT_SCREEN_*`. Needs a second full-height PSRAM surface (`434 KB`) bound with `oe_lvgl_bind_display(front, back)`. Slides `10.43 ms`, fades `14.31 ms` per frame. See SM-14 |
| **Total (`liboe_lvgl_compat.a`, all ON, showcase link)** | All `=y` | All `.obj` files | **`20,391 B` (`19.9 KB`)** | **`499 B`** + `51.0 KB` PSRAM `.bss` | — | Full LVGL v8/v9 compat + every extension + the Phase 2 composites (v0.6 figure; the composites have since moved into `oe_ui` as `oe_ui_compose`, 7.1 KB, and the shim keeps 0.4 KB of wrappers). Most widget shims are inline and land in the calling file. With all of `liboe_ui.a` (`115.6 KB`, every widget and gradients) the UI stack links to **`136.0 KB`**; an app that uses no Phase 2 widget, image or gradient links `47.4 KB` of `oe_ui` |

### Phase 2 Widgets: Linked Only When Used (v0.4.0 showcase link map)

Each Phase 2 widget family lives in its own file, reached through an ops pointer that its `create` function sets, so an app that never creates one links none of its code or pools.

| Widget family | Object file | Flash linked | PSRAM `.bss` | DRAM |
| :--- | :--- | :---: | :---: | :---: |
| `oe_ui` core (always): objects, input, layout, render, the 20 v0.3 widgets, spinner / LED / line, screen loads | `oe_ui_core` + `oe_ui_render` + `oe_ui_widgets` + `oe_ui_screen` | **`47,365 B`** | `0 B` (`oe_ui_ctx_t` is the app's PSRAM allocation) | `20 B` |
| Image, image button (both converters' formats, rotation / zoom / recolor) | `oe_ui_image.cpp.obj` | `33,894 B` | `0 B` | `0 B` |
| Button matrix, spinbox, table | `oe_ui_grid.cpp.obj` | `8,229 B` | `9,064 B` | `0 B` |
| Scale (`lv_scale`, `lv_meter`) | `oe_ui_scale.cpp.obj` + `oe_ui_scale_pool.cpp.obj` | `4,946 B` | `2,336 B` | `4 B` |
| Tileview (and the tabview's pages) | `oe_ui_tile.cpp.obj` | `4,666 B` | `0 B` | `0 B` |
| Roller | `oe_ui_picker.cpp.obj` | `3,658 B` | `6,208 B` | `0 B` |
| `lv_msgbox`, `lv_menu`, `lv_tabview`, `lv_list`: `oe_ui_compose` (shared with oe-studio's native output) plus the shim's thin wrappers | `oe_ui_{msgbox,menu,tabview,list}.cpp.obj` + `oe_lvgl_{msgbox,menu,tabview,list}.cpp.obj` | `7,071 B` + `427 B` | `476 B` | `0 B` |

Measured with `python -m esp_idf_size --files build/oe_optimi.map`. The `oe_ui` core grew from `37.2 KB` (v0.3.0) to `47.4 KB` with the Phase 2 input, banding and widget hooks.

\* *Enabling `CONFIG_OE_LVGL_EXT_MULTI_CB` compiles out the baseline single-slot `s_lv_cbs[64]` (`270 B` Flash, `768 B` DRAM) inside `oe_lvgl_compat.cpp.obj` (`1,244 B → 974 B` Flash; `772 B → 4 B` DRAM), so the true net cost is only `+462 B` Flash and `+2,560 B` DRAM.*

*Since Phase 1 M2 the per-object side tables (`s_lv_cbs`, styles, grid, multi-CB) are tagged `EXT_RAM_BSS_ATTR`. With `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y` (set in `sdkconfig.defaults`) they live in PSRAM: the showcase links all 5 extensions for **403 B** of internal DRAM instead of 9.3 KB. Without that option they stay in DRAM as in the table.*

> **Note on Heavy External Media Codecs (PNG / JPEG / Lottie)**:
> `oe_lvgl_ext_media.cpp` intentionally keeps media decoding lightweight (`2.65 KB` Flash, `49 B` DRAM) by covering Canvas, raw RGB565-BE images, uncompressed 24/32-bit BMP, and compact SVG path rendering directly. If your app also requires compressed PNG, JPEG, or full After Effects Lottie playback, pair the `oe_lv_canvas_bind()` / `oe_lv_img_blit_buf()` output target with a standard standalone C/ESP-IDF codec — note their much larger footprint:
>
> | Optional External Decoder | Recommended Component / Library | Typical ESP32-S3 Flash | Typical Working RAM |
> | :--- | :--- | :---: | :---: |
> | **JPEG** | `espressif/esp_new_jpeg` (ESP-IDF Component Registry) | `~32–45 KB` | `~18–32 KB` (decode scratch) |
> | **PNG** | `pngle` (streaming) or `lodepng` | `~14–30 KB` | `~36 KB` (zlib inflate window) |
> | **Lottie (JSON Vector Anim)** | `rlottie` / `thorvg` | `~180–280 KB` | `~64–128 KB` (exceeds entire `oe_*` SDK!) |

### Quick Usage Snippets

```cpp
// 0. Gradient + press transition (CONFIG_OE_UI_GRADIENTS=y, STYLES + ANIM)
static lv_grad_dsc_t grad;
static const lv_color_t cols[2] = { lv_color_hex(0xFFF3B0), lv_color_hex(0x7C2D12) };
lv_grad_init_stops(&grad, cols, NULL, NULL, 2);
lv_grad_radial_init(&grad, LV_GRAD_CENTER, LV_GRAD_CENTER, LV_GRAD_RIGHT, LV_GRAD_CENTER, LV_GRAD_EXTEND_PAD);
lv_obj_set_style_bg_grad(card, &grad, 0);

static const lv_style_prop_t props[] = { LV_STYLE_BG_COLOR, LV_STYLE_RADIUS, LV_STYLE_PROP_INV };
static lv_style_transition_dsc_t tr;
lv_style_transition_dsc_init(&tr, props, lv_anim_path_ease_out, 260, 0, NULL);
static lv_style_t st, st_pr;
lv_style_init(&st);    lv_style_set_bg_color(&st, lv_color_hex(0x3B82F6));    lv_style_set_radius(&st, 8);
lv_style_init(&st_pr); lv_style_set_bg_color(&st_pr, lv_color_hex(0xEF4444)); lv_style_set_radius(&st_pr, 24);
lv_style_set_transition(&st, &tr);
lv_style_set_transition(&st_pr, &tr);
lv_obj_add_style(btn, &st, LV_STATE_DEFAULT);
lv_obj_add_style(btn, &st_pr, LV_STATE_PRESSED);

// 1. Shared CSS style sheet cascade (CONFIG_OE_LVGL_EXT_STYLES=y)
static lv_style_t s_card, s_checked;
lv_style_init(&s_card);
lv_style_set_bg_color(&s_card, lv_color_hex(0x162230));
lv_style_set_radius(&s_card, 14);
lv_style_init(&s_checked);
lv_style_set_bg_color(&s_checked, lv_color_hex(0x00D1B2));
lv_obj_add_style(btn, &s_card, LV_PART_MAIN);
lv_obj_add_style(btn, &s_checked, LV_PART_MAIN | LV_STATE_CHECKED);

// 2. Grid layout (CONFIG_OE_LVGL_EXT_GRID=y)
static const int32_t cols[] = { LV_GRID_FR(1), LV_GRID_FR(2), LV_GRID_TEMPLATE_LAST };
static const int32_t rows[] = { 48, LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
lv_obj_set_grid_dsc_array(grid, cols, rows);
lv_obj_set_grid_cell(cell, LV_GRID_ALIGN_STRETCH, 0, 1, LV_GRID_ALIGN_CENTER, 0, 1);
lv_obj_update_grid_layout(grid);

// 3. Multiple simultaneous callbacks per widget (CONFIG_OE_LVGL_EXT_MULTI_CB=y)
lv_obj_add_event_cb(btn, on_analytics_cb, LV_EVENT_ALL, &stats);
lv_obj_add_event_cb(btn, on_action_cb,    LV_EVENT_CLICKED, &ctx);
lv_obj_remove_event_cb(btn, on_analytics_cb);

// 4. Canvas, BMP & compact SVG path rasterizer (CONFIG_OE_LVGL_EXT_MEDIA=y)
oe_lv_canvas_t cv;
oe_lv_canvas_bind(&cv, rgb565_be_buf, 128, 128);
oe_lv_canvas_fill_bg(&cv, lv_color_hex(0x0A0F18));
oe_svg_draw_path_buf(rgb565_be_buf, 128, 128, "M16 64 L64 16 L112 64 L64 112 Z", 0, 0, 1.0f, lv_color_hex(0x38BDF8), 2);
```

Verified by host regression tests **`T25`–`T26`** (core shim), **`T31`–`T34`** (styles, grid, multi-CB, media), **`T45`–`T46`** (slot reuse & BMP safety), and **`T53`–`T86`**, **`T88`–`T100`**, **`T102`** (Phase 1, Phase 2 M1–M7, Phase 3 generated C, and Round 2 review regressions) across [tests/test_state_machines.cpp](../tests/test_state_machines.cpp) and [tests/test_render.cpp](../tests/test_render.cpp) (`./tests/run_tests.sh`).
