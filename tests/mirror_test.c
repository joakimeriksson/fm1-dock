/* SPDX-License-Identifier: GPL-3.0-only */
/* BIG SCREEN's encoder (modules/mirror/mirror.c) against Big Screen's own viewer (tests/ext/bigscreen/bigscreen.h,
 * konsumer/foma 885100f, MIT): rectangles drawn as the host draws them (byte-swapped strips, fills), each message the
 * add-on sends decoded by bs_view_sysex, the viewer's picture compared with what was drawn, pixel by pixel.
 * Run: cc -std=c99 -Wall -O1 -Ifirmware/dock -Itests/ext/bigscreen -o mt tests/mirror_test.c && ./mt */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BS_NO_DEVICE
#define BIGSCREEN_IMPLEMENTATION
#include "bigscreen.h"

#include "../modules/mirror/mirror.c"

static uint16_t truth[240 * 240], seen[240 * 240];
static bs_view view;
static uint32_t now_ms, n_msgs, n_bytes, n_sync, n_info, longest, bad, redraws, refuse_send;
static uint8_t redraw_asked;

static int t_send(const uint8_t *p, uint32_t n)
{
    bs_rect r;
    uint32_t i;
    if (refuse_send)
        return -1;
    if (n > 128u || p[0] != 0xF0 || p[n - 1] != 0xF7) { printf("  bad frame: %u B\n", n); bad++; }
    for (i = 1; i + 1 < n; i++)
        if (p[i] & 0x80u) { printf("  a data byte with bit 7 at %u\n", i); bad++; break; }
    n_msgs++;
    n_bytes += n;
    if (n > longest) longest = n;
    switch (bs_view_sysex(&view, p, n, &r)) {
    case BS_FRAME: n_sync++; break;
    case BS_INFO: n_info++; if (view.w != 240 || view.h != 240) { printf("  INFO %dx%d\n", view.w, view.h); bad++; } break;
    case BS_DRAW: break;
    case BS_OK: break;
    default: printf("  not a Big Screen message\n"); bad++;
    }
    return 0;
}
static void t_redraw(void) { redraw_asked = 1; }
static uint32_t t_ms(void) { return now_ms; }
static const hb_mirror_host_t th = {t_send, t_redraw, t_ms};
static const hb_mirror_t *m = &hb_module;

static uint32_t rnd(void) { static uint32_t s = 12345; s = s * 1103515245u + 12345u; return s >> 8; }

static void blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)   /* px as numbers */
{
    static uint16_t sw[240 * 240];
    uint32_t i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) {
            uint16_t c = px[j * w + i];
            truth[(y + j) * 240 + x + i] = c;
            sw[j * w + i] = (uint16_t)(c >> 8 | c << 8);    /* (as lcd_blit gets them: the panel's byte order) */
        }
    m->px(x, y, w, h, sw);
}
static void fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c)
{
    uint32_t i, j;
    for (j = 0; j < h && y + j < 240; j++)
        for (i = 0; i < w && x + i < 240; i++)
            truth[(y + j) * 240 + x + i] = c;
    m->fill(x, y, w, h, c);
}

static void hello(uint32_t all)
{
    uint8_t p[6] = {0x7D, 0x42, 0x53, 0x00, 0x02, (uint8_t)all};   /* (as hb_sysex gets it: without F0, F7) */
    if (!m->sysex(p, 6)) { printf("  hello not taken\n"); bad++; }
}

static void redraw_all(void)                    /* what the host does when asked: all of it, as it last was */
{
    static uint16_t keep[240 * 240];
    memcpy(keep, truth, sizeof keep);
    fill(0, 0, 240, 240, 0);
    blit(0, 0, 240, 240, keep);
    redraws++;
}

static void loop(void)                          /* one main loop: what was asked drawn, then the add-on's poll */
{
    if (redraw_asked) { redraw_asked = 0; redraw_all(); }
    m->poll();
    now_ms += 10;
}

static uint32_t compare(const char *what)
{
    uint32_t i, d = 0;
    memcpy(seen, view.fb, sizeof seen);
    for (i = 0; i < 240u * 240u; i++)
        if (seen[i] != truth[i]) d++;
    printf("%-34s %s  (%u px differ)\n", what, d ? "FAIL" : "ok  ", d);
    if (d) bad++;
    return d;
}

static void shape(uint32_t kind, uint16_t *px, uint32_t w, uint32_t h)
{
    uint32_t i, j, c = rnd() & 0xFFFFu;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            px[j * w + i] = (uint16_t)(kind == 0 ? rnd() :                       /* noise: nothing repeats */
                            kind == 1 ? (i * 31u / w) << 11 | (j * 63u / h) << 5 :  /* a gradient */
                            kind == 2 ? ((i / 3 + j / 5) & 1 ? c : 0xFFFFu) :      /* text-like: two colours */
                            ((i ^ j) & 7) == 0 ? rnd() : c);                       /* mostly one colour */
}

int main(void)
{
    static uint16_t px[240 * 240];
    static uint16_t vfb[240 * 240];
    uint32_t t, k;
    bs_view_init(&view, vfb, 240, 240);
    m->init(&th);

    /* nobody looks: nothing goes out */
    shape(0, px, 240, 240);
    blit(0, 0, 240, 240, px);
    loop();
    printf("%-34s %s  (%u messages)\n", "no viewer: silent", n_msgs ? "FAIL" : "ok  ", n_msgs);
    if (n_msgs) bad++;

    /* a viewer: hello (all) -> INFO, the host draws it all again */
    hello(1);
    loop();
    loop();
    compare("hello: INFO, all of it redrawn");
    if (!n_info || !redraws) { printf("  info %u, redraws %u\n", n_info, redraws); bad++; }
    if (m->state() != MI_S_V2) { printf("  state %u\n", m->state()); bad++; }

    /* rectangles of every kind and size, as the host draws them */
    for (t = 0; t < 4000; t++) {
        uint32_t w = 1 + rnd() % 240, h = 1 + rnd() % (t % 7 == 0 ? 240 : 24), x = rnd() % (241 - w), y = rnd() % (241 - h);
        if (t % 5 == 0)
            fill(x, y, w, h, (uint16_t)rnd());
        else {
            shape(rnd() % 4, px, w, h);
            blit(x, y, w, h, px);
        }
        if (t % 9 == 0) loop();
        if (t % 50 == 0) hello(0);              /* (as a viewer's, about once a second) */
    }
    loop();
    compare("4000 rectangles: noise, text, fills");
    printf("  %u messages, %u B, the longest %u B, %u SYNC\n", n_msgs, n_bytes, longest, n_sync);
    if (longest > 128u || !n_sync) bad++;

    /* edges: one pixel, one row, a column, the corners */
    {
        uint16_t one = 0x1234;
        blit(239, 239, 1, 1, &one);
        shape(0, px, 240, 1); blit(0, 120, 240, 1, px);
        shape(0, px, 1, 240); blit(17, 0, 1, 240, px);
        fill(230, 0, 50, 50, 0xF800);           /* (past the edge: cut) */
        loop();
        compare("edges: a pixel, a row, a column");
    }

    /* a full screen of noise: rows in parts, every one */
    k = n_bytes;
    shape(0, px, 240, 240);
    blit(0, 0, 240, 240, px);
    loop();
    compare("a full screen of noise");
    printf("  %u B for 112.5 KiB of noise\n", n_bytes - k);
    k = n_bytes;
    fill(0, 0, 240, 240, 0);
    loop();
    printf("  %u B for a black screen\n", n_bytes - k);

    /* the viewer gone: 3 s after its last hello, nothing more */
    now_ms += 3100;
    loop();
    k = n_msgs;
    shape(1, px, 100, 100);
    blit(10, 10, 100, 100, px);
    loop();
    printf("%-34s %s\n", "3 s without a hello: silent", n_msgs != k || m->state() ? "FAIL" : "ok  ");
    if (n_msgs != k || m->state()) bad++;

    /* back: a hello without "all" from a new viewer is still all of it (it was not looking) */
    bs_view_init(&view, vfb, 240, 240);
    memset(vfb, 0, sizeof vfb);
    hello(0);
    loop();
    loop();
    compare("a viewer back: all of it again");

    /* the cable pulled: a send fails, the add-on stops until the next hello */
    refuse_send = 1;
    shape(2, px, 50, 50);
    blit(0, 0, 50, 50, px);
    k = m->state();
    refuse_send = 0;
    printf("%-34s %s\n", "a send fails: stopped", k ? "FAIL" : "ok  ");
    if (k) bad++;

    printf(bad ? "FAILED (%u)\n" : "all passed\n", bad);
    return bad != 0;
}
