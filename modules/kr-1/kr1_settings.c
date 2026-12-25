/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>

#include "hb_module.h"
#include "kr1_settings.h"

static uint8_t clamp_pct(uint32_t v)
{
    return (uint8_t)(v > 100u ? 100u : v);
}

/* libkrypton's 17-point panel taper, repeated here so the display can report
 * the swing the engine produces instead of the knob's linear position. */
static const uint16_t SWING_DISPLACEMENT[17] = {
    0u, 6214u, 10409u, 13483u, 15861u, 17774u, 19356u, 20694u, 21845u,
    22851u, 23739u, 24532u, 25246u, 25893u, 26483u, 27025u, 27525u
};

uint32_t kr1_swing_display_pct(uint32_t pct)
{
    uint32_t swing, scaled, index, fraction, displacement;

    if (pct > 100u)
        pct = 100u;
    swing = (uint32_t)kr1_swing_q16(pct);
    scaled = swing * (17u - 1u);
    index = scaled / 65536u;
    fraction = scaled % 65536u;
    displacement = SWING_DISPLACEMENT[index];
    if (index + 1u < 17u) {
        uint32_t next = SWING_DISPLACEMENT[index + 1u];

        displacement += ((next - displacement) * fraction + 32768u) / 65536u;
    }
    return ((65536u + displacement) * 100u + 65536u) / 131072u;
}

void kr1_settings_defaults(kr1_settings_t *s)
{
    uint32_t g;

    s->magic = KR1_SETTINGS_MAGIC;
    s->version = KR1_SETTINGS_VERSION;
    s->rhythm = (uint16_t)KR1_DEFAULT_RHYTHM;
    s->tempo_bpm = KR1_DEFAULT_TEMPO;
    s->tempo_frac_q16 = 0u;
    s->swing_pct = KR1_DEFAULT_SWING_PCT;
    s->swing_mode = KR1_DEFAULT_SWING_MODE;
    s->master_pct = KR1_DEFAULT_MASTER_PCT;
    for (g = 0; g < KRYPTON_VOLUME_GROUP_COUNT; g++) {
        s->group_vol_pct[g] = KR1_DEFAULT_GROUP_VOLUME_PCT;
        s->group_pan_pct[g] = KR1_DEFAULT_GROUP_PAN_PCT;
    }
    s->fx_mode = KR1_DEFAULT_FX_MODE;
    s->midi_on = KR1_DEFAULT_MIDI_ON;
    s->midi_sync = KR1_DEFAULT_MIDI_SYNC;
    s->midi_ch = KR1_DEFAULT_MIDI_CH;
}

void kr1_settings_sanitize(kr1_settings_t *s)
{
    uint32_t g, group, variation;
    uint32_t known = (uint32_t)KR1_RHYTHM_NONE_FLAG |
                     (0x0Fu << 4) | 0x07u;

    s->magic = KR1_SETTINGS_MAGIC;
    s->version = KR1_SETTINGS_VERSION;

    group = KR1_RHYTHM_GROUP(s->rhythm);
    variation = KR1_RHYTHM_VARIATION(s->rhythm);
    if (((uint32_t)s->rhythm & ~known) != 0u ||
        (variation != KRYPTON_VARIATION_NONE &&
         variation != KRYPTON_VARIATION_A &&
         variation != KRYPTON_VARIATION_B &&
         variation != KRYPTON_VARIATION_C) ||
        (!KR1_RHYTHM_IS_NONE(s->rhythm) &&
         group >= KRYPTON_RHYTHM_GROUP_COUNT))
        s->rhythm = (uint16_t)KR1_DEFAULT_RHYTHM;

    if (s->tempo_bpm < 38u) {
        s->tempo_bpm = 38u;
        s->tempo_frac_q16 = 0u;
    } else if (s->tempo_bpm > 380u) {
        s->tempo_bpm = 380u;
        s->tempo_frac_q16 = 0u;
    } else if (s->tempo_bpm == 380u && s->tempo_frac_q16 != 0u) {
        s->tempo_frac_q16 = 0u;                /* keep the tempo in range */
    }
    if (s->swing_pct > 100u)
        s->swing_pct = 100u;
    if (s->swing_mode != KRYPTON_SWING_ONLY &&
        s->swing_mode != KRYPTON_SWING_ALL_RHYTHMS)
        s->swing_mode = KRYPTON_SWING_ONLY;
    s->master_pct = clamp_pct(s->master_pct);
    for (g = 0; g < KRYPTON_VOLUME_GROUP_COUNT; g++) {
        s->group_vol_pct[g] = clamp_pct(s->group_vol_pct[g]);
        s->group_pan_pct[g] = clamp_pct(s->group_pan_pct[g]);
    }
    if (s->fx_mode > 1u)
        s->fx_mode = 0u;
    s->midi_on = s->midi_on ? 1u : 0u;
    s->midi_sync = s->midi_sync ? 1u : 0u;
    if (s->midi_ch < 1u)
        s->midi_ch = KR1_DEFAULT_MIDI_CH;
    else if (s->midi_ch > 16u)
        s->midi_ch = 16u;
}

int kr1_settings_load(const hb_host_t *h, kr1_settings_t *s)
{
    if (h->load(s, sizeof *s) != 0 ||
        s->magic != KR1_SETTINGS_MAGIC ||
        s->version != KR1_SETTINGS_VERSION) {
        kr1_settings_defaults(s);
        return 0;
    }
    kr1_settings_sanitize(s);
    return 1;
}

void kr1_settings_save(const hb_host_t *h, const kr1_settings_t *s)
{
    h->save(s, sizeof *s);
}
