// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
//
// SM-18: Secure Store Lifecycle FSM (pure C/C++, host-testable, zero ESP-IDF deps)
//
// Invariants:
//   INV-SEC1 (Never Plaintext): Transitions to READY are ONLY permitted when
//            hw_enc_compiled == true AND scheme != OE_SEC_SCHEME_NONE AND
//            key_ready == true. If encryption is disabled at build time, the
//            store stays UNAVAILABLE forever.
//   INV-SEC2 (No Surprise eFuse Burn): Normal init never provisions keys. If
//            hardware keys are absent, the store enters UNPROVISIONED and fails
//            closed on all read/write operations until explicit provisioning.
//   INV-SEC3 (Explicit Provision Magic): Provisioning requires the exact
//            confirmation magic (OE_SEC_PROVISION_CONFIRM_MAGIC) and refuses
//            if encryption is not compiled in or already READY.
//   INV-SEC4 (Key/Namespace Bounds): Namespace and key must be non-NULL,
//            non-empty, and <= 15 bytes (NVS limit), with no control chars.
//   INV-SEC5 (Read/Write Gate): All secret read/write/erase/wipe operations
//            are rejected unless state == OE_SEC_ST_READY.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OE_SEC_MAX_NAME_LEN            15u
#define OE_SEC_PROVISION_CONFIRM_MAGIC 0x53454350u /* "SECP" */

typedef enum {
    OE_SEC_ST_UNINIT = 0,     // Not yet initialized
    OE_SEC_ST_UNAVAILABLE,    // Built without CONFIG_NVS_ENCRYPTION (fail-closed)
    OE_SEC_ST_UNPROVISIONED,  // Encryption enabled, but hardware key not provisioned
    OE_SEC_ST_READY,          // Encrypted NVS mounted and active (AES-XTS-256)
    OE_SEC_ST_FAULT,          // Unrecoverable hardware/crypto error (fail-closed)
} oe_sec_state_t;

typedef enum {
    OE_SEC_SCHEME_NONE = 0,
    OE_SEC_SCHEME_HMAC_EFUSE, // ESP32-S3 hardware HMAC peripheral + eFuse key block
    OE_SEC_SCHEME_FLASH_ENC,  // Hardware Flash Encryption + encrypted nvs_keys partition
} oe_sec_scheme_t;

typedef struct {
    oe_sec_state_t  state;
    oe_sec_scheme_t scheme;
    bool            default_nvs_encrypted;
    uint32_t        read_ops;
    uint32_t        write_ops;
    uint32_t        erase_ops;
    uint32_t        denied_ops;
} oe_sec_fsm_t;

static inline void oe_sec_fsm_reset(oe_sec_fsm_t *f) {
    if (!f) return;
    f->state                 = OE_SEC_ST_UNINIT;
    f->scheme                = OE_SEC_SCHEME_NONE;
    f->default_nvs_encrypted = false;
    f->read_ops              = 0;
    f->write_ops             = 0;
    f->erase_ops             = 0;
    f->denied_ops            = 0;
}

// Validate NVS namespace or key name (INV-SEC4):
// non-NULL, 1..15 printable ASCII characters.
static inline bool oe_sec_valid_name(const char *s) {
    if (!s || s[0] == '\0') return false;
    size_t n = 0;
    while (s[n] != '\0') {
        unsigned char c = (unsigned char)s[n];
        if (c < 0x21u || c > 0x7Eu) return false;
        if (++n > OE_SEC_MAX_NAME_LEN) return false;
    }
    return true;
}

// Validate dedicated encrypted NVS partition label:
// must be a valid 1..15 printable ASCII name and MUST NOT collide with default "nvs".
static inline bool oe_sec_valid_partition_label(const char *label) {
    if (!oe_sec_valid_name(label)) return false;
    if (label[0] == 'n' && label[1] == 'v' && label[2] == 's' && label[3] == '\0') {
        return false;
    }
    return true;
}

// Compiler-barrier-safe zeroization for secret buffers in RAM.
static inline void oe_sec_zeroize(void *ptr, size_t len) {
    if (!ptr || len == 0) return;
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len--) {
        *p++ = 0;
    }
#if defined(__GNUC__) || defined(__clang__)
    __asm__ __volatile__("" : : "r"(ptr) : "memory");
#endif
}

// Transition on init attempt (INV-SEC1, INV-SEC2).
// Returns true iff store is now READY.
static inline bool oe_sec_fsm_on_init(oe_sec_fsm_t *f,
                                      bool hw_enc_compiled,
                                      oe_sec_scheme_t scheme,
                                      bool flash_enc_active,
                                      bool key_present,
                                      bool mount_ok) {
    if (!f) return false;
    if (!hw_enc_compiled || scheme == OE_SEC_SCHEME_NONE) {
        f->state                 = OE_SEC_ST_UNAVAILABLE;
        f->scheme                = OE_SEC_SCHEME_NONE;
        f->default_nvs_encrypted = false;
        return false;
    }
    f->scheme = scheme;
    // Flash-encryption scheme MUST have hardware flash encryption enabled
    // so nvs_keys can never exist in plaintext.
    if (scheme == OE_SEC_SCHEME_FLASH_ENC && !flash_enc_active) {
        f->state                 = OE_SEC_ST_UNAVAILABLE;
        f->default_nvs_encrypted = false;
        return false;
    }
    if (!key_present) {
        f->state                 = OE_SEC_ST_UNPROVISIONED;
        f->default_nvs_encrypted = false;
        return false;
    }
    if (!mount_ok) {
        f->state                 = OE_SEC_ST_FAULT;
        f->default_nvs_encrypted = false;
        return false;
    }
    f->state = OE_SEC_ST_READY;
    return true;
}

// Gate check before explicit provisioning (INV-SEC3).
static inline bool oe_sec_fsm_can_provision(const oe_sec_fsm_t *f,
                                            uint32_t confirm_magic,
                                            bool hw_enc_compiled,
                                            oe_sec_scheme_t scheme,
                                            bool flash_enc_active) {
    if (!f) return false;
    if (confirm_magic != OE_SEC_PROVISION_CONFIRM_MAGIC) return false;
    if (!hw_enc_compiled || scheme == OE_SEC_SCHEME_NONE) return false;
    if (scheme == OE_SEC_SCHEME_FLASH_ENC && !flash_enc_active) return false;
    if (f->state == OE_SEC_ST_READY) return false;
    return true;
}

// Gate check for any secret access (INV-SEC4, INV-SEC5).
// Namespace is always required; key is required when require_key == true.
static inline bool oe_sec_fsm_allow_io(oe_sec_fsm_t *f,
                                       const char *ns,
                                       const char *key,
                                       bool require_key) {
    if (!f) return false;
    if (f->state != OE_SEC_ST_READY) {
        f->denied_ops++;
        return false;
    }
    if (!oe_sec_valid_name(ns)) {
        f->denied_ops++;
        return false;
    }
    if (require_key && !oe_sec_valid_name(key)) {
        f->denied_ops++;
        return false;
    }
    return true;
}

#ifdef __cplusplus
}
#endif
