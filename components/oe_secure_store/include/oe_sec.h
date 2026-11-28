// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
//
// oe_secure_store — Hardware-backed encrypted key-value secret store for ESP-IDF.
//
// STRICT NEVER-PLAINTEXT GUARANTEE:
//   - Backed exclusively by AES-XTS-256 Encrypted NVS (nvs_sec_provider).
//   - Supports both ESP32-S3 hardware schemes via Kconfig:
//       1) HMAC peripheral (CONFIG_NVS_SEC_KEY_PROTECT_USING_HMAC):
//          Derives XTS keys in hardware from an eFuse HMAC_UP key block.
//          Works WITHOUT full Flash Encryption lock-down.
//       2) Flash Encryption (CONFIG_NVS_SEC_KEY_PROTECT_USING_FLASH_ENC):
//          Protects an encrypted nvs_keys partition with hardware Flash Encryption.
//   - If CONFIG_NVS_ENCRYPTION is disabled, or if hardware keys are not yet
//     provisioned, oe_sec_init() FAILS CLOSED and NEVER falls back to plaintext.
//   - oe_sec_init() NEVER auto-burns eFuses. To provision a fresh unit, either
//     burn the HMAC key externally (espefuse.py) or call oe_sec_provision()
//     with OE_SEC_PROVISION_CONFIRM_MAGIC.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "oe_sec_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    oe_sec_state_t  state;
    oe_sec_scheme_t scheme;
    const char     *partition_label;
    bool            default_nvs_encrypted;
    uint32_t        read_ops;
    uint32_t        write_ops;
    uint32_t        erase_ops;
    uint32_t        denied_ops;
} oe_sec_status_t;

// Initialize the dedicated encrypted NVS partition (default "oe_sec").
// Never falls back to plaintext and never auto-burns eFuses.
// Returns:
//   ESP_OK                — encrypted partition mounted and ready
//   ESP_ERR_NOT_SUPPORTED — built without CONFIG_NVS_ENCRYPTION (or Flash Enc inactive)
//   ESP_ERR_INVALID_STATE — hardware key not provisioned yet (call oe_sec_provision)
//   ESP_ERR_NOT_FOUND     — partition not found in partition table
esp_err_t oe_sec_init(void);

// Explicitly provision hardware keys (burns eFuse HMAC_UP block in HMAC mode, or
// generates encrypted nvs_keys in Flash-Encryption mode) and mounts the store.
// Must pass confirm_magic == OE_SEC_PROVISION_CONFIRM_MAGIC.
// WARNING: Burning an eFuse key block is permanent / one-time programmable.
esp_err_t oe_sec_provision(uint32_t confirm_magic);

// Optionally mount the default "nvs" partition (used by Wi-Fi / NimBLE) using
// the exact same hardware-backed encryption keys. Fails closed if store is not READY.
esp_err_t oe_sec_init_default_nvs(void);

// Deinitialize and unmount the encrypted partition (zeroizes transient key material).
esp_err_t oe_sec_deinit(void);

// True iff encrypted store is mounted and ready for secret I/O.
bool oe_sec_is_ready(void);

// Copy current FSM state and counters into *out.
esp_err_t oe_sec_get_status(oe_sec_status_t *out);

// Encrypted secret read/write/erase APIs (all fail closed unless READY).
// All writes call nvs_commit() atomically before returning.
esp_err_t oe_sec_set_blob(const char *ns, const char *key, const void *data, size_t len);
esp_err_t oe_sec_get_blob(const char *ns, const char *key, void *dst, size_t *inout_len);

esp_err_t oe_sec_set_str(const char *ns, const char *key, const char *value);
esp_err_t oe_sec_get_str(const char *ns, const char *key, char *dst, size_t *inout_len);

esp_err_t oe_sec_set_u32(const char *ns, const char *key, uint32_t value);
esp_err_t oe_sec_get_u32(const char *ns, const char *key, uint32_t *out_value);

esp_err_t oe_sec_erase_key(const char *ns, const char *key);
esp_err_t oe_sec_erase_namespace(const char *ns);

// Factory-reset: erases the entire encrypted partition and re-mounts it encrypted.
esp_err_t oe_sec_wipe_all(void);

#ifdef __cplusplus
}
#endif
