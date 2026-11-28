# Changelog

All notable changes to `optimi_embedded` (`oe` / `oe_*`) are documented in this file.
Versioning follows [Semantic Versioning](https://semver.org/).

## [Unreleased]

---

## [0.8.0] — Multi-Board HAL, Full Hardware Driver Suite, OE-Studio 3.9× Speedup & MCP Guides (2026-11-28)

### Added
* **Multi-Board Architecture & HAL (`boards/`, `components/oe_board`, `components/oe_hal`, `tools/gen_board.py`)**:
  * JSON Schema (`boards/board.schema.json`), reference board metadata (`boards/waveshare_esp32s3_touch_amoled_175/board.yaml`, `baseline.json`, `sdkconfig.board`, `partitions.csv`), CI rectangular probe board (`boards/ci_probe_rect/`), and `boards/host_sim/`.
  * Build-time generator (`tools/gen_board.py`) emitting `oe_board_config.h`, `variants.inc`, driver-selected `OE_BOARD_REQUIRES`, and per-board Markdown docs.
  * `oe_board` component with Kconfig board selection (`-DOE_BOARD=<id>` + out-of-tree `OE_BOARD_CUSTOM` / `OE_BOARD_DIR`), `CONFIG_OE_DISP_ROTATION`, and SM-17 bring-up FSM (`INV-BD1..INV-BD5`, `T119`–`T120`).
  * `oe_hal` header-only role interfaces (`oe_disp.h`, `oe_hal.h`, `oe_power_ops_t`, `oe_mem.h`), `oe_gfx_geom.h` compile-time geometry helpers, board-supplied IMU mount, Wi-Fi RF limits, shape-aware `oe_disp_push_frame_*` aliases, and touch rotation mapping.
  * ESP-IDF v6.1 dual compatibility alongside ESP-IDF v5.5+.
* **Hardware Driver Capabilities & Interactive `hw_test` Suite (`boards/waveshare_esp32s3_touch_amoled_175/hw_test/`)**:
  * **`oe_secure_store`** (SM-18 encrypted-only hardware-backed NVS store, `T121`, `T131`).
  * **`oe_ble`**: 13 opt-in BLE 5.0 capabilities (HID media/kbd/mouse, Passkey pairing, DIS, CTS, Find Me, 2M PHY/DLE, Coded PHY, Apple AMS/ANCS, Central GATT client, Wi-Fi provisioning, BLE OTA, iBeacon & BTHome v2; `docs/BLE_CAPABILITIES.md`, `T123`).
  * **`oe_wifi`**: SoftAP with connected-client count & HTTP status responder, ESP-NOW, power-save mode, and sleep/disconnect (`T130`, `T136`).
  * **`oe_qmi8658` / `oe_cst9217` / `oe_axp2101` / `oe_co5300` / `oe_es8311` / `oe_es7210` / `oe_btn` / `oe_pcf85063` / `oe_ext_io`**: hardware pedometer, tap/motion & self-test, 2-finger multi-touch/pinch/palm, NTC TS ADC/WDT/CHGLED, invert/MADCTL mirror/smooth dimming/TE scanline, live DRC/HPF/ALC/mic loopback, button gesture FSM, RTC offset/CLKOUT, and ADC2 reads (`T124`–`T138`).
  * Standalone OE-Studio-driven `hw_test` firmware with `selftest` and silicon driver micro-benchmarks (`bench`).
* **75 Phosphor Fill Symbols & `<symbol>` Widget**: Embedded 75 MIT Phosphor Fill `OE_SYMBOL_*` icons (+ 62 `LV_SYMBOL_*` aliases) in `oe_font_ui_15/20/26`, plus OE-Studio `<symbol>` widget and icon picker (`S109`, `T122`).
* **Onboarding & MCP Documentation**: Added root [`GETTING_STARTED.md`](GETTING_STARTED.md) (hardware sourcing, 5-minute setup, Studio with or without AI MCP, one-click USB flashing) and [`docs/OE_STUDIO_MCP.md`](docs/OE_STUDIO_MCP.md) (copy-paste configs for Claude Code, Cursor, VS Code, Windsurf, Antigravity, Claude Desktop, and Codex CLI), and updated `CONTRIBUTING.md` for multi-board development.

### Changed & Optimized
* **OE-Studio 3.9× Faster Preview & Test Pipeline**: Split host preview archives into size-independent `liboe_common.a` (21 TUs) + size-dependent `liboe_size.a` (10 TUs) with cross-process locking, inlined preview stubs, `(mtimeMs, size)` hash memoization, LRU cache pruning, bit-identical `Uint32Array(65536)` RGB565→RGBA32 LUT (12.9× faster), zlib level-1 PNG encoding, and `--rects-only` interact fast path (`npm test` `12.83 s` → `3.31 s` across 121 tests).
* **Direct USB Hardware Flashing (`Workspace.flash`)**: Rewrote `stageFlashRunner()` to stage real `OE_BOARD` + `partitions.csv` + `sdkconfig.defaults`/`sdkconfig.board` + `oe_board_init()` in-memory without dirtying workspace `gen/` directories, with ESP-IDF Python venv stamp auto-clean (`.idf-env.stamp`) and process-group abort (`~21 s` warm incremental flash on ESP32-S3).
* **Hardened XML, Expressions, Codegen, Server, MCP, Web IDE & `oe_xml_rt`**: Strict XML 1.0 `Char`/`CharRef` validation, bounded expression depth (`MAX_EXPR_DEPTH=64`), LP64/ILP32 `%x`/`%u` parity, GCC 14 `-Werror=bidi-chars` octal escapes, event-depth modal close guard (`*_in_ev`), multi-hop screen transition leak fix (`T119`), `oe_xml_rt` picker/align/meta-skip/64-op VM fixes (`T120`), SHA-256 token compare, `Sec-Fetch-Site` guard, MCP notification silence, and 12 new regression/security/fuzz suites (`S110`–`S121`).
* **Verification**: **261 / 261** automated tests passing (**121** OE-Studio tests + **140** ASan+UBSan C++ host tests), verified end-to-end on physical Waveshare ESP32-S3-Touch-AMOLED-1.75C silicon.

---

## [0.7.0] — Native Target Default, OE-Studio Pro UX & Revision Tracking (2026-11-27)

### Added
* **`oe-studio` native target ([`OE_NATIVE_TARGET.md`](docs/OE_NATIVE_TARGET.md))**: `generate --target native` (now the default target) writes C that calls `oe_ui` directly, with no LVGL shim. Direct bindings, atomic `*_async` sets with a wake hook, look cascades, translations, and motions as `oe_ui` animations. Shared goldens across native and LVGL targets (S74–S79).
* **`oe_ui_props` & `oe_ui_compose`**: Native `oe_ui` list, message box, menu, and tabview composites shared with `oe_lvgl_compat`; host native app suite `T103`–`T105`.
* **OE-Studio Interactive Play Mode & Target Toggle**: Interactive Play mode with slider/arc/dropdown/roller/spinbox pointer drag & tap simulation, disabled editing controls while playing, and an interactive **Native | LVGL** segmented toggle.
* **Automatic Form-Factor Reflow with Container-Aware Text Fitting**: Changing board/panel dimensions offers a single-step undoable reflow that scales geometry, border radii, flow rows, `<use>` part slots, font sizes, and label wrap widths to fit every container.
* **Design Tokens, Looks, Components & Strings Authoring**: Inline RGB color picker on color tokens, `+ Add` dialogs for Tokens/Looks/Components, `+ Add String`, `+ Add Language`, CSV/JSON string import, `Set primary` language action, and Split-view secondary language selector.
* **Action Stack History, Settings Modal & XML Revision Tracking**: Interactive Action Stack (`POST /api/jump`), **⚙ Settings** modal (auto-opened on first launch when no developer identity is set) with Developer Identity (`author`, `updated-by`, `updated-at` XML stamping + `.oe-history/` attribution), Workspace XML Revisions table (`GET/POST /api/settings`), `studio-version` XML compatibility tagging, and brand version display (`v0.7.0`).
* **SIL OFL 1.1 Fonts & Club Dancer Rotoscope**: Replaced system fonts with SHA-256-verified permissive SIL OFL 1.1 fonts (Rubik, Noto Sans Arabic, JetBrains Mono, Noto Serif) documented in `THIRD_PARTY_LICENSES.md`, added `dance_roto_data.h` (336 frames), and added MIT SPDX license headers across all source files.

### Changed
* Restructured repository layout: moved `tools/oe_studio/` → `oe_studio/` and renamed `main/` → `oe_demos/`.
* The `oe_lvgl_compat` composites cost 7.1 KB in `oe_ui` plus 0.4 KB of wrappers (6.3 KB in the shim before).
* The generators share one expression compiler and helper set (`oe_studio/lib/gen_common.js`); LVGL output is byte-identical.

### Fixed
* 15 audited OE-Studio bugs including Play-mode dropdown/roller array options, `lv_tick_set_cb` in flashed LVGL firmware, `align`-anchored reflow clamping, ID-first JSON string import classification, strict identifier/language validation, drag release flushing, and preview/thumbnail race guards.

---

## [0.6.0] — UI Tests & the Complete `oe` Dialect (2026-11-26)

Declarative UI checks drive generated screens through the real renderer and input path and compare them with golden images, in CI, from the studio and over MCP. The dialect gains charts, menus, message boxes, colour state with bound looks, translated table cells, part slots and flavors, and shared include files. Host suites 102/102 (plus ASan + UBSan), 71 studio S-tests, 4 example checks with 8 goldens, and `b` sweep 18/18 with 0 slow. The XML APP still loads at 9.99 ms per frame. Existing code and XML need no changes.

### Added
* **Declarative UI tests & visual golden checks**: check files (`tests/*.check.xml`) tap, hold, drag, wait, set state and switch language on the real renderer and input path with a simulated clock. They check state vars, widget text, values, visibility and the current page, and compare snapshots with golden PNGs (tolerance and per-channel threshold; failures write actual and diff images). Tools: `oe-studio test` (one file or `--all`, `--update`), `oe-studio compare`, and `oe-studio preview --watch`. The studio runs a project's checks on its unsaved working copy (`POST /api/test`, MCP `run_tests`). The watch example ships two checks and three goldens, which CI runs. S55–S63.
* **`oe` XML: the dialect is complete**:
  * Colour state vars and `#RRGGBB` literals in expressions.
  * `{expressions}` on a widget's colour, opacity and size look properties.
  * Charts (`<series values push>`), drill-down menus (pages, sections, separators, widget items, page links), and message boxes (`show:` / `close:`, closed when the page changes).
  * `@string` table cells that follow the language.
  * Part slots (`<hole/>`) and flavors.
  * `<include>` files for shared themes, strings and parts.
  * A new example, `examples/oe_xml/fitness` (with `examples/oe_xml/shared/theme.xml`), has two checks and five goldens.
  * The shim gains `lv_chart_add_series`, `lv_color_eq` and `lv_color_to_u32` (LVGL 9).
  * S64–S68.
* **Studio editor**: snap-to-grid (4–20 px; drags and arrow keys snap, and the grid is drawn), a per-board canvas (a board list or a custom size and shape; it writes `<panel board w h shape>`, and the preview renders at that size), and images (upload a PNG to `assets/`, then drag it onto the screen to place an `<image>`). New: `GET /api/boards`, `POST /api/assets`, `GET /api/asset`, and the MCP tools `add_image` and `boards`. S69–S72.

### Fixed
* **CI was failing**: `node --test` needed a glob on Node 22, and UBSan on Linux flagged a `memcmp` of an empty vector in `T101`.
* **The studio outline came from the include-merged tree**: edits by path could miss or hit the wrong element in projects that use `<include>`. The analyzer now expands includes on a copy.
* **Golden images were ignored by git** (`*.png`), so CI created them on every run instead of comparing. They are now tracked.

---

## [0.5.0] — `oe` XML, Screen Studio & MCP Server (2026-11-26)

Screens can now be designed instead of hand-coded. Projects are written in [`oe` XML](docs/OE_XML.md), our own dialect. `oe-studio` (Node ≥ 20, no packages) checks a project, generates plain C from it, and previews pages with the real renderer on the host. It also serves a web studio for screens and page flows, with versioned saves, and offers the same operations to agents over an HTTP API and an MCP server. A watch app built from XML runs in the showcase (ui-kit card 14, **XML APP**): its screen loads are 9.99 ms per frame, matching the hand-written 10.43 ms, with 0 slow frames and 0-frame idle. Host suites 102/102 (plus ASan + UBSan), 57 studio S-tests, and `b` sweep 18/18 with 0 slow. Existing code needs no changes.

### Added
* **On-board XML app showcase**: the generated watch example runs inside the ui-kit's context (**XML APP** on card 14, BOOT to leave, serial `[` to step through open / settings / back / close). The ui-kit's `[SCR]` lines time each load. `USAGE_GUIDE.md` §22 shows the workflow; `AGENTS.md` and `README.md` point to the new docs.
* **`oe` XML dialect & validator**: the dialect v1 reference ([`docs/OE_XML.md`](docs/OE_XML.md)) and the `oe-studio` toolchain (Node ≥ 20, no npm dependencies). `oe-studio validate` checks a project: a strict XML parser that refuses DOCTYPE and entity expansion, attribute types, `$values`, looks with `part.prop.state` selectors, state vars and links, typed `{expressions}`, event actions, motions, parts, translations, PNG assets confined to the project, and a lint for widgets that reach past the round panel's edge. Diagnostics are `file:line:col`. 21 S-tests (including fuzzing) run in CI. Example project `examples/oe_xml/watch/`.
* **XML → C generator**: `oe-studio generate` turns a project into plain C (`<name>_gen.c/.h`, plus `<name>_events.c` stubs that are written once and only appended to). It covers pages created on demand or kept, navigation with history and reverse animations, state vars, two-way links, expression bindings, named looks, per-widget looks, translations, motions, parts as functions, and PNG assets as `RGB565_SWAPPED` / `RGB565A8` C arrays. Output is deterministic and has no undefined behaviour (`/` and `%` by zero give 0; products are computed in 64 bits). Host test `T102` runs the generated watch example through `lv_timer_handler`; S22–S31 check freshness, compile an every-widget project with `-Werror`, and fuzz the PNG decoder. New shim getter `oe_lvgl_get_front_surface()`.
* **Host preview renderer**: `oe-studio preview` renders a page as a PNG with the real `oe_ui` / `oe_gfx` / `oe_lvgl_compat` code on the host, running the app as the board does, with language and state-var overrides. It also writes each object's screen rectangle mapped to its XML `line:col`, and object-pool use (a full pool now gets a warning instead of silently missing widgets). The runtime build is cached. New checks: more than 16 children in one parent is an error (`OE_UI_MAX_CHILDREN` drops the rest), and text in the digit-only 44 / 48 px font that it cannot draw gets a warning. Generated buttons create their label after their looks, so the label gets the styled text colour. S32–S37.
* **Studio HTTP/SSE server & workspace versioning**: `oe-studio serve <dir>` adds a workspace of projects with in-memory working copies (revisions, undo / redo), versioned saves (`.oe-history/<file>/<n>.xml`, atomic writes, refused when another process saved first), history, diff and restore, plus structured edits (set / add / replace / remove / move by id, page, path or the `line:col` a preview reports). It serves a token-protected JSON API on `127.0.0.1` with Host and Origin checks and server-sent change events, so several clients see each other's edits. Reference: [`docs/OE_STUDIO.md`](docs/OE_STUDIO.md). S38–S47.
* **Web Studio IDE**: the browser UI `oe-studio serve` opens. It shows the selected page as the board renders it, with selectable outlines (drag, arrow-key nudge, delete), a widget palette, an attribute inspector, a flow graph of pages drawn as real-render thumbnails (drag between pages to add a `go:` action), the XML source, version history with diffs and restore, a problems list, a language switch, save and export. Other clients' edits appear live. Concurrent previews of a new project share one build (S37b, S48).
* **MCP server**: `oe-studio mcp <dir>` exposes the studio as MCP tools over stdio: list, create and read projects; the dialect reference and schema; edit, undo and redo; validate; preview (the real render as an image, with object rectangles); save, history, diff and restore; generate. When a studio is serving the same workspace, calls go through it and the agent's edits appear in the browser live. S49–S54.

---

## [0.4.0] — Extended `oe_ui` Widget Library (2026-11-26)

New `oe_ui` widget families with LVGL 8 and 9 shims: spinner, LED, line, image and image button (both converters' C arrays), scale and meter, roller, list, msgbox, menu, tileview, tabview (swipes are composite pushes, 10.3 ms full screen), button matrix, spinbox and table. `oe_ui` expands from 20 to 26 types. Each family links only when you create one: the always-linked `oe_ui` core is 47.4 KB and the whole stack with everything is 136 KB (sizes in `docs/LVGL_PORTING.md`). Host suite 101/101 (plus ASan + UBSan); on-board `b` sweep 18/18 demos with 0 slow frames. Existing code needs no changes, except the `lv_img_dsc_t` layout under `CONFIG_OE_LVGL_EXT_MEDIA` (below).

### Added
* `USAGE_GUIDE.md` §21: settings screens with roller, scale, button matrix, spinbox, table and msgbox (LVGL 9 and LVGL 8 forms, compile-checked). `LVGL_PORTING.md` per-family size table for the optional widgets, measured from the v0.4.0 link map.
* **Grid widgets (button matrix, spinbox, table)**: `oe_ui` button matrix (`oe_ui_btnmatrix_*`: map rows, width units, hidden / disabled / checkable / checked / click-trigger controls, one-checked radio mode, slide across keys), spinbox (`oe_ui_spinbox_*`: digit format with a decimal point, range, step, rollover, cursor digit highlight, tap to move the cursor) and table (`oe_ui_table_*`: content-sized columns, merged cells, text crop, cell selection). Each repaints only the key or cell that changed. LVGL 9 `lv_buttonmatrix_*`, `lv_spinbox_*`, `lv_table_*` and the LVGL 8 `lv_btnmatrix_*` names (control bits translated) in the shim; `LV_PART_ITEMS` colours. ≈ 8.2 KB Flash + 9 KB PSRAM pools, 0 B DRAM, linked only when used. `oe-ui-kit` card 15 (serial `;`); host tests `T98`–`T100`. The showcase raises `CONFIG_OE_UI_MAX_OBJECTS` to 256.
* **Navigation widgets (tileview & tabview)**: `oe_ui` tileview (`oe_ui_tileview_*`, SM-17): swipe between full-size tiles along allowed directions with snap, flick, rubber band and catch. With a back surface (`oe_ui_set_back_surface`, bound by `oe_lvgl_bind_display`) every swipe frame is one composite push of the screen and the incoming tile (10.26 ms full screen, 3.34 ms for a tabview page area), however busy the pages are. LVGL 8 / 9 `lv_tileview_*` and `lv_tabview_*` (tab bar + swipeable scrollable pages). ≈ 6.2 KB Flash, linked only when used. `oe-ui-kit` card 14 and a full-screen TILES screen (serial `z`); host tests `T96`–`T97`.
* **Composite widgets (list, msgbox, menu)**: `lv_list` (text and button rows, image icons), `lv_msgbox` (LVGL 9 builders, the LVGL 8 one-call form, modal over the screen with wrapped text, close / async close, active button) and `lv_menu` (pages with history and back button, sections, separators, load-page events, root back button), built from existing widgets: ≈ 4.8 KB Flash in three files, each linked only when used. New shim plumbing: internal handlers for shim-built parts (`oe_lvgl_set_internal_cb`), delete listeners, `lv_event_get_current_target`, `lv_event_send`. `oe-ui-kit` card 13 (serial `u`); host tests `T94`–`T95`. The showcase raises `CONFIG_OE_UI_MAX_OBJECTS` to 192.
* **Roller widget**: `oe_ui` roller (`oe_ui_picker_*`) with LVGL 8 / 9 `lv_roller_*`: drag, fling and tap with a spring snap (state machine SM-16), visible row count, normal and infinite modes, `LV_PART_SELECTED` band and text colours, `lv_obj_set_style_text_line_space`, and `lv_roller_bind_value` in the subjects extension. A roller inside a scroll container owns its vertical drags. 3.6 KB Flash + 6.2 KB PSRAM pool, linked only when a roller is created. `oe-ui-kit` card 12 (serial `o`); host tests `T91`–`T93`.
* **Scale & meter widgets**: `oe_ui` scale widget (round inner / outer and four linear modes; ticks, labels, sections, meter indicators) with LVGL 9 `lv_scale_*` (incl. sections, `lv_scale_section_set_style`, line and image needles) and LVGL 8 `lv_meter_*` (arcs, scale lines, line / image needles, indicator values) on top. Needle and arc value changes repaint only the swept slice. New style properties `line_*`, `arc_*` and `length` (`lv_style_set_*`, `lv_obj_set_style_*`, per scale part). ≈ 7.9 KB Flash, linked only when a scale is created. `oe-ui-kit` card 11 (serial `y`); host tests `T88`–`T90`. The showcase raises `CONFIG_OE_UI_MAX_OBJECTS` to 144.

### Fixed
* **Slow frames on gradient-filled cards and tiles**: full-repaint bands only counted the screen's own gradient, so radial / conical gradient children made bands take up to 17.6 ms. Bands now include them (max 13.9 ms on the TILES screen). BLACKMAGIC #33.
* **Slow frames under a modal**: a full repaint behind a visible modal (its dimmed backdrop is a PSRAM read-modify-write of every pixel) took up to 29.4 ms per band. Bands now include that cost and shrink (max 12.5 ms on the ui-kit). `T94`, BLACKMAGIC #32.
* **BOOT / PWR buttons missed presses** (regression from the Round 2 review, `R2-P1-7`): the button ISR read the pin level at its first edge, mid-bounce, so a press could be dropped or the state left "down", swallowing the next press. Replaced by the debounce FSM SM-15 (`oe_btn_fsm.h`): the press edge latches at once, the release is confirmed after 30 ms of quiet with the pin up, and the idle loop polls every 10 ms while a release is pending (`oe_btn_settling()`). Host test `T87`.

### Demos
* **`dot-cube-zoom` BURST SPHERE rebuilt** (demo 17, serial `h`, tap / `BOOT` or serial `!` for the mode):
  * 3,456 shaded bobs morph cube → sphere → torus on a seamless 12 s loop: travelling ripples, a staggered detonation every 4 s with comet tails, two shockwave rings and a flash, an overshooting snap into the next shape, depth fog, cycling cosine palettes, camera roll and dolly punch.
  * The engine (`main/demos/dot_burst.h`) projects the next frame on a core-1 worker. Core 0 counting-sorts the sprites into strips that match the CO5300 stream bands; the band callback draws a 4-pixel-granular radial background and branch-free sprite spans.
  * Silicon: **11.42 ms** avg / **13.49 ms** max over 2,646 frames, 0 slow (the old burst loop: 4,056 flat dots). Mode switches are slow-frame free.
  * Credits now name the inspiration, Kefrens' *Desert Dream* (Amiga 500, 1993), in the demo source, `README.md` and `docs/DEMOS.md`.
  * New: `tools/dot_burst_video.cpp` (host MP4 / stills / contact sheet), host test `T101`, serial `!` (`BOOT` emulation for any demo) and `@` (dot-cube timing split), and BLACKMAGIC #35–#39.
* **`neon-fluid` replaces `smoke-imu`** (demo 11, serial `a`): fixed-point Navier-Stokes with a 44×44 velocity grid and a 66×66 dye grid, vorticity confinement, the round screen as the container wall, per-cell bloom and specular glints, streamed into the DMA bands. Drag to paint; tilt is gravity (the heavier dyed fluid pours and pools, 1,024 particles rise as bubbles); shake to splash; BOOT for NEON / LIQUID METAL / INK. The simulation runs on core 1 while core 0 renders and streams: 12.55 ms avg, 14.81 ms max, 0 slow. The engine (`main/demos/fluid_sim.h`) is portable: `tools/fluid_video.cpp` renders it to MP4 on the host.
* `BLACKMAGIC.md`: a measured log of performance tricks and pitfalls; `AGENTS.md` asks every change to keep it current.

### Changed
* `lv_label_create` in a flex row makes a content-sized, start-aligned label (LVGL's default) instead of a centred 180 px box. Buttons honour a `text_align` other than centre, inset by `pad_x`.

### Changed (breaking, `CONFIG_OE_LVGL_EXT_MEDIA`)
* `lv_img_dsc_t` is now LVGL's own layout (shared with `lv_image_dsc_t`) instead of the old `{ w, h, data_rgb565_be, color_key_black }` struct, so converter output compiles unchanged. `oe_lv_img_blit_buf()` accepts any supported descriptor.

### Changed
* `oe-ui-kit` starts with dithering off, matching the `oe_ui` default; the switch, the style dropdown and BOOT turn it on. The showcase raises `CONFIG_OE_UI_MAX_OBJECTS` to 128.
* **Cost-aware banding** (`INV-U9`): a full-repaint band shrinks until its pixels plus a surcharge for transformed images fit one band, so costly content spreads over more frames (`T81`). Found when a band holding a rotating image took 16.9 ms.

### Added
* **Image & image-button widgets**: `oe_ui` image and image-button widgets drawing LVGL 8 and 9 image-converter C arrays straight from flash (RGB565 incl. big-endian, RGB565A8, ARGB8565, RGB888, ARGB8888, XRGB8888, L8, AL88, A1–A8, I1–I8; premultiplied alpha), with scale, rotation and pivot (nearest or bilinear), inner align (incl. tile, stretch, contain, cover), offset, recolour and opacity. ≈ 28 KB Flash, linked only when an image is created.
  * `oe_lvgl_compat`: `lv_image_*` and `lv_img_*` (LVGL 9 centres, LVGL 8 tiles a larger box), `lv_imagebutton_*` / `lv_imgbtn_*`, `lv_image_dsc_t` / `lv_img_dsc_t`, `LV_IMAGE_DECLARE` / `LV_IMG_DECLARE`, `LV_COLOR_FORMAT_*` / `LV_IMG_CF_*`, `image_*` / `img_*` style setters, `LV_OBJ_FLAG_CHECKABLE` on any widget, `lv_image_set_blend_mode` (NORMAL only), and an `include/lvgl/lvgl.h` forwarder for the converters' default include.
  * `oe-ui-kit` card 10 (IMAGE + IMAGEBUTTON): serial `x` spins the planet, `q` times the painter. Assets from `tools/gen_demo_images.py`.
  * `[SLOW_FRAME]` lines now report the pushed pixels and the time until the push.
  * Host tests `T78`–`T81`; the render suite compiles two converter-shaped C files (`tests/assets/`).
* **Small widgets (spinner, LED, line)**:
  * `oe_ui` spinner (`oe_ui_spinner_create`, `oe_ui_spinner_set_anim_params`): a stretching arc segment that animates only while visible on the active screen and repaints only the arc spans its ends swept each frame.
  * `oe_ui` LED (`oe_ui_led_create`, `oe_ui_led_set_brightness`) with a glow blended into the parent background, and line (`oe_ui_line_create`, `set_points`, `set_width`, `set_y_invert`), an AA polyline through caller-owned points that sizes itself to them.
  * `oe_lvgl_compat`: `lv_spinner_create` (LVGL 9 one-argument and LVGL 8 three-argument forms), `lv_spinner_set_anim_params`, `lv_led_*`, `lv_line_*`, `lv_point_t` / `lv_point_precise_t`, `lv_obj_set_style_arc_width/color/rounded`, `lv_obj_set_style_line_width/color/rounded`, `lv_obj_has_flag`.
  * `oe-ui-kit` card 9 (SPINNER + LED + LINE): LOAD shows a spinner for 2 s, then steps the LEDs and returns to 0-frame idle; serial `v`.
  * Host tests `T73`–`T76`.

### Fixed
* Resizing any widget in place (same position) did not repaint its new area until something else did (`T79`).
* The `oe-ui-kit` crashed at boot when the object pool ran out (a NULL modal child); it now skips missing objects.
* **Line, arc, LED & spinner rendering polish** (`T77`): `lv_obj_set_style_line_rounded(false)` gives flat line ends (new `oe_gfx_draw_line_aa_caps`), `lv_obj_set_style_arc_rounded` is honoured per part on arcs and spinners (it was ignored), the LED glow blends over gradient and image backgrounds instead of assuming a solid parent colour, and a spinner scrolled out of its viewport no longer keeps the frame loop awake.
* Small updates during a banded repaint (a spinner while the kit scrolls) were painted beside the band, and the flush merged both into one rect taller than a band: 5 frames of up to 17.5 ms on the board. They now join the band cycle (`T76`).

---

## [0.3.1] — Faster Partial Updates & Three-Way Benchmark (2026-11-25)

Performance fixes found by the new `bench/` suite. Existing code needs no changes; `oe_ui_invalidate_value()` is a new optional helper. Host suite 72/72 (plus ASan + UBSan); on-board `b` sweep 18/18 demos with 0 slow frames.

### Fixed
* **Large partial `oe_ui` updates no longer blow the 16 ms budget** (found by the new `bench/` scroll scene). Moving a tall container dirtied most of the screen as rectangles, which were painted in one 25 ms frame. Through `oe_ui_step_and_render()`, dirty sets larger than one band's pixels are now banded over their bounding region like a full repaint. Board: the scroll scene went from 25.07 ms / 193 slow frames to 8.41 ms avg, 11.30 ms max, 0 slow; `b` sweep 18/18 demos 0 slow. Host test `T71`.
* **Continuous full invalidation no longer starves the bottom rows.** A full invalidation during a banded repaint restarted it from the top, so a screen invalidated every frame only ever repainted its first band. Areas that become dirty above the current band now wait for the next cycle.

### Changed
* **Slider, arc and bar value changes redraw only what changed** (as LVGL does): the knob strip, the bar's fill end, or the swept arc plus its centre number and start cap, via the new `oe_ui_invalidate_value()`. Used by the value setters, touch drags and the bar spring. Bench widgets scene: 7.66 → 2.10 ms per frame (35.3 → 6.3 kpx pushed), now 3× faster than LVGL 8.4 on the same driver. Host test `T72`; the FSM host suite now links `oe_fonts.c`.

### Added
* `tools/gen_bench_chart.py`: renders the three-way benchmark as light and dark SVGs for `README.md`.
* `bench/`: a three-way UI benchmark (stock Waveshare BSP + LVGL 8.4, LVGL 8.4 on `oe_co5300`, and `oe_lvgl_compat` + `oe_ui`) running the same LVGL scenes; method and results in `bench/README.md`.

---

## [0.3.0] — Subjects, Animations, Translations, Gradients & Animated Screens (2026-11-25)

New public API in `oe_ui`, `oe_co5300` and `oe_lvgl_compat` (minor bump). All runtime features pass the host suite (70/70, plus ASan + UBSan) and the on-board `b` sweep with 0 slow frames.

### Docs
* `USAGE_GUIDE.md` recipes §15–§19: subjects, animations and timelines, runtime translations (incl. RTL), gradients with style transitions, and animated screen loads (LVGL API and native `oe_ui` loop). The snippets are compile-checked against the v0.3.0 headers.
* `LVGL_PORTING.md` footprint table re-measured from the v0.3.0 link map, with a new row for animated screen loads. `OE_UI.md` and `README.md` sizes updated (`liboe_ui.a` 37.2 KB, 49.4 KB with gradients; `liboe_lvgl_compat.a` 11.4 KB with every extension).

### Added
* **Core animation engine & tick driver**:
  * `oe_ui_anim_start_ex()`: integer `exec` animations with delay, repeat (incl. infinite), playback, `done_cb` and LVGL replace semantics.
  * Q15 easing paths: linear, ease in/out/in-out, overshoot, bounce, step.
  * `oe_ui_anim_stop()`, `oe_ui_anim_active_count()`.
  * `ctx->on_frame` hook.
  * `CONFIG_OE_UI_MAX_ANIMS` (default 32).
  * `oe_lvgl_compat`: `lv_tick_inc`, `lv_tick_set_cb`, `lv_tick_get`, `lv_tick_elaps`, `lv_timer_handler` / `lv_task_handler`, `oe_lvgl_bind_display()`, `oe_lvgl_feed_touch()`.
  * Host test `T53`.
* **`oe-ui-kit` Easing Lab** (card 5): on-device showcase of the animation engine, with 7 easing curves, staggered delays, playback, repeats and `done_cb` completion, returning to 0-frame idle (`1.4 ms` avg frames). Serial key `l` plays it hands-free.
* **Subjects & data binding** (`CONFIG_OE_LVGL_EXT_SUBJECTS`):
  * LVGL 9 `lv_subject_*` for int, float, pointer, color and string subjects (caller buffers), with `get_previous_*`, `lv_subject_notify` and `lv_subject_deinit`.
  * Observers: `lv_subject_add_observer(_obj)`, `lv_observer_remove`, `lv_obj_remove_from_subject`, `lv_observer_get_target_obj` / `get_user_data`, from a fixed PSRAM pool (`CONFIG_OE_LVGL_MAX_OBSERVERS`, default 48).
  * Binders: `lv_label_bind_text` (rolls digits on a ROLLER), `lv_slider/arc/dropdown_bind_value` and `lv_obj_bind_checked` (two-way), `lv_bar_bind_value`, `lv_obj_bind_flag_if_*` and `lv_obj_bind_state_if_*`.
  * Notifications are coalesced to once per frame with the final value. `lv_subject_set_*_async()` takes sets from other tasks through a lock-free queue.
  * New invariants SM-10 `INV-S1`..`INV-S4`; host tests `T55`–`T58`.
  * `oe-ui-kit` card 3: slider, dial, label and odometer share one `brightness` subject; the bar shows live battery % from the telemetry task. Still idles at 0 frames.
* **Animations & timelines** (`CONFIG_OE_LVGL_EXT_ANIM`):
  * LVGL 9 `lv_anim_t`: `lv_anim_init`, `lv_anim_set_*` (values, duration, delay, repeat count/delay, playback duration/delay, path, `completed_cb`, user data, bezier params; v8 aliases), `lv_anim_start` (same var + exec_cb replaces), `lv_anim_delete`, `lv_anim_delete_all`, `lv_anim_get`, `lv_anim_count_running`.
  * Paths `lv_anim_path_linear/ease_in/ease_out/ease_in_out/overshoot/bounce/step` and `lv_anim_path_custom_bezier3` (65-point Q15 LUT along the curve parameter, ≤ 1/512 error, no per-frame divide); custom LVGL path callbacks also work.
  * Timelines: `lv_anim_timeline_create/add/start/pause/set_reverse/get_reverse/set_progress/get_progress/get_playtime/delete`, plus `lv_anim_timeline_is_running` (oe extension).
  * `lv_obj_set_x` / `lv_obj_set_y` as real functions usable as exec callbacks.
  * New SM-11 invariants `INV-N1`..`INV-N3`; host tests `T59`–`T62`.
  * `oe-ui-kit` card 6 **Timeline**: four chips on staggered offsets with overshoot, ease-out, bezier and bounce paths; scrub slider, PLAY and REVERSE; serial key `t`.

* **Translations** (`CONFIG_OE_LVGL_EXT_TRANSLATION`):
  * LVGL 9.4 `lv_translation_add_static()`, `lv_translation_set_language()` / `get_language()`, `lv_tr()` with tag fallback, `lv_label_set_translation_tag()` and `LV_EVENT_TRANSLATION_LANGUAGE_CHANGED`. A language switch re-resolves only tagged labels and switches matching built-in keyboards. 1,587 B Flash, 3 B DRAM.
  * `OE_UI_TEXT_AUTO` text alignment (left for LTR, right for RTL); `LV_TEXT_ALIGN_AUTO` maps to it.
  * `lv_obj_send_event()` and `lv_event_get_param()` in the core shim.
  * `tools/check_translations.py`: lists translation glyphs missing from the UI fonts and strings over 63 bytes. It runs in CI.
  * oe-ui-kit card 7 (LANGUAGE): EN/HE/AR/RU buttons; serial `r` steps to the next language.
* **Style transitions & gradients**:
  * `CONFIG_OE_UI_GRADIENTS` (`oe_ui`): `oe_ui_grad_t` (LVGL 9.4 `lv_grad_dsc_t` shape: up to 4 stops; vertical, horizontal, linear, radial, conical; PAD / REPEAT / REFLECT) for cards, modals, buttons and screen backdrops via `oe_ui_set_bg_grad()`, plus `oe_ui_grad_fill_rrect()` for any surface. 4×4 Bayer dither in LUT-index space (mean-exact, flat runs ≤ 6 px). Full-screen dithered: vertical 9.4 ms, linear 9.8 ms, radial 15.9 ms, conical 27.3 ms. Banded full repaints use one more band behind a radial screen backdrop and two more behind a conical one. 12.2 KB Flash (linked), 1,868 B DRAM.
  * `oe_lvgl_compat`: `lv_grad_*` init functions, `LV_GRAD_*` positions, `lv_obj_set_style_bg_grad`, the `bg_grad_color` / `bg_grad_dir` / `bg_main_stop` / `bg_grad_stop` props (stop 0 follows `bg_color`) and their `lv_style_set_*` forms; `LV_PCT` / `lv_pct` (gradient coordinates and `lv_obj_set_size`).
  * Style transitions (`STYLES` + `ANIM`): `lv_style_transition_dsc_t`, `lv_style_transition_dsc_init`, `lv_style_set_transition`, `lv_obj_set_style_transition`, `lv_style_prop_t` ids. Radius, bg colour/opa, border width/colour and text colour animate from the rendered value on state changes and retarget mid-flight (`CONFIG_OE_LVGL_TRANSITION_MAX`, default 16). New SM-13 `INV-X1`..`INV-X3`.
  * Host tests `T63`–`T65`.
  * oe-ui-kit card 8 (GRADIENTS + TRANSITIONS); serial `k` benchmarks every gradient kind full-screen and cycles the screen backdrop.
* **Animated screen loads**:
  * `oe_ui_screen_load_anim()` + `oe_ui_screen_trans_step()` (SM-14, `INV-SL1`..`SL3`): LVGL 9 directions (`OVER_*`, `MOVE_*`, `FADE_IN/OUT`, `OUT_*`), delay, `auto_del` and the 4 screen events, with the new screen rendered into a back surface in budgeted bands and one composite push per frame. Slides 10.43 ms per frame, fades 14.31 ms (interlaced), 0 slow frames.
  * `oe_co5300_push_circle_compose()` (two offset layers over black) and `oe_co5300_push_circle_crossfade()` (with an even/odd band mask), built on the header-only row compositors in `oe_co5300_compose.h`.
  * `oe_lvgl_compat`: `lv_screen_load_anim` / `lv_scr_load_anim`, `LV_SCREEN_LOAD_ANIM_*` and `LV_SCR_LOAD_ANIM_*`, `LV_EVENT_SCREEN_*`; `lv_timer_handler` drives transitions and swaps the bound surfaces. `oe_ui_send_event()` in the core.
  * Host tests `T69`–`T70`; oe-ui-kit second screen, serial `w`.
### Fixed
* Truncated label, button and checkbox text no longer splits a UTF-8 sequence.
* **Full-screen `oe_ui` repaints no longer blow the 16 ms budget**: a full invalidation through `oe_ui_step_and_render()` is painted as `OE_UI_FULL_REPAINT_BANDS` (3) horizontal bands on consecutive frames. In the UI kit that cuts the worst frame from 29.6 ms to 11.9 ms, with pixel-identical output (`T54`). Added `oe_ui_render_budgeted()`, `oe_ui_render_pending()` and `oe_ui_render_complete()`; `oe_ui_render()` is still one-shot. Demos restore their chrome per repainted region via `demo_draw_chrome_clipped()`.
* **BOOT (and -1.75C PWR) button no longer reports a press on release** (regression from v0.2.1's wake ISRs). Release contact bounce produced fresh falling edges more than 30 ms after the press, and the ISR latch could also double up with the polled edge. The ISR is now a both-edge debounced press/release FSM that latches only RELEASED -> DOWN; when it is enabled it is the only press source, and it resyncs to the pin after light-sleep wake.
* **False `[SLOW_FRAME]` on `rgb-cube` after the benchmark sweep.** The `[BENCH_SUMMARY]` table was printed inside the last demo's frame, so about 3 ms of log output was counted as render time (around 16.4 ms). The summary now prints after the frame is timed, and two board sweeps show 0 slow frames.

### Changed
* `oe_ui_style_t`: the unused `bg_grad_color` / `has_grad` fields are replaced by `const oe_ui_grad_t *grad`.
* `lv_obj_add_state()` / `lv_obj_clear_state()` now call the state hook, so state styles re-cascade on programmatic changes as they do in LVGL.
* Showcase: `CONFIG_OE_UI_MAX_OBJECTS` 96 → 112 (card 8 needs 11 objects; the kit had used all 96).
* `oe_ui_step_and_render()` now runs the `on_frame` hook **after** input and animations (right before render), so whatever they change is delivered and drawn in the same frame.
* **Split `AGENTS.md`**: it is now the integration guide for firmware built on the `oe_*` components (component picks, init order, hardware rules, 60 FPS app rules). The SDK-maintainer mandate, state-machine discipline and verification workflow moved to `docs/DEVELOPING.md`, which `CLAUDE.md` also loads.
* New `oe_ui_ctx_t::on_value_change` hook, fired for every user-driven `OE_UI_EV_VALUE_CHANGED` before the widget's own `on_event`. Two-way binders use it instead of the widget's event slot.
* `oe_lvgl_compat` per-object side tables are tagged `EXT_RAM_BSS_ATTR`; with `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y` (now in `sdkconfig.defaults`) the showcase's compat layer uses 403 B of internal DRAM instead of 9.3 KB.
* `oe_ui` anim engine: exec anims may have no target object, take a context-aware `path_ex`, and support a separate playback duration and delay; `oe_ui_ctx_t::now_us` holds the latest frame clock.
* `OE_UI_MAX_OBJECTS` is now `CONFIG_OE_UI_MAX_OBJECTS` (default 64); the showcase sets 96 for the sixth UI-kit card.
* `oe_ui_step_and_render()` also returns `true` while animations or `on_frame` work are pending (for example an animation still in its delay), and `false` only when fully idle.

---

## [0.2.1] — Code Review Completion, RGB Cube Demo & 3×3 Shaders (2026-11-24)

### Changed
* `oe_ui_data_t` widget payloads share a union keyed by type (560 → 240 B per object on host); type-specific setters ignore other widget types (P2-1).
* `oe_power` Kconfig moved into the component; `OE_LVGL_EXT_*` now default to `n` (the showcase enables them in `sdkconfig.defaults`) (P2-3).
* Shader LUTs are compile-time constants (−1,536 B DRAM); `oe_shader_math_init()` is a no-op (P2-6).
* 1 Hz PMIC / Wi-Fi polling moved to a background task; one shared chrome overlay replaces two private 434 KB surfaces (P2-4, P2-5).
* **Higher-resolution shaders**: `oe_shader` gains a `.scale = 3` path (3×3 px cells, 156×156 grid, exact partial-cell handling at arbitrary band offsets). `shader-tunnel` and `shader-metaballs` now render at 3×3 instead of 4×4, which is 2.25× more shaded cells (`12.64 / 15.22 ms` and `12.86 / 15.47 ms` avg/max, `0` slow frames over ~1,400-frame soaks). 2×2 measured `21.3 ms`, over budget. `shader-voronoi` stays at 4×4 (3×3 measured `18.6 ms`). Demo constants are now scale-parametric (`SH_SCALE`).

### Added
* **Async audio worker**: `oe_es8311_async_stream()`, `oe_es8311_async_pcm()`, `oe_es8311_stop()` and `oe_es8311_is_busy()` on one persistent Core 0 task with per-chunk abort; demos no longer spawn audio tasks (P2-7).
* **Board config structs**: `oe_co5300_cfg_t`, `oe_cst9217_cfg_t`, `oe_es8311_cfg_t` with `*_init_cfg()` and Waveshare default macros; `oe_shader_render_stream_ex()` with chrome bands as parameters (P2-2).
* **Button wake ISRs**: `oe_btn_enable_wake_isr()` latches BOOT / PWR presses and calls an ISR hook, so short taps are never missed while idle (P2-5).
* `oe_co5300_set_stream_capture()`: stream demos now swipe out (and wake) with their live frame (P2-4).
* `oe_qmi8658_is_active()`; host render suite `T48`–`T52`; GitHub Actions CI.
* **Demo 18 `rgb-cube` — RGB565 Palette Cube**: a spinning RGB color-space cube whose white corner is carved back and forth. Every one of the panel's 65,536 colors streams to the AMOLED each sweep, with a live distinct-color census badge. It uses an affine per-face fixed-point raster, painter's order without a z-buffer, and bounding-box `push_rect_stream` (`10.76 ms` avg / `13.78 ms` max, `0` slow frames in the `b` sweep). Serial key `j`.

### Fixed
* `oe_wifi_init()` no longer aborts on errors; it propagates them and rolls back (P1-5).
* `oe_qmi8658` retries after a transient probe failure and only records an IMU gate change once the chip acknowledges it; `oe_power` re-asserts the gate (P1-9).
* `oe_co5300` idle-mode flag is only touched under the display mutex, and CS is released after a mid-burst DMA queue failure (P1-9).
* `demo_bytebeat` scope index is atomic; `demo_sandspiel` handles a failed PSRAM allocation (P1-9).
* `oe_shader` 2×2 path no longer skips chrome on row 417.

---

## [0.2.0] — Multi-Language RTL Text & Code Review Hardening (2026-11-24)

### Added
* **Unicode text stack (`oe_gfx` + `oe_text_bidi.h`)**: 16-bit glyph codepoints with Latin-Ext, Cyrillic, Hebrew and Arabic coverage in the bundled 4-bit AA fonts, automatic fallback to the multi-script UI font, UTF-8 helpers, UAX #9-style BiDi visual reordering (digits, mirrored brackets) and Arabic contextual shaping with Lam-Alef ligatures (`oe_gfx_draw_text_dir`, `oe_gfx_text_width_dir`).
* **Multi-language keyboard (`oe_ui`)**: `EN` QWERTY, `HE` SI-1452 (RTL), `AR` mobile (RTL), `ES` Latin-Ext and `RU` ЙЦУКЕН layouts with a Row 3 language switcher, language masks, custom `oe_ui_kb_layout_t` layouts, UTF-8-aware `DEL`, and RTL-aware text input / caret placement (`oe_ui_set_text_dir`).
* `oe_ui_card_set_image()` (canvas/image blit inside cards), `ctx->on_delete` / `ctx->on_state_change` hooks, `oe_ui_notify_state()`.
* Clipped primitives `oe_gfx_draw_line_aa_clipped`, `oe_gfx_draw_arc_aa_clipped`, `oe_gfx_draw_rolling_digits_clipped`.
* `oe_power_wants_wifi_sleep()`; `oe_pmic_status_t.valid`; `OE_TP_READ_NO_PACKET` touch read result.
* `docs/USAGE_GUIDE.md` (goal → minimal implementation cookbook).
* `OE_SANITIZE=1 ./tests/run_tests.sh` ASan + UBSan host build; regression tests `T37`–`T47` (**`47 / 47` PASS**, clean under sanitizers).

### Fixed
* **P0-1** Brightness slider no longer triggers a 60 Hz QSPI `0x51` write storm (override moved into `oe_pwr_fsm_t`).
* **P0-2** Battery light sleep checks `esp_light_sleep_start()` errors, disables GPIO wakeup and restores the `TP_INT` `NEGEDGE` ISR.
* **P0-3** `oe_wifi` status callback snapshots state under `s_wifi_mutex`; concurrent wakes can no longer double-call `esp_wifi_start()`.
* **P0-4** `oe_es8311` uses module-static scratch buffers (no 1–1.5 KB stack arrays); `ui_clk` task stack raised to 4 KB.
* **P0-5** `oe_pmic_read_status()` retains the last good reading instead of fabricating `85% / USB plugged`.
* **P0-6** BMP decoder rejects `INT32_MIN` heights, caps dimensions and does all bounds math in 64-bit.
* **P0-7** Deleting widgets or switching screens clears `active_dropdown` / `active_keyboard` / `kb_target`.
* **P1-1** Checkbox, dropdown chevron, arc and roller primitives are clipped to scroll viewports.
* **P1-2** `lv_obj_del` clears `oe_lvgl_compat` side tables (callbacks, styles, grid, canvases) before slot reuse.
* **P1-3** A stationary held finger stays pressed (long-press works) instead of being force-released after 45 ms.
* **P1-4** `force_wifi_sleep` exposed through `oe_power_wants_wifi_sleep()`.
* **P1-5** Open (password-less) Wi-Fi networks are allowed.
* **P1-6** `oe_gfx_flush()` keeps dirty state when the display rejects a push (sleeping / mutex timeout).
* **P1-7** `oe_shader_render_surface()` respects `dst->height` and marks the surface dirty.
* **P1-8** Slider/arc/bar `max == min` no longer yields `NaN`; full parents reject allocation; widgets deleted inside callbacks are handled.
* **P1-9** RTC boot sync uses pure-integer UTC math (no global `TZ` mutation); ES8311 init propagates I²C errors and releases I²S/I²C on failure; chime synthesis runs under the audio mutex; `oe_lv_canvas` now renders; state-scoped LVGL styles re-cascade on state change.
* **P2-6 (partial)** `oe_gfx_draw_line_aa` walks a per-row capsule bound instead of the full bounding box.

---

## [0.1.0] — Initial Release (2026-11-24)

First complete, silicon-verified release of the bare-metal **ESP-IDF v5.5+** 60 FPS driver SDK, PIE 128-bit SIMD 2D/3D graphics engine, retained-mode UI framework, drop-in LVGL v8/v9 compatibility layer, stripe-streamed shader engine, wearable power stack, and 17-demo hardware showcase for the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C**.

### Core Bare-Metal Drivers (`100.14 KB` Flash, `3.08 KB` Static DRAM across 10 `oe_*` Libraries)
* **`oe_co5300`**: 80.00 MHz QSPI CO5300 AMOLED driver with `2×32 KB` Internal-SRAM ping-pong DMA, 16-band circular chord clipping (`10.43 ms` full-circle push/swipe), zero-PSRAM `push_circle_stream()` & `push_rect_stream()`, `+6` X-gap & 2 px alignment enforcement, `IRAM_ATTR` DMA hot path, and `0x39 IDMON` Always-On Display / `0x30 PTLAR` partial rows.
* **`oe_gfx`**: Xtensa LX7 PIE 128-bit SIMD pixel kernels (`oe_gfx_simd.h`: `ee.vst.128.ip`, `ee.zero.q`, `ee.vld.128.ip`), `IRAM_ATTR` zero-`sqrtf` AA arcs/rings/rounded rects, iterative transitive dirty-rect merger (`0` overlapping pushes), rolling odometer digits, and 8 bundled 4-bit AA fonts (`SF Rounded`, `Mono`, `Serif`, `Pixel 1-bit`, `Large 20/26`, tabular numerals).
* **`oe_cst9217`**: Hardware `GPIO 11` ISR wake (`vTaskNotifyGiveFromISR`, `< 15 µs` touch wakeup, `0` idle I²C traffic, `0.35 ms` active reads), velocity estimator, 45 ms bus-contention hold, and automatic 5-NACK ESD `TP_RST` recovery.
* **`oe_qmi8658`**: Atomic 12-byte 6-axis IMU burst (`< 350 µs`), verified `-1.75C` X/Y screen-axis mapping, and `< 15 µA` standby gating.
* **`oe_es8311`**: Direct `I2S_NUM_0` + ES8311 DAC + NS4150B PA pop-free FSM (`silence → mute → PA LOW`), Core 0 real-time `oe_es8311_stream_run()` synth engine, Westminster chime, and mmap voice pack support.
* **`oe_i2c_bus` & `oe_wifi`**: AXP2101 PMIC rails, boot-time `-1.75` vs `-1.75C` hardware auto-detection (`GPIO 16` vs `GPIO 42` MCLK, resets, `PWR` button), PCF85063 RTC, shared I²C mutex, and hardened 8-state WPA2-PSK (no-PMF) Wi-Fi + SNTP + 6h sleep + auto-roam.
* **`oe_power`**: Kconfig + runtime **Performance / Balanced / Battery Saver** FSM, `240↔80 MHz` `esp_pm` DFS (`-92%` idle wakeups), CO5300 AOD dimming, on-demand IMU standby gating, and USB-safe `1.5–3 mA` battery Light Sleep.

### Retained-Mode UI, LVGL Compatibility & Procedural Shaders
* **`oe_ui`** (`27.17 KB` Flash, `0 B` internal DRAM): 15 widgets (Button, Switch, Checkbox, Slider, Arc, Bar, Dropdown, Text Input, QWERTY/123 Keyboard, Chart, Card, Scroll, Modal, Toast, Label), Flex layout, 4×4 Bayer ordered dithering, live multi-family font switching, and true 0-frame idle.
* **`oe_lvgl_compat`** (`1.21 KB` core; `7.01 KB` with all 4 opt-in extensions): Zero-refactor drop-in `#include "lvgl.h"` shim plus 4 independent Kconfig extensions with exact measured Xtensa ELF footprints: CSS `lv_style_t` cascades (`1.40 KB`), `LV_LAYOUT_GRID` (`1.28 KB`), 4× multi-event callbacks (`+0.45 KB` net), and Canvas / 24-bit BMP / compact SVG path media (`2.65 KB`).
* **`oe_shader`** (`1.51 KB` Flash): IRAM-pinned zero-PSRAM stripe-streamed `466×466` fragment shader engine with fixed-point trig/dist/atan2/`1/r²` LUTs and Inigo Quilez cosine palettes.

### Verified 17-Demo 60 FPS Hardware Showcase & Verification
* **17 Interactive Demos**: 8 *Uncommon Web* (`webdev.teknium.io`) adaptations, `oe-ui-kit`, 3 IMU physics/3D demos (`plasma-imu`, `smoke-imu`, `3d-imu-engine` @ `4.47 ms`), 3 `oe_shader` demos (`shader-tunnel`, `shader-metaballs`, `shader-voronoi`), **Spaceballs *State of the Art*** native `466×466` smooth vector silhouette trails + live 4-channel 134 BPM ProTracker-style ES8311 synth, and **Dot-Cube 3D** (`INFINITE ZOOM` + `BURST SPHERE`).
* **Real Silicon Verification**: **`1,743 / 1,743` consecutive frames `< 16.00 ms` (`0` slow frames, `7.79 ms` active mean, 10 of 17 demos `< 8.0 ms`)** on Waveshare ESP32-S3-Touch-AMOLED-1.75C.
* **Host Regression Suite (`./tests/run_tests.sh`)**: **`36 / 36` tests PASS (`T01`–`T36`)** under `clang++ -std=c++20 -O2 -Wall -Wextra -Werror`.
