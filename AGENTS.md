# AGENTS.md — Building Firmware with `optimi_embedded` (`oe_*`)

This guide is for agents and engineers **building ESP-IDF firmware** with the multi-board `optimi_embedded` (`oe_*`) SDK. Each target board is described by a validated `boards/<id>/board.yaml` (compiled at build time into `oe_board_config.h` via `tools/gen_board.py`) and initialized with one call: `oe_board_init(&board, OE_BOARD_INIT_ALL)` (`SM-17`).

* **Reference Board**: **Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C** (`boards/waveshare_esp32s3_touch_amoled_175/` — `ESP32-S3R8`, `466×466` round CO5300 QSPI AMOLED, CST9217 touch, AXP2101 PMIC, ES8311 DAC, 8 MB Octal PSRAM, 32 MB QIO Flash). Select boards with `idf.py -DOE_BOARD=<id> build` or out-of-tree `CONFIG_OE_BOARD_CUSTOM=y` + `CONFIG_OE_BOARD_DIR=/path/to/board`.
* **Board Specs & Docs**: [`boards/waveshare_esp32s3_touch_amoled_175/README.md`](boards/waveshare_esp32s3_touch_amoled_175/README.md) · [`docs/BOARD_ARCHITECTURE.md`](docs/BOARD_ARCHITECTURE.md).

> **Changing the SDK itself** (components, boards, demos, tests or docs)? Also read [`docs/DEVELOPING.md`](docs/DEVELOPING.md). It holds the per-board performance mandate, the state-machine discipline and the verification workflow that every SDK change must pass.

The components are standalone and bare-metal: **no LVGL, no `Arduino_GFX`, no Waveshare BSP**. They're built so that a typical app frame finishes in **under 16 ms (60 FPS)** and an idle screen costs **zero frames and zero bus traffic**. Your app keeps those properties as long as it follows the rules below.

---

## 1. Where to Look

| You want to… | Read |
| :--- | :--- |
| Wire components into a project, then do a specific task (draw, touch UI, RTL input, transitions, shaders, IMU, audio, power, Wi-Fi, battery and buttons, host tests) | [`docs/USAGE_GUIDE.md`](docs/USAGE_GUIDE.md), a Goal → Minimal Implementation cookbook |
| Choose hardware/memory/power/radio best practices for your app requirements (BLE, Wi-Fi+BLE coex, DRAM/PSRAM budgeting, battery/deep sleep, audio, storage, security, board-variant differences) | [`boards/README.md`](boards/README.md) — start with [`boards/waveshare_esp32s3_touch_amoled_175/COOKBOOK.md`](boards/waveshare_esp32s3_touch_amoled_175/COOKBOOK.md) (or copy [`boards/TEMPLATE.md`](boards/TEMPLATE.md) for a new board) |
| Build a retained-mode touch UI | [`docs/OE_UI.md`](docs/OE_UI.md) |
| Compile existing LVGL v8/v9 screens unchanged | [`docs/LVGL_PORTING.md`](docs/LVGL_PORTING.md) |
| Design screens and flows in a browser or over MCP, as versioned XML exported to LVGL 9 C | [`docs/OE_XML.md`](docs/OE_XML.md) (dialect), [`docs/OE_STUDIO.md`](docs/OE_STUDIO.md) (studio, API, MCP) |
| Write a full-screen fragment shader | [`docs/OE_SHADER.md`](docs/OE_SHADER.md) |
| Understand a board subsystem | [`docs/hardware/display.md`](docs/hardware/display.md), [`controls.md`](docs/hardware/controls.md), [`audio.md`](docs/hardware/audio.md), [`power.md`](docs/hardware/power.md), [`espressif.md`](docs/hardware/espressif.md) |
| See what's possible, with measured frame times | [`docs/DEMOS.md`](docs/DEMOS.md), [`docs/benchmarks/BENCHMARK_REPORT.md`](docs/benchmarks/BENCHMARK_REPORT.md) |
| Check a driver's states and guarantees (e.g. when touch or audio may be called) | [`docs/STATE_MACHINES.md`](docs/STATE_MACHINES.md) |

The public API lives in each component's `include/` headers. Each header documents the task or ISR context a function may be called from.

## 2. Pick Your Components

| Component | Use it for | Typical `REQUIRES` |
| :--- | :--- | :--- |
| `oe_board` | **Recommended entry point.** Multi-board Kconfig selector, build-time `board.yaml` → `oe_board_config.h` generator, SM-17 `oe_board_init()`, `.rodata` `oe_disp_get_info()` | `oe_board` |
| `oe_hal` | Header-only role interfaces (`oe_disp.h`, `oe_hal.h`: `oe_disp_info_t`, `oe_imu_mount_t`, `oe_radio_rf_cfg_t`, `oe_touch_map_rotation`) | `oe_hal` |
| `oe_i2c_bus` | Shared I²C bus and its mutex, AXP2101 power rails, `-1.75C`/`-1.75` auto-detect, PCF85063 RTC, battery status, BOOT/PWR buttons | `oe_i2c_bus` |
| `oe_co5300` | Display: 80 MHz QSPI DMA, dirty-rect, circle and stream pushes, swipe/slide/two-layer/crossfade composites, brightness, AOD | `oe_co5300` |
| `oe_gfx` | Drawing: PSRAM framebuffer surfaces, SIMD fills, anti-aliased shapes, 8 bundled AA fonts, BiDi/RTL text, dirty-rect merging | `oe_gfx` |
| `oe_cst9217` | Touch: IRQ-driven, with gestures, velocity and ESD recovery | `oe_cst9217` |
| `oe_ui` | Retained-mode UI: 26 widgets, flex layout, multi-language keyboard, animations, animated screen loads, dithered linear/radial/conical gradient backgrounds | `oe_ui` |
| `oe_lvgl_compat` | `#include "lvgl.h"` shim over `oe_ui`, with opt-in Kconfig extensions (styles and style transitions, gradients, grid, canvas/BMP/SVG, subjects and binding, animations and timelines, translations) | `oe_lvgl_compat` |
| `oe_shader` | Full-screen fragment shaders streamed straight to DMA, with no PSRAM framebuffer | `oe_shader` |
| `oe_qmi8658` | 6-axis IMU: tilt, shake, standby gating | `oe_qmi8658` |
| `oe_es8311` | Speaker audio: pop-free PCM, chimes, real-time synth stream | `oe_es8311` |
| `oe_es7210` | Dual-mic capture & Q15 RMS/VAD meter on shared full-duplex `I2S_NUM_0` | `oe_es7210` |
| `oe_power` | Performance/Balanced/Saver profiles, CPU frequency scaling, auto-dim, AOD, light/deep sleep | `oe_power` |
| `oe_wifi` | Hardened WPA2/WPA3-SAE + PMF STA, SNTP → RTC, radio sleep, highest-RSSI roaming | `oe_wifi` |
| `oe_ble` | NimBLE BLE 5.0 (Core 0, PSRAM host buffers, LE SC + bonding, GATT encryption, power profiles) | `oe_ble` |
| `oe_sd` | MicroSD 1-bit SDMMC with atomic writes (`-1.75` only; safely returns `ESP_ERR_NOT_SUPPORTED` on `-1.75C`) | `oe_sd` |
| `oe_ext_io` | Expansion header safe GPIO / ADC / UART (`GPIO 17/18`, plus `GPIO 16` on `-1.75` only) | `oe_ext_io` |
| `oe_xml_rt` | Optional on-device streaming SAX XML loader + bytecode VM (`CONFIG_OE_XML_RUNTIME`, default `n` = 0 B) | `oe_xml_rt` |

**Setup** ([`USAGE_GUIDE.md` §0](docs/USAGE_GUIDE.md#0-wire-oe-into-your-esp-idf-project)): point `EXTRA_COMPONENT_DIRS` at `oe/components`, or copy just the `oe_*` folders you need. Then list them in `REQUIRES` and copy the required `sdkconfig.defaults` lines (ESP-IDF v5.5+).

---

## 3. Non-Negotiable Hardware Rules

Breaking these causes boot panics, a blank screen, a hung I²C bus, audio pops or a Wi-Fi association failure.

1. **Octal PSRAM (`OPI`) only**: `CONFIG_SPIRAM_MODE_OCT=y` at `80 MHz`. Quad PSRAM causes an instant boot panic.
2. **Init order**: call `oe_i2c_bus_init(&binfo)` **first**. It powers the AXP2101 rails (`ALDO1=3.3V`, `ALDO2=3.3V`, `ALDO1..4` enabled) that the display, touch and codec need. Never rewrite the `1.8V`/`1.2V` rails or disable `DCDC1` yourself.
3. **Never hard-code variant pins.** The `-1.75C` (cased) and `-1.75` (bare) boards wire reset, MCLK and PWR differently. `oe_i2c_bus_init()` probes I²C `0x20` (`TCA9554`) and fills in `binfo`. Pass `binfo.lcd_rst_gpio`, `binfo.tp_rst_gpio` and `binfo.i2s_mclk_gpio` to the other drivers.
   * **`-1.75C` (`0x20` absent)**: `LCD_RST=GPIO 1`, `TP_RST=GPIO 2`, `I2S_MCLK=GPIO 16`, `PWR_BTN=GPIO 3` (active-high).
   * **`-1.75` (`0x20` present)**: `LCD_RST=GPIO 39`, `TP_RST=GPIO 40`, `I2S_MCLK=GPIO 42`, `PWR_BTN=TCA9554 EXIO4`.
4. **Shared I²C (`GPIO 14/15`)**: touch, IMU, PMIC, RTC and codec share `I2C_NUM_0`. If you add your own I²C device, get the bus with `oe_i2c_get_bus()` and wrap **every** transaction in `oe_i2c_lock()` / `oe_i2c_unlock()`. Never poll I²C in a tight loop. Touch reads are already gated on the `GPIO 11` interrupt.
5. **CO5300 pixel format & mirror**: framebuffers hold **big-endian RGB565**. Use `oe_rgb()`, `oe_rgb_hex()` or `oe_rgb565_be()`, never a raw little-endian `0xRRGGBB → 565` value. The panel needs 2-pixel-aligned windows and has a 6-pixel column offset. `oe_co5300_push_*` already applies both, so pass plain screen coordinates and never add the offset yourself. When you size or track dirty regions, keep in mind that they grow to even bounds (`x0 &= ~1`, `y0 &= ~1`, `x1 |= 1`, `y1 |= 1`). Toggling `MADCTL` (`0x36` mirror) only affects subsequent GRAM writes — trigger an atomic full-frame flush (`oe_gfx_mark_full()`) afterward.
6. **Brightness** is `oe_co5300_set_brightness()` (MIPI DCS `0x51`). There's no backlight PWM pin.
7. **Audio**: `oe_es8311` starts MCLK before it touches codec registers, and it drives `PA_CTRL` (`GPIO 46`) only while sound plays. Don't toggle `GPIO 46` or reconfigure `I2S_NUM_0` yourself. On `ES7210`, `REG_MODE_CONFIG` (`0x08`) must keep `LRCK_RATE_MODE` (`0x10` 2-ch / `0x20` 4-ch TDM, never `0x00`) and allow ~120 ms CSM settle after `REG_RESET`.
8. **Wi-Fi & BLE Coexistence**: use `oe_wifi` and `oe_ble`. Keep WPA3-SAE + `pmf_cfg.capable = true`, cap TX power at `52` (`13 dBm`, `WIFI_BW_HT20`), and when `CONFIG_ESP_COEX_SW_COEXIST_ENABLE=y` is enabled use `WIFI_PS_MIN_MODEM` (never `WIFI_PS_NONE`). See [`boards/waveshare_esp32s3_touch_amoled_175/COOKBOOK.md`](boards/waveshare_esp32s3_touch_amoled_175/COOKBOOK.md) for the exact `sdkconfig.defaults` DRAM budget so Wi-Fi + BLE coexist without `ESP_ERR_NO_MEM`.

---

## 4. Keeping Your App at 60 FPS

The components meet the frame budget on their own. These rules keep your app code from breaking it.

1. **Draw only what changed.** Mark dirty regions (`oe_gfx_mark_dirty`) and flush with `oe_gfx_flush()`, which merges them and pushes only those rectangles. Don't push the full screen every frame.
2. **Idle means idle.** If nothing moved, don't render or flush. `oe_ui_step_and_render()` returns `false` in that case. Block the task until the touch interrupt or a timer wakes it (`oe_cst9217_set_notify_task()` + `ulTaskNotifyTake()`), and drop the CPU clock with `oe_power_set_cpu_boost(false)`. See [`USAGE_GUIDE.md` §2](docs/USAGE_GUIDE.md#2-build-a-touch-ui-with-0-frame-idle--irq-wake) for the loop.
3. **Full-screen motion uses the circle or stream pushes.** For transitions, shaders and particle effects, use `oe_co5300_push_circle_swipe`, `oe_co5300_push_circle_stream` or `oe_co5300_push_rect_stream`. They skip the invisible corners of the round panel and render into internal SRAM DMA bands while the previous band transfers.
4. **Keep pixel loops cheap.** No integer `/` or `%` per pixel (the Xtensa LX7 has no fast divider), no floating-point `sqrtf` per pixel, and no read-modify-write of PSRAM for opaque or black pixels. Use the `oe_gfx` primitives, which already avoid all three.
5. **Spend PSRAM to save frame time.** Render static screens, long lists and backgrounds into PSRAM surfaces once, then scroll or transition between them.
6. **Measure on the board.** Time `render + push` per frame with `esp_timer_get_time()` and log anything over 16 ms. The serial benchmark in this repo's showcase (`b` in `idf.py monitor`) shows the format.
7. **Use the driver state machines as documented.** Call each API only from the contexts its header and [`docs/STATE_MACHINES.md`](docs/STATE_MACHINES.md) allow. Don't hold `oe_i2c_lock()` across a frame, and don't call blocking driver functions from an ISR.
8. **Read and keep [`BLACKMAGIC.md`](BLACKMAGIC.md) (cross-board), `boards/<id>/BLACKMAGIC.md` (board-specific), and `boards/<id>/COOKBOOK.md` (see [`boards/README.md`](boards/README.md)).** Root `BLACKMAGIC.md` logs SoC/SDK-wide measured tricks; `boards/<id>/BLACKMAGIC.md` logs panel/bus/PCB-specific tricks (e.g. [`boards/waveshare_esp32s3_touch_amoled_175/BLACKMAGIC.md`](boards/waveshare_esp32s3_touch_amoled_175/BLACKMAGIC.md)); `boards/<id>/COOKBOOK.md` holds per-board, requirement-driven hardware/memory/power/radio cookbooks (built from [`boards/TEMPLATE.md`](boards/TEMPLATE.md)). **Whenever you discover a new DRAM constraint, radio coexistence rule, power optimization, or board-specific quirk, update the relevant `BLACKMAGIC.md` / `COOKBOOK.md` in the same PR** with its hardware scope tag.

## 5. Testing Your App Off-Board

UI layout, BiDi text and your own state machines can run on macOS or Linux without flashing. See [`USAGE_GUIDE.md` §14](docs/USAGE_GUIDE.md#14-unit-test-your-ui--state-machines-on-host-in--1-second) and the host harness in `tests/`.
