// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_sd.h"
#include "oe_i2c_bus.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdmmc_cmd.h"

static const char *TAG = "oe_sd";

static oe_sd_fsm_t       s_fsm            = {};
static bool              s_fsm_ready      = false;
static sdmmc_card_t     *s_card           = nullptr;
static oe_sd_bus_mode_t  s_bus_mode       = OE_SD_BUS_NONE;
static bool              s_spi_bus_init   = false;
static StaticSemaphore_t s_mutex_buf;
static SemaphoreHandle_t s_mutex          = nullptr;
static portMUX_TYPE      s_mutex_init_mux = portMUX_INITIALIZER_UNLOCKED;

static bool sd_lock(void) {
    if (!s_mutex) {
        portENTER_CRITICAL(&s_mutex_init_mux);
        if (!s_mutex) {
            s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_buf);
        }
        portEXIT_CRITICAL(&s_mutex_init_mux);
        if (!s_mutex) return false;
    }
    return xSemaphoreTake(s_mutex, portMAX_DELAY) == pdTRUE;
}

static void sd_unlock(void) {
    if (s_mutex) {
        xSemaphoreGive(s_mutex);
    }
}

static bool board_has_sd_slot(void) {
    const oe_board_info_t *info = oe_board_get_info();
    return (info != nullptr) && info->has_tca9554;
}

static void ensure_fsm_initialized_locked(void) {
    const bool has_slot = board_has_sd_slot();
    if (!s_fsm_ready) {
        oe_sd_fsm_init(&s_fsm, has_slot);
        s_fsm_ready = true;
    } else if ((s_fsm.state == OE_SD_ST_UNMOUNTED || s_fsm.state == OE_SD_ST_UNSUPPORTED) &&
               s_fsm.board_has_sd_slot != has_slot) {
        // Re-evaluate if queried before oe_board_set_info() latched variant capability
        oe_sd_fsm_init(&s_fsm, has_slot);
    }
}

// Reject NULL, empty, absolute paths, backslashes, control chars < 0x20, and "." / ".." segments.
static bool build_safe_path(const char *rel_path, char *out, size_t out_sz) {
    if (!rel_path || !out || out_sz < 16) return false;
    if (rel_path[0] == '\0' || rel_path[0] == '/' || rel_path[0] == '\\') return false;

    const char *p = rel_path;
    while (*p != '\0') {
        if ((unsigned char)*p < 0x20u || *p == '\\') return false;

        // Inspect current path segment up to next '/' or NUL
        const char *seg_start = p;
        while (*p != '\0' && *p != '/') {
            if ((unsigned char)*p < 0x20u || *p == '\\') return false;
            p++;
        }
        size_t seg_len = (size_t)(p - seg_start);
        if (seg_len == 0) {
            // Disallow empty segments ("a//b" or trailing "/")
            return false;
        }
        if ((seg_len == 1 && seg_start[0] == '.') ||
            (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.')) {
            return false;
        }
        if (*p == '/') {
            p++;
            if (*p == '\0') return false; // trailing slash
        }
    }

    int n = snprintf(out, out_sz, "%s/%s", OE_SD_MOUNT_POINT, rel_path);
    return (n > 0) && ((size_t)n < out_sz);
}

static void unmount_hw_locked(void) {
    if (s_card) {
        esp_err_t err = esp_vfs_fat_sdcard_unmount(OE_SD_MOUNT_POINT, s_card);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "esp_vfs_fat_sdcard_unmount returned %s", esp_err_to_name(err));
        }
        s_card = nullptr;
    }
    if (s_spi_bus_init) {
        spi_bus_free(SPI3_HOST);
        s_spi_bus_init = false;
    }
    s_bus_mode = OE_SD_BUS_NONE;
}

static void record_io_error_locked(void) {
    if (oe_sd_fsm_on_io_error(&s_fsm)) {
        ESP_LOGE(TAG, "MicroSD entered FAULT state; unmounting stale VFS/bus handles");
        unmount_hw_locked();
    }
}

static esp_err_t try_mount_sdmmc_locked(int max_freq_khz) {
    // Hold DAT3/CS (GPIO 41) HIGH via internal pull-up during CMD0 so card enters native SDMMC mode
    gpio_config_t cs_cfg = {};
    cs_cfg.pin_bit_mask  = (1ULL << OE_SD_PIN_CS);
    cs_cfg.mode          = GPIO_MODE_INPUT;
    cs_cfg.pull_up_en    = GPIO_PULLUP_ENABLE;
    cs_cfg.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    cs_cfg.intr_type     = GPIO_INTR_DISABLE;
    (void)gpio_config(&cs_cfg);

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {};
    mount_cfg.format_if_mount_failed           = false;
    mount_cfg.max_files                        = 5;
    mount_cfg.allocation_unit_size             = 16 * 1024;

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = max_freq_khz;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width               = 1;
    slot.clk                 = OE_SD_PIN_CLK;
    slot.cmd                 = OE_SD_PIN_CMD;
    slot.d0                  = OE_SD_PIN_D0;
    slot.flags              |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    return esp_vfs_fat_sdmmc_mount(OE_SD_MOUNT_POINT, &host, &slot, &mount_cfg, &s_card);
}

static esp_err_t try_mount_sdspi_locked(void) {
    esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {};
    mount_cfg.format_if_mount_failed           = false;
    mount_cfg.max_files                        = 5;
    mount_cfg.allocation_unit_size             = 16 * 1024;

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot         = SPI3_HOST; // SPI2_HOST is reserved for CO5300 QSPI display

    spi_bus_config_t bus_cfg = {};
    bus_cfg.mosi_io_num      = OE_SD_PIN_CMD;
    bus_cfg.miso_io_num      = OE_SD_PIN_D0;
    bus_cfg.sclk_io_num      = OE_SD_PIN_CLK;
    bus_cfg.quadwp_io_num    = -1;
    bus_cfg.quadhd_io_num    = -1;
    bus_cfg.max_transfer_sz  = 4000;

    esp_err_t err = spi_bus_initialize((spi_host_device_t)host.slot, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        return err;
    }
    s_spi_bus_init = true;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs               = OE_SD_PIN_CS;
    slot.host_id               = (spi_host_device_t)host.slot;

    err = esp_vfs_fat_sdspi_mount(OE_SD_MOUNT_POINT, &host, &slot, &mount_cfg, &s_card);
    if (err != ESP_OK) {
        spi_bus_free(SPI3_HOST);
        s_spi_bus_init = false;
    }
    return err;
}

esp_err_t oe_sd_mount(void) {
    if (!sd_lock()) return ESP_ERR_NO_MEM;
    ensure_fsm_initialized_locked();

    // Critical Hardware Guard: -1.75C reuses GPIO 1/2/3 for LCD_RST/TP_RST/PWR.
    if (!s_fsm.board_has_sd_slot || s_fsm.state == OE_SD_ST_UNSUPPORTED) {
        ESP_LOGW(TAG, "MicroSD unsupported on Waveshare -1.75C (no SD slot; GPIO 1/2/3 in use)");
        sd_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (s_fsm.state == OE_SD_ST_MOUNTED) {
        if (s_card != nullptr && sdmmc_get_status(s_card) == ESP_OK) {
            sd_unlock();
            return ESP_OK;
        }
        ESP_LOGW(TAG, "Previously mounted card no longer responds; unmounting stale handle");
        unmount_hw_locked();
        oe_sd_fsm_on_unmount(&s_fsm);
    }

    if (s_fsm.state == OE_SD_ST_FAULT) {
        ESP_LOGE(TAG, "Refusing mount in FAULT state; call oe_sd_recover() first");
        sd_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    // 1. Try 1-bit SDMMC @ 40 MHz high-speed
    esp_err_t err = try_mount_sdmmc_locked(SDMMC_FREQ_HIGHSPEED);
    if (err == ESP_OK) {
        s_bus_mode = OE_SD_BUS_SDMMC_1BIT;
    } else {
        ESP_LOGW(TAG, "SDMMC 40 MHz mount failed (%s); falling back to 20 MHz",
                 esp_err_to_name(err));
        // 2. Fallback to 1-bit SDMMC @ 20 MHz default speed
        err = try_mount_sdmmc_locked(SDMMC_FREQ_DEFAULT);
        if (err == ESP_OK) {
            s_bus_mode = OE_SD_BUS_SDMMC_1BIT;
        } else {
            ESP_LOGW(TAG, "SDMMC 20 MHz mount failed (%s); falling back to SDSPI (SPI3)",
                     esp_err_to_name(err));
            // 3. Fallback to SDSPI on SPI3_HOST
            err = try_mount_sdspi_locked();
            if (err == ESP_OK) {
                s_bus_mode = OE_SD_BUS_SPI;
            }
        }
    }

    if (err != ESP_OK) {
        s_card     = nullptr;
        s_bus_mode = OE_SD_BUS_NONE;
        bool fault = oe_sd_fsm_on_mount_fail(&s_fsm);
        ESP_LOGE(TAG, "MicroSD mount failed (%s), state=%s",
                 esp_err_to_name(err), oe_sd_fsm_state_str(s_fsm.state));
        (void)fault;
        sd_unlock();
        return err;
    }

    uint64_t total_bytes = 0, free_bytes = 0;
    if (esp_vfs_fat_info(OE_SD_MOUNT_POINT, &total_bytes, &free_bytes) != ESP_OK) {
        total_bytes = 0;
        free_bytes  = 0;
    }
    oe_sd_fsm_on_mount_ok(&s_fsm, total_bytes / 1024ULL, free_bytes / 1024ULL);

    ESP_LOGI(TAG, "Mounted '%s' via %s @ %u kHz (%llu MB free / %llu MB total)",
             s_card->cid.name,
             (s_bus_mode == OE_SD_BUS_SDMMC_1BIT) ? "SDMMC-1bit" : "SDSPI",
             (unsigned)(s_card->real_freq_khz ? s_card->real_freq_khz : s_card->max_freq_khz),
             (unsigned long long)(free_bytes / (1024ULL * 1024ULL)),
             (unsigned long long)(total_bytes / (1024ULL * 1024ULL)));

    sd_unlock();
    return ESP_OK;
}

esp_err_t oe_sd_unmount(void) {
    if (!sd_lock()) return ESP_ERR_NO_MEM;
    ensure_fsm_initialized_locked();

    if (s_fsm.state == OE_SD_ST_UNSUPPORTED) {
        sd_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_fsm.state == OE_SD_ST_FAULT) {
        unmount_hw_locked();
        oe_sd_fsm_recover(&s_fsm);
        ESP_LOGI(TAG, "MicroSD cleaned up from FAULT -> UNMOUNTED");
        sd_unlock();
        return ESP_OK;
    }
    if (s_fsm.state != OE_SD_ST_MOUNTED) {
        sd_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    unmount_hw_locked();
    oe_sd_fsm_on_unmount(&s_fsm);
    ESP_LOGI(TAG, "MicroSD unmounted");
    sd_unlock();
    return ESP_OK;
}

bool oe_sd_is_mounted(void) {
    if (!sd_lock()) return false;
    ensure_fsm_initialized_locked();
    bool mounted = oe_sd_fsm_is_mounted(&s_fsm);
    sd_unlock();
    return mounted;
}

esp_err_t oe_sd_get_info(oe_sd_info_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    if (!sd_lock()) return ESP_ERR_NO_MEM;
    ensure_fsm_initialized_locked();

    bool card_alive = false;
    if (s_fsm.state == OE_SD_ST_MOUNTED && s_card != nullptr) {
        if (sdmmc_get_status(s_card) == ESP_OK) {
            card_alive = true;
        } else {
            ESP_LOGW(TAG, "sdmmc_get_status failed; card removed or unresponsive");
            record_io_error_locked();
        }
    }

    memset(out, 0, sizeof(*out));
    out->state        = s_fsm.state;
    out->bus_mode     = s_bus_mode;
    out->read_bytes   = s_fsm.read_bytes;
    out->write_bytes  = s_fsm.write_bytes;
    out->read_ops     = s_fsm.read_ops;
    out->write_ops    = s_fsm.write_ops;
    out->total_errors = s_fsm.total_errors;

    if (card_alive && s_fsm.state == OE_SD_ST_MOUNTED && s_card != nullptr) {
        uint64_t total_bytes = 0, free_bytes = 0;
        if (esp_vfs_fat_info(OE_SD_MOUNT_POINT, &total_bytes, &free_bytes) == ESP_OK) {
            oe_sd_fsm_update_capacity(&s_fsm, total_bytes / 1024ULL, free_bytes / 1024ULL);
        }
        snprintf(out->card_name, sizeof(out->card_name), "%s", s_card->cid.name);
        out->clock_khz = (uint32_t)(s_card->real_freq_khz ? s_card->real_freq_khz : s_card->max_freq_khz);
        out->total_kb  = s_fsm.total_kb;
        out->free_kb   = s_fsm.free_kb;
        out->total_mb  = s_fsm.total_kb / 1024ULL;
        out->free_mb   = s_fsm.free_kb / 1024ULL;
    }

    sd_unlock();
    return ESP_OK;
}

esp_err_t oe_sd_write_file_atomic(const char *rel_path, const void *data, size_t len) {
    if (!rel_path || (len > 0 && !data)) return ESP_ERR_INVALID_ARG;

    char full_path[256];
    char tmp_path[272];
    if (!build_safe_path(rel_path, full_path, sizeof(full_path))) {
        return ESP_ERR_INVALID_ARG;
    }

    // Build 8.3-valid sibling temp filename "<parent_dir>/_OETMP_.TMP" (serialized by sd_lock)
    const char *slash = strrchr(full_path, '/');
    if (!slash) return ESP_ERR_INVALID_ARG;
    const size_t dir_len = (size_t)(slash - full_path);
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%.*s/_OETMP_.TMP", (int)dir_len, full_path);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!sd_lock()) return ESP_ERR_NO_MEM;
    ensure_fsm_initialized_locked();

    if (s_fsm.state == OE_SD_ST_UNSUPPORTED) {
        sd_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_fsm.state != OE_SD_ST_MOUNTED) {
        sd_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        record_io_error_locked();
        ESP_LOGE(TAG, "fopen('%s') failed (errno=%d)", tmp_path, errno);
        sd_unlock();
        return ESP_FAIL;
    }

    bool ok = true;
    if (len > 0) {
        size_t written = fwrite(data, 1, len, f);
        if (written != len) {
            ok = false;
        }
    }
    if (ok && fflush(f) != 0) ok = false;
    if (ok && fsync(fileno(f)) != 0) ok = false;
    if (fclose(f) != 0) ok = false;

    if (!ok) {
        unlink(tmp_path);
        record_io_error_locked();
        ESP_LOGE(TAG, "Atomic write failed for '%s'", full_path);
        sd_unlock();
        return ESP_FAIL;
    }

    // FATFS rename fails with EEXIST if target already exists; unlink and retry only on EEXIST.
    if (rename(tmp_path, full_path) != 0) {
        int e = errno;
        bool unlinked_target = false;
        bool renamed         = false;
        if (e == EEXIST && unlink(full_path) == 0) {
            unlinked_target = true;
            if (rename(tmp_path, full_path) == 0) {
                renamed = true;
            } else {
                e = errno;
            }
        }
        if (!renamed) {
            if (!unlinked_target) {
                unlink(tmp_path);
            } else {
                ESP_LOGW(TAG, "Preserving synced '%s' after target unlink + rename failure", tmp_path);
            }
            record_io_error_locked();
            ESP_LOGE(TAG, "Atomic rename '%s' -> '%s' failed (errno=%d)",
                     tmp_path, full_path, e);
            sd_unlock();
            return ESP_FAIL;
        }
    }

    oe_sd_fsm_on_write_ok(&s_fsm, (uint64_t)len);
    sd_unlock();
    return ESP_OK;
}

esp_err_t oe_sd_read_file(const char *rel_path, void *dst, size_t max_len, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!rel_path || (max_len > 0 && !dst)) return ESP_ERR_INVALID_ARG;

    char full_path[256];
    if (!build_safe_path(rel_path, full_path, sizeof(full_path))) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!sd_lock()) return ESP_ERR_NO_MEM;
    ensure_fsm_initialized_locked();

    if (s_fsm.state == OE_SD_ST_UNSUPPORTED) {
        sd_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_fsm.state != OE_SD_ST_MOUNTED) {
        sd_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    FILE *f = fopen(full_path, "rb");
    if (!f) {
        int e = errno;
        if (e == ENOENT) {
            sd_unlock();
            return ESP_ERR_NOT_FOUND;
        }
        record_io_error_locked();
        sd_unlock();
        return ESP_FAIL;
    }

    struct stat st = {};
    if (fstat(fileno(f), &st) != 0) {
        fclose(f);
        record_io_error_locked();
        sd_unlock();
        return ESP_FAIL;
    }
    if (!S_ISREG(st.st_mode) || st.st_size < 0) {
        fclose(f);
        sd_unlock();
        return ESP_ERR_INVALID_ARG;
    }
    if ((size_t)st.st_size > max_len) {
        if (out_len) *out_len = (size_t)st.st_size;
        fclose(f);
        sd_unlock();
        return ESP_ERR_INVALID_SIZE;
    }

    size_t nread = 0;
    if (st.st_size > 0) {
        nread = fread(dst, 1, (size_t)st.st_size, f);
    }
    bool io_err = (ferror(f) != 0) || (nread != (size_t)st.st_size);
    fclose(f);

    if (io_err) {
        record_io_error_locked();
        sd_unlock();
        return ESP_FAIL;
    }

    if (out_len) *out_len = nread;
    oe_sd_fsm_on_read_ok(&s_fsm, (uint64_t)nread);
    sd_unlock();
    return ESP_OK;
}

esp_err_t oe_sd_recover(void) {
    if (!sd_lock()) return ESP_ERR_NO_MEM;
    ensure_fsm_initialized_locked();

    if (s_fsm.state == OE_SD_ST_UNSUPPORTED) {
        sd_unlock();
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_fsm.state != OE_SD_ST_FAULT) {
        sd_unlock();
        return ESP_ERR_INVALID_STATE;
    }

    unmount_hw_locked();
    oe_sd_fsm_recover(&s_fsm);
    ESP_LOGI(TAG, "MicroSD FSM recovered from FAULT -> UNMOUNTED");
    sd_unlock();
    return ESP_OK;
}

const oe_sd_fsm_t *oe_sd_get_fsm(void) {
    if (sd_lock()) {
        ensure_fsm_initialized_locked();
        sd_unlock();
    }
    return &s_fsm;
}
