// Workspace: the projects under one directory, their in-memory working copies (with revision
// numbers and undo / redo), versioned saves and every studio operation. The HTTP server and
// the MCP server are thin layers over this class.
//
// Versioning: saving <dir>/<file>.xml writes the file (atomically) and a copy to
// <dir>/.oe-history/<file>/<n>.xml with an entry in index.json { n, time, message, bytes };
// the root's version attribute is n. A save names the version it started from (baseVersion);
// a mismatch means someone saved in between, and the save is refused (409) with the newer one.

import fs from 'node:fs';
import path from 'node:path';
import { EventEmitter } from 'node:events';
import { parseXml, serializeXml, XmlError } from './xml.js';
import { analyze } from './analyze.js';
import { generate, eventsStubs } from './gen.js';
import { apply, outline, EditError } from './edit.js';
import { unifiedDiff } from './diff.js';
import { describe } from './schema.js';
import { decodePng } from './png.js';

export class StudioError extends Error {
  constructor(msg, status = 400, extra = {}) { super(msg); this.status = status; Object.assign(this, extra); }
}

const SKIP_DIRS = new Set(['node_modules', '.git', '.oe-history', '.oe-studio', 'gen', 'build', 'managed_components']);
const MAX_FILE = 4 * 1024 * 1024;
const UNDO_DEPTH = 100;

const TEMPLATE = (name) => `<?xml version="1.0" encoding="UTF-8"?>
<oe-project name="${name}" version="0">
  <panel w="466" h="466" shape="round"/>
  <theme>
    <value name="accent" type="color" v="#36D1DC"/>
  </theme>
  <page name="home" keep="true">
    <label x="center" y="center" text="Hello" text-color="$accent" font="28"/>
  </page>
</oe-project>
`;

function atomicWrite(file, text) {
  const tmp = `${file}.tmp-${process.pid}-${Date.now()}`;
  fs.writeFileSync(tmp, text);
  fs.renameSync(tmp, file);
}

/** Set the root element's version attribute without reformatting the rest of the text. */
export function setRootVersion(text, n) {
  const m = /<oe-project\b[^>]*>/.exec(text);
  if (!m) throw new StudioError('no <oe-project> element');
  const tag = m[0];
  const next = /\sversion\s*=\s*("[^"]*"|'[^']*')/.test(tag)
    ? tag.replace(/(\sversion\s*=\s*)("[^"]*"|'[^']*')/, `$1"${n}"`)
    : tag.replace(/^<oe-project\b/, `<oe-project version="${n}"`);
  return text.slice(0, m.index) + next + text.slice(m.index + tag.length);
}

export class Workspace extends EventEmitter {
  constructor(dir) {
    super();
    if (!fs.existsSync(dir) || !fs.statSync(dir).isDirectory()) throw new StudioError(`${dir} is not a directory`);
    this.root = fs.realpathSync(dir);
    this.docs = new Map();
  }

  /** Resolve a workspace-relative .xml path; refuses anything outside the workspace. */
  file(rel, { mustExist = true } = {}) {
    if (typeof rel !== 'string' || !rel || rel.includes('\0')) throw new StudioError('path is required');
    if (path.isAbsolute(rel)) throw new StudioError('paths are relative to the workspace');
    if (!rel.endsWith('.xml')) throw new StudioError('projects are .xml files');
    const parts = rel.split(/[\\/]/);
    if (parts.some((p) => p === '..' || SKIP_DIRS.has(p))) throw new StudioError(`'${rel}' is not a project path`);
    const abs = path.resolve(this.root, rel);
    // The nearest existing ancestor must resolve (symlinks followed) inside the workspace
    let anc = path.dirname(abs);
    const missing = [];
    while (!fs.existsSync(anc)) { missing.unshift(path.basename(anc)); anc = path.dirname(anc); }
    const realAnc = fs.realpathSync(anc);
    if (realAnc !== this.root && !realAnc.startsWith(this.root + path.sep)) throw new StudioError(`'${rel}' is outside the workspace`, 403);
    const real = path.join(realAnc, ...missing, path.basename(abs));
    if (fs.existsSync(real)) {
      const st = fs.lstatSync(real);
      if (st.isSymbolicLink()) {
        const t = fs.realpathSync(real);
        if (t !== this.root && !t.startsWith(this.root + path.sep)) throw new StudioError(`'${rel}' links outside the workspace`, 403);
      }
      if (fs.statSync(real).size > MAX_FILE) throw new StudioError(`'${rel}' is larger than 4 MB`);
    } else if (mustExist) throw new StudioError(`no project '${rel}'`, 404);
    return { abs: real, rel: path.relative(this.root, real).split(path.sep).join('/') };
  }

  /** Projects (XML files whose root is <oe-project>), up to three directories deep. */
  list() {
    const out = [];
    const walk = (dir, depth) => {
      let ents;
      try { ents = fs.readdirSync(dir, { withFileTypes: true }); } catch { return; }
      for (const e of ents.sort((a, b) => a.name.localeCompare(b.name))) {
        if (e.name.startsWith('.') && e.name !== '.') continue;
        const f = path.join(dir, e.name);
        if (e.isDirectory()) { if (depth < 3 && !SKIP_DIRS.has(e.name)) walk(f, depth + 1); continue; }
        if (!e.isFile() || !e.name.endsWith('.xml')) continue;
        let head = '';
        try { const fd = fs.openSync(f, 'r'); const b = Buffer.alloc(4096); const n = fs.readSync(fd, b, 0, 4096, 0); fs.closeSync(fd); head = b.toString('utf8', 0, n); } catch { continue; }
        if (!/<oe-project\b/.test(head)) continue;
        const rel = path.relative(this.root, f).split(path.sep).join('/');
        const name = /<oe-project\b[^>]*\bname\s*=\s*"([^"]*)"/.exec(head)?.[1] ?? null;
        const doc = this.docs.get(rel);
        out.push({ path: rel, name, version: this.diskVersion(rel), dirty: !!doc?.dirty });
      }
    };
    walk(this.root, 0);
    return out;
  }

  historyDir(rel) {
    const { abs } = this.file(rel, { mustExist: false });
    return path.join(path.dirname(abs), '.oe-history', path.basename(abs, '.xml'));
  }

  historyIndex(rel) {
    const f = path.join(this.historyDir(rel), 'index.json');
    if (!fs.existsSync(f)) return [];
    try { const v = JSON.parse(fs.readFileSync(f, 'utf8')); return Array.isArray(v) ? v : []; } catch { return []; }
  }

  diskVersion(rel) {
    const idx = this.historyIndex(rel);
    const fromIdx = idx.length ? Math.max(...idx.map((e) => e.n)) : 0;
    let fromAttr = 0;
    try {
      const { abs } = this.file(rel);
      const m = /<oe-project\b[^>]*\bversion\s*=\s*"(\d+)"/.exec(fs.readFileSync(abs, 'utf8').slice(0, 8192));
      if (m) fromAttr = Number(m[1]);
    } catch { /* new file */ }
    return Math.max(fromIdx, fromAttr);
  }

  doc(rel) {
    const { abs, rel: norm } = this.file(rel);
    let d = this.docs.get(norm);
    if (!d) {
      const text = fs.readFileSync(abs, 'utf8');
      d = { path: norm, abs, text, rev: 1, baseVersion: this.diskVersion(norm), undo: [], redo: [], dirty: false };
      this.docs.set(norm, d);
    }
    return d;
  }

  /** Analysis of a working copy (diagnostics + model), cached per revision. */
  analysis(d) {
    if (d._an && d._an.rev === d.rev) return d._an;
    const r = analyze(d.text, { file: d.path, dir: path.dirname(d.abs), root: this.root }); // Includes stay inside the workspace
    d._an = { rev: d.rev, ...r };
    return d._an;
  }

  state(d, { full = true } = {}) {
    const an = this.analysis(d);
    const out = { path: d.path, rev: d.rev, version: d.baseVersion, dirty: d.dirty, canUndo: d.undo.length > 0, canRedo: d.redo.length > 0, diags: an.diags };
    if (full) {
      out.text = d.text;
      out.outline = an.root ? outline(an.root) : null;
      out.pages = an.model ? an.model.pages.map((p) => p.name) : [];
      out.target = an.model?.target || null;
      out.vars = an.model ? Object.fromEntries(Object.entries(an.model.vars).map(([k, v]) => [k, {
        name: k,
        type: v.type,
        init: v.type === 'color' ? `#${v.init.toString(16).toUpperCase().padStart(6, '0')}` : v.init,
        ...(v.min !== undefined ? { min: v.min } : {}),
        ...(v.max !== undefined ? { max: v.max } : {}),
      }])) : {};
      out.langs = an.model?.strings?.langs || [];
      out.panel = an.model?.panel || null;
      out.assets = an.model ? Object.entries(an.model.assets).map(([name, a]) => ({ name, file: a.file })) : [];
    }
    return out;
  }

  get(rel) { return this.state(this.doc(rel)); }

  _commit(d, text, why) {
    if (text === d.text) return;
    d.undo.push(d.text);
    if (d.undo.length > UNDO_DEPTH) d.undo.shift();
    d.redo = [];
    d.text = text;
    d.rev++;
    d.dirty = true;
    this.emit('change', { path: d.path, rev: d.rev, why });
  }

  _checkRev(d, rev) {
    if (rev !== undefined && rev !== null && Number(rev) !== d.rev) throw new StudioError(`the project changed (revision ${d.rev}, you edited ${rev})`, 409, { rev: d.rev });
  }

  /** Structured edit (lib/edit.js ops) on the working copy. */
  edit(rel, ops, { rev } = {}) {
    const d = this.doc(rel);
    this._checkRev(d, rev);
    let root;
    const onlyText = Array.isArray(ops) && ops.length && ops.every((o) => o && o.op === 'text');
    if (!onlyText) {
      try { root = parseXml(d.text); } catch (e) {
        if (e instanceof XmlError) throw new StudioError(`the project text is not well-formed XML (${e.message}); fix it in the source first`);
        throw e;
      }
    } else root = { type: 'element', name: 'oe-project', attrs: [], children: [] };
    try { root = apply(root, ops); } catch (e) {
      if (e instanceof EditError) throw new StudioError(e.message, e.status);
      throw e;
    }
    this._commit(d, serializeXml(root), 'edit');
    return this.state(d);
  }

  /** Replace the working text verbatim (the source editor; may be ill-formed while typing). */
  setText(rel, text, { rev } = {}) {
    if (typeof text !== 'string') throw new StudioError('text must be a string');
    if (Buffer.byteLength(text) > MAX_FILE) throw new StudioError('text is larger than 4 MB');
    const d = this.doc(rel);
    this._checkRev(d, rev);
    this._commit(d, text, 'text');
    return this.state(d);
  }

  undo(rel) {
    const d = this.doc(rel);
    if (!d.undo.length) throw new StudioError('nothing to undo', 409);
    d.redo.push(d.text);
    d.text = d.undo.pop();
    d.rev++;
    d.dirty = true;
    this.emit('change', { path: d.path, rev: d.rev, why: 'undo' });
    return this.state(d);
  }

  redo(rel) {
    const d = this.doc(rel);
    if (!d.redo.length) throw new StudioError('nothing to redo', 409);
    d.undo.push(d.text);
    d.text = d.redo.pop();
    d.rev++;
    d.dirty = true;
    this.emit('change', { path: d.path, rev: d.rev, why: 'redo' });
    return this.state(d);
  }

  /** Discard unsaved changes (reload from disk). */
  revert(rel) {
    const { rel: norm } = this.file(rel);
    const old = this.docs.get(norm);
    this.docs.delete(norm);
    const d = this.doc(norm);
    if (old) d.rev = old.rev + 1;
    this.emit('change', { path: d.path, rev: d.rev, why: 'revert' });
    return this.state(d);
  }

  save(rel, { message = '', baseVersion } = {}) {
    const d = this.doc(rel);
    const disk = this.diskVersion(d.path);
    const base = baseVersion ?? d.baseVersion;
    if (Number(base) !== disk) throw new StudioError(`version ${disk} was saved since you started from ${base}`, 409, { version: disk });
    try { parseXml(d.text); } catch (e) {
      if (e instanceof XmlError) throw new StudioError(`not saved: the text is not well-formed XML (${e.message})`);
      throw e;
    }
    const n = disk + 1;
    const text = setRootVersion(d.text, n);
    const hdir = this.historyDir(d.path);
    fs.mkdirSync(hdir, { recursive: true });
    fs.writeFileSync(path.join(hdir, `${n}.xml`), text);
    const idx = this.historyIndex(d.path);
    idx.push({ n, time: new Date().toISOString(), message: String(message).slice(0, 500), bytes: Buffer.byteLength(text) });
    atomicWrite(path.join(hdir, 'index.json'), `${JSON.stringify(idx, null, 1)}\n`);
    atomicWrite(d.abs, text);
    if (text !== d.text) { d.text = text; d.rev++; }
    d.baseVersion = n;
    d.dirty = false;
    this.emit('change', { path: d.path, rev: d.rev, why: 'save', version: n });
    return this.state(d);
  }

  create(rel, { name } = {}) {
    const f = this.file(rel, { mustExist: false });
    if (fs.existsSync(f.abs)) throw new StudioError(`'${f.rel}' already exists`, 409);
    const nm = name || path.basename(f.abs, '.xml').replace(/[^A-Za-z0-9_]/g, '_').replace(/^(\d)/, '_$1');
    if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(nm)) throw new StudioError('name must be a C identifier');
    fs.mkdirSync(path.dirname(f.abs), { recursive: true });
    fs.writeFileSync(f.abs, TEMPLATE(nm), { flag: 'wx' });
    return this.save(f.rel, { message: 'created', baseVersion: 0 });
  }

  history(rel) {
    this.file(rel);
    return this.historyIndex(rel).slice().reverse();
  }

  versionText(rel, n) {
    const d = this.doc(rel);
    if (n === 'working') return d.text;
    if (n === 'disk') return fs.readFileSync(d.abs, 'utf8');
    const k = Number(n);
    if (!Number.isInteger(k) || k < 1) throw new StudioError('a version is a positive integer, working or disk');
    const f = path.join(this.historyDir(rel), `${k}.xml`);
    if (!fs.existsSync(f)) throw new StudioError(`no version ${k}`, 404);
    return fs.readFileSync(f, 'utf8');
  }

  diff(rel, a, b) {
    return unifiedDiff(this.versionText(rel, a), this.versionText(rel, b), { from: `${rel}@${a}`, to: `${rel}@${b}` });
  }

  /** Load an old version into the working copy (save to make it the newest version). */
  restore(rel, n) {
    return this.setText(rel, setRootVersion(this.versionText(rel, n), this.doc(rel).baseVersion));
  }

  validate(rel) { return this.analysis(this.doc(rel)).diags; }

  _model(rel) {
    const d = this.doc(rel);
    const an = this.analysis(d);
    if (!an.model || an.diags.some((x) => x.level === 'error')) throw new StudioError('the project has errors; fix them first', 422, { diags: an.diags });
    return { d, model: an.model };
  }

  /** Generated files (not written). */
  exportFiles(rel) {
    const { model } = this._model(rel);
    const g = generate(model);
    return { files: g.files, stubs: g.stubs, stats: g.stats };
  }

  _ensureInsideRoot(dir, msg) {
    let anc = dir;
    const missing = [];
    while (!fs.existsSync(anc)) {
      const parent = path.dirname(anc);
      if (parent === anc) break;
      missing.unshift(path.basename(anc));
      anc = parent;
    }
    const realAnc = fs.realpathSync(anc);
    if (realAnc !== this.root && !realAnc.startsWith(this.root + path.sep)) throw new StudioError(msg, 403);
    return path.join(realAnc, ...missing);
  }

  /** Write the generated C next to the project (or to out, inside the workspace). */
  generate(rel, { out } = {}) {
    const { d, model } = this._model(rel);
    let dir = path.join(path.dirname(d.abs), 'gen');
    if (out) {
      if (typeof out !== 'string' || path.isAbsolute(out) || out.split(/[\\/]/).includes('..')) throw new StudioError('out is a relative directory inside the workspace');
      dir = path.resolve(this.root, out);
      if (dir !== this.root && !dir.startsWith(this.root + path.sep)) throw new StudioError('out is outside the workspace', 403);
    }
    const safeDir = this._ensureInsideRoot(dir, 'out is outside the workspace');
    fs.mkdirSync(safeDir, { recursive: true });
    const real = fs.realpathSync(safeDir);
    if (real !== this.root && !real.startsWith(this.root + path.sep)) throw new StudioError('out is outside the workspace', 403);
    const g = generate(model);
    const written = [];
    for (const [name, text] of Object.entries(g.files)) { atomicWrite(path.join(real, name), text); written.push(name); }
    const ev = path.join(real, `${model.name}_events.c`);
    const existing = fs.existsSync(ev) ? fs.readFileSync(ev, 'utf8') : null;
    if (g.stubs.length || existing !== null) {
      const next = eventsStubs(model.name, g.stubs, existing, g.eventParam);
      if (next !== existing) atomicWrite(ev, next);
      written.push(`${model.name}_events.c`);
    }
    return { dir: path.relative(this.root, real).split(path.sep).join('/') || '.', files: written, stats: g.stats };
  }

  async preview(rel, opts = {}) {
    const { model } = this._model(rel);
    const { preview } = await import('./preview.js');
    return preview(model, opts);
  }

  /**
   * Run the UI checks of a project (tests/*.check.xml next to it whose project is this file)
   * against the working copy. Returns { checks: [{ name, file, passed, results, snapshots }] }.
   */
  async test(rel, { update = false, name } = {}) {
    const d = this.doc(rel);
    const { loadCheck, runCheck, findChecks } = await import('./check.js');
    const dir = path.join(path.dirname(d.abs), 'tests');
    const files = fs.existsSync(dir) ? findChecks(dir) : [];
    const out = [];
    for (const f of files) {
      const head = fs.readFileSync(f, 'utf8').slice(0, 4096);
      const proj = /<oe-check\b[^>]*\bproject\s*=\s*"([^"]+)"/.exec(head)?.[1];
      if (!proj || path.resolve(path.dirname(f), proj) !== d.abs) continue;
      const { check, diags } = loadCheck(f, { project: { file: d.abs, text: d.text }, root: this.root });
      const relf = path.relative(this.root, f).split(path.sep).join('/');
      if (name && check?.name !== name) continue;
      if (!check) { out.push({ name: path.basename(f), file: relf, passed: false, diags }); continue; }
      const r = await runCheck(check, { update });
      out.push({ ...r, file: relf, snapshots: r.snapshots.map((x) => ({ ...x, golden: x.golden && path.relative(this.root, x.golden), actual: x.actual && path.relative(this.root, x.actual), diff: x.diff && path.relative(this.root, x.diff) })) });
    }
    return { checks: out, passed: out.every((c) => c.passed) };
  }

  /**
   * Add a PNG image to the project: written to <project dir>/assets/<name>.png (never over an
   * existing file unless replace) and declared as <asset name file> in the theme.
   */
  addAsset(rel, { name, data, replace = false, rev } = {}) {
    const d = this.doc(rel);
    this._checkRev(d, rev);
    if (typeof name !== 'string' || !/^[A-Za-z_][A-Za-z0-9_]{0,40}$/.test(name)) throw new StudioError('name must be a C identifier (up to 41 characters)');
    if (typeof data !== 'string' || !data) throw new StudioError('data is the PNG file, base64-encoded');
    const buf = Buffer.from(data, 'base64');
    if (buf.length > 2 * 1024 * 1024) throw new StudioError('images are at most 2 MB');
    let img;
    try { img = decodePng(buf); } catch (e) { throw new StudioError(`not a usable PNG: ${e.message}`); }
    const st0 = this.state(d);
    const panel = st0.panel || { w: 466, h: 466 };
    if (img.w > panel.w * 2 || img.h > panel.h * 2) throw new StudioError(`the image is ${img.w}×${img.h}; at most twice the panel (${panel.w * 2}×${panel.h * 2})`);
    const needsXml = !st0.assets.some((a) => a.name === name);
    let root = null;
    if (needsXml) {
      try { root = parseXml(d.text); } catch { throw new StudioError('fix the XML before adding images'); }
    }
    const dir = path.join(path.dirname(d.abs), 'assets');
    const safeDir = this._ensureInsideRoot(dir, 'the assets folder is outside the workspace');
    fs.mkdirSync(safeDir, { recursive: true });
    const real = fs.realpathSync(safeDir);
    if (real !== this.root && !real.startsWith(this.root + path.sep)) throw new StudioError('the assets folder is outside the workspace', 403);
    const file = path.join(real, `${name}.png`);
    if (fs.existsSync(file) && !replace) throw new StudioError(`assets/${name}.png already exists`, 409);
    atomicWrite(file, buf);
    let st;
    if (needsXml) {
      const theme = root.children.find((c) => c.type === 'element' && c.name === 'theme');
      const ops = theme
        ? [{ op: 'add', parent: String(root.children.filter((c) => c.type === 'element').indexOf(theme)), xml: `<asset name="${name}" file="assets/${name}.png"/>` }]
        : [{ op: 'add', parent: '', index: 0, xml: `<theme><asset name="${name}" file="assets/${name}.png"/></theme>` }];
      st = this.edit(rel, ops, { rev });
    } else {
      d.rev++;
      d._an = null;
      this.emit('change', { path: d.path, rev: d.rev, why: 'asset' });
      st = this.state(d);
    }
    return { ...st, asset: { name, file: `assets/${name}.png`, w: img.w, h: img.h, bytes: img.w * img.h * (img.hasAlpha ? 3 : 2) } };
  }

  /** A project asset's PNG bytes. */
  assetFile(rel, name) {
    const d = this.doc(rel);
    const a = this.analysis(d).model?.assets?.[name];
    if (!a || !a.path) throw new StudioError(`no asset '${name}'`, 404);
    const real = fs.realpathSync(a.path);
    if (real !== this.root && !real.startsWith(this.root + path.sep)) throw new StudioError('the asset is outside the workspace', 403);
    return fs.readFileSync(real);
  }

  schema() { return describe(); }
}
