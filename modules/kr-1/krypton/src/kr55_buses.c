/*
 * kr55_buses.c - shared metallic and noise buses for the Krypton library.
 *
 * Ring1 follows the KR-55 service schematic (KLM-199 sheet): three pairs of
 * comparators - a high oscillator against a low oscillator - are XORed by a
 * 4070 and the three products are summed into the base of Q15, whose base
 * junction also mixes the pairs against each other. The simulation keeps the
 * same structure:
 *
 *   P_k    = square(a_k) * square(b_k)      (the 4070 XOR)
 *   bus    = sum_k w_k * P_k + q2 * 2 * sum_{i<j} P_i P_j
 *                          + noise * sum_k w_k * P_k
 *   ring1  = HP(bus, 100 Hz)
 *
 * The oscillator frequencies (nominal, Hz) are read from the schematic's
 * printed tuning: a = {8529, 9073, 13500} against b = {272, 633, 1458}. The
 * reference one-shot set was recorded on a unit whose trimmers sit about one
 * to four percent flat of nominal, so the table below carries the trimmed
 * values a = {8425, 8948, 13246} and b = {261, 628, 1413}, which place the
 * six XOR products exactly on the recorded grid.
 *
 * The comparator outputs are squares, so each pair product is the full XOR
 * comb (n*a +/- m*b) and the bus carries the dense inter-partial texture the
 * recorded one-shots show. The sheet also feeds the board's noise generator
 * through VR10 into one of the 4070 gates, so the noise is switched by the
 * pair products here as well; that is the broadband floor between the lines,
 * not a separate synth noise layer. The cross-pair products in the IM term
 * produce the difference frequencies between every pair of grid lines (the
 * mid range the ring-mod part of the sound lives in) and the sum frequencies
 * above them. The bus itself is not band-passed: the per-voice shaping (the
 * cymbal's ~4.8 kHz coupling, the hats' band-pass) happens in the voices.
 *
 * Ring2 stays the cowbell's two-oscillator XOR with a dry feed. The sheet
 * prints 731/3946 Hz; the recorded unit sits about two to three percent
 * flat, and the table carries the recorded values.
 *
 * The noise source remains a reverse-biased junction through two one-pole
 * sections. All of this runs once per sample and is shared by every voice.
 */

#include "kr55_internal.h"

/* One full sine/phase cycle is 2^28. */
#define PHASE_FULL (KR55_PHASE_MASK + 1u)

#define Q31_ONE_I64 ((int64_t)1 << 31)
#define Q30_ONE_I64 ((int64_t)KR55_Q30_ONE)

/* Ring1: the three (high, low) oscillator pairs of the KLM-199 sheet. The
 * values are the reference unit's trimmer settings (approximately 1 percent
 * to 4 percent flat of the nominal 8529/9073/13500 Hz and 272/633/1458 Hz
 * printed on the schematic). */
static const uint32_t ring1_a_hz[3] = { 8425u, 8948u, 13246u };
static const uint32_t ring1_b_hz[3] = { 261u, 628u, 1413u };

/* The 4070 inputs are comparator squares all trimmed to 50 %, so each pair
 * core is a half-cycle band-limited pulse and the pair product is their
 * XOR. The duty is a Q28 phase threshold. */
#define RING1_DUTY (PHASE_FULL / 2u)

/* The KLM-199 XOR inputs carry small capacitors (e.g. C202 2.2 nF) against
 * the comparator source resistance, a one-pole rolloff of the comparator
 * square before the XOR. Pair 3 is where it matters: its low oscillator's
 * ninth harmonic (9 x 1413 = 12717 Hz) sits a few hundred Hz under its
 * 13246 Hz partner, so the XOR product folds a strong difference line at
 * 529 Hz into the low Ring1 family. The corner is fitted (3.2 kHz is
 * ~22 kOhm with the 2.2 nF cap): it leaves the 1413 Hz fundamental at
 * -0.8 dB, suppresses the ninth harmonic by ~11.5 dB, and keeps the six
 * primary grid peaks within ~1 dB of the unfiltered bus. */
#define RING1_PAIR3_LP_HZ 3200u

/* Pair weights (Q30 of the normalized sum). Fitted to the recorded grid. */
static const int32_t ring1_w_q30[3] = {
    (int32_t)(((int64_t)2660 * KR55_Q30_ONE) / 10000),
    (int32_t)(((int64_t)2720 * KR55_Q30_ONE) / 10000),
    (int32_t)(((int64_t)4620 * KR55_Q30_ONE) / 10000)
};

/* Cross-pair intermodulation gain (Q30): q2 mixes the products of different
 * pairs into the bus, the Q15 base-junction term. The old junction-capacitance
 * derivative term was a fitting device for the sine pair approximation; with
 * the comparator squares the cross-product term alone sets the sum/difference
 * balance, so it is not used. */
#define RING1_Q2_Q30 ((int32_t)(((int64_t)45000 * KR55_Q30_ONE) / 100000))

/* Junction-capacitance weight: the derivative of the cross sum weights each
 * IM line by its own frequency, which is what lifts the recorded sum family
 * (f0+f1 = 16480 Hz, f0+f4 = 20520 Hz) above the difference family. */
#define RING1_KAPPA_Q30 ((int32_t)(((int64_t)40000 * KR55_Q30_ONE) / 100000))

/* Summing-junction headroom: the square pair products are full excursion
 * (+/-1) where the old sine products peaked well below it, so the bus is
 * scaled to unity before the 100 Hz high-pass. Level fit only. */
#define RING1_SCALE_Q30 ((int32_t)(((int64_t)50000 * KR55_Q30_ONE) / 100000))

/* Ring1 also mixes the noise generator into the 4070 network: the KLM-199
 * sheet feeds the noise through VR10 into one of the XOR gates, so the metallic
 * bus carries the noise that the recorded open hat and cymbal show as their
 * broadband floor. The level is the VR10 trim, fitted here; it is the same
 * generator the snare and congas use, not a separate synth noise layer. The
 * band-limited (6 kHz high-passed) white input keeps that floor above the
 * cymbal body band. */

/* Ring2: the cowbell pair, 716/3826 Hz on the recorded unit (nominal
 * 731/3946 Hz), mixed dry with its XOR. The fitted dry1/dry2/XOR weights are
 * halved (the /200 denominators) for the cowbell's default -6 dB level; the
 * gain lives here in generation, not in a per-sample output trim. */
static const uint32_t ring2_hz[2] = { 716u, 3826u };

static const uint32_t ring2_duty_pct[2] = { 45u, 43u };

#define RING2_DRY1 ((int32_t)(((int64_t)22 * Q30_ONE_I64) / 200))
#define RING2_DRY2 ((int32_t)(((int64_t)25 * Q30_ONE_I64) / 200))
#define RING2_XOR  ((int32_t)(((int64_t)27 * Q30_ONE_I64) / 200))

/* The base junction's IM branch runs at twice the rate; the antialias pair
 * below is designed for that doubled rate so its corner stays at the
 * capture chain's ~20.5 kHz. */
static void kr55_buses_im_lp_init(struct kr55_buses *buses,
                                  uint32_t sample_rate)
{
    kr55_biquad_set_lowpass(&buses->ring1_im_lp1, 20500u, sample_rate * 2u);
    kr55_biquad_set_lowpass(&buses->ring1_im_lp2, 20500u, sample_rate * 2u);
    buses->ring1_im_prev = 0;
}

/* High-precision reciprocal of a phase step: floor(2^63 / dt). PolyBLEP
 * needs floor(t * 2^31 / dt) at every edge; the reciprocal replaces the
 * per-edge division with a multiply and one correction step. */
static uint64_t phase_recip(uint32_t dt)
{
    if (dt == 0u) {
        return 0u;
    }

    return ((uint64_t)1u << 63) / dt;
}

/* Exact floor(t * 2^31 / dt) from the reciprocal. The truncated reciprocal
 * can undercount, so a single scaled-remainder compare restores the exact
 * quotient. */
static inline int64_t phase_quotient(uint32_t t, uint32_t dt, uint64_t rcp)
{
    int64_t q = (int64_t)(((uint64_t)t * rcp) >> 32);
    int64_t rem = ((int64_t)t << 31) - q * (int64_t)dt;

    return q + (rem >= (int64_t)dt);
}

/* One band-limited pulse for Ring2's square oscillators (PolyBLEP). */
static inline int32_t polyblep(uint32_t t, uint32_t dt, uint64_t rcp)
{
    if (dt == 0u) {
        return 0;
    }

    if (t < dt) {
        int64_t u = phase_quotient(t, dt, rcp);         /* 0 .. 2^31 */
        int64_t u2 = (u * u) >> 31;

        return (int32_t)(2 * u - u2 - Q31_ONE_I64);
    }

    if (t > PHASE_FULL - dt) {
        uint32_t d = PHASE_FULL - t;
        int64_t u = -phase_quotient(d, dt, rcp);        /* -2^31 .. 0 */
        int64_t u2 = (u * u) >> 31;

        return (int32_t)(u2 + 2 * u + Q31_ONE_I64);
    }

    return 0;
}

/* Stateless PolyBLEP pulse at a Q28 phase, used by the Ring1 comparator
 * pairs and the Ring2 oscillators. `inc` is the phase step of the domain the
 * sample is taken in, so the edge correction is the right width at both the
 * output and 2x rates. This is the slow path: the caller normally reaches it
 * only through pulse_square_fast(). */
static int32_t pulse_square(uint32_t phase, uint32_t inc,
                            uint64_t inc_rcp, uint32_t duty)
{
    uint32_t fall;
    int64_t value = (phase < duty) ? Q31_ONE_I64 : -Q31_ONE_I64;

    value += polyblep(phase, inc, inc_rcp);
    fall = (phase + (PHASE_FULL - duty)) & KR55_PHASE_MASK;
    value -= polyblep(fall, inc, inc_rcp);

    return kr55_sat_i64_to_i32(value);
}

/* The hot entry point for the PolyBLEP pulses. Outside both edge windows the
 * two corrections are exactly zero and the saturated value sits on a rail
 * (INT32_MAX / INT32_MIN), so the common case is four compares and a rail,
 * with no call into the int64 correction machinery. `dt == 0` also lands on
 * the rails here, matching the zero-correction guard in polyblep(). */
static inline int32_t pulse_square_fast(uint32_t phase, uint32_t inc,
                                        uint64_t inc_rcp, uint32_t duty)
{
    uint32_t fall;

    if ((phase >= inc) && (phase <= PHASE_FULL - inc)) {
        fall = (phase + (PHASE_FULL - duty)) & KR55_PHASE_MASK;

        if ((fall >= inc) && (fall <= PHASE_FULL - inc)) {
            return (phase < duty) ? INT32_MAX : INT32_MIN;
        }
    }

    return pulse_square(phase, inc, inc_rcp, duty);
}

/* Ring2's pulse step: advance the oscillator and take the sample through the
 * gated fast path above, so the common case stays four compares and a rail
 * without a second copy of the gate. The phase update is independent of the
 * correction, which never touches the struct. */
static int32_t pulse_next(struct kr55_pulse *pulse)
{
    uint32_t phase = pulse->osc.phase;
    uint32_t inc = pulse->osc.inc;

    pulse->osc.phase = (phase + inc) & KR55_PHASE_MASK;

    return pulse_square_fast(phase, inc, pulse->inc_rcp, pulse->duty);
}

/* One-pole coefficient in Q30 for a corner at `corner_hz` in a domain
 * running at `rate_hz`: 1 - exp(-2*pi*corner/rate), from the truncated
 * series x - x^2/2 + x^3/6 with x in Q30 (no libm in the library). */
static int32_t one_pole_coef_q30(uint32_t corner_hz, uint32_t rate_hz)
{
    const int64_t two_pi_q30 = 6746518852LL; /* round(2*pi * 2^30) */
    int64_t x = (two_pi_q30 * (int64_t)corner_hz) / (int64_t)rate_hz;
    int64_t x2 = (x * x) >> 30;
    int64_t x3 = (x2 * x) >> 30;

    return (int32_t)(x - x2 / 2 + x3 / 6);
}

/* The pair products of one output sample's two 2x subsamples. The oversampled
 * phases live in a 2^29-unit accumulator (a 2x finer grid), so the two
 * 2x-domain samples of one output period sit at p29 and p29 + inc, and each
 * Q28 lookup is the accumulator shifted right by one. The cross-pair products
 * computed here can be filtered before they alias.
 *
 * Both subsamples are taken in one pass so the per-k coefficient, reciprocal
 * and increment loads are shared. `both` selects the second subsample; the
 * init seeding takes only the first. The pair-3 low-pass runs at the 2x rate,
 * so it is advanced once per subsample, in the same order the former two-pass
 * loop used.
 *
 * Inline with a constant `both`: the render path always takes both
 * subsamples, so its copy folds the second-subsample tests away instead of
 * branching on them per pair, per sample. */
static inline void ring1_pair2(struct kr55_buses *buses, int32_t p[3],
                               int32_t p2[3], int both)
{
    unsigned int k;

    for (k = 0u; k < 3u; k++) {
        uint32_t inc_a = buses->ring1_a[k].inc;
        uint32_t inc_b = buses->ring1_b[k].inc;
        uint32_t pa0 = (buses->ring1_p29_a[k] >> 1) & KR55_PHASE_MASK;
        uint32_t pb0 = (buses->ring1_p29_b[k] >> 1) & KR55_PHASE_MASK;
        int32_t sa0 = pulse_square_fast(pa0, inc_a, buses->ring1_a_rcp[k],
                                        RING1_DUTY);
        int32_t sb0 = pulse_square_fast(pb0, inc_b, buses->ring1_b_rcp[k],
                                        RING1_DUTY);
        int32_t sa1 = 0;
        int32_t sb1 = 0;

        if (both != 0) {
            uint32_t pa1 = ((buses->ring1_p29_a[k] + inc_a) >> 1)
                           & KR55_PHASE_MASK;
            uint32_t pb1 = ((buses->ring1_p29_b[k] + inc_b) >> 1)
                           & KR55_PHASE_MASK;

            sa1 = pulse_square_fast(pa1, (inc_a + 1u) >> 1,
                                    buses->ring1_a_rcp_half[k], RING1_DUTY);
            sb1 = pulse_square_fast(pb1, (inc_b + 1u) >> 1,
                                    buses->ring1_b_rcp_half[k], RING1_DUTY);
        }

        if (k == 2u) {
            int32_t lp = buses->ring1_pair3_lp;
            int64_t d = (int64_t)sb0 - (int64_t)lp;

            lp = (int32_t)((int64_t)lp
                + ((d * (int64_t)buses->ring1_pair3_lp_k) >> 30));
            sb0 = lp;
            if (both != 0) {
                d = (int64_t)sb1 - (int64_t)lp;
                lp = (int32_t)((int64_t)lp
                    + ((d * (int64_t)buses->ring1_pair3_lp_k) >> 30));
                sb1 = lp;
            }
            buses->ring1_pair3_lp = lp;
        }

        p[k] = kr55_mul_q31_sat(sa0, sb0);
        if (both != 0) {
            p2[k] = kr55_mul_q31_sat(sa1, sb1);
        }
    }
}

/* The three cross-pair products, the Q15 base junction's input.
 *
 * The products accumulate with 32-bit wrapping: the int32 terms have always
 * been summed in int arithmetic (signed overflow, which wraps on every
 * supported toolchain), and the accumulation overflows whenever two products
 * land near full scale together. That wrapped result is what every shipped
 * render carries and what the junction constants were fitted against, so the
 * sum is taken as unsigned modular arithmetic, where the wrap is defined and
 * bit-identical, and the final narrowing truncates to the low 32 bits
 * (implementation-defined on the compilers used). */
static int32_t ring1_cross(const int32_t p[3])
{
    uint32_t acc = (uint32_t)kr55_mul_q31_sat(p[0], p[1])
                 + (uint32_t)kr55_mul_q31_sat(p[0], p[2]);

    acc += (uint32_t)kr55_mul_q31_sat(p[1], p[2]);

    return (int32_t)acc;
}

static int32_t ring1_sample(struct kr55_buses *buses, int32_t white)
{
    int32_t p[3];
    int32_t p2[3];
    int64_t sum;
    int32_t cross0;
    int32_t cross1;
    int32_t im;
    int32_t im_prev;
    int32_t fil0;
    int32_t fil1;
    unsigned int k;

    /* Advance the oversampled accumulators to this output sample's phases,
     * then take the two 2x subsamples. The pair products of the first
     * subsample are also next sample's weighted-sum input, so they are cached
     * in ring1_prev instead of being re-evaluated for the sum. This keeps the
     * output-domain weighted sum one sample behind the cross products exactly
     * as the pre-advance core evaluation did, while still evaluating each
     * subsample once. */
    for (k = 0u; k < 3u; k++) {
        buses->ring1_p29_a[k] = (buses->ring1_p29_a[k]
                                 + 2u * buses->ring1_a[k].inc) & 0x1FFFFFFFu;
        buses->ring1_p29_b[k] = (buses->ring1_p29_b[k]
                                 + 2u * buses->ring1_b[k].inc) & 0x1FFFFFFFu;
    }
    ring1_pair2(buses, p, p2, 1);

    /* Weighted pair sum, from the pair products cached last sample. The
     * weights top out at 0.462 in Q30 and the pair products are Q31, so the
     * shifted product stays inside int32_t and the unsaturating multiply is
     * exact here (the clamp could never fire). */
    sum = 0;
    for (k = 0u; k < 3u; k++) {
        sum += kr55_mul_q30_q31_unsat(ring1_w_q30[k], buses->ring1_prev[k]);
        buses->ring1_prev[k] = p[k];
    }

    /* Cross-pair intermodulation, computed at twice the sample rate so the
     * product's sum frequencies above the capture-chain corner are filtered
     * out instead of aliasing into the render. The two subsamples pass the
     * antialias pair (designed for the doubled rate); the decimated result
     * is what the base junction mixes into the bus. */
    cross0 = ring1_cross(p);
    cross1 = ring1_cross(p2);

    /* The pair products wrap in 32 bits by design, and the antialias pair is
     * fed the pre-halved value, so the shifted wrap always fits int32
     * exactly: no saturating cast is reachable and none is needed. */
    fil0 = cross0 >> 1;
    fil0 = kr55_biquad_process(&buses->ring1_im_lp1, fil0);
    fil0 = kr55_biquad_process(&buses->ring1_im_lp2, fil0);
    fil1 = cross1 >> 1;
    fil1 = kr55_biquad_process(&buses->ring1_im_lp1, fil1);
    fil1 = kr55_biquad_process(&buses->ring1_im_lp2, fil1);

    /* Mean of the two subsamples, held in 32 bits: (a & b) + ((a ^ b) >> 1)
     * is exactly floor((a + b) / 2) under the arithmetic shift the suite
     * builds with, and cannot overflow, which the plain sum of two near-rail
     * samples could. The halved sum itself always fits int32. */
    im = (fil0 & fil1) + ((fil0 ^ fil1) >> 1);
    im_prev = buses->ring1_im_prev;
    buses->ring1_im_prev = im;

    sum += ((int64_t)RING1_Q2_Q30 * im) >> 30;
    sum += ((int64_t)RING1_KAPPA_Q30 * ((int64_t)im - im_prev)) >> 30;

    /* The noise generator enters the 4070 network as one XOR input (via VR10
     * on the KLM-199 sheet), so it rides on the metallic lines as sidebands
     * rather than sitting at baseband. The band-limited white input keeps the
     * sideband floor around the lines without flooding the sub-6 kHz band:
     * the cymbal body and the recording tail live there, and a raw low-passed
     * (red) copy of the generator injected at baseband reads as a sub-5 kHz
     * haze the reference one-shot does not have. */
    {
        int32_t nzw = kr55_biquad_process(&buses->ring1_noise_hp, white);

        sum += ((int64_t)(((int64_t)32000 * KR55_Q30_ONE) / 100000)) * nzw
            >> 30;
    }

    return kr55_sat_i64_to_i32(((int64_t)RING1_SCALE_Q30 * sum) >> 30);
}

static int32_t ring2_sample(struct kr55_buses *buses)
{
    int32_t p1 = pulse_next(&buses->ring2_osc[0]);
    int32_t p2 = pulse_next(&buses->ring2_osc[1]);
    int32_t product = kr55_mul_q31_sat(p1, p2);

    /* The weights sum to 74/200 of the pulse rails, so each term stays far
     * inside int32_t and neither the terms nor the running sum can leave
     * it: the unsaturating multiplies are exact and the clamp could never
     * fire. */
    return kr55_mul_q30_q31_unsat(RING2_DRY1, p1)
         + kr55_mul_q30_q31_unsat(RING2_DRY2, p2)
         + kr55_mul_q30_q31_unsat(RING2_XOR, product);
}

static void noise_sample(struct kr55_buses *buses, struct kr55_bus_frame *frame,
                         int need_filtered)
{
    uint32_t word = kr55_prng_next(&buses->noise_state);
    int32_t x = (int32_t)word;

    frame->noise_raw = x;

    if (!need_filtered) {
        frame->noise = 0;
        return;
    }

    buses->noise_y1 = (int32_t)((int64_t)buses->noise_y1
        + (((int64_t)x - (int64_t)buses->noise_y1) >> 1));
    buses->noise_y2 = (int32_t)((int64_t)buses->noise_y2
        + (((int64_t)buses->noise_y1 - (int64_t)buses->noise_y2) >> 1));

    frame->noise = buses->noise_y2;
}

#ifdef KRYPTON_RENDER_RING1_BUS
/* One second of the finished Ring1 bus (oscillator mix, intermodulation and
 * output high-pass) plus a short tail used for a loop crossfade. The buffer
 * is file-scope to keep it out of the per-context arena for the experiment; a
 * production version would carve it from the context's memory. It is filled
 * once from kr55_buses_init(). */
#define KR55_RENDER_RING1_MAX 51200u
static int16_t ring1_prerender[KR55_RENDER_RING1_MAX];

static void ring1_prerender_fill(struct kr55_buses *buses, uint32_t sample_rate)
{
    struct kr55_bus_frame frame;
    uint32_t n = sample_rate;          /* one second */
    uint32_t f = sample_rate / 20u;    /* 50 ms loop crossfade */
    uint32_t warm = sample_rate / 4u;  /* let the filters settle */
    uint32_t total;
    uint32_t i;
    uint32_t state = buses->noise_state;
    int32_t y1 = buses->noise_y1;
    int32_t y2 = buses->noise_y2;

    if (n > KR55_RENDER_RING1_MAX) {
        n = KR55_RENDER_RING1_MAX;
    }
    if (f > n / 4u) {
        f = n / 4u;
    }
    if (n + f > KR55_RENDER_RING1_MAX) {
        n = KR55_RENDER_RING1_MAX - f;
    }
    total = n + f;

    for (i = 0u; i < warm + total; i++) {
        int32_t value;

        noise_sample(buses, &frame, 0);
        value = kr55_biquad_process(&buses->ring1_hp,
                                    ring1_sample(buses, frame.noise_raw));
        if (i >= warm) {
            ring1_prerender[i - warm] = (int16_t)(value >> 16);
        }
    }

    /* Blend the continuation after the end into the head, so sample n-1
     * flows into sample 0 instead of jumping. */
    for (i = 0u; i < f; i++) {
        int32_t tail = ring1_prerender[n + i];
        int32_t head = ring1_prerender[i];

        ring1_prerender[i] =
            (int16_t)((tail * (int32_t)(f - i) + head * (int32_t)i)
                      / (int32_t)f);
    }

    buses->ring1_prerender_len = n;
    buses->ring1_prerender_pos = 0u;

    /* The fill consumed noise words and filter state; restore the live
     * generators so the non-ring buses stay identical to the normal path. */
    buses->noise_state = state;
    buses->noise_y1 = y1;
    buses->noise_y2 = y2;
}
#endif

static uint32_t duty_from_percent(uint32_t percent)
{
    return (uint32_t)(((uint64_t)percent * (uint64_t)PHASE_FULL) / 100u);
}

void kr55_buses_init(struct kr55_buses *buses, uint32_t sample_rate)
{
    unsigned int i;

    for (i = 0u; i < 3u; i++) {
        uint32_t inc_a_half;
        uint32_t inc_b_half;

        kr55_osc_set_freq(&buses->ring1_a[i], ring1_a_hz[i], sample_rate);
        kr55_osc_set_freq(&buses->ring1_b[i], ring1_b_hz[i], sample_rate);
        inc_a_half = (buses->ring1_a[i].inc + 1u) >> 1;
        inc_b_half = (buses->ring1_b[i].inc + 1u) >> 1;
        buses->ring1_a_rcp[i] = phase_recip(buses->ring1_a[i].inc);
        buses->ring1_a_rcp_half[i] = phase_recip(inc_a_half);
        buses->ring1_b_rcp[i] = phase_recip(buses->ring1_b[i].inc);
        buses->ring1_b_rcp_half[i] = phase_recip(inc_b_half);
        buses->ring1_p29_a[i] = (uint32_t)(0x1234567u * (i + 1u)) * 2u
            & 0x1FFFFFFFu;
        buses->ring1_p29_b[i] = (uint32_t)(0x2468ACFu * (i + 1u)) * 2u
            & 0x1FFFFFFFu;
    }

    /* Pair 3's low-comparator rolloff runs in the 2x subsample domain. */
    buses->ring1_pair3_lp_k = one_pole_coef_q30(RING1_PAIR3_LP_HZ,
                                                sample_rate * 2u);
    buses->ring1_pair3_lp = 0;

    /* Seed the cached pair products with the initial output-domain phases so
     * the first ring1_sample's weighted sum sees the sample it would have
     * computed before advancing. Only the first subsample feeds the seed. */
    {
        int32_t unused[3];

        ring1_pair2(buses, buses->ring1_prev, unused, 0);
    }

    for (i = 0u; i < 2u; i++) {
        kr55_osc_set_freq(&buses->ring2_osc[i].osc, ring2_hz[i], sample_rate);
        buses->ring2_osc[i].duty = duty_from_percent(ring2_duty_pct[i]);
        buses->ring2_osc[i].inc_rcp = phase_recip(buses->ring2_osc[i].osc.inc);
        buses->ring2_osc[i].osc.phase =
            (uint32_t)(0x2468ACFu * (i + 1u)) & KR55_PHASE_MASK;
    }

    kr55_biquad_set_highpass(&buses->ring1_hp, 100u, sample_rate);
    kr55_biquad_set_highpass(&buses->ring1_noise_hp, 6000u, sample_rate);
    kr55_buses_im_lp_init(buses, sample_rate);
    kr55_biquad_set_highpass(&buses->ring2_hp, 250u, sample_rate);

    buses->noise_state = 0x9E3779B9u;
    buses->noise_y1 = 0;
    buses->noise_y2 = 0;

#ifdef KRYPTON_RENDER_RING1_BUS
    ring1_prerender_fill(buses, sample_rate);
#endif
}

void kr55_buses_process_mask(struct kr55_buses *buses,
                             struct kr55_bus_frame *frame,
                             unsigned int need)
{
    int need_ring1 = (need & KR55_BUS_NEED_RING1) != 0u;
    int need_ring2 = (need & KR55_BUS_NEED_RING2) != 0u;
    int need_filtered = (need & KR55_BUS_NEED_NOISE) != 0u;
#ifdef KRYPTON_RENDER_RING1_BUS
    /* Ring1 is read from its pre-rendered buffer, so the live generator is
     * only needed when another consumer asks for noise. */
    int need_noise = need_filtered ||
        ((need & KR55_BUS_NEED_NOISE_RAW) != 0u);
#else
    /* Ring1 switches the white source into its 4070 network and the red noise
     * is derived from the same word, so the generator must run for either. */
    int need_noise = need_ring1 || need_filtered ||
        ((need & KR55_BUS_NEED_NOISE_RAW) != 0u);
#endif

    if (need_noise) {
        noise_sample(buses, frame, need_filtered);
    } else {
        frame->noise_raw = 0;
        frame->noise = 0;
    }

    if (need_ring1) {
#ifdef KRYPTON_RENDER_RING1_BUS
        frame->ring1 =
            (int32_t)ring1_prerender[buses->ring1_prerender_pos] * 65536;
        buses->ring1_prerender_pos++;
        if (buses->ring1_prerender_pos >= buses->ring1_prerender_len) {
            buses->ring1_prerender_pos = 0u;
        }
#else
        frame->ring1 = kr55_biquad_process(&buses->ring1_hp,
                                           ring1_sample(buses,
                                                        frame->noise_raw));
#endif
    } else {
        frame->ring1 = 0;
    }

    if (need_ring2) {
        frame->ring2 = kr55_biquad_process(&buses->ring2_hp,
                                           ring2_sample(buses));
    } else {
        frame->ring2 = 0;
    }
}

void kr55_buses_process(struct kr55_buses *buses, struct kr55_bus_frame *frame)
{
    kr55_buses_process_mask(buses, frame, KR55_BUS_NEED_ALL);
}
