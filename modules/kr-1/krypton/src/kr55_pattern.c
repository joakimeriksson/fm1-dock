/*
 * kr55_pattern.c - rhythm selection and the sample-clocked step sequencer.
 *
 * The KR-55 plays a sixteenth-note grid. A pattern is a run of active-low ROM
 * step bytes; this file resolves each byte through the group's instrument
 * select lines and triggers the voices at a step boundary.
 *
 * The panel rules are modelled here too. The 16 switches are one series chain,
 * so the highest group number wins the ROM address. The WALTZ and 5/4 buttons
 * also have direct counter-reset contacts and shorten the cycle even when a
 * higher-numbered button wins; BALLAD only shortens the cycle when it is the
 * winner, because it has no separate reset contact. The a/b/c and SWING lines
 * are wired-OR diode buses, so every held button contributes to the voice
 * routing and swing regardless of which one wins the ROM address.
 *
 * The tempo is a Q16 BPM value. A sixteenth-note step lasts
 * 15 * sample_rate / bpm samples, which is held as an exact whole plus
 * fractional sample count and handed out one sample at a time, so fractional
 * tempos do not drift. Every group, Ballad included, uses the same step clock;
 * the meter only changes how many steps make a measure. Swing is an
 * eighth-note feel on the sixteenth-note grid: the off-beat eighth of each
 * four-step pair starts late, stretching both of its predecessor's
 * sixteenths and shortening both of its own by half the pair displacement.
 * The pair keeps the exact straight duration, so the clock still does not
 * drift, and the two sixteenths inside each eighth remain nearly equal. The
 * control approximates the panel's
 * reverse-log taper with a 17-point piecewise-linear curve: half travel is
 * the 2:1 triplet and full travel is the 71:29 pair (about 2.45:1).
 */

#include <string.h>

#include "kr55_internal.h"

/* The a/b/c instrument-select lines of each front-panel group, decoded from
 * the diode matrix. c selects congas (high) or toms (low); a and b select the
 * two multiplexed ROM outputs. */
struct kr55_group_route {
    uint8_t a;
    uint8_t b;
    uint8_t c;
};

static const struct kr55_group_route kr55_group_routes
    [KRYPTON_RHYTHM_GROUP_COUNT] = {
        /* 1  Waltz                     */ { 0u, 0u, 0u },
        /* 2  Ballad                    */ { 0u, 0u, 0u },
        /* 3  5/4 Beat                  */ { 0u, 0u, 1u },
        /* 4  Mambo/Rumba/Beguine       */ { 0u, 1u, 1u },
        /* 5  Pops                      */ { 0u, 0u, 0u },
        /* 6  Rock 4/5/6                */ { 1u, 0u, 0u },
        /* 7  Rock 10/11/12             */ { 0u, 0u, 0u },
        /* 8  Disco 4/5/6               */ { 1u, 0u, 0u },
        /* 9  Fox Trot/Shuffle/March    */ { 0u, 0u, 0u },
        /* 10 Swing                     */ { 0u, 0u, 1u },
        /* 11 Bossanova                 */ { 1u, 1u, 1u },
        /* 12 Cha-Cha/Samba/Afro        */ { 1u, 1u, 1u },
        /* 13 Enka/Tango/Habanera       */ { 0u, 0u, 0u },
        /* 14 Rock 1/2/3                */ { 0u, 0u, 0u },
        /* 15 Rock 7/8/9                */ { 1u, 0u, 0u },
        /* 16 Disco 1/2/3               */ { 0u, 0u, 0u }
    };

static void update_lamps(struct kr55_sequencer *seq);
static void set_main_active(struct kr55_sequencer *seq, uint8_t step);
static const struct kr55_pattern *active_for_step(
    const struct kr55_sequencer *seq, uint8_t step);
static void apply_selection(struct kr55_context_s *ctx, uint16_t buttons,
                            uint8_t variation, uint8_t restart);
static uint8_t intro_play_steps(const struct kr55_sequencer *seq);
static uint8_t fill_play_steps(const struct kr55_sequencer *seq);

/* Swing applies to the Swing group in SWING_ONLY mode, to every pattern in
 * ALL_RHYTHMS mode, and always when the Swing button is held on its shared
 * diode bus. resolve_selection() sets swing_auto for any held Swing button,
 * including a lone selection of the Swing group, so no group check is needed
 * here. The amount itself is zero by default, so the switch position alone
 * does not change the timing. */
static int swing_is_active(const struct kr55_sequencer *seq)
{
    if (seq->swing_q16 == 0u) {
        return 0;
    }
    if (seq->swing_mode == (uint8_t)KRYPTON_SWING_ALL_RHYTHMS) {
        return 1;
    }
    return seq->swing_auto != 0u;
}

/* Under the external clock the knob is ignored: whenever the switch or a held
 * Swing button makes swing apply, the amount is the fixed 2:1 triplet. The
 * scope rules are the same as the sample clock's, so SWING_ONLY still limits
 * swing to the Swing group and ALL_RHYTHMS still applies it everywhere. */
static int swing_is_active_external(const struct kr55_sequencer *seq)
{
    if (seq->swing_mode == (uint8_t)KRYPTON_SWING_ALL_RHYTHMS) {
        return 1;
    }
    return seq->swing_auto != 0u;
}

/* The swing displacement as a fraction of an eighth note, in Q16. The panel's
 * SWING BEAT pot is a reverse-log (C-taper) control, so its resistance rises
 * steeply at first and then flattens. Model its resistance fraction as
 * f(x) = log(1 + k*x) / log(1 + k), with k chosen so that half travel pushes
 * the off-beat eighth far enough to make the classic 2:1 triplet. With the
 * displacement a fraction q of an eighth note, the pair ratio is
 * (1 + q) / (1 - q); the curve is built to reach q = 1/3 at half travel (the
 * 2:1 triplet) and q = 21/50 at full travel, the 71:29 pair (about 2.45:1). The curve is sampled at 17 knob positions
 * and linearly interpolated; only the 16 short segments are evaluated. The
 * displacement is a whole sample count so the samples added to the on-beat
 * eighth are removed from the off-beat eighth and the pair keeps its exact
 * straight length. */
#define KR55_SWING_TABLE_SIZE 17u

static const uint16_t kr55_swing_displacement_table[KR55_SWING_TABLE_SIZE] = {
    0u, 6214u, 10409u, 13483u, 15861u, 17774u, 19356u, 20694u, 21845u,
    22851u, 23739u, 24532u, 25246u, 25893u, 26483u, 27025u, 27525u
};

static uint32_t swing_displacement_q16(const struct kr55_sequencer *seq)
{
    uint32_t swing = seq->swing_q16;
    uint32_t scaled;
    uint32_t index;
    uint32_t fraction;
    uint32_t displacement;

    /* Keep the table index in bounds for any future writer of swing_q16
     * that skips the public setter's clamp. */
    if (swing > 65536u) {
        swing = 65536u;
    }

    scaled = swing * (KR55_SWING_TABLE_SIZE - 1u);
    index = scaled / 65536u;
    fraction = scaled % 65536u;
    displacement = kr55_swing_displacement_table[index];

    if ((index + 1u) < KR55_SWING_TABLE_SIZE) {
        uint32_t next = kr55_swing_displacement_table[index + 1u];

        displacement += (uint32_t)(
            ((uint64_t)(next - displacement) * fraction + 32768u) / 65536u);
    }
    return displacement;
}

/* Clocks the step at `phase` lasts under the external clock. A straight
 * sixteenth is PPQN/4 clocks; the fixed 2:1 triplet stretches the two on-beat
 * sixteenths to PPQN/3 and shortens the two off-beat ones to PPQN/6. At the
 * fixed 24 PPQN that is 8, 8, 4, 4, so a quarter is exactly 24 clocks and the
 * schedule cannot drift against the MIDI clock. */
static uint8_t clock_step_ticks(const struct kr55_sequencer *seq, uint8_t phase)
{
    phase &= 3u;

    if (swing_is_active_external(seq) != 0) {
        return (uint8_t)((phase < 2u) ? (KR55_CLOCK_PPQN / 3u)
                                      : (KR55_CLOCK_PPQN / 6u));
    }
    return (uint8_t)(KR55_CLOCK_PPQN / 4u);
}

/* Latch the whole-sample length of the step that is starting and hand the
 * accumulated sub-sample fraction one whole sample at a time. On the
 * sixteenth-note grid the four steps of an eighth-note pair are the on-beat
 * sixteenth, its second sixteenth, the off-beat sixteenth and its second
 * sixteenth. Swing delays the off-beat eighth by stretching both sixteenths of
 * the on-beat eighth and shortening both sixteenths of the off-beat eighth by
 * half the pair displacement, so the pair keeps its straight length and the
 * two sixteenths inside each eighth stay nearly equal. */
static void latch_step(struct kr55_sequencer *seq)
{
    uint32_t length;

    seq->step_remainder += seq->step_fraction;
    if (seq->step_remainder >= seq->step_den) {
        seq->step_remainder -= seq->step_den;
        length = seq->step_whole + 1u;
    } else {
        length = seq->step_whole;
    }

    if (swing_is_active(seq) != 0) {
        uint32_t displacement = (uint32_t)(
            ((uint64_t)seq->step_whole * 2u * swing_displacement_q16(seq) +
             32768u) / 65536u);
        uint32_t phase = seq->step & 3u;
        uint32_t half = displacement / 2u;
        uint32_t rest = displacement - half;

        if (phase == 0u) {
            length += half;
        } else if (phase == 1u) {
            length += rest;
        } else if (phase == 2u) {
            length = (length > half) ? (length - half) : 1u;
        } else {
            length = (length > rest) ? (length - rest) : 1u;
        }
    }

    seq->step_samples = length;
}

/* Store the exact step period num/den samples. The sub-sample phase is kept
 * across a tempo change, rescaled to the new denominator. */
static void set_step_period(struct kr55_sequencer *seq, uint64_t num,
                            uint32_t den)
{
    uint32_t whole = (uint32_t)(num / den);
    uint32_t fraction = (uint32_t)(num % den);

    if (seq->step_den != 0u) {
        uint64_t scaled =
            (((uint64_t)seq->step_remainder * den) + (seq->step_den / 2u)) /
            seq->step_den;

        seq->step_remainder = (scaled < den) ? (uint32_t)scaled : 0u;
    } else {
        seq->step_remainder = den / 2u;
    }

    if (whole == 0u) {
        whole = 1u;
        fraction = 0u;
    }

    seq->step_den = den;
    seq->step_whole = whole;
    seq->step_fraction = fraction;
    latch_step(seq);

    if (seq->step_pos > seq->step_samples) {
        seq->step_pos = seq->step_samples;
    }
}

/* The exact straight sixteenth-note period in samples, as num/den. The panel
 * tempo sets one clock for every group; the Ballad pattern keeps the same
 * sixteenth-note step as the rest of the rhythms. */
static uint64_t step_period_num(const struct kr55_context_s *ctx)
{
    const uint64_t sixteenth = 15u;

    return sixteenth * ctx->sample_rate * 65536u;
}

static void update_step_period(struct kr55_context_s *ctx)
{
    if (ctx == 0) {
        return;
    }
    /* The beat period is dormant under the external clock: tempo_q16 is zero
     * there, and a selection change must not try to divide by it. Leaving the
     * external clock calls this again from a real tempo. */
    if (ctx->sequencer.external_clock != 0u) {
        return;
    }
    set_step_period(&ctx->sequencer, step_period_num(ctx),
                    ctx->sequencer.tempo_q16);
}

void kr55_pattern_set_tempo(struct kr55_context_s *ctx, uint32_t tempo_q16)
{
    struct kr55_sequencer *seq;
    uint8_t was_external;

    if (ctx == 0) {
        return;
    }
    seq = &ctx->sequencer;
    was_external = seq->external_clock;

    /* A zero tempo is the sentinel of the external clock: the sample clock
     * stops moving the playhead and krypton_clock_tick() drives the steps.
     * Any other value (including a zero BPM with a non-zero fraction) resumes
     * the internal sample clock, the same rule the sibling library uses. */
    if (tempo_q16 == 0u) {
        if (was_external != 0u) {
            /* Already external: re-asserting the sentinel must not restart
             * the clock counters of the step in play. */
            return;
        }
        seq->external_clock = 1u;
        seq->tempo_q16 = 0u;
        if ((seq->running != 0u) && (seq->started != 0u)) {
            /* A step is in play: its length was counted in samples and is
             * unknowable to the arriving clocks. Let it restart its full
             * length on the MIDI clock grid instead of cutting it short at
             * the first clock. */
            seq->clock_ticks = 0u;
            seq->clock_step_ticks = clock_step_ticks(seq, seq->step);
            return;
        }
        seq->clock_ticks = 0u;
        seq->clock_step_ticks = 0u;
        return;
    }

    seq->external_clock = 0u;

    if (tempo_q16 < KR55_MIN_TEMPO_Q16) {
        tempo_q16 = KR55_MIN_TEMPO_Q16;
    }
    if (tempo_q16 > KR55_MAX_TEMPO_Q16) {
        tempo_q16 = KR55_MAX_TEMPO_Q16;
    }
    seq->tempo_q16 = tempo_q16;

    update_step_period(ctx);

    if ((was_external != 0u) && (seq->running != 0u) &&
        (seq->started != 0u)) {
        /* A step is in play; the sample clock never counted its position
         * while the external clock ran. Let it restart its full length at
         * the new tempo instead of cutting it short at the first sample. */
        seq->step_pos = seq->step_samples - 1u;
    }
}

void kr55_pattern_set_swing(struct kr55_context_s *ctx, int32_t swing_q16)
{
    if (ctx == 0) {
        return;
    }
    if (swing_q16 < 0) {
        swing_q16 = 0;
    }
    if (swing_q16 > 65536) {
        swing_q16 = 65536;
    }
    ctx->sequencer.swing_q16 = (uint32_t)swing_q16;
}

void kr55_pattern_set_swing_mode(struct kr55_context_s *ctx, uint8_t mode)
{
    if (ctx == 0) {
        return;
    }
    if (mode >= (uint8_t)KRYPTON_SWING_MODE_COUNT) {
        return;
    }
    ctx->sequencer.swing_mode = mode;
}

void kr55_pattern_set_sample_rate(struct kr55_context_s *ctx)
{
    if (ctx == 0) {
        return;
    }
    kr55_pattern_set_tempo(ctx, ctx->sequencer.tempo_q16);
}

/* The main pattern length after the special beat buttons have had their
 * say. A forced meter resets the hardware step counter before the stored
 * block ends, so 24 (3/4 or 6/8) or 20 (5/4) steps are played. A 32-step
 * block forced to triple time reads those steps through the 3/4 address
 * window; see kr55_pattern_read_step(). */
static uint8_t main_steps_for(const struct kr55_sequencer *seq,
                              const struct kr55_pattern *pattern)
{
    uint8_t steps;

    if (pattern == 0) {
        return 0u;
    }
    steps = pattern->steps;
    if ((seq->meter == (uint8_t)KR55_METER_TRIPLE) && (steps > 24u)) {
        steps = 24u;
    } else if ((seq->meter == (uint8_t)KR55_METER_FIVE_FOUR) && (steps > 20u)) {
        steps = 20u;
    }
    return steps;
}

/* The length of one bank-0 cycle. Bank 0 holds the group's intro in the lower
 * half and its fill-in in the upper half, so the cycle follows the meter:
 * two 4/4 measures (32), two 3/4 or 6/8 measures (24) or one 5/4 measure (20). */
static uint8_t bank_steps_for(uint8_t meter)
{
    if (meter == (uint8_t)KR55_METER_FIVE_FOUR) {
        return 20u;
    }
    if (meter == (uint8_t)KR55_METER_TRIPLE) {
        return 24u;
    }
    return 32u;
}

/* The 16 switches are one series +5V chain, so the highest group number wins
 * the ROM address. The panel layout puts groups 9-16 in the upper row and
 * groups 1-8 below them, which covers the manual's rightmost/upper wording
 * for same-row and same-column pairs. */
static uint8_t priority_group(uint16_t buttons)
{
    uint8_t group;

    for (group = (uint8_t)KRYPTON_RHYTHM_GROUP_COUNT; group > 0u; group--) {
        if ((buttons & ((uint16_t)1u << (group - 1u))) != 0u) {
            return (uint8_t)(group - 1u);
        }
    }
    return 0u;
}

static uint8_t meter_for(uint16_t buttons, uint8_t selected)
{
    uint16_t five_four = (uint16_t)1u << (uint8_t)KRYPTON_GROUP_3_5_4;
    uint16_t waltz = (uint16_t)1u << (uint8_t)KRYPTON_GROUP_1_WALTZ;

    /* 5/4 has a direct reset contact, so it wins over every longer cycle.
     * WALTZ has one too. BALLAD has no separate contact: it only forces the
     * 24-step cycle when it is itself the winning ROM address. */
    if (((buttons & five_four) != 0u) ||
        (selected == (uint8_t)KRYPTON_GROUP_3_5_4)) {
        return (uint8_t)KR55_METER_FIVE_FOUR;
    }
    if (((buttons & waltz) != 0u) ||
        (selected == (uint8_t)KRYPTON_GROUP_1_WALTZ) ||
        (selected == (uint8_t)KRYPTON_GROUP_2_BALLAD)) {
        return (uint8_t)KR55_METER_TRIPLE;
    }
    return (uint8_t)KR55_METER_PATTERN;
}

/* The resolved meaning of one button combination. The ROM group comes from the
 * series priority chain, the meter from the counter-reset contacts, and the
 * a/b/c/SWING buses from every held button because those diodes are wired-OR
 * onto shared lines rather than switched with the ROM address. */
struct kr55_selection {
    uint8_t group;
    uint8_t meter;
    uint8_t swing_auto;
    uint8_t route_a;
    uint8_t route_b;
    uint8_t route_c;
};

/* Resolve the panel semantics of a group-button combination in one place, so
 * the immediate and deferred call sites cannot drift apart. */
static void resolve_selection(uint16_t buttons, struct kr55_selection *sel)
{
    uint8_t group;

    sel->group = priority_group(buttons);
    sel->meter = meter_for(buttons, sel->group);
    sel->swing_auto = 0u;
    sel->route_a = 0u;
    sel->route_b = 0u;
    sel->route_c = 0u;

    for (group = 0u; group < (uint8_t)KRYPTON_RHYTHM_GROUP_COUNT; group++) {
        if ((buttons & ((uint16_t)1u << group)) == 0u) {
            continue;
        }
        sel->route_a |= kr55_group_routes[group].a;
        sel->route_b |= kr55_group_routes[group].b;
        sel->route_c |= kr55_group_routes[group].c;
        if (group == (uint8_t)KRYPTON_GROUP_10_SWING) {
            sel->swing_auto = 1u;
        }
    }
}

static int variation_is_valid(uint8_t variation)
{
    return (variation == (uint8_t)KRYPTON_VARIATION_NONE) ||
           (variation == (uint8_t)KRYPTON_VARIATION_A) ||
           (variation == (uint8_t)KRYPTON_VARIATION_B) ||
           (variation == (uint8_t)KRYPTON_VARIATION_C);
}

/* Apply a group-button selection. `restart` is zero for a plain selection:
 * while the sequencer is running the playhead stays where it is, so a rhythm
 * change does not reset the position; when stopped the new pattern starts at
 * its first step. A non-zero `restart` is used when a deferred selection is
 * applied at the cycle wrap, which starts the new pattern at step zero but
 * keeps the transport's first-step flag intact because the wrap is already
 * running the clock. */
static void apply_selection(struct kr55_context_s *ctx, uint16_t buttons,
                            uint8_t variation, uint8_t restart)
{
    struct kr55_sequencer *seq = &ctx->sequencer;
    struct kr55_selection sel;
    uint8_t was_running;
    uint8_t step;
    uint8_t length;
    uint32_t step_pos;
    uint8_t started;

    if (variation_is_valid(variation) == 0) {
        return;
    }

    was_running = seq->running;
    step = seq->step;
    step_pos = seq->step_pos;
    started = seq->started;

    /* A zero button mask is not "ignore": the group pull-downs leave A5-A8
     * low, so the hardware falls back to group 1 (Waltz). priority_group()
     * already returns group 0 for an empty mask. */
    resolve_selection(buttons, &sel);
    seq->group = sel.group;
    seq->buttons = buttons;
    seq->variation = variation;
    seq->meter = sel.meter;
    seq->intro = kr55_pattern_intro(sel.group);
    seq->fill = kr55_pattern_fill(sel.group);

    /* No A/B/C button latched leaves the bank lines at 00, so the selected
     * group's intro/fill-in figures become the running pattern itself. */
    if (variation == (uint8_t)KRYPTON_VARIATION_NONE) {
        seq->pattern = 0;
        seq->steps = (seq->intro != 0) ? bank_steps_for(sel.meter) : 0u;
    } else {
        seq->pattern = kr55_pattern_lookup(sel.group, variation);
        seq->steps = main_steps_for(seq, seq->pattern);
    }

    /* The 5/4 intro and fill-in are the same curve, so the left lamp can stay
     * on and either press plays that single curve. */
    if ((seq->meter == (uint8_t)KR55_METER_FIVE_FOUR) && (seq->intro != 0)) {
        seq->fill = seq->intro;
    }

    /* The SWING and a/b/c diodes sit on shared OR buses, so they follow every
     * held button whether or not it won the ROM address. */
    seq->swing_auto = sel.swing_auto;
    seq->route_a = sel.route_a;
    seq->route_b = sel.route_b;
    seq->route_c = sel.route_c;

    seq->fill_pending = 0u;
    seq->short_pending = 0u;
    seq->intro_loop = 0u;
    seq->pending_valid = 0u;
    seq->pending_variation_only = 0u;

    if ((was_running != 0u) && (restart == 0u)) {
        /* The hardware swaps the ROM address lines under a running step
         * counter: the new rhythm takes over at the current position without
         * resetting the counter. An intro or fill stays latched and plays the
         * new group's corresponding figure from the same step. */
        length = 0u;
        if ((seq->mode == (uint8_t)KR55_MODE_FILL) && (seq->fill != 0)) {
            length = fill_play_steps(seq);
            seq->active = seq->fill;
            seq->active_steps = length;
        } else if ((seq->mode == (uint8_t)KR55_MODE_INTRO) &&
                   (seq->intro != 0)) {
            length = intro_play_steps(seq);
            seq->active = seq->intro;
            seq->active_steps = length;
        }
        if (length == 0u) {
            seq->mode = (uint8_t)KR55_MODE_MAIN;
            seq->active = active_for_step(seq, step);
            seq->active_steps = seq->steps;
            length = seq->steps;
        }
        seq->step = step;

        /* The meter reset is an exact counter-state decode, not a
         * greater-or-equal test. If the new shorter cycle's reset point was
         * already passed, the five-bit counter keeps running to the natural
         * 32-step block boundary before it wraps. */
        if (length == 0u) {
            seq->wrap_steps = 0u;
        } else if (step < length) {
            seq->wrap_steps = length;
        } else {
            seq->wrap_steps = (uint8_t)KR55_PATTERN_MAX_STEPS;
        }
        seq->step_pos = step_pos;
        seq->started = started;
    } else {
        /* A stopped selection, or a deferred selection landing on the cycle
         * wrap, starts at the first step. The wrap keeps the started flag
         * because the clock is already advancing into that step. */
        set_main_active(seq, 0u);
        seq->step_pos = 0u;
        seq->started = (was_running != 0u) ? started : 0u;
    }

    update_step_period(ctx);
    update_lamps(seq);
}

void kr55_pattern_init(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq;

    if (ctx == 0) {
        return;
    }
    seq = &ctx->sequencer;

    memset(seq, 0, sizeof(*seq));
    seq->tempo_q16 = KR55_DEFAULT_TEMPO_Q16;
    seq->swing_mode = (uint8_t)KRYPTON_SWING_ONLY;
    apply_selection(ctx,
                    (uint16_t)1u << (uint8_t)KRYPTON_GROUP_1_WALTZ,
                    (uint8_t)KRYPTON_VARIATION_A, 0u);
    /* The power-on default is the Waltz button with variation A asserted:
     * panel_buttons mirrors the selection the library models. */
    seq->variation_buttons = (uint8_t)KRYPTON_VARIATION_A;
}

unsigned int kr55_pattern_step_voices_route(uint8_t a, uint8_t b, uint8_t c,
                                            uint8_t rom_byte)
{
    krypton_instr out7;
    krypton_instr out8;
    unsigned int mask = 0u;

    /* Active-low: a clear bit fires the voice. */
    if ((rom_byte & 0x01u) == 0u) {
        mask |= 1u << (unsigned int)KRYPTON_INSTR_BASS_DRUM;
    }
    if ((rom_byte & 0x02u) == 0u) {
        mask |= 1u << (unsigned int)KRYPTON_INSTR_SNARE;
    }
    if ((rom_byte & 0x04u) == 0u) {
        mask |= 1u << (unsigned int)KRYPTON_INSTR_CYMBAL;
    }
    if ((rom_byte & 0x08u) == 0u) {
        mask |= 1u << (unsigned int)KRYPTON_INSTR_CLOSED_HAT;
    }
    if ((rom_byte & 0x10u) == 0u) {
        mask |= 1u << (unsigned int)KRYPTON_INSTR_OPEN_HAT;
    }
    if ((rom_byte & 0x20u) == 0u) {
        mask |= 1u << (unsigned int)(c != 0u ? KRYPTON_INSTR_LOW_CONGA
                                             : KRYPTON_INSTR_BASS_TOM);
    }

    if ((a == 0u) && (b == 0u)) {
        out7 = KRYPTON_INSTR_HIGH_CONGA;
        out8 = KRYPTON_INSTR_RIMSHOT;
    } else if ((a != 0u) && (b == 0u)) {
        out7 = KRYPTON_INSTR_HIGH_CONGA;
        out8 = KRYPTON_INSTR_COWBELL;
    } else if ((a == 0u) && (b != 0u)) {
        out7 = KRYPTON_INSTR_HIGH_CONGA;
        out8 = KRYPTON_INSTR_CLAVES;
    } else {
        out7 = KRYPTON_INSTR_RIMSHOT;
        out8 = KRYPTON_INSTR_COWBELL;
    }

    if ((c == 0u) && (out7 == KRYPTON_INSTR_HIGH_CONGA)) {
        out7 = KRYPTON_INSTR_TOM_TOM;
    }

    if ((rom_byte & 0x40u) == 0u) {
        mask |= 1u << (unsigned int)out7;
    }
    if ((rom_byte & 0x80u) == 0u) {
        mask |= 1u << (unsigned int)out8;
    }

    return mask;
}

unsigned int kr55_pattern_step_voices(uint8_t group, uint8_t rom_byte)
{
    struct kr55_group_route route;

    if (group >= (uint8_t)KRYPTON_RHYTHM_GROUP_COUNT) {
        return 0u;
    }
    route = kr55_group_routes[group];
    return kr55_pattern_step_voices_route(route.a, route.b, route.c, rom_byte);
}

/* The 3/4 address window: each physical 16-step ROM bar plays 12 of its 16
 * steps, skipping its third beat (ROM addresses 23-20 and 7-4). In the
 * musical-order array (musical step p = ROM address 31 - p) the played steps
 * are 0..7, 12..23 and 28..31. */
static const uint8_t kr55_triple_window[24] = {
    0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u,
    12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u,
    28u, 29u, 30u, 31u
};

uint8_t kr55_pattern_read_step(uint8_t meter, uint8_t stored_steps,
                               uint8_t step)
{
    if ((meter == (uint8_t)KR55_METER_TRIPLE) && (stored_steps == 32u) &&
        (step < 24u)) {
        return kr55_triple_window[step];
    }
    return step;
}

/* One measure of a main pattern. A two-bar 4/4 pattern is 32 sixteenths, a
 * two-bar 3/4 or 6/8 pattern 24, and a one-bar 5/4 pattern 20. */
static uint8_t measure_steps(const struct kr55_sequencer *seq)
{
    if (seq->steps == 32u) {
        return 16u;
    }
    if (seq->steps == 24u) {
        return 12u;
    }
    return seq->steps;
}

/* Step where the short fill window opens: the final quarter of a
 * two-measure cycle. That is the last eight steps of a 32-step 4/4 pattern
 * and the last six of a 24-step 3/4 or 6/8 pattern, so the intro tail replaces
 * the closing two beats (three in 6/8 terms) and lands on the bar line. The
 * one-measure 5/4 pattern has no second measure and therefore no short fill;
 * the hardware keeps its intro and fill curve identical for that meter. */
static uint8_t short_fill_start(const struct kr55_sequencer *seq)
{
    if ((seq->steps == 32u) || (seq->steps == 24u)) {
        return (uint8_t)(seq->steps - (seq->steps / 4u));
    }
    return seq->steps;
}

/* One measure of an intro or fill-in figure. The stored curve can be longer
 * than the current meter's measure (the 16-step 4/4 intros under 3/4), in
 * which case only the first measure is played: the first contiguous steps of
 * the stored half, the way the A4 measure bit reads bank 0 (measure 1 = the
 * lower half's low addresses). The alternative reading, that the forced 3/4
 * main-pattern window also applies to the bank-0 halves, is not verified
 * against the ROM; see docs/validation.md. */
static uint8_t figure_measure_steps(const struct kr55_sequencer *seq,
                                    const struct kr55_pattern *figure)
{
    uint8_t measure;

    if (figure == 0) {
        return 0u;
    }
    measure = measure_steps(seq);
    if (measure == 0u) {
        return figure->steps;
    }
    return (figure->steps < measure) ? figure->steps : measure;
}

static uint8_t intro_play_steps(const struct kr55_sequencer *seq)
{
    return figure_measure_steps(seq, seq->intro);
}

static uint8_t fill_play_steps(const struct kr55_sequencer *seq)
{
    return figure_measure_steps(seq, seq->fill);
}

/* The pattern that owns a step of the selected cycle. With a latched A/B/C
 * variation that is always the main pattern. With no variation (bank 0) the
 * lower half of the cycle is the intro and the upper half the fill-in; in 5/4
 * the two figures are the same curve. */
static const struct kr55_pattern *active_for_step(
    const struct kr55_sequencer *seq, uint8_t step)
{
    uint8_t measure;

    if (seq->variation != (uint8_t)KRYPTON_VARIATION_NONE) {
        return seq->pattern;
    }
    if (seq->intro == 0) {
        return 0;
    }
    measure = measure_steps(seq);
    if ((measure != 0u) && (step >= measure) && (seq->fill != 0)) {
        return seq->fill;
    }
    return seq->intro;
}

/* The bank-0 pattern and local step that own one step of the selected cycle:
 * the intro over the first half of each measure split, the fill-in over the
 * second. A figure shorter than the effective measure (a 12- or 16-step curve
 * under a longer forced meter) repeats from its head, since the library has
 * no bytes to stand in for the hardware's extra bank-0 addresses; this keeps
 * the reads in bounds. */
static const struct kr55_pattern *bank0_step(const struct kr55_sequencer *seq,
                                             uint8_t step, uint8_t *local)
{
    uint8_t measure = measure_steps(seq);
    const struct kr55_pattern *source = active_for_step(seq, step);

    *local = (measure != 0u) ? (uint8_t)(step % measure) : step;
    if ((source != 0) && (source->steps != 0u) &&
        (*local >= source->steps)) {
        *local = (uint8_t)(*local % source->steps);
    }
    return source;
}

/* The panel lamps above the Intro/Fill-in button. The left lamp means the
 * intro curve is available (stopped, or the short fill window while running);
 * the right lamp means the fill-in curve is available. Per the owner's manual
 * the left lamp lights again once the playhead reaches the final quarter of
 * the cycle — the third beat of the second measure in 4/4, the last six steps
 * in 3/4 or 6/8 — and the right lamp lights for the rest of the pattern. */
static void update_lamps(struct kr55_sequencer *seq)
{
    uint8_t lamps = 0u;

    /* In 5/4 the intro and fill-in are the same curve, so the hardware keeps
     * the left lamp on instead of switching to the right one. */
    if (seq->meter == (uint8_t)KR55_METER_FIVE_FOUR) {
        seq->lamps = KR55_LAMP_LEFT_INTRO;
        return;
    }

    if (seq->running == 0u) {
        if (seq->intro != 0) {
            lamps |= KR55_LAMP_LEFT_INTRO;
        }
    } else if (seq->mode == (uint8_t)KR55_MODE_MAIN) {
        if ((seq->intro != 0) && (seq->step >= short_fill_start(seq))) {
            lamps |= KR55_LAMP_LEFT_INTRO;
        } else if (seq->fill != 0) {
            lamps |= KR55_LAMP_RIGHT_FILL;
        }
    } else if (seq->mode == (uint8_t)KR55_MODE_INTRO) {
        lamps |= KR55_LAMP_LEFT_INTRO;
    } else {
        lamps |= KR55_LAMP_RIGHT_FILL;
    }

    seq->lamps = lamps;
}

static void set_main_active(struct kr55_sequencer *seq, uint8_t step)
{
    seq->mode = (uint8_t)KR55_MODE_MAIN;
    seq->active = active_for_step(seq, step);
    seq->active_steps = seq->steps;
    seq->wrap_steps = seq->steps;
    seq->step = step;
}

/* Resolve one stored step, keeping the read in bounds. After a missed meter
 * reset the playhead can run past a shorter native pattern into the tail of
 * its 32-step slot. The library stores only the played bytes of a 24- or
 * 20-step pattern, so that tail is silent rather than stray ROM data. */
static unsigned int local_step_voices(const struct kr55_sequencer *seq,
                                      const struct kr55_pattern *source,
                                      uint8_t local)
{
    if ((source == 0) || (local >= source->steps)) {
        return 0u;
    }
    return kr55_pattern_step_voices_route(
        seq->route_a, seq->route_b, seq->route_c,
        kr55_pattern_rom(source)[kr55_pattern_read_step(
            seq->meter, source->steps, local)]);
}

/* Voices fired by one step of the selected cycle, for the pattern view. It
 * follows the same bank 0 measure split as fire_step(), without depending on
 * a transient intro or fill state. */
unsigned int kr55_pattern_step_voices_at(const struct kr55_sequencer *seq,
                                         uint8_t step)
{
    const struct kr55_pattern *source;
    uint8_t local;

    if (seq->variation == (uint8_t)KRYPTON_VARIATION_NONE) {
        source = bank0_step(seq, step, &local);
    } else {
        local = step;
        source = seq->pattern;
    }
    return local_step_voices(seq, source, local);
}

void kr55_pattern_select_buttons(struct kr55_context_s *ctx, uint16_t buttons,
                                 uint8_t variation)
{
    if (ctx == 0) {
        return;
    }
    apply_selection(ctx, buttons, variation, 0u);
}

void kr55_pattern_select_buttons_deferred(struct kr55_context_s *ctx,
                                          uint16_t buttons, uint8_t variation)
{
    struct kr55_sequencer *seq;
    struct kr55_selection sel;

    if (ctx == 0) {
        return;
    }
    if (variation_is_valid(variation) == 0) {
        return;
    }

    seq = &ctx->sequencer;
    /* The button state asserts at once even when the selection is queued:
     * the panel switches have already moved. */
    seq->buttons = buttons;

    /* There is no current cycle to finish when the sequencer is stopped, so
     * the selection takes effect at once and starts from the first step. */
    if (seq->running == 0u) {
        seq->pending_valid = 0u;
        apply_selection(ctx, buttons, variation, 0u);
        return;
    }

    resolve_selection(buttons, &sel);

    seq->pending_buttons = buttons;
    seq->pending_variation = variation;
    seq->pending_variation_only = 0u;
    seq->pending_valid =
        ((sel.group != seq->group) || (variation != seq->variation) ||
         (sel.meter != seq->meter) || (sel.swing_auto != seq->swing_auto) ||
         (sel.route_a != seq->route_a) || (sel.route_b != seq->route_b) ||
         (sel.route_c != seq->route_c))
            ? 1u
            : 0u;
}

void kr55_pattern_select(struct kr55_context_s *ctx, uint8_t group,
                         uint8_t variation)
{
    if (ctx == 0) {
        return;
    }
    if (group >= (uint8_t)KRYPTON_RHYTHM_GROUP_COUNT) {
        return;
    }
    apply_selection(ctx, (uint16_t)1u << group, variation, 0u);
}

static void apply_variation(struct kr55_context_s *ctx, uint8_t variation,
                            uint8_t restart)
{
    struct kr55_sequencer *seq = &ctx->sequencer;
    const struct kr55_pattern *pattern;

    if (variation == (uint8_t)KRYPTON_VARIATION_NONE) {
        if ((seq->intro == 0) && (seq->fill == 0)) {
            return;
        }
        pattern = 0;
    } else {
        pattern = kr55_pattern_lookup(seq->group, variation);
        if (pattern == 0) {
            return;
        }
    }

    seq->pending_valid = 0u;
    seq->pending_variation_only = 0u;
    seq->variation = variation;
    seq->pattern = pattern;
    seq->steps = (pattern != 0) ? main_steps_for(seq, pattern)
                                : bank_steps_for(seq->meter);

    if (restart != 0u) {
        /* The cycle wrap is the hardware point where the bank lines move for a
         * deferred change: start the new variation at step zero and drop any
         * fill armed for this boundary, just as a deferred group selection
         * does. */
        seq->fill_pending = 0u;
        seq->short_pending = 0u;
        seq->intro_loop = 0u;
        set_main_active(seq, 0u);
        seq->step_pos = 0u;
    } else if (seq->mode == (uint8_t)KR55_MODE_MAIN) {
        seq->active = active_for_step(seq, seq->step);
        seq->active_steps = seq->steps;
        if (seq->steps == 0u) {
            seq->wrap_steps = 0u;
        } else if (seq->step >= seq->steps) {
            seq->wrap_steps = (uint8_t)KR55_PATTERN_MAX_STEPS;
        } else {
            seq->wrap_steps = seq->steps;
        }
    } else if (seq->return_step >= seq->steps) {
        seq->return_step = 0u;
    }
    update_lamps(seq);
}

void kr55_pattern_set_variation(struct kr55_context_s *ctx, uint8_t variation)
{
    struct kr55_sequencer *seq;

    if (ctx == 0) {
        return;
    }
    if (variation_is_valid(variation) == 0) {
        return;
    }
    seq = &ctx->sequencer;

    /* A queued deferred selection owns the next cycle: retarget its variation
     * instead of applying the change now, so the variation switches together
     * with the pending selection at the wrap. If the retargeted selection
     * becomes identical to the one already running, the pending change is
     * dropped just as it is when the deferred call itself matches. Pending
     * only exists while the clock runs; the running check makes that
     * invariant local, so a stopped call falls through to the immediate
     * change below, which clears any stale pending state with it. */
    if ((seq->pending_valid != 0u) && (seq->running != 0u)) {
        if (seq->pending_variation_only != 0u) {
            if ((variation != (uint8_t)KRYPTON_VARIATION_NONE) &&
                (kr55_pattern_lookup(seq->group, variation) == 0)) {
                return;
            }
            seq->pending_variation = variation;
            seq->pending_valid =
                (variation != seq->variation) ? 1u : 0u;
            if (seq->pending_valid == 0u) {
                seq->pending_variation_only = 0u;
            }
            return;
        } else {
            struct kr55_selection sel;

            resolve_selection(seq->pending_buttons, &sel);
            if ((variation != (uint8_t)KRYPTON_VARIATION_NONE) &&
                (kr55_pattern_lookup(sel.group, variation) == 0)) {
                return;
            }
            seq->pending_variation = variation;
            seq->pending_valid =
                ((sel.group != seq->group) || (variation != seq->variation) ||
                 (sel.meter != seq->meter) ||
                 (sel.swing_auto != seq->swing_auto) ||
                 (sel.route_a != seq->route_a) ||
                 (sel.route_b != seq->route_b) ||
                 (sel.route_c != seq->route_c))
                    ? 1u
                    : 0u;
            return;
        }
    }

    /* The bank address lines change in place: no playhead reset. */
    apply_variation(ctx, variation, 0u);
}

void kr55_pattern_set_variation_deferred(struct kr55_context_s *ctx,
                                         uint8_t variation)
{
    struct kr55_sequencer *seq;

    if (ctx == 0) {
        return;
    }
    if (variation_is_valid(variation) == 0) {
        return;
    }
    seq = &ctx->sequencer;

    /* There is no current cycle to finish while stopped. */
    if (seq->running == 0u) {
        kr55_pattern_set_variation(ctx, variation);
        return;
    }

    /* Fold the change into an existing deferred selection, or turn it into a
     * variation-only pending change when no group selection is waiting. */
    if (seq->pending_valid != 0u) {
        kr55_pattern_set_variation(ctx, variation);
        return;
    }

    if (variation == (uint8_t)KRYPTON_VARIATION_NONE) {
        if ((seq->intro == 0) && (seq->fill == 0)) {
            return;
        }
    } else if (kr55_pattern_lookup(seq->group, variation) == 0) {
        return;
    }

    if (variation == seq->variation) {
        return;
    }
    seq->pending_buttons = 0u;
    seq->pending_variation = variation;
    seq->pending_variation_only = 1u;
    seq->pending_valid = 1u;
}

void kr55_pattern_start(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq;

    if (ctx == 0) {
        return;
    }
    seq = &ctx->sequencer;

    seq->running = 1u;
    seq->started = 0u;
    seq->clock_ticks = 0u;
    seq->clock_step_ticks = 0u;
    seq->fill_pending = 0u;
    seq->short_pending = 0u;
    seq->intro_loop = 0u;
    seq->pending_valid = 0u;
    seq->pending_variation_only = 0u;
    seq->return_step = 0u;
    set_main_active(seq, 0u);
    seq->step_pos = 0u;
    seq->step_remainder = seq->step_den / 2u;
    latch_step(seq);
    update_lamps(seq);
}

void kr55_pattern_stop(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq;

    if (ctx == 0) {
        return;
    }
    seq = &ctx->sequencer;

    seq->running = 0u;
    seq->started = 0u;
    seq->clock_ticks = 0u;
    seq->clock_step_ticks = 0u;
    seq->fill_pending = 0u;
    seq->short_pending = 0u;
    seq->intro_loop = 0u;
    seq->pending_valid = 0u;
    seq->pending_variation_only = 0u;
    seq->return_step = 0u;
    set_main_active(seq, 0u);
    seq->step_pos = 0u;
    update_lamps(seq);
}

void kr55_pattern_intro_fill(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq;

    if (ctx == 0) {
        return;
    }
    seq = &ctx->sequencer;

    if (seq->running == 0u) {
        if (seq->intro == 0) {
            /* No intro transcribed for this group: the button starts the main
             * pattern instead, and does nothing when the group has neither. */
            seq->intro_loop = 0u;
            if (seq->pattern != 0) {
                kr55_pattern_start(ctx);
            }
            return;
        }

        seq->running = 1u;
        seq->started = 0u;
        seq->mode = (uint8_t)KR55_MODE_INTRO;
        seq->active = seq->intro;
        seq->active_steps = intro_play_steps(seq);
        seq->wrap_steps = seq->active_steps;
        seq->step = 0u;
        seq->step_pos = 0u;
        seq->return_step = 0u;
        seq->fill_pending = 0u;
        seq->short_pending = 0u;
        /* With no A/B/C variation latched there is no main pattern to
         * continue into: the hardware's intro latch keeps resetting the
         * counter, so the intro repeats instead of handing over to the
         * fill-in. */
        seq->intro_loop = (seq->variation == (uint8_t)KRYPTON_VARIATION_NONE)
                              ? 1u
                              : 0u;
        seq->step_remainder = seq->step_den / 2u;
        latch_step(seq);
        update_lamps(seq);
        return;
    }

    /* A running press only acts on the main pattern; ignore it while an intro
     * or fill is already playing. */
    if (seq->mode != (uint8_t)KR55_MODE_MAIN) {
        return;
    }

    if ((seq->intro != 0) && (seq->step >= short_fill_start(seq))) {
        seq->short_pending = 1u;
        seq->fill_pending = 0u;
    } else if (seq->fill != 0) {
        seq->fill_pending = 1u;
        seq->short_pending = 0u;
    }
}

/* The pattern and local step that fire at a sequencer step. In the normal
 * A/B/C mode this is the active pattern; in the no-variation loop the measure
 * bit selects the intro or the fill-in, so the pattern changes at each bar
 * line even though the sequencer is in its MAIN mode. */
static const struct kr55_pattern *step_source(const struct kr55_sequencer *seq,
                                              uint8_t step, uint8_t *local)
{
    if ((seq->variation == (uint8_t)KRYPTON_VARIATION_NONE) &&
        (seq->mode == (uint8_t)KR55_MODE_MAIN)) {
        return bank0_step(seq, step, local);
    }

    *local = step;
    return seq->active;
}

static uint8_t fire_step(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq = &ctx->sequencer;
    const struct kr55_pattern *source;
    uint8_t local;
    unsigned int mask;
    unsigned int instr;

    source = step_source(seq, seq->step, &local);
    if (source == 0) {
        return 0u;
    }

    mask = local_step_voices(seq, source, local);
    if (mask == 0u) {
        return 0u;
    }

    for (instr = 0u; instr < (unsigned int)KRYPTON_INSTR_COUNT; instr++) {
        if ((mask & (1u << instr)) != 0u) {
            kr55_trigger(ctx, (krypton_instr)instr);
        }
    }
    return 1u;
}

/* Move the playhead at a step boundary, handling the intro/fill transitions. */
static void advance_step(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq = &ctx->sequencer;
    uint8_t next = (uint8_t)(seq->step + 1u);

    if (seq->mode == (uint8_t)KR55_MODE_MAIN) {
        /* A deferred selection finishes the current cycle on the old pattern
         * and takes over at the wrap, starting the new pattern at step zero.
         * This is the same point the hardware changes the ROM address lines
         * and is the deferred form of the immediate selection. */
        if ((seq->pending_valid != 0u) && (next >= seq->wrap_steps)) {
            uint8_t variation = seq->pending_variation;
            uint8_t variation_only = seq->pending_variation_only;

            seq->pending_valid = 0u;
            seq->pending_variation_only = 0u;
            if (variation_only != 0u) {
                apply_variation(ctx, variation, 1u);
            } else {
                apply_selection(ctx, seq->pending_buttons, variation, 1u);
            }
            return;
        }

        /* The short fill plays the tail of the intro curve in place of the
         * rest of the current measure. The tail is aligned so its last step
         * falls on the bar line, which is how the owner's manual describes it:
         * the left lamp lights at the third beat of the second measure, and
         * the main pattern resumes at the third measure. A press on the final
         * step leaves no room for a short fill, so it becomes a full fill
         * request for the next measure instead of being dropped. */
        if (seq->short_pending != 0u) {
            uint8_t pos = (uint8_t)(seq->step + 1u);
            uint8_t phase = (uint8_t)(pos % measure_steps(seq));

            seq->short_pending = 0u;
            seq->fill_pending = 0u;
            if (phase != 0u) {
                uint8_t len = (uint8_t)(measure_steps(seq) - phase);
                uint8_t intro_len = intro_play_steps(seq);
                uint8_t start = (intro_len >= len)
                                    ? (uint8_t)(intro_len - len)
                                    : 0u;

                seq->mode = (uint8_t)KR55_MODE_INTRO;
                seq->active = seq->intro;
                seq->active_steps = intro_len;
                seq->wrap_steps = intro_len;
                seq->step = start;
                seq->return_step = (uint8_t)((pos + len) % seq->steps);
                update_lamps(seq);
                return;
            }
            seq->fill_pending = (seq->fill != 0) ? 1u : 0u;
        }

        if (next >= seq->wrap_steps) {
            next = 0u;
            seq->wrap_steps = seq->steps;
        }

        /* A full fill-in replaces the next whole measure and is the closing
         * bar of the phrase: the basic rhythm always restarts at its first
         * step afterwards. That is why a fill requested in the second measure
         * starts at the next cycle's first measure and still returns to step
         * zero instead of resuming on the second measure. The short intro
         * tail is different: it fills the rest of the current measure and
         * returns on the following bar line. */
        if ((seq->fill_pending != 0u) &&
            ((next % measure_steps(seq)) == 0u)) {
            seq->fill_pending = 0u;
            seq->mode = (uint8_t)KR55_MODE_FILL;
            seq->active = seq->fill;
            seq->active_steps = fill_play_steps(seq);
            seq->wrap_steps = seq->active_steps;
            seq->step = 0u;
            seq->return_step = 0u;
            update_lamps(seq);
            return;
        }

        seq->step = next;
        update_lamps(seq);
        return;
    }

    /* An intro or fill runs to its end. A deferred selection takes over here
     * rather than on the old main pattern's next wrap, so the rhythm after a
     * fill is the one the player selected. */
    if (next >= seq->wrap_steps) {
        if (seq->pending_valid != 0u) {
            uint8_t variation = seq->pending_variation;
            uint8_t variation_only = seq->pending_variation_only;

            seq->pending_valid = 0u;
            seq->pending_variation_only = 0u;
            if (variation_only != 0u) {
                apply_variation(ctx, variation, 1u);
            } else {
                apply_selection(ctx, seq->pending_buttons, variation, 1u);
            }
            update_lamps(seq);
            return;
        }

        if ((seq->variation == (uint8_t)KRYPTON_VARIATION_NONE) &&
            (seq->intro_loop != 0u) &&
            (seq->mode == (uint8_t)KR55_MODE_INTRO)) {
            seq->active = seq->intro;
            seq->active_steps = intro_play_steps(seq);
            seq->wrap_steps = seq->active_steps;
            seq->step = 0u;
        } else if ((seq->pattern == 0) &&
                   (seq->variation != (uint8_t)KRYPTON_VARIATION_NONE)) {
            seq->running = 0u;
            seq->active = 0;
            seq->active_steps = 0u;
            seq->wrap_steps = 0u;
            seq->step = 0u;
        } else {
            set_main_active(seq, seq->return_step);
        }
        update_lamps(seq);
        return;
    }

    seq->step = next;
    update_lamps(seq);
}

/* One external MIDI clock. The step in play lasts clock_step_ticks() clocks;
 * the clock that completes it advances the playhead and fires the next step.
 * The first clock after a start fires the first step, just as the sample
 * clock's first boundary does. The caller feeds clocks at the sample boundary
 * where they arrive, so the trigger is evaluated before that sample is
 * rendered, the same contract as the sibling library's external step clock.
 * At 24 PPQN the straight schedule is 6,6,6,6 and the fixed 2:1 schedule is
 * 8,8,4,4, both exactly 24 clocks per quarter, so there is no rounding and no
 * drift to correct. */
void kr55_pattern_clock_tick(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq;

    if (ctx == 0) {
        return;
    }
    seq = &ctx->sequencer;

    if ((seq->external_clock == 0u) || (seq->running == 0u) ||
        (seq->active == 0) || (seq->active_steps == 0u)) {
        return;
    }

    if (seq->started == 0u) {
        seq->started = 1u;
        (void)fire_step(ctx);
        seq->clock_ticks = 0u;
        seq->clock_step_ticks = clock_step_ticks(seq, seq->step);
        return;
    }

    seq->clock_ticks++;
    if (seq->clock_ticks < seq->clock_step_ticks) {
        return;
    }

    seq->clock_ticks = 0u;
    advance_step(ctx);
    (void)fire_step(ctx);
    seq->clock_step_ticks = clock_step_ticks(seq, seq->step);
}

uint8_t kr55_pattern_tick(struct kr55_context_s *ctx)
{
    struct kr55_sequencer *seq;
    uint8_t fired;

    if (ctx == 0) {
        return 0u;
    }
    seq = &ctx->sequencer;

    /* Under the external clock the sample clock stands still: the playhead
     * only moves when krypton_clock_tick() supplies a MIDI clock. */
    if (seq->external_clock != 0u) {
        return 0u;
    }

    if ((seq->running == 0u) || (seq->active == 0) ||
        (seq->active_steps == 0u)) {
        return 0u;
    }

    if (seq->started == 0u) {
        seq->started = 1u;
        fired = fire_step(ctx);
        seq->step_pos = seq->step_samples - 1u;
        return fired;
    }

    if (seq->step_pos != 0u) {
        seq->step_pos--;
        return 0u;
    }

    advance_step(ctx);
    latch_step(seq);

    fired = fire_step(ctx);
    seq->step_pos = seq->step_samples - 1u;
    return fired;
}
