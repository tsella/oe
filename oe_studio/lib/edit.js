// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Structured edits on an `oe` XML tree, shared by the HTTP API and the MCP server.
//
// Node references (resolve()):
//   "2/0/3"                 index path of elements under the root (comments and text skipped)
//   { id: "vol_slider" }    the element with that id attribute
//   { page: "home" }        a <page> by name (also { tag: "motion", name: "intro" } for any named element)
//   { line: 38, col: 5 }    the element that starts there in the text the tree was parsed from
//   "" or "/"               the root
// Operations (apply()):
//   { op: 'set', node, attr, value }           value null removes the attribute
//   { op: 'add', parent, xml, index? }         xml is one element; index defaults to the end
//   { op: 'replace', node, xml }
//   { op: 'remove', node }
//   { op: 'move', node, parent, index? }
//   { op: 'text', xml }                        replace the whole document

import { parseXml, elements, setAttr, attr } from './xml.js';

export class EditError extends Error {
  constructor(msg, status = 400) { super(msg); this.status = status; }
}

const NAME = /^[A-Za-z_][A-Za-z0-9_.-]*$/;

/** Element index path of a node ("" for the root). */
export function pathOf(root, target) {
  const walk = (n, p) => {
    if (n === target) return p;
    const els = elements(n);
    for (let i = 0; i < els.length; i++) {
      const r = walk(els[i], p === '' ? String(i) : `${p}/${i}`);
      if (r !== null) return r;
    }
    return null;
  };
  return walk(root, '');
}

function parentOf(root, target) {
  let found = null;
  const walk = (n) => {
    for (const c of n.children) {
      if (c === target) { found = n; return; }
      if (c.type === 'element') walk(c);
      if (found) return;
    }
  };
  walk(root);
  return found;
}

/** Resolve a node reference to an element of `root`. */
export function resolve(root, ref) {
  if (ref === undefined || ref === null) throw new EditError('missing node reference');
  if (typeof ref === 'string') {
    if (ref === '' || ref === '/') return root;
    let n = root;
    for (const part of ref.replace(/^\//, '').split('/')) {
      if (!/^\d+$/.test(part)) throw new EditError(`bad node path '${ref}' (use element indices like 2/0/3)`);
      const els = elements(n);
      const i = Number(part);
      if (i >= els.length) throw new EditError(`node path '${ref}' does not exist`, 404);
      n = els[i];
    }
    return n;
  }
  if (typeof ref !== 'object') throw new EditError('a node reference is a path string or an object');
  const all = [];
  const walk = (n) => { all.push(n); for (const c of elements(n)) walk(c); };
  walk(root);
  let hit;
  if ('id' in ref) hit = all.filter((n) => attr(n, 'id') === String(ref.id));
  else if ('page' in ref) hit = all.filter((n) => n.name === 'page' && attr(n, 'name') === String(ref.page));
  else if ('tag' in ref && 'name' in ref) hit = all.filter((n) => n.name === ref.tag && attr(n, 'name') === String(ref.name));
  else if ('line' in ref) hit = all.filter((n) => n.line === Number(ref.line) && (ref.col === undefined || n.col === Number(ref.col)));
  else throw new EditError('a node reference object has id, page, tag + name, or line (+ col)');
  if (!hit.length) throw new EditError(`no element matches ${JSON.stringify(ref)}`, 404);
  if (hit.length > 1) throw new EditError(`${hit.length} elements match ${JSON.stringify(ref)}; use a path`, 409);
  return hit[0];
}

function parseFragment(xml) {
  if (typeof xml !== 'string' || !xml.trim()) throw new EditError('xml must be a non-empty string');
  if (xml.length > 200000) throw new EditError('xml fragment is too large');
  try {
    return parseXml(xml);
  } catch (e) {
    throw new EditError(`xml: ${e.message}`);
  }
}

/** Apply operations to a parsed tree in place; returns the (possibly new) root. */
export function apply(root, ops) {
  if (!Array.isArray(ops) || !ops.length) throw new EditError('ops must be a non-empty array');
  if (ops.length > 2000) throw new EditError('at most 2000 operations per edit');
  for (const op of ops) {
    if (!op || typeof op !== 'object') throw new EditError('each op is an object');
    switch (op.op) {
      case 'set': {
        const n = resolve(root, op.node);
        if (typeof op.attr !== 'string' || !NAME.test(op.attr)) throw new EditError(`bad attribute name '${op.attr}'`);
        if (op.value !== null && op.value !== undefined && typeof op.value !== 'string' && typeof op.value !== 'number' && typeof op.value !== 'boolean') throw new EditError('value is a string, number, boolean or null');
        setAttr(n, op.attr, op.value === null || op.value === undefined ? null : String(op.value));
        break;
      }
      case 'add': {
        const parent = resolve(root, op.parent);
        const el = parseFragment(op.xml);
        const els = elements(parent);
        const idx = op.index === undefined ? els.length : Number(op.index);
        if (!Number.isInteger(idx) || idx < 0 || idx > els.length) throw new EditError(`index ${op.index} is outside 0..${els.length}`);
        if (idx === els.length) parent.children.push(el);
        else parent.children.splice(parent.children.indexOf(els[idx]), 0, el);
        break;
      }
      case 'replace': {
        const n = resolve(root, op.node);
        const el = parseFragment(op.xml);
        if (n === root) { root = el; break; }
        const p = parentOf(root, n);
        p.children[p.children.indexOf(n)] = el;
        break;
      }
      case 'remove': {
        const n = resolve(root, op.node);
        if (n === root) throw new EditError('the root cannot be removed');
        const p = parentOf(root, n);
        p.children.splice(p.children.indexOf(n), 1);
        break;
      }
      case 'move': {
        const n = resolve(root, op.node);
        const dest = resolve(root, op.parent);
        if (n === root) throw new EditError('the root cannot be moved');
        for (let d = dest; d; d = parentOf(root, d)) if (d === n) throw new EditError('cannot move an element into itself');
        const p = parentOf(root, n);
        const els = elements(dest).filter((c) => c !== n);
        const idx = op.index === undefined ? els.length : Number(op.index);
        if (!Number.isInteger(idx) || idx < 0 || idx > els.length) throw new EditError(`index ${op.index} is outside 0..${els.length}`);
        p.children.splice(p.children.indexOf(n), 1);
        if (idx === els.length) dest.children.push(n);
        else dest.children.splice(dest.children.indexOf(els[idx]), 0, n);
        break;
      }
      case 'text':
        root = parseFragment(op.xml);
        break;
      default:
        throw new EditError(`unknown op '${op.op}' (set, add, replace, remove, move, text)`);
    }
  }
  return root;
}

/** Outline of the tree for clients: { name, path, line, col, attrs, children } (comments skipped). */
export function outline(root) {
  const walk = (n, p) => ({
    name: n.name, path: p, line: n.line, col: n.col,
    attrs: Object.fromEntries(n.attrs.map((a) => [a.name, a.value])),
    children: elements(n).map((c, i) => walk(c, p === '' ? String(i) : `${p}/${i}`)),
  });
  return walk(root, '');
}
