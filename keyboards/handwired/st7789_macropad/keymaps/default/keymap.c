// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later
#include QMK_KEYBOARD_H
#include "ui.h"
#include "lyrics.h"

// Modes, cycled by tapping the button. _FN sits on top while the button is held.
// MODE_PREV / MODE_NEXT are keyboard keycodes (st7789_macropad.h), so VIA can name them.
enum layers { _VOLUME, _MEDIA, _SCROLL, _EDIT, _FN };
#define NUM_MODES _FN // every layer below _FN is a mode

#define MODE_BTN LT(_FN, KC_NO) // tap: next mode, hold: FN

// clang-format off
const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    //                 knob press  button
    [_VOLUME] = LAYOUT(KC_MUTE,    MODE_BTN),
    [_MEDIA]  = LAYOUT(KC_MPLY,    MODE_BTN),
    [_SCROLL] = LAYOUT(MS_BTN3,    MODE_BTN),
    [_EDIT]   = LAYOUT(C(KC_S),    MODE_BTN),
    [_FN]     = LAYOUT(QK_BOOT,    _______)
};

#ifdef ENCODER_MAP_ENABLE
const uint16_t PROGMEM encoder_map[][NUM_ENCODERS][NUM_DIRECTIONS] = {
    //                          turn left  turn right
    [_VOLUME] = {ENCODER_CCW_CW(KC_VOLD,   KC_VOLU)},
    [_MEDIA]  = {ENCODER_CCW_CW(KC_MPRV,   KC_MNXT)},
    [_SCROLL] = {ENCODER_CCW_CW(MS_WHLU,   MS_WHLD)},
    [_EDIT]   = {ENCODER_CCW_CW(C(KC_Z),   C(KC_Y))},
    [_FN]     = {ENCODER_CCW_CW(MODE_PREV, MODE_NEXT)}
};
#endif

// What the screen shows for each layer: name, colour (hue, sat, val),
// then turning left / pressing / turning right. Keep in step with the maps above.
static const ui_screen_t screens[] = {
    [_VOLUME] = {"VOLUME", {128, 255, 255}, "VOL-", "MUTE",  "VOL+"},
    [_MEDIA]  = {"MEDIA",  {213, 200, 255}, "PREV", "PLAY",  "NEXT"},
    [_SCROLL] = {"SCROLL", { 85, 255, 255}, "UP",   "CLICK", "DOWN"},
    [_EDIT]   = {"EDIT",   { 21, 255, 255}, "UNDO", "SAVE",  "REDO"},
    [_FN]     = {"FN",     {  0,   0, 200}, "MODE", "BOOT",  "MODE"},
};
// clang-format on

static uint8_t ring_pos;
static bool    knob_down;

static void mode_step(int8_t step) {
    const uint8_t mode = get_highest_layer(default_layer_state);
    default_layer_set((layer_state_t)1 << ((mode + NUM_MODES + step) % NUM_MODES));
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    // Screen feedback: the ring follows the knob, the hub lights up while it is pressed.
    if (IS_ENCODEREVENT(record->event)) {
        if (record->event.pressed) {
            ring_pos = (ring_pos + (record->event.type == ENCODER_CW_EVENT ? 1 : UI_RING_DOTS - 1)) % UI_RING_DOTS;
        }
    } else if (IS_KEYEVENT(record->event) && record->event.key.row == 0 && record->event.key.col == 0) {
        knob_down = record->event.pressed;
    }

    switch (keycode) {
        case MODE_BTN:
            if (record->tap.count && record->event.pressed) {
                mode_step(1);
                return false;
            }
            break; // held: QMK turns FN on and off
        case MODE_PREV:
        case MODE_NEXT:
            if (record->event.pressed) {
                mode_step(keycode == MODE_NEXT ? 1 : -1);
            }
            return false;
    }
    return true;
}

void keyboard_post_init_user(void) {
    if (lcd_is_ready() && lcd_font != NULL) {
        ui_init(lcd, lcd_font);
        lyrics_init(lcd, lcd_font);
    }
}

// Runs after the key report has gone out, so drawing never delays a keystroke.
void housekeeping_task_user(void) {
    static bool lyric_view; // the lyric view had the screen on the last pass

    if (!lcd_is_ready() || lcd_font == NULL) {
        return;
    }
    const uint8_t      layer  = get_highest_layer(layer_state | default_layer_state);
    const ui_screen_t *screen = &screens[layer < ARRAY_SIZE(screens) ? layer : _FN];

    // While the configurator shows lyrics, the keys still work; the screen names the mode.
    if (lyrics_active()) {
        lyric_view = true;
        lyrics_render(screen);
        return;
    }
    if (lyric_view) { // back from the lyric view: draw the knob screen from scratch
        lyric_view = false;
        qp_rect(lcd, 0, 0, qp_get_width(lcd) - 1, qp_get_height(lcd) - 1, 0, 0, 0, true);
        ui_init(lcd, lcd_font);
    }
    const ui_state_t state = {
        .screen    = screen,
        .modes     = screens,
        .num_modes = NUM_MODES,
        .mode      = get_highest_layer(default_layer_state),
        .ring_pos  = ring_pos,
        .knob_down = knob_down,
    };
    ui_render(&state);
}
