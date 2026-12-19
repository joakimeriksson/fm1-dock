/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA's MFX: one effect a patch, on its part's sound (VARIA's own, not va-fm1's engine: take.py leaves it).
 * The types and their parameters are tools/vapatch.py's MFX_TYPES (va_patch.h: VA_MFX_NAMES, VA_MFX_PARAMS); the
 * patch keeps them in its MFX fields (va_patch_t.x: VX_MFX_TYPE, VX_MFX_P1..P6). Single-precision float, as the
 * engine; no table bigger than the waveshaper's (2 x 257 floats, shared) and one delay line a part (VA_MFX_LINE int16:
 * 2 KiB; a part's state ~2.3 KiB).
 *   va_mfx_set   the fields (a new type: its state cleared)        va_mfx_run  n frames of L / R, in place
 *   va_mfx_reset the state cleared (silent: the LFO from its start) va_mfx_tail blocks its sound outlasts the input */
#ifndef VA_MFX_H
#define VA_MFX_H
#include <stdint.h>

enum { MU_INT, MU_PCT, MU_SIGN, MU_RATE, MU_SYNC, MU_PHZ, MU_CMS, MU_FMS, MU_CURVE, MU_SHAPE, MU_BITS, MU_SRATE,
       MU_RFREQ, MU_ONOFF };
#include "va_patch.h"

enum { MFX_THRU, MFX_DRIVE, MFX_PHASER, MFX_CHORUS, MFX_ENSEMBLE, MFX_FLANGER, MFX_TREMOLO, MFX_AUTOPAN, MFX_CRUSH,
       MFX_RINGMOD };
typedef struct { char name[7]; int8_t lo, hi, def; uint8_t unit; } va_mfx_prm_t;
extern const char *const va_mfx_name[VA_MFX_N];
extern const va_mfx_prm_t va_mfx_prm[VA_MFX_N][6];

#define VA_MFX_LINE 1024                        /* the delay line: 23 ms (a flanger: two of 512, a side each) */
#define VA_MFX_STAGES 6                         /* the phaser's all-passes a side */
typedef struct {
    int16_t x[VX_N];                            /* the fields it was set from */
    int type;
    float ph, inc;                              /* the LFO: its phase (turns), a sample's step */
    float ph2, inc2;                            /* ENSEMBLE: the fast one */
    float g, a, lv, mix, dry, fb, d0, dm, k, w; /* the type's coefficients */
    int shape, n, cnt, track, sync;
    float z[2][VA_MFX_STAGES], last[2];         /* PHASER: the all-passes; their output (the feedback) */
    float lp[2], dc[2], dcx[2], hold[2], wl;    /* the tone's low-pass, a DC blocker, CRUSH's held values */
    float cr, ci;                               /* RINGMOD: the carrier (a rotating phasor) */
    uint32_t wp;                                /* the line's write position */
    int16_t line[VA_MFX_LINE];                  /* (the sound / 2 as int16: -84 dB steps, +-2 before it clips) */
} va_mfx_t;

void va_mfx_set(va_mfx_t *m, const int16_t *x);
void va_mfx_reset(va_mfx_t *m);
/* n <= 256 frames of a part's sound, in place; note_hz: its last note's pitch (RINGMOD's TRACK) */
void va_mfx_run(va_mfx_t *m, float *L, float *R, int n, float note_hz);
int va_mfx_tail(int type);                      /* 256-frame blocks to run on after the last voice (0: none) */
void va_mfx_defaults(int16_t *x, int type);     /* x: the fields of this type with its defaults */

/* the parameters' laws, for the screen */
float va_mfx_rate_hz(int v);                    /* RATE 0..127: 0.05 .. 20 Hz */
float va_mfx_phaser_hz(int v);                  /* PHASER's MANUAL: 100 .. 6400 Hz */
float va_mfx_chorus_ms(int v);                  /* CHORUS's DELAY: 0.5 .. 15 ms */
float va_mfx_flanger_ms(int v);                 /* FLANGER's MANUAL: 0.1 .. 4.9 ms */
float va_mfx_ring_hz(int v);                    /* RINGMOD's FREQ: 20 .. 5120 Hz */
float va_mfx_ring_ratio(int v);                 /* the same with TRACK on: x 0.125 .. x 7.7 the note */
#endif
