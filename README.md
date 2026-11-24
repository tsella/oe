# ws-optimi (`optimi_embedded` / `oe_*`)

**Ultra-optimized bare-metal ESP-IDF v5.5+ 60 FPS driver SDK, retained-mode UI library, and stripe-streamed shader engine for the Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C.**

Zero LVGL. Zero `Arduino_GFX`. Zero Waveshare BSP. Every `oe_*` driver is written directly against ESP-IDF hardware peripherals (`spi_master`, `i2c_master`, `i2s_std`, `esp_wifi`, `esp_pm`, `esp_sleep`), tuned for `< 16.00 ms` deterministic 60 FPS rendering (**`1,743 / 1,743` live silicon frames `< 16.00 ms`, `0` slow frames across 17 demos + swipes, `7.79 ms` active mean, 10 of 17 demos `< 8 ms`**), PIE 128-bit SIMD, IRAM hot kernels, `240↔80 MHz` DFS + IRQ-driven 0-frame idle, and **36/36 passing host regression tests**.

## Measured Hardware Performance (ESP32-S3R8 @ 240 MHz Active / 80 MHz Idle DFS, 80 MHz QSPI)

| Operation | Render + DMA Total (Avg / Max) | Notes |
| :--- | :---: | :--- |
| Idle (`oe_ui` settled) | **`0.00 ms`** | **0 SPI bytes, `10 Hz` IRQ wake (`-92%`), `80 MHz` DFS** |
| Rolling odometer digit (`numberflow-voyager`) | **`0.57 ms` / `1.47 ms`** | Dirty-rect mechanical roll |
| 3D Bayer Engine (`3d-imu-engine`) | **`4.47 ms` / `5.38 ms`** | Zero-PSRAM `280×280` rect-stream + PIE SIMD (`2.15×` faster) |
| Dithered Bayer Globe (`dithercn-bayer-globe`) | **`6.13 ms` / `7.04 ms`** | Zero-PSRAM `320×320` rect-stream + PIE SIMD (`2.24×` faster) |
| Verlet Spider Web (`verlet-spider-web`) | **`6.27 ms` / `6.76 ms`** | Zero-PSRAM `330×322` rect-stream + PIE SIMD (`1.92×` faster) |
| Turbulent Smoke 2D Fluid (`smoke-imu`) | **`7.84 ms` / `8.32 ms`** | `44×44` Q8.8 Internal-SRAM fluid + 360° QMI8658 gravity |
| Full-screen 16-band circle push / swipe (`oe_co5300`) | **`10.43 ms` / `10.69 ms`** | Zero-copy 2-screen horizontal composite |
| Full-screen `466×466` Shaders (`oe_shader`: Tunnel, Metaballs, Plasma, Voronoi) | **`11.09–12.16 ms`** | Zero-PSRAM IRAM circle-streamed ping-pong DMA |
| 3D Dot-Cube Infinite Zoom & Burst (`dot-cube-zoom`) | **`12.54 ms` / `13.94 ms`** | 4,056-dot shared L1-SRAM strip-bucketed streaming |
| Spaceballs Silhouette Trails + Amiga Synth (`spaceballs-sota`) | **`13.05 ms` / `14.56 ms`** | **Native `466×466` smooth vector poses** + 134 BPM 4-ch ES8311 synth |
| Total `oe_*` SDK Footprint (10 libraries, 15 widgets, 8 fonts) | **`100.14 KB` Flash** | **`3.08 KB` static DRAM** (`4.9×` smaller than Stock BSP + LVGL) |

## Demo Gallery & Provenance (Inspirations)

All 17 interactive demos are clean-room bare-metal C++20 implementations written specifically for the round `466×466` CO5300 AMOLED. Below is the provenance and creative inspiration for each demo:

| # | Demo ID | Hardware Timing (Avg / Max) | Provenance & Inspiration |
| :-: | :--- | :---: | :--- |
| **1** | `dithercn-bayer-globe` | `6.13 / 7.04 ms` | Adapted from [Uncommon Web (`webdev.teknium.io`)](https://webdev.teknium.io): `dithercn` & *Paper Shaders* (Family 01), `Cobe` Fibonacci dot globe (Family 05), and `Globe.gl` orbital flight arcs (Family 10). |
| **2** | `matrix-digital-rain` | `6.95 / 7.91 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 02 (*Text-mode & Braille*: `matrix-digital-rain` & `dotmax`), inspired by the classic *Matrix* phosphor rain. |
| **3** | `numberflow-voyager` | `0.57 / 1.47 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 04 (`NumberFlow`) & Family 17 (mechanical `Odometer` / Solari split-flap displays), showing live Voyager 1 distance telemetry. |
| **4** | `verlet-spider-web` | `6.27 / 6.76 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 16 (`verlet-js` spider-web mesh), based on Thomas Jakobsen's Verlet constraint relaxation physics. |
| **5** | `sandspiel-falling-sand` | `2.30 / 3.25 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 23, inspired by Max Bittker's *Sandspiel* cellular-automaton falling-sand sandbox. |
| **6** | `animejs-spring-ripple` | `4.10 / 7.28 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 14 (`anime.js` stagger-ripple & `motion` spring-mass fields). |
| **7** | `lcars-arwes-hud` | `6.75 / 6.82 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 13 (`lcars-ops-console` & `Arwes` HUD), inspired by *Star Trek* LCARS consoles with live AXP2101 PMIC & Wi-Fi telemetry. |
| **8** | `bytebeat-phosphor-scope` | `7.56 / 8.47 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Families 08, 21 & 22 (*Elementary* live-patch oscilloscope & Viznut-era *Bytebeat* integer bit-math synthesis). |
| **9** | `oe-ui-kit` | `0.00 ms` (idle) | Original `optimi_embedded` retained-mode UI showcase (15 widgets, QWERTY keyboard, live font switcher, Battery Saver profile control), inspired by LVGL widget galleries & classic ordered Bayer dithering. |
| **10** | `plasma-imu` | `11.70 / 14.26 ms` | Inspired by 1990s Amiga/DOS demoscene trigonometric plasma shaders, ported to zero-PSRAM stripe DMA with QMI8658 tilt steering. |
| **11** | `smoke-imu` | `7.84 / 8.32 ms` | Inspired by Jos Stam's *Real-Time Fluid Dynamics for Games* (2003) Eulerian Navier-Stokes solver, re-engineered in `44×44` Internal-SRAM Q8.8 fixed-point with 360° QMI8658 gravity. |
| **12** | `3d-imu-engine` | `4.47 / 5.38 ms` | Inspired by classic Atari ST / Amiga flat-shaded & ordered-dither 3D demoscene polyhedra, driven by 6-axis QMI8658 tilt and gyro spin. |
| **13** | `shader-tunnel` | `11.15 / 13.66 ms` | Inspired by classic demoscene 2D polar-LUT warp tunnels (*Second Reality* / Shadertoy) & Inigo Quilez cosine color palettes. |
| **14** | `shader-metaballs` | `11.09 / 13.63 ms` | Inspired by Jim Blinn's blobby molecules (1982) & Shadertoy 2D signed-distance metaballs, using division-free `1/r²` LUTs. |
| **15** | `shader-voronoi` | `12.16 / 14.79 ms` | Inspired by Steven Worley's cellular noise (1996) & Inigo Quilez smooth Voronoi edge-distance (`d2 - d1`) caustics. |
| **16** | `spaceballs-sota` | `13.05 / 14.56 ms` | Inspired by the landmark Amiga 500 demo ***State of the Art*** by **Spaceballs** (1992, 1st place at *The Party 1992*; original soundtrack *"Condom Corruption"* by **Travolta**) and Tom Sella's **RetroSilhouetteKit** (MIT) — recreating the dancing silhouette echo trails at native `466×466` smooth vector resolution, HEATWAVE / CYBER ICE / MONO ASH / ACID LIME beat-synced jump cuts, and a real-time 4-channel 134 BPM ProTracker-style ES8311 rave soundtrack. |
| **17** | `dot-cube-zoom` | `12.54 / 13.94 ms` | Inspired by Tom Sella's **dot-cube** (MIT) and its original 3D dot-lattice optical-zoom source animation — includes **Infinite Zoom** (Mode 0: exponential 6-face dot-lattice zoom fusing into a Lambert-shaded magenta/mint cube and fracturing into an ice-white waffle grid) and **Burst Sphere** (Mode 1: deterministic `mulberry32(20261018)` 4-second seamless dot-sphere burst loop). |
| — | `zero-copy-circle-swipe` | `10.43 / 10.69 ms` | Gallery horizontal swipe transitions inspired by `SSGOI` / `transition.css` ([Uncommon Web](https://webdev.teknium.io) Family 15). |

## Key Engineering Docs

* **[AGENTS.md](AGENTS.md)** — Master performance-engineering & hardware rules for engineers and AI agents.
* **[docs/benchmarks/BENCHMARK_REPORT.md](docs/benchmarks/BENCHMARK_REPORT.md)** — Stock Waveshare BSP + LVGL vs. `optimi_embedded` (`oe_*`) benchmark report with 5 generated charts, exact 10-library ELF sizes, 17-demo silicon results, and micro-benchmarks.
* **[docs/OE_UI.md](docs/OE_UI.md)** — `oe_ui` bare-metal LVGL-comparable UI/UX library (15 primitives, 4×4 Bayer dithering, live multi-family font switching, QWERTY keyboard, Flex layout, `27.2 KB` flash, `0 B` internal DRAM).
* **[docs/LVGL_PORTING.md](docs/LVGL_PORTING.md)** — `oe_lvgl_compat` zero-overhead drop-in LVGL v8/v9 shim (`#include "lvgl.h"`) plus 4 opt-in modular extensions (CSS style cascades, Grid layout, multi-event callbacks, Canvas/BMP/SVG media) with exact measured ELF footprints.
* **[docs/OE_SHADER.md](docs/OE_SHADER.md)** — `oe_shader` stripe-streamed fixed-point full-screen `466×466` fragment shader engine (`~11 ms` @ 60 FPS).
* **[docs/STATE_MACHINES.md](docs/STATE_MACHINES.md)** — Explicit & implicit state machine audit (`SM-1`–`SM-9`), invariants, transition tables, and 34-test regression matrix (`T01`–`T34`).
* **[docs/OPTIMIZATION_ROADMAP.md](docs/OPTIMIZATION_ROADMAP.md)** — Prioritized next-tier latency, SIMD, dual-core, and battery-life optimization candidates.
* **[docs/DEMOS.md](docs/DEMOS.md)** — Evaluation of all 23 families (462 demos) from `webdev.teknium.io` and verified 60 FPS hardware demos.
* **[docs/optimizations/README.md](docs/optimizations/README.md)** — Per-driver optimization deep dives (CO5300 QSPI DMA, CST9217 IRQ touch, 2D dirty-rect engine, direct ES8311 audio).
* **[docs/hardware/](docs/hardware/)** — Complete Waveshare 1.75 / 1.75C pinouts, PMIC rails, audio, display, and engineering lessons log.

## Quick Start

```bash
# 1. Run all 34 host-side state machine, oe_ui, oe_lvgl_compat (+ 4 ext), oe_shader & oe_power tests
./tests/run_tests.sh

# 2. Build & flash 17-demo 60 FPS firmware (configure Battery Saver / LVGL ext flags via idf.py menuconfig)
source ~/esp/esp-idf/export.sh
idf.py set-target esp32s3
idf.py -p /dev/cu.usbmodem* build flash monitor
```
