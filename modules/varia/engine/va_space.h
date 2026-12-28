/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA's SPACE: the send effects every part shares (MULTI's DELAY and REVERB pages), after the parts' MFX: a
 * tempo-synced ping-pong delay and a reverb: four all-passes smear the input, then eight delay lines feed each other
 * through a Hadamard matrix (a feedback delay network), two of them slowly moving (no ringing tones), each losing its
 * top as DAMP has it and as much as its length needs for the same decay time. Both run at half the rate (22.05 kHz),
 * into and out of it through a half-band filter (11 taps: no folded hats, no images above 11 kHz), with int16 lines:
 * ~66 KiB in all. The delay feeds the reverb a little (the echoes sit in the room).
 *   va_space_set  the settings (0..127 each but the time, a VS_DIV index) and the tempo
 *   va_space_run  n frames: the delay's send and the reverb's (mono buses), the wet sound added to L / R
 * It sleeps (no work) once its sends have been silent and its tail has died away, its lines cleared then. */
#ifndef VA_SPACE_H
#define VA_SPACE_H
#include <stdint.h>

#define VS_DLINE 24832                          /* the delay line: 1.13 s at 22.05 kHz (two taps: the time up to 563 ms, a
                                                 * dotted 16th at 40 BPM) */
#define VS_NDIV 9
extern const char vs_div_name[VS_NDIV][6];      /* "1/32" .. "1/4": the delay's time as a note */
#define VS_RLINE 7694                           /* the network's eight lines, back to back (va_space.c's RLEN, + the sweep) */
#define VS_ALINE 936                            /* the input's four all-passes */

typedef struct {
    int16_t dl[VS_DLINE];
    int16_t rl[VS_RLINE];
    int16_t ap[VS_ALINE];
    uint16_t ri[8], ai[4];                      /* their positions */
    float rf[8];                                /* each line's damping low-pass */
    float lp, hp, hx, hx2;                      /* the delay's tone's states; the reverb's input's two high-passes */
    float ed[3], od[6], er[3], or_[6];          /* the sends coming in: their last even and odd frames */
    float wl[6], wr[6];                         /* the wet sound going out: its last half-rate samples */
    uint32_t dw;                                /* the delay line's write position */
    int ph, quiet, idle;
    /* the settings (va_space_set; kept when it falls asleep: what is above is cleared), and the sweep */
    int dt, lag;                                /* the delay's time, half-rate samples; what its echoes are played early */
    float fb, tlp, thp, dlev;                   /* its feedback, tone (low-pass, high-pass), level */
    float rg[8], damp, rlev;                    /* the reverb: each line's gain a pass (the decay time), damping, level */
    float lfo_s, lfo_c;                         /* the two moving lines' sweep: a sine and a cosine */
} va_space_t;

void va_space_init(va_space_t *s);
/* the time the delay plays for div at bpm: div, or half of it (or a quarter) when the line is too short for it */
int va_space_div(int div, float bpm);
/* lag: frames the caller plays the wet sound late (a block: it runs on the last block's sends); each echo is taken that
 * much earlier from the line, what is fed back is not (its time would drift from the tempo with every repeat) */
void va_space_set(va_space_t *s, int div, int fdbk, int tone, int dlevel, int size, int damp, int rlevel, float bpm, int lag);
/* adds the wet sound to L / R; dsend / rsend: the delay's and the reverb's inputs (n <= 256) */
void va_space_run(va_space_t *s, const float *dsend, const float *rsend, float *L, float *R, int n);
int va_space_awake(const va_space_t *s);
/* a part's bus into the mix (l, r) and the sends (d, s): its two lanes (bl 0: one, already added), the duck's envelope
 * (0: none) and depth, its pan's two gains, its sends */
typedef struct { const float *al, *ar, *bl, *br, *duck; float gl, gr, ds, rs, dd; } va_bus_t;
void va_bus_mix(const va_bus_t *b, float *l, float *r, float *d, float *s, int n);

#endif
