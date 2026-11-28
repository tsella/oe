#!/usr/bin/env python3
# Copyright (c) 2026 Tom Sella (@tsella)
# SPDX-License-Identifier: MIT
"""Validate boards/<id>/board.yaml and generate oe_board_config.h, variants.inc, and board docs."""

import argparse
import json
import pathlib
import sys

try:
    import yaml
except ImportError:
    sys.stderr.write("gen_board.py: PyYAML is required. Install with: pip install -r tools/requirements.txt\n")
    sys.exit(1)

try:
    import jsonschema
except ImportError:
    jsonschema = None

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SCHEMA_PATH = REPO_ROOT / "boards" / "board.schema.json"

PIXFMT_MAP = {
    "rgb565_be": "OE_PIXFMT_RGB565_BE_ID",
    "rgb565_le": "OE_PIXFMT_RGB565_LE_ID",
    "rgb666": "OE_PIXFMT_RGB666_ID",
    "rgb888": "OE_PIXFMT_RGB888_ID",
}


def c_str(val) -> str:
    s = str(val).replace("\\", "\\\\").replace('"', '\\"').replace("\n", " ").replace("\r", " ")
    return f'"{s}"'


def load_board(board_dir: pathlib.Path):
    yaml_path = board_dir / "board.yaml"
    if not yaml_path.is_file():
        raise SystemExit(f"gen_board.py: missing {yaml_path}")
    data = yaml.safe_load(yaml_path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise SystemExit(f"gen_board.py: {yaml_path} must be a YAML mapping")

    if jsonschema is not None and SCHEMA_PATH.is_file():
        schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
        jsonschema.validate(instance=data, schema=schema)
    else:
        for req in ("schema_version", "id", "identity", "mcu", "memory", "components", "pins", "display", "quirks"):
            if req not in data:
                raise SystemExit(f"gen_board.py: {yaml_path} missing required field '{req}'")
        if data["schema_version"] != 1:
            raise SystemExit(f"gen_board.py: unsupported schema_version {data['schema_version']}")

    # Check display bounds vs GRAM width
    disp = data["display"]
    col_off = int(disp.get("col_offset", 0))
    row_off = int(disp.get("row_offset", 0))
    gram_w = int(disp.get("gram_width", disp["width"] + col_off))
    if disp["width"] + col_off > gram_w:
        raise SystemExit(
            f"gen_board.py: {yaml_path}: display.width ({disp['width']}) + col_offset ({col_off}) > gram_width ({gram_w})"
        )

    # Check duplicate static GPIO pins
    seen_gpios = {}
    for net, val in (data.get("pins") or {}).items():
        if isinstance(val, int) and not isinstance(val, bool):
            if val in seen_gpios:
                raise SystemExit(
                    f"gen_board.py: {yaml_path}: duplicate GPIO {val} for '{seen_gpios[val]}' and '{net}'"
                )
            seen_gpios[val] = net
    return data


def has_role(data, role, ref=None):
    for comp in data.get("components") or []:
        if comp.get("role") == role and comp.get("driver"):
            if ref is None or comp.get("ref") == ref:
                return 1
    return 0


def find_comp(data, role, ref=None):
    for comp in data.get("components") or []:
        if comp.get("role") == role:
            if ref is None or comp.get("ref") == ref:
                return comp
    return None


def emit_config_h(data, rotation_override=None, disable_wifi=False):
    disp = data["display"]
    panel_w = int(disp["width"])
    panel_h = int(disp["height"])
    rot = int(rotation_override if rotation_override is not None else disp.get("rotation", 0))
    if rot not in (0, 90, 180, 270):
        raise SystemExit(f"gen_board.py: invalid rotation {rot} (expected 0, 90, 180, 270)")
    col_off = int(disp.get("col_offset", 0))
    row_off = int(disp.get("row_offset", 0))
    gram_w = int(disp.get("gram_width", panel_w + col_off))
    if rot in (90, 270):
        disp_w, disp_h = panel_h, panel_w
        eff_col_off, eff_row_off = row_off, col_off
    else:
        disp_w, disp_h = panel_w, panel_h
        eff_col_off, eff_row_off = col_off, row_off
    if panel_w + col_off > gram_w:
        raise SystemExit(
            f"gen_board.py: panel width ({panel_w}) + col_offset ({col_off}) > gram_width ({gram_w})"
        )

    shape_round = 1 if disp["shape"] == "round" else 0
    pixfmt = PIXFMT_MAP[disp["pixfmt"]]
    align_px = int(disp.get("align_px", 1))
    pclk_mhz = int(disp.get("pclk_mhz", 80))
    has_hw_bright = 1 if disp.get("brightness", "none") != "none" else 0
    frame_budget = int((data.get("perf") or {}).get("frame_budget_us", 16000))
    has_wifi = 0 if disable_wifi else has_role(data, "radio")

    buses = data.get("buses") or {}
    i2c0 = buses.get("i2c0") or {}
    i2c_pins = i2c0.get("pins") or {}
    i2c_sda = int(i2c_pins.get("sda", -1))
    i2c_scl = int(i2c_pins.get("scl", -1))
    i2c_hz = int(i2c0.get("freq_hz", 400000))

    rf = data.get("rf") or {}
    rf_tx_qdbm = int(rf.get("max_tx_power_qdbm", 52))
    rf_ht20 = 1 if rf.get("bandwidth", "ht20") == "ht20" else 0

    imu_comp = find_comp(data, "imu") or {}
    imu_mount = (imu_comp.get("config") or {}).get("mount") or {}
    touch_comp = find_comp(data, "touch") or {}
    touch_cfg = touch_comp.get("config") or {}
    touch_rot180 = 1 if touch_cfg.get("rotate_180", False) else 0

    lines = [
        "// GENERATED by tools/gen_board.py from board.yaml — DO NOT EDIT",
        "// Copyright (c) 2026 Tom Sella (@tsella)",
        "// SPDX-License-Identifier: MIT",
        "#pragma once",
        "",
        f"#define OE_BOARD_ID_STR            {c_str(data['id'])}",
        f"#define OE_BOARD_NAME_STR          {c_str(data['identity']['name'])}",
        f"#define OE_BOARD_VENDOR_STR        {c_str(data['identity']['vendor'])}",
        "",
        "// Display geometry (logical size after rotation)",
        f"#define OE_PANEL_W                 {panel_w}",
        f"#define OE_PANEL_H                 {panel_h}",
        "#ifndef OE_DISP_W",
        f"#define OE_DISP_W                  {disp_w}",
        "#endif",
        "#ifndef OE_DISP_H",
        f"#define OE_DISP_H                  {disp_h}",
        "#endif",
        "#ifndef OE_DISP_COL_OFFSET",
        f"#define OE_DISP_COL_OFFSET         {eff_col_off}",
        "#endif",
        "#ifndef OE_DISP_ROW_OFFSET",
        f"#define OE_DISP_ROW_OFFSET         {eff_row_off}",
        "#endif",
        "#ifndef OE_DISP_X_GAP",
        f"#define OE_DISP_X_GAP              {eff_col_off}",
        "#endif",
        "#ifndef OE_DISP_ALIGN_PX",
        f"#define OE_DISP_ALIGN_PX           {align_px}",
        "#endif",
        f"#define OE_DISP_GRAM_W             {gram_w}",
        "#ifndef OE_DISP_SHAPE_ROUND",
        f"#define OE_DISP_SHAPE_ROUND        {shape_round}",
        "#endif",
        f"#define OE_DISP_PIXFMT             {pixfmt}",
        f"#define OE_DISP_ROTATION           {rot}",
        f"#define OE_DISP_PCLK_MHZ           {pclk_mhz}",
        f"#define OE_DISP_HAS_HW_BRIGHTNESS  {has_hw_bright}",
        f"#define OE_BOARD_FRAME_BUDGET_US   {frame_budget}",
        "",
        "// Board capabilities (compile-time; runtime presence still checked per INV-BD4)",
        f"#define OE_BOARD_HAS_TOUCH         {has_role(data, 'touch')}",
        f"#define OE_BOARD_HAS_BTN_BOOT      {has_role(data, 'button', 'btn_boot')}",
        f"#define OE_BOARD_HAS_BTN_PWR       {has_role(data, 'button', 'btn_pwr')}",
        f"#define OE_BOARD_HAS_IMU           {has_role(data, 'imu')}",
        f"#define OE_BOARD_HAS_AUDIO_OUT     {has_role(data, 'audio_out')}",
        f"#define OE_BOARD_HAS_AUDIO_IN      {has_role(data, 'audio_in')}",
        f"#define OE_BOARD_HAS_RTC           {has_role(data, 'rtc')}",
        f"#define OE_BOARD_HAS_PMIC          {has_role(data, 'pmic')}",
        f"#define OE_BOARD_HAS_IOEXP         {has_role(data, 'ioexp')}",
        f"#define OE_BOARD_HAS_SD            {has_role(data, 'storage')}",
        f"#define OE_BOARD_HAS_WIFI          {has_wifi}",
        "",
        "// Bus & RF defaults",
        f"#define OE_BOARD_I2C0_SDA          {i2c_sda}",
        f"#define OE_BOARD_I2C0_SCL          {i2c_scl}",
        f"#define OE_BOARD_I2C0_FREQ_HZ      {i2c_hz}",
        f"#define OE_BOARD_RF_MAX_TX_QDBM    {rf_tx_qdbm}",
        f"#define OE_BOARD_RF_HT20           {rf_ht20}",
        "",
        "// Sensor & touch mounting",
        f"#define OE_BOARD_TOUCH_ROTATE_180  {touch_rot180}",
        f"#define OE_BOARD_IMU_SWAP_XY       {1 if imu_mount.get('swap_xy', False) else 0}",
        f"#define OE_BOARD_IMU_INVERT_X      {1 if imu_mount.get('invert_x', False) else 0}",
        f"#define OE_BOARD_IMU_INVERT_Y      {1 if imu_mount.get('invert_y', False) else 0}",
        f"#define OE_BOARD_IMU_INVERT_Z      {1 if imu_mount.get('invert_z', False) else 0}",
        "",
    ]
    return "\n".join(lines)


def emit_variants_inc(data):
    variants = (data.get("identity") or {}).get("variants") or [{"id": "default", "name": "Default", "pins": {}}]
    lines = [
        "// GENERATED by tools/gen_board.py from board.yaml — DO NOT EDIT",
        "typedef struct {",
        "    const char *id;",
        "    const char *name;",
        "    int8_t      lcd_rst_gpio;",
        "    int8_t      tp_rst_gpio;",
        "    int8_t      i2s_mclk_gpio;",
        "    int8_t      pwr_btn_gpio;",
        "    int8_t      pwr_btn_exp_bit;",
        "    bool        pwr_btn_active_high;",
        "} oe_board_variant_pins_t;",
        "",
        f"static const oe_board_variant_pins_t k_board_variants[{len(variants)}] = {{",
    ]
    for v in variants:
        pins = v.get("pins") or {}
        lcd_rst = int(pins["LCD_RST"]) if isinstance(pins.get("LCD_RST"), int) else -1
        tp_rst = int(pins["TP_RST"]) if isinstance(pins.get("TP_RST"), int) else -1
        mclk = int(pins["I2S_MCLK"]) if isinstance(pins.get("I2S_MCLK"), int) else -1
        pwr = pins.get("PWR_BTN")
        pwr_gpio, pwr_bit, pwr_high = -1, -1, "true"
        if isinstance(pwr, dict):
            if "gpio" in pwr:
                pwr_gpio = int(pwr["gpio"])
            if "bit" in pwr:
                pwr_bit = int(pwr["bit"])
            pwr_high = "true" if pwr.get("active", "high") == "high" else "false"
        elif isinstance(pwr, int):
            pwr_gpio = pwr
        lines.append(
            f'    {{ "{v["id"]}", "{v["name"]}", {lcd_rst}, {tp_rst}, {mclk}, {pwr_gpio}, {pwr_bit}, {pwr_high} }},'
        )
    lines.append("};")
    lines.append(f"#define OE_BOARD_VARIANT_COUNT {len(variants)}")
    lines.append("")
    return "\n".join(lines)


def emit_board_reqs_cmake(data, repo_root, disable_wifi=False):
    reqs = ["oe_hal", "oe_i2c_bus"]
    comp_dir = repo_root / "components"
    for c in data.get("components") or []:
        drv = c.get("driver")
        role = c.get("role")
        if drv == "oe_wifi" and disable_wifi:
            continue
        if isinstance(drv, str) and drv and drv not in reqs:
            if (comp_dir / drv / "CMakeLists.txt").exists():
                reqs.append(drv)
        if role == "pmic" and "oe_power" not in reqs:
            if (comp_dir / "oe_power" / "CMakeLists.txt").exists():
                reqs.append("oe_power")
    return (
        f"# Auto-generated by tools/gen_board.py from boards/{data['id']}/board.yaml. Do not edit.\n"
        f"set(OE_BOARD_REQUIRES {' '.join(reqs)})\n"
    )


def emit_markdown(data):
    ident = data["identity"]
    disp = data["display"]
    mcu = data["mcu"]
    mem = data["memory"]
    lines = [
        f"# {ident['vendor']} {ident['name']}",
        "",
        f"* **Board ID**: `{data['id']}`",
        f"* **SoC / Module**: `{mcu['module']}` (`{mcu['soc']}` @ {mcu.get('cpu_mhz', 0)} MHz)",
        f"* **Memory**: {mem['flash']['size_mb']} MB Flash ({mem['flash']['mode'].upper()} @ {mem['flash']['freq_mhz']} MHz), "
        f"{mem['psram']['size_mb']} MB PSRAM ({mem['psram']['mode'].upper()})",
        f"* **Display**: {disp['width']}×{disp['height']} {disp['shape']} (`{disp['pixfmt']}`, col offset {disp.get('col_offset', 0)}, align {disp.get('align_px', 1)} px)",
        f"* **Frame Budget**: {(data.get('perf') or {}).get('frame_budget_us', 16000)} µs",
        "",
        "## Components",
        "",
        "| Ref | Role | Part | Driver | Bus / Addr | Required |",
        "| :--- | :--- | :--- | :--- | :--- | :-: |",
    ]
    for c in data.get("components") or []:
        bus = c.get("bus") or "—"
        addr = f" `0x{c['addr']:02X}`" if isinstance(c.get("addr"), int) else ""
        drv = f"`{c['driver']}`" if c.get("driver") else "*(none)*"
        req = "yes" if c.get("required", True) else "no"
        lines.append(f"| `{c['ref']}` | `{c['role']}` | {c['part']} | {drv} | {bus}{addr} | {req} |")

    if data.get("quirks"):
        lines += [
            "",
            "## Hardware Quirks",
            "",
            "| ID | Severity | Applies To | Summary | Handled By |",
            "| :--- | :--- | :--- | :--- | :--- |",
        ]
        for q in data["quirks"]:
            lines.append(
                f"| `{q['id']}` | `{q.get('severity', '')}` | `{q['applies_to']}` | {q['summary']} | `{q['handled_by']}` |"
            )
    lines.append("")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description="Validate board.yaml and generate C headers / Markdown docs.")
    ap.add_argument("board_dir", help="Path to boards/<id> directory")
    ap.add_argument("--out-dir", help="Directory to write oe_board_config.h and variants.inc")
    ap.add_argument("--rotation", type=int, default=None, help="Override display rotation (0/90/180/270)")
    ap.add_argument("--no-wifi", action="store_true", help="Force OE_BOARD_HAS_WIFI=0")
    ap.add_argument("--markdown", help="Optional path to write generated Markdown summary")
    args = ap.parse_args()

    board_dir = pathlib.Path(args.board_dir).resolve()
    data = load_board(board_dir)

    if args.out_dir:
        out = pathlib.Path(args.out_dir)
        out.mkdir(parents=True, exist_ok=True)
        cfg_h = emit_config_h(data, rotation_override=args.rotation, disable_wifi=args.no_wifi)
        var_inc = emit_variants_inc(data)
        reqs_cmake = emit_board_reqs_cmake(data, REPO_ROOT, disable_wifi=args.no_wifi)
        for name, content in (
            ("oe_board_config.h", cfg_h),
            ("variants.inc", var_inc),
            ("board_reqs.cmake", reqs_cmake),
        ):
            target = out / name
            if not target.exists() or target.read_text(encoding="utf-8") != content:
                target.write_text(content, encoding="utf-8")

    if args.markdown:
        md = pathlib.Path(args.markdown)
        md.parent.mkdir(parents=True, exist_ok=True)
        md.write_text(emit_markdown(data), encoding="utf-8")

    print(f"gen_board.py: OK ({data['id']}: {data['display']['width']}x{data['display']['height']} {data['display']['shape']})")


if __name__ == "__main__":
    main()
