# AGENTS.md — `ws-optimi` Master Engineering & Peak-Performance Guide

Single source of truth for agents and engineers developing ultra-optimized bare-metal ESP-IDF firmware drivers for the **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C** (`ESP32-S3R8`, `466×466` CO5300 QSPI AMOLED, CST9217 touch, AXP2101 PMIC, ES8311 DAC, 8 MB Octal PSRAM, 32 MB Quad NOR Flash).

> **Core Mission**: Deliver a rock-solid, zero-bloat (**zero LVGL, zero `Arduino_GFX`, zero Waveshare BSP**) 60 FPS driver SDK where **every frame finishes strictly under `16.00 ms`**, **idle draws zero frames and zero bus bytes**, and **every driver state machine is formally invariant-checked and regression-tested**.

---

## 1. Documentation & Architecture Map

Read the relevant subsystem guide before touching hardware-facing code:

| Area | Files |
| :--- | :--- |
| **State Machines & Invariants** | [`docs/STATE_MACHINES.md`](docs/STATE_MACHINES.md) — **Mandatory read.** Formal state machines, invariants, transition tables, audited bugs, and regression test coverage. |
| **60 FPS Optimizations** | [`docs/optimizations/README.md`](docs/optimizations/README.md), [`display_co5300.md`](docs/optimizations/display_co5300.md), [`touch_cst9217.md`](docs/optimizations/touch_cst9217.md), [`graphics_and_ui.md`](docs/optimizations/graphics_and_ui.md), [`audio_es8311.md`](docs/optimizations/audio_es8311.md) |
| **Board Hardware Guides** | [`docs/hardware/display.md`](docs/hardware/display.md), [`controls.md`](docs/hardware/controls.md), [`audio.md`](docs/hardware/audio.md), [`power.md`](docs/hardware/power.md), [`espressif.md`](docs/hardware/espressif.md), [`lessons.md`](docs/hardware/lessons.md) |

### Component Architecture
```text
ws-optimi/
├── components/
│   ├── ws_i2c_bus/   # Shared I2C_NUM_0 (400kHz) + mutex, AXP2101 PMIC, -1.75C/-1.75 auto-detect, PCF85063 RTC, BOOT/PWR buttons
│   ├── ws_co5300/    # 80 MHz QSPI CO5300 driver, 2x32KB ping-pong SRAM DMA, 16-band circular chord push, zero-copy swipe/slide
│   ├── ws_cst9217/   # IRQ-gated CST9217 touch (0us idle), 0xAB handshake, velocity ring, ESD reset recovery
│   ├── ws_gfx/       # PSRAM dirty-rect engine (transitive merge), annular-chord AA primitives, 4-bit fonts, rolling digits
│   ├── ws_es8311/    # Direct I2S_NUM_0 (MCLK=GPIO16/42) + 22-reg ES8311 DAC + pop-free NS4150B PA state machine
│   └── ws_wifi/      # Hardened WPA2-PSK (no-PMF) STA, SNTP->RTC, 6h sleep, CAS-guarded scan/roam, exponential backoff
├── main/             # Baseline 60 FPS hardware benchmark & verification app + serial telemetry
├── tests/            # Host C++ regression test suite (verifies all state-machine invariants without hardware)
├── tools/            # Font generator (4-bit nibble-packed AA) & USB-Serial RLE screencap client
└── docs/             # State machine audit, optimization deep-dives, and hardware manuals
```

---

## 2. Non-Negotiable Hardware Rules (ESP32-S3-Touch-AMOLED-1.75 / 1.75C)

1. **Octal PSRAM (`OPI`) Only**: `CONFIG_SPIRAM_MODE_OCT=y`, `80 MHz`. Quad PSRAM causes an instant boot panic.
2. **Variant Pinout Differences (`-1.75C` vs `-1.75`)**: Probe I²C `0x20` (`TCA9554`) at boot:
   * **`-1.75C` (cased, `0x20` absent)**: `LCD_RST=GPIO 1`, `TP_RST=GPIO 2`, `I2S_MCLK=GPIO 16`, `PWR_BTN=GPIO 3` (active-high).
   * **`-1.75` (bare, `0x20` present)**: `LCD_RST=GPIO 39`, `TP_RST=GPIO 40`, `I2S_MCLK=GPIO 42`, `PWR_BTN=TCA9554 EXIO4`.
3. **CO5300 QSPI Gotchas**:
   * **6-pixel horizontal offset**: Always add `+6` to `CASET` (`0x2A`) start/end (`6..471`).
   * **2-pixel even alignment**: Always align `x0 &= ~1`, `y0 &= ~1`, `x1 |= 1`, `y1 |= 1`.
   * **Big-endian RGB565**: Store pre-swapped big-endian RGB565 directly in PSRAM framebuffers (`0` CPU swap cost at flush time).
   * **No backlight PWM pin**: Brightness is MIPI DCS `0x51` (`0x00`–`0xFF`) over 1-wire QSPI (`0x02`).
4. **AXP2101 PMIC Rail Safety**: Never blindly rewrite `1.8V`/`1.2V` rails or disable `DCDC1`. Initialize AXP2101 *first* (`ALDO1=3.3V`, `ALDO2=3.3V`, `ALDO1..4` enabled) before probing display/touch/codecs.
5. **Shared I²C Concurrency (`GPIO 14/15`)**: Every I²C transaction on `I2C_NUM_0` **must** hold `ws_i2c_lock()`. Never poll I²C in tight loops; gate CST9217 reads on `GPIO 11` falling-edge ISR.
6. **ES8311 Clock-Before-I²C & Pop Suppression**: Output `4.096 MHz` MCLK on `I2S_NUM_0` *before* writing ES8311 I²C registers; keep `PA_CTRL` (`GPIO 46`) `LOW` except during active audio output, and always mute → flush trailing silence → `PA_CTRL=LOW`.
7. **WPA2/WPA3-Transitional Router Fix**: Clear `CONFIG_FEATURE_WPA3_SAE_BIT` before `esp_wifi_init()`, call `esp_wifi_disable_pmf_config(WIFI_IF_STA)` *after* `esp_wifi_set_config()`, set `tx_power = 52` (`13 dBm`), `WIFI_BW_HT20`, `WIFI_PS_NONE`.

---

## 3. Peak-Performance Engineering Mandate (For All Agents)

Always optimize for **peak deterministic performance**. Every PR/change MUST satisfy these laws:

1. **The `< 16.00 ms` Frame Law**:
   * Every rendered + pushed frame must complete in **< 16.00 ms** on real hardware (target `< 11 ms` for full-screen transitions, `< 2 ms` for partial widget updates).
   * Log `[SLOW_FRAME]` immediately over serial whenever `total_us > 16000`. **Never ignore a slow frame—profile whether `render_us` or `push_us` blew the budget and fix it.**
2. **The Zero-Frame Idle Law**:
   * When nothing on screen moved, execute **0 rasterization, 0 DMA copies, 0 SPI transactions, and 0 I²C touch polls**.
3. **Never Waste SPI Bandwidth on Invisible Pixels**:
   * Push only merged, 2px-aligned dirty rectangles (`co5300_push_rect`).
   * For full-screen transitions on the round 466×466 bezel, use **16-band circular chord clipping** (`182,668 px` vs `217,156 px` → `10.35 ms` vs `11.87 ms` at 80 MHz QSPI).
4. **Hide PSRAM Latency Behind DMA**:
   * Use `2 × 32 KB` internal DMA-capable SRAM ping-pong buffers (`MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL`) with `spi_device_queue_trans()` so PSRAM reads/stitching run concurrently with SPI2 hardware transfers (`0.00 ms` visible copy cost).
   * Keep `CONFIG_SPI_MASTER_IN_IRAM=y`, `CONFIG_SPI_MASTER_ISR_IN_IRAM=y`, `CONFIG_ESP32S3_DATA_CACHE_64KB=y`, `CONFIG_ESP32S3_DATA_CACHE_LINE_64B=y`, and `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`).
5. **Respect Xtensa LX7 ALU & PSRAM Costs**:
   * **Zero integer `/` or `%` inside pixel loops** (Xtensa LX7 lacks a single-cycle hardware divider—eliminating `idx / w` & `idx % w` cut Hebrew crossfades from `17.66 ms` to `9.12 ms`).
   * **Avoid PSRAM read-modify-write on solid/black pixels**: Write 32-bit pixel pairs (`uint32_t`) for fills; fast-path `dst == 0` (pure black OLED) and `alpha >= 252` (opaque) without reading or unpacking background RGB565.
   * **Cull empty interior geometry**: Use row-wise annular chord bounds for rings/arcs and corner-only SDF evaluation for rounded cards.
   * **Trade abundant Octal PSRAM (8 MB) for zero-render transitions**: Pre-render static screens, tall scrollable lists, and templates into PSRAM so scrolling and transitions cost `0.00 ms` render time.

---

## 4. State-Machine Discipline & Verification Workflow

Before modifying or adding any stateful driver (display DMA, touch/gesture, audio/PA, Wi-Fi/sleep/roam, power/UI):

1. **Make Every State Machine Explicit**:
   * Replace ad-hoc multi-boolean combinations (`bool a, b, c, d`) with a single `enum` state variable + explicit transition helper function.
   * Document every state, invariant, and valid transition in [`docs/STATE_MACHINES.md`](docs/STATE_MACHINES.md).
2. **Audit Concurrency, Retries, & Error Paths**:
   * Check every ISR, FreeRTOS timer callback, event handler, and task boundary for race conditions (use `std::atomic`/CAS or a dedicated mutex—never unprotected `volatile bool` pairs).
   * Verify every error return (`spi_device_queue_trans`, `i2c_master_transmit`, `esp_wifi_start`, `i2s_channel_write`) leaves the machine in a **valid, recoverable state** (never leaked locks, stuck DMA counts, stuck `PA_CTRL=HIGH`, or permanently dead Wi-Fi).
3. **Test & Measure After Every Change**:
   * Run host regression tests: `./tests/run_tests.sh` (must pass 100%).
   * Build ESP-IDF firmware with `-Wall -Werror`: `source ~/esp/esp-idf/export.sh && idf.py build`.
   * Flash to `/dev/cu.usbmodem*`, verify serial frame times (`slow(>16ms)=0`), and update [`docs/STATE_MACHINES.md`](docs/STATE_MACHINES.md) if any state, invariant, or bug status changed.
