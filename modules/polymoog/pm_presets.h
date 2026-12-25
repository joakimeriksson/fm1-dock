/* SPDX-License-Identifier: GPL-3.0-only */
/* The Polymoog's factory patches: written for this module after the kinds of sound the 203a's preset buttons
 * gave (strings, vox, organ, brass, piano, vibes, harpsichord), voiced for the Kling Klang manner: the first is
 * the "synthetic violin" floating in its ensemble. None is a copy of a record's sound. */
#ifndef PM_PRESETS_H
#define PM_PRESETS_H
#include "pm_engine.h"

/*  OSC: wave1 wave2 detune pw | FILTER: cutoff reso env kbd | LOUD: a d s r | FILT: a d s r
 *  MOD: vib-rate vib-depth vel oct | RES: r1 r2 r3 amount | ENS: rate depth mix volume */
static const pm_patch_t PM_PATCHES[] = {
    { PM_SAW, PM_SAW, 40, 50,     55, 10, 15, 60,   60, 60, 90, 66,   62, 70, 70, 66,
      55, 18, 30, 1,              30, 55, 75, 25,   45, 60, 75, 80, "SYN VIOLIN" },
    { PM_SAW, PM_SAW, 55, 50,     66, 20, 10, 60,   50, 60, 95, 62,   50, 66, 80, 62,
      58, 12, 30, 1,              35, 60, 80, 15,   55, 55, 70, 78, "STRINGS 2" },
    { PM_PULSE, PM_SAW, 30, 30,   58, 15, 10, 50,   64, 60, 95, 68,   60, 70, 80, 66,
      50, 14, 20, 1,              39, 59, 79, 70,   40, 70, 80, 70, "VOX FLOAT" },
    { PM_PULSE, PM_SAW, 20, 50,   74, 5, 0, 50,     8, 50, 100, 34,   0, 50, 100, 30,
      60, 0, 10, 1,               40, 60, 80, 0,    60, 40, 25, 76, "ORGAN" },
    { PM_SAW, PM_SAW, 22, 50,     34, 25, 55, 60,   36, 62, 85, 52,   50, 62, 40, 55,
      52, 8, 50, 1,               40, 60, 80, 10,   50, 40, 40, 78, "BRASS" },
    { PM_PULSE, PM_SAW, 10, 35,   48, 10, 40, 60,   12, 72, 0, 55,     0, 66, 0, 55,
      50, 0, 70, 1,               40, 60, 80, 0,    50, 30, 30, 82, "PIANO" },
    { PM_PULSE, PM_OFF, 0, 50,    52, 10, 20, 70,   12, 76, 0, 70,     0, 70, 10, 66,
      60, 0, 60, 2,               45, 65, 85, 20,   70, 40, 50, 86, "VIBES" },
    { PM_PULSE, PM_PULSE, 10, 12, 80, 15, 20, 60,   8, 64, 0, 50,     0, 60, 20, 50,
      50, 0, 40, 1,               50, 70, 85, 15,   50, 30, 30, 80, "HARPSI" },
    /* a choir as on a tape-replay Orchestron: slow, breathy, its formants on the resonators */
    { PM_PULSE, PM_PULSE, 20, 30, 40, 15, 5, 50,    62, 60, 100, 70,  60, 60, 90, 60,
      50, 10, 80, 1,              32, 52, 72, 70,   40, 70, 85, 78, "ORCHESTRON" },
    /* A ~1.53 kHz pulse carrier in flutter mode, ~1.48 kHz for the chirps. The chirps use
     * modulators near 233, 740 and 140 Hz. Only the sidebands sound. */
    { PM_PULSE, PM_RING_FIXED, 90, 23,  74, 15, 4, 0,  10, 44, 43, 35,  0, 39, 0, 34,
      0, 0, 60, 1,                      64, 76, 82, 28,  0, 0, 0, 51, "ROBO BEEP" },
    /* A narrow pulse through the voice filter at ~1.6 kHz with some resonance and lifted 2.5 to 5 kHz (play D3). */
    { PM_PULSE, PM_OFF, 0, 10,    62, 45, 0, 0,     22, 60, 100, 35,  0, 50, 100, 30,
      0, 0, 0, 1,                 79, 87, 96, 60,   0, 0, 0, 35, "ROBO BUZZ" },
    /* a lead to play over a groove (the play-along's): two pulses a little apart, its filter snapping open on each
     * note and closing in ~150 ms, a little vibrato; with a song's echo an eighth behind */
    { PM_PULSE, PM_PULSE, 30, 35, 58, 35, 45, 50,   0, 45, 70, 20,    0, 32, 15, 20,
      55, 12, 30, 1,              0, 0, 0, 0,       0, 0, 0, 70, "ROBO LEAD" },
    /* A single pulse with three resonators, programmed for a short attack and decay. */
    { PM_PULSE, PM_OFF, 0, 19,    85, 76, 25, 34,   8, 58, 0, 50,     0, 60, 20, 50,
      50, 0, 40, 1,               85, 82, 93, 96,    50, 30, 1, 55, "GLASS LEAD" },
    /* Long resonant sweep with the cutoff under tracker control. */
    { 1, 2, 0, 5, 39, 100, 35, 0, 99, 80, 98, 77, 100, 85, 100, 98, 0, 0, 0, 1, 87, 94, 98, 25, 30, 30, 12, 6, "SLOW RISE" },
};
#define PM_N_PATCHES ((uint32_t)(sizeof PM_PATCHES / sizeof PM_PATCHES[0]))

#endif
