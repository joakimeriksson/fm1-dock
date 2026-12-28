/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA's voice, a four-partial virtual-analog synth, in single-precision C for the M-VAVE FM-1. Its JavaScript
 * reference model (the reference) has the same structure, laws and order of operations; tests/run.py holds this
 * engine to it.
 *
 * One thing is new: the control rate. The reference runs envelopes, LFOs, the matrix and the filters' coefficient
 * laws every sample; here they run every VA_CR samples (va_set_cr; 1 = exactly as the reference), with the amp gain
 * and the filters' coefficients ramped linearly in between. */
#ifndef VA_ENGINE_H
#define VA_ENGINE_H
#include <stdint.h>
#include "va_patch.h"


#define VA_SR 44100.0f
#define VA_NPART 4
#ifndef VA_MAX_UNISON
#define VA_MAX_UNISON 8
#endif

typedef float va_sync_t;                /* a SYNC master's wrap this sample: 0 none, else 1 + how long ago, in samples */

/* -- controllers, shared by every voice (the reference's Voice.controllers) */
typedef struct {
    float cc[128];          /* 0..1 */
    uint8_t cc_set[128];    /* an untouched controller reads 0; CC11 untouched = expression 1 */
    float bend, aft;        /* -1..1, 0..1 */
} va_ctl_t;

typedef struct {
    uint32_t ph, inc;       /* 2^32 per cycle */
    int cyc, form;          /* form: 0..8 VA_FORMS, 9 SuperSAW, 10 Noise */
    float pw, fat_a, pm;
    int pw_locked, synced;
    /* SuperSAW */
    uint32_t sph[7];
    float samp[7], sdet, shpf, hs0, hs1, hs2, hs3, hg_hz, hg;   /* (hs2, hs3: the side's highpass) */
    float width;                        /* SuperSAW: how much of its side plays (0: mono) */
    int sdet_set;
    uint32_t *rng;
    float hz_last, dt, iv;              /* the increment while the pitch holds; iv: 1 / inc */
    int over, warp_on;
    float sq_w, sw_r, sw_q, sw_c;       /* osc_pw_changed's */
    uint32_t sinc[7];
    float sratio[7];                    /* SuperSAW: each saw's pitch ratio */
    float jp[2], ja[2], kp[6], kd[6];   /* the form's jumps (phase, half the jump) and corners (phase, slope change) */
    int nj, nk;
    float tq, tiq, tiq1, rg, sync_pend; /* the triangle's peak and slopes, the form's gain, a sync jump's 2nd half */
} va_osc_t;

typedef struct {
    float t[4], L[5], top, level, value, from;
    uint32_t n;
    uint8_t stage, amp, adsr, released, at_sustain;
} va_env_t;

typedef struct {
    int form, synced, key_trig, fade_mode, nsteps, step_count;
    float rate, hz, rate_mod, delay, fade, phase_pos, offset, detune, pitch, flt_depth, amp_depth, pan_depth;
    float steps[16];
    float phase, det_mul, vsin_amp, chs_n, chs_a, chs_b, ys, smooth_a;
    uint32_t cycle, t, rel_t;
    int released, smooth_init;
    uint32_t *rng;
} va_lfo_t;

typedef struct { float a, w, g, y1, y2; } va_drift_part_t;
typedef struct { va_drift_part_t p[2]; int np; float cents, v, next; uint32_t i; uint32_t *rng; } va_drift_t;

typedef struct { int active, bands; float lo[3], mid[5], hi[3], z[4]; } va_eq_t;   /* bands: 1 lo 2 mid 4 hi not flat */

typedef struct { uint8_t src, dst; float amt; } va_route_t;

enum { MX_PW, MX_PWM, MX_PCH, MX_CUT, MX_RES, MX_LEV, MX_PAN, MX_ATT, MX_PIT_LFO1, MX_PIT_LFO2, MX_FLT_LFO1,
       MX_FLT_LFO2, MX_AMP_LFO1, MX_AMP_LFO2, MX_LFO1_RATE, MX_LFO2_RATE, MX_SSAW_DETN, MX_FAT, MX_COUNT };

typedef struct va_partial {
    int index;                          /* 1..4 */
    const int16_t *cfg;
    va_osc_t osc;
    va_env_t aenv, fenv, penv;
    va_lfo_t lfo1, lfo2;
    va_drift_t drift;
    int has_drift;
    va_eq_t eq;
    /* filter */
    int fmode, svf_type, poles, vcf, adsr;
    float ls[4];                        /* ladder states */
    float tlow[2], tband[2];            /* SVF states */
    float hp_s, hp_g, hp_leak, hp_gain;
    int has_hpf;
    float side, pan_off;                /* the stereo image: a SuperSAW's side level (0: mono), the pan's offset (WIDTH) */
    float ss[4], hp_ss, sz[4];          /* the side's filter states, its EQ's */
    float pan_to, wide_to;              /* where pan_off and osc.width are going (a legato note: over some ms) */
    float vcf_gc, cutoff, reso, cutoff_vsens, cutoff_kf, kf_base_hz, fenv_depth, penv_depth, pwm_depth, base_pw;
    float ssaw_detune, fat, wav_gain, att, coarse, fine, level_raw, level, pan, base_pan, static_pan, level_vsens;
    float pit_rnd, pan_rnd, rnd_cents, drift_cents, vel;
    int rx_bend, rx_expr, rx_hold, fat_route, sens_pw, pw_route;
    /* partial delay and window */
    int delay_mode, delay_sync, delay_note, delay_time;
    float range_gain, delay_s;
    int key_down, started, cancelled, heard, no_sustain;
    int32_t wait, rel_wait;             /* samples; -1 = none */
    uint32_t elapsed;                   /* samples since note-on */
    float a_vel; float a_phase; uint32_t a_clock;  /* note-on arguments */
    /* matrix */
    va_route_t routes[16];
    int nroutes;
    float mod[MX_COUNT];
    float st_vel, st_key, st_l1, st_l2, st_pe, st_fe, st_ae;
    /* control-rate state */
    uint32_t cr_i;
    int ramp_init;
    float f0, f_ctrl, att_now, gain0, gain1, pan_now;
    float G0, G1, b0, b1, Gt, bt, k_now, gc_now, inv_insat;   /* VCF: G = g/(1+g), b = 1/(1+g) ramps */
    float cut_last, reso_last, fadd_last, pexp_last, hz_last, key_hz;
    int use_l1, use_l2, use_pe, use_fe;
    float F0, F1, q0, q1, qf0, qf1;     /* SVF */
    float last_osc, pl, pr, expr_now;
    uint32_t *rng;
} va_partial_t;

typedef struct {
    int n, uni_size;
    float detune[VA_MAX_UNISON];
    va_partial_t *pt[VA_MAX_UNISON][VA_NPART];   /* by index 1..4 - 1, null when not sounding */
} va_stacks_t;

typedef struct {
    const va_patch_t *patch;
    const va_ctl_t *ctl;
    va_stacks_t s;
    int note, velocity, unison, phase_lock, pedal_held;
    float uni_detune, pitch_drift, tone_level, octave, coarse, fine, bend_up, bend_down;
    int pair_mode[2];                   /* pair 1-2, 3-4 */
    float ring[2], r1[2], r2[2], xdepth[2], x1[2], x2[2], x2pm[2];
    float clock_s;
    int interleave;                     /* per-sample random draws: render one sample at a time */
    float width;                        /* the stereo image, 0 (as the patch pans) .. 1: set before note-on */
    int spread;                         /* 1: its note placed across it too (a part that plays chords) */
    float glide;                        /* semitones added to the note (a module's portamento) */
    uint32_t *rng;
} va_voice_t;

/* a render lane's scratch: what modulators leave for their carriers (one per core) */
#define VA_BLOCK 256
typedef struct {
    float y[2][VA_BLOCK], osc[2][VA_BLOCK];
    va_sync_t sync[2][VA_BLOCK];
} va_scratch_t;

/* the engine */
void va_set_cr(int cr);                 /* control period, samples (1, 2, 4, 8, 16 or 32) */
int va_get_cr(void);
extern uint32_t va_rng_global;          /* the random stream voices draw from unless given their own */
void va_seed(uint32_t seed);            /* seeds va_rng_global (xorshift32) */
void va_set_js_order(int on);           /* 1: voices with per-sample random draws render a sample at a time, so
                                         * the draws come in the reference's order (the comparison; slow) */
float va_random(uint32_t *state);       /* 0..1, as Math.random */

/* wave tables: build the forms a patch uses into `pool` (int16, `words` long, 4-byte aligned; its last
 * 6496 words are scratch while building); returns the words the tables keep, or -1 */
int va_tables_build(const va_patch_t *p, int16_t *pool, int words);
/* the same a step at a time: begin, then step until it returns 1 (done) or -1 (out of room: the waveforms
 * without tables play their analytic shape); each step builds one table (up to ~2048 x 580 multiply-adds) */
typedef struct {
    int16_t *pool;
    float *scratch;
    int room, used, f, i, j, prev, slots, forms, built, status;
    uint8_t need[9];
} va_tbuild_t;
int va_tables_begin(va_tbuild_t *t, const va_patch_t *p, int16_t *pool, int words);
int va_tables_step(va_tbuild_t *t);
int va_tables_words_for_form(int form);

/* a voice: partials come from the caller (VA_MAX_UNISON * 4 at most) */
int va_voice_partials_needed(const va_patch_t *p);
void va_voice_init(va_voice_t *v, const va_patch_t *p, const va_ctl_t *ctl, va_partial_t *pool);
/* the same; same: pool still holds the voice va_voice_init made of p as it is now, whose settings are kept */
void va_voice_again(va_voice_t *v, const va_patch_t *p, const va_ctl_t *ctl, va_partial_t *pool, int same);
void va_voice_image(va_voice_t *v);         /* after a change of its note (legato): its place and width follow */
void va_voice_recut(va_voice_t *v);         /* after a change of the patch's cutoffs alone */
void va_voice_set_rng(va_voice_t *v, uint32_t *rng);   /* a lane's own stream (two cores must not share one) */
void va_voice_note_on(va_voice_t *v, int note, int velocity, uint32_t clock_samples);
void va_voice_note_off(va_voice_t *v, int pedal);
void va_voice_pedal_up(va_voice_t *v);
int va_voice_done(const va_voice_t *v);
int va_voice_faint(const va_voice_t *v);
void va_voice_process(va_voice_t *v, float *left, float *right, int n, va_scratch_t *sc);   /* adds; n <= VA_BLOCK */
void va_voice_process_lane(va_voice_t *v, float *left, float *right, int n, va_scratch_t *sc, int lane, int lanes);
int va_voice_lanes(const va_voice_t *v);   /* 2: the voice can share its work between two lanes */
int va_partial_lane(const va_voice_t *v, int u, int i, int lanes);   /* the lane stack u's partial i renders on */
void va_set_unison_cap(int n);

/* Two cores: lane k (of `lanes`) renders voices k, k + lanes, ... into its own zeroed L/R with its own scratch
 * (and its voices draw from their own random stream: va_voice_set_rng), at the same time as the other lane; then
 * core 0 adds lane 1's buses into lane 0's (va_mix_lanes). One core running both lanes in turn computes the same
 * bits. Nothing a lane writes is shared: tables, the patch and the controllers are only read. */
void va_render_lane(va_voice_t *const *voices, int n, int lane, int lanes, float *L, float *R, int frames, va_scratch_t *sc);
void va_mix_lanes(float *L, float *R, const float *L1, const float *R1, int frames);

/* editing: the voice's settings again from its patch (va_engine.c says what follows and what stays) */
void va_voice_refresh(va_voice_t *v);
void va_set_tempo(float bpm);           /* synced LFOs and delays (the reference: 120) */
int va_tables_extend(va_tbuild_t *t, int form);   /* one more waveform's tables: then va_tables_step as on load */
int va_tables_has(int form);
int va_tables_form(const int16_t *partial_cfg);   /* the waveform a partial needs tables of, or -1 */
float va_unit_cutoff_hz(int vcf_model, int cutoff);
float va_unit_hpf_hz(int hpf_cutoff);           /* the VCF's HPF corner, Hz */
float va_unit_env_s(int kind, int v);
float va_unit_lfo_hz(int rate, int sync, int note);
float va_unit_lfo_pitch(int depth);
float va_unit_penv_semis(int depth);
/* partial c's filter at cutoff `cut` (CUTOFF units): its magnitude in dB at n frequencies (main loop only) */
int va_harmonics(const int16_t *partial_cfg, float note, float *db, int max);
void va_filter_curve(const int16_t *partial_cfg, float cut, float reso, const float *hz, int n, float *db);

void va_ctl_reset(va_ctl_t *c);
void va_ctl_midi(va_ctl_t *c, uint32_t status, uint32_t d1, uint32_t d2);

#endif
