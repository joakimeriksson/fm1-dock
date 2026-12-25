/* SPDX-License-Identifier: GPL-3.0-only */
/* KLINGKLANG's shared integer DSP: the blocks every instrument of the pack is built from. Header only, every
 * function inline, so a module's render calls nothing out of its own section (JieLi's clang 4 keeps a plain
 * static out of a function in another section).
 *
 * Integers only (fm1-dock's RULES): signals Q20 (1.0 = 1 << 20), phases 32-bit, coefficients Q30, pitch in MIDI
 * notes Q16. No 64-bit division. The exp2 table, the tanh, the PolyBLEP and the analog envelope are the ARP 2600
 * module's (fm1-dock modules/arp2600/arp_engine.c), the same author's. */
#ifndef KK_DSP_H
#define KK_DSP_H
#include <stdint.h>

#define KK_SR 44100
#define KK_IN static inline __attribute__((always_inline))
#define Q20 (1 << 20)
#define Q16 65536
#define Q30 (1 << 30)
#define KK_MUL(a, b, sh) ((int32_t)(((int64_t)(a) * (b)) >> (sh)))

static const uint32_t KK_EXP2_T[65] = {        /* 2^(i / 64), Q16 */
    65536u, 66250u, 66971u, 67700u, 68438u, 69183u, 69936u, 70698u, 71468u, 72246u,
    73032u, 73828u, 74632u, 75444u, 76266u, 77096u, 77936u, 78785u, 79642u, 80510u,
    81386u, 82273u, 83169u, 84074u, 84990u, 85915u, 86851u, 87796u, 88752u, 89719u,
    90696u, 91684u, 92682u, 93691u, 94711u, 95743u, 96785u, 97839u, 98905u, 99982u,
    101070u, 102171u, 103283u, 104408u, 105545u, 106694u, 107856u, 109031u, 110218u, 111418u,
    112631u, 113858u, 115098u, 116351u, 117618u, 118899u, 120194u, 121502u, 122825u, 124163u,
    125515u, 126882u, 128263u, 129660u, 131072u,
};
/* 2^(y / 65536) in Q16, for y in -30 .. +14 octaves */
KK_IN int32_t kk_exp2(int32_t y)
{
    int32_t ip = y >> 16;
    uint32_t f = (uint32_t)y & 0xFFFFu, i = f >> 10, fr = f & 1023u;
    uint32_t v = KK_EXP2_T[i] + (uint32_t)(((uint64_t)(KK_EXP2_T[i + 1] - KK_EXP2_T[i]) * fr) >> 10);
    if (ip >= 14) return 0x7FFFFFFF;
    return ip >= 0 ? (int32_t)(v << ip) : ip < -30 ? 0 : (int32_t)(v >> -ip);
}
/* a soft clip on Q20: x (27 + x^2) / (27 + 9 x^2), +-1 past +-3 */
KK_IN int32_t kk_tanh(int32_t x_q20)
{
    int32_t x = x_q20 >> 5, x2, den;
    int64_t num;
    if (x <= -3 * 32768) return -Q20;
    if (x >= 3 * 32768) return Q20;
    x2 = (int32_t)(((int64_t)x * x) >> 15);
    num = (int64_t)x * ((27 << 15) + x2);
    den = (27 << 15) + 9 * x2;
    return ((int32_t)(num >> 8) / (den >> 8)) * 32;
}
/* a one-pole's coefficient for a time constant of ms_q16 milliseconds: 1 - e^(-1 / (t fs)), Q30 */
KK_IN int32_t kk_k_of_ms(int32_t ms_q16)
{
    uint32_t samples = (((uint32_t)ms_q16 >> 8) * 441u / 10u) >> 8;
    int32_t x;
    if (samples < 2u) return Q30;
    if (samples > 94548u)                       /* (past ~2.1 s the exponent below is 0, the time forever: a contour's
                                                 * 96..100 never moved; here 1 - e^(-1/N) ~ 1/N) */
        return (int32_t)((uint32_t)Q30 / samples);
    x = (int32_t)(94548u / samples);
    return Q30 - (kk_exp2(-x) << 14);
}
/* a time knob 0..100 to ms Q16: 1 ms .. 10 s, exponential */
KK_IN int32_t kk_ms_of(uint32_t p) { return kk_exp2((int32_t)p * 8710); }
/* Hz Q16 of a MIDI note Q16 */
KK_IN int32_t kk_hz(int32_t note_q16) { return KK_MUL(kk_exp2((note_q16 - 69 * Q16) / 12), 440 * Q16, 16); }
/* a phase increment of Hz Q16 */
KK_IN uint32_t kk_inc(int32_t hz_q16) { return (uint32_t)(((uint64_t)(uint32_t)hz_q16 * 97391u) >> 16); }
KK_IN uint32_t kk_inc_note(int32_t note_q16) { return kk_inc(kk_hz(note_q16)); }

/* ---- the oscillators: PolyBLEP saw and pulse, a folded triangle */
KK_IN int32_t kk_blep(uint32_t t, uint32_t dt)
{
    if (t < dt) {
        int32_t x = (int32_t)(t / (dt >> 15 ? dt >> 15 : 1u));
        if (x > 32767) x = 32767;
        return (x * 2 - ((x * x) >> 15) - 32768) * 32;
    }
    if (t > ~dt) {
        int32_t x = (int32_t)((~t) / (dt >> 15 ? dt >> 15 : 1u));
        if (x > 32767) x = 32767;
        x = -x;
        return (((x * x) >> 15) + x * 2 + 32768) * 32;
    }
    return 0;
}
KK_IN int32_t kk_saw(uint32_t ph, uint32_t inc) { return (int32_t)(ph >> 11) - Q20 - kk_blep(ph, inc); }
KK_IN int32_t kk_pulse(uint32_t ph, uint32_t inc, uint32_t pw)
{
    int32_t p = ph < pw ? Q20 : -Q20;
    return p + kk_blep(ph, inc) - kk_blep(ph - pw, inc);
}
KK_IN int32_t kk_tri(uint32_t ph)
{
    int32_t s = (int32_t)(ph >> 11) - Q20;
    return ((s < 0 ? -s : s) << 1) - Q20;
}
/* a sine from a parabola, refined (~0.1 %): Q20 */
KK_IN int32_t kk_sin(uint32_t ph)
{
    int32_t x = (int32_t)ph >> 16, ax = x < 0 ? -x : x, y, ay;
    y = (x * (32768 - ax)) >> 13;
    ay = y < 0 ? -y : y;
    y += ((((y * ay) >> 15) - y) * 7373) >> 15;
    return y * 32;
}
KK_IN uint32_t kk_rand(uint32_t *seed) { *seed = *seed * 1664525u + 1013904223u; return *seed; }
KK_IN int32_t kk_noise(uint32_t *seed) { return (int32_t)(kk_rand(seed) >> 11) - Q20; }

/* ---- the analog ADSR: an attack aimed past the top, exponential decay and release */
typedef struct { int32_t level, ka, kd, kr, sus; uint8_t stage; } kk_env_t;
KK_IN void kk_env_set(kk_env_t *e, uint32_t a, uint32_t d, uint32_t s, uint32_t r)
{
    e->ka = kk_k_of_ms(kk_ms_of(a) / 3);
    e->kd = kk_k_of_ms(kk_ms_of(d) / 3);
    e->kr = kk_k_of_ms(kk_ms_of(r) / 3);
    e->sus = (int32_t)(s > 100u ? 100u : s) * (Q30 / 100);
}
KK_IN void kk_env_gate(kk_env_t *e, uint32_t on) { if (on) e->stage = 1; else if (e->stage && e->stage != 4) e->stage = 4; }
KK_IN int32_t kk_env_run(kk_env_t *e)
{
    switch (e->stage) {
    case 1:
        e->level += KK_MUL((int32_t)(Q30 * 1.25) - e->level, e->ka, 30);
        if (e->level >= Q30) { e->level = Q30; e->stage = 2; }
        break;
    case 2:
        e->level += KK_MUL(e->sus - e->level, e->kd, 30);
        if (e->level - e->sus < 1024) e->stage = 3;
        break;
    case 3: e->level = e->sus; break;
    case 4:
        e->level -= KK_MUL(e->level, e->kr, 30);
        if (e->level < 256) { e->level = 0; e->stage = 0; }
        break;
    default: break;
    }
    return e->level;
}

/* ---- the Moog ladder: four one-poles, the feedback to the first, a soft clip at the input, twice a sample */
typedef struct { int32_t s1, s2, s3, s4, g; } kk_ladder_t;
/* the coefficient for a cutoff in notes Q16: g = 1 - e^(-2 pi fc / (2 fs)), capped */
KK_IN void kk_ladder_tune(kk_ladder_t *f, int32_t cut_note)
{
    int32_t hz = kk_hz(cut_note > 136 * Q16 ? 136 * Q16 : cut_note < 10 * Q16 ? 10 * Q16 : cut_note);
    int32_t xq = KK_MUL(hz, 441413, 32);
    f->g = Q30 - (kk_exp2(-xq) << 14);
    if (f->g > (int32_t)(Q30 * 0.92)) f->g = (int32_t)(Q30 * 0.92);
}
/* k_res Q16: 0 .. ~4.2 (self-oscillation near 4) */
KK_IN int32_t kk_ladder_run(kk_ladder_t *f, int32_t x, int32_t k_res)
{
    int32_t g = f->g, h, fb;
    for (h = 0; h < 2; h++) {
        fb = kk_tanh(x - KK_MUL(f->s4, k_res, 16));
        f->s1 += KK_MUL(fb - f->s1, g, 30);
        f->s2 += KK_MUL(f->s1 - f->s2, g, 30);
        f->s3 += KK_MUL(f->s2 - f->s3, g, 30);
        f->s4 += KK_MUL(f->s3 - f->s4, g, 30);
    }
    return f->s4;
}

/* ---- a state-variable filter (Chamberlin, twice a sample): bandpass / lowpass / highpass, Q20 state.
 * f_q30 = 2 sin(pi fc / (2 fs)) for the doubled rate; damp_q16 = 1 / Q */
typedef struct { int32_t lp, bp; } kk_svf_t;
KK_IN int32_t kk_svf_f(int32_t note_q16)        /* ~ 2 pi fc / (2 fs) for fc well under fs / 4, Q30 */
{
    int32_t hz = kk_hz(note_q16);               /* Q16 */
    /* 2 pi / 88200 = 7.1238e-5 a Hz, = 76491 in Q30; hz is Q16 */
    int32_t f = (int32_t)(((int64_t)hz * 76491) >> 16);
    return f > (int32_t)(Q30 * 0.9) ? (int32_t)(Q30 * 0.9) : f;
}
KK_IN void kk_svf_run(kk_svf_t *s, int32_t x, int32_t f, int32_t damp_q16)
{
    int32_t h;
    for (h = 0; h < 2; h++) {
        int32_t hp = x - s->lp - KK_MUL(s->bp, damp_q16, 16);
        s->bp += KK_MUL(hp, f, 30);
        s->lp += KK_MUL(s->bp, f, 30);
    }
}

/* ---- a DC blocker, a one-pole low-pass */
typedef struct { int32_t x, y; } kk_dc_t;
KK_IN int32_t kk_dc_run(kk_dc_t *d, int32_t s)
{
    int32_t b = s - d->x + KK_MUL(d->y, 1071644672, 30);
    d->x = s; d->y = b;
    return b;
}
KK_IN int32_t kk_lp1(int32_t *y, int32_t x, int32_t k_q30) { *y += KK_MUL(x - *y, k_q30, 30); return *y; }

/* Q20 to the host's Q15, with the output stage's round peaks */
KK_IN int32_t kk_out(int32_t s_q20) { int32_t s = kk_tanh(s_q20) >> 5; return s > 32767 ? 32767 : s < -32767 ? -32767 : s; }

#endif
