# `ws_ui` — Bare-Metal LVGL-Comparable UI/UX Primitive Library

`ws_ui` (`components/ws_ui/`) is a retained-mode, zero-heap-churn UI/UX framework engineered specifically for **60 FPS (`< 16.00 ms`)** and **0-frame idle (`0 SPI bytes`)** on the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C**, providing **15 LVGL-comparable primitives** — complete with **4×4 Ordered Bayer Dithering** and **live Multi-Family Font Selection** — at **~5% of LVGL's flash footprint** (`~24 KB` vs `450+ KB`).

---

## 1. Comparison with LVGL

| Capability | LVGL v9 | `ws_ui` (`ws-optimi`) |
| :--- | :--- | :--- |
| **Flash footprint** | `~450 KB – 700 KB` | **`~24 KB`** (`libws_ui.a`) |
| **Memory allocation** | Dynamic `lv_malloc` / `lv_free` heap | **Fixed zero-fragmentation pool** (`ws_ui_ctx_t` in PSRAM, `0 B` internal DMA SRAM!) |
| **Idle CPU & SPI traffic** | Periodic `lv_timer_handler` ticks | **True 0-frame idle** (`0` CPU paint, `0` SPI bytes when dirty tracker & springs settle) |
| **Dirty-region rendering** | Partial invalidation areas | **Iterative transitive fixed-point dirty rects** (`ws_gfx_dirty.h`) + strict widget culling |
| **Ordered Dithering Style** | Manual custom draw hooks | **Built-in 32-bit aligned 4×4 Bayer dithering** (`NONE`, `BAYER4`, `BAYER4_GRAD`) globally or per widget |
| **Live Font Switching** | Per-style rebuild | **1-call `ws_ui_set_default_font()`** across 8 bundled 4-bit AA fonts (`SF Rounded`, `Mono`, `Serif`, `Pixel 1-bit`, `Large 20/26`, tabular numerals) |
| **Layout engine** | Flex & Grid | **Flex Row & Column** (`START`, `CENTER`, `END`, `SPACE_BETWEEN`, `pad`, `gap`) |
| **Input & Gesture FSM** | `lv_indev` | **Explicit Pointer Capture FSM (`SM-7`)**: press, click, double-click, long-press, drag-to-scroll handoff, modal/dropdown/keyboard traps (`INV-U1..U7`) |
| **Host unit testing** | Requires SDL/simulator setup | **Zero-dependency C++20 host tests** compiling real `ws_ui_core.cpp` + `ws_ui_widgets.cpp` in `< 1 s` (`T15`–`T24`) |

---

## 2. Widget Catalog (15 Primitives)

| Widget | Constructor | LVGL Equivalent | Highlights |
| :--- | :--- | :--- | :--- |
| **Screen** | `ws_ui_screen_create()` | `lv_obj_create(NULL)` | Root container; supports zero-copy transitions via `ws_ui_render_screen_full()` + `ws_co5300_push_circle_swipe()`. |
| **Card / Container** | `ws_ui_card_create()` | `lv_obj` | Rounded rectangle with border, padding, radius, optional 4×4 Bayer dithering, and Flex Row/Col layout. |
| **Label** | `ws_ui_label_create()` | `lv_label` | 4-bit AA bitmap text (`LEFT`/`CENTER`/`RIGHT`), `ws_ui_label_set_text_fmt()`, inherits live `default_font`. |
| **Button** | `ws_ui_button_create()` | `lv_button` | Tactile press inset/tint feedback, `CLICKED`, `LONG_PRESSED` (`550 ms`), `DOUBLE_CLICKED`, Bayer dither fill. |
| **Switch** | `ws_ui_switch_create()` | `lv_switch` | Critically damped spring-sliding thumb (`OFF ↔ ON`) with color interpolation & `VALUE_CHANGED`. |
| **Checkbox** | `ws_ui_checkbox_create()` | `lv_checkbox` | Rounded check box with anti-aliased checkmark stroke + aligned label (supports Bayer dither fill). |
| **Dropdown** | `ws_ui_dropdown_create()` | `lv_dropdown` | Selectable pill with chevron + top-level dimmed-backdrop popup option list trapping background hits (`INV-U6`). |
| **Text Input** | `ws_ui_text_input_create()` | `lv_textarea` | Editable text / password (`*`) field with placeholder, caret, focus border; automatically opens built-in keyboard on tap. |
| **QWERTY Keyboard** | `ws_ui_keyboard_create()` | `lv_keyboard` | Round-AMOLED 4-row `QWERTY` + `123`/symbols overlay with preview input box positioned cleanly above keys (`y=92..140`) and `< 3 ms` partial dirty-rect keystrokes (`INV-U7`). |
| **Slider** | `ws_ui_slider_create()` | `lv_slider` | Live horizontal touch scrubbing (`min..max`), Bayer-dithered fill bar, glowing knob, `VALUE_CHANGED`. |
| **Radial Arc Dial** | `ws_ui_arc_create()` | `lv_arc` | Circular AMOLED rotary gauge & draggable angle-tracked knob (`start_deg..end_deg`, Bayer mask option). |
| **Progress Bar** | `ws_ui_bar_create()` | `lv_bar` | Smooth spring-eased horizontal level meter (`ws_ui_bar_set_value(..., animate)`). |
| **Rolling Counter** | `ws_ui_roller_create()` | `lv_roller` / odometer | Mechanical per-digit rolling odometer powered by `ws_gfx_draw_rolling_digits()`. |
| **Sparkline Chart** | `ws_ui_chart_create()` | `lv_chart` | Ring-buffer telemetry bar chart (`ws_ui_chart_push()`) with threshold red-line & Bayer gradient bars. |
| **Inertial Scroll** | `ws_ui_scroll_create()` | scrollable `lv_obj` | Clipped vertical viewport with flick velocity (`vy`), exponential decay, rubber-band bounce, and thumb indicator. |
| **Toast & Modal** | `ws_ui_toast_create()` / `ws_ui_modal_create()` | toast / `lv_msgbox` | Auto-dismissing timed toast pill + dimmed-backdrop modal dialog that traps background pointer hits (`INV-U5`). |

---

## 3. Dithering & Multi-Family Font APIs

```cpp
// Global or per-widget 4x4 Ordered Bayer Dithering
ws_ui_set_global_dither(ui, WS_UI_DITHER_BAYER4_GRAD); // Vertical halftone gradient
ws_ui_set_dither(ui, card, WS_UI_DITHER_NONE);         // Override single widget to solid

// Live Multi-Family Font Selection (updates all widgets with style.font == NULL)
ws_ui_set_default_font(ui, &ws_font_ui_15);    // SF Compact Rounded 15
ws_ui_set_default_font(ui, &ws_font_mono_15);  // SF Mono 15 (terminal/dither aesthetic)
ws_ui_set_default_font(ui, &ws_font_serif_16); // New York Serif 16
ws_ui_set_default_font(ui, &ws_font_pixel_14); // Crisp 1-bit Pixel 14
ws_ui_set_default_font(ui, &ws_font_ui_20);    // Large SF Rounded 20
```

See **[main/demos/demo_ui_kit.cpp](../main/demos/demo_ui_kit.cpp)** (Demo 9 in the carousel) for a complete interactive showcase exercising all 15 primitives, Bayer dithering, and live font switching together.

---

## 4. State Machine & Memory Discipline Notes
* **Allocate `ws_ui_ctx_t` in PSRAM (`MALLOC_CAP_SPIRAM`)**: Keeping retained widget pools out of internal DRAM preserves `140–167+ KB` of internal DMA-capable SRAM for `ws_co5300`, `ws_es8311`, `ws_wifi`, and Internal-SRAM fluid kernels.
* **Pointer Capture & Overlay Invariants (`SM-7`)**: Documented in [docs/STATE_MACHINES.md](STATE_MACHINES.md) and verified by host regression tests **`T15`–`T24`** (`./tests/run_tests.sh`).
