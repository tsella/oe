// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
//
// oe_ble_caps.h — Pure C/C++20 host-testable capability bitmask & protocol codecs
// for opt-in oe_ble features (HID, CTS, ANCS, AMS, BTHome v2, iBeacon, Wi-Fi Prov, OTA).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

// Capability bitmask returned by oe_ble_get_capabilities()
#define OE_BLE_CAP_HID             (1u << 0)
#define OE_BLE_CAP_PASSKEY_PAIRING (1u << 1)
#define OE_BLE_CAP_DIS             (1u << 2)
#define OE_BLE_CAP_CTS             (1u << 3)
#define OE_BLE_CAP_FIND_ME         (1u << 4)
#define OE_BLE_CAP_PHY_2M_DLE      (1u << 5)
#define OE_BLE_CAP_PHY_CODED       (1u << 6)
#define OE_BLE_CAP_APPLE_AMS       (1u << 7)
#define OE_BLE_CAP_APPLE_ANCS      (1u << 8)
#define OE_BLE_CAP_GATT_CLIENT     (1u << 9)
#define OE_BLE_CAP_WIFI_PROV       (1u << 10)
#define OE_BLE_CAP_OTA             (1u << 11)
#define OE_BLE_CAP_BEACON          (1u << 12)

// ---- HID Consumer Control (Media Remote) bitmask (Report ID 2, 1 byte) ----
#define OE_BLE_HID_MEDIA_PLAY_PAUSE (1u << 0)
#define OE_BLE_HID_MEDIA_NEXT       (1u << 1)
#define OE_BLE_HID_MEDIA_PREV       (1u << 2)
#define OE_BLE_HID_MEDIA_STOP       (1u << 3)
#define OE_BLE_HID_MEDIA_VOL_UP     (1u << 4)
#define OE_BLE_HID_MEDIA_VOL_DOWN   (1u << 5)
#define OE_BLE_HID_MEDIA_MUTE       (1u << 6)

// ---- Current Time Service (0x1805 / 0x2A2B) — 10 bytes ----
typedef struct {
    uint16_t year;          // 1582..9999 (0 = unknown)
    uint8_t  month;         // 1..12
    uint8_t  day;           // 1..31
    uint8_t  hour;          // 0..23
    uint8_t  minute;        // 0..59
    uint8_t  second;        // 0..59
    uint8_t  day_of_week;   // 1=Mon..7=Sun (0 = unknown)
    uint8_t  fractions256;  // 1/256 s
    uint8_t  adjust_reason; // Bitmask (1=manual, 2=ext ref, 4=tz, 8=dst)
} oe_ble_cts_time_t;

static inline void oe_ble_cts_encode(const oe_ble_cts_time_t *t, uint8_t out[10]) {
    if (!t || !out) return;
    out[0] = (uint8_t)(t->year & 0xFFu);
    out[1] = (uint8_t)(t->year >> 8);
    out[2] = t->month;
    out[3] = t->day;
    out[4] = t->hour;
    out[5] = t->minute;
    out[6] = t->second;
    out[7] = t->day_of_week;
    out[8] = t->fractions256;
    out[9] = t->adjust_reason;
}

static inline bool oe_ble_cts_decode(const uint8_t *buf, size_t len, oe_ble_cts_time_t *out) {
    if (!buf || !out || len < 10u) return false;
    uint16_t yr = (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    if (!(yr == 0u || (yr >= 1582u && yr <= 9999u))) {
        return false;
    }
    if (buf[2] < 1u || buf[2] > 12u ||
        buf[3] < 1u || buf[3] > 31u ||
        buf[4] > 23u || buf[5] > 59u || buf[6] > 59u || buf[7] > 7u) {
        return false;
    }
    out->year          = yr;
    out->month         = buf[2];
    out->day           = buf[3];
    out->hour          = buf[4];
    out->minute        = buf[5];
    out->second        = buf[6];
    out->day_of_week   = buf[7];
    out->fractions256  = buf[8];
    out->adjust_reason = buf[9];
    return true;
}

// ---- Apple ANCS Notification Source (8-byte payload) ----
typedef struct {
    uint8_t  event_id;       // 0=Added, 1=Modified, 2=Removed
    uint8_t  event_flags;    // Bit0=Silent, Bit1=Important, Bit2=PreExisting, Bit3=PosAction, Bit4=NegAction
    uint8_t  category_id;    // 0=Other, 1=IncomingCall, 2=MissedCall, 4=Social, 5=Schedule, 6=Email, ...
    uint8_t  category_count; // Active notifications in this category
    uint32_t uid;            // Unique notification identifier (LE u32)
} oe_ble_ancs_event_t;

static inline bool oe_ble_ancs_parse_event(const uint8_t *buf, size_t len, oe_ble_ancs_event_t *out) {
    if (!buf || !out || len < 8u || buf[0] > 2u) return false;
    out->event_id       = buf[0];
    out->event_flags    = buf[1];
    out->category_id    = buf[2];
    out->category_count = buf[3];
    out->uid = (uint32_t)buf[4] | ((uint32_t)buf[5] << 8) |
               ((uint32_t)buf[6] << 16) | ((uint32_t)buf[7] << 24);
    return true;
}

// ---- Apple AMS Remote Command IDs ----
typedef enum {
    OE_BLE_AMS_CMD_PLAY        = 0,
    OE_BLE_AMS_CMD_PAUSE       = 1,
    OE_BLE_AMS_CMD_TOGGLE_PLAY = 2,
    OE_BLE_AMS_CMD_NEXT_TRACK  = 3,
    OE_BLE_AMS_CMD_PREV_TRACK  = 4,
    OE_BLE_AMS_CMD_VOL_UP      = 5,
    OE_BLE_AMS_CMD_VOL_DOWN    = 6,
} oe_ble_ams_cmd_t;

// ---- Wi-Fi Provisioning Frame Parser ("SSID\nPASSWORD" or "SSID" open network, bounded, no control chars) ----
static inline bool oe_ble_wifi_prov_parse(const uint8_t *buf, size_t len,
                                          char *ssid_out, size_t ssid_cap,
                                          char *pass_out, size_t pass_cap) {
    if (!buf || len == 0u || !ssid_out || ssid_cap < 2u || !pass_out || pass_cap < 1u) return false;
    size_t nl = 0u;
    while (nl < len && buf[nl] != '\n') nl++;
    if (nl == 0u || nl > 32u || nl >= ssid_cap) return false;
    size_t plen = (nl < len) ? (len - nl - 1u) : 0u;
    if (!(plen == 0u || (plen >= 8u && plen <= 64u)) || plen >= pass_cap) return false;
    for (size_t i = 0u; i < nl; ++i) {
        uint8_t c = buf[i];
        if (c < 0x20u || c == 0x7Fu) return false;
    }
    for (size_t i = 0u; i < plen; ++i) {
        uint8_t c = buf[nl + 1u + i];
        if (c < 0x20u || c == 0x7Fu) return false;
    }
    memcpy(ssid_out, buf, nl);
    ssid_out[nl] = '\0';
    if (plen > 0u) memcpy(pass_out, buf + nl + 1u, plen);
    pass_out[plen] = '\0';
    return true;
}

// ---- BLE OTA / Live UI Push Events ----
typedef enum {
    OE_BLE_OTA_EV_BEGIN = 0, // data=4-byte LE total_size (optional)
    OE_BLE_OTA_EV_CHUNK = 1, // data=chunk payload, offset=byte offset
    OE_BLE_OTA_EV_END   = 2, // transfer complete; verify & commit
    OE_BLE_OTA_EV_ABORT = 3, // transfer cancelled or peer disconnected
} oe_ble_ota_ev_t;

// ---- iBeacon Manufacturer Data Encoder (25 bytes, Apple Company ID 0x004C) ----
static inline void oe_ble_ibeacon_encode(const uint8_t uuid16_be[16],
                                         uint16_t major, uint16_t minor,
                                         int8_t tx_power_at_1m,
                                         uint8_t out[25]) {
    if (!uuid16_be || !out) return;
    out[0] = 0x4Cu; out[1] = 0x00u; // Apple Inc. (LE)
    out[2] = 0x02u; out[3] = 0x15u; // iBeacon subtype + 21-byte length
    memcpy(out + 4, uuid16_be, 16u);
    out[20] = (uint8_t)(major >> 8); out[21] = (uint8_t)(major & 0xFFu);
    out[22] = (uint8_t)(minor >> 8); out[23] = (uint8_t)(minor & 0xFFu);
    out[24] = (uint8_t)tx_power_at_1m;
}

// ---- BTHome v2 Service Data Encoder (UUID 0xFCD2, Home Assistant native) ----
// Encodes battery % (0..100), temperature in 0.01 C (e.g. 2450 = 24.50 C),
// and optional button event (0=none, 1=press, 2=double, 3=triple, 4=long).
// Returns total encoded bytes (including 2-byte LE UUID 0xD2, 0xFC prefix).
static inline size_t oe_ble_bthome_v2_encode(uint8_t batt_pct,
                                             int16_t temp_c_x100,
                                             uint8_t btn_event,
                                             uint8_t *out, size_t out_cap) {
    if (!out || out_cap < 10u) return 0u;
    if (batt_pct > 100u) batt_pct = 100u;
    size_t n = 0u;
    out[n++] = 0xD2u; out[n++] = 0xFCu; // BTHome v2 16-bit Service UUID (LE)
    out[n++] = 0x40u;                   // Device Info: BTHome v2, unencrypted, regular
    // Object IDs must be strictly ascending in BTHome v2: 0x01 (batt) < 0x02 (temp) < 0x3A (btn)
    out[n++] = 0x01u; out[n++] = batt_pct;
    out[n++] = 0x02u;
    out[n++] = (uint8_t)((uint16_t)temp_c_x100 & 0xFFu);
    out[n++] = (uint8_t)((uint16_t)temp_c_x100 >> 8);
    if (btn_event != 0u && n + 2u <= out_cap) {
        out[n++] = 0x3Au; out[n++] = btn_event;
    }
    return n;
}

#ifdef __cplusplus
}
#endif
