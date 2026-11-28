// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe-studio HTTP server: the JSON API over a Workspace, server-sent change events, and the web
// studio's static files.
//
// Security: binds 127.0.0.1 only; every /api request needs the per-run token (Authorization:
// Bearer <token>, or ?token= for EventSource / <img>); the Host header must name this server
// (DNS-rebinding guard) and a cross-origin Origin is refused; bodies are capped at 4 MB; paths
// are confined to the workspace by Workspace.file(); nothing runs through a shell.

import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import stream from 'node:stream';
import { fileURLToPath } from 'node:url';
import { Workspace, StudioError } from './workspace.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const WEB = path.join(here, '..', 'web');
const MIME = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.css': 'text/css; charset=utf-8', '.svg': 'image/svg+xml', '.png': 'image/png', '.json': 'application/json' };
const MAX_BODY = 4 * 1024 * 1024;
const MAX_SSE_CLIENTS = 32;

export function createStudioServer({ dir, port = 4466, token = crypto.randomBytes(18).toString('base64url'), quiet = false } = {}) {
  const ws = dir instanceof Workspace ? dir : new Workspace(dir);
  const clients = new Map(); // res -> pingInterval
  const dropClient = (res) => {
    const ping = clients.get(res);
    if (ping) clearInterval(ping);
    clients.delete(res);
  };
  const writeClient = (res, msg) => {
    if (res.destroyed || res.writableEnded) { dropClient(res); return; }
    try { res.write(msg); } catch { dropClient(res); }
  };
  const onChange = (ev) => {
    const msg = `event: change\ndata: ${JSON.stringify(ev)}\n\n`;
    for (const c of [...clients.keys()]) writeClient(c, msg);
  };
  const onFlashLog = (ev) => {
    const msg = `event: flash-log\ndata: ${JSON.stringify(ev)}\n\n`;
    for (const c of [...clients.keys()]) writeClient(c, msg);
  };
  ws.on('change', onChange);
  ws.on('flash-log', onFlashLog);

  const send = (res, status, body, type = 'application/json') => {
    const data = type === 'application/json' ? `${JSON.stringify(body)}\n` : body;
    res.writeHead(status, { 'Content-Type': type, 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff', 'Referrer-Policy': 'no-referrer' });
    res.end(data);
  };
  const readBody = (req) => new Promise((resolve, reject) => {
    let size = 0;
    const chunks = [];
    req.on('data', (c) => {
      size += c.length;
      if (size > MAX_BODY) { reject(new StudioError('request body is larger than 4 MB', 413)); req.destroy(); return; }
      chunks.push(c);
    });
    req.on('end', () => {
      if (!chunks.length) { resolve({}); return; }
      try { const v = JSON.parse(Buffer.concat(chunks).toString('utf8')); resolve(v && typeof v === 'object' ? v : {}); } catch { reject(new StudioError('body is not JSON')); }
    });
    req.on('error', reject);
  });
  const safeEq = (a, b) => {
    const sa = String(a ?? ''), sb = String(b ?? '');
    const ha = crypto.createHash('sha256').update(sa).digest();
    const hb = crypto.createHash('sha256').update(sb).digest();
    return crypto.timingSafeEqual(ha, hb) && sa.length === sb.length && sa.length > 0;
  };

  let actualPort = port;
  const hostOk = (h) => {
    if (!h) return false;
    const m = /^(127\.0\.0\.1|localhost|\[::1\]):(\d+)$/.exec(h);
    return !!m && Number(m[2]) === actualPort;
  };

  const routes = {
    'GET /api/schema': () => ws.schema(),
    'GET /api/boards': async () => ({ boards: (await import('./boards.js')).BOARDS }),
    'POST /api/assets': (q, b) => ws.addAsset(b.path, { name: b.name, data: b.data, replace: !!b.replace, rev: b.rev }),
    'GET /api/projects': () => ({ root: path.basename(ws.root), projects: ws.list() }),
    'POST /api/projects': (q, b) => ws.create(b.path, { name: b.name, target: b.target, board: b.board }),
    'GET /api/project': (q) => ws.get(q.get('path')),
    'POST /api/edit': (q, b) => ws.edit(b.path, b.ops, { rev: b.rev }),
    'POST /api/text': (q, b) => ws.setText(b.path, b.text, { rev: b.rev }),
    'POST /api/undo': (q, b) => ws.undo(b.path),
    'POST /api/redo': (q, b) => ws.redo(b.path),
    'POST /api/jump': (q, b) => ws.jumpHistory(b.path, b.index),
    'POST /api/revert': (q, b) => ws.revert(b.path),
    'POST /api/save': (q, b) => ws.save(b.path, { message: b.message, baseVersion: b.baseVersion }),
    'GET /api/history': (q) => ({ history: ws.history(q.get('path')) }),
    'GET /api/version': (q) => ({ text: ws.versionText(q.get('path'), q.get('n')) }),
    'GET /api/diff': (q) => ({ diff: ws.diff(q.get('path'), q.get('a'), q.get('b') || 'working') }),
    'POST /api/restore': (q, b) => ws.restore(b.path, b.n),
    'GET /api/validate': (q) => ({ diags: ws.validate(q.get('path')) }),
    'POST /api/generate': (q, b) => ws.generate(b.path, { out: b.out, target: b.target }),
    'GET /api/export': (q) => ws.exportFiles(q.get('path')),
    'POST /api/test': (q, b) => ws.test(b.path, { update: !!b.update, name: b.name }),
    'GET /api/tests': (q) => ws.listTests(q.get('path')),
    'POST /api/tests': (q, b) => ws.writeTest(b.path, { name: b.name, xml: b.xml }),
    'POST /api/interact': (q, b) => ws.interact(b.path, { page: b.page, lang: b.lang, set: b.set, x: b.x, y: b.y, action: b.action, history: b.history, drag: !!b.drag, event: b.event, targetLine: b.targetLine, targetCol: b.targetCol }),
    'POST /api/delete': (q, b) => ws.deleteProject(b.path),
    'GET /api/devices': () => ws.listDevices(),
    'POST /api/flash': (q, b, req, res) => {
      req.socket?.setTimeout(0);
      const ac = new AbortController();
      res.on('close', () => { if (!res.writableEnded) ac.abort(); });
      return ws.flash(b.path, { port: b.port, signal: ac.signal });
    },
    'GET /api/settings': () => ws.getSettings(),
    'POST /api/settings': (q, b) => ws.updateSettings(b),
  };

  const server = http.createServer(async (req, res) => {
    try {
      if (!hostOk(req.headers.host)) { send(res, 421, { error: 'unexpected Host header' }); return; }
      const origin = req.headers.origin;
      if (origin && origin !== `http://${req.headers.host}`) { send(res, 403, { error: 'cross-origin requests are refused' }); return; }
      const sfs = req.headers['sec-fetch-site'];
      if (sfs && sfs !== 'same-origin' && sfs !== 'none') { send(res, 403, { error: 'cross-site requests are refused' }); return; }
      const url = new URL(req.url, `http://${req.headers.host}`);
      if (url.pathname.startsWith('/api/')) {
        const auth = req.headers.authorization || '';
        const isEvents = req.method === 'GET' && url.pathname === '/api/events';
        const given = auth.startsWith('Bearer ') ? auth.slice(7) : (isEvents ? url.searchParams.get('token') || '' : '');
        if (!safeEq(given, token)) { send(res, 401, { error: 'missing or wrong token' }); return; }
        if (isEvents) {
          if (clients.size >= MAX_SSE_CLIENTS) { send(res, 429, { error: 'too many event stream clients' }); return; }
          req.socket?.setTimeout(0);
          res.writeHead(200, {
            'Content-Type': 'text/event-stream', 'Cache-Control': 'no-store', Connection: 'keep-alive',
            'X-Content-Type-Options': 'nosniff', 'Referrer-Policy': 'no-referrer',
          });
          const ping = setInterval(() => writeClient(res, ': ping\n\n'), 25000);
          clients.set(res, ping);
          req.on('close', () => dropClient(res));
          res.on('close', () => dropClient(res));
          res.on('error', () => dropClient(res));
          writeClient(res, ': oe-studio\n\n');
          return;
        }
        if (req.method === 'GET' && url.pathname === '/api/asset') {
          send(res, 200, ws.assetFile(url.searchParams.get('path'), url.searchParams.get('name')), 'image/png');
          return;
        }
        if (req.method === 'GET' && url.pathname === '/api/preview') {
          const q = url.searchParams;
          const set = {};
          for (const [k, v] of q) if (k.startsWith('set.')) set[k.slice(4)] = v;
          const r = await ws.preview(q.get('path'), { page: q.get('page') || undefined, lang: q.get('lang') || undefined, ms: q.has('ms') ? Number(q.get('ms')) : undefined, set });
          if (q.get('format') === 'json') send(res, 200, { png: r.png.toString('base64'), w: r.w, h: r.h, page: r.page, pool: r.pool, rects: r.rects });
          else send(res, 200, r.png, 'image/png');
          return;
        }
        const routeKey = `${req.method} ${url.pathname}`;
        const fn = Object.hasOwn(routes, routeKey) ? routes[routeKey] : null;
        if (!fn) { send(res, 404, { error: `no route ${req.method} ${url.pathname}` }); return; }
        const body = req.method === 'POST' ? await readBody(req) : {};
        send(res, 200, await fn(url.searchParams, body, req, res));
        return;
      }
      if (req.method !== 'GET') { send(res, 405, { error: 'method not allowed' }); return; }
      let rel;
      try {
        rel = url.pathname === '/' ? 'index.html' : decodeURIComponent(url.pathname.slice(1));
      } catch (e) {
        if (e instanceof URIError) { send(res, 400, { error: 'malformed URL encoding' }); return; }
        throw e;
      }
      const f = path.resolve(WEB, rel);
      if (!f.startsWith(WEB + path.sep) || !fs.existsSync(f) || !fs.statSync(f).isFile()) { send(res, 404, 'not found', 'text/plain; charset=utf-8'); return; }
      const ext = path.extname(f);
      res.writeHead(200, {
        'Content-Type': Object.hasOwn(MIME, ext) ? MIME[ext] : 'application/octet-stream', 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff',
        'Content-Security-Policy': "default-src 'self'; img-src 'self' data: blob:; style-src 'self' 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'",
        'Referrer-Policy': 'no-referrer',
      });
      stream.pipeline(fs.createReadStream(f), res, (err) => {
        if (err && err.code !== 'ERR_STREAM_PREMATURE_CLOSE' && err.code !== 'ECONNRESET' && err.code !== 'EPIPE' && !quiet) {
          process.stderr.write(`oe-studio: ${err.message || err}\n`);
        }
      });
    } catch (e) {
      const status = e.status || 500;
      if (status === 500 && !quiet) process.stderr.write(`oe-studio: ${e.stack || e.message || e}\n`);
      const body = { error: status === 500 ? 'Internal server error' : e.message };
      for (const k of ['rev', 'version', 'diags']) if (e[k] !== undefined) body[k] = e[k];
      if (!res.headersSent) send(res, status, body);
      else res.end();
    }
  });
  server.headersTimeout = 15_000;
  server.keepAliveTimeout = 5_000;
  server.requestTimeout = 0;

  return {
    ws, token, server,
    listen() {
      return new Promise((resolve, reject) => {
        server.once('error', reject);
        server.listen(port, '127.0.0.1', () => {
          actualPort = server.address().port;
          resolve({ port: actualPort, url: `http://127.0.0.1:${actualPort}/?token=${token}` });
        });
      });
    },
    close() {
      ws.off('change', onChange);
      ws.off('flash-log', onFlashLog);
      ws.abortFlash?.();
      for (const [c, ping] of clients) {
        clearInterval(ping);
        try { c.end(); } catch { /* ignore */ }
      }
      clients.clear();
      server.closeAllConnections?.();
      return new Promise((r) => server.close(() => r()));
    },
  };
}

/** Where a running server announces itself for `oe-studio mcp` (mode 0600). */
export function lockFile(root) { return path.join(root, '.oe-studio', 'server.json'); }
