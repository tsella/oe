# `oe_ble` — Bluetooth 5.0 LE Capabilities Guide

`components/oe_ble` wraps ESP-IDF's **NimBLE** stack (pinned to Core 0, PSRAM heap, `0 B` default internal DRAM overhead) with a deterministic state machine (`SM-14`) and **13 opt-in BLE 5.0 capabilities**.

Every optional capability is **disabled by default (`default n`)** in `components/oe_ble/Kconfig` so minimal firmware pays **0 bytes of Flash and 0 bytes of RAM** for features it doesn't use. Disabled APIs still compile cleanly and return `ESP_ERR_NOT_SUPPORTED`.

---

## 1. Always-On Core Features

| Feature | Details |
| :--- | :--- |
| **GAP Advertising & Scan** | `oe_ble_start_advertising()`, `oe_ble_start_scan()`, `oe_ble_format_mac_name("BT_OE_", ...)` → `BT_OE_<MAC4>`, GAP Appearance (`OE_BLE_APPEARANCE_HEADSET` / `MICROPHONE` / `GENERIC_AUDIO`) |
| **LE Secure Connections + Bonding** | Just Works bonding by default (`sm_sc=1`, `sm_bonding=1`, NVS bond store) |
| **Battery Service (`0x180F`)** | `oe_ble_update_battery(pct)` (Read + Notify on `0x2A19`) |
| **Optimi Telemetry Service** | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` — RX (`6e400002`, Write Enc), TX (`6e400003`, Read Enc + Notify) |
| **Encrypted Mic PCM Stream** | `6e400004-b5a3-f393-e0a9-e50e24dcca9e` — `oe_ble_is_audio_subscribed()` + `oe_ble_notify_audio()` (8 kHz mono 16-bit PCM from `ES7210`) |
| **Power Profiles & Radio Sleep** | `OE_BLE_PWR_PERF` / `BALANCED` / `SAVER`, `oe_ble_sleep(true/false)` |

---

## 1b. Configuring the Bluetooth Identifier (Device Name)

Implementers can set the advertised BLE identifier in **three ways** (highest precedence first):

1. **Runtime update** (even while advertising — refreshes the ADV PDU live):
   ```c
   oe_ble_set_device_name("ACME_Watch");
   // Read back active identifier:
   char id[32];
   oe_ble_get_device_name(id, sizeof(id));
   ```
2. **At init time** via `oe_ble_cfg_t.device_name` (literal or MAC-suffixed):
   ```c
   oe_ble_cfg_t cfg = OE_BLE_CFG_DEFAULT();
   cfg.device_name = "MyGadget"; // or oe_ble_format_mac_name("MY_", buf, sizeof(buf))
   oe_ble_init(&cfg);
   ```
3. **Compile-time via Kconfig** (`sdkconfig.defaults` or `idf.py menuconfig`):
   ```ini
   CONFIG_OE_BLE_DEVICE_NAME="ACME_"
   CONFIG_OE_BLE_APPEND_MAC4=y   # advertises "ACME_DDBA"; set =n for exact literal name
   ```

> **ADV PDU Name Budget:** With GAP Appearance (`0x0842`) enabled, names up to **15 bytes** fit untruncated (13 bytes when `CONFIG_OE_BLE_HID=y` also advertises `0x1812`); longer names are automatically truncated in the ADV packet while remaining full-length in the GAP Device Name characteristic.

---

## 2. Opt-In Capabilities (`default n`)

Enable any subset in `sdkconfig.defaults` or `idf.py menuconfig` → **Optimi Embedded (oe_ble) Bluetooth 5.0 LE Driver → Optional BLE Capabilities**, and query at runtime with `oe_ble_get_capabilities()`.

| Kconfig Flag | Runtime Bit | What It Adds | Key API / GATT UUID |
| :--- | :--- | :--- | :--- |
| `CONFIG_OE_BLE_HID` | `OE_BLE_CAP_HID` | **HID over GATT (`0x1812`)**: Keyboard (ID 1), Media Remote (ID 2), Mouse (ID 3). **Makes the board appear natively in macOS / iOS / Windows / Android System Bluetooth Settings.** | `oe_ble_hid_send_media()`, `oe_ble_hid_send_key()`, `oe_ble_hid_send_mouse()` |
| `CONFIG_OE_BLE_PASSKEY_PAIRING` | `OE_BLE_CAP_PASSKEY_PAIRING` | **MITM-protected 6-digit PIN / Numeric Comparison** pairing (display PIN on AMOLED) | `passkey_cb`, `oe_ble_confirm_passkey(accept)` |
| `CONFIG_OE_BLE_DIS` | `OE_BLE_CAP_DIS` | **Device Information Service (`0x180A`)**: Manufacturer, Model, FW/HW rev | `0x2A29`, `0x2A24`, `0x2A26`, `0x2A27` |
| `CONFIG_OE_BLE_CTS` | `OE_BLE_CAP_CTS` | **Current Time Service (`0x1805`)**: 10-byte clock sync without Wi-Fi/NTP | `cts_cb`, `oe_ble_cts_set_time()`, `0x2A2B` |
| `CONFIG_OE_BLE_FIND_ME` | `OE_BLE_CAP_FIND_ME` | **Immediate Alert / Find Me (`0x1802`)**: alert level `0=None, 1=Mild, 2=High` | `alert_cb`, `0x2A06` |
| `CONFIG_OE_BLE_PHY_2M_DLE` | `OE_BLE_CAP_PHY_2M_DLE` | **BLE 5.0 2M PHY + 251-byte DLE**: auto-negotiated on connect for 2–3× throughput | `oe_ble_request_2m_dle()` |
| `CONFIG_OE_BLE_PHY_CODED` | `OE_BLE_CAP_PHY_CODED` | **BLE 5.0 Coded PHY (Long Range)**: S=2 or S=8 for ~4× outdoor range | `oe_ble_request_coded_phy(s8)` |
| `CONFIG_OE_BLE_APPLE_AMS` | `OE_BLE_CAP_APPLE_AMS` | **Apple Media Service (iOS)**: discover Now Playing & send Play/Pause/Next/Prev/Vol | `oe_ble_ams_discover()`, `oe_ble_ams_send_command()` |
| `CONFIG_OE_BLE_APPLE_ANCS` | `OE_BLE_CAP_APPLE_ANCS` | **Apple Notification Center (iOS)**: live iPhone notifications + Accept/Dismiss | `oe_ble_ancs_discover()`, `ancs_cb`, `oe_ble_ancs_perform_action()` |
| `CONFIG_OE_BLE_GATT_CLIENT` | `OE_BLE_CAP_GATT_CLIENT` | **Central GATT Client**: connect to HR straps (`0x180D`), sensors, or peer `oe` boards | `oe_ble_connect()`, `oe_ble_gattc_write()`, `gattc_notify_cb` |
| `CONFIG_OE_BLE_WIFI_PROV` | `OE_BLE_CAP_WIFI_PROV` | **Encrypted BLE Wi-Fi Provisioning**: receives `"SSID\nPASSWORD"` over encrypted GATT | `wifi_prov_cb`, `6e400010` / `6e400011` |
| `CONFIG_OE_BLE_OTA` | `OE_BLE_CAP_OTA` | **Encrypted BLE OTA / Live UI Push**: chunked transfer for firmware OTA or `oe_xml_rt` blobs | `ota_cb`, `6e400020` / `6e400021` (ctrl) / `6e400022` (data) |
| `CONFIG_OE_BLE_BEACON` | `OE_BLE_CAP_BEACON` | **Beacons & Presence**: non-connectable **iBeacon** and **BTHome v2** (Home Assistant) | `oe_ble_beacon_start_ibeacon()`, `oe_ble_beacon_start_bthome()` |

---

## 3. Quick-Start Recipes

### A. Media Remote / Presentation Clicker (Visible in macOS & iOS Bluetooth Settings)
`sdkconfig.defaults`:
```ini
CONFIG_OE_BLE_HID=y
CONFIG_OE_BLE_DIS=y
CONFIG_OE_BLE_PHY_2M_DLE=y
```
Firmware:
```c
char name[20];
oe_ble_format_mac_name("BT_OE_", name, sizeof(name));

oe_ble_cfg_t cfg = OE_BLE_CFG_DEFAULT();
cfg.device_name = name;
cfg.appearance  = OE_BLE_APPEARANCE_HEADSET;
oe_ble_init(&cfg);
oe_ble_start_advertising();

// Tap Play/Pause (press + release):
oe_ble_hid_send_media(OE_BLE_HID_MEDIA_PLAY_PAUSE);
vTaskDelay(pdMS_TO_TICKS(20));
oe_ble_hid_send_media(0);
```

### B. On-Screen 6-Digit Passkey Pairing + Encrypted Wi-Fi Provisioning → `oe_secure_store`
`sdkconfig.defaults`:
```ini
CONFIG_OE_BLE_PASSKEY_PAIRING=y
CONFIG_OE_BLE_WIFI_PROV=y
```
Firmware:
```c
static void on_passkey(uint32_t pin, bool confirm_needed, void *ctx) {
    // Show pin (%06lu) on AMOLED; call oe_ble_confirm_passkey(true) on user tap
}
static void on_wifi_prov(const char *ssid, const char *pass, void *ctx) {
    oe_sec_set_str("wifi", "ssid", ssid);
    oe_sec_set_str("wifi", "pass", pass);
    oe_wifi_connect(ssid, pass);
}

oe_ble_ext_cbs_t cbs = { .passkey_cb = on_passkey, .wifi_prov_cb = on_wifi_prov };
oe_ble_set_ext_callbacks(&cbs);
```

### C. Home Assistant Zero-Config Sensor (BTHome v2 Beacon)
`sdkconfig.defaults`:
```ini
CONFIG_OE_BLE_BEACON=y
```
Firmware:
```c
// Broadcast battery %, temperature (24.50 C), and single-press event to Home Assistant:
oe_ble_beacon_start_bthome(87, 2450, 1);
```

### D. BLE OTA / Live `oe_xml_rt` UI Push Protocol (`6e400020-...`)
1. Write `0x01` + optional 4-byte LE total size to Control (`6e400021`) → fires `OE_BLE_OTA_EV_BEGIN`.
2. Write raw payload chunks (up to `MTU - 3` bytes) to Data (`6e400022`, Write-No-Rsp) → fires `OE_BLE_OTA_EV_CHUNK` with running byte offset.
3. Write `0x02` to Control (`6e400021`) → fires `OE_BLE_OTA_EV_END` (or `0x03` / disconnect → `OE_BLE_OTA_EV_ABORT`).

---

## 4. ESP32-S3 Silicon Limits (Not Supported by Hardware)

- **Bluetooth Classic (`A2DP`, `HFP`/`HSP`, `SPP`)**: ESP32-S3 is **BLE 5.0 only**; it cannot act as a native OS Classic Bluetooth speaker/headset/microphone.
- **BLE 5.2+ LE Audio (`ISO` / `CIS` / `BIS` / LC3)**: ESP32-S3 radio hardware does not support Isochronous Channels.
- **Workarounds**: Use `CONFIG_OE_BLE_HID` for native OS media control, the encrypted Audio/Mic GATT stream (`6e400004`) for companion-app mic capture, or USB-C UAC 1.0 for wired OS audio.
