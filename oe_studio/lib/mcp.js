// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe-studio MCP server: the studio's operations as MCP tools over stdio (JSON-RPC 2.0, one
// message per line).
//
// Backend: when `oe-studio serve` runs on the same workspace (its .oe-studio/server.json lock
// answers), every tool goes through that server's HTTP API, so the browser studio shows the
// agent's edits live. Otherwise the tools work on an in-process Workspace.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { Workspace } from './workspace.js';
import { lockFile } from './server.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const VERSION = JSON.parse(fs.readFileSync(path.join(here, '..', 'package.json'), 'utf8')).version;
const PROTOCOLS = ['2025-06-18', '2025-03-26', '2024-11-05'];

const S = (props, required = []) => ({ type: 'object', properties: props, required, additionalProperties: false });
const PATH = { type: 'string', description: 'Project file, relative to the workspace (e.g. watch/watch.xml)' };
const REV = { type: 'integer', description: 'Revision you edited (from get_project); a stale revision is refused' };
const NODE = {
  description: 'Element reference: index path "2/0/3" ("" = root), {"id":"vol"}, {"page":"home"}, {"tag":"motion","name":"intro"}, or {"line":38,"col":5} (from preview rects)',
  anyOf: [{ type: 'string' }, { type: 'object' }],
};

export const TOOLS = [
  { name: 'list_projects', description: 'List the oe XML projects in the workspace with their saved version and whether they have unsaved changes.', inputSchema: S({}) },
  { name: 'create_project', description: 'Create a project from a minimal template (one page) and save it as version 1.', inputSchema: S({ path: PATH, name: { type: 'string', description: 'C identifier for the generated code (default: from the file name)' }, target: { type: 'string', enum: ['native', 'lvgl'], description: 'Codegen target (default: native)' }, board: { type: 'string', description: 'Optional board id from boards() to prefill <panel w h shape>' } }, ['path']) },
  { name: 'delete_project', description: 'Delete an existing oe XML project file from the workspace.', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'get_project', description: 'Read a project: its XML text, revision, saved version, pages, state vars, languages and diagnostics. Read this before editing.', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'inspect_tree', description: 'Compact design-system summary (tokens, looks, parts, motions, strings, vars, pages, diagnostics) and element outline without raw XML.', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'dialect_reference', description: 'The oe XML dialect reference (docs/OE_XML.md): elements, attributes, looks, bindings, expressions, events, motions, parts and translations.', inputSchema: S({}) },
  { name: 'schema', description: 'Machine-readable schema. With widget, only that widget (attributes, types, children); without, the list of widgets, look properties, events and animations.', inputSchema: S({ widget: { type: 'string' } }) },
  {
    name: 'edit',
    description: 'Apply structured edits to the working copy (all or nothing). ops: {op:"set",node,attr,value|null} | {op:"add",parent,xml,index?} | {op:"replace",node,xml} | {op:"remove",node} | {op:"move",node,parent,index?} | {op:"text",xml}. xml is one element in the oe dialect. Returns the new state with diagnostics. Not saved until save.',
    inputSchema: S({ path: PATH, rev: REV, ops: { type: 'array', items: { type: 'object', properties: { op: { type: 'string', enum: ['set', 'add', 'replace', 'remove', 'move', 'text'] }, node: NODE, parent: NODE, attr: { type: 'string' }, value: {}, xml: { type: 'string' }, index: { type: 'integer' } }, required: ['op'] } } }, ['path', 'ops']),
  },
  { name: 'set_text', description: 'Replace the whole working text verbatim (it may be ill-formed while you work; save refuses ill-formed XML).', inputSchema: S({ path: PATH, rev: REV, text: { type: 'string' } }, ['path', 'text']) },
  { name: 'undo', description: 'Undo the last change to the working copy.', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'redo', description: 'Redo the last undone change.', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'save', description: 'Save the working copy as a new version (refused if someone saved since it was loaded).', inputSchema: S({ path: PATH, message: { type: 'string', description: 'What changed' } }, ['path']) },
  { name: 'history', description: 'Saved versions, newest first.', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'diff', description: 'Unified diff between two versions: numbers, "working" or "disk".', inputSchema: S({ path: PATH, a: { type: ['integer', 'string'] }, b: { type: ['integer', 'string'] } }, ['path', 'a']) },
  { name: 'restore', description: 'Load a saved version into the working copy (save to make it the newest version).', inputSchema: S({ path: PATH, n: { type: 'integer' } }, ['path', 'n']) },
  { name: 'validate', description: 'Diagnostics of the working copy (errors and warnings with line:col).', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'add_image', description: 'Add a PNG image to the project (saved as assets/<name>.png and declared as <asset>), then place it with an <image src="name"> element via edit.', inputSchema: S({ path: PATH, name: { type: 'string', description: 'C identifier' }, data: { type: 'string', description: 'The PNG file, base64-encoded' }, replace: { type: 'boolean' } }, ['path', 'name', 'data']) },
  { name: 'boards', description: 'Boards a project can target (panel size and shape). Set one with edit: {op:"set", node:"<panel path>", attr:"board", value:id} plus w, h, shape.', inputSchema: S({}) },
  { name: 'list_tests', description: 'List UI check files (tests/*.check.xml) for a project with their XML source.', inputSchema: S({ path: PATH }, ['path']) },
  { name: 'write_test', description: 'Validate and write a UI check file to tests/<name>.check.xml next to the project.', inputSchema: S({ path: PATH, name: { type: 'string', description: 'Check filename stem (1–60 chars: letters, digits, _ or -)' }, xml: { type: 'string', description: 'Complete <oe-check> XML document' } }, ['path', 'name', 'xml']) },
  { name: 'run_tests', description: 'Run the project\'s UI checks (tests/*.check.xml: taps, drags, expected vars / text / values / pages, golden snapshots) against the working copy. update rewrites golden images. Returns each step that failed with its line:col and what was found.', inputSchema: S({ path: PATH, name: { type: 'string', description: 'Only the check with this name' }, update: { type: 'boolean' } }, ['path']) },
  { name: 'generate', description: 'Write the generated C (<name>_gen.c/.h and _events.c stubs; defaults to native oe_ui target, or LVGL 9 when target="lvgl") to gen/ next to the project, or to out (inside the workspace).', inputSchema: S({ path: PATH, out: { type: 'string' }, target: { type: 'string', enum: ['native', 'lvgl'], description: 'Optional target override (native or lvgl)' } }, ['path']) },
  { name: 'export_code', description: 'Return the generated C/H files and stats in memory without writing to disk.', inputSchema: S({ path: PATH }, ['path']) },
  {
    name: 'preview',
    description: 'Render a page with the real renderer (as the board draws it) and return the PNG plus each object\'s rectangle mapped to the XML line:col that made it. Use it to check your edits.',
    inputSchema: S({ path: PATH, page: { type: 'string' }, lang: { type: 'string' }, ms: { type: 'integer', description: 'Timeline scrub timestamp in ms (0–60000) for <motion>' }, set: { type: 'object', description: 'State var overrides, e.g. {"volume": 80}' }, rects: { type: 'boolean', description: 'Include object rectangles (default true)' } }, ['path']),
  },
  {
    name: 'interact',
    description: 'Simulate tapping (x, y) on a page or running an action (toggle:var, inc:var, dec:var, set:var=expr, go:page, back, lang:code, show:box, close:box, play:motion), returning the live rendered PNG and updated state.',
    inputSchema: S({
      path: PATH,
      page: { type: 'string' },
      lang: { type: 'string' },
      set: { type: 'object', description: 'Current state var overrides' },
      x: { type: 'number', description: 'Tap X coordinate in panel pixels' },
      y: { type: 'number', description: 'Tap Y coordinate in panel pixels' },
      action: { type: 'string', description: 'Explicit action string to run (e.g. "toggle:dnd" or "go:settings")' },
      history: { type: 'array', items: { type: 'string' }, description: 'Navigation history stack for back' },
      rects: { type: 'boolean', description: 'Include object rectangles (default true)' },
    }, ['path']),
  },
];

/** In-process backend. */
function localBackend(ws) {
  return {
    kind: 'local',
    list_projects: () => ({ projects: ws.list() }),
    create_project: (a) => ws.create(a.path, { name: a.name, target: a.target, board: a.board }),
    delete_project: (a) => ws.deleteProject(a.path),
    get_project: (a) => ws.get(a.path),
    inspect_tree: (a) => {
      const { text, ...rest } = ws.get(a.path);
      void text;
      return rest;
    },
    edit: (a) => ws.edit(a.path, a.ops, { rev: a.rev }),
    set_text: (a) => ws.setText(a.path, a.text, { rev: a.rev }),
    undo: (a) => ws.undo(a.path),
    redo: (a) => ws.redo(a.path),
    save: (a) => ws.save(a.path, { message: a.message, baseVersion: a.baseVersion }),
    history: (a) => ({ history: ws.history(a.path) }),
    diff: (a) => ({ diff: ws.diff(a.path, a.a, a.b ?? 'working') }),
    restore: (a) => ws.restore(a.path, a.n),
    validate: (a) => ({ diags: ws.validate(a.path) }),
    generate: (a) => ws.generate(a.path, { out: a.out, target: a.target }),
    export_code: (a) => ws.exportFiles(a.path),
    list_tests: (a) => ws.listTests(a.path),
    write_test: (a) => ws.writeTest(a.path, { name: a.name, xml: a.xml }),
    run_tests: (a) => ws.test(a.path, { update: !!a.update, name: a.name }),
    add_image: (a) => ws.addAsset(a.path, { name: a.name, data: a.data, replace: !!a.replace, rev: a.rev }),
    boards: async () => ({ boards: (await import('./boards.js')).BOARDS }),
    preview: async (a) => {
      const r = await ws.preview(a.path, { page: a.page, lang: a.lang, ms: a.ms, set: a.set || {} });
      return { png: r.png.toString('base64'), page: r.page, pool: r.pool, rects: r.rects };
    },
    interact: (a) => ws.interact(a.path, { page: a.page, lang: a.lang, set: a.set, x: a.x, y: a.y, action: a.action, history: a.history, drag: !!a.drag, event: a.event, targetLine: a.targetLine, targetCol: a.targetCol }),
  };
}

/** HTTP backend: a running `oe-studio serve` on the same workspace. */
function httpBackend(url, token, { onDisconnect } = {}) {
  const call = async (method, route, body, timeoutMs = 30_000) => {
    let res;
    try {
      res = await fetch(`${url}${route}`, {
        method,
        headers: { Authorization: `Bearer ${token}`, ...(body ? { 'Content-Type': 'application/json' } : {}) },
        body: body ? JSON.stringify(body) : undefined,
        signal: AbortSignal.timeout(timeoutMs),
      });
    } catch (e) {
      if (e?.name !== 'TimeoutError' && e?.name !== 'AbortError') e._isConnectionError = true;
      if (onDisconnect) onDisconnect(e);
      throw e;
    }
    const data = await res.json().catch(() => ({}));
    if (!res.ok) { const e = new Error(data.error || `HTTP ${res.status}`); e.data = data; throw e; }
    return data;
  };
  const q = (o) => new URLSearchParams(Object.entries(o).filter(([, v]) => v !== undefined && v !== null).map(([k, v]) => [k, String(v)])).toString();
  return {
    kind: 'server', url,
    _probe: () => call('GET', '/api/projects', undefined, 1500),
    list_projects: () => call('GET', '/api/projects'),
    create_project: (a) => call('POST', '/api/projects', a),
    delete_project: (a) => call('POST', '/api/delete', a),
    get_project: (a) => call('GET', `/api/project?${q({ path: a.path })}`),
    inspect_tree: async (a) => {
      const { text, ...rest } = await call('GET', `/api/project?${q({ path: a.path })}`);
      void text;
      return rest;
    },
    edit: (a) => call('POST', '/api/edit', a),
    set_text: (a) => call('POST', '/api/text', a),
    undo: (a) => call('POST', '/api/undo', a),
    redo: (a) => call('POST', '/api/redo', a),
    save: (a) => call('POST', '/api/save', { path: a.path, message: a.message, baseVersion: a.baseVersion }),
    history: (a) => call('GET', `/api/history?${q({ path: a.path })}`),
    diff: (a) => call('GET', `/api/diff?${q({ path: a.path, a: a.a, b: a.b ?? 'working' })}`),
    restore: (a) => call('POST', '/api/restore', a),
    validate: (a) => call('GET', `/api/validate?${q({ path: a.path })}`),
    generate: (a) => call('POST', '/api/generate', a),
    export_code: (a) => call('GET', `/api/export?${q({ path: a.path })}`),
    list_tests: (a) => call('GET', `/api/tests?${q({ path: a.path })}`),
    write_test: (a) => call('POST', '/api/tests', a),
    run_tests: (a) => call('POST', '/api/test', a),
    add_image: (a) => call('POST', '/api/assets', { path: a.path, name: a.name, data: a.data, replace: !!a.replace, rev: a.rev }),
    boards: () => call('GET', '/api/boards'),
    preview: (a) => {
      const p = { path: a.path, page: a.page, lang: a.lang, ms: a.ms, format: 'json' };
      for (const [k, v] of Object.entries(a.set || {})) p[`set.${k}`] = v;
      return call('GET', `/api/preview?${q(p)}`);
    },
    interact: (a) => call('POST', '/api/interact', { page: a.page, lang: a.lang, set: a.set, x: a.x, y: a.y, action: a.action, history: a.history, drag: !!a.drag, event: a.event, targetLine: a.targetLine, targetCol: a.targetCol, path: a.path }),
  };
}

function lockStatSig(lock) {
  try {
    const st = fs.lstatSync(lock);
    return `${st.ino}:${st.mtimeMs}:${st.size}:${st.mode}`;
  } catch {
    return null;
  }
}

function readValidLock(root) {
  const lock = lockFile(root);
  try {
    const dirSt = fs.lstatSync(path.dirname(lock));
    if (!dirSt.isDirectory() || dirSt.isSymbolicLink()) return null;
    const st = fs.lstatSync(lock);
    if (!st.isFile() || st.isSymbolicLink()) return null;
    if (process.platform !== 'win32' && (st.mode & 0o077) !== 0) return null;
    const info = JSON.parse(fs.readFileSync(lock, 'utf8'));
    if (!info || typeof info !== 'object') return null;
    if (!/^http:\/\/127\.0\.0\.1:\d+$/.test(info.url) || typeof info.token !== 'string' || !info.token) return null;
    if (!Number.isInteger(info.pid) || info.pid <= 0) return null;
    process.kill(info.pid, 0);
    return info;
  } catch {
    return null;
  }
}

async function tryOpenHttpBackend(root, opts = {}) {
  const info = readValidLock(root);
  if (!info) return null;
  try {
    const be = httpBackend(info.url, info.token, opts);
    const r = await be._probe();
    if (Array.isArray(r?.projects)) return be;
  } catch { /* Stale lock: fall back */ }
  return null;
}

/** Pick the backend: a live server announced in the workspace, else in-process. */
export async function openBackend(dir, opts = {}) {
  const root = fs.realpathSync(dir);
  const httpBe = await tryOpenHttpBackend(root, opts);
  if (httpBe) return httpBe;
  return localBackend(new Workspace(root));
}

const summarize = (st) => {
  if (!st || typeof st !== 'object' || !('rev' in st)) return st;
  const { outline, ...rest } = st; // The text already carries the structure
  void outline;
  return rest;
};

/** Handle one JSON-RPC message; returns the response object or null for notifications. */
export async function handle(msg, ctx) {
  if (!msg || typeof msg !== 'object' || Array.isArray(msg) || msg.jsonrpc !== '2.0' || typeof msg.method !== 'string') {
    const badId = (msg && typeof msg === 'object' && !Array.isArray(msg) && Object.hasOwn(msg, 'id')) ? msg.id : null;
    return { jsonrpc: '2.0', id: badId ?? null, error: { code: -32600, message: 'invalid request' } };
  }
  const isNote = !Object.hasOwn(msg, 'id') || msg.id === undefined;
  const reply = (result) => (isNote ? null : { jsonrpc: '2.0', id: msg.id, result });
  const error = (code, message) => (isNote ? null : { jsonrpc: '2.0', id: msg.id ?? null, error: { code, message } });
  switch (msg.method) {
    case 'initialize': {
      const want = msg.params?.protocolVersion;
      return reply({
        protocolVersion: PROTOCOLS.includes(want) ? want : PROTOCOLS[0],
        capabilities: { tools: { listChanged: false } },
        serverInfo: { name: 'oe-studio', version: VERSION },
        instructions: 'Design screens for a 466x466 round AMOLED in the oe XML dialect. Read get_project before editing, edit with structured ops, check with validate, preview (it returns the real render) and run_tests, then save. dialect_reference explains the format.',
      });
    }
    case 'notifications/initialized': case 'notifications/cancelled': return null;
    case 'ping': return reply({});
    case 'tools/list': return reply({ tools: TOOLS });
    case 'tools/call': {
      const name = msg.params?.name;
      const args = msg.params?.arguments || {};
      if (!TOOLS.some((t) => t.name === name)) return error(-32602, `unknown tool ${name}`);
      if (isNote) return null;
      try {
        if (name === 'dialect_reference') return reply({ content: [{ type: 'text', text: fs.readFileSync(path.join(here, '../../docs/OE_XML.md'), 'utf8') }] });
        if (name === 'schema') {
          const { describe } = await import('./schema.js');
          const sc = describe();
          if (args.widget) {
            const isWidget = Object.hasOwn(sc.widgets, args.widget);
            const w = isWidget ? sc.widgets[args.widget] : (Object.hasOwn(sc.sub, args.widget) ? sc.sub[args.widget] : null);
            if (!w) throw new Error(`no widget '${args.widget}' (${Object.keys(sc.widgets).join(', ')})`);
            return reply({ content: [{ type: 'text', text: JSON.stringify({ [args.widget]: w, common: isWidget ? sc.common : undefined }, null, 1) }] });
          }
          const brief = { widgets: Object.fromEntries(Object.entries(sc.widgets).map(([k, v]) => [k, v.desc])), sub: Object.keys(sc.sub), look: Object.keys(sc.look), parts: sc.parts, states: sc.states, events: sc.events, anims: sc.anims, eases: sc.eases, fonts: sc.fonts };
          return reply({ content: [{ type: 'text', text: JSON.stringify(brief, null, 1) }] });
        }
        let be = await ctx.backend();
        let r;
        try {
          r = await be[name](args);
        } catch (e) {
          if (e?._isConnectionError && typeof ctx.fallbackLocal === 'function') {
            be = ctx.fallbackLocal();
            r = await be[name](args);
          } else {
            throw e;
          }
        }
        if (name === 'preview' || name === 'interact') {
          const { png, ...meta } = r;
          if (args.rects === false) delete meta.rects;
          return reply({ content: [{ type: 'image', data: png, mimeType: 'image/png' }, { type: 'text', text: JSON.stringify(meta) }] });
        }
        if (name === 'inspect_tree') return reply({ content: [{ type: 'text', text: JSON.stringify(r, null, 1) }] });
        return reply({ content: [{ type: 'text', text: JSON.stringify(summarize(r), null, 1) }] });
      } catch (e) {
        const extra = e.data?.diags || e.diags;
        return reply({ content: [{ type: 'text', text: `${e.message}${extra ? `\n${JSON.stringify(extra, null, 1)}` : ''}` }], isError: true });
      }
    }
    default:
      return error(-32601, `method not found: ${msg.method}`);
  }
}

const MAX_LINE_BYTES = 16 * 1024 * 1024;

/** Serve MCP over stdio. */
export function serveStdio(dir, { input = process.stdin, output = process.stdout } = {}) {
  const root = fs.realpathSync(dir);
  const lock = lockFile(root);
  let curBe = null;
  let bePromise = null;
  let rejectedLockSig = null;
  const resetBackend = () => { curBe = null; bePromise = null; };
  const fallbackLocal = () => {
    rejectedLockSig = lockStatSig(lock);
    curBe = localBackend(new Workspace(root));
    bePromise = Promise.resolve(curBe);
    return curBe;
  };
  const ctx = {
    fallbackLocal,
    backend: async () => {
      if (curBe?.kind === 'local') {
        if (fs.existsSync(lock)) {
          const sig = lockStatSig(lock);
          if (sig && sig !== rejectedLockSig) {
            const httpBe = await tryOpenHttpBackend(root, { onDisconnect: resetBackend });
            if (httpBe) {
              curBe = httpBe;
              bePromise = Promise.resolve(curBe);
              rejectedLockSig = null;
              return curBe;
            }
            rejectedLockSig = sig;
          }
        } else {
          rejectedLockSig = null;
        }
      }
      if (curBe) return curBe;
      if (!bePromise) {
        bePromise = openBackend(root, { onDisconnect: resetBackend }).then((be) => {
          curBe = be;
          rejectedLockSig = be.kind === 'local' ? lockStatSig(lock) : null;
          return be;
        }).catch((e) => { bePromise = null; throw e; });
      }
      return bePromise;
    },
  };
  output.on?.('error', () => {});
  const writeMsg = (obj) => {
    try { output.write(`${JSON.stringify(obj)}\n`); } catch { /* ignore closed output */ }
  };
  let buf = '';
  let dropping = false;
  let chain = Promise.resolve();
  input.setEncoding('utf8');
  input.on('data', (chunk) => {
    if (dropping) {
      const nl = chunk.indexOf('\n');
      if (nl < 0) return;
      dropping = false;
      buf = chunk.slice(nl + 1);
    } else {
      buf += chunk;
    }
    let nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const rawLine = buf.slice(0, nl);
      buf = buf.slice(nl + 1);
      if (Buffer.byteLength(rawLine, 'utf8') > MAX_LINE_BYTES) {
        chain = chain.then(() => {
          writeMsg({ jsonrpc: '2.0', id: null, error: { code: -32600, message: 'invalid request: message exceeds 16 MB' } });
        });
        continue;
      }
      const line = rawLine.trim();
      if (!line) continue;
      chain = chain.then(async () => {
        let msg;
        try { msg = JSON.parse(line); } catch { writeMsg({ jsonrpc: '2.0', id: null, error: { code: -32700, message: 'parse error' } }); return; }
        const res = await handle(msg, ctx);
        if (res) writeMsg(res);
      }).catch((e) => {
        process.stderr.write(`oe-studio mcp: ${e?.stack || e}\n`);
      });
    }
    if (!dropping && Buffer.byteLength(buf, 'utf8') > MAX_LINE_BYTES) {
      buf = '';
      dropping = true;
      chain = chain.then(() => {
        writeMsg({ jsonrpc: '2.0', id: null, error: { code: -32600, message: 'invalid request: message exceeds 16 MB' } });
      });
    }
  });
  return ctx;
}
