/* SPDX-License-Identifier: GPL-3.0-only */
/* The Minimoog's factory patches and the sequencer's patterns: written for this module in the manner of the
 * Kling Klang records of 1977-78 (a filtered, sequenced Minimoog bass under a thin staccato lead). None is a
 * transcription of a record. Times: 0 = 1 ms, 50 = 100 ms, 70 = 630 ms, 90 = 4 s. */
#ifndef MM_PRESETS_H
#define MM_PRESETS_H
#include "mm_engine.h"

/*  OSC 1: range wave lvl glide | OSC 2: range wave tune fine | OSC 3: range wave tune kbd | MIX: o2 o3 noise loop
 *  VCF: cutoff emph contour kbd | FILT: a d s rel | LOUD: a d s rel | MOD: wheel mix >osc >filt | OUT: vol acc bend */
static const mm_patch_t MM_PATCHES[] = {
    { MM_16, MM_SAW, 90, 0,       MM_16, MM_SQUARE, 7, 56,   MM_32, MM_SQUARE, 7, 1,    70, 40, 0, 0,
      28, 38, 46, 2,              0, 52, 8, 1,               0, 56, 60, 0,              0, 0, 0, 0,
      78, 45, 2, 0, "ROBOT BASS" },
    { MM_16, MM_SQUARE, 90, 0,    MM_16, MM_NARROW, 7, 47,   MM_32, MM_TRI, 7, 1,       60, 30, 0, 0,
      24, 50, 52, 2,              0, 44, 0, 0,               0, 48, 30, 0,              0, 0, 0, 0,
      82, 50, 2, 0, "STACCATO" },
    { MM_16, MM_SAW, 95, 0,       MM_8, MM_SAW, 7, 52,       MM_32, MM_SAW, 7, 1,       80, 55, 0, 10,
      34, 20, 40, 2,              0, 58, 30, 1,              0, 62, 80, 0,              0, 0, 0, 0,
      74, 40, 2, 0, "OCTAVE BASS" },
    { MM_8, MM_NARROW, 85, 0,     MM_4, MM_TRI, 7, 50,       MM_LO, MM_TRI, 9, 0,       35, 0, 0, 0,
      55, 22, 30, 3,              18, 60, 60, 1,             8, 58, 85, 1,              16, 0, 1, 0,
      70, 30, 2, 0, "THIN LEAD" },
    { MM_8, MM_TRI, 100, 22,      MM_8, MM_TRI, 7, 53,       MM_LO, MM_TRI, 10, 0,      60, 0, 0, 0,
      62, 62, 10, 3,              0, 70, 80, 1,              14, 60, 90, 1,             22, 0, 1, 0,
      72, 20, 2, 0, "WHISTLE" },
    { MM_16, MM_SAW, 90, 30,      MM_16, MM_SAW, 7, 57,      MM_16, MM_SAW, 7, 1,       90, 85, 0, 0,
      40, 25, 50, 2,              30, 66, 50, 1,             10, 60, 90, 1,             0, 0, 0, 0,
      66, 30, 2, 0, "FAT UNISON" },
    { MM_8, MM_SQUARE, 0, 0,      MM_8, MM_SQUARE, 7, 50,    MM_LO, MM_SAW, 14, 0,      0, 0, 100, 0,
      30, 92, 78, 3,              0, 42, 0, 1,               0, 44, 0, 1,               0, 0, 0, 0,
      84, 50, 2, 0, "ZAP DRUM" },
    { MM_16, MM_WIDE, 90, 0,      MM_16, MM_SAW, 7, 52,      MM_32, MM_SQUARE, 7, 1,    70, 50, 0, 70,
      30, 45, 55, 2,              0, 55, 20, 1,              0, 60, 70, 0,              0, 0, 0, 0,
      70, 45, 2, 0, "LOOP GROWL" },
    /* the sweeps and the metal: a deep resonant bass that sweeps down on every note; a slow sweep up and back; OSC 3
     * as an LFO on the filter; the ring modulator (OSC 1 x OSC 2) as a bell, swept through the filter, and clanging */
    { MM_16, MM_SAW, 90, 0,       MM_16, MM_SQUARE, 7, 55,   MM_32, MM_SAW, 7, 1,       60, 40, 0, 10,
      14, 78, 78, 2,              0, 72, 12, 1,              0, 62, 75, 0,              0, 0, 0, 0,
      76, 40, 2, 0, "ROBO SWEEP" },
    { MM_16, MM_SAW, 90, 0,       MM_16, MM_SAW, 7, 58,      MM_32, MM_SAW, 7, 1,       85, 50, 0, 0,
      10, 70, 85, 2,              72, 80, 20, 1,             30, 80, 90, 1,             0, 0, 0, 0,
      72, 30, 2, 0, "SLOW SWEEP" },
    { MM_16, MM_SAW, 90, 0,       MM_16, MM_SQUARE, 7, 54,   MM_LO, MM_TRI, 3, 0,       60, 0, 0, 0,
      35, 70, 30, 2,              0, 60, 50, 0,              0, 60, 85, 0,              70, 0, 0, 1,
      74, 30, 2, 0, "WAH WOBBLE" },
    { MM_8, MM_SQUARE, 10, 0,     MM_8, MM_TRI, 13, 62,      MM_LO, MM_TRI, 7, 0,       0, 0, 0, 0,
      80, 10, 20, 3,              0, 70, 30, 1,              0, 72, 0, 1,               0, 0, 0, 0,
      80, 30, 2, 100, "RING BELL" },
    { MM_8, MM_SAW, 20, 0,        MM_4, MM_SQUARE, 10, 40,   MM_LO, MM_TRI, 7, 0,       0, 0, 0, 0,
      20, 72, 80, 2,              55, 80, 0, 1,              0, 70, 100, 1,             0, 0, 0, 0,
      76, 30, 2, 90, "RING SWEEP" },
    { MM_16, MM_SQUARE, 0, 0,     MM_8, MM_SQUARE, 8, 90,    MM_LO, MM_TRI, 7, 0,       0, 0, 20, 0,
      60, 40, 40, 3,              0, 45, 0, 1,               0, 55, 0, 1,               0, 0, 0, 0,
      82, 50, 2, 100, "METAL CLANG" },
    /* noise and space: wind through the resonant filter, swaying; a gliding lead; a pocket calculator's bleep */
    { MM_16, MM_SAW, 0, 0,        MM_16, MM_SAW, 7, 50,      MM_LO, MM_TRI, 0, 0,       0, 0, 100, 0,
      25, 82, 70, 0,              70, 88, 30, 1,             65, 85, 100, 1,            25, 0, 0, 1,
      80, 0, 2, 0, "WIND NOISE" },
    { MM_8, MM_SAW, 90, 60,       MM_8, MM_SAW, 7, 56,       MM_LO, MM_TRI, 9, 0,       70, 0, 0, 0,
      50, 40, 40, 3,              20, 60, 60, 1,             10, 60, 90, 1,             18, 0, 1, 0,
      88, 20, 2, 0, "SPACE GLIDE" },
    { MM_4, MM_NARROW, 90, 0,     MM_4, MM_SQUARE, 7, 50,    MM_LO, MM_TRI, 7, 0,       0, 0, 0, 0,
      70, 20, 20, 3,              0, 40, 0, 1,               0, 38, 0, 1,               0, 0, 0, 0,
      82, 40, 2, 0, "CALC BLEEP" },
    /* the robot intro's three: a low buzz whose resonant filter climbs a octave and a half in 0.6 s (play C2); a deep
     * bass held closed that opens and swells over four seconds (play D2); a ring-modulated hit, 1.5 kHz against
     * 140 Hz, all sum and difference (play F#4) */
    { MM_16, MM_SAW, 90, 0,       MM_16, MM_SQUARE, 7, 54,   MM_LO, MM_TRI, 7, 0,       50, 0, 0, 0,
      36, 84, 28, 0,              75, 68, 80, 1,             0, 62, 35, 1,              0, 0, 0, 0,
      80, 30, 2, 0, "ZAP RISE" },
    { MM_16, MM_SAW, 90, 0,       MM_16, MM_SAW, 7, 53,      MM_32, MM_SQUARE, 7, 1,    60, 50, 0, 0,
      36, 50, 55, 0,              88, 70, 100, 0,            82, 60, 100, 1,             0, 0, 0, 0,
      74, 30, 2, 0, "DEEP SWELL" },
    { MM_2, MM_SQUARE, 0, 0,      MM_16, MM_SQUARE, 2, 90,   MM_LO, MM_TRI, 7, 0,       0, 0, 8, 0,
      95, 0, 0, 3,                0, 50, 0, 1,               0, 52, 0, 1,               0, 0, 0, 0,
      60, 40, 2, 100, "RING HIT" },
    /* ROBO ZAP uses noise to excite the self-oscillating filter. Its rising contour is independent of
     * the key. The bank provides the repeats via CC 91, 92 and 95.
     * ROBO DRONE favours the two wide pulses. A quiet detuned square an octave below adds movement.
     * The lightly driven ladder lets the descending resonance pick out individual harmonics.
     * ROBO SEQ uses two wide pulses and a saw. The short noise-rich filter attack
     * leaves space for the bank's cutoff changes and eighth-note echo. */
    { MM_8, MM_SAW, 0, 0,         MM_8, MM_SAW, 7, 50,       MM_8, MM_TRI, 7, 1,        0, 0, 16, 0,
      36, 100, 100, 0,             96, 60, 100, 0,            30, 50, 100, 0,             0, 0, 0, 0,
      29, 0, 2, 0, "ROBO ZAP" },
    { MM_8, MM_WIDE, 32, 0,       MM_16, MM_SQUARE, 7, 58,   MM_4, MM_WIDE, 7, 1,       12, 52, 0, 0,
      13, 98, 100, 0,              0, 100, 1, 1,              38, 40, 100, 1,            0, 0, 0, 0,
      35, 0, 2, 0, "ROBO DRONE" },
    { MM_16, MM_TRI, 59, 0,       MM_8, MM_SAW, 7, 50,       MM_4, MM_WIDE, 7, 1,     46, 26, 85, 0,
      61, 93, 29, 0,              0, 23, 0, 1,               2, 57, 0, 1,               0, 0, 0, 0,
      65, 30, 2, 0, "ROBO SEQ" },
};
#define MM_N_PATCHES ((uint32_t)(sizeof MM_PATCHES / sizeof MM_PATCHES[0]))

#define ST(n, g) { n, KK_##g, 0, 0 }
#define SA(n, g) { n, KK_##g, 1, 0 }
#define RS { 50, KK_REST, 0, 0 }
/* the patterns: notes as written (C3 = 48; the keys transpose from C3), sixteenths at the tempo */
static const kk_seq_t MM_SEQS[] = {
    { { SA(38, HALF), RS, ST(50, SHORT), RS, ST(38, HALF), RS, ST(50, SHORT), ST(38, SHORT),
        SA(41, HALF), RS, ST(53, SHORT), RS, ST(36, HALF), RS, ST(48, SHORT), ST(36, SHORT) },
      16, 115, 0, 0, "PULSE D" },
    { { SA(38, SHORT), ST(38, SHORT), ST(45, SHORT), ST(50, SHORT), ST(48, SHORT), ST(45, SHORT), ST(41, SHORT), ST(43, SHORT),
        SA(38, SHORT), ST(38, SHORT), ST(45, SHORT), ST(50, SHORT), ST(53, SHORT), ST(50, SHORT), ST(48, SHORT), ST(45, SHORT) },
      16, 115, 0, 0, "RUN D" },
    { { SA(38, LONG), RS, RS, ST(38, SHORT), RS, RS, ST(41, SHORT), RS,
        ST(43, LONG), RS, RS, ST(43, SHORT), RS, ST(45, SHORT), ST(48, SHORT), RS },
      16, 115, 0, 0, "STABS" },
    { { SA(38, HALF), ST(50, SHORT), ST(38, HALF), ST(50, SHORT), ST(40, HALF), ST(52, SHORT), ST(41, HALF), ST(53, SHORT),
        SA(43, HALF), ST(55, SHORT), ST(41, HALF), ST(53, SHORT), ST(40, HALF), ST(52, SHORT), ST(36, HALF), ST(48, SHORT) },
      16, 115, 0, 0, "WALK OCT" },
    { { SA(38, LONG), ST(38, TIE), ST(45, LONG), RS, ST(50, SHORT), RS, ST(48, LONG), ST(48, TIE),
        SA(46, LONG), ST(46, TIE), ST(45, LONG), RS, ST(41, SHORT), ST(43, SHORT), ST(45, LONG), RS,
        SA(38, LONG), ST(38, TIE), ST(45, LONG), RS, ST(50, SHORT), RS, ST(53, LONG), ST(52, TIE),
        SA(50, LONG), ST(48, SHORT), ST(46, SHORT), ST(45, SHORT), ST(43, SHORT), ST(41, SHORT), ST(40, LONG), RS },
      32, 115, 0, 0, "TWO BARS" },
    { { SA(38, SHORT), RS, ST(38, SHORT), RS, ST(38, SHORT), ST(50, SHORT), ST(38, SHORT), RS,
        SA(38, SHORT), RS, ST(38, SHORT), RS, ST(36, SHORT), ST(48, SHORT), ST(36, SHORT), RS },
      16, 128, 0, 0, "DRIVE" },
};
#define MM_N_SEQS ((uint32_t)(sizeof MM_SEQS / sizeof MM_SEQS[0]))
#undef ST
#undef SA
#undef RS

#endif
