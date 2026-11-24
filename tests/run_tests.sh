#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_BIN="/tmp/oe_optimi_test_sm"

CXX="${CXX:-clang++}"
"$CXX" -std=c++20 -O2 -Wall -Wextra -Werror \
  -I"$ROOT_DIR/components/oe_wifi/include" \
  -I"$ROOT_DIR/components/oe_co5300/include" \
  -I"$ROOT_DIR/components/oe_cst9217/include" \
  -I"$ROOT_DIR/components/oe_es8311/include" \
  -I"$ROOT_DIR/components/oe_gfx/include" \
  -I"$ROOT_DIR/components/oe_ui/include" \
  -I"$ROOT_DIR/components/oe_lvgl_compat/include" \
  -I"$ROOT_DIR/components/oe_shader/include" \
  -I"$ROOT_DIR/components/oe_power/include" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_core.cpp" \
  "$ROOT_DIR/components/oe_ui/src/oe_ui_widgets.cpp" \
  "$ROOT_DIR/components/oe_lvgl_compat/src/oe_lvgl_compat.cpp" \
  "$ROOT_DIR/components/oe_shader/src/oe_shader_math.cpp" \
  "$ROOT_DIR/tests/test_state_machines.cpp" \
  -o "$OUT_BIN"

"$OUT_BIN"
