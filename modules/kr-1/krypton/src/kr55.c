/*
 * kr55.c - context handling and public entry points of the Krypton library.
 *
 * This file follows the shared fixed-point DSP layer's context lifecycle and
 * bounded buffer clear. The internal symbols use the kr55_ prefix; the
 * host-visible entry points use krypton_.
 *
 * The shared Ring1/Ring2/noise buses, all twelve voices, the panel mixer and
 * the basic rhythm sequencer live in the context. krypton_process() advances
 * the step clock, scales every active voice by its per-instrument gain and
 * pan coefficients into two channel sums, applies the master gain and writes
 * the stereo result to the output.
 */

#include <stdlib.h>
#include <string.h>

#include "kr55_internal.h"

/* The output buffer is cleared in bounded chunks so that the byte count
 * (frames * 2 channels * 2 bytes) cannot overflow size_t on a 32-bit
 * target. */
#define KR55_CLEAR_CHUNK_FRAMES 1024u

/* Largest run of samples processed between two sequencer step events. The
 * per-block path generates this many bus frames into a scratch array, then
 * runs each active voice over the whole run, so the voice dispatch and its
 * bus read are hoisted out of the inner sample loop. The sequencer can fire a
 * step in the middle of a caller's buffer, which starts new voices and can
 * change the bus mask, so a run is cut at every step boundary. */
#define KR55_BLOCK_FRAMES 64u

/* The private layout of a krypton_rhythm value built by KRYPTON_RHYTHM():
 * bits 0..2 hold the A/B/C button mask and bits 4..7 hold the group. Bit 3
 * and bits 8..15 stay outside the known mask, so a group or variation out of
 * range sets unknown bits and the selection is ignored instead of aliasing
 * into the other field; bit 16 holds the scheduling flag. */
#define KR55_RHYTHM_GROUP_SHIFT 4u
#define KR55_RHYTHM_GROUP_MASK 0x0Fu
#define KR55_RHYTHM_VARIATION_MASK 0x07u

static void clear_stereo(int16_t *stereo_out, size_t frames)
{
    while (frames > 0u) {
        size_t chunk = (frames > KR55_CLEAR_CHUNK_FRAMES)
                           ? KR55_CLEAR_CHUNK_FRAMES
                           : frames;

        memset(stereo_out, 0, chunk * 2u * sizeof(int16_t));
        stereo_out += chunk * 2u;
        frames -= chunk;
    }
}

/* Prepare a context. Internal: krypton_create_context(), krypton_reset() and
 * krypton_set_sample_rate() drive it. This zeroes the whole context. */
void kr55_init(struct kr55_context_s *ctx, uint32_t sample_rate)
{
    if (ctx == 0) {
        return;
    }

    kr55_sine_init();
    kr55_softclip_init();

    memset(ctx, 0, sizeof(*ctx));

    if (sample_rate == 0u) {
        sample_rate = KRYPTON_DEFAULT_SAMPLE_RATE;
    }
    ctx->sample_rate = sample_rate;
    kr55_buses_init(&ctx->buses, sample_rate);
    kr55_voice_init_all(ctx);
#ifdef KRYPTON_RENDER_LTI
    kr55_cymbal_lti_fill(&ctx->voices[KRYPTON_INSTR_CYMBAL], &ctx->buses,
                         sample_rate);
#endif
    kr55_mixer_init(&ctx->mixer);
    kr55_pattern_init(ctx);
    /* The reverb controls are reset here, but the delay memory is not
     * allocated: kr55_init() can be called on a caller-owned context, so it
     * only prepares the state. krypton_create_context() attaches the bus and
     * krypton_reset() preserves it. */
    kr55_fx_init(ctx);
}

krypton_context krypton_create_context(uint32_t sample_rate)
{
    struct kr55_context_s *ctx =
        (struct kr55_context_s *)malloc(sizeof(struct kr55_context_s));

    if (ctx == 0) {
        return 0;
    }

    kr55_init(ctx, sample_rate);

#if KR55_FX_REVERB
    /* The reverb delay memory is a second allocation. Without it the
     * context still works, but the bus has nothing to render into, so
     * creation fails like any other allocation failure. */
    if (kr55_reverb_init(&ctx->reverb) != 0) {
        free(ctx);
        return 0;
    }
    kr55_fx_apply(ctx);
#endif

    return (krypton_context)ctx;
}

void krypton_destroy_context(krypton_context handle)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_fx_free(ctx);
    free(handle);
}

void krypton_set_sample_rate(krypton_context handle, uint32_t sample_rate)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }

    if (sample_rate == 0u) {
        sample_rate = KRYPTON_DEFAULT_SAMPLE_RATE;
    }
    ctx->sample_rate = sample_rate;
    kr55_buses_init(&ctx->buses, sample_rate);
    kr55_voice_init_all(ctx);
#ifdef KRYPTON_RENDER_LTI
    kr55_cymbal_lti_fill(&ctx->voices[KRYPTON_INSTR_CYMBAL], &ctx->buses,
                         sample_rate);
#endif
    kr55_pattern_set_sample_rate(ctx);

#if KR55_FX_REVERB
    /* The reverb's active delay lengths follow the sample rate. The delay
     * memory itself is already sized for the maximum rate, so this only
     * retunes and clears it. */
    kr55_reverb_clear(&ctx->reverb);
    kr55_fx_apply(ctx);
#endif
}

void krypton_reset(krypton_context handle)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;
    uint32_t sample_rate;

    if (ctx == 0) {
        return;
    }

    sample_rate = ctx->sample_rate;
#if KR55_FX_REVERB
    {
        /* kr55_init() zeroes the whole context, so the delay memory is
         * saved across it instead of being leaked and reallocated. */
        struct kr55_reverb saved_reverb = ctx->reverb;

        kr55_init(ctx, sample_rate);
        ctx->reverb = saved_reverb;
        kr55_reverb_clear(&ctx->reverb);
        kr55_fx_apply(ctx);
    }
#else
    kr55_init(ctx, sample_rate);
#endif
}

/* Keep in sync with the bus reads in kr55_engines.c: an engine that reads a
 * bus without a case here gets zeroes, silently. */
static unsigned int bus_need_for_engine(uint8_t engine)
{
    switch (engine) {
    case KR55_ENGINE_SNARE:
        return KR55_BUS_NEED_NOISE_RAW;
    case KR55_ENGINE_CONGA:
        return KR55_BUS_NEED_NOISE;
    case KR55_ENGINE_TOM:
        return KR55_BUS_NEED_NOISE;
    case KR55_ENGINE_CYMBAL:
        /* The cymbal reads only the Ring1 bus; its wash was removed. */
        return KR55_BUS_NEED_RING1;
    case KR55_ENGINE_CLOSED_HAT:
    case KR55_ENGINE_OPEN_HAT:
        return KR55_BUS_NEED_RING1;
    case KR55_ENGINE_COWBELL:
        return KR55_BUS_NEED_RING2;
    default:
        return 0u;
    }
}

/* One active voice's bus. A conga without a noise attack (rattle gain zero,
 * the low conga) does not read the noise bus, so it must not keep it alive.
 * The high conga's attack is only a few milliseconds long: once its noise
 * envelope has idled the engine skips the noise path, so the bus is released
 * for the rest of the body's tail and a retrigger re-arms it. */
static unsigned int voice_bus_need(const struct kr55_voice *voice)
{
    if (voice->engine == KR55_ENGINE_CONGA) {
        if ((voice->rattle_gain_q16 == 0) ||
            (kr55_env2_idle(&voice->noise_env) != 0)) {
            return 0u;
        }
        return KR55_BUS_NEED_NOISE;
    }
    return bus_need_for_engine(voice->engine);
}

/* The buses needed by the voices that are active at the start of the call.
 * Triggers are not allowed to run concurrently with krypton_process(), so no
 * voice can become active mid-buffer and this is an upper bound throughout. */
static unsigned int context_bus_need(const struct kr55_context_s *ctx,
                                     unsigned int *active_count)
{
    unsigned int need = 0u;
    unsigned int active = 0u;
    unsigned int v;

    for (v = 0u; v < (unsigned int)KRYPTON_INSTR_COUNT; v++) {
        if (ctx->voices[v].active != 0) {
            active++;
            need |= voice_bus_need(&ctx->voices[v]);
        }
    }
    *active_count = active;
    return need;
}

/* True when every instrument sits at the centre pan position. The pan law
 * then gives the two channels of every voice the same coefficient (the gain
 * is folded into it), so a single mixed row covers both channels and the
 * stereo path reduces to writing the same Q15 sample twice, bit-identically. */
static int mixer_centred(const struct kr55_mixer *mixer)
{
    unsigned int instr;

    for (instr = 0u; instr < (unsigned int)KRYPTON_INSTR_COUNT; instr++) {
        if (mixer->instr_pan_q16[instr] != KR55_Q16_ONE / 2) {
            return 0;
        }
    }
    return 1;
}

/* Render one block with every pan centred: each voice sample is scaled once
 * by its folded gain and pan coefficient, the row is summed per channel and
 * the same master-scaled Q15 sample goes to both channels. This is the cheap
 * path a fresh context takes, and it is bit-identical to the stereo path at
 * the centre position. */
static void render_block_centred(struct kr55_context_s *ctx,
                                 const struct kr55_bus_frame *bus,
                                 int16_t *stereo_out, size_t frames)
{
    int64_t mix[KR55_BLOCK_FRAMES];
    size_t i;
    unsigned int v;

    memset(mix, 0, frames * sizeof(mix[0]));

    for (v = 0u; v < (unsigned int)KRYPTON_INSTR_COUNT; v++) {
        struct kr55_voice *voice = &ctx->voices[v];
        /* Keep both factors 32-bit so the product is a 32x32->64 multiply
         * rather than a full 64x64 one. */
        int32_t coef = ctx->mixer.coef_left_q25[v];

        if (voice->active == 0) {
            continue;
        }
        for (i = 0u; i < frames; i++) {
            int32_t sample;

            if (voice->active == 0) {
                break;
            }
            sample = kr55_voice_process(voice, &bus[i]);
            if (sample != 0) {
                mix[i] += ((int64_t)sample * coef) >> 25;
            }
        }
    }

    for (i = 0u; i < frames; i++) {
        int16_t sample = kr55_mixer_to_q15(&ctx->mixer, mix[i]);

        stereo_out[i * 2u] = sample;
        stereo_out[i * 2u + 1u] = sample;
    }
}

/* Render one block through the per-instrument gains and pans: every active
 * voice sample is scaled by its two channel coefficients and summed per
 * channel, and the master gain applies to each channel sum. */
static void render_block_stereo(struct kr55_context_s *ctx,
                                const struct kr55_bus_frame *bus,
                                int16_t *stereo_out, size_t frames)
{
    int64_t left[KR55_BLOCK_FRAMES];
    int64_t right[KR55_BLOCK_FRAMES];
#if KR55_FX_REVERB
    int64_t fx_left[KR55_BLOCK_FRAMES];
    int64_t fx_right[KR55_BLOCK_FRAMES];
    int fx_on = (ctx->fx_active != 0) ? 1 : 0;
#endif
    size_t i;
    unsigned int v;

    memset(left, 0, frames * sizeof(left[0]));
    memset(right, 0, frames * sizeof(right[0]));
#if KR55_FX_REVERB
    memset(fx_left, 0, frames * sizeof(fx_left[0]));
    memset(fx_right, 0, frames * sizeof(fx_right[0]));
#endif

    for (v = 0u; v < (unsigned int)KRYPTON_INSTR_COUNT; v++) {
        struct kr55_voice *voice = &ctx->voices[v];
        /* 32-bit factors keep each channel product a 32x32->64 multiply. */
        int32_t coef_left = ctx->mixer.coef_left_q25[v];
        int32_t coef_right = ctx->mixer.coef_right_q25[v];
#if KR55_FX_REVERB
        int32_t send = ctx->instr_fx_send_q16[v];
#endif

        if (voice->active == 0) {
            continue;
        }
        for (i = 0u; i < frames; i++) {
            int32_t sample;

            if (voice->active == 0) {
                break;
            }
            sample = kr55_voice_process(voice, &bus[i]);
            if (sample != 0) {
                int64_t contrib_left = ((int64_t)sample * coef_left) >> 25;
                int64_t contrib_right = ((int64_t)sample * coef_right) >> 25;

                left[i] += contrib_left;
                right[i] += contrib_right;
#if KR55_FX_REVERB
                /* The send takes the instrument's post-gain, post-pan
                 * signal. A zero send skips the multiply, and when the bus
                 * is bypassed the whole block is skipped. */
                if ((fx_on != 0) && (send != 0)) {
                    fx_left[i] += kr55_mul_q31_gain(contrib_left, send);
                    fx_right[i] += kr55_mul_q31_gain(contrib_right, send);
                }
#endif
            }
        }
    }

    for (i = 0u; i < frames; i++) {
#if KR55_FX_REVERB
        if (fx_on != 0) {
            int32_t wet_l;
            int32_t wet_r;

            kr55_reverb_process(&ctx->reverb, fx_left[i], fx_right[i],
                                &wet_l, &wet_r);
            left[i] += wet_l;
            right[i] += wet_r;
        }
#endif
        stereo_out[i * 2u] = kr55_mixer_to_q15(&ctx->mixer, left[i]);
        stereo_out[i * 2u + 1u] = kr55_mixer_to_q15(&ctx->mixer, right[i]);
    }
}

/* Render `frames` (<= KR55_BLOCK_FRAMES) samples with a fixed bus mask. The
 * buses are generated once into a scratch row, every active voice is run over
 * the whole row, and the per-sample mixer stage follows. Voices that fall
 * idle inside the row simply stop contributing. */
static void render_block(struct kr55_context_s *ctx, unsigned int bus_need,
                         int16_t *stereo_out, size_t frames)
{
    struct kr55_bus_frame bus[KR55_BLOCK_FRAMES];
    size_t i;

    if (bus_need == 0u) {
        /* No active voice reads the bus and a zero mask advances no bus
         * state, so the scratch row is zeroed once instead of running the
         * generator per frame. */
        memset(bus, 0, sizeof(bus));
    } else {
        for (i = 0u; i < frames; i++) {
            kr55_buses_process_mask(&ctx->buses, &bus[i], bus_need);
        }
    }

    /* A centred dry mix can share one coefficient for both channels, but an
     * active reverb send is a stereo path (the wet return is rendered per
     * channel), so it always takes the stereo mixer. */
    if ((ctx->fx_active == 0u) && mixer_centred(&ctx->mixer)) {
        render_block_centred(ctx, bus, stereo_out, frames);
    } else {
        render_block_stereo(ctx, bus, stereo_out, frames);
    }
}

void krypton_process(krypton_context handle, int16_t *stereo_out, size_t frames)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;
    unsigned int bus_need;
    unsigned int active;
    size_t i;

    if (frames == 0u) {
        return;
    }

    /* A null context or a null buffer writes silence, so the caller can render
     * unconditionally. */
    if (stereo_out == 0) {
        return;
    }
    if (ctx == 0) {
        clear_stereo(stereo_out, frames);
        return;
    }

    bus_need = context_bus_need(ctx, &active);

    /* No voice is active and the sequencer cannot start one mid-buffer, so
     * the whole call is silence. Skip the per-sample work entirely. An active
     * reverb send still has a tail to render, so it keeps the full path. */
    if ((active == 0u) && (ctx->sequencer.running == 0u) &&
        (ctx->fx_active == 0u)) {
        clear_stereo(stereo_out, frames);
        return;
    }

    /* Every voice scales into the two channel sums by its folded gain and
     * pan coefficients, and the master gain applies to each channel. Runs are
     * cut at sequencer step events, because a step can start voices and
     * change the bus mask. */
    i = 0u;
    while (i < frames) {
        size_t remain = frames - i;
        size_t block = (remain < KR55_BLOCK_FRAMES) ? remain
                                                   : KR55_BLOCK_FRAMES;

        /* Under the external clock the playhead is advanced by
         * krypton_clock_tick() between process calls, so the sample clock
         * only renders here and never counts steps down. This mirrors the
         * sibling library, where mp7_pattern_tick() stands still in external
         * clock mode and the host fires each step. */
        if ((ctx->sequencer.running != 0u) &&
            (ctx->sequencer.external_clock == 0u)) {
            struct kr55_sequencer *seq = &ctx->sequencer;
            int started = (seq->active != 0) && (seq->active_steps != 0u) &&
                          (seq->started != 0u);
            size_t fire_sample = 0u;

            if ((seq->active != 0) && (seq->active_steps != 0u) &&
                ((seq->started == 0u) || (seq->step_pos == 0u))) {
                /* This run begins on a step boundary. Tick first so the
                 * triggered voices are included in the bus mask and the run
                 * length is bounded by the new step. */
                if (kr55_pattern_tick(ctx) != 0u) {
                    bus_need = context_bus_need(ctx, &active);
                }
                started = (seq->started != 0u);
                fire_sample = 1u;
            }

            if (started != 0) {
                size_t available = fire_sample + (size_t)seq->step_pos;

                if (block > available) {
                    block = available;
                }
                seq->step_pos -= (uint32_t)(block - fire_sample);
            }
        }

        render_block(ctx, bus_need, stereo_out + i * 2u, block);
        i += block;
    }
}

static void stop_voice(struct kr55_context_s *ctx, krypton_instr instr)
{
    ctx->voices[instr].active = 0;
}

/* True for an instrument keyed off in an earlier frame and still ringing.
 * Voices triggered in the current frame have not rendered a sample yet. */
static int is_tail(struct kr55_context_s *ctx, krypton_instr instr)
{
    const struct kr55_voice *voice = &ctx->voices[instr];

    return (voice->active != 0u) && (voice->rendered != 0u);
}

#if KR55_OPEN_HAT_PRIORITY
/* The negated twin of is_tail(): true while an instrument was keyed off in
 * the current frame and has not rendered a sample yet. A trigger seen in
 * this state belongs to a same-frame pair with the instrument calling. */
static int is_frame(struct kr55_context_s *ctx, krypton_instr instr)
{
    const struct kr55_voice *voice = &ctx->voices[instr];

    return (voice->active != 0u) && (voice->rendered == 0u);
}
#endif

static int is_conga(krypton_instr instr)
{
    return (instr == KRYPTON_INSTR_LOW_CONGA) ||
           (instr == KRYPTON_INSTR_HIGH_CONGA);
}

static int is_tom(krypton_instr instr)
{
    return (instr == KRYPTON_INSTR_BASS_TOM) ||
           (instr == KRYPTON_INSTR_TOM_TOM);
}

void kr55_trigger(struct kr55_context_s *ctx, krypton_instr instr)
{
    if ((ctx == 0) || ((int)instr < 0) || (instr >= KRYPTON_INSTR_COUNT)) {
        return;
    }

    /* The conga/tom sheet has two separate Bridged-T voices: the low side is
     * switched by c between Low Conga and Bass Tom, the high side between
     * High Conga and Tom Tom. Only the c mode line is common, so a selection
     * is either all conga or all tom and a trigger in one mode releases the
     * voices of the other mode. The low and high voices are independent
     * circuits with their own trigger pins, so Low Conga + High Conga and
     * Bass Tom + Tom Tom are legal together, including a same-step hit. */
    if (is_conga(instr)) {
        stop_voice(ctx, KRYPTON_INSTR_BASS_TOM);
        stop_voice(ctx, KRYPTON_INSTR_TOM_TOM);
    } else if (is_tom(instr)) {
        stop_voice(ctx, KRYPTON_INSTR_LOW_CONGA);
        stop_voice(ctx, KRYPTON_INSTR_HIGH_CONGA);
    }
    /* The hats need no release here: the board gives each hat its own dual-PNP
     * VCA off the shared Ring1 bus and sums both into one output stage, so
     * hats fired together ring as one accent. The hardware patterns decode both
     * hats on some steps and their charts transcribe both hits. Nothing on the
     * board feeds back into a closed hat's own envelope, so an open hit never
     * interrupts a closed hat's decay. */
#if KR55_OPEN_HAT_PRIORITY
    /* Size-constrained builds arbitrate a same-frame hat pair down to one
     * voice: the open hat, the louder and more audible side. A closed hat
     * trigger inside the open hat's trigger frame is skipped outright, and
     * an open trigger over a same-frame closed hit releases the closed voice
     * before it renders one sample, so exactly one envelope and VCA run for
     * the pair. The frame case is `rendered == 0`, the same boundary
     * is_tail() marks; triggers that land in a later frame keep the hardware
     * behaviour — the reset below still cuts a ringing open tail, and a
     * ringing closed hat's decay is never touched by an open hit. */
    if ((instr == KRYPTON_INSTR_CLOSED_HAT) &&
        is_frame(ctx, KRYPTON_INSTR_OPEN_HAT)) {
        return;
    }
    if ((instr == KRYPTON_INSTR_OPEN_HAT) &&
        is_frame(ctx, KRYPTON_INSTR_CLOSED_HAT)) {
        stop_voice(ctx, KRYPTON_INSTR_CLOSED_HAT);
    }
#endif

    kr55_voice_trigger(&ctx->voices[instr]);

    /* The hats' one cross-voice path is the open hat's flip-flop: the closed
     * hit's reset line releases a still-ringing open hat. The reset pulse is
     * shaped short while the open hat's set pulse from HH2 is long, so a
     * closed hit fired on the same frame as the open hat leaves it ringing. */
    if (instr == KRYPTON_INSTR_CLOSED_HAT) {
        if (is_tail(ctx, KRYPTON_INSTR_OPEN_HAT)) {
            kr55_voice_cut_open_hat(&ctx->voices[KRYPTON_INSTR_OPEN_HAT]);
        }
    }
}

void krypton_trigger(krypton_context handle, krypton_instr instr,
                     uint8_t velocity)
{
    /* The KR-55 has no velocity control: the voice keys off the leading edge
     * and the argument is accepted for API symmetry only. Velocity 0 stays
     * reserved for the gated voices if any are added later. */
    (void)velocity;

    kr55_trigger((struct kr55_context_s *)handle, instr);
}

/* Split a public variation argument into the resolved variation and the
 * optional NEXT_CYCLE flag. A mask with any bit other than A/B/C (after
 * removing the flag) is invalid. Several A/B/C bits resolve to the highest
 * variation: Electric
 * Druid's right-to-left (C -> B -> A) break-before-make +5V priority chain
 * lets the furthest-right button win and cut power to the others, so C beats
 * B beats A (A|B resolves to B). */
static int resolve_variation_arg(krypton_variation variation,
                                 uint8_t *resolved, int *next_cycle)
{
    uint32_t mask = (uint32_t)variation;
    uint32_t buttons =
        (uint32_t)(KRYPTON_VARIATION_A | KRYPTON_VARIATION_B |
                   KRYPTON_VARIATION_C);

    *next_cycle = (mask & (uint32_t)KRYPTON_APPLY_NEXT_CYCLE) != 0u;
    mask &= ~(uint32_t)KRYPTON_APPLY_NEXT_CYCLE;
    if ((mask & ~buttons) != 0u) {
        return 0;
    }

    if ((mask & (uint32_t)KRYPTON_VARIATION_C) != 0u) {
        *resolved = (uint8_t)KRYPTON_VARIATION_C;
    } else if ((mask & (uint32_t)KRYPTON_VARIATION_B) != 0u) {
        *resolved = (uint8_t)KRYPTON_VARIATION_B;
    } else if ((mask & (uint32_t)KRYPTON_VARIATION_A) != 0u) {
        *resolved = (uint8_t)KRYPTON_VARIATION_A;
    } else {
        *resolved = (uint8_t)KRYPTON_VARIATION_NONE;
    }
    return 1;
}

void krypton_select_rhythm(krypton_context handle, uint32_t rhythm)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;
    uint32_t value = rhythm;
    uint32_t known = ((uint32_t)KR55_RHYTHM_GROUP_MASK
                      << KR55_RHYTHM_GROUP_SHIFT) |
                     (uint32_t)KR55_RHYTHM_VARIATION_MASK |
                     (uint32_t)KRYPTON_APPLY_NEXT_CYCLE;
    krypton_rhythm_group group =
        (krypton_rhythm_group)((value >> KR55_RHYTHM_GROUP_SHIFT) &
                               KR55_RHYTHM_GROUP_MASK);
    krypton_variation variation =
        (krypton_variation)(value & KR55_RHYTHM_VARIATION_MASK);
    uint8_t resolved;
    int next_cycle;

    if (ctx == 0) {
        return;
    }
    if ((value & ~known) != 0u) {
        return;
    }
    if ((resolve_variation_arg(variation, &resolved, &next_cycle) == 0) ||
        ((unsigned int)group >=
         (unsigned int)KRYPTON_RHYTHM_GROUP_COUNT)) {
        return;
    }
    if ((value & (uint32_t)KRYPTON_APPLY_NEXT_CYCLE) != 0u) {
        next_cycle = 1;
    }
    ctx->sequencer.variation_buttons = (uint8_t)variation;
    if (next_cycle != 0) {
        kr55_pattern_select_buttons_deferred(
            ctx, (uint16_t)((uint16_t)1u << (unsigned int)group), resolved);
    } else {
        kr55_pattern_select(ctx, (uint8_t)group, resolved);
    }
}

void krypton_select_rhythms(krypton_context handle, uint32_t group_buttons,
                            krypton_variation variation)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;
    uint16_t buttons = (uint16_t)(group_buttons & 0xFFFFu);
    uint8_t resolved;
    int next_cycle;

    if (ctx == 0) {
        return;
    }
    if (resolve_variation_arg(variation, &resolved, &next_cycle) == 0) {
        return;
    }
    if ((group_buttons & KRYPTON_APPLY_NEXT_CYCLE) != 0u) {
        next_cycle = 1;
    }
    /* Record the pressed buttons as asserted: the panel switches hold their
     * positions, and the raw A/B/C mask may hold several buttons until the
     * priority chain resolves one. */
    ctx->sequencer.variation_buttons =
        (uint8_t)(variation &
                  ((uint32_t)KRYPTON_VARIATION_A | KRYPTON_VARIATION_B |
                   KRYPTON_VARIATION_C));
    if (next_cycle != 0) {
        kr55_pattern_select_buttons_deferred(ctx, buttons, resolved);
    } else {
        kr55_pattern_select_buttons(ctx, buttons, resolved);
    }
}

void krypton_set_variation(krypton_context handle, krypton_variation variation)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;
    uint8_t resolved;
    int next_cycle;

    if (ctx == 0) {
        return;
    }
    if (resolve_variation_arg(variation, &resolved, &next_cycle) == 0) {
        return;
    }
    ctx->sequencer.variation_buttons = (uint8_t)(
        (uint32_t)variation &
        ((uint32_t)KRYPTON_VARIATION_A | KRYPTON_VARIATION_B |
         KRYPTON_VARIATION_C));
    if (next_cycle != 0) {
        kr55_pattern_set_variation_deferred(ctx, resolved);
    } else {
        kr55_pattern_set_variation(ctx, resolved);
    }
}

void krypton_start(krypton_context handle)
{
    kr55_pattern_start((struct kr55_context_s *)handle);
}

void krypton_stop(krypton_context handle)
{
    kr55_pattern_stop((struct kr55_context_s *)handle);
}

void krypton_intro_fill(krypton_context handle)
{
    kr55_pattern_intro_fill((struct kr55_context_s *)handle);
}

unsigned int krypton_intro_fill_lamps(const krypton_context handle)
{
    const struct kr55_context_s *ctx =
        (const struct kr55_context_s *)handle;

    if (ctx == 0) {
        return 0u;
    }
    return ctx->sequencer.lamps;
}

void krypton_set_tempo(krypton_context handle, uint16_t bpm, uint16_t frac_q16)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_pattern_set_tempo(ctx, ((uint32_t)bpm * 65536u) + (uint32_t)frac_q16);
}

void krypton_clock_tick(krypton_context handle)
{
    kr55_pattern_clock_tick((struct kr55_context_s *)handle);
}

void krypton_set_swing(krypton_context handle, int32_t swing_q16)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_pattern_set_swing(ctx, swing_q16);
}

void krypton_set_swing_mode(krypton_context handle, krypton_swing_mode mode)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_pattern_set_swing_mode(ctx, (uint8_t)mode);
}

int krypton_running(const krypton_context handle)
{
    const struct kr55_context_s *ctx =
        (const struct kr55_context_s *)handle;

    if (ctx == 0) {
        return 0;
    }
    return (ctx->sequencer.running != 0u) ? 1 : 0;
}

void krypton_set_master_volume(krypton_context handle, int32_t volume_q16)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_mixer_set_master(&ctx->mixer, volume_q16);
}

void krypton_set_group_volume(krypton_context handle, krypton_volume_group group,
                              int32_t volume_q16)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_mixer_set_group(&ctx->mixer, group, volume_q16);
}

void krypton_set_group_pan(krypton_context handle, krypton_volume_group group,
                           int32_t pan_q16)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_mixer_set_group_pan(&ctx->mixer, group, pan_q16);
}

void krypton_set_instr_gain(krypton_context handle, krypton_instr instr,
                            int32_t gain_q16)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    kr55_mixer_set_instr_gain(&ctx->mixer, instr, gain_q16);
}

void krypton_set_instr_pan(krypton_context handle, krypton_instr instr,
                           int32_t pan_q16)
{
    struct kr55_context_s *ctx = (struct kr55_context_s *)handle;

    if (ctx == 0) {
        return;
    }
    /* The coefficients refresh inside the mixer, so a voice that is already
     * sounding pans at once. */
    kr55_mixer_set_instr_pan(&ctx->mixer, instr, pan_q16);
}

/* Quarter-note beats in one measure of the effective pattern. The length is
 * the meter-trimmed play length held by the sequencer: 32 steps are two 4/4
 * bars, 24 steps are two 3/4 or 6/8 bars and 20 steps are one 5/4 bar.
 * Anything else is a one-measure pattern of steps / 4 beats. */
static unsigned int view_beats_per_measure(uint8_t steps)
{
    if (steps == 32u) {
        return 4u;
    }
    if (steps == 24u) {
        return 3u;
    }
    if (steps == 20u) {
        return 5u;
    }
    return (unsigned int)steps / 4u;
}

int krypton_get_pattern_view(const krypton_context handle,
                             struct krypton_pattern_view *view)
{
    const struct kr55_context_s *ctx =
        (const struct kr55_context_s *)handle;
    unsigned int step;
    uint8_t group;

    if ((ctx == 0) || (view == 0)) {
        return 0;
    }

    group = ctx->sequencer.group;

    view->group = (krypton_rhythm_group)group;
    view->variation = (krypton_variation)ctx->sequencer.variation;
    view->group_buttons = ctx->sequencer.buttons;
    view->variation_buttons = ctx->sequencer.variation_buttons;
    view->step_count = ctx->sequencer.steps;
    view->beats_per_measure = view_beats_per_measure(ctx->sequencer.steps);

    /* Availability mirrors what the Intro/Fill-in button can play for this
     * selection, including the 5/4 group whose fill-in is its intro curve. */
    view->intro_available = (ctx->sequencer.intro != 0) ? 1u : 0u;
    view->fill_available = (ctx->sequencer.fill != 0) ? 1u : 0u;

    /* The playhead is read from the sequencer in the same snapshot, so a host
     * marks the grid and the lamps without a second call. In MAIN mode the
     * step indexes step_voices directly, including the no-variation
     * intro/fill-in cycle; during a transient intro or fill it indexes that
     * figure. */
    view->running = ctx->sequencer.running;
    if (view->running == 0u) {
        /* An intro or fill that stops because no main pattern follows leaves
         * the internal mode on its transient value; a stopped view always
         * reports the main cycle. */
        view->phase = KRYPTON_PLAY_MAIN;
    } else {
        switch (ctx->sequencer.mode) {
        case KR55_MODE_INTRO:
            view->phase = KRYPTON_PLAY_INTRO;
            break;
        case KR55_MODE_FILL:
            view->phase = KRYPTON_PLAY_FILL;
            break;
        case KR55_MODE_MAIN:
        default:
            view->phase = KRYPTON_PLAY_MAIN;
            break;
        }
    }
    view->step = ctx->sequencer.step;
    view->step_length = ctx->sequencer.active_steps;
    view->lamps = ctx->sequencer.lamps;

    for (step = 0u; step < (unsigned int)KRYPTON_PATTERN_MAX_STEPS; step++) {
        if (step < (unsigned int)view->step_count) {
            view->step_voices[step] = kr55_pattern_step_voices_at(
                &ctx->sequencer, (uint8_t)step);
        } else {
            view->step_voices[step] = 0u;
        }
    }

    return 1;
}
