# BLACKMAGIC.md — Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C

Board- and panel-specific performance tricks measured on the **Waveshare ESP32-S3-Touch-AMOLED-1.75C** (`waveshare_esp32s3_touch_amoled_175`: ESP32-S3R8 @ 240 MHz, 8 MB OPI PSRAM, 466×466 round Chipone **CO5300** QSPI AMOLED @ 80 MHz).

For cross-board / SoC-wide / SDK-wide tricks (compiler codegen, SWAR pixel maths, Core 1 pipelining, `oe_ui` band budgeting, USB-FS I/O), see the root [`BLACKMAGIC.md`](../../BLACKMAGIC.md).

---

## CO5300 466×466 Round QSPI Panel

### 1. Zero-ISR `spi_device_polling_start/end` + cached `CASET` beats async SPI queueing
* **Symptom**: `spi_device_queue_trans` / `get_trans_result` fires an SPI ISR + FreeRTOS queue wakeup on every band (16 ISRs/frame). Pipelining `CASET`/`RASET`/`RAMWR` as 3 queued transactions tripped **48 ISRs/frame** and slowed CPU-bound shaders by +0.2–0.5 ms.
* **Trick**: Kick off hardware GDMA with `spi_device_polling_start()`, synthesize the next band in parallel on Core 0, then wait with `spi_device_polling_end()` (register bit check, **0 ISRs, 0 queue wakeups**). Send `0x2A`/`0x2B` with `SPI_TRANS_USE_TXDATA` and skip redundant `0x2A` when `x0..x1` matches the previous band (the 4 middle bands share `0..465`). Mark all `push_circle_*` band-fill helpers `IRAM_ATTR`.
* **Where**: `components/oe_co5300/src/oe_co5300.cpp` (`push_bands_generic`, `push_rect_polling_pingpong`).
* **Bought**: `zero-copy-circle-swipe` **10.43 → 9.98 ms** (sub-10 ms 466×466 round swipe), `shader-tunnel` **12.67 → 12.01 ms**, `shader-metaballs` **12.89 → 12.22 ms**, `plasma-imu` **11.74 → 11.33 ms**, `dot-cube-zoom` **12.53 → 12.10 ms**. Coalescing consecutive same-`[x0..x1]` circle bands under one `RASET` + `SPI_TRANS_CS_KEEP_ACTIVE` run and switching `oe_co5300_push_rect*` to zero-ISR polling ping-pong GDMA cut `disp_circle_full` **9.97 → 9.92 ms**, `32×32` dirty-rect flushes **149.7 → 124.2 µs** (**−17.0%**), and lock-free `s_brightness` caching cut unchanged `0x51` calls **29.6 → 1.0 µs** (**29.6×**).

### 2. Stream demos: synthesize directly into CO5300's 16 chord DMA bands
* **Trick**: `oe_co5300_push_circle_stream()` pushes only the 182,668 visible chord pixels (instead of 217,156 square pixels) and calls back for each band while the previous one transmits, overlapping per-pixel synthesis with the ~10.3 ms 80 MHz QSPI transfer.
* **Measure the slack before planning on it**: `neon-fluid` tried running its simulation in the callbacks' idle time, but its 2×2-block renderer already used 9.6 ms of the 11.9 ms stream, leaving only 1.7 ms. Always time callbacks (`render` vs `stream`) first.
* **Where**: `components/oe_co5300/src/oe_co5300.cpp`, `oe_demos/demos/demo_fluid.cpp`, `components/oe_shader/src/oe_shader.cpp`.

### 3. Bin sprites into CO5300's exact 16 circle-stream bands
* **Trick**: One counting sort keyed by `(strip, depth bucket)` scatters 4-byte sprite records into an SRAM pool so each strip is a contiguous far-to-near run. Match the strip heights to **CO5300's exact 16 circle-stream bands** (`22, 26, 28, 30, 32×8, 30, 28, 26, 20` rows) instead of fixed 32-row strips, so each DMA band walks exactly one strip.
* **Pitfall**: A band spanning two strips paints the second strip's far sprites over the first strip's near ones where they straddle. Host tools and tests must fill frames in the same bands (`fill_frame()`); `T101` catches regressions.
* **Where**: `oe_demos/demos/dot_burst.h` (`k_band_h`, `stage_finish`, `fill_band`).
* **Bought**: One visit per sprite instead of ~2 (with 4-px radial BG: sprites **8.4 → 6.2 ms**).

### 4. Circular-mask culling on Core 1 + precomputed `ix/fx` LUT for 466×466 round
* **Trick**: Clip `pass_pressure()` to `s.lo[y]..s.hi[y]` and `shade_rows()` to `s.dlo[y]..s.dhi[y]` (skips 22% invisible corner cells outside the 466 px circle on Core 1), precompute `ix[233]`/`fx[233]` (466 B DRAM) for Core 0 `render_band()`, and let `render_band()` inline into `IRAM_ATTR fluid_band()`.
* **Where**: `oe_demos/demos/fluid_sim.h`, `oe_demos/demos/demo_fluid.cpp`.
* **Bought**: `neon-fluid` **12.63 → 11.38 ms** avg (**14.96 → 13.67 ms** max, **−1.25 ms**).

### 5. Circular PackBits RGB565-BE RLE for 466×466 AMOLED capture
* **Trick**: Encode only visible circular spans (`170.6 kpx` = 341 KB raw vs 434 KB square, −21%) with PackBits RLE (`0..127` run, `128..255` literal) instead of naive 3-byte `[run, hi, lo]` RLE (which expands smooth gradients by +50%).
* **Where**: `oe_demos/video_rec.h` (`vrec_encode_circle_rle`).
* **Bought**: 55.2–72.0 KB/frame on `neon-fluid` (4.7–6.2× smaller than raw, < 0.8% worst-case overhead; 900 frames / 15 s @ 60 FPS in 103 s).

---

## Board Peripherals & Variant Constraints

### 6. CST9217 IRQ-gated touch eliminates idle I²C polling
* **Trick**: Gate all CST9217 reads on `TP_INT` (GPIO 11 falling edge) instead of polling on `I2C_NUM_0`.
* **Bought**: Active touch read latency **0.35 ms**, idle **0 I²C transactions/s**, `< 15 µs` wake from `80 MHz` DFS idle.

### 7. Board-specific RF & hardware guardrails
* **Antenna TX power cap**: Cap Wi-Fi TX power at `52` (`13 dBm`, `HT20`) via `board.yaml` `radio.rf` for linear TX on the Waveshare PCB antenna without brownout/retransmit spikes.
* **Variant pinout (`-1.75` vs `-1.75C`)**: `TCA9554` at `0x20` distinguishes bare `-1.75` (`MCLK=42`, `LCD_RST=39`, `TP_RST=40`) from cased `-1.75C` (`MCLK=16`, `LCD_RST=1`, `TP_RST=2`). Latched once in `boards/waveshare_esp32s3_touch_amoled_175/board.cpp` (SM-17 `INV-BD2`).
