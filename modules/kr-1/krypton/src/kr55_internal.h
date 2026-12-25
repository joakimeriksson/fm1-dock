/*
 * kr55_internal.h - internal structures and declarations of the Krypton
 * library.
 *
 * Nothing in this file is public: the host sees only include/krypton.h. The
 * test harness may include this header for white-box checks.
 *
 * The shared DSP layer uses the kr55_ prefix so this library can be linked
 * alongside other fixed-point DSP code without a symbol collision.
 */

#ifndef KR55_INTERNAL_H
#define KR55_INTERNAL_H

#include <stdint.h>

#include "krypton.h"
#include "kr55_fixed.h"

/* The send reverb is optional. Define KRYPTON_FX_REVERB when building the
 * library to compile the send bus and its delay memory. Without it the bus
 * is bypassed at compile time: no delay memory is allocated and the render
 * loop carries no reverb code. The control API stays available in either
 * build, so a host needs no conditional compilation.
 *
 * The Makefile defines KRYPTON_FX_REVERB by default; remove that definition
 * from the Makefile to build the plain dry library. */
#if defined(KRYPTON_FX_REVERB)
#define KR55_FX_REVERB 1
#else
#define KR55_FX_REVERB 0
#endif

/* The open-hat priority arbitration is optional for the same reason. Define
 * KRYPTON_OPEN_HAT_PRIORITY when building for a size-constrained target: a
 * same-frame open/closed hat pair then renders the open hat only, one voice
 * instead of two, for the intro and fill steps that decode both hats. The
 * arbitration is frame-exact and order independent, the sequential
 * closed-hat reset of a ringing open tail keeps working, and the default
 * build keeps the hardware's both-hats accent. Pass the flag in CFLAGS. */
#if defined(KRYPTON_OPEN_HAT_PRIORITY)
#define KR55_OPEN_HAT_PRIORITY 1
#else
#define KR55_OPEN_HAT_PRIORITY 0
#endif

/* Number of comb and allpass lines in each channel of the reverb. */
#define KR55_REVERB_COMBS 8
#define KR55_REVERB_ALLPASSES 4

/* Fixed reverb parameters, in Q16 units (1.0 is KR55_Q16_ONE).
 *
 * They are compile-time values, not run-time controls: the defaults give a
 * comb scale of about 1.20x, a wet return of 50%, 10% damping and 70% width.
 * Override any of them with -D at build time to retune the reverb. */
#ifndef KR55_FX_ROOM_SIZE_Q16
#define KR55_FX_ROOM_SIZE_Q16 28088 /* 0.4286, comb scale ~1.20x */
#endif
#ifndef KR55_FX_LEVEL_Q16
#define KR55_FX_LEVEL_Q16 32768 /* 0.50 */
#endif
#ifndef KR55_FX_DAMPING_Q16
#define KR55_FX_DAMPING_Q16 6554 /* 0.10 */
#endif
#ifndef KR55_FX_WIDTH_Q16
#define KR55_FX_WIDTH_Q16 45875 /* 0.70 */
#endif

struct kr55_sequencer;

/* Full sine period, one entry per sample of a 1024-step cycle. The
 * oscillator and the filter coefficient setup interpolate between entries. */
#define KR55_SINE_TABLE_SIZE 1024

/* First quadrant including both endpoints: the zero crossing at index 0 and
 * the peak at index 256. The other quadrants are mirrored and negated. */
#define KR55_SINE_QUAD_SIZE 257

/* Number of points in the soft-clip transfer table (the full [-1, 1] domain). */
#define KR55_SOFTCLIP_TABLE_SIZE 256

/* Only the non-negative half is stored; the curve is odd and the lookup uses
 * the magnitude, so the negative mirror and entry 127 are rebuilt. */
#define KR55_SOFTCLIP_HALF_SIZE (KR55_SOFTCLIP_TABLE_SIZE / 2)

/* 28-bit phase accumulator: one full sine cycle is 2^28. */
#define KR55_PHASE_MASK 0x0FFFFFFFu

/* First quadrant of the sine, Q15, for i = 0..256. This is the only sine data
 * in the image, and it is shared by every context and voice. */
extern const int16_t kr55_sine_quad1[KR55_SINE_QUAD_SIZE];

/* The full 1024-entry period, allocated with one extra slot (and rebuilt from
 * kr55_sine_quad1) the first time a context is created. The extra slot
 * mirrors entry 0 so an interpolating lookup can read index + 1 without a
 * wrap mask. NULL until then (and if that allocation fails, in which case
 * lookups fall back to the quadrant, which is bit-exact with the full table).
 * The pointer is published only after the table is complete. */
extern int16_t *kr55_sine;

/* Allocate and rebuild the full sine period. Idempotent. */
void kr55_sine_init(void);

/* Q15 sine at a whole table index, using the rebuilt table when available and
 * the flash-resident quadrant otherwise. */
static inline int16_t kr55_sine_at(uint32_t index)
{
    index &= 0x3FFu;

    if (kr55_sine != 0) {
        return kr55_sine[index];
    }
    if (index <= 256u) {
        return kr55_sine_quad1[index];
    }
    if (index <= 511u) {
        return kr55_sine_quad1[512u - index];
    }
    if (index <= 767u) {
        return (int16_t)-kr55_sine_quad1[index - 512u];
    }
    return (int16_t)-kr55_sine_quad1[1024u - index];
}

/* Q15 sine of a 28-bit phase, linearly interpolated between entries. */
int16_t kr55_sine_interp(uint32_t phase);

/* Soft-clip curve over [-3, 3], indexed through u = x/3 in [-1, 1]. The
 * stored value is softclip(3u) / 10 in Q31; the engine multiplies by 10 after
 * the lookup to recover the +/-10 saturation range. Q31 would overflow at 10,
 * so the caller accumulates in int64_t. Only entries 128..255 are stored;
 * see kr55_tables.c. The table is built at library start. */
extern int32_t kr55_softclip_half[KR55_SOFTCLIP_HALF_SIZE];

/* Build the soft-clip table. Idempotent. Must run before the first
 * kr55_softclip_q31() call; kr55_init() does it, and before then the table
 * reads as all zeros. */
void kr55_softclip_init(void);

/* Sine-table phase increment for a frequency in Hz. */
struct kr55_osc {
    uint32_t phase;         /* 28-bit accumulator */
    uint32_t inc;
};

void kr55_osc_set_freq(struct kr55_osc *osc, uint32_t freq_hz,
                       uint32_t sample_rate);
int32_t kr55_sine_sample(const struct kr55_osc *osc);

int32_t kr55_env_coef_us(uint32_t time_us, uint32_t sample_rate);

/* Q30 one-pole coefficient for a true time constant: coef = 1 - exp(-1/(tau*fs)).
 * The envelope helper above maps the KR-55's two-speed RC network (its microseconds
 * are fit parameters), while a pitch sweep needs a literal exponential time
 * constant. For a large tau*fs the first-order form 1/(tau*fs)
 * differs from 1 - exp(...) by well under a cent over the voice lengths. */
int32_t kr55_one_pole_coef_us(uint32_t tau_us, uint32_t sample_rate);

/* Two-stage exponential envelope: the sum of a fast and a slow one-pole decay,
 * each started at full scale when the voice is triggered, with a short
 * one-pole attack ramp on the output:
 *
 *     env(t) = (Af * exp(-t / tau_f) + As * exp(-t / tau_s)) * attack(t)
 *
 * The state and the amplitudes are Q30. Setup keeps the two amplitudes
 * non-negative with their sum within int32, so the output is a plain Q30 sum.
 * The attack ramp multiplies the output without touching the states, so end
 * gates driven by kr55_env2_level() keep the un-ramped fall-back level. This
 * is the KR-55 voice envelope; it is new in this project. */
struct kr55_env2 {
    int32_t fast;           /* Q30, decays toward zero */
    int32_t slow;           /* Q30, decays toward zero */
    int32_t fast_coef;      /* Q30 one-pole rate */
    int32_t slow_coef;      /* Q30 one-pole rate */
    int32_t fast_amp;       /* Q30 amplitude of the fast term */
    int32_t slow_amp;       /* Q30 amplitude of the slow term */
    int32_t attack_coef;    /* Q30 attack ramp rate, Q30_ONE disables */
    int32_t attack;         /* Q30 attack ramp state, 0 -> 1 */
    int32_t level;          /* Q30 pre-attack level cached by process() */
    int32_t (*process)(struct kr55_env2 *env); /* stage count bound at setup */
};

/* Setup must keep fast_amp + slow_amp non-negative and their sum within
 * int32: the per-sample level add is plain. Config paths that scale the
 * amplitudes outside set_times() (the cymbal folds its trim into them) own
 * this bound too. The bound is an invariant, not checked at runtime: a
 * violation overflows the signed add (undefined behavior) rather than
 * saturating, so setup must hold it. */
void kr55_env2_set_times(struct kr55_env2 *env,
                         uint32_t fast_us, uint32_t slow_us,
                         int32_t fast_amp_q30, int32_t slow_amp_q30,
                         uint32_t sample_rate);
void kr55_env2_set_attack(struct kr55_env2 *env, uint32_t attack_us,
                          uint32_t sample_rate);
void kr55_env2_trigger(struct kr55_env2 *env);
/* The two stage-count specializations kr55_env2_set_times() binds into the
 * envelope's process slot. Engines call them through the slot; the inline
 * wrapper below keeps the call sites unchanged. */
int32_t kr55_env2_process_single(struct kr55_env2 *env);
int32_t kr55_env2_process_double(struct kr55_env2 *env);
static inline int32_t kr55_env2_process(struct kr55_env2 *env)
{
    return env->process(env);
}
/* The envelope level without the attack ramp (fast + slow, Q30), for end
 * gates and idle logic that must not see the muted first samples. The value
 * is cached by kr55_env2_process(), so callers that need both the ramped
 * output and the level pay for the two-stage sum only once.
 *
 * Kept inline because the engines call these once or more per sample from
 * another translation unit: there the call/return costs more than the load
 * it wraps. */
static inline int32_t kr55_env2_level(const struct kr55_env2 *env)
{
    return env->level;
}

static inline uint8_t kr55_env2_idle(const struct kr55_env2 *env)
{
    return (uint8_t)((env->fast == 0) && (env->slow == 0));
}

/* Body model: a sine-table oscillator whose phase increment sweeps
 * exponentially from a start frequency to an end frequency, scaled by the
 * two-stage amplitude envelope. This is the pitched part of the kick, snare
 * body, congas and toms. The phase increment is linear in frequency, so the
 * sweep is one interpolated increment per sample instead of a division, and
 * the pitch rate is a true time constant (kr55_one_pole_coef_us).
 *
 * A pitch time of zero pins the oscillator at the end frequency, which is what
 * the fixed-pitch voices (rimshot, claves) use. */
struct kr55_body {
    struct kr55_osc osc;
    uint32_t start_phase;   /* phase loaded at trigger, 0 = zero crossing */
    uint32_t inc_start;     /* phase increment at trigger */
    uint32_t inc_end;       /* settled phase increment */
    int32_t pitch;          /* Q30 sweep state, 1.0 -> 0 */
    int32_t pitch_coef;     /* Q30 one-pole rate for the pitch sweep */
    struct kr55_env2 env;
    /* Optional finite pitch bend: a quadratic glide that holds the start
     * pitch and then drops faster (f = end + span*(1 - (t/T)^2)). Zero bend
     * keeps the one-pole exponential sweep every other body voice uses. */
    uint32_t bend_len;      /* sweep length in samples, 0 = exponential */
    uint32_t bend_pos;      /* elapsed samples in the bend */
    /* The bend numerator len^2 - pos^2 is a quadratic, so its Q32 fixed-point
     * value and the per-sample difference can be advanced by adding a
     * constant second difference. This replaces the per-sample division by
     * len^2 with one reciprocal-free setup at kr55_body_set_bend() time. */
    int64_t bend_value;     /* Q32 remaining span above inc_end */
    int64_t bend_step;      /* Q32 change applied to bend_value each sample */
    int64_t bend_accel;     /* Q32 change applied to bend_step each sample */
    int64_t bend_step0;     /* bend_step at pos 0, restored on retrigger */
};

void kr55_body_init(struct kr55_body *body,
                    uint32_t f_start_hz, uint32_t f_end_hz,
                    uint32_t pitch_us,
                    uint32_t fast_us, uint32_t slow_us,
                    int32_t fast_amp_q30, int32_t slow_amp_q30,
                    uint32_t attack_us, uint32_t sample_rate);
void kr55_body_trigger(struct kr55_body *body);
void kr55_body_set_start_phase(struct kr55_body *body, uint32_t phase);
void kr55_body_set_bend(struct kr55_body *body, uint32_t bend_us,
                        uint32_t sample_rate);
int32_t kr55_body_process(struct kr55_body *body);
/* Inline for the same reason as kr55_env2_idle(): it is a per-sample call
 * from the engines. */
static inline uint8_t kr55_body_idle(const struct kr55_body *body)
{
    return kr55_env2_idle(&body->env);
}

/* End gate: a threshold comparator followed by a one-pole release and a voice
 * idle flag. The input is a Q30 level. While the level is at or above the
 * threshold the gate opens to unity; once it falls below, the gate closes
 * through the release one-pole and then idles the voice. Used by the voices
 * whose tail is cut by a comparator rather than by the envelope alone. */
struct kr55_end_gate {
    int32_t threshold_q30;
    int32_t release_coef;   /* Q30 */
    int32_t value;          /* Q30 gain, 1.0 == open */
    uint8_t idle;
    uint8_t opened;         /* the gate has opened since the last reset */
};

void kr55_end_gate_init(struct kr55_end_gate *gate, int32_t threshold_q30,
                        uint32_t release_us, uint32_t sample_rate);
void kr55_end_gate_reset(struct kr55_end_gate *gate);
int32_t kr55_end_gate_process(struct kr55_end_gate *gate, int32_t level_q30);

/* RBJ direct-form I biquad. Coefficients are Q30; state and output are Q31. */
struct kr55_biquad {
    int32_t b0;
    int32_t b1;
    int32_t b2;
    int32_t a1;
    int32_t a2;
    int32_t x1;
    int32_t x2;
    int32_t y1;
    int32_t y2;
};

void kr55_biquad_clear(struct kr55_biquad *filter);
void kr55_biquad_set_highpass_coeffs(struct kr55_biquad *filter,
                                     uint32_t freq_hz, uint32_t sample_rate);
void kr55_biquad_set_highpass(struct kr55_biquad *filter,
                              uint32_t freq_hz, uint32_t sample_rate);
void kr55_biquad_set_bandpass_coeffs(struct kr55_biquad *filter,
                                     uint32_t freq_hz, uint32_t res_q88,
                                     uint32_t sample_rate);
void kr55_biquad_set_bandpass(struct kr55_biquad *filter,
                              uint32_t freq_hz, uint32_t res_q88,
                              uint32_t sample_rate);
/* Low-pass design. Only high-pass and band-pass existed in the shared layer;
 * this is new in this project. */
void kr55_biquad_set_lowpass_coeffs(struct kr55_biquad *filter,
                                    uint32_t freq_hz, uint32_t sample_rate);
void kr55_biquad_set_lowpass(struct kr55_biquad *filter,
                             uint32_t freq_hz, uint32_t sample_rate);
int32_t kr55_biquad_process(struct kr55_biquad *filter, int32_t sample_q31);
/* Fold a Q16 output gain into the feed-forward coefficients. Scaling only the
 * numerator scales the whole filter response, state included. */
void kr55_biquad_scale(struct kr55_biquad *filter, int32_t gain_q16);

/* Pulse oscillator for the shared metallic buses.
 *
 * The phase is the 28-bit accumulator of struct kr55_osc. `duty` is a phase
 * threshold: the pulse is +1 for phase < duty and -1 otherwise, so a duty of
 * half a cycle gives a square wave. The KR-55 uses 30-40 % duties; the
 * asymmetry is what leaks each oscillator's fundamental through the XOR
 * product's DC term. Pulse edges are corrected with PolyBLEP so the high
 * Ring1 oscillators do not fold their harmonics back into the audible band.
 */
struct kr55_pulse {
    struct kr55_osc osc;
    uint32_t duty;          /* 28-bit phase threshold */
    uint64_t inc_rcp;       /* high-precision reciprocal of inc, for PolyBLEP */
};

/* One sample of the four shared generators. ring1 and ring2 are Q31. The
 * noise field carries the band-limited "red" source (two one-pole
 * low-passes); noise_raw carries the unfiltered white noise the junction
 * produces before it, which the snare's bright broadband rattle uses. Voices
 * apply their own envelopes and per-voice shaping. */
struct kr55_bus_frame {
    int32_t ring1;
    int32_t ring2;
    int32_t noise;
    int32_t noise_raw;
};

/* Shared metallic and noise buses:
 *   Ring1 - the three (high, low) oscillator pairs of the KLM-199 sheet,
 *           each product sin(a_k)*(sin(b_k) + beta_k*sin(3 b_k)); their
 *           weighted sum plus the cross-pair intermodulation (the pair
 *           products and their derivative, the Q15 base-junction mix) and a
 *           100 Hz DC-block high-pass;
 *   Ring2 - two pulses mixed dry with their XOR product, then a ~250 Hz
 *           high-pass;
 *   noise - xorshift32 through two cascaded one-pole low-passes ("red").
 * One of each is generated per sample and shared by every context that uses
 * the bus. */
struct kr55_buses {
    struct kr55_osc ring1_a[3];
    struct kr55_osc ring1_b[3];
    struct kr55_pulse ring2_osc[2];
    struct kr55_biquad ring1_hp;
    struct kr55_biquad ring1_im_lp1;
    struct kr55_biquad ring1_im_lp2;
    struct kr55_biquad ring1_noise_hp;
    struct kr55_biquad ring2_hp;
    uint32_t noise_state;
    int32_t noise_y1;
    int32_t noise_y2;
    uint32_t ring1_p29_a[3];
    uint32_t ring1_p29_b[3];
    /* PolyBLEP reciprocals for the output-rate and 2x subsample domains, so
     * the edge correction never divides per sample. */
    uint64_t ring1_a_rcp[3];
    uint64_t ring1_a_rcp_half[3];
    uint64_t ring1_b_rcp[3];
    uint64_t ring1_b_rcp_half[3];
    int32_t ring1_prev[3];
    int32_t ring1_im_prev;
    /* XOR input bandwidth limit on pair 3's low comparator (see kr55_buses.c):
     * a one-pole run at the 2x subsample rate, Q30 coefficient and state. */
    int32_t ring1_pair3_lp_k;
    int32_t ring1_pair3_lp;
#ifdef KRYPTON_RENDER_RING1_BUS
    /* Loop position and length of the pre-rendered Ring1 bus. The samples
     * themselves are a file-scope buffer in kr55_buses.c. */
    uint32_t ring1_prerender_pos;
    uint32_t ring1_prerender_len;
#endif
};

/* Which shared buses a render must generate. krypton_process derives this
 * from the active voices once per buffer; a voice cannot become active while
 * krypton_process is running, so the mask is an upper bound for the call. */
enum kr55_bus_need {
    KR55_BUS_NEED_RING1 = 1u << 0,
    KR55_BUS_NEED_RING2 = 1u << 1,
    KR55_BUS_NEED_NOISE = 1u << 2,
    KR55_BUS_NEED_NOISE_RAW = 1u << 3,
    KR55_BUS_NEED_ALL = KR55_BUS_NEED_RING1 | KR55_BUS_NEED_RING2 |
                        KR55_BUS_NEED_NOISE | KR55_BUS_NEED_NOISE_RAW
};

void kr55_buses_init(struct kr55_buses *buses, uint32_t sample_rate);
/* Generate only the buses named in `need`; the other frame fields are zero.
 * Ring1 reads the white noise internally, and the red noise needs the white
 * source, so the white word is advanced whenever any bus except Ring2 is
 * requested. */
void kr55_buses_process_mask(struct kr55_buses *buses,
                             struct kr55_bus_frame *frame,
                             unsigned int need);
/* Generate every bus. Used by the bus-level tests and diagnostics. */
void kr55_buses_process(struct kr55_buses *buses, struct kr55_bus_frame *frame);

/* Symmetric soft clip over [-3, 3]. The result is Q31 and may exceed 1.0 (up
 * to +/-10), so it is returned as int64_t. The table must have been built by
 * kr55_softclip_init() first (kr55_init() does it). */
int64_t kr55_softclip_q31(int64_t sample_q31);

/* Compact soft clip for the toms. The tom body stays inside +/-1 at unity
 * drive, so this uses a 16-segment [0, 1] table instead of the generic +/-3
 * curve. It returns the same Q31 units as kr55_softclip_q31 (10x the curve,
 * up to about 7.8 here); the table is a flash-resident const array.
 *
 * Kept inline because the tom engine calls it once per body sample from
 * another translation unit: there the call/return costs more than the lookup
 * it wraps. The table itself stays out of line so the image carries it once. */
extern const int16_t kr55_softclip_tom_table[17];

static inline int64_t kr55_softclip_tom_q31(int64_t sample_q31)
{
    int negative = (sample_q31 < 0);
    int64_t magnitude = negative ? -sample_q31 : sample_q31;
    uint32_t m;
    uint32_t index;
    uint32_t frac;
    int32_t v0;
    int32_t v1;
    int64_t value;

    if (magnitude > (int64_t)INT32_MAX) {
        magnitude = (int64_t)INT32_MAX;
    }
    m = (uint32_t)magnitude;
    index = m >> 27;                /* 0..15, 16 segments */
    frac = (m >> 11) & 0xFFFFu;     /* fraction within the segment */
    v0 = kr55_softclip_tom_table[index];
    v1 = kr55_softclip_tom_table[index + 1u];
    value = (int64_t)v0 + (((int64_t)(v1 - v0) * (int64_t)frac) >> 16);
    value <<= 19;                   /* Q12 of 10*f -> Q31 of 10*f */

    return negative ? -value : value;
}

/* Asymmetric kick saturator: y = x + (a * x^2) >> 31, evaluated in int64_t and
 * saturated to the Q31 range. The x^2 term adds even harmonics; it also adds a
 * DC term, which the kick voice removes with its DC blocker. New in this
 * project. */
int32_t kr55_kick_saturate(int32_t sample_q31);

/* DC blocker for the asymmetric shaper output. The kick saturator's x^2 term
 * biases the waveform upward with a constant offset, so the kick voice passes
 * its output through one of these at a ~20 Hz corner. The tracker state
 * follows the input's low end through a one-pole low-pass whose corner is the
 * configured cutoff; the output is the input with that component removed.
 * New in this project. */
struct kr55_dc_block {
    int32_t rate;           /* Q30 one-pole rate of the DC tracker */
    int32_t state;          /* Q31 tracked DC estimate */
};

void kr55_dc_block_init(struct kr55_dc_block *dc, uint32_t cutoff_hz,
                        uint32_t sample_rate);
void kr55_dc_block_reset(struct kr55_dc_block *dc);
/* Inline: called per sample from the engines, and the body is a handful of
 * instructions, so the cross-TU call costs more than the work. */
static inline int32_t kr55_dc_block_process(struct kr55_dc_block *dc,
                                            int32_t sample_q31)
{
    int64_t diff = (int64_t)sample_q31 - (int64_t)dc->state;
    int64_t step = (diff * (int64_t)dc->rate) >> 30;

    if (step == 0) {
        /* Whatever is left of the offset rounds away: engage the input
         * directly so the output lands exactly at zero (the same snap the
         * envelopes use to end their tails). */
        dc->state = sample_q31;
        return 0;
    }

    dc->state = kr55_sat_i64_to_i32((int64_t)dc->state + step);
    return kr55_sat_i64_to_i32(diff - step);
}

/* One-pole low-pass: y[n] = y[n-1] + a * (x[n] - y[n-1]) with
 * a = 1 - exp(-2*pi*cutoff/sample_rate) in Q30. A cheap bound on a bright
 * broadband source where a biquad would cost more than the roll-off is worth.
 * New in this project. */
struct kr55_one_pole {
    int32_t coef;           /* Q30 one-pole coefficient */
    int32_t state;          /* Q31 output state */
};

void kr55_one_pole_init(struct kr55_one_pole *lp, uint32_t cutoff_hz,
                        uint32_t sample_rate);
void kr55_one_pole_reset(struct kr55_one_pole *lp);
/* Inline for the same reason as kr55_dc_block_process(). */
static inline int32_t kr55_one_pole_process(struct kr55_one_pole *lp,
                                            int32_t sample_q31)
{
    int64_t diff = (int64_t)sample_q31 - (int64_t)lp->state;
    int64_t step = (diff * (int64_t)lp->coef) >> 30;

    if (step == 0) {
        /* The remaining difference rounds away: take the input so the state
         * cannot stick just below it. */
        lp->state = sample_q31;
        return lp->state;
    }

    lp->state = kr55_sat_i64_to_i32((int64_t)lp->state + step);
    return lp->state;
}

/* The engine an instrument uses. All twelve voices are wired: the bass drum,
 * snare, cymbal, both hats, both congas, both toms, the cowbell, the rimshot
 * and the claves. KR55_ENGINE_NONE remains for an out-of-range instrument. */
enum kr55_engine {
    KR55_ENGINE_NONE = 0,
    KR55_ENGINE_KICK,
    KR55_ENGINE_SNARE,
    KR55_ENGINE_CYMBAL,
    KR55_ENGINE_CLOSED_HAT,
    KR55_ENGINE_OPEN_HAT,
    KR55_ENGINE_CONGA,
    KR55_ENGINE_TOM,
    KR55_ENGINE_COWBELL,
    KR55_ENGINE_RIMSHOT,
    KR55_ENGINE_CLAVES
};

/* One voice. The engines share the named fields rather than a union so the
 * dispatch stays readable, at the cost of a few unused bytes per voice. This
 * follows the shared layer's pattern: a voice is a flat state block and the
 * fixed parameters live in a table in kr55_voice.c. */
struct kr55_voice {
    uint8_t instr;          /* krypton_instr */
    uint8_t engine;         /* enum kr55_engine */
    uint8_t active;
    uint8_t rendered;       /* 1 once the voice rendered a sample since its trigger */
    uint8_t group;          /* panel volume group, fixed per instrument */

    /* Engine process function, bound once at setup. This is called once per
     * voice per sample, so a cached pointer spares the inner loop the
     * load/range-check/jump-table of a switch; that is a measurable share of
     * the block on the module's limited CPU. */
    int32_t (*process)(struct kr55_voice *voice,
                       const struct kr55_bus_frame *bus);

    /* Body voices: the swept sine oscillator and its two-stage envelope. */
    struct kr55_body body;
    int32_t body_gain_q16;  /* body level before the shaper, Q16 */

    /* Snare rattle / conga attack: the shared noise bus, its per-voice
     * shaping and the independent two-stage noise envelope. */
    struct kr55_env2 noise_env;
    struct kr55_biquad noise_hp;
    /* Toms: the noise bed's one-pole high-pass (the low-pass is out_lp). */
    struct kr55_dc_block tom_noise_hp;

    /* Trigger feedthrough (kick): the trigger pulse that reaches the output
     * through the voice's non-inverting path, shaped by an envelope. Every
     * other voice leaves it idle. */
    struct kr55_env2 feed_env;

    /* Cowbell: the shared Ring2 bus shaped by its own two-stage envelope and
     * bounded by the end gate. */
    struct kr55_env2 cowbell_env;

    /* Metallic voices (cymbal and both hats): the shared Ring1 bus through a
     * per-voice tone filter and VCA. The cymbal uses a fast ting, a short
     * low-band strike, and a slow band-limited body for the recorded
     * difference-tone family, plus the white-noise wash with its own end gate;
     * the hats use one two-stage envelope and a band-pass. The open hat is
     * held open by a flip-flop: a later closed-hat trigger starts a short
     * release on `cut_gain_q30`. */
    struct kr55_env2 metal_fast;
    struct kr55_env2 metal_slow;
    struct kr55_env2 metal_strike;
    struct kr55_biquad metal_strike_lp;
    int32_t metal_strike_gain_q16;
    struct kr55_biquad metal_tone;
    struct kr55_biquad metal_hp;
    struct kr55_biquad metal_body_hp;
    struct kr55_biquad metal_body_air;
    int32_t metal_body_hp_env_q30;
    int32_t metal_body_hp_env_coef_q30;
    int32_t metal_slow_gain_q16;
    int32_t metal_body_air_gain_q16;
    int32_t metal_body_nonlinear_gain_q16;
    struct kr55_biquad metal_body_nonlinear_hp;
    int32_t metal_diff_gain_q16;
    struct kr55_biquad metal_diff_hp;
    /* The wash bypasses the metallic end gate to keep its long tail, so it
     * needs its own gate: the recorded one-shot's wash fades out at its end. */
    struct kr55_end_gate wash_gate;
    int32_t wash_gain_q16;
    int32_t cut_gain_q30;
    int32_t cut_coef_q30;
    uint8_t cutting;

    /* Open hat: the flip-flop holds the VCA at full gain for a short plateau
     * (the reference's amplitude-modulated sustain), then `metal_slow` decays
     * the tail. The attack ramp rises the output so the source's AM does not
     * start at full scale. */
    uint32_t metal_hold_remaining;
    uint32_t metal_hold_samples;
    int32_t metal_attack_q30;
    int32_t metal_attack_coef_q30;
    uint8_t metal_decay_started;

    /* Cymbal rectifier DC removal, snare output roll-off and end fade.
     * The conga reuses noise_env/out_lp/rattle_gain for its low-passed noise
     * attack, so the snare-only fields stay idle for the other engine. */
    struct kr55_dc_block rect_dc;
    struct kr55_one_pole snare_lp;
    struct kr55_biquad out_lp;
    struct kr55_end_gate gate;

    int32_t rattle_gain_q16; /* snare noise level, Q16 */
    int32_t feed_gain_q16;   /* trigger feedthrough level, Q16 */
    int32_t trim_q16;        /* fixed per-voice level, folded at setup, Q16 */

    /* Rimshot and claves: the fixed-pitch body runs through the symmetric
     * soft clip at `shaper_drive_q16` and is scaled back by
     * `shaper_scale_q16` (0.1 undoes the clip table's 10x range). */
    int32_t shaper_drive_q16;
    int32_t shaper_scale_q16;

    /* Rimshot bridged-T output. The decaying ring drives the anti-parallel
     * diode pair through R136 as a current, so it is clamped to a flat rail
     * after the envelope; C80 into the light load then high-passes the clamp
     * at ~1.4-1.6 kHz, turning each clamped shelf into the sharp peak that
     * recurs twice per ring cycle. */
    int32_t rim_rail_q31;    /* clamp rail, Q31 */
    int32_t rim_hp_lp;       /* output high-pass low-pass state, Q31 */
    int32_t rim_hp_coef;     /* output high-pass one-pole rate, Q30 */
#ifdef KRYPTON_RENDER_LTI
    uint32_t lti_pos;        /* cymbal component buffer read position */
    uint32_t lti_len;        /* cymbal component buffer length */
    uint32_t lti_blend;      /* blend region length at the wrap */
#endif
};

#if KR55_FX_REVERB
/* One reverb comb line. The delay line lives inside the single FX block. */
struct kr55_reverb_comb {
    int16_t *line;   /* into reverb.block */
    uint32_t alloc;  /* allocated length in samples (fixed at 48 kHz) */
    uint32_t pos;    /* write position, wraps at alloc */
    int32_t lp;      /* damping one-pole state, Q31 */
};

struct kr55_reverb_allpass {
    int16_t *line;
    uint32_t alloc;
    uint32_t pos;
};

/* The shared stereo reverb. Both channels use the same line lengths, so the
 * active lengths live here once instead of in every line.
 *
 * The delay memory is a single block sized once for 48 kHz. The active line
 * lengths follow the sample rate and the room size, so the bus never
 * allocates after context creation. */
struct kr55_reverb {
    int16_t *block;         /* one allocation, carved into the lines */
    size_t block_size;      /* bytes, for teardown */
    struct kr55_reverb_comb comb[2][KR55_REVERB_COMBS];
    struct kr55_reverb_allpass allpass[2][KR55_REVERB_ALLPASSES];
    uint32_t comb_len[KR55_REVERB_COMBS];      /* active lengths, samples */
    uint32_t allpass_len[KR55_REVERB_ALLPASSES];

    int32_t damp_q16;       /* damping one-pole coefficient */
    int32_t width_q31;      /* stereo width, Q31 */
    int32_t wet_q31;        /* wet return level, Q31 */
};
#endif /* KR55_FX_REVERB */

struct kr55_context_s;

/* Reverb controls and bus lifecycle.
 *
 * kr55_fx_defaults() restores the factory send values; kr55_fx_apply() re-derives
 * the delay lengths and the cached bypass flag after a send or sample-rate
 * change. kr55_fx_init() is the context-init entry point, and kr55_fx_free()
 * releases the delay memory. */
void kr55_fx_defaults(struct kr55_context_s *ctx);
void kr55_fx_apply(struct kr55_context_s *ctx);
void kr55_fx_init(struct kr55_context_s *ctx);
void kr55_fx_free(struct kr55_context_s *ctx);

#if KR55_FX_REVERB
/* The reverb DSP. It is independent of the context: the caller passes the
 * bus state and a whole block of sends. */
int kr55_reverb_init(struct kr55_reverb *reverb);
void kr55_reverb_free(struct kr55_reverb *reverb);
void kr55_reverb_configure(struct kr55_reverb *reverb,
                           uint32_t sample_rate,
                           int32_t room_q16,
                           int32_t damping_q16,
                           int32_t width_q16,
                           int32_t wet_q16);
void kr55_reverb_clear(struct kr55_reverb *reverb);
void kr55_reverb_process(struct kr55_reverb *reverb,
                         int64_t in_l, int64_t in_r,
                         int32_t *out_l, int32_t *out_r);
#endif /* KR55_FX_REVERB */

/* Set up every voice for a new sample rate. */
void kr55_voice_init_all(struct kr55_context_s *ctx);

/* Set up one voice from its fixed parameter table. */
void kr55_voice_setup(struct kr55_voice *voice, krypton_instr instr,
                      uint32_t sample_rate);

/* Start a one-shot for a voice. A trigger on an unimplemented voice is
 * ignored. */
void kr55_voice_trigger(struct kr55_voice *voice);

/* Render one sample of an active voice. Returns the raw voice signal in Q31;
 * the mixer applies the group and master gains. The shared bus frame is
 * consumed by the voices that need it (the snare rattle); it is never null,
 * the render loop always passes a generated frame. */
int32_t kr55_voice_process(struct kr55_voice *voice,
                           const struct kr55_bus_frame *bus);

/* Per-engine trigger/process, called from kr55_voice.c. */
void kr55_engine_kick_trigger(struct kr55_voice *voice);
int32_t kr55_engine_kick_process(struct kr55_voice *voice,
                                 const struct kr55_bus_frame *bus);
void kr55_engine_snare_trigger(struct kr55_voice *voice);
int32_t kr55_engine_snare_process(struct kr55_voice *voice,
                                  const struct kr55_bus_frame *bus);
void kr55_engine_conga_trigger(struct kr55_voice *voice);
int32_t kr55_engine_conga_process(struct kr55_voice *voice,
                                  const struct kr55_bus_frame *bus);
void kr55_engine_tom_trigger(struct kr55_voice *voice);
int32_t kr55_engine_tom_process(struct kr55_voice *voice,
                                const struct kr55_bus_frame *bus);
void kr55_engine_cowbell_trigger(struct kr55_voice *voice);
int32_t kr55_engine_cowbell_process(struct kr55_voice *voice,
                                    const struct kr55_bus_frame *bus);
void kr55_engine_rimshot_trigger(struct kr55_voice *voice);
int32_t kr55_engine_rimshot_process(struct kr55_voice *voice,
                                    const struct kr55_bus_frame *bus);
void kr55_engine_claves_trigger(struct kr55_voice *voice);
int32_t kr55_engine_claves_process(struct kr55_voice *voice,
                                   const struct kr55_bus_frame *bus);
void kr55_engine_cymbal_trigger(struct kr55_voice *voice);
int32_t kr55_engine_cymbal_process(struct kr55_voice *voice,
                                   const struct kr55_bus_frame *bus);
#ifdef KRYPTON_RENDER_LTI
/* Render the cymbal's filter-chain components into the loop buffers. Called
 * once at context init. */
void kr55_cymbal_lti_fill(struct kr55_voice *voice, struct kr55_buses *buses,
                          uint32_t sample_rate);
#endif
void kr55_engine_closed_hat_trigger(struct kr55_voice *voice);
int32_t kr55_engine_closed_hat_process(struct kr55_voice *voice,
                                       const struct kr55_bus_frame *bus);
void kr55_engine_open_hat_trigger(struct kr55_voice *voice);
int32_t kr55_engine_open_hat_process(struct kr55_voice *voice,
                                     const struct kr55_bus_frame *bus);

/* Close an open hat that is still ringing, the way a closed-hat hit closes the
 * hardware's flip-flop. A no-op unless `voice` is an active open hat. */
void kr55_voice_cut_open_hat(struct kr55_voice *voice);

/* Soft-knee output limiter. Define KRYPTON_OUTPUT_LIMITER at build time to
 * include the feature; without the definition the output stage keeps the
 * plain hard clamp. This follows the sibling's optional-feature pattern.
 * The Makefile defines the macro by default; remove its definition to
 * exclude the feature.
 * The knee starts at 0.80 of the Q15 rail and joins the rail with zero slope,
 * so dense mixes and boosted peaks are rounded instead of clipped. */
#if defined(KRYPTON_OUTPUT_LIMITER)
#define KR55_FX_LIMITER 1
#else
#define KR55_FX_LIMITER 0
#endif
#if KR55_FX_LIMITER
#define KR55_LIMIT_KNEE_Q15 26214
#define KR55_LIMIT_SPAN_Q15 (32768 - KR55_LIMIT_KNEE_Q15)
#define KR55_LIMIT_CURVE_Q15 (2 * KR55_LIMIT_SPAN_Q15)
#define KR55_LIMIT_DEN_Q15 (4 * KR55_LIMIT_SPAN_Q15)
#endif

/* Panel mixer state. The hardware exposes six group faders and one master
 * Volume control, not one fader per voice; the library stores one gain and
 * one pan per instrument and the group faders write the instruments their
 * group carries. Panel and per-instrument gains are Q16 attenuators in 0..1,
 * unity by default; the master is the only boost stage and runs 0..2. Pans
 * are Q16 positions in 0..65536, centre (half of that, 32768) by default. The
 * per-voice synthesis trims stay in struct kr55_voice and are not panel
 * controls.
 *
 * The gain and the pan of an instrument fold into two Q25 channel
 * coefficients, refreshed whenever a gain or a pan changes, so the per-sample
 * path scales each voice sample once per channel. */
struct kr55_mixer {
    int32_t master_q16;
    int32_t instr_gain_q16[KRYPTON_INSTR_COUNT]; /* 0..1, 1.0 default */
    int32_t instr_pan_q16[KRYPTON_INSTR_COUNT];  /* 0=left, centre, 65536=right */
    int32_t coef_left_q25[KRYPTON_INSTR_COUNT];
    int32_t coef_right_q25[KRYPTON_INSTR_COUNT];
};

void kr55_mixer_init(struct kr55_mixer *mixer);
void kr55_mixer_set_master(struct kr55_mixer *mixer, int32_t volume_q16);
void kr55_mixer_set_group(struct kr55_mixer *mixer, krypton_volume_group group,
                          int32_t volume_q16);
void kr55_mixer_set_group_pan(struct kr55_mixer *mixer,
                              krypton_volume_group group, int32_t pan_q16);
void kr55_mixer_set_instr_gain(struct kr55_mixer *mixer, krypton_instr instr,
                               int32_t gain_q16);
void kr55_mixer_set_instr_pan(struct kr55_mixer *mixer, krypton_instr instr,
                              int32_t pan_q16);

/* The panel group that carries an instrument. */
unsigned int kr55_mixer_group_for_instr(krypton_instr instr);

/* The pan of one instrument, as the two channel coefficients at its gain.
 *
 * Linear pan law: pan 0 is hard left, 65536 is hard right and centre is half
 * the signal into each channel. The coefficients carry the instrument's gain
 * as well, so the per-sample path scales the sample once per channel instead
 * of once for the gain and once more for the pan.
 *
 * The coefficients are Q25: the gain and the pan weights are both Q16, so
 * their product needs more than 32 bits and Q25 is the most that leaves room
 * for the 64-bit product with a voice sample. */
void kr55_mixer_pan_coefficients(int32_t gain_q16, int32_t pan_q16,
                                 int32_t *left_q25, int32_t *right_q25);

/* Apply the master gain to one channel sum and convert the mix to Q15, rounded
 * and saturated. This is the single hard-saturation point of the mix. The sums may
 * be wider than Q31 because several voices share a channel, so the conversion
 * also removes the one output guard bit; the shift runs in int64_t before the
 * Q15 clamp so the guard bit is not lost at the int32 rail. */
int16_t kr55_mixer_to_q15(const struct kr55_mixer *mixer, int64_t sum_q31);

/* A rhythm pattern is stored the way the mask ROM stores it: one active-low
 * byte per step, in musical step order. Bits 0-5 are the dedicated voices;
 * bits 6-7 are resolved through the group's instrument-select lines. A pattern
 * covers 16, 20, 24 or 32 steps. */
#define KR55_PATTERN_MAX_STEPS 32

/* Every ROM image is packed into one byte array, and a pattern stores a
 * 16-bit offset into it rather than a pointer. The entry is then four bytes
 * with no pointer padding, and the byte images need no per-array alignment.
 * The offset is only ever added to the image base, so no unaligned pointer is
 * ever formed. */
struct kr55_pattern {
    uint8_t steps;
    uint16_t rom_offset;
};

extern const uint8_t kr55_rom[];

static inline const uint8_t *kr55_pattern_rom(const struct kr55_pattern *p)
{
    return &kr55_rom[p->rom_offset];
}

/* The pattern table is sparse until more rhythms are transcribed. `variation`
 * is a resolved public variation bit (KRYPTON_VARIATION_A/B/C); NONE and a
 * group or variation without a pattern return NULL. Intro and fill-in patterns
 * are one per group, not per variation. */
const struct kr55_pattern *kr55_pattern_lookup(uint8_t group, uint8_t variation);
const struct kr55_pattern *kr55_pattern_intro(uint8_t group);
const struct kr55_pattern *kr55_pattern_fill(uint8_t group);

/* Resolve one ROM step byte of a group into a krypton_instr bit mask. */
unsigned int kr55_pattern_step_voices(uint8_t group, uint8_t rom_byte);

/* Resolve a ROM step byte through the wired-OR a/b/c instrument-select buses
 * of the held group buttons, rather than through one group's stored route. */
unsigned int kr55_pattern_step_voices_route(uint8_t a, uint8_t b, uint8_t c,
                                            uint8_t rom_byte);

/* Voices fired by one step of the selected pattern cycle, for the pattern
 * view. In the no-variation loop the measure selects the intro or the
 * fill-in; otherwise it is the selected main pattern. */
unsigned int kr55_pattern_step_voices_at(const struct kr55_sequencer *seq,
                                         uint8_t step);

/* Map a logical step to the ROM-array index it reads. A 32-step 4/4 pattern
 * forced to triple time is read through the hardware's 3/4 window, which
 * keeps 12 of each physical bar's 16 steps and skips the third beat of each
 * bar. Other lengths and meters read straight through. */
uint8_t kr55_pattern_read_step(uint8_t meter, uint8_t stored_steps,
                               uint8_t step);

/* Tempo defaults and limits from the panel: 120 BPM default, 38..380 range. */
#define KR55_DEFAULT_TEMPO_Q16 (120u * 65536u)
#define KR55_MIN_TEMPO_Q16 (38u * 65536u)
#define KR55_MAX_TEMPO_Q16 (380u * 65536u)

/* External MIDI clock: 24 clocks per quarter note. One straight sixteenth is
 * six clocks, and the fixed 2:1 triplet under the external clock is 8, 8, 4,
 * 4 clocks, so the whole schedule is exact integers and cannot drift. */
#define KR55_CLOCK_PPQN 24u

/* The intro/fill-in button drives a two-lamp state machine. A stopped press
 * plays the group's intro and then falls into the main pattern; a running
 * press requests a fill-in at the next measure, or the short intro fill once
 * the playhead enters the final quarter of the cycle (the last eight steps of
 * a 32-step 4/4 pattern, the last six of a 24-step 3/4 or 6/8 one; the window
 * in which the left lamp is lit instead of the right one). */
enum kr55_sequencer_mode {
    KR55_MODE_MAIN = 0,
    KR55_MODE_INTRO,
    KR55_MODE_FILL
};

/* The beat forced by the special panel buttons. PATTERN follows the selected
 * group's stored length. TRIPLE resets the main pattern after 24 steps and
 * FIVE_FOUR after 20, which is how the hardware's early step-counter reset
 * produces 3/4 (and the 6/8 Ballad window) and 5/4 from a full 32-step block. */
enum kr55_meter {
    KR55_METER_PATTERN = 0,
    KR55_METER_TRIPLE,
    KR55_METER_FIVE_FOUR
};

#define KR55_LAMP_LEFT_INTRO 0x01u
#define KR55_LAMP_RIGHT_FILL 0x02u

/* Rhythm sequencer state. The transport is started and stopped explicitly;
 * the step clock is an exact whole-plus-fraction sample period so fractional
 * tempos do not drift. */
struct kr55_sequencer {
    uint32_t tempo_q16;      /* BPM in Q16, clamped to the panel range */
    uint32_t step_whole;     /* whole samples in a sixteenth-note step */
    uint32_t step_fraction;  /* remaining fraction, over step_den */
    uint32_t step_den;       /* denominator of step_fraction */
    uint32_t step_remainder; /* sub-sample phase handed out per step */
    uint32_t step_samples;   /* length of the step in play */
    uint32_t step_pos;       /* samples left in the step in play */
    uint32_t swing_q16;      /* swing amount, 0..65536 */
    uint8_t external_clock;  /* steps arrive from krypton_clock_tick() */
    uint8_t clock_ticks;     /* MIDI clocks counted into the step in play */
    uint8_t clock_step_ticks; /* MIDI clocks the step in play lasts */
    uint8_t step;            /* current step index */
    uint8_t steps;           /* main pattern length, 0 when none is selected */
    uint8_t active_steps;    /* length of the pattern being played */
    uint8_t wrap_steps;      /* actual counter boundary; 32 if a shorter reset was missed */
    uint8_t running;
    uint8_t started;         /* the first step has fired */
    uint8_t group;
    uint8_t variation;
    uint16_t buttons; /* held rhythm buttons: bit n = group n */
    uint8_t variation_buttons; /* held A/B/C button bitmask, 0 = unlatched */
    uint8_t mode;            /* enum kr55_sequencer_mode */
    uint8_t meter;           /* enum kr55_meter */
    uint8_t swing_mode;      /* krypton_swing_mode */
    uint8_t swing_auto;      /* a held Swing button drives the SWING bus */
    uint8_t route_a;         /* wired-OR MUX A bus of the held buttons */
    uint8_t route_b;         /* wired-OR MUX B bus of the held buttons */
    uint8_t route_c;         /* wired-OR conga/tom select bus of the buttons */
    uint8_t fill_pending;    /* a running fill request waits for a measure */
    uint8_t short_pending;   /* the short two-beat intro fill is armed */
    uint8_t intro_loop;      /* an unlatched selection loops the intro */
    uint8_t return_step;     /* main step to resume after intro/fill */
    uint8_t lamps;           /* KR55_LAMP_* bits */
    uint8_t pending_valid;   /* a deferred selection waits for the cycle wrap */
    uint8_t pending_variation_only; /* only the variation switches */
    uint8_t pending_variation; /* A/B/C variation of the deferred selection */
    uint16_t pending_buttons;  /* group-button mask of the deferred selection */
    const struct kr55_pattern *pattern; /* selected main pattern */
    const struct kr55_pattern *active;  /* pattern being played */
    const struct kr55_pattern *intro;
    const struct kr55_pattern *fill;
};

void kr55_pattern_init(struct kr55_context_s *ctx);
void kr55_pattern_set_sample_rate(struct kr55_context_s *ctx);
void kr55_pattern_select(struct kr55_context_s *ctx, uint8_t group,
                         uint8_t variation);
void kr55_pattern_select_buttons(struct kr55_context_s *ctx, uint16_t buttons,
                                 uint8_t variation);
void kr55_pattern_select_buttons_deferred(struct kr55_context_s *ctx,
                                          uint16_t buttons, uint8_t variation);
void kr55_pattern_set_variation(struct kr55_context_s *ctx, uint8_t variation);
void kr55_pattern_set_variation_deferred(struct kr55_context_s *ctx,
                                         uint8_t variation);
void kr55_pattern_start(struct kr55_context_s *ctx);
void kr55_pattern_stop(struct kr55_context_s *ctx);
void kr55_pattern_intro_fill(struct kr55_context_s *ctx);
void kr55_pattern_set_tempo(struct kr55_context_s *ctx, uint32_t tempo_q16);
void kr55_pattern_set_swing(struct kr55_context_s *ctx, int32_t swing_q16);
void kr55_pattern_set_swing_mode(struct kr55_context_s *ctx, uint8_t mode);
/* Advance the clock by one sample. Returns non-zero when a step fired. */
uint8_t kr55_pattern_tick(struct kr55_context_s *ctx);
/* Feed one external MIDI clock (24 PPQN). Advances and fires a step on the
 * clock that completes the one in play. A no-op unless the external clock is
 * active and the transport is running. */
void kr55_pattern_clock_tick(struct kr55_context_s *ctx);

/* Trigger an instrument with the panel's cross-voice rules. The shared
 * conga/tom channels cannot ring together: congas and toms are alternate modes
 * of the same two channels, so a trigger on either side releases the other
 * mode, while low conga + high conga and bass tom + tom tom remain legal. The
 * hats each have their own VCA off the shared Ring1 source and one summed
 * output stage, so hats fired in the same frame ring together; the one
 * cross-voice path is the open hat's flip-flop, released by a later closed
 * hit. Shared by the manual trigger and the sequencer. */
void kr55_trigger(struct kr55_context_s *ctx, krypton_instr instr);

/* One context. The shared buses, the twelve voices, the panel mixer and the
 * rhythm sequencer live here. */
struct kr55_context_s {
    uint32_t sample_rate;
    struct kr55_buses buses;
    struct kr55_voice voices[KRYPTON_INSTR_COUNT];
    struct kr55_mixer mixer;
    struct kr55_sequencer sequencer;

    /* Shared reverb controls. They exist in every build so the control API
     * is unconditional; only KR55_FX_REVERB compiles the bus that reads
     * them. `fx_active` is 1 when the reverb should render this block:
     * the bus is compiled in, has delay memory, the wet level is non-zero
     * and at least one instrument send is non-zero. Otherwise the render
     * loop takes the dry path with no reverb work. */
    int32_t instr_fx_send_q16[KRYPTON_INSTR_COUNT];
    uint8_t fx_active;
#if KR55_FX_REVERB
    struct kr55_reverb reverb;
#endif
};

/* Internal context init, shared by create and reset. `sample_rate` may be 0. */
void kr55_init(struct kr55_context_s *ctx, uint32_t sample_rate);

#endif /* KR55_INTERNAL_H */
