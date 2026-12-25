/*
 * krypton.h - public API of the Korg KR-55 library.
 *
 * The KR-55 is a twelve-voice analogue drum machine with a masked-ROM rhythm
 * sequencer. This library is an integer-only (32-bit fixed point)
 * reimplementation of its sound generation and rhythm engine. Every voice is
 * scaled by a per-instrument gain and pan (the pan law is linear and centre
 * is the default) under one master volume, rendered into a caller-supplied
 * interleaved stereo buffer. It has no I/O and no floating point in the audio
 * path or the API.
 *
 * A context is created with krypton_create_context(), which also builds the
 * shared full-period sine table on first use.
 *
 * The library is not thread-safe. A context must be used from one thread at a
 * time; krypton_process() and the setters must never run concurrently.
 */

#ifndef KRYPTON_KRYPTON_H
#define KRYPTON_KRYPTON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Library version. major/minor/patch are packed as 0x00MMmmpp.
 * The plain integer constant keeps KRYPTON_VERSION_NUMBER usable in #if. */
#define KRYPTON_VERSION_MAJOR 0
#define KRYPTON_VERSION_MINOR 4
#define KRYPTON_VERSION_PATCH 3
#define KRYPTON_VERSION_NUMBER \
    ((KRYPTON_VERSION_MAJOR << 16) | (KRYPTON_VERSION_MINOR << 8) | \
     KRYPTON_VERSION_PATCH)

/* Sample rate used when the caller passes 0 to krypton_create_context() or
 * krypton_set_sample_rate(). The KR-55's sample set is 44.1 kHz mono. */
#define KRYPTON_DEFAULT_SAMPLE_RATE 44100u

/* Opaque context handle. The definition is private to the library. */
typedef void *krypton_context;

/* The twelve voices. The order is the panel order. Every voice is
 * implemented. */
typedef enum {
    KRYPTON_INSTR_BASS_DRUM = 0,
    KRYPTON_INSTR_SNARE,
    KRYPTON_INSTR_CYMBAL,
    KRYPTON_INSTR_CLOSED_HAT,
    KRYPTON_INSTR_OPEN_HAT,
    KRYPTON_INSTR_LOW_CONGA,
    KRYPTON_INSTR_HIGH_CONGA,
    KRYPTON_INSTR_BASS_TOM,
    KRYPTON_INSTR_TOM_TOM,
    KRYPTON_INSTR_RIMSHOT,
    KRYPTON_INSTR_CLAVES,
    KRYPTON_INSTR_COWBELL,
    KRYPTON_INSTR_COUNT = 12
} krypton_instr;

/* The six panel volume groups. The front panel has one fader per group, not
 * one per voice: the two hi-hats share the Hi-hat fader, the congas and toms
 * share the Tom-tom/conga fader, and the rimshot, claves and cowbell share the
 * last fader. Gains are Q16 linear multipliers: 1.0 is exactly 65536. */
typedef enum {
    KRYPTON_VOLUME_GROUP_BASS_DRUM = 0,
    KRYPTON_VOLUME_GROUP_SNARE,
    KRYPTON_VOLUME_GROUP_CYMBAL,
    KRYPTON_VOLUME_GROUP_HI_HAT,
    KRYPTON_VOLUME_GROUP_TOM_CONGA,
    KRYPTON_VOLUME_GROUP_RIMSHOT_COWBELL_CLAVES,
    KRYPTON_VOLUME_GROUP_COUNT = 6
} krypton_volume_group;

/* The sixteen front-panel rhythm groups, in panel order. A group holds three
 * A/B/C variations. */
typedef enum {
    KRYPTON_GROUP_1_WALTZ = 0,
    KRYPTON_GROUP_2_BALLAD,
    KRYPTON_GROUP_3_5_4,
    KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE,
    KRYPTON_GROUP_5_POPS,
    KRYPTON_GROUP_6_ROCK_4_5_6,
    KRYPTON_GROUP_7_ROCK_10_11_12,
    KRYPTON_GROUP_8_DISCO_4_5_6,
    KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH,
    KRYPTON_GROUP_10_SWING,
    KRYPTON_GROUP_11_BOSSANOVA,
    KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO,
    KRYPTON_GROUP_13_ENKA_TANGO_HABANERA,
    KRYPTON_GROUP_14_ROCK_1_2_3,
    KRYPTON_GROUP_15_ROCK_7_8_9,
    KRYPTON_GROUP_16_DISCO_1_2_3,
    KRYPTON_RHYTHM_GROUP_COUNT = 16
} krypton_rhythm_group;

/* Schedule flags shared by the selection calls, OR-ed into the group-button
 * mask or the variation bitmask. KRYPTON_APPLY_NOW is zero, so an immediate
 * selection needs no flag. The flag lives in bit 16 because all sixteen group
 * buttons occupy bits 0..15. This mirrors the APPLY_NEXT_CYCLE flag of the
 * sibling Mini Pops library. */
#define KRYPTON_APPLY_NOW 0x00000000u
#define KRYPTON_APPLY_NEXT_CYCLE 0x00010000u

/* The three variation buttons of a rhythm group, as a bitmask, plus the
 * unlatched state. A is bit 0, B bit 1 and C bit 2, so a host can pass more
 * than one pressed button. The owner's manual does not describe simultaneous
 * A/B/C presses, but Electric Druid's analysis shows a mechanical right-to-left
 * (C -> B -> A) break-before-make +5V priority
 * chain: the highest variation wins, so C beats B beats A (A|B resolves to B,
 * not C). The selected variation is always a single A, B or C bit.
 *
 * With no A/B/C button held the ROM address lines A9-A10 stay low (the 100k
 * pull-downs) and the machine plays the group's intro and fill-in figures
 * instead of one of the three main variations; that is
 * KRYPTON_VARIATION_NONE, the zero value.
 *
 * OR KRYPTON_APPLY_NEXT_CYCLE into the value to defer the variation change to
 * the next pattern cycle while the sequencer runs. KRYPTON_VARIATION_COUNT is
 * the number of latched A/B/C variations, not the number of bit patterns. */
typedef enum {
    KRYPTON_VARIATION_NONE = 0x00,
    KRYPTON_VARIATION_A = 0x01,
    KRYPTON_VARIATION_B = 0x02,
    KRYPTON_VARIATION_C = 0x04,
    KRYPTON_VARIATION_COUNT = 3
} krypton_variation;

/* A single rhythm selection: one front-panel group with one A/B/C variation.
 * The named KRYPTON_RHYTHM_* constants cover every panel pattern, so a host
 * can ask for a rhythm by its musical name instead of naming the group and
 * the variation separately:
 *
 *   krypton_select_rhythm(ctx, KRYPTON_RHYTHM_MAMBO);
 *
 * For an arbitrary pair, or for the unlatched intro/fill-in loop
 * (KRYPTON_VARIATION_NONE), build the value with the KRYPTON_RHYTHM()
 * constructor:
 *
 *   krypton_select_rhythm(
 *       ctx, KRYPTON_RHYTHM(KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO,
 *                           KRYPTON_VARIATION_NONE));
 *
 * The value packs the group and variation into one integer; the layout is
 * private. A group or variation value out of range leaves unknown bits set,
 * and the selection ignores such a value instead of resolving it to another
 * pattern. These are compile-time constants and add no code or data to the
 * library. OR KRYPTON_APPLY_NEXT_CYCLE into the value to defer the change to
 * the next pattern cycle while the sequencer runs. */
#define KRYPTON_RHYTHM(group, variation) \
    (((uint32_t)(group) << 4) | (uint32_t)(variation))

typedef enum {
    KRYPTON_RHYTHM_WALTZ =
        KRYPTON_RHYTHM(KRYPTON_GROUP_1_WALTZ, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_JAZZ_WALTZ =
        KRYPTON_RHYTHM(KRYPTON_GROUP_1_WALTZ, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_ROCK_WALTZ =
        KRYPTON_RHYTHM(KRYPTON_GROUP_1_WALTZ, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_BALLAD_1 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_2_BALLAD, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_BALLAD_2 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_2_BALLAD, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_BALLAD_3 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_2_BALLAD, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_FIVE_FOUR_1 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_3_5_4, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_FIVE_FOUR_2 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_3_5_4, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_FIVE_FOUR_3 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_3_5_4, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_MAMBO =
        KRYPTON_RHYTHM(KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_RUMBA =
        KRYPTON_RHYTHM(KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_BEGUINE =
        KRYPTON_RHYTHM(KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_POPS_1 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_5_POPS, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_POPS_2 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_5_POPS, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_POPS_3 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_5_POPS, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_ROCK_4 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_6_ROCK_4_5_6, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_ROCK_5 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_6_ROCK_4_5_6, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_ROCK_6 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_6_ROCK_4_5_6, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_ROCK_10 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_7_ROCK_10_11_12, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_ROCK_11 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_7_ROCK_10_11_12, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_ROCK_12 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_7_ROCK_10_11_12, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_DISCO_4 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_8_DISCO_4_5_6, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_DISCO_5 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_8_DISCO_4_5_6, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_DISCO_6 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_8_DISCO_4_5_6, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_FOX_TROT =
        KRYPTON_RHYTHM(KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_SHUFFLE =
        KRYPTON_RHYTHM(KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_MARCH =
        KRYPTON_RHYTHM(KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_SWING_1 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_10_SWING, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_SWING_2 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_10_SWING, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_SWING_3 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_10_SWING, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_BOSSANOVA_1 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_11_BOSSANOVA, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_BOSSANOVA_2 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_11_BOSSANOVA, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_BOSSANOVA_3 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_11_BOSSANOVA, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_CHA_CHA =
        KRYPTON_RHYTHM(KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_SAMBA =
        KRYPTON_RHYTHM(KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_AFRO =
        KRYPTON_RHYTHM(KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_ENKA =
        KRYPTON_RHYTHM(KRYPTON_GROUP_13_ENKA_TANGO_HABANERA, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_TANGO =
        KRYPTON_RHYTHM(KRYPTON_GROUP_13_ENKA_TANGO_HABANERA, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_HABANERA =
        KRYPTON_RHYTHM(KRYPTON_GROUP_13_ENKA_TANGO_HABANERA, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_ROCK_1 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_14_ROCK_1_2_3, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_ROCK_2 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_14_ROCK_1_2_3, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_ROCK_3 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_14_ROCK_1_2_3, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_ROCK_7 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_15_ROCK_7_8_9, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_ROCK_8 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_15_ROCK_7_8_9, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_ROCK_9 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_15_ROCK_7_8_9, KRYPTON_VARIATION_C),
    KRYPTON_RHYTHM_DISCO_1 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_16_DISCO_1_2_3, KRYPTON_VARIATION_A),
    KRYPTON_RHYTHM_DISCO_2 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_16_DISCO_1_2_3, KRYPTON_VARIATION_B),
    KRYPTON_RHYTHM_DISCO_3 =
        KRYPTON_RHYTHM(KRYPTON_GROUP_16_DISCO_1_2_3, KRYPTON_VARIATION_C),
} krypton_rhythm;

/* The two positions of the Swing Beat switch. SWING_ONLY applies the swing
 * setting to the Swing rhythm group; ALL_RHYTHMS applies it to every pattern.
 * The swing amount itself is set with krypton_set_swing(). */
typedef enum {
    KRYPTON_SWING_ONLY = 0,
    KRYPTON_SWING_ALL_RHYTHMS,
    KRYPTON_SWING_MODE_COUNT = 2
} krypton_swing_mode;

/* Allocate and initialize a context. A sample_rate of 0 selects
 * KRYPTON_DEFAULT_SAMPLE_RATE. Returns NULL when the context cannot be
 * allocated. The returned handle must be released with
 * krypton_destroy_context(). */
krypton_context krypton_create_context(uint32_t sample_rate);

/* Release a context returned by krypton_create_context(). A null context is
 * ignored. Destroying a context exactly once is the caller's responsibility;
 * using a context after it has been destroyed is undefined behaviour. */
void krypton_destroy_context(krypton_context ctx);

/* Change the sample rate and rebuild the rate-derived state. A sample_rate of
 * 0 selects KRYPTON_DEFAULT_SAMPLE_RATE. The pattern selection is preserved.
 * Must not run while krypton_process() is running on another thread. */
void krypton_set_sample_rate(krypton_context ctx, uint32_t sample_rate);

/* Reset the context to its power-on defaults, keeping the sample rate. */
void krypton_reset(krypton_context ctx);

/* Render `frames` interleaved stereo frames into stereo_out. Each voice is
 * scaled by its per-instrument gain and split by its pan position (a linear
 * law: a centred voice, the default, is half in each channel), and the two
 * channel sums share the master volume. A null context or a null buffer
 * writes silence. Must not run concurrently with a setter. */
void krypton_process(krypton_context ctx, int16_t *stereo_out, size_t frames);

/* Trigger one voice. The hardware has no velocity control and the KR-55's
 * voices key off the leading edge, so `velocity` is accepted and discarded:
 * any non-zero velocity triggers the voice exactly like the leading edge of a
 * pattern step. Velocity 0 is reserved for the gated voices if any are added
 * later. A velocity of 0 currently triggers like any other value. An
 * instrument outside the enumerated range is ignored. A host that receives
 * MIDI maps its own note numbers to KRYPTON_INSTR_* values and calls this
 * function; the library imposes no note map. */
void krypton_trigger(krypton_context ctx, krypton_instr instr, uint8_t velocity);

/* Select the pattern the sequencer plays from one KRYPTON_RHYTHM_* named
 * rhythm, or from a KRYPTON_RHYTHM(group, variation) value for an arbitrary
 * group and variation. An invalid value is ignored. A value built from several
 * A/B/C bits resolves to the highest variation (C before B before A). While the
 * sequencer is running the new pattern takes over at the current playhead
 * position, so a rhythm change does not restart the beat; while it is stopped
 * the new pattern starts at its first step. If an intro or fill-in is
 * playing, the latch stays set and the new group's corresponding figure takes
 * over at that same step. A switch into a shorter meter after its reset step
 * has passed misses that reset, so the playhead runs to the 32-step block
 * boundary before wrapping into the new meter. OR KRYPTON_APPLY_NEXT_CYCLE
 * into `rhythm` to finish the current cycle first, exactly as the group-button
 * flag does for krypton_select_rhythms(). Use krypton_set_variation() to
 * switch variations without changing the group. Passing a rhythm whose variation
 * is KRYPTON_VARIATION_NONE plays the group's intro and fill-in figures,
 * which loop measure by measure as when no A/B/C button is latched. */
void krypton_select_rhythm(krypton_context ctx, uint32_t rhythm);

/* Select a pattern from a set of simultaneously pressed group buttons, the way
 * the panel behaves when several rhythm selectors are held together. Bit n of
 * `group_buttons` is the button whose krypton_rhythm_group value is n: bit 0
 * is KRYPTON_GROUP_1_WALTZ and bit 15 is KRYPTON_GROUP_16_DISCO_1_2_3. The
 * hardware priority is one series chain, so the highest set bit wins the ROM
 * address (upper row ahead of the lower, rightmost ahead of the rest).
 *
 * WALTZ and 5/4 have direct counter-reset contacts, so they force triple or
 * 5/4 time even when a higher button wins; BALLAD has no separate contact and
 * only forces 24 steps when it is the winner. The shorter cycle wins when
 * several reset sources are held. The a/b/c and SWING diodes are wired-OR, so
 * every held button contributes its voice routing and swing, not just the
 * winner. Holding the Swing button together with a group to its right
 * (groups 11-16) therefore selects the right group and applies the swing
 * amount as if the switch were in ALL RHYTHMS.
 *
 * OR KRYPTON_APPLY_NEXT_CYCLE into `group_buttons` or into `variation` to defer
 * the change to the next pattern cycle:
 *
 * - With KRYPTON_APPLY_NOW (the plain mask), a running sequencer takes the new
 *   pattern at the current playhead position without restarting the beat, and
 *   cancels any pending change. During an intro or fill-in, the new group's
 *   corresponding figure replaces the playing one at the same step. If the new
 *   meter is shorter and its exact reset step has already passed, the counter
 *   runs to the natural 32-step boundary before wrapping.
 * - With KRYPTON_APPLY_NEXT_CYCLE, the current cycle finishes on the old
 *   selection and the new one takes over when the last step wraps to the
 *   first, starting the new pattern at its first step. If an intro or fill-in
 *   is already playing, the change takes effect when that figure ends rather
 *   than after another main-pattern cycle. A later deferred call replaces an
 *   earlier pending one. A takeover on a main-pattern wrap also clears an
 *   armed Intro/Fill-in request: a fill due to play on that boundary is
 *   dropped, so press the Intro/Fill-in button again once the new pattern is
 *   running.
 *
 * A zero mask means no rhythm button is held. The pull-down resistors then
 * leave A5-A8 low, so the hardware falls back to group 1 (Waltz) in triple
 * time with all a/b/c lines low; this call resolves a zero mask the same way
 * instead of ignoring it. KRYPTON_VARIATION_NONE likewise models no A/B/C
 * button being latched, which plays the group's intro/fill-in loop.
 *
 * While the sequencer is stopped a selection takes effect at once and starts
 * at its first step, with or without the flag. A variation mask with unknown
 * bits, or a variation with no pattern, is ignored; several A/B/C bits resolve
 * to the highest variation (C before B before A). This flag mirrors the
 * scheduling of the sibling Mini Pops library. */
void krypton_select_rhythms(krypton_context ctx, uint32_t group_buttons,
                            krypton_variation variation);

/* Switch the A/B/C variation of the selected group without restarting the
 * playhead. The new variation takes over at the current step, as the hardware's
 * A9/A10 address lines do; while an intro or fill-in is playing, the unlatched
 * variation is forced for that figure and the new variation takes over when it
 * returns to the main pattern. While a deferred selection from
 * krypton_select_rhythms() is pending, the change is folded into that pending
 * selection instead and takes effect with it at the cycle wrap. OR
 * KRYPTON_APPLY_NEXT_CYCLE into `variation` to defer a standalone variation
 * change to the next cycle while running; a stopped sequencer applies it at
 * once. Passing KRYPTON_VARIATION_NONE releases the latched variation and
 * switches to the group's intro/fill-in loop at the current step, just as the
 * A9/A10 lines do when the last variation button is let go. A variation mask
 * with unknown bits, or a variation with no pattern, is ignored; several
 * A/B/C bits resolve to the highest variation (C before B before A). */
void krypton_set_variation(krypton_context ctx, krypton_variation variation);

/* Start the selected pattern at its first step. The clock advances while
 * krypton_process() runs. Starting an already running sequencer restarts it
 * from the first step. */
void krypton_start(krypton_context ctx);

/* Stop the clock. The voices already sounding decay normally. */
void krypton_stop(krypton_context ctx);

/* Panel Intro/Fill-in button. When stopped, start with the selected group's
 * intro and continue into the main pattern; a group without a transcribed
 * intro starts its main pattern instead, and one without either does nothing.
 * When running the main pattern, request the fill-in at the next measure;
 * during the last two beats of the second measure this instead plays the tail
 * of the intro as the short fill, up to the next bar line, and then resumes
 * the main pattern. The press is ignored while an intro or fill is already
 * playing. With KRYPTON_VARIATION_NONE selected, a stopped press loops the
 * intro alone instead of following it with the fill-in; Start/Stop instead
 * alternates the intro and fill-in loop. */
void krypton_intro_fill(krypton_context ctx);

/* Bits returned by krypton_intro_fill_lamps(): the two control lamps above
 * the Intro/Fill-in button, mirroring the panel. */
#define KRYPTON_LAMP_INTRO 0x01u
#define KRYPTON_LAMP_FILL_IN 0x02u

/* Current state of the Intro/Fill-in lamps as a KRYPTON_LAMP_* bitmask. The
 * intro lamp is lit while stopped, or while the short fill is available; the
 * fill-in lamp is lit while the full fill-in is available or playing. */
unsigned int krypton_intro_fill_lamps(const krypton_context ctx);

/* Set the tempo as a whole BPM value plus a Q16 fraction of a BPM. The tempo
 * is clamped to the panel range of 38..380 BPM.
 *
 * (0, 0) is the sentinel of the external MIDI clock: the sample clock stops
 * advancing the playhead and krypton_clock_tick() drives the steps. Any other
 * value (including (0, n) with n > 0) resumes the internal clock. */
void krypton_set_tempo(krypton_context ctx, uint16_t bpm, uint16_t frac_q16);

/* Feed one external MIDI clock (24 clocks per quarter note), the way a host
 * that follows an incoming MIDI clock would. The first clock after a start
 * fires the first step; the clock that completes the step in play advances
 * the playhead and fires the next step, so a call is a step boundary exactly
 * when the step's clock count is reached.
 *
 * This only acts while the external clock is entered with
 * krypton_set_tempo(ctx, 0, 0), the transport runs and a pattern is selected;
 * otherwise it does nothing. The caller feeds each clock at the sample
 * boundary where it arrives (between krypton_process() calls), so the trigger
 * is evaluated before that sample is rendered. The library is not thread-safe:
 * do not call this while krypton_process() runs on another thread.
 *
 * The external clock is fixed at 24 PPQN. The Swing Beat switch still selects
 * which patterns swing, but the amount knob is ignored and the swing is locked
 * to the classic 2:1 triplet. A straight sixteenth is 6 clocks and the triplet
 * schedule is 8, 8, 4, 4 clocks, so a quarter is exactly 24 clocks and the step
 * grid cannot drift against the incoming clock. */
void krypton_clock_tick(krypton_context ctx);

/* Set the swing amount in Q16. Zero is a straight sixteenth-note grid; 65536
 * is the maximum feel, a 71:29 long-short pair of eighth notes (about 2.45:1,
 * with the off-beat eighth delayed by about 0.42 of a straight eighth note).
 * The control models the panel's reverse-log taper as a 17-point
 * piecewise-linear approximation: half travel reaches the classic 2:1
 * triplet. The pair keeps its straight length, so the bar clock does not
 * drift. Values above 65536 are clamped to the maximum and negative values to
 * zero. The result is applied from the next step boundary. While the external
 * clock drives the sequencer the amount is ignored and the swing is fixed at
 * the 2:1 triplet; see krypton_clock_tick(). */
void krypton_set_swing(krypton_context ctx, int32_t swing_q16);

/* Select the Swing Beat switch position. The default is KRYPTON_SWING_ONLY.
 * An invalid mode is ignored. A non-zero swing amount and this switch together
 * decide whether the step timing is swung; holding the Swing rhythm button
 * with a group to its right always applies the swing amount for that
 * selection. */
void krypton_set_swing_mode(krypton_context ctx, krypton_swing_mode mode);

/* Non-zero while the sequencer clock is running. */
int krypton_running(const krypton_context ctx);

/* Length of the longest stored pattern, in sixteenth-note steps: the two-bar
 * 4/4 patterns. A pattern view always leaves room for this many steps. */
#define KRYPTON_PATTERN_MAX_STEPS 32

/* Which figure the sequencer is playing, as reported by the pattern view.
 * KRYPTON_PLAY_MAIN means the selected cycle: in step_voices terms the
 * playhead indexes the grid directly. KRYPTON_PLAY_INTRO and KRYPTON_PLAY_FILL
 * mean a transient intro or fill-in figure; the playhead then indexes that
 * figure, whose grid this view does not carry, so a host showing the main
 * grid should hide the marker or show the phase instead. */
typedef enum {
    KRYPTON_PLAY_MAIN = 0,
    KRYPTON_PLAY_INTRO,
    KRYPTON_PLAY_FILL,
    KRYPTON_PLAY_PHASE_COUNT = 3
} krypton_play_phase;

/* A read-only view of the selected rhythm pattern and the playhead, for host
 * UIs. It is a snapshot: the sequencer may fire steps while it is read. */
struct krypton_pattern_view {
    krypton_rhythm_group group;    /* selected front-panel group */
    krypton_variation variation;   /* selected A/B/C variation or NONE */

    /* The panel button state as asserted through the selection calls: bit n of
     * group_buttons is the held rhythm button whose krypton_rhythm_group value
     * is n, and several buttons may be set; variation_buttons is the held
     * A/B/C button bitmask (A|B possible) or zero (KRYPTON_VARIATION_NONE) when
     * nothing is latched. A deferred selection reports its buttons at once,
     * while `group` and `variation` above only switch when it takes over. The
     * power-on default reports the Waltz button and variation A. An invalid
     * argument leaves the button state as it was. */
    uint16_t group_buttons;
    uint8_t variation_buttons;

    /* Length of the pattern in sixteenth-note steps, after the beat buttons
     * have trimmed it: 32 (two 4/4 bars), 24 (3/4 or 6/8) or 20 (5/4). Zero
     * when the selected group/variation has no stored pattern. */
    unsigned int step_count;

    /* Quarter-note beats in one measure: 3, 4 or 5. The step grid is always
     * sixteenths (four steps per beat), so one measure is
     * 4 * beats_per_measure steps. */
    unsigned int beats_per_measure;

    /* Pattern availability: non-zero when the group has a stored intro or
     * fill-in figure, which krypton_intro_fill() can play. */
    unsigned int intro_available;
    unsigned int fill_available;

    /* Playhead. Non-zero while the sequencer clock runs. `step` is the
     * current step of the figure named by `phase`, zero-based; `step_length`
     * is that figure's length in steps. While stopped `phase` is
     * KRYPTON_PLAY_MAIN, the playhead rests at zero and is not meaningful
     * until the next start. */
    unsigned int running;
    krypton_play_phase phase;
    unsigned int step;
    unsigned int step_length;

    /* The Intro/Fill-in lamps, the same KRYPTON_LAMP_* bits that
     * krypton_intro_fill_lamps() returns. */
    unsigned int lamps;

    /* The complete grid: for each step, one bit per voice the step fires.
     * Step s lives in step_voices[s], voice v's bit is
     * (1u << (krypton_instr)v); the KRYPTON_INSTR_* values enumerate the
     * bits. Steps at or beyond step_count are zero. */
    uint32_t step_voices[KRYPTON_PATTERN_MAX_STEPS];
};

/* Fill `view` with the selected pattern's state and the current playhead.
 * Returns 1 on success and 0 when `ctx` or `view` is null; a null context
 * leaves `view` untouched. A selected group/variation without a stored
 * pattern yields step_count 0 and a zeroed grid rather than an error. The
 * playhead fields mirror the sequencer at the moment of the call, so a host
 * can paint the grid and mark the playing step from this one snapshot. */
int krypton_get_pattern_view(const krypton_context ctx,
                             struct krypton_pattern_view *view);

/* Set the master volume, applied to the summed group mix. The argument is a
 * Q16 linear gain in the range 0..2 (0..131072); 1.0 is the default. Zero is
 * silence. Values outside the range are clamped. The master is linear below
 * the limiter knee; above it a soft-knee limiter rounds the boosted peaks and
 * a final Q15 clamp prevents wrap. The limiter is included when
 * KRYPTON_OUTPUT_LIMITER is defined; the Makefile defines it by default.
 * Remove that definition to get the plain hard clamp. One guard bit (a
 * divide by two) leaves headroom below the rail; the worst legal simultaneous
 * voices land above it, and the limiter compresses them instead of letting
 * them hard-clip. */
void krypton_set_master_volume(krypton_context ctx, int32_t volume_q16);

/* Set one panel group volume. The argument is a Q16 linear attenuator in the
 * range 0..1 (0..65536), matching a hardware fader; 1.0 is the default. Zero
 * silences every voice in the group. The fader writes every instrument its
 * group carries, so this call and krypton_set_instr_gain() drive the same
 * stored levels. Unlike the master, a group cannot boost. An invalid group is
 * ignored. */
void krypton_set_group_volume(krypton_context ctx, krypton_volume_group group,
                              int32_t volume_q16);

/* Set one panel group pan in Q16: 0 is hard left, 65536 is hard right and
 * 32768 — the default for every instrument — is centre. The pan law is linear.
 * The group pan writes every instrument its group carries, symmetric with
 * krypton_set_group_volume(), so this call and krypton_set_instr_pan() drive
 * the same stored positions. Values outside 0..65536 are clamped and an
 * invalid group is ignored. */
void krypton_set_group_pan(krypton_context ctx, krypton_volume_group group,
                           int32_t pan_q16);

/* Set the gain of one instrument. The argument is a Q16 linear attenuator in
 * the range 0..1 (0..65536); 1.0 is the default, zero is silence and values
 * outside the range are clamped. The panel's group faders forward to these
 * gains, so this is the level the instrument actually plays at. Unlike the
 * master, an instrument cannot boost. An instrument outside the enumerated
 * range is ignored. */
void krypton_set_instr_gain(krypton_context ctx, krypton_instr instr,
                            int32_t gain_q16);

/* Set the pan position of one instrument in Q16: 0 is hard left, 65536 is
 * hard right and 32768 — the default for every instrument — is centre. The
 * pan law is linear, so a centred voice is half in each channel. The pan
 * takes effect at once, also on a voice that is already sounding. Values
 * outside 0..65536 are clamped and an instrument outside the enumerated range
 * is ignored. */
void krypton_set_instr_pan(krypton_context ctx, krypton_instr instr,
                           int32_t pan_q16);

/* Set the reverb send level of one instrument. `send_q16` is in Q16 units,
 * 0..65536: 0 sends nothing, 1.0 sends the instrument's post-gain, post-pan
 * signal to the bus at full level. The default is 0 for every instrument, so
 * enabling the reverb does not change the factory mix until a host raises a
 * send. Each instrument may use a different send level.
 *
 * The reverb's room size, wet level, damping and width are fixed at build
 * time (see KRYPTON_FX_REVERB), so the send level is the only per-instrument
 * reverb control. The bus is bypassed completely when no instrument sends to
 * it; in a build without the reverb the sends are stored but the effect never
 * renders. Values outside 0..65536 are clamped and an instrument outside the
 * enumerated range is ignored. */
void krypton_set_instr_reverb_send(krypton_context ctx, krypton_instr instr,
                                   int32_t send_q16);

/* Return the reverb send level of one instrument in Q16 units. Returns 0
 * when `ctx` is null or `instr` is out of range. */
int32_t krypton_get_instr_reverb_send(const krypton_context ctx,
                                      krypton_instr instr);

/* Set the reverb send of one panel group. The group send writes every
 * instrument its group carries, symmetric with krypton_set_group_volume()
 * and krypton_set_group_pan(). Values outside 0..65536 are clamped and an
 * invalid group is ignored. */
void krypton_set_group_reverb_send(krypton_context ctx,
                                   krypton_volume_group group,
                                   int32_t send_q16);

#ifdef __cplusplus
}
#endif

#endif /* KRYPTON_KRYPTON_H */
