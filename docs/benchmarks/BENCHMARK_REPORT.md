# Performance Benchmark Report: Stock Waveshare BSP + LVGL vs. `optimi_embedded` (`oe_*`)

> **Measured Board**: **`waveshare_esp32s3_touch_amoled_175` — Waveshare ESP32-S3-Touch-AMOLED-1.75C** (`ESP32-S3R8` @ 240 MHz active / 80 MHz idle DFS, 8 MB Octal PSRAM @ 80 MHz, 32 MB QIO Flash, `466×466` round CO5300 QSPI @ 80 MHz). Machine-readable baseline: [`boards/waveshare_esp32s3_touch_amoled_175/baseline.json`](../../boards/waveshare_esp32s3_touch_amoled_175/baseline.json). Every future board added under `boards/<id>/` maintains its own independent `baseline.json` and frame budget (`perf.frame_budget_us`).
>
> **Baseline Snapshot (`v0.1.0`)**: This report records the initial post-roadmap 17-demo silicon sweep and `v0.1.0` ELF archive sizes (`36/36` tests). For the current **`v0.3.1+`** three-way UI stack benchmark (stock BSP + LVGL 8.4 vs. LVGL 8.4 on `oe_co5300` vs. `optimi_embedded`), see [`bench/README.md`](../../bench/README.md); for current `oe_ui` / `oe_lvgl_compat` footprints, see [`docs/LVGL_PORTING.md`](../LVGL_PORTING.md); for latest measured optimization wins (`neon-fluid`, cost-aware banding, image blitter), see [`BLACKMAGIC.md`](../../BLACKMAGIC.md).

An apples-to-apples systems engineering evaluation comparing the **Stock Waveshare ESP-IDF BSP + LVGL v8.4 stack** against the post-roadmap bare-metal **`optimi_embedded` (`oe_*`)** driver SDK + **`oe_ui`** retained-mode UI library + **`oe_shader`** engine on identical **Waveshare ESP32-S3-Touch-AMOLED-1.75C** hardware.

---

## 1. Executive Summary (Post-Roadmap Silicon Verification)

| Dimension | Stock Waveshare BSP + LVGL v8.4 | `optimi_embedded` (`oe_*`) SDK (Post-Roadmap) | Improvement |
| :--- | :---: | :---: | :---: |
| **CO5300 QSPI Bus Clock** | `40.00 MHz` (`esp_lcd`) | **`80.00 MHz`** (`oe_co5300`, IRAM DMA) | **2.0× wire bandwidth** |
| **Full-Screen Frame Transfer** | `~24.00 ms` (42 FPS wire cap) | **`10.43 ms`** (96 FPS wire cap) | **2.30× faster** |
| **3D IMU Bayer Polyhedra (`280×280`)** | `~28+ ms` (PSRAM FB) | **`4.47 ms`** (`oe_co5300_push_rect_stream` + PIE SIMD) | **~6.3× faster (224 FPS eq.)** |
| **Dithered Bayer Globe (`320×320`)** | `~32+ ms` (PSRAM FB) | **`6.13 ms`** (`oe_co5300_push_rect_stream` + PIE SIMD) | **~5.2× faster (163 FPS eq.)** |
| **Verlet Spider Web (`330×322`)** | `~26+ ms` (PSRAM FB) | **`6.27 ms`** (`oe_co5300_push_rect_stream` + PIE SIMD) | **~4.1× faster (159 FPS eq.)** |
| **Full-Screen 466×466 Shaders** | `~45+ ms` (PSRAM FB + float) | **`11.09–12.16 ms`** (zero-PSRAM circle stream) | **~4× faster (60 FPS locked)** |
| **Full-Screen Swipe / Scroll** | `~36–38 ms` (26–28 FPS) | **`10.43 ms`** (60 FPS locked) | **3.5×–3.6× faster** |
| **Rolling Odometer Digit** | `~6.80 ms` | **`0.57 ms`** | **11.9× faster** |
| **Static / Idle Screen** | `5–10 ms` periodic wake @ 240 MHz | **`0.00 ms`** (`0` SPI, `10 Hz` IRQ wake @ **`80 MHz` DFS**) | **-92% idle wakeups + 3× lower idle clock** |
| **Active Touch I²C Latency** | `2.2–5.0 ms` (`vTaskDelay(2ms)`) | **`0.35 ms`** (single 400 kHz tx/rx + `<15 µs` IRQ) | **~10× faster** |
| **60 FPS Compliance (17 Demos + Swipe)** | Fails 60 FPS on full-screen motion | **`1,743 / 1,743` frames `< 16.00 ms` (`0` slow)** | **100.0% 60 FPS pass (`7.79 ms` mean)** |
| **Sub-8 ms (`>120 Hz` eq.) Demos** | 0 demos | **10 of 17 demos `< 8.00 ms`** | **2× 60 FPS headroom** |
| **Total SDK Flash Footprint** | `~495 KB` (BSP + LVGL + Codec) | **`100.14 KB` exact ELF** (10 `oe_*` libs + IRAM SIMD + 8 fonts) | **4.9× smaller stack (`14×` smaller UI lib)** |
| **Static Internal DRAM (10 `oe_*` libs)** | `~48–75 KB` (LVGL strips + tasks) | **`3.08 KB`** (`0 B` for `oe_ui` & `oe_gfx`) | **> 15× lower static DRAM** |
| **State-Machine Regression Suite** | None | **`36 / 36` host tests PASS** (`T01`–`T36`) | **Zero known races/deadlocks** |

---

## 2. Testbed & Methodology

* **Hardware**: Waveshare **ESP32-S3-Touch-AMOLED-1.75C** (`ESP32-S3R8` rev v0.2, Dual-Core Xtensa LX7 @ **240 MHz active / 80 MHz idle DFS**, **8 MB Octal PSRAM @ 80 MHz**, **32 MB QIO Flash @ 80 MHz**, Chipone **CO5300** `466×466` round AMOLED, Hynitron **CST9217** touch, QST **QMI8658** 6-axis IMU, Everest **ES8311** DAC + **NS4150B** PA, X-Powers **AXP2101** PMIC).
* **Toolchain**: ESP-IDF **v5.5.6**, `xtensa-esp32s3-elf-g++ 14.2.0`, `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`), `CONFIG_PM_ENABLE=y` + `CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`, `64 KB` Data Cache (`64 B` lines), `32 KB` Instruction Cache, `1000 Hz` FreeRTOS tick.
* **Measurement Sources**:
  1. **Real ESP32-S3 Silicon Timing**: High-resolution `esp_timer_get_time()` (`1 µs`) instrumentation logged over USB-Serial/JTAG (`/dev/cu.usbmodem1101`) across the automated **17-demo** `b` sweep (`1,743` consecutive rendered frames).
  2. **Exact ELF Linker Map**: `python -m esp_idf_size --archives build/oe_optimi.map` and `xtensa-esp32s3-elf-size -t build/esp-idf/oe_lvgl_compat/liboe_lvgl_compat.a`.
  3. **Reproducible C++20 Algorithmic Micro-Benchmark**: [`tests/bench_micro.cpp`](../../tests/bench_micro.cpp) compiled with `clang++ -std=c++20 -O2 -Wall -Wextra -Werror`.
  4. **Stock Baseline**: `waveshare/esp32_s3_touch_amoled_1_75 ^1.0.2` + `lvgl/lvgl ~8.4.0` + `esp_lvgl_port` + `esp_lcd_touch_cst9217` + `esp_codec_dev` (`ws-millim` `main` branch, 40 MHz QSPI, 40-line DMA strip flush).

---

## 3. Core Frame Latency: Stock BSP + LVGL vs. `optimi_embedded` (`oe_*`)

![Frame Latency Comparison](charts/01_frame_latency_stock_vs_optimi.png)

### Why Stock Cannot Hit 60 FPS on Full-Screen Transitions
At `40 MHz` QSPI (`20 MB/s` peak wire rate), transmitting `466 × 466 × 2 = 434,312 bytes` takes a hard physical minimum of **`21.72 ms`**—already exceeding the **`16.00 ms`** 60 FPS ceiling before LVGL renders a single pixel or pays per-strip `esp_lcd` callback overhead (`~24.0 ms` total wire time, `~36–38 ms` with full-screen scrolling/blending).

### How `optimi_embedded` (`oe_*`) Breaks Through to Sub-8 ms & Locked 60 FPS
1. **80.00 MHz Half-Duplex QSPI (`40 MB/s`) + 16-Band Circular Chord Clipping**: Skips `34,488` invisible bezel pixels (`15.9%`), dropping full-circle transfer to **`10.43 ms`** (`96 FPS` wire ceiling).
2. **Zero-PSRAM Rect & Circle Streaming (`oe_co5300_push_rect_stream` + `push_circle_stream`)**: Eliminates PSRAM clear and pixel-write traffic completely. Converts Bayer Globe (`13.76 → 6.13 ms`), Verlet Web (`12.01 → 6.27 ms`), 3D Engine (`9.63 → 4.47 ms`), Plasma (`21.86 → 11.70 ms`), Shaders (`11.09–12.16 ms`), Spaceballs native `466×466` (`13.05 ms`), and Dot-Cube (`12.54 ms`) into pure Internal-SRAM ping-pong DMA streams.
3. **ESP32-S3 PIE 128-bit SIMD (`oe_gfx_simd.h`) + `6.2 KB` IRAM Hot Kernels**: Writes 8 RGB565 pixels (16 B) per `ee.vst.128.ip` / `ee.zero.q` instruction with zero XIP/PSRAM I-cache miss stalls.
4. **True 0-Frame Idle + `esp_pm` 80 MHz DFS + `TP_INT` Hardware IRQ Wake**: Drops idle CPU wakeups by `-92%` (`125 Hz → 10 Hz`) and clocks CPU down `240 → 80 MHz` automatically whenever settled, waking in `< 15 µs` on touch.

---

## 4. Real Silicon Benchmark: All 17 Interactive Demos + Zero-Copy Swipe

![All 17 Demos 60 FPS Benchmark](charts/02_all_demos_60fps_budget.png)

Measured directly on `/dev/cu.usbmodem1101` via the automated serial sweep (`b`), comparing **Before Roadmap** vs. **After Roadmap**:

| Demo / Workload | Technique / Driver Path | Pre-Roadmap Avg | **Post-Roadmap Avg** | **Max Frame** | Frames | Slow (`> 16 ms`) |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| **1. `dithercn-bayer-globe`** | Zero-PSRAM `320×320` rect-stream + PIE SIMD | `13.76 ms` | **`6.13 ms`** (`-55.5%`) | `7.04 ms` | `108` | **`0`** |
| **2. `matrix-digital-rain`** | Differential zero-clear glyph columns | `6.91 ms` | **`6.95 ms`** | `7.91 ms` | `99` | **`0`** |
| **3. `numberflow-voyager`** | Dirty-rect mechanical rolling odometer | `0.57 ms` | **`0.57 ms`** | `1.47 ms` | `42` | **`0`** |
| **4. `verlet-spider-web`** | Zero-PSRAM `330×322` rect-stream + PIE SIMD | `12.01 ms` | **`6.27 ms`** (`-47.8%`) | `6.76 ms` | `107` | **`0`** |
| **5. `sandspiel-falling-sand`** | 4×4 CA bowl + dirty-cell blit | `2.28 ms` | **`2.30 ms`** | `3.25 ms` | `107` | **`0`** |
| **6. `animejs-spring-ripple`** | Differential spring tiles + 0-frame idle | `3.89 ms` | **`4.10 ms`** | `7.28 ms` | `38` | **`0`** |
| **7. `lcars-arwes-hud`** | Live PMIC/Wi-Fi telemetry + sparkline | `6.19 ms` | **`6.75 ms`** | `6.82 ms` | `5` | **`0`** |
| **8. `bytebeat-phosphor-scope`** | Dirty oscilloscope + Core 0 `oe_es8311` synth | `7.52 ms` | **`7.56 ms`** | `8.47 ms` | `107` | **`0`** |
| **9. `oe-ui-kit`** | 15 dithered widgets + 80 MHz DFS + IRQ idle | `0.00 ms` | **`0.00 ms`** | `0.00 ms` | `0` (idle) | **`0`** |
| **10. `plasma-imu`** | Full-screen `466×466` circle-stream + IMU | `11.77 ms` | **`11.70 ms`** | `14.26 ms` | `107` | **`0`** |
| **11. `smoke-imu`** | `44×44` Q8.8 Internal-SRAM fluid + 360° IMU | `7.79 ms` | **`7.84 ms`** | `8.32 ms` | `107` | **`0`** |
| **12. `3d-imu-engine`** | Zero-PSRAM `280×280` rect-stream + Bayer 3D | `9.63 ms` | **`4.47 ms`** (`-53.6%`) | `5.38 ms` | `107` | **`0`** |
| **13. `shader-tunnel`** | `oe_shader` IRAM polar warp tunnel + IMU | `11.07 ms` | **`11.15 ms`** | `13.66 ms` | `107` | **`0`** |
| **14. `shader-metaballs`** | `oe_shader` IRAM 5-blob SDF metaballs + IMU | `11.02 ms` | **`11.09 ms`** | `13.63 ms` | `107` | **`0`** |
| **15. `shader-voronoi`** | `oe_shader` IRAM 6-site Voronoi caustics | `12.10 ms` | **`12.16 ms`** | `14.79 ms` | `107` | **`0`** |
| **16. `spaceballs-sota`** | **Native `466×466` smooth vector poses** + 134 BPM synth | `12.95 ms` (`156²`) | **`13.05 ms`** (`466²`!) | `14.56 ms` | `107` | **`0`** |
| **17. `dot-cube-zoom`** | 4,056-dot shared L1-SRAM strip-bucket stream | `12.21 ms` | **`12.54 ms`** | `13.94 ms` | `107` | **`0`** |
| **Zero-Copy Circle Swipe** | `oe_co5300_push_circle_swipe` (all 17 transitions) | `10.34 ms` | **`10.43 ms`** | `10.69 ms` | `272` | **`0`** |
| **Total / Aggregate** | **All 17 Demos + Zero-Copy Swipes** | **`8.95 ms` mean** | **`7.79 ms` mean (`-13.0%`)** | **`14.79 ms` worst** | **`1,743`** | **`0 (0.0%)`** |

---

## 5. Touch Bus, Display Pipeline & Power Efficiency

![Touch and Display Bus Efficiency](charts/03_touch_and_bus_efficiency.png)

* **Stock `esp_lcd_touch_cst9217`**: Continuously polls I²C on the LVGL tick (`30–100 Hz`) with `vTaskDelay(2 ms)` between address write and read (`2.2–5.0 ms` per poll).
* **`oe_cst9217`**: Hardware falling-edge ISR on `GPIO 11` wakes the main FreeRTOS task directly via `vTaskNotifyGiveFromISR()` (`< 15 µs` latency, `0.00 ms` / `0` I²C transactions when idle, `0.35 ms` active — **~10× faster**).
* **`oe_power` Wearable Power Stack**: Automatic **`240 MHz ↔ 80 MHz` `esp_pm` DFS**, **`-92%`** idle wakeups (`125 Hz → 10 Hz`), on-demand QMI8658 standby (`< 15 µA`), CO5300 `0x39 IDMON` 8-color AOD mode in Battery Saver dimmed state, and USB-safe battery Light Sleep (`~1.5–3 mA`).

---

## 6. Flash & Internal RAM Footprint (Exact Linker Map)

![Flash and RAM Footprint](charts/04_flash_and_ram_footprint.png)

Exact measurements from `python -m esp_idf_size --archives build/oe_optimi.map`:

| Component Archive | Role | Flash `.text` | Flash `.rodata` | IRAM `.text` | **Total Flash** | **Static DRAM** |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| `liboe_gfx.a` | PIE SIMD + IRAM 2D AA rasterizer + **8 AA fonts** | `7,396 B` | `40,498 B` | `4,809 B` | **`51.47 KB`** | **`0 B`** |
| `liboe_ui.a` | **15 widgets + 4×4 Bayer dither + QWERTY + flex + FSM** | `27,401 B` | `416 B` | `0 B` | **`27.17 KB`** | **`0 B`** |
| `liboe_wifi.a` | Atomic 8-state Wi-Fi + SNTP + 6h sleep + auto-roam | `4,866 B` | `84 B` | `0 B` | **`4.87 KB`** | `972 B` |
| `liboe_co5300.a` | 80 MHz QSPI IRAM DMA + circle/rect stream + AOD | `3,832 B` | `184 B` | `569 B` | **`4.48 KB`** | `281 B` |
| `liboe_es8311.a` | Direct I²S + ES8311 + PA FSM + stream synth + chime | `2,651 B` | `204 B` | `0 B` | **`2.79 KB`** | `44 B` |
| `liboe_i2c_bus.a` | AXP2101 PMIC + variant auto-detect + RTC + mutex | `2,475 B` | `12 B` | `0 B` | **`2.43 KB`** | `42 B` |
| `liboe_cst9217.a` | IRQ-wake touch + velocity + 5-error ESD recovery | `2,408 B` | `0 B` | `68 B` | **`2.42 KB`** | `159 B` |
| `liboe_power.a` | Battery Saver FSM (`SM-9`) + `esp_pm` DFS + Light Sleep | `1,955 B` | `0 B` | `0 B` | **`1.91 KB`** | `64 B` |
| `liboe_shader.a` | IRAM stripe-streamed fragment shader engine + LUTs | `760 B` | `0 B` | `782 B` | **`1.51 KB`** | `1,537 B` (L1 LUTs) |
| `liboe_qmi8658.a` | 6-axis IMU 12-byte burst driver + standby + `-1.75C` map | `1,127 B` | `0 B` | `0 B` | **`1.11 KB`** | `19 B` |
| **Total `oe_*` SDK (10 libs)** | **8 Drivers + Shader + 15-Widget UI + SIMD + DFS + 8 Fonts** | **`54,871 B`** | **`41,398 B`** | **`6,228 B`** | **`100.14 KB`** | **`3.08 KB`** |
| *`liboe_lvgl_compat.a` (core, ext OFF)* | *Zero-refactor drop-in LVGL v8/v9 shim (`#include "lvgl.h"`)* | *`1,244 B`* | *`0 B`* | *`0 B`* | *`1.21 KB`* | *`772 B`* |
| *`liboe_lvgl_compat.a` (all 4 ext ON)* | *Core + CSS Styles (`1.40 KB`) + Grid (`1.28 KB`) + Multi-CB (`+0.45 KB` net) + Canvas/BMP/SVG (`2.65 KB`)* | *`7,174 B`* | *`0 B`* | *`0 B`* | *`7.01 KB`* | *`8.80 KB`* |
| *Stock Baseline Stack* | *Waveshare BSP + LVGL v8.4 + `lvgl_port` + `codec_dev`* | — | — | — | *`~495 KB`* | *`~48–75 KB`* |

---

## 7. Optimization Roadmap Case Studies & Silicon Validation

![Optimization Case Studies](charts/05_optimization_waterfall.png)

| Optimization Case Study | Before / Baseline | After `optimi_embedded` (`oe_*`) | Measured Silicon Win |
| :--- | :--- | :--- | :--- |
| **CO5300 Full-Screen Transfer** | `24.00 ms` (40 MHz square) | **`10.43 ms`** (80 MHz 16-band circle) | **`-56.5%` latency (`2.30×` faster)** |
| **Dithered Bayer Globe (`320×320`)** | `13.76 ms` (PSRAM viewport clear) | **`6.13 ms`** (`push_rect_stream` + PIE SIMD) | **`-55.5%` latency (`2.24×` faster)** |
| **3D IMU Bayer Engine (`280×280`)** | `9.63 ms` (PSRAM viewport clear) | **`4.47 ms`** (`push_rect_stream` + PIE SIMD) | **`-53.6%` latency (`2.15×` faster)** |
| **Verlet Spider Web (`330×322`)** | `12.01 ms` (PSRAM strand erase) | **`6.27 ms`** (`push_rect_stream` + PIE SIMD) | **`-47.8%` latency (`1.92×` faster)** |
| **Full-Screen Plasma / Shaders** | `21.86 ms` (PSRAM FB + read DMA) | **`11.09–11.70 ms`** (`push_circle_stream`) | **`-49.3%` latency, `0` PSRAM writes** |
| **Turbulent Smoke 2D Fluid** | `31.72 ms` (`64×64` PSRAM `float`) | **`7.84 ms`** (`44×44` Internal-SRAM Q8.8) | **`-75.3%` latency (`4.05×` faster)** |
| **Idle CPU Wakeups & Clock** | `125 Hz` `vTaskDelay(8ms)` @ `240 MHz` | **`10 Hz` `TP_INT` IRQ @ `80 MHz` DFS** | **`-92%` wakeups, `3×` lower idle clock** |
| **Dual-Core Per-Band Split (Negative Result)** | `12.10 ms` (single-core Voronoi) | `13.18 ms` (16× cross-core IPIs) | **Measured `+1.08 ms` overhead → reverted!** |
| **Dirty-Rect Overlapping Frames** (`10,000` frames) | `10,000 / 10,000` overlapping (`3.00` rects) | **`0 / 10,000`** overlapping (`2.00` rects) | **100% overlap elimination, `-33%` SPI cmds** |

---

## 8. Reliability & Correctness Improvements Over Stock

Guarded by **`36/36` host regression tests (`T01`–`T36`)** in [`tests/test_state_machines.cpp`](../../tests/test_state_machines.cpp):

1. **Display DMA Deadlocks, Sleep & AOD (`SM-2`, `T05`–`T07`)**: Queue-error drain guard (`INV-D2`), mutex-locked sleep/AOD gate (`INV-D1`), and `+6` X-gap + 2px alignment (`INV-D3`).
2. **Audio Silence & PA Pops (`SM-4`, `T11`–`T12`)**: Boot-time `-1.75C` variant detection (`GPIO 16` MCLK) + `oe_es8311` pop-free `mute → silence → PA LOW` teardown (`INV-A1..A4`).
3. **Wi-Fi State Races (`SM-1`, `T01`–`T04`)**: Pure WPA2-PSK (no-PMF) + atomic 8-state `oe_wifi_fsm_t` (`INV-W1..W5`).
4. **Touch Stalls, Ghost Velocity & IRQ Wake (`SM-3`, `T08`–`T10`)**: Atomic IRQ + `vTaskNotifyGiveFromISR`, 45 ms contention hold, 5-NACK ESD reset, and single-frame velocity clearing.
5. **UI, LVGL Compat (+ 4 Extensions), Shaders, PIE SIMD & Fast AA Arcs (`T15`–`T28`, `T31`–`T36`)**: Pointer capture, dropdown/keyboard traps, opt-in CSS/Grid/Multi-CB/Media extensions, SIMD boundary guards, and zero-`sqrtf` annular SDF accuracy bounds.
6. **Wearable Power, `esp_pm` DFS & USB Safety (`SM-9`, `T29`–`T30`)**: `240↔80 MHz` DFS, CO5300 `0x39 IDMON` AOD, QMI8658 standby gating, and USB light-sleep suppression.

---

## 9. How to Reproduce

```bash
# 1. Run 36-test state machine, oe_ui, oe_lvgl_compat (+ 4 ext), oe_shader, oe_power & SIMD suite
./tests/run_tests.sh

# 2. Inspect exact ESP-IDF ELF archive sizes
source ~/esp/esp-idf/export.sh
python -m esp_idf_size --archives build/oe_optimi.map

# 3. Regenerate all 5 benchmark charts
python3 tools/gen_benchmark_charts.py

# 4. Run live 17-demo 60 FPS hardware sweep (send 'b' over USB-Serial/JTAG after flash)
idf.py -p /dev/cu.usbmodem* flash monitor
```
