# CST9217 Touch, AXP2101 PMIC & Shared I²C Bus Optimizations

**Files**: [`components/oe_cst9217/include/oe_cst9217.h`](../../components/oe_cst9217/include/oe_cst9217.h), [`components/oe_cst9217/src/oe_cst9217.cpp`](../../components/oe_cst9217/src/oe_cst9217.cpp)

Standard LVGL/BSP touch drivers poll the CST9217 over I²C continuously on every tick (and Waveshare's `esp_lcd_touch_cst9217` inserted `vTaskDelay(2ms)` between every register address write and data read, burning **2–5 ms per poll**!). Replacing it with a direct `driver/i2c_master.h` IRQ-gated driver cut idle touch overhead to **`0 µs`** and active touch reads to **`~350 µs`**.

---

## 1. Hardware Interrupt Gating (`0 µs` Idle Overhead)

* `TP_INT` (**GPIO 11**, active-low) is configured with `GPIO_INTR_NEGEDGE` and an `IRAM_ATTR` ISR (`tp_int_isr_handler`) that latches `s_tp_irq_flag = true`.
* Inside `cst9217_poll()`:
  * When no finger is touching the glass and `GPIO 11` is high, `cst9217_poll()` returns immediately with **`0` I²C transactions** (`i2c_us = 0`).
  * While a finger is held down, a `10 ms` (`100 Hz`) safety-net poll ensures finger lift-off is never missed even if an interrupt edge coalesces during rapid swipes.

---

## 2. Single-Transaction Protocol Read & Immediate `0xAB` Handshake

* Uses a single `i2c_master_transmit_receive()` at **400 kHz** to write the 16-bit big-endian base register `0xD000` (`{0xD0, 0x00}`) and read 10 bytes back—eliminating the legacy driver's multi-millisecond `vTaskDelay()` stalls.
* Validates `data[6] == 0xAB` (`CST9217_ACK`), extracts `points = data[5] & 0x7F` and `status = data[0] & 0x0F` (`0x06` = finger pressed), and reconstructs the 12-bit coordinates:
  * `raw_x = (data[1] << 4) | (data[3] >> 4)`
  * `raw_y = (data[2] << 4) | (data[3] & 0x0F)`
* Applies the Waveshare 1.75" 180° glass orientation transform (`x = 465 - raw_x`, `y = 465 - raw_y`, clamped to `0..465`).
* Immediately writes `{0xD0, 0x00, 0xAB}` back to the CST9217 so the controller clears its frame buffer and releases `GPIO 11` without waiting for an internal timeout.
* On boot, queries the CST9217 command-mode registers (`0xD101` → `0xD1FC` checkcode, `0xD1F8` resolution `466×466`, `0xD204` chip `0x9217` / project `0x5734`) and explicitly exits command mode via `0xD109`.

---

## 3. Timestamped Velocity Estimator for Inertial Scrolling

* Maintains a 5-sample ring buffer (`s_hist[5]`) storing `(x, y, esp_timer_get_time())` across an `~80 ms` sliding window.
* Computes exponentially smoothed horizontal & vertical velocities (`vx`, `vy` in `px/s`) using `0.35 * prev + 0.65 * inst`.
* **Lift-pause suppression**: If the finger stops moving for `> 70 ms` before lifting off the glass, `vx` and `vy` are zeroed so a deliberate drag-and-stop never accidentally flings the screen.
* **35 ms I²C glitch debounce**: Brief non-ACK frames mid-drag hold the pressed state for up to `35 ms` so fast flicks never split into false release/tap events.

---

## 4. Shared I²C Mutex & Variant Auto-Detection

All control chips share `I2C_NUM_0` (`SDA = GPIO 15`, `SCL = GPIO 14`):
* `0x18` **ES8311** (Audio DAC)
* `0x20` **TCA9554** (IO Expander — present on bare `-1.75`, absent on cased `-1.75C`)
* `0x34` **AXP2101** (PMIC)
* `0x40` **ES7210** (Audio ADC)
* `0x51` **PCF85063** (RTC — bare `-1.75`)
* `0x5A` **CST9217** (Touch)
* `0x6B` **QMI8658** (6-axis IMU)

Key safeguards implemented:
1. **FreeRTOS Bus Mutex (`board_i2c_lock` / `board_i2c_unlock`)**: Serializes touch reads (60 Hz), PMIC telemetry (1 Hz, skipped during active touch drags), RTC UTC writes (on SNTP sync), and ES8311 volume/mute writes (on audio tasks).
2. **AXP2101 Safe Rail Boot**: Initializes `AXP2101` *first* before probing other peripherals—setting `ALDO1`/`ALDO2` to `3.3 V` (`0x1C`) and ensuring `ALDO1..4` remain enabled (`0x90 |= 0x0F`) without altering `1.8 V`/`1.2 V` rails.
3. **Automatic `-1.75C` vs `-1.75` Pin Mapping**: Probes `0x20` (`TCA9554`) at boot to select the exact GPIOs:
   * **`-1.75C` (cased)**: `LCD_RST = GPIO 1`, `TP_RST = GPIO 2`, `I2S_MCLK = GPIO 16`, `PWR = GPIO 3` (active-high).
   * **`-1.75` (bare)**: `LCD_RST = GPIO 39`, `TP_RST = GPIO 40`, `I2S_MCLK = GPIO 42`, `PWR = TCA9554 EXIO4`.
