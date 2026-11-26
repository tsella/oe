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
* **Where**: `main/demos/fluid_sim.h`.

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
* **Where**: `main/demos/demo_fluid.cpp` (`fluid_init`).
* **Bought**: restored 12.63 ms avg / 14.96 ms max (0 slow frames) and freed 12.7 KB internal SRAM.

### 24. USB-Serial/JTAG TX: `vTaskDelay(1)` per 64-byte packet caps throughput at ~60 KB/s
* **Symptom**: calling `vTaskDelay(1)` whenever `usb_serial_jtag_ll_txfifo_writable()` is false throttles USB-FS to 1 packet per 1 ms tick (59.8 KB/s).
* **Trick**: spin-poll with `esp_rom_delay_us(15)` for the first 2 ms (USB-FS IN tokens arrive in ~50–150 µs), fall back to `vTaskDelay(1)` on real stalls, and yield `vTaskDelay(1)` once every 32 KB to feed the TWDT.
* **Where**: `main/video_rec.h` (`vrec_write_all`).
* **Bought**: 59.8 → 502.5 KB/s (8.4× faster; 300-frame capture dropped from ~400 s to 43.1 s).

### 25. macOS USB Bulk-IN URB deadlock on exact 64-byte multiples (`len % 64 == 0`)
* **Symptom**: macOS `AppleUSBCDCACMData` uses 16 KB Bulk-IN URBs that only complete early on a short packet (< 64 B). Because ESP32-S3's `usb_serial_jtag_ll_txfifo_flush()` does not emit a Zero-Length Packet on an empty FIFO, payloads whose length is an exact multiple of 64 B (`61,568`, `101,952`) stall host `read()` at the last 16 KB boundary (`49,152`, `98,304`).
* **Trick**: append a 1-byte short-packet trailer (`0xAA`) whenever `(len & 63) == 0` (skipped by the next frame's `"OEVF"` sync token).
* **Where**: `main/video_rec.h` (`vrec_run_session`).
* **Bought**: eliminated deterministic mid-capture hangs across 900+ consecutive frames (0 errors).

### 26. Circular PackBits RGB565-BE RLE for AMOLED frame capture
* **Trick**: encode only visible circular spans (`170.6 kpx` = 341 KB raw vs 434 KB square, −21%) with PackBits RLE (`0..127` run, `128..255` literal) instead of naive 3-byte `[run, hi, lo]` RLE (which expands smooth gradients by +50%).
* **Where**: `main/video_rec.h` (`vrec_encode_circle_rle`).
* **Bought**: 55.2–72.0 KB/frame on `neon-fluid` (4.7–6.2× smaller than raw, < 0.8% worst-case overhead; 900 frames / 15 s @ 60 FPS in 103 s).

---

## How to measure

* `[SLOW_FRAME]` lines report the pushed pixels and the time until the push: a frame with many pixels is a banding or invalidation problem, one with few pixels is a render-cost problem.
* Write a serial-key micro-benchmark into a scratch surface (ui-kit `q` for images, `k` for gradients) and exclude it from frame timing (`continue` in `main.cpp`).
* Host previews and videos (`ffmpeg`) for look; the board for every number.
