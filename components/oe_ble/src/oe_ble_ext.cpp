// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
//
// oe_ble_ext.cpp — Modular opt-in BLE 5.0 capabilities (all disabled by default in Kconfig).
// Each capability compiles to 0 bytes of GATT tables/handlers when its CONFIG_OE_BLE_* flag is n.
#include "oe_ble.h"
#include "sdkconfig.h"

#include <limits.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

[[maybe_unused]] static const char *TAG = "oe_ble_ext";

#ifdef CONFIG_SPIRAM
#define OE_BLE_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define OE_BLE_EXT_BSS
#endif

uint32_t oe_ble_get_capabilities(void) {
    uint32_t caps = 0u;
#if defined(CONFIG_BT_ENABLED) && defined(CONFIG_BT_NIMBLE_ENABLED)
#ifdef CONFIG_OE_BLE_HID
    caps |= OE_BLE_CAP_HID;
#endif
#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
    caps |= OE_BLE_CAP_PASSKEY_PAIRING;
#endif
#ifdef CONFIG_OE_BLE_DIS
    caps |= OE_BLE_CAP_DIS;
#endif
#ifdef CONFIG_OE_BLE_CTS
    caps |= OE_BLE_CAP_CTS;
#endif
#ifdef CONFIG_OE_BLE_FIND_ME
    caps |= OE_BLE_CAP_FIND_ME;
#endif
#ifdef CONFIG_OE_BLE_PHY_2M_DLE
    caps |= OE_BLE_CAP_PHY_2M_DLE;
#endif
#ifdef CONFIG_OE_BLE_PHY_CODED
    caps |= OE_BLE_CAP_PHY_CODED;
#endif
#ifdef CONFIG_OE_BLE_APPLE_AMS
    caps |= OE_BLE_CAP_APPLE_AMS;
#endif
#ifdef CONFIG_OE_BLE_APPLE_ANCS
    caps |= OE_BLE_CAP_APPLE_ANCS;
#endif
#ifdef CONFIG_OE_BLE_GATT_CLIENT
    caps |= OE_BLE_CAP_GATT_CLIENT;
#endif
#ifdef CONFIG_OE_BLE_WIFI_PROV
    caps |= OE_BLE_CAP_WIFI_PROV;
#endif
#ifdef CONFIG_OE_BLE_OTA
    caps |= OE_BLE_CAP_OTA;
#endif
#ifdef CONFIG_OE_BLE_BEACON
    caps |= OE_BLE_CAP_BEACON;
#endif
#endif
    return caps;
}

// Internal hooks shared with oe_ble.cpp
struct ble_hs_adv_fields;
extern "C" uint16_t  oe_ble_priv_conn_handle(void);
extern "C" bool      oe_ble_priv_conn_encrypted(void);
extern "C" uint8_t   oe_ble_priv_own_addr_type(void);
extern "C" bool      oe_ble_priv_is_initialized(void);
extern "C" bool      oe_ble_priv_lock(uint32_t timeout_ms);
extern "C" void      oe_ble_priv_unlock(void);
extern "C" esp_err_t oe_ble_priv_connect(const uint8_t addr[6], uint8_t addr_type);
extern "C" esp_err_t oe_ble_priv_start_beacon(const struct ble_hs_adv_fields *fields, uint16_t itvl_units);

static portMUX_TYPE    s_ext_preinit_mux = portMUX_INITIALIZER_UNLOCKED;
static oe_ble_ext_cbs_t s_ext_cbs        = {};

static oe_ble_ext_cbs_t snapshot_ext_cbs(uint32_t timeout_ms) {
    oe_ble_ext_cbs_t snap = {};
    if (oe_ble_priv_lock(timeout_ms)) {
        portENTER_CRITICAL(&s_ext_preinit_mux);
        snap = s_ext_cbs;
        portEXIT_CRITICAL(&s_ext_preinit_mux);
        oe_ble_priv_unlock();
    } else {
        portENTER_CRITICAL(&s_ext_preinit_mux);
        snap = s_ext_cbs;
        portEXIT_CRITICAL(&s_ext_preinit_mux);
    }
    return snap;
}

esp_err_t oe_ble_set_ext_callbacks(const oe_ble_ext_cbs_t *cbs) {
    bool locked = oe_ble_priv_lock(UINT32_MAX);
    portENTER_CRITICAL(&s_ext_preinit_mux);
    if (!cbs) {
        memset(&s_ext_cbs, 0, sizeof(s_ext_cbs));
    } else {
        s_ext_cbs = *cbs;
    }
    portEXIT_CRITICAL(&s_ext_preinit_mux);
    if (locked) {
        oe_ble_priv_unlock();
    }
    return ESP_OK;
}

#if defined(CONFIG_BT_ENABLED) && defined(CONFIG_BT_NIMBLE_ENABLED)

#include "esp_random.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_sm.h"

#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
#define OE_BLE_EXT_F_RD_SEC  (BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN)
#define OE_BLE_EXT_F_WR_SEC  (BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)
#define OE_BLE_EXT_F_NTF_SEC (BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC | BLE_GATT_CHR_F_NOTIFY_INDICATE_AUTHEN)
#else
#define OE_BLE_EXT_F_RD_SEC  (BLE_GATT_CHR_F_READ_ENC)
#define OE_BLE_EXT_F_WR_SEC  (BLE_GATT_CHR_F_WRITE_ENC)
#define OE_BLE_EXT_F_NTF_SEC (BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC)
#endif

// ============================================================================
// 1. HID over GATT (0x1812 — Keyboard ID 1, Media Remote ID 2, Mouse ID 3)
// ============================================================================
#ifdef CONFIG_OE_BLE_HID
static const ble_uuid16_t k_uuid_hid_svc     = BLE_UUID16_INIT(0x1812u);
static const ble_uuid16_t k_uuid_hid_info    = BLE_UUID16_INIT(0x2A4Au);
static const ble_uuid16_t k_uuid_hid_map     = BLE_UUID16_INIT(0x2A4Bu);
static const ble_uuid16_t k_uuid_hid_ctrl    = BLE_UUID16_INIT(0x2A4Cu);
static const ble_uuid16_t k_uuid_hid_report  = BLE_UUID16_INIT(0x2A4Du);
static const ble_uuid16_t k_uuid_hid_proto   = BLE_UUID16_INIT(0x2A4Eu);
static const ble_uuid16_t k_uuid_hid_rep_ref = BLE_UUID16_INIT(0x2908u);

static uint16_t s_hid_kbd_hdl    = 0;
static uint16_t s_hid_media_hdl  = 0;
static uint16_t s_hid_mouse_hdl  = 0;
static uint8_t  s_hid_proto_mode = 1; // Report Protocol (0=Boot, 1=Report)

// Composite USB HID Report Map: ID 1 = Keyboard (8B), ID 2 = Consumer Media (1B), ID 3 = Mouse (4B)
static const uint8_t k_hid_report_map[] = {
    // Report ID 1: Keyboard
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,
    0xC0,
    // Report ID 2: Consumer Media Controls (7 bits + 1 pad bit)
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x02,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x07,
    0x09, 0xCD, // Play/Pause
    0x09, 0xB5, // Next Track
    0x09, 0xB6, // Previous Track
    0x09, 0xB7, // Stop
    0x09, 0xE9, // Volume Up
    0x09, 0xEA, // Volume Down
    0x09, 0xE2, // Mute
    0x81, 0x02,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x03,
    0xC0,
    // Report ID 3: Mouse (buttons + dx + dy + wheel)
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x03, 0x09, 0x01, 0xA1, 0x00,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
    0x95, 0x01, 0x75, 0x05, 0x81, 0x01,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
};

static int gatt_hid_access(uint16_t conn_hdl, uint16_t attr_hdl,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_hdl; (void)attr_hdl;
    uintptr_t tag = (uintptr_t)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        if (tag == 1) {
            static const uint8_t info[4] = { 0x11, 0x01, 0x00, 0x02 }; // HID v1.11, Normally Connectable
            return os_mbuf_append(ctxt->om, info, sizeof(info)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        if (tag == 2) {
            return os_mbuf_append(ctxt->om, k_hid_report_map, sizeof(k_hid_report_map)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        if (tag == 3) {
            return os_mbuf_append(ctxt->om, &s_hid_proto_mode, 1) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        uint8_t zero[8] = {};
        size_t zlen = (tag == 11) ? 8u : (tag == 12 ? 1u : 4u);
        return os_mbuf_append(ctxt->om, zero, zlen) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        if (tag == 3) {
            if (OS_MBUF_PKTLEN(ctxt->om) != 1u) {
                return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
            }
            uint8_t mode = 0u;
            os_mbuf_copydata(ctxt->om, 0, 1, &mode);
            if (mode > 1u) {
                return BLE_ATT_ERR_UNLIKELY;
            }
            s_hid_proto_mode = mode;
            return 0;
        }
        if (tag == 4) {
            if (OS_MBUF_PKTLEN(ctxt->om) != 1u) {
                return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
            }
            uint8_t ctrl = 0u;
            os_mbuf_copydata(ctxt->om, 0, 1, &ctrl);
            if (ctrl > 1u) {
                return BLE_ATT_ERR_UNLIKELY;
            }
            return 0;
        }
        return BLE_ATT_ERR_UNLIKELY;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int gatt_hid_dsc_access(uint16_t conn_hdl, uint16_t attr_hdl,
                               struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_hdl; (void)attr_hdl;
    uint8_t ref[2] = { (uint8_t)(uintptr_t)arg, 1u }; // { report_id, Input(1) }
    return os_mbuf_append(ctxt->om, ref, sizeof(ref)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_dsc_def s_hid_kbd_dsc[]   = { { &k_uuid_hid_rep_ref.u, BLE_ATT_F_READ, 0, gatt_hid_dsc_access, (void *)1 }, { nullptr, 0, 0, nullptr, nullptr } };
static const struct ble_gatt_dsc_def s_hid_media_dsc[] = { { &k_uuid_hid_rep_ref.u, BLE_ATT_F_READ, 0, gatt_hid_dsc_access, (void *)2 }, { nullptr, 0, 0, nullptr, nullptr } };
static const struct ble_gatt_dsc_def s_hid_mouse_dsc[] = { { &k_uuid_hid_rep_ref.u, BLE_ATT_F_READ, 0, gatt_hid_dsc_access, (void *)3 }, { nullptr, 0, 0, nullptr, nullptr } };

static const struct ble_gatt_chr_def s_hid_chrs[] = {
    { &k_uuid_hid_info.u,   gatt_hid_access, (void *)1,  nullptr,
      BLE_GATT_CHR_F_READ, 0, nullptr, nullptr },
    { &k_uuid_hid_map.u,    gatt_hid_access, (void *)2,  nullptr,
      BLE_GATT_CHR_F_READ, 0, nullptr, nullptr },
    { &k_uuid_hid_proto.u,  gatt_hid_access, (void *)3,  nullptr,
      BLE_GATT_CHR_F_READ | OE_BLE_EXT_F_RD_SEC | BLE_GATT_CHR_F_WRITE_NO_RSP | OE_BLE_EXT_F_WR_SEC,
      0, nullptr, nullptr },
    { &k_uuid_hid_ctrl.u,   gatt_hid_access, (void *)4,  nullptr,
      BLE_GATT_CHR_F_WRITE_NO_RSP | OE_BLE_EXT_F_RD_SEC | OE_BLE_EXT_F_WR_SEC,
      0, nullptr, nullptr },
    { &k_uuid_hid_report.u, gatt_hid_access, (void *)11, (struct ble_gatt_dsc_def *)s_hid_kbd_dsc,
      BLE_GATT_CHR_F_READ | OE_BLE_EXT_F_RD_SEC | BLE_GATT_CHR_F_NOTIFY | OE_BLE_EXT_F_NTF_SEC,
      0, &s_hid_kbd_hdl, nullptr },
    { &k_uuid_hid_report.u, gatt_hid_access, (void *)12, (struct ble_gatt_dsc_def *)s_hid_media_dsc,
      BLE_GATT_CHR_F_READ | OE_BLE_EXT_F_RD_SEC | BLE_GATT_CHR_F_NOTIFY | OE_BLE_EXT_F_NTF_SEC,
      0, &s_hid_media_hdl, nullptr },
    { &k_uuid_hid_report.u, gatt_hid_access, (void *)13, (struct ble_gatt_dsc_def *)s_hid_mouse_dsc,
      BLE_GATT_CHR_F_READ | OE_BLE_EXT_F_RD_SEC | BLE_GATT_CHR_F_NOTIFY | OE_BLE_EXT_F_NTF_SEC,
      0, &s_hid_mouse_hdl, nullptr },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr },
};
#endif // CONFIG_OE_BLE_HID

// ============================================================================
// 2. Device Information Service (0x180A)
// ============================================================================
#ifdef CONFIG_OE_BLE_DIS
static const ble_uuid16_t k_uuid_dis_svc   = BLE_UUID16_INIT(0x180Au);
static const ble_uuid16_t k_uuid_dis_mfg   = BLE_UUID16_INIT(0x2A29u);
static const ble_uuid16_t k_uuid_dis_model = BLE_UUID16_INIT(0x2A24u);
static const ble_uuid16_t k_uuid_dis_fw    = BLE_UUID16_INIT(0x2A26u);
static const ble_uuid16_t k_uuid_dis_hw    = BLE_UUID16_INIT(0x2A27u);

static int gatt_dis_access(uint16_t conn_hdl, uint16_t attr_hdl,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_hdl; (void)attr_hdl;
    const char *s = (const char *)arg;
    return os_mbuf_append(ctxt->om, s, strlen(s)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_chr_def s_dis_chrs[] = {
    { &k_uuid_dis_mfg.u,   gatt_dis_access, (void *)"Optimi Embedded", nullptr, BLE_GATT_CHR_F_READ, 0, nullptr, nullptr },
    { &k_uuid_dis_model.u, gatt_dis_access, (void *)"ESP32-S3",        nullptr, BLE_GATT_CHR_F_READ, 0, nullptr, nullptr },
    { &k_uuid_dis_fw.u,    gatt_dis_access, (void *)"0.7.0",           nullptr, BLE_GATT_CHR_F_READ, 0, nullptr, nullptr },
    { &k_uuid_dis_hw.u,    gatt_dis_access, (void *)"1.75C",           nullptr, BLE_GATT_CHR_F_READ, 0, nullptr, nullptr },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr },
};
#endif // CONFIG_OE_BLE_DIS

// ============================================================================
// 3. Current Time Service (0x1805 / 0x2A2B)
// ============================================================================
#ifdef CONFIG_OE_BLE_CTS
static const ble_uuid16_t k_uuid_cts_svc = BLE_UUID16_INIT(0x1805u);
static const ble_uuid16_t k_uuid_cts_chr = BLE_UUID16_INIT(0x2A2Bu);
static uint16_t s_cts_val_hdl = 0;
static uint8_t  s_cts_raw[10] = {};

static int gatt_cts_access(uint16_t conn_hdl, uint16_t attr_hdl,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_hdl; (void)attr_hdl; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t snap[10] = {};
        if (oe_ble_priv_lock(50)) {
            memcpy(snap, s_cts_raw, sizeof(snap));
            oe_ble_priv_unlock();
        }
        return os_mbuf_append(ctxt->om, snap, sizeof(snap)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t tmp[10];
        uint16_t copied = 0;
        if (OS_MBUF_PKTLEN(ctxt->om) != 10u ||
            ble_hs_mbuf_to_flat(ctxt->om, tmp, sizeof(tmp), &copied) != 0 ||
            copied != 10u) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        oe_ble_cts_time_t t = {};
        if (!oe_ble_cts_decode(tmp, sizeof(tmp), &t)) return BLE_ATT_ERR_UNLIKELY;

        oe_ble_cts_cb_t cb  = nullptr;
        void           *ctx = nullptr;
        if (oe_ble_priv_lock(50)) {
            memcpy(s_cts_raw, tmp, sizeof(s_cts_raw));
            portENTER_CRITICAL(&s_ext_preinit_mux);
            cb  = s_ext_cbs.cts_cb;
            ctx = s_ext_cbs.user_ctx;
            portEXIT_CRITICAL(&s_ext_preinit_mux);
            oe_ble_priv_unlock();
        }
        if (cb) cb(&t, ctx);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_chr_def s_cts_chrs[] = {
    { &k_uuid_cts_chr.u, gatt_cts_access, nullptr, nullptr,
#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
      BLE_GATT_CHR_F_READ | OE_BLE_EXT_F_RD_SEC | BLE_GATT_CHR_F_WRITE | OE_BLE_EXT_F_WR_SEC | BLE_GATT_CHR_F_NOTIFY | OE_BLE_EXT_F_NTF_SEC,
#else
      BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | OE_BLE_EXT_F_WR_SEC | BLE_GATT_CHR_F_NOTIFY,
#endif
      0, &s_cts_val_hdl, nullptr },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr },
};
#endif // CONFIG_OE_BLE_CTS

// ============================================================================
// 4. Immediate Alert / Find Me Service (0x1802 / 0x2A06)
// ============================================================================
#ifdef CONFIG_OE_BLE_FIND_ME
static const ble_uuid16_t k_uuid_ias_svc = BLE_UUID16_INIT(0x1802u);
static const ble_uuid16_t k_uuid_ias_lvl = BLE_UUID16_INIT(0x2A06u);

static int gatt_ias_access(uint16_t conn_hdl, uint16_t attr_hdl,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_hdl; (void)attr_hdl; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && OS_MBUF_PKTLEN(ctxt->om) >= 1u) {
        uint8_t lvl = 0;
        os_mbuf_copydata(ctxt->om, 0, 1, &lvl);
        if (lvl > 2u) lvl = 2u;
        oe_ble_ext_cbs_t cbs = snapshot_ext_cbs(50);
        if (cbs.alert_cb) cbs.alert_cb(lvl, cbs.user_ctx);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_chr_def s_ias_chrs[] = {
    { &k_uuid_ias_lvl.u, gatt_ias_access, nullptr, nullptr, BLE_GATT_CHR_F_WRITE_NO_RSP, 0, nullptr, nullptr },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr },
};
#endif // CONFIG_OE_BLE_FIND_ME

// ============================================================================
// 5. Encrypted BLE Wi-Fi Provisioning (6e400010-...)
// ============================================================================
#ifdef CONFIG_OE_BLE_WIFI_PROV
static const ble_uuid128_t k_uuid_wprov_svc = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x10, 0x00, 0x40, 0x6e);
static const ble_uuid128_t k_uuid_wprov_chr = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x11, 0x00, 0x40, 0x6e);

static int gatt_wprov_access(uint16_t conn_hdl, uint16_t attr_hdl,
                             struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_hdl; (void)attr_hdl; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint8_t buf[100];
    uint16_t copied = 0;
    uint16_t plen = OS_MBUF_PKTLEN(ctxt->om);
    if (plen == 0u || plen > sizeof(buf) || ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &copied) != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    char ssid[33] = {};
    char pass[65] = {};
    bool ok = oe_ble_wifi_prov_parse(buf, copied, ssid, sizeof(ssid), pass, sizeof(pass));
    memset(buf, 0, sizeof(buf));
    if (!ok) return BLE_ATT_ERR_UNLIKELY;
    oe_ble_ext_cbs_t cbs = snapshot_ext_cbs(50);
    if (cbs.wifi_prov_cb) cbs.wifi_prov_cb(ssid, pass, cbs.user_ctx);
    memset(pass, 0, sizeof(pass));
    return 0;
}

static const struct ble_gatt_chr_def s_wprov_chrs[] = {
    { &k_uuid_wprov_chr.u, gatt_wprov_access, nullptr, nullptr,
      BLE_GATT_CHR_F_WRITE | OE_BLE_EXT_F_WR_SEC, 0, nullptr, nullptr },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr },
};
#endif // CONFIG_OE_BLE_WIFI_PROV

// ============================================================================
// 6. Encrypted BLE OTA / Live UI Push (6e400020-...)
// ============================================================================
#ifdef CONFIG_OE_BLE_OTA
static const ble_uuid128_t k_uuid_ota_svc  = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x20, 0x00, 0x40, 0x6e);
static const ble_uuid128_t k_uuid_ota_ctrl = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x21, 0x00, 0x40, 0x6e);
static const ble_uuid128_t k_uuid_ota_data = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x22, 0x00, 0x40, 0x6e);

OE_BLE_EXT_BSS static uint8_t s_ota_buf[OE_BLE_MTU_MAX];
static uint32_t s_ota_offset       = 0u;
static uint32_t s_ota_expected_len = 0u;
static bool     s_ota_active       = false;

static int gatt_ota_access(uint16_t conn_hdl, uint16_t attr_hdl,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_hdl; (void)attr_hdl;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint16_t copied = 0;
    uint16_t plen = OS_MBUF_PKTLEN(ctxt->om);
    if (plen > sizeof(s_ota_buf) ||
        (plen > 0u && ble_hs_mbuf_to_flat(ctxt->om, s_ota_buf, sizeof(s_ota_buf), &copied) != 0)) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    oe_ble_ext_cbs_t cbs = snapshot_ext_cbs(50);
    uintptr_t is_data = (uintptr_t)arg;
    if (!is_data) {
        if (copied < 1u) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        uint8_t op = s_ota_buf[0];
        if (op == 0x01u) { // BEGIN
            if (s_ota_active) {
                uint32_t prev_off  = s_ota_offset;
                s_ota_active       = false;
                s_ota_offset       = 0u;
                s_ota_expected_len = 0u;
                if (cbs.ota_cb) cbs.ota_cb(OE_BLE_OTA_EV_ABORT, prev_off, nullptr, 0u, cbs.user_ctx);
            }
            s_ota_expected_len = (copied >= 5u)
                                     ? ((uint32_t)s_ota_buf[1] |
                                        ((uint32_t)s_ota_buf[2] << 8) |
                                        ((uint32_t)s_ota_buf[3] << 16) |
                                        ((uint32_t)s_ota_buf[4] << 24))
                                     : 0u;
            s_ota_offset = 0u;
            s_ota_active = true;
            if (cbs.ota_cb) cbs.ota_cb(OE_BLE_OTA_EV_BEGIN, 0u, s_ota_buf + 1, copied - 1u, cbs.user_ctx);
            return 0;
        }
        if (op == 0x02u) { // END
            if (!s_ota_active) return BLE_ATT_ERR_UNLIKELY;
            uint32_t final_off = s_ota_offset;
            uint32_t exp_len   = s_ota_expected_len;
            s_ota_active       = false;
            s_ota_offset       = 0u;
            s_ota_expected_len = 0u;
            if (exp_len > 0u && final_off != exp_len) {
                if (cbs.ota_cb) cbs.ota_cb(OE_BLE_OTA_EV_ABORT, final_off, nullptr, 0u, cbs.user_ctx);
                return BLE_ATT_ERR_UNLIKELY;
            }
            if (cbs.ota_cb) cbs.ota_cb(OE_BLE_OTA_EV_END, final_off, nullptr, 0u, cbs.user_ctx);
            return 0;
        }
        if (op == 0x03u) { // ABORT
            uint32_t abt_off   = s_ota_offset;
            bool was_active    = s_ota_active;
            s_ota_active       = false;
            s_ota_offset       = 0u;
            s_ota_expected_len = 0u;
            if (was_active && cbs.ota_cb) {
                cbs.ota_cb(OE_BLE_OTA_EV_ABORT, abt_off, nullptr, 0u, cbs.user_ctx);
            }
            return 0;
        }
        return BLE_ATT_ERR_UNLIKELY;
    }

    if (!s_ota_active) return BLE_ATT_ERR_UNLIKELY;
    if (copied == 0u) return 0;
    if (copied > (UINT32_MAX - s_ota_offset) ||
        (s_ota_expected_len > 0u && (s_ota_offset + copied) > s_ota_expected_len)) {
        uint32_t abt_off   = s_ota_offset;
        s_ota_active       = false;
        s_ota_offset       = 0u;
        s_ota_expected_len = 0u;
        if (cbs.ota_cb) cbs.ota_cb(OE_BLE_OTA_EV_ABORT, abt_off, nullptr, 0u, cbs.user_ctx);
        return BLE_ATT_ERR_INVALID_OFFSET;
    }
    uint32_t chunk_off = s_ota_offset;
    s_ota_offset += copied;
    if (cbs.ota_cb) cbs.ota_cb(OE_BLE_OTA_EV_CHUNK, chunk_off, s_ota_buf, copied, cbs.user_ctx);
    return 0;
}

static const struct ble_gatt_chr_def s_ota_chrs[] = {
    { &k_uuid_ota_ctrl.u, gatt_ota_access, (void *)0, nullptr,
      BLE_GATT_CHR_F_WRITE | OE_BLE_EXT_F_WR_SEC, 0, nullptr, nullptr },
    { &k_uuid_ota_data.u, gatt_ota_access, (void *)1, nullptr,
      BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | OE_BLE_EXT_F_WR_SEC, 0, nullptr, nullptr },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr },
};
#endif // CONFIG_OE_BLE_OTA

// Composite table of all enabled optional GATT services
static const struct ble_gatt_svc_def s_ext_gatt_svcs[] = {
#ifdef CONFIG_OE_BLE_HID
    { BLE_GATT_SVC_TYPE_PRIMARY, &k_uuid_hid_svc.u,   nullptr, s_hid_chrs },
#endif
#ifdef CONFIG_OE_BLE_DIS
    { BLE_GATT_SVC_TYPE_PRIMARY, &k_uuid_dis_svc.u,   nullptr, s_dis_chrs },
#endif
#ifdef CONFIG_OE_BLE_CTS
    { BLE_GATT_SVC_TYPE_PRIMARY, &k_uuid_cts_svc.u,   nullptr, s_cts_chrs },
#endif
#ifdef CONFIG_OE_BLE_FIND_ME
    { BLE_GATT_SVC_TYPE_PRIMARY, &k_uuid_ias_svc.u,   nullptr, s_ias_chrs },
#endif
#ifdef CONFIG_OE_BLE_WIFI_PROV
    { BLE_GATT_SVC_TYPE_PRIMARY, &k_uuid_wprov_svc.u, nullptr, s_wprov_chrs },
#endif
#ifdef CONFIG_OE_BLE_OTA
    { BLE_GATT_SVC_TYPE_PRIMARY, &k_uuid_ota_svc.u,   nullptr, s_ota_chrs },
#endif
    { 0, nullptr, nullptr, nullptr },
};

// Forward declarations for AMS / ANCS handles cleared on disconnect
#ifdef CONFIG_OE_BLE_APPLE_AMS
static uint16_t s_ams_cmd_hdl     = 0;
static uint16_t s_ams_eu_hdl      = 0;
static uint16_t s_ams_eu_end_hdl  = 0;
static uint16_t s_ams_svc_end_hdl = 0;
#endif
#ifdef CONFIG_OE_BLE_APPLE_ANCS
static uint16_t s_ancs_cp_hdl      = 0;
static uint16_t s_ancs_ns_hdl      = 0;
static uint16_t s_ancs_ns_end_hdl  = 0;
static uint16_t s_ancs_svc_end_hdl = 0;
#endif

extern "C" esp_err_t oe_ble_ext_register_svcs(void) {
    if (s_ext_gatt_svcs[0].type == 0) return ESP_OK;
    int rc = ble_gatts_count_cfg(s_ext_gatt_svcs);
    if (rc != 0) return ESP_FAIL;
    rc = ble_gatts_add_svcs(s_ext_gatt_svcs);
    return (rc == 0) ? ESP_OK : ESP_FAIL;
}

extern "C" void oe_ble_ext_on_connect(uint16_t conn_hdl) {
    (void)conn_hdl;
#ifdef CONFIG_OE_BLE_PHY_2M_DLE
    (void)ble_gap_set_prefered_le_phy(conn_hdl, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_CODED_ANY);
    (void)ble_gap_set_data_len(conn_hdl, 251u, 2120u);
#endif
}

extern "C" void oe_ble_ext_on_disconnect(void) {
#ifdef CONFIG_OE_BLE_APPLE_AMS
    s_ams_cmd_hdl     = 0;
    s_ams_eu_hdl      = 0;
    s_ams_eu_end_hdl  = 0;
    s_ams_svc_end_hdl = 0;
#endif
#ifdef CONFIG_OE_BLE_APPLE_ANCS
    s_ancs_cp_hdl      = 0;
    s_ancs_ns_hdl      = 0;
    s_ancs_ns_end_hdl  = 0;
    s_ancs_svc_end_hdl = 0;
#endif
#ifdef CONFIG_OE_BLE_OTA
    if (s_ota_active) {
        uint32_t abt_off   = s_ota_offset;
        s_ota_active       = false;
        s_ota_offset       = 0u;
        s_ota_expected_len = 0u;
        oe_ble_ext_cbs_t cbs = snapshot_ext_cbs(50);
        if (cbs.ota_cb) cbs.ota_cb(OE_BLE_OTA_EV_ABORT, abt_off, nullptr, 0u, cbs.user_ctx);
    }
#endif
}

extern "C" void oe_ble_ext_on_passkey(uint16_t conn_hdl, uint8_t action, uint32_t numcmp) {
    (void)conn_hdl; (void)action; (void)numcmp;
#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
    oe_ble_ext_cbs_t cbs = snapshot_ext_cbs(50);
    if (action == BLE_SM_IOACT_NUMCMP) {
        if (!cbs.passkey_cb) {
            ESP_LOGW(TAG, "Rejecting numeric comparison (no passkey_cb registered)");
            struct ble_sm_io pk = {};
            pk.action        = BLE_SM_IOACT_NUMCMP;
            pk.numcmp_accept = 0;
            (void)ble_sm_inject_io(conn_hdl, &pk);
            return;
        }
        ESP_LOGI(TAG, "Numeric comparison PIN: %06lu", (unsigned long)numcmp);
        cbs.passkey_cb(numcmp, true, cbs.user_ctx);
    } else if (action == BLE_SM_IOACT_DISP) {
        uint32_t pin = esp_random() % 1000000u;
        struct ble_sm_io pk = {};
        pk.action  = BLE_SM_IOACT_DISP;
        pk.passkey = pin;
        (void)ble_sm_inject_io(conn_hdl, &pk);
        if (cbs.passkey_cb) cbs.passkey_cb(pin, false, cbs.user_ctx);
    }
#endif
}

extern "C" void oe_ble_ext_on_notify_rx(uint16_t attr_hdl, const uint8_t *data, size_t len) {
#if defined(CONFIG_OE_BLE_APPLE_ANCS) || defined(CONFIG_OE_BLE_APPLE_AMS) || defined(CONFIG_OE_BLE_GATT_CLIENT)
    oe_ble_ext_cbs_t cbs = snapshot_ext_cbs(50);
#endif
#ifdef CONFIG_OE_BLE_APPLE_ANCS
    if (s_ancs_ns_hdl != 0 && attr_hdl == s_ancs_ns_hdl && cbs.ancs_cb && len >= 8u) {
        oe_ble_ancs_event_t ev = {};
        if (oe_ble_ancs_parse_event(data, len, &ev)) {
            cbs.ancs_cb(&ev, cbs.user_ctx);
        }
    }
#endif
#ifdef CONFIG_OE_BLE_APPLE_AMS
    if (s_ams_eu_hdl != 0 && attr_hdl == s_ams_eu_hdl && cbs.ams_cb && len >= 3u) {
        // AMS Entity Update notification: [entity_id, attr_id, flags, utf8_str...]
        char val_str[256];
        size_t slen = len - 3u;
        if (slen >= sizeof(val_str)) slen = sizeof(val_str) - 1u;
        if (slen > 0u) memcpy(val_str, data + 3, slen);
        val_str[slen] = '\0';
        cbs.ams_cb(data[0], data[1], val_str, cbs.user_ctx);
    }
#endif
#ifdef CONFIG_OE_BLE_GATT_CLIENT
    if (cbs.gattc_notify_cb) {
        cbs.gattc_notify_cb(attr_hdl, data, len, cbs.user_ctx);
    }
#endif
    (void)attr_hdl; (void)data; (void)len;
}

// ============================================================================
// Public Optional Feature Implementations
// ============================================================================

esp_err_t oe_ble_hid_send_media(uint8_t media_mask) {
#ifdef CONFIG_OE_BLE_HID
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE || s_hid_media_hdl == 0 || !oe_ble_priv_conn_encrypted()) {
        return ESP_ERR_INVALID_STATE;
    }
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&media_mask, 1);
    if (!om) return ESP_ERR_NO_MEM;
    return ble_gatts_notify_custom(h, s_hid_media_hdl, om) == 0 ? ESP_OK : ESP_FAIL;
#else
    (void)media_mask;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_hid_send_key(uint8_t modifier, uint8_t keycode) {
#ifdef CONFIG_OE_BLE_HID
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE || s_hid_kbd_hdl == 0 || !oe_ble_priv_conn_encrypted()) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t rep[8] = { modifier, 0, keycode, 0, 0, 0, 0, 0 };
    struct os_mbuf *om = ble_hs_mbuf_from_flat(rep, sizeof(rep));
    if (!om) return ESP_ERR_NO_MEM;
    return ble_gatts_notify_custom(h, s_hid_kbd_hdl, om) == 0 ? ESP_OK : ESP_FAIL;
#else
    (void)modifier; (void)keycode;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_hid_send_mouse(uint8_t buttons, int8_t dx, int8_t dy, int8_t wheel) {
#ifdef CONFIG_OE_BLE_HID
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE || s_hid_mouse_hdl == 0 || !oe_ble_priv_conn_encrypted()) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t rep[4] = { buttons, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel };
    struct os_mbuf *om = ble_hs_mbuf_from_flat(rep, sizeof(rep));
    if (!om) return ESP_ERR_NO_MEM;
    return ble_gatts_notify_custom(h, s_hid_mouse_hdl, om) == 0 ? ESP_OK : ESP_FAIL;
#else
    (void)buttons; (void)dx; (void)dy; (void)wheel;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_confirm_passkey(bool accept) {
#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    struct ble_sm_io pk = {};
    pk.action        = BLE_SM_IOACT_NUMCMP;
    pk.numcmp_accept = accept ? 1 : 0;
    return ble_sm_inject_io(h, &pk) == 0 ? ESP_OK : ESP_FAIL;
#else
    (void)accept;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_cts_set_time(const oe_ble_cts_time_t *time) {
#ifdef CONFIG_OE_BLE_CTS
    if (!time) return ESP_ERR_INVALID_ARG;
    uint8_t encoded[10] = {};
    oe_ble_cts_encode(time, encoded);
    oe_ble_cts_time_t check = {};
    if (!oe_ble_cts_decode(encoded, sizeof(encoded), &check)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (oe_ble_priv_lock(UINT32_MAX)) {
        memcpy(s_cts_raw, encoded, sizeof(s_cts_raw));
        oe_ble_priv_unlock();
    } else {
        memcpy(s_cts_raw, encoded, sizeof(s_cts_raw));
    }
    uint16_t h = oe_ble_priv_conn_handle();
    if (h != OE_BLE_CONN_HANDLE_NONE && s_cts_val_hdl != 0) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(encoded, sizeof(encoded));
        if (om) (void)ble_gatts_notify_custom(h, s_cts_val_hdl, om);
    }
    return ESP_OK;
#else
    (void)time;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_request_2m_dle(void) {
#ifdef CONFIG_OE_BLE_PHY_2M_DLE
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    int r1 = ble_gap_set_prefered_le_phy(h, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_CODED_ANY);
    int r2 = ble_gap_set_data_len(h, 251u, 2120u);
    return (r1 == 0 && r2 == 0) ? ESP_OK : ESP_FAIL;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_request_coded_phy(bool s8_long_range) {
#ifdef CONFIG_OE_BLE_PHY_CODED
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    uint16_t opts = s8_long_range ? BLE_GAP_LE_PHY_CODED_S8 : BLE_GAP_LE_PHY_CODED_S2;
    return ble_gap_set_prefered_le_phy(h, BLE_GAP_LE_PHY_CODED_MASK, BLE_GAP_LE_PHY_CODED_MASK, opts) == 0 ? ESP_OK : ESP_FAIL;
#else
    (void)s8_long_range;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

#if defined(CONFIG_OE_BLE_APPLE_AMS) || defined(CONFIG_OE_BLE_APPLE_ANCS)
static const ble_uuid16_t k_uuid_cccd_dsc = BLE_UUID16_INIT(BLE_GATT_DSC_CLT_CFG_UUID16);
#endif

#ifdef CONFIG_OE_BLE_APPLE_AMS
// Apple Media Service UUID:   89D3502B-0F36-433A-8EF4-C502AD55F8DC (LE)
// Remote Command UUID:        9B3C81D8-57B1-4A8A-B8DF-0E56F7CA51C2 (LE)
// Entity Update UUID:         2F7CABCE-808D-411F-9A0C-BB92BA96C102 (LE)
static const ble_uuid128_t k_uuid_ams_svc = BLE_UUID128_INIT(
    0xdc, 0xf8, 0x55, 0xad, 0x02, 0xc5, 0xf4, 0x8e, 0x3a, 0x43, 0x36, 0x0f, 0x2b, 0x50, 0xd3, 0x89);
static const ble_uuid128_t k_uuid_ams_cmd = BLE_UUID128_INIT(
    0xc2, 0x51, 0xca, 0xf7, 0x56, 0x0e, 0xdf, 0xb8, 0x8a, 0x4a, 0xb1, 0x57, 0xd8, 0x81, 0x3c, 0x9b);
static const ble_uuid128_t k_uuid_ams_eu = BLE_UUID128_INIT(
    0x02, 0xc1, 0x96, 0xba, 0x92, 0xbb, 0x0c, 0x9a, 0x1f, 0x41, 0x8d, 0x80, 0xce, 0xab, 0x7c, 0x2f);
static uint16_t s_ams_eu_cccd_hdl = 0;

static int ams_cccd_write_cb(uint16_t conn_hdl, const struct ble_gatt_error *error,
                             struct ble_gatt_attr *attr, void *arg) {
    (void)attr; (void)arg;
    if (error && error->status == 0 && s_ams_eu_hdl != 0) {
        // Subscribe to EntityIDTrack (0x02): Artist(0), Album(1), Title(2)
        static const uint8_t k_sub_track[4] = { 0x02u, 0x00u, 0x01u, 0x02u };
        (void)ble_gattc_write_flat(conn_hdl, s_ams_eu_hdl, k_sub_track, sizeof(k_sub_track), nullptr, nullptr);
    }
    return 0;
}

static int ams_dsc_disc_cb(uint16_t conn_hdl, const struct ble_gatt_error *error,
                           uint16_t chr_val_handle, const struct ble_gatt_dsc *dsc, void *arg) {
    (void)chr_val_handle; (void)arg;
    if (!error) return 0;
    if (error->status == 0 && dsc) {
        if (ble_uuid_cmp(&dsc->uuid.u, &k_uuid_cccd_dsc.u) == 0) {
            s_ams_eu_cccd_hdl = dsc->handle;
        }
    } else if (error->status == BLE_HS_EDONE) {
        uint16_t cccd = (s_ams_eu_cccd_hdl != 0) ? s_ams_eu_cccd_hdl : (uint16_t)(s_ams_eu_hdl + 1u);
        static const uint8_t k_notify_en[2] = { 0x01u, 0x00u };
        (void)ble_gattc_write_flat(conn_hdl, cccd, k_notify_en, sizeof(k_notify_en), ams_cccd_write_cb, nullptr);
    }
    return 0;
}

static int ams_chr_disc_cb(uint16_t conn_hdl, const struct ble_gatt_error *error,
                           const struct ble_gatt_chr *chr, void *arg) {
    (void)arg;
    if (!error) return 0;
    if (error->status == 0 && chr) {
        if (ble_uuid_cmp(&chr->uuid.u, &k_uuid_ams_cmd.u) == 0) {
            s_ams_cmd_hdl = chr->val_handle;
        } else if (ble_uuid_cmp(&chr->uuid.u, &k_uuid_ams_eu.u) == 0) {
            s_ams_eu_hdl = chr->val_handle;
        }
        if (s_ams_eu_hdl != 0 && chr->def_handle > s_ams_eu_hdl &&
            (uint16_t)(chr->def_handle - 1u) < s_ams_eu_end_hdl) {
            s_ams_eu_end_hdl = (uint16_t)(chr->def_handle - 1u);
        }
    } else if (error->status == BLE_HS_EDONE && s_ams_eu_hdl != 0) {
        s_ams_eu_cccd_hdl = 0;
        if (s_ams_eu_end_hdl > s_ams_eu_hdl) {
            if (ble_gattc_disc_all_dscs(conn_hdl, s_ams_eu_hdl, s_ams_eu_end_hdl, ams_dsc_disc_cb, nullptr) != 0) {
                static const uint8_t k_notify_en[2] = { 0x01u, 0x00u };
                (void)ble_gattc_write_flat(conn_hdl, (uint16_t)(s_ams_eu_hdl + 1u),
                                           k_notify_en, sizeof(k_notify_en), ams_cccd_write_cb, nullptr);
            }
        }
    }
    return 0;
}

static int ams_svc_disc_cb(uint16_t conn_hdl, const struct ble_gatt_error *error,
                           const struct ble_gatt_svc *svc, void *arg) {
    (void)arg;
    if (error && error->status == 0 && svc) {
        s_ams_svc_end_hdl = svc->end_handle;
        s_ams_eu_end_hdl  = svc->end_handle;
        (void)ble_gattc_disc_all_chrs(conn_hdl, svc->start_handle, svc->end_handle, ams_chr_disc_cb, nullptr);
    }
    return 0;
}
#endif

esp_err_t oe_ble_ams_discover(void) {
#ifdef CONFIG_OE_BLE_APPLE_AMS
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    s_ams_cmd_hdl     = 0;
    s_ams_eu_hdl      = 0;
    s_ams_eu_end_hdl  = 0;
    s_ams_svc_end_hdl = 0;
    return ble_gattc_disc_svc_by_uuid(h, &k_uuid_ams_svc.u, ams_svc_disc_cb, nullptr) == 0 ? ESP_OK : ESP_FAIL;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_ams_send_command(oe_ble_ams_cmd_t cmd) {
#ifdef CONFIG_OE_BLE_APPLE_AMS
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE || s_ams_cmd_hdl == 0) return ESP_ERR_INVALID_STATE;
    uint8_t b = (uint8_t)cmd;
    return ble_gattc_write_flat(h, s_ams_cmd_hdl, &b, 1, nullptr, nullptr) == 0 ? ESP_OK : ESP_FAIL;
#else
    (void)cmd;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

#ifdef CONFIG_OE_BLE_APPLE_ANCS
// Apple Notification Center Service UUID: 7905F431-B5CE-4E99-A40F-4B1E122D00D0 (LE)
// Notification Source UUID:               9FBF120D-6301-42D9-8C58-25E699A21DBD (LE)
// Control Point UUID:                     69D1D8F3-45E1-49A8-9821-9BBDFDAAD9D9 (LE)
static const ble_uuid128_t k_uuid_ancs_svc = BLE_UUID128_INIT(
    0xd0, 0x00, 0x2d, 0x12, 0x1e, 0x4b, 0x0f, 0xa4, 0x99, 0x4e, 0xce, 0xb5, 0x31, 0xf4, 0x05, 0x79);
static const ble_uuid128_t k_uuid_ancs_ns = BLE_UUID128_INIT(
    0xbd, 0x1d, 0xa2, 0x99, 0xe6, 0x25, 0x58, 0x8c, 0xd9, 0x42, 0x01, 0x63, 0x0d, 0x12, 0xbf, 0x9f);
static const ble_uuid128_t k_uuid_ancs_cp = BLE_UUID128_INIT(
    0xd9, 0xd9, 0xaa, 0xfd, 0xbd, 0x9b, 0x21, 0x98, 0xa8, 0x49, 0xe1, 0x45, 0xf3, 0xd8, 0xd1, 0x69);
static uint16_t s_ancs_ns_cccd_hdl = 0;

static int ancs_dsc_disc_cb(uint16_t conn_hdl, const struct ble_gatt_error *error,
                            uint16_t chr_val_handle, const struct ble_gatt_dsc *dsc, void *arg) {
    (void)chr_val_handle; (void)arg;
    if (!error) return 0;
    if (error->status == 0 && dsc) {
        if (ble_uuid_cmp(&dsc->uuid.u, &k_uuid_cccd_dsc.u) == 0) {
            s_ancs_ns_cccd_hdl = dsc->handle;
        }
    } else if (error->status == BLE_HS_EDONE) {
        uint16_t cccd = (s_ancs_ns_cccd_hdl != 0) ? s_ancs_ns_cccd_hdl : (uint16_t)(s_ancs_ns_hdl + 1u);
        static const uint8_t k_notify_en[2] = { 0x01u, 0x00u };
        (void)ble_gattc_write_flat(conn_hdl, cccd, k_notify_en, sizeof(k_notify_en), nullptr, nullptr);
    }
    return 0;
}

static int ancs_chr_disc_cb(uint16_t conn_hdl, const struct ble_gatt_error *error,
                             const struct ble_gatt_chr *chr, void *arg) {
    (void)arg;
    if (!error) return 0;
    if (error->status == 0 && chr) {
        if (ble_uuid_cmp(&chr->uuid.u, &k_uuid_ancs_cp.u) == 0) {
            s_ancs_cp_hdl = chr->val_handle;
        } else if (ble_uuid_cmp(&chr->uuid.u, &k_uuid_ancs_ns.u) == 0) {
            s_ancs_ns_hdl = chr->val_handle;
        }
        if (s_ancs_ns_hdl != 0 && chr->def_handle > s_ancs_ns_hdl &&
            (uint16_t)(chr->def_handle - 1u) < s_ancs_ns_end_hdl) {
            s_ancs_ns_end_hdl = (uint16_t)(chr->def_handle - 1u);
        }
    } else if (error->status == BLE_HS_EDONE && s_ancs_ns_hdl != 0) {
        s_ancs_ns_cccd_hdl = 0;
        if (s_ancs_ns_end_hdl > s_ancs_ns_hdl) {
            if (ble_gattc_disc_all_dscs(conn_hdl, s_ancs_ns_hdl, s_ancs_ns_end_hdl, ancs_dsc_disc_cb, nullptr) != 0) {
                static const uint8_t k_notify_en[2] = { 0x01u, 0x00u };
                (void)ble_gattc_write_flat(conn_hdl, (uint16_t)(s_ancs_ns_hdl + 1u),
                                           k_notify_en, sizeof(k_notify_en), nullptr, nullptr);
            }
        }
    }
    return 0;
}

static int ancs_svc_disc_cb(uint16_t conn_hdl, const struct ble_gatt_error *error,
                             const struct ble_gatt_svc *svc, void *arg) {
    (void)arg;
    if (error && error->status == 0 && svc) {
        s_ancs_svc_end_hdl = svc->end_handle;
        s_ancs_ns_end_hdl  = svc->end_handle;
        (void)ble_gattc_disc_all_chrs(conn_hdl, svc->start_handle, svc->end_handle, ancs_chr_disc_cb, nullptr);
    }
    return 0;
}
#endif

esp_err_t oe_ble_ancs_discover(void) {
#ifdef CONFIG_OE_BLE_APPLE_ANCS
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    s_ancs_cp_hdl      = 0;
    s_ancs_ns_hdl      = 0;
    s_ancs_ns_end_hdl  = 0;
    s_ancs_svc_end_hdl = 0;
    return ble_gattc_disc_svc_by_uuid(h, &k_uuid_ancs_svc.u, ancs_svc_disc_cb, nullptr) == 0 ? ESP_OK : ESP_FAIL;
#else
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_ancs_perform_action(uint32_t uid, bool positive) {
#ifdef CONFIG_OE_BLE_APPLE_ANCS
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE || s_ancs_cp_hdl == 0) return ESP_ERR_INVALID_STATE;
    uint8_t cmd[6] = {
        0x02u, // CommandIDPerformNotificationAction
        (uint8_t)(uid & 0xFFu), (uint8_t)((uid >> 8) & 0xFFu),
        (uint8_t)((uid >> 16) & 0xFFu), (uint8_t)((uid >> 24) & 0xFFu),
        (uint8_t)(positive ? 0x00u : 0x01u),
    };
    return ble_gattc_write_flat(h, s_ancs_cp_hdl, cmd, sizeof(cmd), nullptr, nullptr) == 0 ? ESP_OK : ESP_FAIL;
#else
    (void)uid; (void)positive;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_connect(const uint8_t addr[6], uint8_t addr_type) {
#ifdef CONFIG_OE_BLE_GATT_CLIENT
    return oe_ble_priv_connect(addr, addr_type);
#else
    (void)addr; (void)addr_type;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_gattc_write(uint16_t attr_handle, const uint8_t *data, size_t len, bool with_rsp) {
#ifdef CONFIG_OE_BLE_GATT_CLIENT
    if (!data || len == 0u || len > OE_BLE_MTU_MAX || attr_handle == 0u) {
        return ESP_ERR_INVALID_ARG;
    }
    uint16_t h = oe_ble_priv_conn_handle();
    if (h == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    int rc = with_rsp ? ble_gattc_write_flat(h, attr_handle, data, (uint16_t)len, nullptr, nullptr)
                      : ble_gattc_write_no_rsp_flat(h, attr_handle, data, (uint16_t)len);
    return (rc == 0) ? ESP_OK : ESP_FAIL;
#else
    (void)attr_handle; (void)data; (void)len; (void)with_rsp;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_beacon_start_ibeacon(const uint8_t uuid16_be[16], uint16_t major, uint16_t minor, int8_t tx_pwr_1m) {
#ifdef CONFIG_OE_BLE_BEACON
    if (!uuid16_be) return ESP_ERR_INVALID_ARG;
    if (!oe_ble_priv_is_initialized()) return ESP_ERR_INVALID_STATE;
    uint8_t mfg[25];
    oe_ble_ibeacon_encode(uuid16_be, major, minor, tx_pwr_1m, mfg);
    struct ble_hs_adv_fields fields = {};
    fields.flags        = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.mfg_data     = mfg;
    fields.mfg_data_len = sizeof(mfg);
    return oe_ble_priv_start_beacon(&fields, 160u); // 100 ms
#else
    (void)uuid16_be; (void)major; (void)minor; (void)tx_pwr_1m;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

esp_err_t oe_ble_beacon_start_bthome(uint8_t batt_pct, int16_t temp_c_x100, uint8_t btn_event) {
#ifdef CONFIG_OE_BLE_BEACON
    if (!oe_ble_priv_is_initialized()) return ESP_ERR_INVALID_STATE;
    uint8_t svc_data[16];
    size_t n = oe_ble_bthome_v2_encode(batt_pct, temp_c_x100, btn_event, svc_data, sizeof(svc_data));
    if (n == 0u) return ESP_FAIL;
    struct ble_hs_adv_fields fields = {};
    fields.flags               = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.svc_data_uuid16     = svc_data;
    fields.svc_data_uuid16_len = (uint8_t)n;
    return oe_ble_priv_start_beacon(&fields, 320u); // 200 ms
#else
    (void)batt_pct; (void)temp_c_x100; (void)btn_event;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

#else // !CONFIG_BT_ENABLED || !CONFIG_BT_NIMBLE_ENABLED

esp_err_t oe_ble_hid_send_media(uint8_t m) { (void)m; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_hid_send_key(uint8_t mod, uint8_t k) { (void)mod; (void)k; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_hid_send_mouse(uint8_t b, int8_t dx, int8_t dy, int8_t w) { (void)b; (void)dx; (void)dy; (void)w; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_confirm_passkey(bool a) { (void)a; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_cts_set_time(const oe_ble_cts_time_t *t) { (void)t; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_request_2m_dle(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_request_coded_phy(bool s) { (void)s; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_ams_discover(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_ams_send_command(oe_ble_ams_cmd_t c) { (void)c; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_ancs_discover(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_ancs_perform_action(uint32_t u, bool p) { (void)u; (void)p; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_connect(const uint8_t a[6], uint8_t t) { (void)a; (void)t; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_gattc_write(uint16_t h, const uint8_t *d, size_t l, bool r) { (void)h; (void)d; (void)l; (void)r; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_beacon_start_ibeacon(const uint8_t u[16], uint16_t mj, uint16_t mn, int8_t tx) { (void)u; (void)mj; (void)mn; (void)tx; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t oe_ble_beacon_start_bthome(uint8_t b, int16_t t, uint8_t e) { (void)b; (void)t; (void)e; return ESP_ERR_NOT_SUPPORTED; }

#endif
