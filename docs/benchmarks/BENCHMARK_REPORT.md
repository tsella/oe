# Performance Benchmark Report: Stock Waveshare BSP + LVGL vs. `optimi_embedded` (`oe_*`)

An apples-to-apples systems engineering evaluation comparing the **Stock Waveshare ESP-IDF BSP + LVGL v8.4 stack** against the bare-metal **`optimi_embedded` (`oe_*`)** driver SDK + **`oe_ui`** retained-mode UI library + **`oe_shader`** engine on identical **Waveshare ESP32-S3-Touch-AMOLED-1.75C** hardware.

---

## 1. Executive Summary

| Dimension | Stock Waveshare BSP + LVGL v8.4 | `optimi_embedded` (`oe_*`) SDK | Improvement |
| :--- | :---: | :---: | :---: |
| **CO5300 QSPI Bus Clock** | `40.00 MHz` (`esp_lcd`) | **`80.00 MHz`** (`oe_co5300`) | **2.0× wire bandwidth** |
| **Full-Screen Frame Transfer** | `~24.00 ms` (42 FPS wire cap) | **`10.35 ms`** (97 FPS wire cap) | **2.32× faster** |
| **Full-Screen 466×466 Shaders** | `~45+ ms` (PSRAM FB + float) | **`11.01–12.10 ms`** (zero-PSRAM stripe DMA) | **~4× faster (60 FPS locked)** |
| **Full-Screen Swipe / Scroll** | `~36–38 ms` (26–28 FPS) | **`10.35 ms`** (60 FPS locked) | **3.5×–3.7× faster** |
| **Rolling Odometer Digit** | `~6.80 ms` | **`0.33–0.54 ms`** | **13×–20× faster** |
| **Tiny Dirty Update (60s Dot)** | `~4.20 ms` | **`0.26 ms avg / 0.33 ms max`** | **16.2× faster** |
| **Static / Idle Screen** | `5–10 ms` periodic wake & poll | **`0.00 ms` (`0` SPI bytes, `0` I²C polls)** | **∞ (100% idle elimination)** |
| **Active Touch I²C Latency** | `2.2–5.0 ms` (`vTaskDelay(2ms)`) | **`0.35 ms`** (single 400 kHz tx/rx) | **~10× faster** |
| **60 FPS Compliance (17 Demos + Swipe)** | Fails 60 FPS on full-screen motion | **`1,765 / 1,765` frames `< 16.00 ms` (`0` slow)** | **100.0% 60 FPS pass rate** |
| **Total SDK Flash Footprint** | `~495 KB` (BSP + LVGL + Codec) | **`97.6 KB` exact ELF** (10 `oe_*` libs, 15 widgets, Bayer dither, 8 fonts, shaders, IMU, power) | **5.1× smaller stack (`14×` smaller UI lib)** |
| **Static Internal DRAM (10 `oe_*` libs)** | `~48–75 KB` (LVGL strips + tasks) | **`3.07 KB`** (`0 B` for `oe_ui` & `oe_gfx`) | **> 15× lower static DRAM** |
| **State-Machine Regression Suite** | None | **`34 / 34` host tests PASS** (`T01`–`T34`) | **Zero known races/deadlocks** |

---

## 2. Testbed & Methodology

* **Hardware**: Waveshare **ESP32-S3-Touch-AMOLED-1.75C** (`ESP32-S3R8` rev v0.2, Dual-Core Xtensa LX7 @ **240 MHz**, **8 MB Octal PSRAM @ 80 MHz**, **32 MB QIO Flash @ 80 MHz**, Chipone **CO5300** `466×466` round AMOLED, Hynitron **CST9217** touch, QST **QMI8658** 6-axis IMU, Everest **ES8311** DAC + **NS4150B** PA, X-Powers **AXP2101** PMIC).
* **Toolchain**: ESP-IDF **v5.5.6**, `xtensa-esp32s3-elf-g++ 14.2.0`, `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`), `64 KB` Data Cache (`64 B` lines), `32 KB` Instruction Cache, `1000 Hz` FreeRTOS tick.
* **Measurement Sources**:
  1. **Real ESP32-S3 Silicon Timing**: High-resolution `esp_timer_get_time()` (`1 µs`) instrumentation logged over USB-Serial/JTAG (`/dev/cu.usbmodem1101`) across the automated **15-demo** `b` sweep (`1,516` consecutive rendered frames).
  2. **Exact ELF Linker Map**: `python -m esp_idf_size --archives build/oe_optimi.map` (commit `cebc0e8`).
  3. **Reproducible C++20 Algorithmic Micro-Benchmark**: [`tests/bench_micro.cpp`](../../tests/bench_micro.cpp) compiled with `clang++ -std=c++20 -O2 -Wall -Wextra -Werror` directly against production `oe_gfx_dirty.h`, `oe_co5300_fsm.h`, `oe_ui_core.cpp`, and `oe_ui_widgets.cpp`.
  4. **Stock Baseline**: `waveshare/esp32_s3_touch_amoled_1_75 ^1.0.2` + `lvgl/lvgl ~8.4.0` + `esp_lvgl_port` + `esp_lcd_touch_cst9217` + `esp_codec_dev` (`ws-millim` `main` branch, 40 MHz QSPI, 40-line DMA strip flush).

---

## 3. Core Frame Latency: Stock BSP + LVGL vs. `optimi_embedded` (`oe_*`)

![Frame Latency Comparison](charts/01_frame_latency_stock_vs_optimi.png)

### Why Stock Cannot Hit 60 FPS on Full-Screen Transitions
At `40 MHz` QSPI (`20 MB/s` peak wire rate), transmitting `466 × 466 × 2 = 434,312 bytes` takes a hard physical minimum of **`21.72 ms`**—already exceeding the **`16.00 ms`** 60 FPS ceiling before LVGL renders a single pixel or pays per-strip `esp_lcd` callback overhead (`~24.0 ms` total wire time, `~36–38 ms` with full-screen scrolling/blending).

### How `optimi_embedded` (`oe_*`) Breaks Through to Locked 60 FPS (`10.35–12.10 ms`)
1. **80.00 MHz Half-Duplex QSPI (`40 MB/s`)**: Cuts raw square transfer to **`11.87 ms`** (`2.0×` faster).
2. **16-Band Circular Chord Clipping (`oe_co5300`)**: Skips `34,488` pixels (`15.9%`) permanently hidden behind the round 1.75" bezel (`217,156 px → 182,668 px`), dropping full-circle transfer to **`10.35 ms`** (`96.6 FPS` wire ceiling).
3. **Zero-PSRAM Stripe-Streamed DMA (`oe_co5300_push_circle_stream` + `oe_shader`)**: Synthesizes full-screen `466×466` procedural shaders (Plasma, Warp Tunnel, Liquid Metaballs, Voronoi Caustics) directly into `2×32 KB` Internal SRAM ping-pong DMA buffers while the previous band transmits over QSPI—**0 bytes of PSRAM framebuffer writes**, cutting full-screen Plasma from `21.86 ms` → **`11.69 ms`** and Shaders to **`11.01–12.10 ms`**.
4. **True 0-Frame Idle Gate (`oe_ui` + `oe_gfx`)**: When `oe_dirty_get_state() == OE_DIRTY_CLEAN` and springs settle, `oe_gfx_flush()` performs **`0` CPU paint, `0` DMA transfers, and `0` SPI bytes**.

---

## 4. Real Silicon Benchmark: All 17 Interactive Demos + Zero-Copy Swipe

![All 15 Demos 60 FPS Benchmark](charts/02_all_demos_60fps_budget.png)

Measured directly on `/dev/cu.usbmodem1101` via the automated serial sweep (`b`):

| Demo / Workload | Technique / Driver Path | Avg Frame | Max Frame | Frames | Slow (`> 16 ms`) |
| :--- | :--- | :---: | :---: | :---: | :---: |
| **1. `dithercn-bayer-globe`** | 3D shaded sphere + 4×4 Bayer dithering | **`13.76 ms`** | `14.67 ms` | `108` | **`0`** |
| **2. `matrix-digital-rain`** | Differential zero-clear glyph columns | **`6.91 ms`** | `7.62 ms` | `105` | **`0`** |
| **3. `numberflow-voyager`** | Dirty-rect mechanical rolling odometer | **`0.57 ms`** | `1.05 ms` | `55` | **`0`** |
| **4. `verlet-spider-web`** | O(N) prior-strand erase + Verlet mesh | **`12.01 ms`** | `12.92 ms` | `107` | **`0`** |
| **5. `sandspiel-falling-sand`** | 4×4 CA bowl + dirty-cell blit | **`2.28 ms`** | `3.23 ms` | `107` | **`0`** |
| **6. `animejs-spring-ripple`** | Differential spring tiles + 0-frame idle | **`3.89 ms`** | `7.01 ms` | `42` | **`0`** |
| **7. `lcars-arwes-hud`** | Live PMIC/Wi-Fi telemetry + sparkline | **`6.19 ms`** | `6.47 ms` | `6` | **`0`** |
| **8. `bytebeat-phosphor-scope`** | Dirty oscilloscope + live `oe_es8311` synth | **`7.52 ms`** | `8.00 ms` | `107` | **`0`** |
| **9. `oe-ui-kit`** | 15 dithered widgets + fonts + power profile | **`0.00 ms`** | `0.00 ms` | `0` (idle) | **`0`** |
| **10. `plasma-imu`** | Full-screen `466×466` zero-PSRAM stripe DMA + IMU | **`11.77 ms`** | `14.20 ms` | `107` | **`0`** |
| **11. `smoke-imu`** | `44×44` Q8.8 Internal-SRAM fluid + 360° IMU gravity | **`7.79 ms`** | `8.24 ms` | `107` | **`0`** |
| **12. `3d-imu-engine`** | 3D Bayer triangle rasterizer + 6-axis IMU tilt/gyro | **`9.63 ms`** | `10.51 ms` | `107` | **`0`** |
| **13. `shader-tunnel`** | `oe_shader` full-screen 3D polar warp tunnel + IMU | **`11.07 ms`** | `13.56 ms` | `107` | **`0`** |
| **14. `shader-metaballs`** | `oe_shader` 5-blob SDF metaballs (`0` div) + IMU | **`11.02 ms`** | `13.55 ms` | `107` | **`0`** |
| **15. `shader-voronoi`** | `oe_shader` 6-site Voronoi caustics (`d2-d1`) + IMU | **`12.10 ms`** | `14.71 ms` | `107` | **`0`** |
| **16. `spaceballs-sota`** | 156×156 1-bit mask ring + L1 SRAM stream + 134 BPM synth | **`12.95 ms`** | `14.94 ms` | `107` | **`0`** |
| **17. `dot-cube-zoom`** | 4,056-dot L1-SRAM strip-bucketed zoom/burst stream | **`12.21 ms`** | `14.17 ms` | `107` | **`0`** |
| **Zero-Copy Circle Swipe** | `oe_co5300_push_circle_swipe` (all 17 transitions) | **`10.34 ms`** | `10.62 ms` | `272` | **`0`** |
| **Total / Aggregate** | **All 17 Demos + Zero-Copy Swipes** | **`8.95 ms` active mean** | **`14.94 ms` worst** | **`1,765`** | **`0 (0.0%)`** |

---

## 5. Touch Bus & Display Pipeline Efficiency

![Touch and Display Bus Efficiency](charts/03_touch_and_bus_efficiency.png)

* **Stock `esp_lcd_touch_cst9217`**: Continuously polls I²C on the LVGL tick (`30–100 Hz`) with `vTaskDelay(2 ms)` between address write and read (`2.2–5.0 ms` per poll, blocking the shared I²C bus even when untouched).
* **`oe_cst9217`**: Hardware falling-edge ISR on `GPIO 11` (`std::atomic<bool>`) gates reads to **`0.00 ms` / `0` I²C transactions when idle**, and uses a single 400 kHz `i2c_master_transmit_receive()` + immediate `0xAB` handshake (**`0.35 ms`** active — **~10× faster**).
* **`oe_power` On-Demand IMU Gating**: On non-IMU demos in Balanced / Battery Saver profiles, `oe_qmi8658_set_active(false)` puts QMI8658 into standby (`CTRL7 = 0x00`, `< 15 µA`, `0` I²C polls).

---

## 6. Flash & Internal RAM Footprint (Exact Linker Map)

![Flash and RAM Footprint](charts/04_flash_and_ram_footprint.png)

Exact measurements from `python -m esp_idf_size --archives build/oe_optimi.map`:

| Component Archive | Role | Flash `.text` | Flash `.rodata` | **Total Flash** | **Static DRAM/IRAM** |
| :--- | :--- | :---: | :---: | :---: | :---: |
| `liboe_gfx.a` | 2D AA rasterizer + dirty tracker + **8 multi-family AA fonts** | `10,768 B` | `40,498 B` | **`50.06 KB`** | **`0 B`** |
| `liboe_ui.a` | **15 widgets + 4×4 Bayer dither + QWERTY + flex + FSM** | `27,405 B` | `416 B` | **`27.17 KB`** | **`0 B`** |
| `liboe_wifi.a` | Atomic 8-state Wi-Fi + SNTP + 6h sleep + auto-roam | `4,866 B` | `84 B` | **`4.87 KB`** | `972 B` |
| `liboe_co5300.a` | 80 MHz QSPI ping-pong DMA + circle/swipe/vslide/stream | `3,513 B` | `184 B` | **`3.61 KB`** | `280 B` |
| `liboe_es8311.a` | Direct I²S + ES8311 + PA FSM + stream synth + chime | `2,651 B` | `204 B` | **`2.79 KB`** | `44 B` |
| `liboe_i2c_bus.a` | AXP2101 PMIC + variant auto-detect + RTC + mutex | `2,475 B` | `12 B` | **`2.43 KB`** | `42 B` |
| `liboe_cst9217.a` | IRQ-gated touch + velocity + 5-error ESD recovery | `2,388 B` | `0 B` | **`2.37 KB`** | `191 B` |
| `liboe_power.a` | Battery Saver Profile FSM (`SM-9`) + Light Sleep + Kconfig | `1,746 B` | `0 B` | **`1.71 KB`** | `59 B` |
| `liboe_shader.a` | Zero-PSRAM stripe-streamed fragment shader engine + LUTs | `1,542 B` | `0 B` | **`1.51 KB`** | `1,537 B` (L1 LUTs) |
| `liboe_qmi8658.a` | 6-axis IMU 12-byte burst driver + standby + `-1.75C` axis map | `1,127 B` | `0 B` | **`1.11 KB`** | `19 B` |
| **Total `oe_*` SDK (10 libs)** | **8 Drivers + Shader Engine + 15-Widget Dithered UI + 8 Fonts** | **`58,481 B`** | **`41,398 B`** | **`97.62 KB`** | **`3.07 KB`** |
| *`liboe_lvgl_compat.a` (core, ext OFF)* | *Zero-refactor drop-in LVGL v8/v9 shim (`#include "lvgl.h"`)* | *`1,244 B`* | *`0 B`* | *`1.21 KB`* | *`772 B`* |
| *`liboe_lvgl_compat.a` (all 4 ext ON)* | *Core + CSS Styles (`1.40 KB`) + Grid (`1.28 KB`) + Multi-CB (`+0.45 KB` net) + Canvas/BMP/SVG (`2.65 KB`)* | *`7,174 B`* | *`0 B`* | *`7.01 KB`* | *`8.80 KB`* |
| *Stock Baseline Stack* | *Waveshare BSP + LVGL v8.4 + `lvgl_port` + `codec_dev`* | — | — | *`~495 KB`* | *`~48–75 KB`* |

* **`oe_ui` vs LVGL v8.4**: **`27.17 KB`** (with 15 widgets, built-in QWERTY keyboard, dropdowns, text input, and 4×4 Bayer dithering) vs **`~380 KB`** (**`14.0×` smaller UI framework**), consuming **`0 bytes` of internal DRAM** (`oe_ui_ctx_t` = `46.1 KB` lives cleanly in 8 MB Octal PSRAM).

---

## 7. Algorithmic Optimization Case Studies & Micro-Benchmarks

![Optimization Case Studies](charts/05_optimization_waterfall.png)

Reproducible output from [`tests/bench_micro.cpp`](../../tests/bench_micro.cpp) + silicon before/after measurements:

| Optimization Case Study | Before / Naive Baseline | `optimi_embedded` (`oe_*`) | Measured Win |
| :--- | :--- | :--- | :--- |
| **Full-Screen Plasma / Shaders** | `21.86 ms` (write PSRAM FB + read DMA) | **`11.01–11.69 ms`** (`oe_co5300_push_circle_stream`) | **`-49.4%` latency, `0` PSRAM writes** |
| **Turbulent Smoke 2D Fluid** | `31.72 ms` (`64×64` PSRAM `float` grid) | **`7.47 ms`** (`44×44` Internal-SRAM Q8.8 fixed-point) | **`-76.5%` latency (`4.25×` faster)** |
| **Dirty-Rect Overlapping Frames** (`10,000` 5-widget frames) | `10,000 / 10,000` overlapping (`3.00` rects/frame) | **`0 / 10,000`** overlapping (`2.00` rects/frame) | **100% overlap elimination, `-33%` SPI cmds** |
| **AA Arc Rasterizer Pixel Evals** (`r=216, t=10`) | `198,025 px` (2D bounding box) | **`17,460 px`** (row-wise annular chord culling) | **`91.2%` fewer pixel evaluations** |
| **`oe_ui` Flex Layout Solve** (20-widget scroll tree) | — | **`0.220 µs`** (host C++20 `-O2`) | Sub-microsecond layout |
| **`oe_ui` Modal-Aware Hit-Test** (20-widget scroll tree) | — | **`0.160 µs`** (host C++20 `-O2`) | Sub-microsecond hit-test |

---

## 8. Reliability & Correctness Improvements Over Stock

Beyond raw speed, `optimi_embedded` (`oe_*`) eliminates critical hardware & concurrency failures confirmed in the stock stack—guarded by **`34/34` host regression tests (`T01`–`T34`)** in [`tests/test_state_machines.cpp`](../../tests/test_state_machines.cpp):

1. **Display DMA Deadlocks & Sleep Races (`SM-2`, `T05`–`T07`)**: `oe_co5300` queue-error drain guard (`INV-D2`), mutex-locked sleep gate (`INV-D1`), and `+6` X-gap + 2px alignment enforcement (`INV-D3`).
2. **Audio Silence & PA Pops (`SM-4`, `T11`–`T12`)**: Boot-time `-1.75C` variant detection (`GPIO 16` MCLK vs `GPIO 42`) + `oe_es8311` pop-free `mute → silence → PA LOW` teardown (`INV-A1..A4`).
3. **Wi-Fi State Races (`SM-1`, `T01`–`T04`)**: Pure WPA2-PSK (no-PMF) + atomic 8-state `oe_wifi_fsm_t` (`INV-W1..W5`).
4. **Touch Stalls & Ghost Velocity (`SM-3`, `T08`–`T10`)**: Atomic IRQ, 45 ms contention debounce hold, 5-NACK ESD hardware reset, and single-frame velocity clearing.
5. **UI Pointer Traps, LVGL Compat + 4 Extensions & Shaders (`SM-7`, `T15`–`T28`, `T31`–`T34`)**: Drag-to-scroll handoff, modal/dropdown/keyboard hit trapping, zero-refactor `oe_lvgl_compat` + opt-in CSS styles, Grid layout, Multi-CB, and Canvas/BMP/SVG extensions, plus fixed-point shader LUT verification.
6. **Battery Saver & USB Safety (`SM-9`, `T29`–`T30`)**: `oe_power` inactivity dimming/sleep, on-demand QMI8658 standby gating (`< 15 µA`), and USB light-sleep suppression so USB-Serial/JTAG never disconnects.

---

## 9. How to Reproduce

```bash
# 1. Run 34-test state machine, oe_ui, oe_lvgl_compat (+ 4 ext), oe_shader & oe_power suite
./tests/run_tests.sh

# 2. Run C++20 algorithmic micro-benchmarks
clang++ -std=c++20 -O2 -Wall -Wextra -Werror \
  -Icomponents/oe_co5300/include -Icomponents/oe_cst9217/include \
  -Icomponents/oe_gfx/include -Icomponents/oe_ui/include \
  components/oe_ui/src/oe_ui_core.cpp components/oe_ui/src/oe_ui_widgets.cpp \
  tests/bench_micro.cpp -o /tmp/oe_optimi_bench && /tmp/oe_optimi_bench

# 3. Inspect exact ESP-IDF ELF archive sizes
source ~/esp/esp-idf/export.sh
python -m esp_idf_size --archives build/oe_optimi.map

# 4. Regenerate all 5 benchmark charts
python3 tools/gen_benchmark_charts.py

# 5. Run live 15-demo 60 FPS hardware sweep (send 'b' over USB-Serial/JTAG after flash)
idf.py -p /dev/cu.usbmodem* flash monitor
```
