/* SPDX-License-Identifier: GPL-3.0-only */
/* BIG SCREEN (hb_module.h "BIG SCREEN", firmware/dock/hb_mirror.h): the FM-1's screen on a computer or phone, as
 * Big Screen version 2 over USB-MIDI SysEx, to the viewers that speak it (pfkellogg/fm1-mirror, its Android one,
 * fm1buddy).
 *
 * The protocol and its pixel code are David Konsumer's (konsumer/foma, bigscreen/README.md and bigscreen.h, MIT:
 * "Copyright (c) 2026 David Konsumer", its notice in LICENSING.md); the run and colour-cache encoding below follows
 * bigscreen.h's bs__run and bs__msg_v2. What differs is where the pixels come from: bigscreen.h reads a framebuffer
 * the device keeps, fm1-dock has none (the panel's 112.5 KiB do not fit), so each rectangle is encoded as it is
 * drawn (the host's lcd_blit / lcd_fill), while its pixels are still in RAM, and sent at once.
 *
 *   viewer -> FM-1  F0 7D 42 53 00 <ver> <flags> F7     hello (every ~1 s); flags 1: all of the screen again
 *   FM-1 -> viewer  F0 7D 42 53 01 02 <w14> <h14> 00 F7 INFO, to each hello: 240 x 240 RGB565
 *                   F0 7D 42 53 02 <x14 y14 w14 h14> <pixel code> F7   a rectangle, row by row
 *                   F0 7D 42 53 03 F7                   SYNC: a frame is complete (each main loop that drew)
 * (14: two bytes, the low 7 bits first.) Pixel code, from each RECT's start (cache 64 zeros, last colour 0):
 * 00iiiiii cache[i]; 010nnnnn the last colour n+1 times; 0110nnnn b the last colour (n<<7|b)+33 times; 011100hh b1 b2
 * a colour (hh<<14|b1<<7|b2), into cache[hash]. Nothing goes out unless a viewer said hello in the last 3 s. */
#include <stdint.h>
#include "hb_module.h"
#include "hb_mirror.h"

#define W 240u
#define H 240u
#define MSG 128u                                /* a message's most bytes, F0 .. F7 (an FM-1's USB queue is 192) */
#define TIMEOUT 3000u                           /* ms after the last hello: nobody looks */

static const hb_mirror_host_t *host;
static volatile uint8_t mode, info_owed, all_owed;
static uint8_t unsynced;
static volatile uint32_t heard;
static uint32_t sent_n;
static uint8_t msg[MSG];

static uint32_t hash(uint32_t c) { return ((c >> 11) * 3u + ((c >> 5) & 63u) * 5u + (c & 31u) * 7u) & 63u; }

static uint32_t put14(uint8_t *m, uint32_t k, uint32_t v)
{
    m[k] = (uint8_t)(v & 127u);
    m[k + 1] = (uint8_t)(v >> 7 & 127u);
    return k + 2u;
}

static void out(const uint8_t *m, uint32_t n)
{
    if (host->send(m, n) < 0) {                 /* unplugged, or nobody reads it: until the next hello */
        mode = 0;
        return;
    }
    sent_n += n;
}

static void info_out(void)
{
    uint8_t m[12];                              /* F0 7D 42 53 01 02 w14 h14 fmt F7 */
    uint32_t k = 6;
    info_owed = 0;
    m[0] = 0xF0; m[1] = 0x7D; m[2] = 0x42; m[3] = 0x53; m[4] = 1; m[5] = 2;
    k = put14(m, k, W);
    k = put14(m, k, H);
    m[k++] = 0;                                 /* RGB565 */
    m[k++] = 0xF7;
    out(m, k);
}

/* the bytes a run of n takes (bs__run's) */
static uint32_t run_len(uint32_t n)
{
    uint32_t q = n / 2080u, r = n % 2080u;
    return 2u * q + (r > 32u ? 2u : r ? 1u : 0u);
}
static uint32_t run_out(uint8_t *m, uint32_t k, uint32_t run)
{
    while (run > 32u) {                         /* 0110nnnn b: 33..2080 */
        uint32_t r = run > 2080u ? 2080u : run, c = r - 33u;
        m[k++] = (uint8_t)(0x60u | c >> 7);
        m[k++] = (uint8_t)(c & 127u);
        run -= r;
    }
    if (run)                                    /* 010nnnnn: 1..32 */
        m[k++] = (uint8_t)(0x40u | (run - 1u));
    return k;
}

static void rect_head(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    msg[0] = 0xF0; msg[1] = 0x7D; msg[2] = 0x42; msg[3] = 0x53; msg[4] = 2;
    put14(msg, put14(msg, put14(msg, put14(msg, 5, x), y), w), h);
}

/* w x h at (x, y): from s (byte-swapped, as the panel takes them), or all c (s 0). Whole rows to a message while
 * they fit; a row that does not fit alone goes in parts (rectangles one row high) */
static void rect_out(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *s, uint32_t col)
{
    uint32_t r = 0, i0 = 0;                     /* the next message starts at row r, pixel i0 */
    if (info_owed)
        info_out();
    while (r < h && mode) {
        uint16_t cache[64];
        uint32_t k = 13, prev = 0, run = 0, rows = 0, rr = r, i = i0, k0 = 13, run0 = 0, cut = 0;
        for (k0 = 0; k0 < 64u; k0++)
            cache[k0] = 0;
        for (; rr < h; rr++, i = 0) {
            const uint16_t *row = s ? s + rr * w : 0;
            k0 = k;
            run0 = run;
            for (; i < w; i++) {
                uint32_t c = row ? (uint16_t)(row[i] >> 8 | row[i] << 8) : col, j, need;
                if (c == prev) {
                    if (k + run_len(run + 1u) + 1u > MSG) { cut = 1; break; }
                    run++;
                    continue;
                }
                j = hash(c);
                need = cache[j] == c ? 1u : 3u;
                if (k + run_len(run) + need + 1u > MSG) { cut = 1; break; }
                k = run_out(msg, k, run);
                run = 0;
                if (need == 1u) {
                    msg[k++] = (uint8_t)j;      /* 00iiiiii */
                } else {
                    cache[j] = (uint16_t)c;
                    msg[k++] = (uint8_t)(0x70u | c >> 14);   /* 011100hh, then 7 + 7 bits */
                    msg[k++] = (uint8_t)(c >> 7 & 127u);
                    msg[k++] = (uint8_t)(c & 127u);
                }
                prev = c;
            }
            if (cut)
                break;
            rows++;
            if (i0)                             /* (began inside a row: that row's rest only) */
                break;
        }
        if (cut && rows) {                      /* the row that did not fit starts the next message */
            k = k0;
            run = run0;
            rect_head(x, y + r, w, rows);
            r += rows;
            i0 = 0;
        } else if (cut) {                       /* a part of row rr: i0 .. i */
            rect_head(x + i0, y + rr, i - i0, 1);
            r = rr;
            i0 = i;
        } else {
            rect_head(x + i0, y + r, i0 ? w - i0 : w, i0 ? 1u : rows);
            r += i0 ? 1u : rows;
            i0 = 0;
        }
        k = run_out(msg, k, run);
        msg[k++] = 0xF7;
        out(msg, k);
        unsynced = 1;
    }
}

static void mi_px(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    if (mode && w && h && x < W && y < H && x + w <= W && y + h <= H)
        rect_out(x, y, w, h, px, 0);
}

static void mi_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t c)
{
    if (mode && w && h && x < W && y < H)
        rect_out(x, y, x + w > W ? W - x : w, y + h > H ? H - y : h, 0, c & 0xFFFFu);
}

static int mi_sysex(const uint8_t *p, uint32_t n)
{
    if (n < 4u || p[0] != 0x7Du || p[1] != 0x42u || p[2] != 0x53u)
        return 0;                               /* (version 1's F0 7D 46 53: not answered; its viewers ask for 2 too) */
    if (p[3] == 0) {                            /* hello: 00 <ver> <flags> */
        if (mode != MI_S_V2 || (n >= 6u && (p[5] & 1u)))
            all_owed = 1;
        mode = MI_S_V2;
        info_owed = 1;
        heard = host->ms();
    }
    return 1;
}

static void mi_poll(void)
{
    if (mode && host->ms() - heard > TIMEOUT)
        mode = 0;
    if (!mode)
        return;
    if (info_owed)
        info_out();
    if (all_owed && mode) {
        all_owed = 0;
        host->redraw();
    }
    if (unsynced && mode) {
        static const uint8_t sync[6] = {0xF0, 0x7D, 0x42, 0x53, 3, 0xF7};
        unsynced = 0;
        out(sync, sizeof sync);
    }
}

static void mi_init(const hb_mirror_host_t *h)
{
    host = h;
    mode = info_owed = all_owed = unsynced = 0;
    sent_n = 0;
}

static uint32_t mi_state(void) { return mode; }
static uint32_t mi_sent(void) { return sent_n; }

HB_MIRROR = {
    HB_MI_MAGIC, HB_MI_ABI, mi_init, mi_sysex, mi_px, mi_fill, mi_poll, mi_state, mi_sent,
};
