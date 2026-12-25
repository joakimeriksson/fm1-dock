/* SPDX-License-Identifier: GPL-3.0-only */
/* A Minimoog Model D (1970) as a monophonic integer engine, with KLINGKLANG's step sequencer (kk_seq.h) beside
 * it in the manner of the Synthanorma that drove Kling Klang's Minimoog.
 *
 * Its panel, as on the instrument: three oscillators, each with a RANGE (LO, 32', 16', 8', 4', 2') and six
 * waves (OSC 3's second is a reversed saw), OSC 2 and 3 tuned against OSC 1, OSC 3 off the keyboard for an
 * LFO; the mixer with noise and the output looped back into the external input (the overdrive trick); the
 * 24 dB ladder with EMPHASIS, CONTOUR amount and KEYBOARD CONTROL (off, 1/3, 2/3, full); two contours of
 * attack, decay and sustain, the DECAY switch making the release the decay; GLIDE; the modulation mix
 * (OSC 3 against noise) on the wheel to the oscillators' pitch and to the filter.
 *
 * Integers only: signals Q20, phases 32-bit, coefficients Q30, pitch in MIDI notes Q16 (kk_dsp.h). */
#ifndef MM_ENGINE_H
#define MM_ENGINE_H
#include <stdint.h>
#include "../lib/kk_dsp.h"
#include "kk_seq.h"

enum { MM_LO, MM_32, MM_16, MM_8, MM_4, MM_2 };                            /* a range */
enum { MM_TRI, MM_SHARK, MM_SAW, MM_SQUARE, MM_WIDE, MM_NARROW };          /* a wave (OSC 3: MM_SHARK is the reversed saw) */
enum { MM_PLAY_ACCENT = 1, MM_PLAY_LEGATO = 2 };
#define MM_ECHO 4096u                           /* the echo's line, a quarter of the rate (11 kHz): up to 371 ms */

typedef struct {                                /* every value 0..100 unless said; four a page */
    uint8_t o1_range, o1_wave, o1_lvl, glide;
    uint8_t o2_range, o2_wave, o2_tune, o2_fine;   /* tune 0..14 (= -7 .. +7 semitones), fine 0..100 (= -50 .. +50 cents) */
    uint8_t o3_range, o3_wave, o3_tune, o3_kbd;    /* o3_kbd 0: OSC 3 off the keyboard (an LFO) */
    uint8_t o2_lvl, o3_lvl, noise, loop;           /* loop: the output into the external input */
    uint8_t cutoff, emphasis, contour, kbd;        /* kbd 0..3: off, 1/3, 2/3, full */
    uint8_t fa, fd, fs, f_rel;                     /* the filter contour; f_rel: the DECAY switch */
    uint8_t la, ld, ls, l_rel;                     /* the loudness contour */
    uint8_t wheel, mod_mix, mod_osc, mod_filt;     /* the mod wheel, OSC 3 (0) .. noise (100), to pitch on/off, to filter on/off */
    uint8_t volume, accent, bend, ring;            /* bend: the pitch wheel's range in semitones 0..12; ring: OSC 1 x OSC 2
                                                 * (a ring modulator, as the Kling Klang Minimoog went through) into the mixer */
    char name[12];
} mm_patch_t;                                      /* 48 bytes */

typedef struct {
    mm_patch_t patch;
    kk_seq_t seq;
    kk_clock_t clk;
    uint32_t ph[3], inc[3];
    int32_t note_q16, target_q16, glide_k;
    int32_t bend_q16;                           /* the pitch wheel, semitones Q16 */
    kk_ladder_t vcf;
    int32_t k_res;
    int32_t cutoff_offset, cutoff_step;  /* transient filter slide in Q16 semitones */
    kk_env_t fenv, lenv;
    int32_t accent_q16;
    int32_t gate;
    uint8_t held[16], n_held;
    uint32_t seed;
    int32_t pink[3], fb;                        /* the noise's colour, the loop's last output */
    kk_dc_t dc;
    volatile int32_t wheel_live;                /* CC 1 over the patch's wheel, -1 none */
    int32_t ch_vol;                             /* MIDI CC 7 (a song's balance), Q16: 100 the patch's own level */
    int16_t echo[MM_ECHO];                      /* the echo: a tape's, as the POLYMOOG's, each repeat darker (a song's:
                                                 * CC 91 / 92 / 95, off until one sets it) */
    uint32_t epos, e_d, esub;
    int32_t e_mix, e_fb, e_lp, e_acc, e_t, e_o;  /* Q16 the mix and the repeats */
} mm_t;

void mm_init(mm_t *m);
void mm_set_patch(mm_t *m, const mm_patch_t *p);   /* also after editing m->patch in place */
void mm_set_seq(mm_t *m, const kk_seq_t *s);
void mm_note_on(mm_t *m, uint32_t note, uint32_t vel);   /* the keys: while the sequence runs they transpose it */
void mm_note_off(mm_t *m, uint32_t note);
void mm_all_off(mm_t *m);
void mm_bend(mm_t *m, int32_t v14);                /* the pitch wheel, 0..16383 */
void mm_run(mm_t *m, uint32_t on);
void mm_render(mm_t *m, int32_t *out, uint32_t n);
void mm_set_echo(mm_t *m, uint32_t mix, uint32_t fb, uint32_t ms);   /* mix, fb 0..100; ms up to 371 */

#endif
