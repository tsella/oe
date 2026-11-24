# Changelog

All notable changes to `optimi_embedded` (`ws-optimi` / `oe_*`) are documented in this file.
Versioning follows [Semantic Versioning](https://semver.org/).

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
