/*
 * kr55_mixer.c - the per-instrument gains and pans, the master volume and the
 * stereo output stage.
 *
 * The KR-55 panel has six instrument-volume controls, not twelve: bass drum;
 * snare drum; cymbal; hi-hat; tom-tom/conga; rim-shot/cow bell/claves. The
 * library stores one gain and one pan per instrument; a group fader writes
 * every instrument of its group, so the panel grouping and the
 * per-instrument settings cannot disagree. Panel and per-instrument gains are
 * attenuators; the master is the only boost stage.
 *
 * The output conversion reserves one guard bit. Up to ten voices can sound at
 * once on the hardware (the congas and toms share two channels), and the
 * measured worst-case mix peaks at about 2.6x full scale, so the channel sums
 * are scaled down by two before the Q15 conversion. That lands the worst
 * legal stack near 1.3 full scale, and the soft-knee limiter (built in by
 * default) rounds it into the Q15 rail instead of clipping, so the master's
 * upper gain range does not hard-clip either.
 */

#include "kr55_internal.h"

/* The panel and per-instrument gains are attenuators, matching the hardware
 * faders: silence to unity. The master is the only boost stage, up to two
 * times unity, so a host can recover the guard-bit attenuation. These bounds
 * also keep the 64-bit accumulation far inside int64_t on both channels. */
#define KR55_PANEL_MAX_Q16 KR55_Q16_ONE
#define KR55_MASTER_MAX_Q16 (2 * KR55_Q16_ONE)

/* Guard bit before the Q15 output conversion. It covers two full-scale voices
 * and halves the measured ~2.6x worst-case mix of every legal simultaneous
 * voice; the limiter compresses the over-rail remainder into the rail. The
 * shift happens in int64_t so the guard bit survives instead of clipping at
 * the int32 Q31 rail. */
#define KR55_MIX_HEADROOM_BITS 1
#define KR55_MIX_HEADROOM_SHIFT (16 + KR55_MIX_HEADROOM_BITS)
#define KR55_MIX_HEADROOM_HALF ((int64_t)1 << (15 + KR55_MIX_HEADROOM_BITS))

void kr55_mixer_init(struct kr55_mixer *mixer)
{
    unsigned int instr;

    mixer->master_q16 = KR55_Q16_ONE;
    for (instr = 0u; instr < (unsigned int)KRYPTON_INSTR_COUNT; instr++) {
        mixer->instr_gain_q16[instr] = KR55_Q16_ONE;
        mixer->instr_pan_q16[instr] = KR55_Q16_ONE / 2;
        kr55_mixer_pan_coefficients(KR55_Q16_ONE, KR55_Q16_ONE / 2,
                                    &mixer->coef_left_q25[instr],
                                    &mixer->coef_right_q25[instr]);
    }
}

void kr55_mixer_set_master(struct kr55_mixer *mixer, int32_t volume_q16)
{
    mixer->master_q16 = kr55_clamp_i32(volume_q16, 0, KR55_MASTER_MAX_Q16);
}

void kr55_mixer_set_instr_gain(struct kr55_mixer *mixer, krypton_instr instr,
                               int32_t gain_q16)
{
    if ((instr < 0) || (instr >= KRYPTON_INSTR_COUNT)) {
        return;
    }
    mixer->instr_gain_q16[instr] =
        kr55_clamp_i32(gain_q16, 0, KR55_PANEL_MAX_Q16);
    kr55_mixer_pan_coefficients(mixer->instr_gain_q16[instr],
                                mixer->instr_pan_q16[instr],
                                &mixer->coef_left_q25[instr],
                                &mixer->coef_right_q25[instr]);
}

void kr55_mixer_set_instr_pan(struct kr55_mixer *mixer, krypton_instr instr,
                              int32_t pan_q16)
{
    if ((instr < 0) || (instr >= KRYPTON_INSTR_COUNT)) {
        return;
    }
    mixer->instr_pan_q16[instr] = kr55_clamp_i32(pan_q16, 0, KR55_Q16_ONE);
    kr55_mixer_pan_coefficients(mixer->instr_gain_q16[instr],
                                mixer->instr_pan_q16[instr],
                                &mixer->coef_left_q25[instr],
                                &mixer->coef_right_q25[instr]);
}

void kr55_mixer_set_group(struct kr55_mixer *mixer, krypton_volume_group group,
                          int32_t volume_q16)
{
    unsigned int instr;

    if ((group < 0) || (group >= KRYPTON_VOLUME_GROUP_COUNT)) {
        return;
    }
    /* The fader carries several instruments: writing each member's gain is
     * what keeps the panel control and the per-instrument settings equal. */
    for (instr = 0u; instr < (unsigned int)KRYPTON_INSTR_COUNT; instr++) {
        if (kr55_mixer_group_for_instr((krypton_instr)instr) ==
            (unsigned int)group) {
            kr55_mixer_set_instr_gain(mixer, (krypton_instr)instr, volume_q16);
        }
    }
}

void kr55_mixer_set_group_pan(struct kr55_mixer *mixer,
                              krypton_volume_group group, int32_t pan_q16)
{
    unsigned int instr;

    if ((group < 0) || (group >= KRYPTON_VOLUME_GROUP_COUNT)) {
        return;
    }
    /* Symmetric with the group fader: the pan writes every instrument its
     * group carries, so the panel grouping and the pans cannot disagree. */
    for (instr = 0u; instr < (unsigned int)KRYPTON_INSTR_COUNT; instr++) {
        if (kr55_mixer_group_for_instr((krypton_instr)instr) ==
            (unsigned int)group) {
            kr55_mixer_set_instr_pan(mixer, (krypton_instr)instr, pan_q16);
        }
    }
}

unsigned int kr55_mixer_group_for_instr(krypton_instr instr)
{
    switch (instr) {
    case KRYPTON_INSTR_BASS_DRUM:
        return KRYPTON_VOLUME_GROUP_BASS_DRUM;

    case KRYPTON_INSTR_SNARE:
        return KRYPTON_VOLUME_GROUP_SNARE;

    case KRYPTON_INSTR_CYMBAL:
        return KRYPTON_VOLUME_GROUP_CYMBAL;

    case KRYPTON_INSTR_CLOSED_HAT:
    case KRYPTON_INSTR_OPEN_HAT:
        return KRYPTON_VOLUME_GROUP_HI_HAT;

    case KRYPTON_INSTR_LOW_CONGA:
    case KRYPTON_INSTR_HIGH_CONGA:
    case KRYPTON_INSTR_BASS_TOM:
    case KRYPTON_INSTR_TOM_TOM:
        return KRYPTON_VOLUME_GROUP_TOM_CONGA;

    case KRYPTON_INSTR_RIMSHOT:
    case KRYPTON_INSTR_CLAVES:
    case KRYPTON_INSTR_COWBELL:
        return KRYPTON_VOLUME_GROUP_RIMSHOT_COWBELL_CLAVES;

    default:
        return KRYPTON_VOLUME_GROUP_BASS_DRUM;
    }
}

void kr55_mixer_pan_coefficients(int32_t gain_q16, int32_t pan_q16,
                                 int32_t *left_q25, int32_t *right_q25)
{
    *left_q25 = (int32_t)(((int64_t)gain_q16 *
                           (int64_t)(KR55_Q16_ONE - pan_q16)) >> 7);
    *right_q25 = (int32_t)(((int64_t)gain_q16 * (int64_t)pan_q16) >> 7);
}

#if KR55_FX_LIMITER
/* Soft knee peak limiter in the Q15 output domain.
 *
 * Below the knee the value is unchanged. Above it the excess u over the knee
 * follows y = T + u - u^2 / (4 S), where S is the distance from the knee to
 * the rail. That curve leaves the knee with slope 1, reaches the rail at
 * u = 2 S with slope 0, and is then held there. The guard bit and the master
 * boost can put the value above the rail, so u is clamped to 2 S. The final
 * narrow clamp below catches the exact top code.
 *
 * Most samples sit below the knee, so an early return skips the knee-curve
 * divide entirely; only the over-rail remainder pays for it. */
static int64_t kr55_output_limit(int64_t value)
{
    int64_t mag = (value < 0) ? -value : value;
    int64_t excess;
    int64_t knee;

    if (mag <= KR55_LIMIT_KNEE_Q15) {
        return value;
    }
    excess = mag - KR55_LIMIT_KNEE_Q15;
    if (excess > KR55_LIMIT_CURVE_Q15) {
        excess = KR55_LIMIT_CURVE_Q15;
    }
    knee = KR55_LIMIT_KNEE_Q15 + excess -
           ((excess * excess) / KR55_LIMIT_DEN_Q15);
    return (value < 0) ? -knee : knee;
}
#endif

int16_t kr55_mixer_to_q15(const struct kr55_mixer *mixer, int64_t sum_q31)
{
    /* The master multiply and the guard-bit conversion collapse into one
     * rounded shift. With p = sum * master, floor((floor(p / 2^16) + 2^16) /
     * 2^17) equals floor((p + 2^32) / 2^33) for both signs, so the two
     * shifts become one. The master is unity by default, where the multiply
     * is the identity: skip it and use the smaller sum-scale form. */
    int64_t value;

    if (mixer->master_q16 == KR55_Q16_ONE) {
        value = (sum_q31 + KR55_MIX_HEADROOM_HALF) >>
                KR55_MIX_HEADROOM_SHIFT;
    } else {
        int64_t scaled = sum_q31 * (int64_t)mixer->master_q16;

        value = (scaled + (KR55_MIX_HEADROOM_HALF << 16)) >>
                (KR55_MIX_HEADROOM_SHIFT + 16);
    }

#if KR55_FX_LIMITER
    value = kr55_output_limit(value);
#endif

    /* Clamp with conditional moves rather than jumps. The guard-bit shift is
     * inside the conversion, so this is the whole 64-bit -> Q15 stage; only
     * the saturating narrow remains and both edges are branchless min/max. */
    value = (value > 32767) ? 32767 : value;
    value = (value < -32768) ? -32768 : value;
    return (int16_t)value;
}
