/*
 * kr55_voice.c - per-voice state and the fixed parameter table.
 *
 * The parameter table holds the KR-55's fixed synthesis constants: nothing in
 * the audio path is configurable at run time. The implemented voices are all
 * twelve: the bass drum, the snare, the cymbal, the two hats, the two congas,
 * the two toms, the cowbell, the rimshot and the claves.
 *
 * Envelope times reach kr55_env2_set_times() in the microseconds the shared
 * layer's coefficient helper expects. That helper maps a segment time t to
 * coef = 1 / (0.4 * (t + 100 us) * fs), so the actual time constant is about
 * 0.4 * t. The values below are the fit parameters that land the measured
 * envelopes (a single ~48 ms decay for the kick, ~26 ms body and ~32 ms
 * rattle for the snare); the pitch-sweep and attack times use the
 * literal-time-constant helper and are written as the physical times.
 *
 * Tuning against the reference one-shots (see docs/validation.md when the
 * first report lands): the kick's recorded decay is one exponential of about
 * 48-50 ms to its -70 dB point at ~367 ms, not a 20 ms + 100 ms pair; the
 * snare's rattle is a bright broadband burst (a flat plateau from ~500 Hz to
 * ~11 kHz, about half the sample's energy in 3-8 kHz) with the body tone
 * carrying a strong even partial from an asymmetric saturator. */

#include <string.h>

#include "kr55_internal.h"

#define Q30_PERCENT(percent) \
    ((int32_t)(((int64_t)(percent) * KR55_Q30_ONE) / 100))

#define Q16_PERCENT(percent) \
    ((int32_t)(((int64_t)(percent) * KR55_Q16_ONE) / 100))

struct kr55_voice_config {
    uint8_t engine;

    uint32_t f_start_hz;
    uint32_t f_end_hz;
    uint32_t pitch_us;

    uint32_t env_fast_us;
    uint32_t env_slow_us;
    int32_t env_fast_amp_q30;
    int32_t env_slow_amp_q30;
    uint32_t env_attack_us;

    int32_t body_gain_q16;

    uint32_t noise_fast_us;
    uint32_t noise_slow_us;
    int32_t noise_fast_amp_q30;
    int32_t noise_slow_amp_q30;

    uint32_t noise_hp_hz;
    uint32_t out_lp_hz;

    int32_t gate_threshold_q30;
    uint32_t gate_release_us;

    int32_t rattle_gain_q16;
    int32_t trim_q16;

    int32_t shaper_drive_q16;
    int32_t shaper_scale_q16;

    uint32_t metal_tone_hz;     /* cymbal slow low-pass / hat band-pass centre */
    uint32_t metal_tone_q88;    /* 0 selects the cymbal low-pass, else the
                                 * hat band-pass resonance */
    uint32_t metal_hp_hz;       /* cymbal ting-path high-pass, 0 for the hats */
    int32_t metal_slow_gain_q16;/* cymbal slow-path weight */
    uint32_t metal_hold_us;     /* open-hat full-gain plateau */
    uint32_t metal_body_hp_hz;  /* cymbal body-path high-pass, 0 to bypass */
    uint32_t metal_body_air_hz; /* cymbal body-path air shelf corner, 0 off */
    int32_t metal_body_air_gain_q16; /* cymbal body-path air shelf weight */
    uint32_t metal_body_hp_us;  /* cymbal body attack crossfade time, 0 = off */
    uint32_t wash_attack_us;    /* cymbal noise-wash onset ramp */
    int32_t wash_gain_q16;      /* cymbal noise-wash weight */
    uint32_t env_ting_attack_us; /* cymbal ting VCA attack time constant */
    int32_t wash_gate_threshold_q30; /* cymbal wash end-gate threshold */
    uint32_t wash_gate_release_us; /* cymbal wash end-gate release time */
    uint32_t metal_slow_attack_us; /* cymbal body VCA attack time constant */
    uint32_t metal_strike_lp_hz;  /* cymbal low-band strike low-pass */
    uint32_t metal_strike_decay_us; /* cymbal strike decay fit parameter */
    uint32_t metal_strike_attack_us; /* cymbal strike literal attack tau */
    int32_t metal_strike_gain_q16; /* cymbal low-band strike level */

    uint32_t pitch_bend_us;     /* quadratic pitch-glide length, 0 = one-pole */
    uint32_t start_phase;       /* body phase loaded at trigger, 28-bit */
    int32_t feed_gain_q16;      /* trigger feedthrough level, Q16 */
    int32_t rim_rail_q16;       /* rimshot clamp rail, fraction of full scale */
    uint32_t rim_hp_hz;         /* rimshot C80/R137 output high-pass corner */
    int32_t metal_body_nonlinear_gain_q16; /* cymbal cascode-style body gain */
    uint32_t metal_body_nonlinear_hp_hz;
    uint32_t metal_body_nonlinear_lp_hz;
    uint32_t metal_ting_slow_us;
    int32_t metal_diff_gain_q16; /* cymbal difference-tone band weight */
    uint32_t metal_diff_hp_hz;
    uint32_t metal_diff_lp_hz;
};

/* The bass drum: a 59 -> 54 Hz body over ~25 ms with one ~48 ms decay stage
 * (measured: single exponential, -70 dB at ~367 ms). The second stage carries
 * 10 % at the same rate so the two-stage envelope sums to the measured single
 * exponential exactly. The asymmetric saturator adds the measured second
 * harmonic; the ~1.5 ms attack lands the measured ~4.4 ms peak time. The
 * trigger pulse reaches the output through the non-inverting op-amp as a
 * short negative feedthrough shaped by the shared feed envelope; `feed_gain`
 * is that pulse's level. */
static const struct kr55_voice_config voice_config[KRYPTON_INSTR_COUNT] = {
    [KRYPTON_INSTR_BASS_DRUM] = {
        KR55_ENGINE_KICK,
        59u, 54u, 25000u,
        120000u, 120000u, Q30_PERCENT(90), Q30_PERCENT(10), 1500u,
        Q16_PERCENT(83),
        0u, 0u, 0, 0,
        0u, 0u,
        0, 0u,
        0, KR55_Q16_ONE,
        .feed_gain_q16 = Q16_PERCENT(280)
    },
    /* The snare: a 248 -> 237 Hz body (~30 ms tail) over a ~1 ms attack, plus
     * the bright rattle: white bus through a 600 Hz high-pass just above the
     * body's level, shaped by its own 2 ms / 92 ms envelope. The long rattle
     * slow stage reproduces the capture's high-frequency plateau through the
     * first ~70 ms, where a ~30 ms tail decayed several dB too fast. The end
     * gate then closes at about -8.4 dB (just before 70 ms) and releases
     * through a ~30 ms fade; that acceleration supplies the measured T20/T40
     * (76/126 ms) and the ~210 ms end. The 45 % rattle gain is the fitted
     * body/rattle balance, applied as a per-sample multiply after the
     * rattle envelope: folded into the high-pass coefficients it would drop
     * the unity filter's internal clamp on ringing overshoot, reshaping the
     * rattle's crest. */
    [KRYPTON_INSTR_SNARE] = {
        KR55_ENGINE_SNARE,
        248u, 237u, 60000u,
        10000u, 75000u, Q30_PERCENT(35), Q30_PERCENT(65), 1000u,
        Q16_PERCENT(100),
        5000u, 230000u, Q30_PERCENT(25), Q30_PERCENT(75),
        600u, 11000u,
        (int32_t)(((int64_t)380000 * KR55_Q30_ONE) / 1000000), 76000u,
        Q16_PERCENT(45), KR55_Q16_ONE
    },
    /* The cymbal is the shared Ring1 bus through the sheet's VCA chain:
     * a fast "ting" over a ~17 ms decay, a short low-passed strike burst
     * (~4 ms decay: the recorded attack's sub-2 kHz splash, gone quickly),
     * and the slower body over a ~184 ms decay. The ting coupling sits at
     * 4.8 kHz (C26 1 nF into R44 33 K, the sheet's Ring1 feed), so the
     * attack carries the recorded 5-8 kHz floor instead of only the >8 kHz
     * tilt. The body hands its band over after the attack: the crossfade
     * weight starts at unity (full band for the strike) and decays over
     * ~70 ms, leaving the sustained body high-passed at 1.5 kHz, and a
     * parallel 9 kHz shelf at 30 % keeps the rising air band above 12 kHz.
     * The strike/body copy is amplitude modulated by the low-passed
     * rectifier of Ring1 (28 % on the ting, 20 % on the strike/body): the
     * control feedthrough is what produces the recorded difference-tone
     * family and its sidebands. The wash is the shared white noise
     * high-passed at 400 Hz over its own envelope (125/610 ms fit) with a
     * ~9 Hz tremolo whose depth fades in with the attack crossfade - the
     * recorded wash's slow undulation, which the circuit as drawn does not
     * show, as a fitted character element. It enters after the metallic
     * gate and carries the recorded broadband tail. The end gate closes the
     * tail as the recorded fade does. */
    /* The cymbal is the shared Ring1 bus through two VCAs: the fast ting
     * (C26 1 nF / R44 33 K, the sheet's 4.8 kHz coupling) over a two-stage
     * decay fitted to the recorded 8-16 kHz grid (fast ~85 ms + slow
     * ~290 ms at 80/20 %), and a slow body cut to the sub-2.6 kHz band whose
     * difference-tone lines rise over the first ~100 ms and decay with a
     * ~300 ms constant, exactly the recorded low-line family's shape. The
     * rectifier of Ring1 (|RING1| low passed at 3 kHz, DC blocked, 28 %
     * depth) is the VCA control feedthrough that amplitude modulates the
     * ting. The wash is the shared white noise high-passed at 180 Hz with
     * its own envelope (2 ms rise, ~28/280 ms fit) and its own end gate at
     * the recorded ~1.06 s end. A -3 dB mix placement is folded into the
     * envelope amplitudes and the three path gains below, so the generated
     * voice itself is quieter and no per-sample gain stage is needed. */
    [KRYPTON_INSTR_CYMBAL] = {
        KR55_ENGINE_CYMBAL,
        0u, 0u, 0u,
        120000u, 450000u,
        (int32_t)(((int64_t)4956 * KR55_Q30_ONE) / 10000),
        (int32_t)(((int64_t)1133 * KR55_Q30_ONE) / 10000), 800u,
        0,
        70000u, 700000u, Q30_PERCENT(50), Q30_PERCENT(47),
        180u, 3000u,
        (int32_t)(((int64_t)45000 * KR55_Q30_ONE) / 1000000), 2000000u,
        Q16_PERCENT(28), Q16_PERCENT(200),
        0, 0,
        3600u, 0u, 4800u,
        (int32_t)(((int64_t)1133 * KR55_Q16_ONE) / 10000), 0u, 150u,
        9000u, Q16_PERCENT(15), 0u,
          2000u, (int32_t)(((int64_t)2124 * KR55_Q16_ONE) / 1000000),
        1600u,
        (int32_t)(((int64_t)30000 * KR55_Q30_ONE) / 1000000), 120000u,
        160000u,
        1600u, 10000u, 1000u,
        (int32_t)(((int64_t)2832 * KR55_Q16_ONE) / 10000),
        .metal_body_nonlinear_gain_q16 = Q16_PERCENT(250),
        .metal_body_nonlinear_hp_hz = 2800u,
         .metal_body_nonlinear_lp_hz = 4500u,
         .metal_ting_slow_us = 450000u,
         .metal_diff_gain_q16 = Q16_PERCENT(110),
         .metal_diff_hp_hz = 5500u,
         .metal_diff_lp_hz = 7000u
    },
    /* The closed hat is the shared Ring1 bus through a ~10 kHz band-pass and a
     * two-speed envelope (15 ms and 45 ms with the slow stage at 50 %), the
     * circuit's initial "ting" over a softer body. The exponential's own tail
     * rings far past the sample, so the end gate closes near 73 ms and
     * releases over ~4.5 ms, giving a T20/T40 near 66/86 ms and a ~100 ms end
     * against the measured 62/94/106 ms. The gate time is a fit through the
     * same 0.4x helper. */
    [KRYPTON_INSTR_CLOSED_HAT] = {
        KR55_ENGINE_CLOSED_HAT,
        0u, 0u, 0u,
        37500u, 112500u, Q30_PERCENT(100), Q30_PERCENT(50), 500u,
        0,
        0u, 0u, 0, 0,
        0u, 0u,
        (int32_t)(((int64_t)95000 * KR55_Q30_ONE) / 1000000), 11000u,
        0, Q16_PERCENT(200),
        0, 0,
        10000u, 181u, 0u, 0, 0u
    },
    /* The open hat is one Ring1 element held open by the circuit's flip-flop.
     * The VCA stays at full gain for a ~120 ms plateau (the reference's
     * amplitude-modulated sustain), then `metal_slow` decays the tail with a
     * ~60 ms time constant; the end gate starts its release near 250 ms,
     * reproducing the measured accelerating fade. A 900 Hz high-pass ahead of
     * the 10 kHz band-pass removes the Ring1 difference products that would
     * otherwise leave a sub-800 Hz haze through the long plateau; the capture
     * has no such floor. A later closed-hat trigger cuts the tail through
     * `cut_gain_q30`. */
    [KRYPTON_INSTR_OPEN_HAT] = {
        KR55_ENGINE_OPEN_HAT,
        0u, 0u, 0u,
        150000u, 150000u, Q30_PERCENT(100), 0, 2000u,
        0,
        0u, 0u, 0, 0,
        0u, 0u,
        (int32_t)(((int64_t)114500 * KR55_Q30_ONE) / 1000000), 37500u,
        0, Q16_PERCENT(200),
        0, 0,
        10000u, 181u, 900u, 0, 120000u
    },
    /* The low conga: a 154 -> 131 Hz body over a 60 ms pitch sweep with one
     * ~45 ms decay stage (the two stages share a rate and carry 90 % / 10 %
     * so they sum to a single exponential, as the measured sample does). It
     * has no noise attack: the original 700 Hz-low-passed burst sat about
     * 50 dB under the body and was inaudible, so its gain is zero and the
     * engine (and the bus mask) skips the attack and its envelope entirely.
     * The trigger bleed it carried is below the body too. The noise envelope
     * and low-pass fields are zeroed: with no rattle gain the voice never
     * triggers or processes them, so setup leaves that path uninitialised. */
    [KRYPTON_INSTR_LOW_CONGA] = {
        KR55_ENGINE_CONGA,
        154u, 131u, 60000u,
        160000u, 160000u, Q30_PERCENT(90), Q30_PERCENT(10), 2000u,
        (int32_t)(((int64_t)7071 * KR55_Q16_ONE) / 10000),
        0u, 0u, 0, 0,
        0u, 0u,
        (int32_t)(((int64_t)5000 * KR55_Q30_ONE) / 1000000), 20000u,
        0, KR55_Q16_ONE
    },
    /* The high conga is calibrated to an Electric Druid high-conga capture:
     * the body sweeps 176 -> 166 Hz (172.5 -> 166.5 Hz by the harness
     * method) over a ~50 ms time constant. The one-shot's natural tail is
     * still audible at its end, so the shared end gate closes at 0.5 % with
     * a short release, bounding the voice at the captured ~281 ms (T20/T40
     * 108/231 ms). The capture also has a short, brighter attack click than
     * the low conga, so the high conga keeps a noise attack low-passed at
     * 5 kHz, carrying 24 %, with a 1 ms ramp; the low conga's inaudible
     * attack was removed. */
    [KRYPTON_INSTR_HIGH_CONGA] = {
        KR55_ENGINE_CONGA,
        176u, 166u, 50000u,
        128000u, 128000u, Q30_PERCENT(90), Q30_PERCENT(10), 1000u,
        Q16_PERCENT(100),
        2000u, 8000u, Q30_PERCENT(60), Q30_PERCENT(40),
        0u, 5000u,
        (int32_t)(((int64_t)5000 * KR55_Q30_ONE) / 1000000), 10000u,
        Q16_PERCENT(24), KR55_Q16_ONE
    },
    /* The bass tom is the tom-tom generator run lower: the same low-clipped
     * body, quadratic pitch bend and red-noise bed. The Concrete low-tom
     * capture matches the high tom's spectral shape at a ~0.65 frequency
     * scale, so the body sweeps 160 -> 121 Hz with a slower decay. The noise
     * bed keeps the tom-tom's general shape (same fast/slow envelope and
     * high-/low-pass corners) but a lower gain, so it stays a little quieter.
     * The 3.5x mix-placement trim is folded into the body scale and noise gain
     * at setup, so the fitted levels stay separate and no per-sample trim is
     * needed. */
    [KRYPTON_INSTR_BASS_TOM] = {
        .engine = KR55_ENGINE_TOM,
        .f_start_hz = 160u,
        .f_end_hz = 121u,
        .pitch_us = 80000u,
        .env_fast_us = 150000u,
        .env_slow_us = 150000u,
        .env_fast_amp_q30 = Q30_PERCENT(90),
        .env_slow_amp_q30 = Q30_PERCENT(10),
        .env_attack_us = 800u,
        .body_gain_q16 = Q16_PERCENT(100),
        .noise_fast_us = 30000u,
        .noise_slow_us = 450000u,
        .noise_fast_amp_q30 = Q30_PERCENT(85),
        .noise_slow_amp_q30 = Q30_PERCENT(15),
        .noise_hp_hz = 80u,
        .out_lp_hz = 350u,
        .gate_threshold_q30 =
            (int32_t)(((int64_t)3200 * KR55_Q30_ONE) / 1000000),
        .gate_release_us = 38000u,
        .rattle_gain_q16 = Q16_PERCENT(200),
        .trim_q16 = Q16_PERCENT(350),
        .shaper_drive_q16 = Q16_PERCENT(100),
        .shaper_scale_q16 = Q16_PERCENT(3),
        .pitch_bend_us = 150000u
    },
    /* The tom-tom is the same circuit and engine, calibrated to an Electric
     * Druid tom-tom capture. The capture is not a clean tone: its ~200 Hz
     * energy is a diffuse two-mode ring over a strong low bed, so the body
     * is run at a low 4 % clip scale. The bed is the shared red noise through
     * an 80 Hz high-pass and a 350 Hz low-pass (fast 30 ms / slow 450 ms,
     * 85/15 %), summed after the body clip. The end gate follows the louder
     * of body and noise, so the bed sets the ~726 ms audible end. The pitch
     * still reads 221 -> 196 Hz by the harness method, the reference's upper
     * mode, with the 2.5x mix-placement trim folded into the body scale and
     * noise gain at setup. */
    [KRYPTON_INSTR_TOM_TOM] = {
        KR55_ENGINE_TOM,
        230u, 184u, 80000u,
        190000u, 190000u, Q30_PERCENT(90), Q30_PERCENT(10), 800u,
        Q16_PERCENT(100),
        30000u, 450000u, Q30_PERCENT(85), Q30_PERCENT(15),
        80u, 350u,
        (int32_t)(((int64_t)3200 * KR55_Q30_ONE) / 1000000), 38000u,
        Q16_PERCENT(350), Q16_PERCENT(250),
        Q16_PERCENT(100), Q16_PERCENT(3),
        .pitch_bend_us = 105000u
    },
    /* The cowbell is the shared Ring2 bus shaped by a short two-stage
     * envelope and a release fade. The fit values below are the physical
     * stages mapped through the microsecond helper (0.4x): 50 -> ~20 ms fast,
     * 155 -> ~62 ms slow. The fast stage carries the peak and the slow stage
     * 40 % keeps the two-tone ring. The gate closes once the envelope falls
     * to 10 % of full scale, roughly 23 dB below the initial fast+slow sum,
     * which puts the fade after T20; the 85 ms release fit (~34 ms through
     * the helper) then supplies the measured T40 and the bounded tail. */
    [KRYPTON_INSTR_COWBELL] = {
        KR55_ENGINE_COWBELL,
        0u, 0u, 0u,
        50000u, 155000u, Q30_PERCENT(100), Q30_PERCENT(40), 2000u,
        0,
        0u, 0u, 0, 0,
        0u, 0u,
        Q30_PERCENT(10), 85000u,
        0, KR55_Q16_ONE
    },
    /* The rimshot is the KLM-199 bridged-T: a ~495 Hz, Q~5 resonator rung by
     * the trigger, its output current-driven (R136 100k) into the anti-parallel
     * diode pair D25/D26, then C80 (1 nF) into the light load at R137 (100k).
     * The clamp and its ~1.6 kHz output high-pass are what sharpen the ring
     * into the measured peak train: the harmonics and >2 kHz bursts fade
     * faster than the fundamental because the diodes stop conducting as the
     * ring decays. The body envelope decays with the resonator's ~3.2 ms ring
     * constant; the 0.8 ms forced-response attack is the trigger pulse driving
     * the bridged-T. There is no dry feed, no Ring1 bleed and no separate
     * click. */
    [KRYPTON_INSTR_RIMSHOT] = {
        KR55_ENGINE_RIMSHOT,
        495u, 495u, 0u,
        8500u, 8500u, Q30_PERCENT(90), Q30_PERCENT(10), 800u,
        0,
        0u, 0u, 0, 0,
        0u, 0u,
        0, 0u,
        0, Q16_PERCENT(141),
        Q16_PERCENT(350), Q16_PERCENT(150),
        .start_phase = 126761188u,
        .rim_rail_q16 = Q16_PERCENT(50),
        .rim_hp_hz = 1600u
    },
    /* The claves are a fixed 2450 Hz body with a very short decay and a mild
     * 3x clip for the measured ~3-4 % third harmonic. The end gate closes at
     * -20 dB and releases over ~2 ms, which is what turns the exponential
     * into the measured 8/10 ms T20/T40 and ~17 ms end. */
    [KRYPTON_INSTR_CLAVES] = {
        KR55_ENGINE_CLAVES,
        2450u, 2450u, 0u,
        8500u, 8500u, Q30_PERCENT(90), Q30_PERCENT(10), 500u,
        Q16_PERCENT(100),
        0u, 0u, 0, 0,
        0u, 0u,
        Q30_PERCENT(10), 5000u,
        0, KR55_Q16_ONE,
        Q16_PERCENT(300), Q16_PERCENT(10)
    }
};

/* Peak gains of the former high-pass/low-pass cascades that the cymbal's
 * squared-source bands used to run through. The replacement band-pass is
 * scaled to the same peak so the band weights stay calibrated. */
#define CYMBAL_BODY_BP_PEAK_Q16 47250
#define CYMBAL_DIFF_BP_PEAK_Q16 40530

/* A cymbal difference-tone band used to be a high-pass followed by a low-pass.
 * One band-pass centred on the midpoint of the two corners replaces the pair.
 * It is normalised to unity peak, then to the former cascade's peak gain, so
 * the post-filter band weights keep their meaning. */
static void cymbal_bandpass(struct kr55_biquad *filter,
                            uint32_t lo_hz, uint32_t hi_hz,
                            int32_t peak_q16, uint32_t sample_rate)
{
    uint32_t f0;
    uint32_t bw;
    uint32_t q88;

    if ((lo_hz == 0u) || (hi_hz <= lo_hz)) {
        return;
    }
    f0 = (lo_hz + hi_hz) / 2u;
    bw = hi_hz - lo_hz;
    q88 = (uint32_t)(((uint64_t)f0 * 256u) / (uint64_t)bw);
    if (q88 == 0u) {
        q88 = 1u;
    }
    kr55_biquad_set_bandpass(filter, f0, q88, sample_rate);
    kr55_biquad_scale(filter, (int32_t)(((uint64_t)KR55_Q16_ONE * 256u) /
                                        (uint64_t)q88));
    kr55_biquad_scale(filter, peak_q16);
}

/* Every envelope dispatches its per-sample work through a bound stage-count
 * specialization (see kr55_env2_set_times). Bind the two-stage default for
 * all of them up front so an envelope no engine reaches -- the low conga's
 * deliberately unprogrammed noise attack -- still processes as the harmless
 * zero of an idle envelope instead of jumping through an empty slot. */
static void kr55_voice_bind_envelopes(struct kr55_voice *voice)
{
    voice->body.env.process = kr55_env2_process_double;
    voice->noise_env.process = kr55_env2_process_double;
    voice->feed_env.process = kr55_env2_process_double;
    voice->cowbell_env.process = kr55_env2_process_double;
    voice->metal_fast.process = kr55_env2_process_double;
    voice->metal_slow.process = kr55_env2_process_double;
    voice->metal_strike.process = kr55_env2_process_double;
}

void kr55_voice_setup(struct kr55_voice *voice, krypton_instr instr,
                      uint32_t sample_rate)
{
    const struct kr55_voice_config *config;
    uint8_t engine;

    if (voice == 0) {
        return;
    }

    memset(voice, 0, sizeof(*voice));
    kr55_voice_bind_envelopes(voice);
    voice->instr = (uint8_t)instr;
    voice->group = (uint8_t)kr55_mixer_group_for_instr(instr);

    if (instr >= KRYPTON_INSTR_COUNT) {
        voice->engine = KR55_ENGINE_NONE;
        return;
    }

    config = &voice_config[instr];
    engine = config->engine;
    voice->engine = engine;
    voice->rattle_gain_q16 = config->rattle_gain_q16;
    voice->feed_gain_q16 = config->feed_gain_q16;
    voice->body_gain_q16 = (config->body_gain_q16 != 0) ? config->body_gain_q16
                                                        : KR55_Q16_ONE;
    voice->trim_q16 = (config->trim_q16 != 0) ? config->trim_q16
                                              : KR55_Q16_ONE;
    voice->shaper_drive_q16 = config->shaper_drive_q16;
    voice->shaper_scale_q16 = config->shaper_scale_q16;

    if (engine == KR55_ENGINE_NONE) {
        return;
    }

    /* Bind the process function once; `engine` never changes after setup. */
    switch (engine) {
    case KR55_ENGINE_KICK:
        voice->process = kr55_engine_kick_process;
        break;
    case KR55_ENGINE_SNARE:
        voice->process = kr55_engine_snare_process;
        break;
    case KR55_ENGINE_CYMBAL:
        voice->process = kr55_engine_cymbal_process;
        break;
    case KR55_ENGINE_CLOSED_HAT:
        voice->process = kr55_engine_closed_hat_process;
        break;
    case KR55_ENGINE_OPEN_HAT:
        voice->process = kr55_engine_open_hat_process;
        break;
    case KR55_ENGINE_CONGA:
        voice->process = kr55_engine_conga_process;
        break;
    case KR55_ENGINE_TOM:
        voice->process = kr55_engine_tom_process;
        break;
    case KR55_ENGINE_COWBELL:
        voice->process = kr55_engine_cowbell_process;
        break;
    case KR55_ENGINE_RIMSHOT:
        voice->process = kr55_engine_rimshot_process;
        break;
    case KR55_ENGINE_CLAVES:
        voice->process = kr55_engine_claves_process;
        break;
    default:
        break;
    }

    kr55_body_init(&voice->body,
                   config->f_start_hz, config->f_end_hz, config->pitch_us,
                    config->env_fast_us, config->env_slow_us,
                   config->env_fast_amp_q30, config->env_slow_amp_q30,
                   config->env_attack_us, sample_rate);
    kr55_body_set_start_phase(&voice->body, config->start_phase);
    kr55_body_set_bend(&voice->body, config->pitch_bend_us, sample_rate);

    switch (engine) {
    case KR55_ENGINE_CYMBAL:
        /* Three shaped paths on the shared bus: ting, short strike, and slow
         * body. The low-passed rectifier and end gates complete the voice. */
        kr55_env2_set_times(&voice->metal_fast,
                            config->env_fast_us, config->metal_ting_slow_us,
                            config->env_fast_amp_q30,
                            config->env_slow_amp_q30, sample_rate);
        kr55_env2_set_attack(&voice->metal_fast, config->env_ting_attack_us,
                             sample_rate);
        kr55_env2_set_times(&voice->metal_slow,
                            config->env_slow_us, config->env_slow_us,
                            KR55_Q30_ONE, 0, sample_rate);
        /* The body VCA's attack is the fit parameter that reproduces the
         * recorded difference-tone family's slow 100-200 ms rise. */
        kr55_env2_set_attack(&voice->metal_slow,
                              config->metal_slow_attack_us, sample_rate);
        kr55_env2_set_times(&voice->metal_strike,
                            config->metal_strike_decay_us,
                            config->metal_strike_decay_us,
                            KR55_Q30_ONE, 0, sample_rate);
        kr55_env2_set_attack(&voice->metal_strike,
                             config->metal_strike_attack_us, sample_rate);
        kr55_biquad_set_lowpass(&voice->metal_strike_lp,
                                config->metal_strike_lp_hz, sample_rate);
        voice->metal_strike_gain_q16 = config->metal_strike_gain_q16;
        /* The wash gate bounds the wash tail the way the recorded sample's
         * own end does; its threshold sits below the metallic gate's because
         * the wash level continues fading two hundred milliseconds longer. */
        kr55_end_gate_init(&voice->wash_gate, config->wash_gate_threshold_q30,
                           config->wash_gate_release_us, sample_rate);
        kr55_biquad_set_lowpass(&voice->metal_tone, config->metal_tone_hz,
                                sample_rate);
        kr55_biquad_set_highpass(&voice->metal_hp, config->metal_hp_hz,
                                 sample_rate);
        if (config->metal_body_hp_hz != 0u) {
            kr55_biquad_set_highpass(&voice->metal_body_hp,
                                     config->metal_body_hp_hz, sample_rate);
        }
        if (config->metal_body_air_hz != 0u) {
            kr55_biquad_set_highpass(&voice->metal_body_air,
                                     config->metal_body_air_hz, sample_rate);
        }
        voice->metal_body_hp_env_coef_q30 =
            kr55_one_pole_coef_us(config->metal_body_hp_us, sample_rate);
        voice->metal_body_air_gain_q16 = config->metal_body_air_gain_q16;
        kr55_biquad_scale(&voice->metal_body_air,
                          voice->metal_body_air_gain_q16);
        voice->metal_diff_gain_q16 = config->metal_diff_gain_q16;
        cymbal_bandpass(&voice->metal_diff_hp,
                        config->metal_diff_hp_hz, config->metal_diff_lp_hz,
                        CYMBAL_DIFF_BP_PEAK_Q16, sample_rate);
        kr55_biquad_scale(&voice->metal_diff_hp,
                          voice->metal_diff_gain_q16);
        voice->metal_body_nonlinear_gain_q16 =
            config->metal_body_nonlinear_gain_q16;
        cymbal_bandpass(&voice->metal_body_nonlinear_hp,
                        config->metal_body_nonlinear_hp_hz,
                        config->metal_body_nonlinear_lp_hz,
                        CYMBAL_BODY_BP_PEAK_Q16, sample_rate);
        kr55_biquad_scale(&voice->metal_body_nonlinear_hp,
                          voice->metal_body_nonlinear_gain_q16);
        kr55_biquad_set_lowpass(&voice->out_lp, config->out_lp_hz,
                                sample_rate);
        kr55_dc_block_init(&voice->rect_dc, 20u, sample_rate);
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        voice->metal_slow_gain_q16 = config->metal_slow_gain_q16;
        /* The cymbal's filters run before saturating adds, so folding the
         * trim into them would change its envelope. Fold it into the three
         * level constants applied after those adds instead. */
        if (voice->trim_q16 != KR55_Q16_ONE) {
            voice->metal_fast.fast_amp =
                (int32_t)(((int64_t)voice->metal_fast.fast_amp *
                            (int64_t)voice->trim_q16) >> 16);
            voice->metal_fast.slow_amp =
                (int32_t)(((int64_t)voice->metal_fast.slow_amp *
                           (int64_t)voice->trim_q16) >> 16);
            voice->metal_slow_gain_q16 =
                kr55_mul_q16(voice->metal_slow_gain_q16, voice->trim_q16);
            voice->metal_strike_gain_q16 =
                kr55_mul_q16(voice->metal_strike_gain_q16, voice->trim_q16);
            /* The scaled amplitudes must still satisfy the set_times bound
             * (sum within int32) that keeps the per-sample level add plain.
             * The cymbal's 49.56/11.33 % pair scaled by its 2.0 trim sums
             * to roughly 1.22, far inside the bound. */
            voice->trim_q16 = KR55_Q16_ONE;
        }
        kr55_biquad_scale(&voice->metal_body_hp, voice->metal_slow_gain_q16);
        kr55_biquad_scale(&voice->metal_body_nonlinear_hp,
                          voice->metal_slow_gain_q16);
        kr55_biquad_scale(&voice->metal_strike_lp,
                          voice->metal_strike_gain_q16);
        break;

    case KR55_ENGINE_CLOSED_HAT:
        kr55_env2_set_times(&voice->metal_fast,
                            config->env_fast_us, config->env_slow_us,
                            config->env_fast_amp_q30,
                            config->env_slow_amp_q30, sample_rate);
        kr55_env2_set_attack(&voice->metal_fast, config->env_attack_us,
                             sample_rate);
        kr55_biquad_set_bandpass(&voice->metal_tone, config->metal_tone_hz,
                                 config->metal_tone_q88, sample_rate);
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        /* Fold the voice trim into the band-pass feeding the VCA. */
        if (voice->trim_q16 != KR55_Q16_ONE) {
            kr55_biquad_scale(&voice->metal_tone, voice->trim_q16);
            voice->trim_q16 = KR55_Q16_ONE;
        }
        break;

    case KR55_ENGINE_OPEN_HAT:
        /* The decay envelope starts only after the hold plateau; the VCA gain
         * itself is a separate ramp. */
        kr55_env2_set_times(&voice->metal_slow,
                            config->env_slow_us, config->env_slow_us,
                            Q30_PERCENT(100), 0, sample_rate);
        kr55_env2_set_attack(&voice->metal_slow, 0u, sample_rate);
        kr55_biquad_set_bandpass(&voice->metal_tone, config->metal_tone_hz,
                                 config->metal_tone_q88, sample_rate);
        kr55_biquad_set_highpass(&voice->metal_hp, config->metal_hp_hz,
                                 sample_rate);
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        /* Fold the voice trim into the band-pass feeding the VCA. */
        if (voice->trim_q16 != KR55_Q16_ONE) {
            kr55_biquad_scale(&voice->metal_tone, voice->trim_q16);
            voice->trim_q16 = KR55_Q16_ONE;
        }
        voice->metal_hold_samples =
            (uint32_t)(((uint64_t)config->metal_hold_us * sample_rate) /
                       1000000u);
        voice->metal_attack_coef_q30 =
            kr55_one_pole_coef_us(config->env_attack_us, sample_rate);
        voice->cut_gain_q30 = KR55_Q30_ONE;
        voice->cut_coef_q30 = kr55_one_pole_coef_us(2000u, sample_rate);
        break;

    case KR55_ENGINE_KICK:
        /* Trigger feedthrough: a fast rise into the R3*C2 decay, summed at
         * the output as a short negative pulse (see the kick engine). */
        kr55_env2_set_times(&voice->feed_env, 1400u, 1400u, KR55_Q30_ONE, 0,
                            sample_rate);
        kr55_env2_set_attack(&voice->feed_env, 400u, sample_rate);
        break;

    case KR55_ENGINE_SNARE:
        kr55_env2_set_times(&voice->noise_env,
                            config->noise_fast_us, config->noise_slow_us,
                            config->noise_fast_amp_q30,
                            config->noise_slow_amp_q30,
                            sample_rate);
        kr55_env2_set_attack(&voice->noise_env, config->env_attack_us,
                             sample_rate);
        kr55_biquad_set_highpass(&voice->noise_hp, config->noise_hp_hz,
                                 sample_rate);
        kr55_one_pole_init(&voice->snare_lp, config->out_lp_hz, sample_rate);
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        break;

    case KR55_ENGINE_CONGA:
        /* A zero rattle gain (the low conga) means the noise attack is never
         * triggered or processed, so leave its envelope parameters and
         * low-pass unprogrammed rather than programming a dead path. The
         * setup helper above keeps its dispatch slot safe regardless. */
        if (voice->rattle_gain_q16 != 0) {
            kr55_env2_set_times(&voice->noise_env,
                                config->noise_fast_us, config->noise_slow_us,
                                config->noise_fast_amp_q30,
                                config->noise_slow_amp_q30,
                                sample_rate);
            kr55_env2_set_attack(&voice->noise_env, config->env_attack_us,
                                 sample_rate);
            kr55_biquad_set_lowpass(&voice->out_lp, config->out_lp_hz,
                                    sample_rate);
            kr55_biquad_scale(&voice->out_lp, voice->rattle_gain_q16);
        }
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        break;

    case KR55_ENGINE_TOM:
        /* Both toms' captured noise bed: the shared red noise through a
         * one-pole high-pass and a gentle low-pass biquad, over its own
         * fast-click/long-tail envelope. Both frequencies must be non-zero:
         * a zero-frequency DC blocker or biquad has a zero rate or zero
         * coefficients and silences the bed. A zero rattle gain disables the
         * whole path. */
        kr55_env2_set_times(&voice->noise_env,
                            config->noise_fast_us, config->noise_slow_us,
                            config->noise_fast_amp_q30,
                            config->noise_slow_amp_q30, sample_rate);
        kr55_env2_set_attack(&voice->noise_env, config->env_attack_us,
                             sample_rate);
        if (config->noise_hp_hz != 0u) {
            kr55_dc_block_init(&voice->tom_noise_hp, config->noise_hp_hz,
                               sample_rate);
        }
        if (config->out_lp_hz != 0u) {
            kr55_biquad_set_lowpass(&voice->out_lp, config->out_lp_hz,
                                    sample_rate);
        }
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        /* Fold the mix-placement trim into the two post-shaper linear gains
         * so it costs no per-sample multiply: the body scale multiplies the
         * whole clipped body and the rattle gain the noise bed, both after
         * their saturating stages. */
        if (voice->trim_q16 != KR55_Q16_ONE) {
            voice->shaper_scale_q16 = kr55_mul_q16(voice->shaper_scale_q16,
                                                   voice->trim_q16);
            voice->rattle_gain_q16 = kr55_mul_q16(voice->rattle_gain_q16,
                                                 voice->trim_q16);
            voice->trim_q16 = KR55_Q16_ONE;
        }
        break;

    case KR55_ENGINE_COWBELL:
        kr55_env2_set_times(&voice->cowbell_env,
                            config->env_fast_us, config->env_slow_us,
                            config->env_fast_amp_q30,
                            config->env_slow_amp_q30,
                            sample_rate);
        kr55_env2_set_attack(&voice->cowbell_env, config->env_attack_us,
                             sample_rate);
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        break;

    case KR55_ENGINE_RIMSHOT:
        /* The clamp rail is a fraction of full scale; the output high-pass
         * runs at the C80/R137 corner (the diodes-off 1.4-1.6 kHz). The
         * voice trim folds into the post-shaper scale like the toms', so the
         * shared process path carries no trim multiply; the fold rounds the
         * two-step product once, at most one LSB of Q31. */
        voice->rim_rail_q31 = (int32_t)((int64_t)config->rim_rail_q16 << 15);
        if (config->rim_hp_hz != 0u) {
            /* tau = 1/(2*pi*fc); 1e6/(2*pi) = 159155. */
            uint32_t tau_us = 159155u / config->rim_hp_hz;

            voice->rim_hp_coef = kr55_one_pole_coef_us(tau_us, sample_rate);
        } else {
            voice->rim_hp_coef = 0;
        }
        if (voice->trim_q16 != KR55_Q16_ONE) {
            voice->shaper_scale_q16 = kr55_mul_q16(voice->shaper_scale_q16,
                                                   voice->trim_q16);
            voice->trim_q16 = KR55_Q16_ONE;
        }
        break;

    case KR55_ENGINE_CLAVES:
        kr55_end_gate_init(&voice->gate, config->gate_threshold_q30,
                           config->gate_release_us, sample_rate);
        break;

    default:
        break;
    }
}

void kr55_voice_init_all(struct kr55_context_s *ctx)
{
    unsigned int i;

    if (ctx == 0) {
        return;
    }

    for (i = 0u; i < (unsigned int)KRYPTON_INSTR_COUNT; i++) {
        kr55_voice_setup(&ctx->voices[i], (krypton_instr)i,
                         ctx->sample_rate);
    }
}

void kr55_voice_trigger(struct kr55_voice *voice)
{
    if (voice == 0) {
        return;
    }

    voice->rendered = 0u;

    switch (voice->engine) {
    case KR55_ENGINE_KICK:
        voice->active = 1;
        kr55_engine_kick_trigger(voice);
        break;

    case KR55_ENGINE_SNARE:
        voice->active = 1;
        kr55_engine_snare_trigger(voice);
        break;

    case KR55_ENGINE_CYMBAL:
        voice->active = 1;
        kr55_engine_cymbal_trigger(voice);
        break;

    case KR55_ENGINE_CLOSED_HAT:
        voice->active = 1;
        kr55_engine_closed_hat_trigger(voice);
        break;

    case KR55_ENGINE_OPEN_HAT:
        voice->active = 1;
        kr55_engine_open_hat_trigger(voice);
        break;

    case KR55_ENGINE_CONGA:
        voice->active = 1;
        kr55_engine_conga_trigger(voice);
        break;

    case KR55_ENGINE_TOM:
        voice->active = 1;
        kr55_engine_tom_trigger(voice);
        break;

    case KR55_ENGINE_COWBELL:
        voice->active = 1;
        kr55_engine_cowbell_trigger(voice);
        break;

    case KR55_ENGINE_RIMSHOT:
        voice->active = 1;
        kr55_engine_rimshot_trigger(voice);
        break;

    case KR55_ENGINE_CLAVES:
        voice->active = 1;
        kr55_engine_claves_trigger(voice);
        break;

    default:
        break;
    }
}

void kr55_voice_cut_open_hat(struct kr55_voice *voice)
{
    if ((voice == 0) || (voice->engine != KR55_ENGINE_OPEN_HAT) ||
        (voice->active == 0)) {
        return;
    }

    /* Start the short release without touching the envelope states, so the
     * open hat fades out over ~2 ms instead of clicking off. */
    voice->cutting = 1;
    voice->cut_gain_q30 = KR55_Q30_ONE;
}

int32_t kr55_voice_process(struct kr55_voice *voice,
                           const struct kr55_bus_frame *bus)
{
    int32_t out;

    if (voice->active == 0) {
        return 0;
    }

    /* The pointer bound at setup keeps this per-voice, per-sample call from
     * paying the switch's load/range-check/jump-table on a tight CPU. */
    out = voice->process(voice, bus);

    voice->rendered = 1u;

    /* Every voice folds its fixed summing trim into its engines' constants at
     * setup, so no per-sample trim stage is left here. */
    return out;
}
