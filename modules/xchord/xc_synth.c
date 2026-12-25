/* SPDX-License-Identifier: GPL-3.0-only */
/* FM1-xchord's preview sound (xc_synth.h). Integers only (the dock's rule: no 64-bit division, none here at all
 * in the sample loop); the envelopes step every 16 frames. */
#include "xc_synth.h"
#include "xchord.h"                    /* XC_SND_* */

#define SY_FULL (1u << 24)                /* an envelope's top, Q24 */
#define SY_BLK 16u                        /* frames an envelope step */
#define SY_KNEE 16384                     /* the soft limiter's knee: -6 dBFS (Q15) */
#define SYN_BARRIER() __asm__ volatile("" ::: "memory")
enum { SY_ON = 1, SY_OFF, SY_ALL, SY_SOUND };

/* the phase increments of MIDI notes 120..131 at 44.1 kHz (2^32 a cycle); lower octaves shift them down */
static const uint32_t SY_INC[12] = {815363807u, 863847862u, 915214929u, 969636441u, 1027294024u, 1088380105u,
                                 1153098554u, 1221665363u, 1294309365u, 1371273005u, 1452813141u, 1539201906u};

/* per sound: attack step (Q24 a block), decay and release (Q16 a block: 1 - e^(-16 / (tau fs))), sustain, gain */
typedef struct { uint32_t att; uint16_t kdec, krel; uint32_t sus; int32_t gain; uint16_t kf; } sy_patch_t;
static const sy_patch_t SY_PATCH[XC_NSND] = {
    {0, 0, 0, 0, 0, 0},
    /* (the gains: a triad at velocity 127 peaks near -6 dBFS, 0.4.1; more voices go into the soft limiter) */
    {6086972u, 15, 198, 0, 5700, 68},          /* EPIANO: 1 ms, decay 1.6 s, release 0.12 s; index 0.35 s */
    {6086972u, 108, 395, 0, 4500, 264},        /* DUBSTAB: 1 ms, decay 0.22 s, release 0.06 s; cutoff 0.09 s */
    {8696u, 0, 26, SY_FULL, 9500, 0},          /* PAD: 0.7 s, held, release 0.9 s */
};

void xc_syn_init(xc_synth_t *s)
{
    uint8_t *p = (uint8_t *)s;
    uint32_t i;
    for (i = 0; i < sizeof *s; i++)
        p[i] = 0;
}

static void sy_post(xc_synth_t *s, uint32_t ev)
{
    uint32_t w = s->qw;
    if (w - s->qr >= XC_SYN_QN)
        return;                        /* (full: the ISR has not run for ~60 notes) */
    s->q[w % XC_SYN_QN] = ev;
    SYN_BARRIER();
    s->qw = w + 1u;
}

void xc_syn_post(xc_synth_t *s, uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t t = st & 0xF0u;
    if (t == 0x90u && d2)
        sy_post(s, SY_ON << 24 | (d1 & 127u) << 8 | (d2 & 127u));
    else if (t == 0x80u || t == 0x90u)
        sy_post(s, SY_OFF << 24 | (d1 & 127u) << 8);
    else if (t == 0xB0u && (d1 == 123u || d1 == 120u))
        sy_post(s, SY_ALL << 24);
}

void xc_syn_sound(xc_synth_t *s, uint32_t sound) { sy_post(s, SY_SOUND << 24 | (sound < XC_NSND ? sound : 0u)); }

uint32_t xc_syn_active(const xc_synth_t *s)
{
    uint32_t i, n = 0;
    for (i = 0; i < XC_SYN_VOICES; i++)
        n += s->v[i].stage != 0u;
    return n;
}

static void sy_note_on(xc_synth_t *s, uint32_t note, uint32_t vel)
{
    xc_svoice_t *v = 0;
    uint32_t i, inc;
    for (i = 0; i < XC_SYN_VOICES && !v; i++)
        if (s->v[i].stage && s->v[i].note == note)
            v = &s->v[i];              /* the same note again: that voice, from where it is (no click) */
    if (!v) {
        for (i = 0; i < XC_SYN_VOICES && !v; i++)
            if (!s->v[i].stage)
                v = &s->v[i];
        if (!v) {                      /* steal: the oldest released, else the oldest */
            uint32_t best = 0;
            int rel = s->v[0].stage == 3u;
            for (i = 1; i < XC_SYN_VOICES; i++) {
                int r = s->v[i].stage == 3u;
                if ((r && !rel) || (r == rel && s->v[i].age < s->v[best].age)) {
                    best = i;
                    rel = r;
                }
            }
            v = &s->v[best];
        }
        v->env = 0;
        v->a = v->b = 0;
        v->ph0 = 0;
        v->ph1 = s->sound == XC_SND_PAD ? 0x5A000000u : 0u;
    }
    inc = SY_INC[note % 12u] >> (10u - note / 12u);
    v->note = (uint8_t)note;
    v->gate = 1;
    v->stage = 1;
    v->age = ++s->age;
    v->vg = SY_PATCH[s->sound].gain * (int32_t)(24u + vel) / 151;
    if (s->sound == XC_SND_EPIANO) {
        v->inc0 = v->inc1 = inc;
        v->fenv = (SY_FULL / 127u) * (14u + vel * 3u / 4u);    /* the FM index: 0.35 .. 2.6 rad, harder brighter */
    } else if (s->sound == XC_SND_DUBSTAB) {
        v->inc0 = inc;
        v->inc1 = inc + (inc >> 9);    /* +3.4 cents */
        v->fenv = (SY_FULL / 167u) * (40u + vel);
    } else {
        v->inc0 = inc + (inc >> 8);    /* +-6.8 cents */
        v->inc1 = inc - (inc >> 8);
    }
}

static void sy_take_events(xc_synth_t *s)
{
    uint32_t r = s->qr, i;
    while (r != s->qw) {
        uint32_t ev;
        SYN_BARRIER();
        ev = s->q[r % XC_SYN_QN];
        r++;
        switch (ev >> 24) {
        case SY_ON:
            if (s->sound)
                sy_note_on(s, ev >> 8 & 127u, ev & 127u);
            break;
        case SY_OFF:
            for (i = 0; i < XC_SYN_VOICES; i++)
                if (s->v[i].gate && s->v[i].note == (ev >> 8 & 127u)) {
                    s->v[i].gate = 0;
                    s->v[i].stage = 3;
                }
            break;
        case SY_ALL:
            for (i = 0; i < XC_SYN_VOICES; i++)
                if (s->v[i].stage) {
                    s->v[i].gate = 0;
                    s->v[i].stage = 3;
                }
            break;
        case SY_SOUND:
            for (i = 0; i < XC_SYN_VOICES; i++)
                s->v[i].stage = 0;
            for (i = 0; i < XC_SYN_ECHO; i++)
                s->echo[i] = 0;
            s->elp = 0;
            s->sound = ev & 3u;
            break;
        default:
            break;
        }
    }
    s->qr = r;
}

static int32_t sy_sin(uint32_t ph)               /* a sine from two parabolas, Q15 (~3 % third harmonic: warmth) */
{
    int32_t x = (int32_t)ph >> 16, ax = x < 0 ? -x : x;
    return (x * (32767 - ax)) >> 13;
}
static int32_t sy_clamp(int32_t v, int32_t m) { return v > m ? m : v < -m ? -m : v; }

/* one voice's block: its envelope steps once, then m frames into mix */
static void sy_voice_block(xc_synth_t *s, xc_svoice_t *v, int32_t *mix, uint32_t m)
{
    const sy_patch_t *p = &SY_PATCH[s->sound];
    uint32_t i;
    int32_t g;
    if (v->stage == 1u) {
        v->env += p->att;
        if (v->env >= SY_FULL) {
            v->env = SY_FULL;
            v->stage = 2;
        }
    } else if (v->stage == 2u) {
        if (v->env > p->sus)
            v->env -= ((v->env >> 8) * p->kdec) >> 8;
    } else {
        v->env -= ((v->env >> 8) * p->krel) >> 8;
    }
    if (v->stage >= 2u && v->env < (1u << 13)) {  /* -66 dB: done */
        v->stage = 0;
        v->gate = 0;
        return;
    }
    v->fenv -= ((v->fenv >> 8) * p->kf) >> 8;
    g = (int32_t)(((v->env >> 9) * (uint32_t)v->vg) >> 15);
    if (s->sound == XC_SND_EPIANO) {
        int32_t fi = (int32_t)(v->fenv >> 8);
        for (i = 0; i < m; i++) {
            int32_t md = sy_sin(v->ph1);
            mix[i] += (sy_sin(v->ph0 + (uint32_t)(md * fi)) * g) >> 15;
            v->ph0 += v->inc0;
            v->ph1 += v->inc1;
        }
    } else if (s->sound == XC_SND_DUBSTAB) {
        int32_t f = 700 + (int32_t)(((v->fenv >> 12) * 13000u) >> 12), lo = v->a, bp = v->b;
        for (i = 0; i < m; i++) {
            int32_t in = (((int32_t)(v->ph0 >> 16) - 32768) + ((int32_t)(v->ph1 >> 16) - 32768)) >> 1, hi;
            lo += (f * bp) >> 15;
            lo = sy_clamp(lo, 65535);
            hi = sy_clamp(in - lo - ((19660 * bp) >> 15), 65535);   /* damping 0.6 */
            bp = sy_clamp(bp + ((f * hi) >> 15), 65535);
            mix[i] += (lo * g) >> 15;
            v->ph0 += v->inc0;
            v->ph1 += v->inc1;
        }
        v->a = lo;
        v->b = bp;
    } else {
        int32_t a = v->a, b = v->b;
        for (i = 0; i < m; i++) {
            int32_t in = (((int32_t)(v->ph0 >> 16) - 32768) + ((int32_t)(v->ph1 >> 16) - 32768)) >> 1;
            a += ((in - a) * 5150) >> 15;  /* ~1.2 kHz, twice */
            b += ((a - b) * 5150) >> 15;
            mix[i] += (b * g) >> 15;
            v->ph0 += v->inc0;
            v->ph1 += v->inc1;
        }
        v->a = a;
        v->b = b;
    }
}

void xc_syn_render(xc_synth_t *s, int32_t *out, uint32_t n)
{
    uint32_t f, i, k;
    sy_take_events(s);
    if (!s->sound)
        return;
    for (f = 0; f < n; f += SY_BLK) {
        int32_t mix[SY_BLK];
        uint32_t m = n - f < SY_BLK ? n - f : SY_BLK;
        for (i = 0; i < m; i++)
            mix[i] = 0;
        for (k = 0; k < XC_SYN_VOICES; k++)
            if (s->v[k].stage)
                sy_voice_block(s, &s->v[k], mix, m);
        if (s->sound == XC_SND_DUBSTAB) {  /* the echo: 250 ms, fed back through a low-pass */
            for (i = 0; i < m; i++) {
                int32_t d = s->echo[s->epos];
                s->elp += ((d - s->elp) * 13600) >> 15;
                s->echo[s->epos] = (int16_t)sy_clamp(((mix[i] * 19660) >> 15) + ((s->elp * 13763) >> 15), 32767);
                if (++s->epos == XC_SYN_ECHO)
                    s->epos = 0;
                mix[i] += (d * 11469) >> 15;
            }
        }
        for (i = 0; i < m; i++) {      /* the soft limiter: straight to -6 dBFS, then bent towards full scale */
            int32_t v = mix[i], d = (v < 0 ? -v : v) - SY_KNEE;
            if (d > 0) {
                d = d > 131072 ? 131072 : d;
                d = SY_KNEE + (int32_t)((uint32_t)d * (32767u - SY_KNEE) / ((uint32_t)d + 32767u - SY_KNEE));
                v = v < 0 ? -d : d;
            }
            out[2u * (f + i)] += v;
            out[2u * (f + i) + 1u] += v;
        }
    }
}
