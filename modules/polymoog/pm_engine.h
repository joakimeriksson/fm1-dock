/* SPDX-License-Identifier: GPL-3.0-only */
/* A Polymoog 203a (1975) as an integer engine: KLINGKLANG's chord and string machine (Ralf Hütter's "synthetic
 * violin" preset, an ensemble that seemed to float in space, Karl Bartos remembers of the first Man-Machine
 * session).
 *
 * The 203a is divide-down, every key its own voice with its own filter and loudness contour, the keys velocity
 * sensitive; two oscillator banks (saw or pulse, the second detuned against the first), three resonators after
 * the voices, and here an ensemble (three modulated delay taps in stereo) for the floating. Six voices are played
 * here at once (the newest six keys).
 *
 * Integers only (kk_dsp.h): signals Q20, phases 32-bit, coefficients Q30. */
#ifndef PM_ENGINE_H
#define PM_ENGINE_H
#include <stdint.h>
#include "../lib/kk_dsp.h"

#define PM_VOICES 6
#define PM_DELAY 1024                           /* the ensemble's line: 23 ms */
#define PM_ECHO 4096u                           /* the echo's line, a quarter of the rate (11 kHz): up to 371 ms */
/* WAVE 2 ring modes use a sine. PM_RING adds the product to oscillator 1. PM_RING_FIXED outputs just the product. */
enum { PM_SAW, PM_PULSE, PM_OFF, PM_RING, PM_RING_FIXED };

typedef struct {                                /* 0..100 unless said; four a page */
    uint8_t wave1, wave2, detune, pw;           /* tune: 0..25 cents normally, 0..25 semitones in RING, fixed carrier
                                                 * MIDI note in PM_RING_FIXED (the key sets the sine's pitch), pw 5..50 */
    uint8_t cutoff, reso, env_amt, kbd;         /* the voices' filter */
    uint8_t a, d, s, r;                         /* the loudness contour */
    uint8_t fa, fd, fs, fr;                     /* the filter contour */
    uint8_t vib_rate, vib_depth, vel, oct;      /* vel: velocity to level and filter; oct 0..2 (= -1 .. +1) */
    uint8_t r1, r2, r3, res_amt;                /* the resonators: their centres (0..100 = 100 Hz .. 6 kHz), how much */
    uint8_t ens_rate, ens_depth, ens_mix, volume;
    char name[12];
} pm_patch_t;                                   /* 40 bytes */

typedef struct {
    uint32_t ph1, ph2, inc1, inc2;
    kk_svf_t f;
    kk_env_t ae, fe;
    int32_t vel;                                /* Q16 */
    uint8_t note, gate;
    uint32_t age;
} pm_voice_t;

typedef struct {
    pm_patch_t patch;
    pm_voice_t v[PM_VOICES];
    uint32_t ages;
    volatile uint32_t req_n, done_n;            /* the main loop's note events, taken up at a block's start */
    struct { uint8_t note, vel; } req[16];
    uint32_t lfo_ph, lfo_inc;
    kk_svf_t res[3];
    int32_t res_f[3];
    int16_t line[PM_DELAY];
    uint32_t wpos, eph[3], einc;
    kk_dc_t dcl, dcr;
    int16_t echo[PM_ECHO];                      /* the echo: a tape's, its repeats darker (left the time, right half) */
    uint32_t epos, e_d, esub;
    int32_t e_mix, e_fb, e_lp, e_acc, e_tl, e_tr, e_l, e_r;   /* Q16 the mix and the repeats */
    int32_t ch_vol;                             /* MIDI CC 7 (a song's balance), Q16: 100 the patch's own level */
} pm_t;

void pm_init(pm_t *m);
void pm_set_patch(pm_t *m, const pm_patch_t *p);
void pm_note(pm_t *m, uint32_t note, uint32_t vel);   /* main loop: vel 0 a release */
void pm_all_off(pm_t *m);
void pm_render(pm_t *m, int32_t *out, uint32_t n);
void pm_set_echo(pm_t *m, uint32_t mix, uint32_t fb, uint32_t ms);   /* mix, fb 0..100; ms up to 371 */

#endif
