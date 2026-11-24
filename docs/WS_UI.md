# `ws_ui` — Bare-Metal LVGL-Comparable UI/UX Primitive Library

`ws_ui` (`components/ws_ui/`) is a retained-mode, zero-heap-churn UI/UX framework engineered specifically for **60 FPS (`< 16.00 ms`)** and **0-frame idle (`0 SPI bytes`)** on the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C**, providing LVGL-comparable primitives at **~5% of LVGL's flash footprint** (`~20 KB` vs `450+ KB`).

---

## 1. Comparison with LVGL

| Capability | LVGL v9 | `ws_ui` (`ws-optimi`) |
| :--- | :--- | :--- |
| **Flash footprint** | `~450 KB – 700 KB` | **`~20 KB`** (`libws_ui.a`) |
| **Memory allocation** | Dynamic `lv_malloc` / `lv_free` heap | **Fixed zero-fragmentation pool** (`ws_ui_ctx_t` in PSRAM, 0 internal DMA SRAM used!) |
| **Idle CPU & SPI traffic** | Periodic `lv_timer_handler` ticks | **True 0-frame idle** (`0` CPU paint, `0` SPI bytes when dirty tracker & springs settle) |
| **Dirty-region rendering** | Partial invalidation areas | **Iterative transitive fixed-point dirty rects** (`ws_gfx_dirty.h`) + strict widget culling |
| **Display driver path** | `lv_display_flush_cb` + `rounder_cb` | Direct 80 MHz CO5300 ping-pong QSPI DMA (`ws_co5300`) |
| **Layout engine** | Flex & Grid | **Flex Row & Column** (`START`, `CENTER`, `END`, `SPACE_BETWEEN`, `pad`, `gap`) |
| **Input & Gesture FSM** | `lv_indev` | **Explicit Pointer Capture FSM (`SM-7`)**: press, click, double-click, long-press, drag-to-scroll handoff, modal trap (`INV-U1..U5`) |
| **Animations** | `lv_anim_t` | **Property tweens + critically damped widget springs** (switch thumb, progress bar, odometer roller, inertial scroll + rubber-band edge bounce) |
| **Host unit testing** | Requires SDL/simulator setup | **Zero-dependency C++20 host tests** compiling real `ws_ui_core.cpp` + `ws_ui_widgets.cpp` in `< 1 s` (`T15`–`T20`) |

---

## 2. Widget Catalog (12 Primitives)

| Widget | Constructor | LVGL Equivalent | Highlights |
| :--- | :--- | :--- | :--- |
| **Screen** | `ws_ui_screen_create()` | `lv_obj_create(NULL)` | Root container; supports zero-copy transitions via `ws_ui_render_screen_full()` + `ws_co5300_push_circle_swipe()`. |
| **Card / Container** | `ws_ui_card_create()` | `lv_obj` | Rounded rectangle with border, padding, radius, and optional Flex Row/Col layout. |
| **Label** | `ws_ui_label_create()` | `lv_label` | 4-bit AA bitmap text (`LEFT`/`CENTER`/`RIGHT`), `ws_ui_label_set_text_fmt()`, auto dirty invalidation. |
| **Button** | `ws_ui_button_create()` | `lv_button` | Tactile press inset/tint feedback, `CLICKED`, `LONG_PRESSED` (`550 ms`), `DOUBLE_CLICKED`. |
| **Switch** | `ws_ui_switch_create()` | `lv_switch` | Critically damped spring-sliding thumb (`OFF ↔ ON`) with color interpolation & `VALUE_CHANGED`. |
| **Checkbox** | `ws_ui_checkbox_create()` | `lv_checkbox` | Rounded check box with anti-aliased checkmark stroke + aligned label. |
| **Slider** | `ws_ui_slider_create()` | `lv_slider` | Live horizontal touch scrubbing (`min..max`), fill bar, glowing knob, `VALUE_CHANGED`. |
| **Radial Arc Dial** | `ws_ui_arc_create()` | `lv_arc` | Circular AMOLED rotary gauge & draggable angle-tracked knob (`start_deg..end_deg`, rounded caps). |
| **Progress Bar** | `ws_ui_bar_create()` | `lv_bar` | Smooth spring-eased horizontal level meter (`ws_ui_bar_set_value(..., animate)`). |
| **Rolling Counter** | `ws_ui_roller_create()` | `lv_roller` / odometer | Mechanical per-digit rolling odometer powered by `ws_gfx_draw_rolling_digits()`. |
| **Sparkline Chart** | `ws_ui_chart_create()` | `lv_chart` | Ring-buffer telemetry bar chart (`ws_ui_chart_push()`) with configurable red-line threshold. |
| **Inertial Scroll** | `ws_ui_scroll_create()` | scrollable `lv_obj` | Clipped vertical viewport with flick velocity (`vy`), exponential decay, rubber-band bounce, and thumb indicator. |
| **Toast & Modal** | `ws_ui_toast_create()` / `ws_ui_modal_create()` | toast / `lv_msgbox` | Auto-dismissing timed toast pill + dimmed-backdrop modal dialog that traps background pointer hits (`INV-U5`). |

---

## 3. Minimal Usage Example

```cpp
// Allocate context in 8 MB Octal PSRAM (0 bytes of internal DMA SRAM consumed!)
ws_ui_ctx_t *ui = (ws_ui_ctx_t *)heap_caps_calloc(1, sizeof(ws_ui_ctx_t), MALLOC_CAP_SPIRAM);
ws_ui_ctx_init(ui, WS_DISP_W, WS_DISP_H);

ws_ui_obj_t *scr  = ws_ui_screen_create(ui);
ws_ui_obj_t *card = ws_ui_card_create(ui, scr, 300, 180);
ws_ui_set_pos(ui, card, 83, 143);
ws_ui_set_layout(ui, card, WS_UI_LAYOUT_FLEX_COL, WS_UI_ALIGN_CENTER, WS_UI_ALIGN_CENTER, 12);

ws_ui_obj_t *lbl = ws_ui_label_create(ui, card, "BRIGHTNESS");
ws_ui_obj_t *sl  = ws_ui_slider_create(ui, card, 260, 0, 100, 80);
ws_ui_obj_t *sw  = ws_ui_switch_create(ui, card, true);
ws_ui_set_event_cb(sl, on_brightness_cb, NULL);

ws_ui_screen_load(ui, scr);

// Main 60 FPS loop (0 SPI bytes pushed when idle!)
if (ws_ui_step_and_render(ui, &fb, &touch, now_us, dt_s)) {
    int rects = 0;
    ws_gfx_flush(&fb, &rects);
}
```

See **[main/demos/demo_ui_kit.cpp](../main/demos/demo_ui_kit.cpp)** (Demo 9 in the carousel) for a complete interactive showcase exercising all 12 primitives together.

---

## 4. State Machine & Memory Discipline Notes
* **Allocate `ws_ui_ctx_t` in PSRAM (`MALLOC_CAP_SPIRAM`)**: Keeping large retained widget pools out of internal DRAM preserves `> 200 KB` of internal DMA-capable SRAM for `ws_co5300` ping-pong buffers, `ws_es8311` I²S DMA, and `ws_wifi`.
* **Pointer Capture Invariants (`SM-7`)**: Documented in [docs/STATE_MACHINES.md](STATE_MACHINES.md) and verified by host regression tests **`T15`–`T20`** (`./tests/run_tests.sh`).
