# Board Hardware Testbed Template (`hw_test`)

> **Template Notice:** Every physical board under `boards/<id>/` should ship a standalone, buildable ESP-IDF hardware testbed app at `boards/<id>/hw_test/`. This document specifies the required directory layout, build contract, UI + Serial CLI architecture, and subsystem test checklist so that adding a new board with new components produces a consistent, repeatable hardware bring-up and regression testbed.

---

## 1. Directory Layout

```text
boards/<id>/
├── board.yaml
├── board.cpp
├── sdkconfig.board
├── partitions.csv
├── COOKBOOK.md
├── BLACKMAGIC.md
└── hw_test/
    ├── CMakeLists.txt          # Standalone ESP-IDF project pointing at ../../../components
    ├── sdkconfig.defaults      # Inherits ../../../sdkconfig.defaults + ../sdkconfig.board + local overrides
    ├── README.md               # Build/flash commands & board-specific test notes
    └── main/
        ├── CMakeLists.txt      # Registers main.cpp + REQUIRES for every driver in board.yaml
        └── main.cpp            # Tabbed oe_ui testbed + automated SELFTEST + Serial CLI
```

### Build & Flash Contract

Every board's `hw_test` must build and flash out of the box with zero extra arguments:

```bash
cd boards/<id>/hw_test
idf.py build flash monitor
```

---

## 2. Boilerplate Build Files

### `boards/<id>/hw_test/CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.16)
set(PROJECT_VER "0.7.0")
set(OE_BOARD "<id>")
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../../components")
set(SDKCONFIG_DEFAULTS
    "${CMAKE_CURRENT_LIST_DIR}/../../../sdkconfig.defaults"
    "${CMAKE_CURRENT_LIST_DIR}/../sdkconfig.board"
    "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults"
)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hw_test_<short_id>)
```

### `boards/<id>/hw_test/sdkconfig.defaults`

> [!IMPORTANT]
> If `boards/<id>/sdkconfig.board` sets `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="boards/<id>/partitions.csv"`, you **must** override it in `hw_test/sdkconfig.defaults` to `"../partitions.csv"` because ESP-IDF resolves custom partition paths relative to the project directory (`hw_test/`).

```ini
# Resolve board partition table relative to boards/<id>/hw_test/
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="../partitions.csv"

# Enable all opt-in driver capabilities you want to test on this board
# (e.g. CONFIG_OE_BLE_HID=y, CONFIG_OE_BLE_DIS=y, etc.)
```

### `boards/<id>/hw_test/main/CMakeLists.txt`

List `nvs_flash`, `esp_timer`, `oe_hal`, `oe_board`, `oe_gfx`, `oe_ui`, plus every hardware driver referenced by `boards/<id>/board.yaml`.

---

## 3. Dual-Interface Architecture (Touch UI + Serial CLI)

Every `hw_test` app implements **two synchronized control surfaces** backed by the same subsystem modules:

1. **Interactive On-Device UI (`oe_ui`)** *(when `OE_HAS_DISPLAY` is enabled)*:
   - **Geometry-safe layout**: Keep all interactive controls inside the board's safe active area (e.g. inscribed square/safe ring on round panels; full inset rect on rectangular panels).
   - **Navigation bar**: Previous (`<`), Current Page title (`1/N SYS`), Next (`>`), plus a one-tap **`TEST`** button that runs the automated `SELFTEST` suite.
   - **Physical button fallback**: Pressing `BOOT` cycles pages; pressing `PWR` runs the active page's primary action (so boards without touch or with broken touch are still navigable).
2. **Non-Blocking Serial CLI** *(always active, even on headless boards)*:
   - Reads newline-terminated commands from USB-Serial/JTAG / UART0 without blocking the render loop.
   - Required baseline commands:
     - `help` — print available commands and page indices
     - `info` — print board ID, variant, memory (internal DRAM + PSRAM), and populated capabilities
     - `selftest` — run all non-destructive subsystem checks and emit machine-readable `[PASS]` / `[FAIL]` / `[SKIP]` lines + summary
     - `page <idx|name>` — switch active UI page remotely
     - Subsystem-specific action commands (e.g. `ble`, `chime`, `imu`, `pmic`, `disp`, `wifi`, `sd`, `rtc`)

---

## 4. Standardized Subsystem Pages & Self-Test Contract

Include a page and a `selftest_<subsys>()` function for every component category present in `board.yaml`. Absent/optional components (e.g. `TCA9554` on `-1.75C`) must report **`SKIP (absent)`** rather than failing.

| # | Page ID | Scope & Required Showcase Controls | Non-Destructive `SELFTEST` Check |
| :-: | :--- | :--- | :--- |
| 0 | **`SYS`** | Board ID & variant, Free Internal DRAM / PSRAM, Wake reason, Button live counters (press/long/double), Secure Store status | `oe_board_get()` valid, DRAM > threshold, PSRAM present (if configured) |
| 1 | **`DISP`** | Brightness slider/steps (`0x51`), Hardware rotation/mirror (`0x36`), Invert (`0x21`/`0x20`), AOD idle (`0x39`), Partial rows, Color bars / FPS counter | Display state `READY`, actual PCLK > 0 |
| 2 | **`TOUCH`** | Live single + multi-touch coordinates, flick velocity, gesture log (tap/double-tap/palm), I²C recovery counter | Touch controller initialized, 0 stuck recovery faults |
| 3 | **`IMU`** | Live Accel/Gyro bars, Range/ODR/LPF switcher, Hardware Pedometer (steps), Tap/Motion/WoM interrupt status, FIFO burst, Self-Test & Calibration, IMU die temp | `WHO_AM_I` present, `read_temp_c()` in plausible range (`-20..85 °C`), FIFO/self-test passes |
| 4 | **`PMIC`** | Batt %, mV, VBUS, VSYS, die temp, NTC temp, Charge current/voltage/IINLIM controls, LDO rail status, PWR key timing, CHGLED, Watchdog test, Light/Deep Sleep | PMIC present, `vsys_mv` in valid range (`2800..5500 mV`), IRQ poll succeeds |
| 5 | **`AUDIO`** | Speaker chime/beep/tone sweep, Sample-rate selector, Runtime volume/mute, ALC/EQ toggles, Dual-Mic + AEC level meter, PGA gain, HPF/ALC, Live mic→speaker loopback | DAC/ADC init state `READY` (or `SKIP` if absent) |
| 6 | **`RADIO`** | **BLE**: live identifier (`oe_ble_set_device_name`), ADV/pair, HID, DIS/CTS/FindMe, 2M/Coded PHY, Beacons, Mic stream, Wi-Fi Prov, OTA.<br>**Wi-Fi**: STA scan/join, ESP-NOW ping, SoftAP, mDNS, PS mode | BLE init + `oe_ble_get_device_name()` non-empty; Wi-Fi init status valid |
| 7 | **`IO`** | MicroSD mount + atomic R/W benchmark, PCF85063 RTC time/alarm/timer/offset/RAM, TCA9554 pin states, Expansion header (UART/GPIO/PWM/ADC/RMT/PCNT), USB-OTG mode | Variant-guarded probe for SD/RTC/TCA (`SKIP` if absent on variant); safe-GPIO guard check |

---

## 5. Automated `SELFTEST` Output Format

All `hw_test` apps print a deterministic summary block on serial so CI or a host script can parse results:

```text
=== OE HW_TEST SELFTEST: <board_id> (<variant_id>) ===
[PASS] SYS     : dram=215KB psram=7812KB wake=COLD
[PASS] DISP    : CO5300 466x466 pclk=80MHz
[PASS] TOUCH   : CST9217 recoveries=0
[PASS] IMU     : QMI8658 temp=31.4C
[PASS] PMIC    : AXP2101 batt=88% vbat=4082mV vbus=5012mV
[PASS] AUDIO   : ES8311=READY ES7210=READY
[PASS] BLE     : name=BT_OE_DDBA state=IDLE
[SKIP] SD      : absent on variant 1.75C
=== SELFTEST SUMMARY: 7 PASS, 0 FAIL, 1 SKIP ===
```

---

## 6. Living-Testbed Rule

1. **New board**: Copy `boards/waveshare_esp32s3_touch_amoled_175/hw_test/` as a starting point, update `OE_BOARD` in `CMakeLists.txt`, adjust `sdkconfig.defaults`, and enable/remove pages to match `board.yaml`.
2. **New driver capability**: Whenever a new capability is added to any `components/oe_*` driver, expose a control and/or `SELFTEST` check for it in the reference board's `hw_test` in the same PR.
3. **Safety first**: Never put destructive operations (eFuse burns, NVS erase, PMIC hard power-off, disabling core rails) inside automated `SELFTEST` — keep them behind explicit manual confirmation buttons or dedicated serial commands.
