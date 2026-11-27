# BLACKMAGIC.md — Performance Tricks That Actually Paid Off

A living log of performance tricks for the ESP32-S3 + CO5300 stack, each with the measurement that justified it. It complements the design-level notes in [`docs/optimizations/`](docs/optimizations/README.md) and the rules in [`docs/DEVELOPING.md`](docs/DEVELOPING.md) §3.

**Rules for this file** (see [`AGENTS.md`](AGENTS.md) §4):

* Add an entry whenever you learn a trick or a pitfall that changed a measured number. Say where it is used and what it bought.
* Re-evaluate entries when the toolchain, ESP-IDF, clocks or the code around them change: re-measure, then update or delete. A wrong entry is worse than none.
* Numbers are from the board (ESP32-S3 at 240 MHz, 80 MHz QSPI) unless marked "host".

---

## Compiler & code generation

### 1. `switch` in a pixel loop is a compare chain (ESP-IDF uses `-fno-jump-tables`)
* **Symptom**: a per-pixel `switch (format)` costs a dozen compares and branches per sample.
* **Trick**: template the loop on the case (`template <Kind K>` + `if constexpr`) and dispatch **once per draw call**.
* **Where**: `components/oe_ui/src/oe_ui_image.cpp` (`fetch_row<K>`, `OE_IMG_DISPATCH`).
* **Bought**: image rotation 14.4 ms → 7.7 ms average frames in the ui-kit spin.

### 2. Check that hot helpers are really inlined
* **Symptom**: `put()` (shade + write one pixel) was emitted as a separate 320-byte function and called for every pixel.
* **Trick**: `__attribute__((always_inline))`, and give the common no-shading case its own lean `put_plain()`, selected once per call.
* **Check**: `xtensa-esp32s3-elf-nm -C --size-sort -S <obj>`: a helper that appears as its own symbol isn't inlined.
* **Bought**: plain image blit 234 → 119 ns/px.

### 3. Framebuffer stores alias `int16_t` fields
* **Symptom**: storing to a `uint16_t *` framebuffer may alias any `int16_t`/`uint16_t` struct field reachable through a reference (e.g. `oe_gfx_rect_t`). GCC then reloads loop bounds and spills pointers every pixel.
* **Trick**: copy bounds, strides and pointers into `const` locals before the loop; mark the destination `__restrict`.
* **Where**: `oe_ui_image.cpp` `draw_plain_kp` / `draw_xform_k`. The disassembly showed ~40 instructions and stack spills per pixel before.

### 4. Template specialisation costs Flash: specialise only the common cases
* **Trap**: 13 formats × 2 shading variants × 2 loops grew `liboe_ui.a` from 55 KB to 128 KB.
* **Trick**: specialise the formats converters emit by default (RGB565 BE/LE, v8 TRUE_COLOR_ALPHA, RGB565A8, ARGB8888); everything else shares one runtime-switch instantiation. Rare paths, such as bilinear edge pixels, use the generic fetch.
* **Bought**: 128 KB → 85 KB with no measurable loss on the common formats.

### 5. Pay only for what is used: install code through an ops table
* **Trick**: the renderer calls optional subsystems through a pointer table set by their `*_create()` (`oe_ui_img_ops`). With `--gc-sections`, an app that never creates an image links none of the ~28 KB of image code.
* **Check**: grep the link map of an app that does not use the feature (`bench/oe`).

---

## Pixel maths

### 6. RGB565 lerp on packed lanes
* **Trick**: spread a 565 pixel into one word, `(c | c << 16) & 0x07E0F81F` (G in bits 21..26, R in 11..15, B in 0..4). Each lerp is then `((a * (32 - t) + b * t) >> 5) & mask` with 5-bit weights: 2 multiplies for all three channels instead of 6, and no unpacking.
* **Where**: bilinear image sampling, the fluid demo's band renderer.
* **Note**: weights must stay ≤ 32, or the lanes overflow into each other.

### 7. Shade per cell, interpolate per pixel
* **Trick**: anything expensive (tonemap, bloom, specular from a height field) runs once per simulation cell (44×44); pixels only interpolate the packed results in 2×2 blocks.
* **Where**: `oe_demos/demos/fluid_sim.h`.

### 8. Replace per-cell divides with a reciprocal table
* **Trick**: `x / len` with `len` < 512 becomes `(x * recip[len]) >> 16`, where `recip[i] = 65535 / (i + 1)`. Use 64-bit intermediates when `x` can exceed 2^15.
* **Where**: vorticity confinement in `fluid_sim.h`.

### 9. Box blur with running sums
* **Trick**: a separable box blur updates one running sum per row and per column (add the entering sample, subtract the leaving one), so the cost doesn't grow with the radius. Divide by multiplying: `/25` ≈ `* 41 >> 10`.

---

## Memory

### 10. Measure before blaming PSRAM
* **Trick**: copy the source to internal RAM, re-time, and also time bare stores into the destination. In the image case all three timings were identical to the microsecond, so the loop was compute-bound and memory placement didn't matter. Moving the fluid pressure field to SRAM didn't help either (3.4 ms both ways).
* **Also check**: the CPU clock at the time of the measurement (`esp_clk_cpu_freq()`); DFS may have it at 80 MHz.

---

## Display pipeline

### 11. The dirty-rect merge can undo banding
* **Symptom**: a small rect painted beside a repaint band overlaps or sits near it; the merge rule (merged area ≤ 1.5× the sum) turns both into one rect taller than a band. Seen as 17.5 ms frames when a spinner animated during a scroll repaint.
* **Trick**: while a band cycle runs, small updates join the cycle instead (`INV-U9`, `T76`).

### 12. Budget bands by cost, not pixels
* **Symptom**: a full-repaint band holding a bilinear-rotated image took 12.5 ms to render (+ 4.4 ms push).
* **Trick**: estimate cost as pixels + a per-pixel surcharge for expensive content (`OE_UI_IMG_COST_*`, calibrated on the board: bilinear ~460 ns per transformed-box pixel vs ~100 ns for a typical band pixel) and shrink the band until it fits. Expensive content then spreads over more, smaller bands (`T81`).

### 13. Redraw only what a value change touched (LVGL's trick)
* **Trick**: invalidate the knob strip, the bar's fill end, or the swept arc span plus the centre text, not the whole widget (`oe_ui_invalidate_value()`; spinners repaint only the arc spans their ends moved through).
* **Bought**: widget scene 7.66 → 2.10 ms; pushed pixels 35.3 → 6.3 kpx per frame.

### 14. Stream demos: synthesise into the DMA bands
* **Trick**: `oe_co5300_push_circle_stream()` calls back for each band while the previous one transmits, so per-pixel synthesis overlaps the ~10.3 ms QSPI transfer.
* **Measure the slack before planning on it**: the fluid demo tried running its simulation in the callbacks' idle time, but its 2×2-block renderer already used 9.6 ms of the 11.9 ms stream, so only 1.7 ms of jobs fit. Time the callbacks (`render` vs `stream`) first.

### 15. Coarse-grained work on core 1
* **Trick**: core 1 only runs the 1 Hz telemetry task, so a self-contained per-frame job (a whole simulation step) can run there while core 0 renders and streams. Double-buffer whatever the renderer reads (colours, particle positions), hand off with one binary semaphore each way per frame, and publish (swap) after both finish.
* **Why not finer**: splitting the band rendering itself across cores was measured earlier at 0.40–1.08 ms of inter-processor-interrupt overhead per frame and reverted; one hand-off per frame costs microseconds.
* **Where**: `demo_fluid.cpp` (`fluid_worker`).
* **Bought**: neon-fluid 17.5 ms → 12.31 ms avg (14.52 max) at the time; core 0 waits 2 µs for the simulation.

### 16. Pixel renderers: 2×2 blocks of packed-lane lerps cost ~40 cycles each
* **Measured**: the fluid band renderer (precomputed per-row vertical lerp, then one horizontal packed-lane lerp, byte swap and two 32-bit stores per 2×2 block) runs 54k blocks in 9.6–10.7 ms (more with a finer source grid), about 40–45 cycles per block. Budget full-screen streamed effects at roughly that per 4 pixels.

### 17. Keep hot scratch arrays off a big stack frame
* **Symptom**: Xtensa `l32i`/`s16i` reach at most ~1 KB from the stack pointer. A loop with ~1.3 KB of stack scratch rows compiled every access into `movi` + `add` + load, plus spills; the fluid shading pass ran at ~195 cycles per cell.
* **Trick**: put scratch rows in a static/state struct (internal SRAM) and walk them through local pointers.
* **Bought**: fluid shading 6.3 → 4.9 ms (core 0 alone).

### 18. Two grids: coarse physics, fine colour
* **Trick**: what you see is the dye, and the expensive part of a fluid is the pressure solve. Run velocity / pressure on 44×44 and advect + shade the dye on a finer grid. Advecting dye samples the coarse velocity through per-row fixed-weight interpolation tables.
* **Sizing lesson**: 88×88 dye (4× cells) put core 1 at 16–18 ms; 66×66 (2.25×) fits at 11.9 ms. Estimate from measured per-cell costs, not from host timings: the device shading pass was ~2× slower relative to the pressure solve than on the host.

### 19. Pack multi-channel fields into one word
* **Trick**: dye as `R | G << 8 | B << 16` per cell: one load per bilinear tap instead of three planes, and with 8-bit weights summing to 256, R and B interpolate together in 16-bit lanes. Also lets the shading pass derive luma on the fly instead of keeping a separate buffer.
* **Bought**: modest (dye advection 4.8 → 4.3 ms at 88×88); packing mattered less than expected because the pass was compute-bound.

### 20. Expect ~35% slowdown when both cores are busy
* **Measured**: the fluid shading pass took 5.7 ms on an idle core 0 and 7.7 ms on core 1 while core 0 streamed (shared cache / memory). Budget core-1 work with the concurrent number.

### 21. Logging inside a timed frame is a frame spike
* **Symptom**: a once-a-second `ESP_LOGI` from inside the frame (and from the other core) pushed the fluid demo's max frame to 15.9 ms.
* **Trick**: profile with `ESP_LOGD` or log after the frame is timed; keep `[SLOW_FRAME]` style reporting outside the measured span.

### 22. Lookup tables for per-cell transcendental maths
* **Trick**: a 64-entry `exp(-k/8)` table replaces `expf` in splat brushes (~800 calls per frame). Together with #21 it took the fluid demo from 13.7 to 12.6 ms average.

---

## USB / Host I/O & Memory Headroom

### 23. Don't hoard internal SRAM for compute-bound buffers — it starves task stacks
* **Symptom**: bumping `fluid_worker`'s stack from 3,072 → 4,096 B while `s_p`/`s_div` held 12.7 KB of internal SRAM caused `xTaskCreatePinnedToCore()` to fail silently and fall back to Core 0 (`neon-fluid`: 12.63 → 17.41 ms, 84/84 slow frames).
* **Trick**: move compute-bound buffers (`s_p`/`s_div`, already proven neutral at 3.4 ms in #10) to PSRAM so internal SRAM stays free for DMA and Core 1 task stacks.
* **Where**: `oe_demos/demos/demo_fluid.cpp` (`fluid_init`).
* **Bought**: restored 12.63 ms avg / 14.96 ms max (0 slow frames) and freed 12.7 KB internal SRAM.

### 24. USB-Serial/JTAG TX: `vTaskDelay(1)` per 64-byte packet caps throughput at ~60 KB/s
* **Symptom**: calling `vTaskDelay(1)` whenever `usb_serial_jtag_ll_txfifo_writable()` is false throttles USB-FS to 1 packet per 1 ms tick (59.8 KB/s).
* **Trick**: spin-poll with `esp_rom_delay_us(15)` for the first 2 ms (USB-FS IN tokens arrive in ~50–150 µs), fall back to `vTaskDelay(1)` on real stalls, and yield `vTaskDelay(1)` once every 32 KB to feed the TWDT.
* **Where**: `oe_demos/video_rec.h` (`vrec_write_all`).
* **Bought**: 59.8 → 502.5 KB/s (8.4× faster; 300-frame capture dropped from ~400 s to 43.1 s).

### 25. macOS USB Bulk-IN URB deadlock on exact 64-byte multiples (`len % 64 == 0`)
* **Symptom**: macOS `AppleUSBCDCACMData` uses 16 KB Bulk-IN URBs that only complete early on a short packet (< 64 B). Because ESP32-S3's `usb_serial_jtag_ll_txfifo_flush()` does not emit a Zero-Length Packet on an empty FIFO, payloads whose length is an exact multiple of 64 B (`61,568`, `101,952`) stall host `read()` at the last 16 KB boundary (`49,152`, `98,304`).
* **Trick**: append a 1-byte short-packet trailer (`0xAA`) whenever `(len & 63) == 0` (skipped by the next frame's `"OEVF"` sync token).
* **Where**: `oe_demos/video_rec.h` (`vrec_run_session`).
* **Bought**: eliminated deterministic mid-capture hangs across 900+ consecutive frames (0 errors).

### 26. Circular PackBits RGB565-BE RLE for AMOLED frame capture
* **Trick**: encode only visible circular spans (`170.6 kpx` = 341 KB raw vs 434 KB square, −21%) with PackBits RLE (`0..127` run, `128..255` literal) instead of naive 3-byte `[run, hi, lo]` RLE (which expands smooth gradients by +50%).
* **Where**: `oe_demos/video_rec.h` (`vrec_encode_circle_rle`).
* **Bought**: 55.2–72.0 KB/frame on `neon-fluid` (4.7–6.2× smaller than raw, < 0.8% worst-case overhead; 900 frames / 15 s @ 60 FPS in 103 s).

### 27. Zero-ISR `spi_device_polling_start/end` + cached `CASET` beats async SPI queueing
* **Symptom**: `spi_device_queue_trans`/`get_trans_result` fires an SPI ISR + FreeRTOS queue wakeup on every band (16 ISRs/frame). Trying to pipeline `CASET`/`RASET`/`RAMWR` as 3 queued transactions tripped **48 ISRs/frame** and slowed CPU-bound shaders by +0.2–0.5 ms.
* **Trick**: kick off hardware GDMA with `spi_device_polling_start()`, synthesize the next band in parallel on Core 0, then wait with `spi_device_polling_end()` (register bit check, **0 ISRs, 0 queue wakeups**). Send `0x2A`/`0x2B` with `SPI_TRANS_USE_TXDATA` and skip redundant `0x2A` when `x0..x1` matches the previous band (4 middle bands share `0..465`). Mark all `push_circle_*` band-fill helpers `IRAM_ATTR`.
* **Where**: `components/oe_co5300/src/oe_co5300.cpp` (`push_bands_generic`).
* **Bought**: `zero-copy-circle-swipe` **10.43 → 9.98 ms** (first sub-10 ms 466×466 round swipe), `shader-tunnel` **12.67 → 12.01 ms**, `shader-metaballs` **12.89 → 12.22 ms**, `plasma-imu` **11.74 → 11.33 ms**, `dot-cube-zoom` **12.53 → 12.10 ms**.

### 28. `-O3` bloats Flash by +100 KB and hurts ICache; `-O2 -fno-math-errno` is the sweet spot
* **Measured**: adding `-O3` to `oe_co5300`/`oe_gfx`/`oe_ui`/`oe_shader` grew `oe_optimi.bin` by **+101 KB** (`0x129b20 → 0x142550`) and slowed `shader-voronoi`/`plasma` via 32 KB ICache pressure. Dropping `-O3` while keeping `-fno-math-errno -fno-trapping-math` reclaimed 100 KB (+1.3 KB net) and ran faster on every demo.

### 29. Kill per-scanline `sqrtf()` and integer divides with incremental steppers, Q16.16 DDA & LUTs
* **Symptom**: `spaceballs-sota` zoomed to `1.92×` on beat cuts, triggering ~8,000 `sqrtf()` calls/frame (`band_fill_disc`/`ellipse`) + ~12,000 divides/frame (`band_fill_tri`) and spiking to 17.5 ms.
* **Trick**: bit-exact integer incremental stepper (`rem -= 2*dy + 1`) for discs, a 258-entry Q15 `sqrt` LUT for ellipses, split upper/lower Q16.16 DDA edges for triangles, and skip 105 KB PSRAM chrome clears when palette index didn't change.
* **Where**: `oe_demos/demos/demo_spaceballs.cpp`.
* **Bought**: `spaceballs-sota` **13.05 → 11.42 ms** avg (**14.61 → 13.13 ms** max, **−1.63 ms**).

### 30. Circular-mask culling on Core 1 + precomputed `ix/fx` LUT on Core 0
* **Trick**: clip `pass_pressure()` to `s.lo[y]..s.hi[y]` and `shade_rows()` to `s.dlo[y]..s.dhi[y]` (skips 22% invisible corner cells on Core 1), precompute `ix[233]`/`fx[233]` (466 B DRAM) for Core 0 `render_band()`, and let `render_band()` inline into `IRAM_ATTR fluid_band()`.
* **Xtensa linker gotcha**: never put `IRAM_ATTR` on `inline` C++ functions in headers (causes `l32r: literal placed after use`); put `IRAM_ATTR` on the caller in the `.cpp` and let it inline.
* **Where**: `oe_demos/demos/fluid_sim.h`, `oe_demos/demos/demo_fluid.cpp`.
* **Bought**: `neon-fluid` **12.63 → 11.38 ms** avg (**14.96 → 13.67 ms** max, **−1.25 ms**).

### 31. Byte-swap-free 32-bit SWAR RGB565-BE halving + packed-lane `blend_be` + black-AMOLED glyph LUT
* **Trick**:
  * Halve two big-endian RGB565 pixels in place with **zero byte-swaps**: `w = ((w >> 1) & 0x6F7B6F7Bu) | ((w & 0x00010001u) << 15)` (exhaustively verified bit-exact across all 65,536 values).
  * Use 5-bit packed-lane SWAR (`0x07E0F81Fu`) in `oe_gfx::blend_be()` and `oe_ui_image::mix565()`, plus a 16-entry `black_lut[16]` and 2-pixel empty-byte skip in `blit_glyph_4bit()`.
  * Cache the 256-entry gradient LUT across bands in `oe_ui_grad.cpp` (keyed on stop/dither contents) and place `k_atan`/`k_bayer4` in `DRAM_ATTR`.
* **Where**: `components/oe_ui/src/oe_ui_render.cpp`, `oe_ui_image.cpp`, `oe_ui_grad.cpp`, `components/oe_gfx/src/oe_gfx.cpp`.
* **Bought**: `lcars-arwes-hud` **6.78 → 6.49 ms** (−4.3%), `numberflow-voyager` **0.56 → 0.51 ms** (−9%), and 4–6× faster modal/dropdown dimming.

### 32. A modal's dimmed backdrop doubles band cost: count it in the band budget
* **Symptom**: opening an `lv_msgbox` (modal) over the busy ui-kit screen repaints the whole screen in bands, and each band also dims every pixel behind the modal (a PSRAM read-modify-write after painting it). Three bands of 72,696 px took **19.98 / 20.99 / 29.40 ms** (16.6-25.0 ms until the push).
* **Trick**: `band_extra_cost()` adds `OE_UI_MODAL_DIM_COST` (1) per band pixel while a modal is visible on the active screen, so the cost-aware bands (#12, `INV-U9`) shrink to about half the rows and the repaint spreads over more frames.
* **Where**: `components/oe_ui/src/oe_ui_render.cpp` (`band_extra_cost`).
* **Bought**: msgbox open / close on card 13: max **29.40 → 12.52 ms**, 0 slow frames (open takes ~2× the frames, each under budget).

### 33. Gradient-filled children cost like a gradient screen: count them in the bands
* **Symptom**: the TILES screen (three full-screen tiles with radial gradient backgrounds) repainted in bands of 72,696 px that took **16.44-17.60 ms** (12.1-13.2 ms until the push). Band budgeting added extra bands for the screen's own gradient but not for a gradient on a card or tile.
* **Trick**: `band_extra_cost()` charges every visible object with a radial (+1 per pixel) or conical (+2) gradient over its overlap with the band, the same weights `oe_ui_grad_extra_bands()` uses for the screen.
* **Where**: `components/oe_ui/src/oe_ui_render.cpp` (`band_extra_cost`).
* **Bought**: TILES repaints max **17.60 → 13.87 ms**, 0 slow frames.

### 34. Swipe pages by compositing two snapshots, not by repainting them
* **Symptom**: a full-screen page swipe by repainting would redraw two busy pages every frame (gradients, arcs, labels): several bands per frame, far over budget.
* **Trick**: the front surface already holds the current page; render the incoming page once into the spare back surface (2 budgeted frames), then every frame stream one composite of the two at the finger's offset straight into the DMA bands (`oe_co5300_push_circle_stream` for a full-screen tileview, `push_rect_stream` for a smaller one). The layout does not move; dirt inside the swiped rect is deferred to the end, dirt outside is painted as usual.
* **Where**: `components/oe_ui/src/oe_ui_tile.cpp` (SM-17).
* **Bought**: full-screen tile swipe **10.26 ms** avg / 10.65 ms max per frame whatever is on the tiles; a 292×172 tabview page area **3.34 ms**.

### 35. Count sprite pixels on the host before porting a sprite effect
* **Symptom**: the first port of the dot-cube BURST SPHERE (3,456 shaded ball sprites) ran at **33 ms** per frame: sprites 19.0 ms, background 7.4 ms, per-dot projection 5.0 ms. The host preview had rendered a whole frame in 0.35 ms, which hid it.
* **Trick**: count the pixels a frame writes with a host counter hook (`DOTBURST_COUNT`): 233k sprite pixels on average (373k at the burst peak), more than the whole 217k-pixel screen. Budget sprites at ~8–11 cycles per pixel on the board (a 6-instruction zero-overhead loop plus per-row and per-sprite setup). Then cut the pixels: cull dots of a closed shape that face away (per-shape normals, only while the shape is at rest), and shrink flying dots into sparks capped at 6 px.
* **Where**: `oe_demos/demos/dot_burst.h` (`stage_dots`).
* **Bought**: 233k → 123k sprite pixels per frame on average and 373k → ~200k at the peak; sprites 19.0 → 5.2 ms.

### 36. Bin sprites into the stream's own bands, contiguous and painter-ordered
* **Trick**: one counting sort, keyed by (strip, depth bucket), scatters 4-byte sprite records into an SRAM pool. Each strip is then a contiguous far-to-near run: no linked lists, and a sprite that straddles two strips is simply stored twice. Make the strips **the CO5300 circle-stream bands** (22, 26, 28, 30, 32 ×8, 30, 28, 26, 20 rows) instead of fixed 32-row strips, so each band walks exactly one strip.
* **Pitfall**: a band that spans two strips paints the second strip's far sprites over the first strip's near ones where they straddle. The host tool and tests must fill frames in the same bands (`fill_frame()`); `T101` caught this.
* **Where**: `oe_demos/demos/dot_burst.h` (`k_band_h`, `stage_finish`, `fill_band`).
* **Bought**: one visit per sprite instead of about two (with #37: sprites 8.4 → 6.2 ms).

### 37. Smooth radial backgrounds at 4-pixel granularity
* **Trick**: a radial gradient (glow, flash, shockwave rings) is a per-frame LUT indexed by `r² >> 8`, with `r²` stepped incrementally and no `sqrtf`. The ring distance `|r − R|` is computed as `(r² − R²) / 2R` per LUT entry. Look up once per **4-pixel group** and store it as two 32-bit pairs, with two dither phases alternating by group and by row. Anchor the groups to absolute x (`4g..4g+3`), not to the band's `x0`, or the circle bands' different chord widths shift the pattern by 2 px between bands (`T101`).
* **Where**: `oe_demos/demos/dot_burst.h` (`fill_band`, `build_bg_lut`).
* **Bought**: background 8.1 ms (per pixel) → 3.5 ms (per pair) → **2.0 ms** (per 4 px) for the full circle. Steps show only at 3× zoom on the steep edges of a shockwave ring.

### 38. Row-vectorized GLSL bytecode VM in `EXT_RAM_BSS_ATTR` (0 B internal DRAM, 60 FPS hot-reload)
* **Symptom**: a per-pixel bytecode interpreter on Xtensa (`-fno-jump-tables`, #1) pays 25–40 cycles/op in dispatch (~60+ ms/frame), while placing a 7.5 KB register file in internal DRAM pushed `oe_wifi_init()` into `ESP_ERR_NO_MEM`.
* **Trick**: execute each bytecode op across an **entire scanline vector** `s_regs[16][234]` (Q8.8 fixed-point, dispatch once per row instead of per pixel — ~117–156× fewer branches) and place `s_regs` in `EXT_RAM_BSS_ATTR` (0 bytes internal DRAM, stays 100% resident in the 64 KB L1 DCache across scanlines). Pair with `tools/glslc.py` (`--target vm --push` for live USB hot-reload, `--target cpp` for bit-identical native `IRAM_ATTR` C++).
* **Where**: `components/oe_shader/src/oe_shader_vm.cpp`, `tools/glslc.py`, `examples/shaders/*.glsl`.
* **Bought**: live USB hot-reload of 108–166 B GLSL shaders in **5.1–11.4 ms** with **0 B internal DRAM**: `neon_vortex.glsl` **13.16 ms** avg / **13.41 ms** max (**0 slow frames**, locked 60 FPS at `scale=4`), `plasma_rings.glsl` **14.24 ms** avg / **14.50 ms** max (**0 slow frames**).

### 38. Pipeline per-object projection on core 1, one frame ahead
* **Trick**: an extension of #15. Core 1 projects frame *k+1* (positions, depth keys, per-strip counts and that frame's colour LUTs) into PSRAM staging buffers while core 0 streams frame *k*. Core 0 then only copies 3.7 KB of LUTs into SRAM and runs the counting-sort scatter. The worker's stack lives in PSRAM (`xTaskCreatePinnedToCoreWithCaps(..., MALLOC_CAP_SPIRAM)`) because only ~11 KB of internal SRAM is free once all demos are up; the per-pixel tables go into the shared 32 KB demo arena next to the pool (an engine allocated with `MALLOC_CAP_INTERNAL` fell back to PSRAM).
* **Pitfall (cold start)**: the first projection after a mode switch takes 6–8 ms on core 0 and made **17–18.7 ms** frames. Neither running it synchronously nor kicking the worker during a real frame (contention, #20: up to 15.7 ms) is safe. Instead, that one frame pushes nothing and returns "drawn": the main loop's frame pacing gives core 1 the time, and the panel holds its image for 16 ms. While a stream capture is armed (swipe snapshot, video), the frame projects synchronously instead.
* **Where**: `oe_demos/demos/demo_dot_cube.cpp` (`burst_worker`, `burst_prepare`, `FRAME_SKIP`).
* **Bought**: core-0 prep 5–7 ms → **0.47 ms**, worker wait 0.00 ms (core 1 needs 5.6 ms of its 16 ms); 16 mode toggles in a row with 0 slow frames (max 15.04 ms). The skip frame also redraws the HUD, so the first burst frame doesn't pay for it.

### 39. Don't unroll a tight zero-overhead loop by hand
* **Pitfall**: `for (i < n) d[i] = pal[s[i]]` compiles to a 6-instruction Xtensa `loop` with no branch overhead. Unrolling it by two (to issue both loads before the stores) cost the `loop` form and made sprite filling slower: **4.4 → 5.2–5.9 ms** per frame on the same scenes. Check the disassembly (`xtensa-esp32s3-elf-objdump -d`, look for `loop`) before and after.
* **Where**: `oe_demos/demos/dot_burst.h` (`span_copy`).

---

## How to measure

* `[SLOW_FRAME]` lines report the pushed pixels and the time until the push: a frame with many pixels is a banding or invalidation problem, one with few pixels is a render-cost problem.
* Write a serial-key micro-benchmark into a scratch surface (ui-kit `q` for images, `k` for gradients) and exclude it from frame timing (`continue` in `main.cpp`).
* Host previews and videos (`ffmpeg`) for look; the board for every number.
