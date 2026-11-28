// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Minimal PNG codec on Node's built-in zlib (no dependencies).
//
// decodePng: 1/2/4/8/16-bit greyscale, 8/16-bit grey + alpha, RGB, RGBA, and 1/2/4/8-bit palette
// images (with tRNS), non-interlaced. Returns RGBA8888. Inputs are untrusted: every length is
// checked against the buffer, IHDR/IEND ordering is enforced, decompressed size is exact, and CRCs
// are verified.
// encodePng: RGBA8888 / RGB888 → PNG (filter 0, configurable zlib level).

import zlib from 'node:zlib';

const SIG = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
const MAX_SIDE = 2048;

const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    t[n] = c >>> 0;
  }
  return t;
})();

function crc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

export class PngError extends Error {}

function validDepth(color, depth) {
  if (color === 0) return depth === 1 || depth === 2 || depth === 4 || depth === 8 || depth === 16;
  if (color === 3) return depth === 1 || depth === 2 || depth === 4 || depth === 8;
  if (color === 2 || color === 4 || color === 6) return depth === 8 || depth === 16;
  return false;
}

/** @returns {{ w:number, h:number, rgba:Buffer, hasAlpha:boolean }} */
export function decodePng(buf) {
  if (!Buffer.isBuffer(buf) || buf.length < 8 || !buf.subarray(0, 8).equals(SIG)) throw new PngError('not a PNG file');
  let p = 8;
  let ihdr = null, palette = null, trns = null;
  let firstChunk = true, sawIend = false;
  const idat = [];
  while (p + 12 <= buf.length) {
    const len = buf.readUInt32BE(p);
    const type = buf.toString('latin1', p + 4, p + 8);
    if (len > buf.length - p - 12) throw new PngError(`truncated ${type} chunk`);
    const data = buf.subarray(p + 8, p + 8 + len);
    if (crc32(buf.subarray(p + 4, p + 8 + len)) !== buf.readUInt32BE(p + 8 + len)) throw new PngError(`bad CRC in ${type}`);
    p += 12 + len;
    if (firstChunk) {
      if (type !== 'IHDR') throw new PngError('missing IHDR (must be first chunk)');
      firstChunk = false;
    }
    if (type === 'IHDR') {
      if (ihdr) throw new PngError('duplicate IHDR');
      if (len !== 13) throw new PngError('bad IHDR');
      ihdr = { w: data.readUInt32BE(0), h: data.readUInt32BE(4), depth: data[8], color: data[9], interlace: data[12] };
      if (data[10] !== 0 || data[11] !== 0) throw new PngError('unsupported compression or filter method');
    } else if (type === 'PLTE') palette = data;
    else if (type === 'tRNS') trns = data;
    else if (type === 'IDAT') idat.push(data);
    else if (type === 'IEND') {
      if (len !== 0) throw new PngError('bad IEND');
      sawIend = true;
      break;
    }
  }
  if (!ihdr) throw new PngError('missing IHDR');
  if (!sawIend) throw new PngError('missing IEND');
  const { w, h, depth, color, interlace } = ihdr;
  if (!w || !h || w > MAX_SIDE || h > MAX_SIDE) throw new PngError(`image is ${w}×${h}; at most ${MAX_SIDE}×${MAX_SIDE}`);
  if (interlace) throw new PngError('interlaced PNGs are not supported (save without interlacing)');
  const channels = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[color];
  if (!channels) throw new PngError(`unsupported colour type ${color}`);
  if (!validDepth(color, depth)) throw new PngError(`unsupported bit depth ${depth} for colour type ${color}`);
  if (color === 3 && (!palette || !palette.length || palette.length % 3)) throw new PngError('palette image without a valid PLTE');
  const bpp = Math.max(1, (channels * depth) >> 3);
  const stride = Math.ceil((w * channels * depth) / 8);
  const expect = (stride + 1) * h;
  let raw;
  try {
    raw = zlib.inflateSync(Buffer.concat(idat), { maxOutputLength: expect + 1 });
  } catch (e) {
    throw new PngError(`bad image data (${e.code || e.message})`);
  }
  if (raw.length < expect) throw new PngError('image data is too short');
  if (raw.length !== expect) throw new PngError('unexpected extra image data');
  const pix = Buffer.allocUnsafe(stride * h);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)];
    const src = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
    const out = pix.subarray(y * stride, (y + 1) * stride);
    const up = y ? pix.subarray((y - 1) * stride, y * stride) : null;
    for (let x = 0; x < stride; x++) {
      const a = x >= bpp ? out[x - bpp] : 0, b = up ? up[x] : 0, c = up && x >= bpp ? up[x - bpp] : 0;
      let v = src[x];
      if (f === 1) v += a;
      else if (f === 2) v += b;
      else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) { const pp = a + b - c, pa = Math.abs(pp - a), pb = Math.abs(pp - b), pc = Math.abs(pp - c); v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
      else if (f !== 0) throw new PngError(`bad filter ${f}`);
      out[x] = v & 0xff;
    }
  }
  const rgba = Buffer.allocUnsafe(w * h * 4);
  let hasAlpha = false;
  for (let y = 0; y < h; y++) {
    const row = y * stride;
    for (let x = 0; x < w; x++) {
      const o = (y * w + x) * 4;
      let r, g, b, al = 255;
      if (color === 3) {
        const bit = x * depth;
        const idx = (pix[row + (bit >> 3)] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
        if (idx * 3 + 2 >= palette.length) throw new PngError('palette index out of range');
        r = palette[idx * 3]; g = palette[idx * 3 + 1]; b = palette[idx * 3 + 2];
        if (trns && idx < trns.length) al = trns[idx];
      } else if (color === 0 && depth < 8) {
        const bit = x * depth;
        const maxVal = (1 << depth) - 1;
        const sample = (pix[row + (bit >> 3)] >> (8 - depth - (bit & 7))) & maxVal;
        r = g = b = (sample * 255) / maxVal;
        if (trns && trns.length >= 2 && trns.readUInt16BE(0) === sample) al = 0;
      } else if (depth === 16) {
        const s = row + x * channels * 2;
        if (color === 0) {
          r = g = b = pix[s];
          if (trns && trns.length >= 2 && trns.readUInt16BE(0) === pix.readUInt16BE(s)) al = 0;
        } else if (color === 4) {
          r = g = b = pix[s];
          al = pix[s + 2];
        } else if (color === 2) {
          r = pix[s]; g = pix[s + 2]; b = pix[s + 4];
          if (trns && trns.length >= 6 && trns.readUInt16BE(0) === pix.readUInt16BE(s) && trns.readUInt16BE(2) === pix.readUInt16BE(s + 2) && trns.readUInt16BE(4) === pix.readUInt16BE(s + 4)) al = 0;
        } else {
          r = pix[s]; g = pix[s + 2]; b = pix[s + 4]; al = pix[s + 6];
        }
      } else {
        const s = row + x * channels;
        if (color === 0 || color === 4) { r = g = b = pix[s]; if (color === 4) al = pix[s + 1]; }
        else { r = pix[s]; g = pix[s + 1]; b = pix[s + 2]; if (color === 6) al = pix[s + 3]; }
        if (trns && color === 0 && trns.length >= 2 && trns.readUInt16BE(0) === r) al = 0;
        if (trns && color === 2 && trns.length >= 6 && trns.readUInt16BE(0) === r && trns.readUInt16BE(2) === g && trns.readUInt16BE(4) === b) al = 0;
      }
      rgba[o] = r; rgba[o + 1] = g; rgba[o + 2] = b; rgba[o + 3] = al;
      if (al !== 255) hasAlpha = true;
    }
  }
  return { w, h, rgba, hasAlpha };
}

function chunk(type, data) {
  const out = Buffer.allocUnsafe(12 + data.length);
  out.writeUInt32BE(data.length, 0);
  out.write(type, 4, 'latin1');
  data.copy(out, 8);
  out.writeUInt32BE(crc32(out.subarray(4, 8 + data.length)), 8 + data.length);
  return out;
}

/** Encode RGBA8888 (or RGB888 with channels = 3) as a PNG. */
export function encodePng(w, h, pixels, channels = 4, { level = 6 } = {}) {
  if (!Number.isInteger(w) || !Number.isInteger(h) || w <= 0 || h <= 0) {
    throw new PngError(`invalid PNG dimensions ${w}×${h}`);
  }
  if (channels !== 3 && channels !== 4) {
    throw new PngError(`unsupported channel count ${channels} (expected 3 or 4)`);
  }
  if (!Buffer.isBuffer(pixels) && !(pixels instanceof Uint8Array)) {
    throw new PngError('pixels must be a Buffer or Uint8Array');
  }
  const stride = w * channels;
  if (pixels.length < stride * h) {
    throw new PngError(`pixels buffer is too short (${pixels.length} < ${stride * h})`);
  }
  const src = Buffer.isBuffer(pixels) ? pixels : Buffer.from(pixels.buffer, pixels.byteOffset, pixels.byteLength);
  const raw = Buffer.allocUnsafe((stride + 1) * h);
  for (let y = 0; y < h; y++) {
    const dstRow = y * (stride + 1);
    raw[dstRow] = 0;
    src.copy(raw, dstRow + 1, y * stride, (y + 1) * stride);
  }
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0);
  ihdr.writeUInt32BE(h, 4);
  ihdr[8] = 8;
  ihdr[9] = channels === 4 ? 6 : 2;
  const zLevel = Number.isInteger(level) && level >= 0 && level <= 9 ? level : 6;
  return Buffer.concat([SIG, chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw, { level: zLevel })), chunk('IEND', Buffer.alloc(0))]);
}
