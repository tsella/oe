// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// `oe` XML → native oe_ui C (the default target; docs/OE_NATIVE_TARGET.md).
//
// The same project, API shape and pixels as the LVGL target (lib/gen.js), with no LVGL shim:
//   * widgets, geometry and looks are oe_ui / oe_ui_props calls (the property rules the shim uses);
//   * a look with state variants (.pressed, .checked, ...) becomes a cascade function re-run on
//     every state change of its object (ctx->on_state_change), applied in LVGL's precedence order;
//   * state vars are a struct; each setter calls the update functions of the bindings that read
//     the var (known here), kept in a small table of (object, update) slots;
//   * *_async setters store into an atomic slot drained by the frame hook;
//   * translations are string tables; tagged labels are bindings on the language.
// Statements are emitted in the same order as the LVGL target, so both build the same tree.

import fs from 'node:fs';
import { decodePng } from './png.js';
import { LOOK_PROPS, SYMBOLS } from './schema.js';
import { cstr, hex6, intLit, isInput, inputOrNumC, inputOrBoolC, inputOrStrC, STR_BUF, REVERSE_ANIM, makeExpr, helpersC, studioBlock, imageBytes } from './gen_common.js';

const TEXT_PROPS = new Set(['text-color', 'font', 'text-align', 'line-space']);
const GRAD_PROPS = new Set(['bg-grad', 'grad-dir', 'main-stop', 'grad-stop']);
// The fonts oe_lvgl_compat maps LVGL's Montserrat sizes to (lv_font_montserrat_N)
const FONTS = { 12: 'oe_font_pixel_14', 14: 'oe_font_ui_15', 16: 'oe_font_ui_15', 18: 'oe_font_ui_20', 20: 'oe_font_ui_20',
  24: 'oe_font_ui_26', 26: 'oe_font_ui_26', 28: 'oe_font_ui_26', 44: 'oe_font_num_44', 48: 'oe_font_num_44' };
const PARTS = { main: 'OE_UI_PART_MAIN', indicator: 'OE_UI_PART_INDICATOR', knob: 'OE_UI_PART_KNOB', items: 'OE_UI_PART_ITEMS', selected: 'OE_UI_PART_SELECTED' };
const STATES = { pressed: 'OE_UI_STATE_PRESSED', checked: 'OE_UI_STATE_CHECKED', disabled: 'OE_UI_STATE_DISABLED', focused: 'OE_UI_STATE_FOCUSED' };
// LVGL precedence: a later state in this list wins over an earlier one (LV_STATE_* value order)
const STATE_ORDER = [null, 'checked', 'focused', 'pressed', 'disabled'];
const EVENTS = { tap: 'OE_UI_EV_CLICKED', press: 'OE_UI_EV_PRESSED', release: 'OE_UI_EV_RELEASED', long: 'OE_UI_EV_LONG_PRESSED',
  change: 'OE_UI_EV_VALUE_CHANGED', load: 'OE_UI_EV_SCREEN_LOADED', unload: 'OE_UI_EV_SCREEN_UNLOADED' };
const ANIM = (a) => `OE_UI_SCR_ANIM_${a.toUpperCase().replace('-', '_')}`;
const EASES = { linear: 'oe_ui_anim_path_linear', 'ease-in': 'oe_ui_anim_path_ease_in', 'ease-out': 'oe_ui_anim_path_ease_out',
  'ease-in-out': 'oe_ui_anim_path_ease_in_out', overshoot: 'oe_ui_anim_path_overshoot', bounce: 'oe_ui_anim_path_bounce', step: 'oe_ui_anim_path_step' };
const ANCHOR = { 'top-left': 'TOP_LEFT', 'top-mid': 'TOP_MID', 'top-right': 'TOP_RIGHT', 'left-mid': 'LEFT_MID', center: 'CENTER',
  'right-mid': 'RIGHT_MID', 'bottom-left': 'BOTTOM_LEFT', 'bottom-mid': 'BOTTOM_MID', 'bottom-right': 'BOTTOM_RIGHT' };
// oe_ui has no space-around / space-evenly: the shim maps both to space-between
const FLEX = { start: 'OE_UI_ALIGN_START', center: 'OE_UI_ALIGN_CENTER', end: 'OE_UI_ALIGN_END', between: 'OE_UI_ALIGN_SPACE_BETWEEN', around: 'OE_UI_ALIGN_SPACE_BETWEEN', evenly: 'OE_UI_ALIGN_SPACE_BETWEEN' };
const DIRS = { all: 'OE_UI_DIR_ALL', hor: 'OE_UI_DIR_HOR', ver: 'OE_UI_DIR_VER', left: 'OE_UI_DIR_LEFT', right: 'OE_UI_DIR_RIGHT', top: 'OE_UI_DIR_TOP', bottom: 'OE_UI_DIR_BOTTOM', none: 'OE_UI_DIR_NONE' };
const SCALE_MODES = { 'round-inner': 'OE_UI_SCALE_ROUND_INNER', 'round-outer': 'OE_UI_SCALE_ROUND_OUTER', 'horizontal-top': 'OE_UI_SCALE_HORIZONTAL_TOP',
  'horizontal-bottom': 'OE_UI_SCALE_HORIZONTAL_BOTTOM', 'vertical-left': 'OE_UI_SCALE_VERTICAL_LEFT', 'vertical-right': 'OE_UI_SCALE_VERTICAL_RIGHT' };
const BM_CTRL = { hidden: 'OE_UI_BM_CTRL_HIDDEN', disabled: 'OE_UI_BM_CTRL_DISABLED', checkable: 'OE_UI_BM_CTRL_CHECKABLE',
  checked: 'OE_UI_BM_CTRL_CHECKED', 'click-trig': 'OE_UI_BM_CTRL_CLICK_TRIG', 'no-repeat': 'OE_UI_BM_CTRL_NO_REPEAT' };
const TALIGN = { auto: 'OE_UI_TEXT_AUTO', left: 'OE_UI_TEXT_LEFT', center: 'OE_UI_TEXT_CENTER', right: 'OE_UI_TEXT_RIGHT' };
const GRAD_DIR = { none: 'OE_UI_GRAD_DIR_NONE', ver: 'OE_UI_GRAD_DIR_VER', hor: 'OE_UI_GRAD_DIR_HOR' };
const KB_LANGS = { en: 'OE_UI_KB_EN', he: 'OE_UI_KB_HE', ar: 'OE_UI_KB_AR', es: 'OE_UI_KB_ES', ru: 'OE_UI_KB_RU' };
const CTYPE = { int: 'int32_t', float: 'float', bool: 'bool', color: 'oe_ui_color_t', string: 'const char *' };

const rgb = (n) => `{ 0x${((n >> 16) & 255).toString(16).padStart(2, '0')}, 0x${((n >> 8) & 255).toString(16).padStart(2, '0')}, 0x${(n & 255).toString(16).padStart(2, '0')} }`;

/** Q15 lookup table of a CSS-style cubic bezier easing (y over 33 evenly spaced x). */
function bezierLut([x1, y1, x2, y2]) {
  const bz = (a, b, s) => 3 * a * s * (1 - s) * (1 - s) + 3 * b * s * s * (1 - s) + s * s * s;
  const out = [];
  for (let i = 0; i <= 32; i++) {
    const x = i / 32;
    let lo = 0, hi = 1;
    for (let k = 0; k < 40; k++) { const m = (lo + hi) / 2; if (bz(x1, x2, m) < x) lo = m; else hi = m; }
    out.push(Math.round(bz(y1, y2, (lo + hi) / 2) * 32768));
  }
  return out;
}

export function generateNative(model) {
  const P = model.name;
  const PU = P.toUpperCase();
  const U = `${P}_ui`;
  const S = `${P}_st`;
  const used = new Set();
  const stubs = new Set();
  const fwd = new Set();
  const stats = { objects: 0, cascades: 0, bindings: 0, handlers: 0 };
  let uid = 0;
  const nid = (p) => `${P}_${p}${uid++}`;
  const fail = (what) => { throw new Error(`the native target does not support ${what} yet: use <oe-project target="lvgl"> (docs/OE_NATIVE_TARGET.md)`); };

  // ---------------- values ----------------
  const colorC = (v) => (isInput(v) ? `in_${v.name}` : `oe_ui_hex(${hex6(v)})`);
  const varType = (name) => model.vars[name].type;
  const varC = (name) => `${S}.${name}`;
  const { exprC, strExprC } = makeExpr({ P, used, varC, varType, colorC: (v) => `oe_ui_hex(${hex6(v)})`, colorEq: (x, y) => { used.add('ceq'); return `${P}_color_eq(${x}, ${y})`; } });
  const constC = (v) => (v.type === 'color' ? `oe_ui_hex(${hex6(v.v)})` : typeof v.v === 'string' ? cstr(v.v) : typeof v.v === 'boolean' ? (v.v ? 'true' : 'false') : typeof v.v === 'number' && Number.isInteger(v.v) ? intLit(v.v) : String(v.v));
  const isExpr = (v) => Boolean(v && typeof v === 'object' && v.k === 'expr');

  const lookValueC = (prop, v) => {
    const spec = LOOK_PROPS[prop];
    if (isInput(v)) return `in_${v.name}`;
    switch (spec.type) {
      case 'color': return colorC(v);
      case 'opa': return `(uint8_t)${v}`;
      case 'bool': return v ? 'true' : 'false';
      case 'enum':
        if (prop === 'text-align') return TALIGN[v];
        if (prop === 'font') return `&${FONTS[v]}`;
        break;
      default: return typeof v === 'number' && Number.isInteger(v) ? intLit(v) : String(v);
    }
    return String(v);
  };
  /** One property write on `o` (a C lvalue); `v` is its C value. */
  const propC = (o, prop, part, state, v) => {
    const pt = PARTS[part || 'main'];
    switch (prop) {
      case 'bg': return `oe_ui_prop_bg_color(ctx, ${o}, ${pt}, ${state ? STATES[state] : '0'}, ${v});`;
      case 'bg-opa': return `oe_ui_prop_bg_opa(ctx, ${o}, ${v});`;
      case 'border': return `oe_ui_prop_border_width(ctx, ${o}, ${v});`;
      case 'border-color': return `oe_ui_prop_border_color(ctx, ${o}, ${v});`;
      case 'radius': return `oe_ui_prop_radius(ctx, ${o}, ${v});`;
      case 'pad': return `oe_ui_prop_pad_all(ctx, ${o}, ${v});`;
      case 'pad-row': case 'pad-col': return `oe_ui_prop_pad_gap(ctx, ${o}, ${v});`;
      case 'text-color': return `oe_ui_prop_text_color(ctx, ${o}, ${pt}, ${v});`;
      case 'text-align': return `oe_ui_prop_text_align(ctx, ${o}, ${v});`;
      case 'font': return `oe_ui_prop_text_font(ctx, ${o}, ${v});`;
      case 'line-space': return `oe_ui_prop_text_line_space(ctx, ${o}, ${v});`;
      case 'line-width': return `oe_ui_prop_line_width(ctx, ${o}, ${pt}, ${v});`;
      case 'line-color': return `oe_ui_prop_line_color(ctx, ${o}, ${pt}, ${v});`;
      case 'line-rounded': return `oe_ui_prop_line_rounded(ctx, ${o}, ${v});`;
      case 'arc-width': return `oe_ui_prop_arc_width(ctx, ${o}, ${v});`;
      case 'arc-color': return `oe_ui_prop_arc_color(ctx, ${o}, ${pt}, ${v});`;
      case 'arc-rounded': return `oe_ui_prop_arc_rounded(ctx, ${o}, ${pt}, ${v});`;
      case 'image-recolor': return `oe_ui_prop_image_recolor(ctx, ${o}, ${v});`;
      case 'image-recolor-opa': return `oe_ui_prop_image_recolor_opa(ctx, ${o}, ${v});`;
      case 'image-opa': return `oe_ui_prop_image_opa(ctx, ${o}, ${v});`;
      case 'length': return `oe_ui_prop_length(ctx, ${o}, ${pt}, ${v});`;
    }
    throw new Error(`look property ${prop} has no native form`);
  };

  /**
   * Constructor-default reset statement(s) for `(part, prop)` when a stateful cascade modifies
   * `.pressed` / `.checked` / `.disabled` / `.focused` without an explicit base (`state === null`)
   * entry. Uses single-line helper calls with no `{}` braces so cascade structure stays flat.
   */
  const NO_BG_KINDS = new Set(['label', 'symbol', 'checkbox', 'spinner', 'led', 'line', 'image', 'imagebutton', 'scale', 'tileview', 'tile', 'tab', 'menu-page', 'menu-item', 'button-label']);
  const defaultPropStmts = (target, kind, attrs, prop, part, statesTouched) => {
    const pt = part || 'main';
    const isScrollBox = kind === 'box' && attrs?.scrollable === true;
    const isInputScrollBox = kind === 'box' && isInput(attrs?.scrollable);
    switch (prop) {
      case 'bg': {
        if (pt === 'items') {
          const out = [propC(target, 'bg', 'items', null, kind === 'buttonmatrix' ? 'ctx->theme.bg_card_elevated' : 'ctx->theme.bg_card')];
          if (statesTouched?.has('checked')) out.push(propC(target, 'bg', 'items', 'checked', 'ctx->theme.primary'));
          return out;
        }
        if (pt === 'indicator' || pt === 'knob' || pt === 'selected') {
          const col = kind === 'switch' ? 'ctx->theme.success' : kind === 'arc' ? 'ctx->theme.warning' : kind === 'bar' ? 'ctx->theme.secondary' : kind === 'scale' ? 'ctx->theme.text_primary' : 'ctx->theme.primary';
          return [propC(target, 'bg', pt, null, col)];
        }
        if (kind === 'page') return [propC(target, 'bg', 'main', null, 'ctx->theme.bg_canvas')];
        if (kind === 'button') return [propC(target, 'bg', 'main', null, 'ctx->theme.primary')];
        if (kind === 'dropdown' || kind === 'textarea' || kind === 'menu-section') return [propC(target, 'bg', 'main', null, 'ctx->theme.bg_card_elevated')];
        if (kind === 'slider' || kind === 'bar' || kind === 'arc' || kind === 'switch') return [propC(target, 'bg', 'main', null, 'ctx->theme.track')];
        if (isInputScrollBox) { used.add('box_def_bg'); return [`${P}_box_def_bg(ctx, ${target});`]; }
        if (isScrollBox || NO_BG_KINDS.has(kind)) { used.add('clear_bg'); return [`${P}_clear_bg(ctx, ${target});`]; }
        return [propC(target, 'bg', 'main', null, 'ctx->theme.bg_card')];
      }
      case 'bg-opa':
        if (isScrollBox || NO_BG_KINDS.has(kind)) { used.add('reset_opa'); return [`${P}_reset_opa(ctx, ${target});`]; }
        return [propC(target, 'bg-opa', pt, null, '(uint8_t)255')];
      case 'border': {
        const has1 = (kind === 'box' && !isScrollBox) || ['button', 'dropdown', 'textarea', 'chart', 'roller', 'buttonmatrix', 'spinbox', 'list', 'tabview', 'menu'].includes(kind);
        return [propC(target, 'border', pt, null, isInputScrollBox ? `(${target}->type == OE_UI_TYPE_CARD ? 1 : 0)` : has1 ? '1' : '0')];
      }
      case 'border-color':
        return [propC(target, 'border-color', pt, null, ['button', 'dropdown', 'keyboard'].includes(kind) ? 'ctx->theme.primary' : 'ctx->theme.border')];
      case 'radius': {
        const r = isInputScrollBox ? `(${target}->type == OE_UI_TYPE_CARD ? 18 : 0)`
          : kind === 'box' && !isScrollBox ? '18'
          : kind === 'button' || kind === 'bar' ? `(${target}->h / 2)`
          : kind === 'switch' ? '17'
          : kind === 'chart' ? '14'
          : ['dropdown', 'textarea', 'roller', 'buttonmatrix', 'list', 'tabview', 'menu'].includes(kind) ? '12'
          : kind === 'spinbox' || kind === 'menu-section' ? '10'
          : '0';
        return [propC(target, 'radius', pt, null, r)];
      }
      case 'pad': {
        if (kind === 'box' && !isScrollBox && !isInputScrollBox) return [`oe_ui_set_padding(ctx, ${target}, 12, 10);`];
        if (isInputScrollBox) return [`oe_ui_set_padding(ctx, ${target}, ${target}->type == OE_UI_TYPE_CARD ? 12 : 8, ${target}->type == OE_UI_TYPE_CARD ? 10 : 8);`];
        if (kind === 'spinbox' || kind === 'menu-item') return [`oe_ui_set_padding(ctx, ${target}, 10, 0);`];
        if (kind === 'menu-section') return [`oe_ui_set_padding(ctx, ${target}, 0, 4);`];
        const p = isScrollBox || kind === 'table' ? '8' : ['buttonmatrix', 'list', 'menu'].includes(kind) ? '6' : '0';
        return [propC(target, 'pad', pt, null, p)];
      }
      case 'pad-row': case 'pad-col': {
        if (attrs?.gap !== undefined) return [propC(target, prop, pt, null, inputOrNumC(attrs.gap))];
        const g = isScrollBox ? '10' : (kind === 'box' || kind === 'menu-item') ? '8' : (kind === 'buttonmatrix' || kind === 'menu-page') ? '6' : kind === 'menu' ? '4' : kind === 'list' ? '2' : '0';
        return [propC(target, prop, pt, null, g)];
      }
      case 'text-color': {
        const col = pt === 'selected' ? 'oe_ui_hex(0xFFFFFF)' : (kind === 'button' || kind === 'button-label') ? 'oe_ui_hex(0x000000)' : 'ctx->theme.text_primary';
        return [propC(target, 'text-color', pt, null, col)];
      }
      case 'text-align': {
        const al = (kind === 'button' || kind === 'button-label' || kind === 'label' || kind === 'symbol') ? 'OE_UI_TEXT_CENTER' : kind === 'table' ? 'OE_UI_TEXT_AUTO' : 'OE_UI_TEXT_LEFT';
        return [propC(target, 'text-align', pt, null, al)];
      }
      case 'font':
        return [propC(target, 'font', pt, null, kind === 'spinbox' ? '&oe_font_ui_20' : 'ctx->default_font')];
      case 'line-space':
        return [propC(target, 'line-space', pt, null, '12')];
      case 'line-width':
        return [propC(target, 'line-width', pt, null, kind === 'scale' && pt === 'items' ? '1' : '2')];
      case 'line-color':
        return [propC(target, 'line-color', pt, null, kind === 'scale' && pt !== 'indicator' ? 'ctx->theme.text_muted' : 'ctx->theme.text_primary')];
      case 'line-rounded':
        return [propC(target, 'line-rounded', pt, null, 'true')];
      case 'arc-width':
        return [propC(target, 'arc-width', pt, null, kind === 'arc' ? '12' : kind === 'spinner' ? `(${target}->w >= 60 ? 8 : (${target}->w >= 30 ? 5 : 3))` : '2')];
      case 'arc-color': {
        const col = pt === 'indicator' ? (kind === 'arc' ? 'ctx->theme.warning' : kind === 'scale' ? 'ctx->theme.text_primary' : 'ctx->theme.primary')
          : (kind === 'scale' ? 'ctx->theme.text_muted' : 'ctx->theme.track');
        return [propC(target, 'arc-color', pt, null, col)];
      }
      case 'arc-rounded':
        return [propC(target, 'arc-rounded', pt, null, 'true')];
      case 'image-recolor':
        return [propC(target, 'image-recolor', pt, null, 'oe_ui_hex(0x000000)')];
      case 'image-recolor-opa':
        return [propC(target, 'image-recolor-opa', pt, null, '(uint8_t)0')];
      case 'image-opa':
        return [propC(target, 'image-opa', pt, null, '(uint8_t)255')];
      case 'length':
        return [propC(target, 'length', pt, null, pt === 'items' ? '5' : '10')];
    }
    return [];
  };

  /** C value of a bound look property's expression result. */
  const boundValueC = (prop, c) => {
    const t = LOOK_PROPS[prop].type;
    return t === 'color' ? c : t === 'opa' ? `(uint8_t)(${c})` : t === 'bool' ? `(${c}) ? true : false` : `(int32_t)(${c})`;
  };

  // ---------------- looks ----------------
  // look -> [{ part, state, props }] (props grouped by part and state, in first-use order)
  const lookGroups = {};
  for (const [lname, look] of Object.entries(model.looks)) {
    const groups = new Map();
    for (const p of look.props) {
      const key = `${p.part}|${p.state || ''}`;
      if (!groups.has(key)) groups.set(key, { part: p.part, state: p.state || null, props: [] });
      groups.get(key).props.push(p);
    }
    lookGroups[lname] = [...groups.values()];
  }

  // ---------------- assets ----------------
  const assetDefs = [];
  for (const [name, a] of Object.entries(model.assets)) {
    if (!a.path) throw new Error(`asset '${name}' has no resolved file (validate with the project directory)`);
    const img = decodePng(fs.readFileSync(a.path));
    const { rows, alpha } = imageBytes(img);
    assetDefs.push(`static const uint8_t ${P}_img_${name}_map[] = {\n${rows.join('\n')}\n};`);
    // cf: 0x14 RGB565A8, 0x1B RGB565_SWAPPED (LVGL 9 numbering, header.magic set)
    assetDefs.push(`const oe_ui_img_dsc_t ${P}_img_${name} = {\n    { ${alpha ? '0x14' : '0x1B'}, OE_UI_IMG_MAGIC, 0, ${img.w}, ${img.h}, ${img.w * 2}, 0, 0, 0 },\n    sizeof(${P}_img_${name}_map),\n    ${P}_img_${name}_map,\n    NULL,\n    NULL,\n};`);
  }

  // ---------------- runtime tables filled while emitting ----------------
  const handlers = []; // Event handlers and static data
  const bindFns = []; // { name, deps: Set, text }
  const cascFns = []; // Cascade functions (text)
  const sites = []; // Cascade function per site (P_sites[] index)
  const gradDefs = [];
  const usedFades = new Set();
  const trTags = model.strings ? Object.keys(model.strings.table) : [];
  const tagFns = new Map(); // tag -> label binding fn

  let usesKb = false;
  const lines = [];
  const post = [];
  const pvPools = []; // { name, part, inputs: [{ k, t }] }
  let curPart = null;
  let ctxIds = null;
  let fnBinds = 0; // P_bind() sites in the function being emitted
  let fnUses = []; // Parts instantiated by it
  const objSite = new Map(); // C variable -> P_sites index, for the function being emitted

  const idLvalue = (id, local) => (local ? `l_${id}` : `${U}.${id}`);
  const bodyText = (ls) => {
    const text = ls.join('\n');
    return ls.map((l) => {
      const m = /^oe_ui_obj_t \*(o\d+(?:_\w+)?) = (.*)$/.exec(l);
      if (!m) return l;
      const n = (text.match(new RegExp(`\\b${m[1]}\\b`, 'g')) || []).length;
      return n === 1 ? `(void)${m[2]}` : l;
    });
  };

  /** A binding: `body(o, ud)` statements re-run whenever a var in `deps` changes. Returns its fn. */
  const bindByBody = new Map(); // Identical bindings share one function
  const bindFn = (deps, pre, stmt) => {
    const inner = `${pre.map((s) => `    ${s}\n`).join('')}    ${stmt}\n`;
    const key = `${[...new Set(deps)].sort().join(',')}|${inner}`;
    if (bindByBody.has(key)) return bindByBody.get(key);
    const name = nid('b_');
    bindFns.push({ name, deps: new Set(deps), text: `static void ${name}(oe_ui_obj_t *o, oe_ui_obj_t *ud)\n{\n    oe_ui_ctx_t *const ctx = ${P}_ctx;\n${inner}    (void)ctx; (void)ud;\n}` });
    fwd.add(`static void ${name}(oe_ui_obj_t *o, oe_ui_obj_t *ud);`);
    bindByBody.set(key, name);
    return name;
  };
  const register = (into, o, fn, ud = 'NULL') => { into.push(`${P}_bind(${o}, ${fn}, ${ud});`); fnBinds++; stats.bindings++; };

  /** Apply an attribute value: now when constant, or through a binding on the vars it reads. */
  const bind = (o, value, apply, { userData = 'NULL', asString = false } = {}) => {
    if (isExpr(value)) {
      const pre = [];
      const ex = asString ? { c: strExprC(value.ast, pre), t: 'string' } : exprC(value.ast, pre);
      register(post, o, bindFn(value.used, pre, apply('o', ex.c, ex.t, 'ud')), userData);
      return;
    }
    const cv = isInput(value) ? `in_${value.name}` : value && typeof value === 'object' && value.k === 'const' ? constC(value) : typeof value === 'string' ? cstr(value) : typeof value === 'boolean' ? (value ? 'true' : 'false') : typeof value === 'number' && Number.isInteger(value) ? intLit(value) : String(value);
    lines.push(apply(o, cv, typeof value === 'boolean' ? 'bool' : 'int', userData));
  };
  const textArg = (t) => {
    if (t === undefined) return null;
    if (typeof t === 'string') return { lit: t };
    if (t.k === 'input') return { input: `in_${t.name}` };
    if ('lit' in t) return { lit: t.lit };
    if ('tag' in t) return { tag: t.tag };
    return { expr: t };
  };
  const strAttrC = (t, def = '') => {
    if (t === undefined) return cstr(def);
    if (isInput(t)) return `in_${t.name}`;
    if (typeof t === 'object' && 'lit' in t) return cstr(t.lit);
    return inputOrStrC(t, def);
  };
  let usesTr = false;
  const trIdx = (tag) => { usesTr = true; return trTags.indexOf(tag); };
  const tagFn = (tag) => {
    if (!tagFns.has(tag)) tagFns.set(tag, bindFn(['__lang'], [], `oe_ui_label_set_text(ctx, o, ${P}_tr(${trIdx(tag)}));`));
    return tagFns.get(tag);
  };
  const setText = (o, t) => {
    const a = textArg(t);
    if (!a) return;
    if (a.input) lines.push(`oe_ui_label_set_text(ctx, ${o}, ${a.input});`);
    else if (a.lit !== undefined) lines.push(`oe_ui_label_set_text(ctx, ${o}, ${cstr(a.lit)});`);
    else if (a.tag !== undefined) register(lines, o, tagFn(a.tag)); // Set now; again on every language change
    else bind(o, a.expr, (oo, v) => `oe_ui_label_set_text(ctx, ${oo}, ${v});`, { asString: true });
  };

  /** A cascade function and its P_sites[] slot for this body (identical cascades share both). */
  const cascByBody = new Map();
  const cascade = (body) => {
    if (cascByBody.has(body)) return cascByBody.get(body);
    const name = nid('casc_');
    cascFns.push(`static void ${name}(oe_ui_obj_t *o)\n{\n    oe_ui_ctx_t *const ctx = ${P}_ctx;\n${body}\n    (void)ctx;\n}`);
    fwd.add(`static void ${name}(oe_ui_obj_t *o);`);
    sites.push(name);
    stats.cascades++;
    const r = { name, site: sites.length - 1 };
    cascByBody.set(body, r);
    return r;
  };

  /**
   * Looks of one object: named looks (in order), then inline properties. Without state variants
   * they are written once; with them, a cascade function writes every entry whose state the
   * object is in, ordered by LVGL precedence, now and on each state change.
   */
  const applyLooks = (o, w, { textOnly = false, extra = [], label = false, kind = w.kind } = {}) => {
    const entries = [];
    for (const ln of w.attrs.look || []) {
      for (const g of lookGroups[ln]) {
        const props = textOnly ? (g.part === 'main' ? g.props.filter((p) => TEXT_PROPS.has(p.prop)) : []) : g.props;
        if (props.length) entries.push({ state: g.state, props });
      }
    }
    for (const p of [...(w.look || []), ...extra]) {
      if (textOnly && !(p.part === 'main' && TEXT_PROPS.has(p.prop))) continue;
      entries.push({ state: p.state || null, props: [p] });
    }
    // Simple gradient props describe one descriptor per object (stop 0 follows bg_color)
    const grad = { color: 0x000000, dir: 'none', main: 0, stop: 255, set: false };
    for (const e of entries) {
      e.props = e.props.filter((p) => {
        if (!GRAD_PROPS.has(p.prop)) return true;
        if (e.state || isExpr(p.value) || isInput(p.value) || (p.part && p.part !== 'main')) fail('state-specific, bound or part gradient properties');
        grad.set = true;
        if (p.prop === 'bg-grad') grad.color = p.value;
        else if (p.prop === 'grad-dir') grad.dir = p.value === 'ver' || p.value === 'hor' ? p.value : 'none'; // Simple props: vertical / horizontal only
        else if (p.prop === 'main-stop') grad.main = p.value;
        else grad.stop = p.value;
        return false;
      });
    }
    const baseProps = new Set();
    for (const e of entries) {
      if (!e.state) for (const p of e.props) baseProps.add(`${textOnly ? 'main' : p.part || 'main'}|${p.prop}`);
    }
    const stateful = entries.some((e) => e.state && e.props.length);
    let looked = null;
    const pvInputs = new Set(); // Part inputs the cascade reads (kept per instance)
    const write = (e, p, target) => {
      const part = textOnly ? 'main' : p.part;
      if (isInput(p.value)) { pvInputs.add(p.value.name); return propC(target, p.prop, part, e.state, `pv->in_${p.value.name}`); }
      if (isExpr(p.value)) {
        const pre = [];
        const ex = exprC(p.value.ast, pre);
        const s = propC(target, p.prop, part, e.state, boundValueC(p.prop, ex.c));
        return pre.length ? `{\n        ${[...pre, s].join('\n        ')}\n    }` : s;
      }
      return propC(target, p.prop, part, e.state, lookValueC(p.prop, p.value));
    };
    if (!stateful) {
      for (const e of entries) {
        for (const p of e.props) {
          if (isExpr(p.value)) {
            const pre = [];
            const ex = exprC(p.value.ast, pre);
            register(post, o, bindFn(p.value.used, pre, propC('o', p.prop, textOnly ? 'main' : p.part, e.state, boundValueC(p.prop, ex.c))));
          } else lines.push(propC(o, p.prop, textOnly ? 'main' : p.part, e.state, lookValueC(p.prop, p.value)));
        }
      }
    } else {
      const ordered = STATE_ORDER.flatMap((st) => entries.filter((e) => e.state === st));
      const body = [];
      const deps = new Set();
      const emit = (target, ind, only, targetKind) => {
        const missing = new Map(); // `${part}|${prop}` -> { part, prop, states: Set }
        for (const e of ordered) {
          if (!e.state) continue;
          const props = only ? e.props.filter(only) : e.props;
          for (const p of props) {
            const pt = textOnly ? 'main' : p.part || 'main';
            const key = `${pt}|${p.prop}`;
            if (!baseProps.has(key)) {
              if (!missing.has(key)) missing.set(key, { part: pt, prop: p.prop, states: new Set() });
              missing.get(key).states.add(e.state);
            }
          }
        }
        for (const { part, prop, states } of missing.values()) {
          for (const st of defaultPropStmts(target, targetKind, w.attrs, prop, part, states)) body.push(`${ind}${st}`);
        }
        for (const e of ordered) {
          const props = only ? e.props.filter(only) : e.props;
          if (!props.length) continue;
          const stmts = props.map((p) => { if (isExpr(p.value)) p.value.used.forEach((v) => deps.add(v)); return write(e, p, target).replace(/\n {4}/g, `\n${ind}`); });
          if (!e.state) body.push(...stmts.map((x) => `${ind}${x}`));
          else body.push(`${ind}if ((o->state & ${STATES[e.state]}) == ${STATES[e.state]}) {`, ...stmts.map((x) => `${ind}    ${x.replace(/\n/g, '\n    ')}`), `${ind}}`);
        }
      };
      emit('o', '    ', null, kind);
      // A button's text label shows the button's state (LVGL: the label inherits its text style)
      if (label && ordered.some((e) => e.props.some((p) => p.part === 'main' && TEXT_PROPS.has(p.prop)))) {
        body.push('    if (o->child_count && o->children[0]->type == OE_UI_TYPE_LABEL) {', '        oe_ui_obj_t *l = o->children[0];');
        emit('l', '        ', (p) => p.part === 'main' && TEXT_PROPS.has(p.prop), 'button-label');
        body.push('    }');
      }
      let pv = null;
      if (pvInputs.size) {
        // LVGL keeps such values as the object's local style: here, a per-instance table
        pv = nid('pv_');
        const inputs = [...pvInputs];
        pvPools.push({ name: pv, part: curPart, inputs: inputs.map((k) => ({ k, t: CTYPE[model.parts[curPart].inputs[k].type] })) });
        body.unshift(`    const ${pv}_t *pv = ${pv}_find(o);`, '    if (!pv) return;');
        lines.push(`${pv}_put(${o}${inputs.map((k) => `, in_${k}`).join('')});`);
      }
      const { name, site } = cascade(body.join('\n'));
      objSite.set(o, site);
      lines.push(`${P}_site(${o}, ${site});`, `${name}(${o});`);
      looked = { name, site, baseProps, deps };
      if (deps.size) register(post, o, bindFn([...deps], [], `${name}(o);`));
    }
    if (grad.set) {
      const g = nid('grad_');
      gradDefs.push(`static const oe_ui_grad_t ${g} = { { { { 0, 0, 0 }, 255, ${grad.main} }, { ${rgb(grad.color)}, 255, ${grad.stop} } }, 2, ${GRAD_DIR[grad.dir]}, 0, 1, OE_UI_GRAD_F_MAIN_IS_BG, 0, 0, 0, 0, 0, 0 };`);
      lines.push('#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS', `oe_ui_set_bg_grad(ctx, ${o}, &${g});`, '#endif');
    }
    const fname = w.attrs?.fade;
    if (!textOnly && fname && model.fades && Object.hasOwn(model.fades, fname)) {
      const f = model.fades[fname];
      if (!usedFades.has(fname)) {
        usedFades.add(fname);
        gradDefs.push(`static const oe_ui_grad_t ${P}_fade_${fname} = { { { ${rgb(f.from)}, 255, 0 }, { ${rgb(f.to)}, 255, 255 } }, 2, ${GRAD_DIR[f.dir]}, 0, 1, 0, 0, 0, 0, 0, 0, 0 };`);
      }
      lines.push(`oe_ui_prop_bg_color(ctx, ${o}, OE_UI_PART_MAIN, 0, ${colorC(f.from)});`);
      lines.push('#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS', `oe_ui_set_bg_grad(ctx, ${o}, &${P}_fade_${fname});`, '#endif');
    }
    return looked || { name: null, site: -1, baseProps, deps: new Set() };
  };

  const sizeC = (s) => (s && 'pct' in s ? `OE_UI_COORD_PCT(${s.pct})` : s && 'px' in s ? intLit(s.px) : isInput(s) ? `in_${s.name}` : null);
  const applyGeometry = (o, a) => {
    const w = a.w === 'content' ? null : sizeC(a.w), h = a.h === 'content' ? null : sizeC(a.h);
    if (w && h) lines.push(`oe_ui_prop_size(ctx, ${o}, ${w}, ${h});`);
    else if (w) lines.push(`oe_ui_prop_width(ctx, ${o}, ${w});`);
    else if (h) lines.push(`oe_ui_prop_height(ctx, ${o}, ${h});`);
    const off = (p) => (p === undefined || p === 'center' ? 0 : isInput(p) ? `in_${p.name}` : typeof p === 'object' && 'px' in p ? intLit(p.px) : intLit(p));
    let align = a.align;
    if (!align && (a.x === 'center' || a.y === 'center')) align = a.x === 'center' && a.y === 'center' ? 'center' : a.x === 'center' ? 'top-mid' : 'left-mid';
    if (align) lines.push(`oe_ui_prop_align(ctx, ${o}, OE_UI_ANCHOR_${ANCHOR[align]}, ${off(a.x)}, ${off(a.y)});`);
    else if (a.x !== undefined || a.y !== undefined) lines.push(`oe_ui_set_pos(ctx, ${o}, ${off(a.x)}, ${off(a.y)});`);
  };
  const applyFlex = (o, a, isScrollBox = false) => {
    if (!a.flow || a.flow === 'none') {
      if (isScrollBox) lines.push(`oe_ui_prop_flex_flow(ctx, ${o}, OE_UI_LAYOUT_NONE);`);
      return;
    }
    lines.push(`oe_ui_prop_flex_flow(ctx, ${o}, ${a.flow === 'row' ? 'OE_UI_LAYOUT_FLEX_ROW' : 'OE_UI_LAYOUT_FLEX_COL'});`);
    if (a.main || a.cross || isScrollBox) lines.push(`oe_ui_prop_flex_align(ctx, ${o}, ${FLEX[a.main || 'start']}, ${FLEX[a.cross || 'start']});`);
    if (a.gap !== undefined) lines.push(`oe_ui_prop_pad_gap(ctx, ${o}, ${inputOrNumC(a.gap)});`);
  };
  const applyFlags = (o, a) => {
    if (a.hidden === true) lines.push(`oe_ui_prop_add_flags(ctx, ${o}, OE_UI_FLAG_HIDDEN);`);
    else if (isInput(a.hidden)) lines.push(`if (${inputOrBoolC(a.hidden)}) oe_ui_prop_add_flags(ctx, ${o}, OE_UI_FLAG_HIDDEN); else oe_ui_prop_remove_flags(ctx, ${o}, OE_UI_FLAG_HIDDEN);`);
    for (const [k, f] of [['clickable', 'CLICKABLE'], ['scrollable', 'CLIP_CHILD'], ['checkable', 'CHECKABLE']]) {
      if (a[k] === true) lines.push(`oe_ui_prop_add_flags(ctx, ${o}, OE_UI_FLAG_${f});`);
      else if (a[k] === false) lines.push(`oe_ui_prop_remove_flags(ctx, ${o}, OE_UI_FLAG_${f});`);
      else if (isInput(a[k])) lines.push(`if (${inputOrBoolC(a[k])}) oe_ui_prop_add_flags(ctx, ${o}, OE_UI_FLAG_${f}); else oe_ui_prop_remove_flags(ctx, ${o}, OE_UI_FLAG_${f});`);
    }
    for (const [k, st] of [['disabled', 'OE_UI_STATE_DISABLED'], ['checked', 'OE_UI_STATE_CHECKED']]) {
      if (a[k] === true) lines.push(`oe_ui_prop_add_state(ctx, ${o}, ${st});`);
      else if (a[k] === false) lines.push(`oe_ui_prop_remove_state(ctx, ${o}, ${st});`);
      else if (isInput(a[k])) lines.push(`if (${inputOrBoolC(a[k])}) oe_ui_prop_add_state(ctx, ${o}, ${st}); else oe_ui_prop_remove_state(ctx, ${o}, ${st});`);
    }
    const cond = (val, on, off) => {
      if (val === undefined) return;
      if (typeof val === 'boolean') { lines.push(val ? on(o) : off(o)); return; }
      if (isInput(val)) { lines.push(`if (${inputOrBoolC(val)}) { ${on(o)} } else { ${off(o)} }`); return; }
      bind(o, val, (oo, v) => `if (${v}) { ${on(oo)} } else { ${off(oo)} }`);
    };
    cond(a['show-if'], (x) => `oe_ui_prop_remove_flags(ctx, ${x}, OE_UI_FLAG_HIDDEN);`, (x) => `oe_ui_prop_add_flags(ctx, ${x}, OE_UI_FLAG_HIDDEN);`);
    cond(a['checked-if'], (x) => `oe_ui_prop_add_state(ctx, ${x}, OE_UI_STATE_CHECKED);`, (x) => `oe_ui_prop_remove_state(ctx, ${x}, OE_UI_STATE_CHECKED);`);
    cond(a['disabled-if'], (x) => `oe_ui_prop_add_state(ctx, ${x}, OE_UI_STATE_DISABLED);`, (x) => `oe_ui_prop_remove_state(ctx, ${x}, OE_UI_STATE_DISABLED);`);
  };

  // ---------------- events ----------------
  const setVarC = (name, c) => {
    const t = model.vars[name].type;
    if (t === 'float') return `${P}_set_${name}((float)(${c}));`;
    if (t === 'bool') return `${P}_set_${name}((${c}) ? true : false);`;
    if (t === 'int') return `${P}_set_${name}((int32_t)(${c}));`;
    return `${P}_set_${name}(${c});`;
  };
  const actionC = (act, indent) => {
    const pre = [];
    const out = [];
    switch (act.k) {
      case 'call': stubs.add(act.fn); out.push(`${act.fn}(e);`); break;
      case 'go': out.push(`${P}_go(${PU}_PAGE_${act.page.toUpperCase()}, ${ANIM(act.anim)}, ${act.ms});`); break;
      case 'back': out.push(`${P}_back();`); break;
      case 'set': {
        const ex = act.value.k === 'const' ? { c: constC(act.value) } : exprC(act.value.ast, pre);
        out.push(setVarC(act.var, ex.c));
        break;
      }
      case 'inc': case 'dec': {
        const s = act.k === 'inc' ? act.step : -act.step;
        if (model.vars[act.var].type === 'float') out.push(`${P}_set_${act.var}(${S}.${act.var} + ${Number.isInteger(s) ? `${s}.0f` : `${s}f`});`);
        else out.push(`${P}_set_${act.var}((int32_t)((int64_t)${S}.${act.var} + ${intLit(s)}));`);
        break;
      }
      case 'toggle': out.push(`${P}_set_${act.var}(!${S}.${act.var});`); break;
      case 'play': out.push(`${P}_play_${act.motion}();`); break;
      case 'stop': out.push(`${P}_stop_${act.motion}();`); break;
      case 'lang': out.push(`${P}_set_language(${cstr(act.lang)});`); break;
      case 'raw': out.push(...act.lines); break;
      case 'show': out.push(`${P}_show_${act.msgbox}();`); break;
      case 'close': out.push(`${P}_close_${act.msgbox}();`); break;
    }
    if (!pre.length) return out.map((s) => `${indent}${s}`).join('\n');
    return `${indent}{\n${[...pre, ...out].map((s) => `${indent}    ${s}`).join('\n')}\n${indent}}`;
  };
  const hasMsgboxes = Object.keys(model.msgboxes).length > 0;
  const evByBody = new Map();
  const attachEvents = (o, ons) => {
    const evs = {};
    for (const on of ons) for (const [ev, acts] of Object.entries(on.events)) (evs[ev] ||= []).push(...acts);
    if (!Object.keys(evs).length) return;
    const body = Object.entries(evs).map(([ev, acts]) => `    case ${EVENTS[ev]}:\n${acts.map((a) => actionC(a, '        ')).join('\n')}\n        break;`).join('\n');
    let name = evByBody.get(body);
    if (!name) {
      name = nid('ev_');
      evByBody.set(body, name);
      const gIn = hasMsgboxes ? `    ${P}_in_ev++;\n` : '';
      const gOut = hasMsgboxes ? `    ${P}_in_ev--;\n` : '';
      handlers.push(`static void ${name}(const oe_ui_event_t *e)\n{\n${gIn}    switch (e->code) {\n${body}\n    default:\n        break;\n    }\n${gOut}    (void)e;\n}`);
      fwd.add(`static void ${name}(const oe_ui_event_t *e);`);
      stats.handlers++;
    }
    lines.push(`${P}_on(${o}, ${name});`); // Keeps the object's look site (user_data)
  };

  /** Two-way link: the var drives the widget (a binding); user input writes the var. */
  const linkC = (o, w) => {
    const v = w.link;
    const vd = model.vars[v];
    const clamped = vd.type === 'int' && (vd.min !== undefined || vd.max !== undefined);
    const iv = vd.type === 'bool' ? `(${S}.${v} ? 1 : 0)` : `(int32_t)${S}.${v}`;
    let apply;
    let writeLines = [setVarC(v, vd.type === 'bool' ? 'e->value != 0' : 'e->value')];
    switch (w.kind) {
      case 'slider': case 'arc':
        apply = `oe_ui_slider_set_value(ctx, o, ${iv});`;
        if (clamped) writeLines.push(`if (e->target && e->target->data.value != ${S}.${v}) oe_ui_slider_set_value(${P}_ctx, e->target, ${S}.${v});`);
        break;
      case 'bar': apply = `oe_ui_bar_set_value(ctx, o, ${iv}, false);`; writeLines = null; break;
      case 'dropdown':
        apply = `{\n        int32_t v = ${iv};\n        if (v >= 0 && v <= 255) oe_ui_dropdown_set_selected(ctx, o, (uint8_t)v);\n    }`;
        if (clamped) writeLines.push(`if (e->target && ${S}.${v} >= 0 && ${S}.${v} <= 255 && e->target->data.dd_selected != (uint8_t)${S}.${v}) oe_ui_dropdown_set_selected(${P}_ctx, e->target, (uint8_t)${S}.${v});`);
        break;
      case 'roller':
        apply = `{\n        int32_t v = ${iv};\n        if (v >= 0 && v != o->data.value) oe_ui_picker_set_selected(ctx, o, (uint32_t)v, false);\n    }`;
        if (clamped) writeLines.push(`if (e->target && ${S}.${v} >= 0 && e->target->data.value != ${S}.${v}) oe_ui_picker_set_selected(${P}_ctx, e->target, (uint32_t)${S}.${v}, false);`);
        break;
      case 'switch': case 'checkbox':
        apply = `{\n        bool want = ${iv} != 0;\n        if (want != oe_ui_switch_is_checked(o)) oe_ui_switch_set_checked(ctx, o, want, o->has_prev_bounds);\n    }`;
        break;
      case 'spinbox':
        apply = `if (o->data.value != ${iv}) oe_ui_spinbox_set_value(ctx, o, ${iv});`;
        writeLines = [setVarC(v, 'e->target->data.value')];
        if (clamped) writeLines.push(`if (e->target && e->target->data.value != ${S}.${v}) oe_ui_spinbox_set_value(${P}_ctx, e->target, ${S}.${v});`);
        break;
      default: return [];
    }
    register(post, o, bindFn([v], [], apply));
    return writeLines ? [{ events: { change: [{ k: 'raw', lines: writeLines }] } }] : [];
  };

  let ov = 0;
  const newObj = () => `o${ov++}`;
  const src = (o, n) => (n.inc || n.node?.inc ? `${PU}_SRC(${o}, 0, 0);` : `${PU}_SRC(${o}, ${n.line}, ${n.col});`);
  const ctxRef = (id) => ctxIds[id] || `${U}.${id}`;
  const keepId = (id, v, local) => { lines.push(`${idLvalue(id, local)} = ${v};`); ctxIds[id] = idLvalue(id, local); };

  const CREATE = {
    box: (p, a) => (a.scrollable === true ? `oe_ui_scroll_create(ctx, ${p}, 120, 60)` : isInput(a.scrollable) ? `(${inputOrBoolC(a.scrollable)} ? oe_ui_scroll_create(ctx, ${p}, 120, 60) : oe_ui_card_create(ctx, ${p}, 120, 60))` : `oe_ui_card_create(ctx, ${p}, 120, 60)`),
    label: (p) => `oe_ui_prop_label_create(ctx, ${p})`,
    symbol: (p) => `oe_ui_prop_label_create(ctx, ${p})`,
    button: (p) => `oe_ui_button_create(ctx, ${p}, "", 120, 44)`,
    switch: (p) => `oe_ui_switch_create(ctx, ${p}, false)`,
    checkbox: (p) => `oe_ui_checkbox_create(ctx, ${p}, "", false)`,
    slider: (p) => `oe_ui_slider_create(ctx, ${p}, 200, 0, 100, 0)`,
    arc: (p) => `oe_ui_arc_create(ctx, ${p}, 120, 0, 100, 0)`,
    bar: (p) => `oe_ui_bar_create(ctx, ${p}, 200, 14, 0, 100, 0)`,
    dropdown: (p) => `oe_ui_dropdown_create(ctx, ${p}, 200, 40, "Option 1\\nOption 2")`,
    textarea: (p) => `oe_ui_text_input_create(ctx, ${p}, 220, 40, "")`,
    keyboard: (p) => `oe_ui_keyboard_create(ctx, ${p})`,
    chart: (p) => `oe_ui_chart_create(ctx, ${p}, 260, 80, 0.0f, 100.0f)`,
    spinner: (p) => `oe_ui_spinner_create(ctx, ${p}, 48)`,
    led: (p) => `oe_ui_led_create(ctx, ${p}, 24)`,
    line: (p) => `oe_ui_line_create(ctx, ${p})`,
    image: (p) => `oe_ui_image_create(ctx, ${p})`,
    imagebutton: (p) => `oe_ui_imgbtn_create(ctx, ${p})`,
    scale: (p) => `oe_ui_scale_create(ctx, ${p})`,
    roller: (p) => `oe_ui_picker_create(ctx, ${p})`,
    tileview: (p) => `oe_ui_tileview_create(ctx, ${p}, ${p}->w, ${p}->h)`, // Fills its parent
    buttonmatrix: (p) => `oe_ui_btnmatrix_create(ctx, ${p})`,
    spinbox: (p) => `oe_ui_spinbox_create(ctx, ${p})`,
    table: (p) => `oe_ui_table_create(ctx, ${p})`,
    list: (p) => `oe_ui_list_create(ctx, ${p})`,
    tabview: (p) => `oe_ui_tabview_create(ctx, ${p})`,
    menu: (p) => `oe_ui_menu_create(ctx, ${p})`,
  };

  /** Emit a widget; returns its C variable. */
  const emitWidget = (w, parent, local) => {
    const o = newObj();
    const a = w.attrs;
    let subIdx = 0;
    stats.objects++;
    if (w.kind === 'use') {
      const part = model.parts[w.part];
      const args = Object.entries(part.inputs).map(([k, inp]) => {
        const v = w.inputs[k];
        if (isInput(v)) return `in_${v.name}`;
        if (inp.type === 'string') return cstr(v ?? '');
        if (inp.type === 'color') return colorC(v);
        if (inp.type === 'bool') return v ? 'true' : 'false';
        return intLit(v ?? 0);
      });
      if (part.hole) {
        lines.push(`oe_ui_obj_t *${o}_h = NULL;`);
        args.push(`&${o}_h`);
      }
      lines.push(`oe_ui_obj_t *${o} = ${P}_part_${w.part}_create(${[parent, ...args].join(', ')});`);
      fnUses.push(w.part);
      const flavor = (w.flavor && part.flavors[w.flavor]) || [];
      const rKind = partRootKind[w.part] || 'box';
      const rAttrs = partRootAttrs[w.part] || {};
      const rBase = partBaseProps[w.part] || new Set();
      const rootCasc = partCasc[w.part];
      if (flavor.length) {
        const fBase = new Set(flavor.filter((p) => !p.state).map((p) => `${p.part || 'main'}|${p.prop}`));
        if (rootCasc || flavor.some((p) => p.state)) {
          // Extend the part root's cascade (or start one) so flavor props survive state changes
          const ordered = STATE_ORDER.flatMap((st) => flavor.filter((p) => (p.state || null) === st));
          const body = [];
          const missing = new Map();
          for (const p of ordered) {
            if (!p.state) continue;
            const pt = p.part || 'main';
            const key = `${pt}|${p.prop}`;
            if (!rBase.has(key) && !fBase.has(key)) {
              if (!missing.has(key)) missing.set(key, { part: pt, prop: p.prop, states: new Set() });
              missing.get(key).states.add(p.state);
            }
          }
          for (const { part: pt, prop, states } of missing.values()) {
            for (const st of defaultPropStmts('o', rKind, rAttrs, prop, pt, states)) body.push(`    ${st}`);
          }
          if (rootCasc) body.push(`    ${rootCasc}(o);`);
          for (const p of ordered) {
            body.push(p.state
              ? `    if ((o->state & ${STATES[p.state]}) == ${STATES[p.state]}) ${propC('o', p.prop, p.part, p.state, lookValueC(p.prop, p.value))}`
              : `    ${propC('o', p.prop, p.part, null, lookValueC(p.prop, p.value))}`);
          }
          const fText = ordered.filter((p) => (p.part || 'main') === 'main' && TEXT_PROPS.has(p.prop));
          if (rKind === 'button' && fText.length) {
            body.push('    if (o->child_count && o->children[0]->type == OE_UI_TYPE_LABEL) {', '        oe_ui_obj_t *l = o->children[0];');
            for (const p of fText) {
              if (!p.state) continue;
              const key = `main|${p.prop}`;
              if (!rBase.has(key) && !fBase.has(key)) {
                for (const st of defaultPropStmts('l', 'button-label', rAttrs, p.prop, 'main', new Set([p.state]))) body.push(`        ${st}`);
              }
            }
            for (const p of fText) {
              body.push(p.state
                ? `        if ((o->state & ${STATES[p.state]}) == ${STATES[p.state]}) ${propC('l', p.prop, 'main', p.state, lookValueC(p.prop, p.value))}`
                : `        ${propC('l', p.prop, 'main', null, lookValueC(p.prop, p.value))}`);
            }
            body.push('    }');
          }
          const { name, site } = cascade(body.join('\n'));
          objSite.set(o, site);
          lines.push(`${P}_site(${o}, ${site});`, `${name}(${o});`);
          if (partCascDeps[w.part]?.size) register(post, o, bindFn([...partCascDeps[w.part]], [], `${name}(o);`));
        } else {
          for (const p of flavor) lines.push(propC(o, p.prop, p.part, null, lookValueC(p.prop, p.value)));
          const fText = flavor.filter((p) => (p.part || 'main') === 'main' && TEXT_PROPS.has(p.prop));
          if (rKind === 'button' && fText.length) {
            lines.push(`if (${o}->child_count && ${o}->children[0]->type == OE_UI_TYPE_LABEL) {`, ...fText.map((p) => `    ${propC(`${o}->children[0]`, p.prop, 'main', null, lookValueC(p.prop, p.value))}`), '}');
          }
        }
      }
    } else {
      lines.push(`oe_ui_obj_t *${o} = ${CREATE[w.kind](parent, a)};`);
    }
    lines.push(src(o, w));
    if (a.id) keepId(a.id, o, local);
    applyGeometry(o, a);
    let textChild = null;
    switch (w.kind) {
      case 'label': setText(o, a.text); break;
      case 'symbol': {
        const sym = SYMBOLS[a.name];
        if (sym) lines.push(`oe_ui_label_set_text(ctx, ${o}, ${sym.oe});`);
        break;
      }
      case 'button':
        if (a.text !== undefined) { textChild = `${o}_l`; stats.objects++; }
        break;
      case 'checkbox': if (a.text !== undefined) lines.push(`oe_ui_label_set_text(ctx, ${o}, ${strAttrC(a.text)});`); break;
      case 'slider': case 'bar': case 'arc': {
        const k = w.kind;
        if (a.min !== undefined || a.max !== undefined) lines.push(`oe_ui_prop_range(ctx, ${o}, ${inputOrNumC(a.min, 0)}, ${inputOrNumC(a.max, 100)});`);
        if (k === 'arc' && (a['bg-start'] !== undefined || a['bg-end'] !== undefined)) lines.push(`oe_ui_arc_set_angles(ctx, ${o}, ${inputOrNumC(a['bg-start'], 135)}, ${inputOrNumC(a['bg-end'], 45)}, ${o}->data.arc_thickness);`);
        if (a.value !== undefined) bind(o, a.value, (oo, v) => (k === 'arc' ? `oe_ui_arc_set_value(ctx, ${oo}, (int32_t)(${v}));` : k === 'bar' ? `oe_ui_bar_set_value(ctx, ${oo}, (int32_t)(${v}), false);` : `oe_ui_slider_set_value(ctx, ${oo}, (int32_t)(${v}));`));
        break;
      }
      case 'dropdown':
        if (a.options !== undefined) lines.push(`oe_ui_prop_dropdown_options(ctx, ${o}, ${Array.isArray(a.options) ? cstr(a.options.join('\n')) : inputOrStrC(a.options)});`);
        if (a.selected !== undefined) bind(o, a.selected, (oo, v) => `oe_ui_dropdown_set_selected(ctx, ${oo}, (uint8_t)(${v}));`);
        break;
      case 'roller':
        if (a.options !== undefined) lines.push(`(void)oe_ui_picker_set_options(ctx, ${o}, ${Array.isArray(a.options) ? cstr(a.options.join('\n')) : inputOrStrC(a.options)}, ${inputOrBoolC(a.infinite, false)});`);
        if (a.rows !== undefined) {
          const rc = isInput(a.rows) ? `(uint8_t)(${inputOrNumC(a.rows)} > 255 ? 255 : ${inputOrNumC(a.rows)} < 1 ? 1 : ${inputOrNumC(a.rows)})` : String(Math.min(a.rows, 255));
          lines.push(`oe_ui_picker_set_visible_rows(ctx, ${o}, ${rc});`);
        }
        if (a.selected !== undefined) bind(o, a.selected, (oo, v) => `oe_ui_picker_set_selected(ctx, ${oo}, (uint32_t)(${v}), false);`);
        break;
      case 'textarea':
        if (a.text !== undefined) lines.push(`oe_ui_text_input_set_text(ctx, ${o}, ${strAttrC(a.text)});`);
        if (a.placeholder !== undefined) lines.push(`oe_ui_prop_placeholder(ctx, ${o}, ${strAttrC(a.placeholder)});`);
        if (a['one-line'] === true) lines.push(`oe_ui_prop_add_flags(ctx, ${o}, OE_UI_FLAG_CLIP_CHILD);`);
        else if (a['one-line'] === false) lines.push(`oe_ui_prop_remove_flags(ctx, ${o}, OE_UI_FLAG_CLIP_CHILD);`);
        else if (isInput(a['one-line'])) lines.push(`if (${inputOrBoolC(a['one-line'])}) oe_ui_prop_add_flags(ctx, ${o}, OE_UI_FLAG_CLIP_CHILD); else oe_ui_prop_remove_flags(ctx, ${o}, OE_UI_FLAG_CLIP_CHILD);`);
        if (a.password !== undefined) lines.push(`oe_ui_text_input_set_password(ctx, ${o}, ${inputOrBoolC(a.password)});`);
        break;
      case 'keyboard':
        if (a.target) post.push(`oe_ui_keyboard_open(ctx, ${o}, ${ctxRef(a.target)});`);
        if (model.strings) register(lines, o, kbFn());
        break;
      case 'spinner': if (a.ms !== undefined || a.sweep !== undefined) lines.push(`oe_ui_spinner_set_anim_params(ctx, ${o}, ${inputOrNumC(a.ms, 1000)}, ${inputOrNumC(a.sweep, 60)});`); break;
      case 'led':
        if (a.color !== undefined) lines.push(`oe_ui_prop_accent_color(ctx, ${o}, ${colorC(a.color)});`);
        if (a.brightness !== undefined) bind(o, a.brightness, (oo, v) => `oe_ui_led_set_brightness(ctx, ${oo}, (uint8_t)(${v}));`);
        if (a.on !== undefined) bind(o, a.on, (oo, v) => `oe_ui_led_set_brightness(ctx, ${oo}, (${v}) ? OE_UI_LED_BRIGHT_MAX : OE_UI_LED_BRIGHT_MIN);`);
        break;
      case 'line': {
        const arr = nid('pts_');
        handlers.unshift(`static const oe_ui_point_t ${arr}[${a.points.length}] = { ${a.points.map(([x, y]) => `{ ${intLit(x)}, ${intLit(y)} }`).join(', ')} };`);
        lines.push(`oe_ui_line_set_points(ctx, ${o}, ${arr}, ${a.points.length});`);
        break;
      }
      case 'image':
        if (a.src) lines.push(`oe_ui_image_set_src(ctx, ${o}, &${P}_img_${a.src});`);
        if (a['pivot-x'] !== undefined || a['pivot-y'] !== undefined) lines.push(`oe_ui_image_set_pivot(ctx, ${o}, ${inputOrNumC(a['pivot-x'], 0)}, ${inputOrNumC(a['pivot-y'], 0)});`);
        if (a.scale !== undefined) bind(o, a.scale, (oo, v) => `{ int32_t z = (int32_t)(${v}); z = z < 0 ? 0 : z > 0xFFFF ? 0xFFFF : z; oe_ui_image_set_scale(ctx, ${oo}, (uint16_t)z, (uint16_t)z); }`);
        if (a.rotation !== undefined) bind(o, a.rotation, (oo, v) => `oe_ui_image_set_rotation(ctx, ${oo}, (int16_t)((int32_t)(${v}) % 3600));`);
        break;
      case 'imagebutton':
        if (a.src) lines.push(`oe_ui_imgbtn_set_src(ctx, ${o}, OE_UI_IMGBTN_RELEASED, NULL, &${P}_img_${a.src}, NULL);`);
        if (a['src-pressed']) lines.push(`oe_ui_imgbtn_set_src(ctx, ${o}, OE_UI_IMGBTN_PRESSED, NULL, &${P}_img_${a['src-pressed']}, NULL);`);
        break;
      case 'scale':
        lines.push(`oe_ui_scale_set_mode(ctx, ${o}, ${SCALE_MODES[a.mode || 'round-inner']});`);
        if (a.min !== undefined || a.max !== undefined) lines.push(`oe_ui_scale_set_range(ctx, ${o}, ${inputOrNumC(a.min, 0)}, ${inputOrNumC(a.max, 100)});`);
        if (a.ticks !== undefined) lines.push(`oe_ui_scale_set_ticks(ctx, ${o}, ${inputOrNumC(a.ticks, 11)}, ${o}->data.sc_major_every);`);
        if (a['major-every'] !== undefined) lines.push(`oe_ui_scale_set_ticks(ctx, ${o}, ${o}->data.sc_ticks, ${inputOrNumC(a['major-every'], 5)});`);
        if (a.labels !== undefined) lines.push(`oe_ui_scale_set_labels(ctx, ${o}, ${inputOrBoolC(a.labels)}, ${o}->data.sc_text);`);
        if (a['angle-range'] !== undefined) lines.push(`oe_ui_scale_set_angles(ctx, ${o}, ${inputOrNumC(a['angle-range'], 270)}, ${o}->data.sc_rot);`);
        if (a.rotation !== undefined) bind(o, a.rotation, (oo, v) => `oe_ui_scale_set_angles(ctx, ${oo}, ${oo}->data.sc_angle, (int16_t)((((int32_t)(${v}) % 360) + 360) % 360));`);
        for (const s of w.subs) {
          if (s.kind === 'section') {
            const sec = `${o}_s${subIdx++}`;
            lines.push(`oe_ui_scale_section_t *${sec} = oe_ui_scale_add_section(ctx, ${o});`);
            lines.push(`if (${sec}) {`, `    ${sec}->min = ${inputOrNumC(s.attrs.from)};`, `    ${sec}->max = ${inputOrNumC(s.attrs.to)};`);
            if (s.attrs.color !== undefined) {
              const c = colorC(s.attrs.color);
              lines.push(`    ${sec}->major_color = ${c}; ${sec}->has_major_color = true;`, `    ${sec}->minor_color = ${c}; ${sec}->has_minor_color = true;`, `    ${sec}->main_color = ${c}; ${sec}->has_main_color = true;`);
            }
            if (s.attrs.width !== undefined) {
              const sw = inputOrNumC(s.attrs.width);
              lines.push(`    ${sec}->major_width = ${sw}; ${sec}->minor_width = ${sw}; ${sec}->main_width = ${sw};`);
            }
            lines.push(`    oe_ui_scale_refresh(ctx, ${o});`, '}');
          } else if (s.kind === 'needle') {
            const nd = `${o}_n${subIdx++}`;
            lines.push(`oe_ui_obj_t *${nd} = oe_ui_line_create(ctx, ${o});`, src(nd, s));
            stats.objects++;
            if (s.attrs.id) keepId(s.attrs.id, nd, local);
            if (s.attrs.color !== undefined) lines.push(`oe_ui_prop_line_color(ctx, ${nd}, OE_UI_PART_MAIN, ${colorC(s.attrs.color)});`);
            if (s.attrs.width !== undefined) lines.push(`oe_ui_prop_line_width(ctx, ${nd}, OE_UI_PART_MAIN, ${inputOrNumC(s.attrs.width)});`);
            const len = inputOrNumC(s.attrs.length, 80);
            bind(nd, s.attrs.value, (oo, v, t, ud) => `oe_ui_prop_scale_needle(ctx, ${ud === 'NULL' ? o : ud}, ${oo}, ${len}, (int32_t)(${v}));`, { userData: o });
          }
        }
        break;
      case 'tileview':
        for (const s of w.subs) {
          const t = isInput(s.attrs.col) || isInput(s.attrs.row) ? `${o}_t${subIdx++}` : `${o}_t${s.attrs.col}_${s.attrs.row}`;
          lines.push(`oe_ui_obj_t *${t} = oe_ui_tileview_add_tile(ctx, ${o}, ${inputOrNumC(s.attrs.col)}, ${inputOrNumC(s.attrs.row)}, ${DIRS[s.attrs.dir || 'all']}, false);`, src(t, s));
          stats.objects++;
          emitContainerBody(t, s, local, [], 'tile');
        }
        break;
      case 'buttonmatrix': {
        const keys = [];
        const map = [];
        w.subs.forEach((row, ri) => {
          if (ri) map.push('"\\n"');
          for (const k of row.subs) { keys.push(k); map.push(cstr(k.attrs.text)); }
        });
        map.push('""');
        const mapName = nid('bmmap_');
        handlers.unshift(`static const char *const ${mapName}[] = { ${map.join(', ')} };`);
        lines.push(`oe_ui_btnmatrix_set_map(ctx, ${o}, ${mapName});`);
        keys.forEach((k, i) => {
          if (k.attrs.w !== undefined && k.attrs.w !== 1) lines.push(`oe_ui_btnmatrix_set_width(ctx, ${o}, ${i}, ${inputOrNumC(k.attrs.w, 1)});`);
          if (k.attrs.ctrl && k.attrs.ctrl.length) lines.push(`oe_ui_btnmatrix_set_ctrl(ctx, ${o}, ${i}, (uint16_t)(${k.attrs.ctrl.map((f) => BM_CTRL[f]).join(' | ')}), true);`);
        });
        if (isInput(a['one-checked'])) lines.push(`oe_ui_prop_btnmatrix_one_checked(${o}, ${inputOrBoolC(a['one-checked'])});`);
        else if (a['one-checked']) lines.push(`oe_ui_prop_btnmatrix_one_checked(${o}, true);`);
        break;
      }
      case 'spinbox':
        lines.push(`oe_ui_spinbox_set_format(ctx, ${o}, ${inputOrNumC(a.digits, 4)}, ${inputOrNumC(a['dec-at'], 0)});`);
        lines.push(`oe_ui_spinbox_set_range(ctx, ${o}, ${inputOrNumC(a.min, -9999)}, ${inputOrNumC(a.max, 9999)});`);
        if (a.step !== undefined) lines.push(`oe_ui_spinbox_set_step(ctx, ${o}, ${inputOrNumC(a.step, 1)});`);
        if (a.rollover !== undefined) lines.push(`oe_ui_prop_spinbox_rollover(${o}, ${inputOrBoolC(a.rollover)});`);
        if (a.value !== undefined) bind(o, a.value, (oo, v) => `oe_ui_spinbox_set_value(ctx, ${oo}, (int32_t)(${v}));`);
        break;
      case 'chart':
        if (a.min !== undefined || a.max !== undefined) lines.push(`oe_ui_prop_range(ctx, ${o}, ${inputOrNumC(a.min, 0)}, ${inputOrNumC(a.max, 100)});`);
        for (const s of w.subs) {
          lines.push(`oe_ui_prop_accent_color(ctx, ${o}, ${s.attrs.color !== undefined ? colorC(s.attrs.color) : 'oe_ui_hex(0x38BDF8)'});`);
          for (const v of s.attrs.values || []) lines.push(`oe_ui_chart_push(ctx, ${o}, ${Number.isInteger(v) ? `${v}.0f` : `${v}f`});`);
          if (s.attrs.push !== undefined) bind(o, s.attrs.push, (oo, v) => `oe_ui_chart_push(ctx, ${oo}, (float)(${v}));`);
        }
        break;
      case 'list':
        for (const s of w.subs) {
          if (s.kind === 'list-text') { lines.push(`(void)oe_ui_list_add_text(ctx, ${o}, ${strAttrC(s.attrs.text)});`); stats.objects++; } else {
            const b = `${o}_b${subIdx++}`;
            lines.push(`oe_ui_obj_t *${b} = oe_ui_list_add_button(ctx, ${o}, NULL, ${strAttrC(s.attrs.text)});`, src(b, s));
            stats.objects += 2;
            if (s.attrs.id) keepId(s.attrs.id, b, local);
            attachEvents(b, s.on);
          }
        }
        break;
      case 'tabview':
        if (a.bar === 'bottom') lines.push(`oe_ui_tabview_set_bar_bottom(ctx, ${o}, true);`);
        if (a['bar-size'] !== undefined) lines.push(`oe_ui_tabview_set_bar_size(ctx, ${o}, ${inputOrNumC(a['bar-size'])});`);
        w.subs.forEach((s, i) => {
          const t = `${o}_p${i}`;
          lines.push(`oe_ui_obj_t *${t} = oe_ui_tabview_add_tab(ctx, ${o}, ${strAttrC(s.attrs.title)});`, src(t, s));
          stats.objects += 2;
          emitContainerBody(t, s, local, [], 'tab');
        });
        break;
      case 'menu': {
        const pages = {};
        const pageSubs = w.subs.filter((x) => x.kind === 'menu-page');
        pageSubs.forEach((pg, i) => {
          const pv = `${o}_p${i}`;
          pages[pg.attrs.id] = pv;
          lines.push(`oe_ui_obj_t *${pv} = oe_ui_menu_page_create(ctx, ${o}, ${pg.attrs.title !== undefined ? strAttrC(pg.attrs.title) : 'NULL'});`, src(pv, pg));
          stats.objects++;
          keepId(pg.attrs.id, pv, local);
        });
        let k = 0;
        const items = (parentVar, list) => {
          for (const it of list) {
            if (it.kind === 'menu-separator') { lines.push(`(void)oe_ui_menu_separator_create(ctx, ${parentVar});`); stats.objects++; continue; }
            const v = `${o}_i${k++}`;
            lines.push(`oe_ui_obj_t *${v} = ${it.kind === 'menu-section' ? 'oe_ui_menu_section_create' : 'oe_ui_menu_cont_create'}(ctx, ${parentVar});`, src(v, it));
            stats.objects++;
            if (it.attrs.id) keepId(it.attrs.id, v, local);
            if (it.kind === 'menu-item' && it.attrs.text !== undefined) {
              const l = `${v}_l`;
              lines.push(`oe_ui_obj_t *${l} = oe_ui_prop_label_create(ctx, ${v});`);
              setText(l, it.attrs.text);
              stats.objects++;
            }
            if (it.hole) lines.push(`if (hole) *hole = ${v};`);
            applyLooks(v, { attrs: it.attrs || {}, look: it.look || [] }, { kind: it.kind });
            applyFlex(v, it.attrs);
            let extra = [];
            if (it.kind === 'menu-item') {
              if (it.attrs.page && !it.on.length && !objSite.has(v)) post.push(`oe_ui_menu_set_load_page(ctx, ${v}, ${pages[it.attrs.page]});`);
              else if (it.attrs.page) {
                // Route through P_on so both <on> handlers and stateful look cascades (v->user_data) survive
                if (local) fail('a menu item with both page= and <on> or stateful looks inside a part');
                lines.push(`oe_ui_prop_add_flags(ctx, ${v}, OE_UI_FLAG_CLICKABLE);`);
                extra = [{ events: { tap: [{ k: 'raw', lines: [`oe_ui_menu_load_page(${P}_ctx, ${U}.${it.attrs.page});`] }] } }];
              } else if (it.on.length) lines.push(`oe_ui_prop_add_flags(ctx, ${v}, OE_UI_FLAG_CLICKABLE);`); // A menu container is not clickable by itself
            }
            attachEvents(v, [...it.on, ...extra]);
            for (const ch of it.children) emitWidget(ch, v, local);
            items(v, it.subs);
          }
        };
        pageSubs.forEach((pg, i) => { emitContainerBody(pages[pg.attrs.id], pg, local, [], 'menu-page'); items(`${o}_p${i}`, pg.subs); });
        if (isInput(a['root-back'])) lines.push(`oe_ui_menu_set_root_back(ctx, ${o}, ${inputOrBoolC(a['root-back'])});`);
        else if (a['root-back']) lines.push(`oe_ui_menu_set_root_back(ctx, ${o}, true);`);
        post.push(`oe_ui_menu_set_page(ctx, ${o}, ${pages[a.root]});`);
        break;
      }
      case 'table':
        (a.cols || []).forEach((cw, i) => lines.push(`oe_ui_table_set_col_width(ctx, ${o}, ${i}, ${inputOrNumC(cw)});`));
        for (const s of w.subs) {
          const { r, c: col, text, merge } = s.attrs;
          const rc = inputOrNumC(r), cc = inputOrNumC(col);
          if (text && 'tag' in text) register(lines, o, bindFn(['__lang'], [], `oe_ui_table_set_cell(ctx, o, ${rc}, ${cc}, ${P}_tr(${trIdx(text.tag)}));`));
          else if (text && 'lit' in text) lines.push(`oe_ui_table_set_cell(ctx, ${o}, ${rc}, ${cc}, ${cstr(text.lit)});`);
          else if (isInput(text)) lines.push(`oe_ui_table_set_cell(ctx, ${o}, ${rc}, ${cc}, in_${text.name});`);
          else if (text) bind(o, text, (oo, v) => `oe_ui_table_set_cell(ctx, ${oo}, ${rc}, ${cc}, ${v});`, { asString: true });
          if (isInput(merge)) lines.push(`oe_ui_table_set_cell_ctrl(ctx, ${o}, ${rc}, ${cc}, OE_UI_TABLE_CTRL_MERGE_RIGHT, ${inputOrBoolC(merge)});`);
          else if (merge) lines.push(`oe_ui_table_set_cell_ctrl(ctx, ${o}, ${rc}, ${cc}, OE_UI_TABLE_CTRL_MERGE_RIGHT, true);`);
        }
        break;
      default: break;
    }
    if (textChild) {
      lines.push(`oe_ui_obj_t *${textChild} = oe_ui_prop_label_create(ctx, ${o});`); // Not an XML element: untagged, so a click selects the button
      setText(textChild, a.text);
      lines.push(`oe_ui_prop_align(ctx, ${textChild}, OE_UI_ANCHOR_CENTER, 0, 0);`);
    }
    const casc = applyLooks(o, w, { label: !!textChild, kind: w.kind === 'use' ? (partRootKind[w.part] || 'box') : w.kind });
    if (textChild && !casc.name) applyLooks(textChild, w, { textOnly: true, kind: 'button-label' });
    applyFlex(o, a, w.kind === 'box' && (a.scrollable === true || isInput(a.scrollable)));
    applyFlags(o, a);
    const extra = w.link ? linkC(o, w) : [];
    attachEvents(o, [...extra, ...w.on]);
    if (w.hole) lines.push(`if (hole) *hole = ${o};`);
    const into = w.kind === 'use' && model.parts[w.part].hole ? `(${o}_h ? ${o}_h : ${o})` : o;
    for (const ch of w.children) emitWidget(ch, into, local);
    return o;
  };
  const emitContainerBody = (t, s, local, extra = [], kind = s.kind) => {
    if (s.hole) lines.push(`if (hole) *hole = ${t};`);
    applyLooks(t, { attrs: s.attrs || {}, look: s.look || [] }, { kind });
    applyFlex(t, s.attrs);
    attachEvents(t, [...s.on, ...extra]);
    for (const ch of s.children) emitWidget(ch, t, local);
  };

  let kbName = null;
  const kbFn = () => {
    usesKb = true;
    if (!kbName) kbName = bindFn(['__lang'], [], `{\n        int kb = ${P}_tr_kb[${P}_lang];\n        if (kb >= 0 && o->data.kb_custom == NULL && o->data.kb_lang != (oe_ui_kb_lang_t)kb && (o->data.kb_lang_mask & (1u << kb))) oe_ui_keyboard_set_lang(ctx, o, (oe_ui_kb_lang_t)kb);\n    }`);
    return kbName;
  };

  // ---------------- parts (inner parts first: a state flavor extends the root's cascade) ----------------
  const partFns = [];
  const partCasc = {};
  const partRootKind = {};
  const partRootAttrs = {};
  const partBaseProps = {};
  const partCascDeps = {};
  const partCount = {}; // pname -> { own, uses }
  const partParams = (part) => {
    const ps = Object.entries(part.inputs).map(([k, inp]) => `${CTYPE[inp.type]} in_${k}`);
    if (part.hole) ps.push('oe_ui_obj_t **hole');
    return ps;
  };
  const partOrder = [];
  const visit = (pname, seen = new Set()) => {
    if (partOrder.includes(pname) || seen.has(pname)) return;
    seen.add(pname);
    const walk = (w) => { if (w.kind === 'use') visit(w.part, seen); w.children.forEach(walk); (w.subs || []).forEach(walk); };
    if (model.parts[pname].build) walk(model.parts[pname].build);
    partOrder.push(pname);
  };
  Object.keys(model.parts).forEach((p) => visit(p));
  const beginFn = () => { lines.length = 0; post.length = 0; ov = 0; ctxIds = {}; fnBinds = 0; fnUses = []; objSite.clear(); };
  for (const pname of partOrder) {
    const part = model.parts[pname];
    if (!part.build) continue;
    partRootKind[pname] = part.build.kind === 'use' ? (partRootKind[part.build.part] || 'box') : part.build.kind;
    partRootAttrs[pname] = part.build.attrs || {};
    beginFn();
    curPart = pname;
    const params = partParams(part);
    const localIds = new Set();
    const collect = (w) => { if (w.attrs.id) localIds.add(w.attrs.id); w.children.forEach(collect); w.subs.forEach(collect); };
    collect(part.build);
    const rootBase = new Set();
    for (const ln of part.build.attrs?.look || []) for (const g of lookGroups[ln] || []) if (!g.state) for (const p of g.props) rootBase.add(`${p.part || 'main'}|${p.prop}`);
    for (const p of part.build.look || []) if (!p.state) rootBase.add(`${p.part || 'main'}|${p.prop}`);
    if (part.build.kind === 'use' && partBaseProps[part.build.part]) for (const k of partBaseProps[part.build.part]) rootBase.add(k);
    if (part.build.kind === 'use' && part.build.flavor && model.parts[part.build.part]?.flavors?.[part.build.flavor]) {
      for (const p of model.parts[part.build.part].flavors[part.build.flavor]) if (!p.state) rootBase.add(`${p.part || 'main'}|${p.prop}`);
    }
    partBaseProps[pname] = rootBase;
    const rDeps = new Set();
    for (const ln of part.build.attrs?.look || []) for (const g of lookGroups[ln] || []) for (const p of g.props) if (isExpr(p.value)) p.value.used.forEach((v) => rDeps.add(v));
    for (const p of part.build.look || []) if (isExpr(p.value)) p.value.used.forEach((v) => rDeps.add(v));
    if (part.build.kind === 'use' && partCascDeps[part.build.part]) for (const v of partCascDeps[part.build.part]) rDeps.add(v);
    partCascDeps[pname] = rDeps;
    const root = emitWidget(part.build, 'parent', true);
    if (objSite.has(root)) partCasc[pname] = sites[objSite.get(root)];
    partCount[pname] = { own: fnBinds, uses: fnUses.slice() };
    const sig = `oe_ui_obj_t *${P}_part_${pname}_create(${['oe_ui_obj_t *parent', ...params].join(', ')})`;
    const decls = [...localIds].map((id) => `    oe_ui_obj_t *l_${id} = NULL;`);
    const unusedInputs = Object.keys(part.inputs).map((k) => `    (void)in_${k};`);
    const pbody = bodyText([...lines, ...post, `return ${root};`]);
    pbody.pop();
    partFns.push(`${sig}\n{\n    oe_ui_ctx_t *const ctx = ${P}_ctx;\n${decls.join('\n')}${decls.length ? '\n' : ''}${unusedInputs.join('\n')}${unusedInputs.length ? '\n' : ''}${pbody.map((l) => `    ${l}`).join('\n')}\n${[...localIds].map((id) => `    (void)l_${id};`).join('\n')}${localIds.size ? '\n' : ''}    (void)ctx;\n    return ${root};\n}`);
    fwd.add(`${sig};`);
  }
  curPart = null;
  const partBinds = (pname, depth = 0) => (depth > 32 ? 0 : partCount[pname] ? partCount[pname].own + partCount[pname].uses.reduce((n, u) => n + partBinds(u, depth + 1), 0) : 0);

  // ---------------- pages ----------------
  const pageFns = [];
  const forgetFns = [];
  const pageIds = {};
  const motionPages = {};
  let poolBinds = 0;
  const pageUses = [];
  for (const [mname, m] of Object.entries(model.motions)) motionPages[mname] = new Set(m.steps.map((s) => model.ids[s.target]?.page).filter(Boolean));
  for (const pg of model.pages) {
    beginFn();
    const scr = 'scr';
    lines.push(src(scr, pg));
    applyLooks(scr, { attrs: pg.attrs, look: pg.look }, { kind: 'page' });
    applyFlex(scr, pg.attrs);
    attachEvents(scr, pg.on);
    const ids = [];
    const collect = (w) => { if (w.attrs.id) ids.push(w.attrs.id); w.children.forEach(collect); w.subs.forEach(collect); };
    pg.children.forEach(collect);
    pageIds[pg.name] = ids;
    for (const w of pg.children) emitWidget(w, scr, false);
    poolBinds += fnBinds + fnUses.reduce((n, u) => n + partBinds(u), 0);
    pageUses.push(...fnUses);
    pageFns.push(`static oe_ui_obj_t *${P}_page_${pg.name}_create(void)\n{\n    oe_ui_ctx_t *const ctx = ${P}_ctx;\n    oe_ui_obj_t *scr = oe_ui_screen_create(ctx);\n    if (!scr) return NULL;\n${bodyText([...lines, ...post]).map((l) => `    ${l}`).join('\n')}\n    return scr;\n}`);
    fwd.add(`static oe_ui_obj_t *${P}_page_${pg.name}_create(void);`);
    const stops = Object.entries(motionPages).filter(([, ps]) => ps.has(pg.name)).map(([m]) => `    ${P}_stop_${m}();`);
    forgetFns.push(`static void ${P}_page_${pg.name}_forget(void)\n{\n${stops.join('\n')}${stops.length ? '\n' : ''}${ids.map((id) => `    ${U}.${id} = NULL;`).join('\n')}${ids.length ? '\n' : ''}}`);
    stats.objects++;
  }
  // ---------------- message boxes (modal over the current page; closed when it changes) ----------------
  const msgboxFns = [];
  const mbNames = Object.keys(model.msgboxes);
  for (const [name, mb] of Object.entries(model.msgboxes)) {
    beginFn();
    const H = `${P}_mb_${name}`;
    lines.push(`oe_ui_obj_t *mb = oe_ui_msgbox_create(ctx, NULL);`, 'if (!mb) return;', `${H} = mb;`, src('mb', mb));
    const part = (kind, t) => {
      if (t === undefined) return;
      const a = textArg(t);
      if (a.lit !== undefined) { lines.push(`(void)oe_ui_msgbox_add_${kind}(ctx, mb, ${cstr(a.lit)});`); return; }
      const v = `mb_${kind}`;
      lines.push(`oe_ui_obj_t *${v} = oe_ui_msgbox_add_${kind}(ctx, mb, "");`);
      setText(v, t); // @string follows the language; {expr} stays bound
    };
    part('title', mb.title);
    part('text', mb.text);
    const mbPre = [];
    mb.buttons.forEach((b, i) => {
      const v = `mb_b${i}`;
      const a = textArg(b.text);
      let txt;
      if (a.lit !== undefined) txt = cstr(a.lit);
      else if (a.tag !== undefined) txt = `${P}_tr(${trIdx(a.tag)})`; // Button text is resolved when the box is shown
      else {
        const n0 = mbPre.length;
        txt = strExprC(a.expr.ast, mbPre);
        lines.push(...mbPre.slice(n0));
      }
      lines.push(`oe_ui_obj_t *${v} = oe_ui_msgbox_add_footer_button(ctx, mb, ${txt});`, src(v, b));
      attachEvents(v, b.on);
    });
    poolBinds += fnBinds;
    msgboxFns.push(`static oe_ui_obj_t *${H};
void ${P}_show_${name}(void)
{
    oe_ui_ctx_t *const ctx = ${P}_ctx;
    if (${H} || !ctx) return;
${bodyText([...lines, ...post]).map((l) => `    ${l}`).join('\n')}
}
void ${P}_close_${name}(void)
{
    oe_ui_obj_t *mb = ${H};
    if (!mb) return;
    ${H} = NULL;
    if (${P}_in_ev) oe_ui_msgbox_close_async(${P}_ctx, mb);
    else oe_ui_msgbox_close(${P}_ctx, mb);
}`);
    fwd.add(`void ${P}_show_${name}(void);`);
    fwd.add(`void ${P}_close_${name}(void);`);
  }
  if (mbNames.length) msgboxFns.unshift(`static uint8_t ${P}_in_ev;`);

  // Every page may exist at once (kept pages, or both sides of a transition); parts get one
  // spare instance each for app code that creates them by hand
  poolBinds += Object.keys(partCount).reduce((n, p) => n + partBinds(p), 0);
  const NB = Math.max(1, poolBinds);
  // Instances of each part that can exist at once: every use on every page, plus one spare
  const inst = {};
  const addUses = (uses, mult, depth = 0) => { if (depth > 32) return; for (const u of uses) { inst[u] = (inst[u] || 0) + mult; addUses(partCount[u]?.uses || [], mult, depth + 1); } };
  addUses(pageUses, 1);
  const pvDefs = pvPools.map(({ name, part, inputs }) => {
    const cap = (inst[part] || 0) + 1;
    return `typedef struct {\n    oe_ui_obj_t *o;\n${inputs.map(({ k, t }) => `    ${t} in_${k};\n`).join('')}} ${name}_t;
static ${name}_t ${name}[${cap}];
static const ${name}_t *${name}_find(const oe_ui_obj_t *o)
{
    int i;
    for (i = 0; i < ${cap}; i++) if (${name}[i].o == o) return &${name}[i];
    return NULL;
}
static void ${name}_put(oe_ui_obj_t *o${inputs.map(({ k, t }) => `, ${t} in_${k}`).join('')})
{
    int i;
    if (!o) return;
    for (i = 0; i < ${cap}; i++) {
        if (!${name}[i].o) {
            ${name}[i].o = o;
${inputs.map(({ k }) => `            ${name}[i].in_${k} = in_${k};\n`).join('')}            return;
        }
    }
}`;
  });

  // ---------------- motions ----------------
  const motionFns = [];
  const execFns = new Map();
  const execFor = (kind, prop, occ = 0) => {
    const baseKey = prop === 'value' ? `value_${kind}` : prop;
    if (!execFns.has(baseKey)) {
      const set = { x: `oe_ui_prop_x(${P}_ctx, o, v)`, y: `oe_ui_prop_y(${P}_ctx, o, v)`, w: `oe_ui_prop_width(${P}_ctx, o, v)`, h: `oe_ui_prop_height(${P}_ctx, o, v)` }[prop]
        || { slider: `oe_ui_slider_set_value(${P}_ctx, o, v)`, arc: `oe_ui_arc_set_value(${P}_ctx, o, v)`, bar: `oe_ui_bar_set_value(${P}_ctx, o, v, false)` }[kind];
      if (!set) fail(`animating the value of <${kind}>`);
      execFns.set(baseKey, `static void ${P}_ex_${baseKey}(oe_ui_obj_t *o, int32_t v, void *u) { (void)u; ${set}; }`);
    }
    if (occ === 0) return `${P}_ex_${baseKey}`;
    const dupKey = `${baseKey}_${occ}`;
    if (!execFns.has(dupKey)) execFns.set(dupKey, `static void ${P}_ex_${dupKey}(oe_ui_obj_t *o, int32_t v, void *u) { ${P}_ex_${baseKey}(o, v, u); }`);
    return `${P}_ex_${dupKey}`;
  };
  const pathFns = [];
  for (const [mname, m] of Object.entries(model.motions)) {
    const total = Math.max(...m.steps.map((s) => s.delay + s.ms));
    const rev = m.reverse;
    const tpTotals = new Map();
    for (const s of m.steps) {
      const tk = `${s.target}|${s.prop}`;
      tpTotals.set(tk, (tpTotals.get(tk) || 0) + 1);
    }
    const tpSeen = new Map();
    const steps = m.steps.map((s) => {
      const t = model.ids[s.target];
      const tk = `${s.target}|${s.prop}`;
      const occ = tpSeen.get(tk) || 0;
      tpSeen.set(tk, occ + 1);
      const effDelay = rev ? total - s.delay - s.ms : s.delay;
      const skipEarly = (tpTotals.get(tk) || 0) > 1 && effDelay > 0;
      let path = EASES[s.ease];
      if (typeof s.ease === 'object') {
        path = nid('bz_');
        const lut = bezierLut(s.ease.bezier);
        pathFns.push(`static int32_t ${path}(int32_t t)\n{\n    static const int32_t lut[33] = { ${lut.join(', ')} };\n    int32_t i;\n    if (t <= 0) return lut[0];\n    if (t >= 32768) return lut[32];\n    i = t >> 10;\n    return lut[i] + (int32_t)(((int64_t)(lut[i + 1] - lut[i]) * (t & 1023)) >> 10);\n}`);
      }
      return { s, ex: execFor(t.kind, s.prop, occ), path, tgt: `${U}.${s.target}`, effDelay, skipEarly };
    });
    // Each step is its own animation: the delay is its timeline offset; the start value is applied
    // at play time (like a timeline at progress 0); reverse plays each step backwards from the end
    motionFns.push(`void ${P}_play_${mname}(void)
{
    oe_ui_anim_cfg_t c;
    ${P}_stop_${mname}();
    if (!${P}_ctx) return;
${steps.map(({ s, ex, path, tgt, effDelay, skipEarly }) => `    if (${tgt}) {
        memset(&c, 0, sizeof c);
        c.target = ${tgt};
        c.exec_cb = ${ex};
        c.start = ${intLit(rev ? s.to : s.from)};
        c.end = ${intLit(rev ? s.from : s.to)};
        c.duration_us = ${s.ms * 1000};
        c.delay_us = ${effDelay * 1000};
${skipEarly ? '        c.skip_early_apply = true;\n' : ''}${m.repeat !== 1 ? `        c.repeat_count = ${m.repeat < 0 ? 'OE_UI_ANIM_REPEAT_INFINITE' : m.repeat};\n        c.repeat_delay_us = ${(total - s.ms) * 1000};\n` : ''}        c.path = ${path};
        (void)oe_ui_anim_start_ex(${P}_ctx, &c, ${P}_ctx->now_us);
    }`).join('\n')}
}
void ${P}_stop_${mname}(void)
{
    if (!${P}_ctx) return;
${[...new Set(steps.map(({ ex, tgt }) => `    if (${tgt}) (void)oe_ui_anim_stop(${P}_ctx, ${tgt}, ${ex});`))].join('\n')}
}`);
  }

  // ---------------- assemble ----------------
  const pages = model.pages.map((p) => p.name);
  const allIds = Object.values(pageIds).flat();
  const varEntries = Object.entries(model.vars);
  const hasLang = !!model.strings;

  // Notify functions: each var (and the language) calls the bindings that read it
  const deps = new Map();
  for (const b of bindFns) for (const d of b.deps) (deps.get(d) || deps.set(d, []).get(d)).push(b.name);
  const notifyFns = [];
  const notifyName = (d) => (d === '__lang' ? `${P}__notify_lang` : `${P}_notify_${d}`);
  for (const [d, fns] of deps) {
    notifyFns.push(`static void ${notifyName(d)}(void)\n{\n    uint16_t i;\n    for (i = 0; i < ${PU}_BINDS; i++) {\n        ${P}_bind_fn_t f = ${P}_binds[i].fn;\n        if (${fns.map((f) => `f == ${f}`).join(' || ')}) f(${P}_binds[i].o, ${P}_binds[i].ud);\n    }\n}`);
  }

  // Header
  const h = [];
  h.push(`// Generated by oe-studio from ${P}.xml (oe dialect v1, native oe_ui target). Do not edit: regenerate instead.`);
  h.push('// Needs oe_ui (and oe_gfx). Frame loop: <name>_frame() per tick; it returns false when idle.');
  h.push(`#ifndef ${PU}_GEN_H`, `#define ${PU}_GEN_H`, '', '#include "oe_ui.h"', '#include "oe_ui_props.h"', '#include "oe_ui_compose.h"', '', '#ifdef __cplusplus', 'extern "C" {', '#endif', '');
  h.push('typedef enum {', ...pages.map((p) => `    ${PU}_PAGE_${p.toUpperCase()},`), `    ${PU}_PAGE__COUNT`, `} ${P}_page_t;`, '');
  h.push('typedef struct {', ...(allIds.length ? allIds.map((id) => `    oe_ui_obj_t *${id};`) : ['    oe_ui_obj_t *unused_;']), `} ${P}_ui_t;`, `extern ${P}_ui_t ${U};`, '');
  for (const [name] of Object.entries(model.assets)) h.push(`extern const oe_ui_img_dsc_t ${P}_img_${name};`);
  if (Object.keys(model.assets).length) h.push('');
  h.push(`/** Take over ctx (its delete / state / frame hooks), reset the state vars and load the start page (${model.start}).`);
  h.push(' *  front is the surface frames render into; back (optional) lets page changes animate. */');
  h.push(`void ${P}_init(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front, oe_gfx_surface_t *back);`);
  h.push(`/** One frame at now_us: page transition, input, animations, render, flush. Returns true while`, ' *  anything is moving or pending (call again next tick); false = idle (sleep until input). */');
  h.push(`bool ${P}_frame(const oe_touch_sample_t *tp, int64_t now_us);`);
  h.push(`/** The surface frames render into now (front and back swap after an animated page change). */`, `oe_gfx_surface_t *${P}_front(void);`);
  h.push(`/** Called by *_async setters (any task): wake the UI task here so the next frame applies them. */`, `void ${P}_set_wake(void (*fn)(void));`);
  h.push(`/** The page's screen object (created if needed). */`, `oe_ui_obj_t *${P}_page(${P}_page_t page);`);
  h.push(`/** Go to a page with a screen-load animation; remembered for ${P}_back(). */`, `void ${P}_go(${P}_page_t page, oe_ui_scr_anim_t anim, uint32_t ms);`);
  h.push(`/** Return to the previous page with the reverse animation. */`, `void ${P}_back(void);`, `${P}_page_t ${P}_current(void);`);
  if (hasLang) h.push(`/** Switch every translated text to a language (${model.strings.langs.join(', ')}); unknown names are ignored. */`, `void ${P}_set_language(const char *lang);`, `const char *${P}_language(void);`);
  if (varEntries.length) h.push('', '/* State vars: set from the UI task; *_async from any task (applied on the next frame). */');
  for (const [k, v] of varEntries) {
    h.push(`void ${P}_set_${k}(${CTYPE[v.type]} v);`, `${CTYPE[v.type]} ${P}_get_${k}(void);`);
    if (v.type !== 'string') h.push(`void ${P}_set_${k}_async(${CTYPE[v.type]} v);`);
  }
  for (const m of Object.keys(model.motions)) h.push(`void ${P}_play_${m}(void);`, `void ${P}_stop_${m}(void);`);
  for (const m of mbNames) h.push(`/** Show / close the message box ${m} (modal over the current page). */`, `void ${P}_show_${m}(void);`, `void ${P}_close_${m}(void);`);
  for (const [pname, part] of Object.entries(model.parts)) if (part.build) h.push(`${part.hole ? '/** hole (may be NULL) receives the container that holds the children of a <use>. */\n' : ''}oe_ui_obj_t *${P}_part_${pname}_create(${['oe_ui_obj_t *parent', ...partParams(part)].join(', ')});`);
  if (stubs.size) h.push('', '/* Event callbacks named by call: actions. Define them in your code (oe-studio writes stubs once). */', ...[...stubs].sort().map((f) => `void ${f}(const oe_ui_event_t *e);`));
  const hTail = ['', '#ifdef __cplusplus', '}', '#endif', '', `#endif // ${PU}_GEN_H`, ''];

  for (const [, v] of varEntries) if (v.type === 'int' && (v.min !== undefined || v.max !== undefined)) used.add('clamp');
  const helpers = helpersC(P, used);
  if (used.has('ceq')) helpers.push(`static bool ${P}_color_eq(oe_ui_color_t a, oe_ui_color_t b) { return a.r == b.r && a.g == b.g && a.b == b.b; }`);
  if (used.has('clear_bg')) helpers.push(`static void ${P}_clear_bg(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) { if (ctx && o) { o->style.has_bg = false; o->style.opacity = 255; oe_ui_invalidate(ctx, o); } }`);
  if (used.has('box_def_bg')) helpers.push(`static void ${P}_box_def_bg(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) { if (ctx && o) { if (o->type == OE_UI_TYPE_CARD) oe_ui_prop_bg_color(ctx, o, OE_UI_PART_MAIN, 0, ctx->theme.bg_card); else { o->style.has_bg = false; o->style.opacity = 255; oe_ui_invalidate(ctx, o); } } }`);
  if (used.has('reset_opa')) helpers.push(`static void ${P}_reset_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) { if (ctx && o) { o->style.opacity = 255; oe_ui_invalidate(ctx, o); } }`);
  if (varEntries.some(([, v]) => v.type === 'string')) helpers.push(`static void ${P}_copy(char *d, size_t n, const char *s)\n{\n    size_t i = 0;\n    if (!d || !n) return;\n    while (s && s[i] && i + 1 < n) { d[i] = s[i]; i++; }\n    if (s && (((unsigned char)s[i] & 0xC0u) == 0x80u)) {\n        while (i > 0 && (((unsigned char)d[i - 1] & 0xC0u) == 0x80u)) i--;\n        if (i > 0 && (unsigned char)d[i - 1] >= 0xC0u) i--;\n    }\n    d[i] = 0;\n}`);
  if (varEntries.some(([, v]) => v.type === 'color')) helpers.push(`static uint32_t ${P}_color_u32(oe_ui_color_t c) { return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b; }`);

  // Translations
  const trDefs = [];
  if (hasLang) {
    const { langs, table } = model.strings;
    trDefs.push(`static const char *const ${P}_tr_langs[${langs.length}] = { ${langs.map(cstr).join(', ')} };`);
    if (usesTr) trDefs.push(`static const char *const ${P}_tr_text[${Math.max(1, trTags.length)}][${langs.length}] = {\n${trTags.map((t) => `    { ${langs.map((l) => (table[t][l] !== undefined ? cstr(table[t][l]) : cstr(t))).join(', ')} },`).join('\n') || `    { ${langs.map(() => '""').join(', ')} },`}\n};`);
    if (usesKb) trDefs.push(`static const int8_t ${P}_tr_kb[${langs.length}] = { ${langs.map((l) => { const k = KB_LANGS[l.slice(0, 2)]; return k && (l.length === 2 || '-_'.includes(l[2])) ? k : '-1'; }).join(', ')} };`);
    trDefs.push(`static uint8_t ${P}_lang;`);
    if (usesTr) trDefs.push(`static const char *${P}_tr(int tag) { return ${P}_tr_text[tag][${P}_lang]; }`);
  }

  // State
  const stDefs = [];
  if (varEntries.length) {
    stDefs.push('typedef struct {', ...varEntries.map(([k, v]) => (v.type === 'string' ? `    char ${k}[${STR_BUF}];` : `    ${CTYPE[v.type]} ${k};`)), `} ${P}_state_t;`);
    const init = varEntries.map(([, v]) => {
      if (v.type === 'string') return cstr(v.init);
      if (v.type === 'color') return rgb(v.init);
      if (v.type === 'float') return `${Number.isInteger(v.init) ? `${v.init}.0` : v.init}f`;
      if (v.type === 'bool') return v.init ? 'true' : 'false';
      return intLit(v.init);
    });
    stDefs.push(`static const ${P}_state_t ${P}_st0 = { ${init.join(', ')} };`, `static ${P}_state_t ${S};`);
    for (const [k, v] of varEntries) if (v.type !== 'string') stDefs.push(`static uint32_t ${P}_av_${k};`, `static uint8_t ${P}_af_${k};`);
  }

  const keep = model.pages.map((p) => (p.keep ? 'true' : 'false'));
  const runtime = `typedef void (*${P}_bind_fn_t)(oe_ui_obj_t *o, oe_ui_obj_t *ud);
typedef struct {
    oe_ui_obj_t *o, *ud;
    ${P}_bind_fn_t fn;
} ${P}_bind_t;
#define ${PU}_BINDS ${NB}
static ${P}_bind_t ${P}_binds[${PU}_BINDS];
typedef struct {
    void (*cascade)(oe_ui_obj_t *o);
} ${P}_site_t;
static oe_ui_ctx_t *${P}_ctx;
static oe_gfx_surface_t *${P}_fb, *${P}_bb;
static int64_t ${P}_last_us;
static bool ${P}_have_last;
typedef void (*${P}_wake_fn_t)(void);
static ${P}_wake_fn_t ${P}_wake;
static void (*${P}_watch)(oe_ui_obj_t *obj);
${stats.bindings ? `
/* Keep o current with fn (called now and whenever a var it reads changes) */
static void ${P}_bind(oe_ui_obj_t *o, ${P}_bind_fn_t fn, oe_ui_obj_t *ud)
{
    uint16_t i;
    if (!o) return;
    for (i = 0; i < ${PU}_BINDS; i++) {
        if (!${P}_binds[i].fn) {
            ${P}_binds[i].o = o;
            ${P}_binds[i].ud = ud;
            ${P}_binds[i].fn = fn;
            break;
        }
    }
    fn(o, ud);
}` : ''}`;
  const sitesDef = `static const ${P}_site_t ${P}_sites[${Math.max(1, sites.length)}] = { ${sites.length ? sites.map((s) => `{ ${s} }`).join(', ') : '{ NULL }'} };
${sites.length ? `/* The object's look cascade runs on its state changes (its user_data names the site) */
static void ${P}_site(oe_ui_obj_t *o, int site) { if (o) oe_ui_set_event_cb(o, o->on_event, (void *)&${P}_sites[site]); }
` : ''}${stats.handlers ? `/* Event handler; the look site stays */
static void ${P}_on(oe_ui_obj_t *o, oe_ui_event_cb_t fn) { if (o) oe_ui_set_event_cb(o, fn, o->user_data); }
` : ''}`.replace(/\n$/, '');

  const navDefs = `static oe_ui_obj_t *(*const ${P}_page_create_fn[${PU}_PAGE__COUNT])(void) = { ${pages.map((p) => `${P}_page_${p}_create`).join(', ')} };
static void (*const ${P}_page_forget_fn[${PU}_PAGE__COUNT])(void) = { ${pages.map((p) => `${P}_page_${p}_forget`).join(', ')} };
static const bool ${P}_page_keep[${PU}_PAGE__COUNT] = { ${keep.join(', ')} };
static oe_ui_obj_t *${P}_page_obj[${PU}_PAGE__COUNT];
static int ${P}_cur = -1;
#define ${PU}_HISTORY 8
static struct {
    uint8_t page;
    uint8_t anim;
    uint16_t ms;
} ${P}_hist[${PU}_HISTORY];
static uint8_t ${P}_hist_n;`;

  const hooks = `static void ${P}_on_delete(oe_ui_obj_t *obj, uint16_t idx, void *hook_ctx)
{
    uint16_t i;
    int p;
    (void)idx; (void)hook_ctx;
    for (p = 0; p < ${PU}_PAGE__COUNT; p++) {
        if (${P}_page_obj[p] == obj) {
            if (!${P}_page_keep[p]) ${P}_page_forget_fn[p]();
            ${P}_page_obj[p] = NULL;
        }
    }
    for (i = 0; i < ${PU}_BINDS; i++) {
        if (${P}_binds[i].o == obj || ${P}_binds[i].ud == obj) memset(&${P}_binds[i], 0, sizeof ${P}_binds[i]);
    }
${pvPools.map(({ name }) => `    for (i = 0; i < sizeof ${name} / sizeof ${name}[0]; i++) if (${name}[i].o == obj) ${name}[i].o = NULL;\n`).join('')}
${mbNames.map((n) => `    if (obj == ${P}_mb_${n}) ${P}_mb_${n} = NULL;\n`).join('')}    if (${P}_watch) ${P}_watch(obj);
}

/* A state change re-runs the object's look cascade (objects with .pressed / .checked / ... looks) */
static void ${P}_on_state(oe_ui_obj_t *obj, void *hook_ctx)
{
    uintptr_t u = (uintptr_t)obj->user_data, b = (uintptr_t)&${P}_sites[0];
    (void)hook_ctx;
    if (u >= b && u < b + sizeof ${P}_sites && ((const ${P}_site_t *)obj->user_data)->cascade) ((const ${P}_site_t *)obj->user_data)->cascade(obj);
}

/* Apply the *_async sets that arrived since the last frame */
static bool ${P}_on_frame(oe_ui_ctx_t *ctx, int64_t now_us, void *hook_ctx)
{
    (void)ctx; (void)now_us; (void)hook_ctx;
${varEntries.filter(([, v]) => v.type !== 'string').map(([k, v]) => {
    const raw = `__atomic_load_n(&${P}_av_${k}, __ATOMIC_RELAXED)`;
    const val = v.type === 'float' ? `${P}_u2f(${raw})` : v.type === 'color' ? `oe_ui_hex(${raw})` : v.type === 'bool' ? `${raw} != 0` : `(int32_t)${raw}`;
    return `    if (__atomic_exchange_n(&${P}_af_${k}, 0, __ATOMIC_ACQUIRE)) ${P}_set_${k}(${val});`;
  }).join('\n')}
    return false;
}`;
  const needFloatBits = varEntries.some(([, v]) => v.type === 'float');
  if (needFloatBits) helpers.push(`static uint32_t ${P}_f2u(float f) { uint32_t u; memcpy(&u, &f, sizeof u); return u; }`, `static float ${P}_u2f(uint32_t u) { float f; memcpy(&f, &u, sizeof f); return f; }`);

  const nav = `static oe_ui_scr_anim_t ${P}_reverse(oe_ui_scr_anim_t a)
{
    switch (a) {
${Object.entries(REVERSE_ANIM).filter(([k, v]) => k !== v).map(([k, v]) => `    case ${ANIM(k)}: return ${ANIM(v)};`).join('\n')}
    default: return a;
    }
}

oe_ui_obj_t *${P}_page(${P}_page_t page)
{
    if ((int)page < 0 || page >= ${PU}_PAGE__COUNT || !${P}_ctx) return NULL;
    if (!${P}_page_obj[page]) ${P}_page_obj[page] = ${P}_page_create_fn[page]();
    return ${P}_page_obj[page];
}

static void ${P}_load(${P}_page_t page, oe_ui_scr_anim_t anim, uint32_t ms)
{
    const int from = ${P}_cur;
${mbNames.map((n) => `    ${P}_close_${n}(); // A message box belongs to the page it was shown on\n`).join('')}    oe_ui_obj_t *scr = ${P}_page(page);
    bool del = from >= 0 && from != (int)page && !${P}_page_keep[from];
    if (!scr) return;
    ${P}_cur = (int)page;
    (void)oe_ui_screen_load_anim(${P}_ctx, scr, anim, ms, 0, del);
}

void ${P}_go(${P}_page_t page, oe_ui_scr_anim_t anim, uint32_t ms)
{
    if ((int)page < 0 || page >= ${PU}_PAGE__COUNT || (int)page == ${P}_cur) return;
    if (${P}_cur >= 0) {
        if (${P}_hist_n == ${PU}_HISTORY) {
            memmove(&${P}_hist[0], &${P}_hist[1], sizeof ${P}_hist[0] * (${PU}_HISTORY - 1));
            ${P}_hist_n--;
        }
        ${P}_hist[${P}_hist_n].page = (uint8_t)${P}_cur;
        ${P}_hist[${P}_hist_n].anim = (uint8_t)${P}_reverse(anim);
        ${P}_hist[${P}_hist_n].ms = (uint16_t)(ms > 65535u ? 65535u : ms);
        ${P}_hist_n++;
    }
    ${P}_load(page, anim, ms);
}

void ${P}_back(void)
{
    if (!${P}_hist_n) return;
    ${P}_hist_n--;
    ${P}_load((${P}_page_t)${P}_hist[${P}_hist_n].page, (oe_ui_scr_anim_t)${P}_hist[${P}_hist_n].anim, ${P}_hist[${P}_hist_n].ms);
}

${P}_page_t ${P}_current(void) { return (${P}_page_t)${P}_cur; }`;

  const asyncResets = varEntries.filter(([, v]) => v.type !== 'string').map(([k]) => `    __atomic_store_n(&${P}_af_${k}, 0, __ATOMIC_RELAXED);\n`).join('');
  const mbResets = (mbNames.length ? `    ${P}_in_ev = 0;\n` : '') + mbNames.map((n) => `    ${P}_mb_${n} = NULL;\n`).join('');
  const initFn = `void ${P}_init(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front, oe_gfx_surface_t *back)
{
    ${P}_ctx = ctx;
    ${P}_fb = front;
    ${P}_bb = back;
    ${P}_have_last = false;
    memset(${P}_binds, 0, sizeof ${P}_binds);
    memset(${P}_page_obj, 0, sizeof ${P}_page_obj);
    memset(&${U}, 0, sizeof ${U});
${mbResets}${pvPools.map(({ name }) => `    memset(${name}, 0, sizeof ${name});\n`).join('')}${asyncResets}${varEntries.length ? `    ${S} = ${P}_st0;\n` : ''}${hasLang ? `    ${P}_lang = 0;\n` : ''}    if (!ctx) return;
    ctx->on_delete = ${P}_on_delete;
    ctx->on_delete_ctx = NULL;
    ctx->on_state_change = ${P}_on_state;
    ctx->on_state_change_ctx = NULL;
    ctx->on_frame = ${P}_on_frame;
    ctx->on_frame_ctx = NULL;
    ctx->on_value_change = NULL;
    oe_ui_set_back_surface(ctx, back); // Animated page changes and tileview swipes composite from it
${model.pages.filter((p) => p.keep).map((p) => `    (void)${P}_page(${PU}_PAGE_${p.name.toUpperCase()});`).join('\n')}
    ${P}_cur = -1;
    ${P}_hist_n = 0;
    ${P}_load(${PU}_PAGE_${model.start.toUpperCase()}, OE_UI_SCR_ANIM_NONE, 0);
}

bool ${P}_frame(const oe_touch_sample_t *tp, int64_t now_us)
{
    oe_ui_ctx_t *ctx = ${P}_ctx;
    oe_ui_scr_step_t st;
    float dt_s;
    bool busy;
    if (!ctx || !${P}_fb) return false;
    dt_s = (${P}_have_last && now_us > ${P}_last_us) ? (float)(now_us - ${P}_last_us) * 1e-6f : 0.016f;
    ${P}_last_us = now_us;
    ${P}_have_last = true;
    // An animated page change owns the frame (prep band or composite push; input ignored)
    st = oe_ui_screen_trans_step(ctx, ${P}_fb, ${P}_bb, now_us);
    if (st != OE_UI_SCR_STEP_IDLE) {
        if (st == OE_UI_SCR_STEP_DONE) { // Back holds the new page and the panel shows it
            oe_gfx_surface_t *t = ${P}_fb;
            ${P}_fb = ${P}_bb;
            ${P}_bb = t;
            oe_ui_set_back_surface(ctx, ${P}_bb);
        }
        return true;
    }
    busy = oe_ui_step_and_render(ctx, ${P}_fb, tp, now_us, dt_s);
    if (oe_gfx_is_dirty(${P}_fb)) {
        int rects = 0;
        oe_gfx_flush(${P}_fb, &rects);
    }
    // A held finger keeps the loop at frame rate (drag / long press need continuous samples)
    return busy || (tp && tp->pressed) || oe_ui_screen_trans_busy(ctx);
}

oe_gfx_surface_t *${P}_front(void) { return ${P}_fb; }
void ${P}_set_wake(void (*fn)(void)) { __atomic_store_n(&${P}_wake, fn, __ATOMIC_RELEASE); }`;

  const accessors = [];
  for (const [k, v] of varEntries) {
    const n = deps.has(k) ? `    ${notifyName(k)}();\n` : '';
    if (v.type === 'string') {
      accessors.push(`void ${P}_set_${k}(const char *v)\n{\n    if (strcmp(${S}.${k}, v ? v : "") == 0) return;\n    ${P}_copy(${S}.${k}, sizeof ${S}.${k}, v);\n${n}}`, `const char *${P}_get_${k}(void) { return ${S}.${k}; }`);
      continue;
    }
    const ty = CTYPE[v.type];
    const clamp = v.type === 'int' && (v.min !== undefined || v.max !== undefined) ? `    v = ${P}_clamp(v, ${v.min !== undefined ? intLit(v.min) : 'INT32_MIN'}, ${v.max !== undefined ? intLit(v.max) : 'INT32_MAX'});\n` : '';
    const same = v.type === 'color' ? `${P}_color_eq(${S}.${k}, v)` : `${S}.${k} == v`;
    if (v.type === 'color') used.add('ceq');
    accessors.push(`void ${P}_set_${k}(${ty} v)\n{\n${clamp}    if (${same}) return;\n    ${S}.${k} = v;\n${n}}`, `${ty} ${P}_get_${k}(void) { return ${S}.${k}; }`);
    const enc = v.type === 'float' ? `${P}_f2u(v)` : v.type === 'color' ? `${P}_color_u32(v)` : v.type === 'bool' ? '(v ? 1u : 0u)' : '(uint32_t)v';
    accessors.push(`void ${P}_set_${k}_async(${ty} v)\n{\n    ${P}_wake_fn_t w;\n    __atomic_store_n(&${P}_av_${k}, ${enc}, __ATOMIC_RELAXED);\n    __atomic_store_n(&${P}_af_${k}, (uint8_t)1, __ATOMIC_RELEASE);\n    w = __atomic_load_n(&${P}_wake, __ATOMIC_ACQUIRE);\n    if (w) w();\n}`);
  }
  if (used.has('ceq') && !helpers.some((x) => x.includes(`${P}_color_eq(`))) helpers.push(`static bool ${P}_color_eq(oe_ui_color_t a, oe_ui_color_t b) { return a.r == b.r && a.g == b.g && a.b == b.b; }`);
  const langFns = hasLang ? `void ${P}_set_language(const char *lang)
{
    uint8_t i;
    for (i = 0; i < ${model.strings.langs.length}; i++) {
        if (lang && strcmp(lang, ${P}_tr_langs[i]) == 0) {
            if (${P}_lang == i) return;
            ${P}_lang = i;
${deps.has('__lang') ? `            ${notifyName('__lang')}();\n` : ''}            return;
        }
    }
}
const char *${P}_language(void) { return ${P}_tr_langs[${P}_lang]; }` : '';

  const body = [];
  body.push(`// Generated by oe-studio from ${P}.xml (oe dialect v1, native oe_ui target). Do not edit: regenerate instead.`);
  body.push(`// ${model.pages.length} page(s), ${stats.objects} object(s), ${stats.cascades} look cascade(s), ${stats.bindings} binding(s), ${stats.handlers} event handler(s).`);
  body.push(`#include "${P}_gen.h"`, '#include <stdint.h>', '#include <stdio.h>', '#include <string.h>', '');
  body.push('#ifdef OE_STUDIO_PREVIEW', '#include "oe_studio_preview.h"', `#define ${PU}_SRC(o, line, col) oe_studio_tag((o), (line), (col))`, '#else',
    `#define ${PU}_SRC(o, line, col) ((void)(o))`, '#endif', '');
  body.push(`${P}_ui_t ${U};`, '');
  if (stDefs.length) body.push(...stDefs, '');
  body.push(runtime, '');
  if (pvDefs.length) body.push(...pvDefs, '');
  if (assetDefs.length) body.push(...assetDefs, '');
  if (gradDefs.length) body.push('#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS', ...gradDefs, '#endif', '');
  if (trDefs.length) body.push(...trDefs, '');
  if (helpers.length) body.push(...helpers, '');
  body.push(...[...fwd].sort(), '');
  body.push(sitesDef, '');
  if (execFns.size) body.push(...execFns.values(), '');
  if (pathFns.length) body.push(...pathFns.map((s) => `${s}\n`));
  body.push(...motionFns.map((s) => `${s}\n`));
  body.push(...msgboxFns.map((s) => `${s}\n`));
  body.push(...cascFns.map((s) => `${s}\n`));
  body.push(...bindFns.map((b) => `${b.text}\n`));
  body.push(...notifyFns.map((s) => `${s}\n`));
  body.push(...handlers.map((s) => `${s}\n`));
  body.push(...partFns.map((s) => `${s}\n`));
  body.push(...pageFns.map((s) => `${s}\n`));
  body.push(...forgetFns.map((s) => `${s}\n`));
  body.push(navDefs, '', hooks, '', nav, '', initFn, '');
  if (langFns) body.push(langFns, '');
  body.push(...accessors, '');
  body.push(...studioBlock(P, pages, varEntries, {
    setup: `static void ${P}_studio_setup(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front, oe_gfx_surface_t *back) { ${P}_init(ctx, front, back); }`,
    frame: `static int64_t ${P}_studio_t;\nstatic void ${P}_studio_frame(const oe_touch_sample_t *tp) { ${P}_studio_t += 16000; (void)${P}_frame(tp, ${P}_studio_t); }`,
    lang: hasLang ? `static void ${P}_studio_lang(const char *l) { ${P}_set_language(l); }` : `static void ${P}_studio_lang(const char *l) { (void)l; }`,
    watch: `static void ${P}_studio_watch(void (*fn)(oe_ui_obj_t *)) { ${P}_watch = fn; }`,
    color: (x) => `${P}_color_u32(${x})`,
    mkcolor: (x) => `oe_ui_hex(${x})`,
    noAnim: 'OE_UI_SCR_ANIM_NONE',
  }));

  return {
    files: { [`${P}_gen.h`]: [...h, ...hTail].join('\n'), [`${P}_gen.c`]: body.join('\n') },
    stubs: [...stubs].sort(),
    eventParam: 'const oe_ui_event_t *e',
    stats,
  };
}
