/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Javier (Animatek)
 * Open303 parts: Copyright (c) Robin Schmidt (www.rs-met.com), MIT licence (see LICENSE-open303.txt).
 *
 * ACID1's voice: the ATEK303 voice (atek303/dsp/atek_voice.h of animatek/FM1-Animatek 564b7a0, as carried in
 * fm1-dock's modules/atek303 at fm1-dock commit c65beebc17d633dc19a22a96dcb5ec6f254b5819), ported to the module
 * factory's ACID1 with these changes:
 *   - the extra oscillator layer, the oscillator list and the "Fine tuning" options are gone (their defaults are
 *     constants); WAVE is saw or square, cross-faded over about 2 ms;
 *   - TUNING is +-12 semitones around A4 = 440 Hz (ATEK: 400..480 Hz); a held note follows it;
 *   - DECAY is Open303's normalDecay range, tau 200..2000 ms; accented notes tau 200 ms (Open303's accentDecay);
 *   - SLIDE sets the slide's time constant, 60..120 ms;
 *   - EXTRAS scales the analog extras (drift, DAC error, OTA and output saturation): 0 is a clean voice, 0.5 (the
 *     default, CC 77 = 64) about ATEK's "circuit" model, 1 twice that;
 *   - cutoff, resonance and env mod are smoothed (tau 15 ms) against zipper noise;
 *   - log(osc_freq) is cached, and the voice goes idle again once released and silent;
 *   - for CPU, with the same arithmetic: only the wave that sounds runs (both while they cross-fade); the ladder's
 *     coefficients are computed every 2 samples and held; the anti-aliasing filter runs a section at a time over the
 *     block (ac_render's three stages);
 *   - AC_PROBE (measurement builds only, never shipped): an inner value as the output, for modules/acid1/sim/targets*.
 *
 * What it is, piece by piece, and where each piece comes from (from atek_voice.h):
 *   - the Open303 core by Robin Schmidt (MIT): the envelopes, the cutoff modulation from the measured mapping, the
 *     slide, the 4x oversampling with its elliptic anti-aliasing filter and the fixed post-filters;
 *   - the ATEK oscillator: polyBLEP ramp and comparator square with the rounded reset, slewed edges, AC droop;
 *   - the ATEK filter: the diode ladder with a soft diode in every cell, the capacitor ratio and the drive;
 *   - the ATEK module in its "circuit" model: log env mod pot, linear resonance pot, accent accumulation, OTA
 *     headroom, output saturation, slide in the pitch domain, analog drift.
 *
 * Threads: ac_render() and everything else are called from the audio interrupt only (the wrapper queues events). */
#pragma once
#include <stdint.h>

#define AC_BLOCK 256u                 /* ac_render() works in parts of up to this many samples */

/* the controls, 0..1 each */
enum { AC_TUNING, AC_CUTOFF, AC_RESONANCE, AC_ENVMOD, AC_DECAY, AC_ACCENT, AC_WAVE, AC_SLIDE, AC_EXTRAS, AC_NPARAMS };

typedef struct {
    float b0, b1, b2, a1, a2, x1, x2, y1, y2;
} ac_biquad_t;

typedef struct {
    float b0, b1, a1, x1, y1;
} ac_onepole_t;

typedef struct {
    float sr;
    float param[AC_NPARAMS];
    float cut_s, res_s, env_s;        /* the smoothed cutoff, resonance and env mod knobs */
    float k_smooth, k_wave;           /* their one-pole coefficient, the wave's step (per 16 samples) */
    float xk;                         /* the extras' amount, 0..2 (1: ATEK's circuit model) */
    float sat, ota;                   /* output and OTA saturation thresholds (0: none) */
    int auto_legato;

    int gate, slide, note_held, held_note;

    /* Open303 state */
    float note_f, tune_st;
    float cutoff, env_mod, accent, normal_decay, accent_decay;
    float env_scaler, env_offset, accent_gain, osc_freq, log_freq, pitch_wheel, amp_scaler;
    int note_list;
    int idle;
    int coef_now;                     /* the ladder's coefficients on the next sample, not the next even one */
    float slew_coeff, slew_y;
    float rc2_coeff, rc2_y;
    float main_c, main_y, main_init;
    float amp_y, amp_time, amp_inc, amp_decay_c, amp_release_c, amp_decay_ms, amp_release_ms;
    int amp_on;
    ac_biquad_t declick, notch, aa[6];
    ac_onepole_t hp1, hp2, allpass;

    /* ATEK oscillator */
    float ph, inc, blend, pw, a_lp_saw, a_lp_sq, a_hp_saw, a_hp_sq;
    float lp_saw, lp_sq, hp_saw_y, hp_saw_x, hp_sq_y, hp_sq_x;

    /* ATEK filter */
    float f_res, f_drive, f_b0, f_k, f_gcomp, y1, y2, y3, y4, fb_hp, fb_prev, fb_hp_c;

    /* the module's extras */
    float acc_fast, acc_slow, drift_pitch, drift_cut;
    float acc_fast_c, acc_slow_c;
    uint32_t rng;
    uint32_t div;

    /* a block's work: the ladder's 4x output, then the anti-aliasing filter's, in place; the amplitude */
    float xs[4 * AC_BLOCK];
    float amp_buf[AC_BLOCK];
#ifdef AC_PROBE                       /* measurement only (build/ scripts): an inner value as the output, see ac_render */
    int probe;
    float probe_cut;
    float probe_buf[AC_BLOCK];
#endif
} ac_voice_t;

void ac_init(ac_voice_t *v, float sr);
void ac_set(ac_voice_t *v, int param, float value);   /* 0..1 */
/* gate, note, accent and slide as ATEK's inputs: a gate going up plays the note; a new note while the gate is up
 * slides to it (auto legato); a gate going down releases it unless slide is held */
void ac_gate(ac_voice_t *v, int gate, int note, int accent, int slide);
void ac_panic(ac_voice_t *v);
/* n mono samples, about -1..1 */
void ac_render(ac_voice_t *v, float *out, uint32_t n);
