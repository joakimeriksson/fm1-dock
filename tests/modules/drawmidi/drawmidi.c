/* SPDX-License-Identifier: GPL-3.0-only */
/* DRAWMIDI: a test module (tests/midi_in_test.py) that draws all of the screen again and again, a strip at a time,
 * and keeps every message it gets: in which draw() (0: outside one), and what the host must never do counted in bad[].
 * CC 20: its render gets slower than real time, so the host stops it, in the middle of a draw(). CC 21: it draws from
 * midi() (the host has all drawn again). CC 22: its next draw() takes d2 * 10 ms with no screen in it. */
#include "hb_module.h"
#ifndef DM_FLAGS                                /* (tests/midi_in_test.py builds it with others too) */
#define DM_FLAGS HB_F_DRAW_MIDI
#endif

static const hb_host_t *H;
uint32_t dm_n, dm_log[2048], dm_draws, dm_full, dm_bad[4], dm_order;
static volatile uint32_t in_midi, in_draw, burn, last_ms, hold, released;
static uint32_t shown;

static void render(int32_t *out, uint32_t n)
{
    uint32_t t0 = H->ticks();
    (void)out; (void)n;
    last_ms = H->ms();
    if (in_midi) dm_order++;                    /* (a render within midi(): it is interrupted, as every module is) */
    while (burn && H->ticks() - t0 < 3u * 139296u / 2u)
        ;
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (in_midi) dm_bad[0]++;                   /* called within itself */
    if (released) dm_bad[1]++;                  /* called after release() */
    if (burn && H->ms() - last_ms > 40u) dm_bad[2]++;   /* called after the host stopped its render */
    in_midi = 1;
    if (dm_n < 2048u)
        dm_log[dm_n++] = (in_draw ? dm_draws & 255u : 0u) << 24 | st << 16 | d1 << 8 | d2;
    if (in_draw && ((st & 0xF0u) == 0xC0u || ((st & 0xF0u) == 0xB0u && (d1 == 0u || d1 == 32u)))) dm_bad[3]++;   /* a program change, a bank select within a draw() */
    if (st == 0xB0u && d1 == 20u) burn = 1;
    if (st == 0xB0u && d1 == 21u) { H->fill(0, 0, 40, 40, 0xFFFFu); shown = dm_full; }
    if (st == 0xB0u && d1 == 22u) hold = d2 * 10u;
    in_midi = 0;
}
static void draw(uint32_t full)
{
    uint32_t y, t = H->ms();
    if (++dm_draws % 256u == 0) dm_draws++;     /* (0 is "outside") */
    dm_full += full != 0;
    in_draw = 1;
    if (hold) {
        while (H->ms() - t < hold)
            ;
        hold = 0;
    }
    for (y = 0; y < 240u; y += 24u)
        H->fill(0, (int32_t)y, 240, 24, (uint16_t)(dm_draws * 0x1111u));
    in_draw = 0;
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | ch, key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | ch, num, val); }
static void ui(uint32_t ev, int32_t arg) { (void)ev; (void)arg; }
static void release(void) { released = 1; }
static int init(const hb_host_t *h) { H = h; released = burn = 0; return 0; }

HB_DESC = {HB_ABI, "DRAWMIDI", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | DM_FLAGS, midi};
