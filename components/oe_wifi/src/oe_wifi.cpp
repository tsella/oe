// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_wifi.h"
#include "sdkconfig.h"

#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_idf_version.h"
#include "esp_wifi.h"
#include "esp_now.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"

static const char *TAG = "oe_wifi";

static constexpr uint64_t WIFI_SLEEP_HOLD_AFTER_SYNC_US = 8ULL * 1000000ULL;
static constexpr uint64_t WIFI_WAKE_INTERVAL_US         = 6ULL * 3600ULL * 1000000ULL;
static constexpr uint64_t WIFI_WAKE_RETRY_US            = 30ULL * 1000000ULL;

static SemaphoreHandle_t  s_wifi_mutex       = NULL;
static oe_wifi_fsm_t      s_fsm              = {};
static esp_timer_handle_t s_backoff_timer    = NULL;
static esp_timer_handle_t s_sleep_hold_timer = NULL;
static esp_timer_handle_t s_wakeup_timer     = NULL;

static oe_wifi_cred_t     s_active_cred      = {};
static oe_wifi_cred_t     s_known[OE_WIFI_MAX_KNOWN_APS] = {};
static int                s_known_count      = 0;

static bool               s_ext_power        = true;
static bool               s_ntp_synced       = false;
static int                s_rssi             = -100;
static char               s_ip_str[32]       = "Disconnected";

static oe_wifi_event_cb_t     s_on_status    = NULL;
static oe_wifi_time_sync_cb_t s_on_time_sync = NULL;
static oe_wifi_scan_cb_t  s_on_scan_done     = NULL;
static void              *s_user_ctx         = NULL;

static void wifi_manual_scan_task(void *arg);
static void wifi_roam_scan_task(void *arg);

static bool s_waking = false; // Code Review P0-3: serializes concurrent esp_wifi_start() wake attempts

// Code Review P0-3: snapshot shared state UNDER s_wifi_mutex, invoke callback AFTER unlock.
static void notify_status_unlocked(void) {
    if (!s_on_status || !s_wifi_mutex) return;
    oe_wifi_status_t st = {};
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    st.state      = s_fsm.state;
    st.connected  = oe_wifi_fsm_is_connected(&s_fsm);
    st.sleeping   = oe_wifi_fsm_is_sleeping(&s_fsm);
    st.ntp_synced = s_ntp_synced;
    st.rssi       = s_rssi;
    strlcpy(st.ip_str, s_ip_str, sizeof(st.ip_str));
    strlcpy(st.active_ssid, s_active_cred.ssid, sizeof(st.active_ssid));
    xSemaphoreGive(s_wifi_mutex);
    s_on_status(&st, s_user_ctx);
}

static void populate_sta_config_locked(wifi_config_t *wifi_config) {
    memset(wifi_config, 0, sizeof(*wifi_config));
    strlcpy((char *)wifi_config->sta.ssid, s_active_cred.ssid, sizeof(wifi_config->sta.ssid));
    strlcpy((char *)wifi_config->sta.password, s_active_cred.pass, sizeof(wifi_config->sta.password));
    wifi_config->sta.scan_method        = WIFI_ALL_CHANNEL_SCAN;
    wifi_config->sta.sort_method        = WIFI_CONNECT_AP_BY_SIGNAL;
    wifi_config->sta.threshold.rssi     = -90;
    // Code Review P1-5: allow open networks when no passphrase is configured
    wifi_config->sta.threshold.authmode = s_active_cred.pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wifi_config->sta.pmf_cfg.capable    = true;
    wifi_config->sta.pmf_cfg.required   = false;
    wifi_config->sta.failure_retry_cnt  = 2;
}

static void remember_locked(const char *ssid, const char *pass) {
    if (!ssid || !ssid[0] || !pass || !pass[0]) return;
    int existing = -1;
    for (int i = 0; i < s_known_count; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) {
            existing = i;
            break;
        }
    }
    if (existing >= 0) {
        if (existing > 0) {
            memmove(&s_known[1], &s_known[0], (size_t)existing * sizeof(oe_wifi_cred_t));
        }
    } else {
        int shift = (s_known_count < OE_WIFI_MAX_KNOWN_APS) ? s_known_count : (OE_WIFI_MAX_KNOWN_APS - 1);
        if (shift > 0) {
            memmove(&s_known[1], &s_known[0], (size_t)shift * sizeof(oe_wifi_cred_t));
        }
        if (s_known_count < OE_WIFI_MAX_KNOWN_APS) s_known_count++;
    }
    memset(&s_known[0], 0, sizeof(s_known[0]));
    strlcpy(s_known[0].ssid, ssid, sizeof(s_known[0].ssid));
    strlcpy(s_known[0].pass, pass, sizeof(s_known[0].pass));
}

static bool find_known_pass_locked(const char *ssid, char *out_pass, size_t out_len) {
    if (!ssid || !ssid[0]) return false;
    for (int i = 0; i < s_known_count; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0 && s_known[i].pass[0] != '\0') {
            strlcpy(out_pass, s_known[i].pass, out_len);
            return true;
        }
    }
    return false;
}

// Execute FSM action flags outside the mutex where needed (timer & esp_wifi calls).
static void execute_actions(const oe_wifi_step_result_t &res) {
    if (res.actions & OE_WIFI_ACT_CANCEL_BACKOFF) {
        if (s_backoff_timer) esp_timer_stop(s_backoff_timer);
    }
    if (res.actions & OE_WIFI_ACT_CANCEL_WAKE) {
        if (s_wakeup_timer) esp_timer_stop(s_wakeup_timer);
        if (s_sleep_hold_timer) esp_timer_stop(s_sleep_hold_timer);
    }
    if (res.actions & OE_WIFI_ACT_STOP_RADIO) {
        esp_wifi_disconnect();
        esp_wifi_stop();
    }
    if (res.actions & OE_WIFI_ACT_ARM_WAKE_6H) {
        if (s_wakeup_timer) {
            esp_timer_stop(s_wakeup_timer);
            esp_timer_start_once(s_wakeup_timer, WIFI_WAKE_INTERVAL_US);
        }
    }
    if (res.actions & OE_WIFI_ACT_ARM_WAKE_RETRY_30S) {
        if (s_wakeup_timer) {
            esp_timer_stop(s_wakeup_timer);
            esp_timer_start_once(s_wakeup_timer, WIFI_WAKE_RETRY_US);
        }
    }
    if (res.actions & OE_WIFI_ACT_ARM_BACKOFF) {
        if (s_backoff_timer && res.backoff_ms > 0) {
            esp_timer_stop(s_backoff_timer);
            esp_timer_start_once(s_backoff_timer, (uint64_t)res.backoff_ms * 1000ULL);
        }
    }
    if (res.actions & OE_WIFI_ACT_START_RADIO) {
        wifi_config_t wc;
        xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
        populate_sta_config_locked(&wc);
        xSemaphoreGive(s_wifi_mutex);
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_set_config(WIFI_IF_STA, &wc);
        memset(&wc, 0, sizeof(wc));
        esp_wifi_start();
    }
    if (res.actions & OE_WIFI_ACT_APPLY_NEW_CREDS_CONNECT) {
        wifi_config_t wc;
        xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
        populate_sta_config_locked(&wc);
        xSemaphoreGive(s_wifi_mutex);
        esp_wifi_disconnect();
        esp_wifi_set_config(WIFI_IF_STA, &wc);
        memset(&wc, 0, sizeof(wc));
        esp_wifi_connect();
    } else if (res.actions & OE_WIFI_ACT_CONNECT) {
        esp_wifi_connect();
    }
    if (res.actions & OE_WIFI_ACT_RESTART_SNTP) {
        if (esp_sntp_enabled()) esp_sntp_restart();
    }
    if (res.actions & OE_WIFI_ACT_SPAWN_MANUAL_SCAN) {
        if (xTaskCreate(wifi_manual_scan_task, "oe_wifi_scan", 4096, NULL, 4, NULL) != pdPASS) {
            ESP_LOGE(TAG, "Failed to spawn oe_wifi_scan task (out of DRAM)");
            if (s_on_scan_done) {
                s_on_scan_done("", 0, s_user_ctx);
            }
            oe_wifi_ev_params_t p = {};
            xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
            p.has_ssid = (s_active_cred.ssid[0] != '\0');
            oe_wifi_step_result_t r2 = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_SCAN_DONE, &p);
            xSemaphoreGive(s_wifi_mutex);
            execute_actions(r2);
        }
    }
    if (res.actions & OE_WIFI_ACT_SPAWN_ROAM_SCAN) {
        if (xTaskCreate(wifi_roam_scan_task, "oe_wifi_roam", 4096, NULL, 4, NULL) != pdPASS) {
            ESP_LOGE(TAG, "Failed to spawn oe_wifi_roam task (out of DRAM)");
            oe_wifi_ev_params_t p = {};
            xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
            p.has_ssid = (s_active_cred.ssid[0] != '\0');
            oe_wifi_step_result_t r2 = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_SCAN_DONE, &p);
            xSemaphoreGive(s_wifi_mutex);
            execute_actions(r2);
        }
    }
}

static void enter_wifi_sleep_cb(void *arg) {
    (void)arg;
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    oe_wifi_ev_params_t p = {};
    p.ext_power = s_ext_power;
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_SLEEP_TIMER, &p);
    if (res.actions & OE_WIFI_ACT_STOP_RADIO) {
        strlcpy(s_ip_str, "Sleeping (6h sync)", sizeof(s_ip_str));
        s_rssi = -100;
    }
    xSemaphoreGive(s_wifi_mutex);

    execute_actions(res);
    if (res.actions & OE_WIFI_ACT_STOP_RADIO) {
        ESP_LOGI(TAG, "Battery power after NTP sync -> Wi-Fi radio powered down (6h wake timer armed)");
        notify_status_unlocked();
    }
}

static void wakeup_wifi_cb(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "Wake timer fired -> waking Wi-Fi radio");
    oe_wifi_wake();
}

static void backoff_timer_cb(void *arg) {
    (void)arg;
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    oe_wifi_ev_params_t p = {};
    p.has_ssid = (s_active_cred.ssid[0] != '\0');
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_BACKOFF_TIMER, &p);
    xSemaphoreGive(s_wifi_mutex);
    execute_actions(res);
}

static void sntp_sync_cb(struct timeval *tv) {
    if (!tv || tv->tv_sec < 1704067200LL || tv->tv_sec > 4102444800LL) {
        ESP_LOGW(TAG, "Ignoring out-of-range SNTP timestamp: %lld", tv ? (long long)tv->tv_sec : 0LL);
        return;
    }
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    s_ntp_synced = true;
    bool ext = s_ext_power;
    oe_wifi_time_sync_cb_t time_cb = s_on_time_sync;
    void *uctx = s_user_ctx;
    xSemaphoreGive(s_wifi_mutex);
    if (time_cb) time_cb((int64_t)tv->tv_sec, uctx);
    if (!ext && s_sleep_hold_timer) {
        ESP_LOGI(TAG, "NTP synced on battery -> scheduling Wi-Fi sleep in 8s");
        esp_timer_stop(s_sleep_hold_timer);
        esp_timer_start_once(s_sleep_hold_timer, WIFI_SLEEP_HOLD_AFTER_SYNC_US);
    } else {
        ESP_LOGI(TAG, "NTP synced -> RTC updated (external power active, keeping Wi-Fi on)");
    }
    notify_status_unlocked();
}

static oe_radio_rf_cfg_t s_rf_cfg = { 52, true };

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data) {
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
#ifdef CONFIG_ESP_COEX_SW_COEXIST_ENABLE
        // SW Wi-Fi/BLE coexistence requires modem sleep; WIFI_PS_NONE breaks coex & scanning
        esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
#else
        esp_wifi_set_ps(WIFI_PS_NONE);
#endif
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
        esp_wifi_set_bandwidth(WIFI_IF_STA, s_rf_cfg.ht20 ? WIFI_BW20 : WIFI_BW40);
#else
        esp_wifi_set_bandwidth(WIFI_IF_STA, s_rf_cfg.ht20 ? WIFI_BW_HT20 : WIFI_BW_HT40);
#endif
        esp_wifi_set_max_tx_power(s_rf_cfg.max_tx_power_qdbm);

        xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
        oe_wifi_ev_params_t p = {};
        p.has_ssid = (s_active_cred.ssid[0] != '\0');
        oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_STA_START, &p);
        xSemaphoreGive(s_wifi_mutex);

        execute_actions(res);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *dis = (wifi_event_sta_disconnected_t *)event_data;
        int reason = dis ? dis->reason : -1;

        xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
        oe_wifi_ev_params_t p = {};
        p.is_no_ap_found = (reason == WIFI_REASON_NO_AP_FOUND);
        p.has_known_aps  = (s_known_count > 0);
        p.has_ssid       = (s_active_cred.ssid[0] != '\0');
        oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_DISCONNECTED, &p);
        if (!oe_wifi_fsm_is_sleeping(&s_fsm)) {
            s_rssi = -100;
            strlcpy(s_ip_str, "Disconnected", sizeof(s_ip_str));
        }
        xSemaphoreGive(s_wifi_mutex);

        execute_actions(res);
        notify_status_unlocked();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        wifi_ap_record_t ap_info;
        int rssi = -60;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            rssi = ap_info.rssi;
        }

        xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
        oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_GOT_IP, NULL);
        if (oe_wifi_fsm_is_connected(&s_fsm)) {
            snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
            s_rssi = rssi;
            remember_locked(s_active_cred.ssid, s_active_cred.pass);
        }
        xSemaphoreGive(s_wifi_mutex);

        execute_actions(res);
        if (oe_wifi_fsm_is_connected(&s_fsm)) {
            ESP_LOGI(TAG, "Connected: SSID='%s' IP=%s RSSI=%d dBm", s_active_cred.ssid, s_ip_str, s_rssi);
            notify_status_unlocked();
        }
    }
}

static bool ssid_list_contains(const char *opts, const char *ssid) {
    size_t slen = strlen(ssid);
    if (slen == 0) return true;
    const char *p = opts;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t llen = nl ? (size_t)(nl - p) : strlen(p);
        if (llen == slen && strncmp(p, ssid, llen) == 0) return true;
        if (!nl) break;
        p = nl + 1;
    }
    return false;
}

static void wifi_manual_scan_task(void *arg) {
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(100));

    wifi_scan_config_t scan_cfg = {};
    scan_cfg.show_hidden = false;
    scan_cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    scan_cfg.scan_time.active.min = 100;
    scan_cfg.scan_time.active.max = 300;

    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    if (err == ESP_ERR_WIFI_NOT_STARTED) {
        ESP_LOGW(TAG, "Manual scan: Wi-Fi not started yet; starting radio and retrying");
        (void)esp_wifi_start();
        vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_wifi_scan_start(&scan_cfg, true);
    }
    if (err == ESP_ERR_WIFI_STATE) {
        ESP_LOGW(TAG, "Manual scan: Wi-Fi busy connecting (ESP_ERR_WIFI_STATE); disconnecting and retrying");
        (void)esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_wifi_scan_start(&scan_cfg, true);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_scan_start failed: %s", esp_err_to_name(err));
    }

    char *opts = (char *)calloc(1, 1024);
    int unique_count = 0;

    if (err == ESP_OK && opts) {
        uint16_t ap_count = 0;
        esp_err_t nerr = esp_wifi_scan_get_ap_num(&ap_count);
        if (nerr != ESP_OK) {
            ESP_LOGW(TAG, "esp_wifi_scan_get_ap_num failed: %s", esp_err_to_name(nerr));
            ap_count = 0;
        }
        if (ap_count > 30) ap_count = 30;
        wifi_ap_record_t *ap_list = (wifi_ap_record_t *)calloc(ap_count > 0 ? ap_count : 1, sizeof(wifi_ap_record_t));
        if (ap_list && ap_count > 0) {
            esp_err_t rerr = esp_wifi_scan_get_ap_records(&ap_count, ap_list);
            if (rerr == ESP_OK) {
                for (int i = 0; i < ap_count; i++) {
                    char clean_ssid[33];
                    size_t slen = 0;
                    for (size_t k = 0; k < 32 && ap_list[i].ssid[k] != '\0'; k++) {
                        uint8_t ch = ap_list[i].ssid[k];
                        if (ch >= 0x20u) {
                            clean_ssid[slen++] = (char)ch;
                        }
                    }
                    clean_ssid[slen] = '\0';
                    if (slen == 0 || ssid_list_contains(opts, clean_ssid)) continue;
                    size_t cur_len = strlen(opts);
                    size_t sep_len = (cur_len > 0) ? 1u : 0u;
                    if (cur_len + sep_len + slen >= 1024u) continue;
                    if (sep_len) strlcat(opts, "\n", 1024);
                    strlcat(opts, clean_ssid, 1024);
                    unique_count++;
                }
            } else {
                ESP_LOGW(TAG, "esp_wifi_scan_get_ap_records failed: %s", esp_err_to_name(rerr));
            }
        }
        free(ap_list);
        ESP_LOGI(TAG, "Manual Wi-Fi scan complete: ap_count=%u unique=%d",
                 (unsigned)ap_count, unique_count);
    }

    if (s_on_scan_done) {
        s_on_scan_done(opts ? opts : "", unique_count, s_user_ctx);
    }
    free(opts);

    wifi_ap_record_t cur_ap;
    bool still_conn = (esp_wifi_sta_get_ap_info(&cur_ap) == ESP_OK);

    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    oe_wifi_ev_params_t p = {};
    p.matched_new_ap  = false;
    p.still_connected = still_conn;
    p.has_ssid        = (s_active_cred.ssid[0] != '\0');
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_SCAN_DONE, &p);
    xSemaphoreGive(s_wifi_mutex);

    execute_actions(res);
    vTaskDelete(NULL);
}

static void wifi_roam_scan_task(void *arg) {
    (void)arg;
    wifi_scan_config_t scan_cfg = {};
    scan_cfg.show_hidden = false;
    scan_cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
    scan_cfg.scan_time.active.min = 80;
    scan_cfg.scan_time.active.max = 200;

    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    if (err == ESP_ERR_WIFI_NOT_STARTED) {
        (void)esp_wifi_start();
        vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_wifi_scan_start(&scan_cfg, true);
    }
    if (err == ESP_ERR_WIFI_STATE) {
        (void)esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(200));
        err = esp_wifi_scan_start(&scan_cfg, true);
    }

    char matched_ssid[33] = "";
    char matched_pass[65] = "";
    int  matched_rssi     = -127;

    if (err == ESP_OK) {
        uint16_t ap_count = 0;
        if (esp_wifi_scan_get_ap_num(&ap_count) == ESP_OK) {
            if (ap_count > 30) ap_count = 30;
            wifi_ap_record_t *ap_list = (wifi_ap_record_t *)calloc(ap_count > 0 ? ap_count : 1, sizeof(wifi_ap_record_t));
            if (ap_list && ap_count > 0 && esp_wifi_scan_get_ap_records(&ap_count, ap_list) == ESP_OK) {
                bool active_strong = false;
                xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
                for (int i = 0; i < ap_count; i++) {
                    const char *ssid = (const char *)ap_list[i].ssid;
                    if (ssid[0] == '\0' || ap_list[i].authmode < WIFI_AUTH_WPA2_PSK) continue;
                    if (s_active_cred.ssid[0] != '\0' &&
                        strcmp(ssid, s_active_cred.ssid) == 0 &&
                        ap_list[i].rssi >= -75) {
                        active_strong = true;
                    }
                    char pass_buf[65] = "";
                    if (find_known_pass_locked(ssid, pass_buf, sizeof(pass_buf))) {
                        if (ap_list[i].rssi > matched_rssi) {
                            strlcpy(matched_ssid, ssid, sizeof(matched_ssid));
                            strlcpy(matched_pass, pass_buf, sizeof(matched_pass));
                            matched_rssi = ap_list[i].rssi;
                        }
                    }
                    memset(pass_buf, 0, sizeof(pass_buf));
                }
                xSemaphoreGive(s_wifi_mutex);
                if (active_strong) {
                    matched_ssid[0] = '\0';
                    memset(matched_pass, 0, sizeof(matched_pass));
                }
            }
            free(ap_list);
        }
    }

    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    bool switched = false;
    if (matched_ssid[0] != '\0' &&
        (strcmp(s_active_cred.ssid, matched_ssid) != 0 || strcmp(s_active_cred.pass, matched_pass) != 0)) {
        strlcpy(s_active_cred.ssid, matched_ssid, sizeof(s_active_cred.ssid));
        strlcpy(s_active_cred.pass, matched_pass, sizeof(s_active_cred.pass));
        switched = true;
    }
    memset(matched_pass, 0, sizeof(matched_pass));
    oe_wifi_ev_params_t p = {};
    p.matched_new_ap = switched;
    p.has_ssid       = (s_active_cred.ssid[0] != '\0');
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_SCAN_DONE, &p);
    xSemaphoreGive(s_wifi_mutex);

    if (switched) {
        ESP_LOGI(TAG, "Auto-roam matched remembered AP '%s' (%d dBm)", matched_ssid, matched_rssi);
    }
    execute_actions(res);
    vTaskDelete(NULL);
}

esp_err_t oe_wifi_init(const oe_wifi_init_cfg_t *cfg) {
    if (s_fsm.state != OE_WIFI_ST_UNINIT) {
        return ESP_OK;
    }

    s_wifi_mutex = xSemaphoreCreateMutex();
    if (!s_wifi_mutex) return ESP_ERR_NO_MEM;
    oe_wifi_fsm_init(&s_fsm);

    const char *ntp0 = "pool.ntp.org";
    const char *ntp1 = "time.google.com";
    if (cfg) {
        if (cfg->rf.max_tx_power_qdbm > 0) {
            s_rf_cfg = cfg->rf;
        }
        if (cfg->initial_ssid && cfg->initial_ssid[0]) {
            strlcpy(s_active_cred.ssid, cfg->initial_ssid, sizeof(s_active_cred.ssid));
        }
        if (cfg->initial_pass && cfg->initial_pass[0]) {
            strlcpy(s_active_cred.pass, cfg->initial_pass, sizeof(s_active_cred.pass));
        }
        if (s_active_cred.ssid[0] && s_active_cred.pass[0]) {
            remember_locked(s_active_cred.ssid, s_active_cred.pass);
        }
        if (cfg->ntp_server_0 && cfg->ntp_server_0[0]) ntp0 = cfg->ntp_server_0;
        if (cfg->ntp_server_1 && cfg->ntp_server_1[0]) ntp1 = cfg->ntp_server_1;
        s_on_status    = cfg->on_status;
        s_on_scan_done = cfg->on_scan_done;
        s_on_time_sync = cfg->on_time_sync;
        s_user_ctx     = cfg->user_ctx;
    }

    // Code Review P1-5: a reusable library must never abort(). Every step propagates its error
    // and rolls back what it created, leaving the FSM in UNINIT so init can be retried.
    esp_err_t err = ESP_OK;
    esp_netif_t *sta_netif = NULL;
    bool wifi_inited = false;
    esp_event_handler_instance_t h_wifi = NULL, h_ip = NULL;

    const esp_timer_create_args_t backoff_args = {
        .callback = &backoff_timer_cb, .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK, .name = "oe_wifi_boff",
        .skip_unhandled_events = true,
    };
    const esp_timer_create_args_t sleep_args = {
        .callback = &enter_wifi_sleep_cb, .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK, .name = "oe_wifi_slp",
        .skip_unhandled_events = true,
    };
    const esp_timer_create_args_t wake_args = {
        .callback = &wakeup_wifi_cb, .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK, .name = "oe_wifi_wake",
        .skip_unhandled_events = true,
    };
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();

    if ((err = esp_timer_create(&backoff_args, &s_backoff_timer)) != ESP_OK) goto fail;
    if ((err = esp_timer_create(&sleep_args, &s_sleep_hold_timer)) != ESP_OK) goto fail;
    if ((err = esp_timer_create(&wake_args, &s_wakeup_timer)) != ESP_OK) goto fail;

    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) goto fail;
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) goto fail;
    sta_netif = esp_netif_create_default_wifi_sta();
    if (!sta_netif) { err = ESP_ERR_NO_MEM; goto fail; }

    if ((err = esp_wifi_init(&wcfg)) != ESP_OK) goto fail;
    wifi_inited = true;
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) goto fail;
    if ((err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                   &wifi_event_handler, NULL, &h_wifi)) != ESP_OK) goto fail;
    if ((err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                   &wifi_event_handler, NULL, &h_ip)) != ESP_OK) goto fail;

    {
        esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
        esp_sntp_setservername(0, ntp0);
        esp_sntp_setservername(1, ntp1);
        esp_sntp_set_time_sync_notification_cb(sntp_sync_cb);
        esp_sntp_init();

        xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
        oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_INIT_OK, NULL);
        xSemaphoreGive(s_wifi_mutex);

        execute_actions(res);
        return ESP_OK;
    }

fail:
    ESP_LOGE(TAG, "oe_wifi_init failed: %s (rolled back)", esp_err_to_name(err));
    if (h_ip) esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, h_ip);
    if (h_wifi) esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, h_wifi);
    if (wifi_inited) esp_wifi_deinit();
    if (sta_netif) esp_netif_destroy_default_wifi(sta_netif);
    if (s_wakeup_timer)     { esp_timer_delete(s_wakeup_timer);     s_wakeup_timer = NULL; }
    if (s_sleep_hold_timer) { esp_timer_delete(s_sleep_hold_timer); s_sleep_hold_timer = NULL; }
    if (s_backoff_timer)    { esp_timer_delete(s_backoff_timer);    s_backoff_timer = NULL; }
    vSemaphoreDelete(s_wifi_mutex);
    s_wifi_mutex = NULL;
    s_fsm.state  = OE_WIFI_ST_UNINIT;
    return err;
}

void oe_wifi_remember_network(const char *ssid, const char *pass) {
    if (!s_wifi_mutex) return;
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    remember_locked(ssid, pass);
    xSemaphoreGive(s_wifi_mutex);
}

void oe_wifi_connect_credentials(const char *ssid, const char *pass) {
    if (!s_wifi_mutex || !ssid) return;
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    strlcpy(s_active_cred.ssid, ssid, sizeof(s_active_cred.ssid));
    strlcpy(s_active_cred.pass, pass ? pass : "", sizeof(s_active_cred.pass));
    remember_locked(s_active_cred.ssid, s_active_cred.pass);
    bool was_sleeping = oe_wifi_fsm_is_sleeping(&s_fsm) && !s_waking;
    if (was_sleeping) s_waking = true;
    wifi_config_t wc;
    populate_sta_config_locked(&wc);
    xSemaphoreGive(s_wifi_mutex);

    bool start_ok = true;
    if (was_sleeping) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_set_config(WIFI_IF_STA, &wc);
        start_ok = (esp_wifi_start() == ESP_OK);
    }
    memset(&wc, 0, sizeof(wc));

    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    if (was_sleeping) s_waking = false;
    oe_wifi_ev_params_t p = {};
    p.wake_start_ok = start_ok;
    p.has_ssid      = (s_active_cred.ssid[0] != '\0');
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_MANUAL_RECONNECT, &p);
    xSemaphoreGive(s_wifi_mutex);

    execute_actions(res);
    notify_status_unlocked();
}

void oe_wifi_wake(void) {
    if (!s_wifi_mutex) return;
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    // Code Review P0-3: atomically claim the wake so concurrent callers (wake timer +
    // USB power poll + manual reconnect) never double-call esp_wifi_start().
    if (!oe_wifi_fsm_is_sleeping(&s_fsm) || s_waking) {
        xSemaphoreGive(s_wifi_mutex);
        return;
    }
    s_waking = true;
    wifi_config_t wc;
    populate_sta_config_locked(&wc);
    xSemaphoreGive(s_wifi_mutex);

    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    memset(&wc, 0, sizeof(wc));
    esp_err_t err = esp_wifi_start();

    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(
        &s_fsm, (err == ESP_OK) ? OE_WIFI_EV_WAKE_OK : OE_WIFI_EV_WAKE_FAIL, NULL);
    if (err == ESP_OK) {
        strlcpy(s_ip_str, "Connecting...", sizeof(s_ip_str));
    }
    s_waking = false;
    xSemaphoreGive(s_wifi_mutex);

    execute_actions(res);
    notify_status_unlocked();
}

bool oe_wifi_start_manual_scan(void) {
    if (!s_wifi_mutex) return false;
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_USER_SCAN, NULL);
    xSemaphoreGive(s_wifi_mutex);

    execute_actions(res);
    return (res.actions & OE_WIFI_ACT_SPAWN_MANUAL_SCAN) != 0;
}

void oe_wifi_poll_power_and_rssi(bool ext_power_active) {
    if (!s_wifi_mutex) return;

    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    s_ext_power = ext_power_active;
    oe_wifi_state_t st = s_fsm.state;
    bool synced = s_ntp_synced;
    xSemaphoreGive(s_wifi_mutex);

    if (ext_power_active) {
        if (s_sleep_hold_timer) esp_timer_stop(s_sleep_hold_timer);
        if (st == OE_WIFI_ST_STOPPED_SLEEP) {
            oe_wifi_wake();
            return;
        }
    } else if (synced && st == OE_WIFI_ST_CONNECTED) {
        if (s_sleep_hold_timer && !esp_timer_is_active(s_sleep_hold_timer)) {
            esp_timer_start_once(s_sleep_hold_timer, WIFI_SLEEP_HOLD_AFTER_SYNC_US);
        }
    }

    if (st == OE_WIFI_ST_CONNECTED) {
        wifi_ap_record_t ap_info;
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
            s_rssi = ap_info.rssi;
            xSemaphoreGive(s_wifi_mutex);
        }
    }
}

void oe_wifi_get_status(oe_wifi_status_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_wifi_mutex) {
        out->state = OE_WIFI_ST_UNINIT;
        strlcpy(out->ip_str, "Uninit", sizeof(out->ip_str));
        return;
    }
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    out->state      = s_fsm.state;
    out->connected  = oe_wifi_fsm_is_connected(&s_fsm);
    out->sleeping   = oe_wifi_fsm_is_sleeping(&s_fsm);
    out->ntp_synced = s_ntp_synced;
    out->rssi       = s_rssi;
    strlcpy(out->ip_str, s_ip_str, sizeof(out->ip_str));
    strlcpy(out->active_ssid, s_active_cred.ssid, sizeof(out->active_ssid));
    xSemaphoreGive(s_wifi_mutex);
}

// ============================================================================
// Power-Save, Explicit Sleep/Disconnect, SoftAP & ESP-NOW
// ============================================================================
static oe_wifi_ps_mode_t       s_ps_mode     = OE_WIFI_PS_MIN_MODEM;
static esp_netif_t            *s_ap_netif    = NULL;
static bool                    s_ap_active   = false;
static bool                    s_espnow_init = false;
static oe_wifi_espnow_rx_cb_t  s_espnow_cb   = NULL;
static void                   *s_espnow_ctx  = NULL;

esp_err_t oe_wifi_set_ps_mode(oe_wifi_ps_mode_t mode) {
    if (!s_wifi_mutex || s_fsm.state == OE_WIFI_ST_UNINIT) return ESP_ERR_INVALID_STATE;
#if CONFIG_ESP_COEX_SW_COEXIST_ENABLE
    if (mode == OE_WIFI_PS_NONE) {
        ESP_LOGW(TAG, "WIFI_PS_NONE disallowed when SW BLE/Wi-Fi coexistence is enabled");
        return ESP_ERR_NOT_SUPPORTED;
    }
#endif
    wifi_ps_type_t ps = WIFI_PS_MIN_MODEM;
    if (mode == OE_WIFI_PS_NONE)           ps = WIFI_PS_NONE;
    else if (mode == OE_WIFI_PS_MAX_MODEM) ps = WIFI_PS_MAX_MODEM;
    else if (mode != OE_WIFI_PS_MIN_MODEM) return ESP_ERR_INVALID_ARG;
    esp_err_t err = esp_wifi_set_ps(ps);
    if (err == ESP_OK) s_ps_mode = mode;
    return err;
}

oe_wifi_ps_mode_t oe_wifi_get_ps_mode(void) { return s_ps_mode; }

esp_err_t oe_wifi_disconnect(void) {
    if (!s_wifi_mutex || s_fsm.state == OE_WIFI_ST_UNINIT) return ESP_ERR_INVALID_STATE;
    return esp_wifi_disconnect();
}

esp_err_t oe_wifi_sleep_now(void) {
    if (!s_wifi_mutex || s_fsm.state == OE_WIFI_ST_UNINIT) return ESP_ERR_INVALID_STATE;
    if (s_espnow_init) (void)oe_wifi_espnow_deinit();
    s_ap_active = false;
    xSemaphoreTake(s_wifi_mutex, portMAX_DELAY);
    oe_wifi_ev_params_t p = {};
    p.ext_power = false; // Force sleep transition
    oe_wifi_step_result_t res = oe_wifi_fsm_handle(&s_fsm, OE_WIFI_EV_SLEEP_TIMER, &p);
    if (res.actions & OE_WIFI_ACT_STOP_RADIO) {
        strlcpy(s_ip_str, "Sleeping", sizeof(s_ip_str));
        s_rssi = -100;
    }
    xSemaphoreGive(s_wifi_mutex);
    execute_actions(res);
    notify_status_unlocked();
    return ESP_OK;
}

esp_err_t oe_wifi_softap_start(const char *ssid, const char *pass, uint8_t channel) {
    if (!oe_wifi_validate_softap(ssid, pass, channel)) return ESP_ERR_INVALID_ARG;
    if (!s_wifi_mutex || s_fsm.state == OE_WIFI_ST_UNINIT || oe_wifi_fsm_is_sleeping(&s_fsm)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_ap_netif) {
        s_ap_netif = esp_netif_create_default_wifi_ap();
        if (!s_ap_netif) return ESP_ERR_NO_MEM;
    }
    wifi_config_t ap = {};
    strlcpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len        = (uint8_t)strlen(ssid);
    ap.ap.channel         = channel;
    ap.ap.max_connection  = 4;
    ap.ap.beacon_interval = 100;
    ap.ap.pmf_cfg.capable  = false;
    ap.ap.pmf_cfg.required = false;
    if (pass && pass[0] != '\0') {
        strlcpy((char *)ap.ap.password, pass, sizeof(ap.ap.password));
        ap.ap.authmode = WIFI_AUTH_WPA_WPA2_PSK;
    } else {
        ap.ap.authmode = WIFI_AUTH_OPEN;
    }
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    memset(&ap, 0, sizeof(ap));
    if (err == ESP_OK) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
        (void)esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20);
#else
        (void)esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20);
#endif
        s_ap_active = true;
        ESP_LOGI(TAG, "SoftAP active: '%s' ch=%u", ssid, (unsigned)channel);
    } else {
        ESP_LOGW(TAG, "SoftAP start failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t oe_wifi_softap_stop(void) {
    if (!s_wifi_mutex || s_fsm.state == OE_WIFI_ST_UNINIT) return ESP_ERR_INVALID_STATE;
    if (!s_ap_active) return ESP_OK;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) s_ap_active = false;
    return err;
}

bool oe_wifi_softap_is_active(void) { return s_ap_active; }

int oe_wifi_softap_client_count(void) {
    if (!s_ap_active) return 0;
    wifi_sta_list_t list = {};
    if (esp_wifi_ap_get_sta_list(&list) != ESP_OK) return 0;
    return list.num;
}

static void espnow_recv_trampoline(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
    if (!info || !data || len <= 0) return;
    oe_wifi_espnow_rx_cb_t cb = s_espnow_cb;
    void *ctx = s_espnow_ctx;
    if (cb) cb(info->src_addr, data, (size_t)len, ctx);
}

esp_err_t oe_wifi_espnow_init(oe_wifi_espnow_rx_cb_t rx_cb, void *ctx) {
    if (!s_wifi_mutex || s_fsm.state == OE_WIFI_ST_UNINIT || oe_wifi_fsm_is_sleeping(&s_fsm)) {
        return ESP_ERR_INVALID_STATE;
    }
    s_espnow_cb  = rx_cb;
    s_espnow_ctx = ctx;
    if (s_espnow_init) return ESP_OK;
    esp_err_t err = esp_now_init();
    if (err != ESP_OK) return err;
    err = esp_now_register_recv_cb(espnow_recv_trampoline);
    if (err != ESP_OK) {
        esp_now_deinit();
        return err;
    }
    // Pre-register broadcast peer so oe_wifi_espnow_send(NULL, ...) works out of the box
    static const uint8_t k_bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, k_bcast, 6);
    peer.ifidx = WIFI_IF_STA;
    if (!esp_now_is_peer_exist(k_bcast)) {
        (void)esp_now_add_peer(&peer);
    }
    s_espnow_init = true;
    return ESP_OK;
}

esp_err_t oe_wifi_espnow_send(const uint8_t *peer_mac_or_null, const void *data, size_t len) {
    if (!data || !oe_wifi_espnow_payload_ok(len)) return ESP_ERR_INVALID_ARG;
    if (!s_espnow_init) return ESP_ERR_INVALID_STATE;
    static const uint8_t k_bcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    const uint8_t *dst = peer_mac_or_null ? peer_mac_or_null : k_bcast;
    if (!esp_now_is_peer_exist(dst)) {
        esp_now_peer_info_t peer = {};
        memcpy(peer.peer_addr, dst, 6);
        peer.ifidx = WIFI_IF_STA;
        esp_err_t err = esp_now_add_peer(&peer);
        if (err != ESP_OK) return err;
    }
    return esp_now_send(dst, (const uint8_t *)data, len);
}

esp_err_t oe_wifi_espnow_deinit(void) {
    if (!s_espnow_init) return ESP_OK;
    esp_now_unregister_recv_cb();
    esp_err_t err = esp_now_deinit();
    s_espnow_init = false;
    s_espnow_cb   = NULL;
    s_espnow_ctx  = NULL;
    return err;
}

bool oe_wifi_espnow_is_active(void) { return s_espnow_init; }
