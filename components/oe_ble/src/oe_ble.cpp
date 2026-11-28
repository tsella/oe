// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_ble.h"
#include "sdkconfig.h"

#if defined(CONFIG_BT_ENABLED) && defined(CONFIG_BT_NIMBLE_ENABLED)

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include "esp_attr.h"
#include "esp_bt.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "nimble/nimble_port.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

extern "C" void ble_store_config_init(void);
extern "C" esp_err_t oe_ble_ext_register_svcs(void);
extern "C" void      oe_ble_ext_on_connect(uint16_t conn_hdl);
extern "C" void      oe_ble_ext_on_disconnect(void);
extern "C" void      oe_ble_ext_on_passkey(uint16_t conn_hdl, uint8_t action, uint32_t numcmp);
extern "C" void      oe_ble_ext_on_notify_rx(uint16_t attr_hdl, const uint8_t *data, size_t len);

static const char *TAG = "oe_ble";

#ifndef CONFIG_OE_BLE_DEVICE_NAME
#define CONFIG_OE_BLE_DEVICE_NAME "BT_OE_"
#endif

#ifndef CONFIG_OE_BLE_HOST_TASK_STACK_SIZE
#define CONFIG_OE_BLE_HOST_TASK_STACK_SIZE 6144
#endif

#ifndef CONFIG_OE_BLE_HOST_TASK_PRIO
#define CONFIG_OE_BLE_HOST_TASK_PRIO 5
#endif

#ifdef CONFIG_OE_BLE_AUTO_READVERTISE
static constexpr bool k_default_auto_readv = true;
#else
static constexpr bool k_default_auto_readv = false;
#endif

#ifdef CONFIG_SPIRAM
#define OE_BLE_EXT_BSS EXT_RAM_BSS_ATTR
#else
#define OE_BLE_EXT_BSS
#endif

#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
#define OE_BLE_F_RD_SEC  (BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN)
#define OE_BLE_F_WR_SEC  (BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)
#define OE_BLE_F_NTF_SEC (BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC | BLE_GATT_CHR_F_NOTIFY_INDICATE_AUTHEN)
#else
#define OE_BLE_F_RD_SEC  (BLE_GATT_CHR_F_READ_ENC)
#define OE_BLE_F_WR_SEC  (BLE_GATT_CHR_F_WRITE_ENC)
#define OE_BLE_F_NTF_SEC (BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC)
#endif

// Standard C++20-safe UUID constants (no C99 compound literals)
static const ble_uuid16_t  k_uuid_bas_svc      = BLE_UUID16_INIT(OE_BLE_UUID16_BATTERY_SVC);
static const ble_uuid16_t  k_uuid_bas_lvl      = BLE_UUID16_INIT(OE_BLE_UUID16_BATTERY_LVL);
static const ble_uuid128_t k_uuid_optimi_svc   = BLE_UUID128_INIT(OE_BLE_UUID128_OPTIMI_SVC_BYTES);
static const ble_uuid128_t k_uuid_optimi_rx    = BLE_UUID128_INIT(OE_BLE_UUID128_OPTIMI_RX_BYTES);
static const ble_uuid128_t k_uuid_optimi_tx    = BLE_UUID128_INIT(OE_BLE_UUID128_OPTIMI_TX_BYTES);
static const ble_uuid128_t k_uuid_optimi_audio = BLE_UUID128_INIT(OE_BLE_UUID128_OPTIMI_AUDIO_BYTES);

namespace {

struct BleDriverState {
    SemaphoreHandle_t lock               = nullptr;
    SemaphoreHandle_t sync_sem           = nullptr;
    SemaphoreHandle_t host_done_sem      = nullptr;
    TaskHandle_t      host_task          = nullptr;
    bool              initialized        = false;
    bool              synced             = false;
    bool              conn_encrypted     = false;
    bool              beacon_active      = false;
    bool              central_connecting = false;
    uint8_t           own_addr_type      = BLE_OWN_ADDR_PUBLIC;
    uint8_t           battery_pct        = 100u;
    bool              bas_subscribed     = false;
    bool              audio_subscribed   = false;
    uint16_t          appearance         = OE_BLE_APPEARANCE_HEADSET;
    uint16_t          bas_val_handle     = 0u;
    uint16_t          tx_val_handle      = 0u;
    uint16_t          rx_val_handle      = 0u;
    uint16_t          audio_val_handle   = 0u;
    char              device_name[32]    = {};
    int8_t            tx_power_dbm       = 0;
    oe_ble_rx_cb_t    rx_cb              = nullptr;
    oe_ble_conn_cb_t  conn_cb            = nullptr;
    oe_ble_scan_cb_t  scan_cb            = nullptr;
    void             *user_ctx           = nullptr;
    uint16_t          last_tx_len        = 0u;
    oe_ble_fsm_t      fsm                = {};
};

BleDriverState s_ble;

// Static PSRAM BSS buffers (frees 3 x OE_BLE_MTU_MAX from internal DRAM / task stack).
OE_BLE_EXT_BSS static uint8_t s_ble_last_tx_buf[OE_BLE_MTU_MAX];
OE_BLE_EXT_BSS static uint8_t s_ble_tx_scratch[OE_BLE_MTU_MAX];
OE_BLE_EXT_BSS static uint8_t s_ble_rx_scratch[OE_BLE_MTU_MAX];

static esp_power_level_t dbm_to_esp_pwr_lvl(int8_t dbm) {
    if (dbm <= -23) return ESP_PWR_LVL_N24;
    if (dbm <= -20) return ESP_PWR_LVL_N21;
    if (dbm <= -17) return ESP_PWR_LVL_N18;
    if (dbm <= -14) return ESP_PWR_LVL_N15;
    if (dbm <= -11) return ESP_PWR_LVL_N12;
    if (dbm <= -8)  return ESP_PWR_LVL_N9;
    if (dbm <= -5)  return ESP_PWR_LVL_N6;
    if (dbm <= -2)  return ESP_PWR_LVL_N3;
    if (dbm <= 1)   return ESP_PWR_LVL_N0;
    if (dbm <= 4)   return ESP_PWR_LVL_P3;
    if (dbm <= 7)   return ESP_PWR_LVL_P6;
    if (dbm <= 10)  return ESP_PWR_LVL_P9;
    if (dbm <= 13)  return ESP_PWR_LVL_P12;
    if (dbm <= 16)  return ESP_PWR_LVL_P15;
    if (dbm <= 19)  return ESP_PWR_LVL_P18;
    return ESP_PWR_LVL_P20;
}

static void apply_tx_power(int8_t dbm) {
    const esp_power_level_t lvl = dbm_to_esp_pwr_lvl(dbm);
    (void)esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, lvl);
    (void)esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, lvl);
    (void)esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_SCAN, lvl);
}

static int oe_ble_gap_event(struct ble_gap_event *event, void *arg);

static esp_err_t hw_start_adv(const oe_ble_link_params_t &lp, const char *name, uint8_t own_addr_type) {
    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.tx_pwr_lvl_is_present = 1;
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;
    static const ble_uuid16_t k_adv_uuids16[] = {
        BLE_UUID16_INIT(OE_BLE_UUID16_BATTERY_SVC),
#ifdef CONFIG_OE_BLE_HID
        BLE_UUID16_INIT(0x1812u),
#endif
    };
    const size_t n_uuids16 = sizeof(k_adv_uuids16) / sizeof(k_adv_uuids16[0]);
    // 31-byte ADV PDU budget: flags(3) + tx_pwr(3) + uuid16(2 + 2*N) + [appearance(4)] + name_hdr(2)
    size_t overhead = 3u + 3u + (2u + 2u * n_uuids16) + 2u;
    if (s_ble.appearance != OE_BLE_APPEARANCE_UNKNOWN) {
        fields.appearance = s_ble.appearance;
        fields.appearance_is_present = 1;
        overhead += 4u;
    }
    const size_t max_name = (overhead < 31u) ? (31u - overhead) : 0u;
    const size_t raw_name_len = strlen(name);
    const bool   name_trunc   = (raw_name_len > max_name);
    fields.name = reinterpret_cast<const uint8_t *>(name);
    fields.name_len = static_cast<uint8_t>(name_trunc ? max_name : raw_name_len);
    fields.name_is_complete = name_trunc ? 0 : 1;
    fields.uuids16 = const_cast<ble_uuid16_t *>(k_adv_uuids16);
    fields.num_uuids16 = static_cast<uint8_t>(n_uuids16);
    fields.uuids16_is_complete = 0;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields failed: %d", rc);
        return ESP_FAIL;
    }

    // Put the 128-bit custom Optimi service UUID in scan response to stay within 31-byte ADV PDU
    struct ble_hs_adv_fields rsp_fields;
    memset(&rsp_fields, 0, sizeof(rsp_fields));
    rsp_fields.uuids128 = const_cast<ble_uuid128_t *>(&k_uuid_optimi_svc);
    rsp_fields.num_uuids128 = 1;
    rsp_fields.uuids128_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_adv_rsp_set_fields failed: %d", rc);
    }

    struct ble_gap_adv_params adv_params;
    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    adv_params.itvl_min  = lp.adv_itvl_units;
    adv_params.itvl_max  = lp.adv_itvl_units;

    rc = ble_gap_adv_start(own_addr_type, nullptr, BLE_HS_FOREVER,
                           &adv_params, oe_ble_gap_event, nullptr);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "ble_gap_adv_start failed: %d", rc);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t hw_apply_conn_params(uint16_t conn_handle, const oe_ble_link_params_t &lp) {
    if (conn_handle == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    struct ble_gap_upd_params upd;
    memset(&upd, 0, sizeof(upd));
    upd.itvl_min            = lp.conn_itvl_min_units;
    upd.itvl_max            = lp.conn_itvl_max_units;
    upd.latency             = lp.conn_latency;
    upd.supervision_timeout = lp.supervision_timeout_units;
    upd.min_ce_len          = 0;
    upd.max_ce_len          = 0;

    int rc = ble_gap_update_params(conn_handle, &upd);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_update_params(hdl=%u) rc=%d", conn_handle, rc);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static bool query_conn_encrypted(uint16_t conn_handle) {
    struct ble_gap_conn_desc desc;
    if (ble_gap_conn_find(conn_handle, &desc) != 0) return false;
#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
    return (desc.sec_state.encrypted != 0) && (desc.sec_state.authenticated != 0);
#else
    return (desc.sec_state.encrypted != 0);
#endif
}

static int gatt_bas_access(uint16_t conn_handle, uint16_t attr_handle,
                           struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t pct = 100u;
        if (s_ble.lock && xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(50)) == pdTRUE) {
            pct = s_ble.battery_pct;
            xSemaphoreGive(s_ble.lock);
        }
        int rc = os_mbuf_append(ctxt->om, &pct, sizeof(pct));
        return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int gatt_optimi_tx_access(uint16_t conn_handle, uint16_t attr_handle,
                                 struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint16_t len = 0u;
        if (s_ble.lock && xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(50)) == pdTRUE) {
            len = s_ble.last_tx_len;
            if (len > OE_BLE_MTU_MAX) len = OE_BLE_MTU_MAX;
            if (len > 0u) memcpy(s_ble_tx_scratch, s_ble_last_tx_buf, len);
            xSemaphoreGive(s_ble.lock);
        }
        if (len > 0u) {
            int rc = os_mbuf_append(ctxt->om, s_ble_tx_scratch, len);
            return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int gatt_optimi_rx_access(uint16_t conn_handle, uint16_t attr_handle,
                                 struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t om_len = OS_MBUF_PKTLEN(ctxt->om);
        if (om_len > OE_BLE_MTU_MAX) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        uint16_t copied = 0u;
        if (om_len > 0u) {
            int rc = ble_hs_mbuf_to_flat(ctxt->om, s_ble_rx_scratch, sizeof(s_ble_rx_scratch), &copied);
            if (rc != 0) {
                return BLE_ATT_ERR_UNLIKELY;
            }
        }

        oe_ble_rx_cb_t cb  = nullptr;
        void          *ctx = nullptr;
        if (s_ble.lock && xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(50)) == pdTRUE) {
            oe_ble_fsm_record_rx(&s_ble.fsm, copied);
            cb  = s_ble.rx_cb;
            ctx = s_ble.user_ctx;
            xSemaphoreGive(s_ble.lock);
        }
        if (cb) {
            cb(s_ble_rx_scratch, copied, ctx);
        }
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int gatt_optimi_audio_access(uint16_t conn_handle, uint16_t attr_handle,
                                    struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        // 4-byte PCM stream format descriptor: 8000 Hz (LE u16), 16-bit signed, 1 ch
        static const uint8_t k_fmt[4] = { 0x40u, 0x1Fu, 16u, 1u };
        int rc = os_mbuf_append(ctxt->om, k_fmt, sizeof(k_fmt));
        return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_chr_def s_bas_chrs[] = {
    {
        &k_uuid_bas_lvl.u,
        gatt_bas_access,
        nullptr,
        nullptr,
        BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
        0,
        &s_ble.bas_val_handle,
        nullptr,
    },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr }
};

static const struct ble_gatt_chr_def s_optimi_chrs[] = {
    {
        &k_uuid_optimi_tx.u,
        gatt_optimi_tx_access,
        nullptr,
        nullptr,
        BLE_GATT_CHR_F_READ | OE_BLE_F_RD_SEC | BLE_GATT_CHR_F_NOTIFY | OE_BLE_F_NTF_SEC,
        0,
        &s_ble.tx_val_handle,
        nullptr,
    },
    {
        &k_uuid_optimi_rx.u,
        gatt_optimi_rx_access,
        nullptr,
        nullptr,
        BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | OE_BLE_F_WR_SEC,
        0,
        &s_ble.rx_val_handle,
        nullptr,
    },
    {
        &k_uuid_optimi_audio.u,
        gatt_optimi_audio_access,
        nullptr,
        nullptr,
        BLE_GATT_CHR_F_READ | OE_BLE_F_RD_SEC | BLE_GATT_CHR_F_NOTIFY | OE_BLE_F_NTF_SEC,
        0,
        &s_ble.audio_val_handle,
        nullptr,
    },
    { nullptr, nullptr, nullptr, nullptr, 0, 0, nullptr, nullptr }
};

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        BLE_GATT_SVC_TYPE_PRIMARY,
        &k_uuid_bas_svc.u,
        nullptr,
        s_bas_chrs,
    },
    {
        BLE_GATT_SVC_TYPE_PRIMARY,
        &k_uuid_optimi_svc.u,
        nullptr,
        s_optimi_chrs,
    },
    { 0, nullptr, nullptr, nullptr }
};

static int oe_ble_gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    if (!event) return 0;

    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT: {
            if (event->connect.status == 0) {
                const bool initial_enc = query_conn_encrypted(event->connect.conn_handle);
                oe_ble_ev_params_t p = {
                    event->connect.conn_handle,
                    OE_BLE_MTU_MIN,
                    OE_BLE_PWR_BALANCED
                };
                oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
                oe_ble_link_params_t lp  = {};
                oe_ble_conn_cb_t     cb  = nullptr;
                void                *ctx = nullptr;
                uint16_t             mtu = OE_BLE_MTU_MIN;

                if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                    s_ble.central_connecting = false;
                    s_ble.beacon_active      = false;
                    s_ble.conn_encrypted     = initial_enc;
                    s_ble.bas_subscribed     = false;
                    s_ble.audio_subscribed   = false;
                    res = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_CONNECTED, &p);
                    lp  = s_ble.fsm.link_params;
                    mtu = s_ble.fsm.mtu;
                    cb  = s_ble.conn_cb;
                    ctx = s_ble.user_ctx;
                    xSemaphoreGive(s_ble.lock);
                }
                if (res.transitioned) {
                    if (res.actions & OE_BLE_ACT_STOP_SCAN) {
                        (void)ble_gap_disc_cancel();
                    }
                    if (res.actions & OE_BLE_ACT_APPLY_CONN_PARAMS) {
                        (void)hw_apply_conn_params(event->connect.conn_handle, lp);
                    }
                    if (cb) {
                        cb(true, event->connect.conn_handle, mtu, ctx);
                    }
                    oe_ble_ext_on_connect(event->connect.conn_handle);
                } else {
                    ESP_LOGW(TAG, "Rejecting unexpected BLE connection hdl=%u",
                             static_cast<unsigned>(event->connect.conn_handle));
                    (void)ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
                }
            } else {
                // Connect attempt failed; resume advertising if FSM is still in connectable ADVERTISING
                oe_ble_link_params_t lp = {};
                char name[32]           = {};
                uint8_t addr_type       = BLE_OWN_ADDR_PUBLIC;
                bool should_adv         = false;
                if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                    s_ble.central_connecting = false;
                    should_adv = (s_ble.fsm.state == OE_BLE_ST_ADVERTISING && !s_ble.beacon_active);
                    lp         = s_ble.fsm.link_params;
                    addr_type  = s_ble.own_addr_type;
                    memcpy(name, s_ble.device_name, sizeof(name));
                    xSemaphoreGive(s_ble.lock);
                }
                if (should_adv) {
                    (void)hw_start_adv(lp, name, addr_type);
                }
            }
            return 0;
        }

        case BLE_GAP_EVENT_DISCONNECT: {
            oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
            oe_ble_link_params_t lp  = {};
            char name[32]            = {};
            uint8_t addr_type        = BLE_OWN_ADDR_PUBLIC;
            oe_ble_conn_cb_t cb      = nullptr;
            void *ctx                = nullptr;

            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                if (event->disconnect.conn.conn_handle != s_ble.fsm.conn_handle) {
                    xSemaphoreGive(s_ble.lock);
                    return 0;
                }
                s_ble.bas_subscribed   = false;
                s_ble.audio_subscribed = false;
                s_ble.conn_encrypted   = false;
                memset(s_ble_last_tx_buf, 0, sizeof(s_ble_last_tx_buf));
                s_ble.last_tx_len = 0u;
                res       = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_DISCONNECTED, nullptr);
                lp        = s_ble.fsm.link_params;
                addr_type = s_ble.own_addr_type;
                cb        = s_ble.conn_cb;
                ctx       = s_ble.user_ctx;
                memcpy(name, s_ble.device_name, sizeof(name));
                xSemaphoreGive(s_ble.lock);
            }
            oe_ble_ext_on_disconnect();
            if (cb) {
                cb(false, event->disconnect.conn.conn_handle, OE_BLE_MTU_MIN, ctx);
            }
            if (res.actions & OE_BLE_ACT_START_ADV) {
                (void)hw_start_adv(lp, name, addr_type);
            }
            return 0;
        }

        case BLE_GAP_EVENT_MTU: {
            oe_ble_ev_params_t p = {
                event->mtu.conn_handle,
                event->mtu.value,
                OE_BLE_PWR_BALANCED
            };
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                if (event->mtu.conn_handle != s_ble.fsm.conn_handle) {
                    xSemaphoreGive(s_ble.lock);
                    return 0;
                }
                (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_MTU_UPDATED, &p);
                xSemaphoreGive(s_ble.lock);
            }
            ESP_LOGI(TAG, "MTU updated: %u", static_cast<unsigned>(event->mtu.value));
            return 0;
        }

        case BLE_GAP_EVENT_CONN_UPDATE: {
            ESP_LOGD(TAG, "Conn params updated: status=%d hdl=%u",
                     event->conn_update.status, event->conn_update.conn_handle);
            return 0;
        }

        case BLE_GAP_EVENT_SUBSCRIBE: {
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                if (event->subscribe.conn_handle != s_ble.fsm.conn_handle) {
                    xSemaphoreGive(s_ble.lock);
                    return 0;
                }
                if (event->subscribe.attr_handle == s_ble.tx_val_handle) {
                    oe_ble_fsm_set_notify_subscribed(&s_ble.fsm, event->subscribe.cur_notify != 0);
                } else if (event->subscribe.attr_handle == s_ble.bas_val_handle) {
                    s_ble.bas_subscribed = (event->subscribe.cur_notify != 0);
                } else if (event->subscribe.attr_handle == s_ble.audio_val_handle) {
                    s_ble.audio_subscribed = (event->subscribe.cur_notify != 0);
                    ESP_LOGI(TAG, "Audio/Mic GATT stream %s", s_ble.audio_subscribed ? "SUBSCRIBED" : "UNSUBSCRIBED");
                }
                xSemaphoreGive(s_ble.lock);
            }
            return 0;
        }

        case BLE_GAP_EVENT_ENC_CHANGE: {
            const bool enc = (event->enc_change.status == 0) &&
                             query_conn_encrypted(event->enc_change.conn_handle);
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                if (event->enc_change.conn_handle == s_ble.fsm.conn_handle) {
                    s_ble.conn_encrypted = enc;
                }
                xSemaphoreGive(s_ble.lock);
            }
            ESP_LOGI(TAG, "Encryption change: status=%d hdl=%u enc=%d",
                     event->enc_change.status, event->enc_change.conn_handle, enc ? 1 : 0);
            return 0;
        }

        case BLE_GAP_EVENT_PASSKEY_ACTION: {
            oe_ble_ext_on_passkey(event->passkey.conn_handle,
                                  event->passkey.params.action,
                                  event->passkey.params.numcmp);
            return 0;
        }

        case BLE_GAP_EVENT_NOTIFY_RX: {
            uint16_t plen = OS_MBUF_PKTLEN(event->notify_rx.om);
            if (plen > 0u && plen <= sizeof(s_ble_rx_scratch)) {
                uint16_t copied = 0;
                if (ble_hs_mbuf_to_flat(event->notify_rx.om, s_ble_rx_scratch, sizeof(s_ble_rx_scratch), &copied) == 0) {
                    oe_ble_ext_on_notify_rx(event->notify_rx.attr_handle, s_ble_rx_scratch, copied);
                }
            }
            return 0;
        }

        case BLE_GAP_EVENT_REPEAT_PAIRING: {
            struct ble_gap_conn_desc desc;
            if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
                ble_store_util_delete_peer(&desc.peer_id_addr);
            }
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }

        case BLE_GAP_EVENT_ADV_COMPLETE: {
            oe_ble_link_params_t lp = {};
            char name[32]           = {};
            uint8_t addr_type       = BLE_OWN_ADDR_PUBLIC;
            bool should_adv         = false;
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                should_adv = (s_ble.fsm.state == OE_BLE_ST_ADVERTISING &&
                              s_ble.fsm.auto_readvertise &&
                              !s_ble.beacon_active);
                lp         = s_ble.fsm.link_params;
                addr_type  = s_ble.own_addr_type;
                memcpy(name, s_ble.device_name, sizeof(name));
                xSemaphoreGive(s_ble.lock);
            }
            if (should_adv) {
                (void)hw_start_adv(lp, name, addr_type);
            }
            return 0;
        }

        case BLE_GAP_EVENT_DISC: {
            oe_ble_scan_cb_t cb  = nullptr;
            void            *ctx = nullptr;
            if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(20)) == pdTRUE) {
                cb  = s_ble.scan_cb;
                ctx = s_ble.user_ctx;
                xSemaphoreGive(s_ble.lock);
            }
            if (cb) {
                oe_ble_scan_result_t res;
                memset(&res, 0, sizeof(res));
                memcpy(res.addr, event->disc.addr.val, 6);
                res.addr_type = event->disc.addr.type;
                res.rssi      = event->disc.rssi;

                struct ble_hs_adv_fields fields;
                if (ble_hs_adv_parse_fields(&fields, event->disc.data, event->disc.length_data) == 0 &&
                    fields.name != nullptr && fields.name_len > 0) {
                    size_t copy_len = fields.name_len;
                    if (copy_len >= sizeof(res.name)) copy_len = sizeof(res.name) - 1;
                    memcpy(res.name, fields.name, copy_len);
                    res.name[copy_len] = '\0';
                }
                cb(&res, ctx);
            }
            return 0;
        }

        case BLE_GAP_EVENT_NOTIFY_TX: {
            if (event->notify_tx.status == 0 &&
                s_ble.lock && xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(20)) == pdTRUE) {
                oe_ble_fsm_set_congested(&s_ble.fsm, false);
                xSemaphoreGive(s_ble.lock);
            }
            return 0;
        }

        case BLE_GAP_EVENT_DISC_COMPLETE: {
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_SCAN_COMPLETE, nullptr);
                xSemaphoreGive(s_ble.lock);
            }
            return 0;
        }

        default:
            return 0;
    }
}

static void oe_ble_on_reset(int reason) {
    ESP_LOGE(TAG, "NimBLE host reset: reason=%d", reason);
    if (s_ble.lock && xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_ble.synced             = false;
        s_ble.conn_encrypted     = false;
        s_ble.bas_subscribed     = false;
        s_ble.audio_subscribed   = false;
        s_ble.beacon_active      = false;
        s_ble.central_connecting = false;
        (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_FAULT, nullptr);
        xSemaphoreGive(s_ble.lock);
    }
}

static void oe_ble_on_sync(void) {
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_util_ensure_addr failed: %d", rc);
        return;
    }
    uint8_t addr_type = BLE_OWN_ADDR_PUBLIC;
    rc = ble_hs_id_infer_auto(0, &addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: %d", rc);
        return;
    }

    int8_t tx_pwr = 0;
    if (s_ble.lock && xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        s_ble.own_addr_type = addr_type;
        s_ble.synced        = true;
        tx_pwr              = s_ble.tx_power_dbm;
        if (s_ble.fsm.state == OE_BLE_ST_UNINIT) {
            (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_INIT_OK, nullptr);
        } else if (s_ble.fsm.state == OE_BLE_ST_FAULT) {
            (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_RECOVER, nullptr);
        }
        xSemaphoreGive(s_ble.lock);
    }

    apply_tx_power(tx_pwr);
    if (s_ble.sync_sem) {
        xSemaphoreGive(s_ble.sync_sem);
    }
    ESP_LOGI(TAG, "NimBLE synced (addr_type=%u, tx_pwr=%d dBm)", addr_type, tx_pwr);
}

static void oe_ble_host_task(void *param) {
    (void)param;
    nimble_port_run(); // Runs until nimble_port_stop() is called
    if (s_ble.host_done_sem) {
        xSemaphoreGive(s_ble.host_done_sem);
    }
    vTaskDelete(nullptr);
}

} // namespace

extern "C" {

esp_err_t oe_ble_init(const oe_ble_cfg_t *cfg) {
    if (s_ble.initialized) {
        return ESP_OK;
    }

    // Ensure NVS is ready without aborting on failure
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        err = nvs_flash_erase();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "nvs_flash_erase failed: %s", esp_err_to_name(err));
            return err;
        }
        err = nvs_flash_init();
    }
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return err;
    }

    if (!s_ble.lock)          s_ble.lock          = xSemaphoreCreateMutex();
    if (!s_ble.sync_sem)      s_ble.sync_sem      = xSemaphoreCreateBinary();
    if (!s_ble.host_done_sem) s_ble.host_done_sem = xSemaphoreCreateBinary();
    if (!s_ble.lock || !s_ble.sync_sem || !s_ble.host_done_sem) {
        return ESP_ERR_NO_MEM;
    }

    const oe_ble_cfg_t def = OE_BLE_CFG_DEFAULT();
    const oe_ble_cfg_t &c  = cfg ? *cfg : def;

    if (c.device_name && c.device_name[0] != '\0') {
        strncpy(s_ble.device_name, c.device_name, sizeof(s_ble.device_name) - 1);
        s_ble.device_name[sizeof(s_ble.device_name) - 1] = '\0';
    } else {
#ifdef CONFIG_OE_BLE_APPEND_MAC4
        if (oe_ble_format_mac_name(CONFIG_OE_BLE_DEVICE_NAME, s_ble.device_name, sizeof(s_ble.device_name)) != ESP_OK) {
            strncpy(s_ble.device_name, CONFIG_OE_BLE_DEVICE_NAME, sizeof(s_ble.device_name) - 1);
            s_ble.device_name[sizeof(s_ble.device_name) - 1] = '\0';
        }
#else
        strncpy(s_ble.device_name, CONFIG_OE_BLE_DEVICE_NAME, sizeof(s_ble.device_name) - 1);
        s_ble.device_name[sizeof(s_ble.device_name) - 1] = '\0';
#endif
    }

    s_ble.tx_power_dbm       = c.tx_power_dbm;
    s_ble.rx_cb              = c.rx_cb;
    s_ble.conn_cb            = c.conn_cb;
    s_ble.scan_cb            = c.scan_cb;
    s_ble.user_ctx           = c.user_ctx;
    s_ble.synced             = false;
    s_ble.conn_encrypted     = false;
    s_ble.beacon_active      = false;
    s_ble.central_connecting = false;
    s_ble.bas_subscribed     = false;
    s_ble.audio_subscribed   = false;
    s_ble.appearance         = c.appearance;
    s_ble.last_tx_len        = 0u;
    memset(s_ble_last_tx_buf, 0, sizeof(s_ble_last_tx_buf));
    oe_ble_fsm_init(&s_ble.fsm, c.power_profile, k_default_auto_readv);

    ESP_LOGI(TAG, "nimble_port_init: free internal=%uB (largest=%uB) dma=%uB",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA));
    err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ble_hs_cfg.reset_cb          = oe_ble_on_reset;
    ble_hs_cfg.sync_cb           = oe_ble_on_sync;
#ifdef CONFIG_OE_BLE_PASSKEY_PAIRING
    ble_hs_cfg.sm_io_cap         = BLE_SM_IO_CAP_DISP_YES_NO;
    ble_hs_cfg.sm_mitm           = 1;
#else
    ble_hs_cfg.sm_io_cap         = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_mitm           = 0;
#endif
    ble_hs_cfg.sm_bonding        = 1;
    ble_hs_cfg.sm_sc             = 1;
    ble_hs_cfg.sm_our_key_dist   = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_store_config_init();

    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_count_cfg failed: %d", rc);
        (void)nimble_port_deinit();
        return ESP_FAIL;
    }
    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs failed: %d", rc);
        (void)nimble_port_deinit();
        return ESP_FAIL;
    }
    if (oe_ble_ext_register_svcs() != ESP_OK) {
        ESP_LOGE(TAG, "oe_ble_ext_register_svcs failed");
        (void)nimble_port_deinit();
        return ESP_FAIL;
    }
    (void)ble_svc_gap_device_name_set(s_ble.device_name);
    if (s_ble.appearance != OE_BLE_APPEARANCE_UNKNOWN) {
        (void)ble_svc_gap_device_appearance_set(s_ble.appearance);
    }

    // Drain any stale tokens from a prior init/deinit cycle before spawning oe_ble_host (P0-7)
    while (xSemaphoreTake(s_ble.sync_sem, 0) == pdTRUE) {}
    while (xSemaphoreTake(s_ble.host_done_sem, 0) == pdTRUE) {}

    // Strictly pin NimBLE host task to Core 0 on internal DRAM stack (NimBLE uses NVS/flash)
    BaseType_t ok = xTaskCreatePinnedToCore(
        oe_ble_host_task,
        "oe_ble_host",
        CONFIG_OE_BLE_HOST_TASK_STACK_SIZE,
        nullptr,
        CONFIG_OE_BLE_HOST_TASK_PRIO,
        &s_ble.host_task,
        0);
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "Failed to spawn oe_ble_host on Core 0");
        (void)nimble_port_deinit();
        return ESP_ERR_NO_MEM;
    }

    if (xSemaphoreTake(s_ble.sync_sem, pdMS_TO_TICKS(2000)) != pdTRUE) {
        ESP_LOGE(TAG, "Timed out waiting for NimBLE host sync");
        (void)nimble_port_stop();
        if (xSemaphoreTake(s_ble.host_done_sem, pdMS_TO_TICKS(1500)) != pdTRUE) {
            ESP_LOGE(TAG, "oe_ble_host did not exit after sync timeout; skipping nimble_port_deinit()");
            return ESP_ERR_TIMEOUT;
        }
        s_ble.host_task = nullptr;
        (void)nimble_port_deinit();
        return ESP_ERR_TIMEOUT;
    }

    s_ble.initialized = true;
    return ESP_OK;
}

esp_err_t oe_ble_deinit(void) {
    if (!s_ble.initialized) {
        return ESP_OK;
    }

    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    uint16_t conn_hdl        = OE_BLE_CONN_HANDLE_NONE;
    oe_ble_conn_cb_t cb      = nullptr;
    void *ctx                = nullptr;
    bool was_central_conn    = false;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        conn_hdl                 = s_ble.fsm.conn_handle;
        cb                       = s_ble.conn_cb;
        ctx                      = s_ble.user_ctx;
        was_central_conn         = s_ble.central_connecting;
        s_ble.central_connecting = false;
        s_ble.beacon_active      = false;
        s_ble.bas_subscribed     = false;
        s_ble.audio_subscribed   = false;
        s_ble.conn_encrypted     = false;
        memset(s_ble_last_tx_buf, 0, sizeof(s_ble_last_tx_buf));
        s_ble.last_tx_len = 0u;
        res = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_DEINIT, nullptr);
        xSemaphoreGive(s_ble.lock);
    }

    if (was_central_conn) (void)ble_gap_conn_cancel();
    if (res.actions & OE_BLE_ACT_STOP_ADV)  (void)ble_gap_adv_stop();
    if (res.actions & OE_BLE_ACT_STOP_SCAN) (void)ble_gap_disc_cancel();
    if ((res.actions & OE_BLE_ACT_DISCONNECT) && conn_hdl != OE_BLE_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(conn_hdl, BLE_ERR_REM_USER_CONN_TERM);
        oe_ble_ext_on_disconnect();
        if (cb) {
            cb(false, conn_hdl, OE_BLE_MTU_MIN, ctx);
        }
    }

    int rc = nimble_port_stop();
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "nimble_port_stop failed: %d", rc);
        return ESP_FAIL;
    }
    if (s_ble.host_task != nullptr && s_ble.host_done_sem) {
        if (xSemaphoreTake(s_ble.host_done_sem, pdMS_TO_TICKS(1500)) != pdTRUE) {
            ESP_LOGE(TAG, "Timed out waiting for oe_ble_host to exit; skipping nimble_port_deinit()");
            return ESP_ERR_TIMEOUT;
        }
        s_ble.host_task = nullptr;
    }
    s_ble.synced      = false;
    s_ble.initialized = false;

    esp_err_t derr = nimble_port_deinit();
    if (derr != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_deinit failed: %s", esp_err_to_name(derr));
    }
    return derr;
}

esp_err_t oe_ble_start_advertising(void) {
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    oe_ble_link_params_t lp  = {};
    char name[32]            = {};
    uint8_t addr_type        = BLE_OWN_ADDR_PUBLIC;
    bool was_beacon          = false;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        was_beacon          = s_ble.beacon_active;
        s_ble.beacon_active = false;
        res       = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_START_ADV, nullptr);
        lp        = s_ble.fsm.link_params;
        addr_type = s_ble.own_addr_type;
        memcpy(name, s_ble.device_name, sizeof(name));
        xSemaphoreGive(s_ble.lock);
    }

    if ((res.actions & OE_BLE_ACT_START_ADV) ||
        (was_beacon && oe_ble_get_state() == OE_BLE_ST_ADVERTISING)) {
        if (was_beacon) {
            (void)ble_gap_adv_stop();
        }
        esp_err_t err = hw_start_adv(lp, name, addr_type);
        if (err != ESP_OK) {
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
                xSemaphoreGive(s_ble.lock);
            }
            return err;
        }
        return ESP_OK;
    }
    return (oe_ble_get_state() == OE_BLE_ST_ADVERTISING) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t oe_ble_stop_advertising(void) {
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        s_ble.beacon_active = false;
        res = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
        xSemaphoreGive(s_ble.lock);
    }

    if (res.actions & OE_BLE_ACT_STOP_ADV) {
        int rc = ble_gap_adv_stop();
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

esp_err_t oe_ble_start_scan(uint32_t duration_ms, bool active) {
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    uint8_t addr_type        = BLE_OWN_ADDR_PUBLIC;
    oe_ble_pwr_profile_t prof = OE_BLE_PWR_BALANCED;
    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        res       = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_START_SCAN, nullptr);
        if (res.actions & OE_BLE_ACT_STOP_ADV) {
            s_ble.beacon_active = false;
        }
        addr_type = s_ble.own_addr_type;
        prof      = s_ble.fsm.profile;
        xSemaphoreGive(s_ble.lock);
    }

    if (!(res.actions & OE_BLE_ACT_START_SCAN)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (res.actions & OE_BLE_ACT_STOP_ADV) {
        (void)ble_gap_adv_stop();
    }

    struct ble_gap_disc_params dp;
    memset(&dp, 0, sizeof(dp));
    dp.passive           = active ? 0 : 1;
    dp.filter_duplicates = 1;
    // Coexistence-friendly scan window (30% duty cycle in PERF/BALANCED, 15% in SAVER)
    dp.itvl              = (prof == OE_BLE_PWR_SAVER) ? BLE_GAP_SCAN_ITVL_MS(200)
                                                      : BLE_GAP_SCAN_ITVL_MS(100);
    dp.window            = BLE_GAP_SCAN_WIN_MS(30);

    int32_t dur = BLE_HS_FOREVER;
    if (duration_ms != 0u) {
        dur = (duration_ms >= static_cast<uint32_t>(INT32_MAX))
                  ? (INT32_MAX - 1)
                  : static_cast<int32_t>(duration_ms);
    }
    int rc = ble_gap_disc(addr_type, dur, &dp, oe_ble_gap_event, nullptr);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_disc failed: %d", rc);
        if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
            (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_SCAN_COMPLETE, nullptr);
            xSemaphoreGive(s_ble.lock);
        }
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t oe_ble_stop_scan(void) {
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        res = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_SCAN, nullptr);
        xSemaphoreGive(s_ble.lock);
    }

    if (res.actions & OE_BLE_ACT_STOP_SCAN) {
        int rc = ble_gap_disc_cancel();
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

esp_err_t oe_ble_notify(const uint8_t *data, size_t len) {
    if (!data || len == 0u) return ESP_ERR_INVALID_ARG;
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    const uint64_t now_us = static_cast<uint64_t>(esp_timer_get_time());
    uint16_t conn_hdl     = OE_BLE_CONN_HANDLE_NONE;
    uint16_t val_hdl      = 0u;
    uint16_t max_payload  = 0u;
    bool     can_send     = false;

    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(20)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    can_send    = s_ble.conn_encrypted && oe_ble_fsm_can_notify(&s_ble.fsm, now_us);
    conn_hdl    = s_ble.fsm.conn_handle;
    val_hdl     = s_ble.tx_val_handle;
    max_payload = oe_ble_fsm_max_payload(&s_ble.fsm);
    if (!can_send) {
        oe_ble_fsm_record_drop(&s_ble.fsm);
        xSemaphoreGive(s_ble.lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (len > max_payload) {
        oe_ble_fsm_record_drop(&s_ble.fsm);
        xSemaphoreGive(s_ble.lock);
        return ESP_ERR_INVALID_SIZE;
    }
    // Reserve rate-limit slot under lock before sending to eliminate TOCTOU race
    s_ble.fsm.last_notify_us = now_us;
    s_ble.fsm.has_notified   = true;
    // Cache latest snapshot for GATT Read in PSRAM BSS (zero heap allocation)
    memcpy(s_ble_last_tx_buf, data, len);
    s_ble.last_tx_len = static_cast<uint16_t>(len);
    xSemaphoreGive(s_ble.lock);

    // Zero-heap-alloc fast path: uses NimBLE's pre-allocated static os_mbuf pool
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, static_cast<uint16_t>(len));
    if (!om) {
        if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(20)) == pdTRUE) {
            oe_ble_fsm_set_congested(&s_ble.fsm, true);
            oe_ble_fsm_record_tx(&s_ble.fsm, now_us, len, false);
            xSemaphoreGive(s_ble.lock);
        }
        return ESP_ERR_NO_MEM;
    }

    int rc = ble_gatts_notify_custom(conn_hdl, val_hdl, om);
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (rc == BLE_HS_ENOMEM) {
            oe_ble_fsm_set_congested(&s_ble.fsm, true);
        } else if (rc == 0) {
            oe_ble_fsm_set_congested(&s_ble.fsm, false);
        }
        oe_ble_fsm_record_tx(&s_ble.fsm, now_us, len, rc == 0);
        xSemaphoreGive(s_ble.lock);
    }
    return (rc == 0) ? ESP_OK : ESP_FAIL;
}

extern "C" uint16_t oe_ble_priv_conn_handle(void) {
    if (!s_ble.initialized || !s_ble.lock) return OE_BLE_CONN_HANDLE_NONE;
    uint16_t h = OE_BLE_CONN_HANDLE_NONE;
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        h = (s_ble.fsm.state == OE_BLE_ST_CONNECTED) ? s_ble.fsm.conn_handle : OE_BLE_CONN_HANDLE_NONE;
        xSemaphoreGive(s_ble.lock);
    }
    return h;
}

extern "C" bool oe_ble_priv_conn_encrypted(void) {
    if (!s_ble.initialized || !s_ble.lock) return false;
    bool enc = false;
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        enc = (s_ble.fsm.state == OE_BLE_ST_CONNECTED) && s_ble.conn_encrypted;
        xSemaphoreGive(s_ble.lock);
    }
    return enc;
}

extern "C" uint8_t oe_ble_priv_own_addr_type(void) { return s_ble.own_addr_type; }
extern "C" bool    oe_ble_priv_is_initialized(void) { return s_ble.initialized; }

extern "C" bool oe_ble_priv_lock(uint32_t timeout_ms) {
    if (!s_ble.lock) return false;
    TickType_t ticks = (timeout_ms == UINT32_MAX) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(s_ble.lock, ticks) == pdTRUE;
}

extern "C" void oe_ble_priv_unlock(void) {
    if (s_ble.lock) {
        xSemaphoreGive(s_ble.lock);
    }
}

extern "C" esp_err_t oe_ble_priv_connect(const uint8_t addr[6], uint8_t addr_type) {
    if (!addr) return ESP_ERR_INVALID_ARG;
    if (!s_ble.initialized || !s_ble.lock) return ESP_ERR_INVALID_STATE;

    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    uint8_t own_addr_type    = BLE_OWN_ADDR_PUBLIC;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_ble.fsm.state == OE_BLE_ST_CONNECTED ||
        s_ble.fsm.state == OE_BLE_ST_SLEEPING ||
        s_ble.fsm.state == OE_BLE_ST_UNINIT ||
        s_ble.fsm.state == OE_BLE_ST_FAULT ||
        s_ble.central_connecting) {
        xSemaphoreGive(s_ble.lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_ble.fsm.state == OE_BLE_ST_SCANNING) {
        res = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_SCAN, nullptr);
    } else if (s_ble.fsm.state == OE_BLE_ST_ADVERTISING) {
        s_ble.beacon_active = false;
        res = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
    }
    s_ble.central_connecting = true;
    own_addr_type            = s_ble.own_addr_type;
    xSemaphoreGive(s_ble.lock);

    if (res.actions & OE_BLE_ACT_STOP_SCAN) (void)ble_gap_disc_cancel();
    if (res.actions & OE_BLE_ACT_STOP_ADV)  (void)ble_gap_adv_stop();

    ble_addr_t peer = {};
    peer.type = addr_type;
    memcpy(peer.val, addr, 6);

    int rc = ble_gap_connect(own_addr_type, &peer, 10000, nullptr, oe_ble_gap_event, nullptr);
    if (rc != 0) {
        if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
            s_ble.central_connecting = false;
            xSemaphoreGive(s_ble.lock);
        }
        return ESP_FAIL;
    }
    return ESP_OK;
}

extern "C" esp_err_t oe_ble_priv_start_beacon(const struct ble_hs_adv_fields *fields, uint16_t itvl_units) {
    if (!fields) return ESP_ERR_INVALID_ARG;
    if (!s_ble.initialized || !s_ble.lock) return ESP_ERR_INVALID_STATE;

    uint8_t addr_type = BLE_OWN_ADDR_PUBLIC;
    bool stop_scan    = false;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_ble.fsm.state == OE_BLE_ST_CONNECTED ||
        s_ble.fsm.state == OE_BLE_ST_SLEEPING ||
        s_ble.fsm.state == OE_BLE_ST_UNINIT ||
        s_ble.fsm.state == OE_BLE_ST_FAULT) {
        xSemaphoreGive(s_ble.lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_ble.fsm.state == OE_BLE_ST_SCANNING) {
        oe_ble_step_result_t rscan = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_SCAN, nullptr);
        stop_scan = (rscan.actions & OE_BLE_ACT_STOP_SCAN) != 0;
    }
    (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_START_ADV, nullptr);
    s_ble.beacon_active = true;
    addr_type           = s_ble.own_addr_type;
    xSemaphoreGive(s_ble.lock);

    if (stop_scan) (void)ble_gap_disc_cancel();
    (void)ble_gap_adv_stop();
    (void)ble_gap_adv_rsp_set_data(nullptr, 0);

    if (ble_gap_adv_set_fields(fields) != 0) {
        if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
            s_ble.beacon_active = false;
            (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
            xSemaphoreGive(s_ble.lock);
        }
        return ESP_FAIL;
    }

    struct ble_gap_adv_params adv = {};
    adv.conn_mode = BLE_GAP_CONN_MODE_NON;
    adv.disc_mode = BLE_GAP_DISC_MODE_GEN;
    adv.itvl_min  = itvl_units;
    adv.itvl_max  = itvl_units;

    int rc = ble_gap_adv_start(addr_type, nullptr, BLE_HS_FOREVER, &adv, oe_ble_gap_event, nullptr);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
            s_ble.beacon_active = false;
            (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
            xSemaphoreGive(s_ble.lock);
        }
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t oe_ble_format_mac_name(const char *prefix, char *out, size_t out_len) {
    if (!out || out_len < 6u) return ESP_ERR_INVALID_ARG;
    uint8_t mac[6] = {};
    esp_err_t err = esp_read_mac(mac, ESP_MAC_BT);
    if (err != ESP_OK) return err;
    const char *pfx = prefix ? prefix : "BT_OE_";
    snprintf(out, out_len, "%s%02X%02X", pfx, (unsigned)mac[4], (unsigned)mac[5]);
    return ESP_OK;
}

esp_err_t oe_ble_set_device_name(const char *name) {
    if (!name || name[0] == '\0' || strlen(name) > 31u) return ESP_ERR_INVALID_ARG;
    if (!s_ble.initialized || !s_ble.lock) return ESP_ERR_INVALID_STATE;

    oe_ble_link_params_t lp = {};
    char copy[32]           = {};
    uint8_t addr_type       = BLE_OWN_ADDR_PUBLIC;
    bool was_adv            = false;
    bool was_beacon         = false;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        strncpy(s_ble.device_name, name, sizeof(s_ble.device_name) - 1);
        s_ble.device_name[sizeof(s_ble.device_name) - 1] = '\0';
        memcpy(copy, s_ble.device_name, sizeof(copy));
        was_adv    = (s_ble.fsm.state == OE_BLE_ST_ADVERTISING);
        was_beacon = s_ble.beacon_active;
        lp         = s_ble.fsm.link_params;
        addr_type  = s_ble.own_addr_type;
        xSemaphoreGive(s_ble.lock);
    }

    (void)ble_svc_gap_device_name_set(copy);
    if (was_adv && !was_beacon) {
        (void)ble_gap_adv_stop();
        esp_err_t err = hw_start_adv(lp, copy, addr_type);
        if (err != ESP_OK) {
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
                xSemaphoreGive(s_ble.lock);
            }
            return err;
        }
    }
    return ESP_OK;
}

esp_err_t oe_ble_get_device_name(char *out, size_t out_len) {
    if (!out || out_len == 0u) return ESP_ERR_INVALID_ARG;
    if (!s_ble.initialized || !s_ble.lock) {
        out[0] = '\0';
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        strncpy(out, s_ble.device_name, out_len - 1);
        out[out_len - 1] = '\0';
        xSemaphoreGive(s_ble.lock);
        return ESP_OK;
    }
    return ESP_ERR_TIMEOUT;
}

bool oe_ble_is_audio_subscribed(void) {
    if (!s_ble.initialized || !s_ble.lock) return false;
    bool sub = false;
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        sub = (s_ble.fsm.state == OE_BLE_ST_CONNECTED) &&
              s_ble.conn_encrypted &&
              s_ble.audio_subscribed;
        xSemaphoreGive(s_ble.lock);
    }
    return sub;
}

esp_err_t oe_ble_notify_audio(const uint8_t *data, size_t len) {
    if (!data || len == 0u) return ESP_ERR_INVALID_ARG;
    if (!s_ble.initialized || !s_ble.lock) return ESP_ERR_INVALID_STATE;

    uint16_t conn_hdl = OE_BLE_CONN_HANDLE_NONE;
    uint16_t val_hdl  = 0u;
    uint16_t max_pay  = 0u;
    bool     ready    = false;

    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(10)) == pdTRUE) {
        ready    = (s_ble.fsm.state == OE_BLE_ST_CONNECTED) &&
                   s_ble.conn_encrypted &&
                   s_ble.audio_subscribed;
        conn_hdl = s_ble.fsm.conn_handle;
        val_hdl  = s_ble.audio_val_handle;
        max_pay  = oe_ble_fsm_max_payload(&s_ble.fsm);
        xSemaphoreGive(s_ble.lock);
    }
    if (!ready || conn_hdl == OE_BLE_CONN_HANDLE_NONE) return ESP_ERR_INVALID_STATE;
    if (len > max_pay) {
        len = static_cast<size_t>(max_pay & ~static_cast<uint16_t>(1u));
    }
    len &= ~static_cast<size_t>(1u);
    if (len == 0u) return ESP_ERR_INVALID_SIZE;

    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, static_cast<uint16_t>(len));
    if (!om) return ESP_ERR_NO_MEM;
    int rc = ble_gatts_notify_custom(conn_hdl, val_hdl, om);
    return (rc == 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t oe_ble_update_battery(uint8_t percent) {
    if (percent > 100u) percent = 100u;
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    uint16_t conn_hdl    = OE_BLE_CONN_HANDLE_NONE;
    uint16_t bas_hdl     = 0u;
    bool     should_ntf  = false;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        s_ble.battery_pct = percent;
        should_ntf        = (s_ble.fsm.state == OE_BLE_ST_CONNECTED) && s_ble.bas_subscribed;
        conn_hdl          = s_ble.fsm.conn_handle;
        bas_hdl           = s_ble.bas_val_handle;
        xSemaphoreGive(s_ble.lock);
    }

    if (should_ntf && conn_hdl != OE_BLE_CONN_HANDLE_NONE) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(&percent, sizeof(percent));
        if (!om) return ESP_ERR_NO_MEM;
        int rc = ble_gatts_notify_custom(conn_hdl, bas_hdl, om);
        return (rc == 0) ? ESP_OK : ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t oe_ble_set_power_profile(oe_ble_pwr_profile_t profile) {
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    oe_ble_ev_params_t   p   = { OE_BLE_CONN_HANDLE_NONE, OE_BLE_MTU_MIN, profile };
    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    oe_ble_link_params_t lp  = {};
    uint16_t conn_hdl        = OE_BLE_CONN_HANDLE_NONE;
    char name[32]            = {};
    uint8_t addr_type        = BLE_OWN_ADDR_PUBLIC;
    bool was_beacon          = false;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        was_beacon = s_ble.beacon_active;
        res        = oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_SET_PROFILE, &p);
        lp         = s_ble.fsm.link_params;
        conn_hdl   = s_ble.fsm.conn_handle;
        addr_type  = s_ble.own_addr_type;
        memcpy(name, s_ble.device_name, sizeof(name));
        xSemaphoreGive(s_ble.lock);
    }

    if (res.actions & OE_BLE_ACT_APPLY_CONN_PARAMS) {
        return hw_apply_conn_params(conn_hdl, lp);
    }
    if ((res.actions & OE_BLE_ACT_RESTART_ADV) && !was_beacon) {
        (void)ble_gap_adv_stop();
        esp_err_t err = hw_start_adv(lp, name, addr_type);
        if (err != ESP_OK) {
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
                xSemaphoreGive(s_ble.lock);
            }
        }
        return err;
    }
    return ESP_OK;
}

esp_err_t oe_ble_disconnect(void) {
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    uint16_t conn_hdl = OE_BLE_CONN_HANDLE_NONE;
    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        if (s_ble.fsm.state == OE_BLE_ST_CONNECTED) {
            conn_hdl = s_ble.fsm.conn_handle;
        }
        xSemaphoreGive(s_ble.lock);
    }

    if (conn_hdl == OE_BLE_CONN_HANDLE_NONE) {
        return ESP_OK;
    }
    int rc = ble_gap_terminate(conn_hdl, BLE_ERR_REM_USER_CONN_TERM);
    return (rc == 0) ? ESP_OK : ESP_FAIL;
}

oe_ble_state_t oe_ble_get_state(void) {
    if (!s_ble.initialized || !s_ble.lock) return OE_BLE_ST_UNINIT;
    oe_ble_state_t st = OE_BLE_ST_UNINIT;
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        st = s_ble.fsm.state;
        xSemaphoreGive(s_ble.lock);
    }
    return st;
}

uint16_t oe_ble_get_mtu(void) {
    if (!s_ble.initialized || !s_ble.lock) return OE_BLE_MTU_MIN;
    uint16_t mtu = OE_BLE_MTU_MIN;
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        mtu = s_ble.fsm.mtu;
        xSemaphoreGive(s_ble.lock);
    }
    return mtu;
}

esp_err_t oe_ble_get_rssi(int8_t *out_rssi) {
    if (!out_rssi) return ESP_ERR_INVALID_ARG;
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    uint16_t conn_hdl = OE_BLE_CONN_HANDLE_NONE;
    if (xSemaphoreTake(s_ble.lock, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (s_ble.fsm.state == OE_BLE_ST_CONNECTED) {
            conn_hdl = s_ble.fsm.conn_handle;
        }
        xSemaphoreGive(s_ble.lock);
    }
    if (conn_hdl == OE_BLE_CONN_HANDLE_NONE) {
        return ESP_ERR_INVALID_STATE;
    }
    int rc = ble_gap_conn_rssi(conn_hdl, out_rssi);
    return (rc == 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t oe_ble_sleep(bool enter) {
    if (!s_ble.initialized) return ESP_ERR_INVALID_STATE;

    oe_ble_step_result_t res = { OE_BLE_ACT_NONE, false };
    oe_ble_link_params_t lp  = {};
    uint16_t conn_hdl        = OE_BLE_CONN_HANDLE_NONE;
    char name[32]            = {};
    uint8_t addr_type        = BLE_OWN_ADDR_PUBLIC;
    oe_ble_conn_cb_t cb      = nullptr;
    void *ctx                = nullptr;
    bool was_central_conn    = false;

    if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
        conn_hdl = s_ble.fsm.conn_handle;
        bool was_beacon = s_ble.beacon_active;
        if (enter) {
            memset(s_ble_last_tx_buf, 0, sizeof(s_ble_last_tx_buf));
            s_ble.last_tx_len        = 0u;
            s_ble.bas_subscribed     = false;
            s_ble.audio_subscribed   = false;
            s_ble.conn_encrypted     = false;
            s_ble.beacon_active      = false;
            was_central_conn         = s_ble.central_connecting;
            s_ble.central_connecting = false;
            cb                       = s_ble.conn_cb;
            ctx                      = s_ble.user_ctx;
        }
        res       = oe_ble_fsm_handle(&s_ble.fsm,
                                      enter ? OE_BLE_EV_SLEEP_ENTER : OE_BLE_EV_SLEEP_EXIT,
                                      nullptr);
        if (enter && was_beacon && s_ble.fsm.state == OE_BLE_ST_SLEEPING) {
            // Do not auto-resume connectable advertising on wake when pre-sleep adv was a beacon
            s_ble.fsm.pre_sleep_state = OE_BLE_ST_IDLE;
        }
        lp        = s_ble.fsm.link_params;
        addr_type = s_ble.own_addr_type;
        memcpy(name, s_ble.device_name, sizeof(name));
        xSemaphoreGive(s_ble.lock);
    }

    if (was_central_conn) (void)ble_gap_conn_cancel();
    if (res.actions & OE_BLE_ACT_STOP_ADV)  (void)ble_gap_adv_stop();
    if (res.actions & OE_BLE_ACT_STOP_SCAN) (void)ble_gap_disc_cancel();
    if ((res.actions & OE_BLE_ACT_DISCONNECT) && conn_hdl != OE_BLE_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(conn_hdl, BLE_ERR_REM_USER_CONN_TERM);
        oe_ble_ext_on_disconnect();
        if (cb) {
            cb(false, conn_hdl, OE_BLE_MTU_MIN, ctx);
        }
    }
    if (res.actions & OE_BLE_ACT_START_ADV) {
        esp_err_t err = hw_start_adv(lp, name, addr_type);
        if (err != ESP_OK) {
            if (xSemaphoreTake(s_ble.lock, portMAX_DELAY) == pdTRUE) {
                (void)oe_ble_fsm_handle(&s_ble.fsm, OE_BLE_EV_STOP_ADV, nullptr);
                xSemaphoreGive(s_ble.lock);
            }
        }
        return err;
    }
    return ESP_OK;
}

} // extern "C"

#else // !(CONFIG_BT_ENABLED && CONFIG_BT_NIMBLE_ENABLED)

extern "C" {

bool oe_ble_priv_lock(uint32_t timeout_ms) {
    (void)timeout_ms;
    return false;
}

void oe_ble_priv_unlock(void) {}

esp_err_t oe_ble_init(const oe_ble_cfg_t *cfg) {
    (void)cfg;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_deinit(void) {
    return ESP_OK;
}

esp_err_t oe_ble_start_advertising(void) {
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_stop_advertising(void) {
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_start_scan(uint32_t duration_ms, bool active) {
    (void)duration_ms;
    (void)active;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_stop_scan(void) {
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_notify(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_format_mac_name(const char *prefix, char *out, size_t out_len) {
    (void)prefix;
    (void)out;
    (void)out_len;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_set_device_name(const char *name) {
    (void)name;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_get_device_name(char *out, size_t out_len) {
    if (out && out_len > 0u) out[0] = '\0';
    return ESP_ERR_NOT_SUPPORTED;
}

bool oe_ble_is_audio_subscribed(void) {
    return false;
}

esp_err_t oe_ble_notify_audio(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_update_battery(uint8_t percent) {
    (void)percent;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_set_power_profile(oe_ble_pwr_profile_t profile) {
    (void)profile;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_disconnect(void) {
    return ESP_ERR_NOT_SUPPORTED;
}

oe_ble_state_t oe_ble_get_state(void) {
    return OE_BLE_ST_UNINIT;
}

uint16_t oe_ble_get_mtu(void) {
    return OE_BLE_MTU_MIN;
}

esp_err_t oe_ble_get_rssi(int8_t *out_rssi) {
    (void)out_rssi;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t oe_ble_sleep(bool enter) {
    (void)enter;
    return ESP_ERR_NOT_SUPPORTED;
}

} // extern "C"

#endif // CONFIG_BT_ENABLED && CONFIG_BT_NIMBLE_ENABLED
