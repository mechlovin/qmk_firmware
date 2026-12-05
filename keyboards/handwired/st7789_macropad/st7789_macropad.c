// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later

// Display bring-up and power management. What is drawn lives in the keymap.

#include "st7789_macropad.h"
#include "lyrics.h"

static bool lcd_enabled   = true;  // LCD_TOG
static bool lcd_suspended = false; // host asleep

#ifdef QUANTUM_PAINTER_ENABLE
#    include "qp_st7789.h"
#    include "graphics/robotomono20.qff.h"
#    if defined(LCD_INVERT_OFF) || defined(LCD_BGR)
#        include "qp_comms.h"
#        include "qp_st77xx_opcodes.h"
#    endif

painter_device_t      lcd;
painter_font_handle_t lcd_font;

static bool lcd_ready = false;
static bool lcd_on    = false; // panel and backlight currently on

bool lcd_is_ready(void) {
    return lcd_ready;
}

static void lcd_power(bool on) {
    if (!lcd_ready || on == lcd_on) {
        return;
    }
    if (on) {
        qp_power(lcd, true);
        gpio_write_pin_high(LCD_BL_PIN);
    } else {
        gpio_write_pin_low(LCD_BL_PIN);
        qp_power(lcd, false);
    }
    lcd_on = on;
}

// Quantum Painter's ST7789 init assumes an IPS panel (INVON) with RGB order. Panels that
// show a negative picture, or red and blue swapped, are corrected here.
static void lcd_panel_fixups(void) {
#    if defined(LCD_INVERT_OFF) || defined(LCD_BGR)
    if (!qp_comms_start(lcd)) {
        return;
    }
#        ifdef LCD_INVERT_OFF
    qp_comms_command(lcd, ST77XX_CMD_INVERT_OFF);
#        endif
#        ifdef LCD_BGR
    // Same scan directions as qp_st7789_init() uses for each rotation, plus the BGR bit.
    static const uint8_t madctl[] = {
        [QP_ROTATION_0]   = ST77XX_MADCTL_BGR,
        [QP_ROTATION_90]  = ST77XX_MADCTL_BGR | ST77XX_MADCTL_MX | ST77XX_MADCTL_MV,
        [QP_ROTATION_180] = ST77XX_MADCTL_BGR | ST77XX_MADCTL_MX | ST77XX_MADCTL_MY,
        [QP_ROTATION_270] = ST77XX_MADCTL_BGR | ST77XX_MADCTL_MV | ST77XX_MADCTL_MY,
    };
    qp_comms_command_databyte(lcd, ST77XX_SET_MADCTL, madctl[LCD_ROTATION]);
#        endif
    qp_comms_stop(lcd);
#    endif
}
#else
static void lcd_power(bool on) {
    gpio_write_pin(LCD_BL_PIN, on);
}
#endif // QUANTUM_PAINTER_ENABLE

static bool lcd_should_be_on(void) {
    if (!lcd_enabled || lcd_suspended) {
        return false;
    }
#if LCD_TIMEOUT > 0
    // A song playing in the lyric view keeps the screen on.
    return lyrics_keep_awake() || last_input_activity_elapsed() < LCD_TIMEOUT;
#else
    return true;
#endif
}

void lcd_set_enabled(bool enabled) {
    lcd_enabled = enabled;
    lcd_power(lcd_should_be_on());
}

bool lcd_is_enabled(void) {
    return lcd_enabled;
}

void keyboard_pre_init_kb(void) {
    // Keep the backlight dark until the panel shows a clean picture.
    gpio_set_pin_output(LCD_BL_PIN);
    gpio_write_pin_low(LCD_BL_PIN);
    keyboard_pre_init_user();
}

void keyboard_post_init_kb(void) {
#ifdef QUANTUM_PAINTER_ENABLE
    lcd      = qp_st7789_make_spi_device(LCD_WIDTH, LCD_HEIGHT, LCD_CS_PIN, LCD_DC_PIN, LCD_RST_PIN, LCD_SPI_DIVISOR, LCD_SPI_MODE);
    lcd_font = qp_load_font_mem(font_robotomono20);

    if (lcd != NULL && qp_init(lcd, LCD_ROTATION)) {
#    if defined(LCD_OFFSET_X) && defined(LCD_OFFSET_Y)
        // Offsets are given for QP_ROTATION_0; a quarter turn swaps the axes.
        if (LCD_ROTATION == QP_ROTATION_90 || LCD_ROTATION == QP_ROTATION_270) {
            qp_set_viewport_offsets(lcd, LCD_OFFSET_Y, LCD_OFFSET_X);
        } else {
            qp_set_viewport_offsets(lcd, LCD_OFFSET_X, LCD_OFFSET_Y);
        }
#    endif
        lcd_panel_fixups();
        // Display memory holds noise after a reset: paint it black before lighting it up.
        qp_rect(lcd, 0, 0, qp_get_width(lcd) - 1, qp_get_height(lcd) - 1, 0, 0, 0, true);
        qp_flush(lcd);
        lcd_ready = true;
        lcd_power(true);
    }
#else
    lcd_power(true);
#endif
    keyboard_post_init_user();
}

void housekeeping_task_kb(void) {
    lcd_power(lcd_should_be_on());
    housekeeping_task_user();
}

void suspend_power_down_kb(void) {
    lcd_suspended = true;
    lcd_power(false);
    suspend_power_down_user();
}

void suspend_wakeup_init_kb(void) {
    lcd_suspended = false;
    lcd_power(lcd_should_be_on());
    suspend_wakeup_init_user();
}

#ifdef VIA_ENABLE
#    include "via.h"

// VIA custom values: the lyric view's channel; every other channel is not ours.
void via_custom_value_command_kb(uint8_t *data, uint8_t length) {
    if (data[1] == LYRICS_VIA_CHANNEL) {
        lyrics_via_command(data, length);
    } else {
        data[0] = id_unhandled;
    }
}
#endif

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record)) {
        return false;
    }
    if (keycode == LCD_TOG) {
        if (record->event.pressed) {
            lcd_set_enabled(!lcd_enabled);
        }
        return false;
    }
    return true;
}
