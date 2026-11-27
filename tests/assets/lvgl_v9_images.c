// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Images in the exact layout of LVGL 9's LVGLImage.py output, compiled unchanged against
// oe_lvgl_compat (T78). Only the pixel bytes are hand-written.
#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
#include "lvgl.h"
#elif defined(LV_BUILD_TEST)
#include "../lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif


#ifndef LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_MEM_ALIGN
#endif

#ifndef LV_ATTRIBUTE_V9_RGB565
#define LV_ATTRIBUTE_V9_RGB565
#endif

static const
LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST LV_ATTRIBUTE_V9_RGB565
uint8_t v9_rgb565_map[] = {

    0x00,0xf8,0x1f,0x00,

};

const lv_image_dsc_t v9_rgb565 = {
  .header.magic = LV_IMAGE_HEADER_MAGIC,
  .header.cf = LV_COLOR_FORMAT_RGB565,
  .header.flags = 0,
  .header.w = 2,
  .header.h = 1,
  .header.stride = 4,
  .data_size = sizeof(v9_rgb565_map),
  .data = v9_rgb565_map,
};

static const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST uint8_t v9_argb_map[] = {
    0x00,0x00,0xff,0xff,0xff,0x00,0x00,0x40,
};
const lv_image_dsc_t v9_argb = {
  .header.magic = LV_IMAGE_HEADER_MAGIC,
  .header.cf = LV_COLOR_FORMAT_ARGB8888,
  .header.flags = 0,
  .header.w = 2,
  .header.h = 1,
  .header.stride = 8,
  .data_size = sizeof(v9_argb_map),
  .data = v9_argb_map,
};

static const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST uint8_t v9_565a8_map[] = {
    0x00,0xf8,0xe0,0x07,
    0x1f,0x00,0xff,0xff,
    0xff,0x80,
    0xff,0x00,
};
const lv_image_dsc_t v9_565a8 = {
  .header.magic = LV_IMAGE_HEADER_MAGIC,
  .header.cf = LV_COLOR_FORMAT_RGB565A8,
  .header.flags = 0,
  .header.w = 2,
  .header.h = 2,
  .header.stride = 4,
  .data_size = sizeof(v9_565a8_map),
  .data = v9_565a8_map,
};

static const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST uint8_t v9_a4_map[] = {
    0xf8,0x00,
};
const lv_image_dsc_t v9_a4 = {
  .header.magic = LV_IMAGE_HEADER_MAGIC,
  .header.cf = LV_COLOR_FORMAT_A4,
  .header.flags = 0,
  .header.w = 3,
  .header.h = 1,
  .header.stride = 2,
  .data_size = sizeof(v9_a4_map),
  .data = v9_a4_map,
};

static const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST uint8_t v9_l8_map[] = {
    0x00,0xff,
};
const lv_image_dsc_t v9_l8 = {
  .header.magic = LV_IMAGE_HEADER_MAGIC,
  .header.cf = LV_COLOR_FORMAT_L8,
  .header.flags = 0,
  .header.w = 2,
  .header.h = 1,
  .header.stride = 2,
  .data_size = sizeof(v9_l8_map),
  .data = v9_l8_map,
};
