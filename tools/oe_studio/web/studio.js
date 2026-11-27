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

async function api(method, route, body) {
  const res = await fetch(route, {
    method, headers: { Authorization: `Bearer ${token}`, ...(body ? { 'Content-Type': 'application/json' } : {}) },
    body: body ? JSON.stringify(body) : undefined,
  });
  const data = (res.headers.get('content-type') || '').includes('json') ? await res.json() : null;
  if (!res.ok) { const e = new Error(data?.error || `${res.status}`); e.status = res.status; e.data = data; throw e; }
  return data;
}

// ---------- state ----------
const store = { get: (k, d) => { try { return localStorage.getItem(k) ?? d; } catch { return d; } }, set: (k, v) => { try { localStorage.setItem(k, v); } catch { /* private mode */ } } };
const S = { boards: [], grid: store.get('oe-grid', '0') === '1', gridSize: Number(store.get('oe-grid-size', '8')), schema: null, path: null, doc: null, page: null, lang: '', sel: null, rects: [], nodes: new Map(), byLC: new Map(), thumbs: new Map(), previewSeq: 0 };

function toast(msg, fault = false) {
  const t = $('#toast');
  t.textContent = msg;
  t.className = `toast show${fault ? ' fault' : ''}`;
  clearTimeout(toast.t);
  toast.t = setTimeout(() => { t.className = 'toast'; }, fault ? 6000 : 2600);
}
const fail = (e) => toast(e.message || String(e), true);

/** Ask for one line of text in a modal dialog; resolves to the text, or null when cancelled. */
function ask(title, { value = '', placeholder = '', ok = 'OK' } = {}) {
  const d = $('#ask');
  $('#ask-title').textContent = title;
  const input = $('#ask-input');
  input.value = value;
  input.placeholder = placeholder;
  $('#ask-ok').textContent = ok;
  d.returnValue = '';
  d.showModal();
  input.select();
  return new Promise((resolve) => d.addEventListener('close', () => resolve(d.returnValue === 'ok' ? input.value : null), { once: true }));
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

// ---------- loading ----------
async function loadProjects(select) {
  const { projects } = await api('GET', '/api/projects');
  const sel = $('#project');
  sel.replaceChildren(...projects.map((p) => el('option', { value: p.path }, `${p.path}${p.dirty ? ' •' : ''}`)));
  if (!projects.length) { $('#stage-status').textContent = 'No projects here yet. Create one with New.'; return; }
  const want = select || sessionStorage.getItem('oe-path') || projects[0].path;
  sel.value = projects.some((p) => p.path === want) ? want : projects[0].path;
  await openProject(sel.value);
}

async function openProject(path) {
  S.path = path;
  S.sel = null;
  S.thumbs.clear();
  sessionStorage.setItem('oe-path', path);
  const st = await api('GET', `/api/project?path=${encodeURIComponent(path)}`);
  S.page = st.pages.includes(S.page) ? S.page : st.pages[0] || null;
  apply(st);
}

function apply(st) {
  const prevRev = S.doc?.rev;
  S.doc = st;
  indexOutline(st.outline);
  if (S.page && !st.pages.includes(S.page)) S.page = st.pages[0] || null;
  if (S.sel && !S.nodes.has(S.sel)) S.sel = null;
  renderBar();
  renderCanvas();
  renderImages();
  renderInspector();
  renderProblems();
  if (document.activeElement !== $('#source')) $('#source').value = st.text;
  if (prevRev !== st.rev) { S.thumbs.clear(); schedulePreview(); renderFlow(); }
}

// ---------- top bar ----------
function renderBar() {
  const d = S.doc;
  $('#pages').replaceChildren(...d.pages.map((p) => el('button', { 'aria-current': p === S.page ? 'page' : null, onclick: () => { S.page = p; S.sel = null; renderBar(); renderInspector(); schedulePreview(); renderFlow(); } }, p)));
  const lang = $('#lang');
  lang.replaceChildren(el('option', { value: '' }, d.langs[0] || '—'), ...d.langs.slice(1).map((l) => el('option', { value: l }, l)));
  lang.value = d.langs.includes(S.lang) && S.lang !== d.langs[0] ? S.lang : '';
  $('#undo').disabled = !d.canUndo;
  $('#redo').disabled = !d.canRedo;
  const opt = [...$('#project').options].find((o) => o.value === S.path);
  if (opt) opt.textContent = `${S.path}${d.dirty ? ' •' : ''}`;
  const v = $('#version');
  v.textContent = `v${d.version} · rev ${d.rev}`;
  v.classList.toggle('dirty', d.dirty);
  const errs = d.diags.filter((x) => x.level === 'error').length;
  $('#problem-count').textContent = d.diags.length ? String(d.diags.length) : '';
  $('#export').disabled = errs > 0;
}

// ---------- board canvas & grid ----------
const panelOf = () => S.doc?.panel || { w: 466, h: 466, shape: 'round', board: null };
const scaleK = () => $('#screen').getBoundingClientRect().width / panelOf().w || 1; // The device may be scaled to fit
function renderCanvas() {
  const p = panelOf();
  const st = document.documentElement.style;
  st.setProperty('--pw', `${p.w}px`);
  st.setProperty('--ph', `${p.h}px`);
  st.setProperty('--pwn', String(Math.max(p.w, p.h)));
  st.setProperty('--pr', p.shape === 'round' ? '50%' : '18px');
  st.setProperty('--grid', `${S.gridSize}px`);
  $('#grid').hidden = !S.grid;
  $('#grid-on').checked = S.grid;
  $('#grid-size').value = String(S.gridSize);
  const sel = $('#board');
  const known = S.boards.find((b) => b.id === p.board);
  const custom = `custom:${p.w}x${p.h}:${p.shape}`;
  sel.replaceChildren(
    ...S.boards.map((b) => el('option', { value: b.id }, `${b.vendor} ${b.name} · ${b.w}×${b.h} ${b.shape}${b.firmware ? '' : ' (preview)'}`)),
    el('option', { value: known ? 'custom' : custom }, known ? 'Custom size…' : `Custom · ${p.w}×${p.h} ${p.shape}`),
    ...(known ? [] : [el('option', { value: 'custom' }, 'Other custom size…')]));
  sel.value = known ? known.id : custom;
}
const snap = (v) => (S.grid ? Math.round(v / S.gridSize) * S.gridSize : v);
$('#grid-on').addEventListener('change', (ev) => { S.grid = ev.target.checked; store.set('oe-grid', S.grid ? '1' : '0'); renderCanvas(); });
$('#grid-size').addEventListener('change', (ev) => { S.gridSize = Number(ev.target.value) || 8; store.set('oe-grid-size', String(S.gridSize)); renderCanvas(); });
$('#board').addEventListener('change', async (ev) => {
  let w, h, shape, board = null;
  const v = ev.target.value;
  if (v === 'custom') {
    const ans = await ask('Panel size and shape, for example 320x240 rect or 240 round', { value: `${panelOf().w}x${panelOf().h} ${panelOf().shape}`, ok: 'Use this canvas' });
    const m = ans && /^\s*(\d+)\s*(?:[x×]\s*(\d+))?\s*(round|rect)\s*$/i.exec(ans);
    if (!m) { if (ans !== null) toast('Write WxH round|rect, for example 320x240 rect', true); renderCanvas(); return; }
    w = Number(m[1]); h = Number(m[2] || m[1]); shape = m[3].toLowerCase();
  } else if (v.startsWith('custom:')) { renderCanvas(); return; } else {
    const b = S.boards.find((x) => x.id === v);
    ({ w, h, shape } = b);
    board = b.id;
  }
  const panel = [...S.nodes.values()].find((n) => n.name === 'panel' && n.parent?.name === 'oe-project');
  const attrs = { board, w, h, shape };
  const ops = panel
    ? Object.entries(attrs).map(([attr, value]) => ({ op: 'set', node: panel.path, attr, value }))
    : [{ op: 'add', parent: '', index: 0, xml: `<panel${board ? ` board="${board}"` : ''} w="${w}" h="${h}" shape="${shape}"/>` }];
  if (await edit(ops)) toast(`Canvas: ${w}×${h} ${shape}${board ? ` (${board})` : ''}`);
});

// ---------- images ----------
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
    fig.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') placeImage(a.name, panelOf().w / 2, panelOf().h / 2, img.naturalWidth, img.naturalHeight); });
    return fig;
  }));
}
const imgCache = new Map();
async function authedImage(img, url) {
  if (imgCache.has(url)) { img.src = imgCache.get(url); return; }
  try {
    const res = await fetch(url, { headers: { Authorization: `Bearer ${token}` } });
    if (!res.ok) return;
    const obj = URL.createObjectURL(await res.blob());
    imgCache.set(url, obj);
    img.src = obj;
  } catch { /* shown empty */ }
}
async function placeImage(name, cx, cy, w, h) {
  if (!S.page) return;
  const x = snap(Math.round(cx - (w || 0) / 2)), y = snap(Math.round(cy - (h || 0) / 2));
  const st = await edit([{ op: 'add', parent: pageNode(S.page).path, xml: `<image src="${name}" x="${x}" y="${y}"/>` }]);
  if (st) { const p = S.nodes.get(pageNode(S.page).path); if (p) select(p.children[p.children.length - 1].path); toast(`Placed ${name} at ${x},${y}`); }
}
$('#upload').addEventListener('change', async (ev) => {
  const f = ev.target.files[0];
  ev.target.value = '';
  if (!f) return;
  const base = f.name.replace(/\.png$/i, '').replace(/[^A-Za-z0-9_]/g, '_').replace(/^(\d)/, 'img_$1').slice(0, 40) || 'image';
  const name = await ask('Image name (used in the XML and the generated C)', { value: base, ok: 'Add image' });
  if (!name) return;
  const data = await new Promise((resolve, reject) => { const r = new FileReader(); r.onload = () => resolve(String(r.result).split(',')[1]); r.onerror = reject; r.readAsDataURL(f); });
  try {
    const st = await api('POST', '/api/assets', { path: S.path, name, data, rev: S.doc.rev });
    apply(st);
    toast(`Added ${st.asset.file} (${st.asset.w}×${st.asset.h}, ${Math.round(st.asset.bytes / 1024)} KB in flash). Drag it onto the screen.`);
  } catch (e) { fail(e); }
});
const ov = $('#overlay');
ov.addEventListener('dragover', (ev) => { if (ev.dataTransfer.types.includes('application/x-oe-asset')) { ev.preventDefault(); ov.classList.add('drop'); } });
ov.addEventListener('dragleave', () => ov.classList.remove('drop'));
ov.addEventListener('drop', (ev) => {
  ov.classList.remove('drop');
  const raw = ev.dataTransfer.getData('application/x-oe-asset');
  if (!raw) return;
  ev.preventDefault();
  const a = JSON.parse(raw);
  const r = $('#screen').getBoundingClientRect(), k = scaleK();
  placeImage(a.name, (ev.clientX - r.left) / k, (ev.clientY - r.top) / k, a.w, a.h);
});

// ---------- palette ----------
const STARTERS = {
  label: ' text="Label"', button: ' text="Button"', checkbox: ' text="Option"', dropdown: ' options="One|Two|Three"', roller: ' options="One|Two|Three" rows="3"',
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
  const w = S.schema.widgets;
  $('#palette').replaceChildren(...Object.entries(w).map(([k, spec]) => el('button', { title: spec.desc, onclick: () => addWidget(k) }, k, el('small', {}, spec.desc))));
}
async function addWidget(kind) {
  if (!S.page) { toast('Add a page first', true); return; }
  const spec = S.schema.widgets[kind];
  let parent = pageNode(S.page);
  const sel = S.sel && S.nodes.get(S.sel);
  if (sel && CONTAINERS.has(sel.name) && pageOf(sel)?.attrs.name === S.page) parent = sel;
  const size = (v) => (v === undefined || v === 'content' ? '' : v);
  const w = size(spec.w), h = size(spec.h);
  const geo = parent.attrs.flow && parent.attrs.flow !== 'none' ? '' : ' x="center" y="center"';
  const xml = `<${kind}${geo}${w ? ` w="${w}"` : ''}${h ? ` h="${h}"` : ''}${STARTERS[kind] || ''}${STARTER_KIDS[kind] ? `>${STARTER_KIDS[kind]}</${kind}>` : '/>'}`;
  const st = await edit([{ op: 'add', parent: parent.path, xml }]);
  if (st) {
    const p = S.nodes.get(parent.path);
    if (p) select(p.children[p.children.length - 1].path);
  }
}

// ---------- edits ----------
async function edit(ops) {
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

// ---------- preview ----------
function schedulePreview() {
  clearTimeout(schedulePreview.t);
  schedulePreview.t = setTimeout(renderPreview, 120);
}
async function renderPreview() {
  if (!S.path || !S.page) return;
  const seq = ++S.previewSeq;
  const status = $('#stage-status');
  const errs = S.doc.diags.filter((d) => d.level === 'error');
  if (errs.length) { status.textContent = `Fix ${errs.length} error${errs.length > 1 ? 's' : ''} to see the screen (Problems tab)`; status.className = 'stage-status fault'; return; }
  status.textContent = 'Rendering…';
  status.className = 'stage-status';
  try {
    const q = new URLSearchParams({ path: S.path, page: S.page, format: 'json' });
    if (S.lang) q.set('lang', S.lang);
    const r = await api('GET', `/api/preview?${q}`);
    if (seq !== S.previewSeq) return;
    $('#screen').src = `data:image/png;base64,${r.png}`;
    S.rects = r.rects;
    S.thumbs.set(`${S.page}|${S.lang}`, r.png);
    status.textContent = `${r.page} · ${r.rects.length} objects · pool ${r.pool.used}/${r.pool.max}${r.pool.full ? ' · POOL FULL: widgets are missing' : ''}`;
    status.className = r.pool.full ? 'stage-status fault' : 'stage-status';
    renderOverlay();
    renderFlow();
  } catch (e) {
    if (seq !== S.previewSeq) return;
    status.textContent = e.message.split('\n')[0];
    status.className = 'stage-status fault';
  }
}

function renderOverlay() {
  const ov = $('#overlay');
  const boxes = [];
  // Smallest last, so nested widgets sit on top of their containers
  const rects = S.rects.filter((r) => r.type !== 'screen' && !r.hidden).sort((a, b) => b.w * b.h - a.w * a.h);
  const seen = new Set();
  for (const r of rects) {
    const n = S.byLC.get(`${r.line}:${r.col}`);
    if (!n || seen.has(n.path) || inPartDef(n)) continue;
    seen.add(n.path);
    const b = el('div', { class: `box${n.path === S.sel ? ' sel' : ''}`, 'data-path': n.path, 'data-tag': n.attrs.id || n.name });
    Object.assign(b.style, { left: `${r.x}px`, top: `${r.y}px`, width: `${r.w}px`, height: `${r.h}px` });
    boxes.push(b);
  }
  ov.replaceChildren(...boxes);
}
const rectOf = (path) => {
  const n = S.nodes.get(path);
  return n && S.rects.find((r) => r.line === n.line && r.col === n.col);
};

// ---------- selection, drag, keys ----------
function select(path) {
  S.sel = path;
  const n = path && S.nodes.get(path);
  if (n) { const p = pageOf(n); if (p && p.attrs.name !== S.page) { S.page = p.attrs.name; renderBar(); schedulePreview(); } }
  renderOverlay();
  renderInspector();
}

let drag = null;
$('#overlay').addEventListener('pointerdown', (ev) => {
  const b = ev.target.closest('.box');
  if (!b) { select(null); return; }
  const path = b.dataset.path;
  if (path !== S.sel) { select(path); return; }
  drag = { path, x0: ev.clientX, y0: ev.clientY, box: b, left: parseFloat(b.style.left), top: parseFloat(b.style.top) };
  b.setPointerCapture(ev.pointerId);
});
$('#overlay').addEventListener('pointermove', (ev) => {
  if (!drag) return;
  const k = scaleK();
  drag.box.style.left = `${drag.left + (ev.clientX - drag.x0) / k}px`;
  drag.box.style.top = `${drag.top + (ev.clientY - drag.y0) / k}px`;
});
$('#overlay').addEventListener('pointerup', (ev) => {
  if (!drag) return;
  const k = scaleK();
  const dx = Math.round((ev.clientX - drag.x0) / k), dy = Math.round((ev.clientY - drag.y0) / k);
  const path = drag.path;
  drag = null;
  if (dx || dy) moveBy(path, dx, dy);
});

function moveBy(path, dx, dy) {
  const n = S.nodes.get(path);
  if (!n) return;
  if (n.parent && n.parent.attrs.flow && n.parent.attrs.flow !== 'none') { toast(`It is laid out by its parent's flow; reorder it or set flow="none"`, true); renderOverlay(); return; }
  const ops = [];
  const axis = (a, d) => {
    if (!d) return;
    const v = n.attrs[a];
    if (v === 'center') { if (Math.abs(d) > 6) toast(`${a} is "center"; type a number in the inspector to move it that way`); return; }
    const cur = v === undefined ? 0 : Number(v);
    if (Number.isNaN(cur)) return;
    const next = snap(cur + d); // With the grid on, positions land on grid lines
    if (next !== cur) ops.push({ op: 'set', node: path, attr: a, value: next });
  };
  axis('x', dx);
  axis('y', dy);
  if (ops.length) edit(ops); else renderOverlay();
}

document.addEventListener('keydown', (ev) => {
  const typing = ev.target.matches('input, textarea, select');
  const mod = ev.metaKey || ev.ctrlKey;
  if (mod && ev.key.toLowerCase() === 's') { ev.preventDefault(); save(); return; }
  if (typing) return;
  if (mod && ev.key.toLowerCase() === 'z') { ev.preventDefault(); (ev.shiftKey ? redo : undo)(); return; }
  if (!S.sel) return;
  const step = S.grid ? S.gridSize * (ev.shiftKey ? 2 : 1) : ev.shiftKey ? 10 : 1;
  const k = { ArrowLeft: [-step, 0], ArrowRight: [step, 0], ArrowUp: [0, -step], ArrowDown: [0, step] }[ev.key];
  if (k) { ev.preventDefault(); moveBy(S.sel, k[0], k[1]); return; }
  if (ev.key === 'Delete' || ev.key === 'Backspace') { ev.preventDefault(); removeSel(); }
  if (ev.key === 'Escape') select(null);
});

async function removeSel() {
  const n = S.sel && S.nodes.get(S.sel);
  if (!n || n.name === 'oe-project') return;
  S.sel = null;
  await edit([{ op: 'remove', node: n.path }]);
}

// ---------- inspector ----------
function attrNames(n) {
  const sc = S.schema;
  const w = sc.widgets[n.name], sub = sc.sub[n.name], pr = sc.project[n.name];
  const names = new Set([...Object.keys(w ? { ...sc.common, ...w.attrs } : sub ? sub.attrs : pr ? pr.attrs : {})]);
  if (w?.link) names.add('link');
  if (w || n.name === 'page' || n.name === 'look' || sub?.container) for (const p of Object.keys(sc.look)) names.add(p);
  return [...names];
}
function renderInspector() {
  const box = $('#inspector');
  const n = S.sel && S.nodes.get(S.sel);
  if (!n) {
    box.className = 'empty';
    box.textContent = 'Nothing selected. Click a widget on the screen, or a page in the flow.';
    return;
  }
  box.className = '';
  const desc = S.schema.widgets[n.name]?.desc || S.schema.sub[n.name] && `inside <${S.schema.sub[n.name].parents}>` || '';
  const rows = Object.entries(n.attrs).map(([k, v]) => {
    const input = el('input', { value: v, 'aria-label': k });
    const commit = () => { if (input.value !== v) edit([{ op: 'set', node: n.path, attr: k, value: input.value === '' ? null : input.value }]); };
    input.addEventListener('change', commit);
    input.addEventListener('keydown', (ev) => { if (ev.key === 'Enter') input.blur(); });
    return [el('label', { title: k }, k), input, el('button', { class: 'x', title: `Remove ${k}`, onclick: () => edit([{ op: 'set', node: n.path, attr: k, value: null }]) }, '×')];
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
    el('div', { class: 'node-title' }, n.attrs.id || n.attrs.name || `<${n.name}>`),
    el('div', { class: 'node-sub' }, `<${n.name}> · line ${n.line}${desc ? ` · ${desc}` : ''}`),
    el('div', { class: 'attrs' }, rows.flat()),
    el('div', { class: 'add-attr' }, add, el('button', { class: 'ghost', onclick: addGo }, 'Add')),
    el('datalist', { id: listId }, attrNames(n).filter((a) => !(a in n.attrs)).map((a) => el('option', { value: `${a}=` }))),
    diags.length ? el('ul', { class: 'node-diags' }, diags.map((d) => el('li', {}, `${d.level}: ${d.msg}`))) : null,
    el('div', { class: 'node-actions' },
      n.name !== 'oe-project' ? el('button', { class: 'ghost', onclick: removeSel }, 'Delete') : null,
      n.parent ? el('button', { class: 'ghost', onclick: () => select(n.parent.path) }, 'Select parent') : null),
  ].filter(Boolean));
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
async function thumb(page) {
  const key = `${page}|${S.lang}`;
  if (S.thumbs.has(key)) return S.thumbs.get(key);
  const q = new URLSearchParams({ path: S.path, page, format: 'json', ms: '300' });
  if (S.lang) q.set('lang', S.lang);
  try { const r = await api('GET', `/api/preview?${q}`); S.thumbs.set(key, r.png); return r.png; } catch { return null; }
}
function renderFlow() {
  const g = $('#flow');
  if (!S.doc) return;
  const pages = S.doc.pages;
  const W = g.clientWidth || 800, H = Math.max(g.clientHeight || 180, 160);
  g.setAttribute('viewBox', `0 0 ${W} ${H}`);
  const R = Math.min(48, H / 2 - 26);
  const pos = {};
  pages.forEach((p, i) => { pos[p] = { x: ((i + 0.5) * W) / pages.length, y: H / 2 - 8 }; });
  const kids = [svg('defs')];
  const edges = flowEdges();
  const pairN = {};
  edges.forEach((e, i) => {
    const a = pos[e.from], b = pos[e.to];
    if (!a || !b) return;
    const k = `${e.from}>${e.to}`;
    const nth = (pairN[k] = (pairN[k] ?? -1) + 1); // Parallel flows between one pair fan out
    const bend = (a.x < b.x ? -1 : 1) * (R + 14 + nth * 22);
    const d = `M ${a.x} ${a.y - R * 0.3} C ${a.x} ${a.y + bend}, ${b.x} ${b.y + bend}, ${b.x} ${b.y - R * 0.3}`;
    const id = `w${i}`;
    kids.push(svg('path', { d, class: 'wire', 'marker-end': 'url(#arrow)' }));
    // The label follows a left-to-right copy of the curve so it never reads upside down
    const [l, r] = a.x <= b.x ? [a, b] : [b, a];
    kids.push(svg('path', { id, d: `M ${l.x} ${l.y - R * 0.3} C ${l.x} ${l.y + bend}, ${r.x} ${r.y + bend}, ${r.x} ${r.y - R * 0.3}`, fill: 'none', stroke: 'none' }));
    const t = svg('text', { class: 'wire-label', dy: bend > 0 ? 14 : -4 });
    const tp = svg('textPath', { href: `#${id}`, startOffset: '50%', 'text-anchor': 'middle' });
    tp.textContent = e.label;
    t.append(tp);
    kids.push(t);
  });
  const marker = svg('marker', { id: 'arrow', viewBox: '0 0 8 8', refX: 6, refY: 4, markerWidth: 7, markerHeight: 7, orient: 'auto' });
  marker.append(svg('path', { d: 'M0,0 L8,4 L0,8 z', fill: 'var(--kapton)' }));
  kids[0].append(marker);
  for (const p of pages) {
    const { x, y } = pos[p];
    const gN = svg('g', { class: `node${p === S.page ? ' cur' : ''}`, 'data-page': p, transform: `translate(${x},${y})`, tabindex: 0, role: 'button', 'aria-label': `Page ${p}` });
    const clip = svg('clipPath', { id: `c-${p}` });
    clip.append(svg('circle', { r: R }));
    kids[0].append(clip);
    gN.append(svg('circle', { class: 'rim', r: R + 2 }));
    const img = svg('image', { x: -R, y: -R, width: 2 * R, height: 2 * R, 'clip-path': `url(#c-${p})` });
    gN.append(img);
    const label = svg('text', { y: R + 18 });
    label.textContent = p;
    gN.append(label);
    kids.push(gN);
    thumb(p).then((png) => { if (png) img.setAttribute('href', `data:image/png;base64,${png}`); });
  }
  g.replaceChildren(...kids);
}
// Drag page → page to add a flow
let link = null;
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
  if (!moved || !to || to === from) { S.page = from; S.sel = null; renderBar(); renderInspector(); schedulePreview(); renderFlow(); return; }
  const idx = S.doc.pages.indexOf(from), tdx = S.doc.pages.indexOf(to);
  const anim = tdx > idx ? 'move-left' : 'move-right';
  const sel = S.sel && S.nodes.get(S.sel);
  if (sel && pageOf(sel)?.attrs.name === from && S.schema.widgets[sel.name]) {
    await edit([{ op: 'add', parent: sel.path, xml: `<on tap="go:${to} ${anim} 300"/>`, index: 0 }]);
    toast(`Tapping ${sel.attrs.id || sel.name} now goes to ${to}`);
  } else {
    await edit([{ op: 'add', parent: pageNode(from).path, xml: `<button x="center" y="380" w="160" h="50" text="${to}"><on tap="go:${to} ${anim} 300"/></button>` }]);
    toast(`Added a button on ${from} that goes to ${to}`);
  }
});
new ResizeObserver(() => renderFlow()).observe($('#flow'));

// ---------- source ----------
$('#source').addEventListener('input', () => {
  clearTimeout(renderBar.src);
  renderBar.src = setTimeout(async () => {
    try { apply(await api('POST', '/api/text', { path: S.path, rev: S.doc.rev, text: $('#source').value })); } catch (e) {
      if (e.status === 409) { toast('The project changed elsewhere; your source edit was not applied.', true); await refresh(); } else fail(e);
    }
  }, 450);
});

// ---------- history ----------
async function renderHistory() {
  const { history } = await api('GET', `/api/history?path=${encodeURIComponent(S.path)}`);
  const ol = $('#history');
  if (!history.length) { ol.replaceChildren(el('li', {}, 'No saved versions yet.')); $('#diff').textContent = ''; return; }
  ol.replaceChildren(...history.map((h) => el('li', { tabindex: 0, onclick: (ev) => showDiff(h.n, ev.currentTarget) },
    el('b', {}, `v${h.n}`), ` ${h.message || ''}`,
    el('span', {}, `${new Date(h.time).toLocaleString()} · ${h.bytes} bytes`),
    el('button', { class: 'ghost', onclick: async (ev) => { ev.stopPropagation(); try { apply(await api('POST', '/api/restore', { path: S.path, n: h.n })); toast(`Loaded v${h.n}. Save to keep it.`); } catch (e) { fail(e); } } }, 'Load this version'))));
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
  ul.replaceChildren(...ds.map((d) => el('li', { class: d.level, onclick: () => {
    const hit = [...S.nodes.values()].filter((x) => x.line <= d.line).sort((a, b) => b.line - a.line || b.col - a.col)[0];
    if (hit) select(hit.path);
  } }, el('code', {}, `${d.line}:${d.col}`), d.msg)));
}

// ---------- tabs ----------
for (const t of document.querySelectorAll('[role=tab]')) {
  t.addEventListener('click', () => {
    for (const x of document.querySelectorAll('[role=tab]')) x.setAttribute('aria-selected', x === t ? 'true' : 'false');
    for (const p of document.querySelectorAll('.pane')) p.hidden = p.dataset.pane !== t.dataset.tab;
    if (t.dataset.tab === 'history') renderHistory().catch(fail);
    if (t.dataset.tab === 'flow') renderFlow();
  });
}

// ---------- actions ----------
async function undo() { try { apply(await api('POST', '/api/undo', { path: S.path })); } catch (e) { if (e.status !== 409) fail(e); } }
async function redo() { try { apply(await api('POST', '/api/redo', { path: S.path })); } catch (e) { if (e.status !== 409) fail(e); } }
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
$('#project').addEventListener('change', (ev) => openProject(ev.target.value).catch(fail));
$('#lang').addEventListener('change', (ev) => { S.lang = ev.target.value; S.thumbs.clear(); schedulePreview(); renderFlow(); });
$('#new-project').addEventListener('click', async () => {
  const p = await ask('New project file (inside the workspace)', { value: 'app/app.xml', ok: 'Create project' });
  if (!p) return;
  try { await api('POST', '/api/projects', { path: p }); await loadProjects(p); toast(`Created ${p}`); } catch (e) { fail(e); }
});

// ---------- live updates ----------
function listen() {
  const es = new EventSource(`/api/events?token=${encodeURIComponent(token)}`);
  es.addEventListener('change', async (m) => {
    const ev = JSON.parse(m.data);
    if (ev.path === S.path && ev.rev !== S.doc?.rev) await refresh().catch(() => {});
    if (ev.why === 'save' || ev.why === 'edit') {
      const opt = [...$('#project').options].find((o) => o.value === ev.path);
      if (!opt) loadProjects(S.path).catch(() => {});
    }
  });
}

// ---------- start ----------
(async () => {
  if (!token) { $('#stage-status').textContent = 'Open the link printed by oe-studio serve (it carries the access token).'; return; }
  try {
    S.schema = await api('GET', '/api/schema');
    S.boards = (await api('GET', '/api/boards')).boards;
    renderPalette();
    await loadProjects();
    listen();
  } catch (e) {
    $('#stage-status').textContent = e.status === 401 ? 'The access token is wrong or expired: open the link oe-studio serve printed.' : e.message;
    $('#stage-status').className = 'stage-status fault';
  }
})();
