/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA's MFX (va_mfx.h): one effect on a part's sound. The designs follow fm1-dock's EFFECT add-ons (modules/fx*: the
 * phaser's all-pass sweep, the drive's shaped lift with its tone, the crusher's rounding and hold) in VARIA's floats,
 * with a string-machine ensemble, a ring modulator, tremolo and auto-pan beside them. The LFOs and coefficients move
 * every CR frames (16, as the engine's control rate), the delays and gains ramp linearly in between. */
#include "va_mfx.h"
#include "va_math.h"
#include "va_engine.h"

const char *const va_mfx_name[VA_MFX_N] = {VA_MFX_NAMES};
const va_mfx_prm_t va_mfx_prm[VA_MFX_N][6] = VA_MFX_PARAMS;

#define CR 16
#define SR 44100.0f
#define MS (SR / 1000.0f)

float va_mfx_rate_hz(int v) { return 0.05f * va_exp2((float)v * (8.64385619f / 127.0f)); }
float va_mfx_phaser_hz(int v) { return 100.0f * va_exp2((float)v * (6.0f / 127.0f)); }
float va_mfx_chorus_ms(int v) { return 0.5f + (float)v * (14.5f / 127.0f); }
float va_mfx_flanger_ms(int v) { return 0.1f * va_exp2((float)v * (5.6f / 127.0f)); }
float va_mfx_ring_hz(int v) { return 20.0f * va_exp2((float)v * (8.0f / 127.0f)); }
float va_mfx_ring_ratio(int v) { return va_exp2((float)(v - 64) * (3.0f / 64.0f)); }

void va_mfx_defaults(int16_t *x, int type)
{
    for (int i = 0; i < VX_N; i++) x[i] = 0;
    if (type <= 0 || type >= VA_MFX_N) return;
    x[VX_MFX_TYPE] = (int16_t)type;
    for (int i = 0; i < 6; i++) x[VX_MFX_P1 + i] = va_mfx_prm[type][i].def;
}

int va_mfx_tail(int type)
{
    switch (type) {
    case MFX_PHASER: return 24;                 /* (its feedback rings ~0.1 s) */
    case MFX_CHORUS: case MFX_ENSEMBLE: return 6;   /* (the line: 23 ms) */
    case MFX_FLANGER: return 64;                /* (feedback 0.9 round a 10 ms line) */
    case MFX_CRUSH: case MFX_DRIVE: return 2;   /* (the tone's low-pass) */
    default: return 0;
    }
}

/* the waveshaper's curves, made once: SOFT tanh, TUBE tanh shifted (even harmonics; its DC taken out after), over
 * -4 .. 4 in 256 steps */
#define WS_N 256
static float ws[2][WS_N + 1];
static int ws_made;
static void ws_make(void)
{
    for (int i = 0; i <= WS_N; i++) {
        float u = -4.0f + 8.0f * (float)i / (float)WS_N;
        ws[0][i] = va_tanh(u);
        ws[1][i] = (va_tanh(u + 0.35f) - va_tanh(0.35f)) * 1.12f;
    }
    ws_made = 1;
}
static inline float shape(const float *t, float u)
{
    u = (u + 4.0f) * (float)(WS_N / 8);
    if (u <= 0.0f) return t[0];
    if (u >= (float)WS_N) return t[WS_N];
    int i = (int)u;
    float f = u - (float)i;
    return t[i] + (t[i + 1] - t[i]) * f;
}

static float onepole(float hz) { return 1.0f - va_exp(-VA_TAU * hz / SR); }   /* a one-pole low-pass's coefficient */
static float tone_hz(int v) { return 500.0f * va_exp2((float)v * (5.3f / 127.0f)); }   /* TONE: 500 Hz .. 20 kHz */

void va_mfx_reset(va_mfx_t *m)
{
    m->ph = m->ph2 = 0.0f;
    m->cnt = 0;
    m->cr = 1.0f; m->ci = 0.0f;
    m->wp = 0;
    for (int c = 0; c < 2; c++) {
        m->last[c] = m->lp[c] = m->dc[c] = m->dcx[c] = m->hold[c] = 0.0f;
        for (int s = 0; s < VA_MFX_STAGES; s++) m->z[c][s] = 0.0f;
    }
    if (m->type == MFX_CHORUS || m->type == MFX_ENSEMBLE || m->type == MFX_FLANGER)
        for (int i = 0; i < VA_MFX_LINE; i++) m->line[i] = 0;
}

void va_mfx_set(va_mfx_t *m, const int16_t *x)
{
    int t = x[VX_MFX_TYPE] > 0 && x[VX_MFX_TYPE] < VA_MFX_N ? x[VX_MFX_TYPE] : 0, newt = t != m->type;
    int16_t p[6];                               /* each in its range: a received or hand-made patch's are as they come
                                                 * (BITS -128 would be NaN, a negative DELAY reads behind the line) */
    for (int i = 0; i < VX_N; i++) m->x[i] = x[i];
    for (int i = 0; i < 6; i++) {
        int v = x[VX_MFX_P1 + i], lo = va_mfx_prm[t][i].lo, hi = va_mfx_prm[t][i].hi;
        p[i] = (int16_t)(v < lo ? lo : v > hi ? hi : v);   /* (m->x keeps the patch's own: render's compare) */
    }
    if (!ws_made) ws_make();
    m->type = t;
    m->sync = 0;
    switch (t) {
    case MFX_DRIVE:                             /* the lift 1x .. 45x, its loudness taken back by 1 / sqrt(lift) */
        m->g = va_exp2((float)p[0] * (5.5f / 127.0f));
        m->a = onepole(tone_hz(p[1]));
        m->lv = ((float)p[2] / 90.0f) * ((float)p[2] / 90.0f) / va_exp2((float)p[0] * (2.75f / 127.0f));
        m->shape = p[3];
        m->mix = (float)p[4] / 127.0f;
        break;
    case MFX_PHASER:
        m->sync = p[3];
        m->dm = (float)p[1] * (2.5f / 127.0f);  /* octaves either side */
        m->fb = (float)p[2] * (0.85f / 127.0f);
        m->d0 = va_mfx_phaser_hz(p[4]);
        m->mix = (float)p[5] / 127.0f;
        break;
    case MFX_CHORUS:                            /* a delay of DELAY + up to 6 ms of sweep; the sides WIDTH apart */
        m->sync = p[3];
        m->dm = (float)p[1] * (6.0f * MS / 127.0f);
        m->mix = (float)p[2] / 127.0f;
        m->d0 = va_mfx_chorus_ms(p[4]) * MS;
        m->w = (float)p[5] * (0.25f / 127.0f);
        break;
    case MFX_ENSEMBLE:                          /* three taps round 6 ms: a slow sweep and a fast shimmer, a third apart */
        m->dm = (float)p[1] * (2.4f * MS / 127.0f);
        m->mix = (float)p[2] / 127.0f;
        m->k = (float)p[3] * (0.35f * MS / 127.0f);
        m->w = (float)p[4] / 127.0f;
        m->inc2 = 6.3f / SR;
        m->a = onepole(7000.0f);
        break;
    case MFX_FLANGER:                           /* a side each: MANUAL + up to 5 ms, fed back */
        m->sync = p[3];
        m->dm = (float)p[1] * (5.0f * MS / 127.0f);
        m->fb = (float)p[2] * (0.9f / 63.0f);
        m->d0 = va_mfx_flanger_ms(p[4]) * MS;
        m->mix = (float)p[5] / 127.0f;
        break;
    case MFX_TREMOLO: case MFX_AUTOPAN:
        m->dm = (float)p[1] / 127.0f;
        m->shape = p[2];
        m->sync = p[3];
        break;
    case MFX_CRUSH:
        m->k = va_exp2((float)(p[0] - 1));      /* the steps either side of zero */
        m->n = p[1];
        m->mix = (float)p[2] / 127.0f;
        m->a = onepole(tone_hz(p[3]));
        break;
    case MFX_RINGMOD:
        m->mix = (float)p[1] / 127.0f;
        m->track = p[2];
        break;
    }
    if (t == MFX_PHASER || t == MFX_CHORUS || t == MFX_ENSEMBLE || t == MFX_FLANGER || t == MFX_TREMOLO || t == MFX_AUTOPAN)
        m->inc = va_mfx_rate_hz(p[0]) / SR;
    if (t == MFX_PHASER || t == MFX_CHORUS || t == MFX_ENSEMBLE || t == MFX_FLANGER) {   /* the sweeps: MIX by a sine law
                                                 * (half: both at 0.71, the level kept as the wet one decorrelates) */
        float q = m->mix * (VA_PI / 2.0f);
        m->dry = va_cos(q);
        m->mix = va_sin(q);
    }
    if (newt) va_mfx_reset(m);
}

/* the LFO shapes, at phase u (turns): -1 .. 1 */
static float lsin(float u) { return va_sin(VA_TAU * u); }
static float ltri(float u) { u -= va_floor(u); return u < 0.5f ? 4.0f * u - 1.0f : 3.0f - 4.0f * u; }
static float lfo_shape(int s, float u)
{
    u -= va_floor(u);
    switch (s) {
    case 1: return ltri(u);
    case 2: { float v = 3.0f * lsin(u); return v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v; }   /* a square, its edges soft */
    case 3: return 1.0f - 2.0f * u;                                                       /* a saw, falling */
    default: return lsin(u);
    }
}

/* the line: the sound / 2 as int16 (clipped at +-2), read d samples behind the write position wp (linear between) */
static inline int16_t put(float x)
{
    x *= 16383.5f;
    return (int16_t)(x > 32767.0f ? 32767.0f : x < -32767.0f ? -32767.0f : x);
}
static inline float tap(const int16_t *line, uint32_t mask, uint32_t wp, float d)
{
    uint32_t di = (uint32_t)d;                  /* (d > 0: the cast floors) */
    float f = d - (float)di;
    float a = (float)line[(wp - di) & mask], b = (float)line[(wp - di - 1u) & mask];
    return (a + (b - a) * f) * (1.0f / 16383.5f);
}

void va_mfx_run(va_mfx_t *m, float *L, float *R, int n, float note_hz)
{
    int i, j, c;
    float inc = m->sync ? va_unit_lfo_hz(0, 1, m->sync - 1) / SR : m->inc;   /* (SYNC: a note value at the tempo) */
    switch (m->type) {
    case MFX_DRIVE: {
        const float *t = ws[m->shape == 2 ? 1 : 0];
        float g = m->g, a = m->a, lv = m->lv, w = m->mix;
        for (i = 0; i < n; i++)
            for (c = 0; c < 2; c++) {
                float *s = c ? &R[i] : &L[i], x = *s, u = x * g, y;
                if (m->shape == 1) y = u > 0.8f ? 0.8f : u < -0.8f ? -0.8f : u;   /* HARD: clipped */
                else y = shape(t, u);
                if (m->shape == 2) { float d = y - m->dcx[c] + 0.995f * m->dc[c]; m->dcx[c] = y; m->dc[c] = d; y = d; }   /* (TUBE: no DC) */
                m->lp[c] += (y - m->lp[c]) * a;
                y = m->lp[c] * lv;
                *s = x + (y - x) * w;
            }
        break;
    }
    case MFX_PHASER:
        for (i = 0; i < n; i += CR) {
            int k = n - i < CR ? n - i : CR;
            for (c = 0; c < 2; c++) {           /* the corner swept in octaves by a triangle, the sides a quarter apart */
                float hz = m->d0 * va_exp2(m->dm * ltri(m->ph + (c ? 0.25f : 0.0f)));
                float tw = VA_PI * (hz > 16000.0f ? 16000.0f : hz) / SR;
                tw = va_sin(tw) / va_cos(tw);
                float a = (tw - 1.0f) / (tw + 1.0f), fb = m->fb, w = m->mix, dr = m->dry, *s = c ? R + i : L + i;
                float *z = m->z[c], last = m->last[c];
                for (j = 0; j < k; j++) {
                    float x = s[j], y = x + fb * last;
                    for (int st = 0; st < VA_MFX_STAGES; st++) { float o = a * y + z[st]; z[st] = y - a * o; y = o; }
                    last = y;
                    s[j] = x * dr + y * w;
                }
                m->last[c] = last;
            }
            m->ph += inc * (float)k;
            if (m->ph >= 1.0f) m->ph -= va_floor(m->ph);
        }
        break;
    case MFX_CHORUS: case MFX_ENSEMBLE: {
        const uint32_t mask = VA_MFX_LINE - 1u;
        int ens = m->type == MFX_ENSEMBLE;
        for (i = 0; i < n; i += CR) {
            int k = n - i < CR ? n - i : CR;
            float p0 = m->ph, p1 = m->ph + inc * (float)k, q0 = m->ph2, q1 = m->ph2 + m->inc2 * (float)k;
            float d[3][2];                      /* each tap's delay at the chunk's start and end */
            for (int e = 0; e < 2; e++) {
                float p = e ? p1 : p0, q = e ? q1 : q0;
                if (ens)
                    for (int tp = 0; tp < 3; tp++) {
                        float o = (float)tp * (1.0f / 3.0f);
                        d[tp][e] = 6.0f * MS + m->dm * 0.5f * (1.0f + lsin(p + o)) + m->k * lsin(q + o);
                    }
                else {
                    d[0][e] = m->d0 + m->dm * 0.5f * (1.0f + lsin(p));
                    d[1][e] = m->d0 + m->dm * 0.5f * (1.0f + lsin(p + m->w));
                }
            }
            float inv = 1.0f / (float)k, w = m->mix, dr = m->dry, sp = m->w;
            for (j = 0; j < k; j++) {
                float f = (float)j * inv, l = L[i + j], r = R[i + j];
                m->line[m->wp & mask] = put(0.5f * (l + r));
                float t0 = tap(m->line, mask, m->wp, d[0][0] + (d[0][1] - d[0][0]) * f);
                float t1 = tap(m->line, mask, m->wp, d[1][0] + (d[1][1] - d[1][0]) * f);
                float wl, wr;
                if (ens) {                      /* the taps L, centre, R as SPREAD has them; a BBD's dull top */
                    float t2 = tap(m->line, mask, m->wp, d[2][0] + (d[2][1] - d[2][0]) * f);
                    wl = (t0 * (1.0f + sp) + t1 + t2 * (1.0f - sp)) * (1.0f / 3.0f);
                    wr = (t2 * (1.0f + sp) + t1 + t0 * (1.0f - sp)) * (1.0f / 3.0f);
                    m->lp[0] += (wl - m->lp[0]) * m->a; wl = m->lp[0];
                    m->lp[1] += (wr - m->lp[1]) * m->a; wr = m->lp[1];
                } else { wl = t0; wr = t1; }
                m->wp++;
                L[i + j] = l * dr + wl * w;
                R[i + j] = r * dr + wr * w;
            }
            m->ph = p1 - va_floor(p1);
            m->ph2 = q1 - va_floor(q1);
        }
        break;
    }
    case MFX_FLANGER: {                         /* two lines of 512 in the one: a side each, each fed back */
        const uint32_t mask = 511u;
        for (i = 0; i < n; i += CR) {
            int k = n - i < CR ? n - i : CR;
            float p0 = m->ph, p1 = m->ph + inc * (float)k, inv = 1.0f / (float)k, w = m->mix, dr = m->dry, fb = m->fb;
            for (c = 0; c < 2; c++) {
                float o = c ? 0.25f : 0.0f;
                float d0 = m->d0 + m->dm * 0.5f * (1.0f + ltri(p0 + o)), d1 = m->d0 + m->dm * 0.5f * (1.0f + ltri(p1 + o));
                int16_t *line = m->line + (c ? 512 : 0);
                float *s = c ? R + i : L + i, last = m->last[c];
                uint32_t wp = m->wp;
                for (j = 0; j < k; j++) {
                    float x = s[j], y;
                    line[wp & mask] = put(x + fb * last);
                    y = tap(line, mask, wp, 1.0f + d0 + (d1 - d0) * (float)j * inv);
                    last = y;
                    wp++;
                    s[j] = x * dr + y * w;
                }
                m->last[c] = last;
            }
            m->wp += (uint32_t)k;
            m->ph = p1 - va_floor(p1);
        }
        break;
    }
    case MFX_TREMOLO: case MFX_AUTOPAN:
        for (i = 0; i < n; i += CR) {
            int k = n - i < CR ? n - i : CR;
            float p1 = m->ph + inc * (float)k, inv = 1.0f / (float)k, d = m->dm;
            float s0 = lfo_shape(m->shape, m->ph), s1 = lfo_shape(m->shape, p1);
            if (m->type == MFX_TREMOLO) {       /* the level dips by DEPTH at the shape's bottom */
                float g0 = 1.0f - d * 0.5f * (1.0f - s0), g1 = 1.0f - d * 0.5f * (1.0f - s1);
                for (j = 0; j < k; j++) { float g = g0 + (g1 - g0) * (float)j * inv; L[i + j] *= g; R[i + j] *= g; }
            } else {                            /* the sound (as one) moved across by a sine law, DEPTH of it */
                float a0 = (s0 + 1.0f) * (VA_PI / 4.0f), a1 = (s1 + 1.0f) * (VA_PI / 4.0f);
                float l0 = va_cos(a0) * 1.41421356f * d, l1 = va_cos(a1) * 1.41421356f * d;
                float r0 = va_sin(a0) * 1.41421356f * d, r1 = va_sin(a1) * 1.41421356f * d;
                for (j = 0; j < k; j++) {
                    float f = (float)j * inv, l = L[i + j], r = R[i + j], mo = 0.5f * (l + r);
                    L[i + j] = l * (1.0f - d) + mo * (l0 + (l1 - l0) * f);
                    R[i + j] = r * (1.0f - d) + mo * (r0 + (r1 - r0) * f);
                }
            }
            m->ph = p1 - va_floor(p1);
        }
        break;
    case MFX_CRUSH: {                           /* every DOWN frames a new value, rounded to BITS; the tone after */
        float q = m->k, iq = 1.0f / m->k, a = m->a, w = m->mix;
        int cnt = m->cnt, nn = m->n;
        for (i = 0; i < n; i++) {
            if (cnt <= 0) {
                m->hold[0] = va_floor(L[i] * q + 0.5f) * iq;
                m->hold[1] = va_floor(R[i] * q + 0.5f) * iq;
                cnt = nn;
            }
            cnt--;
            m->lp[0] += (m->hold[0] - m->lp[0]) * a;
            m->lp[1] += (m->hold[1] - m->lp[1]) * a;
            L[i] += (m->lp[0] - L[i]) * w;
            R[i] += (m->lp[1] - R[i]) * w;
        }
        m->cnt = cnt;
        break;
    }
    case MFX_RINGMOD: {                         /* a sine carrier (a phasor turned a step a frame), the sound times it */
        int v = m->x[VX_MFX_P1], lo = va_mfx_prm[MFX_RINGMOD][0].lo, hi = va_mfx_prm[MFX_RINGMOD][0].hi;
        v = v < lo ? lo : v > hi ? hi : v;
        float hz = m->track && note_hz > 0.0f ? note_hz * va_mfx_ring_ratio(v) : va_mfx_ring_hz(v);
        if (hz > 18000.0f) hz = 18000.0f;
        float wr = va_cos(VA_TAU * hz / SR), wi = va_sin(VA_TAU * hz / SR), cr = m->cr, ci = m->ci, w = m->mix;
        for (i = 0; i < n; i++) {
            float t = cr * wr - ci * wi;
            ci = cr * wi + ci * wr;
            cr = t;
            L[i] += (L[i] * ci * 1.41421356f - L[i]) * w;   /* (the carrier's RMS made 1) */
            R[i] += (R[i] * ci * 1.41421356f - R[i]) * w;
        }
        float g = 1.5f - 0.5f * (cr * cr + ci * ci);   /* (kept on the unit circle) */
        m->cr = cr * g;
        m->ci = ci * g;
        break;
    }
    default:
        break;
    }
}
