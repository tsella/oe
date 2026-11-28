// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Workspace: the projects under one directory, their in-memory working copies (with revision
// numbers and undo / redo), versioned saves and every studio operation. The HTTP server and
// the MCP server are thin layers over this class.
//
// Versioning: saving <dir>/<file>.xml writes the file (atomically) and a copy to
// <dir>/.oe-history/<file>/<n>.xml with an entry in index.json { n, time, message, bytes };
// the root's version attribute is n. A save names the version it started from (baseVersion);
// a mismatch means someone saved in between, and the save is refused (409) with the newer one.

import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { spawn, execFileSync } from 'node:child_process';
import { EventEmitter } from 'node:events';
import { cacheDir, withFileLock } from './preview.js';
import { BOARDS, boardById } from './boards.js';

const STUDIO_REPO_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
const DEFAULT_FIRMWARE_BOARD = 'waveshare_esp32s3_touch_amoled_175';
const FIRMWARE_BOARD_ALIASES = Object.assign(Object.create(null), {
  'waveshare-esp32-s3-touch-amoled-1.75': 'waveshare_esp32s3_touch_amoled_175',
});

const DEVICE_NAME_RE = /^(cu\.usbmodem|cu\.usbserial|ttyACM|ttyUSB)[A-Za-z0-9._-]+$/;
const PORT_RE = /^\/dev\/(cu\.usbmodem|cu\.usbserial|ttyACM|ttyUSB)[A-Za-z0-9._-]+$/;

function findIdfPython(idfPath = null) {
  const candidates = [];
  if (process.env.IDF_PYTHON_ENV_PATH) {
    candidates.push(path.join(process.env.IDF_PYTHON_ENV_PATH, 'bin', 'python'));
    candidates.push(path.join(process.env.IDF_PYTHON_ENV_PATH, 'bin', 'python3'));
  }
  let preferredPrefix = null;
  if (idfPath) {
    try {
      const ver = fs.readFileSync(path.join(idfPath, 'version.txt'), 'utf8').trim();
      const m = /^v?(\d+\.\d+)/.exec(ver);
      if (m) preferredPrefix = `idf${m[1]}_`;
    } catch { /* ignore */ }
  }
  const toolsBase = process.env.IDF_TOOLS_PATH || path.join(os.homedir(), '.espressif');
  const pyEnvDir = path.join(toolsBase, 'python_env');
  try {
    const envs = fs.readdirSync(pyEnvDir)
      .filter((n) => /^idf[0-9._-]+py[0-9._-]+env$/.test(n))
      .sort((a, b) => {
        if (preferredPrefix) {
          const ap = a.startsWith(preferredPrefix) ? 1 : 0;
          const bp = b.startsWith(preferredPrefix) ? 1 : 0;
          if (ap !== bp) return bp - ap;
        }
        return b.localeCompare(a, undefined, { numeric: true });
      });
    for (const e of envs) {
      candidates.push(path.join(pyEnvDir, e, 'bin', 'python'));
      candidates.push(path.join(pyEnvDir, e, 'bin', 'python3'));
    }
  } catch { /* ignore */ }
  for (const py of candidates) {
    try {
      if (fs.existsSync(py) && fs.statSync(py).isFile()) return py;
    } catch { /* ignore */ }
  }
  return null;
}

let _cachedIdfEnv = null;
function resolveIdfEnv(idf) {
  if (_cachedIdfEnv && _cachedIdfEnv.idfPath === idf.idfPath) return _cachedIdfEnv;
  let pyBin = findIdfPython(idf.idfPath);
  const env = { ...process.env };
  if (idf.idfPath) env.IDF_PATH = idf.idfPath;
  if (pyBin && idf.idfPath) {
    const toolsPy = path.join(idf.idfPath, 'tools', 'idf_tools.py');
    if (fs.existsSync(toolsPy)) {
      try {
        const out = execFileSync(pyBin, [toolsPy, 'export', '--format=key-value'], {
          env,
          encoding: 'utf8',
          timeout: 15_000,
          stdio: ['ignore', 'pipe', 'pipe'],
        });
        for (const rawLine of out.split(/\r?\n/)) {
          const eq = rawLine.indexOf('=');
          if (eq <= 0) continue;
          const k = rawLine.slice(0, eq).trim();
          let v = rawLine.slice(eq + 1);
          if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(k)) continue;
          if (k === 'IDF_DEACTIVATE_FILE_PATH') {
            try { if (v && fs.existsSync(v)) fs.unlinkSync(v); } catch { /* ignore */ }
            continue;
          }
          if (k === 'PATH') v = v.replace(/\$PATH\b|\$\{PATH\}/g, process.env.PATH || '');
          env[k] = v;
        }
        if (env.IDF_PYTHON_ENV_PATH) {
          for (const exe of ['python', 'python3']) {
            const exportedPy = path.join(env.IDF_PYTHON_ENV_PATH, 'bin', exe);
            if (fs.existsSync(exportedPy) && fs.statSync(exportedPy).isFile()) {
              pyBin = exportedPy;
              break;
            }
          }
        }
      } catch { /* fall back to prepending venv bin below */ }
    }
    const venvBin = path.dirname(pyBin);
    const idfTools = path.join(idf.idfPath, 'tools');
    env.IDF_PYTHON_ENV_PATH = env.IDF_PYTHON_ENV_PATH || path.dirname(venvBin);
    // Keep venvBin FIRST on PATH so CMake find_package(Python3) resolves the ESP-IDF venv (with PyYAML)
    const parts = (env.PATH || '').split(path.delimiter).filter((p) => p && p !== venvBin && p !== idfTools);
    env.PATH = [venvBin, idfTools, ...parts].join(path.delimiter);
  }
  const resolved = { idfPath: idf.idfPath, pyBin, env };
  _cachedIdfEnv = resolved;
  return resolved;
}

function findIdfPy() {
  const candidates = [];
  if (process.env.IDF_PATH) candidates.push({ bin: path.join(process.env.IDF_PATH, 'tools', 'idf.py'), idfPath: process.env.IDF_PATH });
  const homeIdf = path.join(os.homedir(), 'esp', 'esp-idf');
  candidates.push({ bin: path.join(homeIdf, 'tools', 'idf.py'), idfPath: homeIdf });
  for (const dir of (process.env.PATH || '').split(path.delimiter).filter(Boolean)) {
    candidates.push({ bin: path.join(dir, 'idf.py'), idfPath: process.env.IDF_PATH || null });
  }
  for (const c of candidates) {
    try {
      if (fs.existsSync(c.bin) && fs.statSync(c.bin).isFile()) return c;
    } catch { /* ignore */ }
  }
  return null;
}

function writeIfChanged(file, text) {
  try {
    if (fs.existsSync(file)) {
      const prev = Buffer.isBuffer(text) ? fs.readFileSync(file) : fs.readFileSync(file, 'utf8');
      if (Buffer.isBuffer(text) ? prev.equals(text) : prev === text) return false;
    }
  } catch { /* rewrite */ }
  atomicWrite(file, text);
  return true;
}

export function resolveFirmwareBoardId(rawBoard) {
  if (!rawBoard) return DEFAULT_FIRMWARE_BOARD;
  const mapped = FIRMWARE_BOARD_ALIASES[rawBoard] || rawBoard;
  if (typeof mapped !== 'string' || !/^[A-Za-z0-9_-]+$/.test(mapped) || mapped === 'host_sim') {
    throw new StudioError(`board '${rawBoard}' does not have firmware support`, 400);
  }
  const bInfo = boardById(mapped) || boardById(rawBoard);
  const boardYaml = path.join(STUDIO_REPO_ROOT, 'boards', mapped, 'board.yaml');
  if ((bInfo && !bInfo.firmware) || !fs.existsSync(boardYaml)) {
    throw new StudioError(`board '${rawBoard}' does not have firmware support yet`, 400);
  }
  return mapped;
}

export async function stageFlashRunner({ genDir, files = null, projectName, target, board, idfEnv = null } = {}) {
  const componentsDir = path.join(STUDIO_REPO_ROOT, 'components');
  if (!fs.existsSync(componentsDir)) {
    throw new StudioError(`oe components directory not found at ${componentsDir}`, 503);
  }
  const boardId = resolveFirmwareBoardId(board);
  const boardDir = path.join(STUDIO_REPO_ROOT, 'boards', boardId);
  const runnerDir = path.join(cacheDir(), `flash_runner_${boardId}`);

  return withFileLock(`${runnerDir}.lock`, async () => {
    const mainDir = path.join(runnerDir, 'main');
    fs.mkdirSync(mainDir, { recursive: true });
    if (idfEnv) {
      const stampText = `${idfEnv.idfPath || ''}\n${idfEnv.pyBin || ''}\n`;
      const stampChanged = writeIfChanged(path.join(runnerDir, '.idf-env.stamp'), stampText);
      let cacheMismatch = false;
      const cmakeCache = path.join(runnerDir, 'build', 'CMakeCache.txt');
      if (!stampChanged && idfEnv.pyBin && fs.existsSync(cmakeCache)) {
        try {
          const cacheTxt = fs.readFileSync(cmakeCache, 'utf8');
          const pyMatch = /^(?:PYTHON|Python3_EXECUTABLE):FILEPATH=(.+)$/m.exec(cacheTxt);
          if (pyMatch && pyMatch[1].trim() !== idfEnv.pyBin) cacheMismatch = true;
        } catch { /* ignore */ }
      }
      if (stampChanged || cacheMismatch) {
        fs.rmSync(path.join(runnerDir, 'build'), { recursive: true, force: true });
        try { fs.unlinkSync(path.join(runnerDir, 'sdkconfig')); } catch { /* ignore */ }
      }
    }

    const posix = (p) => p.replace(/\\/g, '/');
    const repoSdkDefaults = path.join(STUDIO_REPO_ROOT, 'sdkconfig.defaults');
    const boardSdkDefaults = path.join(boardDir, 'sdkconfig.board');
    const boardPartitions = path.join(boardDir, 'partitions.csv');

    const sdkDefaultsEntries = [];
    if (fs.existsSync(repoSdkDefaults)) sdkDefaultsEntries.push(`    "${posix(repoSdkDefaults)}"`);
    if (fs.existsSync(boardSdkDefaults)) sdkDefaultsEntries.push(`    "${posix(boardSdkDefaults)}"`);
    sdkDefaultsEntries.push('    "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.studio"');

    const cmakeRoot = [
      'cmake_minimum_required(VERSION 3.16)',
      `set(OE_BOARD "${boardId}")`,
      `set(EXTRA_COMPONENT_DIRS "${posix(componentsDir)}")`,
      'set(SDKCONFIG_DEFAULTS',
      ...sdkDefaultsEntries,
      ')',
      'include($ENV{IDF_PATH}/tools/cmake/project.cmake)',
      'project(oe_studio_app)',
      '',
    ].join('\n');
    const cmakeChanged = writeIfChanged(path.join(runnerDir, 'CMakeLists.txt'), cmakeRoot);

    let partChanged = false;
    const hasBoardPartitions = fs.existsSync(boardPartitions);
    if (hasBoardPartitions) {
      partChanged = writeIfChanged(path.join(runnerDir, 'partitions.csv'), fs.readFileSync(boardPartitions, 'utf8'));
    }

    const sdkStudioLines = [
      ...(hasBoardPartitions ? [
        'CONFIG_PARTITION_TABLE_CUSTOM=y',
        'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"',
      ] : []),
      'CONFIG_OE_UI_MAX_OBJECTS=256',
      'CONFIG_OE_UI_GRADIENTS=y',
      'CONFIG_OE_LVGL_EXT_STYLES=y',
      'CONFIG_OE_LVGL_EXT_GRID=y',
      'CONFIG_OE_LVGL_EXT_MULTI_CB=y',
      'CONFIG_OE_LVGL_EXT_MEDIA=y',
      'CONFIG_OE_LVGL_EXT_SUBJECTS=y',
      'CONFIG_OE_LVGL_EXT_ANIM=y',
      'CONFIG_OE_LVGL_EXT_TRANSLATION=y',
      '',
    ];
    const sdkChanged = writeIfChanged(path.join(runnerDir, 'sdkconfig.studio'), sdkStudioLines.join('\n'));

    if (cmakeChanged || partChanged || sdkChanged) {
      try { fs.unlinkSync(path.join(runnerDir, 'sdkconfig')); } catch { /* ignore */ }
    }

    for (const f of fs.readdirSync(mainDir)) {
      if (/_(gen\.[ch]|events\.c)$/.test(f) && !f.startsWith(`${projectName}_`)) {
        try { fs.unlinkSync(path.join(mainDir, f)); } catch { /* ignore */ }
      }
    }
    const genC = `${projectName}_gen.c`;
    const genH = `${projectName}_gen.h`;
    const evC = `${projectName}_events.c`;
    const srcs = ['"main.cpp"', `"${genC}"`];
    for (const f of [genC, genH]) {
      if (files && Object.hasOwn(files, f)) {
        writeIfChanged(path.join(mainDir, f), files[f]);
      } else {
        const srcPath = path.join(genDir, f);
        if (!fs.existsSync(srcPath)) throw new StudioError(`generated file '${f}' missing`, 500);
        writeIfChanged(path.join(mainDir, f), fs.readFileSync(srcPath));
      }
    }
    if (files && Object.hasOwn(files, evC)) {
      writeIfChanged(path.join(mainDir, evC), files[evC]);
      srcs.push(`"${evC}"`);
    } else if (genDir && fs.existsSync(path.join(genDir, evC))) {
      writeIfChanged(path.join(mainDir, evC), fs.readFileSync(path.join(genDir, evC)));
      srcs.push(`"${evC}"`);
    } else {
      try { fs.unlinkSync(path.join(mainDir, evC)); } catch { /* ignore */ }
    }

    const isLvgl = target === 'lvgl' ? 1 : 0;
    const appEntry = [
      '#pragma once',
      `#include "${genH}"`,
      `#define OE_APP_NAME "${projectName}"`,
      `#define OE_APP_TARGET_LVGL ${isLvgl}`,
      `#define OE_APP_INIT ${projectName}_init`,
      `#define OE_APP_FRAME ${projectName}_frame`,
      '',
    ].join('\n');
    writeIfChanged(path.join(mainDir, 'app_entry.h'), appEntry);

    const cmakeMain = [
      'idf_component_register(',
      `    SRCS ${srcs.join(' ')}`,
      '    INCLUDE_DIRS "."',
      '    REQUIRES oe_board oe_hal oe_co5300 oe_cst9217 oe_gfx oe_ui oe_lvgl_compat nvs_flash esp_timer',
      ')',
      '',
    ].join('\n');
    writeIfChanged(path.join(mainDir, 'CMakeLists.txt'), cmakeMain);

    const mainCpp = [
      '#include "app_entry.h"',
      '#include "oe_board.h"',
      '#include "oe_co5300.h"',
      '#include "oe_cst9217.h"',
      '#include "oe_gfx.h"',
      '#include "oe_ui.h"',
      '#if OE_APP_TARGET_LVGL',
      '#include "lvgl.h"',
      '#endif',
      '#include "esp_attr.h"',
      '#include "esp_err.h"',
      '#include "esp_log.h"',
      '#include "esp_timer.h"',
      '#include "nvs_flash.h"',
      '#include "freertos/FreeRTOS.h"',
      '#include "freertos/task.h"',
      '',
      'static const char *TAG = "oe_studio_app";',
      'static EXT_RAM_BSS_ATTR oe_ui_ctx_t s_ctx;',
      'static oe_gfx_surface_t s_fb_front = {};',
      'static oe_gfx_surface_t s_fb_back  = {};',
      'static oe_board_t       s_board    = {};',
      '',
      'extern "C" void app_main(void) {',
      '    esp_err_t nvs_err = nvs_flash_init();',
      '    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {',
      '        ESP_ERROR_CHECK(nvs_flash_erase());',
      '        nvs_err = nvs_flash_init();',
      '    }',
      '    ESP_ERROR_CHECK(nvs_err);',
      '',
      '    ESP_ERROR_CHECK(oe_board_init(&s_board, OE_BOARD_INIT_DISPLAY | OE_BOARD_INIT_TOUCH));',
      '    oe_cst9217_set_notify_task(xTaskGetCurrentTaskHandle());',
      '',
      '    if (!oe_gfx_surface_alloc(&s_fb_front) || !oe_gfx_surface_alloc(&s_fb_back)) {',
      '        ESP_LOGE(TAG, "Failed to allocate PSRAM framebuffers");',
      '        return;',
      '    }',
      '',
      '    oe_ui_ctx_init(&s_ctx, OE_DISP_W, OE_DISP_H);',
      '#if OE_APP_TARGET_LVGL',
      '    oe_lvgl_bind_ctx(&s_ctx);',
      '    oe_lvgl_bind_display(&s_fb_front, &s_fb_back);',
      '    lv_tick_set_cb([]() -> uint32_t { return (uint32_t)(esp_timer_get_time() / 1000); });',
      '    OE_APP_INIT();',
      '#else',
      '    OE_APP_INIT(&s_ctx, &s_fb_front, &s_fb_back);',
      '#endif',
      '    ESP_LOGI(TAG, "oe-studio app \'%s\' running on %s (%s, target=%s)",',
      '             OE_APP_NAME, s_board.board_id ? s_board.board_id : "board",',
      '             oe_board_variant(), OE_APP_TARGET_LVGL ? "lvgl" : "native");',
      '',
      '    while (true) {',
      '        int64_t t0 = esp_timer_get_time();',
      '        oe_touch_sample_t tp = {};',
      '        oe_cst9217_poll(&tp);',
      '#if OE_APP_TARGET_LVGL',
      '        oe_lvgl_feed_touch(&tp);',
      '        uint32_t wait_ms = lv_timer_handler();',
      '        bool active = (wait_ms < LV_NO_TIMER_READY) || tp.pressed;',
      '#else',
      '        bool active = OE_APP_FRAME(&tp, t0);',
      '#endif',
      '        if (active) {',
      '            int64_t elapsed_ms = (esp_timer_get_time() - t0) / 1000;',
      '            int64_t sleep_ms = 16 - elapsed_ms;',
      '            vTaskDelay(pdMS_TO_TICKS(sleep_ms > 1 ? sleep_ms : 1));',
      '        } else {',
      '            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));',
      '        }',
      '    }',
      '}',
      '',
    ].join('\n');
    writeIfChanged(path.join(mainDir, 'main.cpp'), mainCpp);

    return runnerDir;
  });
}
import { parseXml, serializeXml, XmlError, elements, attr } from './xml.js';
import { analyze } from './analyze.js';
import { generate, eventsStubs } from './gen.js';
import { apply, outline, EditError } from './edit.js';
import { unifiedDiff } from './diff.js';
import { describe, LOOK_PROPS, STUDIO_VERSION } from './schema.js';
import { decodePng } from './png.js';
import { parseExpr, evalExpr } from './expr.js';
import { loadCheck } from './check.js';

export class StudioError extends Error {
  constructor(msg, status = 400, extra = {}) { super(msg); this.status = status; Object.assign(this, extra); }
}

const SKIP_DIRS = new Set(['node_modules', '.git', '.oe-history', '.oe-studio', 'gen', 'build', 'managed_components']);
const FORBIDDEN_OUT_DIRS = new Set(['.git', '.oe-studio', '.oe-history', 'node_modules', 'managed_components']);
const MAX_FILE = 4 * 1024 * 1024;
const UNDO_DEPTH = 100;

const TEMPLATE = (name, { target, board } = {}) => {
  const tgtAttr = target ? ` target="${escXmlAttrVal(target)}"` : '';
  const panelAttr = board
    ? `board="${escXmlAttrVal(board.id)}" w="${board.w}" h="${board.h}" shape="${escXmlAttrVal(board.shape)}"`
    : 'w="466" h="466" shape="round"';
  return `<?xml version="1.0" encoding="UTF-8"?>
<oe-project name="${name}" version="0" studio-version="${STUDIO_VERSION}"${tgtAttr}>
  <panel ${panelAttr}/>
  <theme>
    <value name="accent" type="color" v="#36D1DC"/>
  </theme>
  <page name="home" keep="true">
    <label x="center" y="center" text="Hello" text-color="$accent" font="28"/>
  </page>
</oe-project>
`;
};

function atomicWrite(file, text) {
  const tmp = `${file}.tmp-${process.pid}-${Date.now()}-${crypto.randomBytes(6).toString('hex')}`;
  try {
    fs.writeFileSync(tmp, text);
    fs.renameSync(tmp, file);
  } catch (e) {
    try { fs.unlinkSync(tmp); } catch { /* ignore */ }
    throw e;
  }
}

function escXmlAttrVal(v) {
  return String(v).replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/[\r\n]+/g, ' ');
}

function setTagAttr(tag, name, value, { onlyIfMissing = false } = {}) {
  const re = new RegExp(`(\\s${name}\\s*=\\s*)("[^"]*"|'[^']*')`);
  const esc = escXmlAttrVal(value);
  if (re.test(tag)) return onlyIfMissing ? tag : tag.replace(re, (_, p1) => `${p1}"${esc}"`);
  return tag.replace(/\s*(\/?>)$/, (_, p1) => ` ${name}="${esc}"${p1}`);
}

/** Set the root element's version, studio-version, and optional author metadata without reformatting the rest of the text. */
export function setRootVersion(text, n, studioVersion = STUDIO_VERSION, meta = null) {
  const m = /<oe-project\b[^>]*>/.exec(text);
  if (!m) throw new StudioError('no <oe-project> element');
  const tag = m[0];
  let next = /\sversion\s*=\s*("[^"]*"|'[^']*')/.test(tag)
    ? tag.replace(/(\sversion\s*=\s*)("[^"]*"|'[^']*')/, (_, p1) => `${p1}"${n}"`)
    : tag.replace(/^<oe-project\b/, () => `<oe-project version="${n}"`);
  if (studioVersion) {
    const escSv = escXmlAttrVal(studioVersion);
    next = /\sstudio-version\s*=\s*("[^"]*"|'[^']*')/.test(next)
      ? next.replace(/(\sstudio-version\s*=\s*)("[^"]*"|'[^']*')/, (_, p1) => `${p1}"${escSv}"`)
      : next.replace(/(\sversion\s*=\s*(?:"[^"]*"|'[^']*'))/, (_, p1) => `${p1} studio-version="${escSv}"`);
  }
  if (meta && typeof meta === 'object') {
    if (meta.author) next = setTagAttr(next, 'author', meta.author, { onlyIfMissing: true });
    if (meta.updatedBy) next = setTagAttr(next, 'updated-by', meta.updatedBy);
    if (meta.updatedAt) next = setTagAttr(next, 'updated-at', meta.updatedAt);
  }
  return text.slice(0, m.index) + next + text.slice(m.index + tag.length);
}

const DEFAULT_SETTINGS = {
  authorName: '',
  authorEmail: '',
  trackRevisions: true,
  stampXmlMetadata: true,
};

function sanitizeIdentityField(v, maxLen) {
  if (typeof v !== 'string') return '';
  return v.replace(/[\x00-\x1f\x7f<>"]/g, '').trim().slice(0, maxLen);
}

export class Workspace extends EventEmitter {
  constructor(dir) {
    super();
    if (!fs.existsSync(dir) || !fs.statSync(dir).isDirectory()) throw new StudioError(`${dir} is not a directory`);
    this.root = fs.realpathSync(dir);
    this.docs = new Map();
    this._flashing = false;
    this._flashChild = null;
    this._flashAborted = false;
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
      const rstat = fs.statSync(real);
      if (!rstat.isFile()) throw new StudioError(`'${rel}' is not a regular file`);
      if (rstat.size > MAX_FILE) throw new StudioError(`'${rel}' is larger than 4 MB`);
    } else if (mustExist) throw new StudioError(`no project '${rel}'`, 404);
    return { abs: real, rel: path.relative(this.root, real).split(path.sep).join('/') };
  }

  _scanProjects({ withMeta = false } = {}) {
    const out = [];
    const buf = Buffer.allocUnsafe(8192);
    const attrVal = (tag, attrName) => {
      const m = new RegExp(`\\s${attrName}\\s*=\\s*(?:"([^"]*)"|'([^']*)')`).exec(tag);
      return m ? (m[1] ?? m[2] ?? null) : null;
    };
    const walk = (dir, depth) => {
      let ents;
      try { ents = fs.readdirSync(dir, { withFileTypes: true }); } catch { return; }
      for (const e of ents.sort((a, b) => a.name.localeCompare(b.name))) {
        if (e.name.startsWith('.') && e.name !== '.') continue;
        const f = path.join(dir, e.name);
        if (e.isDirectory()) { if (depth < 5 && !SKIP_DIRS.has(e.name)) walk(f, depth + 1); continue; }
        if (!e.isFile() || !e.name.endsWith('.xml')) continue;
        let head = '';
        let bytes = 0;
        let fd = -1;
        try {
          fd = fs.openSync(f, 'r');
          const st = fs.fstatSync(fd);
          if (!st.isFile() || st.size > MAX_FILE) { fs.closeSync(fd); fd = -1; continue; }
          bytes = st.size;
          const n = fs.readSync(fd, buf, 0, buf.length, 0);
          fs.closeSync(fd);
          fd = -1;
          head = buf.toString('utf8', 0, n);
        } catch {
          if (fd >= 0) { try { fs.closeSync(fd); } catch { /* ignore */ } }
          continue;
        }
        const rootTag = /<oe-project\b[^>]*>/.exec(head)?.[0];
        if (!rootTag) continue;
        const rel = path.relative(this.root, f).split(path.sep).join('/');
        const name = attrVal(rootTag, 'name');
        const verStr = attrVal(rootTag, 'version');
        const fromAttr = verStr && /^\d+$/.test(verStr) ? Number(verStr) : 0;
        const idx = this.historyIndex(rel);
        const fromIdx = idx.length ? Math.max(...idx.map((it) => it.n)) : 0;
        const version = Math.max(fromIdx, fromAttr);
        const doc = this.docs.get(rel);
        const dirty = !!doc?.dirty;
        if (!withMeta) {
          out.push({ path: rel, name, version, dirty });
        } else {
          const last = idx.length ? idx[idx.length - 1] : null;
          const studioVersion = attrVal(rootTag, 'studio-version');
          const xmlAuthor = attrVal(rootTag, 'author');
          const xmlUpdatedBy = attrVal(rootTag, 'updated-by');
          const xmlUpdatedAt = attrVal(rootTag, 'updated-at');
          const lastAuthor = last?.author
            ? (last.email ? `${last.author} <${last.email}>` : last.author)
            : (xmlUpdatedBy || xmlAuthor || '');
          out.push({
            path: rel,
            name,
            version,
            studioVersion,
            dirty,
            historyCount: idx.length,
            lastAuthor,
            lastTime: last?.time || xmlUpdatedAt || null,
            lastMessage: last?.message || '',
            bytes: last?.bytes || bytes,
          });
        }
      }
    };
    walk(this.root, 0);
    return out;
  }

  /** Projects (XML files whose root is <oe-project>), up to five directories deep. */
  list() {
    return this._scanProjects({ withMeta: false });
  }

  historyDir(rel) {
    const { abs } = this.file(rel, { mustExist: false });
    const dir = path.join(path.dirname(abs), '.oe-history', path.basename(abs, '.xml'));
    return this._ensureInsideRoot(dir, 'the history folder is outside the workspace');
  }

  historyIndex(rel) {
    const f = path.join(this.historyDir(rel), 'index.json');
    if (!fs.existsSync(f)) return [];
    try {
      const real = fs.realpathSync(f);
      if (real !== this.root && !real.startsWith(this.root + path.sep)) return [];
      const v = JSON.parse(fs.readFileSync(real, 'utf8'));
      return Array.isArray(v) ? v : [];
    } catch { return []; }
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
      const baseVersion = this.diskVersion(norm);
      d = {
        path: norm,
        abs,
        text,
        savedText: text,
        rev: 1,
        baseVersion,
        undo: [],
        redo: [],
        curLabel: baseVersion ? `Opened v${baseVersion}` : 'Opened',
        curTime: new Date().toISOString(),
        dirty: false,
      };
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

  _scanTests(d) {
    const dir = path.join(path.dirname(d.abs), 'tests');
    if (!fs.existsSync(dir)) return [];
    let realDir;
    try { realDir = fs.realpathSync(dir); } catch { return []; }
    if (realDir !== this.root && !realDir.startsWith(this.root + path.sep)) return [];
    let ents;
    try { ents = fs.readdirSync(realDir, { withFileTypes: true }); } catch { return []; }
    const out = [];
    for (const e of ents.sort((a, b) => a.name.localeCompare(b.name))) {
      if (!e.name.endsWith('.check.xml')) continue;
      const f = path.join(realDir, e.name);
      let real;
      try { real = fs.realpathSync(f); } catch { continue; }
      if (real !== this.root && !real.startsWith(this.root + path.sep)) continue;
      let st;
      try { st = fs.statSync(real); } catch { continue; }
      if (!st.isFile() || st.size > MAX_FILE) continue;
      let text;
      try { text = fs.readFileSync(real, 'utf8'); } catch { continue; }
      const head = text.slice(0, 4096);
      const pm = /<oe-check\b[^>]*\bproject\s*=\s*(?:"([^"]+)"|'([^']+)')/.exec(head);
      const proj = pm ? (pm[1] ?? pm[2]) : null;
      if (proj && path.resolve(path.dirname(real), proj) !== d.abs) continue;
      const nm = /<oe-check\b[^>]*\bname\s*=\s*(?:"([^"]+)"|'([^']+)')/.exec(head);
      const name = (nm ? (nm[1] ?? nm[2]) : null) || path.basename(e.name, '.check.xml');
      const file = path.relative(this.root, real).split(path.sep).join('/');
      out.push({ name, file, text });
    }
    return out;
  }

  state(d, { full = true } = {}) {
    const an = this.analysis(d);
    const actions = [
      ...d.undo.map((u, i) => ({ index: i, label: u.label, time: u.time, current: false, future: false })),
      { index: d.undo.length, label: d.curLabel || 'Current', time: d.curTime || null, current: true, future: false },
      ...d.redo.slice().reverse().map((r, i) => ({ index: d.undo.length + 1 + i, label: r.label, time: r.time, current: false, future: true })),
    ];
    const out = { path: d.path, rev: d.rev, version: d.baseVersion, dirty: d.dirty, canUndo: d.undo.length > 0, canRedo: d.redo.length > 0, actions, diags: an.diags };
    if (full) {
      const fmtColor = (n) => `#${(n & 0xffffff).toString(16).toUpperCase().padStart(6, '0')}`;
      const valuePaths = new Map();
      const lookPaths = new Map();
      const partPaths = new Map();
      const motionPaths = new Map();
      const stringPaths = new Map();
      const tokens = [];
      if (an.root) {
        const topEls = elements(an.root);
        for (let i = 0; i < topEls.length; i++) {
          const el = topEls[i];
          const p = String(i);
          if (el.name === 'theme') {
            const kids = elements(el);
            for (let j = 0; j < kids.length; j++) {
              const c = kids[j];
              const cp = `${p}/${j}`;
              const nm = attr(c, 'name');
              if (c.name === 'value' && nm) {
                valuePaths.set(nm, cp);
                const mv = an.model?.values?.[nm];
                const type = mv?.type ?? attr(c, 'type') ?? 'string';
                let value = mv ? (mv.type === 'color' ? fmtColor(mv.v) : mv.v) : (attr(c, 'v') ?? '');
                if (!mv && type === 'color' && typeof value === 'string') {
                  const m = /^#([0-9a-fA-F]{3}|[0-9a-fA-F]{6})$/.exec(value);
                  if (m) value = fmtColor(parseInt(m[1].length === 3 ? m[1].split('').map((x) => x + x).join('') : m[1], 16));
                }
                tokens.push({ name: nm, type, value, path: cp });
              } else if (c.name === 'look' && nm) {
                lookPaths.set(nm, cp);
              }
            }
          } else if (el.name === 'part-def') {
            const nm = attr(el, 'name');
            if (nm) partPaths.set(nm, p);
          } else if (el.name === 'motion') {
            const nm = attr(el, 'name');
            if (nm) motionPaths.set(nm, p);
          } else if (el.name === 'strings') {
            const kids = elements(el);
            for (let j = 0; j < kids.length; j++) {
              const c = kids[j];
              if (c.name === 's') {
                const sid = attr(c, 'id');
                if (sid) stringPaths.set(sid, `${p}/${j}`);
              }
            }
          }
        }
      }
      const lookUses = Object.create(null);
      if (an.model) {
        const countWidget = (w) => {
          for (const ln of w.attrs?.look || []) lookUses[ln] = (lookUses[ln] || 0) + 1;
          for (const c of w.children || []) countWidget(c);
          for (const s of w.subs || []) for (const c of s.children || []) countWidget(c);
        };
        for (const pg of an.model.pages) {
          for (const ln of pg.attrs?.look || []) lookUses[ln] = (lookUses[ln] || 0) + 1;
          for (const c of pg.children || []) countWidget(c);
        }
      }
      out.text = d.text;
      out.outline = an.root ? outline(an.root) : null;
      out.pages = an.model ? an.model.pages.map((p) => p.name) : [];
      out.target = an.model?.target || null;
      out.studioVersion = STUDIO_VERSION;
      out.projectStudioVersion = an.model?.studioVersion ?? null;
      out.author = an.model?.author ?? null;
      out.updatedBy = an.model?.updatedBy ?? null;
      out.updatedAt = an.model?.updatedAt ?? null;
      out.vars = an.model ? Object.fromEntries(Object.entries(an.model.vars).map(([k, v]) => [k, {
        name: k,
        type: v.type,
        init: v.type === 'color' ? fmtColor(v.init) : v.init,
        ...(v.min !== undefined ? { min: v.min } : {}),
        ...(v.max !== undefined ? { max: v.max } : {}),
      }])) : {};
      out.langs = an.model?.strings?.langs || [];
      out.panel = an.model?.panel || null;
      out.assets = an.model ? Object.entries(an.model.assets).map(([name, a]) => ({ name, file: a.file })) : [];
      out.tokens = tokens;
      out.looks = an.model ? Object.entries(an.model.looks).map(([name, lk]) => ({
        name,
        props: lk.props.map((p) => ({
          part: p.part,
          prop: p.prop,
          state: p.state || null,
          value: Object.hasOwn(LOOK_PROPS, p.prop) && LOOK_PROPS[p.prop].type === 'color' && typeof p.value === 'number' ? fmtColor(p.value) : p.value,
        })),
        uses: lookUses[name] || 0,
        path: lookPaths.get(name) ?? null,
      })) : [];
      out.parts = an.model ? Object.entries(an.model.parts).map(([name, pt]) => ({
        name,
        inputs: Object.entries(pt.inputs).map(([iname, inp]) => ({
          name: iname,
          type: inp.type,
          def: inp.type === 'color' && typeof inp.default === 'number' ? fmtColor(inp.default) : inp.default,
        })),
        flavors: Object.keys(pt.flavors),
        hasHole: !!pt.hole,
        path: partPaths.get(name) ?? null,
      })) : [];
      out.motions = an.model ? Object.entries(an.model.motions).map(([name, m]) => ({
        name,
        repeat: m.repeat,
        reverse: !!m.reverse,
        totalMs: m.steps.reduce((acc, s) => Math.max(acc, (s.delay || 0) + (s.ms || 0)), 0),
        steps: m.steps.map((s) => ({
          target: s.target,
          prop: s.prop,
          from: s.from,
          to: s.to,
          ms: s.ms,
          delay: s.delay,
          ease: s.ease,
        })),
        path: motionPaths.get(name) ?? null,
      })) : [];
      out.strings = an.model?.strings ? {
        langs: an.model.strings.langs,
        rows: Object.entries(an.model.strings.table).map(([id, vals]) => ({
          id,
          vals: { ...vals },
          path: stringPaths.get(id) ?? null,
        })),
      } : null;
      out.tests = this._scanTests(d).map(({ name, file }) => ({ name, file }));
    }
    return out;
  }

  get(rel) { return this.state(this.doc(rel)); }

  _describeOps(ops) {
    if (!Array.isArray(ops) || !ops.length) return 'Edit';
    if (ops.length === 1) {
      const o = ops[0] || {};
      if (o.op === 'set') return o.value === null || o.value === undefined ? `Remove ${o.attr}` : `Set ${o.attr}=${String(o.value).slice(0, 24)}`;
      if (o.op === 'add') {
        const tag = /^<\s*([A-Za-z_][\w-]*)/.exec(String(o.xml || '').trim())?.[1];
        return tag ? `Add <${tag}>` : 'Add element';
      }
      if (o.op === 'remove') return 'Remove element';
      if (o.op === 'move') return 'Move element';
      if (o.op === 'text') return 'Edit XML source';
      return `Edit (${o.op || 'op'})`;
    }
    const sets = ops.filter((o) => o?.op === 'set');
    if (sets.length === ops.length) {
      const attrs = [...new Set(sets.map((o) => o.attr))];
      if (attrs.length <= 2) return `Set ${attrs.join(', ')}`;
      return `Update ${ops.length} properties`;
    }
    if (ops.every((o) => o?.op === 'remove')) return `Remove ${ops.length} elements`;
    return `Edit (${ops.length} changes)`;
  }

  _commit(d, text, why, label) {
    if (text === d.text) return;
    d.undo.push({ text: d.text, label: d.curLabel || 'Edit', time: d.curTime || new Date().toISOString() });
    if (d.undo.length > UNDO_DEPTH) d.undo.shift();
    d.redo = [];
    d.text = text;
    d.curLabel = label || (why === 'text' ? 'Edit XML source' : 'Edit');
    d.curTime = new Date().toISOString();
    d.rev++;
    d.dirty = d.text !== d.savedText;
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
    this._commit(d, serializeXml(root), 'edit', this._describeOps(ops));
    return this.state(d);
  }

  /** Replace the working text verbatim (the source editor; may be ill-formed while typing). */
  setText(rel, text, { rev } = {}) {
    if (typeof text !== 'string') throw new StudioError('text must be a string');
    if (Buffer.byteLength(text) > MAX_FILE) throw new StudioError('text is larger than 4 MB');
    const d = this.doc(rel);
    this._checkRev(d, rev);
    this._commit(d, text, 'text', 'Edit XML source');
    return this.state(d);
  }

  undo(rel) {
    const d = this.doc(rel);
    if (!d.undo.length) throw new StudioError('nothing to undo', 409);
    d.redo.push({ text: d.text, label: d.curLabel, time: d.curTime });
    const prev = d.undo.pop();
    d.text = prev.text;
    d.curLabel = prev.label;
    d.curTime = prev.time;
    d.rev++;
    d.dirty = d.text !== d.savedText;
    this.emit('change', { path: d.path, rev: d.rev, why: 'undo' });
    return this.state(d);
  }

  redo(rel) {
    const d = this.doc(rel);
    if (!d.redo.length) throw new StudioError('nothing to redo', 409);
    d.undo.push({ text: d.text, label: d.curLabel, time: d.curTime });
    const next = d.redo.pop();
    d.text = next.text;
    d.curLabel = next.label;
    d.curTime = next.time;
    d.rev++;
    d.dirty = d.text !== d.savedText;
    this.emit('change', { path: d.path, rev: d.rev, why: 'redo' });
    return this.state(d);
  }

  /** Jump directly to any index in the in-memory undo/redo action stack. */
  jumpHistory(rel, index) {
    const d = this.doc(rel);
    const total = d.undo.length + 1 + d.redo.length;
    const idx = Number(index);
    if (!Number.isInteger(idx) || idx < 0 || idx >= total) {
      throw new StudioError(`history index must be 0..${total - 1}`, 400);
    }
    if (idx === d.undo.length) return this.state(d);
    const stack = [
      ...d.undo,
      { text: d.text, label: d.curLabel, time: d.curTime },
      ...d.redo.slice().reverse(),
    ];
    const target = stack[idx];
    d.undo = stack.slice(0, idx);
    d.text = target.text;
    d.curLabel = target.label;
    d.curTime = target.time;
    d.redo = stack.slice(idx + 1).reverse();
    d.rev++;
    d.dirty = d.text !== d.savedText;
    this.emit('change', { path: d.path, rev: d.rev, why: 'jump' });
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

  _settingsFile() {
    const dir = this._ensureInsideRoot(path.join(this.root, '.oe-studio'), 'the settings folder is outside the workspace');
    return path.join(dir, 'settings.json');
  }

  _readSettings() {
    const f = this._settingsFile();
    if (!fs.existsSync(f)) return { ...DEFAULT_SETTINGS };
    try {
      const real = fs.realpathSync(f);
      if (real !== this.root && !real.startsWith(this.root + path.sep)) return { ...DEFAULT_SETTINGS };
      const raw = JSON.parse(fs.readFileSync(real, 'utf8'));
      if (!raw || typeof raw !== 'object') return { ...DEFAULT_SETTINGS };
      return {
        authorName: sanitizeIdentityField(raw.authorName, 120),
        authorEmail: sanitizeIdentityField(raw.authorEmail, 160),
        trackRevisions: raw.trackRevisions !== undefined ? Boolean(raw.trackRevisions) : DEFAULT_SETTINGS.trackRevisions,
        stampXmlMetadata: raw.stampXmlMetadata !== undefined ? Boolean(raw.stampXmlMetadata) : DEFAULT_SETTINGS.stampXmlMetadata,
      };
    } catch { return { ...DEFAULT_SETTINGS }; }
  }

  _detectIdentity() {
    if (this._detectedIdentity) return this._detectedIdentity;
    const gitGet = (key) => {
      try {
        return sanitizeIdentityField(execFileSync('git', ['config', '--get', key], {
          cwd: this.root,
          encoding: 'utf8',
          timeout: 2000,
          stdio: ['ignore', 'pipe', 'ignore'],
        }), 160);
      } catch { return ''; }
    };
    let name = gitGet('user.name');
    const email = gitGet('user.email');
    if (!name) {
      try { name = sanitizeIdentityField(os.userInfo().username, 120); } catch { name = ''; }
    }
    this._detectedIdentity = { name, email };
    return this._detectedIdentity;
  }

  _formatAuthor(s) {
    const name = sanitizeIdentityField(s?.authorName || '', 120);
    const email = sanitizeIdentityField(s?.authorEmail || '', 160);
    if (name && email) return `${name} <${email}>`;
    return name || email || '';
  }

  /** Summary of every project's XML revision status across the workspace. */
  revisionSummary() {
    return this._scanProjects({ withMeta: true });
  }

  getSettings() {
    return {
      settings: this._readSettings(),
      detected: this._detectIdentity(),
      revisions: this.revisionSummary(),
    };
  }

  updateSettings(patch = {}) {
    const cur = this._readSettings();
    const next = {
      authorName: patch.authorName !== undefined ? sanitizeIdentityField(patch.authorName, 120) : cur.authorName,
      authorEmail: patch.authorEmail !== undefined ? sanitizeIdentityField(patch.authorEmail, 160) : cur.authorEmail,
      trackRevisions: patch.trackRevisions !== undefined ? Boolean(patch.trackRevisions) : cur.trackRevisions,
      stampXmlMetadata: patch.stampXmlMetadata !== undefined ? Boolean(patch.stampXmlMetadata) : cur.stampXmlMetadata,
    };
    const f = this._settingsFile();
    const dir = path.dirname(f);
    fs.mkdirSync(dir, { recursive: true, mode: 0o700 });
    const realDir = fs.realpathSync(dir);
    if (realDir !== this.root && !realDir.startsWith(this.root + path.sep)) {
      throw new StudioError('the settings folder is outside the workspace', 403);
    }
    const target = path.join(realDir, 'settings.json');
    atomicWrite(target, `${JSON.stringify(next, null, 2)}\n`);
    try { fs.chmodSync(target, 0o600); } catch { /* ignore */ }
    this.emit('change', { path: null, why: 'settings' });
    return this.getSettings();
  }

  save(rel, { message = '', baseVersion, author } = {}) {
    const d = this.doc(rel);
    const disk = this.diskVersion(d.path);
    const base = baseVersion ?? d.baseVersion;
    if (Number(base) !== disk) throw new StudioError(`version ${disk} was saved since you started from ${base}`, 409, { version: disk });
    try { parseXml(d.text); } catch (e) {
      if (e instanceof XmlError) throw new StudioError(`not saved: the text is not well-formed XML (${e.message})`);
      throw e;
    }
    const settings = this._readSettings();
    const authorName = author !== undefined ? sanitizeIdentityField(author, 120) : settings.authorName;
    const authorEmail = author !== undefined ? '' : settings.authorEmail;
    const authorDisplay = this._formatAuthor({ authorName, authorEmail });
    const now = new Date().toISOString();
    const meta = (settings.stampXmlMetadata && authorDisplay)
      ? { author: authorDisplay, updatedBy: authorDisplay, updatedAt: now }
      : null;

    const n = settings.trackRevisions ? disk + 1 : Math.max(1, disk);
    const text = setRootVersion(d.text, n, STUDIO_VERSION, meta);
    if (settings.trackRevisions) {
      const hdir = this.historyDir(d.path);
      fs.mkdirSync(hdir, { recursive: true });
      const realHdir = fs.realpathSync(hdir);
      if (realHdir !== this.root && !realHdir.startsWith(this.root + path.sep)) throw new StudioError('the history folder is outside the workspace', 403);
      try {
        fs.writeFileSync(path.join(realHdir, `${n}.xml`), text, { flag: 'wx' });
      } catch (e) {
        if (e && e.code === 'EEXIST') {
          const latest = Math.max(n, this.diskVersion(d.path));
          throw new StudioError(`version ${latest} was saved since you started from ${base}`, 409, { version: latest });
        }
        throw e;
      }
      const idx = this.historyIndex(d.path);
      const entry = {
        n,
        time: now,
        message: String(message).slice(0, 500),
        bytes: Buffer.byteLength(text),
        studioVersion: STUDIO_VERSION,
      };
      if (authorName) entry.author = authorName;
      if (authorEmail) entry.email = authorEmail;
      idx.push(entry);
      atomicWrite(path.join(realHdir, 'index.json'), `${JSON.stringify(idx, null, 1)}\n`);
    }
    atomicWrite(d.abs, text);
    if (text !== d.text) { d.text = text; d.rev++; }
    d.savedText = d.text;
    d.baseVersion = n;
    d.dirty = false;
    this.emit('change', { path: d.path, rev: d.rev, why: 'save', version: n });
    return this.state(d);
  }

  create(rel, { name, target, board } = {}) {
    const f = this.file(rel, { mustExist: false });
    if (fs.existsSync(f.abs)) throw new StudioError(`'${f.rel}' already exists`, 409);
    const nm = name || path.basename(f.abs, '.xml').replace(/[^A-Za-z0-9_]/g, '_').replace(/^(\d)/, '_$1');
    if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(nm)) throw new StudioError('name must be a C identifier');
    if (target && target !== 'native' && target !== 'lvgl') throw new StudioError('target must be "native" or "lvgl"');
    let boardObj = null;
    if (board) {
      boardObj = boardById(board) || BOARDS.find((b) => b.id === board) || null;
      if (!boardObj) throw new StudioError(`unknown board '${board}'`);
    }
    fs.mkdirSync(path.dirname(f.abs), { recursive: true });
    fs.writeFileSync(f.abs, TEMPLATE(nm, { target, board: boardObj }), { flag: 'wx' });
    return this.save(f.rel, { message: 'created', baseVersion: 0 });
  }

  /** Safely delete an existing workspace .xml project file and its version history. */
  deleteProject(rel) {
    const { abs, rel: norm } = this.file(rel, { mustExist: true });
    const head = fs.readFileSync(abs, 'utf8').slice(0, 8192);
    if (!/<oe-project\b/.test(head)) throw new StudioError(`'${norm}' is not an oe-project file`, 400);
    const hdir = this.historyDir(norm);
    if (fs.existsSync(hdir)) {
      const hst = fs.lstatSync(hdir);
      if (hst.isSymbolicLink()) throw new StudioError('the history folder cannot be a symlink', 403);
      const realHdir = fs.realpathSync(hdir);
      if (realHdir !== this.root && realHdir.startsWith(this.root + path.sep)) {
        fs.rmSync(realHdir, { recursive: true, force: true });
      }
    }
    fs.unlinkSync(abs);
    this.docs.delete(norm);
    this.emit('change', { path: norm, why: 'delete' });
    return { deleted: norm };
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
    const real = fs.realpathSync(f);
    if (real !== this.root && !real.startsWith(this.root + path.sep)) throw new StudioError('version file is outside the workspace', 403);
    return fs.readFileSync(real, 'utf8');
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
  generate(rel, { out, target } = {}) {
    const { d, model } = this._model(rel);
    if (target && target !== 'native' && target !== 'lvgl') throw new StudioError('target must be "native" or "lvgl"');
    let dir = path.join(path.dirname(d.abs), 'gen');
    if (out) {
      if (typeof out !== 'string' || out.includes('\0') || path.isAbsolute(out)) throw new StudioError('out is a relative directory inside the workspace');
      const segs = out.split(/[\\/]/);
      if (segs.includes('..') || segs.some((p) => FORBIDDEN_OUT_DIRS.has(p))) throw new StudioError('out is a relative directory inside the workspace');
      dir = path.resolve(this.root, out);
      if (dir !== this.root && !dir.startsWith(this.root + path.sep)) throw new StudioError('out is outside the workspace', 403);
    }
    const safeDir = this._ensureInsideRoot(dir, 'out is outside the workspace');
    fs.mkdirSync(safeDir, { recursive: true });
    const real = fs.realpathSync(safeDir);
    if (real !== this.root && !real.startsWith(this.root + path.sep)) throw new StudioError('out is outside the workspace', 403);
    const g = generate(model, target ? { target } : {});
    const written = [];
    for (const [name, text] of Object.entries(g.files)) { atomicWrite(path.join(real, name), text); written.push(name); }
    const ev = path.join(real, `${model.name}_events.c`);
    let existing = null;
    if (fs.existsSync(ev)) {
      const evSt = fs.lstatSync(ev);
      if (evSt.isSymbolicLink()) throw new StudioError(`${model.name}_events.c cannot be a symlink`, 403);
      const realEv = fs.realpathSync(ev);
      if (realEv !== this.root && !realEv.startsWith(this.root + path.sep)) throw new StudioError(`${model.name}_events.c is outside the workspace`, 403);
      existing = fs.readFileSync(realEv, 'utf8');
    }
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
   * Interactive play-mode step: hit-test (x, y) on the current page or run an explicit action
   * string, evaluate state/page/lang/motion effects, and return the live rendered PNG + state.
   */
  async interact(rel, { page, lang, set = {}, x, y, action, history = [], drag = false, event = 'tap', targetLine, targetCol } = {}) {
    const { model } = this._model(rel);
    const curPage = page || model.start;
    const pageObj = model.pages.find((p) => p.name === curPage);
    if (!pageObj) throw new StudioError(`no page '${curPage}'`, 400);
    if (event !== undefined && event !== 'tap' && event !== 'long') {
      throw new StudioError('event must be "tap" or "long"', 400);
    }
    const curLang = lang || model.strings?.langs?.[0] || undefined;

    const fmtColor = (n) => `#${(n & 0xffffff).toString(16).toUpperCase().padStart(6, '0')}`;
    const env = Object.create(null);
    const nextSet = {};
    for (const [k, v] of Object.entries(model.vars)) {
      env[k] = v.init;
      if (set && Object.hasOwn(set, k)) {
        const raw = set[k];
        if (v.type === 'bool') {
          const b = raw === true || raw === 'true' || raw === 1 || raw === '1';
          env[k] = b;
          nextSet[k] = b;
        } else if (v.type === 'int') {
          const n = Math.trunc(Number(raw));
          env[k] = Number.isNaN(n) ? v.init : n;
          nextSet[k] = env[k];
        } else if (v.type === 'float') {
          const n = Number(raw);
          env[k] = Number.isNaN(n) ? v.init : n;
          nextSet[k] = env[k];
        } else if (v.type === 'color') {
          const n = typeof raw === 'string' ? parseInt(raw.replace(/^#/, ''), 16) : Number(raw);
          env[k] = Number.isNaN(n) ? v.init : (n & 0xffffff);
          nextSet[k] = fmtColor(env[k]);
        } else {
          env[k] = String(raw);
          nextSet[k] = env[k];
        }
      }
    }

    let nextPage = curPage;
    let nextLang = curLang;
    const nextHistory = Array.isArray(history) ? history.filter((h) => typeof h === 'string') : [];
    const triggered = [];
    let hitId = null;
    let hitLine = null;
    let hitCol = null;
    let motion = null;
    let nextMs;

    const actionsToRun = [];
    if (typeof action === 'string' && action.trim()) {
      for (const raw of action.split(';').map((s) => s.trim()).filter(Boolean)) {
        let m;
        if ((m = /^toggle:([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) actionsToRun.push({ k: 'toggle', var: m[1] });
        else if ((m = /^(inc|dec):([A-Za-z_][A-Za-z0-9_]*)(?:=(-?\d+(?:\.\d+)?))?$/.exec(raw))) actionsToRun.push({ k: m[1], var: m[2], step: m[3] ? Number(m[3]) : 1 });
        else if ((m = /^set:([A-Za-z_][A-Za-z0-9_]*)=(.+)$/.exec(raw))) actionsToRun.push({ k: 'set', var: m[1], exprSrc: m[2].trim() });
        else if ((m = /^go:([A-Za-z_][A-Za-z0-9_]*)(?:\s+[a-z-]+)?(?:\s+\d+)?$/.exec(raw))) actionsToRun.push({ k: 'go', page: m[1] });
        else if (raw === 'back') actionsToRun.push({ k: 'back' });
        else if ((m = /^lang:([A-Za-z][A-Za-z0-9-]*)$/.exec(raw))) actionsToRun.push({ k: 'lang', lang: m[1] });
        else if ((m = /^(show|close):([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) actionsToRun.push({ k: m[1], msgbox: m[2] });
        else if ((m = /^(play|stop):([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) actionsToRun.push({ k: m[1], motion: m[2] });
        else if ((m = /^call:([A-Za-z_][A-Za-z0-9_]*)$/.exec(raw))) actionsToRun.push({ k: 'call', fn: m[1] });
        else throw new StudioError(`unknown action '${raw}'`, 400);
      }
    } else if (x !== undefined && y !== undefined) {
      const px = Number(x);
      const py = Number(y);
      if (Number.isNaN(px) || Number.isNaN(py)) throw new StudioError('x and y must be numbers', 400);
      const pre = await this.preview(rel, { page: curPage, lang: curLang, set: nextSet, rectsOnly: true });
      const byPos = new Map();
      const indexWidgets = (w) => {
        const key = (w.line && w.col) ? `${w.line}:${w.col}` : null;
        if (key && !byPos.has(key)) byPos.set(key, w);
        for (const c of w.children || []) indexWidgets(c);
        for (const s of w.subs || []) {
          const sk = (s.line && s.col) ? `${s.line}:${s.col}` : null;
          if (sk && !byPos.has(sk)) byPos.set(sk, s);
          for (const c of s.children || []) indexWidgets(c);
        }
        if (w.kind === 'use' && w.part && model.parts[w.part]?.build) {
          indexWidgets(model.parts[w.part].build);
        }
      };
      for (const c of pageObj.children) indexWidgets(c);

      const applySliderOrArc = (r, w) => {
        const vDef = w.link && Object.hasOwn(model.vars, w.link) ? model.vars[w.link] : null;
        if (!vDef) return false;
        const taps = drag ? [] : (w.on || []).flatMap((o) => o.events?.tap || []);
        const changes = (w.on || []).flatMap((o) => o.events?.change || []);
        if (w.kind === 'slider') {
          hitId = w.attrs?.id || null;
          hitLine = r.line;
          hitCol = r.col;
          const min = w.attrs?.min ?? vDef.min ?? 0;
          const max = w.attrs?.max ?? vDef.max ?? 100;
          const frac = r.w >= r.h
            ? Math.max(0, Math.min(1, (px - r.x) / Math.max(1, r.w)))
            : Math.max(0, Math.min(1, 1 - (py - r.y) / Math.max(1, r.h)));
          const val = Math.round(min + frac * (max - min));
          actionsToRun.push({ k: 'set', var: w.link, value: { k: 'const', v: val } }, ...changes, ...taps);
          return true;
        }
        if (w.kind === 'arc' && w.attrs?.editable !== false) {
          hitId = w.attrs?.id || null;
          hitLine = r.line;
          hitCol = r.col;
          const min = w.attrs?.min ?? vDef.min ?? 0;
          const max = w.attrs?.max ?? vDef.max ?? 100;
          const bgStart = Number(w.attrs?.['bg-start'] ?? 135);
          const bgEnd = Number(w.attrs?.['bg-end'] ?? 45);
          const sweep = (((bgEnd - bgStart) % 360) + 360) % 360 || 360;
          const cx = r.x + r.w / 2;
          const cy = r.y + r.h / 2;
          const deg = ((Math.atan2(py - cy, px - cx) * 180) / Math.PI + 360) % 360;
          const relDeg = ((deg - bgStart) % 360 + 360) % 360;
          let frac;
          if (relDeg <= sweep) frac = relDeg / sweep;
          else frac = (relDeg - sweep) < (360 - relDeg) ? 1 : 0;
          const val = Math.round(min + frac * (max - min));
          actionsToRun.push({ k: 'set', var: w.link, value: { k: 'const', v: val } }, ...changes, ...taps);
          return true;
        }
        return false;
      };

      // Sticky drag target: keep tracking the active slider/arc even when the pointer leaves its rect
      let handledSticky = false;
      if (drag && targetLine !== undefined && targetCol !== undefined) {
        const tl = Number(targetLine), tc = Number(targetCol);
        if (Number.isInteger(tl) && Number.isInteger(tc)) {
          const sr = (pre.rects || []).find((r) => !r.hidden && r.line === tl && r.col === tc);
          const sw = byPos.get(`${tl}:${tc}`);
          if (sr && sw) handledSticky = applySliderOrArc(sr, sw);
        }
      }

      if (!handledSticky) {
        const hits = (pre.rects || []).filter((r) => !r.hidden && px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h);
        for (let i = hits.length - 1; i >= 0; i--) {
          const r = hits[i];
          const w = byPos.get(`${r.line}:${r.col}`);
          if (!w) continue;
          if (!drag && event === 'long') {
            const longs = (w.on || []).flatMap((o) => o.events?.long || []);
            if (longs.length) {
              hitId = w.attrs?.id || null;
              hitLine = r.line;
              hitCol = r.col;
              actionsToRun.push(...longs);
              break;
            }
            continue;
          }
          if (applySliderOrArc(r, w)) break;
          if (drag) continue;
          const taps = (w.on || []).flatMap((o) => o.events?.tap || []);
          const changes = (w.on || []).flatMap((o) => o.events?.change || []);
          const vDef = w.link && Object.hasOwn(model.vars, w.link) ? model.vars[w.link] : null;
          if ((w.kind === 'switch' || w.kind === 'checkbox') && w.link) {
            hitId = w.attrs?.id || null;
            hitLine = r.line;
            hitCol = r.col;
            actionsToRun.push({ k: 'toggle', var: w.link }, ...changes, ...taps);
            break;
          }
          if ((w.kind === 'dropdown' || w.kind === 'roller') && w.link && vDef) {
            hitId = w.attrs?.id || null;
            hitLine = r.line;
            hitCol = r.col;
            const opts = Array.isArray(w.attrs?.options)
              ? w.attrs.options
              : (typeof w.attrs?.options === 'string' ? w.attrs.options.split('|').filter((s) => s.length > 0) : []);
            const count = Math.max(1, opts.length || ((vDef.max ?? 0) - (vDef.min ?? 0) + 1));
            const cur = Number(env[w.link] ?? vDef.init) || 0;
            const step = (w.kind === 'roller' && py < r.y + r.h / 2) ? -1 : 1;
            const nextIdx = ((cur + step) % count + count) % count;
            actionsToRun.push({ k: 'set', var: w.link, value: { k: 'const', v: nextIdx } }, ...changes, ...taps);
            break;
          }
          if (w.kind === 'spinbox' && w.link && vDef) {
            hitId = w.attrs?.id || null;
            hitLine = r.line;
            hitCol = r.col;
            actionsToRun.push({ k: px < r.x + r.w / 2 ? 'dec' : 'inc', var: w.link, step: w.attrs?.step ?? 1 }, ...changes, ...taps);
            break;
          }
          if (taps.length) {
            hitId = w.attrs?.id || null;
            hitLine = r.line;
            hitCol = r.col;
            actionsToRun.push(...taps);
            break;
          }
        }
      }
    }

    const clampVar = (v, val) => {
      let out = v.type === 'int' ? Math.trunc(val) : val;
      if (v.min !== undefined && out < v.min) out = v.min;
      if (v.max !== undefined && out > v.max) out = v.max;
      return out;
    };

    for (const act of actionsToRun) {
      switch (act.k) {
        case 'toggle': {
          if (!Object.hasOwn(model.vars, act.var)) break;
          const v = model.vars[act.var];
          if (v.type === 'bool') {
            env[act.var] = !env[act.var];
            nextSet[act.var] = env[act.var];
          } else if (v.type === 'int') {
            env[act.var] = env[act.var] ? 0 : 1;
            nextSet[act.var] = env[act.var];
          }
          triggered.push(`toggle:${act.var}`);
          break;
        }
        case 'inc': case 'dec': {
          if (!Object.hasOwn(model.vars, act.var)) break;
          const v = model.vars[act.var];
          const step = act.step ?? 1;
          const val = clampVar(v, Number(env[act.var] ?? v.init) + (act.k === 'inc' ? step : -step));
          env[act.var] = val;
          nextSet[act.var] = val;
          triggered.push(`${act.k}:${act.var}${step !== 1 ? `=${step}` : ''}`);
          break;
        }
        case 'set': {
          if (!Object.hasOwn(model.vars, act.var)) break;
          const v = model.vars[act.var];
          let val;
          if (act.value) {
            val = act.value.k === 'const' ? act.value.v : evalExpr(act.value.ast, env);
          } else if (act.exprSrc !== undefined) {
            let rhs = act.exprSrc;
            if (rhs.startsWith('{') && rhs.endsWith('}')) rhs = rhs.slice(1, -1);
            try { val = evalExpr(parseExpr(rhs), env); } catch (e) { throw new StudioError(`set:${act.var}: ${e.message}`, 400); }
          }
          if (v.type === 'bool') {
            env[act.var] = Boolean(val);
            nextSet[act.var] = env[act.var];
          } else if (v.type === 'int' || v.type === 'float') {
            env[act.var] = clampVar(v, Number(val));
            nextSet[act.var] = env[act.var];
          } else if (v.type === 'color') {
            const n = typeof val === 'string' ? parseInt(val.replace(/^#/, ''), 16) : Number(val);
            env[act.var] = n & 0xffffff;
            nextSet[act.var] = fmtColor(env[act.var]);
          } else {
            env[act.var] = String(val);
            nextSet[act.var] = env[act.var];
          }
          triggered.push(`set:${act.var}=${nextSet[act.var]}`);
          break;
        }
        case 'go': {
          if (model.pages.some((p) => p.name === act.page)) {
            if (act.page !== nextPage) nextHistory.push(nextPage);
            nextPage = act.page;
            triggered.push(`go:${act.page}`);
          }
          break;
        }
        case 'back': {
          if (nextHistory.length) {
            nextPage = nextHistory.pop();
            triggered.push('back');
          }
          break;
        }
        case 'lang': {
          if (model.strings?.langs?.includes(act.lang)) {
            nextLang = act.lang;
            triggered.push(`lang:${act.lang}`);
          }
          break;
        }
        case 'show': case 'close': {
          triggered.push(`${act.k}:${act.msgbox}`);
          break;
        }
        case 'play': {
          if (Object.hasOwn(model.motions, act.motion)) {
            motion = act.motion;
            nextMs = model.motions[act.motion].steps.reduce((acc, s) => Math.max(acc, (s.delay || 0) + (s.ms || 0)), 0);
            triggered.push(`play:${act.motion}`);
          }
          break;
        }
        case 'stop': {
          triggered.push(`stop:${act.motion}`);
          break;
        }
        case 'call': {
          triggered.push(`call:${act.fn}`);
          break;
        }
      }
    }

    const r = await this.preview(rel, { page: nextPage, lang: nextLang, set: nextSet, ms: nextMs });
    return {
      page: nextPage,
      lang: nextLang ?? null,
      set: nextSet,
      history: nextHistory,
      triggered,
      hitId,
      hitLine,
      hitCol,
      motion,
      png: r.png.toString('base64'),
      w: r.w,
      h: r.h,
      pool: r.pool,
      rects: r.rects,
    };
  }

  /** List UI check files (<projectDir>/tests/*.check.xml) with their XML text. */
  listTests(rel) {
    const d = this.doc(rel);
    return { tests: this._scanTests(d) };
  }

  /** Validate and write <projectDir>/tests/<name>.check.xml atomically. */
  writeTest(rel, { name, xml } = {}) {
    const d = this.doc(rel);
    if (typeof name !== 'string' || !/^[A-Za-z0-9_-]{1,60}$/.test(name)) {
      throw new StudioError('test name must be 1–60 characters (letters, digits, _ or -)');
    }
    if (typeof xml !== 'string' || !xml.trim()) throw new StudioError('xml is required');
    if (Buffer.byteLength(xml) > MAX_FILE) throw new StudioError('xml is larger than 4 MB');
    try { parseXml(xml); } catch (e) {
      if (e instanceof XmlError) throw new StudioError(`xml: ${e.message}`);
      throw e;
    }
    const testsDir = this._ensureInsideRoot(path.join(path.dirname(d.abs), 'tests'), 'the tests folder is outside the workspace');
    fs.mkdirSync(testsDir, { recursive: true });
    const realDir = fs.realpathSync(testsDir);
    if (realDir !== this.root && !realDir.startsWith(this.root + path.sep)) {
      throw new StudioError('the tests folder is outside the workspace', 403);
    }
    const targetFile = path.join(realDir, `${name}.check.xml`);
    const tmp = `${targetFile}.tmp-${process.pid}-${Date.now()}-${crypto.randomBytes(6).toString('hex')}`;
    let checkRes;
    try {
      fs.writeFileSync(tmp, xml);
      checkRes = loadCheck(tmp, { project: { file: d.abs, text: d.text }, root: this.root });
      if (!checkRes.check) {
        throw new StudioError('invalid test check', 422, { diags: checkRes.diags });
      }
      if (checkRes.check.projectFile !== d.abs) {
        throw new StudioError(`test check must target project '${d.path}'`, 403);
      }
      fs.renameSync(tmp, targetFile);
    } catch (e) {
      try { fs.unlinkSync(tmp); } catch { /* ignore */ }
      throw e;
    }
    this.emit('change', { path: d.path, rev: d.rev, why: 'test' });
    return {
      name,
      file: path.relative(this.root, targetFile).split(path.sep).join('/'),
      diags: checkRes.diags,
    };
  }

  /**
   * Run the UI checks of a project (tests/*.check.xml next to it whose project is this file)
   * against the working copy. Returns { checks: [{ name, file, passed, results, snapshots }] }.
   */
  async test(rel, { update = false, name } = {}) {
    const d = this.doc(rel);
    const { loadCheck, runCheck, findChecks } = await import('./check.js');
    const dir = path.join(path.dirname(d.abs), 'tests');
    if (!fs.existsSync(dir)) return { checks: [], passed: true };
    const realDir = fs.realpathSync(dir);
    if (realDir !== this.root && !realDir.startsWith(this.root + path.sep)) {
      throw new StudioError('the tests folder is outside the workspace', 403);
    }
    const files = findChecks(realDir);
    const out = [];
    for (const f of files) {
      let realF;
      try { realF = fs.realpathSync(f); } catch { continue; }
      if (realF !== this.root && !realF.startsWith(this.root + path.sep)) {
        throw new StudioError('test file is outside the workspace', 403);
      }
      const st = fs.statSync(realF);
      if (!st.isFile() || st.size > MAX_FILE) continue;
      const head = fs.readFileSync(realF, 'utf8').slice(0, 4096);
      const pm = /<oe-check\b[^>]*\bproject\s*=\s*(?:"([^"]+)"|'([^']+)')/.exec(head);
      const proj = pm ? (pm[1] ?? pm[2]) : null;
      if (!proj || path.resolve(path.dirname(realF), proj) !== d.abs) continue;
      const { check, diags } = loadCheck(realF, { project: { file: d.abs, text: d.text }, root: this.root });
      const relf = path.relative(this.root, realF).split(path.sep).join('/');
      if (name && check?.name !== name) continue;
      if (!check) { out.push({ name: path.basename(realF), file: relf, passed: false, diags }); continue; }
      const r = await runCheck(check, { update, root: this.root });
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

    // Validate and compute any XML edit BEFORE creating directories or writing the PNG file
    let root;
    try { root = parseXml(d.text); } catch { throw new StudioError('fix the XML before adding images'); }
    const needsXml = !st0.assets.some((a) => a.name === name);
    let nextXml = null;
    let ops = null;
    if (needsXml) {
      const theme = root.children.find((c) => c.type === 'element' && c.name === 'theme');
      ops = theme
        ? [{ op: 'add', parent: String(root.children.filter((c) => c.type === 'element').indexOf(theme)), xml: `<asset name="${name}" file="assets/${name}.png"/>` }]
        : [{ op: 'add', parent: '', index: 0, xml: `<theme><asset name="${name}" file="assets/${name}.png"/></theme>` }];
      try { nextXml = serializeXml(apply(root, ops)); } catch (e) {
        if (e instanceof EditError) throw new StudioError(e.message, e.status);
        throw e;
      }
    }

    const dir = path.join(path.dirname(d.abs), 'assets');
    const safeDir = this._ensureInsideRoot(dir, 'the assets folder is outside the workspace');
    fs.mkdirSync(safeDir, { recursive: true });
    const real = fs.realpathSync(safeDir);
    if (real !== this.root && !real.startsWith(this.root + path.sep)) throw new StudioError('the assets folder is outside the workspace', 403);
    const file = path.join(real, `${name}.png`);
    let fst = null;
    try { fst = fs.lstatSync(file); } catch (e) {
      if (!e || e.code !== 'ENOENT') throw e;
    }
    if (fst) {
      if (fst.isSymbolicLink()) throw new StudioError(`assets/${name}.png cannot be a symlink`, 403);
      if (!fst.isFile()) throw new StudioError(`assets/${name}.png is not a regular file`, 400);
      if (!replace) throw new StudioError(`assets/${name}.png already exists`, 409);
    }

    atomicWrite(file, buf);
    let st;
    if (needsXml) {
      this._commit(d, nextXml, 'edit', this._describeOps(ops));
      st = this.state(d);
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
    const assets = this.analysis(d).model?.assets;
    const a = assets && typeof name === 'string' && Object.hasOwn(assets, name) ? assets[name] : null;
    if (!a || !a.path) throw new StudioError(`no asset '${name}'`, 404);
    const real = fs.realpathSync(a.path);
    if (real !== this.root && !real.startsWith(this.root + path.sep)) throw new StudioError('the asset is outside the workspace', 403);
    const st = fs.statSync(real);
    if (!st.isFile() || st.size > MAX_FILE) throw new StudioError('the asset is invalid or larger than 4 MB', 400);
    return fs.readFileSync(real);
  }

  /** Scan /dev for connected USB serial ports (macOS & Linux, pure fs, zero shell). */
  listDevices() {
    let entries;
    try { entries = fs.readdirSync('/dev'); } catch { return { devices: [] }; }
    const devices = entries
      .filter((name) => DEVICE_NAME_RE.test(name))
      .sort((a, b) => a.localeCompare(b))
      .map((name) => ({ port: `/dev/${name}`, label: name }));
    return { devices };
  }

  _killFlashGroup(child) {
    if (!child || !child.pid) return null;
    try { process.kill(-child.pid, 'SIGTERM'); } catch {
      try { child.kill('SIGTERM'); } catch { /* ignore */ }
    }
    const kt = setTimeout(() => {
      try { process.kill(-child.pid, 'SIGKILL'); } catch {
        try { child.kill('SIGKILL'); } catch { /* ignore */ }
      }
    }, 3000);
    kt.unref?.();
    return kt;
  }

  /** Abort an active flash process group if one is running. */
  abortFlash() {
    if (!this._flashing) return { aborted: false };
    this._flashAborted = true;
    if (this._flashChild) this._killFlashGroup(this._flashChild);
    return { aborted: true };
  }

  /** Generate C for a project and flash it as a standalone ESP-IDF app via idf.py (zero shell). */
  async flash(rel, { port, signal } = {}) {
    if (this._flashing) {
      throw new StudioError('a flash operation is already in progress', 409);
    }
    if (typeof port !== 'string' || !PORT_RE.test(port)) {
      throw new StudioError('invalid serial port (expected /dev/cu.usbmodem*, /dev/cu.usbserial*, /dev/ttyACM*, or /dev/ttyUSB*)', 400);
    }
    let portStat;
    try {
      portStat = fs.statSync(port);
    } catch {
      throw new StudioError(`serial port '${port}' is not connected`, 400);
    }
    if (!portStat.isCharacterDevice()) {
      throw new StudioError(`serial port '${port}' is not a character device`, 400);
    }
    const idf = findIdfPy();
    if (!idf) {
      throw new StudioError('ESP-IDF (idf.py) not found in ~/esp/esp-idf/tools/idf.py or PATH', 503);
    }
    this._flashing = true;
    this._flashAborted = false;
    try {
      const { d, model } = this._model(rel);
      const boardId = resolveFirmwareBoardId(model.panel?.board);
      const target = model.target || 'native';
      const g = generate(model, { target });
      const stagedFiles = { ...g.files };
      let existingEv = null;
      const diskEv = path.join(path.dirname(d.abs), 'gen', `${model.name}_events.c`);
      try {
        if (fs.existsSync(diskEv) && !fs.lstatSync(diskEv).isSymbolicLink()) {
          const realEv = fs.realpathSync(diskEv);
          if (realEv === this.root || realEv.startsWith(this.root + path.sep)) {
            existingEv = fs.readFileSync(realEv, 'utf8');
          }
        }
      } catch { /* ignore */ }
      if (g.stubs.length || existingEv !== null) {
        stagedFiles[`${model.name}_events.c`] = eventsStubs(model.name, g.stubs, existingEv, g.eventParam);
      }
      const generated = { dir: null, files: Object.keys(stagedFiles), stats: g.stats };
      if (signal?.aborted || this._flashAborted) {
        return { ok: false, aborted: true, port, generated, stdout: '', stderr: 'flash aborted' };
      }
      this.emit('flash-log', { port, stream: 'stdout', chunk: `Staging standalone ESP-IDF firmware for '${model.name}' (${boardId}, ${target} target)...\n` });
      const idfEnv = resolveIdfEnv(idf);
      const cwd = await stageFlashRunner({
        files: stagedFiles,
        projectName: model.name,
        target,
        board: boardId,
        idfEnv,
      });
      if (signal?.aborted || this._flashAborted) {
        return { ok: false, aborted: true, port, generated, stdout: '', stderr: 'flash aborted' };
      }
      const execBin = idfEnv.pyBin || idf.bin;
      const args = idfEnv.pyBin ? [idf.bin, '-p', port, 'flash'] : ['-p', port, 'flash'];
      const MAX_OUT = 4 * 1024 * 1024;
      const res = await new Promise((resolve, reject) => {
        const child = spawn(execBin, args, { cwd, env: idfEnv.env, detached: true, stdio: ['ignore', 'pipe', 'pipe'] });
        this._flashChild = child;
        let stdout = '';
        let stderr = '';
        let timedOut = false;
        let aborted = false;
        let killTimer = null;
        const append = (curStr, chunk) => {
          if (curStr.length >= MAX_OUT) return curStr;
          return curStr + chunk.toString('utf8').slice(0, MAX_OUT - curStr.length);
        };
        const onAbort = () => {
          if (aborted) return;
          aborted = true;
          this._flashAborted = true;
          killTimer = this._killFlashGroup(child);
        };
        if (signal) {
          if (signal.aborted) onAbort();
          else signal.addEventListener('abort', onAbort, { once: true });
        }
        if (this._flashAborted) onAbort();

        child.stdout.on('data', (c) => {
          stdout = append(stdout, c);
          this.emit('flash-log', { port, stream: 'stdout', chunk: c.toString('utf8') });
        });
        child.stderr.on('data', (c) => {
          stderr = append(stderr, c);
          this.emit('flash-log', { port, stream: 'stderr', chunk: c.toString('utf8') });
        });
        const timer = setTimeout(() => {
          timedOut = true;
          killTimer = this._killFlashGroup(child);
        }, 180_000);
        const cleanup = () => {
          clearTimeout(timer);
          if (killTimer) clearTimeout(killTimer);
          if (signal) signal.removeEventListener('abort', onAbort);
          if (this._flashChild === child) this._flashChild = null;
        };
        child.on('error', (e) => {
          cleanup();
          if (e.code === 'ENOENT') reject(new StudioError(`failed to launch ${idf.bin}: ${e.message}`, 503));
          else resolve({ ok: false, port, generated, stdout, stderr: stderr || e.message || '' });
        });
        child.on('close', (code) => {
          const wasAborted = aborted || this._flashAborted;
          cleanup();
          if (wasAborted) resolve({ ok: false, aborted: true, port, generated, stdout, stderr: `${stderr}\nflash aborted`.trim() });
          else if (code === 0 && !timedOut) resolve({ ok: true, port, generated, stdout, stderr });
          else resolve({ ok: false, port, generated, stdout, stdoutLen: stdout.length, stderr: timedOut ? `${stderr}\nflash timed out after 180s`.trim() : stderr });
        });
      });
      return res;
    } finally {
      this._flashChild = null;
      this._flashing = false;
      this._flashAborted = false;
    }
  }

  schema() { return describe(); }
}
