// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// The `oe` dialect v1 schema, as data.
//
// One table drives the validator, the C generator, the studio's palette and inspector, and the
// MCP tool descriptions. Attribute types:
//   int / uint       integer literal, or $value of that type
//   num              integer literal, $value, or {expr} (bound: re-applied when the expression changes)
//   bool             true|false, or $value
//   cond             true|false, or {expr} (bound)
//   px               integer pixels
//   size             px | N% | content (content = not set: the widget sizes itself)
//   pos              px | center (offset from `align`; LVGL positions take pixels only)
//   color            #RGB | #RRGGBB | $value
//   opa              0..255 | N%
//   text             literal text | @string-id (translated) | {expr} (bound)
//   string           literal text
//   ident            C identifier
//   options          'A|B|C' (write \| for a literal bar)
//   points           'x,y x,y …'
//   list             comma-separated integers
//   ref:<kinds>      id of an element of one of those kinds
//   asset            name of an <asset>
//   fade             name of a <fade> gradient in <theme>
//   enum             one of `values`

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const PKG_PATH = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../package.json');
export const STUDIO_VERSION = JSON.parse(fs.readFileSync(PKG_PATH, 'utf8')).version || '0.6.0';
export const VERSION = 1;

export const FONTS = { 12: 'lv_font_montserrat_12', 14: 'lv_font_montserrat_14', 16: 'lv_font_montserrat_16',
  18: 'lv_font_montserrat_18', 20: 'lv_font_montserrat_20', 24: 'lv_font_montserrat_24', 26: 'lv_font_montserrat_26',
  28: 'lv_font_montserrat_28', 44: 'lv_font_montserrat_44', 48: 'lv_font_montserrat_48' };

/** oe_ui's OE_UI_MAX_CHILDREN: a parent holds at most this many children (extra ones are not created). */
export const MAX_CHILDREN = 16;

/** Fonts with a reduced glyph set: size → characters they can draw (others are skipped). */
export const FONT_GLYPHS = { 44: '+,-./0123456789:', 48: '+,-./0123456789:' };

export const PARTS = { main: 'LV_PART_MAIN', indicator: 'LV_PART_INDICATOR', knob: 'LV_PART_KNOB', items: 'LV_PART_ITEMS', selected: 'LV_PART_SELECTED' };
export const STATES = { pressed: 'LV_STATE_PRESSED', checked: 'LV_STATE_CHECKED', disabled: 'LV_STATE_DISABLED', focused: 'LV_STATE_FOCUSED' };

const e = (...values) => ({ type: 'enum', values });

/** Style properties. `fn` is the lv_obj_set_style_<fn> / lv_style_set_<fn> suffix; `shared` = has an lv_style_set_* form. */
export const LOOK_PROPS = {
  bg: { type: 'color', fn: 'bg_color', shared: true, desc: 'Background colour' },
  'bg-opa': { type: 'opa', fn: 'bg_opa', shared: true, desc: 'Background opacity' },
  'bg-grad': { type: 'color', fn: 'bg_grad_color', shared: true, desc: 'Gradient end colour (needs grad-dir)' },
  'grad-dir': { ...e('none', 'ver', 'hor', 'linear', 'radial', 'conical'), fn: 'bg_grad_dir', shared: true, desc: 'Gradient direction' },
  'main-stop': { type: 'uint', max: 255, fn: 'bg_main_stop', shared: true, desc: 'Gradient start stop (0–255)' },
  'grad-stop': { type: 'uint', max: 255, fn: 'bg_grad_stop', shared: true, desc: 'Gradient end stop (0–255)' },
  border: { type: 'px', fn: 'border_width', shared: true, desc: 'Border width' },
  'border-color': { type: 'color', fn: 'border_color', shared: true, desc: 'Border colour' },
  radius: { type: 'px', fn: 'radius', shared: true, desc: 'Corner radius' },
  pad: { type: 'px', fn: 'pad_all', shared: true, desc: 'Padding on all sides' },
  'pad-row': { type: 'px', fn: 'pad_row', shared: true, desc: 'Gap between rows' },
  'pad-col': { type: 'px', fn: 'pad_column', shared: true, desc: 'Gap between columns' },
  'text-color': { type: 'color', fn: 'text_color', shared: true, desc: 'Text colour' },
  'text-align': { ...e('auto', 'left', 'center', 'right'), fn: 'text_align', shared: true, desc: 'Text alignment' },
  font: { ...e(...Object.keys(FONTS)), fn: 'text_font', shared: true, desc: 'Font size (px)' },
  'line-space': { type: 'px', fn: 'text_line_space', shared: false, desc: 'Extra space between text lines' },
  'line-width': { type: 'px', fn: 'line_width', shared: true, desc: 'Line width' },
  'line-color': { type: 'color', fn: 'line_color', shared: true, desc: 'Line colour' },
  'line-rounded': { type: 'bool', fn: 'line_rounded', shared: true, desc: 'Round line ends' },
  'arc-width': { type: 'px', fn: 'arc_width', shared: true, desc: 'Arc width' },
  'arc-color': { type: 'color', fn: 'arc_color', shared: true, desc: 'Arc colour' },
  'arc-rounded': { type: 'bool', fn: 'arc_rounded', shared: true, desc: 'Round arc ends' },
  'image-recolor': { type: 'color', fn: 'image_recolor', shared: false, desc: 'Image tint colour' },
  'image-recolor-opa': { type: 'opa', fn: 'image_recolor_opa', shared: false, desc: 'Image tint strength' },
  'image-opa': { type: 'opa', fn: 'image_opa', shared: false, desc: 'Image opacity' },
  length: { type: 'px', fn: 'length', shared: true, desc: 'Tick length (scales)' },
};

/** Attributes every widget accepts (besides look properties). */
export const COMMON = {
  id: { type: 'ident', desc: 'Name; the generated C exposes it as ui_<id>' },
  x: { type: 'pos', desc: 'X: px or center' },
  y: { type: 'pos', desc: 'Y: px or center' },
  w: { type: 'size', desc: 'Width: px, N% or content' },
  h: { type: 'size', desc: 'Height: px, N% or content' },
  align: { ...e('top-left', 'top-mid', 'top-right', 'left-mid', 'center', 'right-mid', 'bottom-left', 'bottom-mid', 'bottom-right'), desc: 'Anchor in the parent; x / y offset from it' },
  look: { type: 'look', desc: 'Named looks (space-separated), applied in order' },
  fade: { type: 'fade', desc: 'Named <fade> gradient background from <theme>' },
  hidden: { type: 'bool', desc: 'Start hidden' },
  'show-if': { type: 'cond', desc: 'Visible while the expression is true' },
  'checked-if': { type: 'cond', desc: 'Checked state while the expression is true' },
  'disabled-if': { type: 'cond', desc: 'Disabled state while the expression is true' },
  clickable: { type: 'bool', desc: 'Receives taps' },
  scrollable: { type: 'bool', desc: 'Scrolls its children' },
  checkable: { type: 'bool', desc: 'Toggles the checked state on tap' },
};

/** Container attributes (flex). */
export const FLEX = {
  flow: { ...e('row', 'column', 'none'), desc: 'Flex layout of the children' },
  main: { ...e('start', 'center', 'end', 'between', 'around', 'evenly'), desc: 'Main-axis alignment' },
  cross: { ...e('start', 'center', 'end'), desc: 'Cross-axis alignment' },
  gap: { type: 'px', desc: 'Gap between children' },
};

const RANGE = {
  min: { type: 'int', default: 0, desc: 'Minimum' },
  max: { type: 'int', default: 100, desc: 'Maximum' },
  value: { type: 'num', desc: 'Value (or an expression)' },
};

/**
 * Widgets. `c` is the LVGL create call, `link` the bound-value type of `link="var"`,
 * `container` whether it takes widget children, `children` the extra child tags it allows,
 * `interactive` whether the round-safe-area lint checks it.
 */
export const WIDGETS = {
  box: { c: 'lv_obj_create', container: true, desc: 'Container (card, row, column)', attrs: { ...FLEX }, w: 200, h: 120 },
  label: { c: 'lv_label_create', desc: 'Text', attrs: { text: { type: 'text', desc: 'Text, @string or {expr}' } }, w: 'content', h: 'content' },
  button: { c: 'lv_button_create', container: true, interactive: true, desc: 'Button (text makes a centred label)', attrs: { text: { type: 'text', desc: 'Label text' }, ...FLEX }, w: 160, h: 56 },
  switch: { c: 'lv_switch_create', interactive: true, link: 'bool', desc: 'On / off switch', attrs: {}, w: 64, h: 36 },
  checkbox: { c: 'lv_checkbox_create', interactive: true, link: 'bool', desc: 'Checkbox with text', attrs: { text: { type: 'string', desc: 'Text' } }, w: 'content', h: 'content' },
  slider: { c: 'lv_slider_create', interactive: true, link: 'int', desc: 'Horizontal slider', attrs: { ...RANGE }, w: 280, h: 16 },
  arc: { c: 'lv_arc_create', interactive: true, link: 'int', desc: 'Arc dial', attrs: { ...RANGE, 'bg-start': { type: 'int', desc: 'Background start angle' }, 'bg-end': { type: 'int', desc: 'Background end angle' } }, w: 200, h: 200 },
  bar: { c: 'lv_bar_create', link: 'int', desc: 'Progress bar', attrs: { ...RANGE }, w: 280, h: 16 },
  dropdown: { c: 'lv_dropdown_create', interactive: true, link: 'int', desc: 'Drop-down list', attrs: { options: { type: 'options', desc: 'Options, A|B|C' }, selected: { type: 'num', desc: 'Selected index' } }, w: 200, h: 48 },
  textarea: { c: 'lv_textarea_create', interactive: true, desc: 'Text input', attrs: { text: { type: 'string' }, placeholder: { type: 'string' }, 'one-line': { type: 'bool' }, password: { type: 'bool' } }, w: 300, h: 56 },
  keyboard: { c: 'lv_keyboard_create', interactive: true, desc: 'On-screen keyboard', attrs: { target: { type: 'ref:textarea', desc: 'Text input it types into' } }, w: 466, h: 200 },
  chart: { c: 'lv_chart_create', desc: 'Line chart (one series)', attrs: { min: { type: 'int', default: 0 }, max: { type: 'int', default: 100 } }, children: ['series'], w: 300, h: 140 },
  menu: { c: 'lv_menu_create', interactive: true, desc: 'Drill-down menu: pages of items with a back button', attrs: { root: { type: 'ref:menu-page', required: true, desc: 'First page' }, 'root-back': { type: 'bool', desc: 'Back button on the first page too' } }, children: ['menu-page'], w: '100%', h: '100%' },
  spinner: { c: 'lv_spinner_create', desc: 'Busy indicator', attrs: { ms: { type: 'uint', default: 1000, desc: 'Turn time' }, sweep: { type: 'uint', default: 60, desc: 'Arc length (degrees)' } }, w: 64, h: 64 },
  led: { c: 'lv_led_create', desc: 'Indicator light', attrs: { color: { type: 'color' }, brightness: { type: 'num', desc: '0–255' }, on: { type: 'cond' } }, w: 24, h: 24 },
  line: { c: 'lv_line_create', desc: 'Polyline', attrs: { points: { type: 'points', desc: "'x,y x,y …'" } }, w: 'content', h: 'content' },
  image: { c: 'lv_image_create', desc: 'Image', attrs: { src: { type: 'asset' }, scale: { type: 'num', desc: '256 = 1×' }, rotation: { type: 'num', desc: '0.1° units' }, 'pivot-x': { type: 'int' }, 'pivot-y': { type: 'int' } }, w: 'content', h: 'content' },
  imagebutton: { c: 'lv_imagebutton_create', interactive: true, desc: 'Image button', attrs: { src: { type: 'asset', desc: 'Released image' }, 'src-pressed': { type: 'asset', desc: 'Pressed image' } }, w: 'content', h: 'content' },
  scale: { c: 'lv_scale_create', desc: 'Round or linear scale with needles', attrs: { mode: { ...e('round-inner', 'round-outer', 'horizontal-top', 'horizontal-bottom', 'vertical-left', 'vertical-right'), default: 'round-inner' }, min: { type: 'int', default: 0 }, max: { type: 'int', default: 100 }, ticks: { type: 'uint', desc: 'Total tick count' }, 'major-every': { type: 'uint' }, labels: { type: 'bool' }, 'angle-range': { type: 'uint' }, rotation: { type: 'num', desc: 'Rotation (degrees)' } }, children: ['section', 'needle'], w: 240, h: 240 },
  roller: { c: 'lv_roller_create', interactive: true, link: 'int', desc: 'Option roller', attrs: { options: { type: 'options' }, selected: { type: 'num' }, rows: { type: 'uint', desc: 'Visible rows' }, infinite: { type: 'bool' } }, w: 160, h: 'content' },
  list: { c: 'lv_list_create', desc: 'List of text and button rows', attrs: {}, children: ['list-text', 'list-button'], w: 320, h: 300 },
  tileview: { c: 'lv_tileview_create', interactive: true, desc: 'Swipeable full-size tiles', attrs: {}, children: ['tile'], w: '100%', h: '100%' },
  tabview: { c: 'lv_tabview_create', interactive: true, desc: 'Tab bar and swipeable pages', attrs: { bar: { ...e('top', 'bottom'), default: 'top' }, 'bar-size': { type: 'px' } }, children: ['tab'], w: '100%', h: '100%' },
  buttonmatrix: { c: 'lv_buttonmatrix_create', interactive: true, desc: 'Grid of buttons in one object', attrs: { 'one-checked': { type: 'bool' } }, children: ['row'], w: 300, h: 160 },
  spinbox: { c: 'lv_spinbox_create', interactive: true, link: 'int', desc: 'Numeric spinbox', attrs: { digits: { type: 'uint', default: 4 }, 'dec-at': { type: 'uint', default: 0, desc: 'Digits before the decimal point (0 = none)' }, min: { type: 'int', default: -9999 }, max: { type: 'int', default: 9999 }, step: { type: 'uint', default: 1 }, value: { type: 'num' }, rollover: { type: 'bool' } }, w: 'content', h: 'content' },
  table: { c: 'lv_table_create', desc: 'Table', attrs: { cols: { type: 'list', desc: 'Column widths, e.g. 120,80' } }, children: ['cell'], w: 'content', h: 'content' },
};

/** Elements that only exist inside one parent. */
export const SUB = {
  on: { parents: '*', attrs: { tap: { type: 'actions' }, press: { type: 'actions' }, release: { type: 'actions' }, long: { type: 'actions' }, change: { type: 'actions' }, load: { type: 'actions' }, unload: { type: 'actions' } } },
  section: { parents: ['scale'], attrs: { from: { type: 'int', required: true }, to: { type: 'int', required: true }, color: { type: 'color' }, width: { type: 'px' } } },
  needle: { parents: ['scale'], attrs: { id: { type: 'ident' }, value: { type: 'num', required: true }, length: { type: 'int', default: 80 }, color: { type: 'color' }, width: { type: 'px' } } },
  'list-text': { parents: ['list'], attrs: { text: { type: 'string', required: true } } },
  'list-button': { parents: ['list'], attrs: { id: { type: 'ident' }, text: { type: 'string', required: true } }, events: true },
  series: { parents: ['chart'], attrs: { color: { type: 'color' }, values: { type: 'list', desc: 'Initial points, oldest first' }, push: { type: 'num', desc: 'Each new value of this expression is added as a point' } } },
  'menu-page': { parents: ['menu'], container: true, attrs: { id: { type: 'ident', required: true }, title: { type: 'string' } }, children: ['menu-item', 'menu-section', 'menu-separator'] },
  'menu-section': { parents: ['menu-page'], container: true, attrs: {}, children: ['menu-item', 'menu-separator'] },
  'menu-item': { parents: ['menu-page', 'menu-section'], container: true, events: true, attrs: { id: { type: 'ident' }, text: { type: 'text' }, page: { type: 'ref:menu-page', desc: 'Page this item opens' } } },
  'menu-separator': { parents: ['menu-page', 'menu-section'], attrs: {} },
  tile: { parents: ['tileview'], container: true, attrs: { col: { type: 'uint', required: true }, row: { type: 'uint', required: true }, dir: { ...e('all', 'hor', 'ver', 'left', 'right', 'top', 'bottom', 'none'), default: 'all' }, ...FLEX } },
  tab: { parents: ['tabview'], container: true, attrs: { title: { type: 'string', required: true }, ...FLEX } },
  row: { parents: ['buttonmatrix'], attrs: {}, children: ['key'] },
  key: { parents: ['row'], attrs: { text: { type: 'string', required: true }, w: { type: 'uint', max: 15, desc: 'Width units (1–15)' }, ctrl: { type: 'flags', values: ['hidden', 'disabled', 'checkable', 'checked', 'click-trig', 'no-repeat'] } } },
  cell: { parents: ['table'], attrs: { r: { type: 'uint', required: true }, c: { type: 'uint', required: true }, text: { type: 'text', required: true, desc: 'Text, @string (follows the language) or {expr}' }, merge: { type: 'bool', desc: 'Merge with the cell to the right' } } },
};

export const EVENTS = {
  tap: 'LV_EVENT_CLICKED', press: 'LV_EVENT_PRESSED', release: 'LV_EVENT_RELEASED', long: 'LV_EVENT_LONG_PRESSED',
  change: 'LV_EVENT_VALUE_CHANGED', load: 'LV_EVENT_SCREEN_LOADED', unload: 'LV_EVENT_SCREEN_UNLOADED',
};

export const SCREEN_ANIMS = {
  none: 'LV_SCREEN_LOAD_ANIM_NONE', 'move-left': 'LV_SCREEN_LOAD_ANIM_MOVE_LEFT', 'move-right': 'LV_SCREEN_LOAD_ANIM_MOVE_RIGHT',
  'move-top': 'LV_SCREEN_LOAD_ANIM_MOVE_TOP', 'move-bottom': 'LV_SCREEN_LOAD_ANIM_MOVE_BOTTOM',
  'over-left': 'LV_SCREEN_LOAD_ANIM_OVER_LEFT', 'over-right': 'LV_SCREEN_LOAD_ANIM_OVER_RIGHT',
  'over-top': 'LV_SCREEN_LOAD_ANIM_OVER_TOP', 'over-bottom': 'LV_SCREEN_LOAD_ANIM_OVER_BOTTOM',
  'out-left': 'LV_SCREEN_LOAD_ANIM_OUT_LEFT', 'out-right': 'LV_SCREEN_LOAD_ANIM_OUT_RIGHT',
  'out-top': 'LV_SCREEN_LOAD_ANIM_OUT_TOP', 'out-bottom': 'LV_SCREEN_LOAD_ANIM_OUT_BOTTOM',
  'fade-in': 'LV_SCREEN_LOAD_ANIM_FADE_IN', 'fade-out': 'LV_SCREEN_LOAD_ANIM_FADE_OUT',
};

export const EASES = { linear: 'lv_anim_path_linear', 'ease-in': 'lv_anim_path_ease_in', 'ease-out': 'lv_anim_path_ease_out',
  'ease-in-out': 'lv_anim_path_ease_in_out', overshoot: 'lv_anim_path_overshoot', bounce: 'lv_anim_path_bounce', step: 'lv_anim_path_step' };

export const MOTION_PROPS = ['x', 'y', 'w', 'h', 'value'];

export const VAR_TYPES = ['int', 'float', 'string', 'bool', 'color'];

/** Top-level structure. */
export const PROJECT = {
  'oe-project': { attrs: { target: { ...e('native', 'lvgl'), desc: 'Generated code: native oe_ui calls, or LVGL 9 calls through oe_lvgl_compat' }, name: { type: 'ident', required: true }, version: { type: 'uint' }, 'studio-version': { type: 'string', desc: 'oe-studio version that saved this file (semver, for compatibility checks)' }, author: { type: 'string', desc: 'Developer identity who created this project' }, 'updated-by': { type: 'string', desc: 'Developer identity who last saved this file' }, 'updated-at': { type: 'string', desc: 'ISO-8601 timestamp of the last save' }, start: { type: 'ident', desc: 'First page (default: the first <page>)' }, xmlns: { type: 'string' } } },
  panel: { attrs: { board: { type: 'string', desc: 'Board id (oe-studio boards); w / h / shape must match it' }, w: { type: 'uint', default: 466 }, h: { type: 'uint', default: 466 }, shape: { ...e('round', 'rect'), default: 'round' } } },
  theme: { attrs: {} },
  value: { attrs: { name: { type: 'ident', required: true }, type: { ...e('color', 'int', 'string'), required: true }, v: { type: 'string', required: true } } },
  look: { attrs: { name: { type: 'ident', required: true } } },
  fade: { attrs: { name: { type: 'ident', required: true }, dir: { ...e('ver', 'hor'), default: 'ver', desc: 'Gradient direction' }, from: { type: 'color', required: true, desc: 'Start colour' }, to: { type: 'color', required: true, desc: 'End colour' } }, desc: 'Named two-stop gradient background in <theme>' },
  'state-var': { attrs: { name: { type: 'ident', required: true }, type: { ...e(...VAR_TYPES), required: true }, v: { type: 'string' }, min: { type: 'int' }, max: { type: 'int' } } },
  asset: { attrs: { name: { type: 'ident', required: true }, kind: { ...e('image'), default: 'image' }, file: { type: 'string', required: true } } },
  strings: { attrs: { langs: { type: 'string', required: true } } },
  s: { attrs: { id: { type: 'string', required: true } } },
  motion: { attrs: { name: { type: 'ident', required: true }, repeat: { type: 'string', desc: 'Count or forever' }, reverse: { type: 'bool' } } },
  step: { attrs: { target: { type: 'ref:*', required: true }, prop: { ...e(...MOTION_PROPS), required: true }, from: { type: 'int', required: true }, to: { type: 'int', required: true }, ms: { type: 'uint', required: true }, delay: { type: 'uint' }, ease: { type: 'ease' } } },
  page: { attrs: { name: { type: 'ident', required: true }, keep: { type: 'bool', desc: 'Created at start and kept (otherwise created on each visit)' }, fade: { type: 'fade', desc: 'Named <fade> gradient background from <theme>' }, ...FLEX } },
  'part-def': { attrs: { name: { type: 'ident', required: true } } },
  flavor: { attrs: { name: { type: 'ident', required: true } }, desc: 'Named look properties a <use flavor> applies to the part root' },
  hole: { attrs: {}, desc: 'Where the children of a <use> go (inside a container of the build)' },
  msgbox: { attrs: { name: { type: 'ident', required: true }, title: { type: 'text' }, text: { type: 'text' } }, desc: 'Modal message box, shown with show:name and closed with close:name' },
  'msgbox-button': { attrs: { id: { type: 'ident' }, text: { type: 'text', required: true } } },
  include: { attrs: { file: { type: 'string', required: true } }, desc: 'Merge the theme, strings, motions, parts and message boxes of another file (<oe-include>)' },
  input: { attrs: { name: { type: 'ident', required: true }, type: { ...e('int', 'string', 'color', 'bool'), required: true }, default: { type: 'string' } } },
  build: { attrs: { base: { type: 'string', required: true } } },
  use: { attrs: { part: { type: 'ident', required: true }, flavor: { type: 'ident', desc: 'A <flavor> of the part' } } },
};

/** Look-property attribute name → { prop, part, state } or null. Syntax: [part.]prop[.state] */
export function parseLookAttr(name) {
  const bits = name.split('.');
  let part = 'main', state = null, prop = null;
  for (const b of bits) {
    if (Object.hasOwn(PARTS, b) && prop === null && part === 'main' && bits.length > 1) { part = b; continue; }
    if (Object.hasOwn(STATES, b) && prop !== null && state === null) { state = b; continue; }
    if (Object.hasOwn(LOOK_PROPS, b) && prop === null) { prop = b; continue; }
    return null;
  }
  return prop ? { prop, part, state } : null;
}

/** Schema summary for clients (the studio inspector and MCP tool descriptions). */
export function describe() {
  return { version: VERSION, studioVersion: STUDIO_VERSION, widgets: WIDGETS, sub: SUB, common: COMMON, look: LOOK_PROPS, parts: Object.keys(PARTS),
    states: Object.keys(STATES), events: Object.keys(EVENTS), anims: Object.keys(SCREEN_ANIMS), eases: Object.keys(EASES),
    project: PROJECT, motionProps: MOTION_PROPS, fonts: Object.keys(FONTS).map(Number) };
}
