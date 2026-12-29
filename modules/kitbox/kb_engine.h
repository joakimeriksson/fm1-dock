/* SPDX-License-Identifier: GPL-3.0-only */
/* KITBOX: an integer engine of struck drum voices in the manner of the Roland TR-808 and TR-909, every voice
 * synthesized, each switchable between the two machines' ways (kb_vpar_t.mode).
 *
 * The layout (strike requests from the main loop counted through to render(), a kit of per-voice tune / decay /
 * tone / level) is adapted from fm1-dock's modules/robodrums/rd_engine.h (GPL-3.0-only, fm1-dock). The voices are
 * written new from published analyses only: K. J. Werner, J. S. Abel, J. O. Smith, "A Physically-Informed,
 * Circuit-Bendable, Digital Model of the Roland TR-808 Bass Drum Circuit" (DAFx-14); K. J. Werner et al., "The
 * TR-808 Cymbal: a Physically-Informed, Circuit-Bendable, Digital Model" (ICMC 2014); G. Reid, "Synth Secrets"
 * parts 35-37 and 41-43 (Sound On Sound, 2002). No code from them. Integers only (kk_dsp.h). */
#ifndef KB_ENGINE_H
#define KB_ENGINE_H
#include <stdint.h>
#include "kk_dsp.h"

/* the instruments, in CC 16's order: the engine's index everywhere */
enum { KB_KICK, KB_RIM, KB_SNARE, KB_CLAP, KB_LT, KB_MT, KB_HT, KB_CH, KB_OH, KB_CYM, KB_COW, KB_INSTR };
/* the voice slots: one an instrument, but the closed and the open hat share one (the choke) */
enum { KB_S_KICK, KB_S_RIM, KB_S_SNARE, KB_S_CLAP, KB_S_LT, KB_S_MT, KB_S_HT, KB_S_HAT, KB_S_CYM, KB_S_COW, KB_SLOTS };
/* the kits (program change 0-3): 808, 909, HYBRID, TIGHT */
#define KB_N_KITS 4u
enum { KB_KIT_808, KB_KIT_909, KB_KIT_HYBRID, KB_KIT_TIGHT };
/* a strike at this velocity or more is an accent: about +4 dB and a harder, brighter hit */
#define KB_ACC_VEL 100u

typedef struct { uint8_t tune, decay, tone, level, mode; } kb_vpar_t;   /* 0..100 each; mode 0 = 808, 1 = 909 */
typedef struct {
    kb_vpar_t v[KB_INSTR];
    uint8_t volume;
    char name[12];
} kb_kit_t;                                     /* 68 bytes */

typedef struct {
    uint32_t ph, inc0, ph2, inc2;               /* the resonators (the snare's second) */
    int32_t bend, k_bend;                       /* the increment above its own, falling away */
    int32_t amp, k_amp, amp2, k_amp2;           /* Q30 and their decay a sample */
    int32_t namp, k_namp, nlev, k_tail;         /* the noise: level, decay, a burst's start, the clap's tail */
    kk_svf_t f;
    int32_t ff, fd;                             /* its filter */
    int32_t lp, k_lp;                           /* a one-pole: the 808 kick's tone, the hats' high-pass */
    int32_t click;
    int32_t vg;                                 /* the velocity, Q16 (linear) */
    uint16_t bursts;                            /* the clap: samples to its next strike */
    uint8_t nb, mode, instr, active;
} kb_voice_t;

typedef struct {
    kb_kit_t kit;
    kb_voice_t vo[KB_SLOTS];
    uint32_t mph[6], minc[6];                   /* the six squares of the metal voices */
    volatile uint32_t trig_req[KB_INSTR];       /* strikes asked by the main loop: the count and the velocity */
    volatile uint8_t trig_vel[KB_INSTR];
    uint32_t trig_done[KB_INSTR];
    volatile uint32_t stop_req;                 /* CC 123: every voice stopped at the next block */
    uint32_t stop_done;
    uint32_t seed;
    int32_t ch_vol;                             /* MIDI CC 7, Q16: 100 is the kit's own level */
    uint8_t kit_no;                             /* the kit last loaded (its edits are in kit) */
} kb_t;

void kb_init(kb_t *d);
void kb_load_kit(kb_t *d, uint32_t n);          /* main loop: kit n (0-3) becomes the playing kit */
void kb_hit(kb_t *d, uint32_t instr, uint32_t vel);  /* main loop: a strike, at the next block */
void kb_stop_all(kb_t *d);
void kb_render(kb_t *d, int32_t *out, uint32_t n);

#endif
