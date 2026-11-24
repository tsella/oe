# CO5300 QSPI Display Driver Optimizations

**Files**: [`components/oe_co5300/include/oe_co5300.h`](../../components/oe_co5300/include/oe_co5300.h), [`components/oe_co5300/src/oe_co5300.cpp`](../../components/oe_co5300/src/oe_co5300.cpp)

The Waveshare ESP-IDF BSP drove the Chipone **CO5300** (`466 × 466` round AMOLED) at **40 MHz** through `esp_lcd` + `esp_lvgl_port`, requiring ~22 ms just to transfer a full frame—making 60 FPS full-screen transitions physically impossible. Replacing the entire stack with a direct `driver/spi_master.h` driver cut full-screen updates down to **10.35 ms** (96+ FPS wire capability).

---

## 1. Doubling the QSPI Clock to 80.00 MHz

* Configured `SPI2_HOST` (`LCD_CS=12`, `LCD_SCK=38`, `LCD_D0..D3=4,5,6,7`) in **Half-Duplex Quad-SPI mode** (`SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY`) at **`80,000,000 Hz`**.
* Verified via `spi_device_get_actual_freq()` at boot: **`actual=80.00 MHz`** (4 data lanes × 80 MHz = **320 Mbps / 40 MB/s** raw peak bandwidth).
* Short on-board PCB traces on the Waveshare 1.75C handle 80 MHz cleanly with zero bit errors.

---

## 2. Direct CO5300 QSPI Framing & `CS_KEEP_ACTIVE` Streaming

Instead of paying `esp_lcd` abstraction overhead per strip, commands and pixel bursts map directly onto ESP32-S3 SPI hardware phases:

* **1-Wire DCS Commands (`0x02`)**: `command_bits = 8` (`0x02`), `address_bits = 24` (`dcs_cmd << 8`), 1-line data (`flags = 0`) using `spi_device_polling_transmit()` for minimum latency on tiny `0x2A`/`0x2B` window packets.
* **4-Wire Quad Pixel Streaming (`0x32` + `0x2C` RAMWR)**:
  * Acquires the SPI bus once per rectangle (`spi_device_acquire_bus`) to eliminate per-transaction bus arbitration.
  * Uses `spi_transaction_ext_t` with `SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR`:
    * **Chunk 0**: sends 8-bit `0x32` + 24-bit `0x002C00` on 1 wire, switches immediately to 4 wires for pixel data, and asserts `SPI_TRANS_CS_KEEP_ACTIVE` if more chunks follow.
    * **Chunks 1..N-1**: sets `command_bits = 0, address_bits = 0` so pixel bytes stream continuously across internal DMA chunks without de-asserting CS or re-sending `0x2C`/`0x3C`.

---

## 3. Pre-Byte-Swapped Big-Endian RGB565 in PSRAM

The CO5300 receives RGB565 pixels MSB-first over QSPI, while Xtensa is little-endian. Rather than byte-swapping every pixel during display flush (which costs ~2–3 ms per full frame on CPU), all framebuffers store **pre-swapped big-endian RGB565** (`(c >> 8) | (c << 8)`) at draw time. Copying from PSRAM into DMA SRAM becomes a pure hardware `memcpy`.

---

## 4. Pipelined Ping-Pong Internal SRAM DMA (`2 × 32 KB`)

ESP32-S3 SPI2 DMA transfers must reside in internal DMA-capable SRAM (not PSRAM).

* Allocates two 32-byte-aligned **`32,768`-byte (`16,384`-pixel)** buffers in `MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`.
* While SPI2 DMA hardware transmits buffer `A` over QSPI (`~0.8 ms` per 32 KB chunk), the CPU copies/stitches the next chunk from Octal PSRAM into buffer `B` (`~0.35 ms`).
* **Measured result**: Dual-screen swipe compositing (`co5300_push_circle_swipe`) takes **`10.35 ms`**—identical to pushing a single static screen (`10.35 ms`). PSRAM read/stitch latency is **100% hidden** behind QSPI DMA wire time!

---

## 5. 16-Band Circular Chord Clipping (~16% Free Speedup)

A `466 × 466` square holds `217,156` pixels (`434 KB`), but a `466 px`-diameter circle only displays `π × 233² ≈ 170,554` pixels—**21.5% of the framebuffer sits permanently hidden behind the round bezel**.

* `init_circle_bands()` precomputes **16 even-height horizontal bands** (`band_h = {22, 26, 28, 30, 32×8, 30, 28, 26, 20}`, summing to `466`) where each band's `[x0..x1]` span tightly bounds the circle chord `±√(233.5² - dy²)` and aligns to CO5300 even boundaries.
* Every band fits inside a single 32 KB DMA buffer (`max 32 × 466 = 14,912 px < 16,384 px`), allowing pipelined prep of band `N+1` while DMA transmits band `N`.
* **Measured result**:
  * Full square (`217,156 px`): **`11.87 ms`**
  * 16-band circle (`182,668 px`): **`10.35 ms`** (**1.52 ms saved every full-screen frame**)

---

## 6. CO5300 Hardware Rules Enforced in Driver

1. **6-Pixel Horizontal Offset (`DISP_X_GAP = 6`)**: `co5300_set_window()` automatically offsets `CASET` (`0x2A`) by `+6` (`6..471`).
2. **2-Pixel Even Window Alignment**: `co5300_push_rect()` unconditionally rounds `x0 &= ~1`, `y0 &= ~1`, `x1 |= 1`, `y1 |= 1` before issuing `0x2A`/`0x2B` so partial updates never corrupt or slice pixels.
3. **Hardware Brightness (`0x51`) & Sleep (`0x28`/`0x10`, `0x11`/`0x29`)**: Controlled directly via 1-wire DCS commands (`co5300_set_brightness`, `co5300_set_sleep`).
4. **Zero-Copy Transition Pushers**: `co5300_push_circle_vslide()` (Clock ↔ Settings) and `co5300_push_circle_swipe()` stitch two PSRAM screens row-by-row straight into the ping-pong DMA buffers without allocating or writing an intermediate composite framebuffer.
