/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA's SPACE (va_space.h): the shared delay and reverb, at half the rate. */
#include "va_space.h"
#include "va_math.h"

#define Q 16000.0f                              /* the lines keep the sound x 16000 as int16: +-2 before they clip */
#define HR 22050.0f

const char vs_div_name[VS_NDIV][6] = {"1/32", "1/16T", "1/16", "1/8T", "1/16.", "1/8", "1/4T", "1/8.", "1/4"};
static const float DIV16[VS_NDIV] = {0.5f, 0.6666667f, 1.0f, 1.3333333f, 1.5f, 2.0f, 2.6666667f, 3.0f, 4.0f};
/* the reverb's lines: 27..63 ms, primes (no common echo), the first two with room for the sweep past them; the
 * all-passes 5..15 ms */
static const uint16_t RLEN[8] = {601, 691, 797, 887, 997, 1103, 1217, 1373};       /* (7666, + 2 x 14) */
#define SWEEP 12.0f                             /* the moving lines' sweep, half-rate samples (0.5 ms) */
#define SWEEP_ROOM 14
static const uint16_t ROFS[8] = {0, 615, 1320, 2117, 3004, 4001, 5104, 6321};
static const uint16_t ALEN[4] = {113, 173, 271, 379};
static const uint16_t AOFS[4] = {0, 113, 286, 557};                                 /* (936) */
_Static_assert(6321 + 1373 == VS_RLINE && 557 + 379 == VS_ALINE, "the lines' room");
#define SLEEP_BLOCKS 32u                        /* silent in and out this many blocks running: asleep */

static int16_t q16(float x)
{
    x *= Q;
    return (int16_t)(x > 32767.0f ? 32767 : x < -32767.0f ? -32767 : (int)x);   /* (towards 0: no limit cycles) */
}

void va_space_init(va_space_t *s)
{
    __builtin_memset(s, 0, sizeof *s);
    s->idle = 1;
    s->lfo_c = 1.0f;
    va_space_set(s, 7, 40, 80, 100, 80, 50, 100, 120.0f, 0);
}

static int div_len(int div, float bpm) { return (int)(DIV16[div] * 15.0f / (bpm < 40.0f ? 40.0f : bpm) * HR + 0.5f); }
int va_space_div(int div, float bpm)
{
    static const uint8_t HALF[VS_NDIV] = {0, 0, 0, 1, 2, 2, 3, 4, 5};   /* (1/16. has no half here; it always fits) */
    div = div < 0 ? 0 : div >= VS_NDIV ? VS_NDIV - 1 : div;
    while (div > 2 && 2 * div_len(div, bpm) >= VS_DLINE) div = HALF[div];
    return div;
}

void va_space_set(va_space_t *s, int div, int fdbk, int tone, int dlevel, int size, int damp, int rlevel, float bpm, int lag)
{
    int t = div_len(va_space_div(div, bpm), bpm);
    s->lag = lag / 2;
    s->dt = t <= s->lag ? s->lag + 1 : t;
    s->fb = (float)fdbk * (0.95f / 127.0f);
    float fc = 800.0f * va_exp2((float)tone * (3.64f / 127.0f));          /* TONE: 800 Hz .. 10 kHz */
    s->tlp = 1.0f - va_exp(-6.2831853f * fc / HR);
    s->thp = 1.0f - va_exp(-6.2831853f * 150.0f / HR);
    s->dlev = (float)dlevel * (1.0f / 127.0f);
    float t60 = 0.35f * va_exp2((float)size * (4.2f / 127.0f));             /* SIZE: a decay of 0.35 .. 6.4 s */
    for (int i = 0; i < 8; i++) s->rg[i] = va_exp2(-9.9657843f * (float)RLEN[i] / (t60 * HR)) * 0.35355339f;
    s->damp = (float)damp * (0.75f / 127.0f);
    s->rlev = (float)rlevel * (1.0f / 127.0f);
}

int va_space_awake(const va_space_t *s) { return !s->idle; }

/* one half-rate step: the delay's input d and the reverb's r; out: the left and right */
static void step(va_space_t *s, float d, float r, float *ol, float *or_)
{
    /* the delay: one line, two taps (T on the left, 2T on the right), 2T fed back through its tone: ping-pong */
    uint32_t w = s->dw, T = (uint32_t)s->dt, lag = (uint32_t)s->lag;
#define BACK(k) (w >= (k) ? w - (k) : w + VS_DLINE - (k))
    float t1 = (float)s->dl[BACK(T - lag)] * (1.0f / Q);
    float t2 = (float)s->dl[BACK(2u * T - lag)] * (1.0f / Q);
    s->lp += ((float)s->dl[BACK(2u * T)] * (1.0f / Q) - s->lp) * s->tlp;
    s->hp += (s->lp - s->hp) * s->thp;
    s->dl[w] = q16(d + (s->lp - s->hp) * s->fb);
    s->dw = w + 1u < VS_DLINE ? w + 1u : 0u;
    float el = t1 * s->dlev, er = t2 * s->dlev;
    /* the reverb: its input high-passed (no bass in the room), with the echoes a little, smeared by four all-passes */
    float x = r + (el + er) * 0.25f;
    s->hx += (x - s->hx) * 0.082f;              /* (two one-pole high-passes at ~300 Hz: no kick in the room) */
    x -= s->hx;
    s->hx2 += (x - s->hx2) * 0.082f;
    x = (x - s->hx2) * 0.5f;
    for (int a = 0; a < 4; a++) {
        uint32_t i = s->ai[a];
        int16_t *p = &s->ap[AOFS[a] + i];
        float b = (float)*p * (1.0f / Q), v = x - b * 0.62f;
        *p = q16(v);
        x = b + v * 0.62f;
        s->ai[a] = (uint16_t)(i + 1u < ALEN[a] ? i + 1u : 0u);
    }
    /* the network: every line read (two of them where the sweep is), damped, then all of them mixed into each */
    float y[8];
    float w0 = s->lfo_s, w1 = s->lfo_c;
    s->lfo_s = w0 + w1 * 1.7e-4f;               /* (0.6 Hz; the new sine in the cosine's step keeps the circle) */
    s->lfo_c = w1 - s->lfo_s * 1.7e-4f;
    for (int l = 0; l < 8; l++) {
        const int16_t *q = &s->rl[ROFS[l]];
        uint32_t i = s->ri[l];
        float v;
        if (l < 2) {
            uint32_t len = RLEN[l] + SWEEP_ROOM;
            float d = (l ? w1 : w0) * (SWEEP * 0.5f) + SWEEP * 0.5f + 1.0f;   /* (so far short of the line's end) */
            uint32_t di = (uint32_t)d, j = i + di, k;
            float f = d - (float)di;
            if (j >= len) j -= len;
            k = j + 1u < len ? j + 1u : 0u;
            v = ((float)q[j] + ((float)q[k] - (float)q[j]) * f) * (1.0f / Q);
        } else {
            v = (float)q[i] * (1.0f / Q);
        }
        s->rf[l] = v + (s->rf[l] - v) * s->damp;
        y[l] = s->rf[l];
    }
    float outl = y[0] - y[2] + y[4] - y[6] + 0.6f * (y[1] - y[5]), outr = y[1] - y[3] + y[5] - y[7] + 0.6f * (y[2] - y[4]);
    for (int l = 0; l < 8; l++) y[l] *= s->rg[l];
    for (int h = 1; h < 8; h <<= 1)
        for (int l = 0; l < 8; l++) if (!(l & h)) { float a = y[l], b = y[l + h]; y[l] = a + b; y[l + h] = a - b; }
    for (int l = 0; l < 8; l++) {
        uint32_t i = s->ri[l], len = RLEN[l] + (l < 2 ? SWEEP_ROOM : 0);
        s->rl[ROFS[l] + i] = q16(y[l] + (l & 1 ? -x : x));
        s->ri[l] = (uint16_t)(i + 1u < len ? i + 1u : 0u);
    }
    *ol = el + outl * s->rlev * 0.73f;
    *or_ = er + outr * s->rlev * 0.73f;
}

/* the half-band filter (11 taps: 1/2 in the middle, these at the odd places, 0 at the even ones): what lies half way
 * between h[2] and h[3] */
static inline float between(const float *h) { return (h[2] + h[3]) * 0.6035f + (h[1] + h[4]) * -0.1295f + (h[0] + h[5]) * 0.0260f; }
static inline void push(float *h, int n, float x) { for (int k = 0; k + 1 < n; k++) h[k] = h[k + 1]; h[n - 1] = x; }

void va_space_run(va_space_t *s, const float *dsend, const float *rsend, float *L, float *R, int n)
{
    float in = 0.0f, pk = 0.0f;
    for (int i = 0; i < n; i++) { float a = dsend[i], b = rsend[i]; in += a * a + b * b; }
    if (s->idle) {
        if (in == 0.0f) return;
        s->idle = 0;                            /* (its lines were cleared when it fell asleep) */
        s->quiet = 0;
    }
    /* half the rate: an even and an odd frame in, a step on what the filter makes of them, two frames out */
    for (int i = 0; i < n; i++) {
        if (!s->ph) {
            push(s->ed, 3, dsend[i]); push(s->er, 3, rsend[i]);
            L[i] += s->wl[2]; R[i] += s->wr[2];
        } else {
            float ol, or_;
            L[i] += between(s->wl); R[i] += between(s->wr);
            push(s->od, 6, dsend[i]); push(s->or_, 6, rsend[i]);
            step(s, 0.5f * (s->ed[0] + between(s->od)), 0.5f * (s->er[0] + between(s->or_)), &ol, &or_);
            push(s->wl, 6, ol); push(s->wr, 6, or_);
            float a = va_abs(ol) + va_abs(or_);
            if (a > pk) pk = a;
        }
        s->ph ^= 1;
    }
    /* asleep: nothing in, and its sound below -60 dB, SLEEP_BLOCKS blocks running (the lines cleared: no old tail when
     * it wakes; the int16 lines' last steps would otherwise hum on at a step or two) */
    if (in == 0.0f && pk < 1e-3f) {
        if (++s->quiet >= (int)SLEEP_BLOCKS + (4 * s->dt) / 256 + 1) {   /* (and longer than an echo's round trip) */
            __builtin_memset(s, 0, __builtin_offsetof(va_space_t, dt));
            s->idle = 1;
        }
    } else {
        s->quiet = 0;
    }
}

/* (here, not in varia_module.c: that one is built small, this file fast) */
void va_bus_mix(const va_bus_t *b, float *restrict l, float *restrict r, float *restrict d, float *restrict s, int n)
{
    const float *al = b->al, *ar = b->ar, *bl = b->bl, *br = b->br, *du = b->duck;
    float gl = b->gl, gr = b->gr, ds = b->ds * 0.5f, rs = b->rs * 0.5f, dd = b->dd;
    for (int i = 0; i < n; i++) {
        float x = al[i], y = ar[i];
        if (bl) { x += bl[i]; y += br[i]; }
        if (du) { float g = 1.0f - dd * du[i]; x *= g; y *= g; }
        x *= gl; y *= gr;
        float m = x + y;
        l[i] += x; r[i] += y;
        d[i] += m * ds; s[i] += m * rs;
    }
}
