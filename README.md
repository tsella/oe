<div align="center">

# ⚡ `optimi_embedded` (`oe_*`)

### **Multi-Board, Locked 60 FPS Bare-Metal Graphics, Shaders, Audio & Drop-In LVGL Replacement for ESP32**

*Board-agnostic `oe_board` + `oe_hal` architecture (`boards/<id>/board.yaml` → build-time `oe_board_config.h`, `oe_gfx_geom.h`) — turning embedded QSPI displays into **sub-8 ms, zero-tear, 100 KB Flash, 3 KB DRAM** powerhouses with **zero LVGL**, **zero Arduino_GFX**, and **zero vendor BSPs**.*

[![Version](https://img.shields.io/badge/Release-v0.7.0-0EA5E9?style=for-the-badge)](CHANGELOG.md)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5%2B-E7352C?style=for-the-badge&logo=espressif&logoColor=white)](https://github.com/espressif/esp-idf)
[![Architecture](https://img.shields.io/badge/Architecture-Multi--Board%20HAL-0F172A?style=for-the-badge&logo=espressif&logoColor=38BDF8)](docs/BOARD_DRIVER_PLAN.md)
[![60 FPS Verified](https://img.shields.io/badge/60%20FPS%20Silicon-2%2C078%2F2%2C078%20PASS%20(1.75C)-10B981?style=for-the-badge)](docs/benchmarks/BENCHMARK_REPORT.md)
[![Flash Footprint](https://img.shields.io/badge/Full%20SDK%20Flash-100.1%20KB%20(4.9%C3%97%20Smaller)-38BDF8?style=for-the-badge)](docs/benchmarks/BENCHMARK_REPORT.md#6-flash--internal-ram-footprint-exact-linker-map)
[![Static DRAM](https://img.shields.io/badge/Static%20DRAM-3.08%20KB%20(0%20B%20UI)-A78BFA?style=for-the-badge)](docs/benchmarks/BENCHMARK_REPORT.md#6-flash--internal-ram-footprint-exact-linker-map)
[![SIMD](https://img.shields.io/badge/Xtensa%20LX7-PIE%20128--bit%20SIMD-F59E0B?style=for-the-badge)](components/oe_gfx/include/oe_gfx_simd.h)
[![Regression Tests](https://img.shields.io/badge/Host%20Tests-120%2F120%20PASS-22C55E?style=for-the-badge)](docs/STATE_MACHINES.md)
[![Reference Board](https://img.shields.io/badge/Ref%20Board-Waveshare%20AMOLED%201.75C-1E293B?style=for-the-badge)](docs/boards/waveshare_esp32s3_touch_amoled_175/README.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-64748B?style=for-the-badge)](LICENSE)

</div>

---

## Why Implementers Switch to `optimi_embedded`

If you have ever built firmware for the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C**, you know the pain of the stock stack: **`40 MHz` QSPI** hard-caps full-screen pushes at **`24 ms` (~41 FPS)**, **LVGL + BSP** eats **`~495 KB` Flash** and **`48–75 KB` Internal DRAM**, touch polling blocks I²C every tick, PSRAM clears eat `7.5 ms` before you draw a single pixel, and the `-1.75C` MCLK pinout mismatch produces complete speaker silence.

**`optimi_embedded` (`oe_*`) solves every one of those bottlenecks at the silicon level — and gives you a drop-in `#include "lvgl.h"` shim so existing UI code compiles untouched:**

* 🚀 **2×–12× Faster Than Stock BSP + LVGL** — `80 MHz` QSPI + 16-band circular chord clipping (`10.43 ms` full-circle push/swipe) + **zero-PSRAM ping-pong DMA streaming** (`4.47 ms` 3D engine, `6.13 ms` Bayer globe, `11.09 ms` full-screen shaders).
* ⚡ **PIE 128-bit SIMD + IRAM Hot Kernels** — Real Xtensa LX7 `ee.vst.128.ip` / `ee.zero.q` assembly (`8 px / instruction`) + `6.2 KB` IRAM-pinned render loops eliminate XIP cache jitter. **10 of 18 live demos run under `8.0 ms` (`> 125 FPS` headroom).**
* 🧩 **Drop-In Zero-Refactor LVGL v8/v9 Shim** — Keep your existing `lv_btn_create` / `lv_dropdown` / `lv_obj_add_event_cb` screens while shrinking the UI framework **about `8×`** (`~380 KB` → **`47.4 KB` Flash** for the always-linked core, `136 KB` with every widget, gradients and the full shim; `0 B` internal DMA SRAM), with opt-in styles and transitions, grid, subjects, animations and timelines, translations, gradients and animated screen loads.
* 🎨 **Screen Studio, XML → C, MCP** — Design screens and their flows in a local web studio (`oe_studio`, Node with no packages) that shows the real render. Projects are saved as versioned [`oe` XML](docs/OE_XML.md) and export by default to **native `oe_ui` C** (faster and lower Flash/RAM footprint, zero LVGL shim), with one-click export to plain **LVGL 9 C** when porting. Agents can drive the same studio over an [HTTP API and MCP server](docs/OE_STUDIO.md), and UI checks tap, drag and compare screens against golden images in CI. Generated screens run at the same frame times as hand-written ones (≈ 10 ms screen loads, 0-frame idle).
* 🔋 **Wearable-Grade Power Architecture** — Automatic **`240 ↔ 80 MHz` `esp_pm` DFS**, **`-92%` idle wakeups** via `TP_INT` hardware ISR (`< 15 µs` touch wake), **`0.00 ms` / `0` SPI bytes** when idle, CO5300 **`0x39 IDMON` 8-color AOD**, on-demand QMI8658 standby (`< 15 µA`), and USB-safe `1.5–3 mA` battery Light Sleep.
* 🛡️ **Zero-Guesswork Hardware Reliability (`105/105` Host Tests)** — Auto-detects `-1.75` vs `-1.75C` at boot (correct `GPIO 16` vs `GPIO 42` MCLK, resets, and `PWR` button), formally audited FSMs eliminating DMA deadlocks, audio PA pops, Wi-Fi state races, and ESD touch wedges.

<p align="center">
  <img src="docs/benchmarks/charts/01_frame_latency_stock_vs_optimi.png" alt="Stock BSP + LVGL vs optimi_embedded Frame Latency" width="100%"/>
</p>

---

## Head-to-Head: The Same LVGL Screens on Three Stacks

> **Benchmark Board**: All numbers below were measured on the **Waveshare ESP32-S3-Touch-AMOLED-1.75C** (`waveshare_esp32s3_touch_amoled_175`, ESP32-S3R8 @ 240 MHz, 8 MB Octal PSRAM, 466×466 round CO5300 QSPI @ 80 MHz). Each board in `boards/<id>/` maintains its own `baseline.json`.

One LVGL source file, built three ways and timed on the same **Waveshare ESP32-S3-Touch-AMOLED-1.75C** board: the stock **Waveshare BSP + LVGL 8.4**, **LVGL 8.4 on the `oe_*` drivers**, and **`optimi_embedded`** (`oe_lvgl_compat` + `oe_ui`). Frame time is render + push until the last pixel has left DMA.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/benchmarks/charts/ui_stack_benchmark_dark.svg">
    <img src="docs/benchmarks/charts/ui_stack_benchmark_light.svg" alt="Frame time per scene: stock BSP plus LVGL, LVGL on oe drivers, and optimi_embedded. optimi_embedded keeps every scene under 16 ms." width="100%">
  </picture>
</p>

| Scene (ms per frame, avg) | Stock BSP + LVGL 8.4 | LVGL 8.4 on `oe` drivers | **`optimi_embedded`** |
| :--- | :---: | :---: | :---: |
| Idle (nothing changes) | 0 frames | 0 frames | **0 frames** |
| Label (one text update) | 2.02 | 1.71 | **0.67** |
| Widgets (slider + arc + bar) | 7.74 | 6.39 | **2.10** |
| Full-screen redraw | 39.63 (107 slow) | 30.15 (161 slow) | **9.42** † (0 slow) |
| Scroll (20-row list) | 34.77 (119 slow) | 25.78 (185 slow) | **8.41** † (0 slow) |
| Slide screen load | 38.35 (74 slow) | 28.25 (124 slow) | **10.33** (0 slow) |
| Fade screen load | 99.67 (38 slow) | 89.88 (42 slow) | **14.40** (0 slow) |

† Spread over 3 frames to stay under 16 ms, so complete screens arrive at about 21/s versus 32/s for LVGL on the same driver. Method, every counter and the build projects: [`bench/README.md`](bench/README.md). Regenerate the chart with `python3 tools/gen_bench_chart.py`.

---

## Real Silicon Proof (ESP32-S3R8 @ 240 MHz Active / 80 MHz Idle DFS, 80 MHz QSPI)

Every number below was measured directly on **Waveshare ESP32-S3-Touch-AMOLED-1.75C** via `esp_timer_get_time()` (`1 µs`) across **`1,743` consecutive rendered frames (`0` frames `> 16.00 ms`, `7.79 ms` active gallery mean)**:

| Metric | Stock Waveshare BSP + LVGL v8.4 | **`optimi_embedded` (`oe_*`)** | Real Silicon Gain |
| :--- | :---: | :---: | :---: |
| **Static / Idle Screen** | `5–10 ms` wake/poll @ `240 MHz` | **`0.00 ms`** (`0` SPI, `10 Hz` IRQ @ **`80 MHz` DFS**) | **`-92%` wakeups, `3×` lower idle clock** |
| **Rolling Odometer Digit** | `6.80 ms` | **`0.57 ms`** | **`11.9×` faster** |
| **3D IMU Bayer Engine (`280×280`)** | `~28+ ms` | **`4.47 ms`** (`5.38 ms` max) | **`~6.3×` faster (`224 FPS` eq.)** |
| **Dithered Bayer Globe (`320×320`)** | `~32+ ms` | **`6.13 ms`** (`7.04 ms` max) | **`~5.2×` faster (`163 FPS` eq.)** |
| **Verlet Spider Web (`330×322`)** | `~26+ ms` | **`6.27 ms`** (`6.76 ms` max) | **`~4.1×` faster (`159 FPS` eq.)** |
| **Full-Screen `466×466` Shaders** | `~45+ ms` | **`11.09–12.16 ms`** (zero-PSRAM stream) | **`~4×` faster (60 FPS locked)** |
| **Full-Screen 2-Screen Swipe** | `36–38 ms` (`26 FPS`) | **`10.43 ms`** (`10.69 ms` max) | **`3.6×` faster (60 FPS locked)** |
| **Active Touch I²C Latency** | `2.2–5.0 ms` (`vTaskDelay`) | **`0.35 ms`** (`0.00 ms` idle, `< 15 µs` IRQ) | **`~10×` faster** |
| **Total SDK Flash / Static DRAM** | `~495 KB` / `~48–75 KB` | **`100.14 KB`** / **`3.08 KB`** (`0 B` UI) | **`4.9×` smaller Flash, `>15×` less DRAM** |

<p align="center">
  <img src="docs/benchmarks/charts/02_all_demos_60fps_budget.png" alt="Live Demos 60 FPS Hardware Benchmark" width="100%"/>
</p>

---

## Port Your Existing LVGL Project in 2 Minutes

Remove `lvgl` from `idf_component.yml`, add `oe_lvgl_compat` to `REQUIRES`, bind your context once, and **compile your existing LVGL v8/v9 screens untouched**:

```cpp
#include "lvgl.h" // Drops straight onto oe_ui (27.2 KB Flash, 0 B internal DRAM!)

// 1. Bind once in app_main() (PSRAM UI context -> 0 B internal DMA SRAM!)
oe_ui_ctx_t *ui = (oe_ui_ctx_t *)heap_caps_calloc(1, sizeof(oe_ui_ctx_t), MALLOC_CAP_SPIRAM);
oe_ui_ctx_init(ui, OE_DISP_W, OE_DISP_H);
oe_lvgl_bind_ctx(ui);
lv_oe_set_dither(OE_UI_DITHER_BAYER4_GRAD); // Optional 1-line OLED Bayer dithering!

// 2. Existing LVGL screen code compiles UNMODIFIED:
lv_obj_t *scr = lv_obj_create(NULL);
lv_obj_t *btn = lv_btn_create(scr);
lv_obj_set_size(btn, 160, 48);
lv_obj_align(btn, LV_ALIGN_CENTER, 0, 0);
lv_obj_t *lbl = lv_label_create(btn);
lv_label_set_text(lbl, "LAUNCH");
lv_obj_center(lbl);
lv_obj_add_event_cb(btn, on_launch_cb, LV_EVENT_CLICKED, NULL);
lv_scr_load(scr);
```

Need **CSS `lv_style_t` cascades & transitions**, **`LV_LAYOUT_GRID`**, **4 simultaneous callbacks/widget**, **Canvas / BMP / SVG**, **`lv_subject_t` data binding**, **`lv_anim_t` timelines**, or **runtime translations**? Toggle each of the **7 opt-in extensions** independently via `idf.py menuconfig` (`0 B` when off, `19.9 KB` Flash for the whole shim when all 7 are on, incl. the Phase 2 composites — see exact per-extension ELF byte table in [docs/LVGL_PORTING.md](docs/LVGL_PORTING.md)).

---

## Project Categories & Modular Architecture

Every component is standalone, cleanly namespaced (`oe_*`), and zero-dependency on BSP/LVGL. Pick only what your firmware needs:

### 🖥️ Display, 2D Graphics & PIE SIMD
| Component | Exact Flash / DRAM | What You Get |
| :--- | :---: | :--- |
| **`oe_co5300`** | `6.04 KB` / `317 B` | `80 MHz` QSPI ping-pong DMA, `push_circle_stream` & `push_rect_stream` (zero-PSRAM), zero-copy swipe/vslide, two-layer `push_circle_compose` and interlaced `push_circle_crossfade` for screen loads, `+6` X-gap & 2 px alignment guard, `0x39 IDMON` AOD & `0x30 PTLAR` partial rows. |
| **`oe_gfx`** | `51.47 KB` / `0 B` | Xtensa PIE 128-bit SIMD spans (`oe_gfx_simd.h`), IRAM-pinned zero-`sqrtf` AA arcs/rings/rounded rects, transitive dirty-rect merger (`0` overlapping pushes), **8 bundled 4-bit AA fonts** (`40.5 KB` `.rodata`), rolling odometer digits. |

### 🎛️ Retained-Mode UI & Drop-In LVGL Porting
| Component | Exact Flash / DRAM | What You Get |
| :--- | :---: | :--- |
| **`oe_ui`** | `47.4 KB` / `20 B` core *(Phase 2 widgets link only when used: image 33.9 KB, grids 8.2 KB, scale 4.9 KB, tileview 4.7 KB, roller 3.7 KB; +`13.0 KB` / `3.1 KB` w/ gradients)* | **26 widgets** (Button, Switch, Checkbox, Slider, Arc, Bar, Dropdown, Text Input, QWERTY/123 Keyboard, Chart, Card, Scroll, Modal, Toast, Label, Spinner, LED, Line, Image, Image Button, Scale, Roller, Tileview, Button Matrix, Spinbox, Table), Flex layout (`0.22 µs`), 4×4 Bayer dithering, live font switcher, animated screen loads (all LVGL 9 directions + fades), opt-in dithered linear/radial/conical gradients, 0-frame idle. |
| **`oe_lvgl_compat`** | `19.9 KB` / `499 B` *(all extensions + composites, linked)* | Zero-indirection `#include "lvgl.h"` (`lv_obj_t == oe_ui_obj_t`) + 7 Kconfig opt-in extensions: `lv_style_t` cascades with style transitions, `LV_LAYOUT_GRID`, 4× multi-event callbacks, Canvas / BMP / SVG paths, `lv_subject_t` data binding, `lv_anim_t` + timelines, `lv_translation_*`; plus `lv_grad_*` and `lv_screen_load_anim`. |

### 🌈 Procedural Shaders & Real-Time Audio
| Component | Exact Flash / DRAM | What You Get |
| :--- | :---: | :--- |
| **`oe_shader`** | `1.51 KB` / `1.54 KB` | Zero-PSRAM IRAM stripe-streamed `466×466` fragment shader engine (`~11 ms` @ 60 FPS), L1 fixed-point trig/dist/atan2/`1/r²` LUTs, Inigo Quilez cosine palette packer. |
| **`oe_es8311`** | `2.79 KB` / `44 B` | Direct `I2S_NUM_0` + ES8311 DAC + NS4150B PA pop-free FSM (`silence → mute → PA LOW`), Core 0 real-time `oe_es8311_stream_run()` synth engine, Westminster chime, mmap voice pack. |

### 🧭 Sensors, Connectivity & Wearable Power
| Component | Exact Flash / DRAM | What You Get |
| :--- | :---: | :--- |
| **`oe_cst9217`** | `2.42 KB` / `159 B` | Hardware `GPIO 11` ISR wake (`vTaskNotifyGiveFromISR`, `< 15 µs`), `0` idle I²C traffic, `0.35 ms` active reads, 45 ms bus-contention hold, automatic 5-NACK ESD `TP_RST` recovery. |
| **`oe_qmi8658`** | `1.11 KB` / `19 B` | Atomic 12-byte 6-axis Accel + Gyro burst (`< 350 µs`), verified `-1.75C` screen-axis mapping, `< 15 µA` standby gating. |
| **`oe_power`** | `1.91 KB` / `64 B` | Kconfig + runtime **Performance / Balanced / Battery Saver** FSM, `240↔80 MHz` `esp_pm` DFS, CO5300 AOD dimming, on-demand IMU gating, USB-safe Light Sleep (`1.5–3 mA`). |
| **`oe_wifi` + `oe_i2c_bus`** | `7.30 KB` / `1.01 KB` | Atomic 8-state Wi-Fi + SNTP + 6h sleep + auto-roam + exponential backoff; AXP2101 PMIC rails, `-1.75` vs `-1.75C` boot auto-detect, PCF85063 RTC, shared I²C mutex. |

---

## 18-Demo Interactive Gallery & Provenance (By Category)

All 18 demos run live on the board (navigate via top/bottom swipe, `<` `>` bezel arrows, `PWR` button, or USB-Serial keys `0`–`9`, `a`, `c`–`h`, `j`). Every demo is a clean-room bare-metal C++20 implementation — below is each demo's silicon timing and creative provenance:

### 🕹️ Demoscene & Retro Animation Tributes
| # | Demo | Key | Silicon Avg / Max | Inspiration |
| :-: | :--- | :-: | :---: | :--- |
| **16** | `spaceballs-sota` | `g` | `13.05 / 14.56 ms` | **Spaceballs — *State of the Art*** (Amiga 500, 1992). Native `466×466` vector silhouettes, 4 jump-cut palettes, and 4-ch ProTracker `.MOD` audio (muted by default). |
| **17** | `dot-cube-zoom` | `h` | `12.03 / 13.38 ms` (zoom) · `11.42 / 13.49 ms` (burst) | Amiga vector-dot & bob effects, especially **Kefrens — *Desert Dream*** (1993, [article](https://microzeit.com/en-us/blogs/news/amiga-scene-desert-dream)). Optical dot-lattice cube zoom + Core 1 **BURST SPHERE** (3,456 shaded bobs). |
| **10** | `plasma-imu` | `9` | `11.70 / 14.26 ms` | 1990s Amiga/DOS trig plasma, streamed full-screen with QMI8658 tilt steering. |

### 🌈 Zero-PSRAM `oe_shader` Procedural Shaders
| # | Demo | Key | Silicon Avg / Max | Inspiration |
| :-: | :--- | :-: | :---: | :--- |
| **13** | `shader-tunnel` | `d` | `12.01 / 14.47 ms` | Classic polar-LUT tunnels (*Second Reality* / Shadertoy) & Inigo Quilez cosine palettes. |
| **14** | `shader-metaballs` | `e` | `12.22 / 14.84 ms` | Jim Blinn's blobby molecules (1982) & Shadertoy 2D metaballs (`1/r²` LUT). |
| **15** | `shader-voronoi` | `f` | `11.96 / 14.49 ms` | Steven Worley's cellular noise (1996) & Inigo Quilez smooth Voronoi caustics. |

### 🧭 6-Axis IMU, 3D & Real-Time Physics
| # | Demo | Key | Silicon Avg / Max | Inspiration |
| :-: | :--- | :-: | :---: | :--- |
| **18** | `rgb-cube` | `j` | **`10.76 / 13.78 ms`** | Original: spinning RGB565 cube whose carved interior streams all **65,536** panel colors. |
| **12** | `3d-imu-engine` | `c` | **`4.47 / 5.38 ms`** | Atari ST / Amiga flat & Bayer-halftone 3D polyhedra driven by 6-axis IMU tilt/gyro. |
| **4** | `verlet-spider-web` | `3` | **`6.27 / 6.76 ms`** | [Uncommon Web](https://webdev.teknium.io) F16 (`verlet-js` / Thomas Jakobsen Verlet constraints). |
| **11** | `neon-fluid` | `a` | **`11.38 / 13.67 ms`** | Inspired by [Sam Sheffer's circular fluid demo](https://x.com/samsheffer/status/2125639642330357994?a=JIFf0TtUbRfnZUugtoc&s=20). Fixed-point Navier-Stokes (`44×44` velocity / `66×66` dye) on Core 1 with tilt gravity, shake splash, and 1,024 bubbles. |
| **5** | `sandspiel-falling-sand` | `4` | **`2.30 / 3.25 ms`** | [Uncommon Web](https://webdev.teknium.io) F23 & Max Bittker's *Sandspiel* cellular automaton. |

### 🌐 Uncommon Web (`webdev.teknium.io`) Creative Coding & UI Kit
| # | Demo | Key | Silicon Avg / Max | Inspiration |
| :-: | :--- | :-: | :---: | :--- |
| **1** | `dithercn-bayer-globe` | `0` | **`6.13 / 7.04 ms`** | [Uncommon Web](https://webdev.teknium.io): `dithercn` / *Paper Shaders* (F01), `Cobe` globe (F05) & `Globe.gl` arcs (F10). |
| **2** | `matrix-digital-rain` | `1` | **`6.95 / 7.91 ms`** | [Uncommon Web](https://webdev.teknium.io) F02 (`matrix-digital-rain` & `dotmax`). |
| **3** | `numberflow-voyager` | `2` | **`0.57 / 1.47 ms`** | [Uncommon Web](https://webdev.teknium.io) F04 (`NumberFlow`) & F17 (Solari split-flap / `Odometer`). |
| **6** | `animejs-spring-ripple` | `5` | **`4.10 / 7.28 ms`** | [Uncommon Web](https://webdev.teknium.io) F14 (`anime.js` stagger-ripple & `motion` springs). |
| **7** | `lcars-arwes-hud` | `6` | **`6.75 / 6.82 ms`** | [Uncommon Web](https://webdev.teknium.io) F13 (`lcars-ops-console` & `Arwes`) with live PMIC/Wi-Fi telemetry. |
| **8** | `bytebeat-phosphor-scope` | `7` | **`7.56 / 8.47 ms`** | [Uncommon Web](https://webdev.teknium.io) F08/21/22 (*Elementary* scope & Viznut-era *Bytebeat* synth). |
| **9** | `oe-ui-kit` | `8` | **`0.00 ms` (idle)** / `1.4 ms` (Easing Lab) | Original `oe_ui` 26-widget showcase (RTL keyboard, Bayer dithering, easing/timelines, gradients, scale, roller, list/menu/msgbox, tabview/tileview, table, and animated screen loads). |
| — | `zero-copy-circle-swipe` | `< >` | **`9.98 / 10.24 ms`** | `SSGOI` / `transition.css` ([Uncommon Web](https://webdev.teknium.io) F15). |

---

## 60-Second Quick Start

```bash
# 1. Verify all 105 host tests: FSM (T01..T47, T87, T101) + host render (T48..T86, T88..T100, T102) + native app (T103..T105), < 2 s
./tests/run_tests.sh
#    (Optional: OE_SANITIZE=1 ./tests/run_tests.sh for ASan + UBSan)

# 2. Build & flash the 18-demo 60 FPS showcase to your Waveshare 1.75 / 1.75C
source ~/esp/esp-idf/export.sh
idf.py set-target esp32s3
idf.py -p /dev/cu.usbmodem* build flash monitor
```

**Live USB-Serial Commands (while `monitor` is open)**:
* `b` — Run the automated **18-demo 60 FPS hardware benchmark** right on your board
* `g` / `h` / `j` — Jump straight to **Spaceballs *State of the Art*** (live rave synth), **Dot-Cube 3D**, or **RGB Cube** (all 65,536 RGB565 colors)
* `n` / `p` / `0`–`9` / `a` / `c`–`h` / `j` — Navigate demos | `s` — Cycle Battery Saver profile | `m` — Power/battery telemetry | `i` — Live IMU axes | `l`/`t`/`r`/`k`/`w`/`v`/`x`/`q` — `oe-ui-kit` live labs & micro-benchmarks

---

## Deep-Dive Engineering Guides

* 🤖 **[AGENTS.md — Building Firmware with `ws-optimi`](AGENTS.md)** — Integration rules for you or your coding agent: component picks, init order, hardware rules, and how to keep your app at 60 FPS.
* 📘 **[Per-Board Hardware Cookbooks (App Requirements → Best Practices)](docs/hw_cookbooks/README.md)** — Requirement-driven living guides built from [`TEMPLATE.md`](docs/hw_cookbooks/TEMPLATE.md), starting with **[Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C](docs/hw_cookbooks/waveshare_esp32_s3_amoled_1_75.md)** (BLE 5.0, Wi-Fi+BLE coex, DRAM/PSRAM budgeting, battery & deep sleep, full-duplex audio, storage, and security hardening).
* 🚀 **[Usage Guide & Cookbook (Goal → Minimal Implementation)](docs/USAGE_GUIDE.md)** — Copy-paste recipes covering display, 0-frame idle UI, multi-language RTL keyboard, LVGL porting, shaders, IMU, audio, power, and Wi-Fi.
* 🧙 **[BLACKMAGIC.md — Measured Performance Tricks & Pitfalls](BLACKMAGIC.md)** — Living log of ESP32-S3 + CO5300 optimizations (compiler codegen, packed-lane pixel maths, cost-aware banding, Core 1 offload) with exact board timings.
* 📊 **[Three-Way UI Stack Benchmark](bench/README.md)** & **[v0.1.0 Baseline Benchmark Report](docs/benchmarks/BENCHMARK_REPORT.md)** — Stock BSP + LVGL 8.4 vs. LVGL on `oe_*` vs. `optimi_embedded`, plus ELF sizes and charts.
* 🗺️ **[Optimization Roadmap & Silicon Results](docs/OPTIMIZATION_ROADMAP.md)** — What worked (`-48%` to `-75%` wins) and honest negative results (dual-core IPI measurement).
* 🧩 **[LVGL Porting & Extension Footprints](docs/LVGL_PORTING.md)** — Drop-in `#include "lvgl.h"` guide + exact Xtensa ELF byte cost of all 7 opt-in extensions.
* 🎨 **[`oe_ui` Architecture](docs/OE_UI.md)** & **[`oe_shader` Engine](docs/OE_SHADER.md)** — Widget API, Bayer dithering, font switching, and zero-PSRAM fragment shaders.
* 🛡️ **[Formal State Machines (`SM-1`–`SM-17`)](docs/STATE_MACHINES.md)** — Invariants, audited races, and all 105 regression tests (`T01`–`T105`).
* 🛠️ **[Developing `ws-optimi`](docs/DEVELOPING.md)** — Performance mandate, state-machine discipline, and verification workflow for changes to the SDK itself.
* 🔧 **[Hardware Pinouts & Lessons Log](docs/hardware/)** — Complete Waveshare `1.75` vs `1.75C` schematics, AXP2101 rails, CO5300 quirks, and engineering lessons.

---

## Contributing & License

Contributions are welcome. Read **[CONTRIBUTING.md](CONTRIBUTING.md)** first: it covers setup, the 16 ms frame and zero-frame idle laws, required tests and hardware numbers, and how to submit a pull request. Every PR runs the CI and PR policy checks and needs maintainer review before merge.

Released under the **[MIT License](LICENSE)**. Pre-rasterized bitmap fonts in [`components/oe_gfx/src/oe_fonts.c`](components/oe_gfx/src/oe_fonts.c) are generated from SIL OFL 1.1 open-source typefaces — see **[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)**.
