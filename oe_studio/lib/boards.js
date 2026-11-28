// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Board canvases for the studio: a board sets the <panel> a project is designed for.
// Auto-loads every repo board from boards/<id>/board.yaml (single source of truth) and
// merges with the built-in preview catalog for boards not yet brought up in firmware.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const REPO_BOARDS_DIR = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../../boards');

// Bidirectional aliases between legacy hyphenated catalog IDs and repo board directory IDs
const BOARD_ALIASES = Object.assign(Object.create(null), {
  'waveshare-esp32-s3-touch-amoled-1.75': 'waveshare_esp32s3_touch_amoled_175',
  waveshare_esp32s3_touch_amoled_175: 'waveshare-esp32-s3-touch-amoled-1.75',
});

const CATALOG_BOARDS = [
  { id: 'waveshare-esp32-s3-touch-amoled-1.75', vendor: 'Waveshare', name: 'ESP32-S3-Touch-AMOLED-1.75 / 1.75C', w: 466, h: 466, shape: 'round', firmware: true, url: 'https://www.waveshare.com/esp32-s3-touch-amoled-1.75.htm' },
  { id: 'waveshare-esp32-s3-touch-amoled-1.43', vendor: 'Waveshare', name: 'ESP32-S3-Touch-AMOLED-1.43', w: 466, h: 466, shape: 'round', url: 'https://www.waveshare.com/esp32-s3-touch-amoled-1.43.htm' },
  { id: 'waveshare-esp32-s3-touch-amoled-1.8', vendor: 'Waveshare', name: 'ESP32-S3-Touch-AMOLED-1.8', w: 368, h: 448, shape: 'rect', url: 'https://www.waveshare.com/esp32-s3-touch-amoled-1.8.htm' },
  { id: 'waveshare-esp32-s3-touch-lcd-1.28', vendor: 'Waveshare', name: 'ESP32-S3-Touch-LCD-1.28', w: 240, h: 240, shape: 'round', url: 'https://www.waveshare.com/esp32-s3-touch-lcd-1.28.htm' },
  { id: 'm5stack-dial', vendor: 'M5Stack', name: 'Dial (1.28" round)', w: 240, h: 240, shape: 'round', url: 'https://docs.m5stack.com/en/core/M5Dial' },
  { id: 'lilygo-t-display-s3', vendor: 'LilyGO', name: 'T-Display-S3 (portrait)', w: 170, h: 320, shape: 'rect', url: 'https://lilygo.cc/products/t-display-s3' },
];

/** Minimal dependency-free parser for the top-level identity & display blocks of board.yaml. */
function parseBoardYaml(text) {
  const unq = (s) => s.trim().replace(/^["']|["']$/g, '');
  const idM = /^id:\s*(.+)$/m.exec(text);
  const dispBlock = /^display:\s*\n((?:[ \t]+.*\n?)*)/m.exec(text)?.[1] || '';
  const idBlock = /^identity:\s*\n((?:[ \t]+.*\n?)*)/m.exec(text)?.[1] || '';
  const w = Number(/^\s+width:\s*(\d+)/m.exec(dispBlock)?.[1]);
  const h = Number(/^\s+height:\s*(\d+)/m.exec(dispBlock)?.[1]);
  const shape = /^\s+shape:\s*([A-Za-z0-9_-]+)/m.exec(dispBlock)?.[1];
  if (!idM || !Number.isFinite(w) || !Number.isFinite(h) || (shape !== 'round' && shape !== 'rect')) return null;
  const id = unq(idM[1]);
  const name = unq(/^\s+name:\s*(.+)$/m.exec(idBlock)?.[1] || id);
  const vendor = unq(/^\s+vendor:\s*(.+)$/m.exec(idBlock)?.[1] || 'Custom');
  const url = unq(/^\s+product_url:\s*(.+)$/m.exec(idBlock)?.[1] || '');
  return { id, vendor, name, w, h, shape, firmware: true, ...(url ? { url } : {}) };
}

function loadRepoBoards() {
  const out = [];
  if (!fs.existsSync(REPO_BOARDS_DIR)) return out;
  let ents;
  try { ents = fs.readdirSync(REPO_BOARDS_DIR, { withFileTypes: true }); } catch { return out; }
  for (const e of ents.sort((a, b) => a.name.localeCompare(b.name))) {
    if (!e.isDirectory() || e.name === 'host_sim') continue;
    const yf = path.join(REPO_BOARDS_DIR, e.name, 'board.yaml');
    if (!fs.existsSync(yf)) continue;
    try {
      const b = parseBoardYaml(fs.readFileSync(yf, 'utf8'));
      if (b) out.push(b);
    } catch { /* ignore malformed board.yaml */ }
  }
  return out;
}

const allRepoBoards = loadRepoBoards();
// Exclude internal CI probe boards (ci_*) from the user-facing BOARDS list
const visibleRepoBoards = allRepoBoards.filter((b) => !b.id.startsWith('ci_'));
const coveredIds = new Set();
for (const b of visibleRepoBoards) {
  coveredIds.add(b.id);
  if (BOARD_ALIASES[b.id]) coveredIds.add(BOARD_ALIASES[b.id]);
}

export const BOARDS = [
  ...visibleRepoBoards,
  ...CATALOG_BOARDS.filter((b) => !coveredIds.has(b.id)),
];

const lookupMap = new Map();
for (const b of [...BOARDS, ...allRepoBoards, ...CATALOG_BOARDS]) {
  if (!lookupMap.has(b.id)) lookupMap.set(b.id, b);
}
for (const [alias, target] of Object.entries(BOARD_ALIASES)) {
  if (!lookupMap.has(alias) && lookupMap.has(target)) lookupMap.set(alias, lookupMap.get(target));
}

/** Panel limits the preview renderer accepts (even sizes: the CO5300-style 2-px alignment). */
export const PANEL_MIN = 64;
export const PANEL_MAX = 800;

export const boardById = (id) => (typeof id === 'string' && lookupMap.get(id)) || null;
