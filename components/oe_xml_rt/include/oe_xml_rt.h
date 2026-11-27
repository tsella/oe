// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "oe_ui_core.h"
#include "oe_xml_bc.h"

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if defined(CONFIG_OE_XML_RUNTIME) && !defined(OE_XML_RUNTIME)
#define OE_XML_RUNTIME 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// oe_xml_rt — On-Device Streaming Runtime XML Loader (Phase 5)
//
// Zero malloc, zero DOM: SAX-style streaming tokenizer that reads directly
// from a caller-provided buffer (Flash / LittleFS / RAM) and constructs oe_ui
// objects inside oe_ui_ctx_t using a fixed-depth parent stack.
// ============================================================================

#ifndef OE_XML_RT_MAX_DEPTH
#define OE_XML_RT_MAX_DEPTH 12
#endif

#ifndef OE_XML_RT_MAX_TOKENS
#define OE_XML_RT_MAX_TOKENS 24
#endif

#ifndef OE_XML_RT_MAX_INPUT_BYTES
#define OE_XML_RT_MAX_INPUT_BYTES 65536u
#endif

#ifndef OE_XML_RT_MAX_ELEMENTS
#define OE_XML_RT_MAX_ELEMENTS 1024u
#endif

typedef enum {
    OE_XML_RT_OK = 0,
    OE_XML_RT_ERR_NULL_ARG,
    OE_XML_RT_ERR_EMPTY,
    OE_XML_RT_ERR_TRUNCATED,
    OE_XML_RT_ERR_UNCLOSED_QUOTE,
    OE_XML_RT_ERR_UNTERMINATED_COMMENT,
    OE_XML_RT_ERR_SYNTAX,
    OE_XML_RT_ERR_DEPTH_OVERFLOW,
    OE_XML_RT_ERR_UNMATCHED_CLOSE,
    OE_XML_RT_ERR_UNKNOWN_TAG,
    OE_XML_RT_ERR_BAD_VALUE,
    OE_XML_RT_ERR_BAD_UTF8,
    OE_XML_RT_ERR_BAD_ENTITY,
    OE_XML_RT_ERR_POOL_FULL,
    OE_XML_RT_ERR_TOKEN_OVERFLOW,
    OE_XML_RT_ERR_FORBIDDEN,
} oe_xml_rt_err_t;

typedef struct {
    oe_xml_rt_err_t err;
    uint16_t        line;
    uint16_t        col;
    uint16_t        objects_created;
    oe_ui_obj_t    *root_screen;
} oe_xml_rt_result_t;

#if defined(OE_XML_RUNTIME) && OE_XML_RUNTIME

// Parse an `oe` dialect XML buffer and build its first (or project `start`) <page>
// directly into `ctx`. On failure, any partially created screen is deleted and
// `err`, `line`, `col` identify the exact failure point.
oe_xml_rt_result_t oe_xml_rt_load(oe_ui_ctx_t *ctx, const char *xml, size_t len);

// Parse an `oe` dialect XML buffer and build a specific `<page name="...">`
// (or the project `start` / first page when `page_name == NULL`).
oe_xml_rt_result_t oe_xml_rt_load_page(oe_ui_ctx_t *ctx,
                                       const char  *xml,
                                       size_t       len,
                                       const char  *page_name);

// Human-readable static string for an error code.
const char *oe_xml_rt_err_str(oe_xml_rt_err_t err);

#endif // OE_XML_RUNTIME

#ifdef __cplusplus
}
#endif
