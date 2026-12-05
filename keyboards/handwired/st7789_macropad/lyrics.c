// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later

// Lyric view; the protocol is described in lyrics.h. From top to bottom:
//   title         bitmap from the host, drawn as it arrives
//   artist        bitmap from the host, drawn as it arrives
//   progress bar  from the clock, in the active layer's colour
//   three lines   previous and next dimmed, current bright
//   footer        active layer on the left, "m:ss / m:ss" on the right
// Lines are kept as received (PackBits) in one pool and decoded while they are drawn. The
// pool holds the previous, current and next line even when they do not compress, and
// usually a few more: the keyboard asks for lines ahead of the current one, so the next
// line is already here when the clock reaches it.

#include <string.h>
#include "quantum.h"
#include "raw_hid.h"
#include "lyrics.h"

#if defined(QUANTUM_PAINTER_ENABLE) && defined(RAW_ENABLE)

#    define VIA_SET 0x07
#    define VIA_GET 0x08
#    define VIA_SAVE 0x09
#    define VIA_UNHANDLED 0xFF

#    define MARGIN 4
#    define TITLE_H 28
#    define ARTIST_H 20
#    define BAR_H 4
#    define LINE_H_MAX 48
#    define MAX_WIDTH 320
#    define PIX_CHUNK 64
#    define NO_LINE 0xFFFF
#    define NO_SLOT (-1)
#    define LOOKAHEAD 3        // lines asked for beyond the current one
#    define REQUEST_RETRY 1000 // ms before a NEED_LINE that got no answer is sent again
#    define MAX_RATE 4000      // 4x
#    define MAX_DURATION (3UL * 60 * 60 * 1000)

// The largest PackBits encoding of a bitmap of `size` bytes: one header per 128 literals.
#    define PACKED_MAX(size) ((size) + (size) / 128 + 1)
// The pool must hold three lines that do not compress at all.
#    define POOL_BYTES (3 * PACKED_MAX(LYRICS_LINE_BYTES))

_Static_assert(LYRICS_SLOTS >= 3 && LYRICS_SLOTS <= 8, "STATUS lists at most 8 lines");

enum { FREE, LOADING, READY };
enum { PB_HEADER, PB_LITERAL, PB_REPEAT };
enum { REGION_PREV, REGION_CUR, REGION_NEXT, REGIONS };

typedef struct {
    uint8_t  state;
    uint8_t  gen; // bumped on every new line, so a redraw is noticed
    uint8_t  encoding;
    uint16_t index;
    uint16_t offset, length; // encoded bytes in the pool
    uint32_t show_at;        // ms into the song
} slot_t;

// Reads a bitmap's bytes back out of its encoding.
typedef struct {
    const uint8_t *src, *end;
    bool           packbits, repeat;
    uint8_t        count, value;
} reader_t;

static painter_device_t      dev;
static painter_font_handle_t font;

// Layout, from lyrics_init().
static uint16_t width, height, line_x, line_w, line_h, line_bytes, line_y[REGIONS];
static uint16_t bar_x0, bar_x1, bar_y, foot_y, foot_h;

static bool     view;
static uint32_t last_host; // timer_read32() at the last command
static uint16_t colour_cur, colour_dim;
static uint16_t line_count;
static slot_t   slots[LYRICS_SLOTS];
static uint8_t  pool[POOL_BYTES];
static uint16_t pool_end; // first byte after the last line in the pool

static struct {
    uint32_t pos; // ms into the song at `at`
    uint32_t at;
    uint32_t duration;
    uint16_t rate; // 1000 = normal speed
    bool     playing;
} clk;

// The bitmap being received.
static struct {
    bool     active;
    uint8_t  target;
    uint8_t  encoding;
    int8_t   slot;
    uint16_t length, received; // encoded bytes
    uint16_t size, written;    // decoded bytes
    uint8_t  pb_state, pb_count;
    bool     overflow;
    // Title and artist go straight to the screen, one row at a time.
    uint16_t y, rows_done;
    uint16_t pal[4];
    uint8_t  row_fill;
    uint8_t  row[MAX_WIDTH / 4];
} xfer;

// What is on the screen.
static struct {
    int8_t  slot; // NO_SLOT for an empty area, -2 to force a redraw
    uint8_t gen;
} shown[REGIONS];
static bool               shown_bar_valid;
static uint16_t           shown_bar_px;
static const ui_screen_t *shown_screen;
static int16_t            shown_name_w;
static char               shown_time[16];
static int16_t            shown_time_w;

static uint16_t need_index = NO_LINE; // last NEED_LINE sent
static uint32_t need_at;
static uint16_t no_room_from = NO_LINE; // a line that did not fit: ask for nothing from it on
static uint16_t no_room_anchor;

static uint16_t pixbuf[PIX_CHUNK]; // RGB565, high byte first, as the panel takes it

// ------------------------------------------------------------------------------- helpers

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] << 8 | p[1]);
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = v >> 8;
    p[1] = v & 0xFF;
}

static void put32(uint8_t *p, uint32_t v) {
    put16(p, v >> 16);
    put16(p + 2, v & 0xFFFF);
}

static uint32_t clock_now(void) {
    if (!clk.playing) {
        return clk.pos;
    }
    uint32_t elapsed = timer_elapsed32(clk.at);
    if (elapsed > 10UL * 60 * 1000) { // keeps the product below 2^32; the view timed out long ago
        elapsed = 10UL * 60 * 1000;
    }
    return clk.pos + elapsed * clk.rate / 1000;
}

// Level 0..3 of a colour over black: the 2-bit pixel values.
static void make_palette(uint16_t pal[4], uint16_t colour) {
    const uint16_t r = colour >> 11, g = (colour >> 5) & 0x3F, b = colour & 0x1F;
    for (uint8_t i = 0; i < 4; i++) {
        pal[i] = (uint16_t)((r * i / 3) << 11 | (g * i / 3) << 5 | (b * i / 3));
    }
}

static uint8_t read_byte(reader_t *r) {
    if (!r->packbits) {
        return r->src < r->end ? *r->src++ : 0;
    }
    while (r->count == 0) {
        if (r->src >= r->end) {
            return 0;
        }
        const uint8_t h = *r->src++;
        if (h < 128) {
            r->count  = h + 1;
            r->repeat = false;
        } else if (h > 128) {
            r->count  = 257 - h;
            r->repeat = true;
            r->value  = r->src < r->end ? *r->src++ : 0;
        }
    }
    r->count--;
    if (r->repeat) {
        return r->value;
    }
    return r->src < r->end ? *r->src++ : 0;
}

// Streams a 2-bit bitmap to a w x h area of the screen (w a multiple of 4).
static void blit(uint16_t x, uint16_t y, uint16_t w, uint16_t h, reader_t *r, const uint16_t pal[4]) {
    if (!qp_viewport(dev, x, y, x + w - 1, y + h - 1)) {
        return;
    }
    uint8_t *const out   = (uint8_t *)pixbuf;
    const uint32_t bytes = (uint32_t)w / 4 * h;
    uint16_t       n     = 0;
    for (uint32_t i = 0; i < bytes; i++) {
        const uint8_t b = read_byte(r);
        for (int8_t shift = 6; shift >= 0; shift -= 2) {
            const uint16_t c = pal[(b >> shift) & 3];
            out[n * 2]       = c >> 8;
            out[n * 2 + 1]   = c & 0xFF;
            if (++n == PIX_CHUNK) {
                qp_pixdata(dev, pixbuf, n);
                n = 0;
            }
        }
    }
    if (n > 0) {
        qp_pixdata(dev, pixbuf, n);
    }
}

static void black(uint16_t left, uint16_t top, uint16_t right, uint16_t bottom) {
    if (right >= left && bottom >= top) {
        qp_rect(dev, left, top, right, bottom, 0, 0, 0, true);
    }
}

static void send_event(uint8_t event, uint16_t value) {
    uint8_t report[32] = {LYRICS_EVENT_REPORT, event};
    if (event == LYRICS_EVENT_NEED_LINE) {
        put16(&report[2], value);
    } else {
        report[2] = (uint8_t)value;
    }
    raw_hid_send(report, sizeof(report));
}

// ---------------------------------------------------------------------------------- lines

static void forget_lines(void) {
    for (uint8_t i = 0; i < LYRICS_SLOTS; i++) {
        slots[i].state = FREE;
        slots[i].index = NO_LINE;
    }
    pool_end = 0;
    if (xfer.active && xfer.target == LYRICS_TARGET_LINE) {
        xfer.active = false;
    }
    need_index   = NO_LINE;
    no_room_from = NO_LINE;
}

static int8_t find_line(uint16_t index) {
    for (int8_t i = 0; i < LYRICS_SLOTS; i++) {
        if (slots[i].state != FREE && slots[i].index == index) {
            return i;
        }
    }
    return NO_SLOT;
}

// Slots to show as the previous, current and next line, NO_SLOT for none. The current line
// is the latest one that has started; before the first, the next is the earliest to come.
static void pick_lines(uint32_t now, int8_t out[REGIONS]) {
    int8_t cur = NO_SLOT, prev = NO_SLOT, next = NO_SLOT;
    for (int8_t i = 0; i < LYRICS_SLOTS; i++) {
        const slot_t *s = &slots[i];
        if (s->state != READY || s->show_at > now) {
            continue;
        }
        if (cur == NO_SLOT || s->show_at > slots[cur].show_at || (s->show_at == slots[cur].show_at && s->index > slots[cur].index)) {
            cur = i;
        }
    }
    for (int8_t i = 0; i < LYRICS_SLOTS; i++) {
        const slot_t *s = &slots[i];
        if (s->state != READY || i == cur) {
            continue;
        }
        if (cur != NO_SLOT) {
            if (s->index + 1 == slots[cur].index) {
                prev = i;
            } else if (s->index == slots[cur].index + 1) {
                next = i;
            }
        } else if (s->show_at > now && (next == NO_SLOT || s->show_at < slots[next].show_at)) {
            next = i;
        }
    }
    out[REGION_PREV] = prev;
    out[REGION_CUR]  = cur;
    out[REGION_NEXT] = next;
}

// The line the view is at: the current one, or just before the next when none has started.
// False when no line is held.
static bool anchor_line(uint16_t *anchor) {
    int8_t lines[REGIONS];
    pick_lines(clock_now(), lines);
    if (lines[REGION_CUR] != NO_SLOT) {
        *anchor = slots[lines[REGION_CUR]].index;
        return true;
    }
    if (lines[REGION_NEXT] != NO_SLOT) {
        *anchor = slots[lines[REGION_NEXT]].index - 1; // 0xFFFF before line 0: wraps back below
        return true;
    }
    return false;
}

// Moves every held line to the start of the pool, in pool order.
static void compact(void) {
    int8_t   order[LYRICS_SLOTS];
    uint8_t  n  = 0;
    uint16_t at = 0;
    for (int8_t i = 0; i < LYRICS_SLOTS; i++) {
        if (slots[i].state == FREE) {
            continue;
        }
        uint8_t k = n++;
        for (; k > 0 && slots[order[k - 1]].offset > slots[i].offset; k--) {
            order[k] = order[k - 1];
        }
        order[k] = i;
    }
    for (uint8_t k = 0; k < n; k++) {
        slot_t *s = &slots[order[k]];
        if (s->offset != at) {
            memmove(&pool[at], &pool[s->offset], s->length);
            s->offset = at;
        }
        at += s->length;
    }
    pool_end = at;
}

// Frees the held line least likely to be shown again, never one on the screen or one nearer
// than `incoming`. Lines behind the view go first, oldest first; then the furthest ahead.
static bool evict_for(uint16_t incoming) {
    int8_t lines[REGIONS];
    pick_lines(clock_now(), lines);
    uint16_t anchor;
    if (!anchor_line(&anchor)) {
        anchor = incoming - 1;
    }
    int8_t pick = NO_SLOT;
    for (int8_t i = 0; i < LYRICS_SLOTS; i++) {
        const slot_t *s = &slots[i];
        if (s->state != READY || i == lines[REGION_PREV] || i == lines[REGION_CUR] || i == lines[REGION_NEXT]) {
            continue;
        }
        const bool behind = (uint16_t)(s->index + 1) <= (uint16_t)(anchor + 1); // anchor may be 0xFFFF
        if (!behind && s->index <= incoming) {
            continue; // needed sooner than the line coming in
        }
        if (pick == NO_SLOT) {
            pick = i;
            continue;
        }
        const slot_t *p        = &slots[pick];
        const bool    p_behind = (uint16_t)(p->index + 1) <= (uint16_t)(anchor + 1);
        if (behind != p_behind ? behind : (behind ? s->index < p->index : s->index > p->index)) {
            pick = i;
        }
    }
    if (pick == NO_SLOT) {
        return false;
    }
    slots[pick].state = FREE;
    slots[pick].index = NO_LINE;
    return true;
}

// A slot and `length` pool bytes for line `index`, or NO_SLOT.
static int8_t place_line(uint16_t index, uint16_t length) {
    int8_t s = find_line(index);
    if (s != NO_SLOT) { // sent again: replace it
        slots[s].state = FREE;
        slots[s].index = NO_LINE;
    }
    for (;;) {
        s = NO_SLOT;
        uint16_t used = 0;
        for (int8_t i = 0; i < LYRICS_SLOTS; i++) {
            if (slots[i].state == FREE) {
                s = s == NO_SLOT ? i : s;
            } else {
                used += slots[i].length;
            }
        }
        if (s != NO_SLOT && POOL_BYTES - used >= length) {
            if (POOL_BYTES - pool_end < length) {
                compact();
            }
            slots[s].offset = pool_end;
            slots[s].length = length;
            pool_end += length;
            return s;
        }
        if (!evict_for(index)) {
            return NO_SLOT;
        }
    }
}

static void draw_region(uint8_t region, int8_t slot) {
    const uint16_t top = line_y[region];
    if (slot == NO_SLOT) {
        black(line_x, top, line_x + line_w - 1, top + line_h - 1);
        return;
    }
    const slot_t *s = &slots[slot];
    uint16_t      pal[4];
    reader_t      r = {&pool[s->offset], &pool[s->offset + s->length], s->encoding == LYRICS_ENC_PACKBITS};
    make_palette(pal, region == REGION_CUR ? colour_cur : colour_dim);
    blit(line_x, top, line_w, line_h, &r, pal);
}

// Asks for the first missing line among the next LOOKAHEAD, one request at a time.
static void request_lines(void) {
    uint16_t anchor;
    if (!anchor_line(&anchor)) {
        return; // nothing held: the host sends the lines around the position first
    }
    if (no_room_from != NO_LINE && anchor != no_room_anchor) {
        no_room_from = NO_LINE; // the view moved on: lines behind it can go now
    }
    for (uint8_t k = 1; k <= LOOKAHEAD; k++) {
        const uint16_t want = anchor + k;
        if (want >= line_count || want >= no_room_from) {
            return;
        }
        if (find_line(want) != NO_SLOT) {
            continue;
        }
        if (need_index == want && timer_elapsed32(need_at) < REQUEST_RETRY) {
            return;
        }
        need_index = want;
        need_at    = timer_read32();
        send_event(LYRICS_EVENT_NEED_LINE, want);
        return;
    }
}

// ------------------------------------------------------------------------- bar and footer

static void draw_bar(uint32_t now, ui_hsv_t a) {
    const uint16_t span = bar_x1 - bar_x0 + 1;
    uint16_t       fill = 0;
    if (clk.duration > 0) { // MAX_DURATION x MAX_WIDTH stays below 2^32
        fill = (uint16_t)((now < clk.duration ? now : clk.duration) * span / clk.duration);
    }
    if (shown_bar_valid && fill == shown_bar_px) {
        return;
    }
    const uint16_t bottom = bar_y + BAR_H - 1;
    if (!shown_bar_valid) {
        if (fill > 0) {
            qp_rect(dev, bar_x0, bar_y, bar_x0 + fill - 1, bottom, a.h, a.s, a.v, true);
        }
        if (fill < span) {
            qp_rect(dev, bar_x0 + fill, bar_y, bar_x1, bottom, a.h, a.s, a.v / 4, true);
        }
    } else if (fill > shown_bar_px) {
        qp_rect(dev, bar_x0 + shown_bar_px, bar_y, bar_x0 + fill - 1, bottom, a.h, a.s, a.v, true);
    } else {
        qp_rect(dev, bar_x0 + fill, bar_y, bar_x0 + shown_bar_px - 1, bottom, a.h, a.s, a.v / 4, true);
    }
    shown_bar_px    = fill;
    shown_bar_valid = true;
}

static uint8_t put_time(char *p, uint32_t ms) {
    uint32_t s = ms / 1000;
    uint32_t m = s / 60;
    uint8_t  n = 0;
    s %= 60;
    if (m > 99) {
        m = 99;
    }
    if (m >= 10) {
        p[n++] = '0' + m / 10;
    }
    p[n++] = '0' + m % 10;
    p[n++] = ':';
    p[n++] = '0' + s / 10;
    p[n++] = '0' + s % 10;
    return n;
}

static void draw_footer(uint32_t now, const ui_screen_t *screen) {
    if (font == NULL) {
        return;
    }
    const uint16_t bottom = foot_y + foot_h - 1;
    if (screen != shown_screen) {
        const ui_hsv_t a = screen->accent;
        black(MARGIN, foot_y, MARGIN + shown_name_w - 1, bottom);
        shown_name_w    = qp_drawtext_recolor(dev, MARGIN, foot_y, font, screen->name, a.h, a.s, a.v, a.h, a.s, 0);
        shown_screen    = screen;
        shown_bar_valid = false; // the bar takes the layer's colour too
    }

    char    text[sizeof(shown_time)];
    uint8_t n = put_time(text, now);
    if (clk.duration > 0) {
        memcpy(&text[n], " / ", 3);
        n += 3;
        n += put_time(&text[n], clk.duration);
    }
    text[n] = '\0';
    if (strcmp(text, shown_time) != 0) {
        const int16_t w = qp_textwidth(font, text);
        black(width - MARGIN - shown_time_w, foot_y, width - MARGIN - w - 1, bottom);
        qp_drawtext_recolor(dev, width - MARGIN - w, foot_y, font, text, 0, 0, 200, 0, 0, 0);
        memcpy(shown_time, text, n + 1);
        shown_time_w = w;
    }
}

// ----------------------------------------------------------------------------------- view

static void enter_view(void) {
    black(0, 0, width - 1, height - 1);
    view = true;
    for (uint8_t r = 0; r < REGIONS; r++) {
        shown[r].slot = NO_SLOT;
    }
    shown_bar_valid = false;
    shown_screen    = NULL;
    shown_name_w    = 0;
    shown_time[0]   = '\0';
    shown_time_w    = 0;
}

static void leave_view(void) {
    view        = false;
    xfer.active = false;
    clk.playing = false;
    line_count  = 0;
    forget_lines();
}

// ------------------------------------------------------------------------------- transfers

// One decoded byte. Lines are only counted (they stay encoded); title and artist rows are
// drawn as soon as they are complete.
static void put_byte(uint8_t b) {
    if (xfer.written >= xfer.size) {
        xfer.overflow = true;
        return;
    }
    xfer.written++;
    if (xfer.target == LYRICS_TARGET_LINE) {
        return;
    }
    xfer.row[xfer.row_fill++] = b;
    if (xfer.row_fill == width / 4) {
        reader_t r = {xfer.row, &xfer.row[xfer.row_fill], false};
        blit(0, xfer.y + xfer.rows_done, width, 1, &r, xfer.pal);
        xfer.rows_done++;
        xfer.row_fill = 0;
    }
}

// PackBits: a header byte n, then n + 1 literal bytes (n < 128) or one byte repeated
// 257 - n times (n > 128); 128 is a no-op.
static void feed(uint8_t b) {
    if (xfer.encoding == LYRICS_ENC_RAW) {
        put_byte(b);
        return;
    }
    switch (xfer.pb_state) {
        case PB_HEADER:
            if (b < 128) {
                xfer.pb_count = b + 1;
                xfer.pb_state = PB_LITERAL;
            } else if (b > 128) {
                xfer.pb_count = 257 - b;
                xfer.pb_state = PB_REPEAT;
            }
            break;
        case PB_LITERAL:
            put_byte(b);
            if (--xfer.pb_count == 0) {
                xfer.pb_state = PB_HEADER;
            }
            break;
        default:
            for (uint8_t i = 0; i < xfer.pb_count; i++) {
                put_byte(b);
            }
            xfer.pb_state = PB_HEADER;
            break;
    }
}

static uint8_t begin(const uint8_t *p) {
    const uint8_t  target   = p[0];
    const uint16_t index    = get16(&p[1]);
    const uint32_t show_at  = get32(&p[3]);
    const uint8_t  encoding = p[7];
    const uint16_t length   = get16(&p[8]);
    const uint16_t colour   = get16(&p[10]);
    uint16_t       size;

    if (xfer.active && xfer.target == LYRICS_TARGET_LINE) {
        slots[xfer.slot].state = FREE; // a line cut short is dropped
        slots[xfer.slot].index = NO_LINE;
    }
    xfer.active = false;
    if (encoding > LYRICS_ENC_PACKBITS || length == 0) {
        return LYRICS_ERR_ARGS;
    }
    if (target == LYRICS_TARGET_LINE) {
        if (line_count == 0) {
            return LYRICS_ERR_NO_SONG;
        }
        if (index >= line_count) {
            return LYRICS_ERR_ARGS;
        }
        size = line_bytes;
    } else if (target == LYRICS_TARGET_TITLE || target == LYRICS_TARGET_ARTIST) {
        if (!view) {
            return LYRICS_ERR_VIEW;
        }
        size = width / 4 * (target == LYRICS_TARGET_TITLE ? TITLE_H : ARTIST_H);
    } else {
        return LYRICS_ERR_ARGS;
    }
    if ((encoding == LYRICS_ENC_RAW && length != size) || length > PACKED_MAX(size)) {
        return LYRICS_ERR_ARGS;
    }

    if (target == LYRICS_TARGET_LINE) {
        const int8_t s = place_line(index, length);
        if (s == NO_SLOT) {
            uint16_t anchor = 0;
            anchor_line(&anchor);
            no_room_from   = index;
            no_room_anchor = anchor;
            return LYRICS_ERR_NO_ROOM;
        }
        slots[s].state    = LOADING;
        slots[s].index    = index;
        slots[s].show_at  = show_at;
        slots[s].encoding = encoding;
        xfer.slot         = s;
    } else {
        xfer.y         = target == LYRICS_TARGET_TITLE ? 0 : TITLE_H;
        xfer.rows_done = 0;
        xfer.row_fill  = 0;
        make_palette(xfer.pal, colour);
    }
    xfer.target   = target;
    xfer.encoding = encoding;
    xfer.length   = length;
    xfer.received = 0;
    xfer.size     = size;
    xfer.written  = 0;
    xfer.pb_state = PB_HEADER;
    xfer.overflow = false;
    xfer.active   = true;
    return LYRICS_OK;
}

static void drop_transfer(void) {
    if (xfer.active && xfer.target == LYRICS_TARGET_LINE) {
        slots[xfer.slot].state = FREE;
        slots[xfer.slot].index = NO_LINE;
    }
    xfer.active = false;
}

// p: [offset (2), up to 27 bytes]. The reply keeps the offset and puts the status after it.
static void data_chunk(uint8_t *p) {
    uint8_t status = LYRICS_OK;
    if (!xfer.active || get16(p) != xfer.received) {
        drop_transfer();
        status = LYRICS_ERR_OFFSET;
    } else {
        uint16_t n = xfer.length - xfer.received;
        if (n > LYRICS_DATA_BYTES) {
            n = LYRICS_DATA_BYTES;
        }
        if (xfer.target == LYRICS_TARGET_LINE) {
            memcpy(&pool[slots[xfer.slot].offset + xfer.received], &p[2], n);
        }
        for (uint16_t i = 0; i < n; i++) {
            feed(p[2 + i]);
        }
        xfer.received += n;
        if (xfer.overflow) {
            drop_transfer();
            status = LYRICS_ERR_DECODE;
        } else if (xfer.received == xfer.length) {
            if (xfer.written != xfer.size || xfer.pb_state != PB_HEADER) {
                drop_transfer();
                status = LYRICS_ERR_DECODE;
            } else {
                xfer.active = false;
                status      = LYRICS_DONE;
                if (xfer.target == LYRICS_TARGET_LINE) {
                    slots[xfer.slot].state = READY;
                    slots[xfer.slot].gen++;
                }
            }
        }
    }
    p[2] = status;
}

// -------------------------------------------------------------------------------- commands

static void info(uint8_t *p) {
    memset(p, 0, 29);
    p[0] = LYRICS_PROTOCOL_VERSION;
    put16(&p[1], width);
    put16(&p[3], height);
    p[5] = 2;                                                // bits per pixel
    p[6] = 1 << LYRICS_ENC_RAW | 1 << LYRICS_ENC_PACKBITS; // encodings
    p[7] = LYRICS_SLOTS;
    put16(&p[8], line_w);
    p[10] = line_h;
    put16(&p[11], width);
    p[13] = TITLE_H;
    p[14] = ARTIST_H;
    p[15] = LYRICS_DATA_BYTES;
    p[16] = view;
    p[17] = line_y[REGION_PREV];                     // where the line areas are, for previews
    p[18] = line_y[REGION_CUR] - line_y[REGION_PREV];
}

static void status(uint8_t *p) {
    int8_t   lines[REGIONS];
    uint16_t used = 0;
    uint8_t  held = 0;
    pick_lines(clock_now(), lines);
    memset(p, 0, 29);
    p[0] = view;
    put32(&p[1], clock_now());
    put16(&p[5], lines[REGION_CUR] == NO_SLOT ? NO_LINE : slots[lines[REGION_CUR]].index);
    put16(&p[7], need_index);
    for (uint8_t i = 0; i < LYRICS_SLOTS; i++) {
        if (slots[i].state == READY) {
            used += slots[i].length;
            put16(&p[12 + 2 * held++], slots[i].index);
        }
    }
    put16(&p[9], used);
    p[11] = held;
}

static void set_view(uint8_t *p) {
    if (p[0] == 1) {
        colour_cur = get16(&p[1]);
        colour_dim = get16(&p[3]);
        if (colour_cur == 0 && colour_dim == 0) {
            colour_cur = 0xFFFF; // white
            colour_dim = 0x6B4D; // grey
        }
        if (!view) {
            enter_view();
        } else {
            for (uint8_t r = 0; r < REGIONS; r++) {
                shown[r].slot = -2; // new colours: draw the lines again
            }
        }
    } else if (view) {
        leave_view();
    }
    p[0] = view;
}

static void set_clock(const uint8_t *p) {
    clk.pos      = get32(&p[0]);
    clk.duration = get32(&p[4]);
    clk.rate     = get16(&p[8]);
    clk.playing  = p[10] != 0;
    clk.at       = timer_read32();
    if (clk.rate == 0 || clk.rate > MAX_RATE) {
        clk.rate = 1000;
    }
    if (clk.duration > MAX_DURATION) {
        clk.duration = 0;
    }
}

void lyrics_via_command(uint8_t *data, uint8_t length) {
    uint8_t *const cmd = &data[0];
    const uint8_t  id  = data[2];
    uint8_t *const p   = &data[3];
    (void)length;

    if (dev == NULL) {
        *cmd = VIA_UNHANDLED;
        return;
    }
    last_host = timer_read32();
    if (*cmd == VIA_GET) {
        switch (id) {
            case LYRICS_CMD_INFO:
                info(p);
                return;
            case LYRICS_CMD_STATUS:
                status(p);
                return;
        }
    } else if (*cmd == VIA_SET) {
        switch (id) {
            case LYRICS_CMD_VIEW:
                set_view(p);
                return;
            case LYRICS_CMD_SONG:
                line_count = get16(p);
                forget_lines();
                return;
            case LYRICS_CMD_BEGIN:
                p[0] = begin(p);
                return;
            case LYRICS_CMD_DATA:
                data_chunk(p);
                return;
            case LYRICS_CMD_CLOCK:
                set_clock(p);
                return;
        }
    } else if (*cmd == VIA_SAVE) {
        return; // nothing is stored
    }
    *cmd = VIA_UNHANDLED;
}

// ---------------------------------------------------------------------------------- public

void lyrics_init(painter_device_t device, painter_font_handle_t f) {
    dev    = device;
    font   = f;
    width  = qp_get_width(dev);
    height = qp_get_height(dev);
    if (width > MAX_WIDTH) {
        width = MAX_WIDTH;
    }

    line_x     = MARGIN;
    line_w     = (width - 2 * MARGIN) & ~3;
    line_h     = LYRICS_LINE_BYTES * 4 / line_w;
    line_h     = line_h > LINE_H_MAX ? LINE_H_MAX : line_h;
    line_bytes = line_w / 4 * line_h;
    bar_x0     = 2 * MARGIN;
    bar_x1     = width - 2 * MARGIN - 1;
    bar_y      = TITLE_H + ARTIST_H + 4;
    foot_h     = font != NULL ? font->line_height : 0;
    foot_y     = height - foot_h - 2;

    // The three lines share what is left, with equal gaps around them.
    const int16_t top  = bar_y + BAR_H + 4;
    const int16_t room = (int16_t)foot_y - 4 - top - 3 * line_h;
    const int16_t gap  = room > 0 ? room / 4 : 0;
    for (uint8_t r = 0; r < REGIONS; r++) {
        line_y[r] = top + gap + r * (line_h + gap);
    }
}

bool lyrics_active(void) {
    return view;
}

bool lyrics_keep_awake(void) {
    return view && clk.playing;
}

void lyrics_render(const ui_screen_t *screen) {
    if (!view) {
        return;
    }
    if (timer_elapsed32(last_host) > LYRICS_HOST_TIMEOUT) {
        leave_view();
        send_event(LYRICS_EVENT_VIEW, 0);
        return;
    }

    const uint32_t now = clock_now();
    int8_t         want[REGIONS];
    pick_lines(now, want);

    // One line area per pass keeps the keyboard responsive; the current line goes first.
    static const uint8_t order[REGIONS] = {REGION_CUR, REGION_PREV, REGION_NEXT};
    for (uint8_t k = 0; k < REGIONS; k++) {
        const uint8_t r   = order[k];
        const int8_t  s   = want[r];
        const uint8_t gen = s == NO_SLOT ? 0 : slots[s].gen;
        if (shown[r].slot != s || (s != NO_SLOT && shown[r].gen != gen)) {
            draw_region(r, s);
            shown[r].slot = s;
            shown[r].gen  = gen;
            break;
        }
    }
    request_lines();
    draw_footer(now, screen);
    draw_bar(now, screen->accent);
}

#else // no screen or no raw HID: the view never opens

void lyrics_init(painter_device_t device, painter_font_handle_t f) {}
void lyrics_via_command(uint8_t *data, uint8_t length) {
    data[0] = 0xFF;
}
bool lyrics_active(void) {
    return false;
}
bool lyrics_keep_awake(void) {
    return false;
}
void lyrics_render(const ui_screen_t *screen) {}

#endif
