// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Board canvases for the studio: a board sets the <panel> a project is designed for.
// `firmware: true` marks boards this repository builds for today; the others are previewed with
// the same renderer at their size and shape (see docs/BOARD_ARCHITECTURE.md for bringing one up).

export const BOARDS = [
  { id: 'waveshare-esp32-s3-touch-amoled-1.75', vendor: 'Waveshare', name: 'ESP32-S3-Touch-AMOLED-1.75 / 1.75C', w: 466, h: 466, shape: 'round', firmware: true, url: 'https://www.waveshare.com/esp32-s3-touch-amoled-1.75.htm' },
  { id: 'waveshare-esp32-s3-touch-amoled-1.43', vendor: 'Waveshare', name: 'ESP32-S3-Touch-AMOLED-1.43', w: 466, h: 466, shape: 'round', url: 'https://www.waveshare.com/esp32-s3-touch-amoled-1.43.htm' },
  { id: 'waveshare-esp32-s3-touch-amoled-1.8', vendor: 'Waveshare', name: 'ESP32-S3-Touch-AMOLED-1.8', w: 368, h: 448, shape: 'rect', url: 'https://www.waveshare.com/esp32-s3-touch-amoled-1.8.htm' },
  { id: 'waveshare-esp32-s3-touch-lcd-1.28', vendor: 'Waveshare', name: 'ESP32-S3-Touch-LCD-1.28', w: 240, h: 240, shape: 'round', url: 'https://www.waveshare.com/esp32-s3-touch-lcd-1.28.htm' },
  { id: 'm5stack-dial', vendor: 'M5Stack', name: 'Dial (1.28" round)', w: 240, h: 240, shape: 'round', url: 'https://docs.m5stack.com/en/core/M5Dial' },
  { id: 'lilygo-t-display-s3', vendor: 'LilyGO', name: 'T-Display-S3 (portrait)', w: 170, h: 320, shape: 'rect', url: 'https://lilygo.cc/products/t-display-s3' },
];

/** Panel limits the preview renderer accepts (even sizes: the CO5300-style 2-px alignment). */
export const PANEL_MIN = 64;
export const PANEL_MAX = 800;

export const boardById = (id) => BOARDS.find((b) => b.id === id) || null;
