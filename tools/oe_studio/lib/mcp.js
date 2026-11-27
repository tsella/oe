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
  { name: 'create_project', description: 'Create a project from a minimal template (one page) and save it as version 1.', inputSchema: S({ path: PATH, name: { type: 'string', description: 'C identifier for the generated code (default: from the file name)' } }, ['path']) },
  { name: 'get_project', description: 'Read a project: its XML text, revision, saved version, pages, state vars, languages and diagnostics. Read this before editing.', inputSchema: S({ path: PATH }, ['path']) },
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
  { name: 'run_tests', description: 'Run the project\'s UI checks (tests/*.check.xml: taps, drags, expected vars / text / values / pages, golden snapshots) against the working copy. update rewrites golden images. Returns each step that failed with its line:col and what was found.', inputSchema: S({ path: PATH, name: { type: 'string', description: 'Only the check with this name' }, update: { type: 'boolean' } }, ['path']) },
  { name: 'generate', description: 'Write the generated LVGL 9 C (<name>_gen.c/.h and _events.c stubs) to gen/ next to the project, or to out (inside the workspace).', inputSchema: S({ path: PATH, out: { type: 'string' } }, ['path']) },
  {
    name: 'preview',
    description: 'Render a page with the real renderer (as the board draws it) and return the PNG plus each object\'s rectangle mapped to the XML line:col that made it. Use it to check your edits.',
    inputSchema: S({ path: PATH, page: { type: 'string' }, lang: { type: 'string' }, set: { type: 'object', description: 'State var overrides, e.g. {"volume": 80}' }, rects: { type: 'boolean', description: 'Include object rectangles (default true)' } }, ['path']),
  },
];

/** In-process backend. */
function localBackend(ws) {
  return {
    kind: 'local',
    list_projects: () => ({ projects: ws.list() }),
    create_project: (a) => ws.create(a.path, { name: a.name }),
    get_project: (a) => ws.get(a.path),
    edit: (a) => ws.edit(a.path, a.ops, { rev: a.rev }),
    set_text: (a) => ws.setText(a.path, a.text, { rev: a.rev }),
    undo: (a) => ws.undo(a.path),
    redo: (a) => ws.redo(a.path),
    save: (a) => ws.save(a.path, { message: a.message }),
    history: (a) => ({ history: ws.history(a.path) }),
    diff: (a) => ({ diff: ws.diff(a.path, a.a, a.b ?? 'working') }),
    restore: (a) => ws.restore(a.path, a.n),
    validate: (a) => ({ diags: ws.validate(a.path) }),
    generate: (a) => ws.generate(a.path, { out: a.out }),
    run_tests: (a) => ws.test(a.path, { update: !!a.update, name: a.name }),
    add_image: (a) => ws.addAsset(a.path, { name: a.name, data: a.data, replace: !!a.replace }),
    boards: async () => ({ boards: (await import('./boards.js')).BOARDS }),
    preview: async (a) => {
      const r = await ws.preview(a.path, { page: a.page, lang: a.lang, set: a.set || {} });
      return { png: r.png.toString('base64'), page: r.page, pool: r.pool, rects: r.rects };
    },
  };
}

/** HTTP backend: a running `oe-studio serve` on the same workspace. */
function httpBackend(url, token, { onDisconnect } = {}) {
  const call = async (method, route, body) => {
    let res;
    try {
      res = await fetch(`${url}${route}`, { method, headers: { Authorization: `Bearer ${token}`, ...(body ? { 'Content-Type': 'application/json' } : {}) }, body: body ? JSON.stringify(body) : undefined });
    } catch (e) {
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
    list_projects: () => call('GET', '/api/projects'),
    create_project: (a) => call('POST', '/api/projects', a),
    get_project: (a) => call('GET', `/api/project?${q({ path: a.path })}`),
    edit: (a) => call('POST', '/api/edit', a),
    set_text: (a) => call('POST', '/api/text', a),
    undo: (a) => call('POST', '/api/undo', a),
    redo: (a) => call('POST', '/api/redo', a),
    save: (a) => call('POST', '/api/save', a),
    history: (a) => call('GET', `/api/history?${q({ path: a.path })}`),
    diff: (a) => call('GET', `/api/diff?${q({ path: a.path, a: a.a, b: a.b ?? 'working' })}`),
    restore: (a) => call('POST', '/api/restore', a),
    validate: (a) => call('GET', `/api/validate?${q({ path: a.path })}`),
    generate: (a) => call('POST', '/api/generate', a),
    run_tests: (a) => call('POST', '/api/test', a),
    add_image: (a) => call('POST', '/api/assets', a),
    boards: () => call('GET', '/api/boards'),
    preview: (a) => {
      const p = { path: a.path, page: a.page, lang: a.lang, format: 'json' };
      for (const [k, v] of Object.entries(a.set || {})) p[`set.${k}`] = v;
      return call('GET', `/api/preview?${q(p)}`);
    },
  };
}

/** Pick the backend: a live server announced in the workspace, else in-process. */
export async function openBackend(dir, opts = {}) {
  const root = fs.realpathSync(dir);
  const lock = lockFile(root);
  if (fs.existsSync(lock)) {
    try {
      const { url, token } = JSON.parse(fs.readFileSync(lock, 'utf8'));
      if (/^http:\/\/127\.0\.0\.1:\d+$/.test(url) && typeof token === 'string') {
        const be = httpBackend(url, token, opts);
        await be.list_projects();
        return be;
      }
    } catch { /* Stale lock: fall back */ }
  }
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
  const reply = (result) => ({ jsonrpc: '2.0', id: msg.id, result });
  const error = (code, message) => ({ jsonrpc: '2.0', id: msg.id ?? null, error: { code, message } });
  if (!msg || msg.jsonrpc !== '2.0' || typeof msg.method !== 'string') return error(-32600, 'invalid request');
  const isNote = msg.id === undefined;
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
      try {
        if (name === 'dialect_reference') return reply({ content: [{ type: 'text', text: fs.readFileSync(path.join(here, '../../../docs/OE_XML.md'), 'utf8') }] });
        if (name === 'schema') {
          const { describe } = await import('./schema.js');
          const sc = describe();
          if (args.widget) {
            const w = sc.widgets[args.widget] || sc.sub[args.widget];
            if (!w) throw new Error(`no widget '${args.widget}' (${Object.keys(sc.widgets).join(', ')})`);
            return reply({ content: [{ type: 'text', text: JSON.stringify({ [args.widget]: w, common: sc.widgets[args.widget] ? sc.common : undefined }, null, 1) }] });
          }
          const brief = { widgets: Object.fromEntries(Object.entries(sc.widgets).map(([k, v]) => [k, v.desc])), sub: Object.keys(sc.sub), look: Object.keys(sc.look), parts: sc.parts, states: sc.states, events: sc.events, anims: sc.anims, eases: sc.eases, fonts: sc.fonts };
          return reply({ content: [{ type: 'text', text: JSON.stringify(brief, null, 1) }] });
        }
        const be = await ctx.backend();
        const r = await be[name](args);
        if (name === 'preview') {
          const { png, ...meta } = r;
          if (args.rects === false) delete meta.rects;
          return reply({ content: [{ type: 'image', data: png, mimeType: 'image/png' }, { type: 'text', text: JSON.stringify(meta) }] });
        }
        return reply({ content: [{ type: 'text', text: JSON.stringify(summarize(r), null, 1) }] });
      } catch (e) {
        const extra = e.data?.diags || e.diags;
        return reply({ content: [{ type: 'text', text: `${e.message}${extra ? `\n${JSON.stringify(extra, null, 1)}` : ''}` }], isError: true });
      }
    }
    default:
      return isNote ? null : error(-32601, `method not found: ${msg.method}`);
  }
}

/** Serve MCP over stdio. */
export function serveStdio(dir, { input = process.stdin, output = process.stdout } = {}) {
  let bePromise = null;
  const resetBackend = () => { bePromise = null; };
  const ctx = {
    backend: () => {
      if (!bePromise) bePromise = openBackend(dir, { onDisconnect: resetBackend }).catch((e) => { bePromise = null; throw e; });
      return bePromise;
    },
  };
  let buf = '';
  let chain = Promise.resolve();
  input.setEncoding('utf8');
  input.on('data', (chunk) => {
    buf += chunk;
    if (buf.length > 16 * 1024 * 1024) buf = ''; // Drop runaway input
    let nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
      const line = buf.slice(0, nl).trim();
      buf = buf.slice(nl + 1);
      if (!line) continue;
      chain = chain.then(async () => {
        let msg;
        try { msg = JSON.parse(line); } catch { output.write(`${JSON.stringify({ jsonrpc: '2.0', id: null, error: { code: -32700, message: 'parse error' } })}\n`); return; }
        const res = await handle(msg, ctx);
        if (res) output.write(`${JSON.stringify(res)}\n`);
      }).catch((e) => {
        process.stderr.write(`oe-studio mcp: ${e?.stack || e}\n`);
      });
    }
  });
  return ctx;
}
