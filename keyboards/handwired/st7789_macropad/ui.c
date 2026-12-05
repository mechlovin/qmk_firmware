// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later

// Knob screen. From top to bottom:
//   header      mode name on the mode colour
//   ring        20 dots; the bright one moves one step per encoder detent
//   hub         what pressing the knob does; filled while the knob is held
//   labels      "< what turning left does"   "what turning right does >"
//   mode dots   one per mode, the selected one large
// Only the parts that changed are redrawn: the display sits on a bit-banged bus.

#include <stddef.h>
#include "ui.h"

#ifdef QUANTUM_PAINTER_ENABLE

#    define HEADER_H 36
#    define FOOTER_H 64 // turn labels + mode dots
#    define DOT_R 4
#    define CURSOR_R 7
#    define MODE_DOT_R 5
#    define MODE_DOT_GAP 18

static painter_device_t      dev;
static painter_font_handle_t font;
static uint16_t              width, height, centre_x, centre_y, hub_r;
static int16_t               dot_x[UI_RING_DOTS], dot_y[UI_RING_DOTS];

static ui_state_t shown;        // what is on the screen now
static bool       shown_valid; // false until the first full draw

static const ui_hsv_t black = {0, 0, 0};
static const ui_hsv_t white = {0, 0, 255};

// Black with the same hue: keeps the anti-aliasing ramp of text on that colour clean.
static ui_hsv_t dark(ui_hsv_t c) {
    c.v = 0;
    return c;
}

// sin(i * 18 degrees) * 1024. Twenty dots are five steps per quarter turn.
_Static_assert(UI_RING_DOTS == 20, "ring_sin() is laid out for 20 dots");
static int16_t ring_sin(uint8_t i) {
    static const int16_t quarter[] = {0, 316, 602, 828, 974, 1024};
    i %= UI_RING_DOTS;
    if (i <= 5) {
        return quarter[i];
    }
    if (i <= 10) {
        return quarter[10 - i];
    }
    if (i <= 15) {
        return -quarter[i - 10];
    }
    return -quarter[20 - i];
}

static size_t append(char *dst, size_t size, size_t len, const char *src) {
    while (*src != '\0' && len + 1 < size) {
        dst[len++] = *src++;
    }
    dst[len] = '\0';
    return len;
}

// Copies text into buf, dropping characters from the end until it fits. Returns its width.
static int16_t fit_text(char *buf, size_t size, const char *text, int16_t max_width) {
    size_t  len = append(buf, size, 0, text);
    int16_t w   = qp_textwidth(font, buf);
    while (len > 0 && w > max_width) {
        buf[--len] = '\0';
        w          = qp_textwidth(font, buf);
    }
    return len > 0 ? w : 0;
}

static void text_at(int16_t x, int16_t y, const char *text, ui_hsv_t fg, ui_hsv_t bg) {
    qp_drawtext_recolor(dev, x, y, font, text, fg.h, fg.s, fg.v, bg.h, bg.s, bg.v);
}

static void text_centred(int16_t left, int16_t right, int16_t top, const char *text, ui_hsv_t fg, ui_hsv_t bg) {
    char          buf[24];
    const int16_t w = fit_text(buf, sizeof(buf), text, right - left + 1);
    if (w > 0) {
        text_at(left + (right - left + 1 - w) / 2, top, buf, fg, bg);
    }
}

static void draw_header(const ui_screen_t *s) {
    const ui_hsv_t a = s->accent;
    qp_rect(dev, 0, 0, width - 1, HEADER_H - 1, a.h, a.s, a.v, true);
    text_centred(0, width - 1, (HEADER_H - font->line_height) / 2, s->name, dark(a), a);
}

static void draw_dot(uint8_t i, ui_hsv_t a) {
    qp_circle(dev, dot_x[i], dot_y[i], DOT_R, a.h, a.s, a.v / 3, true);
}

static void draw_cursor(uint8_t i, ui_hsv_t a) {
    qp_circle(dev, dot_x[i], dot_y[i], CURSOR_R, a.h, a.s, a.v, true);
}

static void erase_cursor(uint8_t i, ui_hsv_t a) {
    qp_circle(dev, dot_x[i], dot_y[i], CURSOR_R, 0, 0, 0, true);
    draw_dot(i, a);
}

// fill: repaint the whole disc (needed when the knob state changes, or while it is held and
// the colour changes). Otherwise only the label strip is cleared, a fraction of the pixels.
static void draw_hub(const ui_screen_t *s, bool down, bool fill) {
    const ui_hsv_t a     = s->accent;
    const ui_hsv_t bg    = down ? a : black;
    const int16_t  left  = centre_x - hub_r + 6;
    const int16_t  right = centre_x + hub_r - 6;
    const int16_t  top   = centre_y - font->line_height / 2;
    if (fill) {
        qp_circle(dev, centre_x, centre_y, hub_r, bg.h, bg.s, bg.v, true);
    } else {
        qp_rect(dev, left, top, right, top + font->line_height - 1, bg.h, bg.s, bg.v, true);
    }
    if (!down) {
        qp_circle(dev, centre_x, centre_y, hub_r, a.h, a.s, a.v, false);
        qp_circle(dev, centre_x, centre_y, hub_r - 1, a.h, a.s, a.v, false);
    }
    text_centred(left, right, top, s->press, down ? dark(a) : white, bg);
}

static void draw_turn_labels(const ui_screen_t *s) {
    const ui_hsv_t a    = s->accent;
    const int16_t  top  = height - FOOTER_H + 6;
    const int16_t  half = width / 2 - 10; // room for each label
    char           text[24], buf[24];

    qp_rect(dev, 0, top, width - 1, top + font->line_height - 1, 0, 0, 0, true);
    if (s->ccw[0] != '\0') {
        append(text, sizeof(text), append(text, sizeof(text), 0, "< "), s->ccw);
        if (fit_text(buf, sizeof(buf), text, half) > 0) {
            text_at(6, top, buf, a, dark(a));
        }
    }
    if (s->cw[0] != '\0') {
        append(text, sizeof(text), append(text, sizeof(text), 0, s->cw), " >");
        const int16_t w = fit_text(buf, sizeof(buf), text, half);
        if (w > 0) {
            text_at(width - 7 - w, top, buf, a, dark(a));
        }
    }
}

static void draw_mode_dots(const ui_state_t *st) {
    const int16_t y  = height - 14;
    const int16_t x0 = width / 2 - (st->num_modes - 1) * MODE_DOT_GAP / 2;
    for (uint8_t i = 0; i < st->num_modes; i++) {
        const ui_hsv_t c   = st->modes[i].accent;
        const bool     sel = i == st->mode;
        const int16_t  x   = x0 + i * MODE_DOT_GAP;
        qp_circle(dev, x, y, MODE_DOT_R, 0, 0, 0, true);
        qp_circle(dev, x, y, sel ? MODE_DOT_R : 3, c.h, c.s, sel ? c.v : c.v / 2, true);
    }
}

void ui_init(painter_device_t device, painter_font_handle_t f) {
    dev    = device;
    font   = f;
    width  = qp_get_width(dev);
    height = qp_get_height(dev);

    const uint16_t area   = height - HEADER_H - FOOTER_H;
    const uint16_t span   = width < area ? width : area;
    const uint16_t ring_r = span / 2 - CURSOR_R - 4;
    centre_x              = width / 2;
    centre_y              = HEADER_H + area / 2;
    hub_r                 = ring_r * 5 / 8;
    for (uint8_t i = 0; i < UI_RING_DOTS; i++) {
        dot_x[i] = centre_x + ring_r * ring_sin(i) / 1024;     // 0 = top, clockwise
        dot_y[i] = centre_y - ring_r * ring_sin(i + 5) / 1024; // cos = sin shifted a quarter
    }
    shown_valid = false;
}

void ui_render(const ui_state_t *st) {
    const ui_screen_t *s       = st->screen;
    bool               changed = false;

    if (!shown_valid || s != shown.screen) {
        // New layer: recolour everything. Dots keep their place, so only a cursor that
        // moved in the same frame needs erasing.
        const bool cursor_moved = shown_valid && shown.ring_pos != st->ring_pos;
        draw_header(s);
        for (uint8_t i = 0; i < UI_RING_DOTS; i++) {
            if (i == st->ring_pos) {
                draw_cursor(i, s->accent);
            } else if (cursor_moved && i == shown.ring_pos) {
                erase_cursor(i, s->accent);
            } else {
                draw_dot(i, s->accent);
            }
        }
        draw_hub(s, st->knob_down, !shown_valid || st->knob_down || st->knob_down != shown.knob_down);
        draw_turn_labels(s);
        changed = true;
    } else {
        if (st->ring_pos != shown.ring_pos) {
            erase_cursor(shown.ring_pos, s->accent);
            draw_cursor(st->ring_pos, s->accent);
            changed = true;
        }
        if (st->knob_down != shown.knob_down) {
            draw_hub(s, st->knob_down, true);
            changed = true;
        }
    }
    if (!shown_valid || st->mode != shown.mode) {
        draw_mode_dots(st);
        changed = true;
    }

    shown       = *st;
    shown_valid = true;
    if (changed) {
        qp_flush(dev);
    }
}

#endif // QUANTUM_PAINTER_ENABLE
