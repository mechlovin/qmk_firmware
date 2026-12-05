// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "qp.h"

#define UI_RING_DOTS 20 // dots around the knob ring: one per detent of a 20-detent EC11

typedef struct {
    uint8_t h, s, v;
} ui_hsv_t;

// What one layer does. Use "" (not NULL) for an action that does nothing.
typedef struct {
    const char *name;   // header text
    ui_hsv_t    accent; // colour of the header, the ring and the labels
    const char *ccw;    // knob turned left
    const char *press;  // knob pressed
    const char *cw;     // knob turned right
} ui_screen_t;

typedef struct {
    const ui_screen_t *screen;    // the active layer
    const ui_screen_t *modes;     // every mode, drawn as a row of dots
    uint8_t            num_modes;
    uint8_t            mode;      // the selected mode
    uint8_t            ring_pos;  // 0 .. UI_RING_DOTS-1, moved one step per detent
    bool               knob_down; // knob pressed
} ui_state_t;

// Lays the screen out for the device's current size and rotation. The next ui_render()
// draws everything; the area outside the UI is expected to be black already.
void ui_init(painter_device_t device, painter_font_handle_t font);

// Draws whatever differs from the previous call.
void ui_render(const ui_state_t *state);
