# ws-optimi (`optimi_embedded` / `oe_*`)

**Ultra-optimized bare-metal ESP-IDF v5.5+ 60 FPS driver SDK, retained-mode UI library, and stripe-streamed shader engine for the Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C.**

Zero LVGL. Zero `Arduino_GFX`. Zero Waveshare BSP. Every `oe_*` driver is written directly against ESP-IDF hardware peripherals (`spi_master`, `i2c_master`, `i2s_std`, `esp_wifi`, `esp_sleep`), tuned for `< 16.00 ms` deterministic 60 FPS rendering (**`1,765 / 1,765` live silicon frames `< 16.00 ms`, `0` slow frames across 17 demos + swipes**), 0-frame idle power savings, and formally audited state machines with **34/34 passing host regression tests**.

## Measured Hardware Performance (ESP32-S3R8 @ 240 MHz, 80 MHz QSPI)

| Operation | Render + DMA Total (Avg / Max) | Notes |
| :--- | :---: | :--- |
| Idle (`oe_ui` settled) | **`0.00 ms`** | **0 frames, 0 SPI bytes, 0 I²C polls** |
| Rolling odometer digit (`numberflow-voyager`) | **`0.57 ms` / `1.05 ms`** | Dirty-rect mechanical roll |
| Turbulent Smoke 2D Fluid (`smoke-imu`) | **`7.79 ms` / `8.24 ms`** | `44×44` Q8.8 Internal-SRAM fluid + 360° QMI8658 gravity |
| 3D Bayer Engine (`3d-imu-engine`) | **`9.63 ms` / `10.51 ms`** | 3D Lambert/Bayer rasterizer + 6-axis IMU tilt & gyro |
| Full-screen 16-band circle push / swipe (`oe_co5300`) | **`10.34 ms` / `10.62 ms`** | Zero-copy 2-screen horizontal composite |
| Full-screen `466×466` Shaders (`oe_shader`: Tunnel, Metaballs, Plasma, Voronoi) | **`11.02–12.10 ms`** | Zero-PSRAM stripe-streamed ping-pong DMA |
| 3D Dot-Cube Infinite Zoom & Burst (`dot-cube-zoom`) | **`12.21 ms` / `14.17 ms`** | 4,056-dot L1-SRAM strip-bucketed streaming (`0` slow frames) |
| Spaceballs Silhouette Trails + Amiga Synth (`spaceballs-sota`) | **`12.95 ms` / `14.94 ms`** | 156×156 1-bit mask ring + 134 BPM 4-ch ES8311 rave synth |
| Total `oe_*` SDK Footprint (10 libraries, 15 widgets, 8 fonts) | **`97.62 KB` Flash** | **`3.07 KB` static DRAM** (`5.1×` smaller than Stock BSP + LVGL) |

## Demo Gallery & Provenance (Inspirations)

All 17 interactive demos are clean-room bare-metal C++20 implementations written specifically for the round `466×466` CO5300 AMOLED. Below is the provenance and creative inspiration for each demo:

| # | Demo ID | Hardware Timing (Avg / Max) | Provenance & Inspiration |
| :-: | :--- | :---: | :--- |
| **1** | `dithercn-bayer-globe` | `13.76 / 14.67 ms` | Adapted from [Uncommon Web (`webdev.teknium.io`)](https://webdev.teknium.io): `dithercn` & *Paper Shaders* (Family 01), `Cobe` Fibonacci dot globe (Family 05), and `Globe.gl` orbital flight arcs (Family 10). |
| **2** | `matrix-digital-rain` | `6.91 / 7.62 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 02 (*Text-mode & Braille*: `matrix-digital-rain` & `dotmax`), inspired by the classic *Matrix* phosphor rain. |
| **3** | `numberflow-voyager` | `0.57 / 1.05 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 04 (`NumberFlow`) & Family 17 (mechanical `Odometer` / Solari split-flap displays), showing live Voyager 1 distance telemetry. |
| **4** | `verlet-spider-web` | `12.01 / 12.92 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 16 (`verlet-js` spider-web mesh), based on Thomas Jakobsen's Verlet constraint relaxation physics. |
| **5** | `sandspiel-falling-sand` | `2.28 / 3.23 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 23, inspired by Max Bittker's *Sandspiel* cellular-automaton falling-sand sandbox. |
| **6** | `animejs-spring-ripple` | `3.89 / 7.01 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 14 (`anime.js` stagger-ripple & `motion` spring-mass fields). |
| **7** | `lcars-arwes-hud` | `6.19 / 6.47 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Family 13 (`lcars-ops-console` & `Arwes` HUD), inspired by *Star Trek* LCARS consoles with live AXP2101 PMIC & Wi-Fi telemetry. |
| **8** | `bytebeat-phosphor-scope` | `7.52 / 8.00 ms` | Adapted from [Uncommon Web](https://webdev.teknium.io) Families 08, 21 & 22 (*Elementary* live-patch oscilloscope & Viznut-era *Bytebeat* integer bit-math synthesis). |
| **9** | `oe-ui-kit` | `0.00 ms` (idle) | Original `optimi_embedded` retained-mode UI showcase (15 widgets, QWERTY keyboard, live font switcher, Battery Saver profile control), inspired by LVGL widget galleries & classic ordered Bayer dithering. |
| **10** | `plasma-imu` | `11.77 / 14.20 ms` | Inspired by 1990s Amiga/DOS demoscene trigonometric plasma shaders, ported to zero-PSRAM stripe DMA with QMI8658 tilt steering. |
| **11** | `smoke-imu` | `7.79 / 8.24 ms` | Inspired by Jos Stam's *Real-Time Fluid Dynamics for Games* (2003) Eulerian Navier-Stokes solver, re-engineered in `44×44` Internal-SRAM Q8.8 fixed-point with 360° QMI8658 gravity. |
| **12** | `3d-imu-engine` | `9.63 / 10.51 ms` | Inspired by classic Atari ST / Amiga flat-shaded & ordered-dither 3D demoscene polyhedra, driven by 6-axis QMI8658 tilt and gyro spin. |
| **13** | `shader-tunnel` | `11.07 / 13.56 ms` | Inspired by classic demoscene 2D polar-LUT warp tunnels (*Second Reality* / Shadertoy) & Inigo Quilez cosine color palettes. |
| **14** | `shader-metaballs` | `11.02 / 13.55 ms` | Inspired by Jim Blinn's blobby molecules (1982) & Shadertoy 2D signed-distance metaballs, using division-free `1/r²` LUTs. |
| **15** | `shader-voronoi` | `12.10 / 14.71 ms` | Inspired by Steven Worley's cellular noise (1996) & Inigo Quilez smooth Voronoi edge-distance (`d2 - d1`) caustics. |
| **16** | `spaceballs-sota` | `12.95 / 14.94 ms` | Inspired by the landmark Amiga 500 demo ***State of the Art*** by **Spaceballs** (1992, 1st place at *The Party 1992*; original soundtrack *"Condom Corruption"* by **Travolta**) and Tom Sella's **RetroSilhouetteKit** (MIT) — recreating the dancing silhouette echo trails, HEATWAVE / CYBER ICE / MONO ASH / ACID LIME beat-synced jump cuts, and a real-time 4-channel 134 BPM ProTracker-style ES8311 rave soundtrack. |
| **17** | `dot-cube-zoom` | `12.21 / 14.17 ms` | Inspired by Tom Sella's **dot-cube** (MIT) and its original 3D dot-lattice optical-zoom source animation — includes **Infinite Zoom** (Mode 0: exponential 6-face dot-lattice zoom fusing into a Lambert-shaded magenta/mint cube and fracturing into an ice-white waffle grid) and **Burst Sphere** (Mode 1: deterministic `mulberry32(20261018)` 4-second seamless dot-sphere burst loop). |
| — | `zero-copy-circle-swipe` | `10.34 / 10.62 ms` | Gallery horizontal swipe transitions inspired by `SSGOI` / `transition.css` ([Uncommon Web](https://webdev.teknium.io) Family 15). |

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
