/*
 * kr55_engines.c - per-voice trigger/process engines for the Krypton library.
 *
 * Each engine is a small state machine that consumes its fixed constants from
 * the table in kr55_voice.c, so nothing here is configurable at run time:
 *
 *   Bass drum:  sin(59 -> 54 Hz) * env(48 ms). The asymmetric saturator and
 *               its DC blocker were removed after A/B listening against the
 *               reference one-shot showed no audible difference. The trigger
 *               reaches the output through the non-inverting op-amp, so a
 *               short negative feedthrough pulse rides on the body.
 *   Snare:      sin(248 -> 237 Hz) * env plus the shared white-noise bus
 *               high-passed at 400 Hz and shaped by its own envelope. The mix
 *               goes through a soft asymmetric saturator (the knee shape and
 *               the strong measured even partial), a ~20 Hz DC blocker, a
 *               one-pole ~11 kHz output roll-off and the end gate that bounds
 *               the tail.
 *   Conga:      sin(154 -> 131 Hz) * env over a 60 ms pitch sweep. The high
 *               conga reuses the engine at 176 -> 166 Hz, bounds its trimmed
 *               reference tail with the shared end gate, and adds a short
 *               low-passed noise attack (the low conga has none: its attack
 *               was inaudible, so a zero rattle gain skips it entirely).
 *   Tom:        the congas' swept body run through the light clipping branch,
 *               plus a red noise bed from the shared noise bus with its own
 *               long two-stage envelope, bounded by an end gate that follows
 *               the louder of body and noise. Both toms use the same generator
 *               and execute identical per-sample code; the bass tom just runs
 *               it lower with a quieter bed, while the tom-tom is the higher
 *               switch position calibrated to its own capture.
 *   Cowbell:    the shared Ring2 bus (716/3826 Hz XOR plus dry) shaped by a
 *               short two-stage envelope, then bounded by a release fade.
 *   Rimshot:    a ~495 Hz bridged-T ring (Q ~ 5) clamped to a flat rail after
 *               its envelope and high-passed at ~1.6 kHz, which sharpens it
 *               into the measured peak train; no dry feed, Ring1 bleed or
 *               separate click.
 *   Claves:     a fixed 2450 Hz sine, mildly clipped, with a fast end gate.
 *   Cymbal:     the shared Ring1 bus through a fast ting VCA, a short
 *               low-band strike VCA, and a slow body VCA for the
 *               difference-tone lines, AM'd by the control feedthrough, plus
 *               the white-noise wash with its own end gate.
 *   Closed hat: the band-passed Ring1 bus through a two-speed envelope, then
 *               an end gate that bounds the tail.
 *   Open hat:   the Ring1 bus through a 900 Hz high-pass and the 10 kHz
 *               band-pass, then a single long envelope, held by the flip-flop
 *               and released by a later closed-hat hit.
 *
 * All samples are Q31; envelope values and filter coefficients are Q30. All
 * products that cross formats go through 64-bit intermediates.
 */

#include "kr55_internal.h"

/* Snare rattle and conga attack: the shared noise bus through a per-voice
 * filter and envelope, whose gain is folded into the filter's coefficients
 * for the congas. The snare's 200 % rattle gain stays a per-sample multiply:
 * folded into the high-pass coefficients above unity it would clip the
 * biquad's saturating path, the way the toms' over-unity gains do. */
static int32_t shaped_noise(struct kr55_env2 *env,
                            struct kr55_biquad *filter,
                            const struct kr55_bus_frame *bus,
                            int use_raw_noise)
{
    int32_t noise = kr55_biquad_process(filter, use_raw_noise ? bus->noise_raw
                                                              : bus->noise);
    int32_t env_value = kr55_env2_process(env);

    /* The noise envelopes' amplitudes sum to unity in the table, so the
     * product cannot leave int32_t. */
    return kr55_mul_q30_q31_unsat(env_value, noise);
}

/* Body-voice shaper: drive the body into the symmetric soft clip, then undo
 * the table's 10x range with the voice scale. Used by the claves. */
static int32_t clip_shaped_body(struct kr55_voice *voice, int32_t body)
{
    int64_t driven = kr55_mul_q31_gain(body, voice->shaper_drive_q16);
    int64_t shaped = kr55_softclip_q31(driven);

    return kr55_sat_i64_to_i32(kr55_mul_q31_gain(shaped,
                                                 voice->shaper_scale_q16));
}

/* The toms stay inside +/-1 at unity drive, so they use the compact [0, 1]
 * clip table instead of the generic +/-3 curve. Both tom table entries drive
 * at unity, so the drive multiply folds away and only the post-shaper scale
 * remains. The table tops out at 31858 (Q12), so the shaped body reaches
 * about 1.7e10, and both entries fold a 3 % base scale with their mix trim
 * (350 % / 250 %): the scaled product stays near 1.8e9 at the most, inside
 * int32_t, so the clamp could never fire. */
static int32_t clip_shaped_tom_body(struct kr55_voice *voice, int32_t body)
{
    int64_t shaped = kr55_softclip_tom_q31(body);

    return (int32_t)kr55_mul_q31_gain(shaped, voice->shaper_scale_q16);
}

void kr55_engine_kick_trigger(struct kr55_voice *voice)
{
    kr55_body_trigger(&voice->body);

    /* The bass drum's trigger is not mixed to the output explicitly, but the
     * trigger pulse reaches the non-inverting op-amp input (C2/R3 on the
     * KLM-199 sheet), so a copy appears at the output. It is a short negative
     * pulse: the ~1.4 ms R3*C2 decay is the click heard at the strike. */
    kr55_env2_trigger(&voice->feed_env);
}

int32_t kr55_engine_kick_process(struct kr55_voice *voice,
                                 const struct kr55_bus_frame *bus)
{
    int32_t body;
    int64_t bleed;

    (void)bus;
    body = kr55_body_process(&voice->body);

    /* The asymmetric saturator and its DC blocker were both removed: A/B
     * listening against the reference kick one-shot showed no audible
     * difference, and they cost three 64-bit multiplies per sample across the
     * whole tail. The body is a pure sine and carries no DC, so nothing needs
     * blocking. */

    /* The feedthrough is a ~2 ms pulse; once its envelope has idled it can
     * only return zero, so skip the envelope and gain for the body's long
     * tail. A trigger re-arms it. */
    if (kr55_env2_idle(&voice->feed_env) == 0) {
        bleed = kr55_mul_q31_gain(
            ((int64_t)kr55_env2_process(&voice->feed_env)) << 1,
            voice->feed_gain_q16);
    } else {
        bleed = 0;
    }

    if (kr55_body_idle(&voice->body)) {
        voice->active = 0;
    }

    return kr55_sat_i64_to_i32((int64_t)body - bleed);
}

void kr55_engine_snare_trigger(struct kr55_voice *voice)
{
    kr55_body_trigger(&voice->body);
    kr55_env2_trigger(&voice->noise_env);

    /* The rattle filters are cleared so a retrigger cannot leak the previous
     * hit's state into the new attack. */
    kr55_biquad_clear(&voice->noise_hp);
    kr55_one_pole_reset(&voice->snare_lp);
    kr55_end_gate_reset(&voice->gate);
}

int32_t kr55_engine_snare_process(struct kr55_voice *voice,
                                  const struct kr55_bus_frame *bus)
{
    int32_t rattle;
    int32_t gate;
    int32_t out;
    int64_t body64;
    int64_t mixed;
    int32_t shaped_q31;
    uint8_t body_idle;
    int32_t body = 0;

    /* The body decays well before the rattle tail, so stop running its sine
     * and envelope once it is idle; the rattle keeps the voice alive. A
     * trigger resets the body phase and sweep, so the frozen state cannot
     * leak into the next hit. */
    body_idle = kr55_body_idle(&voice->body);
    if (body_idle == 0) {
        body = kr55_body_process(&voice->body);
        body_idle = kr55_body_idle(&voice->body);
    }

    rattle = shaped_noise(&voice->noise_env, &voice->noise_hp, bus, 1);
    rattle = kr55_sat_i64_to_i32(kr55_mul_q31_gain(rattle,
                                                   voice->rattle_gain_q16));

    /* Mix in int64_t with the rattle's post-envelope gain: the sum's
     * symmetric clamp limits the rarest co-peaks. */
    body64 = kr55_mul_q31_gain(body, voice->body_gain_q16);
    mixed = body64 + (int64_t)rattle;

    /* The even-term shaper, soft clip and DC blocker were removed after A/B
     * listening against the reference snare one-shot: no audible difference.
     * The mixed body + rattle now goes straight to a symmetric clamp. */
    shaped_q31 = kr55_sat_i64_to_i32(mixed);
    shaped_q31 = kr55_one_pole_process(&voice->snare_lp, shaped_q31);

    /* The end gate follows the rattle envelope: it opens on the trigger and
     * closes once the tail falls below the threshold, releasing the whole
     * voice. The body envelope alone cannot produce the measured
     * accelerating tail, which is the gate's job. The gate rests at unity
     * while it is open and never rises above unity on release, so the
     * multiply by unity is the identity and only the closing release pays
     * it (the same shortcut the tom and cowbell take). */
    gate = kr55_end_gate_process(&voice->gate, kr55_env2_level(&voice->noise_env));

    if (body_idle &&
        kr55_env2_idle(&voice->noise_env) &&
        (voice->gate.idle != 0)) {
        voice->active = 0;
    }

    out = shaped_q31;
    if (gate != KR55_Q30_ONE) {
        out = kr55_mul_q30_q31_unsat(gate, out);
    }

    return out;
}

void kr55_engine_conga_trigger(struct kr55_voice *voice)
{
    kr55_body_trigger(&voice->body);

    /* A zero rattle gain means the voice has no noise attack (the low
     * conga): skip its envelope and filter so nothing of it runs. */
    if (voice->rattle_gain_q16 != 0) {
        kr55_env2_trigger(&voice->noise_env);

        /* The attack filter is cleared so a retrigger cannot leak the
         * previous hit's noise state into the new strike. */
        kr55_biquad_clear(&voice->out_lp);
    }
    kr55_end_gate_reset(&voice->gate);
}

int32_t kr55_engine_conga_process(struct kr55_voice *voice,
                                  const struct kr55_bus_frame *bus)
{
    int32_t body = kr55_body_process(&voice->body);
    int32_t attack = 0;
    int32_t out;
    int64_t mixed;
    int noise_idle = 1;

    if (voice->rattle_gain_q16 != 0) {
        /* The attack is a few milliseconds long. Once its envelope has
         * idled the filter and envelope only produce zero, so skip them for
         * the rest of the body's long tail. A trigger re-arms and clears
         * them. The idle state is read once and refreshed only after the
         * attack actually runs. */
        noise_idle = kr55_env2_idle(&voice->noise_env);
        if (noise_idle == 0) {
            attack = shaped_noise(&voice->noise_env, &voice->out_lp,
                                  bus, 0);
            noise_idle = kr55_env2_idle(&voice->noise_env);
        }
    }

    mixed = kr55_mul_q31_gain(body, voice->body_gain_q16)
          + (int64_t)attack;

    out = kr55_sat_i64_to_i32(mixed);

    /* The high conga's reference one-shot is cut before the exponential tail
     * has decayed, so that voice uses the shared end gate. The low conga sets
     * a zero threshold and keeps its naturally decaying tail. */
    if (voice->gate.threshold_q30 != 0) {
        int32_t gate = kr55_end_gate_process(&voice->gate,
                                             kr55_env2_level(&voice->body.env));

        if (gate != KR55_Q30_ONE) {
            out = kr55_mul_q30_q31_unsat(gate, out);
        }
        if (kr55_body_idle(&voice->body) && noise_idle &&
            (voice->gate.idle != 0)) {
            voice->active = 0;
        }
    } else if (kr55_body_idle(&voice->body) && noise_idle) {
        voice->active = 0;
    }

    return out;
}

/* The toms share the congas' switched Bridged-T circuit but use the circuit's
 * light clipping branch. The body is a swept sine through the symmetric clip.
 * Both toms are the same generator: a low-clipped body with an optional
 * quadratic pitch bend and a red-noise bed that tracks the strike (a fast
 * click over a long tail). The noise is the shared red-noise bus through a
 * per-voice one-pole high-pass and a low-pass biquad, shaped by its own
 * two-stage envelope. The bass tom runs the same path at lower frequencies and
 * a lower noise gain; the fields that are zero simply disable the optional
 * bend or noise. The end gate follows the louder of the body and
 * noise levels, so a noise tail is not cut at the body's earlier mark. */
static int32_t shaped_tom_noise(struct kr55_voice *voice,
                                const struct kr55_bus_frame *bus)
{
    int32_t env_value;
    /* One-pole high-pass: the input minus a one-pole low-pass, which is
     * exactly the shared DC blocker. Its gentler slope is all this diffuse
     * bed needs and costs less than the former biquad. */
    int32_t noise = kr55_dc_block_process(&voice->tom_noise_hp, bus->noise);

    noise = kr55_biquad_process(&voice->out_lp, noise);
    env_value = kr55_env2_process(&voice->noise_env);
    noise = kr55_mul_q30_q31_unsat(env_value, noise);
    /* The toms' rattle gain (200 % or 350 %, times the mix trim) exceeds
     * unity, so it stays a per-sample multiply after the filter chain:
     * folded into the out_lp coefficients it would clip the noise inside
     * the biquad's saturating path instead of scaling it after the
     * envelope. */
    return kr55_sat_i64_to_i32(kr55_mul_q31_gain(noise,
                                                 voice->rattle_gain_q16));
}

void kr55_engine_tom_trigger(struct kr55_voice *voice)
{
    kr55_body_trigger(&voice->body);
    kr55_end_gate_reset(&voice->gate);
    if (voice->rattle_gain_q16 != 0) {
        kr55_env2_trigger(&voice->noise_env);
        kr55_dc_block_reset(&voice->tom_noise_hp);
        kr55_biquad_clear(&voice->out_lp);
    }
}

int32_t kr55_engine_tom_process(struct kr55_voice *voice,
                                const struct kr55_bus_frame *bus)
{
    /* The body can decay before the noise bed, which is the long tail the end
     * gate follows. Skip it once its own envelope has idled; a trigger resets
     * it. */
    int32_t body = kr55_body_idle(&voice->body)
                       ? 0
                       : kr55_body_process(&voice->body);
    /* The clip is an odd curve through zero, so an idle body (or a sine zero
     * crossing) would only run the table lookup to return zero. The noise
     * bed can outlast the body, so skip the shaper once the body is silent. */
    int32_t out = (body != 0) ? clip_shaped_tom_body(voice, body) : 0;
    int32_t level = kr55_env2_level(&voice->body.env);
    int32_t gate;

    if (voice->rattle_gain_q16 != 0) {
        int32_t noise = 0;
        int32_t noise_level;

        /* The noise bed's own filter and envelope are skipped once idle;
         * the body and gate keep the voice running if either still is. */
        if (kr55_env2_idle(&voice->noise_env) == 0) {
            noise = shaped_tom_noise(voice, bus);
        }
        noise_level = kr55_env2_level(&voice->noise_env);

        out = kr55_sat_i64_to_i32((int64_t)out + (int64_t)noise);
        if (noise_level > level) {
            level = noise_level;
        }
    }

    gate = kr55_end_gate_process(&voice->gate, level);
    /* The gate sits at unity while it is open, most of the voice's life; the
     * multiply by unity is the identity, so only the closing release pays it
     * (the same shortcut the envelope takes once its attack ramp is done). */
    if (gate != KR55_Q30_ONE) {
        out = kr55_mul_q30_q31_unsat(gate, out);
    }

    /* Once the gate has closed the voice is done as soon as its generators
     * idle; check the common idle flag first so the active tail does not load
     * the envelope states only to fail the test. */
    if ((voice->gate.idle != 0u) &&
        ((voice->gate.opened != 0u) ||
         (kr55_body_idle(&voice->body) &&
          ((voice->rattle_gain_q16 == 0) ||
           kr55_env2_idle(&voice->noise_env))))) {
        voice->active = 0;
    }

    return out;
}

void kr55_engine_cowbell_trigger(struct kr55_voice *voice)
{
    kr55_env2_trigger(&voice->cowbell_env);
    kr55_end_gate_reset(&voice->gate);
}

int32_t kr55_engine_cowbell_process(struct kr55_voice *voice,
                                    const struct kr55_bus_frame *bus)
{
    int32_t source = bus->ring2;
    int32_t env = kr55_env2_process(&voice->cowbell_env);
    int32_t gate;
    int32_t out;

    /* The envelope and its release fade both scale the shared Ring2 bus; the
     * fade is what gives the sample its accelerating tail. The gate rests at
     * unity while it is open, most of the voice's life, and the multiply by
     * unity is the identity, so only the closing release pays it. */
    out = kr55_mul_q30_q31(env, source);
    gate = kr55_end_gate_process(&voice->gate,
                                 kr55_env2_level(&voice->cowbell_env));
    if (gate != KR55_Q30_ONE) {
        out = kr55_mul_q30_q31_unsat(gate, out);
    }

    if (kr55_env2_idle(&voice->cowbell_env) && (voice->gate.idle != 0)) {
        voice->active = 0;
    }

    return out;
}

void kr55_engine_rimshot_trigger(struct kr55_voice *voice)
{
    kr55_body_trigger(&voice->body);
    voice->rim_hp_lp = 0;
}

int32_t kr55_engine_rimshot_process(struct kr55_voice *voice,
                                    const struct kr55_bus_frame *bus)
{
    int32_t body = kr55_body_process(&voice->body);
    int64_t driven;
    int64_t clamped;
    int64_t step;
    int64_t high_passed;
    int64_t out;

    (void)bus;

    /* The bridged-T output drives the anti-parallel diode pair through R136 as
     * a current, so it is clamped to a near-flat rail after the envelope. The
     * flat-rail limit approximates the diode log knee; because it sits after
     * the decay the clamp (and its harmonics) engages only while the ring is
     * large and then fades into a clean sine. */
    driven = kr55_mul_q31_gain(body, voice->shaper_drive_q16);
    if (driven > (int64_t)voice->rim_rail_q31) {
        clamped = voice->rim_rail_q31;
    } else if (driven < -(int64_t)voice->rim_rail_q31) {
        clamped = -(int64_t)voice->rim_rail_q31;
    } else {
        clamped = driven;
    }

    /* C80 (1 nF) into R136 plus the light load is the ~1.6 kHz output
     * high-pass. Differentiating the clamped shelves produces the sharp peak
     * just before every ring zero crossing and the odd-harmonic burst train. */
    step = ((clamped - (int64_t)voice->rim_hp_lp) *
            (int64_t)voice->rim_hp_coef) >> 30;
    voice->rim_hp_lp = kr55_sat_i64_to_i32((int64_t)voice->rim_hp_lp + step);
    high_passed = clamped - (int64_t)voice->rim_hp_lp;

    out = kr55_mul_q31_gain(high_passed, voice->shaper_scale_q16);

    if (kr55_body_idle(&voice->body)) {
        voice->active = 0;
    }

    return kr55_sat_i64_to_i32(out);
}

void kr55_engine_claves_trigger(struct kr55_voice *voice)
{
    kr55_body_trigger(&voice->body);
    kr55_end_gate_reset(&voice->gate);
}

int32_t kr55_engine_claves_process(struct kr55_voice *voice,
                                   const struct kr55_bus_frame *bus)
{
    struct kr55_body *body = &voice->body;
    (void)bus;
    /* The claves is a fixed 2450 Hz tone: no sweep or bend, so skip the
     * generic body's pitch branch. */
    int32_t sine = kr55_q15_to_q31(kr55_sine_interp(body->osc.phase));
    int32_t env = kr55_env2_process(&body->env);
    int32_t out;
    int32_t gate;

    body->osc.phase = (body->osc.phase + body->inc_end) & KR55_PHASE_MASK;

    out = clip_shaped_body(voice, kr55_mul_q30_q31(env, sine));
    gate = kr55_end_gate_process(&voice->gate, kr55_env2_level(&body->env));
    if (gate != KR55_Q30_ONE) {
        out = kr55_mul_q30_q31_unsat(gate, out);
    }

    if (kr55_body_idle(body) && (voice->gate.idle != 0)) {
        voice->active = 0;
    }

    return out;
}

/* Metallic voices. Cymbal and both hats all read the shared Ring1 bus; only
 * their per-voice filters and VCAs differ, which is the circuit's structure.
 *
 * The cymbal is the KLM-198 sheet's VCA chain: RING1 through the ting
 * coupling (C26 1 nF / R44 33 K, a 4.8 kHz high-pass) into the dual-PNP
 * VCA with its two-speed trigger envelope, plus a slow VCA over the
 * sub-2.6 kHz band whose difference-tone lines rise over the first 100 ms
 * and decay with a ~300 ms constant - the recorded low-line family. The
 * rectifier path (|RING1| low passed at 3 kHz, DC blocked, 28 % depth) is
 * the VCA control feedthrough: it amplitude modulates the ting, producing
 * the recorded +/-beat sidebands. The wash is the shared white noise
 * high-passed at 180 Hz over its own slow envelope, added after the
 * metallic gate behind its own end gate, so it carries the recorded
 * broadband tail and ends where the recording ends. */

/* The cymbal's filter-chain outputs before the envelopes and gates. Shared by
 * the normal process and the pre-rendered component fill. */
static void cymbal_components(struct kr55_voice *voice, int32_t src,
                              int32_t *ting_src_out, int32_t *bed_out,
                              int32_t *rect_dc_out)
{
    int32_t ting_src = kr55_biquad_process(&voice->metal_hp, src);
    int32_t air = kr55_biquad_process(&voice->metal_body_air, ting_src);
    int32_t nonlinear = 0;
    int32_t bed;
    int32_t rect_dc;

    ting_src = kr55_sat_add_q31(ting_src, air);
    if (voice->metal_diff_gain_q16 != 0) {
        int32_t diff = kr55_sat_i64_to_i32(
            ((int64_t)ting_src * (int64_t)ting_src) >> 31);

        diff = kr55_biquad_process(&voice->metal_diff_hp, diff);
        ting_src = kr55_sat_add_q31(ting_src, diff);
    }
    if (voice->metal_body_nonlinear_gain_q16 != 0) {
        int32_t square = kr55_sat_i64_to_i32(
            ((int64_t)src * (int64_t)src) >> 31);

        nonlinear = kr55_biquad_process(&voice->metal_body_nonlinear_hp,
                                        square);
    }
    bed = kr55_biquad_process(&voice->metal_tone, src);
    bed = kr55_biquad_process(&voice->metal_body_hp, bed);
    bed = kr55_sat_add_q31(bed, nonlinear);

    rect_dc = kr55_abs_i32(src);
    rect_dc = kr55_biquad_process(&voice->out_lp, rect_dc);
    rect_dc = kr55_dc_block_process(&voice->rect_dc, rect_dc);

    *ting_src_out = ting_src;
    *bed_out = bed;
    *rect_dc_out = rect_dc;
}

#ifdef KRYPTON_RENDER_LTI
/* One pre-rendered set of cymbal components. 0.4 s at 44.1 kHz is the
 * reasonable compromise: the cymbal hit is 1.25 s with a ~1.06 s audible
 * tail, so the components loop inside a hit, but a 1 s set (to avoid the
 * repeat) would not fit with the Ring1 buffer and the module base. The
 * buffer is rendered in one continuous run with no warm-up so its head is
 * the cold-start attack: the live chain's trigger clears the filter banks
 * and the settling supplies the recorded first milliseconds. Repeating the
 * head under a still-open envelope would re-energize the tail and drag the
 * T40 out of range, so the reader skips the head on repeats: at the wrap
 * it crossfades the 20 ms recorded after the loop into position
 * `lti_blend` and then continues from `2 * lti_blend` (40 ms). The blend
 * happens in the reader over those 20 ms only, leaving the whole buffer pristine: the
 * first pass plays the rendered run untouched, and the dips of blending
 * independent noise stretches land only at the wrap times, masked by the
 * strike in the first pass and quiet in the repeats.
 * The buffers stay file-scope (shared by contexts) like the Ring1
 * pre-render; a production version would carve them from the context's
 * memory. These buffers are 111.1 KB; the pre-render build then uses about
 * 246 KB of the 272 KB module RAM. */
#define KR55_LTI_MAX_SAMPLES 18522u
static int16_t cymbal_lti_ting[KR55_LTI_MAX_SAMPLES];
static int16_t cymbal_lti_bed[KR55_LTI_MAX_SAMPLES];
static int16_t cymbal_lti_rect[KR55_LTI_MAX_SAMPLES];

void kr55_cymbal_lti_fill(struct kr55_voice *voice, struct kr55_buses *buses,
                          uint32_t sample_rate)
{
    struct kr55_bus_frame frame;
    struct kr55_voice saved_voice = *voice;
    struct kr55_buses saved_buses = *buses;
    uint32_t n = sample_rate / 2u;
    uint32_t f = sample_rate / 50u;    /* 20 ms wrap crossfade */
    uint32_t total;
    uint32_t i;

    if (n > KR55_LTI_MAX_SAMPLES) {
        n = KR55_LTI_MAX_SAMPLES;
    }
    if (f > n / 4u) {
        f = n / 4u;
    }
    if (n + f > KR55_LTI_MAX_SAMPLES) {
        n = KR55_LTI_MAX_SAMPLES - f;
    }
    if (n == 0u) {
        n = 1u;
        f = 0u;
    }
    total = n + f;
    for (i = 0u; i < total; i++) {
        int32_t ting_src;
        int32_t bed;
        int32_t rect_dc;

        kr55_buses_process_mask(buses, &frame, KR55_BUS_NEED_RING1);
        cymbal_components(voice, frame.ring1, &ting_src, &bed, &rect_dc);
        cymbal_lti_ting[i] = (int16_t)(ting_src >> 16);
        cymbal_lti_bed[i] = (int16_t)(bed >> 16);
        cymbal_lti_rect[i] = (int16_t)(rect_dc >> 16);
    }

    *voice = saved_voice;
    *buses = saved_buses;
    voice->lti_len = n;
    voice->lti_blend = f;
    voice->lti_pos = 0u;
}
#endif

void kr55_engine_cymbal_trigger(struct kr55_voice *voice)
{
    kr55_env2_trigger(&voice->metal_fast);
    kr55_env2_trigger(&voice->metal_slow);
    kr55_env2_trigger(&voice->metal_strike);
    kr55_biquad_clear(&voice->metal_strike_lp);
    kr55_biquad_clear(&voice->metal_hp);
    kr55_biquad_clear(&voice->metal_tone);
    kr55_biquad_clear(&voice->metal_body_hp);
    kr55_biquad_clear(&voice->metal_body_air);
    kr55_biquad_clear(&voice->metal_body_nonlinear_hp);
    kr55_biquad_clear(&voice->metal_diff_hp);
    kr55_biquad_clear(&voice->out_lp);
    kr55_dc_block_reset(&voice->rect_dc);
    kr55_end_gate_reset(&voice->gate);
#ifdef KRYPTON_RENDER_LTI
    voice->lti_pos = 0u;
#endif
}

int32_t kr55_engine_cymbal_process(struct kr55_voice *voice,
                                   const struct kr55_bus_frame *bus)
{
    int32_t src = bus->ring1;
    int32_t ting_src;
    int32_t ting;
    int32_t bed;
    int32_t bed_out;
    int32_t bedenv;
    int32_t strike_out;
    int32_t am;
    int32_t ting_out;
    int32_t gate_value;
    int32_t rect_dc;
    int32_t out;

    /* The cymbal's filter-chain components: computed from the live Ring1
     * sample, or read from the pre-rendered loop. */
#ifdef KRYPTON_RENDER_LTI
    {
        uint32_t pos = voice->lti_pos;
        uint32_t n = voice->lti_len;
        uint32_t f = voice->lti_blend;

        if (pos < n) {
            ting_src = (int32_t)cymbal_lti_ting[pos] * 65536;
            bed = (int32_t)cymbal_lti_bed[pos] * 65536;
            rect_dc = (int32_t)cymbal_lti_rect[pos] * 65536;
            /* With no blend region the plain run wraps straight to 0. */
            voice->lti_pos = (f == 0u && pos + 1u == n) ? 0u : pos + 1u;
        } else {
            /* Wrap blend: fade the recorded continuation after the loop
             * into position `lti_blend`, then continue from `2f`. Positions
             * below `f` are first-pass only; the blend targets `[f, 2f)`
             * play pristine in pass 0 and crossfaded in the repeats. */
            uint32_t b = pos - n;

            ting_src = (int32_t)((cymbal_lti_ting[n + b] * (int32_t)(f - b)
                                  + cymbal_lti_ting[f + b] * (int32_t)b)
                                 / (int32_t)f) * 65536;
            bed = (int32_t)((cymbal_lti_bed[n + b] * (int32_t)(f - b)
                             + cymbal_lti_bed[f + b] * (int32_t)b)
                            / (int32_t)f) * 65536;
            rect_dc = (int32_t)((cymbal_lti_rect[n + b] * (int32_t)(f - b)
                                 + cymbal_lti_rect[f + b] * (int32_t)b)
                                / (int32_t)f) * 65536;
            voice->lti_pos = (b + 1u == f) ? 2u * f : pos + 1u;
        }
    }
#else
    cymbal_components(voice, src, &ting_src, &bed, &rect_dc);
#endif

    ting = kr55_env2_process(&voice->metal_fast);
    bedenv = kr55_env2_process(&voice->metal_slow);

    /* A short low-passed Ring1 burst supplies the recorded low-band splash at
     * the hit; the slow bed still supplies the later difference-tone rise.
     * The strike decays in a few milliseconds, so once its envelope is idle
     * the filtered burst would only be multiplied by zero: skip the filter
     * and envelope entirely for the rest of the tail. */
    strike_out = 0;
    if (!kr55_env2_idle(&voice->metal_strike)) {
        strike_out = kr55_biquad_process(&voice->metal_strike_lp, src);
        strike_out = kr55_mul_q30_q31_unsat(
            kr55_env2_process(&voice->metal_strike), strike_out);
    }

    /* The VCA control bleed: |Ring1| low passed at ~3 kHz, DC blocked, and
     * applied as an AM depth on the ting path. The control feedthrough puts
     * the +/-beat sidebands around the metallic lines. */
    /* The AM depth is 28 % of a full-scale rectifier, so the sum stays
     * below 1.3 and cannot leave Q30's int32 range: no saturating add. */
    am = KR55_Q30_ONE
         + (int32_t)(((int64_t)voice->rattle_gain_q16
                      * (int64_t)rect_dc) >> 17);

    ting_out = kr55_mul_q30_q31(am, ting_src);
    /* The trim fold pushes the cymbal's metal_fast amplitudes past unity (the
     * fast/slow 49.56/11.33 % pair scales by 2.0), so `ting` can reach ~1.22
     * and this multiply must saturate. */
    ting_out = kr55_mul_q30_q31(ting, ting_out);

    gate_value = kr55_end_gate_process(&voice->gate,
                                       kr55_env2_level(&voice->metal_slow));

    /* The gate rests at unity while it is open and never rises above unity
     * on release, so the three gate multiplies are identities while it is
     * open: apply all of them together only while it is closing. */
    bed_out = kr55_mul_q30_q31_unsat(bedenv, bed);
    if (gate_value != KR55_Q30_ONE) {
        ting_out = kr55_mul_q30_q31_unsat(gate_value, ting_out);
        bed_out = kr55_mul_q30_q31_unsat(gate_value, bed_out);
        strike_out = kr55_mul_q30_q31_unsat(gate_value, strike_out);
    }

    out = kr55_sat_add_q31(ting_out, bed_out);
    out = kr55_sat_add_q31(out, strike_out);

    if (((voice->gate.opened != 0u) && (voice->gate.idle != 0u)) ||
        (kr55_env2_idle(&voice->metal_fast)
         && kr55_env2_idle(&voice->metal_slow)
         && kr55_env2_idle(&voice->metal_strike)
         && (voice->gate.idle != 0))) {
        voice->active = 0;
    }

    return out;
}

void kr55_engine_closed_hat_trigger(struct kr55_voice *voice)
{
    kr55_env2_trigger(&voice->metal_fast);
    kr55_biquad_clear(&voice->metal_tone);
    kr55_end_gate_reset(&voice->gate);
}

int32_t kr55_engine_closed_hat_process(struct kr55_voice *voice,
                                       const struct kr55_bus_frame *bus)
{
    int32_t src = bus->ring1;
    int32_t tone = kr55_biquad_process(&voice->metal_tone, src);
    int32_t env = kr55_env2_process(&voice->metal_fast);
    int32_t out = kr55_mul_q30_q31(env, tone);
    int32_t gate = kr55_end_gate_process(&voice->gate,
                                         kr55_env2_level(&voice->metal_fast));

    if (gate != KR55_Q30_ONE) {
        out = kr55_mul_q30_q31_unsat(gate, out);
    }

    if (kr55_env2_idle(&voice->metal_fast) && (voice->gate.idle != 0)) {
        voice->active = 0;
    }

    return out;
}

void kr55_engine_open_hat_trigger(struct kr55_voice *voice)
{
    kr55_biquad_clear(&voice->metal_hp);
    kr55_biquad_clear(&voice->metal_tone);
    kr55_end_gate_reset(&voice->gate);
    voice->metal_hold_remaining = voice->metal_hold_samples;
    voice->metal_decay_started = 0;
    voice->metal_attack_q30 = 0;
    voice->cutting = 0;
    voice->cut_gain_q30 = KR55_Q30_ONE;
}

int32_t kr55_engine_open_hat_process(struct kr55_voice *voice,
                                     const struct kr55_bus_frame *bus)
{
    int32_t src = bus->ring1;
    int32_t highpassed = kr55_biquad_process(&voice->metal_hp, src);
    int32_t tone = kr55_biquad_process(&voice->metal_tone, highpassed);
    int32_t level;
    int32_t gain;
    int32_t step;
    int32_t out;
    int32_t gate;

    /* The flip-flop holds the VCA at unity, so the source's own beating is the
     * envelope, until the plateau ends. Then the post-hold one-pole decays the
     * tail. */
    if (voice->metal_hold_remaining > 0u) {
        voice->metal_hold_remaining--;
        level = KR55_Q30_ONE;
    } else {
        if (voice->metal_decay_started == 0u) {
            kr55_env2_trigger(&voice->metal_slow);
            voice->metal_decay_started = 1u;
        }
        level = kr55_env2_process(&voice->metal_slow);
    }

    /* The attack ramp rises the plateau from silence; it does not feed the end
     * gate, which must see the full plateau level. */
    step = kr55_mul_q30_unsat(KR55_Q30_ONE - voice->metal_attack_q30,
                             voice->metal_attack_coef_q30);
    voice->metal_attack_q30 = (step == 0) ? KR55_Q30_ONE
        : kr55_sat_add_q30(voice->metal_attack_q30, step);
    gain = kr55_mul_q30_unsat(level, voice->metal_attack_q30);

    out = kr55_mul_q30_q31_unsat(gain, tone);
    gate = kr55_end_gate_process(&voice->gate, level);
    if (gate != KR55_Q30_ONE) {
        out = kr55_mul_q30_q31_unsat(gate, out);
    }

    /* A closed-hat trigger closes the hardware's flip-flop and releases the
     * open VCA. The short cut ramp avoids a click; the plateau and decay keep
     * running so the two paths agree when the release finishes. */
    if (voice->cutting) {
        int32_t dec = kr55_mul_q30_unsat(voice->cut_gain_q30,
                                        voice->cut_coef_q30);

        voice->cut_gain_q30 = (dec == 0) ? 0 : voice->cut_gain_q30 - dec;
    }
    out = kr55_mul_q30_q31_unsat(voice->cut_gain_q30, out);

    if ((voice->cutting != 0) && (voice->cut_gain_q30 == 0)) {
        voice->active = 0;
    } else if ((voice->metal_hold_remaining == 0u) &&
               (voice->metal_decay_started != 0u) &&
               kr55_env2_idle(&voice->metal_slow) &&
               (voice->gate.idle != 0)) {
        voice->active = 0;
    }

    return out;
}
