/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Javier (Animatek)
 * Open303 parts: Copyright (c) Robin Schmidt (www.rs-met.com), MIT licence (see LICENSE-open303.txt).
 *
 * Ported from atek303/dsp/atek_voice.c of animatek/FM1-Animatek 564b7a0, as carried in fm1-dock's
 * modules/atek303 (fm1-dock commit c65beebc17d633dc19a22a96dcb5ec6f254b5819); the changes are listed in acid_voice.h. The names follow the C++ originals (rosic's Open303,
 * ATEK303's AtekOsc / AtekFilter / Atek303) so the two can be read side by side. */
#include "acid_voice.h"
#include "fastmath.h"

#define OS 4                                   /* Open303's oversampling */
#define FIXED_VOLUME_DB (-6.0f)
#define OUTPUT_LEVEL 5.0f                      /* the module's volts */
#define SAT 7.0f                               /* the output saturation at extras 1 (ATEK's soft) */
#define OTA_HEADROOM 0.6f                      /* the OTA BA662A at extras 1 */
#define ACCENT_TAU_FAST 0.10f
#define ACCENT_TAU_SLOW 0.45f
#define ACCENT_STEP 0.55f
#define ACCENT_DEPTH 0.8f
#define DRIFT_TAU 25.0f
#define CUT_DRIFT 0.015f                       /* ATEK's "subtle" drift, at extras 1 */
#define DAC_CENTS 1.5f
#define DRIFT_CENTS 1.5f
#define FILTER_DRIVE 2.0f                      /* +6 dB */
#define PULSE_WIDTH 0.44f
#define SQUARE_DROOP_HZ 60.0f
#define SAW_RESET_US 20.0f
#define SAW_DROOP_HZ 15.0f
#define SQUARE_SLEW_US 5.0f
#define OSC_GAIN 0.484f
#define CAP_RATIO (33.0f / 18.0f)
#define VT 1.2f
#define FB_HIGHPASS_HZ 150.0f
#define MAX_CUTOFF_HZ 14000.0f
#define K_MAX 40.0f
#define SMOOTH_MS 15.0f                        /* cutoff / resonance / env mod smoothing */
#define WAVE_MS 2.0f                           /* the saw <-> square cross-fade */

/* Open303's 12th-order elliptic quarter-band filter as six biquads: b0, b1, b2, a1, a2 */
static const float AA_SOS[6][5] = {
    {1.3671732100e-04f, 1.8695892579e-04f, 1.3671732100e-04f, -1.5863116559e+00f, 6.4282028140e-01f},
    {1.0000000000e+00f, -3.7140354711e-01f, 1.0000000000e+00f, -1.5620957226e+00f, 7.1615708784e-01f},
    {1.0000000000e+00f, -1.0298242816e+00f, 1.0000000000e+00f, -1.5310700890e+00f, 8.1309516633e-01f},
    {1.0000000000e+00f, -1.2676403937e+00f, 1.0000000000e+00f, -1.5080939976e+00f, 8.9315821803e-01f},
    {1.0000000000e+00f, -1.3628794779e+00f, 1.0000000000e+00f, -1.4983265470e+00f, 9.4752881661e-01f},
    {1.0000000000e+00f, -1.3980247164e+00f, 1.0000000000e+00f, -1.5032624531e+00f, 9.8437474069e-01f},
};

/* --------------------------------------------------------------- helpers --- */
static inline float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline float pitch_to_freq(float pitch)   /* Open303's pitchToFreq, A4 = 440 Hz */
{
    return 440.0f * 0.018581361171917517f * fm_expf(0.057762265046662109f * pitch);
}
static inline float db2amp(float db) { return fm_expf(db * 0.11512925464970228f); }

static inline float bq_rosic(ac_biquad_t *f, float in)
{
    float y = f->b0 * in + f->b1 * f->x1 + f->b2 * f->x2 + f->a1 * f->y1 + f->a2 * f->y2;
    f->x2 = f->x1;
    f->x1 = in;
    f->y2 = f->y1;
    f->y1 = y;
    return y;
}
static void bq_reset(ac_biquad_t *f) { f->x1 = f->x2 = f->y1 = f->y2 = 0.0f; }
static void bq_lowpass12(ac_biquad_t *f, float freq, float q, float sr)
{
    float w = FM_TWO_PI * freq / sr, s = fm_sinf(w), c = fm_cosf(w);
    float alpha = s / (2.0f * q), scale = 1.0f / (1.0f + alpha);
    f->a1 = 2.0f * c * scale;
    f->a2 = (alpha - 1.0f) * scale;
    f->b1 = (1.0f - c) * scale;
    f->b0 = f->b2 = 0.5f * f->b1;
}
static void bq_bandreject(ac_biquad_t *f, float freq, float bw, float sr)
{
    float w = FM_TWO_PI * freq / sr, s = fm_sinf(w), c = fm_cosf(w);
    float x = 0.5f * FM_LN2 * bw * w / s;
    float alpha = s * 0.5f * (fm_expf(x) - fm_expf(-x));
    float scale = 1.0f / (1.0f + alpha);
    f->a1 = 2.0f * c * scale;
    f->a2 = (alpha - 1.0f) * scale;
    f->b0 = scale;
    f->b1 = -2.0f * c * scale;
    f->b2 = scale;
}
static inline float op_run(ac_onepole_t *f, float in)
{
    float y = f->b0 * in + f->b1 * f->x1 + f->a1 * f->y1;
    f->x1 = in;
    f->y1 = y;
    return y;
}
static void op_highpass(ac_onepole_t *f, float fc, float sr)
{
    float x = fm_expf(-FM_TWO_PI * fc / sr);
    f->b0 = 0.5f * (1.0f + x);
    f->b1 = -f->b0;
    f->a1 = x;
}
static void op_allpass(ac_onepole_t *f, float fc, float sr)
{
    float t = fm_tanf(FM_PI * fc / sr), x = (t - 1.0f) / (t + 1.0f);
    f->b0 = x;
    f->b1 = 1.0f;
    f->a1 = -x;
}

static uint32_t xorshift(ac_voice_t *v)
{
    uint32_t x = v->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return v->rng = x;
}
static float gauss(ac_voice_t *v)
{
    float s = 0.0f;
    int i;
    for (i = 0; i < 3; i++)
        s += (float)(xorshift(v) >> 8) * (2.0f / 16777216.0f) - 1.0f;
    return s;
}
static float dac_error_cents(int note)             /* -1 .. +1, fixed per note (unit 0) */
{
    uint32_t h = (uint32_t)note * 2654435761u;
    h ^= h >> 13;
    h *= 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xffffu) / 32768.0f - 1.0f;
}

/* ------------------------------------------------------------ ATEK osc --- */
static void osc_coeffs(ac_voice_t *v)
{
    float sr = OS * v->sr;
    float fc_saw = 1.0f / (FM_TWO_PI * SAW_RESET_US * 1e-6f), fc_sq = 1.0f / (FM_TWO_PI * SQUARE_SLEW_US * 1e-6f);
    v->a_lp_saw = 1.0f - fm_expf(-FM_TWO_PI * fm_minf(fc_saw, 0.45f * sr) / sr);
    v->a_lp_sq = 1.0f - fm_expf(-FM_TWO_PI * fm_minf(fc_sq, 0.45f * sr) / sr);
    v->a_hp_saw = fm_expf(-FM_TWO_PI * SAW_DROOP_HZ / sr);
    v->a_hp_sq = fm_expf(-FM_TWO_PI * SQUARE_DROOP_HZ / sr);
}
static void osc_reset(ac_voice_t *v)
{
    v->ph = 0.0f;
    v->lp_saw = v->lp_sq = 0.0f;
    v->hp_saw_y = v->hp_saw_x = v->hp_sq_y = v->hp_sq_x = 0.0f;
}
static inline float poly_blep(float t, float dt)
{
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}
/* one wave alone (blend 0: saw, 1: square), the other one's states left as they were (see ac_render) */
static inline float osc_saw(ac_voice_t *v)
{
    float saw, inc = v->inc;
    v->ph += inc;
    if (v->ph >= 1.0f)
        v->ph -= 1.0f;
    saw = 2.0f * v->ph - 1.0f - poly_blep(v->ph, inc);
    v->lp_saw += v->a_lp_saw * (saw - v->lp_saw);
    v->hp_saw_y = v->a_hp_saw * (v->hp_saw_y + v->lp_saw - v->hp_saw_x);
    v->hp_saw_x = v->lp_saw;
    return OSC_GAIN * v->hp_saw_y;
}
static inline float osc_square(ac_voice_t *v)
{
    float sq, t_fall, inc = v->inc;
    v->ph += inc;
    if (v->ph >= 1.0f)
        v->ph -= 1.0f;
    sq = (v->ph < v->pw) ? 1.0f : -1.0f;
    sq += poly_blep(v->ph, inc);
    t_fall = v->ph + (1.0f - v->pw);
    if (t_fall >= 1.0f)
        t_fall -= 1.0f;
    sq -= poly_blep(t_fall, inc);
    v->lp_sq += v->a_lp_sq * (sq - v->lp_sq);
    v->hp_sq_y = v->a_hp_sq * (v->hp_sq_y + v->lp_sq - v->hp_sq_x);
    v->hp_sq_x = v->lp_sq;
    return OSC_GAIN * v->hp_sq_y;
}
static inline float osc_sample(ac_voice_t *v)
{
    float saw, sq, t_fall, inc = v->inc;
    v->ph += inc;
    if (v->ph >= 1.0f)
        v->ph -= 1.0f;
    saw = 2.0f * v->ph - 1.0f - poly_blep(v->ph, inc);
    sq = (v->ph < v->pw) ? 1.0f : -1.0f;
    sq += poly_blep(v->ph, inc);
    t_fall = v->ph + (1.0f - v->pw);
    if (t_fall >= 1.0f)
        t_fall -= 1.0f;
    sq -= poly_blep(t_fall, inc);
    v->lp_saw += v->a_lp_saw * (saw - v->lp_saw);
    v->lp_sq += v->a_lp_sq * (sq - v->lp_sq);
    v->hp_saw_y = v->a_hp_saw * (v->hp_saw_y + v->lp_saw - v->hp_saw_x);
    v->hp_saw_x = v->lp_saw;
    v->hp_sq_y = v->a_hp_sq * (v->hp_sq_y + v->lp_sq - v->hp_sq_x);
    v->hp_sq_x = v->lp_sq;
    return OSC_GAIN * (v->hp_saw_y + v->blend * (v->hp_sq_y - v->hp_saw_y));
}

/* --------------------------------------------------------- ATEK filter --- */
static inline float diode(float x) { return VT * fm_tanhf(x * (1.0f / VT)); }
static inline void filt_coeffs(ac_voice_t *v, float cutoff)
{
    float sr = OS * v->sr;
    float fc = fm_maxf(10.0f, fm_minf(fm_minf(cutoff, MAX_CUTOFF_HZ), 0.45f * sr));
    float fx = fc / (sr * 1.4142135623730951f), k_scale, g;
    v->f_b0 = (0.00045522346f + 6.1922189f * fx) / (1.0f + 12.358354f * fx + 4.4156345f * (fx * fx));
    k_scale = fx * (fx * (fx * (fx * (fx * (fx + 7198.6997f) - 5837.7917f) - 476.47308f) + 614.95611f) + 213.87126f)
              + 16.998792f;
    g = k_scale * (1.0f / 17.0f);
    g = (g - 1.0f) * v->f_res + 1.0f;
    v->f_gcomp = g * (1.0f + v->f_res);
    v->f_k = fm_minf(k_scale * v->f_res, K_MAX);
}
static void filt_reset(ac_voice_t *v) { v->y1 = v->y2 = v->y3 = v->y4 = v->fb_hp = v->fb_prev = 0.0f; }
static inline float filt_sample(ac_voice_t *v, float in)
{
    float fb = v->f_k * diode(v->y4), x, b0 = v->f_b0;
    v->fb_hp = v->fb_hp_c * (v->fb_hp + fb - v->fb_prev);
    v->fb_prev = fb;
    x = v->f_drive * in - v->fb_hp;
    v->y1 += CAP_RATIO * b0 * diode(x - v->y1 + v->y2);
    v->y2 += b0 * diode(v->y1 - 2.0f * v->y2 + v->y3);
    v->y3 += b0 * diode(v->y2 - 2.0f * v->y3 + v->y4);
    v->y4 += b0 * diode(v->y3 - 2.0f * v->y4);
    if (!(fm_fabsf(v->y1) + fm_fabsf(v->y2) + fm_fabsf(v->y3) + fm_fabsf(v->y4) < 1e6f))   /* NaN or runaway */
        filt_reset(v);
    return 2.0f * v->f_gcomp * v->y4;
}

/* ------------------------------------------------------------- Open303 --- */
static void env_mod_scaler(ac_voice_t *v)          /* calculateEnvModScalerAndOffset, measured mapping */
{
    const float c0 = 313.8152786059267f, c1 = 2394.411986817546f;
    float e = v->env_mod * 0.01f;
    float c = fm_logf(v->cutoff / c0) / fm_logf(c1 / c0);
    float s_lo = 3.773996325111173f * e + 0.736965594166206f;
    float s_hi = 4.194548788411135f * e + 0.864344900642434f;
    v->env_scaler = (1.0f - c) * s_lo + c * s_hi;
    v->env_offset = 0.048292930943553f * c + 0.294391201442418f;
}
static void main_env_decay(ac_voice_t *v, float tau_ms)
{
    if (tau_ms > 0.001f) {
        v->main_c = fm_expf(-1.0f / (0.001f * tau_ms * v->sr));
        v->main_init = 1.0f / v->main_c;
    }
}
static float env_coeff(const ac_voice_t *v, float ms)
{
    return ms > 0.0f ? 1.0f - fm_expf(-1.0f / (v->sr * 0.001f * ms)) : 1.0f;
}
static void amp_release(ac_voice_t *v, float ms)
{
    v->amp_release_ms = ms;
    v->amp_release_c = env_coeff(v, ms);
}
static void set_accent_and_decay(ac_voice_t *v, int has_accent)
{
    if (has_accent) {
        v->accent_gain = v->accent;
        main_env_decay(v, v->accent_decay);
        amp_release(v, 50.0f);
    } else {
        v->accent_gain = 0.0f;
        main_env_decay(v, v->normal_decay);
        amp_release(v, 1.0f);
    }
}
static void set_freq(ac_voice_t *v)
{
    v->osc_freq = pitch_to_freq(v->note_f + v->tune_st);
    v->log_freq = fm_logf(v->osc_freq);
}
static void trigger_note(ac_voice_t *v, int note, int has_accent)
{
    if (v->idle) {
        int i;
        osc_reset(v);
        filt_reset(v);
        v->hp1.x1 = v->hp1.y1 = v->hp2.x1 = v->hp2.y1 = v->allpass.x1 = v->allpass.y1 = 0.0f;
        bq_reset(&v->notch);
        for (i = 0; i < 6; i++)
            bq_reset(&v->aa[i]);
        bq_reset(&v->declick);
        v->amp_y = 0.0f;
        v->rc2_y = 0.0f;
    }
    set_accent_and_decay(v, has_accent);
    v->note_f = (float)note;
    set_freq(v);
    v->slew_y = v->log_freq;
    v->main_y = v->main_init;                      /* mainEnv.trigger() */
    v->amp_time = 0.0f;                            /* ampEnv.noteOn(true) */
    v->amp_on = 1;
    v->idle = 0;
    v->coef_now = 1;
}
static void slide_to_note(ac_voice_t *v, int note, int has_accent)
{
    v->note_f = (float)note;
    set_freq(v);
    set_accent_and_decay(v, has_accent);
    v->idle = 0;
    v->coef_now = 1;
}
static void amp_note_off(ac_voice_t *v)
{
    v->amp_on = 0;
    v->amp_time = v->amp_decay_ms + v->amp_inc;
}
static inline float amp_sample(ac_voice_t *v)
{
    float y = v->amp_y;
    if (v->amp_time <= 0.0f) {
        y = 1.0f;
        v->amp_time += v->amp_inc;
    } else if (v->amp_time <= v->amp_decay_ms) {
        y -= v->amp_decay_c * y;
        v->amp_time += v->amp_inc;
    } else if (v->amp_on)
        y -= v->amp_decay_c * y;
    else {
        y -= v->amp_release_c * y;
        v->amp_time += v->amp_inc;
    }
    return v->amp_y = y;
}

/* ---------------------------------------------------- the module's part --- */
static float accent_amount(const ac_voice_t *v) { return 0.5f * v->acc_fast + 0.5f * v->acc_slow; }
static float effective_accent(const ac_voice_t *v)   /* percent */
{
    float base = 100.0f * v->param[AC_ACCENT];
    return fm_minf(100.0f, base * (1.0f + ACCENT_DEPTH * accent_amount(v)));
}
static float tune_semitones(float knob)            /* CC 3: 0 -> -12, 64 -> 0, 127 -> +12 */
{
    float x = knob * 127.0f - 64.0f;
    return x < 0.0f ? x * (12.0f / 64.0f) : x * (12.0f / 63.0f);
}
static void set_extras(ac_voice_t *v)
{
    float xk = 2.0f * v->param[AC_EXTRAS];
    v->xk = xk;
    if (xk > 0.0001f) {
        v->ota = OTA_HEADROOM / xk;
        v->sat = SAT / xk;
    } else {
        v->ota = v->sat = 0.0f;
        v->xk = 0.0f;
    }
}
static void set_slide(ac_voice_t *v)               /* tau 60 .. 120 ms */
{
    float tau = 60.0f * fm_exp2f(v->param[AC_SLIDE]);
    v->slew_coeff = fm_expf(-1.0f / (v->sr * 0.001f * tau));
}
static void update_params(ac_voice_t *v)           /* Atek303::updateParams, every 16 samples */
{
    float cut_hz, x, e, dt, bend, tune, k_s = v->k_smooth, wt;
    tune = tune_semitones(v->param[AC_TUNING]);
    /* the smoothed knobs */
    v->cut_s += k_s * (v->param[AC_CUTOFF] - v->cut_s);
    v->res_s += k_s * (v->param[AC_RESONANCE] - v->res_s);
    v->env_s += k_s * (v->param[AC_ENVMOD] - v->env_s);
    cut_hz = 314.0f * fm_powf(2394.0f / 314.0f, v->cut_s);
    if (v->xk > 0.0f)
        cut_hz *= 1.0f + v->drift_cut * CUT_DRIFT * v->xk;
    v->cutoff = cut_hz;
    v->f_res = clampf(v->res_s, 0.0f, 1.0f);
    x = v->env_s;
    v->env_mod = 100.0f * x * x * x;               /* the log pot VR5 */
    env_mod_scaler(v);
    v->normal_decay = 200.0f * fm_exp2f(3.3219281f * v->param[AC_DECAY]);   /* 200 * 10^knob ms */
    v->accent_decay = 200.0f;
    v->accent = 0.01f * effective_accent(v);
    /* the wave: saw (< 0.5) or square, cross-faded */
    wt = v->param[AC_WAVE] >= 0.5f ? 1.0f : 0.0f;
    if (v->blend <= 0.0f && wt > 0.0f) {          /* a fade starts: the wave that was not running from rest */
        v->lp_sq = v->hp_sq_y = v->hp_sq_x = 0.0f;
    } else if (v->blend >= 1.0f && wt < 1.0f) {
        v->lp_saw = v->hp_saw_y = v->hp_saw_x = 0.0f;
    }
    if (v->blend < wt)
        v->blend = fm_minf(wt, v->blend + v->k_wave);
    else if (v->blend > wt)
        v->blend = fm_maxf(wt, v->blend - v->k_wave);
    /* the drift's random walk, and the bend it gives */
    dt = 16.0f / v->sr;
    e = fm_sqrtf(dt) * 0.25f;
    v->drift_pitch = clampf(v->drift_pitch - v->drift_pitch * (dt / DRIFT_TAU) + gauss(v) * e, -3.0f, 3.0f);
    v->drift_cut = clampf(v->drift_cut - v->drift_cut * (dt / DRIFT_TAU) + gauss(v) * e, -3.0f, 3.0f);
    bend = 0.0f;
    if (v->xk > 0.0f) {
        bend = (dac_error_cents(v->held_note < 0 ? 60 : v->held_note) * DAC_CENTS
                + v->drift_pitch * DRIFT_CENTS) * v->xk * 0.01f;
        v->pitch_wheel = fm_exp2f(bend * (1.0f / 12.0f));
    } else
        v->pitch_wheel = 1.0f;
    if (tune != v->tune_st) {                      /* the tuning knob moves a held note */
        v->tune_st = tune;
        set_freq(v);
    }
}

/* ------------------------------------------------------------- the API --- */
void ac_init(ac_voice_t *v, float sr)
{
    int i;
    uint8_t *p = (uint8_t *)v;
    for (i = 0; i < (int)sizeof *v; i++)
        p[i] = 0;
    v->sr = sr;
    v->param[AC_TUNING] = 64.0f / 127.0f;
    v->param[AC_CUTOFF] = 44.0f / 127.0f;
    v->param[AC_RESONANCE] = 64.0f / 127.0f;
    v->param[AC_ENVMOD] = 64.0f / 127.0f;
    v->param[AC_DECAY] = 51.0f / 127.0f;
    v->param[AC_ACCENT] = 64.0f / 127.0f;
    v->param[AC_WAVE] = 0.0f;
    v->param[AC_SLIDE] = 64.0f / 127.0f;
    v->param[AC_EXTRAS] = 64.0f / 127.0f;
    v->cut_s = v->param[AC_CUTOFF];
    v->res_s = v->param[AC_RESONANCE];
    v->env_s = v->param[AC_ENVMOD];
    v->k_smooth = 1.0f - fm_expf(-16.0f / (sr * 0.001f * SMOOTH_MS));
    v->k_wave = 16.0f / (sr * 0.001f * WAVE_MS);
    v->auto_legato = 1;
    v->pw = PULSE_WIDTH;
    v->rng = 0x9E3779B9u;
    v->held_note = -1;
    v->idle = 1;
    v->pitch_wheel = 1.0f;
    v->amp_scaler = db2amp(FIXED_VOLUME_DB);
    v->note_f = 69.0f;
    v->tune_st = tune_semitones(v->param[AC_TUNING]);
    set_freq(v);
    v->f_drive = FILTER_DRIVE;
    v->fb_hp_c = fm_expf(-FM_TWO_PI * FB_HIGHPASS_HZ / (OS * sr));
    v->rc2_coeff = fm_expf(-1.0f / (sr * 0.001f * 15.0f));
    v->acc_fast_c = 1.0f - (1.0f / sr) / ACCENT_TAU_FAST;
    v->acc_slow_c = 1.0f - (1.0f / sr) / ACCENT_TAU_SLOW;
    v->amp_inc = 1000.0f / sr;
    v->amp_decay_ms = 1230.0f;
    v->amp_decay_c = env_coeff(v, 1230.0f);
    amp_release(v, 0.5f);
    v->main_c = 1.0f;
    v->main_y = v->main_init = 1.0f;
    main_env_decay(v, 200.0f);
    bq_lowpass12(&v->declick, 200.0f, 0.70710678f, sr);
    bq_bandreject(&v->notch, 7.5164f, 4.7f, sr);
    for (i = 0; i < 6; i++) {
        v->aa[i].b0 = AA_SOS[i][0];
        v->aa[i].b1 = AA_SOS[i][1];
        v->aa[i].b2 = AA_SOS[i][2];
        v->aa[i].a1 = AA_SOS[i][3];
        v->aa[i].a2 = AA_SOS[i][4];
    }
    op_highpass(&v->hp1, 44.486f, OS * sr);
    op_highpass(&v->hp2, 24.167f, sr);
    op_allpass(&v->allpass, 14.008f, sr);
    osc_coeffs(v);
    set_extras(v);
    set_slide(v);
    update_params(v);
    v->div = 0;
}

void ac_set(ac_voice_t *v, int param, float value)
{
    if (param < 0 || param >= AC_NPARAMS)
        return;
    v->param[param] = clampf(value, 0.0f, 1.0f);
    if (param == AC_EXTRAS)
        set_extras(v);
    else if (param == AC_SLIDE)
        set_slide(v);
}

void ac_gate(ac_voice_t *v, int gate, int note, int accent, int slide)
{
    v->slide = slide;
    if (gate && !v->gate) {
        if (accent) {
            v->accent = 0.01f * effective_accent(v);
            v->acc_fast = fm_minf(1.0f, v->acc_fast + ACCENT_STEP);
            v->acc_slow = fm_minf(1.0f, v->acc_slow + ACCENT_STEP);
        }
        if (!v->note_list)
            trigger_note(v, note, accent);
        else
            slide_to_note(v, note, accent);
        v->note_list = 1;
        v->held_note = note;
        v->note_held = 1;
    } else if (v->auto_legato && gate && v->gate && note != v->held_note) {   /* legato: slide, no retrigger */
        slide_to_note(v, note, accent);
        v->held_note = note;
    } else if (!gate && v->gate) {
        if (!slide) {
            v->note_list = 0;
            amp_note_off(v);
            v->note_held = 0;
            v->held_note = -1;
        }
    }
    v->gate = gate;
}

void ac_panic(ac_voice_t *v)
{
    v->gate = 0;
    v->note_list = 0;
    v->note_held = 0;
    v->held_note = -1;
    v->amp_on = 0;
    amp_release(v, 1.0f);
    v->amp_time = v->amp_decay_ms + v->amp_inc;
}

/* The anti-aliasing filter, a section at a time over the whole block (its states and coefficients in registers):
 * the same arithmetic, in the same order for each sample, as aa_run() a sample at a time */
static void aa_block(ac_biquad_t *s, float *x, uint32_t n)
{
    int k;
    uint32_t j;
    for (k = 0; k < 6; k++) {
        float b0 = s[k].b0, b1 = s[k].b1, b2 = s[k].b2, a1 = s[k].a1, a2 = s[k].a2, x1 = s[k].x1, x2 = s[k].x2;
        for (j = 0; j < n; j++) {
            float in = x[j], o = b0 * in + x1;
            x1 = b1 * in - a1 * o + x2;
            x2 = b2 * in - a2 * o;
            x[j] = o;
        }
        s[k].x1 = x1;
        s[k].x2 = x2;
    }
}

static void render_part(ac_voice_t *v, float *out, uint32_t n);

void ac_render(ac_voice_t *v, float *out, uint32_t n)
{
    while (n) {
        uint32_t m = n > AC_BLOCK ? AC_BLOCK : n;
        render_part(v, out, m);
        out += m;
        n -= m;
    }
}

/* in three stages: the control, the oscillator and the ladder, 4x (into xs); the anti-aliasing filter over xs; the
 * post-filters, the amplitude and the saturation at the base rate. The voice can only fall idle inside a block (a
 * note wakes it between blocks): the samples before are rendered, the ones after are 0 */
static void render_part(ac_voice_t *v, float *out, uint32_t n)
{
    uint32_t i, m = n;
    int j;
    float sr4 = OS * v->sr, hz_max = 0.45f * sr4, inv_sr4 = 1.0f / sr4;
    float *xs = v->xs, *amp = v->amp_buf;
    for (i = 0; i < n; i++) {
        float hz, main_out, tmp1, tmp2, amp_out;
        if ((v->div++ & 15u) == 0u)
            update_params(v);
        v->acc_fast *= v->acc_fast_c;
        v->acc_slow *= v->acc_slow_c;
        if (v->idle) {
            if (m == n)
                m = i;
            continue;
        }
        /* the slide, on log Hz */
        v->slew_y = v->log_freq + v->slew_coeff * (v->slew_y - v->log_freq);
        hz = clampf(fm_expf(v->slew_y) * v->pitch_wheel, 0.01f, hz_max);
        v->inc = hz * inv_sr4;
        /* the cutoff, from the nominal one, the filter envelope and the accent */
        main_out = (v->main_y *= v->main_c);
        tmp2 = v->accent_gain > 0.0f ? main_out : 0.0f;
        v->rc2_y = tmp2 + v->rc2_coeff * (v->rc2_y - tmp2);
        if ((v->div & 1u) || v->coef_now) {       /* the ladder's coefficients every 2 samples (held between) */
            tmp1 = v->env_scaler * (main_out - v->env_offset);
            tmp2 = v->accent_gain * v->rc2_y;
            filt_coeffs(v, v->cutoff * fm_exp2f(tmp1 + tmp2));
            v->coef_now = 0;
#ifdef AC_PROBE
            v->probe_cut = v->cutoff * fm_exp2f(tmp1 + tmp2);
#endif
        }
        /* the amplitude */
        amp_out = amp_sample(v);
        if (v->amp_on)
            amp_out += (0.45f + 4.0f * v->accent_gain) * main_out;
        amp_out = bq_rosic(&v->declick, amp_out);
        amp[i] = amp_out;
#ifdef AC_PROBE
        {   /* 1 the filter envelope, 2 the slide's distance to its note (ln Hz), 3 the amp envelope, 4 the cutoff
             * (Hz / 10000), 5 the oscillator's target (Hz / 500) */
            float d = v->slew_y - v->log_freq;
            v->probe_buf[i] = v->probe == 1 ? main_out : v->probe == 2 ? (d < 0.0f ? -d : d) : v->probe == 3 ? v->amp_y
                : v->probe == 4 ? v->probe_cut * 1e-4f : v->probe == 5 ? v->osc_freq * 2e-3f : 0.0f;
        }
#endif
        /* oversampled: oscillator, pre-filter highpass, the ladder */
        if (v->blend <= 0.0f)
            for (j = 0; j < OS; j++)
                xs[OS * i + j] = filt_sample(v, op_run(&v->hp1, -osc_saw(v)));
        else if (v->blend >= 1.0f)
            for (j = 0; j < OS; j++)
                xs[OS * i + j] = filt_sample(v, op_run(&v->hp1, -osc_square(v)));
        else
            for (j = 0; j < OS; j++)
                xs[OS * i + j] = filt_sample(v, op_run(&v->hp1, -osc_sample(v)));
        /* released and silent: idle again (no cost until the next note, which starts from a clean state) */
        if (!v->amp_on && !v->gate && v->amp_y < 1e-6f && fm_fabsf(amp_out) < 1e-6f)
            v->idle = 1;
    }
    aa_block(v->aa, xs, OS * m);
    for (i = 0; i < m; i++) {
        float s = xs[OS * i + OS - 1];           /* the decimation: every 4th */
        s = op_run(&v->allpass, s);
        s = op_run(&v->hp2, s);
        s = bq_rosic(&v->notch, s);
        if (v->ota > 0.0f)
            s = v->ota * fm_tanhf(s / v->ota);
        s *= amp[i] * v->amp_scaler;
        s *= OUTPUT_LEVEL;
        if (v->sat > 0.0f)
            s = v->sat * fm_tanhf(s / v->sat);
        out[i] = clampf(s, -12.0f, 12.0f) * (1.0f / OUTPUT_LEVEL);
#ifdef AC_PROBE
        if (v->probe)
            out[i] = v->probe_buf[i];
#endif
    }
    for (; i < n; i++)
        out[i] = 0.0f;
}
