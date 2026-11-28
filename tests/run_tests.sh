#!/usr/bin/env bash
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_BIN="/tmp/oe_optimi_test_sm"

# OE_SANITIZE=1 ./tests/run_tests.sh -> ASan + UBSan build (Code Review P3-1)
SAN_FLAGS=(-O2)
if [[ "${OE_SANITIZE:-0}" == "1" ]]; then
  # -fno-sanitize=function: the LVGL idiom `(lv_anim_exec_xcb_t)lv_obj_set_x` calls an
  # (lv_obj_t *, int32_t) setter through a (void *, int32_t) pointer. oe_lvgl_compat must accept
  # it unchanged (it is how real LVGL code is written) and it is ABI-safe on Xtensa and x86-64,
  # but clang 17+ on Linux flags it. Every other UBSan check stays on.
  SAN_FLAGS=(-O1 -g -fsanitize=address,undefined -fno-sanitize=function -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
  OUT_BIN="/tmp/oe_optimi_test_sm_san"
fi

CXX="${CXX:-clang++}"
CC="${CC:-clang}"
BOARD_GEN_DIR="/tmp/oe_optimi_board_gen"
python3 "$ROOT_DIR/tools/gen_board.py" "$ROOT_DIR/boards/waveshare_esp32s3_touch_amoled_175" --out-dir "$BOARD_GEN_DIR" >/dev/null
FSM_FONTS_OBJ="${OUT_BIN}_fsm_fonts.o"
"$CC" -std=c11 "${SAN_FLAGS[@]}" -Wall -Werror -c \
  -I"$ROOT_DIR/components/oe_gfx/include" \
  "$ROOT_DIR/components/oe_gfx/src/oe_fonts.c" -o "$FSM_FONTS_OBJ"
"$CXX" -std=c++20 "${SAN_FLAGS[@]}" -Wall -Wextra -Werror \
  -DOE_LVGL_EXT_STYLES=1 -DOE_LVGL_EXT_GRID=1 -DOE_LVGL_EXT_MULTI_CB=1 -DOE_LVGL_EXT_MEDIA=1 \
  -I"$BOARD_GEN_DIR" \
  -I"$ROOT_DIR/components/oe_hal/include" \
  -I"$ROOT_DIR/components/oe_board/include" \
  -I"$ROOT_DIR/components/oe_wifi/include" \
  -I"$ROOT_DIR/components/oe_co5300/include" \
  -I"$ROOT_DIR/components/oe_cst9217/include" \
  -I"$ROOT_DIR/components/oe_es8311/include" \
  -I"$ROOT_DIR/components/oe_gfx/include" \
  -I"$ROOT_DIR/components/oe_ui/include" \
  -I"$ROOT_DIR/components/oe_lvgl_compat/include" \
  -I"$ROOT_DIR/oe_demos/demos" \
  -I"$ROOT_DIR/components/oe_shader/include" \
  -I"$ROOT_DIR/components/oe_power/include" \
  -I"$ROOT_DIR/components/oe_i2c_bus/include" \
  -I"$ROOT_DIR/components/oe_axp2101/include" \
  -I"$ROOT_DIR/components/oe_btn/include" \
  -I"$ROOT_DIR/components/oe_ble/include" \
  -I"$ROOT_DIR/components/oe_es7210/include" \
  -I"$ROOT_DIR/components/oe_sd/include" \
  -I"$ROOT_DIR/components/oe_qmi8658/include" \
  -I"$ROOT_DIR/components/oe_pcf85063/include" \
  -I"$ROOT_DIR/components/oe_secure_store/include" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_core.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_props.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_widgets.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_image.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_scale_pool.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_compat.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_styles.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_grid.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_multicb.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_media.cpp" \
  "$ROOT_DIR/components/oe_shader/src/oe_shader_math.cpp" \
  "$ROOT_DIR/tests/test_state_machines.cpp" \
  "$FSM_FONTS_OBJ" \
  -o "$OUT_BIN"

"$OUT_BIN"

# ---------------------------------------------------------------------------
# Host render suite (Code Review P3-2): real oe_gfx + oe_ui render code against a host
# surface; tests/host_stubs shadows ESP-IDF heap/log and the CO5300 panel driver.
# ---------------------------------------------------------------------------
CC="${CC:-clang}"
RENDER_BIN="${OUT_BIN}_render"
FONTS_OBJ="${OUT_BIN}_fonts.o"
"$CC" -std=c11 "${SAN_FLAGS[@]}" -Wall -Werror -c \
  -I"$ROOT_DIR/components/oe_gfx/include" \
  "$ROOT_DIR/components/oe_gfx/src/oe_fonts.c" -o "$FONTS_OBJ"
IMG_OBJS=()
for img_c in "$ROOT_DIR/tests/assets/lvgl_v8_images.c" "$ROOT_DIR/tests/assets/lvgl_v9_images.c" "$ROOT_DIR/examples/oe_xml/watch/gen/watch_gen.c"; do
  img_o="${OUT_BIN}_$(basename "$img_c" .c).o"
  # Converter-shaped C files (Phase 2 M2, T78) and oe-studio output (Phase 3 M2, T102),
  # compiled as C exactly as an LVGL project would
  "$CC" -std=c11 "${SAN_FLAGS[@]}" -Wall -Wextra -Werror -c \
    -DOE_LVGL_EXT_SUBJECTS=1 -DOE_LVGL_EXT_ANIM=1 -DOE_LVGL_EXT_TRANSLATION=1 \
    -DOE_LVGL_EXT_STYLES=1 -DOE_UI_GRADIENTS=1 \
    -I"$ROOT_DIR/tests/host_stubs" -I"$ROOT_DIR/components/oe_hal/include" -I"$ROOT_DIR/components/oe_co5300/include" \
    -I"$ROOT_DIR/components/oe_cst9217/include" -I"$ROOT_DIR/components/oe_gfx/include" \
    -I"$ROOT_DIR/components/oe_ui/include" -I"$ROOT_DIR/components/oe_lvgl_compat/include" \
    "$img_c" -o "$img_o"
  IMG_OBJS+=("$img_o")
done
"$CXX" -std=c++20 "${SAN_FLAGS[@]}" -Wall -Wextra -Werror -pthread \
  -DOE_LVGL_EXT_SUBJECTS=1 -DOE_LVGL_EXT_ANIM=1 -DOE_LVGL_EXT_TRANSLATION=1 \
  -DOE_LVGL_EXT_STYLES=1 -DOE_LVGL_EXT_MEDIA=1 -DOE_UI_GRADIENTS=1 -DOE_XML_RUNTIME=1 \
  -I"$ROOT_DIR/tests/host_stubs" \
  -I"$ROOT_DIR/components/oe_hal/include" \
  -I"$ROOT_DIR/components/oe_co5300/include" \
  -I"$ROOT_DIR/components/oe_cst9217/include" \
  -I"$ROOT_DIR/components/oe_gfx/include" \
  -I"$ROOT_DIR/components/oe_ui/include" \
  -I"$ROOT_DIR/components/oe_lvgl_compat/include" \
  -I"$ROOT_DIR/components/oe_xml_rt/include" \
  -I"$ROOT_DIR/oe_demos/demos" \
  "$ROOT_DIR/components/oe_gfx/src/oe_gfx.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_core.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_props.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_widgets.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_image.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_scale_pool.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_render.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_scale.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_picker.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_tile.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_grid.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_grad.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_screen.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_list.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_msgbox.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_menu.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_tabview.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_p3.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_compat.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_display.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_list.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_msgbox.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_menu.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_tabview.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_p3.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_styles.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_grad.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_subjects.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_anim.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_translation.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_ext_media.cpp" \
  "$ROOT_DIR/components/oe_xml_rt/src/oe_xml_rt.cpp" \
  "$ROOT_DIR/tests/test_render.cpp" \
  "$FONTS_OBJ" "${IMG_OBJS[@]}" \
  -o "$RENDER_BIN"

"$RENDER_BIN"

# ---------------------------------------------------------------------------
# Native app suite (oe-studio native target, T103..T105): generated oe_ui C linked against oe_ui and
# oe_gfx only — no oe_lvgl_compat source is in this program.
# ---------------------------------------------------------------------------
NATIVE_BIN="${OUT_BIN}_native"
NATIVE_GEN_OBJS=()
for gen_c in "$ROOT_DIR/examples/oe_xml/watch/gen_native/watch_gen.c" "$ROOT_DIR/examples/oe_xml/fitness/gen_native/fitness_gen.c"; do
  gen_o="${OUT_BIN}_native_$(basename "$gen_c" .c).o"
  "$CC" -std=c11 "${SAN_FLAGS[@]}" -Wall -Wextra -Werror -c -DOE_UI_GRADIENTS=1 \
    -I"$ROOT_DIR/tests/host_stubs" -I"$ROOT_DIR/components/oe_hal/include" -I"$ROOT_DIR/components/oe_co5300/include" \
    -I"$ROOT_DIR/components/oe_cst9217/include" -I"$ROOT_DIR/components/oe_gfx/include" \
    -I"$ROOT_DIR/components/oe_ui/include" \
    "$gen_c" -o "$gen_o"
  NATIVE_GEN_OBJS+=("$gen_o")
done
"$CXX" -std=c++20 "${SAN_FLAGS[@]}" -Wall -Wextra -Werror -DOE_UI_GRADIENTS=1 \
  -I"$ROOT_DIR/tests/host_stubs" \
  -I"$ROOT_DIR/components/oe_hal/include" \
  -I"$ROOT_DIR/components/oe_co5300/include" \
  -I"$ROOT_DIR/components/oe_cst9217/include" \
  -I"$ROOT_DIR/components/oe_gfx/include" \
  -I"$ROOT_DIR/components/oe_ui/include" \
  "$ROOT_DIR/components/oe_gfx/src/oe_gfx.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_core.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_props.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_widgets.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_image.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_scale_pool.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_render.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_scale.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_picker.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_tile.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_grid.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_grad.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_screen.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_list.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_msgbox.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_menu.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_tabview.cpp" \
  "$ROOT_DIR/tests/test_native_app.cpp" \
  "$FONTS_OBJ" "${NATIVE_GEN_OBJS[@]}" \
  -o "$NATIVE_BIN"

"$NATIVE_BIN"
