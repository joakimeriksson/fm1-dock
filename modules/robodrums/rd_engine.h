/* SPDX-License-Identifier: GPL-3.0-only */
/* ROBODRUMS: the electronic drums of the Kling Klang records of 1977-78 as an integer engine: nine struck voices
 * in the manner of the analog rhythm boxes the band rebuilt for their drum pads (a Maestro Rhythm King with a
 * trigger into each voice, it is said: a struck resonator for each drum, noise for the snare and cymbals), and
 * the Synthanorma's rows of switches beside them: one row a voice, up to 32 steps, a step off, on or accented.
 *
 * A voice: a sine that rings down from a pitch above its own (a bridged-T struck), a noise through a filter with
 * its own decay, a click. Integers only (kk_dsp.h). */
#ifndef RD_ENGINE_H
#define RD_ENGINE_H
#include <stdint.h>
#include "../lib/kk_dsp.h"
#include "kk_seq.h"

#define RD_VOICES 9
#define RD_STEPS 32
enum { RD_KICK, RD_SNARE, RD_TSCHAK, RD_HATC, RD_HATO, RD_TOML, RD_TOMH, RD_CLAVE, RD_WOOD };

typedef struct { uint8_t tune, decay, tone, level; } rd_vpar_t;   /* 0..100 each */
typedef struct {
    rd_vpar_t v[RD_VOICES];
    uint8_t accent, volume, spare[2];
    char name[12];
} rd_kit_t;                                     /* 52 bytes */
typedef struct {
    uint32_t on[RD_VOICES], acc[RD_VOICES];     /* a bit a step */
    uint8_t len, tempo, swing, spare;
    char name[12];
} rd_pat_t;                                     /* 88 bytes */

typedef struct {
    uint32_t ph, inc, inc0;                     /* the resonator */
    int32_t amp, k_amp;                         /* Q30, its decay a sample */
    int32_t bend, k_bend;                       /* the increment above its own, falling away */
    int32_t namp, k_namp, nlev;                 /* the noise: its level now, its decay, where it starts */
    kk_svf_t f;
    int32_t ff, fd, sweep, sweep_k;                             /* its filter */
    int32_t click;
    uint32_t bursts;                            /* the tschak's three bursts: samples to the next */
    uint8_t nb, active;
} rd_voice_t;

typedef struct {
    uint32_t sweep_mode;  /* transient performance switch, not saved in the kit */
    rd_kit_t kit;
    rd_pat_t pat;
    rd_voice_t vo[RD_VOICES];
    volatile uint32_t trig_req[RD_VOICES];      /* strikes asked by the main loop: the count and the velocity */
    volatile uint8_t trig_vel[RD_VOICES];
    uint32_t trig_done[RD_VOICES];
    /* the sequencer */
    uint32_t sps_q8;
    int32_t counter_q8;
    uint8_t pos, running;
    volatile uint32_t run_req, run_done;
    uint8_t run_on, run_from;                   /* from the first step even if running (FA); on from where it stopped (FB) */
    kk_xclk_t x;                                /* MIDI clock (kk_seq.h) */
    volatile uint32_t steps;
    volatile uint32_t mute;                     /* a bit a voice: the sequencer passes it over (the keys still play it) */
    uint32_t seed;
    kk_dc_t dc;
    int32_t ch_vol;                             /* MIDI CC 7 (a song's balance), Q16: 100 the patch's own level */
} rd_t;

void rd_init(rd_t *d);
void rd_set_kit(rd_t *d, const rd_kit_t *k);    /* also after editing d->kit */
void rd_set_pat(rd_t *d, const rd_pat_t *p);
void rd_hit(rd_t *d, uint32_t voice, uint32_t vel);   /* main loop: a strike, at the next block */
void rd_run(rd_t *d, uint32_t on);
void rd_midi_rt(rd_t *d, uint32_t st);          /* F8 FA FB FC, in the audio interrupt just before render */
int rd_position(const rd_t *d);                 /* the step playing, -1 stopped */
void rd_render(rd_t *d, int32_t *out, uint32_t n);

#endif
