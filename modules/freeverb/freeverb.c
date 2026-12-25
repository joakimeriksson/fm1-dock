/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Jeremy-MW */
/* FREEVERB for the FM-1 Dock: Jezar's public-domain Freeverb (8 parallel damped feedback combs into 4 series
 * allpasses, per channel), as an integer effect for the Dock's 24 KiB effect RAM.
 *
 * What differs from the desktop Freeverb, and why:
 *   - The reverb runs at 22.05 kHz (the input is low-passed and decimated, the wet output interpolated back up):
 *     the original's delay lines would not fit in 24 KiB as 16-bit samples at 44.1 kHz. Delay times, and so
 *     the decay, are the original's.
 *   - 7 combs a channel, not 8 (the 8th would not fit). The right channel's lines are 23 samples (at 44.1 kHz)
 *     longer than the left's, Freeverb's stereo spread, and the input is the mono sum.
 *   - Feedback and damping round toward zero, so the tail dies away to true silence instead of sitting on a
 *     rounding dead band; the room at its limit (FREEZE) still holds exactly.
 *   - ROOM past 100 is FREEZE: the input is shut and the feedback is 100 %, so the tail is held for ever.
 * MIX 0 returns the input bit for bit. Silence in is silence out. */
#include "hb_module.h"

#define NC 7u
#define NA 4u
#define SPREAD 12u /* the right channel's longer lines, at the half rate */

static const uint16_t COMB[NC] = {558, 594, 638, 678, 711, 745, 778};
static const uint16_t ALLP[NA] = {278, 220, 170, 112};
#define COMB_SUM (558 + 594 + 638 + 678 + 711 + 745 + 778)
#define ALLP_SUM (278 + 220 + 170 + 112)

#define POOL_L (COMB_SUM + ALLP_SUM)
#define POOL_R (COMB_SUM + NC * SPREAD + ALLP_SUM + NA * SPREAD)

#define IN_GAIN 2048 /* Q15: 1/16 of the mono input into the combs (headroom for the 16-bit lines) */
/* Q12 wet gain at MIX 100 for ROOM 0, 25, 50, 75, 100: measured (steady pink noise, mean of 8 runs) so the wet is
 * 1.3 dB above the dry's RMS; a bigger room is louder by itself (about 1.0x to 1.4x at equal gain), so its gain is lower */
static const int16_t WET_K[5] = {3808, 3317, 2666, 1832, 1431};

typedef struct {
    int32_t fb, d1, d2, wet1, wet2, dry, gate; /* Q15 Q15 Q15 Q12 Q12 Q15, gate: 0 = input shut */
} coef_t;

static int16_t pool[2][POOL_R]; /* [0] uses POOL_L of it: the left lines, then the right's */
static uint16_t cpos[2][NC], apos[2][NA], clen[2][NC], alen[2][NA], cbase[2][NC], abase[2][NA];
static int32_t fstore[2][NC];
static int32_t x0, x1, x2, x3, x4, yl0, yr0, yl1, yr1;
static uint32_t odd;
static coef_t c, next;
static volatile uint32_t is_new;
static int32_t val[4];

static inline int32_t tz15(int32_t v) { return (v + ((v >> 31) & 32767)) >> 15; } /* >> 15 toward zero */
static inline int32_t sat(int32_t v) { return v > 32767 ? 32767 : v < -32767 ? -32767 : v; }

static int init(void)
{
    uint32_t ch, i, o;
    for (ch = 0; ch < 2u; ch++) {
        uint32_t sp = ch ? SPREAD : 0u;
        for (o = 0, i = 0; i < NC; i++) {
            clen[ch][i] = (uint16_t)(COMB[i] + sp);
            cbase[ch][i] = (uint16_t)o;
            o += clen[ch][i];
        }
        for (i = 0; i < NA; i++) {
            alen[ch][i] = (uint16_t)(ALLP[i] + sp);
            abase[ch][i] = (uint16_t)o;
            o += alen[ch][i];
        }
    }
    return 0;
}

static void set(uint32_t k, int32_t v)
{
    coef_t *n = &next;
    int32_t room, wet, w;
    if (k < 4u) val[k] = v;
    room = val[0];
    if (room > 100) { /* FREEZE */
        n->fb = 32768;
        n->d1 = 0;
        n->d2 = 32768;
        n->gate = 0;
    } else {
        n->fb = 22938 + room * 9175 / 100; /* 0.70 + 0.28 * room */
        n->d1 = val[1] * 131;              /* 0.4 * damp */
        n->d2 = 32768 - n->d1;
        n->gate = 1;
    }
    {
        int32_t r = room > 100 ? 100 : room, seg = r / 25, f = r - seg * 25;
        wet = seg == 4 ? WET_K[4] : WET_K[seg] + (WET_K[seg + 1] - WET_K[seg]) * f / 25;
        wet = wet * val[3] / 100; /* Q12 */
    }
    w = val[2];                                /* width 0..100 */
    n->wet1 = wet * (100 + w) / 200;           /* wet * (width / 2 + 0.5) */
    n->wet2 = wet * (100 - w) / 200;           /* wet * (1 - width) / 2 */
    n->dry = 32768 - val[3] * 32768 / 100;
    __asm__ volatile("" ::: "memory");
    is_new = 1; /* flag last */
}

/* one step of the reverb for one channel: the mono input in, the wet sample out */
static inline int32_t step(uint32_t ch, int32_t in, const coef_t *cf)
{
    int16_t *p = pool[ch];
    int32_t sum = 0, a;
    uint32_t i;
    for (i = 0; i < NC; i++) {
        uint32_t pos = cpos[ch][i];
        int32_t out = p[cbase[ch][i] + pos], fs = fstore[ch][i];
        fs = tz15(out * cf->d2 + fs * cf->d1);
        fstore[ch][i] = fs;
        p[cbase[ch][i] + pos] = (int16_t)sat(in + tz15(fs * cf->fb));
        if (++pos == clen[ch][i]) pos = 0;
        cpos[ch][i] = (uint16_t)pos;
        sum += out;
    }
    a = sat(sum);
    for (i = 0; i < NA; i++) {
        uint32_t pos = apos[ch][i];
        int32_t b = p[abase[ch][i] + pos], y = b - a;
        p[abase[ch][i] + pos] = (int16_t)sat(a + ((b + (int32_t)((uint32_t)b >> 31)) >> 1)); /* b / 2 toward zero */
        if (++pos == alen[ch][i]) pos = 0;
        apos[ch][i] = (uint16_t)pos;
        a = sat(y);
    }
    return a;
}

static void run(int32_t *lr, uint32_t n)
{
    uint32_t i;
    int32_t m0 = x0, m1 = x1, m2 = x2, m3 = x3, m4 = x4;
    int32_t al0 = yl0, ar0 = yr0, al1 = yl1, ar1 = yr1;
    uint32_t od = odd;
    if (is_new) {
        c = next;
        is_new = 0;
    }
    for (i = 0; i < n; i++) {
        int32_t l = lr[2 * i], r = lr[2 * i + 1], wl, wr, in;
        m4 = m3; m3 = m2; m2 = m1; m1 = m0;
        m0 = (l + r) >> 1;
        if (od) { /* 1, 4, 6, 4, 1 / 16 low-pass, then every other sample */
            in = c.gate ? ((m0 + 4 * m1 + 6 * m2 + 4 * m3 + m4 + 8) >> 4) * IN_GAIN >> 15 : 0;
            al0 = al1; ar0 = ar1;
            al1 = step(0, in, &c);
            ar1 = step(1, in, &c);
            wl = (al0 + al1) >> 1;
            wr = (ar0 + ar1) >> 1;
        } else {
            wl = al1;
            wr = ar1;
        }
        od ^= 1u;
        /* fm1-dock (take.py): not clamped, the host clamps after MASTER (a module's sum can be over 32767 before
         * it); the dry part in 64 bits, so an input past 65535 does not wrap */
        lr[2 * i] = (int32_t)(((int64_t)l * c.dry) >> 15) + ((wl * c.wet1 + wr * c.wet2 + 2048) >> 12);
        lr[2 * i + 1] = (int32_t)(((int64_t)r * c.dry) >> 15) + ((wr * c.wet1 + wl * c.wet2 + 2048) >> 12);
    }
    x0 = m0; x1 = m1; x2 = m2; x3 = m3; x4 = m4;
    yl0 = al0; yr0 = ar0; yl1 = al1; yr1 = ar1;
    odd = od;
}

static void put(char *o, uint32_t v, const char *unit)
{
    char t[6];
    uint32_t n = 0;
    do t[n++] = (char)('0' + v % 10u); while ((v /= 10u) != 0u);
    while (n) *o++ = t[--n];
    while (*unit) *o++ = *unit++;
    *o = 0;
}
static void show(uint32_t k, int32_t v, char *out)
{
    if (k == 0 && v > 100) {
        const char *s = "FREEZE";
        while (*s) *out++ = *s++;
        *out = 0;
    } else {
        put(out, (uint32_t)v, " %");
    }
}

static const hb_fx_param_t PARAMS[] = {
    {"ROOM", "%", 0, 101, 50, 1}, {"DAMP", "%", 0, 100, 50, 1}, {"WIDTH", "%", 0, 100, 100, 1}, {"MIX", "%", 0, 100, 30, 1}};
HB_FX = {HB_FX_ABI, "FREEVERB", 4, PARAMS, init, set, run, 0, show};
