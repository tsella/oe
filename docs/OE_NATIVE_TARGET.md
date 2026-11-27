# `oe-studio` Native Target — Plan

> Owner decision (2026-11-26): `oe-studio generate` supports two targets, **native `oe_ui`** and **LVGL 9 (`oe_lvgl_compat`)**, and **native is the default**. Baseline: `v0.6.0`.

## 0. Why

The generator emits LVGL 9 calls today (Phase 3 §1.3). That made the output portable to real LVGL and reused the shim's subjects, translations, timelines, screen loads and composites. It also costs:

| Cost of the LVGL target | Native target |
| :--- | :--- |
| `oe_lvgl_compat` linked (≈ 20 KB with the extensions the output needs) | Only `oe_ui` (and the widget files it uses) |
| A 48-slot observer pool, coalesced per frame | Bindings compiled to direct update calls: no pool, no per-frame queue |
| One bound `oe_ui` context per firmware, so a generated app must share the context of any hand-written LVGL screens (the showcase's XML APP lives inside the ui-kit) | Each generated app owns its `oe_ui_ctx_t`, so it can be a demo of its own |
| LVGL event / style indirection per call | Direct `oe_ui_*` calls and style fields |

The LVGL target stays for projects that build against real LVGL or mix generated screens with LVGL code.

## 1. Selecting the Target

* `<oe-project target="native|lvgl">`, overridable with `oe-studio generate --target`. The default is `native`.
* Both targets generate the same public API shape: `<name>_init(ctx)`, page enum, `<name>_go/back/current`, `<name>_play_/stop_<motion>`, `<name>_show_/close_<box>`, and state accessors `<name>_set_<var>()` / `<name>_get_<var>()` (the LVGL target keeps its `lv_subject_t` struct too).
* The preview, checks, studio and MCP work with both targets through the `oe_studio_app` hooks (set / get var, current page, step), so the runner no longer assumes `lv_timer_handler`.

## 2. Native Runtime (generated, per project)

| Feature | Native implementation |
| :--- | :--- |
| State vars | A generated struct of values; `<name>_set_<var>()` stores, then calls the generated update functions of every binding that reads it (known at generation time). Safe from other tasks via a small lock-free set queue drained in the frame hook. |
| Two-way links | `oe_ui_set_event_cb` on VALUE_CHANGED writes the var. |
| Looks | Style fields set directly. State looks (`.pressed`, `.checked`, `.disabled`) are applied by generated handlers on PRESSED / RELEASED / state changes (oe_ui's `on_state_change` hook), restoring the base values. |
| Translations | Generated string tables per language; `<name>_set_language()` re-sets tagged labels and cells. RTL labels follow `oe_ui`'s BiDi. |
| Motions | `oe_ui_anim_start_ex` steps (timeline offsets as delays). |
| Navigation | `oe_ui_screen_load_anim` with the app's back surface. |
| Lists, message boxes, menus, tabviews | Built from `oe_ui` primitives in a small shared component (`oe_ui_compose`: list rows on a scroll, modal box, tileview pages with a tab bar, menu pages with a header and back button), so the native output needs no LVGL shim. |
| Images | `oe_ui_img_dsc_t` descriptors (the same C arrays). |

## 3. Milestones

| # | Milestone | Done when | Status |
| :-: | :--- | :--- | :--- |
| N1 | Target switch, shared API shape, runner hooks for both targets | LVGL output unchanged (goldens identical); `target` validated | Done: LVGL output byte-identical; `oe_ui_props` shared by the shim and native output |
| N2 | Native core: widgets, geometry, looks incl. state looks, events, navigation, motions | Watch example native: checks pass with the same goldens | Done: watch checks 0.000% off the shared goldens (S78); native = LVGL pixels on every page and language (S79) |
| N3 | Native state store and bindings (incl. cross-task sets), translations | Host test like T102 for the native build; 0-frame idle | Done: `T103` (no shim linked); idle frames push nothing |
| N4 | `oe_ui_compose`: list, message box, menu, tabview natively | Fitness example native: checks pass | Done: the shim's four composites moved into `oe_ui` (`oe_ui_compose.h`) and the shim wraps them; fitness checks 0.000% off the goldens natively; `T104`, `T105` |
| N5 | Board: the XML app as its own carousel demo on its own context; frame-time parity; footprint comparison of both targets | `b` sweep 0 slow; docs; release | Done: Demo 20 (`xml-fitness`, serial `\`) runs `fitness_gen.c` on its own PSRAM `oe_ui_ctx_t` with zero `oe_lvgl_compat` dependency; native saves 23.98 KB flash (-77.1%) / 51.6 KB PSRAM vs LVGL shim on `watch.xml` (14.71 KB / -47.3% incl. all 4 `oe_ui_compose` widgets); ESP32-S3 build verified |

Goldens are shared between targets: the same XML must render the same pixels either way (a native-vs-LVGL pixel diff over every example page is part of the S-suite).

## 4. Native Output As Built (N2–N4)

`tools/oe_studio/lib/gen_native.js`; the expression compiler, helpers and preview hooks are shared with the LVGL target (`lib/gen_common.js`), so an expression compiles to the same C on both. Statements are emitted in the LVGL target's order, so both build the same object tree.

| Piece | How it works |
| :--- | :--- |
| API | `<name>_init(ctx, front, back)` takes over the context's delete / state / frame hooks and loads the start page; `<name>_frame(tp, now_us)` runs one frame (page transition, input, animations, render, flush) and returns false when idle; `<name>_front()`, `<name>_set_wake(fn)`, `<name>_go/back/current/page`, `<name>_set_language/language`, `<name>_set_/get_/set_*_async`, `<name>_play_/stop_*`. Callbacks named by `call:` take `const oe_ui_event_t *`. |
| Widgets and properties | `oe_ui_*` constructors with the shim's defaults, and the `oe_ui_prop_*` rules (`oe_ui_props.h`) for every style property, size, alignment, flag, state and widget setting. |
| Looks | Without state variants they are written once. With them, a cascade function writes every entry whose state the object is in, in LVGL precedence order (default, checked, focused, pressed, disabled; within a state, named looks then inline), now and on each state change (`ctx->on_state_change`). The object's `user_data` names its cascade site; handlers are attached with `<name>_on()`, which keeps it. Identical cascades share one function. A button's cascade also drives its text label with the button's state, as LVGL's style inheritance does. Part inputs used inside a cascade are kept per instance (LVGL's local style), in a table sized to the part's instances. Simple gradient props become one `oe_ui_grad_t` per object (stop 0 follows `bg_color`). |
| State and bindings | A struct of values. Each setter clamps, returns if nothing changed, stores, and calls the update function of every binding site that reads the var, from a table of (object, update) slots sized to every page plus one instance of each part (all pages can exist at once). Deleting an object frees its slots. Two-way links write the var from `VALUE_CHANGED`. |
| Cross-task sets | `*_async` stores the value in an atomic slot, sets a flag (release) and calls the wake hook; the frame hook exchanges the flag (acquire) and applies the value through the setter. |
| Translations | `<name>_tr_text[tag][lang]`; tagged labels and table cells are bindings on the language; keyboards switch to the language's layout. RTL text follows `oe_ui`'s BiDi. |
| Motions | One `oe_ui_anim_start_ex` per step: its timeline offset is the delay, the start value is applied at play time (a timeline at progress 0), and `reverse` runs each step backwards from the end (where an LVGL timeline started at progress 0 would finish at once). Bezier easing is a 33-entry Q15 table. |
| Navigation | `oe_ui_screen_load_anim` with the app's back surface; the frame function swaps front and back when a transition completes, as `lv_timer_handler` does. |
| Composites | `oe_ui_list_*`, `oe_ui_msgbox_*`, `oe_ui_menu_*`, `oe_ui_tabview_*` (`oe_ui_compose.h`): one implementation for both targets. Their internal parts carry the composite's handlers and they report to the app on the owner's `on_event` (the part as event target). `ctx->compose_ops` lets the shim route both through its LVGL event tables instead (internal callbacks beside app callbacks, `lv_event_get_target()` = the part). Their state pools are released by a core delete listener (`oe_ui_add_delete_listener`). A menu item with both `page=` and its own `<on>` opens the page from its handler (`oe_ui_menu_load_page`). A message box handle is cleared when the box is deleted, and a page change closes it. |

## 5. Footprint & Architecture Comparison (N5)

Measured on ESP32-S3 (`xtensa-esp32s3-elf-gcc -O2`, `xtensa-esp32s3-elf-size -A`, ESP-IDF v5.5.6) comparing the LVGL 9 target (`watch/gen/watch_gen.c` + `oe_lvgl_compat`) against the native `oe_ui` target (`watch/gen_native/watch_gen.c`, `fitness/gen_native/fitness_gen.c`, and `oe_ui_compose`). Both targets share `oe_ui` core + `oe_ui_props` (`3,025 B` flash, `0 B` RAM).

### Per-Unit Object Sizes (Bytes)

| Unit | `.text` | `.rodata` | `.data` | DRAM `.bss` | PSRAM `.ext_ram.bss` | Total Flash |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| `watch/gen/watch_gen.c` (LVGL target) | 4,393 | 244 | 80 | 533 | 0 | 4,717 |
| `watch/gen_native/watch_gen.c` (Native) | 6,822 | 278 | 4 | 280 | 0 | 7,104 |
| `fitness/gen_native/fitness_gen.c` (Native) | 7,463 | 342 | 4 | 278 | 0 | 7,809 |
| `demo_xml_fitness.cpp` (Demo 20 wrapper) | 837 | 198 | 0 | 298 | 112,536 | 1,035 |
| `oe_lvgl_compat` (14 objs, LVGL shim) | 26,218 | 152 | 0 | 549 | 51,600 | 26,370 |
| `oe_ui_compose` (list/msgbox/menu/tabview) | 9,258 | 11 | 0 | 0 | 476 | 9,269 |

### End-to-End Comparison (App + Required Runtime Beyond `oe_ui` Core + `oe_ui_props`)

| Configuration | Flash (`.text+.rodata+.data`) | DRAM `.bss` | PSRAM `.ext_ram.bss` | Delta vs LVGL Target |
| :--- | ---: | ---: | ---: | :--- |
| **LVGL target** (`watch_gen.c` + `oe_lvgl_compat`) | 31,087 B | 1,082 B | 51,600 B | baseline |
| **Native target** (`watch_gen.c`, no composites) | 7,104 B | 280 B | 0 B | **-23,983 B (-77.1%) flash**, **-802 B (-74.1%) DRAM**, **-51,600 B (-100%) PSRAM** |
| **Native target** (`watch_gen.c` + all 4 `oe_ui_compose`) | 16,373 B | 280 B | 476 B | **-14,714 B (-47.3%) flash**, **-802 B (-74.1%) DRAM**, **-51,124 B (-99.1%) PSRAM** |
| **Native target** (`fitness_gen.c` + all 4 `oe_ui_compose`) | 17,078 B | 278 B | 476 B | **-14,009 B (-45.1%) flash**, **-804 B (-74.3%) DRAM**, **-51,124 B (-99.1%) PSRAM** |

### Standalone Board Integration (Demo 20: `xml-fitness`)

* Registered as Demo 20 (`g_demo_xml_fitness`, id `xml-fitness`, serial shortcut `\`) in `main/demos/demo_xml_fitness.cpp` (`OE_DEMO_COUNT 20`).
* Owns its own `EXT_RAM_BSS_ATTR oe_ui_ctx_t` (`112,536 B` in Octal PSRAM) and lazily allocated PSRAM back surface — completely decoupled from `demo_ui_kit` and with **zero `oe_lvgl_compat` headers or symbols**.
* Drives `fitness_frame(tp, now_us)` directly for 0-frame idle when untouched, animated `today <-> settings` page transitions, and live `en <-> he` BiDi RTL language switching on `BOOT`.
