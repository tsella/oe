# `oe_ui` — Bare-Metal LVGL-Comparable UI/UX Primitive Library

`oe_ui` (`components/oe_ui/`) is a retained-mode, zero-heap-churn UI/UX framework engineered specifically for **60 FPS (`< 16.00 ms`)** and **0-frame idle (`0 SPI bytes`)** on the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C**, providing **26 LVGL-comparable primitives** — complete with **4×4 Ordered Bayer Dithering** and **live Multi-Family Font Selection** — at **`47.4 KB` Flash linked for the core (about 8× smaller than LVGL v8.4; images, grids, scale, tileview and roller each link only when used, `115.6 KB` with all of them and gradients)** and **`0 B` internal DMA SRAM**.

---

## 1. Comparison with LVGL

| Capability | LVGL v8/v9 | `oe_ui` (`optimi_embedded`) |
| :--- | :--- | :--- |
| **Flash footprint** | `~380 KB – 700 KB` | **`47.4 KB`** core (v0.4.0 link map); every widget plus `CONFIG_OE_UI_GRADIENTS`: `115.6 KB`. Per-family sizes in [`LVGL_PORTING.md`](LVGL_PORTING.md#phase-2-widgets-linked-only-when-used-v040-showcase-link-map) |
| **Memory allocation** | Dynamic `lv_malloc` / `lv_free` heap | **Fixed zero-fragmentation pool** (`oe_ui_ctx_t` in PSRAM, `0 B` internal DMA SRAM!) |
| **Idle CPU & SPI traffic** | Periodic `lv_timer_handler` ticks | **True 0-frame idle** (`0` CPU paint, `0` SPI bytes, `80 MHz` DFS + `TP_INT` IRQ wake) |
| **Dirty-region rendering** | Partial invalidation areas | **Iterative transitive fixed-point dirty rects** (`oe_gfx_dirty.h`) + strict widget culling |
| **Ordered Dithering Style** | Manual custom draw hooks | **Built-in 32-bit aligned 4×4 Bayer dithering** (`NONE`, `BAYER4`, `BAYER4_GRAD`) globally or per widget |
| **Live Font Switching** | Per-style rebuild | **1-call `oe_ui_set_default_font()`** across 8 bundled 4-bit AA fonts (`SF Rounded`, `Mono`, `Serif`, `Pixel 1-bit`, `Large 20/26`, tabular numerals) |
| **Layout engine** | Flex & Grid | **Flex Row & Column** built-in (`START`, `CENTER`, `END`, `SPACE_BETWEEN`, `pad`, `gap`) + opt-in **`LV_LAYOUT_GRID`** via [`oe_lvgl_compat`](LVGL_PORTING.md) (`1.28 KB`) |
| **Input & Gesture FSM** | `lv_indev` | **Explicit Pointer Capture FSM (`SM-7`)**: press, click, double-click, long-press, drag-to-scroll handoff, modal/dropdown/keyboard traps (`INV-U1..U7`) |
| **Host unit testing** | Requires SDL/simulator setup | **Zero-dependency C++20 host tests** compiling real `oe_ui_core.cpp`, `oe_ui_widgets.cpp`, `oe_ui_render.cpp` and the Phase 2 widget files in `< 2 s` (`T15`–`T24`, `T37`–`T86`, `T88`–`T100`) |

---

## 2. Widget Catalog (26 Primitives)

| Widget | Constructor | LVGL Equivalent | Highlights |
| :--- | :--- | :--- | :--- |
| **Screen** | `oe_ui_screen_create()` | `lv_obj_create(NULL)` | Root container; supports zero-copy transitions via `oe_ui_render_screen_full()` + `oe_co5300_push_circle_swipe()`. |
| **Card / Container** | `oe_ui_card_create()` | `lv_obj` | Rounded rectangle with border, padding, radius, optional 4×4 Bayer dithering, and Flex Row/Col layout. |
| **Label** | `oe_ui_label_create()` | `lv_label` | 4-bit AA bitmap text (`LEFT`/`CENTER`/`RIGHT`), `oe_ui_label_set_text_fmt()`, inherits live `default_font`. |
| **Button** | `oe_ui_button_create()` | `lv_button` | Tactile press inset/tint feedback, `CLICKED`, `LONG_PRESSED` (`550 ms`), `DOUBLE_CLICKED`, Bayer dither fill. |
| **Switch** | `oe_ui_switch_create()` | `lv_switch` | Critically damped spring-sliding thumb (`OFF ↔ ON`) with color interpolation & `VALUE_CHANGED`. |
| **Checkbox** | `oe_ui_checkbox_create()` | `lv_checkbox` | Rounded check box with anti-aliased checkmark stroke + aligned label (supports Bayer dither fill). |
| **Dropdown** | `oe_ui_dropdown_create()` | `lv_dropdown` | Selectable pill with chevron + top-level dimmed-backdrop popup option list trapping background hits (`INV-U6`). |
| **Text Input** | `oe_ui_text_input_create()` | `lv_textarea` | Editable UTF-8 / RTL / password (`*`) field with auto-detected UAX #9 direction (`OE_TEXT_DIR_AUTO`/`LTR`/`RTL`), left/right caret placement, focus border; automatically opens built-in keyboard on tap. |
| **Multi-Language RTL Keyboard** | `oe_ui_keyboard_create()` | `lv_keyboard` | Round-AMOLED 4-row multi-language keyboard (**`EN` QWERTY**, **`HE` SI-1452 RTL**, **`AR` Mobile RTL** with cursive Arabic shaping + Lam-Alef, **`ES` Latin-Ext**, **`RU` ЙЦУКЕН** + custom `oe_ui_kb_layout_t` hook + `123`/accents), Row 3 live language switcher, UTF-8 multi-byte `DEL`, RTL preview box + caret (`INV-U7`). |
| **Slider** | `oe_ui_slider_create()` | `lv_slider` | Live horizontal touch scrubbing (`min..max`), Bayer-dithered fill bar, glowing knob, `VALUE_CHANGED`. |
| **Radial Arc Dial** | `oe_ui_arc_create()` | `lv_arc` | Circular AMOLED rotary gauge & draggable angle-tracked knob (`start_deg..end_deg`, Bayer mask option). |
| **Progress Bar** | `oe_ui_bar_create()` | `lv_bar` | Smooth spring-eased horizontal level meter (`oe_ui_bar_set_value(..., animate)`). |
| **Rolling Counter** | `oe_ui_roller_create()` | `lv_roller` / odometer | Mechanical per-digit rolling odometer powered by `oe_gfx_draw_rolling_digits()`. |
| **Sparkline Chart** | `oe_ui_chart_create()` | `lv_chart` | Ring-buffer telemetry bar chart (`oe_ui_chart_push()`) with threshold red-line & Bayer gradient bars. |
| **Inertial Scroll** | `oe_ui_scroll_create()` | scrollable `lv_obj` | Clipped vertical viewport with flick velocity (`vy`), exponential decay, rubber-band bounce, and thumb indicator. |
| **Spinner** | `oe_ui_spinner_create()` | `lv_spinner` | Arc segment that stretches and shrinks as it turns (`oe_ui_spinner_set_anim_params(period_ms, arc_deg)`). Animates only while visible on the active screen; each frame repaints just the arc spans its ends swept. |
| **LED** | `oe_ui_led_create()` | `lv_led` | Indicator disc, brightness `0..255` (`OE_UI_LED_BRIGHT_MIN` 80 = off), with a glow blended into the parent's background colour (no framebuffer reads). |
| **Line** | `oe_ui_line_create()` | `lv_line` | AA polyline through caller-owned `oe_ui_point_t` points, width, `y_invert`; sizes itself to its points unless given a size. Thick strokes may extend past the box (`oe_ui_obj_ext()`). |
| **Image** | `oe_ui_image_create()` | `lv_image` / `lv_img` | Draws LVGL 8 / 9 image-converter descriptors straight from flash (RGB565 incl. big-endian, RGB565A8, ARGB8888, RGB888, L8, A1–A8, I1–I8, ...); scale, rotation, pivot (nearest or bilinear), inner align incl. tile / stretch / contain / cover, recolour, opacity. ≈ 28 KB Flash, linked only if used. |
| **Image Button** | `oe_ui_imgbtn_create()` | `lv_imagebutton` | Left + tiled middle + right images per state (released / pressed / disabled, each checked or not) with LVGL's fallback; checkable via `OE_UI_FLAG_CHECKABLE`. |
| **Scale** | `oe_ui_scale_create()` | `lv_scale` / `lv_meter` | Round (inner / outer) and linear (top / bottom / left / right) scales: main line or arc, major / minor ticks, labels (values or a text array), up to 4 value sections with their own colours, and LVGL 8 meter indicators (arc bands, tick colour ranges, line needles). Needle moves repaint only the swept slice. ≈ 7.9 KB Flash, linked only if used. |
| **Roller** | `oe_ui_picker_create()` | `lv_roller` | Option list with a selection band: drag, fling and tap, snapping with a damped spring and one `VALUE_CHANGED` when it rests; visible row count, normal or infinite (wrap-around), RTL options; `LV_PART_SELECTED` band and text colours. ≈ 3.6 KB Flash, linked only if used. |
| **Tileview** | `oe_ui_tileview_create()` | `lv_tileview` / `lv_tabview` content | Full-size tiles on a grid; swipe along allowed directions with snap, flick and rubber band, a press catches it. With a back surface (`oe_ui_set_back_surface()`) each swipe frame is one composite push of the current screen and the incoming tile (`~10.3 ms` full screen). ≈ 4.6 KB Flash, linked only if used. |
| **Button Matrix** | `oe_ui_btnmatrix_create()` | `lv_buttonmatrix` / `lv_btnmatrix` | Grid of text buttons from a label map in one object: width units, hidden / disabled / checkable / one-checked buttons, VALUE_CHANGED with the button id; a press repaints only that button. |
| **Spinbox** | `oe_ui_spinbox_create()` | `lv_spinbox` | Fixed-format number (digits, decimal point, sign) with a highlighted cursor digit; increment / decrement by the cursor's step, rollover, tap a digit to move the cursor. |
| **Table** | `oe_ui_table_create()` | `lv_table` | Rows x columns of copied text cells sized to their content, merged cells, grid lines, tap-to-select; one object for the whole table. |
| **Toast & Modal** | `oe_ui_toast_create()` / `oe_ui_modal_create()` | toast / `lv_msgbox` | Auto-dismissing timed toast pill + dimmed-backdrop modal dialog that traps background pointer hits (`INV-U5`). |

### Composites (`oe_ui_compose.h`)

Built from the primitives above; `oe_lvgl_compat`'s `lv_list` / `lv_msgbox` / `lv_menu` / `lv_tabview` wrap them and oe-studio's native output calls them, so both draw the same pixels. Each reports to the app on its own `on_event` (the part it happened on is the event target); its internal parts carry its handlers.

| Composite | Constructor | LVGL Equivalent | Highlights |
| :--- | :--- | :--- | :--- |
| **List** | `oe_ui_list_create()` | `lv_list` | Scroll of muted text rows and full-width button rows with an optional image icon. |
| **Message Box** | `oe_ui_msgbox_create()` | `lv_msgbox` | Modal over the active screen (or a card in a parent): title and header buttons, word-wrapped text, footer buttons; sizes itself and stays centred; close button; `close_async`. |
| **Menu** | `oe_ui_menu_create()` | `lv_menu` | Header with a back button and the page title over one visible page; pages, sections that fit their rows, separators, page links, an 8-deep history, optional back button on the root page. |
| **Tab View** | `oe_ui_tabview_create()` | `lv_tabview` | Tab bar (top or bottom) over swipeable pages; a tap or swipe reports `VALUE_CHANGED`. |

### LVGL-style properties (`oe_ui_props.h`)

`oe_ui_prop_*` set style properties by part (`OE_UI_PART_*`) and state, sizes with `OE_UI_COORD_PCT()`, anchored alignment, flex, flags and states, and widget settings, with the rules `oe_lvgl_compat` uses for `lv_obj_set_style_*` (a slider's background is its track, a roller's `SELECTED` part is its band, ...). Code generated for the native target uses them, so it matches the shim pixel for pixel.

---

## 3. Dithering & Multi-Family Font APIs

```cpp
// Global or per-widget 4x4 Ordered Bayer Dithering
oe_ui_set_global_dither(ui, OE_UI_DITHER_BAYER4_GRAD); // Vertical halftone gradient
oe_ui_set_dither(ui, card, OE_UI_DITHER_NONE);         // Override single widget to solid

// Live Multi-Family Font Selection (updates all widgets with style.font == NULL)
oe_ui_set_default_font(ui, &oe_font_ui_15);    // SF Compact Rounded 15
oe_ui_set_default_font(ui, &oe_font_mono_15);  // SF Mono 15 (terminal/dither aesthetic)
oe_ui_set_default_font(ui, &oe_font_serif_16); // New York Serif 16
oe_ui_set_default_font(ui, &oe_font_pixel_14); // Crisp 1-bit Pixel 14
oe_ui_set_default_font(ui, &oe_font_ui_20);    // Large SF Rounded 20
```

See **[oe_demos/demos/demo_ui_kit.cpp](../oe_demos/demos/demo_ui_kit.cpp)** (Demo 9 in the carousel) for a complete interactive showcase exercising all 26 primitives, Bayer dithering, and live font switching together.

### Gradient backgrounds (`CONFIG_OE_UI_GRADIENTS`)

Cards, modals, buttons and screens can paint an `oe_ui_grad_t` instead of their solid `bg_color`. The descriptor has the shape of LVGL 9.4's `lv_grad_dsc_t` (up to 4 stops, `VER` / `HOR` / `LINEAR` / `RADIAL` / `CONICAL`, `PAD` / `REPEAT` / `REFLECT` extend). Coordinates are relative to the object, in pixels or `OE_UI_COORD_PCT(p)`.

```cpp
static oe_ui_grad_t g = {
    .stops = { { oe_ui_hex(0xFFF3B0), 255, 0 }, { oe_ui_hex(0x7C2D12), 255, 255 } },
    .stops_count = 2, .dir = OE_UI_GRAD_DIR_RADIAL, .extend = OE_UI_GRAD_EXTEND_PAD, .dither = 1,
    .x0 = OE_UI_COORD_PCT(50), .y0 = OE_UI_COORD_PCT(50), // centre
    .x1 = OE_UI_COORD_PCT(100), .y1 = OE_UI_COORD_PCT(50), // a point on the end circle
};
oe_ui_set_bg_grad(ui, card, &g);  // Not copied: keep it static. NULL = solid again.
// After editing *g in place, call oe_ui_invalidate(ui, card) (same pointer = no change seen).
```

* **Cost**: colours are a 256-entry RGB565 LUT built per paint call; per pixel it is one LUT load (linear), plus a per-row distance or angle buffer for radial and conical, evaluated exactly near the centre and every 8 px further out. Measured full-screen: vertical 9.4 ms, linear 9.8 ms, radial 15.9 ms, conical 27.3 ms (a solid clear is ≈ 7.5 ms). Partial repaints cost in proportion to their area. Banded full repaints add 1 band behind a radial screen backdrop and 2 behind a conical one.
* **Dither** (`dither = 1`): the Bayer offset is applied in LUT-index space and spans one RGB565 step of the finest changing channel, so the dithered average equals the RGB888 colour and a shallow ramp never stays flat for more than 6 px (`T65`).
* `oe_ui_grad_fill_rrect()` paints a descriptor into any surface region, for example to pre-render a static gradient once.
* Footprint: 12.2 KB Flash (linked) and 1,868 B internal DRAM (row buffers) when enabled; 0 B when off.

### Animated screen loads (SM-14)

```cpp
oe_gfx_surface_t front, back;               // Two 466x466 PSRAM surfaces (oe_gfx_surface_alloc)
oe_ui_screen_load_anim(ui, settings_scr, OE_UI_SCR_ANIM_MOVE_LEFT, 300, 0, /*auto_del=*/false);

for (;;) {                                  // Frame loop
    oe_ui_scr_step_t st = oe_ui_screen_trans_step(ui, &front, &back, now_us);
    if (st == OE_UI_SCR_STEP_DONE) std::swap(front, back); // Or oe_ui_invalidate_all(ui)
    if (st != OE_UI_SCR_STEP_IDLE) continue;                // Transition owned this frame
    if (oe_ui_step_and_render(ui, &front, &touch, now_us, dt)) oe_gfx_flush(&front, &rects);
}
```

* Directions and events follow LVGL 9 (`OVER_*`, `MOVE_*`, `FADE_IN/OUT`, `OUT_*`; `SCREEN_UNLOAD_START` → `LOAD_START` → `LOADED` → `UNLOADED`, then `auto_del`). `oe_lvgl_compat`'s `lv_screen_load_anim` + `lv_timer_handler` do all of the above.
* Cost: the new screen is rendered into `back` in budgeted bands (no push), then each frame is one `oe_co5300` composite: **10.4 ms** for slides, **14.3 ms** for fades (interlaced). Both screens are snapshots while it runs, and input is ignored.

---

## 4. State Machine & Memory Discipline Notes
* **Allocate `oe_ui_ctx_t` in PSRAM (`MALLOC_CAP_SPIRAM`)**: Keeping retained widget pools out of internal DRAM preserves `140–167+ KB` of internal DMA-capable SRAM for `oe_co5300`, `oe_es8311`, `oe_wifi`, and Internal-SRAM fluid kernels.
* **Pointer Capture & Overlay Invariants (`SM-7`)**: Documented in [docs/STATE_MACHINES.md](STATE_MACHINES.md) and verified by host regression tests **`T15`–`T24`** (`./tests/run_tests.sh`).
