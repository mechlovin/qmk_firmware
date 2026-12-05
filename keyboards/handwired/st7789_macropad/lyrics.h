// Copyright 2026 handwired
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Lyric view. A host (the Mechlovin configurator's Display tab) sends a song's lines as 2-bit
// bitmaps over VIA custom values, plus the playback clock. The keyboard shows the previous,
// current and next line and moves on by itself when its clock reaches a line's time, so the
// timing does not depend on the browser's timers. It holds up to LYRICS_SLOTS lines and asks
// the host for the ones coming up.
//
// ---------------------------------------------------------------------------------- protocol
// VIA custom value commands on channel LYRICS_VIA_CHANNEL, 32-byte reports, numbers big-endian:
//   request  [0x07 set | 0x08 get, channel, command, payload...]
//   reply    the request echoed; replies carry their data from byte 3. A command the keyboard
//            does not know is echoed with byte 0 = 0xFF (VIA's id_unhandled).
//
//   get 0x01 INFO   -> [3] protocol version  [4..5] screen width  [6..7] screen height
//                      [8] bits per pixel (2)  [9] encodings (bit 0 raw, bit 1 PackBits)
//                      [10] lines held at most  [11..12] line width  [13] line height
//                      [14..15] header width  [16] title height  [17] artist height
//                      [18] data bytes per DATA report  [19] view (0 knob screen, 1 lyrics)
//                      [20] top of the first line area  [21] distance between line areas
//   set 0x02 VIEW   [3] view (0 knob screen, 1 lyrics)  [4..5] current line colour
//                   [6..7] other lines colour (RGB565). Entering the view clears the screen.
//                   reply [3] the view now shown
//   set 0x03 SONG   [3..4] number of lines. Forgets every line held: send it for each song
//                   and after a seek, then the lines around the position (previous, current,
//                   next). The keyboard asks for the rest.
//   set 0x04 BEGIN  [3] target (0 line, 1 title, 2 artist)  [4..5] line index
//                   [6..9] time the line starts (ms)  [10] encoding (0 raw, 1 PackBits)
//                   [11..12] encoded length  [13..14] text colour (RGB565, title and artist)
//                   reply [3] status. Lines are kept for later; title and artist are drawn
//                   as they arrive and need the lyric view.
//   set 0x05 DATA   [3..4] offset into the encoded bytes  [5..31] up to 27 encoded bytes
//                   reply [3..4] the offset, [5] status: LYRICS_OK while more is expected,
//                   LYRICS_DONE after the last byte. Any error ends the transfer.
//   set 0x06 CLOCK  [3..6] position (ms)  [7..10] duration (ms, 0 unknown)
//                   [11..12] playback rate (1000 = normal)  [13] playing
//   get 0x07 STATUS -> [3] view  [4..7] position (ms)  [8..9] current line (0xFFFF none)
//                      [10..11] line last asked for  [12..13] bytes held  [14] lines held
//                      [15..] their indices, 2 bytes each
//
// A bitmap is width x height pixels, row by row, 4 pixels per byte with the leftmost in the
// top two bits. 0 is the background, 3 the text colour, 1 and 2 are in between. Lines are
// line width x line height, the title and artist header width x their height (INFO).
// PackBits: a header byte n, then n + 1 literal bytes (n < 128) or the next byte repeated
// 257 - n times (n > 128); 128 is skipped.
//
// The keyboard reports on its own, outside any request:
//   [LYRICS_EVENT_REPORT, 0x01, line index (2 bytes)]  NEED_LINE: send this line
//   [LYRICS_EVENT_REPORT, 0x02, view]                  VIEW: the keyboard left the view itself
// It leaves the lyric view after LYRICS_HOST_TIMEOUT ms without a command on the channel, so
// a host sends CLOCK every few seconds, playing or not.

#include <stdbool.h>
#include <stdint.h>
#include "qp.h"
#include "ui.h"

#ifndef LYRICS_VIA_CHANNEL
#    define LYRICS_VIA_CHANNEL 0x20
#endif
#ifndef LYRICS_HOST_TIMEOUT
#    define LYRICS_HOST_TIMEOUT 15000
#endif
// Largest line bitmap: 232 x 48 pixels at 2 bits. The line height follows from it.
#ifndef LYRICS_LINE_BYTES
#    define LYRICS_LINE_BYTES 2784
#endif
#ifndef LYRICS_SLOTS
#    define LYRICS_SLOTS 8
#endif
#define LYRICS_PROTOCOL_VERSION 1
#define LYRICS_EVENT_REPORT 0x17 // first byte of the keyboard's own reports (VIA uses 0x01..0x16)
#define LYRICS_DATA_BYTES 27

enum lyrics_command {
    LYRICS_CMD_INFO   = 0x01,
    LYRICS_CMD_VIEW   = 0x02,
    LYRICS_CMD_SONG   = 0x03,
    LYRICS_CMD_BEGIN  = 0x04,
    LYRICS_CMD_DATA   = 0x05,
    LYRICS_CMD_CLOCK  = 0x06,
    LYRICS_CMD_STATUS = 0x07,
};

enum lyrics_target {
    LYRICS_TARGET_LINE   = 0,
    LYRICS_TARGET_TITLE  = 1,
    LYRICS_TARGET_ARTIST = 2,
};

enum lyrics_encoding {
    LYRICS_ENC_RAW      = 0,
    LYRICS_ENC_PACKBITS = 1,
};

enum lyrics_status {
    LYRICS_OK          = 0x00,
    LYRICS_DONE        = 0x01,
    LYRICS_ERR_VIEW    = 0x81, // title or artist sent outside the lyric view
    LYRICS_ERR_ARGS    = 0x82, // bad target, encoding, size or line index
    LYRICS_ERR_OFFSET  = 0x83, // DATA without BEGIN, or not at the next offset
    LYRICS_ERR_DECODE  = 0x84, // the bytes decode to more or fewer pixels than the bitmap has
    LYRICS_ERR_NO_SONG = 0x85, // a line before SONG
    LYRICS_ERR_NO_ROOM = 0x86, // no room without dropping a line that is needed sooner
};

enum lyrics_event {
    LYRICS_EVENT_NEED_LINE = 0x01,
    LYRICS_EVENT_VIEW      = 0x02,
};

// Lays the view out for the device's size and rotation. Call once the display is up.
void lyrics_init(painter_device_t device, painter_font_handle_t font);

// Handles a VIA custom value report on LYRICS_VIA_CHANNEL, in place (VIA echoes it).
void lyrics_via_command(uint8_t *data, uint8_t length);

// True while the lyric view owns the screen.
bool lyrics_active(void);

// True while a song plays in the lyric view: the screen should stay on.
bool lyrics_keep_awake(void);

// Draws what changed. `screen` is the active layer, named in the bottom left.
void lyrics_render(const ui_screen_t *screen);
