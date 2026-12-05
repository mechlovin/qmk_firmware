// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Knob (EC11 A/B on B3/A15), knob switch (A10) and button (A9) are set in keyboard.json.
// PA11/PA12 are USB D-/D+ and cannot be used for keys.

/* ------------------------------------------------------------------------------------------
 * Software SPI (soft_spi_master.c) -- PB8/PB9 have no SPI peripheral on the STM32F103.
 * ------------------------------------------------------------------------------------------ */
#define SOFT_SPI_SCK_PIN B9  // module SCL
#define SOFT_SPI_MOSI_PIN B8 // module SDA
// Slow the clock down if long or loose wires give a garbled picture (try 2, 4, 8...).
// #define SOFT_SPI_DELAY_NOPS 4

/* ------------------------------------------------------------------------------------------
 * ST7789 display
 * ------------------------------------------------------------------------------------------ */
#define LCD_BL_PIN B4  // module BLK (backlight, active high)
#define LCD_CS_PIN B5  // module CS
#define LCD_DC_PIN B6  // module DC
#define LCD_RST_PIN B7 // module RES

// Panel size in its native (portrait) orientation, and the offset of the visible area inside
// the controller's 240x320 memory at QP_ROTATION_0. Code swaps X/Y for 90/270 rotations.
//
//   Panel     LCD_WIDTH x LCD_HEIGHT   LCD_OFFSET_X, LCD_OFFSET_Y
//   1.69"     240 x 280                 0, 20
//   1.3/1.54" 240 x 240                 leave both undefined: Quantum Painter handles it
//   2.0"      240 x 320                 0, 0
//   1.9"      170 x 320                35, 0
//   1.47"     172 x 320                34, 0
//   1.14"     135 x 240                52, 40   (may need +-1 after rotating)
#define LCD_WIDTH 240
#define LCD_HEIGHT 320
#define LCD_OFFSET_X 0
#define LCD_OFFSET_Y 0

#define LCD_ROTATION QP_ROTATION_0 // QP_ROTATION_0 / _90 / _180 / _270
// #define LCD_INVERT_OFF  // picture looks like a photo negative (black shows as white)
// #define LCD_BGR         // red and blue are swapped
#define LCD_SPI_MODE 3
#define LCD_SPI_DIVISOR 2   // validated but otherwise unused by the software SPI
#define LCD_TIMEOUT 30000   // ms without input before the screen and backlight turn off, 0 = never

// The timeout above also switches the backlight, so Quantum Painter's own one is disabled.
#define QUANTUM_PAINTER_DISPLAY_TIMEOUT 0

/* ------------------------------------------------------------------------------------------
 * VIA (keymap editing and the lyric view in the Mechlovin configurator)
 * ------------------------------------------------------------------------------------------ */
// Four modes plus FN. VIA keeps 4 layers by default and would leave FN empty.
#define DYNAMIC_KEYMAP_LAYER_COUNT 5
// #define LYRICS_VIA_CHANNEL 0x20  // VIA custom value channel of the lyric view (lyrics.h)
