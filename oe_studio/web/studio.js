// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe studio web client. It only talks to the HTTP API (docs/OE_STUDIO.md): every change is a
// structured edit on the server's working copy, and server-sent events keep this page in step
// with other clients (another tab, or an agent over MCP).

const $ = (s) => document.querySelector(s);
const el = (tag, props = {}, ...kids) => {
  const n = document.createElement(tag);
  for (const [k, v] of Object.entries(props)) {
    if (k === 'class') n.className = v;
    else if (k.startsWith('on')) n.addEventListener(k.slice(2), v);
    else if (v !== undefined && v !== null && v !== false) n.setAttribute(k, v === true ? '' : v);
  }
  for (const k of kids.flat()) if (k !== null && k !== undefined) n.append(k);
  return n;
};
const svg = (tag, attrs = {}) => {
  const n = document.createElementNS('http://www.w3.org/2000/svg', tag);
  for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v);
  return n;
};

// ---------- token & API ----------
const params = new URLSearchParams(location.search);
let token = params.get('token') || sessionStorage.getItem('oe-token') || '';
if (params.get('token')) { sessionStorage.setItem('oe-token', token); history.replaceState(null, '', location.pathname); }

async function api(method, route, body, { signal } = {}) {
  const res = await fetch(route, {
    method,
    headers: { Authorization: `Bearer ${token}`, ...(body ? { 'Content-Type': 'application/json' } : {}) },
    body: body ? JSON.stringify(body) : undefined,
    signal,
  });
  const data = (res.headers.get('content-type') || '').includes('json') ? await res.json() : null;
  if (!res.ok) { const e = new Error(data?.error || `${res.status}`); e.status = res.status; e.data = data; throw e; }
  return data;
}

const IDENT_RE = /^[A-Za-z_][A-Za-z0-9_]{0,40}$/;

// ---------- storage & state ----------
const store = {
  get: (k, d) => { try { return localStorage.getItem(k) ?? d; } catch { return d; } },
  set: (k, v) => { try { localStorage.setItem(k, v); } catch { /* private mode */ } },
  del: (k) => { try { localStorage.removeItem(k); } catch { /* private mode */ } },
};

const S = {
  boards: [],
  grid: store.get('oe-grid', '0') === '1',
  gridSize: Number(store.get('oe-grid-size', '8')),
  safeArea: store.get('oe-safe-area', '0') === '1',
  zoom: store.get('oe-zoom', '1'),
  zoomNum: 1,
  simVars: {},
  schema: null,
  path: null,
  doc: null,
  page: null,
  lang: '',
  sel: null,
  selMulti: new Set(),
  playMode: false,
  playHistory: [],
  openColorToken: null,
  rtlSplit: false,
  splitLang: '',
  motionName: null,
  motionMs: null,
  motionPlaying: false,
  motionTimer: null,
  codeFile: null,
  exportCache: null,
  activeRailTab: 'layers',
  activeDrawerTab: 'flow',
  dirtyPanes: new Set(),
  rects: [],
  nodes: new Map(),
  byLC: new Map(),
  thumbs: new Map(),
  previewSeq: 0,
  previewAbort: null,
  sourceDirty: false,
  sourceBaseRev: null,
  settings: null,
};

function cancelPendingSourceEdit() {
  clearTimeout(renderBar.src);
  renderBar.src = null;
  S.sourceDirty = false;
  S.sourceBaseRev = null;
}

function toast(msg, fault = false) {
  const t = $('#toast');
  t.textContent = msg;
  t.className = `toast show${fault ? ' fault' : ''}`;
  clearTimeout(toast.t);
  toast.t = setTimeout(() => { t.className = 'toast'; }, fault ? 6000 : 2600);
}
const fail = (e) => toast(e.message || String(e), true);

// ---------- dark-mode toggle (modern-web-guidance: 2-state opposite-of-rendered) ----------
const THEME_KEY = 'oe-theme';
const sysDarkMql = window.matchMedia('(prefers-color-scheme: dark)');
function renderedTheme() {
  const saved = store.get(THEME_KEY, '');
  if (saved === 'dark' || saved === 'light') return saved;
  return sysDarkMql.matches ? 'dark' : 'light';
}
function applyTheme() {
  const meta = document.querySelector('meta[name="color-scheme"]');
  const saved = store.get(THEME_KEY, '');
  if (meta) meta.setAttribute('content', saved === 'dark' || saved === 'light' ? saved : 'light dark');
  const cur = renderedTheme();
  const btn = $('#theme-toggle');
  if (btn) {
    btn.textContent = cur === 'dark' ? '☀ Light' : '☾ Dark';
    btn.title = cur === 'dark' ? 'Switch to Light Lab theme' : 'Switch to Dark Studio theme';
    btn.setAttribute('aria-label', btn.title);
  }
}
$('#theme-toggle')?.addEventListener('click', () => {
  const cur = renderedTheme();
  const next = cur === 'dark' ? 'light' : 'dark';
  const sys = sysDarkMql.matches ? 'dark' : 'light';
  if (next === sys) store.del(THEME_KEY);
  else store.set(THEME_KEY, next);
  applyTheme();
});
window.addEventListener('storage', (ev) => { if (ev.key === THEME_KEY || ev.key === null) applyTheme(); });
sysDarkMql.addEventListener('change', applyTheme);
applyTheme();

// ---------- modal dialog (with Safari closedby="any" fallback) ----------
if (!('closedBy' in HTMLDialogElement.prototype)) {
  for (const id of ['#ask', '#settings-dlg']) {
    const dlg = $(id);
    dlg?.addEventListener('click', (ev) => {
      if (ev.target === dlg) dlg.close('cancel');
    });
  }
}

/** Ask for one line of text in a modal dialog; resolves to the text, or null when cancelled. */
function ask(title, { value = '', placeholder = '', ok = 'OK' } = {}) {
  const d = $('#ask');
  if (d.open) return Promise.resolve(null);
  $('#ask-title').textContent = title;
  const input = $('#ask-input');
  input.hidden = false;
  input.value = value;
  input.placeholder = placeholder;
  const extra = $('#ask-extra');
  if (extra) { extra.hidden = true; extra.replaceChildren(); }
  const okBtn = $('#ask-ok');
  okBtn.textContent = ok;
  okBtn.disabled = false;
  d.returnValue = '';
  d.showModal();
  input.select();
  return new Promise((resolve) => d.addEventListener('close', () => resolve(d.returnValue === 'ok' ? input.value : null), { once: true }));
}

/** Ask for custom panel dimensions (width px, height px) and form factor (round / rectangle). */
function askPanelSize(cur) {
  const d = $('#ask');
  if (d.open) return Promise.resolve(null);
  $('#ask-title').textContent = 'Custom Canvas';
  const input = $('#ask-input');
  input.hidden = true;
  const extra = $('#ask-extra');
  extra.hidden = false;
  const okBtn = $('#ask-ok');
  okBtn.textContent = 'Use this canvas';
  okBtn.disabled = false;

  let shape = cur.shape === 'rect' ? 'rect' : 'round';
  const initW = Math.min(800, Math.max(64, Math.round((Number(cur.w) || 466) / 2) * 2));
  const initH = Math.min(800, Math.max(64, Math.round((Number(cur.h) || 466) / 2) * 2));
  const wIn = el('input', { type: 'number', id: 'panel-w', min: 64, max: 800, step: 2, value: String(initW), 'aria-label': 'Width in pixels' });
  const hIn = el('input', { type: 'number', id: 'panel-h', min: 64, max: 800, step: 2, value: String(initH), 'aria-label': 'Height in pixels' });
  const btnRound = el('button', { type: 'button', class: 'seg-btn', 'aria-pressed': String(shape === 'round') }, 'Round');
  const btnRect = el('button', { type: 'button', class: 'seg-btn', 'aria-pressed': String(shape === 'rect') }, 'Rectangle');

  const syncShape = (next) => {
    shape = next;
    btnRound.setAttribute('aria-pressed', String(shape === 'round'));
    btnRect.setAttribute('aria-pressed', String(shape === 'rect'));
    if (shape === 'round') {
      hIn.value = wIn.value;
      hIn.disabled = true;
    } else {
      hIn.disabled = false;
    }
  };
  btnRound.addEventListener('click', () => syncShape('round'));
  btnRect.addEventListener('click', () => syncShape('rect'));
  wIn.addEventListener('input', () => { if (shape === 'round') hIn.value = wIn.value; });
  syncShape(shape);

  const dimsRow = el('div', { class: 'panel-dims' },
    el('label', { class: 'panel-field' }, el('span', { class: 'panel-lbl' }, 'Width (px)'), wIn),
    el('label', { class: 'panel-field' }, el('span', { class: 'panel-lbl' }, 'Height (px)'), hIn),
  );
  const shapeRow = el('div', { class: 'panel-field' },
    el('span', { class: 'panel-lbl' }, 'Form factor'),
    el('div', { class: 'panel-seg', role: 'group', 'aria-label': 'Form factor' }, btnRound, btnRect),
  );
  extra.replaceChildren(dimsRow, shapeRow);

  d.returnValue = '';
  d.showModal();
  wIn.select();
  return new Promise((resolve) => d.addEventListener('close', () => {
    if (d.returnValue !== 'ok') { resolve(null); return; }
    const rawW = Number(wIn.value);
    const rawH = shape === 'round' ? rawW : Number(hIn.value);
    const w = Math.round(rawW / 2) * 2;
    const h = shape === 'round' ? w : Math.round(rawH / 2) * 2;
    resolve({ w, h, shape });
  }, { once: true }));
}

/** Offer to reflow widget layout when the panel resolution or form factor changes. Resolves to 'reflow' | 'keep' | null. */
function askReflowChoice(prev, next) {
  const d = $('#ask');
  if (d.open) return Promise.resolve('keep');
  $('#ask-title').textContent = 'Reflow UI for New Form Factor?';
  const input = $('#ask-input');
  input.hidden = true;
  const extra = $('#ask-extra');
  extra.hidden = false;
  const okBtn = $('#ask-ok');
  okBtn.textContent = 'Reflow UI';
  okBtn.disabled = false;

  const actions = d.querySelector('.ask-actions');
  const keepBtn = el('button', { type: 'submit', value: 'keep', class: 'ghost', formnovalidate: true }, 'Canvas only');
  if (actions && okBtn) actions.insertBefore(keepBtn, okBtn.nextSibling);

  const shapeDesc = next.shape === 'round' ? 'round safe area' : 'rectangular canvas';
  extra.replaceChildren(
    el('div', { class: 'reflow-meta' }, `${prev.w}×${prev.h} ${prev.shape}  →  ${next.w}×${next.h} ${next.shape}`),
    el('p', { class: 'reflow-msg' }, `Scale and reposition widgets across all pages to fit the new ${shapeDesc}? You can undo this in one step (⌘Z).`),
  );

  d.returnValue = '';
  d.showModal();
  return new Promise((resolve) => d.addEventListener('close', () => {
    keepBtn.remove();
    input.hidden = false;
    extra.hidden = true;
    extra.replaceChildren();
    if (d.returnValue === 'ok') resolve('reflow');
    else if (d.returnValue === 'keep') resolve('keep');
    else resolve(null);
  }, { once: true }));
}

/** Build structured edit ops to scale, clamp, and fit widget geometry & text from prev panel to next panel. */
function buildReflowOps(prev, next) {
  const pw0 = Math.max(64, Number(prev.w) || 466);
  const ph0 = Math.max(64, Number(prev.h) || 466);
  const pw1 = Math.max(64, Number(next.w) || 466);
  const ph1 = Math.max(64, Number(next.h) || 466);
  const sx = pw1 / pw0;
  const sy = ph1 / ph0;
  const sMin = Math.min(sx, sy);
  const isNum = (v) => v !== undefined && v !== null && /^-?\d+(?:\.\d+)?$/.test(String(v).trim());
  const roundPx = (v, minV = 4) => Math.max(minV, Math.round(v));
  const UNIFORM_KINDS = new Set(['arc', 'spinner', 'led', 'switch', 'checkbox', 'scale']);
  const ADAPTIVE_BOX_KINDS = new Set(['box', 'scroll', 'build', 'tabview', 'tileview', 'list', 'table', 'buttonmatrix']);
  const INTERACTIVE_MIN_H = new Set(['button', 'slider', 'switch', 'checkbox', 'dropdown', 'textarea', 'spinbox']);
  const TEXT_KINDS = new Set(['label', 'button', 'checkbox', 'dropdown', 'textarea', 'roller', 'spinbox']);
  const DIGIT_ONLY_RE = /^[+,\-./0-9:\s]*$/;

  const allFonts = (S.schema?.fonts?.length ? S.schema.fonts : [12, 14, 16, 18, 20, 24, 26, 28, 44, 48])
    .slice().sort((a, b) => a - b);
  const textFonts = allFonts.filter((f) => f !== 44 && f !== 48);

  // Build look -> font map for inherited font sizes
  const lookFont = new Map();
  for (const lk of S.doc?.looks || []) {
    const fp = (lk.props || []).find((p) => p.prop === 'font' && p.part === 'main' && !p.state);
    if (fp && isNum(fp.value)) lookFont.set(lk.name, Number(fp.value));
  }

  // Build string-id -> longest translation across all languages
  const longestString = new Map();
  for (const row of S.doc?.strings?.rows || []) {
    let best = row.id || '';
    for (const val of Object.values(row.vals || {})) {
      if (typeof val === 'string' && val.length > best.length) best = val;
    }
    longestString.set(row.id, best);
  }

  // Build partName -> { inputName -> longest passed string value }
  const partInputMax = new Map();
  for (const n of S.nodes.values()) {
    if (n.name === 'part-def' && n.attrs?.name) {
      const m = new Map();
      for (const c of n.children || []) {
        if (c.name === 'input' && c.attrs?.name && c.attrs?.default !== undefined) {
          m.set(c.attrs.name, String(c.attrs.default));
        }
      }
      partInputMax.set(n.attrs.name, m);
    }
  }
  for (const n of S.nodes.values()) {
    if (n.name === 'use' && n.attrs?.part && partInputMax.has(n.attrs.part)) {
      const m = partInputMax.get(n.attrs.part);
      for (const [k, v] of Object.entries(n.attrs)) {
        if (k === 'part' || k === 'id' || k === 'flavor') continue;
        const cur = m.get(k) || '';
        if (String(v).length > cur.length) m.set(k, String(v));
      }
    }
  }

  const resolveSampleText = (raw, partName) => {
    if (raw === undefined || raw === null || raw === '') return '';
    const s = String(raw);
    if (s.startsWith('@@')) return s.slice(1);
    if (s.startsWith('@')) return longestString.get(s.slice(1)) || s.slice(1);
    if (s.startsWith('$') && partName && partInputMax.has(partName)) {
      return partInputMax.get(partName).get(s.slice(1)) || s;
    }
    if (s.startsWith('{') && s.endsWith('}')) {
      const lits = [...s.matchAll(/'([^']*)'|"([^"]*)"/g)]
        .map((m) => (m[1] ?? m[2] ?? '').replace(/%[0-9.#+-]*[diufFeEgGxXs]/g, '100'));
      if (lits.length) return lits.sort((a, b) => b.length - a.length)[0];
      return '0000';
    }
    return s;
  };

  const estimateTextWidth = (str, fontSize) => {
    if (!str) return 0;
    let units = 0;
    for (const ch of str) {
      if (ch === ' ' || ch === 'i' || ch === 'l' || ch === 'I' || ch === '!' || ch === '.' || ch === ',' || ch === ':' || ch === ';') units += 0.36;
      else if (ch === 't' || ch === 'f' || ch === 'r' || ch === 'j' || ch === '1' || ch === '-' || ch === '/') units += 0.44;
      else if (ch === 'W' || ch === 'M' || ch === 'w' || ch === 'm' || ch === '@' || ch === '%') units += 0.86;
      else if (ch >= 'A' && ch <= 'Z') units += 0.68;
      else units += 0.58;
    }
    return Math.ceil(units * fontSize);
  };

  const baseFontOf = (a) => {
    if (isNum(a.font)) return Number(a.font);
    if (a.look) {
      for (const ln of String(a.look).trim().split(/\s+/)) {
        if (lookFont.has(ln)) return lookFont.get(ln);
      }
    }
    return 14;
  };

  const ops = [];
  const pushSet = (nodePath, attr, val, cur) => {
    const s = String(val);
    if (String(cur) !== s) ops.push({ op: 'set', node: nodePath, attr, value: s });
  };

  const reflowNode = (n, parentInFlow, isTopLevel, containerW, containerH, partName) => {
    const a = n.attrs || {};
    const hasW = isNum(a.w);
    const hasH = isNum(a.h);
    const hasX = isNum(a.x);
    const hasY = isNum(a.y);
    const oldW = hasW ? Number(a.w) : null;
    const oldH = hasH ? Number(a.h) : null;
    const oldX = hasX ? Number(a.x) : null;
    const oldY = hasY ? Number(a.y) : null;
    const isSquareUniform = !ADAPTIVE_BOX_KINDS.has(n.name) && hasW && hasH && oldW === oldH;
    const uniform = UNIFORM_KINDS.has(n.name) || isSquareUniform;

    let newW = hasW ? roundPx(oldW * (uniform ? sMin : sx), 8) : null;
    let newH = hasH ? roundPx(oldH * (uniform ? sMin : sy), INTERACTIVE_MIN_H.has(n.name) ? 18 : 8) : null;
    const wUnclamped = newW;
    let newX = (!parentInFlow && hasX) ? Math.round(oldX * sx) : null;
    let newY = (!parentInFlow && hasY) ? Math.round(oldY * sy) : null;
    const newPad = (isNum(a.pad) && Number(a.pad) > 0) ? roundPx(Number(a.pad) * sMin, 2) : (isNum(a.pad) ? Number(a.pad) : 0);
    const newGap = (isNum(a.gap) && Number(a.gap) > 0) ? roundPx(Number(a.gap) * sMin, 2) : 0;

    const clampUniform = () => {
      if (!uniform || newW === null || newH === null) return;
      if (isSquareUniform) {
        const sq = Math.min(newW, newH);
        newW = sq;
        newH = sq;
      } else if (wUnclamped && newW < wUnclamped) {
        newH = roundPx(newH * (newW / wUnclamped), INTERACTIVE_MIN_H.has(n.name) ? 18 : 8);
      }
    };

    const alignedOffset = Boolean(a.align && a.align !== 'top-left');
    let availW = containerW;
    let availH = containerH;

    if (isTopLevel) {
      const estH = newH ?? Math.max(16, Math.round(baseFontOf(a) * sMin * 1.3));
      if (next.shape === 'round') {
        const cy = ph1 / 2;
        const cx = pw1 / 2;
        const R = Math.min(pw1, ph1) / 2;
        const rSafe = R * 0.94;
        if (!alignedOffset && newY !== null) {
          const minY = Math.round(ph1 * 0.07);
          const maxY = Math.max(minY, Math.round(ph1 * 0.93 - estH));
          newY = Math.max(minY, Math.min(maxY, newY));
        }
        const al = a.align || 'top-left';
        const offY = newY ?? 0;
        let yMid;
        if (a.y === 'center' || al === 'center' || al === 'left-mid' || al === 'right-mid') {
          yMid = cy + (a.y === 'center' ? 0 : offY);
        } else if (al.startsWith('bottom')) {
          yMid = ph1 + (offY <= 0 ? offY : -offY) - estH / 2;
        } else {
          yMid = Math.max(0, offY) + estH / 2;
        }
        const dy = Math.abs(yMid - cy);
        const chord = dy < rSafe ? 2 * Math.sqrt(Math.max(0, rSafe * rSafe - dy * dy)) : rSafe * 0.5;
        const maxChordW = Math.max(32, Math.floor(chord - 8));
        availW = maxChordW;
        if (newW !== null && newW > maxChordW) {
          newW = maxChordW;
          clampUniform();
        }
        if (!alignedOffset && newX !== null) {
          const estW = newW ?? 60;
          const minX = Math.round(cx - maxChordW / 2);
          const maxX = Math.max(minX, Math.round(cx + maxChordW / 2 - estW));
          newX = Math.max(minX, Math.min(maxX, newX));
        }
      } else {
        const pad = 8;
        const maxW = Math.max(32, pw1 - pad * 2);
        const maxH = Math.max(24, ph1 - pad * 2);
        availW = maxW;
        availH = maxH;
        if (newW !== null && newW > maxW) newW = maxW;
        if (newH !== null && newH > maxH) newH = maxH;
        clampUniform();
        if (!alignedOffset && newX !== null) {
          const estW = newW ?? 60;
          newX = Math.max(pad, Math.min(Math.max(pad, pw1 - pad - estW), newX));
        }
        if (!alignedOffset && newY !== null) {
          newY = Math.max(pad, Math.min(Math.max(pad, ph1 - pad - estH), newY));
        }
      }
    } else if (availW !== null && newW !== null && newW > availW) {
      newW = Math.max(8, Math.floor(availW));
      clampUniform();
    }

    // Fit text font (and wrap width for labels) to the widget's container
    if (TEXT_KINDS.has(n.name) && (a.text !== undefined || a.options !== undefined || isNum(a.font))) {
      const sample = a.text !== undefined
        ? resolveSampleText(a.text, partName)
        : (a.options !== undefined ? String(a.options).split('|').sort((x, y) => y.length - x.length)[0] : '');
      const curFont = baseFontOf(a);
      const digitOnly = (curFont === 44 || curFont === 48) && DIGIT_ONLY_RE.test(sample);
      const candidates = digitOnly ? allFonts : textFonts;
      const horizPad = n.name === 'button' ? Math.max(10, newPad * 2)
        : n.name === 'checkbox' ? 28
        : n.name === 'dropdown' ? 26
        : newPad * 2;
      const boxW = newW ?? availW;
      const maxTextW = boxW !== null ? Math.max(20, boxW - horizPad) : null;
      const boxH = newH ?? availH;
      const maxTextH = (n.name === 'label' && newH === null) ? null : (boxH !== null ? Math.max(14, boxH - 4) : null);

      const targetFont = curFont * sMin;
      let chosen = candidates[0];
      for (const f of candidates) {
        if (f > targetFont + 0.5 && sMin < 1) continue;
        if (f > curFont * Math.max(1, sMin) + 0.5) continue;
        const wOk = maxTextW === null || !sample || estimateTextWidth(sample, f) <= maxTextW;
        const hOk = maxTextH === null || (f * 1.2) <= maxTextH;
        if (wOk && hOk) chosen = f;
      }

      if (chosen !== curFont || (isNum(a.font) && Number(a.font) !== chosen)) {
        pushSet(n.path, 'font', chosen, a.font);
      }

      // If a label's text still exceeds its container even at the smallest font, constrain w so it wraps cleanly
      if (n.name === 'label' && sample && maxTextW !== null && estimateTextWidth(sample, chosen) > maxTextW) {
        const wrapW = Math.max(24, Math.floor(maxTextW));
        if (newW === null || newW > wrapW) newW = wrapW;
        if (a.x === 'center' && !a['text-align']) pushSet(n.path, 'text-align', 'center', a['text-align']);
      }
    }

    if (newW !== null) pushSet(n.path, 'w', newW, a.w);
    if (newH !== null) pushSet(n.path, 'h', newH, a.h);
    if (newX !== null) pushSet(n.path, 'x', newX, a.x);
    if (newY !== null) pushSet(n.path, 'y', newY, a.y);
    if (isNum(a.gap) && Number(a.gap) > 0) pushSet(n.path, 'gap', newGap, a.gap);
    if (isNum(a.pad) && Number(a.pad) > 0) pushSet(n.path, 'pad', newPad, a.pad);
    if (isNum(a.radius) && Number(a.radius) > 0 && Number(a.radius) < 500) {
      pushSet(n.path, 'radius', roundPx(Number(a.radius) * sMin, 2), a.radius);
    }
    for (const [k, v] of Object.entries(a)) {
      if ((k === 'arc-width' || k.endsWith('.arc-width') || k.startsWith('arc-width.')) && isNum(v) && Number(v) > 0) {
        pushSet(n.path, k, roundPx(Number(v) * sMin, 2), v);
      }
    }
    if (n.name === 'line' && typeof a.points === 'string' && a.points.trim()) {
      const scaledPts = a.points.trim().split(/\s+/).map((pt) => {
        const [px, py] = pt.split(',');
        if (!isNum(px) || !isNum(py)) return pt;
        return `${Math.round(Number(px) * sx)},${Math.round(Number(py) * sy)}`;
      }).join(' ');
      pushSet(n.path, 'points', scaledPts, a.points);
    }

    const childInFlow = Boolean(a.flow && a.flow !== 'none');
    let innerW = (newW ?? availW) !== null ? Math.max(16, (newW ?? availW) - newPad * 2) : null;
    let innerH = (newH ?? availH) !== null ? Math.max(16, (newH ?? availH) - newPad * 2) : null;
    const kids = (n.children || []).filter((c) => S.schema?.widgets?.[c.name] || S.schema?.sub?.[c.name]?.container || c.name === 'use' || c.name === 'build');

    // For <use part="...">, derive slotted children's available space from the part-def's <build>
    let effectiveFlow = a.flow;
    if (n.name === 'use' && a.part) {
      const pdef = [...S.nodes.values()].find((x) => x.name === 'part-def' && x.attrs?.name === a.part);
      const bld = pdef?.children?.find((x) => x.name === 'build');
      if (bld) {
        const ba = bld.attrs || {};
        const bPad = (isNum(ba.pad) && Number(ba.pad) > 0) ? roundPx(Number(ba.pad) * sMin, 2) : 0;
        const bW = isNum(ba.w) ? roundPx(Number(ba.w) * sx, 8) : innerW;
        const bH = isNum(ba.h) ? roundPx(Number(ba.h) * sy, 8) : innerH;
        effectiveFlow = ba.flow;
        if (bW !== null) {
          let staticW = 0;
          if (ba.flow === 'row') {
            for (const bc of bld.children || []) {
              if (bc.name === 'hole') continue;
              if (bc.name === 'label') {
                const stxt = resolveSampleText(bc.attrs?.text, a.part);
                const sf = Math.max(textFonts[0], Math.round(baseFontOf(bc.attrs || {}) * sMin));
                staticW += estimateTextWidth(stxt, sf) + 10;
              } else if (isNum(bc.attrs?.w)) {
                staticW += roundPx(Number(bc.attrs.w) * sx, 8) + 6;
              }
            }
          }
          innerW = Math.max(24, bW - bPad * 2 - staticW);
        }
        if (bH !== null) innerH = Math.max(16, bH - bPad * 2);
      }
    }

    // Estimate remaining width for unsized children in horizontal rows (e.g. <label/> + <switch/>)
    let rowUnsizedW = innerW;
    if (effectiveFlow === 'row' && innerW !== null && kids.length > 1) {
      let fixedSum = 0;
      let unsized = 0;
      for (const c of kids) {
        const ca = c.attrs || {};
        if (isNum(ca.w)) {
          const cu = UNIFORM_KINDS.has(c.name) || (!ADAPTIVE_BOX_KINDS.has(c.name) && isNum(ca.h) && Number(ca.w) === Number(ca.h));
          fixedSum += roundPx(Number(ca.w) * (cu ? sMin : sx), 8);
        } else if (c.name === 'switch') {
          fixedSum += roundPx(48 * sMin, 24);
        } else if (c.name === 'led') {
          fixedSum += roundPx(20 * sMin, 10);
        } else if (c.name === 'label') {
          const ltxt = resolveSampleText(ca.text, partName);
          const lf = Math.max(textFonts[0], Math.round(baseFontOf(ca) * sMin));
          fixedSum += estimateTextWidth(ltxt, lf) + 8;
        } else {
          unsized++;
        }
      }
      const totalGap = Math.max(newGap, 4) * Math.max(0, kids.length - 1);
      // If explicit-width children + labels exceed innerW, scale explicit-width children's budget down
      const availForFixed = Math.max(24, innerW - totalGap);
      if (fixedSum > availForFixed && kids.some((c) => isNum(c.attrs?.w))) {
        const shrink = availForFixed / fixedSum;
        for (const c of kids) {
          if (isNum(c.attrs?.w)) c._rowMaxW = Math.max(24, Math.floor(roundPx(Number(c.attrs.w) * sx, 8) * shrink));
        }
      }
      if (unsized > 0) rowUnsizedW = Math.max(24, Math.floor((innerW - fixedSum - totalGap) / unsized));
    }

    for (const c of kids) {
      const childAvailW = c._rowMaxW ?? ((effectiveFlow === 'row' && !isNum(c.attrs?.w)) ? rowUnsizedW : innerW);
      delete c._rowMaxW;
      reflowNode(c, childInFlow || effectiveFlow === 'row' || effectiveFlow === 'column', false, childAvailW, innerH, partName);
    }
  };

  for (const n of S.nodes.values()) {
    if (n.name === 'page') {
      const pageInFlow = Boolean(n.attrs?.flow && n.attrs.flow !== 'none');
      const pagePad = isNum(n.attrs?.pad) ? roundPx(Number(n.attrs.pad) * sMin, 2) : 0;
      const pW = Math.max(32, pw1 - pagePad * 2);
      const pH = Math.max(32, ph1 - pagePad * 2);
      for (const c of n.children || []) {
        if (S.schema?.widgets?.[c.name] || c.name === 'use') {
          reflowNode(c, pageInFlow, !pageInFlow, pW, pH, null);
        }
      }
    } else if (n.name === 'part-def') {
      const pn = n.attrs?.name || null;
      for (const c of n.children || []) {
        if (c.name === 'build') reflowNode(c, false, false, pw1, ph1, pn);
      }
    } else if (n.name === 'motion') {
      for (const step of n.children || []) {
        if (step.name !== 'step') continue;
        const prop = step.attrs?.prop;
        const tgt = step.attrs?.target ? [...S.nodes.values()].find((x) => x.attrs?.id === step.attrs.target) : null;
        const tgtUniform = Boolean(tgt && UNIFORM_KINDS.has(tgt.name));
        const factor = prop === 'x' ? sx : prop === 'y' ? sy : prop === 'w' ? (tgtUniform ? sMin : sx) : prop === 'h' ? (tgtUniform ? sMin : sy) : null;
        if (factor === null) continue;
        const minV = (prop === 'w' || prop === 'h') ? 4 : -Infinity;
        for (const k of ['from', 'to']) {
          if (isNum(step.attrs?.[k])) {
            pushSet(step.path, k, Math.max(minV, Math.round(Number(step.attrs[k]) * factor)), step.attrs[k]);
          }
        }
      }
    } else if (n.name === 'look') {
      for (const [k, v] of Object.entries(n.attrs || {})) {
        if ((k === 'arc-width' || k.endsWith('.arc-width') || k.startsWith('arc-width.')) && isNum(v) && Number(v) > 0) {
          pushSet(n.path, k, roundPx(Number(v) * sMin, 2), v);
        }
      }
    }
  }
  return ops;
}

/** Open the #ask modal dialog to pick a serial port and flash firmware via POST /api/flash. */
async function openFlashDialog() {
  if (!S.path) return;
  const d = $('#ask');
  if (d.open) return;
  const form = d.querySelector('form');
  const input = $('#ask-input');
  const extra = $('#ask-extra');
  const okBtn = $('#ask-ok');
  const cancelBtn = form.querySelector('button[value="cancel"]');
  $('#ask-title').textContent = 'Flash to Device';
  input.hidden = true;
  extra.hidden = false;
  okBtn.textContent = 'Flash';
  if (cancelBtn) cancelBtn.hidden = false;

  const portSel = el('select', { id: 'flash-port', class: 'flash-select', 'aria-label': 'Serial port' });
  const refreshBtn = el('button', { type: 'button', class: 'ghost' }, 'Refresh');
  const statusEl = el('div', { class: 'flash-status' }, 'Scanning serial ports…');
  const logSummary = el('summary', { class: 'flash-summary' }, 'Build & flash log');
  const logEl = el('pre', { class: 'flash-log' }, 'No output yet.');
  const logDetails = el('details', { class: 'flash-details' }, logSummary, logEl);
  extra.replaceChildren(el('div', { class: 'flash-row' }, portSel, refreshBtn), statusEl, logDetails);

  let flashing = false;
  let flashAbort = null;
  let done = false;
  let closed = false;
  const loadDevices = async () => {
    refreshBtn.disabled = true;
    statusEl.className = 'flash-status';
    statusEl.textContent = 'Scanning serial ports…';
    try {
      const { devices } = await api('GET', '/api/devices');
      if (closed) return;
      if (devices.length) {
        portSel.replaceChildren(...devices.map((dev) => el('option', { value: dev.port }, `${dev.label} (${dev.port})`)));
        portSel.disabled = false;
        okBtn.disabled = flashing;
        statusEl.textContent = `${devices.length} serial port${devices.length === 1 ? '' : 's'} detected.`;
      } else {
        portSel.replaceChildren(el('option', { value: '' }, 'No serial devices detected'));
        portSel.disabled = true;
        okBtn.disabled = true;
        statusEl.textContent = 'Connect a board over USB and click Refresh.';
      }
    } catch (e) {
      if (closed) return;
      portSel.replaceChildren(el('option', { value: '' }, 'Error scanning ports'));
      portSel.disabled = true;
      okBtn.disabled = true;
      statusEl.className = 'flash-status fault';
      statusEl.textContent = e.message || String(e);
    } finally {
      if (!closed) refreshBtn.disabled = flashing;
    }
  };
  refreshBtn.addEventListener('click', () => { loadDevices().catch(fail); });

  const onSubmit = async (ev) => {
    if (ev.submitter?.value === 'cancel') return;
    ev.preventDefault();
    if (done) { d.close('ok'); return; }
    const port = portSel.value;
    if (!port || flashing) return;
    flashing = true;
    okBtn.disabled = true;
    refreshBtn.disabled = true;
    portSel.disabled = true;
    statusEl.className = 'flash-status';
    statusEl.textContent = `Generating C & flashing ${port}…`;
    logEl.textContent = '';
    let streamed = false;
    const logHandler = (ev) => {
      if (closed || !ev || ev.port !== port || !ev.chunk) return;
      streamed = true;
      logEl.textContent += ev.chunk;
      logEl.scrollTop = logEl.scrollHeight;
    };
    S.onFlashLog = logHandler;
    flashAbort = new AbortController();
    try {
      const res = await api('POST', '/api/flash', { path: S.path, port }, { signal: flashAbort.signal });
      if (closed) {
        toast(res.ok ? `Flashed ${port}` : `Flash failed on ${port}`, !res.ok);
        return;
      }
      const out = [res.stdout, res.stderr].filter(Boolean).join('\n').trim();
      if (out && !streamed) { logEl.textContent = out; }
      else if (!out && !streamed) { logEl.textContent = '(no output)'; }
      logEl.scrollTop = logEl.scrollHeight;
      if (res.ok) {
        done = true;
        statusEl.className = 'flash-status ok';
        statusEl.textContent = `Flashed ${port} successfully.`;
        if (cancelBtn) cancelBtn.hidden = true;
        okBtn.textContent = 'OK';
        okBtn.disabled = false;
        toast(`Flashed ${port}`);
      } else {
        logDetails.open = true;
        statusEl.className = 'flash-status fault';
        statusEl.textContent = `Flash failed on ${port}.`;
        toast(`Flash failed on ${port}`, true);
      }
    } catch (e) {
      if (e?.name === 'AbortError' || flashAbort?.signal.aborted || closed) {
        toast('Flash cancelled');
        return;
      }
      if (!closed) {
        logDetails.open = true;
        statusEl.className = 'flash-status fault';
        statusEl.textContent = e.message || String(e);
      }
      fail(e);
    } finally {
      flashAbort = null;
      if (S.onFlashLog === logHandler) S.onFlashLog = null;
      flashing = false;
      if (!closed && !done) {
        portSel.disabled = !portSel.value;
        refreshBtn.disabled = false;
        okBtn.disabled = !portSel.value;
      }
    }
  };

  form.addEventListener('submit', onSubmit);
  d.addEventListener('close', () => {
    closed = true;
    if (flashAbort) { flashAbort.abort(); flashAbort = null; }
    S.onFlashLog = null;
    form.removeEventListener('submit', onSubmit);
    input.hidden = false;
    extra.hidden = true;
    extra.replaceChildren();
    if (cancelBtn) cancelBtn.hidden = false;
    okBtn.disabled = false;
  }, { once: true });

  d.returnValue = '';
  d.showModal();
  await loadDevices();
}

// ---------- outline helpers ----------
function indexOutline(o) {
  S.nodes.clear();
  S.byLC.clear();
  const walk = (n, parent) => {
    n.parent = parent;
    S.nodes.set(n.path, n);
    S.byLC.set(`${n.line}:${n.col}`, n);
    n.children.forEach((c) => walk(c, n));
  };
  if (o) walk(o, null);
}
const pageNode = (name) => [...S.nodes.values()].find((n) => n.name === 'page' && n.attrs.name === name);
const pageOf = (n) => { while (n && n.name !== 'page') n = n.parent; return n; };
const inPartDef = (n) => { for (let p = n; p; p = p.parent) if (p.name === 'part-def') return true; return false; };
const CONTAINERS = new Set(['page', 'box', 'button', 'tile', 'tab']);

function stopMotionPlayback() {
  if (S.motionTimer) { clearInterval(S.motionTimer); S.motionTimer = null; }
  S.motionPlaying = false;
}

// ---------- loading ----------
async function loadProjects(selectPath) {
  const { projects } = await api('GET', '/api/projects');
  const sel = $('#project');
  sel.replaceChildren(...projects.map((p) => el('option', { value: p.path, title: p.path }, p.path)));
  if (!projects.length) { $('#stage-status').textContent = 'No projects here yet. Create one with New.'; return; }
  const want = selectPath || sessionStorage.getItem('oe-path') || projects[0].path;
  sel.value = projects.some((p) => p.path === want) ? want : projects[0].path;
  await openProject(sel.value);
}

async function openProject(path) {
  cancelPendingSourceEdit();
  clearTimeout(schedulePreview.t);
  clearTimeout(scheduleFlowThumbs.t);
  S.previewAbort?.abort();
  S.previewAbort = null;
  S.previewSeq++;
  stopMotionPlayback();
  clearImgCache();
  S.path = path;
  S.page = null;
  S.lang = '';
  S.sel = null;
  S.selMulti.clear();
  S.simVars = {};
  S.playMode = false;
  S.playHistory = [];
  S.rtlSplit = false;
  S.splitLang = '';
  S.motionName = null;
  S.motionMs = null;
  S.exportCache = null;
  S.codeFile = null;
  S.rects = [];
  S.thumbs.clear();
  S.dirtyPanes.clear();
  $('#screen').removeAttribute('src');
  $('#screen-split')?.removeAttribute('src');
  $('#overlay').replaceChildren();
  sessionStorage.setItem('oe-path', path);
  const st = await api('GET', `/api/project?path=${encodeURIComponent(path)}`);
  S.page = st.pages[0] || null;
  apply(st, { forceProjectRefresh: true });
}

function apply(st, { forceProjectRefresh = false } = {}) {
  const prevRev = S.doc?.rev;
  S.doc = st;
  indexOutline(st.outline);
  if (!S.page || !st.pages.includes(S.page)) S.page = st.pages[0] || null;
  if (S.sel && !S.nodes.has(S.sel)) S.sel = null;
  for (const p of [...S.selMulti]) if (!S.nodes.has(p)) S.selMulti.delete(p);
  if (S.sel && !S.selMulti.size) S.selMulti.add(S.sel);
  const changed = forceProjectRefresh || prevRev !== st.rev;
  if (changed) S.exportCache = null;

  renderBar();
  renderCanvas();
  if (S.activeRailTab === 'layers') renderLayers(); else S.dirtyPanes.add('layers');
  if (S.activeRailTab === 'tokens') renderTokens(); else S.dirtyPanes.add('tokens');
  if (S.activeRailTab === 'assets') renderImages(); else S.dirtyPanes.add('assets');
  renderInspector();
  renderStateSim();
  if (S.activeDrawerTab === 'strings') renderStrings(); else S.dirtyPanes.add('strings');
  if (S.activeDrawerTab === 'motion') renderMotion(); else S.dirtyPanes.add('motion');
  if (S.activeDrawerTab === 'problems') renderProblems(); else S.dirtyPanes.add('problems');
  if (!S.sourceDirty) $('#source').value = st.text;
  if (changed) {
    schedulePreview();
    if (S.activeDrawerTab === 'flow') renderFlow();
    if (S.activeDrawerTab === 'code') renderCode().catch(fail);
    if (S.activeDrawerTab === 'history') renderHistory().catch(fail);
    else S.dirtyPanes.add('action-history');
  } else if (S.activeDrawerTab === 'history') {
    renderActionHistory();
  } else {
    S.dirtyPanes.add('action-history');
  }
}

// ---------- top bar & stage bar ----------
function secondaryLang() {
  const langs = S.doc?.langs || [];
  if (langs.length < 2) return null;
  const cur = S.lang || langs[0];
  if (S.splitLang && S.splitLang !== cur && langs.includes(S.splitLang)) return S.splitLang;
  const rtlPref = langs.find((l) => l !== cur && /^(he|ar|fa|ur)\b/i.test(l));
  return rtlPref || langs.find((l) => l !== cur) || null;
}

function renderBar() {
  const d = S.doc;
  if (!d) return;
  $('#pages').replaceChildren(...d.pages.map((p) => el('button', {
    type: 'button',
    'aria-current': p === S.page ? 'page' : null,
    onclick: () => {
      S.page = p;
      S.sel = null;
      S.selMulti.clear();
      S.playHistory = [];
      renderBar();
      if (S.activeRailTab === 'layers') renderLayers(); else S.dirtyPanes.add('layers');
      renderInspector();
      schedulePreview();
      if (S.activeDrawerTab === 'flow') renderFlow();
    },
  }, p)));
  const lang = $('#lang');
  lang.replaceChildren(el('option', { value: '' }, d.langs[0] || '—'), ...d.langs.slice(1).map((l) => el('option', { value: l }, l)));
  lang.value = d.langs.includes(S.lang) && S.lang !== d.langs[0] ? S.lang : '';
  $('#undo').disabled = !d.canUndo;
  $('#redo').disabled = !d.canRedo;
  const v = $('#version');
  v.textContent = `v${d.version} · rev ${d.rev}`;
  v.classList.toggle('dirty', Boolean(d.dirty));
  const vMeta = [
    d.projectStudioVersion ? `studio ${d.projectStudioVersion}` : null,
    d.updatedBy ? `updated by ${d.updatedBy}` : (d.author ? `author ${d.author}` : null),
    d.updatedAt ? new Date(d.updatedAt).toLocaleString() : null,
  ].filter(Boolean);
  v.title = vMeta.length ? vMeta.join(' · ') : '';
  const errs = d.diags.filter((x) => x.level === 'error').length;
  $('#problem-count').textContent = d.diags.length ? String(d.diags.length) : '';
  $('#export').disabled = errs > 0;
  const flashBtn = $('#flash');
  if (flashBtn) flashBtn.disabled = errs > 0;

  // Target segmented toggle from state.target or <oe-project target="...">
  const root = S.nodes.get('');
  const target = (d.target || root?.attrs?.target) === 'lvgl' ? 'lvgl' : 'native';
  $('#target-native')?.setAttribute('aria-pressed', target === 'native' ? 'true' : 'false');
  $('#target-lvgl')?.setAttribute('aria-pressed', target === 'lvgl' ? 'true' : 'false');

  // Edit / Play segmented toggle
  $('#mode-edit')?.setAttribute('aria-pressed', S.playMode ? 'false' : 'true');
  $('#mode-play')?.setAttribute('aria-pressed', S.playMode ? 'true' : 'false');
  $('#bezel')?.classList.toggle('play-mode', S.playMode);
  const railWidgets = $('#rail-widgets');
  if (railWidgets) {
    railWidgets.classList.toggle('play-locked', S.playMode);
    const filter = $('#palette-filter');
    if (filter) filter.disabled = S.playMode;
    for (const b of railWidgets.querySelectorAll('#palette button')) b.disabled = S.playMode;
    let note = railWidgets.querySelector('.play-lock-note');
    if (S.playMode && !note) {
      note = el('p', { class: 'play-lock-note' }, 'Play mode active — switch to Edit mode to add widgets.');
      railWidgets.prepend(note);
    } else if (!S.playMode && note) {
      note.remove();
    }
  }
  for (const b of document.querySelectorAll('.ds-insert')) b.disabled = S.playMode;
  const uploadIn = $('#upload');
  if (uploadIn) uploadIn.disabled = S.playMode;
  const hint = $('#stage-hint');
  if (hint) {
    hint.textContent = S.playMode
      ? 'Play mode active · Click buttons, switches, or dropdowns, and click or drag sliders and arcs.'
      : 'Click to select · Shift-click multi-select · Drag or resize handles · Arrow keys nudge · Delete removes · Drag PNG from Assets.';
  }

  // RTL Split button & secondary language selector
  const rtlBtn = $('#rtl-split');
  const splitSel = $('#split-lang');
  const sec = secondaryLang();
  if (rtlBtn) {
    if (!sec) S.rtlSplit = false;
    rtlBtn.hidden = !sec;
    rtlBtn.setAttribute('aria-pressed', S.rtlSplit ? 'true' : 'false');
    if (sec) rtlBtn.textContent = `Split (${sec.toUpperCase()})`;
  }
  if (splitSel) {
    const curPrim = S.lang || d.langs[0] || '';
    const others = (d.langs || []).filter((l) => l !== curPrim);
    splitSel.hidden = !(S.rtlSplit && others.length >= 1);
    if (others.length) {
      splitSel.replaceChildren(...others.map((l) => el('option', { value: l }, l.toUpperCase())));
      splitSel.value = sec && others.includes(sec) ? sec : others[0];
    }
  }
  const splitCol = $('#split-col');
  const primTag = $('#primary-lang-tag');
  const splitTag = $('#split-lang-tag');
  if (splitCol) splitCol.hidden = !(S.rtlSplit && sec);
  if (primTag) {
    primTag.hidden = !(S.rtlSplit && sec);
    primTag.textContent = (S.lang || d.langs[0] || 'default').toUpperCase();
  }
  if (splitTag && sec) {
    const isRtl = /^(he|ar|fa|ur)\b/i.test(sec);
    splitTag.textContent = isRtl ? `${sec.toUpperCase()} · RTL` : sec.toUpperCase();
  }
}

// ---------- board canvas, grid, safe-area & zoom ----------
const panelOf = () => S.doc?.panel || { w: 466, h: 466, shape: 'round', board: null };
const scaleK = () => S.zoomNum || ($('#screen').getBoundingClientRect().width / panelOf().w) || 1;

function applyZoom() {
  const p = panelOf();
  let z = Number(S.zoom);
  if (S.zoom === 'fit' || Number.isNaN(z) || z <= 0) {
    const vp = $('#stage-viewport');
    const cols = S.rtlSplit && secondaryLang() ? 2 : 1;
    const vw = vp ? Math.max(180, (vp.clientWidth - 48 - (cols > 1 ? 24 : 0)) / cols) : p.w + 24;
    const vh = vp ? Math.max(180, vp.clientHeight - 108) : p.h + 24;
    z = Math.min(1.5, Math.max(0.35, Math.min((vw - 24) / p.w, (vh - 24) / p.h)));
  }
  S.zoomNum = z;
  document.documentElement.style.setProperty('--zoom', String(z));
  const sw = `${Math.round(p.w * z)}px`;
  const sh = `${Math.round(p.h * z)}px`;
  for (const slot of [$('#bezel-slot'), $('#bezel-split-slot')]) {
    if (!slot) continue;
    slot.style.width = sw;
    slot.style.height = sh;
  }
  for (const b of document.querySelectorAll('.zoom-btn')) {
    b.setAttribute('aria-pressed', b.dataset.zoom === String(S.zoom) ? 'true' : 'false');
  }
}

function renderCanvas() {
  const p = panelOf();
  const st = document.documentElement.style;
  st.setProperty('--pw', `${p.w}px`);
  st.setProperty('--ph', `${p.h}px`);
  st.setProperty('--pwn', String(Math.max(p.w, p.h)));
  st.setProperty('--pr', p.shape === 'round' ? '50%' : '18px');
  st.setProperty('--grid', `${S.gridSize}px`);
  $('#grid').hidden = !S.grid || S.playMode;
  $('#grid-on').checked = S.grid;
  $('#grid-size').value = String(S.gridSize);

  const isRound = p.shape === 'round';
  const safeInput = $('#safe-area-on');
  if (safeInput) {
    safeInput.checked = S.safeArea;
    safeInput.disabled = !isRound;
    safeInput.closest('.safe-toggle')?.classList.toggle('disabled', !isRound);
  }
  const safeEl = $('#safe-area');
  if (safeEl) safeEl.hidden = !(S.safeArea && isRound) || S.playMode;

  applyZoom();

  const sel = $('#board');
  const known = S.boards.find((b) => b.id === p.board);
  const custom = `custom:${p.w}x${p.h}:${p.shape}`;
  sel.replaceChildren(
    ...S.boards.map((b) => el('option', { value: b.id }, `${b.vendor} ${b.name} · ${b.w}×${b.h} ${b.shape}${b.firmware ? '' : ' (preview)'}`)),
    el('option', { value: known ? 'custom' : custom }, known ? 'Custom size…' : `Custom · ${p.w}×${p.h} ${p.shape}`),
    ...(known ? [] : [el('option', { value: 'custom' }, 'Other custom size…')]),
  );
  sel.value = known ? known.id : custom;
}

const snap = (v) => (S.grid ? Math.round(v / S.gridSize) * S.gridSize : v);
$('#grid-on').addEventListener('change', (ev) => { S.grid = ev.target.checked; store.set('oe-grid', S.grid ? '1' : '0'); renderCanvas(); });
$('#grid-size').addEventListener('change', (ev) => { S.gridSize = Number(ev.target.value) || 8; store.set('oe-grid-size', String(S.gridSize)); renderCanvas(); });
$('#safe-area-on')?.addEventListener('change', (ev) => { S.safeArea = ev.target.checked; store.set('oe-safe-area', S.safeArea ? '1' : '0'); renderCanvas(); });
for (const b of document.querySelectorAll('.zoom-btn')) {
  b.addEventListener('click', () => { S.zoom = b.dataset.zoom; store.set('oe-zoom', S.zoom); applyZoom(); });
}
$('#mode-edit')?.addEventListener('click', () => {
  if (!S.playMode) return;
  S.playMode = false;
  S.playHistory = [];
  renderBar();
  renderCanvas();
  renderOverlay();
});
$('#mode-play')?.addEventListener('click', () => {
  if (S.playMode) return;
  stopMotionPlayback();
  S.motionMs = null;
  S.playMode = true;
  S.playHistory = [];
  renderBar();
  renderCanvas();
  renderOverlay();
});
for (const btn of document.querySelectorAll('.target-btn')) {
  btn.addEventListener('click', async () => {
    if (!S.doc) return;
    const next = btn.dataset.target === 'lvgl' ? 'lvgl' : 'native';
    const root = S.nodes.get('');
    const cur = (S.doc.target || root?.attrs?.target) === 'lvgl' ? 'lvgl' : 'native';
    if (cur === next) return;
    if (await edit([{ op: 'set', node: '', attr: 'target', value: next }])) {
      toast(next === 'lvgl' ? 'Target: LVGL 9' : 'Target: Native oe_ui');
    }
  });
}
$('#rtl-split')?.addEventListener('click', () => {
  S.rtlSplit = !S.rtlSplit;
  renderBar();
  applyZoom();
  if (S.rtlSplit) schedulePreview();
});
$('#split-lang')?.addEventListener('change', (ev) => {
  S.splitLang = ev.target.value;
  renderBar();
  if (S.rtlSplit) schedulePreview();
});
if ($('#stage-viewport')) {
  new ResizeObserver(() => { if (S.zoom === 'fit') applyZoom(); }).observe($('#stage-viewport'));
}

$('#board').addEventListener('change', async (ev) => {
  let w, h, shape, board = null;
  const v = ev.target.value;
  if (v === 'custom') {
    const ans = await askPanelSize(panelOf());
    if (!ans) { renderCanvas(); return; }
    if (!Number.isFinite(ans.w) || !Number.isFinite(ans.h) || ans.w < 64 || ans.h < 64 || ans.w > 800 || ans.h > 800) {
      toast('Width and height must be even numbers between 64 and 800 px', true);
      renderCanvas();
      return;
    }
    ({ w, h, shape } = ans);
  } else if (v.startsWith('custom:')) { renderCanvas(); return; } else {
    const b = S.boards.find((x) => x.id === v);
    if (!b) { renderCanvas(); return; }
    ({ w, h, shape } = b);
    board = b.id;
  }
  const prev = panelOf();
  const changedDims = prev.w !== w || prev.h !== h || prev.shape !== shape;
  const hasWidgets = [...S.nodes.values()].some((n) => n.name === 'page' && (n.children || []).length > 0);
  let doReflow = false;
  if (changedDims && hasWidgets) {
    const choice = await askReflowChoice(prev, { w, h, shape });
    if (!choice) { renderCanvas(); return; }
    doReflow = choice === 'reflow';
  }
  const panel = [...S.nodes.values()].find((n) => n.name === 'panel' && n.parent?.name === 'oe-project');
  const attrs = { board, w, h, shape };
  const panelOps = panel
    ? Object.entries(attrs).map(([attr, value]) => ({ op: 'set', node: panel.path, attr, value }))
    : [{ op: 'add', parent: '', index: 0, xml: `<panel${board ? ` board="${escXmlAttr(board)}"` : ''} w="${w}" h="${h}" shape="${escXmlAttr(shape)}"/>` }];
  const reflowOps = doReflow ? buildReflowOps(prev, { w, h, shape }) : [];
  if (await edit([...panelOps, ...reflowOps])) {
    toast(`Canvas: ${w}×${h} ${shape}${board ? ` (${board})` : ''}${doReflow ? ` · reflowed ${reflowOps.length} properties` : ''}`);
  }
});

// ---------- layers tree ----------
function renderLayers() {
  const tree = $('#layers');
  if (!tree) return;
  const page = S.page && pageNode(S.page);
  if (!page) {
    tree.replaceChildren(el('div', { class: 'layers-empty' }, 'No active page.'));
    return;
  }
  const rows = [];
  const walk = (n, depth) => {
    const isSel = S.selMulti.has(n.path) || n.path === S.sel;
    const idLabel = n.attrs.id ? `#${n.attrs.id}` : (n.name === 'page' ? n.attrs.name : '');
    const meta = n.attrs.text ? `"${n.attrs.text.slice(0, 18)}"` : (n.attrs.src || n.attrs.part || '');
    const btn = el('button', {
      type: 'button',
      class: 'layer-row',
      role: 'treeitem',
      'aria-selected': isSel ? 'true' : 'false',
      'data-path': n.path,
      style: `--depth: ${depth}`,
      onclick: (ev) => select(n.path, { additive: ev.shiftKey }),
    },
      el('span', { class: 'layer-tag' }, n.name),
      idLabel ? el('span', { class: 'layer-id' }, idLabel) : null,
      meta ? el('span', { class: 'layer-meta' }, meta) : null,
    );
    rows.push(btn);
    for (const c of n.children || []) walk(c, depth + 1);
  };
  walk(page, 0);
  tree.replaceChildren(...rows);
}

// ---------- Design System Panel (Tokens, Looks, Components) ----------
function collectTokens() {
  if (Array.isArray(S.doc?.tokens) && S.doc.tokens.length) return S.doc.tokens;
  const out = [];
  for (const n of S.nodes.values()) {
    if (n.name === 'value' && n.attrs.name) {
      const value = n.attrs.v ?? n.attrs.value ?? '';
      const type = n.attrs.type || (String(value).trim().startsWith('#') ? 'color' : 'string');
      out.push({ name: n.attrs.name, type, value, path: n.path });
    }
  }
  return out;
}

function collectLooks() {
  if (Array.isArray(S.doc?.looks) && S.doc.looks.length) return S.doc.looks;
  const usesMap = new Map();
  for (const n of S.nodes.values()) {
    if (n.attrs.look) {
      for (const l of n.attrs.look.split(/\s+/)) usesMap.set(l, (usesMap.get(l) || 0) + 1);
    }
  }
  const out = [];
  for (const n of S.nodes.values()) {
    if (n.name === 'look' && n.attrs.name) {
      const props = { ...n.attrs };
      delete props.name;
      out.push({ name: n.attrs.name, props, uses: usesMap.get(n.attrs.name) || 0, path: n.path });
    }
  }
  return out;
}

function collectParts() {
  if (Array.isArray(S.doc?.parts) && S.doc.parts.length) return S.doc.parts;
  const out = [];
  for (const n of S.nodes.values()) {
    if (n.name === 'part-def' && n.attrs.name) {
      const inputs = (n.children || []).filter((c) => c.name === 'input').map((c) => ({ name: c.attrs.name, type: c.attrs.type || 'string', def: c.attrs.default ?? '' }));
      const flavors = (n.children || []).filter((c) => c.name === 'flavor').map((c) => c.attrs.name).filter(Boolean);
      const hasHole = (function findHole(x) { return x.name === 'hole' || (x.children || []).some(findHole); })(n);
      out.push({ name: n.attrs.name, inputs, flavors, hasHole, path: n.path });
    }
  }
  return out;
}

function hexToRgb(hex) {
  const h = toHex6(hex).slice(1);
  return [parseInt(h.slice(0, 2), 16) || 0, parseInt(h.slice(2, 4), 16) || 0, parseInt(h.slice(4, 6), 16) || 0];
}
function rgbToHex(r, g, b) {
  const c = (v) => Math.max(0, Math.min(255, Math.round(Number(v) || 0))).toString(16).toUpperCase().padStart(2, '0');
  return `#${c(r)}${c(g)}${c(b)}`;
}
function themeNode() {
  return [...S.nodes.values()].find((n) => n.name === 'theme' && n.parent?.name === 'oe-project') || null;
}
async function addToTheme(xml) {
  const th = themeNode();
  const ops = th
    ? [{ op: 'add', parent: th.path, xml }]
    : [{ op: 'add', parent: '', index: 0, xml: `<theme>${xml}</theme>` }];
  return edit(ops);
}
async function askNewToken() {
  const d = $('#ask');
  if (d.open) return null;
  $('#ask-title').textContent = 'Add Design Token (<value>)';
  const input = $('#ask-input');
  input.hidden = true;
  const extra = $('#ask-extra');
  extra.hidden = false;
  const okBtn = $('#ask-ok');
  okBtn.textContent = 'Add Token';
  okBtn.disabled = false;

  const nameIn = el('input', { type: 'text', placeholder: 'e.g. primary', 'aria-label': 'Token name' });
  const typeSel = el('select', { class: 'flash-select', 'aria-label': 'Token type' },
    el('option', { value: 'color' }, 'color'),
    el('option', { value: 'int' }, 'int'),
    el('option', { value: 'string' }, 'string'),
  );
  const valIn = el('input', { type: 'text', value: '#7B61FF', 'aria-label': 'Token value' });
  const swIn = el('input', { type: 'color', value: '#7B61FF', 'aria-label': 'Token color' });
  swIn.addEventListener('input', () => { valIn.value = swIn.value.toUpperCase(); });
  valIn.addEventListener('input', () => { if (isExactHexColor(valIn.value)) swIn.value = toHex6(valIn.value); });
  typeSel.addEventListener('change', () => {
    const isC = typeSel.value === 'color';
    swIn.hidden = !isC;
    if (isC && !isExactHexColor(valIn.value)) { valIn.value = '#7B61FF'; swIn.value = '#7B61FF'; }
    else if (typeSel.value === 'int' && !/^-?\d+$/.test(valIn.value)) valIn.value = '12';
    else if (typeSel.value === 'string' && valIn.value.startsWith('#')) valIn.value = 'text';
  });

  extra.replaceChildren(
    el('label', { class: 'panel-field' }, el('span', { class: 'panel-lbl' }, 'Name (referenced as $name)'), nameIn),
    el('label', { class: 'panel-field' }, el('span', { class: 'panel-lbl' }, 'Type'), typeSel),
    el('label', { class: 'panel-field' }, el('span', { class: 'panel-lbl' }, 'Value'), el('div', { class: 'color-field' }, swIn, valIn)),
  );
  d.returnValue = '';
  d.showModal();
  nameIn.focus();
  return new Promise((resolve) => d.addEventListener('close', () => {
    input.hidden = false;
    extra.hidden = true;
    extra.replaceChildren();
    if (d.returnValue !== 'ok') { resolve(null); return; }
    const name = nameIn.value.trim();
    if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(name)) { toast('Token name must be a C identifier (letters, digits, _)', true); resolve(null); return; }
    resolve({ name, type: typeSel.value, value: valIn.value.trim() });
  }, { once: true }));
}

function renderTokens() {
  const host = $('#tokens-panel');
  if (!host || !S.doc) return;
  const tokens = collectTokens();
  const looks = collectLooks();
  const parts = collectParts();

  const sections = [];

  // 1. Design Tokens
  const tokCards = tokens.length ? tokens.map((t) => {
    const node = t.path ? S.nodes.get(t.path) : null;
    const attrKey = node && 'value' in node.attrs && !('v' in node.attrs) ? 'value' : 'v';
    const valStr = String(t.value ?? '');
    const isCol = t.type === 'color' || /^#([0-9a-f]{3}|[0-9a-f]{6})$/i.test(valStr.trim());
    const txt = el('input', { type: 'text', class: 'ds-input', value: valStr, 'aria-label': `Token ${t.name}` });
    txt.addEventListener('change', () => {
      if (t.path && txt.value !== valStr) edit([{ op: 'set', node: t.path, attr: attrKey, value: txt.value }]);
    });
    let ctrl = txt;
    let rgbPanel = null;
    if (isCol && isExactHexColor(valStr)) {
      const open = S.openColorToken === t.name;
      const sw = el('button', {
        type: 'button',
        class: 'ds-swatch',
        style: `background:${toHex6(valStr)}`,
        title: `Edit $${t.name} RGB color`,
        'aria-label': `Edit ${t.name} RGB color`,
        'aria-expanded': open ? 'true' : 'false',
        onclick: () => {
          S.openColorToken = S.openColorToken === t.name ? null : t.name;
          renderTokens();
        },
      });
      ctrl = el('div', { class: 'color-field' }, sw, txt);
      if (open) {
        const rgb = hexToRgb(valStr);
        const commitHex = () => {
          const hx = rgbToHex(rgb[0], rgb[1], rgb[2]);
          txt.value = hx;
          sw.style.background = hx;
          if (t.path && hx.toUpperCase() !== toHex6(valStr).toUpperCase()) {
            edit([{ op: 'set', node: t.path, attr: attrKey, value: hx }]);
          }
        };
        const mkChan = (label, cls, idx) => {
          const range = el('input', { type: 'range', min: '0', max: '255', value: String(rgb[idx]), 'aria-label': `${t.name} ${label}` });
          const num = el('input', { type: 'number', min: '0', max: '255', value: String(rgb[idx]), 'aria-label': `${t.name} ${label} value` });
          const syncLive = (v) => {
            rgb[idx] = Math.max(0, Math.min(255, Math.round(Number(v) || 0)));
            range.value = String(rgb[idx]);
            num.value = String(rgb[idx]);
            const hx = rgbToHex(rgb[0], rgb[1], rgb[2]);
            txt.value = hx;
            sw.style.background = hx;
          };
          range.addEventListener('input', () => syncLive(range.value));
          range.addEventListener('change', () => { syncLive(range.value); commitHex(); });
          num.addEventListener('change', () => { syncLive(num.value); commitHex(); });
          return el('div', { class: `rgb-row ${cls}` }, el('span', {}, label), range, num);
        };
        rgbPanel = el('div', { class: 'rgb-panel' },
          mkChan('R', 'r', 0),
          mkChan('G', 'g', 1),
          mkChan('B', 'b', 2),
        );
      }
    }
    return el('div', { class: 'ds-card' },
      el('div', { class: 'ds-row' },
        el('span', { class: 'ds-name', title: `$${t.name}` }, `$${t.name}`),
        el('span', { class: 'sim-type', style: 'margin-left:auto' }, t.type || 'value'),
        t.path ? el('button', {
          type: 'button',
          class: 'ds-del',
          title: `Delete $${t.name}`,
          'aria-label': `Delete ${t.name}`,
          onclick: () => edit([{ op: 'remove', node: t.path }]),
        }, '×') : null,
      ),
      ctrl,
      rgbPanel,
    );
  }) : [el('div', { class: 'layers-empty' }, 'No <value> tokens defined.')];

  sections.push(el('section', { class: 'ds-section' },
    el('div', { class: 'ds-head' },
      el('h3', { class: 'eyebrow' }, 'Design Tokens'),
      el('span', { class: 'ds-count' }, String(tokens.length)),
      el('button', {
        type: 'button',
        class: 'ghost ds-add',
        onclick: async () => {
          const ans = await askNewToken();
          if (!ans) return;
          const esc = (s) => s.replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;');
          if (await addToTheme(`<value name="${esc(ans.name)}" type="${esc(ans.type)}" v="${esc(ans.value)}"/>`)) {
            if (ans.type === 'color') { S.openColorToken = ans.name; renderTokens(); }
            toast(`Added token $${ans.name}`);
          }
        },
      }, '+ Add'),
    ),
    ...tokCards,
  ));

  // 2. Looks
  const lookCards = looks.length ? looks.map((lk) => {
    const rawProps = lk.props || [];
    const propEntries = Array.isArray(rawProps)
      ? rawProps.map((p) => {
          const k = [p.part && p.part !== 'main' ? p.part : null, p.prop, p.state && p.state !== 'default' ? p.state : null].filter(Boolean).join('.');
          const rawVal = p.value ?? p.val;
          const v = typeof rawVal === 'number' && /color|bg/.test(p.prop) ? `#${rawVal.toString(16).toUpperCase().padStart(6, '0')}` : String(rawVal ?? '');
          return [k, v];
        })
      : Object.entries(rawProps);
    return el('div', {
      class: `ds-card${lk.path ? ' clickable' : ''}`,
      title: 'Click to edit style properties in the right-hand Selection Inspector',
      onclick: () => { if (lk.path) select(lk.path); },
    },
      el('div', { class: 'ds-row' },
        el('span', { class: 'ds-name' }, lk.name),
        el('span', { class: 'chip accent', style: 'margin-left:auto' }, `${lk.uses ?? 0}×`),
      ),
      propEntries.length ? el('div', { class: 'ds-chips' }, propEntries.slice(0, 8).map(([k, v]) => el('span', { class: 'chip' }, `${k}:${v}`))) : null,
    );
  }) : [el('div', { class: 'layers-empty' }, 'No <look> styles defined.')];

  sections.push(el('section', { class: 'ds-section' },
    el('div', { class: 'ds-head' },
      el('h3', { class: 'eyebrow' }, 'Looks'),
      el('span', { class: 'ds-count' }, String(looks.length)),
      el('button', {
        type: 'button',
        class: 'ghost ds-add',
        onclick: async () => {
          const nm = await ask('New <look> style name', { placeholder: 'e.g. card_dark', ok: 'Add Look' });
          if (!nm) return;
          const name = nm.trim();
          if (!IDENT_RE.test(name)) { toast('Look name must be a C identifier (letters, digits, _)', true); return; }
          if (await addToTheme(`<look name="${escXmlAttr(name)}" bg="#151926" radius="14"/>`)) {
            const added = [...S.nodes.values()].find((x) => x.name === 'look' && x.attrs.name === name);
            if (added) select(added.path);
            toast(`Added look "${name}" — edit its attributes in the Inspector`);
          }
        },
      }, '+ Add'),
    ),
    ...lookCards,
  ));

  // 3. Components (<part-def>)
  const partCards = parts.length ? parts.map((pt) => {
    const chips = [
      ...(pt.flavors || []).map((f) => el('span', { class: 'chip' }, f)),
      ...(pt.hasHole ? [el('span', { class: 'chip blue' }, '<hole/>')] : []),
      ...(pt.inputs || []).slice(0, 4).map((i) => el('span', { class: 'chip' }, `$${i.name}`)),
    ];
    return el('div', {
      class: `ds-card${pt.path ? ' clickable' : ''}`,
      title: 'Click to inspect & edit component in the right-hand Selection Inspector',
      onclick: () => {
        if (!pt.path) return;
        const n = S.nodes.get(pt.path);
        const build = n?.children?.find((c) => c.name === 'build');
        select(build ? build.path : pt.path);
      },
    },
      el('div', { class: 'ds-row' },
        el('span', { class: 'ds-name', title: pt.name }, pt.name),
        el('button', {
          type: 'button',
          class: 'ghost ds-insert',
          disabled: S.playMode,
          onclick: (ev) => { ev.stopPropagation(); insertPart(pt); },
        }, 'Insert'),
      ),
      chips.length ? el('div', { class: 'ds-chips' }, chips) : null,
    );
  }) : [el('div', { class: 'layers-empty' }, 'No <part-def> components defined.')];

  sections.push(el('section', { class: 'ds-section' },
    el('div', { class: 'ds-head' },
      el('h3', { class: 'eyebrow' }, 'Components'),
      el('span', { class: 'ds-count' }, String(parts.length)),
      el('button', {
        type: 'button',
        class: 'ghost ds-add',
        onclick: async () => {
          const nm = await ask('New <part-def> component name', { placeholder: 'e.g. stat_card', ok: 'Add Component' });
          if (!nm) return;
          const name = nm.trim();
          if (!IDENT_RE.test(name)) { toast('Component name must be a C identifier (letters, digits, _)', true); return; }
          const xml = `<part-def name="${escXmlAttr(name)}"><input name="title" type="string" default="Label"/><build base="box" w="200" h="64" bg="#151926" radius="14" pad="10"><label text="$title"/><hole/></build></part-def>`;
          if (await edit([{ op: 'add', parent: '', xml }])) {
            const added = [...S.nodes.values()].find((x) => x.name === 'part-def' && x.attrs.name === name);
            const build = added?.children?.find((c) => c.name === 'build');
            if (build || added) select((build || added).path);
            toast(`Added component "${name}"`);
          }
        },
      }, '+ Add'),
    ),
    ...partCards,
  ));

  host.replaceChildren(...sections);
}

async function insertPart(part) {
  if (S.playMode) return;
  if (!part?.name || !IDENT_RE.test(part.name)) { toast('Invalid component name', true); return; }
  if (!S.page) { toast('Add a page first', true); return; }
  let parent = pageNode(S.page);
  if (!parent) { toast('No active page', true); return; }
  const sel = S.sel && S.nodes.get(S.sel);
  if (sel && CONTAINERS.has(sel.name) && pageOf(sel)?.attrs.name === S.page) parent = sel;
  const geo = parent.attrs.flow && parent.attrs.flow !== 'none' ? '' : ' x="center" y="center"';
  const xml = `<use part="${escXmlAttr(part.name)}"${geo}/>`;
  const st = await edit([{ op: 'add', parent: parent.path, xml }]);
  if (st) {
    const p = S.nodes.get(parent.path);
    if (p && p.children.length) select(p.children[p.children.length - 1].path);
    toast(`Inserted <use part="${part.name}"/>`);
  }
}

// ---------- images (with safe Blob URL lifecycle) ----------
const imgCache = new Map();
function clearImgCache() {
  for (const objUrl of imgCache.values()) {
    try { URL.revokeObjectURL(objUrl); } catch { /* ignore */ }
  }
  imgCache.clear();
}

function renderImages() {
  const box = $('#images');
  const list = S.doc.assets || [];
  if (!list.length) { box.replaceChildren(el('div', { class: 'none' }, 'No images yet. Add a PNG, then drag it onto the screen.')); return; }
  box.replaceChildren(...list.map((a) => {
    const img = el('img', { alt: a.name, draggable: 'false' });
    authedImage(img, `/api/asset?path=${encodeURIComponent(S.path)}&name=${encodeURIComponent(a.name)}`);
    const fig = el('figure', { draggable: 'true', title: `${a.name} (${a.file}): drag onto the screen`, tabindex: 0 }, img, el('figcaption', {}, a.name));
    fig.addEventListener('dragstart', (ev) => {
      ev.dataTransfer.setData('application/x-oe-asset', JSON.stringify({ name: a.name, w: img.naturalWidth, h: img.naturalHeight }));
      ev.dataTransfer.effectAllowed = 'copy';
    });
    fig.addEventListener('keydown', (ev) => {
      if (ev.key === 'Enter' || ev.key === ' ') {
        ev.preventDefault();
        placeImage(a.name, panelOf().w / 2, panelOf().h / 2, img.naturalWidth, img.naturalHeight);
      }
    });
    return fig;
  }));
}

async function authedImage(img, url) {
  if (imgCache.has(url)) { img.src = imgCache.get(url); return; }
  try {
    const res = await fetch(url, { headers: { Authorization: `Bearer ${token}` } });
    if (!res.ok) return;
    const obj = URL.createObjectURL(await res.blob());
    const prev = imgCache.get(url);
    if (prev) URL.revokeObjectURL(prev);
    imgCache.set(url, obj);
    img.src = obj;
  } catch { /* shown empty */ }
}

async function placeImage(name, cx, cy, w, h) {
  if (S.playMode || !S.page) return;
  if (typeof name !== 'string' || !IDENT_RE.test(name)) { toast('Invalid image asset name', true); return; }
  const pn = pageNode(S.page);
  if (!pn) { toast('No active page to place image on', true); return; }
  const x = snap(Math.round(cx - (w || 0) / 2)), y = snap(Math.round(cy - (h || 0) / 2));
  const st = await edit([{ op: 'add', parent: pn.path, xml: `<image src="${escXmlAttr(name)}" x="${x}" y="${y}"/>` }]);
  if (st) {
    const p = S.nodes.get(pn.path);
    if (p && p.children.length) select(p.children[p.children.length - 1].path);
    toast(`Placed ${name} at ${x},${y}`);
  }
}

$('#upload').addEventListener('change', async (ev) => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (!f) return;
  const base = f.name.replace(/\.png$/i, '').replace(/[^A-Za-z0-9_]/g, '_').replace(/^(\d)/, 'img_$1').slice(0, 40) || 'image';
  const rawName = await ask('Image name (used in the XML and the generated C)', { value: base, ok: 'Add image' });
  if (!rawName) return;
  const name = rawName.trim();
  if (!IDENT_RE.test(name)) { toast('Image name must be a C identifier (1–41 letters, digits, _)', true); return; }
  const data = await new Promise((resolve, reject) => { const r = new FileReader(); r.onload = () => resolve(String(r.result).split(',')[1]); r.onerror = reject; r.readAsDataURL(f); });
  try {
    cancelPendingSourceEdit();
    const st = await api('POST', '/api/assets', { path: S.path, name, data, rev: S.doc.rev });
    clearImgCache();
    apply(st);
    toast(`Added ${st.asset.file} (${st.asset.w}×${st.asset.h}, ${Math.round(st.asset.bytes / 1024)} KB in flash). Drag it onto the screen.`);
  } catch (e) { fail(e); }
});

const ov = $('#overlay');
ov.addEventListener('dragover', (ev) => { if (!S.playMode && ev.dataTransfer.types.includes('application/x-oe-asset')) { ev.preventDefault(); ov.classList.add('drop'); } });
ov.addEventListener('dragleave', () => ov.classList.remove('drop'));
ov.addEventListener('drop', (ev) => {
  ov.classList.remove('drop');
  if (S.playMode) return;
  const raw = ev.dataTransfer.getData('application/x-oe-asset');
  if (!raw) return;
  ev.preventDefault();
  let a;
  try { a = JSON.parse(raw); } catch { return; }
  if (!a || typeof a.name !== 'string' || !IDENT_RE.test(a.name)) return;
  const r = $('#screen').getBoundingClientRect(), k = scaleK();
  placeImage(a.name, (ev.clientX - r.left) / k, (ev.clientY - r.top) / k, a.w, a.h);
});

// ---------- palette (with live search) ----------
const STARTERS = {
  label: ' text="Label"', symbol: ' name="wifi" font="26"', button: ' text="Button"', checkbox: ' text="Option"', dropdown: ' options="One|Two|Three"', roller: ' options="One|Two|Three" rows="3"',
  textarea: ' placeholder="Type here"', line: ' points="0,0 80,20 160,0"',
};
const STARTER_KIDS = {
  tileview: '<tile col="0" row="0" dir="hor"/><tile col="1" row="0" dir="hor"/>',
  tabview: '<tab title="One"/><tab title="Two"/>',
  buttonmatrix: '<row><key text="1"/><key text="2"/><key text="3"/></row>',
  table: '<cell r="0" c="0" text="A"/><cell r="0" c="1" text="B"/>',
  list: '<list-text text="Section"/><list-button text="Item"/>',
  scale: '<needle value="50"/>',
};

function renderPalette() {
  if (!S.schema) return;
  const q = ($('#palette-filter')?.value || '').trim().toLowerCase();
  const entries = Object.entries(S.schema.widgets).filter(([k, spec]) => !q || k.toLowerCase().includes(q) || (spec.desc || '').toLowerCase().includes(q));
  if (!entries.length) {
    $('#palette').replaceChildren(el('div', { class: 'layers-empty' }, `No widgets matching "${q}".`));
    return;
  }
  $('#palette').replaceChildren(...entries.map(([k, spec]) => el('button', { type: 'button', title: spec.desc, disabled: S.playMode, onclick: () => addWidget(k) }, k, el('small', {}, spec.desc))));
}
$('#palette-filter')?.addEventListener('input', renderPalette);

async function addWidget(kind) {
  if (S.playMode) return;
  if (!S.page) { toast('Add a page first', true); return; }
  const spec = S.schema.widgets[kind];
  let parent = pageNode(S.page);
  if (!parent) { toast('No active page', true); return; }
  const sel = S.sel && S.nodes.get(S.sel);
  if (sel && CONTAINERS.has(sel.name) && pageOf(sel)?.attrs.name === S.page) parent = sel;
  const size = (v) => (v === undefined || v === 'content' ? '' : v);
  const w = size(spec.w), h = size(spec.h);
  const geo = parent.attrs.flow && parent.attrs.flow !== 'none' ? '' : ' x="center" y="center"';
  const xml = `<${kind}${geo}${w ? ` w="${w}"` : ''}${h ? ` h="${h}"` : ''}${STARTERS[kind] || ''}${STARTER_KIDS[kind] ? `>${STARTER_KIDS[kind]}</${kind}>` : '/>'}`;
  const st = await edit([{ op: 'add', parent: parent.path, xml }]);
  if (st) {
    const p = S.nodes.get(parent.path);
    if (p && p.children.length) select(p.children[p.children.length - 1].path);
  }
}

// ---------- edits ----------
async function edit(ops) {
  cancelPendingSourceEdit();
  try {
    const st = await api('POST', '/api/edit', { path: S.path, rev: S.doc.rev, ops });
    apply(st);
    return st;
  } catch (e) {
    if (e.status === 409) { toast('Someone else changed the project; your view is now current. Try again.', true); await refresh(); } else fail(e);
    return null;
  }
}
async function refresh() { apply(await api('GET', `/api/project?path=${encodeURIComponent(S.path)}`)); }

// ---------- pool budget meter ----------
function updatePoolMeter(pool) {
  const meter = $('#pool-meter');
  const fill = $('#pool-fill');
  const label = $('#pool-label');
  if (!meter || !fill || !label) return;
  if (!pool || !pool.max) { meter.hidden = true; return; }
  meter.hidden = false;
  const pct = Math.min(100, Math.round((pool.used / pool.max) * 100));
  fill.style.width = `${pct}%`;
  fill.className = `pool-fill${pct > 85 ? ' crit' : pct >= 65 ? ' warn' : ''}`;
  label.textContent = `${pool.used}/${pool.max} (${pct}%)`;
  meter.title = `Widget pool budget: ${pool.used} of ${pool.max} objects (${pct}%)`;
}

// ---------- preview (with motion ms & RTL split) ----------
function schedulePreview(delay = 120) {
  clearTimeout(schedulePreview.t);
  schedulePreview.t = setTimeout(renderPreview, delay);
}

async function renderPreview() {
  if (!S.path || !S.page) return;
  S.previewAbort?.abort();
  S.previewAbort = null;
  const seq = ++S.previewSeq;
  const pathAtReq = S.path;
  const pageAtReq = S.page;
  const status = $('#stage-status');
  const errs = S.doc.diags.filter((d) => d.level === 'error');
  if (errs.length) {
    status.textContent = `Fix ${errs.length} error${errs.length > 1 ? 's' : ''} to see the screen (Problems tab)`;
    status.className = 'stage-status fault';
    updatePoolMeter(null);
    return;
  }
  status.textContent = 'Rendering…';
  status.className = 'stage-status';
  const ac = new AbortController();
  S.previewAbort = ac;
  try {
    const q = new URLSearchParams({ path: pathAtReq, page: pageAtReq, format: 'json' });
    if (S.lang) q.set('lang', S.lang);
    if (S.motionMs !== null && S.motionMs !== undefined) q.set('ms', String(S.motionMs));
    for (const [k, v] of Object.entries(S.simVars)) q.set(`set.${k}`, String(v));

    const sec = S.rtlSplit ? secondaryLang() : null;
    const reqs = [api('GET', `/api/preview?${q}`, null, { signal: ac.signal })];
    if (sec) {
      const q2 = new URLSearchParams({ path: pathAtReq, page: pageAtReq, format: 'json', lang: sec });
      if (S.motionMs !== null && S.motionMs !== undefined) q2.set('ms', String(S.motionMs));
      for (const [k, v] of Object.entries(S.simVars)) q2.set(`set.${k}`, String(v));
      reqs.push(api('GET', `/api/preview?${q2}`, null, { signal: ac.signal }).catch(() => null));
    }

    const [r, r2] = await Promise.all(reqs);
    if (seq !== S.previewSeq || S.path !== pathAtReq || ac.signal.aborted) return;
    $('#screen').src = `data:image/png;base64,${r.png}`;
    if (r2 && $('#screen-split')) $('#screen-split').src = `data:image/png;base64,${r2.png}`;
    S.rects = r.rects || [];
    if (!Object.keys(S.simVars).length && S.motionMs === null && S.page === pageAtReq) {
      storeThumb(flowThumbKey(pageAtReq), r.png);
    }
    const simCount = Object.keys(S.simVars).length;
    const msTag = S.motionMs !== null ? ` · t=${S.motionMs}ms` : '';
    status.textContent = `${r.page} · ${S.rects.length} objects${msTag}${simCount ? ` · ${simCount} simulated` : ''}${r.pool?.full ? ' · POOL FULL' : ''}`;
    status.className = r.pool?.full ? 'stage-status fault' : 'stage-status';
    updatePoolMeter(r.pool);
    renderOverlay();
    if (S.activeDrawerTab === 'flow') {
      const flowImg = $('#flow')?.querySelector(`.node[data-page="${CSS.escape(pageAtReq)}"] image`);
      if (flowImg) flowImg.setAttribute('href', `data:image/png;base64,${r.png}`);
      else renderFlow();
    }
  } catch (e) {
    if (e?.name === 'AbortError' || ac.signal.aborted || seq !== S.previewSeq) return;
    status.textContent = e.message.split('\n')[0];
    status.className = 'stage-status fault';
  } finally {
    if (S.previewAbort === ac) S.previewAbort = null;
  }
}

// ---------- Interactive Play mode ----------
function playCoords(ev) {
  const rect = $('#screen').getBoundingClientRect();
  const k = scaleK();
  return {
    x: Math.round((ev.clientX - rect.left) / k),
    y: Math.round((ev.clientY - rect.top) / k),
  };
}

function isInsidePanel(x, y) {
  const p = panelOf();
  if (x < 0 || y < 0 || x > p.w || y > p.h) return false;
  if (p.shape === 'round') {
    const cx = p.w / 2, cy = p.h / 2, r = Math.min(p.w, p.h) / 2;
    return (x - cx) ** 2 + (y - cy) ** 2 <= r * r;
  }
  return true;
}

function nodeHasLong(rootNode) {
  if (!rootNode) return false;
  if ((rootNode.children || []).some((c) => c.name === 'on' && c.attrs?.long)) return true;
  if (rootNode.name === 'use' && rootNode.attrs?.part) {
    const pdef = [...S.nodes.values()].find((x) => x.name === 'part-def' && x.attrs?.name === rootNode.attrs.part);
    if (pdef) {
      const hasInDef = (x) => (x.name === 'on' && Boolean(x.attrs?.long)) || (x.children || []).some(hasInDef);
      if (hasInDef(pdef)) return true;
    }
  }
  return false;
}

function hitHasLong(n) {
  for (let cur = n; cur && cur.name !== 'page'; cur = cur.parent) {
    if (nodeHasLong(cur)) return true;
  }
  return false;
}

function findPlayHit(x, y) {
  let topHit = null;
  let dragTarget = null;
  let longTarget = null;
  for (let i = S.rects.length - 1; i >= 0; i--) {
    const r = S.rects[i];
    if (r.type === 'screen' || r.hidden) continue;
    if (x < r.x || x >= r.x + r.w || y < r.y || y >= r.y + r.h) continue;
    if (!topHit) topHit = r;
    if (!dragTarget && (r.type === 'slider' || r.type === 'arc')) dragTarget = r;
    if (!longTarget) {
      const n = S.byLC.get(`${r.line}:${r.col}`);
      if (n && hitHasLong(n)) longTarget = r;
    }
  }
  return { topHit, dragTarget, longTarget };
}

async function handlePlayInteract(x, y, { drag: isDrag = false, event, targetLine, targetCol } = {}) {
  if (!S.path || !S.page) return;
  S.previewAbort?.abort();
  S.previewAbort = null;
  const seq = ++S.previewSeq;
  const pathAtReq = S.path;
  try {
    const payload = {
      path: pathAtReq,
      page: S.page,
      lang: S.lang || undefined,
      set: S.simVars,
      x,
      y,
      history: S.playHistory,
      drag: isDrag,
    };
    if (event !== undefined) payload.event = event;
    if (targetLine !== undefined) payload.targetLine = targetLine;
    if (targetCol !== undefined) payload.targetCol = targetCol;
    const res = await api('POST', '/api/interact', payload);
    if (seq !== S.previewSeq || S.path !== pathAtReq) return;
    if (res.page) S.page = res.page;
    if (res.lang !== undefined) S.lang = res.lang === S.doc?.langs?.[0] ? '' : (res.lang || '');
    if (res.set && typeof res.set === 'object') S.simVars = { ...res.set };
    if (Array.isArray(res.history)) S.playHistory = res.history;
    if (res.png) $('#screen').src = `data:image/png;base64,${res.png}`;
    if (Array.isArray(res.rects)) S.rects = res.rects;
    updatePoolMeter(res.pool);
    const status = $('#stage-status');
    status.textContent = `Play · ${S.page} · (${x}, ${y})${res.hitId ? ` · #${res.hitId}` : ''}`;
    status.className = res.pool?.full ? 'stage-status fault' : 'stage-status';
    renderBar();
    renderStateSim();
    if (S.activeRailTab === 'layers') renderLayers(); else S.dirtyPanes.add('layers');
    if (S.activeDrawerTab === 'flow') renderFlow();
    if (!isDrag) {
      if (Array.isArray(res.triggered) && res.triggered.length) {
        toast(`Triggered: ${res.triggered.join(' ; ')}`);
      } else if (typeof res.triggered === 'string' && res.triggered) {
        toast(`Triggered: ${res.triggered}`);
      }
    }
    if (S.rtlSplit && secondaryLang()) {
      const q2 = new URLSearchParams({ path: pathAtReq, page: S.page, format: 'json', lang: secondaryLang() });
      for (const [kk, vv] of Object.entries(S.simVars)) q2.set(`set.${kk}`, String(vv));
      api('GET', `/api/preview?${q2}`).then((r2) => {
        if (seq !== S.previewSeq || S.path !== pathAtReq) return;
        if (r2?.png && $('#screen-split')) $('#screen-split').src = `data:image/png;base64,${r2.png}`;
      }).catch(() => {});
    }
  } catch (e) {
    if (seq !== S.previewSeq || S.path !== pathAtReq) return;
    fail(e);
  }
}

// ---------- Overlay, 8-point resize handles & smart guides ----------
const HANDLES = ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w'];

function renderOverlay() {
  const ovEl = $('#overlay');
  if (S.playMode) {
    ovEl.replaceChildren();
    return;
  }
  const boxes = [];
  // Smallest last, so nested widgets sit on top of their containers
  const rects = S.rects.filter((r) => r.type !== 'screen' && !r.hidden).sort((a, b) => b.w * b.h - a.w * a.h);
  const seen = new Set();
  const multi = S.selMulti.size > 1;
  for (const r of rects) {
    const n = S.byLC.get(`${r.line}:${r.col}`);
    if (!n || seen.has(n.path) || inPartDef(n)) continue;
    seen.add(n.path);
    const isSel = S.selMulti.has(n.path) || n.path === S.sel;
    const b = el('div', {
      class: `box${isSel ? ' sel' : ''}${isSel && multi ? ' multi' : ''}`,
      'data-path': n.path,
      'data-tag': n.attrs.id || n.name,
    });
    Object.assign(b.style, { left: `${r.x}px`, top: `${r.y}px`, width: `${r.w}px`, height: `${r.h}px` });
    if (isSel && !multi && n.path === S.sel) {
      for (const h of HANDLES) b.append(el('div', { class: `handle h-${h}`, 'data-handle': h }));
    }
    boxes.push(b);
  }
  ovEl.replaceChildren(...boxes);
}

const rectOf = (path) => {
  const n = S.nodes.get(path);
  return n && S.rects.find((r) => r.line === n.line && r.col === n.col);
};

// ---------- selection, drag, resize, smart guides, keys ----------
function select(path, { additive = false } = {}) {
  if (!path) {
    S.sel = null;
    S.selMulti.clear();
  } else if (additive) {
    if (S.selMulti.has(path)) {
      S.selMulti.delete(path);
      S.sel = S.selMulti.size ? [...S.selMulti][S.selMulti.size - 1] : null;
    } else {
      S.selMulti.add(path);
      S.sel = path;
    }
  } else {
    S.sel = path;
    S.selMulti = new Set([path]);
  }
  const n = S.sel && S.nodes.get(S.sel);
  if (n) {
    const p = pageOf(n);
    if (p && p.attrs.name !== S.page) { S.page = p.attrs.name; renderBar(); schedulePreview(); }
  }
  renderOverlay();
  if (S.activeRailTab === 'layers') {
    renderLayers();
    const row = S.sel && $('#layers')?.querySelector(`.layer-row[data-path="${CSS.escape(S.sel)}"]`);
    row?.scrollIntoView({ block: 'nearest' });
  } else {
    S.dirtyPanes.add('layers');
  }
  renderInspector();
}

function clearGuides() {
  for (const g of $('#overlay').querySelectorAll('.guide-v, .guide-h')) g.remove();
}

function showGuides(xs, ys) {
  clearGuides();
  const ovEl = $('#overlay');
  for (const x of xs) {
    const g = el('div', { class: 'guide-v' });
    g.style.left = `${x}px`;
    ovEl.append(g);
  }
  for (const y of ys) {
    const g = el('div', { class: 'guide-h' });
    g.style.top = `${y}px`;
    ovEl.append(g);
  }
}

function collectGuideTargets(excludePath) {
  const p = panelOf();
  const vx = [p.w / 2];
  const hy = [p.h / 2];
  for (const b of $('#overlay').querySelectorAll('.box')) {
    if (b.dataset.path === excludePath) continue;
    const x = parseFloat(b.style.left), y = parseFloat(b.style.top);
    const w = parseFloat(b.style.width), h = parseFloat(b.style.height);
    if (Number.isNaN(x) || Number.isNaN(y)) continue;
    vx.push(x, x + w / 2, x + w);
    hy.push(y, y + h / 2, y + h);
  }
  return { vx, hy };
}

function parentContentOrigin(n) {
  const p = n?.parent;
  const pan = panelOf();
  if (!p) return { ox: 0, oy: 0, iw: pan.w, ih: pan.h, pad: 0 };
  const pad = Number(p.attrs?.pad) || 0;
  if (p.name === 'page') {
    return { ox: pad, oy: pad, iw: Math.max(0, pan.w - pad * 2), ih: Math.max(0, pan.h - pad * 2), pad };
  }
  const pr = rectOf(p.path);
  if (pr) {
    return { ox: pr.x + pad, oy: pr.y + pad, iw: Math.max(0, pr.w - pad * 2), ih: Math.max(0, pr.h - pad * 2), pad };
  }
  return { ox: pad, oy: pad, iw: Math.max(0, pan.w - pad * 2), ih: Math.max(0, pan.h - pad * 2), pad };
}

let drag = null;
let resize = null;
let playDrag = null;

function clearPlayHold(cur) {
  if (cur?.longTimer) {
    clearTimeout(cur.longTimer);
    cur.longTimer = null;
  }
}

function flushPlayDrag() {
  const cur = playDrag;
  if (!cur || cur.inFlight || !cur.pending) return;
  const pt = cur.pending;
  cur.pending = null;
  cur.inFlight = true;
  cur.lastX = pt.x;
  cur.lastY = pt.y;
  handlePlayInteract(pt.x, pt.y, { drag: true, targetLine: cur.targetLine, targetCol: cur.targetCol }).finally(() => {
    if (playDrag !== cur) return;
    cur.inFlight = false;
    if (cur.pending) flushPlayDrag();
    else if (cur.released) playDrag = null;
  });
}

$('#overlay').addEventListener('pointerdown', (ev) => {
  if (S.playMode) {
    const pt = playCoords(ev);
    if (!isInsidePanel(pt.x, pt.y)) return;
    const { dragTarget, longTarget } = findPlayHit(pt.x, pt.y);
    const deferForLong = Boolean(longTarget && !dragTarget);
    const cur = {
      pointerId: ev.pointerId,
      x0: pt.x,
      y0: pt.y,
      lastX: pt.x,
      lastY: pt.y,
      targetLine: dragTarget ? dragTarget.line : undefined,
      targetCol: dragTarget ? dragTarget.col : undefined,
      canDrag: Boolean(dragTarget || !S.rects.length),
      deferTap: deferForLong,
      longFired: false,
      movedFar: false,
      longTimer: null,
      inFlight: false,
      pending: null,
      released: false,
    };
    playDrag = cur;
    try { $('#overlay').setPointerCapture(ev.pointerId); } catch { /* ignore */ }
    if (longTarget) {
      cur.longTimer = setTimeout(() => {
        cur.longTimer = null;
        if (playDrag !== cur || cur.released || cur.movedFar) return;
        cur.longFired = true;
        cur.inFlight = true;
        handlePlayInteract(cur.x0, cur.y0, { event: 'long', targetLine: longTarget.line, targetCol: longTarget.col }).finally(() => {
          if (playDrag !== cur) return;
          cur.inFlight = false;
          if (cur.released) playDrag = null;
        });
      }, 500);
    }
    if (!deferForLong) {
      cur.inFlight = true;
      handlePlayInteract(pt.x, pt.y, { drag: false, targetLine: cur.targetLine, targetCol: cur.targetCol }).finally(() => {
        if (playDrag !== cur) return;
        cur.inFlight = false;
        if (cur.pending) flushPlayDrag();
        else if (cur.released && !cur.longTimer) playDrag = null;
      });
    }
    return;
  }
  const h = ev.target.closest('.handle');
  if (h) {
    const b = h.closest('.box');
    if (!b) return;
    ev.stopPropagation();
    resize = {
      path: b.dataset.path,
      dir: h.dataset.handle,
      x0: ev.clientX,
      y0: ev.clientY,
      moved: false,
      box: b,
      left: parseFloat(b.style.left),
      top: parseFloat(b.style.top),
      width: parseFloat(b.style.width),
      height: parseFloat(b.style.height),
    };
    h.setPointerCapture(ev.pointerId);
    return;
  }
  const b0 = ev.target.closest('.box');
  if (!b0) { select(null); return; }
  const path = b0.dataset.path;
  if (ev.shiftKey) { select(path, { additive: true }); return; }
  if (path !== S.sel || S.selMulti.size > 1) select(path);
  const b = $('#overlay').querySelector(`.box[data-path="${CSS.escape(path)}"]`) || b0;
  drag = {
    path,
    x0: ev.clientX,
    y0: ev.clientY,
    moved: false,
    box: b,
    left: parseFloat(b.style.left),
    top: parseFloat(b.style.top),
    width: parseFloat(b.style.width),
    height: parseFloat(b.style.height),
    guides: collectGuideTargets(path),
    snappedDx: 0,
    snappedDy: 0,
  };
  try { b.setPointerCapture(ev.pointerId); } catch { /* ignore */ }
});

$('#overlay').addEventListener('pointermove', (ev) => {
  if (S.playMode && playDrag) {
    const pt = playCoords(ev);
    if (Math.hypot(pt.x - playDrag.x0, pt.y - playDrag.y0) >= 6) {
      playDrag.movedFar = true;
      clearPlayHold(playDrag);
    }
    if (playDrag.canDrag && (Math.abs(pt.x - playDrag.lastX) >= 4 || Math.abs(pt.y - playDrag.lastY) >= 4)) {
      playDrag.pending = pt;
      flushPlayDrag();
    }
    return;
  }
  const k = scaleK();
  if (resize) {
    if (!resize.moved) {
      if (Math.hypot(ev.clientX - resize.x0, ev.clientY - resize.y0) < 2) return;
      resize.moved = true;
    }
    const dx = Math.round((ev.clientX - resize.x0) / k);
    const dy = Math.round((ev.clientY - resize.y0) / k);
    let { left, top, width, height } = resize;
    if (resize.dir.includes('e')) width = Math.max(8, resize.width + dx);
    if (resize.dir.includes('s')) height = Math.max(8, resize.height + dy);
    if (resize.dir.includes('w')) {
      const nw = Math.max(8, resize.width - dx);
      left = resize.left + (resize.width - nw);
      width = nw;
    }
    if (resize.dir.includes('n')) {
      const nh = Math.max(8, resize.height - dy);
      top = resize.top + (resize.height - nh);
      height = nh;
    }
    Object.assign(resize.box.style, { left: `${left}px`, top: `${top}px`, width: `${width}px`, height: `${height}px` });
    resize.cur = { left, top, width, height };
    return;
  }
  if (!drag) return;
  if (!drag.moved) {
    if (Math.hypot(ev.clientX - drag.x0, ev.clientY - drag.y0) < 2) return;
    drag.moved = true;
  }
  let nx = drag.left + (ev.clientX - drag.x0) / k;
  let ny = drag.top + (ev.clientY - drag.y0) / k;
  const hitV = [];
  const hitH = [];
  const TOL = 4;
  // Snap X (left, center, right)
  for (const offset of [0, drag.width / 2, drag.width]) {
    const best = drag.guides.vx.find((g) => Math.abs((nx + offset) - g) <= TOL);
    if (best !== undefined) { nx = best - offset; hitV.push(best); break; }
  }
  // Snap Y (top, center, bottom)
  for (const offset of [0, drag.height / 2, drag.height]) {
    const best = drag.guides.hy.find((g) => Math.abs((ny + offset) - g) <= TOL);
    if (best !== undefined) { ny = best - offset; hitH.push(best); break; }
  }
  drag.box.style.left = `${nx}px`;
  drag.box.style.top = `${ny}px`;
  drag.snappedDx = Math.round(nx - drag.left);
  drag.snappedDy = Math.round(ny - drag.top);
  showGuides(hitV, hitH);
});

$('#overlay').addEventListener('pointerup', () => {
  if (playDrag) {
    const cur = playDrag;
    clearPlayHold(cur);
    if (cur.deferTap && !cur.longFired && !cur.movedFar) {
      playDrag = null;
      handlePlayInteract(cur.x0, cur.y0, { drag: false });
      return;
    }
    if (cur.inFlight && cur.pending) cur.released = true;
    else playDrag = null;
    return;
  }
  if (resize) {
    const r = resize;
    resize = null;
    if (!r.cur) return;
    const n = S.nodes.get(r.path);
    if (!n) return;
    const ops = [];
    const hasHoriz = r.dir.includes('e') || r.dir.includes('w');
    const hasVert = r.dir.includes('n') || r.dir.includes('s');
    const newW = Math.max(8, snap(Math.round(r.cur.width)));
    const newH = Math.max(8, snap(Math.round(r.cur.height)));
    if (hasHoriz && newW !== Math.round(r.width)) ops.push({ op: 'set', node: r.path, attr: 'w', value: newW });
    if (hasVert && newH !== Math.round(r.height)) ops.push({ op: 'set', node: r.path, attr: 'h', value: newH });
    const inFlow = Boolean(n.parent && (n.parent.attrs.flow === 'row' || n.parent.attrs.flow === 'column'));
    if (!inFlow) {
      const { ox, oy } = parentContentOrigin(n);
      const dx = Math.round(r.cur.left - r.left);
      const dy = Math.round(r.cur.top - r.top);
      if (dx && n.attrs.x !== 'center') {
        const curX = n.attrs.x === undefined ? (n.attrs.align ? 0 : Math.round(r.left - ox)) : Number(n.attrs.x);
        if (!Number.isNaN(curX)) ops.push({ op: 'set', node: r.path, attr: 'x', value: snap(curX + dx) });
      }
      if (dy && n.attrs.y !== 'center') {
        const curY = n.attrs.y === undefined ? (n.attrs.align ? 0 : Math.round(r.top - oy)) : Number(n.attrs.y);
        if (!Number.isNaN(curY)) ops.push({ op: 'set', node: r.path, attr: 'y', value: snap(curY + dy) });
      }
    }
    if (ops.length) edit(ops); else renderOverlay();
    return;
  }
  if (!drag) return;
  clearGuides();
  const { path, snappedDx, snappedDy } = drag;
  drag = null;
  if (snappedDx || snappedDy) moveBy(path, snappedDx, snappedDy);
});

$('#overlay').addEventListener('pointercancel', () => {
  if (playDrag) { clearPlayHold(playDrag); playDrag = null; return; }
  if (resize) { resize = null; renderOverlay(); }
  if (drag) { drag = null; clearGuides(); renderOverlay(); }
});

function moveBy(path, dx, dy) {
  const n = S.nodes.get(path);
  if (!n) return;
  if (n.parent && n.parent.attrs.flow && n.parent.attrs.flow !== 'none') { toast(`It is laid out by its parent's flow; reorder it or set flow="none"`, true); renderOverlay(); return; }
  const { ox, oy } = parentContentOrigin(n);
  const r0 = rectOf(path);
  const ops = [];
  const axis = (a, d, origin, screenCoord) => {
    if (!d) return;
    const v = n.attrs[a];
    if (v === 'center') { if (Math.abs(d) > 6) toast(`${a} is "center"; type a number in the inspector to move it that way`); return; }
    const fallback = n.attrs.align ? 0 : (screenCoord !== undefined ? Math.round(screenCoord - origin) : 0);
    const cur = v === undefined ? fallback : Number(v);
    if (Number.isNaN(cur)) return;
    const next = snap(cur + d);
    if (next !== cur) ops.push({ op: 'set', node: path, attr: a, value: next });
  };
  axis('x', dx, ox, r0?.x);
  axis('y', dy, oy, r0?.y);
  if (ops.length) edit(ops); else renderOverlay();
}

$('#layers')?.addEventListener('keydown', (ev) => {
  if (ev.key !== 'ArrowUp' && ev.key !== 'ArrowDown') return;
  const rows = [...$('#layers').querySelectorAll('.layer-row')];
  const idx = rows.indexOf(document.activeElement);
  if (idx < 0) return;
  ev.preventDefault();
  const next = ev.key === 'ArrowDown' ? Math.min(rows.length - 1, idx + 1) : Math.max(0, idx - 1);
  rows[next]?.focus();
});

document.addEventListener('keydown', (ev) => {
  if ($('#ask')?.open || $('#settings-dlg')?.open) return;
  const typing = ev.target.matches('input, textarea, select, [contenteditable="true"]');
  const mod = ev.metaKey || ev.ctrlKey;
  if (mod && ev.key.toLowerCase() === 's') { ev.preventDefault(); save(); return; }
  if (typing) return;
  if (mod && ev.key.toLowerCase() === 'z') { ev.preventDefault(); (ev.shiftKey ? redo : undo)(); return; }
  if (S.playMode) return;
  if (!S.sel && !S.selMulti.size) return;
  if (ev.target.closest('#layers')) {
    if (ev.key === 'Escape') select(null);
    return;
  }
  if (ev.target.closest('[role="tablist"], #action-history, #history, #problems, #flow')) {
    if (ev.key === 'Escape') select(null);
    return;
  }
  const step = S.grid ? S.gridSize * (ev.shiftKey ? 2 : 1) : ev.shiftKey ? 10 : 1;
  const k = { ArrowLeft: [-step, 0], ArrowRight: [step, 0], ArrowUp: [0, -step], ArrowDown: [0, step] }[ev.key];
  if (k && S.sel) { ev.preventDefault(); moveBy(S.sel, k[0], k[1]); return; }
  if (ev.key === 'Delete' || ev.key === 'Backspace') { ev.preventDefault(); removeSel(); }
  if (ev.key === 'Escape') select(null);
});

async function removeSel() {
  const paths = S.selMulti.size ? [...S.selMulti] : (S.sel ? [S.sel] : []);
  const removable = paths.filter((p) => {
    const n = S.nodes.get(p);
    return n && n.name !== 'oe-project';
  });
  if (!removable.length) return;
  // Remove deepest / highest-index paths first so earlier sibling paths stay valid
  removable.sort((a, b) => b.localeCompare(a, undefined, { numeric: true }));
  S.sel = null;
  S.selMulti.clear();
  await edit(removable.map((node) => ({ op: 'remove', node })));
}

// ---------- inspector (with Quick Align, Color Swatches & expr/$tok pills, Multi-Select) ----------
const COLOR_ATTRS = new Set(['bg', 'bg2', 'bg-grad', 'color', 'border', 'border-color', 'track', 'fill', 'text-color', 'line-color', 'arc-color', 'image-recolor']);
function isExactHexColor(v) {
  const s = String(v || '').trim();
  return /^#([0-9a-f]{3}|[0-9a-f]{6})$/i.test(s);
}
function isColorAttr(k, v) {
  const base = k.split('.').find((b) => S.schema?.look?.[b]) || k;
  if (S.schema?.look?.[base]?.type === 'color') return true;
  if (typeof v === 'string' && v.trim().startsWith('#')) return true;
  if (k === 'border') return false;
  return COLOR_ATTRS.has(k);
}
function toHex6(v) {
  const s = String(v || '').trim();
  if (/^#[0-9a-f]{6}$/i.test(s)) return s;
  const m = /^#([0-9a-f])([0-9a-f])([0-9a-f])$/i.exec(s);
  if (m) return `#${m[1]}${m[1]}${m[2]}${m[2]}${m[3]}${m[3]}`;
  return '#000000';
}

function quickAlignOps(nodes, where) {
  const ops = [];
  for (const n of nodes) {
    const r = rectOf(n.path);
    const { ox, oy, iw, ih } = parentContentOrigin(n);
    const w = r ? r.w : Number(n.attrs.w) || 0;
    const h = r ? r.h : Number(n.attrs.h) || 0;
    const map = {
      left: { attr: 'x', value: '0' },
      centerH: { attr: 'x', value: 'center' },
      right: { attr: 'x', value: String(Math.max(0, Math.round(iw - w))) },
      top: { attr: 'y', value: '0' },
      centerV: { attr: 'y', value: 'center' },
      bottom: { attr: 'y', value: String(Math.max(0, Math.round(ih - h))) },
    };
    const op = map[where];
    if (!op) continue;
    if ('align' in n.attrs) {
      ops.push({ op: 'set', node: n.path, attr: 'align', value: null });
      if (op.attr === 'x' && n.attrs.y === undefined && r) {
        ops.push({ op: 'set', node: n.path, attr: 'y', value: String(Math.max(0, Math.round(r.y - oy))) });
      } else if (op.attr === 'y' && n.attrs.x === undefined && r) {
        ops.push({ op: 'set', node: n.path, attr: 'x', value: String(Math.max(0, Math.round(r.x - ox))) });
      }
    }
    ops.push({ op: 'set', node: n.path, attr: op.attr, value: op.value });
  }
  return ops;
}

function attrNames(n) {
  const sc = S.schema;
  const w = sc.widgets[n.name], sub = sc.sub[n.name], pr = sc.project[n.name];
  const names = new Set([...Object.keys(w ? { ...sc.common, ...w.attrs } : sub ? sub.attrs : pr ? pr.attrs : {})]);
  if (w?.link) names.add('link');
  if (w || n.name === 'page' || n.name === 'look' || sub?.container) for (const p of Object.keys(sc.look)) names.add(p);
  return [...names];
}

function makeAlignBar(nodes) {
  const go = (where) => { const ops = quickAlignOps(nodes, where); if (ops.length) edit(ops); };
  return el('div', { class: 'align-bar', role: 'group', 'aria-label': 'Quick align' },
    el('button', { type: 'button', title: 'Align left (x=0)', onclick: () => go('left') }, '⇤ L'),
    el('button', { type: 'button', title: 'Align center horizontally (x=center)', onclick: () => go('centerH') }, '↔ C'),
    el('button', { type: 'button', title: 'Align right', onclick: () => go('right') }, 'R ⇥'),
    el('button', { type: 'button', title: 'Align top (y=0)', onclick: () => go('top') }, '⤒ T'),
    el('button', { type: 'button', title: 'Align middle vertically (y=center)', onclick: () => go('centerV') }, '↕ M'),
    el('button', { type: 'button', title: 'Align bottom', onclick: () => go('bottom') }, 'B ⤓'),
  );
}

function makeSymbolPicker(n) {
  const syms = S.schema?.symbols;
  if (!syms) return null;
  const cur = n.attrs.name || '';
  const filter = el('input', { type: 'search', class: 'sym-filter', placeholder: 'Filter 75 symbols (wifi, sparkles, heart…)', 'aria-label': 'Filter symbols' });
  const list = el('div', { class: 'sym-list' });
  const render = () => {
    const q = filter.value.trim().toLowerCase();
    const groups = new Map();
    for (const [k, info] of Object.entries(syms)) {
      if (q && !k.includes(q) && !info.group.toLowerCase().includes(q) && !info.oe.toLowerCase().includes(q)) continue;
      if (!groups.has(info.group)) groups.set(info.group, []);
      groups.get(info.group).push([k, info]);
    }
    if (!groups.size) {
      list.replaceChildren(el('div', { class: 'layers-empty' }, `No symbols matching "${q}".`));
      return;
    }
    const sections = [];
    for (const [g, entries] of groups) {
      sections.push(el('div', { class: 'sym-group' },
        el('div', { class: 'sym-group-hdr' }, g, el('span', {}, String(entries.length))),
        el('div', { class: 'sym-grid' }, ...entries.map(([k, info]) => el('button', {
          type: 'button',
          class: `sym-btn${k === cur ? ' active' : ''}`,
          title: `${info.oe}${info.lv ? ` / ${info.lv}` : ' (OE native only)'} · U+${info.cp.toString(16).toUpperCase().padStart(4, '0')}`,
          onclick: () => edit([{ op: 'set', node: n.path, attr: 'name', value: k }]),
        },
          el('span', { class: 'sym-name' }, k),
          el('span', { class: 'sym-badges' },
            el('span', { class: 'sym-badge oe' }, 'OE'),
            info.lv ? el('span', { class: 'sym-badge lv' }, 'LV') : null,
          ),
        ))),
      ));
    }
    list.replaceChildren(...sections);
  };
  filter.addEventListener('input', render);
  render();
  return el('div', { class: 'sym-picker' },
    el('div', { class: 'sym-picker-hdr' }, 'Phosphor Fill Symbols (75 OE · 62 LV)'),
    filter,
    list,
  );
}

function renderInspector() {
  const box = $('#inspector');
  if (S.selMulti.size > 1) {
    box.className = '';
    const nodes = [...S.selMulti].map((p) => S.nodes.get(p)).filter(Boolean);
    box.replaceChildren(
      el('div', { class: 'node-head' }, el('div', { class: 'node-title' }, `${nodes.length} widgets selected`)),
      el('div', { class: 'node-sub' }, nodes.map((n) => n.attrs.id || `<${n.name}>`).join(', ')),
      el('div', { class: 'node-actions' },
        el('button', { type: 'button', class: 'ghost danger', onclick: removeSel }, `Delete ${nodes.length}`),
        el('button', { type: 'button', class: 'ghost', onclick: () => select(null) }, 'Clear'),
      ),
      makeAlignBar(nodes),
    );
    return;
  }

  const n = S.sel && S.nodes.get(S.sel);
  if (!n) {
    box.className = 'empty';
    box.textContent = 'Nothing selected. Click a widget on the screen, a layer on the left, or a page in the flow.';
    return;
  }
  box.className = '';
  const desc = S.schema.widgets[n.name]?.desc || (S.schema.sub[n.name] && `inside <${S.schema.sub[n.name].parents}>`) || '';
  const isWidget = Boolean(S.schema.widgets[n.name]);
  const inFlow = Boolean(n.parent && n.parent.attrs.flow && n.parent.attrs.flow !== 'none');
  const alignBar = (isWidget && !inFlow) ? makeAlignBar([n]) : null;

  const rows = Object.entries(n.attrs).map(([k, v]) => {
    const input = el('input', { type: 'text', value: v, 'aria-label': k });
    const commit = () => { if (input.value !== v) edit([{ op: 'set', node: n.path, attr: k, value: input.value === '' ? null : input.value }]); };
    input.addEventListener('change', commit);
    input.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') input.blur(); });
    let field = input;
    if (isColorAttr(k, v)) {
      const trimmed = String(v || '').trim();
      if (isExactHexColor(trimmed)) {
        const swatch = el('input', { type: 'color', value: toHex6(trimmed), 'aria-label': `${k} color picker` });
        swatch.addEventListener('change', () => {
          input.value = swatch.value;
          edit([{ op: 'set', node: n.path, attr: k, value: swatch.value }]);
        });
        field = el('div', { class: 'color-field' }, swatch, input);
      } else if (trimmed.startsWith('$')) {
        field = el('div', { class: 'color-field' }, el('span', { class: 'token-pill tok', title: 'Design token reference' }, '$tok'), input);
      } else if (trimmed.includes('{')) {
        field = el('div', { class: 'color-field' }, el('span', { class: 'token-pill', title: 'Dynamic expression' }, 'expr'), input);
      }
    }
    return [
      el('label', { title: k }, k),
      field,
      el('button', { type: 'button', class: 'x', title: `Remove ${k}`, onclick: () => edit([{ op: 'set', node: n.path, attr: k, value: null }]) }, '×'),
    ];
  });

  const listId = 'attr-names';
  const add = el('input', { placeholder: 'attribute=value', list: listId, 'aria-label': 'Add attribute' });
  const addGo = () => {
    const m = /^\s*([A-Za-z_][\w.-]*)\s*=\s*(.*)$/.exec(add.value);
    if (!m) { toast('Write name=value, for example bg=#203040', true); return; }
    edit([{ op: 'set', node: n.path, attr: m[1], value: m[2] }]);
  };
  add.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') addGo(); });
  const diags = S.doc.diags.filter((d) => {
    const hit = [...S.nodes.values()].filter((x) => x.line <= d.line).sort((a, b) => b.line - a.line || b.col - a.col)[0];
    return hit && hit.path === n.path;
  });
  box.replaceChildren(...[
    el('div', { class: 'node-head' }, el('div', { class: 'node-title' }, n.attrs.id || n.attrs.name || `<${n.name}>`)),
    el('div', { class: 'node-sub' }, `<${n.name}> · line ${n.line}${desc ? ` · ${desc}` : ''}`),
    el('div', { class: 'node-actions' },
      n.parent ? el('button', { type: 'button', class: 'ghost', onclick: () => select(n.parent.path) }, 'Select parent') : null,
      n.name !== 'oe-project' ? el('button', { type: 'button', class: 'ghost danger', onclick: removeSel }, 'Delete') : null,
    ),
    alignBar,
    el('div', { class: 'attrs' }, rows.flat()),
    n.name === 'symbol' ? makeSymbolPicker(n) : null,
    el('div', { class: 'add-attr' }, add, el('button', { type: 'button', class: 'ghost', onclick: addGo }, 'Add')),
    el('datalist', { id: listId }, attrNames(n).filter((a) => !(a in n.attrs)).map((a) => el('option', { value: `${a}=` }))),
    diags.length ? el('ul', { class: 'node-diags' }, diags.map((d) => el('li', {}, `${d.level}: ${d.msg}`))) : null,
  ].filter(Boolean));
}

// ---------- State Variables Simulator ----------
function collectStateVars() {
  const byName = new Map();
  for (const n of S.nodes.values()) {
    if ((n.name === 'state-var' || n.name === 'var') && n.attrs.name) {
      byName.set(n.attrs.name, {
        name: n.attrs.name,
        type: n.attrs.type || 'int',
        def: n.attrs.v ?? n.attrs.default ?? '',
        min: n.attrs.min !== undefined ? Number(n.attrs.min) : 0,
        max: n.attrs.max !== undefined ? Number(n.attrs.max) : 100,
      });
    }
  }
  for (const [name, info] of Object.entries(S.doc?.vars || {})) {
    if (!byName.has(name)) {
      if (info && typeof info === 'object') {
        byName.set(name, {
          name,
          type: info.type || 'int',
          def: info.init ?? '',
          min: info.min !== undefined ? Number(info.min) : 0,
          max: info.max !== undefined ? Number(info.max) : 100,
        });
      } else {
        byName.set(name, { name, type: String(info || 'int'), def: '', min: 0, max: 100 });
      }
    }
  }
  return [...byName.values()];
}

function renderStateSim() {
  const box = $('#state-sim');
  const badge = $('#state-sim-count');
  if (!box) return;
  const vars = collectStateVars();
  const activeCount = Object.keys(S.simVars).length;
  if (badge) {
    badge.hidden = !activeCount;
    badge.textContent = `${activeCount} active`;
  }
  if (!vars.length) {
    box.replaceChildren(el('div', { class: 'sim-empty' }, 'No state variables declared (<state-var>).'));
    return;
  }
  const rows = vars.map((v) => {
    const overridden = Object.prototype.hasOwnProperty.call(S.simVars, v.name);
    const cur = overridden ? S.simVars[v.name] : v.def;
    const setVal = (val) => {
      S.simVars[v.name] = val;
      renderStateSim();
      schedulePreview();
    };
    let ctrl;
    if (v.type === 'bool') {
      const checked = cur === '1' || cur === 'true' || cur === true;
      const cb = el('input', { type: 'checkbox', 'aria-label': v.name });
      cb.checked = checked;
      cb.addEventListener('change', () => setVal(cb.checked ? '1' : '0'));
      ctrl = el('div', { class: 'sim-ctrl' }, cb, el('span', { class: 'sim-type' }, checked ? 'true (1)' : 'false (0)'));
    } else if (v.type === 'int' || v.type === 'float') {
      const num = cur !== '' && !Number.isNaN(Number(cur)) ? Number(cur) : v.min;
      const step = v.type === 'float' ? '0.1' : '1';
      const range = el('input', { type: 'range', min: String(v.min), max: String(v.max), step, value: String(num), 'aria-label': `${v.name} slider` });
      const numIn = el('input', { type: 'number', min: String(v.min), max: String(v.max), step, value: String(num), 'aria-label': `${v.name} value` });
      range.addEventListener('input', () => { numIn.value = range.value; S.simVars[v.name] = range.value; if (badge) { badge.hidden = false; badge.textContent = `${Object.keys(S.simVars).length} active`; } schedulePreview(); });
      range.addEventListener('change', () => setVal(range.value));
      numIn.addEventListener('change', () => setVal(numIn.value));
      ctrl = el('div', { class: 'sim-ctrl' }, range, numIn);
    } else if (v.type === 'color') {
      const picker = el('input', { type: 'color', value: toHex6(cur), 'aria-label': `${v.name} color` });
      const txt = el('input', { type: 'text', value: String(cur), 'aria-label': `${v.name} hex` });
      picker.addEventListener('change', () => setVal(picker.value));
      txt.addEventListener('change', () => setVal(txt.value));
      ctrl = el('div', { class: 'sim-ctrl color-field' }, picker, txt);
    } else {
      const txt = el('input', { type: 'text', value: String(cur), placeholder: String(v.def || 'value'), 'aria-label': v.name });
      txt.addEventListener('change', () => setVal(txt.value));
      ctrl = el('div', { class: 'sim-ctrl' }, txt);
    }
    return el('div', { class: `sim-row${overridden ? ' overridden' : ''}` },
      el('div', { class: 'sim-row-head' }, el('span', { class: 'sim-name' }, v.name), el('span', { class: 'sim-type' }, v.type)),
      ctrl,
    );
  });
  if (activeCount) {
    rows.push(el('button', {
      type: 'button',
      class: 'ghost sim-reset',
      onclick: () => { S.simVars = {}; renderStateSim(); schedulePreview(); },
    }, 'Reset overrides'));
  }
  box.replaceChildren(...rows);
}

// ---------- flow ----------
function flowEdges() {
  const edges = [];
  for (const n of S.nodes.values()) {
    if (n.name !== 'on') continue;
    const from = pageOf(n)?.attrs.name;
    for (const [ev, acts] of Object.entries(n.attrs)) {
      for (const a of acts.split(';')) {
        const m = /^\s*go:([A-Za-z_]\w*)(?:\s+([a-z-]+))?(?:\s+(\d+))?/.exec(a);
        if (m && from) edges.push({ from, to: m[1], label: `${ev} · ${m[2] || 'none'}${m[3] ? ` ${m[3]}` : ''}` });
      }
    }
  }
  return edges;
}
function nodeSig(n) {
  if (!n) return '';
  const attrs = Object.entries(n.attrs || {}).map(([k, v]) => `${k}=${v}`).join('\x1f');
  const kids = (n.children || []).map(nodeSig).join('\x1e');
  return `${n.name}\x1d${attrs}\x1c${kids}`;
}

function flowThumbKey(page) {
  const p = panelOf();
  const root = S.nodes.get('');
  const shared = root
    ? (root.children || []).filter((c) => c.name !== 'page').map(nodeSig).join('\x1b')
    : '';
  const pn = pageNode(page);
  return `${page}|${S.lang}|${p.w}x${p.h}:${p.shape}|${shared}|${nodeSig(pn)}`;
}

function storeThumb(key, png) {
  if (S.thumbs.has(key)) S.thumbs.delete(key);
  S.thumbs.set(key, png);
  while (S.thumbs.size > 64) {
    const oldest = S.thumbs.keys().next().value;
    S.thumbs.delete(oldest);
  }
}

async function thumb(page) {
  const key = flowThumbKey(page);
  if (S.thumbs.has(key)) return S.thumbs.get(key);
  const pathAtReq = S.path;
  const q = new URLSearchParams({ path: pathAtReq, page, format: 'json', ms: '300' });
  if (S.lang) q.set('lang', S.lang);
  try {
    const r = await api('GET', `/api/preview?${q}`);
    if (S.path !== pathAtReq || flowThumbKey(page) !== key) return null;
    storeThumb(key, r.png);
    return r.png;
  } catch { return null; }
}

function scheduleFlowThumbs(missing, pathAtRender) {
  clearTimeout(scheduleFlowThumbs.t);
  if (!missing.length) return;
  scheduleFlowThumbs.t = setTimeout(async () => {
    for (const { page, img } of missing) {
      if (S.path !== pathAtRender || S.activeDrawerTab !== 'flow') return;
      const png = await thumb(page);
      if (png && S.path === pathAtRender && img.isConnected) {
        img.setAttribute('href', `data:image/png;base64,${png}`);
      }
    }
  }, 180);
}

function renderFlow() {
  const g = $('#flow');
  if (!S.doc) return;
  const pages = S.doc.pages;
  if (!pages.length) { g.replaceChildren(); return; }
  const W = g.clientWidth || 800, H = Math.max(g.clientHeight || 180, 160);
  g.setAttribute('viewBox', `0 0 ${W} ${H}`);
  const panel = panelOf();
  const isRound = panel.shape === 'round';
  const maxH = Math.max(48, Math.min(96, H - 52));
  const maxW = Math.max(56, Math.min(136, (W / Math.max(1, pages.length)) - 32));
  let nw, nh;
  if (isRound) {
    nw = nh = Math.min(maxH, maxW);
  } else {
    const ar = Math.max(0.25, Math.min(4, (panel.w || 466) / Math.max(1, panel.h || 466)));
    nh = maxH;
    nw = nh * ar;
    if (nw > maxW) { nw = maxW; nh = nw / ar; }
  }
  const rx = nw / 2, ry = nh / 2;
  const pos = {};
  pages.forEach((p, i) => { pos[p] = { x: ((i + 0.5) * W) / pages.length, y: H / 2 - 8 }; });
  const kids = [svg('defs')];
  const edges = flowEdges();
  const pairN = {};
  edges.forEach((e, i) => {
    const a = pos[e.from], b = pos[e.to];
    if (!a || !b) return;
    const k = `${e.from}>${e.to}`;
    const nth = (pairN[k] = (pairN[k] ?? -1) + 1);
    const bend = (a.x < b.x ? -1 : 1) * (ry + 14 + nth * 22);
    const d = `M ${a.x} ${a.y - ry * 0.3} C ${a.x} ${a.y + bend}, ${b.x} ${b.y + bend}, ${b.x} ${b.y - ry * 0.3}`;
    const id = `w${i}`;
    kids.push(svg('path', { d, class: 'wire', 'marker-end': 'url(#arrow)' }));
    const [l, r] = a.x <= b.x ? [a, b] : [b, a];
    kids.push(svg('path', { id, d: `M ${l.x} ${l.y - ry * 0.3} C ${l.x} ${l.y + bend}, ${r.x} ${r.y + bend}, ${r.x} ${r.y - ry * 0.3}`, fill: 'none', stroke: 'none' }));
    const t = svg('text', { class: 'wire-label', dy: bend > 0 ? 14 : -4 });
    const tp = svg('textPath', { href: `#${id}`, startOffset: '50%', 'text-anchor': 'middle' });
    tp.textContent = e.label;
    t.append(tp);
    kids.push(t);
  });
  const marker = svg('marker', { id: 'arrow', viewBox: '0 0 8 8', refX: 6, refY: 4, markerWidth: 7, markerHeight: 7, orient: 'auto' });
  marker.append(svg('path', { d: 'M0,0 L8,4 L0,8 z', fill: 'var(--kapton)' }));
  kids[0].append(marker);
  const pathAtRender = S.path;
  const missing = [];
  const screenSrc = $('#screen')?.getAttribute('src') || '';
  pages.forEach((p, i) => {
    const { x, y } = pos[p];
    const clipId = `flow-clip-${i}`;
    const gN = svg('g', { class: `node${p === S.page ? ' cur' : ''}`, 'data-page': p, transform: `translate(${x},${y})`, tabindex: 0, role: 'button', 'aria-label': `Page ${p}` });
    const clip = svg('clipPath', { id: clipId });
    if (isRound) {
      clip.append(svg('circle', { r: ry }));
      gN.append(svg('circle', { class: 'rim', r: ry + 2 }));
    } else {
      clip.append(svg('rect', { x: -rx, y: -ry, width: nw, height: nh, rx: 6, ry: 6 }));
      gN.append(svg('rect', { class: 'rim', x: -rx - 2, y: -ry - 2, width: nw + 4, height: nh + 4, rx: 8, ry: 8 }));
    }
    kids[0].append(clip);
    const img = svg('image', { x: -rx, y: -ry, width: nw, height: nh, preserveAspectRatio: 'xMidYMid slice', 'clip-path': `url(#${clipId})` });
    gN.append(img);
    const label = svg('text', { y: ry + 18 });
    label.textContent = p;
    gN.append(label);
    kids.push(gN);
    const key = flowThumbKey(p);
    if (S.thumbs.has(key)) {
      img.setAttribute('href', `data:image/png;base64,${S.thumbs.get(key)}`);
    } else if (p === S.page && screenSrc.startsWith('data:image/png;base64,')) {
      img.setAttribute('href', screenSrc);
    } else if (p !== S.page) {
      missing.push({ page: p, img });
    }
  });
  g.replaceChildren(...kids);
  scheduleFlowThumbs(missing, pathAtRender);
}

let link = null;
$('#flow').addEventListener('keydown', (ev) => {
  if (ev.key !== 'Enter' && ev.key !== ' ') return;
  const n = ev.target.closest('.node');
  const p = n?.dataset.page;
  if (!p) return;
  ev.preventDefault();
  S.page = p;
  S.sel = null;
  S.selMulti.clear();
  S.playHistory = [];
  renderBar();
  if (S.activeRailTab === 'layers') renderLayers(); else S.dirtyPanes.add('layers');
  renderInspector();
  schedulePreview();
  renderFlow();
});
$('#flow').addEventListener('pointerdown', (ev) => {
  const n = ev.target.closest('.node');
  if (!n) return;
  const g = $('#flow');
  const pt = g.createSVGPoint();
  const toSvg = (e) => { pt.x = e.clientX; pt.y = e.clientY; return pt.matrixTransform(g.getScreenCTM().inverse()); };
  const p0 = toSvg(ev);
  link = { from: n.dataset.page, line: svg('line', { class: 'drag', x1: p0.x, y1: p0.y, x2: p0.x, y2: p0.y }), toSvg, moved: false };
  g.append(link.line);
  g.setPointerCapture(ev.pointerId);
});
$('#flow').addEventListener('pointermove', (ev) => {
  if (!link) return;
  const p = link.toSvg(ev);
  link.moved = true;
  link.line.setAttribute('x2', p.x);
  link.line.setAttribute('y2', p.y);
});
$('#flow').addEventListener('pointerup', async (ev) => {
  if (!link) return;
  const { from, moved } = link;
  link.line.remove();
  link = null;
  const target = document.elementsFromPoint(ev.clientX, ev.clientY).map((e) => e.closest && e.closest('.node')).find(Boolean);
  const to = target?.dataset.page;
  if (!moved || !to || to === from) {
    S.page = from;
    S.sel = null;
    S.selMulti.clear();
    renderBar();
    if (S.activeRailTab === 'layers') renderLayers(); else S.dirtyPanes.add('layers');
    renderInspector();
    schedulePreview();
    renderFlow();
    return;
  }
  if (S.playMode) return;
  if (!IDENT_RE.test(to)) { toast('Target page name must be a valid identifier', true); return; }
  const idx = S.doc.pages.indexOf(from), tdx = S.doc.pages.indexOf(to);
  const anim = tdx > idx ? 'move-left' : 'move-right';
  const tapAct = escXmlAttr(`go:${to} ${anim} 300`);
  const sel = S.sel && S.nodes.get(S.sel);
  if (sel && pageOf(sel)?.attrs.name === from && S.schema.widgets[sel.name]) {
    await edit([{ op: 'add', parent: sel.path, xml: `<on tap="${tapAct}"/>`, index: 0 }]);
    toast(`Tapping ${sel.attrs.id || sel.name} now goes to ${to}`);
  } else {
    const pn = pageNode(from);
    if (!pn) return;
    const panel = panelOf();
    const y = Math.max(0, Math.min(panel.h - 50, Math.round(panel.h * 0.78)));
    const w = Math.max(60, Math.min(160, panel.w - 32));
    await edit([{ op: 'add', parent: pn.path, xml: `<button x="center" y="${y}" w="${w}" h="50" text="${escXmlAttr(to)}"><on tap="${tapAct}"/></button>` }]);
    toast(`Added a button on ${from} that goes to ${to}`);
  }
});
$('#flow').addEventListener('pointercancel', () => {
  if (link) { link.line.remove(); link = null; }
});
new ResizeObserver(() => { if (S.activeDrawerTab === 'flow') renderFlow(); }).observe($('#flow'));

// ---------- source ----------
$('#source').addEventListener('input', () => {
  const pathAtEdit = S.path;
  if (!S.sourceDirty) S.sourceBaseRev = S.doc?.rev;
  S.sourceDirty = true;
  const revAtEdit = S.sourceBaseRev;
  clearTimeout(renderBar.src);
  renderBar.src = setTimeout(async () => {
    renderBar.src = null;
    if (pathAtEdit !== S.path || !S.doc || !S.sourceDirty) return;
    const textSent = $('#source').value;
    try {
      const st = await api('POST', '/api/text', { path: S.path, rev: revAtEdit, text: textSent });
      if ($('#source').value === textSent) {
        S.sourceDirty = false;
        S.sourceBaseRev = null;
      } else {
        S.sourceBaseRev = st.rev;
      }
      apply(st);
    } catch (e) {
      S.sourceDirty = false;
      S.sourceBaseRev = null;
      if (e.status === 409) { toast('The project changed elsewhere; your source edit was not applied.', true); await refresh(); } else fail(e);
    }
  }, 450);
});

// ---------- Live Codegen Preview ----------
async function renderCode() {
  if (!S.path) return;
  const filesBox = $('#code-files');
  const statsBox = $('#code-stats');
  const codeEl = $('#code-pre code');
  if (!filesBox || !codeEl) return;
  const pathAtReq = S.path;
  const revAtReq = S.doc?.rev;
  if (!S.exportCache) {
    codeEl.textContent = 'Generating C code preview…';
    try {
      const res = await api('GET', `/api/export?path=${encodeURIComponent(pathAtReq)}`);
      if (S.path !== pathAtReq || S.doc?.rev !== revAtReq) return;
      S.exportCache = res;
    } catch (e) {
      if (S.path !== pathAtReq || S.doc?.rev !== revAtReq) return;
      codeEl.textContent = `Codegen unavailable: ${e.message}`;
      filesBox.replaceChildren();
      statsBox.replaceChildren();
      return;
    }
  }
  const files = S.exportCache?.files || {};
  const names = Object.keys(files);
  if (!names.length) {
    codeEl.textContent = 'No generated files.';
    filesBox.replaceChildren();
    statsBox.replaceChildren();
    return;
  }
  if (!S.codeFile || !files[S.codeFile]) S.codeFile = names[0];
  filesBox.replaceChildren(...names.map((nm) => el('button', {
    type: 'button',
    class: 'code-file-btn',
    'aria-pressed': nm === S.codeFile ? 'true' : 'false',
    onclick: () => { S.codeFile = nm; renderCode(); },
  }, nm)));

  const st = S.exportCache.stats || {};
  const chips = [];
  if (st.target) chips.push(el('span', { class: 'chip blue' }, `target:${st.target}`));
  if (st.pages !== undefined) chips.push(el('span', { class: 'chip' }, `${st.pages} pages`));
  if (st.objects !== undefined) chips.push(el('span', { class: 'chip' }, `${st.objects} objects`));
  if (st.cascades !== undefined) chips.push(el('span', { class: 'chip' }, `${st.cascades} cascades`));
  if (st.bindings !== undefined) chips.push(el('span', { class: 'chip' }, `${st.bindings} bindings`));
  if (st.observers !== undefined) chips.push(el('span', { class: 'chip' }, `${st.observers} observers`));
  if (st.handlers !== undefined) chips.push(el('span', { class: 'chip' }, `${st.handlers} handlers`));
  const text = files[S.codeFile] || '';
  chips.push(el('span', { class: 'chip' }, `${text.split('\n').length} lines`));
  statsBox.replaceChildren(...chips);
  codeEl.textContent = text;
}

$('#code-copy')?.addEventListener('click', async () => {
  const txt = S.exportCache?.files?.[S.codeFile] || '';
  if (!txt) return;
  try {
    await navigator.clipboard.writeText(txt);
    toast(`Copied ${S.codeFile} to clipboard`);
  } catch {
    toast('Clipboard copy failed', true);
  }
});

// ---------- Localization Matrix (Strings tab) ----------
const LANG_RE = /^[a-z]{2,3}(-[A-Za-z0-9]{2,8})?$/;
const KNOWN_LANGS = new Set([
  'af', 'am', 'ar', 'az', 'be', 'bg', 'bn', 'bs', 'ca', 'cs', 'cy', 'da', 'de', 'el', 'en', 'eo',
  'es', 'et', 'eu', 'fa', 'fi', 'fil', 'fr', 'ga', 'gl', 'gu', 'ha', 'haw', 'he', 'hi', 'hr', 'hu',
  'hy', 'id', 'ig', 'is', 'it', 'iw', 'ja', 'ka', 'kk', 'km', 'kn', 'ko', 'ky', 'la', 'lo', 'lt',
  'lv', 'mk', 'ml', 'mn', 'mr', 'ms', 'mt', 'my', 'nb', 'ne', 'nl', 'nn', 'no', 'or', 'pa', 'pl',
  'pt', 'ro', 'ru', 'sa', 'si', 'sk', 'sl', 'sq', 'sr', 'sv', 'sw', 'ta', 'te', 'tg', 'th', 'ti',
  'tk', 'tl', 'tr', 'uk', 'ur', 'uz', 'vi', 'xh', 'yi', 'yo', 'yue', 'zh', 'zu',
]);

function normalizeLangCode(raw) {
  const s = String(raw || '').trim();
  const parts = s.split('-');
  if (!parts[0]) return '';
  const norm = parts.length === 1 ? parts[0].toLowerCase() : `${parts[0].toLowerCase()}-${parts.slice(1).join('-')}`;
  return LANG_RE.test(norm) ? norm : '';
}

function isKnownLangCode(raw, extraSet) {
  const norm = normalizeLangCode(raw);
  if (!norm) return false;
  if (extraSet?.has(norm)) return true;
  return KNOWN_LANGS.has(norm.split('-')[0]);
}

function collectStrings() {
  if (S.doc?.strings && Array.isArray(S.doc.strings.langs) && Array.isArray(S.doc.strings.rows)) {
    const validLangs = S.doc.strings.langs.map(normalizeLangCode).filter(Boolean);
    return { langs: validLangs, rows: S.doc.strings.rows };
  }
  const langs = [...(S.doc?.langs || [])].map(normalizeLangCode).filter(Boolean);
  const rows = [];
  for (const n of S.nodes.values()) {
    if ((n.name === 's' || n.name === 'str' || n.name === 'string') && (n.attrs.id || n.attrs.key)) {
      const id = n.attrs.id || n.attrs.key;
      const vals = {};
      for (const [k, v] of Object.entries(n.attrs)) {
        if (k === 'id' || k === 'key') continue;
        const lk = normalizeLangCode(k);
        if (!lk) continue;
        vals[lk] = v;
        if (!langs.includes(lk)) langs.push(lk);
      }
      rows.push({ id, vals, path: n.path });
    }
  }
  return rows.length || langs.length ? { langs, rows } : null;
}

function stringsNode() {
  return [...S.nodes.values()].find((n) => n.name === 'strings' && n.parent?.name === 'oe-project') || null;
}

function escXmlAttr(s) {
  return String(s ?? '').replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
}

function parseCsvRows(text) {
  const rows = [];
  let row = [], cell = '', inQ = false;
  for (let i = 0; i < text.length; i++) {
    const ch = text[i];
    if (inQ) {
      if (ch === '"' && text[i + 1] === '"') { cell += '"'; i++; }
      else if (ch === '"') inQ = false;
      else cell += ch;
    } else if (ch === '"') {
      inQ = true;
    } else if (ch === ',') {
      row.push(cell); cell = '';
    } else if (ch === '\r' || ch === '\n') {
      if (ch === '\r' && text[i + 1] === '\n') i++;
      row.push(cell); cell = '';
      if (row.some((c) => c.trim() !== '')) rows.push(row);
      row = [];
    } else {
      cell += ch;
    }
  }
  row.push(cell);
  if (row.some((c) => c.trim() !== '')) rows.push(row);
  return rows;
}

async function importStringsFile(file) {
  if (!file) return;
  const text = await file.text();
  const existing = collectStrings();
  const existingSet = new Set(existing?.langs || []);
  let langs = [];
  const entries = new Map(); // id -> { [lang]: val }
  const trimmed = text.trim();
  if (trimmed.startsWith('{') || file.name.toLowerCase().endsWith('.json')) {
    let obj;
    try { obj = JSON.parse(trimmed); } catch { toast('Invalid JSON file', true); return; }
    if (!obj || typeof obj !== 'object' || Array.isArray(obj)) { toast('Expected a JSON object', true); return; }
    const keys = Object.keys(obj);
    const allNestedObjs = keys.length > 0 && keys.every((k) => obj[k] && typeof obj[k] === 'object' && !Array.isArray(obj[k]));
    const outerAllLangs = allNestedObjs && keys.every((k) => Boolean(normalizeLangCode(k)));
    const innerKeySet = new Set();
    const innerAllLangs = allNestedObjs && keys.every((k) => {
      const ik = Object.keys(obj[k]);
      ik.forEach((x) => innerKeySet.add(x));
      return ik.length > 0 && ik.every((x) => Boolean(normalizeLangCode(x)));
    });
    let looksLangFirst = false;
    if (outerAllLangs && !innerAllLangs) {
      looksLangFirst = true;
    } else if (outerAllLangs && innerAllLangs) {
      const innerKeys = [...innerKeySet];
      const outerKnown = keys.every((k) => isKnownLangCode(k, existingSet));
      const innerKnown = innerKeys.every((k) => isKnownLangCode(k, existingSet));
      if (outerKnown !== innerKnown) {
        looksLangFirst = outerKnown;
      } else {
        const outerExisting = keys.filter((k) => existingSet.has(normalizeLangCode(k))).length;
        const innerExisting = innerKeys.filter((k) => existingSet.has(normalizeLangCode(k))).length;
        if (outerExisting !== innerExisting) looksLangFirst = outerExisting > innerExisting;
        else if (keys.some((k) => normalizeLangCode(k) === 'en') !== innerKeys.some((k) => normalizeLangCode(k) === 'en')) {
          looksLangFirst = keys.some((k) => normalizeLangCode(k) === 'en');
        } else {
          looksLangFirst = keys.length <= innerKeys.length;
        }
      }
    }
    if (looksLangFirst) {
      langs = keys.map(normalizeLangCode);
      for (let ki = 0; ki < keys.length; ki++) {
        const l = langs[ki];
        for (const [id, val] of Object.entries(obj[keys[ki]])) {
          if (!/^[A-Za-z_][A-Za-z0-9_-]*$/.test(id)) continue;
          if (!entries.has(id)) entries.set(id, {});
          entries.get(id)[l] = String(val ?? '');
        }
      }
    } else {
      const lset = new Set();
      for (const [id, map] of Object.entries(obj)) {
        if (!/^[A-Za-z_][A-Za-z0-9_-]*$/.test(id) || !map || typeof map !== 'object') continue;
        const vals = {};
        for (const [rawL, val] of Object.entries(map)) {
          const l = normalizeLangCode(rawL);
          if (!l) continue;
          lset.add(l);
          vals[l] = String(val ?? '');
        }
        if (Object.keys(vals).length) entries.set(id, vals);
      }
      langs = [...lset];
    }
  } else {
    const rows = parseCsvRows(text);
    if (rows.length < 2) { toast('CSV needs a header row (id,en,...) and at least one string row', true); return; }
    const hdr = rows[0].map((c) => c.trim());
    const idIdx = Math.max(0, hdr.findIndex((h) => /^(id|key)$/i.test(h)));
    const langCols = [];
    for (let c = 0; c < hdr.length; c++) {
      if (c === idIdx) continue;
      const l = normalizeLangCode(hdr[c]);
      if (l) { langCols.push([c, l]); langs.push(l); }
    }
    if (!langCols.length) { toast('CSV header must include 2–3 letter language codes (e.g. id,en,he)', true); return; }
    for (const r of rows.slice(1)) {
      const id = (r[idIdx] || '').trim();
      if (!/^[A-Za-z_][A-Za-z0-9_-]*$/.test(id)) continue;
      const vals = {};
      for (const [c, l] of langCols) vals[l] = (r[c] ?? '').trim();
      entries.set(id, vals);
    }
  }
  if (!entries.size || !langs.length) { toast('No valid string entries found in file', true); return; }

  const mergedLangs = [...new Set([...(existing?.langs || []), ...langs])].filter((l) => LANG_RE.test(l));
  const sNode = stringsNode();
  const ops = [];
  const existingById = new Map((existing?.rows || []).map((r) => [r.id, r]));

  if (!sNode) {
    const inner = [...entries.entries()].map(([id, vals]) => {
      const attrs = mergedLangs.map((l) => `${l}="${escXmlAttr(vals[l] ?? vals[langs[0]] ?? id)}"`).join(' ');
      return `<s id="${escXmlAttr(id)}" ${attrs}/>`;
    }).join('');
    ops.push({ op: 'add', parent: '', index: 0, xml: `<strings langs="${mergedLangs.join(' ')}">${inner}</strings>` });
  } else {
    ops.push({ op: 'set', node: sNode.path, attr: 'langs', value: mergedLangs.join(' ') });
    for (const [id, vals] of entries.entries()) {
      const cur = existingById.get(id);
      if (cur?.path) {
        for (const l of mergedLangs) {
          if (Object.hasOwn(vals, l)) ops.push({ op: 'set', node: cur.path, attr: l, value: vals[l] });
        }
      } else {
        const attrs = mergedLangs.map((l) => `${l}="${escXmlAttr(vals[l] ?? vals[langs[0]] ?? id)}"`).join(' ');
        ops.push({ op: 'add', parent: sNode.path, xml: `<s id="${escXmlAttr(id)}" ${attrs}/>` });
      }
    }
  }
  if (await edit(ops)) toast(`Imported ${entries.size} string${entries.size === 1 ? '' : 's'} (${mergedLangs.join(', ')})`);
}

function renderStrings() {
  const wrap = $('#strings-wrap');
  if (!wrap) return;
  const data = collectStrings();
  const langs = data?.langs?.length ? data.langs : ['en'];

  const addStrBtn = el('button', {
    type: 'button',
    class: 'ghost',
    onclick: async () => {
      const id = await ask('New string ID (use @id in any widget text)', { placeholder: 'e.g. play_btn', ok: 'Add String' });
      if (!id) return;
      const cleanId = id.trim();
      if (!/^[A-Za-z_][A-Za-z0-9_-]*$/.test(cleanId)) { toast('String ID must start with a letter or _', true); return; }
      const sNode = stringsNode();
      const attrs = langs.map((l) => `${l}="${escXmlAttr(cleanId)}"`).join(' ');
      const xml = `<s id="${escXmlAttr(cleanId)}" ${attrs}/>`;
      const ops = sNode
        ? [{ op: 'add', parent: sNode.path, xml }]
        : [{ op: 'add', parent: '', index: 0, xml: `<strings langs="${langs.join(' ')}">${xml}</strings>` }];
      if (await edit(ops)) toast(`Added @${cleanId}`);
    },
  }, '+ Add String');

  const addLangBtn = el('button', {
    type: 'button',
    class: 'ghost',
    onclick: async () => {
      const raw = await ask('Add language code (e.g. he, es, ar, ru, de, fr)', { placeholder: 'he', ok: 'Add Language' });
      if (!raw) return;
      const lang = normalizeLangCode(raw);
      if (!lang) { toast('Language code must be 2–3 letters (e.g. he, es, pt-BR)', true); return; }
      const sNode = stringsNode();
      const nextLangs = [...new Set([...langs, lang])];
      if (!sNode) {
        if (await edit([{ op: 'add', parent: '', index: 0, xml: `<strings langs="${nextLangs.join(' ')}"><s id="hello" ${nextLangs.map((l) => `${l}="Hello"`).join(' ')}/></strings>` }])) {
          toast(`Added language "${lang}"`);
        }
        return;
      }
      const ops = [{ op: 'set', node: sNode.path, attr: 'langs', value: nextLangs.join(' ') }];
      for (const row of data?.rows || []) {
        if (row.path && !(lang in (row.vals || {}))) {
          ops.push({ op: 'set', node: row.path, attr: lang, value: row.vals?.[langs[0]] ?? row.id });
        }
      }
      if (await edit(ops)) toast(`Added language "${lang}"`);
    },
  }, '+ Add Language');

  const fileIn = el('input', { type: 'file', accept: '.csv,.json,text/csv,application/json', hidden: true });
  fileIn.addEventListener('change', async () => {
    const f = fileIn.files?.[0];
    fileIn.value = '';
    if (f) await importStringsFile(f).catch(fail);
  });
  const importLbl = el('label', { class: 'ghost', style: 'display:inline-flex;align-items:center;cursor:pointer' }, 'Import CSV / JSON…', fileIn);

  const toolbar = el('div', { class: 'str-toolbar' },
    addStrBtn,
    addLangBtn,
    importLbl,
    el('span', { class: 'str-hint' }, 'Use ', el('code', {}, '@string_id'), ' in any widget text attribute'),
  );

  if (!data || !data.rows.length) {
    wrap.replaceChildren(toolbar, el('div', { class: 'layers-empty' }, 'No <strings> localization table yet. Click "+ Add String" or "Import CSV / JSON…" to start.'));
    return;
  }
  const thead = el('thead', {},
    el('tr', {},
      el('th', { scope: 'col' }, 'String ID'),
      ...langs.map((l, idx) => el('th', { scope: 'col' },
        el('span', { class: 'str-th-wrap' },
          el('span', {}, l.toUpperCase()),
          idx === 0
            ? el('span', { class: 'chip accent', title: 'Project default language' }, 'primary')
            : el('button', {
                type: 'button',
                class: 'ghost str-prim-btn',
                title: `Make ${l.toUpperCase()} the project default (primary) language`,
                onclick: async () => {
                  const sNode = stringsNode();
                  if (!sNode) return;
                  const reordered = [l, ...langs.filter((x) => x !== l)];
                  if (await edit([{ op: 'set', node: sNode.path, attr: 'langs', value: reordered.join(' ') }])) {
                    S.lang = '';
                    if (S.splitLang === l) S.splitLang = '';
                    renderBar();
                    schedulePreview();
                    toast(`Primary language: ${l.toUpperCase()}`);
                  }
                },
              }, 'Set primary'),
        ),
      )),
      el('th', { scope: 'col', style: 'width:32px' }, ''),
    ),
  );
  const tbody = el('tbody', {},
    ...data.rows.map((row) => el('tr', {},
      el('th', { scope: 'row' }, `@${row.id}`),
      ...langs.map((l) => {
        const cur = row.vals?.[l] ?? '';
        const inp = el('input', {
          type: 'text',
          class: 'str-cell-in',
          dir: 'auto',
          value: cur,
          'aria-label': `${row.id} (${l})`,
        });
        inp.addEventListener('change', () => {
          if (row.path && inp.value !== cur) {
            edit([{ op: 'set', node: row.path, attr: l, value: inp.value }]);
          }
        });
        return el('td', { 'data-lang': l }, inp);
      }),
      el('td', {}, row.path ? el('button', {
        type: 'button',
        class: 'ds-del',
        title: `Delete @${row.id}`,
        'aria-label': `Delete ${row.id}`,
        onclick: () => edit([{ op: 'remove', node: row.path }]),
      }, '×') : null),
    )),
  );
  wrap.replaceChildren(toolbar, el('table', { class: 'str-table' }, thead, tbody));
}

// ---------- Motion Timeline Scrubber ----------
function collectMotions() {
  if (Array.isArray(S.doc?.motions) && S.doc.motions.length) return S.doc.motions;
  const out = [];
  for (const n of S.nodes.values()) {
    if (n.name === 'motion' && n.attrs.name) {
      const steps = (n.children || []).filter((c) => c.name === 'step').map((c) => ({
        target: c.attrs.target || '',
        prop: c.attrs.prop || '',
        from: c.attrs.from ?? '',
        to: c.attrs.to ?? '',
        ms: Number(c.attrs.ms) || 300,
        delay: Number(c.attrs.delay) || 0,
        ease: c.attrs.ease || 'linear',
      }));
      const totalMs = Math.max(1, ...steps.map((s) => (s.delay || 0) + (s.ms || 0)));
      out.push({ name: n.attrs.name, repeat: n.attrs.repeat, reverse: n.attrs.reverse, totalMs, steps, path: n.path });
    }
  }
  return out;
}

function renderMotion() {
  const host = $('#motion-panel');
  if (!host) return;
  const motions = collectMotions();
  if (!motions.length) {
    stopMotionPlayback();
    host.replaceChildren(el('div', { class: 'layers-empty' }, 'No <motion> timelines defined in this project.'));
    return;
  }
  if (!S.motionName || !motions.some((m) => m.name === S.motionName)) S.motionName = motions[0].name;
  const cur = motions.find((m) => m.name === S.motionName) || motions[0];
  const total = Math.max(1, cur.totalMs || 300);
  const tNow = S.motionMs === null ? 0 : Math.min(total, Math.max(0, S.motionMs));

  const sel = el('select', { 'aria-label': 'Select motion' }, ...motions.map((m) => el('option', { value: m.name }, `${m.name} (${m.totalMs}ms)`)));
  sel.value = cur.name;
  sel.addEventListener('change', () => {
    stopMotionPlayback();
    S.motionName = sel.value;
    S.motionMs = 0;
    renderMotion();
    schedulePreview(40);
  });

  const playBtn = el('button', {
    type: 'button',
    class: S.motionPlaying ? 'primary' : 'ghost',
    onclick: () => {
      if (S.motionPlaying) {
        stopMotionPlayback();
        renderMotion();
        return;
      }
      S.motionPlaying = true;
      if (S.motionMs === null || S.motionMs >= total) S.motionMs = 0;
      const stepMs = Math.max(40, Math.round(total / 15));
      renderMotion();
      S.motionTimer = setInterval(() => {
        S.motionMs = (S.motionMs ?? 0) + stepMs;
        if (S.motionMs > total) {
          if (cur.repeat === -1 || cur.repeat === 'forever' || Number(cur.repeat) > 1) {
            S.motionMs = 0;
          } else {
            S.motionMs = total;
            stopMotionPlayback();
          }
        }
        renderMotion();
        schedulePreview(10);
      }, 140);
    },
  }, S.motionPlaying ? '⏸ Pause' : '▶ Play');

  const resetBtn = el('button', {
    type: 'button',
    class: 'ghost',
    onclick: () => {
      stopMotionPlayback();
      S.motionMs = null;
      renderMotion();
      schedulePreview(20);
    },
  }, 'Live');

  const scrubber = el('input', {
    type: 'range',
    class: 'motion-scrubber',
    min: '0',
    max: String(total),
    step: '10',
    value: String(tNow),
    'aria-label': 'Motion timestamp scrubber',
  });
  const timeLabel = el('span', { class: 'motion-time' }, S.motionMs === null ? `live / ${total}ms` : `${tNow} / ${total}ms`);
  scrubber.addEventListener('input', () => {
    stopMotionPlayback();
    S.motionMs = Number(scrubber.value);
    timeLabel.textContent = `${S.motionMs} / ${total}ms`;
    for (const ph of host.querySelectorAll('.motion-playhead')) ph.style.left = `${(S.motionMs / total) * 100}%`;
    schedulePreview(60);
  });

  const badges = [];
  if (cur.repeat === -1 || cur.repeat === 'forever') badges.push(el('span', { class: 'chip accent' }, 'repeat:forever'));
  else if (cur.repeat !== undefined && cur.repeat !== null && cur.repeat !== '' && Number(cur.repeat) > 1) badges.push(el('span', { class: 'chip accent' }, `repeat:${cur.repeat}`));
  if (cur.reverse) badges.push(el('span', { class: 'chip blue' }, 'reverse'));

  const pct = (tNow / total) * 100;
  const tracks = (cur.steps || []).map((st) => {
    const leftPct = Math.min(100, ((st.delay || 0) / total) * 100);
    const widthPct = Math.max(4, Math.min(100 - leftPct, ((st.ms || 0) / total) * 100));
    const bar = el('div', {
      class: 'motion-step-bar',
      title: `${st.target}.${st.prop}: ${st.from} → ${st.to} (${st.ms}ms, delay ${st.delay || 0}ms, ${st.ease || 'linear'})`,
    }, `${st.from}→${st.to} · ${st.ease || 'linear'}`);
    bar.style.left = `${leftPct}%`;
    bar.style.width = `${widthPct}%`;
    const playhead = el('div', { class: 'motion-playhead' });
    playhead.style.left = `${pct}%`;
    return el('div', { class: 'motion-track' },
      el('div', { class: 'motion-label', title: `${st.target}.${st.prop}` }, `${st.target || '*'}.${st.prop}`),
      el('div', { class: 'motion-lane' }, bar, playhead),
    );
  });

  host.replaceChildren(
    el('div', { class: 'motion-bar' }, sel, playBtn, resetBtn, scrubber, timeLabel, ...badges),
    el('div', { class: 'motion-tracks' }, tracks.length ? tracks : [el('div', { class: 'layers-empty' }, 'No <step> entries in this motion.')]),
  );
}

// ---------- history (Action Stack + Saved Versions) ----------
function renderActionHistory() {
  const ol = $('#action-history');
  if (!ol || !S.doc) return;
  const actions = S.doc.actions || [];
  const upBtn = $('#hist-up');
  const downBtn = $('#hist-down');
  if (upBtn) upBtn.disabled = !S.doc.canUndo;
  if (downBtn) downBtn.disabled = !S.doc.canRedo;
  if (!actions.length) {
    ol.replaceChildren(el('li', { class: 'none' }, 'No actions yet.'));
    return;
  }
  ol.replaceChildren(...actions.map((a) => el('li', {
    class: a.current ? 'current' : a.future ? 'future' : '',
    tabindex: 0,
    'aria-current': a.current ? 'step' : null,
    title: a.time ? `${a.label} (${new Date(a.time).toLocaleTimeString()})` : a.label,
    onclick: async () => {
      if (a.current) return;
      cancelPendingSourceEdit();
      try {
        apply(await api('POST', '/api/jump', { path: S.path, index: a.index }));
      } catch (e) { fail(e); }
    },
    onkeydown: (ev) => {
      if (ev.key === 'Enter' || ev.key === ' ') { ev.preventDefault(); ev.currentTarget.click(); }
      else if (ev.key === 'ArrowUp' && S.doc.canUndo) { ev.preventDefault(); undo(); }
      else if (ev.key === 'ArrowDown' && S.doc.canRedo) { ev.preventDefault(); redo(); }
    },
  },
    el('span', { class: 'act-idx' }, `#${a.index}`),
    el('span', { class: 'act-lbl' }, a.label),
    a.current ? el('span', { class: 'act-tag' }, 'now') : null,
  )));
  ol.querySelector('li.current')?.scrollIntoView({ block: 'nearest' });
}

$('#hist-up')?.addEventListener('click', () => undo());
$('#hist-down')?.addEventListener('click', () => redo());

async function renderHistory() {
  renderActionHistory();
  const { history } = await api('GET', `/api/history?path=${encodeURIComponent(S.path)}`);
  const ol = $('#history');
  if (!history.length) { ol.replaceChildren(el('li', {}, 'No saved versions yet.')); $('#diff').textContent = ''; return; }
  ol.replaceChildren(...history.map((h) => el('li', {
    tabindex: 0,
    onclick: (ev) => showDiff(h.n, ev.currentTarget),
    onkeydown: (ev) => {
      if (ev.target !== ev.currentTarget) return;
      if (ev.key === 'Enter' || ev.key === ' ') {
        ev.preventDefault();
        showDiff(h.n, ev.currentTarget);
      }
    },
  },
    el('b', {}, `v${h.n}`), ` ${h.message || ''}`,
    el('span', {}, [
      new Date(h.time).toLocaleString(),
      h.author ? `by ${h.author}` : null,
      h.studioVersion ? `studio ${h.studioVersion}` : null,
      `${h.bytes} bytes`,
    ].filter(Boolean).join(' · ')),
    el('button', { type: 'button', class: 'ghost', onclick: async (ev) => { ev.stopPropagation(); cancelPendingSourceEdit(); try { apply(await api('POST', '/api/restore', { path: S.path, n: h.n })); toast(`Loaded v${h.n}. Save to keep it.`); } catch (e) { fail(e); } } }, 'Load this version'))));
}
async function showDiff(n, li) {
  for (const x of $('#history').children) x.setAttribute('aria-selected', x === li ? 'true' : 'false');
  const { diff } = await api('GET', `/api/diff?path=${encodeURIComponent(S.path)}&a=${n}&b=working`);
  const pre = $('#diff');
  pre.replaceChildren(...(diff || `No differences between v${n} and the working copy.`).split('\n').map((l) => el('span', { class: l.startsWith('+') ? 'add' : l.startsWith('-') ? 'del' : l.startsWith('@@') ? 'hunk' : '' }, `${l}\n`)));
}

// ---------- problems ----------
function renderProblems() {
  const ul = $('#problems');
  const ds = S.doc.diags;
  if (!ds.length) { ul.replaceChildren(el('li', { class: 'none' }, 'No problems.')); return; }
  ul.replaceChildren(...ds.map((d) => el('li', {
    class: d.level,
    tabindex: 0,
    role: 'button',
    onclick: () => {
      const hit = [...S.nodes.values()].filter((x) => x.line <= d.line).sort((a, b) => b.line - a.line || b.col - a.col)[0];
      if (hit) select(hit.path);
    },
    onkeydown: (ev) => {
      if (ev.key === 'Enter' || ev.key === ' ') {
        ev.preventDefault();
        ev.currentTarget.click();
      }
    },
  }, el('code', {}, `${d.line}:${d.col}`), d.msg)));
}

// ---------- checks (Run Checks + Update Goldens) ----------
async function runChecks({ update = false } = {}) {
  if (!S.path) return;
  const pathAtReq = S.path;
  const revAtReq = S.doc?.rev;
  const runBtn = $('#run-checks');
  const updBtn = $('#update-goldens');
  const status = $('#checks-status');
  const summary = $('#checks-summary');
  const list = $('#checks-list');
  const count = $('#checks-count');
  runBtn.disabled = true;
  if (updBtn) updBtn.disabled = true;
  status.textContent = update ? 'Updating golden snapshots…' : 'Running golden checks…';
  status.className = 'checks-status';
  summary?.replaceChildren();
  try {
    const res = await api('POST', '/api/test', { path: pathAtReq, update });
    if (S.path !== pathAtReq || S.doc?.rev !== revAtReq) return;
    const checks = res.checks || [];
    if (!checks.length) {
      status.textContent = 'No *.check.xml files found in tests/ for this project.';
      if (count) { count.textContent = ''; count.className = 'count'; }
      list.replaceChildren();
      return;
    }
    const passed = checks.filter((c) => c.passed).length;
    const failed = checks.length - passed;
    status.textContent = update ? `Updated goldens · ${passed}/${checks.length} passed` : `${passed}/${checks.length} checks passed`;
    status.className = failed ? 'checks-status fault' : 'checks-status';
    if (summary) {
      summary.replaceChildren(...[
        el('span', { class: 'pill pass' }, `${passed} passed`),
        failed ? el('span', { class: 'pill fail' }, `${failed} failed`) : null,
        update ? el('span', { class: 'pill info' }, 'goldens updated') : null,
      ].filter(Boolean));
    }
    if (count) {
      count.textContent = failed ? String(failed) : '✓';
      count.className = failed ? 'count' : 'count ok';
    }
    list.replaceChildren(...checks.map((c) => {
      const steps = [];
      for (const d of c.diags || []) steps.push(el('li', {}, el('span', { class: 'bad' }, 'ERR'), `${d.line || 0}:${d.col || 0} ${d.msg}`));
      for (const r of c.results || []) {
        const snapPill = r.op === 'snapshot'
          ? el('span', { class: `pill ${r.ok ? (update ? 'info' : 'pass') : 'fail'}` }, update ? 'updated' : r.ok ? 'matched' : 'diff')
          : null;
        steps.push(el('li', {}, el('span', { class: r.ok ? 'ok' : 'bad' }, r.ok ? 'PASS' : 'FAIL'), snapPill, `${r.op || 'step'}${r.msg ? ` · ${r.msg}` : ''}`));
      }
      return el('details', { class: 'check-card', open: !c.passed },
        el('summary', { class: 'check-head' },
          el('span', { class: `pill ${c.passed ? 'pass' : 'fail'}` }, c.passed ? 'Pass' : 'Fail'),
          el('span', { class: 'check-name' }, c.name),
          el('span', { class: 'check-file' }, c.file || ''),
        ),
        steps.length ? el('ul', { class: 'check-steps' }, steps) : null,
      );
    }));
  } catch (e) {
    if (S.path !== pathAtReq || S.doc?.rev !== revAtReq) return;
    status.textContent = e.status === 404 ? 'Checks endpoint (/api/test) is not available on this server.' : e.message;
    status.className = 'checks-status fault';
    list.replaceChildren();
  } finally {
    runBtn.disabled = false;
    if (updBtn) updBtn.disabled = false;
  }
}
$('#run-checks')?.addEventListener('click', () => runChecks({ update: false }));
$('#update-goldens')?.addEventListener('click', () => runChecks({ update: true }));

// ---------- accessible tabs (with arrow-key navigation) ----------
function wireTablist(tablist, onActivate) {
  if (!tablist) return;
  const tabs = () => [...tablist.querySelectorAll('[role="tab"]')];
  const activate = (t, focus = false) => {
    for (const x of tabs()) {
      const on = x === t;
      x.setAttribute('aria-selected', on ? 'true' : 'false');
      x.tabIndex = on ? 0 : -1;
    }
    if (focus) t.focus();
    onActivate(t);
  };
  tablist.addEventListener('click', (ev) => {
    const t = ev.target.closest('[role="tab"]');
    if (t && tablist.contains(t)) activate(t);
  });
  tablist.addEventListener('keydown', (ev) => {
    const list = tabs();
    const i = list.indexOf(document.activeElement);
    if (i < 0) return;
    let next = -1;
    if (ev.key === 'ArrowRight') next = (i + 1) % list.length;
    else if (ev.key === 'ArrowLeft') next = (i - 1 + list.length) % list.length;
    else if (ev.key === 'Home') next = 0;
    else if (ev.key === 'End') next = list.length - 1;
    if (next >= 0) { ev.preventDefault(); activate(list[next], true); }
  });
}

wireTablist($('.rail-tabs'), (t) => {
  const key = t.dataset.railTab;
  S.activeRailTab = key;
  for (const p of document.querySelectorAll('.rail-pane')) p.hidden = p.dataset.railPane !== key;
  if (!S.doc) return;
  if (key === 'layers' && S.dirtyPanes.delete('layers')) renderLayers();
  if (key === 'tokens' && S.dirtyPanes.delete('tokens')) renderTokens();
  if (key === 'assets' && S.dirtyPanes.delete('assets')) renderImages();
});

wireTablist($('.drawer-tabs'), (t) => {
  const key = t.dataset.tab;
  if (S.activeDrawerTab === 'motion' && key !== 'motion') stopMotionPlayback();
  S.activeDrawerTab = key;
  for (const p of document.querySelectorAll('.pane')) p.hidden = p.dataset.pane !== key;
  if (!S.doc) return;
  if (key === 'strings' && S.dirtyPanes.delete('strings')) renderStrings();
  if (key === 'motion') { S.dirtyPanes.delete('motion'); renderMotion(); }
  if (key === 'problems' && S.dirtyPanes.delete('problems')) renderProblems();
  if (key === 'history') { S.dirtyPanes.delete('action-history'); renderHistory().catch(fail); }
  if (key === 'code') renderCode().catch(fail);
  if (key === 'flow') renderFlow();
});

// ---------- actions ----------
async function undo() { cancelPendingSourceEdit(); try { apply(await api('POST', '/api/undo', { path: S.path })); } catch (e) { if (e.status !== 409) fail(e); } }
async function redo() { cancelPendingSourceEdit(); try { apply(await api('POST', '/api/redo', { path: S.path })); } catch (e) { if (e.status !== 409) fail(e); } }
async function save() {
  if (!S.doc) return;
  const message = await ask('Describe this version (optional)', { placeholder: 'What changed', ok: 'Save version' });
  if (message === null) return;
  try {
    const st = await api('POST', '/api/save', { path: S.path, message, baseVersion: S.doc.version });
    apply(st);
    toast(`Saved v${st.version}`);
  } catch (e) {
    if (e.status === 409) toast(`Version ${e.data?.version} was saved elsewhere since you opened v${S.doc.version}. Load it from History, or revert and redo your change.`, true);
    else fail(e);
  }
}
$('#undo').addEventListener('click', undo);
$('#redo').addEventListener('click', redo);
$('#save').addEventListener('click', save);
$('#export').addEventListener('click', async () => {
  try { const r = await api('POST', '/api/generate', { path: S.path }); toast(`Exported ${r.files.join(', ')} to ${r.dir}/`); } catch (e) { fail(e); }
});
// ---------- Settings (Developer Identity & XML Revision Tracking) ----------
function formatIdentity(name, email) {
  const n = (name || '').trim();
  const e = (email || '').trim();
  if (n && e) return `${n} <${e}>`;
  return n || e || '';
}

function updateSettingsBtn() {
  const btn = $('#settings');
  if (!btn) return;
  const s = S.settings;
  const id = formatIdentity(s?.authorName, s?.authorEmail);
  btn.title = id
    ? `Settings · Developer: ${id}${s?.trackRevisions === false ? ' (revision tracking off)' : ''}`
    : 'Developer identity & XML revision tracking';
}

async function loadSettings() {
  try {
    const res = await api('GET', '/api/settings');
    S.settings = res.settings;
    updateSettingsBtn();
    return res;
  } catch { return null; }
}

async function openSettingsDialog({ firstRun = false } = {}) {
  const dlg = $('#settings-dlg');
  if (!dlg || dlg.open) return;
  const data = await api('GET', '/api/settings');
  S.settings = data.settings;
  updateSettingsBtn();

  const welcomeEl = $('#settings-welcome');
  if (welcomeEl) {
    welcomeEl.hidden = !firstRun;
    welcomeEl.textContent = firstRun
      ? 'Welcome to OE-Studio — set your developer identity so saved XML revisions are attributed to you.'
      : '';
  }

  const nameIn = $('#set-author-name');
  const emailIn = $('#set-author-email');
  const trackIn = $('#set-track-revs');
  const stampIn = $('#set-stamp-meta');
  const previewEl = $('#set-identity-preview');
  const gitBtn = $('#set-use-git');
  const tbody = $('#set-rev-tbody');

  nameIn.value = data.settings.authorName || '';
  emailIn.value = data.settings.authorEmail || '';
  trackIn.checked = data.settings.trackRevisions !== false;
  stampIn.checked = data.settings.stampXmlMetadata !== false;

  const syncPreview = () => {
    const stamp = formatIdentity(nameIn.value, emailIn.value);
    previewEl.textContent = stamp ? `XML & history stamp: ${stamp}` : 'No developer identity set (saves will be anonymous).';
    if (gitBtn) {
      const hasDetected = Boolean(data.detected?.name || data.detected?.email);
      gitBtn.hidden = !hasDetected || (nameIn.value.trim() === (data.detected?.name || '') && emailIn.value.trim() === (data.detected?.email || ''));
    }
  };
  nameIn.oninput = syncPreview;
  emailIn.oninput = syncPreview;
  if (gitBtn) {
    gitBtn.onclick = () => {
      if (data.detected?.name) nameIn.value = data.detected.name;
      if (data.detected?.email) emailIn.value = data.detected.email;
      syncPreview();
    };
  }
  syncPreview();

  const revs = data.revisions || [];
  if (!revs.length) {
    tbody.replaceChildren(el('tr', {}, el('td', { colspan: '7', class: 'none' }, 'No XML projects in this workspace.')));
  } else {
    tbody.replaceChildren(...revs.map((r) => el('tr', {},
      el('td', { class: 'mono', title: r.path }, r.path, r.dirty ? el('span', { class: 'dirty-dot', title: 'Unsaved changes' }, '●') : null),
      el('td', { class: 'mono' }, `v${r.version}`),
      el('td', { class: 'mono' }, r.studioVersion || '—'),
      el('td', { class: 'mono' }, String(r.historyCount)),
      el('td', { class: 'author-cell', title: r.lastAuthor || '' }, r.lastAuthor || '—'),
      el('td', { class: 'mono' }, r.lastTime ? new Date(r.lastTime).toLocaleDateString() : '—'),
      el('td', {}, el('button', {
        type: 'button',
        class: 'ghost str-prim-btn',
        onclick: async () => {
          dlg.close('cancel');
          if (r.path !== S.path) await openProject(r.path).catch(fail);
          const histTab = $('.drawer-tabs [data-tab="history"]');
          histTab?.click();
        },
      }, 'History')),
    )));
  }

  const closeBtn = $('#settings-close');
  if (closeBtn) closeBtn.onclick = () => dlg.close('cancel');

  const form = $('#settings-form');
  const onSubmit = async (ev) => {
    if (ev.submitter?.value !== 'ok') return;
    ev.preventDefault();
    try {
      const saved = await api('POST', '/api/settings', {
        authorName: nameIn.value,
        authorEmail: emailIn.value,
        trackRevisions: trackIn.checked,
        stampXmlMetadata: stampIn.checked,
      });
      S.settings = saved.settings;
      updateSettingsBtn();
      dlg.close('ok');
      const id = formatIdentity(saved.settings.authorName, saved.settings.authorEmail);
      toast(id ? `Settings saved (${id})` : 'Settings saved');
    } catch (e) { fail(e); }
  };
  form.addEventListener('submit', onSubmit);
  dlg.addEventListener('close', () => form.removeEventListener('submit', onSubmit), { once: true });
  dlg.returnValue = '';
  dlg.showModal();
  nameIn.focus();
}

$('#settings')?.addEventListener('click', () => { openSettingsDialog().catch(fail); });
$('#flash')?.addEventListener('click', () => { openFlashDialog().catch(fail); });
$('#project').addEventListener('change', (ev) => openProject(ev.target.value).catch(fail));
$('#lang').addEventListener('change', (ev) => {
  S.lang = ev.target.value;
  renderBar();
  schedulePreview();
  if (S.activeDrawerTab === 'flow') renderFlow();
});
$('#new-project').addEventListener('click', async () => {
  const p = await ask('New project file (inside the workspace)', { value: 'app/app.xml', ok: 'Create project' });
  if (!p) return;
  try { await api('POST', '/api/projects', { path: p }); await loadProjects(p); toast(`Created ${p}`); } catch (e) { fail(e); }
});

// ---------- live updates ----------
function listen() {
  const es = new EventSource(`/api/events?token=${encodeURIComponent(token)}`);
  let connectedOnce = false;
  es.addEventListener('open', () => {
    if (!connectedOnce) { connectedOnce = true; return; }
    loadSettings().catch(() => {});
    if (S.path) refresh().catch(() => {});
    else loadProjects().catch(() => {});
  });
  es.addEventListener('change', async (m) => {
    const ev = JSON.parse(m.data);
    if (ev.why === 'settings') {
      loadSettings().catch(() => {});
      return;
    }
    if (ev.why === 'delete') {
      if (ev.path === S.path) {
        S.path = null;
        S.doc = null;
        await loadProjects().catch(() => {});
      } else {
        const opt = [...$('#project').options].find((o) => o.value === ev.path);
        if (opt) opt.remove();
      }
      return;
    }
    if (ev.path === S.path && ev.why === 'asset') clearImgCache();
    if (ev.path === S.path && ev.rev !== S.doc?.rev) await refresh().catch(() => {});
    if (ev.why === 'save' || ev.why === 'edit') {
      const opt = [...$('#project').options].find((o) => o.value === ev.path);
      if (!opt) loadProjects(S.path).catch(() => {});
    }
  });
  es.addEventListener('flash-log', (m) => {
    try { S.onFlashLog?.(JSON.parse(m.data)); } catch { /* ignore */ }
  });
}

// ---------- start ----------
(async () => {
  if (!token) { $('#stage-status').textContent = 'Open the link printed by oe-studio serve (it carries the access token).'; return; }
  try {
    S.schema = await api('GET', '/api/schema');
    const bv = $('#brand-ver');
    if (bv && S.schema?.studioVersion) bv.textContent = `v${S.schema.studioVersion}`;
    S.boards = (await api('GET', '/api/boards')).boards;
    renderPalette();
    await loadSettings();
    await loadProjects();
    listen();
    if (!S.settings?.authorName && !S.settings?.authorEmail && !store.get('oe-identity-prompted', '')) {
      store.set('oe-identity-prompted', '1');
      openSettingsDialog({ firstRun: true }).catch(() => {});
    }
  } catch (e) {
    $('#stage-status').textContent = e.status === 401 ? 'The access token is wrong or expired: open the link oe-studio serve printed.' : e.message;
    $('#stage-status').className = 'stage-status fault';
  }
})();
