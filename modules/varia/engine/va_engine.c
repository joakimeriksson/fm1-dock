/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA's voice, a four-partial virtual-analog synth, in single-precision C: section by section in the order of its
 * JavaScript reference model (the reference). Comments here say where the C differs and why. */
#include "va_engine.h"
#include "va_math.h"
#include "va_tables_public.h"               /* the public set: formulas only (tools/gen_public_tables.mjs) */

#define INV_SR (1.0f / VA_SR)
#define TWO32 4294967296.0f

/* a phase in cycles [0, 1] as 2^32ths, without a float -> 64-bit conversion (no compiler_rt on the chip) */
static inline uint32_t va_u32(float x)
{
    x -= (float)(int32_t)x;                 /* the fraction (x >= 0) */
    if (x < 0.0f) x += 1.0f;
    float v = x * TWO32;
    return v >= 4294967040.0f ? 0u : (uint32_t)v;
}

static int CR = 1;
#define KF_OCT VA_KF_OCT                 /* the cutoff's key follow: CUTOFF units an octave at KF 100 (the tables') */
static int UNI_CAP = VA_MAX_UNISON;     /* unison stacks a voice may have (a module's CPU budget) */
void va_set_unison_cap(int n) { UNI_CAP = n < 2 ? 2 : n > VA_MAX_UNISON ? VA_MAX_UNISON : n; }
static int JS_ORDER;                    /* the reference's order of random draws (va_set_js_order) */
void va_set_js_order(int on) { JS_ORDER = on != 0; }
static float TEMPO_K = 1.0f;            /* 120 / tempo: the reference's note values are at 120 BPM (noteSeconds) */
void va_set_tempo(float bpm) { TEMPO_K = bpm > 1.0f ? 120.0f / bpm : 1.0f; }
static float CR_U[33] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
                         27, 28, 29, 30, 31, 32};   /* CR_U[k] = k / CR: the ramps' positions (CR 1 until va_set_cr) */
void va_set_cr(int cr)
{
    CR = cr < 1 ? 1 : cr > 32 ? 32 : cr;
    float inv = 1.0f / (float)CR;
    for (int k = 0; k <= 32; k++) CR_U[k] = (float)k * inv;
}
int va_get_cr(void) { return CR; }

/* -- random: xorshift32, one stream, consumed in the reference's order of Math.random() calls --------------- */
uint32_t va_rng_global = 0x9E3779B9u;   /* every voice's stream unless va_voice_set_rng gives it another */
void va_seed(uint32_t seed) { va_rng_global = seed ? seed : 0x9E3779B9u; }
float va_random(uint32_t *st)
{
    uint32_t r = *st;
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    *st = r;
    return (float)(r >> 8) * (1.0f / 16777216.0f);   /* 24 bits: exact in a float, < 1 */
}

/* what runs once a note, an edit or a load, not once a sample: small, not fast (the module has to fit its 200 KB) */
#if defined(__clang__) && !defined(__wasm__) && !defined(__APPLE__)
#define SMALL __attribute__((minsize))
#else
#define SMALL
#endif

/* -- tables ----------------------------------------------------------------------------------------- */
static float interp(const float (*t)[2], int n, float v)
{
    if (v <= t[0][0]) {
        float u = (v - t[0][0]) / (t[1][0] - t[0][0]);
        return t[0][1] + (t[1][1] - t[0][1]) * u;
    }
    for (int i = 1; i < n; i++)
        if (v <= t[i][0]) {
            float u = (v - t[i - 1][0]) / (t[i][0] - t[i - 1][0]);
            return t[i - 1][1] + (t[i][1] - t[i - 1][1]) * u;
        }
    return t[n - 1][1];
}
/* the reference's interp(..., log = true): y0 (y1 / y0)^t, with an optional first-point override (Env's zero()) */
static float interp_log(const float (*t)[2], int n, float v, float y0_override)
{
    int i = 1;
    if (v > t[0][0])
        while (i < n - 1 && v > t[i][0]) i++;
    if (v > t[n - 1][0]) return t[n - 1][1];
    float y0 = (i == 1 && y0_override > 0.0f) ? y0_override : t[i - 1][1], y1 = t[i][1];
    float u = (v - t[i - 1][0]) / (t[i][0] - t[i - 1][0]);
    return va_exp2(va_log2(y0) + u * (va_log2(y1) - va_log2(y0)));
}
static float interp_lin0(const float (*t)[2], int n, float v, float y0_override)
{
    if (y0_override <= 0.0f || v > t[1][0]) return interp(t, n, v);
    float u = (v - t[0][0]) / (t[1][0] - t[0][0]);
    return y0_override + (t[1][1] - y0_override) * u;
}


/* -- oscillator ------------------------------------------------------------------------------------- */
enum { F_SAW, F_SQR, F_TRI, F_SIN, F_RAMP, F_SAWPLS, F_TRI2, F_TRI3, F_SIN2, F_SSAW, F_NOISE };

static inline __attribute__((always_inline)) float blep(float t, float dt)
{
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
/* the plain oscillators' step (osc_fast): a band-limited step over two samples each side of a jump, its tail
 * R(u) = (2 - u)^2 (1/4 + a u + b u^2 + c u^3) at u samples from it (R(0) = 1, half a jump of 2), fitted to pass 15 kHz
 * and stop what folds below it: ~15 dB less aliasing than polyBLEP's one sample a side, and 0.9 dB more at 10 kHz */
static inline __attribute__((always_inline)) float bl4(float u)
{
    float d = 2.0f - u;
    if (d <= 0.0f) return 0.0f;
    return d * d * (0.25f + u * (-0.1681394f + u * (-0.2790277f + u * 0.1285083f)));
}
static inline __attribute__((always_inline)) float blamp(float t, float dt)
{
    if (t < dt) { t = t / dt - 1.0f; return -t * t * t * (1.0f / 3.0f); }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt + 1.0f; return t * t * t * (1.0f / 3.0f); }
    return 0.0f;
}
static inline __attribute__((always_inline)) float frac1(float x) { return x - va_floor(x); }

/* SuperSAW: SSAW_N saws spread around the note at SSAW_SPREAD of the spread (uneven, so that they never line up
 * again), the spread SSAW_CENTS0 + SSAW_CENTS1 x^1.5 cents each way at DETUNE x 127; the middle saw at 1 - SSAW_MID x, the others SSAW_SIDE0 + SSAW_SIDE1 x, all
 * scaled to SSAW_GAIN's power; the highpass under it at (SSAW_HPF0 + SSAW_HPF1 x) the note */
static void osc_set_detune(va_osc_t *o, float d)
{
    if (o->sdet_set && d == o->sdet) return;
    o->sdet_set = 1;
    o->sdet = d;
    float x = va_clamp(d, 0.0f, 127.0f) / 127.0f, cents = SSAW_CENTS0 + SSAW_CENTS1 * x * va_pow(x, 0.5f), e = 0.0f;
    for (int k = 0; k < SSAW_N; k++) {
        o->sratio[k] = va_exp2(SSAW_SPREAD[k] * cents / 1200.0f);
        o->samp[k] = k == SSAW_N / 2 ? 1.0f - SSAW_MID * x : SSAW_SIDE0 + SSAW_SIDE1 * x;
        e += o->samp[k] * o->samp[k];
    }
    float g = SSAW_GAIN / va_pow(e, 0.5f);
    for (int k = 0; k < SSAW_N; k++) o->samp[k] *= g;
    o->shpf = SSAW_HPF0 + SSAW_HPF1 * x;
    o->hz_last = -1.0f;                         /* (the increments anew) */
}
static void ssaw_reset(va_osc_t *o)
{
    for (int k = 0; k < SSAW_N; k++) o->sph[k] = va_u32(SSAW_PHASE[k]);
    o->hs0 = o->hs1 = o->hs2 = o->hs3 = 0.0f;
}
static inline __attribute__((always_inline)) void osc_reset(va_osc_t *o, float phase)
{
    o->ph = va_u32(phase);
    o->cyc = 0;
    if (o->form == F_SSAW) ssaw_reset(o);
}
static void osc_set_fat(va_osc_t *o, float fat)
{
    float f = va_clamp(fat, 0.0f, 127.0f);
    float x = f <= 64.0f ? (64.0f - f) / 64.0f : va_min(1.0f, (f - 64.0f) / 63.0f);
    float a = f <= 64.0f ? (1.0f - x) * 0.5f : (1.0f + x) * 0.5f;
    o->fat_a = a;
}


static void rt_prepare(va_osc_t *o);
static void osc_pw_changed(va_osc_t *o)
{
    float w = o->pw;
    o->warp_on = !(w <= 0.001f || w >= 0.999f || va_abs(w - 0.5f) < 1e-4f);
    /* what osc_shape's SQR and saw morph derive from PW alone, once per change */
    float pwv = 64.0f + (o->pw - 0.5f) * 127.0f;
    o->sq_w = va_min(0.9885f, va_max(0.0115f, pwv < 64.0f ? pwv / 128.0f : 0.5f + (pwv - 64.0f) / 126.0f));
    o->sw_r = va_min(0.5f, va_abs(o->pw - 0.5f));
    o->sw_q = 1.0f - o->sw_r;
    o->sw_c = o->sw_r > 0.0f ? 2.0f / o->sw_r + 2.0f / o->sw_q : 0.0f;
    rt_prepare(o);
}
static inline float warp(const va_osc_t *o, float p)
{
    float w = o->pw;
    if (!o->warp_on) return p;
    return p < w ? 0.5f * (p / w) : 0.5f + 0.5f * ((p - w) / (1.0f - w));
}
static inline __attribute__((always_inline)) float saw_morph(const va_osc_t *o, float p, float dt)
{
    float r = o->sw_r;
    if (r < dt) return -(2.0f * p - 1.0f - blep(p, dt));
    float q = o->sw_q;
    float v = p < q ? -1.0f + (2.0f * p) / q : 1.0f - (2.0f * (p - q)) / r;
    float k = o->sw_c * dt;
    return -(v + k * blamp(p, dt) - k * blamp(frac1(p - q + 1.0f), dt));
}

/* -- the waveforms, drawn at run time ----------------------------------------------------------------------------
 * Each form is a value v(p) at the phase p in [0, 1): straight segments, or a sine. Where it jumps it is band-limited
 * by polyBLEP (a jump J at phase b adds J/2 blep(p - b)), where its slope breaks by polyBLAMP (a slope change D, per
 * cycle, at b adds D dt / 2 blamp(p - b)). PW (0..1, 1/2 at PW 64) shapes every form:
 *   SAW     1 - 2p, a falling saw; PW away from 1/2 bends it towards a triangle (its fall over |PW - 1/2| of a cycle)
 *   SQR     a pulse of width PW, its mean taken out, x SQR_GAIN
 *   TRI     a triangle, rising over [0, q) and falling over [q, 1), q = PW
 *   SIN     sin(2 pi p') at the phase bent by PW: p' = p / 2PW below PW, else 1/2 + (p - PW) / 2(1 - PW)
 *   RAMP    TRI with q = 0.85 + 0.3 (PW - 1/2): a slow rise and a quick fall, a mellow saw
 *   SAWPLS  0.6 saw + 0.4 pulse of width PW: a saw with a pulse's hollow
 *   TRI2    TRI x 1.6, clipped at +-1: a trapezoid, between TRI and SQR
 *   TRI3    TRI x 1.5, folded back at +-1: a triangle with a notch at each peak
 *   SIN2    (sin t + 0.5 sin 2t) / 1.3 at the bent phase: a sine with its octave
 * RT_GAIN scales each so that its fundamental is the saw's (tools/gen_public_tables.mjs computes it). SIN and SIN2's
 * bend is not band-limited (its corners are gentle). */
#define RT_INLINE inline __attribute__((always_inline))
#define RAMP_Q(pw) va_clamp(0.85f + 0.3f * ((pw) - 0.5f), 0.55f, 0.98f)
#define TRI2_K 1.6f
#define TRI3_K 1.5f

static void rt_kink(va_osc_t *o, float at, float d) { if (o->nk < 6) { o->kp[o->nk] = at - va_floor(at); o->kd[o->nk++] = d * o->rg; } }
/* a form's corners and jumps, its triangle's peak and slopes: on a change of form or PW */
static void rt_prepare(va_osc_t *o)
{
    int f = o->form;
    o->nj = o->nk = 0;
    o->rg = f >= 0 && f <= F_SIN2 ? RT_GAIN[f] : 1.0f;
    float q = f == F_RAMP ? RAMP_Q(o->pw) : va_clamp(o->pw, 0.02f, 0.98f);
    o->tq = q; o->tiq = 2.0f / q; o->tiq1 = 2.0f / (1.0f - q);
    float up = o->tiq, dn = o->tiq1;            /* the triangle's slopes, rising and falling (per cycle) */
    switch (f) {
    case F_SAWPLS:
        o->jp[0] = 0.0f; o->ja[0] = o->rg;                       /* the saw's 2 x 0.6 and the pulse's 2 x 0.4 */
        o->jp[1] = o->sq_w; o->ja[1] = -0.4f * o->rg;           /* the pulse's fall */
        o->nj = 2;
        break;
    case F_TRI: case F_RAMP:
        rt_kink(o, 0.0f, up + dn);
        rt_kink(o, q, -(up + dn));
        break;
    case F_TRI2: {
        float c = 1.0f / TRI2_K, k = TRI2_K;
        rt_kink(o, q * (1.0f - c) * 0.5f, k * up);
        rt_kink(o, q * (1.0f + c) * 0.5f, -k * up);
        rt_kink(o, q + (1.0f - q) * (1.0f - c) * 0.5f, -k * dn);
        rt_kink(o, q + (1.0f - q) * (1.0f + c) * 0.5f, k * dn);
        break;
    }
    case F_TRI3: {
        float c = 1.0f / TRI3_K, k = TRI3_K;
        rt_kink(o, 0.0f, -k * (up + dn));
        rt_kink(o, q * (1.0f - c) * 0.5f, 2.0f * k * up);
        rt_kink(o, q * (1.0f + c) * 0.5f, -2.0f * k * up);
        rt_kink(o, q, k * (up + dn));
        rt_kink(o, q + (1.0f - q) * (1.0f - c) * 0.5f, -2.0f * k * dn);
        rt_kink(o, q + (1.0f - q) * (1.0f + c) * 0.5f, 2.0f * k * dn);
        break;
    }
    }
}
/* sin(2 pi p) and cos(2 pi p) for p in [0, 1): folded to [-1/4, 1/4] cycle, the series to x^9 / x^8 (< 4e-6) */
static RT_INLINE float rt_sin1(float p)
{
    float u = p - 0.5f;                         /* sin(2 pi p) = -sin(2 pi u) */
    if (u > 0.25f) u = 0.5f - u; else if (u < -0.25f) u = -0.5f - u;
    float x = VA_TAU * u, x2 = x * x;
    return -x * (1.0f + x2 * (-0.166666667f + x2 * (0.00833333333f + x2 * (-0.000198412698f + x2 * 2.75573192e-6f))));
}
static RT_INLINE float rt_tri(const va_osc_t *o, float p) { return p < o->tq ? -1.0f + p * o->tiq : 1.0f - (p - o->tq) * o->tiq1; }
/* a form's value at phase p, not band-limited (what the corrections are added to) */
static RT_INLINE float rt_raw(const va_osc_t *o, int form, float p)
{
    switch (form) {
    case F_SAW: {
        float r = o->sw_r, q = o->sw_q;
        if (r <= 0.0f) return 1.0f - 2.0f * p;
        return -(p < q ? -1.0f + (2.0f * p) / q : 1.0f - (2.0f * (p - q)) / r);
    }
    case F_SQR: { float w = o->sq_w; return ((p < w ? 1.0f : -1.0f) - (2.0f * w - 1.0f)) * SQR_GAIN; }
    case F_TRI: case F_RAMP: return rt_tri(o, p) * o->rg;
    case F_SAWPLS: { float w = o->sq_w; return (0.6f * (1.0f - 2.0f * p) + 0.4f * ((p < w ? 1.0f : -1.0f) - (2.0f * w - 1.0f))) * o->rg; }
    case F_TRI2: return va_clamp(TRI2_K * rt_tri(o, p), -1.0f, 1.0f) * o->rg;
    case F_TRI3: {
        float x = TRI3_K * rt_tri(o, p);
        return (x > 1.0f ? 2.0f - x : x < -1.0f ? -2.0f - x : x) * o->rg;
    }
    case F_SIN: return rt_sin1(warp(o, p)) * o->rg;
    case F_SIN2: {
        float w = warp(o, p), sn = rt_sin1(w), c = rt_sin1(w + 0.25f >= 1.0f ? w - 0.75f : w + 0.25f);
        return (sn + sn * c) * (1.0f / 1.3f) * o->rg;                    /* sin t + 0.5 sin 2t */
    }
    default: return 0.0f;
    }
}
/* the value with its corrections: band-limited at dt (cycles a sample) */
static RT_INLINE float rt_shape(va_osc_t *o, int form, float p, float dt)
{
    if (form == F_SAW) {                        /* (saw_morph's, with polyBLAMP at its true size: D dt / 2 x blamp) */
        float r = o->sw_r;
        if (r < dt) return -(2.0f * p - 1.0f - blep(p, dt));
        float q = o->sw_q, v = p < q ? -1.0f + (2.0f * p) / q : 1.0f - (2.0f * (p - q)) / r, k = 0.5f * o->sw_c * dt;
        return -(v + k * blamp(p, dt) - k * blamp(frac1(p - q + 1.0f), dt));
    }
    if (form == F_SQR) {
        float w = o->sq_w;
        float v = (p < w ? 1.0f : -1.0f) - (2.0f * w - 1.0f);
        v += blep(p, dt);
        v -= blep(frac1(p - w + 1.0f), dt);
        return v * SQR_GAIN;
    }
    if (form == F_NOISE) return va_random(o->rng) * 2.0f - 1.0f;
    float v = rt_raw(o, form, p), s = 0.0f;
    for (int i = 0; i < o->nj; i++) { float t = p - o->jp[i]; if (t < 0.0f) t += 1.0f; v += o->ja[i] * blep(t, dt); }
    for (int i = 0; i < o->nk; i++) { float t = p - o->kp[i]; if (t < 0.0f) t += 1.0f; s += o->kd[i] * blamp(t, dt); }
    return v + s * (0.5f * dt);                 /* (blamp() peaks at 1/3: twice a unit corner's 1/6) */
}
/* FAT: a cycle pair drawn as two cycles, the first squeezed into a of the pair (1/2: plain) */
static RT_INLINE float rt_value(va_osc_t *o, int form, float p, int cyc, float dt, float pm)
{
    float a = o->fat_a;
    if (a == 0.5f) return rt_shape(o, form, pm != 0.0f ? frac1(p + pm) : p, dt);
    float q = ((float)cyc + p) * 0.5f;
    if (q < a) return rt_shape(o, form, q / a, dt / (2.0f * a));
    return rt_shape(o, form, (q - a) / (1.0f - a), dt / (2.0f * (1.0f - a)));
}
static float rt_raw_fat(const va_osc_t *o, int form, float p, int cyc)
{
    float a = o->fat_a;
    if (a == 0.5f) return rt_raw(o, form, p);
    float q = ((float)cyc + p) * 0.5f;
    return q < a ? rt_raw(o, form, q / a) : rt_raw(o, form, (q - a) / (1.0f - a));
}
/* the slave reset by its master tau samples after the master's wrap (0..1): the reset is placed 1 - tau after this
 * sample (one sample late, its fraction kept), the jump band-limited by polyBLEP over this sample and the next. The
 * phase is set so that the next sample reads tau dt past the start. Returns this sample's correction; the next
 * sample's goes into sync_pend. (The form's own jump at its start, if it has one, is corrected by itself.) */
static float rt_sync(va_osc_t *o, int form, uint32_t *ph, int *cyc, uint32_t inc, float dt, float tau)
{
    float d = 1.0f - tau, p = (float)(*ph >> 8) * (1.0f / 16777216.0f);
    float pre = rt_raw_fat(o, form, frac1(p + d * dt), *cyc);
    float start = rt_raw_fat(o, form, 0.0f, 0), end = rt_raw_fat(o, form, 0.99999f, 1);
    if (o->fat_a == 0.5f) end = rt_raw(o, form, 0.99999f);
    o->sync_pend = -0.5f * (end - pre) * d * d;
    *ph = va_u32(tau * dt) - inc;               /* (the next sample's wrap: cyc 1 -> 0) */
    *cyc = 1;
    return 0.5f * (start - pre) * tau * tau;
}

/* -- envelope ----------------------------------------------------------------------------------------- */
static float env_seconds(const float (*t)[2], int n, float v, float y0)
{
    if (v <= 384.0f) return interp_lin0(t, n, v, y0);
    return interp_log(t, n, v, y0);
}
#define LEVEL_AMP_DEN (va_exp2(1023.0f / ENV_B) - 1.0f)
static float level_amp(float L) { return (va_exp2(L / ENV_B) - 1.0f) / LEVEL_AMP_DEN; }
static float amp_level(float a) { return ENV_B * va_log2(1.0f + va_max(0.0f, a) * LEVEL_AMP_DEN); }
static float attack_curve(float s, float c) { return (1.0f - va_exp(-c * s)) / (1.0f - va_exp(-c)); }

/* stages: T1..T4 then L0..L4 (pitch/filter) or L1..L3 (amp) */
SMALL static void env_params(va_env_t *e, const int16_t *T, const int16_t *L, int amp, int adsr, float top)
{
    e->amp = (uint8_t)amp; e->adsr = (uint8_t)adsr; e->top = top;
    float z = amp ? 0.0f : 1e-4f;            /* zero(): pitch/filter segments at 0 are instant */
    float rel0 = amp ? ENV_RELEASE0 : 1e-4f;
#define TS(v, tab, y0) va_max(1e-4f, env_seconds(tab, tab##_N, (float)(v), y0))
    if (adsr) e->t[0] = TS(T[0], ENV_ADSR_ATTACK, 0.0f);
    else if (amp) e->t[0] = TS(T[0], ENV_ATTACK, 0.0f);
    else e->t[0] = TS(T[0], ENV_TIME, z);
    e->t[1] = adsr ? 0.0f : TS(T[1], ENV_TIME, z);
    e->t[2] = TS(T[2], ENV_TIME, z);
    e->t[3] = TS(T[3], ENV_TIME, rel0);
#undef TS
    if (adsr) {
        e->L[0] = 0.0f; e->L[1] = top; e->L[2] = top; e->L[3] = (float)L[amp ? 2 : 3]; e->L[4] = 0.0f;
    } else if (amp) {
        e->L[0] = 0.0f; e->L[1] = L[0]; e->L[2] = L[1]; e->L[3] = L[2]; e->L[4] = 0.0f;
    } else {
        for (int i = 0; i < 5; i++) e->L[i] = (float)L[i];
    }
}
static void env_init(va_env_t *e, const int16_t *T, const int16_t *L, int amp, int adsr, float top)
{
    env_params(e, T, L, amp, adsr, top);
    e->stage = 0; e->n = 0; e->level = e->L[0];
    e->value = !e->amp ? e->level / 1023.0f : (e->adsr ? e->level / 1023.0f : level_amp(e->level));
    e->released = 0; e->at_sustain = 0;
}
static float env_out(const va_env_t *e, float L)
{
    if (!e->amp) return L / 1023.0f;
    return e->adsr ? L / 1023.0f : level_amp(L);
}
static void env_on(va_env_t *e) { e->stage = 0; e->n = 0; e->released = 0; e->at_sustain = 0; e->from = e->level; }
static void env_off(va_env_t *e) { e->stage = 3; e->n = 0; e->released = 1; e->at_sustain = 0; e->from = e->level; }
static int env_done(const va_env_t *e) { return e->released && e->stage > 3; }

static float env_advance(va_env_t *e, int finished)
{
    if (finished) {
        if (e->stage == 2 && !e->released) { e->at_sustain = 1; return e->value; }
        e->stage++;
        e->n = 0;
        e->from = e->level;
    }
    return e->value;
}
static float env_tick(va_env_t *e, int step)
{
    /* past its end, or held at sustain: every later tick gives the value it has (the RC segment stays past its
     * target, a straight one at s = 1) */
    if (e->stage > 3 || (e->at_sustain && !e->released)) return e->value;
    int st = e->stage;
    float dur = e->t[st];
    e->n += (uint32_t)step;
    float time = (float)e->n * INV_SR;
    float s = dur > 0.0f ? va_min(1.0f, time / dur) : 1.0f;
    int finished = s >= 1.0f;
    float to = e->L[st + 1];
    if (st == 0 && (e->amp || e->adsr)) {
        float c = e->adsr ? ENV_ADSR_C : ENV_C;
        if (e->amp && !e->adsr) {
            float a0 = env_out(e, e->from), a1 = env_out(e, to);
            float a = a0 + (a1 - a0) * attack_curve(s, c);
            e->level = amp_level(a);
            e->value = a;
            return env_advance(e, finished);
        }
        e->level = e->from + (to - e->from) * attack_curve(s, c);
    } else if (e->adsr && (st == 2 || st == 3)) {
        float n0 = e->from / e->top, n1 = to / e->top;
        float dist = va_abs(n0 - n1), dir = n1 < n0 ? -1.0f : 1.0f;
        float scale = st == 2 ? va_max(1e-6f, dist) : 1.0f;
        float tau = scale * e->t[st] / ENV_ADSR_X;
        float d = ENV_ADSR_DELTA * scale;
        float aim = n1 + dir * d;
        float n = aim + (n0 - aim) * va_exp(-time / tau);
        int past = dir < 0.0f ? n <= n1 : n >= n1;
        e->level = (past ? n1 : n) * e->top;
        finished = past;
    } else {
        e->level = e->from + (to - e->from) * s;
    }
    e->value = env_out(e, e->level);
    return env_advance(e, finished);
}

/* -- filters -------------------------------------------------------------------------------------------- */
static float vcf_hz(int model, float v)
{
    return va_exp2(interp((const float (*)[2])VCF_CUT[model], VCF_CUT_LEN[model], v));
}
static float vcf_k(int model, float v)
{
    return va_max(0.0f, interp((const float (*)[2])VCF_KT[model], VCF_KT_LEN[model], v));
}
enum { T_OFF, T_LPF, T_BPF, T_HPF, T_PKG, T_LPF2, T_LPF3 };
/* the SVF's coefficients for a cutoff in Hz: F, q and the -24 fixed stage's qf */
/* a coefficient table at a fractional CUTOFF (0..1023) */
static float coef_at(const float *t, float cut)
{
    int i = (int)cut;
    if (i > 1022) i = 1022;
    return t[i] + (t[i + 1] - t[i]) * (cut - (float)i);
}
/* cut >= 0: F from the table at that CUTOFF; else from hz (LPF2's envelope adds Hz to the law) */
static void svf_coefs(float hz, float cut, float reso, int type, float *Fo, float *qo, float *qfo)
{
    int flat = type == T_LPF2 || type == T_LPF3;
    float q0 = SVF_Q[0][1];
    float F = cut >= 0.0f ? coef_at(SVF_F, cut) : 2.0f * va_sin(VA_PI * va_min(hz, VA_SR * 0.5f) * INV_SR);
    float q = type == T_LPF3 ? SVF_LPF3Q : interp(SVF_Q, SVF_Q_N, flat ? 0.0f : reso);
    float qf = type == T_LPF3 ? SVF_LPF3Q : q0;
    if (type == T_LPF3) {
        q = qf = va_min(q, 1.0f / F);
    } else {
        float ease = interp(SVF_M, SVF_M_N, va_min(F, 1.0f));
        q *= 1.0f - (1.0f - ease) * va_min(1.0f, q / q0);
        qf *= 1.0f - (1.0f - ease) * va_min(1.0f, qf / q0);
    }
    if (F >= 1.0f) {
        if (q >= 0.95f) { F = 1.0f; q = 1.0f; } else F = va_min(F, SVF_FCLAMP);
        qf = 1.0f;
    }
    *Fo = F; *qo = q; *qfo = qf;
}

/* -- partial EQ ------------------------------------------------------------------------------------------ */
static void first_order(float *c, float k, float a, float b, float g)
{
    float d = 1.0f + b * k;
    c[0] = g * (1.0f + a * k) / d; c[1] = g * (a * k - 1.0f) / d; c[2] = (b * k - 1.0f) / d;
}
SMALL static void eq_init(va_eq_t *e, const int16_t *c)
{
    float lo = va_exp2((float)c[VP_EQ_LO_GAIN - VP_EQ_SW] / 200.0f * 3.32192809f);
    float mid = va_exp2((float)c[VP_EQ_MID_GAIN - VP_EQ_SW] / 200.0f * 3.32192809f);
    float hi = va_exp2((float)c[VP_EQ_HI_GAIN - VP_EQ_SW] / 200.0f * 3.32192809f);
    e->active = c[0] && (lo != 1.0f || mid != 1.0f || hi != 1.0f);
    e->bands = (lo != 1.0f) | (mid != 1.0f) << 1 | (hi != 1.0f) << 2;   /* (a flat band passes its input: skipped) */
    e->z[0] = e->z[1] = e->z[2] = e->z[3] = 0.0f;
    if (!e->active) return;
    float top = VA_SR * 0.49f;
#define KK(hz) va_tan(VA_PI * va_min(va_max((hz), 1.0f), top) * INV_SR)
    float k = KK((float)c[VP_EQ_LO_FREQ - VP_EQ_SW]);
    if (lo >= 1.0f) first_order(e->lo, k, 1.0f, 1.0f / lo, 1.0f); else first_order(e->lo, k, lo, 1.0f, 1.0f);
    k = KK((float)c[VP_EQ_HI_FREQ - VP_EQ_SW]);
    if (hi >= 1.0f) first_order(e->hi, k, 1.0f, hi, hi); else first_order(e->hi, k, 1.0f / hi, 1.0f, hi);
#undef KK
    float f0 = va_min(va_max((float)c[VP_EQ_MID_FREQ - VP_EQ_SW], 1.0f), top);
    float w = VA_PI * f0 * INV_SR;
    float q = ((float)c[VP_EQ_MID_Q - VP_EQ_SW] / 10.0f) * w / va_tan(w);
    k = va_tan(w);
    float m = mid >= 1.0f ? mid / q : 1.0f / q, n = mid >= 1.0f ? 1.0f / q : 1.0f / (mid * q);
    float d = 1.0f + n * k + k * k;
    e->mid[0] = (1.0f + m * k + k * k) / d; e->mid[1] = (2.0f * k * k - 2.0f) / d; e->mid[2] = (1.0f - m * k + k * k) / d;
    e->mid[3] = (2.0f * k * k - 2.0f) / d; e->mid[4] = (1.0f - n * k + k * k) / d;
}
static inline __attribute__((always_inline)) float eq_process(va_eq_t *e, float x)
{
    float *z = e->z, *c = e->lo, y = c[0] * x + z[0];
    z[0] = c[1] * x - c[2] * y;
    x = y;
    c = e->mid;
    y = c[0] * x + z[1];
    z[1] = c[1] * x - c[3] * y + z[2];
    z[2] = c[2] * x - c[4] * y;
    x = y;
    c = e->hi;
    y = c[0] * x + z[3];
    z[3] = c[1] * x - c[2] * y;
    return y;
}

/* -- LFO ---------------------------------------------------------------------------------------------------- */
static float lfo_hz(float rate)
{
    float r = va_clamp(rate, 0.0f, 1023.0f), ms;
    if (r > LFO_TOP[0][0]) ms = interp_log(LFO_TOP, LFO_TOP_N, r, 0.0f);
    else ms = va_max(1.0f, va_round(1000.0f / (LFO_F0 * va_exp2(r / LFO_STEPS))));
    return 1000.0f / ms;
}
static float lfo_pitch(float d) { return va_sign(d) * interp(LFO_PITCH, LFO_PITCH_N, va_abs(d)) * (d / 100.0f) * (d / 100.0f); }
static float lfo_cutoff(float d) { return va_sign(d) * 1023.0f * (d / 100.0f) * (d / 100.0f); }
static float lfo_random(uint32_t k)
{
    if (k < LFO_RANDOM_N) return LFO_RANDOM[k];
    uint32_t x = k * 2654435761u;                 /* the reference's integer hash past the table's sequence */
    x ^= x >> 16; x *= 0x45d9f3bu; x ^= x >> 16;
    return (float)(x >> 8) * (1.0f / 16777215.0f) * 2.0f - 1.0f;
}
static float vsin_amp(uint32_t k) { return LFO_VSIN_A + LFO_VSIN_B * va_abs(lfo_random(k)); }
static float env_time_s(int v) { return env_seconds(ENV_TIME, ENV_TIME_N, (float)v, 0.0f); }

/* the LFO's settings from the patch (also for a sounding note, va_voice_refresh: its phase runs on) */
SMALL static void lfo_params(va_lfo_t *l, const int16_t *c)  /* c = &cfg[VP_LFOn_FORM] */
{
#define L_(f) c[VP_LFO1_##f - VP_LFO1_FORM]
    l->form = L_(FORM);
    l->rate = (float)L_(RATE);
    float sync_s = L_(SYNC) && L_(NOTE) >= 0 && L_(NOTE) < NOTE_N ? NOTE_SEC120[L_(NOTE)] * TEMPO_K : 0.0f;
    l->synced = sync_s > 0.0f;
    l->hz = l->synced ? 1.0f / sync_s : lfo_hz(l->rate);
    l->rate_mod = 0.0f;
    l->delay = L_(DELAY) > 0 ? env_time_s(L_(DELAY)) : 0.0f;
    l->fade = L_(FADE) > 0 ? env_time_s(L_(FADE)) : 0.0f;
    l->fade_mode = L_(FADE_MODE);
    l->key_trig = L_(KEY_TRIG) != 0;
    l->phase_pos = (float)L_(PHASE_POS) / 4.0f;
    l->offset = (float)L_(OFST) / 100.0f;
    l->detune = (float)L_(DETN);
    l->pitch = lfo_pitch((float)L_(PIT));
    l->flt_depth = (float)L_(FLT);
    l->amp_depth = (float)L_(AMP);
    l->pan_depth = (float)L_(PAN);
    l->nsteps = L_(NSTEPS);
    for (int i = 0; i < 16; i++) l->steps[i] = (float)c[VP_LFO1_STEP0 - VP_LFO1_FORM + i] / 72.0f;
    l->step_count = L_(STEP_MAX) + 1;
#undef L_
}
static void lfo_init(va_lfo_t *l, const int16_t *c)
{
    lfo_params(l, c);
    l->phase = 0.0f; l->cycle = 0; l->t = 0; l->released = 0; l->rel_t = 0;
    l->vsin_amp = vsin_amp(0); l->det_mul = 1.0f; l->chs_n = 1.0f; l->chs_a = l->chs_b = 0.0f;
}
static void lfo_reset(va_lfo_t *l, float clock_s)
{
    l->t = 0; l->released = 0; l->cycle = 0;
    l->det_mul = l->detune != 0.0f ? 1.0f + va_random(l->rng) * LFO_DETN * l->detune / 127.0f : 1.0f;
    float hz = l->hz * l->det_mul;
    l->phase = l->key_trig ? frac1(l->phase_pos) : frac1(clock_s * hz + l->phase_pos);
    l->vsin_amp = vsin_amp(0);
    l->chs_n = 1.0f; l->chs_a = l->chs_b = 0.0f;
    l->smooth_init = 0;
}
static float lfo_gate(const va_lfo_t *l)
{
    float D = l->delay, F = l->fade;
    int m = l->fade_mode;
    if (m == 0 || m == 1) {                     /* ON-IN, ON-OUT */
        float t = (float)l->t * INV_SR - D;
        if (t < 0.0f) return m == 0 ? 0.0f : 1.0f;
        if (F == 0.0f) return m == 0 ? 1.0f : 0.0f;
        float x = va_min(1.0f, t / F);
        return m == 0 ? x : 1.0f - x;
    }
    if (!l->released) return m == 2 ? 0.0f : 1.0f;
    float t = (float)l->rel_t * INV_SR - D;
    if (t < 0.0f) return m == 2 ? 0.0f : 1.0f;
    if (F == 0.0f) return m == 2 ? 1.0f : 0.0f;
    float x = va_min(1.0f, t / F);
    return m == 2 ? x : 1.0f - x;
}
static float tri(float p) { return p < 0.25f ? 4.0f * p : p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f; }
static float lfo_tick(va_lfo_t *l, int step)
{
    l->t += (uint32_t)step;
    if (l->released) l->rel_t += (uint32_t)step;
    float hz = (l->rate_mod != 0.0f && !l->synced ? lfo_hz(l->rate + l->rate_mod) : l->hz) * l->det_mul;
    float p = l->phase + hz * INV_SR * (float)step;
    while (p >= 1.0f) { p -= 1.0f; l->cycle++; l->vsin_amp = vsin_amp(l->cycle); }
    l->phase = p;
    float v;
    switch (l->form) {
    case 0: v = va_sin(VA_TAU * p); break;
    case 1: v = tri(p); break;
    case 2: v = 2.0f * p - 1.0f; break;
    case 3: v = 1.0f - 2.0f * p; break;
    case 4: v = p < 0.5f ? 1.0f : -1.0f; break;
    case 5: { float a = lfo_random(l->cycle), b = lfo_random(l->cycle + 1); v = a + (b - a) * p; break; }
    case 6: v = va_clamp(2.0f * tri(p), -1.0f, 1.0f); break;
    case 7: v = lfo_random(l->cycle); break;
    case 8:
        l->chs_n += LFO_CHS_RATE * INV_SR * (float)step;
        if (l->chs_n >= 1.0f) {
            l->chs_n -= va_floor(l->chs_n);
            l->chs_a = l->chs_b;
            l->chs_b = (va_random(l->rng) * 2.0f - 1.0f) * LFO_CHS_AMP;
        }
        v = l->chs_a + (l->chs_b - l->chs_a) * l->chs_n;
        break;
    case 9: v = va_sin(VA_TAU * p) * l->vsin_amp; break;
    case 10: {
        int n = l->step_count < 1 ? 1 : l->step_count > 16 ? 16 : l->step_count;
        int i = (int)va_floor(p * (float)n);
        if (i > n - 1) i = n - 1;
        v = i < l->nsteps ? l->steps[i] : 0.0f;
        break;
    }
    default: v = va_sin(VA_TAU * p);
    }
    float y = (v + l->offset) * lfo_gate(l);
    if (!l->smooth_init) {
        float a = LFO_SMOOTH_MS != 0.0f ? 1.0f - va_exp(-1000.0f / (LFO_SMOOTH_MS * VA_SR)) : 1.0f;
        l->smooth_a = step == 1 ? a : 1.0f - va_pow(1.0f - a, (float)step);
        l->ys = y;
        l->smooth_init = 1;
    }
    l->ys += (y - l->ys) * l->smooth_a;
    return l->ys;
}

/* -- analog feel drift ------------------------------------------------------------------------------------------ */
static float gauss(uint32_t *st)
{
    float u = va_random(st);
    if (u == 0.0f) u = 1e-12f;
    float v = va_random(st);
    return va_pow(-2.0f * va_log2(u) * VA_LN2, 0.5f) * va_cos(VA_TAU * v);
}
static float drift_value(const va_drift_t *d)
{
    float s = 0.0f;
    for (int i = 0; i < d->np; i++) s += d->p[i].y2 * d->p[i].g;
    return s * d->cents;
}
static void drift_reset(va_drift_t *d)
{
    for (int i = 0; i < d->np; i++)
        d->p[i].y1 = d->p[i].y2 = gauss(d->rng) * va_pow(d->p[i].w, 0.5f) / d->p[i].g;
    d->i = 0;
    d->v = drift_value(d);
    d->next = d->v;
}
static void drift_init(va_drift_t *d, float af, uint32_t *rng)
{
    d->rng = rng;
    d->cents = af * V_AF_SD;
    float rate = VA_SR / 32.0f, tw[2][2] = {{V_AF_T1, V_AF_W}, {V_AF_T2, 1.0f - V_AF_W}};
    d->np = 0;
    for (int i = 0; i < 2; i++) {
        if (!(tw[i][1] > 0.0f)) continue;
        va_drift_part_t *p = &d->p[d->np++];
        p->a = va_exp(-1.0f / (tw[i][0] * rate));
        p->w = tw[i][1];
        float a = p->a, om = 1.0f - a, v = (om * om * om * om * (1.0f + a * a)) / ((1.0f - a * a) * (1.0f - a * a) * (1.0f - a * a)) / 3.0f;
        p->g = va_pow(p->w / v, 0.5f);
        p->y1 = p->y2 = 0.0f;
    }
    drift_reset(d);
}
static float drift_tick(va_drift_t *d, int step)
{
    for (int s = 0; s < step; s++) {
        if (d->i++ % 32u == 0u) {
            d->v = d->next;
            for (int i = 0; i < d->np; i++) {
                va_drift_part_t *p = &d->p[i];
                p->y1 += (1.0f - p->a) * ((va_random(d->rng) * 2.0f - 1.0f) - p->y1);
                p->y2 += (1.0f - p->a) * (p->y1 - p->y2);
            }
            d->next = drift_value(d);
        }
    }
    return d->v + (d->next - d->v) * (float)((d->i - 1u) % 32u) / 32.0f;
}

/* -- matrix ----------------------------------------------------------------------------------------------------- */
static float sens_amount(int dst, float sens)
{
    float full = MX_FULL[dst], x = sens / 63.0f;
    if (MX_CURVE[dst] == 1) return va_sign(x) * x * x * full;
    if (MX_CURVE[dst] == 2) return va_sign(x) * x * x * interp(MXC_PCH, MXC_PCH_N, va_abs(sens)) * full;
    return x * full;
}
static float mx_source(const va_partial_t *pt, const va_ctl_t *ctl, int src)
{
    switch (src) {
    case 1: return pt->st_vel;
    case 2: return pt->st_key;
    case 3: return pt->st_l1;
    case 4: return pt->st_l2;
    case 5: return pt->st_pe;
    case 6: return pt->st_fe;
    case 7: return pt->st_ae;
    case 8: return ctl ? ctl->bend : 0.0f;
    case 9: return ctl ? ctl->aft : 0.0f;
    default: return src >= 100 && src < 228 && ctl ? ctl->cc[src - 100] : 0.0f;
    }
}

/* a partial's routes from its MX fields, and whether anything can move PW (the reference's pwLocked) or FAT. A
 * destination the engine does not model (codes past MX_COUNT: a tone's route kept for its next save) is skipped */
static void routes_build(va_partial_t *pt)
{
    const int16_t *c = pt->cfg;
    pt->nroutes = 0;
    pt->pw_route = pt->fat_route = 0;
    for (int m = 0; m < 4; m++) {
        const int16_t *mx = &c[VP_MX1_SRC + m * VP_MX_STRIDE];
        if (!mx[0]) continue;
        for (int k = 0; k < 4; k++) {
            int dst = mx[1 + k], sens = mx[5 + k];
            if (dst <= 0 || dst > MX_COUNT || !sens) continue;
            if (dst - 1 == MX_PW || dst - 1 == MX_PWM) pt->pw_route = 1;
            if (dst - 1 == MX_FAT) pt->fat_route = 1;
            va_route_t *r = &pt->routes[pt->nroutes++];
            r->src = (uint8_t)mx[0]; r->dst = (uint8_t)(dst - 1); r->amt = sens_amount(dst - 1, (float)sens);
        }
    }
}

/* -- partial ------------------------------------------------------------------------------------------------------- */
static float delay_seconds(int v) { return interp(DELAY_TIME, DELAY_TIME_N, (float)v); }

SMALL static void partial_init(va_partial_t *pt, const int16_t *c, int index, uint32_t *rng)
{
    __builtin_memset(pt, 0, sizeof *pt);
    pt->rng = pt->osc.rng = pt->lfo1.rng = pt->lfo2.rng = pt->drift.rng = rng;
    pt->index = index;
    pt->cfg = c;
    va_osc_t *o = &pt->osc;
    o->form = c[VP_OSC_KIND] == 2 ? F_NOISE : c[VP_OSC_KIND] == 1 ? F_SSAW : c[VP_VA_FORM];
    o->fat_a = 0.5f; o->pw = 0.5f;
    pt->ssaw_detune = (float)c[VP_SSAW_DETUNE];
    pt->fat = (float)c[VP_FAT];
    pt->wav_gain = va_exp2((float)(c[VP_WAV_GAIN] - 2));
    if (o->form != F_SSAW && o->form != F_NOISE) osc_set_fat(o, pt->fat);
    if (o->form == F_SSAW) osc_set_detune(o, pt->ssaw_detune);
    o->pw = 0.5f + (float)(c[VP_PW] - 64) / 127.0f;
    osc_pw_changed(o);
    pt->fmode = c[VP_FMODE];
    pt->svf_type = c[VP_SVF_TYPE];
    int hpf_cut = c[VP_HPF_CUTOFF];
    pt->has_hpf = pt->fmode == 1 && hpf_cut > 0;
    if (pt->has_hpf) {
        float hz = va_exp2(interp(VCF_HPF_LOGHZ, VCF_HPF_LOGHZ_N, (float)hpf_cut));
        pt->hp_g = va_tan(VA_PI * va_min(hz, VA_SR * 0.49f) * INV_SR);
        pt->hp_leak = va_exp2(interp(VCF_HPF_LEAK, VCF_HPF_LEAK_N, (float)hpf_cut) / 20.0f * 3.32192809f);
        pt->hp_gain = va_exp2(interp(VCF_HPF_GAIN, VCF_HPF_GAIN_N, (float)hpf_cut) / 20.0f * 3.32192809f);
    }
    pt->vcf_gc = (float)c[VP_VCF_GC] / 127.0f;
    int adsr = c[VP_ADSR] != 0;
    env_init(&pt->aenv, &c[VP_AENV_T1], &c[VP_AENV_L1], 1, adsr, 1023.0f);
    env_init(&pt->fenv, &c[VP_FENV_T1], &c[VP_FENV_L0], 0, adsr, 1023.0f);
    env_init(&pt->penv, &c[VP_PENV_T1], &c[VP_PENV_L0], 0, adsr, 511.0f);
    lfo_init(&pt->lfo1, &c[VP_LFO1_FORM]);
    lfo_init(&pt->lfo2, &c[VP_LFO2_FORM]);
    pt->coarse = (float)c[VP_PIT_CRS];
    pt->fine = (float)c[VP_PIT_FINE] / 100.0f;
    pt->level_raw = (float)c[VP_LEVEL];
    pt->level = (pt->level_raw / 127.0f) * (pt->level_raw / 127.0f);
    pt->pan = va_max(-1.0f, (float)c[VP_PAN] / 63.0f);
    pt->level_vsens = (float)c[VP_LEVEL_VSENS] / 100.0f;
    pt->delay_mode = c[VP_DLY_MODE];
    pt->delay_sync = c[VP_DLY_SYNC];
    pt->delay_note = c[VP_DLY_NOTE];
    pt->delay_time = c[VP_DLY_TIME];
    pt->range_gain = 1.0f;
    eq_init(&pt->eq, &c[VP_EQ_SW]);
    pt->cutoff = (float)c[VP_CUTOFF];
    pt->reso = (float)c[VP_RESO];
    pt->cutoff_vsens = (float)c[VP_CUTOFF_VSENS] / 63.0f * VSENS_CUT;
    pt->cutoff_kf = (float)c[VP_CUTOFF_KF] / 100.0f;
    pt->kf_base_hz = 440.0f * va_exp2(((float)c[VP_CUTOFF_KF_BP] - 69.0f) / 12.0f);
    pt->poles = c[VP_POLES];
    pt->vcf = c[VP_VCF_TYPE] & 3;
    pt->penv_depth = (float)c[VP_PENV_DEPTH];
    pt->fenv_depth = (float)c[VP_FENV_DEPTH];
    pt->adsr = adsr;
    pt->pwm_depth = (float)c[VP_PWM_DEPTH];
    pt->base_pw = o->pw;
    routes_build(pt);
    o->pw_locked = o->pw == 0.5f && pt->pwm_depth == 0.0f && !pt->pw_route;
    {
        int src[8] = {0}, dst[MX_COUNT] = {0};
        for (int r = 0; r < pt->nroutes; r++) { if (pt->routes[r].src < 8) src[pt->routes[r].src] = 1; dst[pt->routes[r].dst] = 1; }
        pt->use_l1 = pt->lfo1.pitch != 0.0f || pt->lfo1.flt_depth != 0.0f || pt->lfo1.amp_depth != 0.0f
                  || pt->lfo1.pan_depth != 0.0f || pt->lfo1.form == 8 || src[3]
                  || dst[MX_PIT_LFO1] || dst[MX_FLT_LFO1] || dst[MX_AMP_LFO1];
        pt->use_l2 = pt->lfo2.pitch != 0.0f || pt->lfo2.flt_depth != 0.0f || pt->lfo2.amp_depth != 0.0f
                  || pt->lfo2.pan_depth != 0.0f || pt->lfo2.form == 8 || src[4] || pt->pwm_depth != 0.0f
                  || dst[MX_PIT_LFO2] || dst[MX_FLT_LFO2] || dst[MX_AMP_LFO2] || dst[MX_PWM];
        pt->use_pe = pt->penv_depth != 0.0f || src[5];
        pt->use_fe = pt->fenv_depth != 0.0f || src[6];
        pt->inv_insat = VCF_INSAT[pt->vcf] != 0.0f ? 1.0f / VCF_INSAT[pt->vcf] : 0.0f;
    }
    pt->att = (float)c[VP_OSC_ATT] / 255.0f;
    pt->rx_bend = c[VP_RX_BEND]; pt->rx_expr = c[VP_RX_EXPR]; pt->rx_hold = c[VP_RX_HOLD];
    pt->base_pan = pt->static_pan = pt->pan;
    pt->pit_rnd = (float)c[VP_PIT_RND];
    pt->pan_rnd = (float)c[VP_PAN_RND];
    pt->vel = 1.0f;
    pt->wait = pt->rel_wait = -1;
}

/* pt played this very configuration before (nothing of it edited since): its settings stand, what a note moved goes back
 * to where partial_init leaves it - a few % of the work. 0: a route or the PWM moved the waveform itself, make it anew */
static void env_again(va_env_t *e)
{
    e->stage = 0; e->n = 0; e->level = e->L[0];
    e->value = !e->amp || e->adsr ? e->level / 1023.0f : level_amp(e->level);
    e->released = 0; e->at_sustain = 0;
}
static void lfo_again(va_lfo_t *l)
{
    l->rate_mod = l->phase = l->ys = l->smooth_a = 0.0f;
    l->cycle = l->t = l->rel_t = 0; l->released = l->smooth_init = 0;
}
static int partial_again(va_partial_t *pt)
{
    if (pt->pw_route || pt->fat_route || pt->pwm_depth != 0.0f) return 0;
    for (int r = 0; r < pt->nroutes; r++) if (pt->routes[r].dst == MX_SSAW_DETN) return 0;
    va_osc_t *o = &pt->osc;
    o->pm = o->sync_pend = o->hs0 = o->hs1 = o->hs2 = o->hs3 = 0.0f;
    o->synced = o->over = 0;
    o->hz_last = o->hg_hz = -1.0f;
    pt->cutoff = (float)pt->cfg[VP_CUTOFF];     /* (CC 74 moves it) */
    env_again(&pt->aenv); env_again(&pt->fenv); env_again(&pt->penv);
    lfo_again(&pt->lfo1); lfo_again(&pt->lfo2);
    __builtin_memset(pt->eq.z, 0, sizeof pt->eq.z);
    __builtin_memset(pt->ls, 0, __builtin_offsetof(va_partial_t, hp_g) - __builtin_offsetof(va_partial_t, ls));
    pt->side = pt->pan_off = 0.0f;
    __builtin_memset(pt->ss, 0, __builtin_offsetof(va_partial_t, vcf_gc) - __builtin_offsetof(va_partial_t, ss));
    pt->base_pan = pt->pan = pt->static_pan;
    pt->rnd_cents = pt->drift_cents = 0.0f;
    pt->vel = pt->range_gain = 1.0f;
    float ig = pt->inv_insat;
    int u1 = pt->use_l1, u2 = pt->use_l2, up = pt->use_pe, uf = pt->use_fe;
    uint32_t *g = pt->rng;
    __builtin_memset(pt->mod, 0, sizeof *pt - __builtin_offsetof(va_partial_t, mod));
    pt->inv_insat = ig; pt->use_l1 = u1; pt->use_l2 = u2; pt->use_pe = up; pt->use_fe = uf; pt->rng = g;
    pt->wait = pt->rel_wait = -1;
    return 1;
}

static float window_side(float x, int lo, int up, int flo, int fup)
{
    if (x < (float)lo) return flo > 0 && x > (float)(lo - flo) ? ((x - (float)(lo - flo)) / (float)flo) * ((x - (float)(lo - flo)) / (float)flo) : 0.0f;
    if (x > (float)up) return fup > 0 && x < (float)(up + fup) ? (((float)(up + fup) - x) / (float)fup) * (((float)(up + fup) - x) / (float)fup) : 0.0f;
    return 1.0f;
}
static float window_gain(const va_partial_t *pt, int note, int vel)
{
    const int16_t *c = pt->cfg;
    if (!c[VP_RANGE]) return 1.0f;
    return window_side((float)note, c[VP_KRANGE_LO], c[VP_KRANGE_UP], c[VP_KFADE_LO], c[VP_KFADE_UP])
         * window_side((float)vel, c[VP_VRANGE_LO], c[VP_VRANGE_UP], c[VP_VFADE_LO], c[VP_VFADE_UP]);
}

static int32_t secs_to_samples(float s) { float n = s * VA_SR; int32_t i = (int32_t)n; return (float)i < n ? i + 1 : i; }

static void partial_start(va_partial_t *pt, uint32_t late)
{
    pt->started = 1;
    pt->rnd_cents = pt->pit_rnd != 0.0f ? (va_random(pt->rng) * 2.0f - 1.0f) * pt->pit_rnd * V_PIT_RND : 0.0f;
    pt->base_pan = pt->pan_rnd != 0.0f
        ? va_clamp(pt->static_pan + (va_random(pt->rng) * 2.0f - 1.0f) * pt->pan_rnd * V_PAN_RND / 63.0f, -1.0f, 1.0f)
        : pt->static_pan;
    pt->pan = pt->base_pan;
    if (pt->has_drift) drift_reset(&pt->drift);
    pt->vel = pt->a_vel / 127.0f;
    pt->st_vel = pt->vel;
    env_on(&pt->aenv); env_on(&pt->fenv); env_on(&pt->penv);
    float clock = ((float)pt->a_clock + (float)late) * INV_SR;
    lfo_reset(&pt->lfo1, clock); lfo_reset(&pt->lfo2, clock);
    osc_reset(&pt->osc, pt->a_phase);
    pt->cr_i = 0;
    pt->ramp_init = 0;
}
static void partial_release(va_partial_t *pt)
{
    env_off(&pt->aenv); env_off(&pt->fenv); env_off(&pt->penv);
    pt->lfo1.released = 1; pt->lfo1.rel_t = 0;
    pt->lfo2.released = 1; pt->lfo2.rel_t = 0;
}
static void partial_note_on(va_partial_t *pt, int velocity, float phase, uint32_t clock, int note)
{
    pt->a_vel = (float)velocity; pt->a_phase = phase; pt->a_clock = clock;
    pt->range_gain = window_gain(pt, note, velocity);
    pt->key_down = 1; pt->started = 0; pt->cancelled = pt->range_gain <= 0.0f; pt->heard = 1; pt->no_sustain = 0;
    pt->elapsed = 0; pt->wait = -1; pt->rel_wait = -1;
    pt->delay_s = pt->delay_sync ? (pt->delay_note >= 0 && pt->delay_note < NOTE_N ? NOTE_SEC120[pt->delay_note] * TEMPO_K : 0.0f)
                                 : pt->delay_time > 0 ? delay_seconds(pt->delay_time) : 0.0f;
    int m = pt->delay_mode;
    if (m == 2) return;
    if (m == 3) { partial_start(pt, 0); pt->heard = 0; return; }
    if (pt->delay_s > 0.0f) pt->wait = secs_to_samples(pt->delay_s);
    else partial_start(pt, 0);
}
static void partial_note_off(va_partial_t *pt)
{
    pt->key_down = 0;
    int m = pt->delay_mode;
    if (m == 2 || m == 3) { pt->wait = pt->delay_s > 0.0f ? secs_to_samples(pt->delay_s) : 1; return; }
    if (m == 0 && pt->delay_s > 0.0f) { pt->rel_wait = secs_to_samples(pt->delay_s); return; }
    if (pt->started) partial_release(pt);
    else pt->cancelled = 1;
}
static int partial_done(const va_partial_t *pt)
{
    if (pt->cancelled) return 1;
    return pt->started && pt->heard && env_done(&pt->aenv);
}
static void partial_due(va_partial_t *pt)
{
    pt->wait = -1;
    int m = pt->delay_mode;
    if (m == 3) { pt->heard = 1; partial_release(pt); return; }
    partial_start(pt, pt->elapsed);
    if (m == 2) pt->no_sustain = 1;
}

static float amp_gain(float d, float l)
{
    if (d == 0.0f) return 1.0f;
    float dd = va_clamp(d, -100.0f, 100.0f);
    return 1.0f - interp(LFO_AMP, LFO_AMP_N, va_abs(dd)) * va_max(0.0f, -va_sign(dd) * l);
}

/* The control step: everything the reference's Partial.run computes except the oscillator, the mix, the filter's
 * audio and the final multiply - over the next CR samples. hz: the note; detune: cents (unison, bend). */
static void partial_control(va_partial_t *pt, float hz, float detune, const va_ctl_t *ctl)
{
    int step = CR;
    if (hz != pt->key_hz) { pt->key_hz = hz; pt->st_key = va_log2(va_max(hz, 1.0f) / 261.6f) / 5.0f; }
    float *m = pt->mod;
    if (pt->nroutes) {
        for (int i = 0; i < MX_COUNT; i++) m[i] = 0.0f;
        for (int i = 0; i < pt->nroutes; i++)
            m[pt->routes[i].dst] += pt->routes[i].amt * mx_source(pt, ctl, pt->routes[i].src);
    }
    pt->lfo1.rate_mod = m[MX_LFO1_RATE];
    pt->lfo2.rate_mod = m[MX_LFO2_RATE];
    /* an LFO or envelope nothing reads is not run (its output would be multiplied by 0) */
    float l1 = pt->st_l1 = pt->use_l1 ? lfo_tick(&pt->lfo1, step) : 0.0f;
    float l2 = pt->st_l2 = pt->use_l2 ? lfo_tick(&pt->lfo2, step) : 0.0f;
    float pe = pt->st_pe = pt->use_pe ? env_tick(&pt->penv, step) : 0.0f;
    float fe = pt->st_fe = pt->use_fe ? env_tick(&pt->fenv, step) : 0.0f;
    float ae_was = pt->aenv.value;                  /* (the amp envelope where this step starts: a note's first step
                                                     * ramps up from it, as the per-sample reference does) */
    float ae = pt->st_ae = env_tick(&pt->aenv, step);

    float pdep = pt->penv_depth;
    float pitch_mod = (pdep != 0.0f ? ((pe * 1023.0f) / 511.0f) * va_sign(pdep) * interp(ENV_PDEPTH, ENV_PDEPTH_N, va_abs(pdep)) : 0.0f)
                    + (pt->lfo1.pitch + m[MX_PIT_LFO1]) * l1
                    + (pt->lfo2.pitch + m[MX_PIT_LFO2]) * l2
                    + m[MX_PCH];
    float drift = pt->has_drift ? drift_tick(&pt->drift, step) : 0.0f;
    pt->f0 = pt->ramp_init ? pt->f_ctrl : 0.0f;
    float pexp = (pt->coarse + pt->fine + pitch_mod + (detune + pt->rnd_cents + pt->drift_cents + drift) / 100.0f) / 12.0f;
    if (!pt->ramp_init || pexp != pt->pexp_last || hz != pt->hz_last) pt->f_ctrl = hz * va_exp2(pexp);
    pt->pexp_last = pexp; pt->hz_last = hz;

    va_osc_t *o = &pt->osc;
    if (pt->fat_route && o->form != F_SSAW && o->form != F_NOISE) osc_set_fat(o, pt->fat + m[MX_FAT]);
    if (o->form == F_SSAW) osc_set_detune(o, pt->ssaw_detune + m[MX_SSAW_DETN]);
    float pwm = pt->pwm_depth + m[MX_PWM];
    if (pwm != 0.0f || m[MX_PW] != 0.0f) {
        float pw = pt->base_pw + (m[MX_PW] + l2 * pwm) / 127.0f;
        o->pw = o->form == F_SAW || o->form == F_SQR ? pw : va_min(0.95f, va_max(0.05f, pw));
        osc_pw_changed(o);
    }
    pt->att_now = va_max(0.0f, pt->att + m[MX_ATT] / 255.0f);

    /* cutoff */
    float dq = (pt->fenv_depth / 63.0f) * va_abs(pt->fenv_depth / 63.0f);
    int svf_off = pt->fmode == 0 && !pt->adsr;
    int lpf2hz = !svf_off && pt->fmode == 0 && pt->svf_type == T_LPF2 && dq > 0.0f;
    float cut = pt->cutoff
        + (svf_off ? fe * FENV_SVF_OFF * pt->fenv_depth : lpf2hz ? 0.0f : fe * 1023.0f * dq)
        + lfo_cutoff(pt->lfo1.flt_depth + m[MX_FLT_LFO1]) * l1
        + lfo_cutoff(pt->lfo2.flt_depth + m[MX_FLT_LFO2]) * l2
        + pt->cutoff_vsens * pt->vel
        + (pt->cutoff_kf != 0.0f ? pt->cutoff_kf * va_log2(va_max(hz, 1.0f) / pt->kf_base_hz) * KF_OCT : 0.0f)
        + m[MX_CUT];
    cut = va_clamp(cut, 0.0f, 1023.0f);
    float reso = va_clamp(pt->reso + m[MX_RES], 0.0f, 1023.0f);
    float fadd = lpf2hz ? LPF2_HZ * dq * fe : 0.0f;
    int same = pt->ramp_init && cut == pt->cut_last && reso == pt->reso_last && fadd == pt->fadd_last;
    pt->cut_last = cut; pt->reso_last = reso; pt->fadd_last = fadd;
    if (pt->fmode == 1) {
        if (!same) {
            float k = vcf_k(pt->vcf, reso);
            float g = coef_at(VCF_G[pt->vcf], cut);         /* tan(pi f / fs) at this cutoff (gen_tables.mjs) */
            pt->Gt = g / (1.0f + g); pt->bt = 1.0f / (1.0f + g);
            pt->k_now = k;
            pt->gc_now = 1.0f + VCF_GC_K * pt->vcf_gc * k;
        }
        pt->G0 = pt->ramp_init ? pt->G1 : pt->Gt; pt->G1 = pt->Gt;
        pt->b0 = pt->ramp_init ? pt->b1 : pt->bt; pt->b1 = pt->bt;
    } else if (same) {
        pt->F0 = pt->F1; pt->q0 = pt->q1; pt->qf0 = pt->qf1;
    } else {
        float F, q, qf, fc = fadd != 0.0f ? vcf_hz(0, cut) + fadd : 0.0f;
        svf_coefs(fc, fadd != 0.0f ? -1.0f : cut, reso, pt->svf_type, &F, &q, &qf);
        pt->F0 = pt->ramp_init ? pt->F1 : F; pt->F1 = F;
        pt->q0 = pt->ramp_init ? pt->q1 : q; pt->q1 = q;
        pt->qf0 = pt->ramp_init ? pt->qf1 : qf; pt->qf1 = qf;
    }

    /* amp */
    float trem = amp_gain(pt->lfo1.amp_depth + m[MX_AMP_LFO1], l1) * amp_gain(pt->lfo2.amp_depth + m[MX_AMP_LFO2], l2);
    pt->pan = va_clamp(pt->base_pan + m[MX_PAN] / 63.0f + (pt->lfo1.pan_depth * l1 + pt->lfo2.pan_depth * l2) / 63.0f,
                       -1.0f, 1.0f);
    float sv = pt->level_vsens * 2.0f, vg;
    if (sv >= 0.0f) { vg = va_max(0.0f, 1.0f - sv * (1.0f - pt->vel)); vg *= vg; }
    else { vg = va_max(0.0f, 1.0f + sv * pt->vel); vg *= vg; }
    float level = m[MX_LEV] != 0.0f ? va_max(0.0f, (pt->level_raw / 127.0f) * (pt->level_raw / 127.0f) + m[MX_LEV]) : pt->level;
    float gain = pt->wav_gain * ae * level * va_max(0.0f, vg) * va_max(0.0f, trem);
    if (!pt->ramp_init) pt->f0 = pt->f_ctrl;
    pt->gain0 = pt->ramp_init ? pt->gain1 : ae > 0.0f ? gain * va_max(0.0f, ae_was) / ae : 0.0f;
    pt->gain1 = gain;
    pt->ramp_init = 1;
}

/* What a partial reads from its pair's modulator this block, and what it leaves for its carrier. */
typedef struct {
    int mode;                   /* 0 plain, 1 RING carrier, 2 XMOD carrier, 3 XMOD2 carrier */
    const float *y2;            /* RING: the modulator's finished output (expression included) */
    const float *m2;            /* XMOD, XMOD2: the modulator's raw oscillator */
    const va_sync_t *sy;        /* SYNC slave: the master wrapped this sample */
    float ring, r1, r2, x1, x2, xc, x2pm;
} va_in_t;
typedef struct { float *y, *osc; va_sync_t *sync; float *bl, *br, g; } va_out_t;   /* g: the voice's gain into bl / br */

#define ALWAYS_INLINE inline __attribute__((always_inline))
#ifdef VA_PROF                                  /* (a profiling build: each stage its own function, by name) */
#define STAGE __attribute__((noinline))
#else
#define STAGE
#endif

/* A control segment (<= CR samples, nothing due inside) in stages, each a tight loop over the segment with its
 * state in locals: oscillator, pair mix, filter, amp. Per sample the arithmetic is the same as one sample at a
 * time, in the same order (tests/bitcmp.sh). */
/* the SuperSAW as it mostly plays (no XMOD, no sync either way): the saws' phases summed as integers, three of the outer
 * six (k 0, 2, 5: as much below the note as above) on the left and three on the right, the middle one in both; a
 * step's correction (bl4) only within two samples of a wrap. x: their sum, xs (0: mono): left less right, each through the highpass
 * tracking the note. A moving pitch: the increments stepped from the segment's start to its end */
static ALWAYS_INLINE void ssaw_fast(va_partial_t *restrict pt, int seg, float *restrict x, float *restrict xs, int wide)
{
    va_osc_t *restrict o = &pt->osc;
    const float *restrict U = CR_U + pt->cr_i + 1;
    float f0 = pt->f0, df = pt->f_ctrl - pt->f0, ha = f0 + df * U[0], hb = f0 + df * U[seg - 1], hm = 0.5f * (ha + hb);
    uint32_t *restrict sph = o->sph, *restrict sinc = o->sinc;
    const float *restrict ratio = o->sratio;
    int32_t dinc[SSAW_N];
    int ramp = ha != hb;
    if (ramp || hm != o->hz_last) {
        float da = ha * INV_SR, db = hb * INV_SR;
        for (int v = 0; v < SSAW_N; v++) {
            sinc[v] = va_u32(da * ratio[v]);
            dinc[v] = ramp ? (int32_t)(va_u32(db * ratio[v]) - sinc[v]) / (seg - 1) : 0;
        }
        o->inc = va_u32(da);
        o->iv = VA_SR / (hm * TWO32);
        o->hz_last = ramp ? -1.0f : hm;
    }
    if (hm != o->hg_hz) { o->hg_hz = hm; o->hg = va_tan(VA_PI * va_min(hm * o->shpf, VA_SR * 0.45f) * INV_SR); }
    float g = o->hg, g2 = g + 1.41421356f, hh = 1.0f / (1.0f + g * g2), iv = o->iv;
    float hs0 = o->hs0, hs1 = o->hs1, hs2 = o->hs2, hs3 = o->hs3, att = pt->att_now, ov = 0.0f;
    float as = o->samp[0], am = o->samp[SSAW_N / 2], ks = as * (-1.0f / 536870912.0f), km = am * (-1.0f / 2147483648.0f);
#define SAW1(v, S, C) {                                                                                             \
            uint32_t w = sinc[v], p = sph[v] + w;                                                                   \
            sph[v] = p;                                                                                             \
            S += (int32_t)(p ^ 0x80000000u) >> 2;                                                                   \
            if (__builtin_expect(p + (w << 1) < (w << 2), 0)) {                                                     \
                float k = iv * (2.0f - ratio[v]);                                                                   \
                C += (int32_t)p >= 0 ? -bl4((float)(int32_t)p * k) : bl4((float)(int32_t)(0u - p) * k);              \
            } }
    for (int j = 0; j < seg; j++) {
        int32_t sl = 0, sr = 0, sm = 0;
        float cl = 0.0f, cr = 0.0f, cm = 0.0f;
        if (ramp && j) for (int v = 0; v < SSAW_N; v++) sinc[v] += (uint32_t)dinc[v];
        SAW1(0, sl, cl) SAW1(2, sl, cl) SAW1(5, sl, cl)
        SAW1(1, sr, cr) SAW1(4, sr, cr) SAW1(6, sr, cr)
        SAW1(3, sm, cm)
        float l = (float)sl * ks + cl * as, r = (float)sr * ks + cr * as, m = (float)sm * (4.0f * km) + cm * am;
        float in = l + r + m, hp = (in - g2 * hs0 - hs1) * hh, bp = g * hp + hs0, lp = g * bp + hs1;
        hs0 = g * hp + bp; hs1 = g * bp + lp;
        ov = hp;
        x[j] = hp * att;
        if (wide) {
            in = l - r; hp = (in - g2 * hs2 - hs3) * hh; bp = g * hp + hs2; lp = g * bp + hs3;
            hs2 = g * hp + bp; hs3 = g * bp + lp;
            xs[j] = hp * att;
        }
    }
#undef SAW1
    o->ph += o->inc * (uint32_t)seg;
    o->hs0 = hs0; o->hs1 = hs1; o->hs2 = hs2; o->hs3 = hs3;
    pt->last_osc = ov;
}

/* the SuperSAW modulated, a sync master or slave: SSAW_N polyBLEP saws (falling, as SAW) at their own ratios, summed, then a 2-pole TPT highpass
 * tracking the note. A pitch moving through the segment (a ramp, linear in j): the increments stepped by integers from
 * their values at its ends, the highpass's corner set once at its middle. As a sync slave its saws restart at their
 * own phases (not band-limited). */
STAGE static void stage_osc_ssaw(va_partial_t *restrict pt, const va_in_t *restrict in, int imode, int i, int seg,
                           float *restrict x, float *restrict osc_o, va_sync_t *restrict sync_o)
{
    va_osc_t *restrict o = &pt->osc;
    const float *restrict m2 = in->m2 ? in->m2 + i : 0;
    const va_sync_t *restrict sy = in->sy ? in->sy + i : 0;
    const float *restrict U = CR_U + pt->cr_i + 1;
    float f0 = pt->f0, df = pt->f_ctrl - pt->f0, att = pt->att_now, ov = pt->last_osc;
    uint32_t *restrict sph = o->sph, *restrict sinc = o->sinc;
    float sdt[SSAW_N];
    const float *restrict amp = o->samp, *restrict ratio = o->sratio;
    uint32_t ph = o->ph, inc = o->inc;
    int synced = o->synced;
    float hz_last = -1.0f, hg_hz = o->hg_hz, g = o->hg, hs0 = o->hs0, hs1 = o->hs1;
    float hh = 1.0f / (1.0f + g * (g + 1.41421356f));
    int ramp = imode != 2 && df != 0.0f && seg > 1;
    int32_t dinc[SSAW_N], dinc0 = 0;
    float ddt[SSAW_N];
    if (ramp) {
        float ha = f0 + df * U[0], hb = f0 + df * U[seg - 1], hm = 0.5f * (ha + hb);
        float da = ha * INV_SR, db = hb * INV_SR, inv = 1.0f / (float)(seg - 1);
        for (int v = 0; v < SSAW_N; v++) {
            uint32_t a0 = va_u32(da * ratio[v]);
            sinc[v] = a0;
            dinc[v] = (int32_t)(va_u32(db * ratio[v]) - a0) / (seg - 1);
            sdt[v] = da * ratio[v];
            ddt[v] = (db - da) * ratio[v] * inv;
        }
        inc = va_u32(da);
        dinc0 = (int32_t)(va_u32(db) - inc) / (seg - 1);
        hz_last = hb;
        if (hm != hg_hz) {
            hg_hz = hm;
            g = va_tan(VA_PI * va_min(hm * o->shpf, VA_SR * 0.45f) * INV_SR);
            hh = 1.0f / (1.0f + g * (g + 1.41421356f));
        }
    }
    for (int j = 0; j < seg; j++) {
        float hz = f0 + df * U[j];
        if (imode == 2) { float xc = m2[j] * in->xc * ST_XMOD; if (xc != 0.0f) hz *= va_exp2(xc / 1200.0f); }
        if (ramp) {
            if (j) { for (int v = 0; v < SSAW_N; v++) { sinc[v] += (uint32_t)dinc[v]; sdt[v] += ddt[v]; } inc += (uint32_t)dinc0; }
        } else if (hz != hz_last) {
            float dt = hz * INV_SR;
            for (int v = 0; v < SSAW_N; v++) { sdt[v] = dt * ratio[v]; sinc[v] = va_u32(sdt[v]); }
            inc = va_u32(dt);
            hz_last = hz;
        }
        float out = 0.0f;
        for (int v = 0; v < SSAW_N; v++) {
            uint32_t p = sph[v] + sinc[v];
            sph[v] = p;
            float q = (float)(p >> 8) * (1.0f / 16777216.0f);
            out += amp[v] * (1.0f - 2.0f * q + blep(q, sdt[v]));
        }
        if (!ramp && hz != hg_hz) {
            hg_hz = hz;
            g = va_tan(VA_PI * va_min(hz * o->shpf, VA_SR * 0.45f) * INV_SR);
            hh = 1.0f / (1.0f + g * (g + 1.41421356f));
        }
        float hp = (out - (g + 1.41421356f) * hs0 - hs1) * hh;
        float bp = g * hp + hs0;
        float lp = g * bp + hs1;
        hs0 = g * hp + bp;
        hs1 = g * bp + lp;
        ov = hp;
        uint32_t np = ph + inc;
        synced = np < ph;
        float tau = synced && sync_o ? (float)(np >> 8) / (float)((inc >> 8) | 1u) : 0.0f;
        ph = np;
        if (osc_o) osc_o[j] = ov;
        x[j] = ov * att;
        if (sync_o) sync_o[j] = synced ? 1.0f + va_min(tau, 0.999f) : 0.0f;
        if (sy && sy[j] != 0.0f) {                  /* osc_reset(o, 0) */
            ph = 0;
            for (int v = 0; v < SSAW_N; v++) sph[v] = va_u32(SSAW_PHASE[v]);
            hs0 = hs1 = 0.0f;
        }
    }
    o->ph = ph; o->inc = inc; o->synced = synced; o->hz_last = -1.0f;
    o->hg_hz = hg_hz; o->hg = g; o->hs0 = hs0; o->hs1 = hs1;
    o->cyc = sy ? 0 : o->cyc;
    pt->last_osc = ov;
}

/* every other form: the value drawn
 * at run time (rt_value), a sync slave's reset band-limited (rt_sync). `form` is a constant in each instance. */
/* the common case: no FAT split, no phase modulation, no XMOD, not a sync slave, below a quarter of the rate. The
 * phase and its increment are integers (a moving pitch: the increment stepped from the segment's start to its end); a
 * jump's correction (bl4) is worked out only within two samples of it, found by integer compares */
/* a sync master's marks: 1 + how far past its wrap a sample is (of a sample), 0 where it did not wrap */
__attribute__((noinline)) static void sync_marks(uint32_t ph, uint32_t inc, uint32_t dinc, float iv, int seg, va_sync_t *restrict sync_o)
{
    for (int j = 0; j < seg; j++) {
        ph += inc;
        sync_o[j] = ph < inc ? 1.0f + va_min((float)(ph >> 1) * (iv * 2.0f), 0.999f) : 0.0f;
        inc += dinc;
    }
}
static ALWAYS_INLINE void osc_fast(va_partial_t *restrict pt, int seg, float *restrict x, float *restrict osc_o,
                                   va_sync_t *restrict sync_o, int form)
{
    va_osc_t *restrict o = &pt->osc;
    const float *restrict U = CR_U + pt->cr_i + 1;
    float f0 = pt->f0, df = pt->f_ctrl - pt->f0, fa = f0 + df * U[0], fb = f0 + df * U[seg - 1];
    uint32_t ph = o->ph, inc, dinc = 0;
    if (fa != fb) {
        inc = va_u32(fa * INV_SR);
        dinc = (uint32_t)((int32_t)(va_u32(fb * INV_SR) - inc) / (seg - 1));
        o->dt = 0.5f * (fa + fb) * INV_SR;
        o->iv = 1.0f / (o->dt * TWO32);
        o->hz_last = -1.0f;
    } else {
        if (fa != o->hz_last) { o->dt = fa * INV_SR; o->inc = va_u32(o->dt); o->iv = 1.0f / (o->dt * TWO32); o->hz_last = fa; }
        inc = o->inc;
    }
    const float dt = o->dt, iv = o->iv, rg = o->rg;
    if (sync_o) sync_marks(ph, inc, dinc, iv, seg, sync_o);
    const uint32_t w2 = va_u32(dt) << 1, w4 = w2 << 1;
    /* bl4 at phase d (a jump of +2 there), 0 away from it */
#define STEP_AT(d) (__builtin_expect((d) + w2 < w4, 0) ? ((int32_t)(d) >= 0 ? -bl4((float)(int32_t)(d) * iv) : bl4((float)(int32_t)(0u - (d)) * iv)) : 0.0f)
#define SAW_AT(p) ((float)(int32_t)((p) ^ 0x80000000u) * (-1.0f / 2147483648.0f))
    if (form == F_NOISE) {
        for (int j = 0; j < seg; j++) x[j] = va_random(o->rng) * 2.0f - 1.0f;
        ph += inc * (uint32_t)seg;
    } else if (form == F_SAW && o->sw_r < dt) {
        for (int j = 0; j < seg; j++) { ph += inc; inc += dinc; x[j] = SAW_AT(ph) + STEP_AT(ph); }
    } else if (form == F_SQR || form == F_SAWPLS) {
        const uint32_t w = va_u32(o->sq_w);
        const float k = form == F_SQR ? SQR_GAIN : 0.4f * rg, ks = 0.6f * rg;
        const float hi = k * (2.0f - 2.0f * o->sq_w), lo = k * (-2.0f * o->sq_w);
        for (int j = 0; j < seg; j++) {
            ph += inc; inc += dinc;
            uint32_t e = ph - w;
            float v = ph < w ? hi : lo, c = STEP_AT(ph);
            v -= k * STEP_AT(e);
            x[j] = form == F_SQR ? v + k * c : v + ks * SAW_AT(ph) + (k + ks) * c;
        }
    } else {
        for (int j = 0; j < seg; j++) { ph += inc; inc += dinc; x[j] = rt_shape(o, form, (float)(ph >> 8) * (1.0f / 16777216.0f), dt); }
    }
#undef STEP_AT
#undef SAW_AT
    o->ph = ph;
    o->pm = 0.0f;
    pt->last_osc = x[seg - 1];
    if (osc_o) for (int j = 0; j < seg; j++) osc_o[j] = x[j];
    float att = pt->att_now;
    if (att != 1.0f) for (int j = 0; j < seg; j++) x[j] *= att;
}
static ALWAYS_INLINE void osc_rt_loop(va_partial_t *restrict pt, const va_in_t *restrict in, int imode, int i, int seg,
                                      float *restrict x, float *restrict osc_o, va_sync_t *restrict sync_o, int form)
{
    if (imode < 2 && !in->sy && pt->osc.fat_a == 0.5f && pt->osc.sync_pend == 0.0f
        && pt->f0 < VA_SR * 0.24f && pt->f_ctrl < VA_SR * 0.24f && pt->f0 > 0.0f && pt->f_ctrl > 0.0f) {
        osc_fast(pt, seg, x, osc_o, sync_o, form);
        return;
    }
    va_osc_t *restrict o = &pt->osc;
    const float *restrict m2 = in->m2 ? in->m2 + i : 0;
    const va_sync_t *restrict sy = in->sy ? in->sy + i : 0;
    const float *restrict U = CR_U + pt->cr_i + 1;
    float f0 = pt->f0, df = pt->f_ctrl - pt->f0, att = pt->att_now, ov = pt->last_osc;
    uint32_t ph = o->ph, inc = o->inc;
    int cyc = o->cyc, over = o->over, synced = o->synced;
    float hz_last = -1.0f, dt = o->dt, pm = 0.0f;
    for (int j = 0; j < seg; j++) {
        float f = f0 + df * U[j];
        if (imode == 2) { float xc = m2[j] * in->xc * ST_XMOD; if (xc != 0.0f) f *= va_exp2(xc / 1200.0f); }
        else if (imode == 3) pm = m2[j] * in->x2pm;
        if (f != hz_last) {
            dt = va_max(f, 0.0f) * INV_SR;
            over = dt >= 1.0f;
            inc = va_u32(dt);
            hz_last = f;
        }
        uint32_t np = ph + inc;
        synced = over || np < ph;
        float tau = 0.0f;
        if (synced) {
            cyc ^= 1;
            if (sync_o && !over) tau = (float)(np >> 8) / (float)((inc >> 8) | 1u);
        }
        ph = np;
        float p = (float)(np >> 8) * (1.0f / 16777216.0f);
        ov = rt_value(o, form, p, cyc, dt, pm);
        if (o->sync_pend != 0.0f) { ov += o->sync_pend; o->sync_pend = 0.0f; }
        if (sy && sy[j] != 0.0f) ov += rt_sync(o, form, &ph, &cyc, inc, dt, sy[j] - 1.0f);   /* the slave */
        if (osc_o) osc_o[j] = ov;
        x[j] = ov * att;
        if (sync_o) sync_o[j] = synced ? 1.0f + va_min(tau, 0.999f) : 0.0f;
    }
    o->ph = ph; o->inc = inc; o->cyc = cyc; o->over = over; o->synced = synced; o->hz_last = -1.0f; o->dt = dt;
    o->pm = pm;
    pt->last_osc = ov;
}
#define OSC_RT(F) STAGE static void stage_osc_##F(va_partial_t *pt, const va_in_t *in, int i, int seg, float *x, float *osc_o, \
                                                 va_sync_t *sync_o) { osc_rt_loop(pt, in, in->mode, i, seg, x, osc_o, sync_o, F_##F); }
OSC_RT(SAW) OSC_RT(SQR) OSC_RT(TRI) OSC_RT(SIN) OSC_RT(RAMP) OSC_RT(SAWPLS) OSC_RT(TRI2) OSC_RT(TRI3) OSC_RT(SIN2)
OSC_RT(NOISE)
#undef OSC_RT

STAGE static void stage_mix(const va_in_t *restrict in, int imode, int i, int seg, float *restrict x)
{
    if (imode == 1) {
        const float *restrict y2 = in->y2 + i;
        float ring = in->ring, r1 = in->r1, r2 = in->r2;
        for (int j = 0; j < seg; j++) { float s = x[j], v = y2[j]; x[j] = s * v * ring * ST_RING + s * r1 + v * r2 * ST_RING_OSC2; }
    } else if (imode >= 2) {
        const float *restrict m2 = in->m2 + i;
        float x1 = in->x1, x2 = in->x2;
        for (int j = 0; j < seg; j++) x[j] = x[j] * x1 + m2[j] * x2 * ST_XMOD_OSC2;
    }
}

/* the ladder over a segment; poles and the input saturation are constants in each instantiation. the reference's
 * feedback saturation level is 1 for every model (gen_tables.mjs checks), so it is left out. */
static ALWAYS_INLINE void vcf_loop(va_partial_t *restrict pt, int seg, const float *restrict U, float *restrict x,
                                   int poles, int has_insat)
{
    float s0 = pt->ls[0], s1 = pt->ls[1], s2 = pt->ls[2], s3 = pt->ls[3];
    float G0 = pt->G0, dG = pt->G1 - pt->G0, b0 = pt->b0, db = pt->b1 - pt->b0, k = pt->k_now, gc = pt->gc_now;
    float insat = VCF_INSAT[pt->vcf], inv_insat = pt->inv_insat;
#define VCF_SAMPLE(G, b, G4, Y4)                                                                                    \
        float in = x[j];                                                                                            \
        float sigma = (b) * ((G) * ((G) * ((G) * s0 + s1) + s2) + s3);                                             \
        float y4 = Y4;                                                                                              \
        float v = k != 0.0f ? in - k * va_tanh(y4) : in;                                                            \
        if (has_insat) v = insat * va_tanh(v * inv_insat);                                                          \
        float w, y, out;                                                                                            \
        w = (v - s0) * (G); y = w + s0; s0 = y + w; v = y;                                                          \
        w = (v - s1) * (G); y = w + s1; s1 = y + w; v = y; out = y;                                                 \
        if (poles >= 3) { w = (v - s2) * (G); y = w + s2; s2 = y + w; v = y; if (poles == 3) out = y; }            \
        else { w = (v - s2) * (G); y = w + s2; s2 = y + w; v = y; }                                                 \
        w = (v - s3) * (G); y = w + s3; s3 = y + w; if (poles == 4) out = y;                                        \
        x[j] = out * gc;
    if (dG == 0.0f && db == 0.0f) {             /* the cutoff holds through the segment: its terms once */
        float G = G0, G4 = (G * G) * (G * G), r = 1.0f / (1.0f + k * G4);
        for (int j = 0; j < seg; j++) { VCF_SAMPLE(G, b0, G4, (G4 * in + sigma) * r) }
    } else {
        for (int j = 0; j < seg; j++) {
            float u = U[j], G = G0 + dG * u, b = b0 + db * u, G4 = (G * G) * (G * G);
            VCF_SAMPLE(G, b, G4, (G4 * in + sigma) / (1.0f + k * G4))
        }
    }
#undef VCF_SAMPLE
    pt->ls[0] = s0; pt->ls[1] = s1; pt->ls[2] = s2; pt->ls[3] = s3;
}
STAGE static void stage_vcf(va_partial_t *restrict pt, int seg, const float *restrict U, float *restrict x)
{
    if (pt->has_hpf) {                              /* VCF_EXTRA's highpass, before the ladder */
        float hs = pt->hp_s, hg = pt->hp_g / (1.0f + pt->hp_g), hleak = pt->hp_leak, hgain = pt->hp_gain;
        for (int j = 0; j < seg; j++) {
            float in = x[j], v = (in - hs) * hg, lp = v + hs;
            hs = lp + v;
            x[j] = (in - lp + hleak * in) * hgain;
        }
        pt->hp_s = hs;
    }
    int ins = VCF_INSAT[pt->vcf] != 0.0f;
    switch (pt->poles * 2 + ins) {
    case 4: vcf_loop(pt, seg, U, x, 2, 0); break;
    case 5: vcf_loop(pt, seg, U, x, 2, 1); break;
    case 6: vcf_loop(pt, seg, U, x, 3, 0); break;
    case 7: vcf_loop(pt, seg, U, x, 3, 1); break;
    case 8: vcf_loop(pt, seg, U, x, 4, 0); break;
    default: vcf_loop(pt, seg, U, x, 4, 1); break;
    }
}

static ALWAYS_INLINE float svf_out(int type, float low, float high, float band)
{
    return type == T_HPF ? high : type == T_BPF ? band : type == T_PKG ? low + high + SVF_PKG * band : low;
}
/* the SVF band's soft ceiling past |64| (rare: an input sitting on the cutoff), out of the loop's way */
__attribute__((noinline)) static float svf_ceiling(float band, float a)
{
    return va_sign(band) * (64.0f + 64.0f * va_tanh((a - 64.0f) / 64.0f));
}
static ALWAYS_INLINE void svf_loop(va_partial_t *restrict pt, int seg, float *restrict x, int type, int poles)
{
    float gain = type == T_PKG ? SVF_PKGGAIN : SVF_GAIN;
    float l0 = pt->tlow[0], b0 = pt->tband[0], l1 = pt->tlow[1], b1 = pt->tband[1];
    float F0 = pt->F0, dF = pt->F1 - pt->F0, q0 = pt->q0, dq = pt->q1 - pt->q0, qf0 = pt->qf0, dqf = pt->qf1 - pt->qf0;
    const float *restrict U = CR_U + pt->cr_i + 1;
    for (int j = 0; j < seg; j++) {
        float u = U[j];
        float F = F0 + dF * u, q = q0 + dq * u, y = x[j];
        if (poles == 4) {                           /* the fixed first stage, at the clamped F */
            float qf = qf0 + dqf * u, Ff = va_min(F, 1.0f);
            float low = l1 + Ff * b1, high = y - low - qf * b1, band = Ff * high + b1, a = va_abs(band);
            l1 = low;
            b1 = __builtin_expect(a <= 64.0f, 1) ? band : svf_ceiling(band, a);
            y = svf_out(type, low, high, band);
        }
        float low = l0 + F * b0, high = y - low - q * b0, band = F * high + b0, a = va_abs(band);
        l0 = low;
        b0 = __builtin_expect(a <= 64.0f, 1) ? band : svf_ceiling(band, a);
        x[j] = svf_out(type, low, high, band) * gain;
    }
    pt->tlow[0] = l0; pt->tband[0] = b0; pt->tlow[1] = l1; pt->tband[1] = b1;
}
STAGE static void stage_svf(va_partial_t *restrict pt, int seg, float inv_cr, float *restrict x)
{
    int type = pt->svf_type, four = pt->poles == 4;
    if (type == T_OFF) { for (int j = 0; j < seg; j++) x[j] = x[j] * SVF_GAIN; return; }
    switch (type * 2 + four) {
    case T_LPF * 2: case T_LPF2 * 2: case T_LPF3 * 2: svf_loop(pt, seg, x, T_LPF, 2); break;
    case T_LPF * 2 + 1: case T_LPF2 * 2 + 1: case T_LPF3 * 2 + 1: svf_loop(pt, seg, x, T_LPF, 4); break;
    case T_BPF * 2: svf_loop(pt, seg, x, T_BPF, 2); break;
    case T_BPF * 2 + 1: svf_loop(pt, seg, x, T_BPF, 4); break;
    case T_HPF * 2: svf_loop(pt, seg, x, T_HPF, 2); break;
    case T_HPF * 2 + 1: svf_loop(pt, seg, x, T_HPF, 4); break;
    case T_PKG * 2: svf_loop(pt, seg, x, T_PKG, 2); break;
    default: svf_loop(pt, seg, x, T_PKG, 4); break;
    }
}

/* the side of a stereo SuperSAW through the partial's filter: the same coefficients, the ladder without its
 * saturation (the side is the quieter part) */
STAGE static void side_filter(va_partial_t *restrict pt, int seg, float *restrict x)
{
    const float *restrict U = CR_U + pt->cr_i + 1;
    float s0 = pt->ss[0], s1 = pt->ss[1], s2 = pt->ss[2], s3 = pt->ss[3];
    if (pt->fmode == 1) {
        if (pt->has_hpf) {
            float hs = pt->hp_ss, hg = pt->hp_g / (1.0f + pt->hp_g), hl = 1.0f + pt->hp_leak, hgain = pt->hp_gain;
            for (int j = 0; j < seg; j++) { float in = x[j], v = (in - hs) * hg, lp = v + hs; hs = lp + v; x[j] = (in * hl - lp) * hgain; }
            pt->hp_ss = hs;
        }
        float um = U[seg >> 1], G = pt->G0 + (pt->G1 - pt->G0) * um, b = pt->b0 + (pt->b1 - pt->b0) * um, k = pt->k_now;
        float G4 = (G * G) * (G * G), r = 1.0f / (1.0f + k * G4), gc = pt->gc_now;
        int poles = pt->poles;
        for (int j = 0; j < seg; j++) {
            float in = x[j], v = (in - k * b * (G * (G * (G * s0 + s1) + s2) + s3)) * r, w, y, y2, y3;
            w = (v - s0) * G; y = w + s0; s0 = y + w; v = y;
            w = (v - s1) * G; y2 = w + s1; s1 = y2 + w;
            w = (y2 - s2) * G; y3 = w + s2; s2 = y3 + w;
            w = (y3 - s3) * G; y = w + s3; s3 = y + w;
            x[j] = (poles == 4 ? y : poles == 3 ? y3 : y2) * gc;
        }
    } else if (pt->svf_type != T_OFF) {
        int type = pt->svf_type == T_LPF2 || pt->svf_type == T_LPF3 ? T_LPF : pt->svf_type;
        float um = U[seg >> 1], F = pt->F0 + (pt->F1 - pt->F0) * um, q = pt->q0 + (pt->q1 - pt->q0) * um;
        float qf = pt->qf0 + (pt->qf1 - pt->qf0) * um, Ff = va_min(F, 1.0f), gain = type == T_PKG ? SVF_PKGGAIN : SVF_GAIN;
        int four = pt->poles == 4;
        for (int j = 0; j < seg; j++) {
            float y = x[j];
            if (four) { float low = s2 + Ff * s3, high = y - low - qf * s3, band = Ff * high + s3; s2 = low; s3 = va_clamp(band, -64.0f, 64.0f); y = svf_out(type, low, high, band); }
            float low = s0 + F * s1, high = y - low - q * s1, band = F * high + s1;
            s0 = low; s1 = va_clamp(band, -64.0f, 64.0f);
            x[j] = svf_out(type, low, high, band) * gain;
        }
    }
    pt->ss[0] = s0; pt->ss[1] = s1; pt->ss[2] = s2; pt->ss[3] = s3;
}

STAGE static void stage_amp(va_partial_t *restrict pt, int i, int seg, float inv_cr, const float *restrict x,
                      float *restrict y_o, float *restrict bl, float *restrict br)
{
    if (!pt->eq.active && !y_o && bl) {             /* the common case: straight into the voice's bus */
        float g0 = pt->gain0, dg = pt->gain1 - pt->gain0, rg = pt->range_gain, ex = pt->expr_now;
        float pl = pt->pl, pr = pt->pr;
        const float *restrict U = CR_U + pt->cr_i + 1;
        float *restrict L = bl + i, *restrict R = br + i;
        if (!pt->heard) {
            for (int j = 0; j < seg; j++) { float y = 0.0f * ex; L[j] += y * pl; R[j] += y * pr; }
            return;
        }
        for (int j = 0; j < seg; j++) {
            float y = x[j] * (g0 + dg * U[j]);
            y = (y * rg) * ex;
            L[j] += y * pl;
            R[j] += y * pr;
        }
        return;
    }
    if (pt->eq.active && !y_o && bl && pt->heard) {   /* the partial EQ, its coefficients and state in locals */
        va_eq_t *restrict e = &pt->eq;
        float g0 = pt->gain0, dg = pt->gain1 - pt->gain0, rg = pt->range_gain, ex = pt->expr_now;
        float pl = pt->pl, pr = pt->pr;
        float l0 = e->lo[0], l1 = e->lo[1], l2 = e->lo[2], h0 = e->hi[0], h1 = e->hi[1], h2 = e->hi[2];
        float m0 = e->mid[0], m1 = e->mid[1], m2 = e->mid[2], m3 = e->mid[3], m4 = e->mid[4];
        float z0 = e->z[0], z1 = e->z[1], z2 = e->z[2], z3 = e->z[3];
        const float *restrict U = CR_U + pt->cr_i + 1;
        float *restrict L = bl + i, *restrict R = br + i;
        if (e->bands == 1) {                        /* the low shelf alone (most partials with the EQ on) */
            for (int j = 0; j < seg; j++) {
                float xx = x[j] * (g0 + dg * U[j]), y = l0 * xx + z0;
                z0 = l1 * xx - l2 * y;
                y = (y * rg) * ex;
                L[j] += y * pl;
                R[j] += y * pr;
            }
        } else for (int j = 0; j < seg; j++) {
            float xx = x[j] * (g0 + dg * U[j]), y = l0 * xx + z0;
            z0 = l1 * xx - l2 * y;
            xx = y;
            y = m0 * xx + z1;
            z1 = m1 * xx - m3 * y + z2;
            z2 = m2 * xx - m4 * y;
            xx = y;
            y = h0 * xx + z3;
            z3 = h1 * xx - h2 * y;
            y = (y * rg) * ex;
            L[j] += y * pl;
            R[j] += y * pr;
        }
        e->z[0] = z0; e->z[1] = z1; e->z[2] = z2; e->z[3] = z3;
        return;
    }
    float g0 = pt->gain0, dg = pt->gain1 - pt->gain0, rg = pt->range_gain, ex = pt->expr_now, pl = pt->pl, pr = pt->pr;
    int heard = pt->heard, eq = pt->eq.active;
    const float *restrict U = CR_U + pt->cr_i + 1;
    for (int j = 0; j < seg; j++) {
        float y = x[j] * (g0 + dg * U[j]);
        if (eq) y = eq_process(&pt->eq, y);
        y = (heard ? y * rg : 0.0f) * ex;
        if (y_o) y_o[i + j] = y;
        if (bl) { bl[i + j] += y * pl; br[i + j] += y * pr; }
    }
}

STAGE static void stage_osc_any(va_partial_t *pt, const va_in_t *in, int i, int seg, float inv_cr, float *x,
                          float *osc_o, va_sync_t *sync_o)
{
    (void)inv_cr;
    switch (pt->osc.form) {
    case F_SSAW: stage_osc_ssaw(pt, in, in->mode, i, seg, x, osc_o, sync_o); break;
    case F_SAW: stage_osc_SAW(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_SQR: stage_osc_SQR(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_TRI: stage_osc_TRI(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_SIN: stage_osc_SIN(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_RAMP: stage_osc_RAMP(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_SAWPLS: stage_osc_SAWPLS(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_TRI2: stage_osc_TRI2(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_TRI3: stage_osc_TRI3(pt, in, i, seg, x, osc_o, sync_o); break;
    case F_SIN2: stage_osc_SIN2(pt, in, i, seg, x, osc_o, sync_o); break;
    default: stage_osc_NOISE(pt, in, i, seg, x, osc_o, sync_o); break;
    }
}

/* (out of seg_run on both sides: the other patches' loops stay together in the instruction cache) */
__attribute__((noinline)) static void ssaw_mono(va_partial_t *pt, int seg, float *x) { ssaw_fast(pt, seg, x, 0, 0); }
/* in stereo: the middle into x, the side filtered here, then added to one side and taken from the other */
__attribute__((noinline)) static void ssaw_stereo(va_partial_t *pt, int seg, float *x, float *restrict L, float *restrict R)
{
    float xs[32];
    ssaw_fast(pt, seg, x, xs, 1);
    if (!pt->heard) return;
    side_filter(pt, seg, xs);
    if (pt->eq.active) {                        /* (and through its EQ, with states of its own) */
        va_eq_t e = pt->eq;
        __builtin_memcpy(e.z, pt->sz, sizeof e.z);
        for (int j = 0; j < seg; j++) xs[j] = eq_process(&e, xs[j]);
        __builtin_memcpy(pt->sz, e.z, sizeof e.z);
    }
    float gs = pt->range_gain * pt->expr_now * pt->side, g0 = pt->gain0 * gs, dg = (pt->gain1 - pt->gain0) * gs;
    const float *restrict U = CR_U + pt->cr_i + 1;
    for (int j = 0; j < seg; j++) { float y = xs[j] * (g0 + dg * U[j]); L[j] += y; R[j] -= y; }
}

/* (above it a saw of the seven may pass a quarter of the rate, where ssaw_fast's test of the jump overflows) */
#define SSAW_TOP (VA_SR * 0.2f)
static void seg_run(va_partial_t *pt, const va_in_t *in, const va_out_t *out, int i, int seg, float inv_cr)
{
    float x[32];
    if (pt->osc.form == F_SSAW && in->mode < 2 && !in->sy && !out->osc && !out->sync
        && pt->f0 < SSAW_TOP && pt->f_ctrl < SSAW_TOP) {                /* (as it mostly plays) */
        if (pt->side != 0.0f && in->mode == 0 && !out->y && out->bl) ssaw_stereo(pt, seg, x, out->bl + i, out->br + i);
        else ssaw_mono(pt, seg, x);
    } else stage_osc_any(pt, in, i, seg, inv_cr, x, out->osc ? out->osc + i : 0, out->sync ? out->sync + i : 0);
    stage_mix(in, in->mode, i, seg, x);
#ifndef PROF_NOFILT
    if (pt->fmode == 1) stage_vcf(pt, seg, CR_U + pt->cr_i + 1, x);
    else stage_svf(pt, seg, inv_cr, x);
#endif
    stage_amp(pt, i, seg, inv_cr, x, out->y, out->bl, out->br);
}

/* the partial's gain on each side: a balance whose two sides add up to the same (the mono sum keeps its level) up to
 * PAN_CAP, with the voice's gain in it: a partial adds itself straight into the caller's buses */
static void partial_pan(va_partial_t *pt, float g)
{
    float p = pt->pan_off != 0.0f ? va_clamp(pt->pan + pt->pan_off, -1.0f, 1.0f) : pt->pan;
    pt->pl = 0.5f * g * (p <= 0.0f ? va_min(1.0f - p, PAN_CAP) : 1.0f - p);
    pt->pr = 0.5f * g * (p >= 0.0f ? va_min(1.0f + p, PAN_CAP) : 1.0f + p);
    pt->side = pt->osc.width * 0.5f * g;
    if (pt->pan_off != pt->pan_to || pt->osc.width != pt->wide_to) {   /* (a legato note's place: there in ~20 ms) */
        float a = pt->pan_to - pt->pan_off, b = pt->wide_to - pt->osc.width, k = (float)CR * (1.0f / 256.0f);
        pt->pan_off = a < 0.002f && a > -0.002f ? pt->pan_to : pt->pan_off + a * k;
        pt->osc.width = b < 0.002f && b > -0.002f ? pt->wide_to : pt->osc.width + b * k;
    }
}

/* the reference's Partial.tick over n samples (and the voice's mix of it): per-sample bookkeeping only where something
 * is due (a delayed start or release), a control step every CR samples, then the samples up to the next one in a
 * tight loop. out->bl/br: the voice's bus (with the pan of this control step), or 0 when the partial is heard
 * only through its carrier. */
static void partial_render(va_partial_t *pt, float hz, float detune, float expr, const va_ctl_t *ctl,
                           const va_in_t *in, const va_out_t *out, int n)
{
    const float inv_cr = 1.0f / (float)CR;
    pt->expr_now = expr;
    for (int i = 0; i < n;) {
        /* the bookkeeping of the reference's tick, one sample at a time while something is due */
        if (!pt->started || pt->cancelled || pt->wait >= 0 || pt->rel_wait >= 0) {
            pt->elapsed++;
            if (pt->wait >= 0 && --pt->wait <= 0) partial_due(pt);
            if (pt->rel_wait >= 0 && --pt->rel_wait <= 0) {
                pt->rel_wait = -1;
                if (pt->started) partial_release(pt);
            }
            if (!pt->started || pt->cancelled) {
                pt->last_osc = 0.0f;
                if (out->osc) out->osc[i] = 0.0f;
                if (out->y) out->y[i] = 0.0f;
                if (out->sync) out->sync[i] = (va_sync_t)pt->osc.synced;
                i++;
                continue;
            }
            if (pt->cr_i == 0) {
                partial_control(pt, hz, detune, ctl);
                partial_pan(pt, out->g);
            }
            seg_run(pt, in, out, i, 1, inv_cr);
            if (++pt->cr_i >= (uint32_t)CR) pt->cr_i = 0;
            if (pt->no_sustain && pt->aenv.at_sustain) { pt->no_sustain = 0; partial_release(pt); }
            i++;
            continue;
        }
#ifdef PROF_ONECTRL
        if (pt->cr_i == 0 && !pt->ramp_init) {
#else
        if (pt->cr_i == 0) {
#endif
            partial_control(pt, hz, detune, ctl);
            partial_pan(pt, out->g);
        }
        int seg = (int)((uint32_t)CR - pt->cr_i);
        if (seg > n - i) seg = n - i;
        seg_run(pt, in, out, i, seg, inv_cr);
        pt->elapsed += (uint32_t)seg;
        pt->cr_i += (uint32_t)seg;
        if (pt->cr_i >= (uint32_t)CR) pt->cr_i = 0;
        /* the reference releases a KEYOFF-NORMAL partial on the sample it reaches sustain; the amp envelope only
         * moves in the control step, so the first sample after it is the same sample */
        if (pt->no_sustain && pt->aenv.at_sustain) { pt->no_sustain = 0; partial_release(pt); }
        i += seg;
    }
}

/* -- voice ------------------------------------------------------------------------------------------------------------ */
static int sounding(const va_patch_t *p, int idx)      /* the converter folds sounding() into INCL */
{
    return p->p[idx - 1][VP_INCL] != 0;
}


int va_voice_partials_needed(const va_patch_t *p)
{
    int n = 0;
    for (int i = 1; i <= 4; i++) n += sounding(p, i);
    int size = p->c[VC_UNISON_SW] ? (p->c[VC_UNISON_SIZE] < 2 ? 2 : p->c[VC_UNISON_SIZE]) : 1;
    if (size > VA_MAX_UNISON) size = VA_MAX_UNISON;
    return n * size;
}

void va_voice_init(va_voice_t *v, const va_patch_t *p, const va_ctl_t *ctl, va_partial_t *pool) { va_voice_again(v, p, ctl, pool, 0); }
void va_voice_again(va_voice_t *v, const va_patch_t *p, const va_ctl_t *ctl, va_partial_t *pool, int same)
{
    __builtin_memset(v, 0, sizeof *v);
    v->patch = p;
    v->ctl = ctl;
    v->rng = &va_rng_global;
    const int16_t *c = p->c;
    v->unison = c[VC_UNISON_SW] != 0;
    int size = v->unison ? (c[VC_UNISON_SIZE] < 2 ? 2 : c[VC_UNISON_SIZE]) : 1;
    if (size > VA_MAX_UNISON) size = VA_MAX_UNISON;
    if (v->unison && size > UNI_CAP) size = UNI_CAP < 2 ? 2 : UNI_CAP;
    v->s.uni_size = size;
    v->uni_detune = (float)c[VC_UNISON_DETN] * V_UNI_DETUNE;
    float af = (float)c[VC_ANALOG_FEEL];
    int used = 0;
    for (int u = 0; u < size; u++) {
        float spread = size > 1 ? ((float)u / (float)(size - 1)) * 2.0f - 1.0f : 0.0f;
        v->s.detune[u] = spread * v->uni_detune;
        for (int i = 1; i <= 4; i++) {
            v->s.pt[u][i - 1] = 0;
            if (!sounding(p, i)) continue;
            va_partial_t *pt = &pool[used++];
            if (same && partial_again(pt)) { v->s.pt[u][i - 1] = pt; continue; }   /* (its drift: reset by the note) */
            if (u > 0) *pt = *v->s.pt[0][i - 1];         /* (the same partial: a copy, a fraction of the work) */
            else partial_init(pt, p->p[i - 1], i, v->rng);
            pt->has_drift = af > 0.0f;
            if (pt->has_drift) drift_init(&pt->drift, af, v->rng);
            v->s.pt[u][i - 1] = pt;
        }
    }
    v->s.n = size;
    /* per-sample random draws (Noise, CHS, Analog Feel) keep the reference's order only one sample at a time: what the
     * comparison with the reference needs (va_set_js_order(1), the host renderer), and costly (every partial a call a
     * sample). Elsewhere each voice draws its own numbers in its own order: the same statistics. */
    v->interleave = JS_ORDER && af > 0.0f;
    for (int i = 0; i < 4; i++) {
        const int16_t *pc = p->p[i];
        if (!pc[VP_INCL]) continue;
        if (JS_ORDER && (pc[VP_OSC_KIND] == 2 || pc[VP_LFO1_FORM] == 8 || pc[VP_LFO2_FORM] == 8)) v->interleave = 1;
    }
    v->pitch_drift = (float)c[VC_RND_PIT_VAL];
    for (int k = 0; k < 2; k++) {
        v->pair_mode[k] = c[k ? VC_PAIR34 : VC_PAIR12];
        v->ring[k] = (float)c[k ? VC_RING34 : VC_RING12] / 127.0f;
        v->r1[k] = (float)c[k ? VC_RING_OSC3 : VC_RING_OSC1] / 127.0f;
        v->r2[k] = (float)c[k ? VC_RING_OSC4 : VC_RING_OSC2] / 127.0f;
        v->xdepth[k] = (float)c[k ? VC_XMOD34_DEPTH : VC_XMOD12_DEPTH];
        v->x1[k] = (float)c[k ? VC_XMOD_OSC3 : VC_XMOD_OSC1] / 127.0f;
        v->x2[k] = (float)c[k ? VC_XMOD_OSC4 : VC_XMOD_OSC2] / 127.0f;
        v->x2pm[k] = interp(ST_XMOD2, ST_XMOD2_N, (float)c[k ? VC_XMOD2_34 : VC_XMOD2_12]);
    }
    v->phase_lock = c[VC_PHASE_LOCK] != 0;
    v->tone_level = ((float)c[VC_LEVEL] / 127.0f) * ((float)c[VC_LEVEL] / 127.0f);
    v->octave = (float)c[VC_OCTAVE];
    v->coarse = (float)c[VC_PIT_CRS];
    v->fine = (float)c[VC_PIT_FINE] / 100.0f;
    v->note = 69;
    v->velocity = 100;
    v->bend_up = (float)c[VC_BEND_UP] * 100.0f + (float)c[VC_BEND_FINE_UP];
    v->bend_down = (float)c[VC_BEND_DW] * 100.0f + (float)c[VC_BEND_FINE_DW];
}

/* The stereo image (v->width, 0..1), for what a patch leaves in the middle: a SuperSAW's outer saws to the two sides, a
 * unison's stacks across, two layers of the same waveform one to each side (a detuned pair; octaves a little less), and in a part
 * that plays chords the note placed a little by its pitch, low left, high right. Low notes keep to the middle: nothing
 * of it below ~46 Hz, all of it from ~130 Hz. Balances: the mono sum stays what it was. */
#define WIDTH_LO 30.0f
#define WIDTH_HI 48.0f
static float layer_pair(const va_voice_t *v, int a, int b)
{
    const int16_t *p = v->patch->p[a], *q = v->patch->p[b];
    if (!v->s.pt[0][a] || !v->s.pt[0][b] || v->pair_mode[a >> 1] || v->pair_mode[b >> 1]) return 0.0f;
    int dl = p[VP_LEVEL] - q[VP_LEVEL], dp = p[VP_PIT_CRS] - q[VP_PIT_CRS];
    int same = p[VP_OSC_KIND] == q[VP_OSC_KIND] && p[VP_VA_FORM] == q[VP_VA_FORM] && p[VP_OSC_KIND] != 2
        && dp % 12 == 0 && !p[VP_PAN] && !q[VP_PAN];
    return !same ? 0.0f : dp ? 0.3f : dl > -16 && dl < 16 ? 0.45f : 0.0f;
}
void va_voice_image(va_voice_t *v)
{
    float w = va_clamp(v->width, 0.0f, 1.0f) * va_clamp(((float)v->note + v->octave * 12.0f - WIDTH_LO) / (WIDTH_HI - WIDTH_LO), 0.0f, 1.0f);
    float at = v->spread ? va_clamp(((float)v->note - 62.0f) * (1.0f / 24.0f), -1.0f, 1.0f) * 0.22f * w : 0.0f;
    float p12 = layer_pair(v, 0, 1), p34 = layer_pair(v, 2, 3);
    for (int u = 0; u < v->s.n; u++) {
        /* the stacks outwards from the middle, alternately left and right as far as their detune is, each opposite
         * its mirror (4, 6 and 8 of them leaned left) */
        float x = v->s.n > 1 ? (float)u / (float)(v->s.n - 1) * 2.0f - 1.0f : 0.0f;
        int m = u < v->s.n - 1 - u ? u : v->s.n - 1 - u;
        float uo = (v->s.n > 3 && (m & 1) ? -x : x) * 0.6f * w;
        for (int i = 0; i < 4; i++) {
            va_partial_t *pt = v->s.pt[u][i];
            if (!pt) continue;
            float lo = (i < 2 ? p12 : p34) * ((i ^ (i >> 1)) & 1 ? w : -w);
            pt->pan_to = va_clamp(at + uo + lo, -0.7f, 0.7f);
            pt->wide_to = pt->osc.form == F_SSAW && v->s.n == 1 ? 0.8f * w : 0.0f;
        }
    }
}

void va_voice_note_on(va_voice_t *v, int note, int velocity, uint32_t clock)
{
    v->note = note;
    v->velocity = velocity;
    va_voice_image(v);
    for (int u = 0; u < v->s.n; u++)
        for (int i = 0; i < 4; i++) {           /* (a new note: there at once) */
            va_partial_t *pt = v->s.pt[u][i];
            if (pt) { pt->pan_off = pt->pan_to; pt->osc.width = pt->wide_to; }
        }
    float drift = v->pitch_drift != 0.0f ? (va_random(v->rng) * 2.0f - 1.0f) * v->pitch_drift * V_DRIFT : 0.0f;
    for (int u = 0; u < v->s.n; u++) {
        float off = v->s.uni_size > 1 ? (va_random(v->rng) * 2.0f - 1.0f) * V_UNI_PHASE : 0.0f;
        for (int i = 0; i < 4; i++) if (v->s.pt[u][i]) v->s.pt[u][i]->drift_cents = drift;
        for (int i = 0; i < 4; i++) {
            va_partial_t *pt = v->s.pt[u][i];
            if (!pt) continue;
            float ph = v->phase_lock ? 0.0f : va_random(v->rng);
            partial_note_on(pt, velocity, frac1(ph + off + 1.0f), clock, note);
        }
    }
}
void va_voice_set_rng(va_voice_t *v, uint32_t *rng)
{
    v->rng = rng;
    for (int u = 0; u < v->s.n; u++)
        for (int i = 0; i < 4; i++) {
            va_partial_t *pt = v->s.pt[u][i];
            if (pt) pt->rng = pt->osc.rng = pt->lfo1.rng = pt->lfo2.rng = pt->drift.rng = rng;
        }
}

void va_voice_note_off(va_voice_t *v, int pedal)
{
    v->pedal_held = pedal;
    for (int u = 0; u < v->s.n; u++)
        for (int i = 0; i < 4; i++) {
            va_partial_t *pt = v->s.pt[u][i];
            if (pt && !(pedal && pt->rx_hold)) partial_note_off(pt);
        }
}
void va_voice_pedal_up(va_voice_t *v)
{
    if (!v->pedal_held) return;
    v->pedal_held = 0;
    for (int u = 0; u < v->s.n; u++)
        for (int i = 0; i < 4; i++)
            if (v->s.pt[u][i] && v->s.pt[u][i]->rx_hold) partial_note_off(v->s.pt[u][i]);
}
int va_voice_done(const va_voice_t *v)
{
    for (int u = 0; u < v->s.n; u++)
        for (int i = 0; i < 4; i++)
            if (v->s.pt[u][i] && !partial_done(v->s.pt[u][i])) return 0;
    return 1;
}

int va_voice_faint(const va_voice_t *v)         /* let go, and every partial's amp envelope below -54 dB */
{
    for (int u = 0; u < v->s.n; u++)
        for (int i = 0; i < 4; i++) {
            const va_partial_t *pt = v->s.pt[u][i];
            if (pt && !partial_done(pt) && !(pt->started && pt->heard && pt->aenv.released && pt->aenv.value < 0.002f)) return 0;
        }
    return 1;
}

/* One stack's partials over n samples into the voice's bus: modulators 2 and 4 first (the reference's order), keeping
 * what their carriers read, then carriers 1 and 3. Per sample the bus sums in the reference's order. */
static void stack_render(va_voice_t *v, int u, float hz, float bend_c, float expr, va_scratch_t *sc, float *left, float *right,
                         float g, int at, int n, int pairs)
{
    const va_ctl_t *ctl = v->ctl;
    va_partial_t **P = v->s.pt[u];
    float sdet = v->s.detune[u];
    float *bl = left + at, *br = right + at;
    static const va_in_t plain = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int k = 1; k < 4; k += 2) {
        va_partial_t *mod = P[k];
        if (!mod || !(pairs >> (k >> 1) & 1)) continue;
        int pair = k >> 1, mode = v->pair_mode[pair];
        int carrier = mode != 0 && P[k - 1];
        va_out_t o = {0, 0, 0, 0, 0, g};
        if (carrier && mode == 2) o.y = sc->y[pair] + at;
        if (carrier && mode >= 3) o.osc = sc->osc[pair] + at;
        if (carrier && mode == 1) o.sync = sc->sync[pair] + at;
        if (!carrier || mode == 1) { o.bl = bl; o.br = br; }
        partial_render(mod, hz, sdet + (mod->rx_bend ? bend_c : 0.0f), mod->rx_expr ? expr : 1.0f, ctl, &plain, &o, n);
    }
    for (int k = 0; k < 4; k += 2) {
        va_partial_t *car = P[k];
        if (!car || !(pairs >> (k >> 1) & 1)) continue;
        int pair = k >> 1, mode = v->pair_mode[pair];
        va_partial_t *mod = mode != 0 ? P[k + 1] : 0;
        va_in_t in = plain;
        if (mod && mode == 1) in.sy = sc->sync[pair] + at;
        else if (mod && mode == 2) {
            in.mode = 1; in.y2 = sc->y[pair] + at; in.ring = v->ring[pair]; in.r1 = v->r1[pair]; in.r2 = v->r2[pair];
        } else if (mod && mode >= 3) {
            in.mode = mode == 3 ? 2 : 3; in.m2 = sc->osc[pair] + at;
            in.xc = v->xdepth[pair]; in.x2pm = v->x2pm[pair]; in.x1 = v->x1[pair]; in.x2 = v->x2[pair];
        }
        va_out_t o = {0, 0, 0, bl, br, g};
        partial_render(car, hz, sdet + (car->rx_bend ? bend_c : 0.0f), car->rx_expr ? expr : 1.0f, ctl, &in, &o, n);
    }
}

static void voice_process(va_voice_t *v, float *left, float *right, int n, va_scratch_t *sc, int lane, int lanes);
/* a voice whose partials make two groups (1-2 and 3-4, each with a partial): its lanes can share them */
static int split_pairs(const va_voice_t *v)
{
    return (v->s.pt[0][0] || v->s.pt[0][1]) && (v->s.pt[0][2] || v->s.pt[0][3]);
}
int va_voice_lanes(const va_voice_t *v) { return v->s.n > 1 || split_pairs(v) ? 2 : 1; }
/* the lane of unit w (stack w >> 1, pair w & 1 when split by pairs; else stack w): the pairs alternate by stack, so
 * a voice whose pairs differ in weight (2 partials and 1) still loads both lanes alike */
static int unit_lane(int w, int sp, int lanes)
{
    return (sp ? (w >> 1) + (w & 1) : w) % lanes;
}
int va_partial_lane(const va_voice_t *v, int u, int i, int lanes)   /* the lane partial i of stack u renders on */
{
    int sp = split_pairs(v);
    return unit_lane(sp ? 2 * u + (i >= 2) : u, sp, lanes);
}
void va_voice_process(va_voice_t *v, float *left, float *right, int n, va_scratch_t *sc)
{
    voice_process(v, left, right, n, sc, 0, 1);
}
/* a voice on several lanes (a voice too heavy for one core, on both): lane takes its share of the voice's units, a
 * unit a stack's pair of partials (1-2 or 3-4) when the voice has both, else a whole stack. Each lane adds its
 * share; the voice is the sum of its lanes. Both read the voice (its pitch, its glide) and write only their own
 * units' partials. va_voice_lanes: 2 when there is something to share. */
void va_voice_process_lane(va_voice_t *v, float *left, float *right, int n, va_scratch_t *sc, int lane, int lanes)
{
    voice_process(v, left, right, n, sc, lane, lanes);
}
static void voice_process(va_voice_t *v, float *left, float *right, int n, va_scratch_t *sc, int lane, int lanes)
{
    const va_ctl_t *ctl = v->ctl;
    float hz = 440.0f * va_exp2(((float)v->note - 69.0f + v->octave * 12.0f + v->coarse + v->fine + v->glide) / 12.0f);
    float g = v->tone_level * VOICE_GAIN * va_exp2(V_UNI_GAIN * (float)(v->s.uni_size - 1) / 20.0f * 3.32192809f);
    float b = ctl ? ctl->bend : 0.0f;
    float bend_c = b >= 0.0f ? b * v->bend_up : b * v->bend_down;
    float expr = ctl && ctl->cc_set[11] ? ctl->cc[11] * ctl->cc[11] : 1.0f;
    if (n > VA_BLOCK) n = VA_BLOCK;
    if (v->interleave) {        /* per-sample randomness: one sample at a time, the reference's order of random draws */
        int sp = lanes > 1 && split_pairs(v);
        for (int i = 0; i < n; i++)
            for (int w = 0; w < (sp ? 2 : 1) * v->s.n; w++)
                if (unit_lane(w, sp, lanes) == lane) stack_render(v, sp ? w >> 1 : w, hz, bend_c, expr, sc, left, right, g, i, 1, sp ? 1 << (w & 1) : 3);
    } else if (lanes == 1) {
        for (int u = 0; u < v->s.n; u++) stack_render(v, u, hz, bend_c, expr, sc, left, right, g, 0, n, 3);
    } else {
        /* the lanes' share: (stack, pair) units in turn when the voice has both pairs, else whole stacks */
        int sp = split_pairs(v);
        for (int w = 0; w < (sp ? 2 : 1) * v->s.n; w++)
            if (unit_lane(w, sp, lanes) == lane) stack_render(v, sp ? w >> 1 : w, hz, bend_c, expr, sc, left, right, g, 0, n, sp ? 1 << (w & 1) : 3);
    }
}

/* -- a sounding voice's settings, again from its patch (an editor's change, heard at once). Its state runs on:
 * oscillator phases, envelope stages, LFO phases, filter memories (reset only when the filter's kind changes). What
 * only a note-on decides stays: the partials taking part, unison size, delays, key / velocity windows. */
SMALL static void partial_refresh(va_partial_t *pt)
{
    const int16_t *c = pt->cfg;
    va_osc_t *o = &pt->osc;
    int form = c[VP_OSC_KIND] == 2 ? F_NOISE : c[VP_OSC_KIND] == 1 ? F_SSAW : c[VP_VA_FORM];
    if (form != o->form) {
        o->form = form;
        rt_prepare(o);
        o->hz_last = -1.0f;
        o->fat_a = 0.5f;
        o->sdet_set = 0;
        if (form == F_SSAW) { ssaw_reset(o); o->hg_hz = -1.0f; }
    }
    pt->ssaw_detune = (float)c[VP_SSAW_DETUNE];
    pt->fat = (float)c[VP_FAT];
    pt->wav_gain = va_exp2((float)(c[VP_WAV_GAIN] - 2));
    /* the matrix: its routes anew (an edited route is heard at once; one taken away leaves no modulation behind) */
    {
        int had_fat = pt->fat_route;
        routes_build(pt);
        for (int i = 0; i < MX_COUNT; i++) pt->mod[i] = 0.0f;
        if (had_fat && !pt->fat_route && form != F_SSAW && form != F_NOISE) osc_set_fat(o, pt->fat);
    }
    /* (a matrix route on FAT or the detune sets them at each control step, from these) */
    if (form != F_SSAW && form != F_NOISE && !pt->fat_route) osc_set_fat(o, pt->fat);
    float bpw = 0.5f + (float)(c[VP_PW] - 64) / 127.0f;
    if (bpw != pt->base_pw) {                       /* a new PW: moved by as much, the modulation on it kept */
        o->pw += bpw - pt->base_pw;
        pt->base_pw = bpw;
        osc_pw_changed(o);
    }
    pt->pwm_depth = (float)c[VP_PWM_DEPTH];
    if (!pt->pw_route && pt->pwm_depth == 0.0f && o->pw != pt->base_pw) { o->pw = pt->base_pw; osc_pw_changed(o); }
    o->pw_locked = o->pw == 0.5f && pt->pwm_depth == 0.0f && !pt->pw_route;
    pt->att = (float)c[VP_OSC_ATT] / 255.0f;
    pt->coarse = (float)c[VP_PIT_CRS];
    pt->fine = (float)c[VP_PIT_FINE] / 100.0f;
    pt->level_raw = (float)c[VP_LEVEL];
    pt->level = (pt->level_raw / 127.0f) * (pt->level_raw / 127.0f);
    float pan = va_max(-1.0f, (float)c[VP_PAN] / 63.0f);
    pt->base_pan += pan - pt->static_pan;           /* (keeps a PAN_RND offset) */
    pt->static_pan = pan;
    pt->level_vsens = (float)c[VP_LEVEL_VSENS] / 100.0f;
    /* the filter */
    int fmode = c[VP_FMODE], adsr = c[VP_ADSR] != 0;
    if (fmode != pt->fmode || c[VP_SVF_TYPE] != pt->svf_type || c[VP_POLES] != pt->poles || (c[VP_VCF_TYPE] & 3) != pt->vcf) {
        if (fmode != pt->fmode) {
            for (int k = 0; k < 4; k++) pt->ls[k] = 0.0f;
            pt->tlow[0] = pt->tlow[1] = pt->tband[0] = pt->tband[1] = 0.0f;
        }
        pt->fmode = fmode; pt->svf_type = c[VP_SVF_TYPE]; pt->poles = c[VP_POLES]; pt->vcf = c[VP_VCF_TYPE] & 3;
        pt->ramp_init = 0;                          /* the coefficients anew, no ramp from the other kind's */
        pt->cut_last = -1.0f;
    }
    int hpf_cut = c[VP_HPF_CUTOFF];
    pt->has_hpf = fmode == 1 && hpf_cut > 0;
    if (pt->has_hpf) {
        float hz = va_exp2(interp(VCF_HPF_LOGHZ, VCF_HPF_LOGHZ_N, (float)hpf_cut));
        pt->hp_g = va_tan(VA_PI * va_min(hz, VA_SR * 0.49f) * INV_SR);
        pt->hp_leak = va_exp2(interp(VCF_HPF_LEAK, VCF_HPF_LEAK_N, (float)hpf_cut) / 20.0f * 3.32192809f);
        pt->hp_gain = va_exp2(interp(VCF_HPF_GAIN, VCF_HPF_GAIN_N, (float)hpf_cut) / 20.0f * 3.32192809f);
    }
    pt->vcf_gc = (float)c[VP_VCF_GC] / 127.0f;
    pt->cutoff = (float)c[VP_CUTOFF];
    pt->reso = (float)c[VP_RESO];
    pt->cutoff_vsens = (float)c[VP_CUTOFF_VSENS] / 63.0f * VSENS_CUT;
    pt->cutoff_kf = (float)c[VP_CUTOFF_KF] / 100.0f;
    pt->kf_base_hz = 440.0f * va_exp2(((float)c[VP_CUTOFF_KF_BP] - 69.0f) / 12.0f);
    pt->inv_insat = VCF_INSAT[pt->vcf] != 0.0f ? 1.0f / VCF_INSAT[pt->vcf] : 0.0f;
    pt->cut_last = -1.0f;                           /* (cut, reso: their coefficients at the next control step) */
    /* the envelopes: their stages and levels go on; a held sustain moves to a new level over the decay time */
    float s_amp = pt->aenv.L[3], s_f = pt->fenv.L[3], s_p = pt->penv.L[3];
    pt->adsr = adsr;
    env_params(&pt->aenv, &c[VP_AENV_T1], &c[VP_AENV_L1], 1, adsr, 1023.0f);
    env_params(&pt->fenv, &c[VP_FENV_T1], &c[VP_FENV_L0], 0, adsr, 1023.0f);
    env_params(&pt->penv, &c[VP_PENV_T1], &c[VP_PENV_L0], 0, adsr, 511.0f);
    va_env_t *E[3] = {&pt->aenv, &pt->fenv, &pt->penv};
    float S[3] = {s_amp, s_f, s_p};
    for (int k = 0; k < 3; k++)
        if (E[k]->at_sustain && E[k]->L[3] != S[k]) { E[k]->at_sustain = 0; E[k]->from = E[k]->level; E[k]->n = 0; }
    pt->penv_depth = (float)c[VP_PENV_DEPTH];
    pt->fenv_depth = (float)c[VP_FENV_DEPTH];
    lfo_params(&pt->lfo1, &c[VP_LFO1_FORM]);
    lfo_params(&pt->lfo2, &c[VP_LFO2_FORM]);
    int src[8] = {0}, dst[MX_COUNT] = {0};
    for (int r = 0; r < pt->nroutes; r++) { if (pt->routes[r].src < 8) src[pt->routes[r].src] = 1; dst[pt->routes[r].dst] = 1; }
    pt->use_l1 = pt->lfo1.pitch != 0.0f || pt->lfo1.flt_depth != 0.0f || pt->lfo1.amp_depth != 0.0f
              || pt->lfo1.pan_depth != 0.0f || pt->lfo1.form == 8 || src[3]
              || dst[MX_PIT_LFO1] || dst[MX_FLT_LFO1] || dst[MX_AMP_LFO1];
    pt->use_l2 = pt->lfo2.pitch != 0.0f || pt->lfo2.flt_depth != 0.0f || pt->lfo2.amp_depth != 0.0f
              || pt->lfo2.pan_depth != 0.0f || pt->lfo2.form == 8 || src[4] || pt->pwm_depth != 0.0f
              || dst[MX_PIT_LFO2] || dst[MX_FLT_LFO2] || dst[MX_AMP_LFO2] || dst[MX_PWM];
    pt->use_pe = pt->penv_depth != 0.0f || src[5];
    pt->use_fe = pt->fenv_depth != 0.0f || src[6];
    pt->pexp_last = 1e30f;                          /* the pitch anew */
}

void va_voice_recut(va_voice_t *v)               /* only its partials' CUTOFF, from the patch */
{
    for (int u = 0; u < v->s.n; u++)
        for (int i = 0; i < 4; i++) if (v->s.pt[u][i]) v->s.pt[u][i]->cutoff = (float)v->s.pt[u][i]->cfg[VP_CUTOFF];
}
SMALL void va_voice_refresh(va_voice_t *v)
{
    const int16_t *c = v->patch->c;
    v->tone_level = ((float)c[VC_LEVEL] / 127.0f) * ((float)c[VC_LEVEL] / 127.0f);
    v->octave = (float)c[VC_OCTAVE];
    v->coarse = (float)c[VC_PIT_CRS];
    v->fine = (float)c[VC_PIT_FINE] / 100.0f;
    v->bend_up = (float)c[VC_BEND_UP] * 100.0f + (float)c[VC_BEND_FINE_UP];
    v->bend_down = (float)c[VC_BEND_DW] * 100.0f + (float)c[VC_BEND_FINE_DW];
    v->uni_detune = (float)c[VC_UNISON_DETN] * V_UNI_DETUNE;
    for (int u = 0; u < v->s.n; u++) {
        float spread = v->s.uni_size > 1 ? ((float)u / (float)(v->s.uni_size - 1)) * 2.0f - 1.0f : 0.0f;
        v->s.detune[u] = spread * v->uni_detune;
        for (int i = 0; i < 4; i++) if (v->s.pt[u][i]) partial_refresh(v->s.pt[u][i]);
    }
    for (int k = 0; k < 2; k++) {
        v->pair_mode[k] = c[k ? VC_PAIR34 : VC_PAIR12];
        v->ring[k] = (float)c[k ? VC_RING34 : VC_RING12] / 127.0f;
        v->r1[k] = (float)c[k ? VC_RING_OSC3 : VC_RING_OSC1] / 127.0f;
        v->r2[k] = (float)c[k ? VC_RING_OSC4 : VC_RING_OSC2] / 127.0f;
        v->xdepth[k] = (float)c[k ? VC_XMOD34_DEPTH : VC_XMOD12_DEPTH];
        v->x1[k] = (float)c[k ? VC_XMOD_OSC3 : VC_XMOD_OSC1] / 127.0f;
        v->x2[k] = (float)c[k ? VC_XMOD_OSC4 : VC_XMOD_OSC2] / 127.0f;
        v->x2pm[k] = interp(ST_XMOD2, ST_XMOD2_N, (float)c[k ? VC_XMOD2_34 : VC_XMOD2_12]);
    }
}

/* -- what an editor shows: the engine's units for raw values */
float va_unit_cutoff_hz(int vcf_model, int cutoff) { return vcf_hz(vcf_model & 3, (float)cutoff); }
float va_unit_hpf_hz(int v) { return va_exp2(interp(VCF_HPF_LOGHZ, VCF_HPF_LOGHZ_N, (float)v)); }
float va_unit_env_s(int kind, int v)                /* 0 amp attack, 1 ADSR attack, 2 amp time, 3 amp release, 4 pitch / filter time */
{
    switch (kind) {
    case 0: return env_seconds(ENV_ATTACK, ENV_ATTACK_N, (float)v, 0.0f);
    case 1: return env_seconds(ENV_ADSR_ATTACK, ENV_ADSR_ATTACK_N, (float)v, 0.0f);
    case 2: return env_seconds(ENV_TIME, ENV_TIME_N, (float)v, 0.0f);
    case 3: return env_seconds(ENV_TIME, ENV_TIME_N, (float)v, ENV_RELEASE0);
    default: return v ? env_seconds(ENV_TIME, ENV_TIME_N, (float)v, 1e-4f) : 0.0f;
    }
}
float va_unit_lfo_hz(int rate, int sync, int note)
{
    if (sync && note >= 0 && note < NOTE_N) return 1.0f / (NOTE_SEC120[note] * TEMPO_K);
    return lfo_hz((float)rate);
}
float va_unit_lfo_pitch(int depth) { return lfo_pitch((float)depth); }
float va_unit_penv_semis(int depth) { return depth ? va_sign((float)depth) * interp(ENV_PDEPTH, ENV_PDEPTH_N, va_abs((float)depth)) : 0.0f; }

/* -- no wave tables: every waveform is drawn at run time (the API stays, with nothing to build) */
int va_tables_extend(va_tbuild_t *t, int form) { (void)t; (void)form; return -1; }
int va_tables_has(int form) { (void)form; return 1; }
int va_tables_form(const int16_t *c) { (void)c; return -1; }
int va_tables_words_for_form(int form) { (void)form; return 0; }
SMALL int va_tables_begin(va_tbuild_t *t, const va_patch_t *p, int16_t *pool, int words)
{
    (void)p; (void)pool; (void)words;
    __builtin_memset(t, 0, sizeof *t);
    t->f = 9;
    return 0;
}
int va_tables_step(va_tbuild_t *t) { (void)t; return 1; }
int va_tables_build(const va_patch_t *p, int16_t *pool, int words) { (void)p; (void)pool; (void)words; return 0; }

/* -- a partial's filter as a magnitude response (an editor's curve): the model render() runs, linear (the ladder's
 * saturation left out), at its coefficients for this cutoff (in CUTOFF units) and the patch's resonance, slope,
 * type, highpass; reso < 0: the patch's (else a note's, moved by the matrix). hz[n] frequencies, db[n] out. Main loop only: it runs the coefficient laws and complex math. */
typedef struct { float re, im; } cx;
static cx cmul(cx a, cx b) { cx r = {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re}; return r; }
static cx cdiv(cx a, cx b) { float d = b.re * b.re + b.im * b.im; cx r = {(a.re * b.re + a.im * b.im) / d, (a.im * b.re - a.re * b.im) / d}; return r; }
static cx cadd(cx a, cx b) { cx r = {a.re + b.re, a.im + b.im}; return r; }
static cx csc(cx a, float k) { cx r = {a.re * k, a.im * k}; return r; }
static float cabs2(cx a) { return a.re * a.re + a.im * a.im; }
/* the TPT one-pole lowpass at G = g/(1+g): y = G(x - s) + s, s' = 2y - s  ->  H = G (1 + z^-1) / (1 - (1 - 2G) z^-1) */
static cx tpt_lp(float G, cx zi)
{
    cx one = {1.0f, 0.0f}, num = csc(cadd(one, zi), G), den = cadd(one, csc(zi, -(1.0f - 2.0f * G)));
    return cdiv(num, den);
}
/* one Chamberlin stage: low += F band; high = x - low - q band; band += F high  ->  its type's output */
static cx svf(float F, float q, int type, cx zi)
{
    cx one = {1.0f, 0.0f}, D = cadd(one, csc(zi, -1.0f));
    cx den = cadd(cadd(csc(D, 1.0f / F), cdiv(csc(zi, F), D)), csc(zi, q));
    cx B = cdiv(one, den), Lo = cdiv(csc(cmul(zi, B), F), D), Hi = csc(cmul(B, D), 1.0f / F);
    if (type == T_HPF) return Hi;
    if (type == T_BPF) return B;
    if (type == T_PKG) return cadd(cadd(Lo, Hi), csc(B, SVF_PKG));
    return Lo;
}
void va_filter_curve(const int16_t *c, float cut, float reso, const float *hz, int n, float *db)
{
    if (reso < 0.0f) reso = (float)c[VP_RESO];
    cut = va_clamp(cut, 0.0f, 1023.0f);
    if (c[VP_FMODE] == 1) {
        int model = c[VP_VCF_TYPE] & 3, poles = c[VP_POLES];
        float k = vcf_k(model, reso), g = coef_at(VCF_G[model], cut), G = g / (1.0f + g);
        float gc = 1.0f + VCF_GC_K * ((float)c[VP_VCF_GC] / 127.0f) * k;
        int hpf = c[VP_HPF_CUTOFF] > 0;
        float hg = 0.0f, leak = 0.0f, hgain = 1.0f;
        if (hpf) {
            float hhz = va_exp2(interp(VCF_HPF_LOGHZ, VCF_HPF_LOGHZ_N, (float)c[VP_HPF_CUTOFF])), h = va_tan(VA_PI * va_min(hhz, VA_SR * 0.49f) * INV_SR);
            hg = h / (1.0f + h);
            leak = va_exp2(interp(VCF_HPF_LEAK, VCF_HPF_LEAK_N, (float)c[VP_HPF_CUTOFF]) / 20.0f * 3.32192809f);
            hgain = va_exp2(interp(VCF_HPF_GAIN, VCF_HPF_GAIN_N, (float)c[VP_HPF_CUTOFF]) / 20.0f * 3.32192809f);
        }
        for (int i = 0; i < n; i++) {
            float w = VA_TAU * va_min(hz[i], VA_SR * 0.499f) * INV_SR;
            cx zi = {va_cos(w), -va_sin(w)}, one = {1.0f, 0.0f};
            cx h1 = tpt_lp(G, zi), h2 = cmul(h1, h1), h4 = cmul(h2, h2), hp = poles == 2 ? h2 : poles == 3 ? cmul(h2, h1) : h4;
            cx H = csc(cdiv(hp, cadd(one, csc(h4, k))), gc);
            if (hpf) {                              /* (x - lp + leak x) gain, before the ladder */
                cx lp = tpt_lp(hg, zi), hh = csc(cadd(cadd(one, csc(lp, -1.0f)), (cx){leak, 0.0f}), hgain);
                H = cmul(H, hh);
            }
            db[i] = 10.0f * va_log2(cabs2(H) + 1e-20f) * 0.301029996f;
        }
        return;
    }
    int type = c[VP_SVF_TYPE], four = c[VP_POLES] == 4;
    if (type == T_OFF) { for (int i = 0; i < n; i++) db[i] = 20.0f * va_log2(SVF_GAIN) * 0.301029996f; return; }
    float F, q, qf;
    svf_coefs(0.0f, cut, reso, type, &F, &q, &qf);
    int ot = type == T_LPF2 || type == T_LPF3 ? T_LPF : type;
    float gain = type == T_PKG ? SVF_PKGGAIN : SVF_GAIN;
    for (int i = 0; i < n; i++) {
        float w = VA_TAU * va_min(hz[i], VA_SR * 0.499f) * INV_SR;
        cx zi = {va_cos(w), -va_sin(w)};
        cx H = csc(svf(F, q, ot, zi), gain);
        if (four) H = cmul(H, svf(va_min(F, 1.0f), qf, ot, zi));
        db[i] = 10.0f * va_log2(cabs2(H) + 1e-20f) * 0.301029996f;
    }
}

/* -- a partial's oscillator as harmonics (an editor's picture): harmonic k+1's level in dB, the strongest 0, for a
 * note (MIDI): its form drawn once over 256 points at the patch's PW (not band-limited) and its Fourier series up to
 * the note's Nyquist; a SuperSAW as a saw. Returns how many (0: noise). Main loop only. */
int va_harmonics(const int16_t *c, float note, float *db, int max)
{
    enum { NPT = 256 };
    static float cs[NPT];
    static int cs_ok;
    int form = c[VP_OSC_KIND] == 2 ? -1 : c[VP_OSC_KIND] == 1 ? F_SAW : c[VP_VA_FORM];
    if (form < 0 || form > 8 || max <= 0) return 0;
    if (!cs_ok) { for (int i = 0; i < NPT; i++) cs[i] = va_cos(VA_TAU * (float)i / (float)NPT); cs_ok = 1; }
    va_osc_t o;
    __builtin_memset(&o, 0, sizeof o);
    o.form = form; o.fat_a = 0.5f;
    o.pw = c[VP_OSC_KIND] == 1 ? 0.5f : 0.5f + (float)(c[VP_PW] - 64) / 127.0f;
    osc_pw_changed(&o);
    float w[NPT], f0 = 440.0f * va_exp2((note - 69.0f) / 12.0f), top = -1e9f;
    for (int i = 0; i < NPT; i++) w[i] = rt_raw(&o, form, ((float)i + 0.5f) / (float)NPT);
    int n = 0;
    for (; n < max && n < NPT / 2 - 1 && f0 * (float)(n + 1) < VA_SR * 0.5f; n++) {
        float re = 0.0f, im = 0.0f;
        for (int i = 0; i < NPT; i++) {
            int k = (i * (n + 1)) & (NPT - 1);
            re += w[i] * cs[k];
            im += w[i] * cs[(k + NPT - NPT / 4) & (NPT - 1)];
        }
        float a = (re * re + im * im) * (4.0f / (float)(NPT * NPT));
        db[n] = a > 1e-12f ? 10.0f * va_log2(a) * 0.301029996f : -120.0f;
    }
    for (int k = 0; k < n; k++) top = va_max(top, db[k]);
    for (int k = 0; k < n; k++) db[k] -= top;
    return n;
}

/* -- lanes: the voices split between the FM-1's two cores --------------------------------------------------------------- */
void va_render_lane(va_voice_t *const *voices, int n, int lane, int lanes, float *L, float *R, int frames, va_scratch_t *sc)
{
    for (int i = 0; i < frames; i++) L[i] = R[i] = 0.0f;
    for (int v = lane; v < n; v += lanes)
        if (voices[v]) va_voice_process(voices[v], L, R, frames, sc);
}
void va_mix_lanes(float *L, float *R, const float *L1, const float *R1, int frames)
{
    for (int i = 0; i < frames; i++) { L[i] = L[i] + L1[i]; R[i] = R[i] + R1[i]; }
}

/* -- controllers --------------------------------------------------------------------------------------------------------- */
void va_ctl_reset(va_ctl_t *c) { __builtin_memset(c, 0, sizeof *c); }
void va_ctl_midi(va_ctl_t *c, uint32_t st, uint32_t d1, uint32_t d2)
{
    switch (st & 0xF0u) {
    case 0xB0: c->cc[d1 & 127] = (float)d2 / 127.0f; c->cc_set[d1 & 127] = 1; break;
    case 0xE0: { int v = (int)((d2 << 7) | d1) - 8192; c->bend = v >= 0 ? (float)v / 8191.0f : (float)v / 8192.0f; break; }
    case 0xD0: c->aft = (float)d1 / 127.0f; break;
    case 0xA0: c->aft = (float)d2 / 127.0f; break;
    }
}

