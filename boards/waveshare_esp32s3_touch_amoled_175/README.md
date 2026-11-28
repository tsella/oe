# Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C

* **Board ID**: `waveshare_esp32s3_touch_amoled_175`
* **SoC / Module**: `ESP32-S3R8` (`esp32s3` @ 240 MHz)
* **Memory**: 32 MB Flash (QIO @ 80 MHz), 8 MB PSRAM (OCTAL)
* **Display**: 466×466 round (`rgb565_be`, col offset 6, align 2 px)
* **Frame Budget**: 16000 µs
* **Board Performance Tricks**: [`BLACKMAGIC.md`](BLACKMAGIC.md) (cross-board tricks: [`../../BLACKMAGIC.md`](../../BLACKMAGIC.md))
* **Hardware Cookbook**: [`COOKBOOK.md`](COOKBOOK.md) (BLE, Wi-Fi+BLE coex, DRAM/PSRAM, battery, audio, storage, security)

## Components

| Ref | Role | Part | Driver | Bus / Addr | Required |
| :--- | :--- | :--- | :--- | :--- | :-: |
| `display` | `display` | CO5300 | `oe_co5300` | qspi_lcd | yes |
| `touch` | `touch` | CST9217 | `oe_cst9217` | i2c0 `0x5A` | yes |
| `pmic` | `pmic` | AXP2101 | `oe_axp2101` | i2c0 `0x34` | yes |
| `tca9554` | `ioexp` | TCA9554 | `oe_tca9554` | i2c0 `0x20` | no |
| `rtc` | `rtc` | PCF85063 | `oe_pcf85063` | i2c0 `0x51` | no |
| `imu` | `imu` | QMI8658 | `oe_qmi8658` | i2c0 `0x6B` | no |
| `dac` | `audio_out` | ES8311 | `oe_es8311` | i2c0 `0x18` | yes |
| `amp` | `amp` | NS4150B | `oe_es8311` | — | yes |
| `adc` | `audio_in` | ES7210 | `oe_es7210` | i2c0 `0x40` | no |
| `btn_boot` | `button` | tactile | `oe_btn` | — | yes |
| `btn_pwr` | `button` | tactile | `oe_btn` | — | yes |
| `radio` | `radio` | ESP32-S3 Wi-Fi 4 / BLE 5 | `oe_wifi` | — | yes |

## Hardware Quirks

| ID | Severity | Applies To | Summary | Handled By |
| :--- | :--- | :--- | :--- | :--- |
| `Q-PSRAM-OCTAL` | `boot_panic` | `board` | PSRAM is Octal (OPI) at 80 MHz; Quad PSRAM config panics at boot | `boards/waveshare_esp32s3_touch_amoled_175/sdkconfig.board` |
| `Q-RAILS-FIRST` | `silent_failure` | `pmic` | AXP2101 ALDO1/ALDO2 3.3 V must be up before probing or resetting display, touch, codec | `boards/waveshare_esp32s3_touch_amoled_175/board.cpp` |
| `Q-RAILS-NEVER` | `brick` | `pmic` | Never disable DCDC1 or rewrite the 1.8 V / 1.2 V rails; never set an LDO above 3.3 V | `components/oe_i2c_bus` |
| `Q-VARIANT-PINS` | `silent_failure` | `board` | LCD_RST, TP_RST, I2S_MCLK and PWR_BTN differ between -1.75 and -1.75C; detect via TCA9554 at 0x20 | `boards/waveshare_esp32s3_touch_amoled_175/board.cpp` |
| `Q-I2C-SHARED` | `glitch` | `i2c0` | Touch, IMU, PMIC, RTC, codecs and expander share I2C_NUM_0; every transaction takes oe_i2c_lock() | `components/oe_i2c_bus` |
| `Q-TOUCH-IRQ-GATED` | `perf` | `touch` | Read CST9217 only after TP_INT (GPIO 11) falls; idle = 0 I2C polls | `components/oe_cst9217` |
| `Q-TOUCH-RESET` | `silent_failure` | `touch` | TP_RST low 10 ms, high, then wait >= 50 ms before the first I2C read | `components/oe_cst9217` |
| `Q-TOUCH-ROT180` | `glitch` | `touch` | Touch glass is mounted 180 deg relative to the CO5300 scan | `components/oe_cst9217` |
| `Q-DISP-BE565` | `glitch` | `display` | Framebuffers hold big-endian RGB565 (QSPI is MSB first) | `components/oe_gfx` |
| `Q-DISP-ALIGN2` | `glitch` | `display` | CASET/RASET windows need even start and even size (x0 &= ~1, x1 |= 1) | `components/oe_co5300` |
| `Q-DISP-COLOFF6` | `glitch` | `display` | GRAM is 480 columns; 466 px glass starts at column 6 | `components/oe_co5300` |
| `Q-DISP-NO-BACKLIGHT` | `glitch` | `display` | No backlight pin; brightness is DCS 0x51 (0x53 = 0x20 at init) | `components/oe_co5300` |
| `Q-DISP-ROUND` | `perf` | `display` | Round active area: push 16 cost-balanced chord bands (182,668 px instead of 217,156) | `components/oe_co5300` |
| `Q-DISP-SLPOUT` | `silent_failure` | `display` | LCD_RST low >= 10 ms; wait >= 120 ms after SLPOUT before DISPON | `components/oe_co5300` |
| `Q-AUDIO-MCLK-FIRST` | `silent_failure` | `dac` | Start I2S MCLK before any ES8311 register write; wrong MCLK pin (42 on -1.75C) = silence | `components/oe_es8311` |
| `Q-AUDIO-PA` | `glitch` | `amp` | PA_CTRL (GPIO 46) LOW at boot and between sounds; HIGH only while playing | `components/oe_es8311` |
| `Q-AUDIO-SHARED-I2S` | `silent_failure` | `i2s0` | ES8311 and ES7210 share MCLK/BCLK/WS on I2S_NUM_0 | `components/oe_es8311` |
| `Q-IOEXP-INPUTS` | `glitch` | `tca9554` | Keep TCA9554 config reg 0x03 bits 3..6 = 1 (0x78) | `components/oe_i2c_bus` |
| `Q-IMU-AXES` | `glitch` | `imu` | QMI8658 X/Y are swapped relative to the display frame (screen X = raw Y) | `components/oe_qmi8658` |
| `Q-WIFI-ROUTER` | `silent_failure` | `radio` | Clear WPA3 SAE before esp_wifi_init, disable PMF after set_config, HT20, PS_NONE | `components/oe_wifi` |
| `Q-WIFI-TXPWR` | `silent_failure` | `radio` | Cap TX power at 52 (13 dBm) for clean linear TX on this antenna | `components/oe_wifi` |
| `Q-INTERNAL-RESERVE` | `silent_failure` | `board` | Keep SPIRAM_MALLOC_RESERVE_INTERNAL sufficient so QSPI DMA / Wi-Fi never fail with ESP_ERR_NO_MEM | `sdkconfig.defaults` |
| `Q-USB-64B` | `glitch` | `usb` | macOS USB-Serial/JTAG bulk-IN stalls on exact 64-byte multiples; firmware appends 1-byte trailer | `oe_demos/video_rec.h` |
