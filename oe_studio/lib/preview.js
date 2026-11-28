// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Host preview: build the real oe_ui / oe_gfx / oe_lvgl_compat sources plus a project's generated
// C into a small program, run it, and turn its RGB565 frame into a round-masked PNG.
//
// The runtime sources compile once into a cache keyed by a hash of every source and header and
// the flags; each preview compiles only the generated C (≈ 0.3 s) and links. Compilers: $CC /
// $CXX, else clang / clang++. Nothing is run through a shell; arguments are passed as arrays.

import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { generate } from './gen.js';
import { encodePng } from './png.js';

const here = path.dirname(fileURLToPath(import.meta.url));
export const ROOT = path.resolve(here, '../..');
const P = (...x) => path.join(ROOT, ...x);

const INCLUDES = ['tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include', 'components/oe_gfx/include',
  'components/oe_ui/include', 'components/oe_lvgl_compat/include', 'tools/oe_preview'].map((d) => `-I${P(d)}`);
// The showcase's pool size (sdkconfig.defaults CONFIG_OE_UI_MAX_OBJECTS); the preview reports use against it
export const POOL_MAX = 256;
const DEFINES = [`-DOE_UI_MAX_OBJECTS=${POOL_MAX}`, '-DOE_LVGL_EXT_SUBJECTS=1', '-DOE_LVGL_EXT_ANIM=1', '-DOE_LVGL_EXT_TRANSLATION=1', '-DOE_LVGL_EXT_STYLES=1', '-DOE_UI_GRADIENTS=1'];
/** Defines for a panel size (the runtime is built once per size). */
const sizeDefines = (w = 466, h = 466) => [`-DOE_DISP_W=${w}`, `-DOE_DISP_H=${h}`];
const CXX_SOURCES = [
  'components/oe_gfx/src/oe_gfx.cpp',
  ...['core', 'props', 'widgets', 'image', 'scale_pool', 'render', 'scale', 'picker', 'tile', 'grid', 'grad', 'screen', 'list', 'msgbox', 'menu', 'tabview', 'p3'].map((n) => `components/oe_ui/src/oe_ui_${n}.cpp`),
  ...['compat', 'display', 'list', 'msgbox', 'menu', 'tabview', 'p3', 'ext_styles', 'ext_grad', 'ext_subjects', 'ext_anim', 'ext_translation'].map((n) => `components/oe_lvgl_compat/src/oe_lvgl_${n}.cpp`),
  'tools/oe_preview/preview_main.cpp',
];
const C_SOURCES = ['components/oe_gfx/src/oe_fonts.c'];
const OPT = ['-O1', '-w']; // Third-party-style build of our own runtime: warnings are the host suite's job

const cc = () => process.env.CC || 'clang';
const cxx = () => process.env.CXX || 'clang++';

function run(cmd, args, opts = {}) {
  return new Promise((resolve) => {
    const p = spawn(cmd, args, { stdio: ['ignore', 'pipe', 'pipe'], ...opts });
    let out = '', err = '';
    p.stdout.on('data', (d) => { out += d; });
    p.stderr.on('data', (d) => { err += d; });
    p.on('error', (e) => resolve({ code: -1, out, err: `${err}${e.message}` }));
    p.on('close', (code) => resolve({ code, out, err }));
  });
}

function hashRuntime(size) {
  const h = crypto.createHash('sha256');
  h.update(JSON.stringify([cc(), cxx(), OPT, DEFINES, CXX_SOURCES, size, process.platform, process.arch]));
  const dirs = ['tests/host_stubs', 'components/oe_hal/include', 'components/oe_co5300/include', 'components/oe_cst9217/include', 'components/oe_gfx/include', 'components/oe_gfx/src',
    'components/oe_ui/include', 'components/oe_ui/src', 'components/oe_lvgl_compat/include', 'components/oe_lvgl_compat/src', 'tools/oe_preview'];
  for (const d of dirs) {
    const walk = (dir) => {
      for (const e of fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name))) {
        const f = path.join(dir, e.name);
        if (e.isDirectory()) walk(f);
        else if (/\.(c|cpp|h|hpp)$/.test(e.name)) { h.update(path.relative(ROOT, f)); h.update(fs.readFileSync(f)); }
      }
    };
    walk(P(d));
  }
  return h.digest('hex').slice(0, 16);
}

let privateCacheDir = null;

export function cacheDir() {
  const base = process.env.OE_STUDIO_CACHE || path.join(os.tmpdir(), `oe-studio-${os.userInfo().uid ?? 'u'}`);
  try {
    fs.mkdirSync(base, { recursive: true, mode: 0o700 });
    const st = fs.lstatSync(base);
    const uidOk = typeof process.getuid !== 'function' || st.uid === process.getuid();
    if (st.isDirectory() && !st.isSymbolicLink() && uidOk && (st.mode & 0o077) === 0) {
      return base;
    }
  } catch { /* fall back to process-private cache dir */ }
  if (!privateCacheDir) {
    privateCacheDir = fs.mkdtempSync(path.join(os.tmpdir(), 'oe-studio-'));
  }
  return privateCacheDir;
}

const runtimePromises = new Map();
/** Compile the runtime once per source hash and panel size; returns the list of object files. */
export function buildRuntime(w = 466, h = 466) {
  const key = `${w}x${h}`;
  if (runtimePromises.has(key)) return runtimePromises.get(key);
  const SZ = sizeDefines(w, h);
  const runtimePromise = (async () => {
    const base = cacheDir();
    const dir = path.join(base, `runtime-${hashRuntime(SZ)}`);
    const stamp = path.join(dir, 'objects.json');
    if (fs.existsSync(stamp)) return JSON.parse(fs.readFileSync(stamp, 'utf8'));
    const tmp = fs.mkdtempSync(path.join(base, 'rt-tmp-'));
    const jobs = [
      ...CXX_SOURCES.map((s) => [cxx(), ['-std=c++20', ...OPT, ...DEFINES, ...SZ, ...INCLUDES, '-c', P(s), '-o', path.join(tmp, `${path.basename(s)}.o`)]]),
      ...C_SOURCES.map((s) => [cc(), ['-std=c11', ...OPT, ...INCLUDES, '-c', P(s), '-o', path.join(tmp, `${path.basename(s)}.o`)]]),
    ];
    const width = Math.max(2, os.cpus().length);
    const results = [];
    for (let i = 0; i < jobs.length; i += width) results.push(...await Promise.all(jobs.slice(i, i + width).map(([c, a]) => run(c, a))));
    const bad = results.find((r) => r.code !== 0);
    if (bad) { fs.rmSync(tmp, { recursive: true, force: true }); throw new Error(`building the preview runtime failed:\n${bad.err}`); }
    const objs = jobs.map(([, a]) => path.join(dir, path.basename(a[a.length - 1])));
    fs.writeFileSync(path.join(tmp, 'objects.json'), JSON.stringify(objs));
    try { fs.renameSync(tmp, dir); } catch { fs.rmSync(tmp, { recursive: true, force: true }); } // Another process won the race
    return JSON.parse(fs.readFileSync(stamp, 'utf8'));
  })();
  runtimePromises.set(key, runtimePromise);
  runtimePromise.catch(() => { runtimePromises.delete(key); });
  return runtimePromise;
}

/** Big-endian RGB565 frame → RGBA8888; with round, pixels outside the inscribed circle are transparent. */
export function rgb565ToRgba(raw, w, h, round = true) {
  const rgba = Buffer.alloc(w * h * 4);
  const R = Math.min(w, h) / 2;
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = y * w + x;
      const v = (raw[i * 2] << 8) | raw[i * 2 + 1];
      const o = i * 4;
      rgba[o] = ((v >> 11) & 31) * 255 / 31;
      rgba[o + 1] = ((v >> 5) & 63) * 255 / 63;
      rgba[o + 2] = (v & 31) * 255 / 31;
      const dx = x + 0.5 - w / 2, dy = y + 0.5 - h / 2;
      rgba[o + 3] = round && dx * dx + dy * dy > R * R ? 0 : 255;
    }
  }
  return rgba;
}

const appBuilds = new Map(); // key -> Promise: concurrent requests for one app share a build

/** Build the preview program for an analysed model (opts.target overrides its target); cached by the generated C. */
export async function buildApp(model, { target } = {}) {
  const { w: PW, h: PH } = model.panel;
  const objs = await buildRuntime(PW, PH);
  const g = generate(model, { target });
  const native = g.eventParam !== 'lv_event_t *e';
  const stubs = `#include "${native ? 'oe_ui.h' : 'lvgl.h'}"\n${g.stubs.map((f) => `void ${f}(${g.eventParam}) { (void)e; }`).join('\n')}\n`;
  const h = crypto.createHash('sha256');
  for (const [k, v] of Object.entries(g.files)) { h.update(k); h.update(v); }
  h.update(stubs);
  h.update(objs.join('\n'));
  const key = h.digest('hex').slice(0, 16);
  const dir = path.join(cacheDir(), `app-${key}`);
  const exe = path.join(dir, process.platform === 'win32' ? 'preview.exe' : 'preview');
  if (fs.existsSync(exe)) return { exe, gen: g };
  if (!appBuilds.has(key)) {
    const job = (async () => {
      // Build in a private directory and rename it into place: safe against other processes too
      const tmp = fs.mkdtempSync(path.join(cacheDir(), `app-${key}.tmp-`));
      try {
        const name = model.name;
        for (const [k, v] of Object.entries(g.files)) fs.writeFileSync(path.join(tmp, k), v);
        fs.writeFileSync(path.join(tmp, 'stubs.c'), stubs);
        const steps = [
          [cc(), ['-std=c11', ...OPT, ...DEFINES, ...sizeDefines(PW, PH), '-DOE_STUDIO_PREVIEW', ...INCLUDES, `-I${tmp}`, '-c', path.join(tmp, `${name}_gen.c`), '-o', path.join(tmp, 'gen.o')]],
          [cc(), ['-std=c11', ...OPT, ...DEFINES, ...sizeDefines(PW, PH), ...INCLUDES, '-c', path.join(tmp, 'stubs.c'), '-o', path.join(tmp, 'stubs.o')]],
        ];
        for (const [c, a] of steps) {
          const r = await run(c, a);
          if (r.code !== 0) throw new Error(`compiling the generated C failed:\n${r.err}`);
        }
        const link = await run(cxx(), [...objs, path.join(tmp, 'gen.o'), path.join(tmp, 'stubs.o'), '-pthread', '-o', path.join(tmp, path.basename(exe))]);
        if (link.code !== 0) throw new Error(`linking the preview failed:\n${link.err}`);
        try { fs.renameSync(tmp, dir); } catch { /* Another process finished first: use its build */ }
      } finally {
        fs.rmSync(tmp, { recursive: true, force: true });
      }
      if (!fs.existsSync(exe)) throw new Error('the preview build did not produce a program');
    })();
    appBuilds.set(key, job);
    job.finally(() => appBuilds.delete(key)).catch(() => {});
  }
  await appBuilds.get(key);
  return { exe, gen: g };
}

/**
 * Render one page. opts: { page (name or index), lang, ms, set: { var: value }, mask: true, target }.
 * Returns { png, rgb565 (Buffer, big-endian), w, h, page, pool: { used, max, full }, rects: [{ line, col, type, x, y, w, h, hidden }] }.
 * pool.full means some objects could not be created (the screen is incomplete).
 */
export async function preview(model, opts = {}) {
  const { exe } = await buildApp(model, { target: opts.target });
  const names = model.pages.map((p) => p.name);
  let page = opts.page ?? model.start;
  if (typeof page === 'string') {
    const i = names.indexOf(page);
    if (i < 0) throw new Error(`no page '${page}' (${names.join(', ')})`);
    page = i;
  }
  const tmp = fs.mkdtempSync(path.join(cacheDir(), 'run-'));
  try {
    const args = ['--page', String(page), '--out', path.join(tmp, 'frame.rgb'), '--rects', path.join(tmp, 'rects.json')];
    if (opts.lang) args.push('--lang', String(opts.lang));
    if (opts.ms !== undefined) args.push('--ms', String(Math.max(0, Math.min(60000, Number(opts.ms) | 0))));
    for (const [k, v] of Object.entries(opts.set || {})) {
      if (!Object.hasOwn(model.vars, k)) throw new Error(`no state var '${k}'`);
      args.push('--set', `${k}=${v}`);
    }
    const r = await run(exe, args, { timeout: 30000 });
    if (r.code !== 0) throw new Error(`preview failed (${r.code}): ${r.err.trim()}`);
    const raw = fs.readFileSync(path.join(tmp, 'frame.rgb'));
    const info = JSON.parse(fs.readFileSync(path.join(tmp, 'rects.json'), 'utf8'));
    const { w, h } = info;
    const rgba = rgb565ToRgba(raw, w, h, (opts.mask ?? true) && model.panel.shape === 'round');
    const pool = { used: info.pool_used, max: info.pool_max, full: info.pool_used >= info.pool_max };
    return { png: encodePng(w, h, rgba), rgb565: raw, w, h, page: info.page, pool, rects: info.objects };
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
}
