// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Images in the exact layout of LVGL 8's image converter ("C array" output), compiled
// unchanged against oe_lvgl_compat (T78). Only the pixel bytes are hand-written.
#ifdef __has_include
    #if __has_include("lvgl.h")
        #ifndef LV_LVGL_H_INCLUDE_SIMPLE
            #define LV_LVGL_H_INCLUDE_SIMPLE
        #endif
    #endif
#endif

#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
    #include "lvgl.h"
#else
    #include "lvgl/lvgl.h"
#endif


#ifndef LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_MEM_ALIGN
#endif

#ifndef LV_ATTRIBUTE_IMG_V8_ALPHA
#define LV_ATTRIBUTE_IMG_V8_ALPHA
#endif

const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST LV_ATTRIBUTE_IMG_V8_ALPHA uint8_t v8_alpha_map[] = {
#if LV_COLOR_DEPTH == 1 || LV_COLOR_DEPTH == 8
  /*Pixel format: Alpha 8 bit, Red: 3 bit, Green: 3 bit, Blue: 2 bit*/
  0xe0, 0xff, 0x1c, 0x80, 0x03, 0xff, 0xff, 0x00,
#endif
#if LV_COLOR_DEPTH == 16 && LV_COLOR_16_SWAP == 0
  /*Pixel format: Alpha 8 bit, Red: 5 bit, Green: 6 bit, Blue: 5 bit*/
  0x00, 0xf8, 0xff, 0xe0, 0x07, 0x80, 0x1f, 0x00, 0xff, 0xff, 0xff, 0x00,
#endif
#if LV_COLOR_DEPTH == 16 && LV_COLOR_16_SWAP != 0
  /*Pixel format: Alpha 8 bit, Red: 5 bit, Green: 6 bit, Blue: 5 bit  BUT the 2  color bytes are swapped*/
  0xf8, 0x00, 0xff, 0x07, 0xe0, 0x80, 0x00, 0x1f, 0xff, 0xff, 0xff, 0x00,
#endif
#if LV_COLOR_DEPTH == 32
  /*Pixel format: Blue: 8 bit, Green: 8 bit, Red: 8 bit, Alpha: 8 bit*/
  0x00, 0x00, 0xff, 0xff, 0x00, 0xff, 0x00, 0x80, 0xff, 0x00, 0x00, 0xff, 0xff, 0xff, 0xff, 0x00,
#endif
};

const lv_img_dsc_t v8_alpha = {
  .header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA,
  .header.always_zero = 0,
  .header.reserved = 0,
  .header.w = 2,
  .header.h = 2,
  .data_size = 4 * LV_IMG_PX_SIZE_ALPHA_BYTE,
  .data = v8_alpha_map,
};

#ifndef LV_ATTRIBUTE_IMG_V8_KEYED
#define LV_ATTRIBUTE_IMG_V8_KEYED
#endif
const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST LV_ATTRIBUTE_IMG_V8_KEYED uint8_t v8_keyed_map[] = {
#if LV_COLOR_DEPTH == 16 && LV_COLOR_16_SWAP == 0
  0x00, 0xf8, 0xe0, 0x07,
#endif
#if LV_COLOR_DEPTH == 16 && LV_COLOR_16_SWAP != 0
  0xf8, 0x00, 0x07, 0xe0,
#endif
};
const lv_img_dsc_t v8_keyed = {
  .header.cf = LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED,
  .header.always_zero = 0,
  .header.reserved = 0,
  .header.w = 2,
  .header.h = 1,
  .data_size = 2 * LV_COLOR_SIZE / 8,
  .data = v8_keyed_map,
};

const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST uint8_t v8_a8_map[] = {
  0xff, 0x40,
};
const lv_img_dsc_t v8_a8 = {
  .header.cf = LV_IMG_CF_ALPHA_8BIT,
  .header.always_zero = 0,
  .header.reserved = 0,
  .header.w = 2,
  .header.h = 1,
  .data_size = 2,
  .data = v8_a8_map,
};

const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST uint8_t v8_i1_map[] = {
  0x00, 0x00, 0x00, 0xff, 	/*Color of index 0*/
  0xff, 0xff, 0xff, 0xff, 	/*Color of index 1*/
  0xa0,
};
const lv_img_dsc_t v8_i1 = {
  .header.cf = LV_IMG_CF_INDEXED_1BIT,
  .header.always_zero = 0,
  .header.reserved = 0,
  .header.w = 8,
  .header.h = 1,
  .data_size = 9,
  .data = v8_i1_map,
};
