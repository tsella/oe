// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_sec.h"

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_flash_encrypt.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "nvs_sec_provider.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <string.h>

static const char *TAG = "oe_sec";

#ifndef CONFIG_OE_SEC_PARTITION_LABEL
#define CONFIG_OE_SEC_PARTITION_LABEL "oe_sec"
#endif

#ifndef CONFIG_OE_SEC_HMAC_KEY_ID
#define CONFIG_OE_SEC_HMAC_KEY_ID 0
#endif

static oe_sec_fsm_t      s_fsm = {};
static StaticSemaphore_t s_mutex_buf;
static SemaphoreHandle_t s_mutex = nullptr;
static portMUX_TYPE      s_init_mux = portMUX_INITIALIZER_UNLOCKED;

#if defined(CONFIG_NVS_ENCRYPTION)
static nvs_sec_scheme_t *s_scheme_handle = nullptr;
#endif

static void ensure_mutex(void) {
    if (s_mutex) return;
    portENTER_CRITICAL(&s_init_mux);
    if (!s_mutex) {
        s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_buf);
    }
    portEXIT_CRITICAL(&s_init_mux);
}

static bool lock_store(void) {
    ensure_mutex();
    return s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(500)) == pdTRUE;
}

static void unlock_store(void) {
    if (s_mutex) xSemaphoreGive(s_mutex);
}

#if defined(CONFIG_NVS_ENCRYPTION)
static oe_sec_scheme_t active_compiled_scheme(void) {
#if defined(CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC) && SOC_HMAC_SUPPORTED
    return OE_SEC_SCHEME_HMAC_EFUSE;
#elif defined(CONFIG_NVS_SEC_KEY_PROTECT_USING_FLASH_ENC)
    return OE_SEC_SCHEME_FLASH_ENC;
#else
    return OE_SEC_SCHEME_NONE;
#endif
}

static esp_err_t register_scheme_locked(oe_sec_scheme_t scheme) {
    if (s_scheme_handle) return ESP_OK;

    if (scheme == OE_SEC_SCHEME_HMAC_EFUSE) {
#if defined(CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC) && SOC_HMAC_SUPPORTED
        nvs_sec_config_hmac_t cfg = {};
        cfg.hmac_key_id = (hmac_key_id_t)CONFIG_OE_SEC_HMAC_KEY_ID;
        return nvs_sec_provider_register_hmac(&cfg, &s_scheme_handle);
#else
        return ESP_ERR_NOT_SUPPORTED;
#endif
    }

    if (scheme == OE_SEC_SCHEME_FLASH_ENC) {
#if defined(CONFIG_NVS_SEC_KEY_PROTECT_USING_FLASH_ENC)
        if (!esp_flash_encryption_enabled()) {
            ESP_LOGE(TAG, "Refusing Flash-Encryption NVS scheme: Flash Encryption is NOT active");
            return ESP_ERR_NOT_SUPPORTED;
        }
        nvs_sec_config_flash_enc_t cfg = NVS_SEC_PROVIDER_CFG_FLASH_ENC_DEFAULT();
        if (!cfg.nvs_keys_part) {
            ESP_LOGE(TAG, "Partition with subtype 'nvs_keys' not found");
            return ESP_ERR_NOT_FOUND;
        }
        return nvs_sec_provider_register_flash_enc(&cfg, &s_scheme_handle);
#else
        return ESP_ERR_NOT_SUPPORTED;
#endif
    }

    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t mount_encrypted_partition_locked(const char *part_label, nvs_sec_cfg_t *cfg) {
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, part_label);
    if (!part) {
        ESP_LOGE(TAG, "Encrypted NVS partition '%s' not found in partition table", part_label);
        return ESP_ERR_NOT_FOUND;
    }

    (void)nvs_flash_deinit_partition(part_label);
    esp_err_t err = nvs_flash_secure_init_partition(part_label, cfg);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Partition '%s' unformatted/version mismatch; erasing and re-mounting encrypted", part_label);
        err = nvs_flash_erase_partition(part_label);
        if (err == ESP_OK) {
            err = nvs_flash_secure_init_partition(part_label, cfg);
        }
    }
    return err;
}
#endif // CONFIG_NVS_ENCRYPTION

esp_err_t oe_sec_init(void) {
    if (!oe_sec_valid_partition_label(CONFIG_OE_SEC_PARTITION_LABEL) ||
        strcmp(CONFIG_OE_SEC_PARTITION_LABEL, NVS_DEFAULT_PART_NAME) == 0) {
        ESP_LOGE(TAG, "Refusing dedicated encrypted store on invalid/default partition '%s'",
                 CONFIG_OE_SEC_PARTITION_LABEL);
        return ESP_ERR_INVALID_ARG;
    }

    if (!lock_store()) return ESP_ERR_TIMEOUT;

    if (s_fsm.state == OE_SEC_ST_READY) {
        unlock_store();
        return ESP_OK;
    }

    const bool flash_enc_active  = esp_flash_encryption_enabled();

#if !defined(CONFIG_NVS_ENCRYPTION)
    oe_sec_fsm_on_init(&s_fsm, false, OE_SEC_SCHEME_NONE, flash_enc_active, false, false);
    ESP_LOGW(TAG, "Encrypted store unavailable: CONFIG_NVS_ENCRYPTION is disabled (fail-closed; never plaintext)");
    unlock_store();
    return ESP_ERR_NOT_SUPPORTED;
#else
    const oe_sec_scheme_t scheme = active_compiled_scheme();
    if (scheme == OE_SEC_SCHEME_NONE ||
        (scheme == OE_SEC_SCHEME_FLASH_ENC && !flash_enc_active)) {
        oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, false, false);
        ESP_LOGE(TAG, "Encrypted store unavailable: invalid/inactive hardware encryption scheme");
        unlock_store();
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t err = register_scheme_locked(scheme);
    if (err != ESP_OK) {
        oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, false, false);
        unlock_store();
        return err;
    }

    nvs_sec_cfg_t sec_cfg = {};
    err = nvs_flash_read_security_cfg_v2(s_scheme_handle, &sec_cfg);
    if (err != ESP_OK) {
        oe_sec_zeroize(&sec_cfg, sizeof(sec_cfg));
        oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, false, false);
        ESP_LOGW(TAG, "Hardware NVS key not provisioned (err=0x%x); call oe_sec_provision() or burn eFuse HMAC_UP", err);
        unlock_store();
        return ESP_ERR_INVALID_STATE;
    }

    err = mount_encrypted_partition_locked(CONFIG_OE_SEC_PARTITION_LABEL, &sec_cfg);
    oe_sec_zeroize(&sec_cfg, sizeof(sec_cfg));

    if (err != ESP_OK) {
        oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, true, false);
        ESP_LOGE(TAG, "Failed to mount encrypted partition '%s': %s", CONFIG_OE_SEC_PARTITION_LABEL, esp_err_to_name(err));
        unlock_store();
        return err;
    }

    oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, true, true);
    ESP_LOGI(TAG, "Encrypted store ready: partition='%s' scheme=%s",
             CONFIG_OE_SEC_PARTITION_LABEL,
             scheme == OE_SEC_SCHEME_HMAC_EFUSE ? "HMAC-eFuse" : "Flash-Enc");
    unlock_store();
    return ESP_OK;
#endif
}

esp_err_t oe_sec_provision(uint32_t confirm_magic) {
    if (!oe_sec_valid_partition_label(CONFIG_OE_SEC_PARTITION_LABEL) ||
        strcmp(CONFIG_OE_SEC_PARTITION_LABEL, NVS_DEFAULT_PART_NAME) == 0) {
        ESP_LOGE(TAG, "Refusing provisioning on invalid/default partition '%s'",
                 CONFIG_OE_SEC_PARTITION_LABEL);
        return ESP_ERR_INVALID_ARG;
    }

    if (!lock_store()) return ESP_ERR_TIMEOUT;

    const bool flash_enc_active  = esp_flash_encryption_enabled();

#if !defined(CONFIG_NVS_ENCRYPTION)
    (void)confirm_magic;
    oe_sec_fsm_on_init(&s_fsm, false, OE_SEC_SCHEME_NONE, flash_enc_active, false, false);
    unlock_store();
    return ESP_ERR_NOT_SUPPORTED;
#else
    const oe_sec_scheme_t scheme = active_compiled_scheme();
    if (!oe_sec_fsm_can_provision(&s_fsm, confirm_magic, true, scheme, flash_enc_active)) {
        unlock_store();
        return (s_fsm.state == OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
    }

    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS,
                                 CONFIG_OE_SEC_PARTITION_LABEL) == nullptr) {
        ESP_LOGE(TAG, "Refusing key provisioning: partition '%s' not found in partition table",
                 CONFIG_OE_SEC_PARTITION_LABEL);
        unlock_store();
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = register_scheme_locked(scheme);
    if (err != ESP_OK) {
        unlock_store();
        return err;
    }

    nvs_sec_cfg_t sec_cfg = {};
    err = nvs_flash_read_security_cfg_v2(s_scheme_handle, &sec_cfg);
    if (err != ESP_OK) {
        err = nvs_flash_generate_keys_v2(s_scheme_handle, &sec_cfg);
        if (err != ESP_OK) {
            oe_sec_zeroize(&sec_cfg, sizeof(sec_cfg));
            oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, false, false);
            ESP_LOGE(TAG, "Hardware key provisioning failed: 0x%x (%s)", err, esp_err_to_name(err));
            unlock_store();
            return err;
        }
    }

    err = mount_encrypted_partition_locked(CONFIG_OE_SEC_PARTITION_LABEL, &sec_cfg);
    oe_sec_zeroize(&sec_cfg, sizeof(sec_cfg));

    if (err != ESP_OK) {
        oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, true, false);
        unlock_store();
        return err;
    }

    oe_sec_fsm_on_init(&s_fsm, true, scheme, flash_enc_active, true, true);
    ESP_LOGI(TAG, "Hardware key provisioned and encrypted store mounted ('%s')", CONFIG_OE_SEC_PARTITION_LABEL);
    unlock_store();
    return ESP_OK;
#endif
}

esp_err_t oe_sec_init_default_nvs(void) {
    if (!lock_store()) return ESP_ERR_TIMEOUT;

#if !defined(CONFIG_NVS_ENCRYPTION)
    s_fsm.denied_ops++;
    unlock_store();
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (s_fsm.state != OE_SEC_ST_READY || !s_scheme_handle) {
        s_fsm.denied_ops++;
        unlock_store();
        return ESP_ERR_INVALID_STATE;
    }
    if (s_fsm.default_nvs_encrypted) {
        unlock_store();
        return ESP_OK;
    }

    nvs_sec_cfg_t sec_cfg = {};
    esp_err_t err = nvs_flash_read_security_cfg_v2(s_scheme_handle, &sec_cfg);
    if (err == ESP_OK) {
        err = mount_encrypted_partition_locked(NVS_DEFAULT_PART_NAME, &sec_cfg);
    }
    oe_sec_zeroize(&sec_cfg, sizeof(sec_cfg));

    if (err == ESP_OK) {
        s_fsm.default_nvs_encrypted = true;
        ESP_LOGI(TAG, "Default NVS partition '%s' mounted encrypted", NVS_DEFAULT_PART_NAME);
    }
    unlock_store();
    return err;
#endif
}

esp_err_t oe_sec_deinit(void) {
    if (!lock_store()) return ESP_ERR_TIMEOUT;

    if (s_fsm.state == OE_SEC_ST_READY) {
        nvs_flash_deinit_partition(CONFIG_OE_SEC_PARTITION_LABEL);
    }
#if defined(CONFIG_NVS_ENCRYPTION)
    if (s_scheme_handle) {
        nvs_sec_provider_deregister(s_scheme_handle);
        s_scheme_handle = nullptr;
    }
#endif
    oe_sec_fsm_reset(&s_fsm);
    unlock_store();
    return ESP_OK;
}

bool oe_sec_is_ready(void) {
    if (!lock_store()) return false;
    bool ready = (s_fsm.state == OE_SEC_ST_READY);
    unlock_store();
    return ready;
}

esp_err_t oe_sec_get_status(oe_sec_status_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    if (!lock_store()) return ESP_ERR_TIMEOUT;
    out->state                 = s_fsm.state;
    out->scheme                = s_fsm.scheme;
    out->partition_label       = CONFIG_OE_SEC_PARTITION_LABEL;
    out->default_nvs_encrypted = s_fsm.default_nvs_encrypted;
    out->read_ops              = s_fsm.read_ops;
    out->write_ops             = s_fsm.write_ops;
    out->erase_ops             = s_fsm.erase_ops;
    out->denied_ops            = s_fsm.denied_ops;
    unlock_store();
    return ESP_OK;
}

static esp_err_t open_ns_locked(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out_handle) {
    return nvs_open_from_partition(CONFIG_OE_SEC_PARTITION_LABEL, ns, mode, out_handle);
}

esp_err_t oe_sec_set_blob(const char *ns, const char *key, const void *data, size_t len) {
    if (!data && len > 0) return ESP_ERR_INVALID_ARG;
    if (!lock_store()) return ESP_ERR_TIMEOUT;
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, key, true)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, key, data, len);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err == ESP_OK) s_fsm.write_ops++;
    unlock_store();
    return err;
}

esp_err_t oe_sec_get_blob(const char *ns, const char *key, void *dst, size_t *inout_len) {
    if (!inout_len) return ESP_ERR_INVALID_ARG;
    const size_t cap = *inout_len;
    if (!lock_store()) {
        if (dst != nullptr && cap > 0) oe_sec_zeroize(dst, cap);
        return ESP_ERR_TIMEOUT;
    }
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, key, true)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        if (dst != nullptr && cap > 0) oe_sec_zeroize(dst, cap);
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_blob(h, key, dst, inout_len);
        nvs_close(h);
    }
    if (err == ESP_OK) {
        s_fsm.read_ops++;
    } else if (dst != nullptr && cap > 0) {
        oe_sec_zeroize(dst, cap);
    }
    unlock_store();
    return err;
}

esp_err_t oe_sec_set_str(const char *ns, const char *key, const char *value) {
    if (!value) return ESP_ERR_INVALID_ARG;
    if (!lock_store()) return ESP_ERR_TIMEOUT;
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, key, true)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, key, value);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err == ESP_OK) s_fsm.write_ops++;
    unlock_store();
    return err;
}

esp_err_t oe_sec_get_str(const char *ns, const char *key, char *dst, size_t *inout_len) {
    if (!inout_len) return ESP_ERR_INVALID_ARG;
    const size_t cap = *inout_len;
    if (!lock_store()) {
        if (dst != nullptr && cap > 0) oe_sec_zeroize(dst, cap);
        return ESP_ERR_TIMEOUT;
    }
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, key, true)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        if (dst != nullptr && cap > 0) oe_sec_zeroize(dst, cap);
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_str(h, key, dst, inout_len);
        nvs_close(h);
    }
    if (err == ESP_OK) {
        s_fsm.read_ops++;
    } else if (dst != nullptr && cap > 0) {
        oe_sec_zeroize(dst, cap);
    }
    unlock_store();
    return err;
}

esp_err_t oe_sec_set_u32(const char *ns, const char *key, uint32_t value) {
    if (!lock_store()) return ESP_ERR_TIMEOUT;
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, key, true)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u32(h, key, value);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err == ESP_OK) s_fsm.write_ops++;
    unlock_store();
    return err;
}

esp_err_t oe_sec_get_u32(const char *ns, const char *key, uint32_t *out_value) {
    if (!out_value) return ESP_ERR_INVALID_ARG;
    if (!lock_store()) return ESP_ERR_TIMEOUT;
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, key, true)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_u32(h, key, out_value);
        nvs_close(h);
    }
    if (err == ESP_OK) s_fsm.read_ops++;
    unlock_store();
    return err;
}

esp_err_t oe_sec_erase_key(const char *ns, const char *key) {
    if (!lock_store()) return ESP_ERR_TIMEOUT;
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, key, true)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_key(h, key);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err == ESP_OK) s_fsm.erase_ops++;
    unlock_store();
    return err;
}

esp_err_t oe_sec_erase_namespace(const char *ns) {
    if (!lock_store()) return ESP_ERR_TIMEOUT;
    if (!oe_sec_fsm_allow_io(&s_fsm, ns, nullptr, false)) {
        esp_err_t ret = (s_fsm.state != OE_SEC_ST_READY) ? ESP_ERR_INVALID_STATE : ESP_ERR_INVALID_ARG;
        unlock_store();
        return ret;
    }

    nvs_handle_t h = 0;
    esp_err_t err = open_ns_locked(ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_all(h);
        if (err == ESP_OK) err = nvs_commit(h);
        nvs_close(h);
    }
    if (err == ESP_OK) s_fsm.erase_ops++;
    unlock_store();
    return err;
}

esp_err_t oe_sec_wipe_all(void) {
    if (!lock_store()) return ESP_ERR_TIMEOUT;

#if !defined(CONFIG_NVS_ENCRYPTION)
    s_fsm.denied_ops++;
    unlock_store();
    return ESP_ERR_NOT_SUPPORTED;
#else
    if (s_fsm.state != OE_SEC_ST_READY || !s_scheme_handle) {
        s_fsm.denied_ops++;
        unlock_store();
        return ESP_ERR_INVALID_STATE;
    }

    nvs_flash_deinit_partition(CONFIG_OE_SEC_PARTITION_LABEL);
    esp_err_t err = nvs_flash_erase_partition(CONFIG_OE_SEC_PARTITION_LABEL);
    if (err == ESP_OK) {
        nvs_sec_cfg_t sec_cfg = {};
        err = nvs_flash_read_security_cfg_v2(s_scheme_handle, &sec_cfg);
        if (err == ESP_OK) {
            err = nvs_flash_secure_init_partition(CONFIG_OE_SEC_PARTITION_LABEL, &sec_cfg);
        }
        oe_sec_zeroize(&sec_cfg, sizeof(sec_cfg));
    }
    if (err == ESP_OK) {
        s_fsm.erase_ops++;
    } else {
        s_fsm.state = OE_SEC_ST_FAULT;
    }
    unlock_store();
    return err;
#endif
}
