# 60 FPS Bare-Metal Architecture & Optimization Guide (`optimi_embedded`)

> For ongoing measured ESP32-S3 + CO5300 compiler, pixel-math, memory, and banding tricks (`v0.3.1+`), see [`BLACKMAGIC.md`](../../BLACKMAGIC.md) and [`bench/README.md`](../../bench/README.md).

This documentation details every hardware driver, memory layout, and rasterization optimization built in `optimi_embedded` (`oe_*`) to drive the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C** (`466 × 466` round AMOLED) at a locked **60 FPS (< 16 ms/frame)** with **zero LVGL, zero `Arduino_GFX`, and zero Waveshare BSP**.

---

## Documentation Index

| Document | Scope | Source Files |
| :--- | :--- | :--- |
| **[display_co5300.md](display_co5300.md)** | Custom 80 MHz CO5300 QSPI driver, ping-pong SRAM DMA, 16-band circular chord clipping, zero-PSRAM rect/circle streaming, & AOD | [`oe_co5300.h`](../../components/oe_co5300/include/oe_co5300.h), [`oe_co5300.cpp`](../../components/oe_co5300/src/oe_co5300.cpp) |
| **[touch_cst9217.md](touch_cst9217.md)** | Custom IRQ-wake CST9217 capacitive touch driver, velocity estimator, shared I²C mutex, AXP2101 PMIC, & board auto-detection | [`oe_cst9217.h`](../../components/oe_cst9217/include/oe_cst9217.h), [`oe_cst9217.cpp`](../../components/oe_cst9217/src/oe_cst9217.cpp) |
| **[graphics_and_ui.md](graphics_and_ui.md)** | PIE 128-bit SIMD spans, PSRAM dirty-rect engine, zero-`sqrtf` annular AA primitives, 4-bit fonts, & `oe_ui` retained-mode widgets | [`oe_gfx.cpp`](../../components/oe_gfx/src/oe_gfx.cpp), [`oe_gfx_simd.h`](../../components/oe_gfx/include/oe_gfx_simd.h), [`oe_ui_core.cpp`](../../components/oe_ui/src/oe_ui_core.cpp) |
| **[audio_es8311.md](audio_es8311.md)** | Direct `I2S_NUM_0` + `ES8311` I²C DAC driver (`MCLK=GPIO 16/42`), pop-free `NS4150B` PA FSM, & Core 0 real-time audio synth | [`oe_es8311.h`](../../components/oe_es8311/include/oe_es8311.h), [`oe_es8311.cpp`](../../components/oe_es8311/src/oe_es8311.cpp) |

---

## Measured Hardware Performance Summary

All measurements were logged directly over USB-Serial/JTAG on the ESP32-S3R8 (`240 MHz`, `8 MB Octal PSRAM @ 80 MHz`, `CO5300 QSPI @ 80.00 MHz`) with every frame checked against a strict **`16.00 ms`** budget (`slow(>16ms) = 0`):

| Workload | Render Time | QSPI Push Time | Total Frame Time (Avg / Max) | Pixels Pushed |
| :--- | :---: | :---: | :---: | :---: |
| **Static / Idle Screen** | `0.00 ms` | `0.00 ms` | **0 frames drawn** | `0 px` |
| **60s Perimeter Nikkud Dot** | `0.17 ms` | `0.09 ms` | **`0.26 ms` / `0.33 ms`** | `~196 px` |
| **Rolling Odometer Digit (Single Slot)** | `0.67 ms` | `0.31 ms` | **`0.92 ms` / `1.01 ms`** | `3,944 px` |
| **600 ms Hebrew Minute Crossfade** | `6.67 ms` | `2.45 ms` | **`9.12 ms` / `13.60 ms`** | `~57,724 px` |
| **Settings Inertial Vertical Scroll** | `0.00 ms` | `10.32 ms` | **`10.33 ms` / `10.36 ms`** | `182,668 px` |
| **Clock ↔ Settings Vertical Slide** | `0.00 ms` | `10.34 ms` | **`10.35 ms` / `10.73 ms`** | `182,668 px` |
| **Full-Screen 466×466 Square Push** | — | `11.87 ms` | **`11.87 ms`** | `217,156 px` |
| **Full-Screen 16-Band Circle Push** | — | `10.35 ms` | **`10.35 ms`** | `182,668 px` |

---

## System-Level Build & Memory Optimizations (`sdkconfig.defaults`)

1. **Compiler Optimization (`CONFIG_COMPILER_OPTIMIZATION_PERF=y`)**: Compiles all rasterizers, blitters, and physics loops with `-O2` instead of `-Os` (size), yielding ~2× faster inner pixel loops.
2. **Maximum ESP32-S3 Cache Geometry**:
   * `CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB=y`
   * `CONFIG_ESP32S3_DATA_CACHE_64KB=y` with **64-byte cache lines** (`CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y`) to maximize burst efficiency when streaming scanlines from 80 MHz Octal PSRAM.
3. **SPI Master ISR in IRAM**:
   * `CONFIG_SPI_MASTER_IN_IRAM=y` and `CONFIG_SPI_MASTER_ISR_IN_IRAM=y` keep QSPI DMA interrupt servicing off the Flash cache, preventing jitter even while Wi-Fi or flash-mapped `WSMV` audio is active.
4. **1000 Hz FreeRTOS Tick (`CONFIG_FREERTOS_HZ=1000`)**: Gives 1 ms `vTaskDelay` granularity for accurate 60 Hz (`16,666 µs`) frame pacing without busy-spinning the CPU.
5. **Memory Budget**:
   * **Internal DMA SRAM**: `2 × 32 KB` (`64 KB`) ping-pong QSPI bounce buffers, leaving `> 230 KB` internal RAM free for Wi-Fi/TCP/IP and stacks.
   * **Octal PSRAM (`8 MB`)**: `434 KB` Clock framebuffer + `1.56 MB` pre-rendered tall Settings canvas (`466 × 1680`) + `434 KB` keyboard surface = `~2.4 MB` used, leaving **`> 4.6 MB` free PSRAM**.
   * **Flash Firmware Size**: Removing LVGL and Waveshare BSP trimmed code overhead dramatically (bare-metal demo `264 KB`; full `ws-millim` with Wi-Fi + 2 MB HarfBuzz Hebrew glyph tables `1.32 MB`, `67%` free in `ota_0`).
