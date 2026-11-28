# Hardware Testbed — Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C

Standalone ESP-IDF hardware verification and capability showcase app built according to [`boards/HW_TEST_TEMPLATE.md`](../../HW_TEST_TEMPLATE.md).

## Build & Flash

```bash
cd boards/waveshare_esp32s3_touch_amoled_175/hw_test
source ~/esp/esp-idf/export.sh
idf.py build flash monitor
```

## Pages

| # | Page | Subsystems Exercised |
| :-: | :--- | :--- |
| 0 | **SYS** | Board variant detection (`1.75C` vs `1.75`), Internal DRAM / PSRAM, wake reason, BOOT/PWR buttons |
| 1 | **DISP** | CO5300 brightness steps (`0x51`), AOD 8-color idle (`0x39`), partial rows (`0x30`), display FPS |
| 2 | **TOUCH** | CST9217 live coordinates, flick velocity (`vx`/`vy`), I²C recovery counter |
| 3 | **IMU** | QMI8658 live Accel/Gyro bars, die temp, WoM, FIFO burst capture, standby toggle |
| 4 | **PMIC** | AXP2101 battery %, VBAT, VBUS, VSYS, die temp, charge current/voltage, IRQ poll |
| 5 | **AUDIO** | ES8311 chime/beep playback, ES7210 dual-mic capture meter, PGA gain, mute |
| 6 | **RADIO** | BLE (`BT_OE_TEST_<MAC4>` ADV, live rename, status) + Wi-Fi scan/status |
| 7 | **IO** | MicroSD mount & atomic R/W (bare `-1.75`), PCF85063 RTC, TCA9554 expander, Expansion Header GPIO/PWM |

## Serial CLI Commands

Type commands in `idf.py monitor`:
- `help` — list commands and pages
- `info` — print board identity, memory, and capabilities
- `selftest` — run non-destructive pass/fail checks across all populated components
- `page <0..7>` — switch active UI page
- `chime` — play ES8311 Westminster chime
- `ble` — toggle BLE advertising
