// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Software (bit-banged) SPI master for QMK: implements the API in drivers/spi_master.h.
 *
 * Quantum Painter only talks to a display through spi_init / spi_start / spi_write /
 * spi_transmit / spi_stop, so providing those here lets it drive a panel on any two
 * GPIOs -- e.g. PB8 (MOSI) and PB9 (SCK) on STM32F103, where no SPI peripheral exists.
 *
 * Build integration (rules.mk): `override SPI_DRIVER_REQUIRED := no` stops QMK from
 * enabling ChibiOS' SPI HAL and compiling its hardware spi_master.c, and this file is
 * added to SRC in its place.
 *
 * Speed: on STM32 the pins are driven straight through the GPIO BSRR register. When SCK
 * and MOSI share a port, one store sets the data bit together with the non-sampling
 * clock edge, so each bit costs two stores. `divisor` is validated the same way the
 * hardware driver does, but the bus always runs as fast as the GPIO port allows; set
 * SOFT_SPI_DELAY_NOPS if long or noisy wiring needs a slower clock.
 *
 * config.h:
 *   SOFT_SPI_SCK_PIN     clock pin (required)
 *   SOFT_SPI_MOSI_PIN    data out pin (required)
 *   SOFT_SPI_MISO_PIN    data in pin (optional, default NO_PIN: reads are not supported)
 *   SOFT_SPI_DELAY_NOPS  extra NOPs after each clock edge (default 0)
 */

#include <stddef.h>
#include "spi_master.h"

#ifndef SOFT_SPI_SCK_PIN
#    error "soft_spi_master: define SOFT_SPI_SCK_PIN in config.h"
#endif
#ifndef SOFT_SPI_MOSI_PIN
#    error "soft_spi_master: define SOFT_SPI_MOSI_PIN in config.h"
#endif
#ifndef SOFT_SPI_MISO_PIN
#    define SOFT_SPI_MISO_PIN NO_PIN
#endif
#ifndef SOFT_SPI_DELAY_NOPS
#    define SOFT_SPI_DELAY_NOPS 0
#endif

// STM32 under ChibiOS: write BSRR directly. Anything else: QMK's GPIO API.
// (GD32VF103 also defines MCU_STM32 for compatibility, but its GPIO block has no BSRR.)
#if defined(MCU_STM32) && !defined(MCU_GD32V) && !defined(SOFT_SPI_PORTABLE_GPIO)
#    define SOFT_SPI_USE_BSRR
#endif

#ifdef SOFT_SPI_USE_BSRR
typedef volatile uint32_t *soft_spi_reg_t;
#    define SOFT_SPI_BSRR(pin) ((soft_spi_reg_t)&(PAL_PORT(pin)->BSRR))
#    define SOFT_SPI_SET_WORD(pin) (1UL << PAL_PAD(pin))
#    define SOFT_SPI_CLR_WORD(pin) (1UL << (PAL_PAD(pin) + 16U))
// Overridable so the bit timing can be checked by a host-side simulation.
#    ifndef SOFT_SPI_BSRR_WRITE
#        define SOFT_SPI_BSRR_WRITE(reg, value) (*(reg) = (value))
#    endif
#endif

static bool  spi_started   = false;
static pin_t cs_pin        = NO_PIN;
static bool  cs_active_low = true;
static bool  lsb_first     = false;
static bool  clk_lead_high = false; // SCK level while a data bit is being set up
static bool  clk_idle_high = false; // SCK level between transfers (CPOL)

#ifdef SOFT_SPI_USE_BSRR
static uint32_t sck_edge_word; // SCK to the level at which the device samples
static uint32_t sck_idle_word; // SCK to its idle level
static uint32_t bit1_word;     // MOSI high + SCK to lead level, in one store (same port only)
static uint32_t bit0_word;     // MOSI low  + SCK to lead level, in one store (same port only)
#endif

static inline uint8_t reverse_bits(uint8_t b) {
    b = (uint8_t)((b & 0xF0) >> 4 | (b & 0x0F) << 4);
    b = (uint8_t)((b & 0xCC) >> 2 | (b & 0x33) << 2);
    b = (uint8_t)((b & 0xAA) >> 1 | (b & 0x55) << 1);
    return b;
}

static inline void soft_spi_delay(void) {
#if SOFT_SPI_DELAY_NOPS > 0
    for (uint32_t i = 0; i < (SOFT_SPI_DELAY_NOPS); i++) {
        __asm__ volatile("nop");
    }
#endif
}

static inline void sck_write(bool high) {
#ifdef SOFT_SPI_USE_BSRR
    SOFT_SPI_BSRR_WRITE(SOFT_SPI_BSRR(SOFT_SPI_SCK_PIN), high ? SOFT_SPI_SET_WORD(SOFT_SPI_SCK_PIN) : SOFT_SPI_CLR_WORD(SOFT_SPI_SCK_PIN));
#else
    gpio_write_pin(SOFT_SPI_SCK_PIN, high);
#endif
}

static inline void mosi_write(bool high) {
#ifdef SOFT_SPI_USE_BSRR
    SOFT_SPI_BSRR_WRITE(SOFT_SPI_BSRR(SOFT_SPI_MOSI_PIN), high ? SOFT_SPI_SET_WORD(SOFT_SPI_MOSI_PIN) : SOFT_SPI_CLR_WORD(SOFT_SPI_MOSI_PIN));
#else
    gpio_write_pin(SOFT_SPI_MOSI_PIN, high);
#endif
}

// Transmit only (MISO ignored). This is the path Quantum Painter's pixel data takes.
static void soft_spi_send(const uint8_t *data, uint16_t length) {
    const bool lsb = lsb_first;

#ifdef SOFT_SPI_USE_BSRR
    if (PAL_PORT(SOFT_SPI_SCK_PIN) == PAL_PORT(SOFT_SPI_MOSI_PIN)) {
        soft_spi_reg_t const bsrr = SOFT_SPI_BSRR(SOFT_SPI_SCK_PIN);
        const uint32_t       w1   = bit1_word;
        const uint32_t       w0   = bit0_word;
        const uint32_t       we   = sck_edge_word;

        while (length--) {
            uint8_t b = *data++;
            if (lsb) {
                b = reverse_bits(b);
            }
            // Store 1: data bit + clock to its lead level. Store 2: sampling edge.
#    define SOFT_SPI_SEND_BIT(mask)                        \
        SOFT_SPI_BSRR_WRITE(bsrr, (b & (mask)) ? w1 : w0); \
        soft_spi_delay();                                  \
        SOFT_SPI_BSRR_WRITE(bsrr, we);                     \
        soft_spi_delay();
            SOFT_SPI_SEND_BIT(0x80)
            SOFT_SPI_SEND_BIT(0x40)
            SOFT_SPI_SEND_BIT(0x20)
            SOFT_SPI_SEND_BIT(0x10)
            SOFT_SPI_SEND_BIT(0x08)
            SOFT_SPI_SEND_BIT(0x04)
            SOFT_SPI_SEND_BIT(0x02)
            SOFT_SPI_SEND_BIT(0x01)
#    undef SOFT_SPI_SEND_BIT
        }
        if (sck_idle_word != sck_edge_word) {
            SOFT_SPI_BSRR_WRITE(bsrr, sck_idle_word);
        }
        return;
    }
#endif

    // SCK and MOSI on different ports, or no direct register access.
    while (length--) {
        uint8_t b = *data++;
        if (lsb) {
            b = reverse_bits(b);
        }
        for (uint8_t mask = 0x80; mask; mask >>= 1) {
            sck_write(clk_lead_high);
            mosi_write(b & mask);
            soft_spi_delay();
            sck_write(!clk_lead_high);
            soft_spi_delay();
        }
    }
    if (clk_idle_high == clk_lead_high) {
        sck_write(clk_idle_high);
    }
}

// Full duplex, one byte. Only used when SOFT_SPI_MISO_PIN is set.
static uint8_t soft_spi_exchange(uint8_t out) {
    uint8_t in = 0;
    if (lsb_first) {
        out = reverse_bits(out);
    }
    for (uint8_t mask = 0x80; mask; mask >>= 1) {
        sck_write(clk_lead_high);
        mosi_write(out & mask);
        soft_spi_delay();
        sck_write(!clk_lead_high);
        soft_spi_delay();
        if (gpio_read_pin(SOFT_SPI_MISO_PIN)) {
            in |= mask;
        }
    }
    if (clk_idle_high == clk_lead_high) {
        sck_write(clk_idle_high);
    }
    return lsb_first ? reverse_bits(in) : in;
}

void spi_init(void) {
    static bool is_initialised = false;
    if (is_initialised) {
        return;
    }
    is_initialised = true;

    gpio_set_pin_output(SOFT_SPI_SCK_PIN);
    gpio_write_pin_low(SOFT_SPI_SCK_PIN);
    gpio_set_pin_output(SOFT_SPI_MOSI_PIN);
    gpio_write_pin_low(SOFT_SPI_MOSI_PIN);
    if (SOFT_SPI_MISO_PIN != NO_PIN) {
        gpio_set_pin_input(SOFT_SPI_MISO_PIN);
    }
}

bool spi_start_extended(spi_start_config_t *start_config) {
    if (spi_started || start_config == NULL || start_config->mode > 3) {
        return false;
    }
    // The hardware driver rounds the divisor up to a power of two and rejects anything
    // above 256; reject the same values so code behaves identically on both drivers.
    if (start_config->divisor > 256) {
        return false;
    }

    const uint8_t mode = start_config->mode;
    lsb_first          = start_config->lsb_first;
    clk_idle_high      = (mode & 2) != 0;          // CPOL
    clk_lead_high      = (mode == 1) || (mode == 2); // modes 0 and 3 sample on the rising edge

#ifdef SOFT_SPI_USE_BSRR
    const uint32_t sck_high = SOFT_SPI_SET_WORD(SOFT_SPI_SCK_PIN);
    const uint32_t sck_low  = SOFT_SPI_CLR_WORD(SOFT_SPI_SCK_PIN);
    const uint32_t sck_lead = clk_lead_high ? sck_high : sck_low;
    sck_edge_word           = clk_lead_high ? sck_low : sck_high;
    sck_idle_word           = clk_idle_high ? sck_high : sck_low;
    bit1_word               = SOFT_SPI_SET_WORD(SOFT_SPI_MOSI_PIN) | sck_lead;
    bit0_word               = SOFT_SPI_CLR_WORD(SOFT_SPI_MOSI_PIN) | sck_lead;
#endif

    // Clock to its idle level before the device is selected.
    sck_write(clk_idle_high);

    cs_pin        = start_config->slave_pin;
    cs_active_low = start_config->cs_active_low;
    if (cs_pin != NO_PIN) {
        gpio_set_pin_output(cs_pin);
        gpio_write_pin(cs_pin, !cs_active_low);
    }

    spi_started = true;
    return true;
}

bool spi_start(pin_t slavePin, bool lsbFirst, uint8_t mode, uint16_t divisor) {
    spi_start_config_t start_config = {0};
    start_config.slave_pin          = slavePin;
    start_config.lsb_first          = lsbFirst;
    start_config.mode               = mode;
    start_config.divisor            = divisor;
    start_config.cs_active_low      = true;
    return spi_start_extended(&start_config);
}

spi_status_t spi_write(uint8_t data) {
    if (!spi_started) {
        return SPI_STATUS_ERROR;
    }
    if (SOFT_SPI_MISO_PIN != NO_PIN) {
        return soft_spi_exchange(data);
    }
    soft_spi_send(&data, 1);
    return SPI_STATUS_SUCCESS;
}

spi_status_t spi_read(void) {
    if (!spi_started || SOFT_SPI_MISO_PIN == NO_PIN) {
        return SPI_STATUS_ERROR;
    }
    return soft_spi_exchange(0xFF);
}

spi_status_t spi_transmit(const uint8_t *data, uint16_t length) {
    if (!spi_started) {
        return SPI_STATUS_ERROR;
    }
    soft_spi_send(data, length);
    return SPI_STATUS_SUCCESS;
}

spi_status_t spi_receive(uint8_t *data, uint16_t length) {
    if (!spi_started || SOFT_SPI_MISO_PIN == NO_PIN) {
        return SPI_STATUS_ERROR;
    }
    while (length--) {
        *data++ = soft_spi_exchange(0xFF);
    }
    return SPI_STATUS_SUCCESS;
}

void spi_stop(void) {
    if (!spi_started) {
        return;
    }
    if (cs_pin != NO_PIN) {
        gpio_write_pin(cs_pin, cs_active_low);
    }
    cs_pin      = NO_PIN;
    spi_started = false;
}
