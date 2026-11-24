# ws-optimi (`optimi_embedded` / `oe_*`)

**Ultra-optimized bare-metal ESP-IDF v5.5+ 60 FPS driver SDK, retained-mode UI library, and stripe-streamed shader engine for the Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C.**

Zero LVGL. Zero `Arduino_GFX`. Zero Waveshare BSP. Every `oe_*` driver is written directly against ESP-IDF hardware peripherals (`spi_master`, `i2c_master`, `i2s_std`, `esp_wifi`, `esp_sleep`), tuned for `< 16.00 ms` deterministic 60 FPS rendering (**`1,516 / 1,516` live silicon frames `< 16.00 ms`, `0` slow frames across 15 demos + swipes**), 0-frame idle power savings, and formally audited state machines with **30/30 passing host regression tests**.

## Measured Hardware Performance (ESP32-S3R8 @ 240 MHz, 80 MHz QSPI)

| Operation | Render + DMA Total (Avg / Max) | Notes |
| :--- | :---: | :--- |
| Idle (`oe_ui` settled) | **`0.00 ms`** | **0 frames, 0 SPI bytes, 0 I²C polls** |
| Rolling odometer digit (`numberflow-voyager`) | **`0.54 ms` / `0.82 ms`** | Dirty-rect mechanical roll |
| Turbulent Smoke 2D Fluid (`smoke-imu`) | **`7.47 ms` / `7.93 ms`** | `44×44` Q8.8 Internal-SRAM fluid + 360° QMI8658 gravity |
| 3D Bayer Engine (`3d-imu-engine`) | **`9.56 ms` / `10.42 ms`** | 3D Lambert/Bayer rasterizer + 6-axis IMU tilt & gyro |
| Full-screen 16-band circle push / swipe (`oe_co5300`) | **`10.35 ms` / `10.62 ms`** | Zero-copy 2-screen horizontal composite |
| Full-screen `466×466` Shaders (`oe_shader`: Tunnel, Metaballs, Plasma, Voronoi) | **`11.01–12.10 ms`** | Zero-PSRAM stripe-streamed ping-pong DMA |
| Total `oe_*` SDK Footprint (10 libraries, 15 widgets, 8 fonts) | **`97.62 KB` Flash** | **`3.07 KB` static DRAM** (`5.1×` smaller than Stock BSP + LVGL) |

## Key Engineering Docs

* **[AGENTS.md](AGENTS.md)** — Master performance-engineering & hardware rules for engineers and AI agents.
* **[docs/benchmarks/BENCHMARK_REPORT.md](docs/benchmarks/BENCHMARK_REPORT.md)** — Stock Waveshare BSP + LVGL vs. `optimi_embedded` (`oe_*`) benchmark report with 5 generated charts, exact 10-library ELF sizes, 15-demo silicon results, and micro-benchmarks.
* **[docs/OE_UI.md](docs/OE_UI.md)** — `oe_ui` bare-metal LVGL-comparable UI/UX library (15 primitives, 4×4 Bayer dithering, live multi-family font switching, QWERTY keyboard, Flex layout, `27.2 KB` flash, `0 B` internal DRAM).
* **[docs/LVGL_PORTING.md](docs/LVGL_PORTING.md)** — `oe_lvgl_compat` zero-overhead drop-in LVGL v8/v9 shim (`#include "lvgl.h"` with zero UI refactoring).
* **[docs/OE_SHADER.md](docs/OE_SHADER.md)** — `oe_shader` stripe-streamed fixed-point full-screen `466×466` fragment shader engine (`~11 ms` @ 60 FPS).
* **[docs/STATE_MACHINES.md](docs/STATE_MACHINES.md)** — Explicit & implicit state machine audit (`SM-1`–`SM-9`), invariants, transition tables, and 30-test regression matrix (`T01`–`T30`).
* **[docs/OPTIMIZATION_ROADMAP.md](docs/OPTIMIZATION_ROADMAP.md)** — Prioritized next-tier latency, SIMD, dual-core, and battery-life optimization candidates.
* **[docs/DEMOS.md](docs/DEMOS.md)** — Evaluation of all 23 families (462 demos) from `webdev.teknium.io` and verified 60 FPS hardware demos.
* **[docs/optimizations/README.md](docs/optimizations/README.md)** — Per-driver optimization deep dives (CO5300 QSPI DMA, CST9217 IRQ touch, 2D dirty-rect engine, direct ES8311 audio).
* **[docs/hardware/](docs/hardware/)** — Complete Waveshare 1.75 / 1.75C pinouts, PMIC rails, audio, display, and engineering lessons log.

## Quick Start

```bash
# 1. Run all 30 host-side state machine, oe_ui, oe_lvgl_compat, oe_shader & oe_power tests
./tests/run_tests.sh

# 2. Build & flash 15-demo 60 FPS firmware (configure Battery Saver flags via idf.py menuconfig)
source ~/esp/esp-idf/export.sh
idf.py set-target esp32s3
idf.py -p /dev/cu.usbmodem* build flash monitor
```
