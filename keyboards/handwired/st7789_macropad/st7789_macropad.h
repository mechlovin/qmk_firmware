// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "quantum.h"

// QK_KB_n is what VIA and the configurator show as the board JSON's customKeycodes[n].
enum st7789_macropad_keycodes {
    LCD_TOG = QK_KB_0, // screen + backlight off / on (off stays off until pressed again)
    MODE_PREV,         // QK_KB_1: previous mode (handled in the keymap)
    MODE_NEXT,         // QK_KB_2: next mode
};

#ifdef QUANTUM_PAINTER_ENABLE
#    include "qp.h"

// Set up by keyboard_post_init_kb(), so usable from keyboard_post_init_user() onwards.
extern painter_device_t      lcd;
extern painter_font_handle_t lcd_font;

bool lcd_is_ready(void); // the panel answered and was initialised
#endif

void lcd_set_enabled(bool enabled);
bool lcd_is_enabled(void);
