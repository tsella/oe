# ws-optimi

**Ultra-optimized bare-metal ESP-IDF v5.5+ 60 FPS driver SDK for the Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C.**

Zero LVGL. Zero `Arduino_GFX`. Zero Waveshare BSP. Every driver is written directly against ESP-IDF hardware peripherals (`spi_master`, `i2c_master`, `i2s_std`, `esp_wifi`), tuned for `< 16.00 ms` deterministic 60 FPS rendering, zero-frame idle power savings, and formally audited state machines with automated regression tests.

## Measured Hardware Performance (ESP32-S3R8 @ 240 MHz, 80 MHz QSPI)

| Operation | Render | QSPI Push | Total (Avg / Max) |
| :--- | :---: | :---: | :---: |
| Idle (nothing moving) | `0.00 ms` | `0.00 ms` | **0 frames, 0 SPI bytes, 0 I²C polls** |
| Partial dirty rect (`100×80`) | `0.35 ms` | `0.31 ms` | **`0.66 ms`** |
| Rolling odometer digit | `0.67 ms` | `0.31 ms` | **`0.92 ms` / `1.01 ms`** |
| Full-screen 16-band circle push / swipe | `0.00 ms` | `10.35 ms` | **`10.35 ms` / `10.88 ms`** |
| Full-screen `466×466` square push | — | `11.87 ms` | **`11.87 ms`** |

## Key Engineering Docs

* **[AGENTS.md](AGENTS.md)** — Master performance-engineering & hardware rules for engineers and AI agents.
* **[docs/benchmarks/BENCHMARK_REPORT.md](docs/benchmarks/BENCHMARK_REPORT.md)** — Stock Waveshare BSP + LVGL vs. `ws-optimi` performance benchmark report with 5 generated charts, exact ELF sizes, and reproducible micro-benchmarks.
* **[docs/WS_UI.md](docs/WS_UI.md)** — `ws_ui` bare-metal LVGL-comparable UI/UX library (12 primitives, Flex layout, pointer capture FSM, spring animations, ~16.6 KB flash, 0-frame idle).
* **[docs/DEMOS.md](docs/DEMOS.md)** — Evaluation of all 23 families (462 demos) from `webdev.teknium.io`, include/drop decisions, and verified 60 FPS hardware benchmarks (`0 slow frames`).
* **[docs/STATE_MACHINES.md](docs/STATE_MACHINES.md)** — Complete explicit & implicit state machine audit (`SM-1`–`SM-7`), invariants, transition tables, prioritized bugs, and 20-test regression matrix (`T01`–`T20`).
* **[docs/optimizations/README.md](docs/optimizations/README.md)** — Per-driver optimization deep dives (CO5300 QSPI DMA, CST9217 IRQ touch, 2D dirty-rect engine, direct ES8311 audio).
* **[docs/hardware/](docs/hardware/)** — Complete Waveshare 1.75 / 1.75C pinouts, PMIC rails, audio, display, and engineering lessons log.

## Quick Start

```bash
# 1. Run host-side state machine & driver invariant regression tests (macOS/Linux, zero hardware needed)
./tests/run_tests.sh

# 2. Build & flash baseline 60 FPS hardware benchmark firmware
source ~/esp/esp-idf/export.sh
idf.py set-target esp32s3
idf.py -p /dev/cu.usbmodem* build flash monitor
```
