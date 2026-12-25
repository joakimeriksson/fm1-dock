/* SPDX-License-Identifier: GPL-3.0-only */
/* KR-1's host settings record: the user state that survives a module switch
 * and a power cycle. Everything here is a small integer, so the record stays
 * well inside the host's 240-byte limit. The running state is deliberately
 * not stored: the module always comes back stopped.
 */
#ifndef KR1_SETTINGS_H
#define KR1_SETTINGS_H

#include <stdint.h>

#include "krypton.h"

#define KR1_SETTINGS_MAGIC 0x314b524bu          /* "KRK1" in the record's bytes */
#define KR1_SETTINGS_VERSION 4u

#define KR1_DEFAULT_RHYTHM KRYPTON_RHYTHM_ROCK_1
#define KR1_DEFAULT_TEMPO 120u
#define KR1_DEFAULT_SWING_PCT 50u
#define KR1_DEFAULT_SWING_MODE KRYPTON_SWING_ONLY
#define KR1_DEFAULT_MASTER_PCT 50u
#define KR1_DEFAULT_GROUP_VOLUME_PCT 72u
#define KR1_DEFAULT_GROUP_PAN_PCT 50u
#define KR1_DEFAULT_FX_MODE 0u
#define KR1_DEFAULT_MIDI_ON 0u
#define KR1_DEFAULT_MIDI_SYNC 0u
#define KR1_DEFAULT_MIDI_CH 10u        /* General MIDI percussion channel */

/* The selected rhythm is packed like KRYPTON_RHYTHM(). Bit 15 is a module flag
 * meaning no rhythm key is selected; the variation bits are still kept so the
 * A/B/C selection survives clearing the rhythm. */
#define KR1_RHYTHM_NONE_FLAG 0x8000u
#define KR1_GROUP_NONE 16u
#define KR1_RHYTHM_NONE(variation) \
    ((uint16_t)((uint32_t)KR1_RHYTHM_NONE_FLAG | \
                ((uint32_t)(variation) & 0x0Fu)))
#define KR1_RHYTHM_GROUP(rhythm) (((uint32_t)(rhythm) >> 4) & 0x0Fu)
#define KR1_RHYTHM_VARIATION(rhythm) ((uint32_t)(rhythm) & 0x0Fu)
#define KR1_RHYTHM_IS_NONE(rhythm) \
    (((uint32_t)(rhythm) & (uint32_t)KR1_RHYTHM_NONE_FLAG) != 0u)

typedef struct kr1_settings {
    uint32_t magic;
    uint16_t version;
    uint16_t rhythm;                            /* KRYPTON_RHYTHM(group, variation) */
    uint16_t tempo_bpm;
    uint16_t tempo_frac_q16;
    uint8_t swing_pct;
    uint8_t swing_mode;                         /* KRYPTON_SWING_ONLY / ALL_RHYTHMS */
    uint8_t master_pct;
    uint8_t group_vol_pct[KRYPTON_VOLUME_GROUP_COUNT];
    uint8_t group_pan_pct[KRYPTON_VOLUME_GROUP_COUNT];
    uint8_t fx_mode;                            /* 0 VOLUME, 1 PAN */
    uint8_t midi_on;                            /* 0 off, 1 on (notes and clock) */
    uint8_t midi_sync;                          /* 0 internal tempo, 1 follow external clock */
    uint8_t midi_ch;                            /* 1..16 note channel (default 10) */
} kr1_settings_t;

/* The stored values are knob positions in percent. Swing and pan are linear;
 * the group volumes use the kr79 taper. The master is linear over a 0..2x
 * range, so half travel is unity. */

/* The tempo in tenths of a BPM, the fine step of the tempo knob. */
static inline uint32_t kr1_tempo_tenths(const kr1_settings_t *s)
{
    return (uint32_t)s->tempo_bpm * 10u +
           (((uint32_t)s->tempo_frac_q16 * 10u + 32768u) >> 16);
}

/* Store a tempo given in tenths of a BPM, clamped to the panel range. */
static inline void kr1_tempo_set_tenths(kr1_settings_t *s, uint32_t tenths)
{
    if (tenths < 380u)
        tenths = 380u;
    else if (tenths > 3800u)
        tenths = 3800u;
    s->tempo_bpm = (uint16_t)(tenths / 10u);
    s->tempo_frac_q16 = (uint16_t)(((tenths % 10u) * 65536u + 5u) / 10u);
}

/* 0..100 percent to Q16, rounded down; 100 is exactly 1.0. */
static inline int32_t kr1_pct_q16(uint32_t pct)
{
    return (int32_t)(pct * 65536u / 100u);
}

/* Swing knob position -> krypton's swing amount. libkrypton applies the
 * panel's reverse-log taper itself, so half travel is the 2:1 triplet. */
static inline int32_t kr1_swing_q16(uint32_t pct)
{
    return (int32_t)((pct * 65536u + 50u) / 100u);
}

/* The swing amount as the first note's share of the eighth-note pair, in
 * percent: 50% is straight and half travel is the 2:1 triplet (67%). This
 * follows libkrypton's reverse-log taper, not the linear knob position. */
uint32_t kr1_swing_display_pct(uint32_t pct);

/* Master knob position -> master Q16, linear from 0 to 2x across the travel,
 * so half travel is unity and the knob points up at the 1.00 default. */
static inline int32_t kr1_master_q16(uint32_t pct)
{
    if (pct > 100u)
        pct = 100u;
    return (int32_t)((pct * 2u * 65536u + 50u) / 100u);
}

/* Group volume knob position -> gain Q16 (kr79's groupGainFromKnob: the
 * square of the position, up to 2x at full travel). */
static inline int32_t kr1_group_volume_q16(uint32_t pct)
{
    if (pct > 100u)
        pct = 100u;
    return (int32_t)((pct * pct * 2u * 65536u + 5000u) / 10000u);
}

/* Group pan knob position -> pan Q16, centred at half travel. */
static inline int32_t kr1_group_pan_q16(uint32_t pct)
{
    return (int32_t)((pct * 65536u + 50u) / 100u);
}

void kr1_settings_defaults(kr1_settings_t *s);
void kr1_settings_sanitize(kr1_settings_t *s);
int kr1_settings_load(const struct hb_host *h, kr1_settings_t *s);
void kr1_settings_save(const struct hb_host *h, const kr1_settings_t *s);

#endif /* KR1_SETTINGS_H */
