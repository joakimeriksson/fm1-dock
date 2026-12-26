/* SPDX-License-Identifier: GPL-3.0-only */
/* CARPENTERIAN: a night synthesizer for fm1-dock, made for Emuwave.
 *
 * The sound of the late-seventies and eighties horror and action scores made by one person at a polysynth (a
 * Prophet's detuned saws and squares, a slow filter, a piano doubled on the top), with the pulse under it all: a
 * sequenced bass or a high piano ostinato that never stops, in 4/4, 5/4 or 6/8. Not any one score: the gear and
 * the habits. An eight-voice polysynth (two oscillators SAW / SQUARE / SAW+SQ / PWM (a breathing pulse and a saw), DETUNE, a sine SUB, and PIANO,
 * a struck bell-piano doubling each note) through a resonant low-pass whose envelope swells with the attack; DRIFT,
 * the oscillators wandering and a tape's wow; THE PULSE, a mono synth that plays a pattern under the lowest key you
 * hold (EIGHTHS, SIXTEENS, OCTAVES, 3+2, HALFSTEP, ARPEGGIO, DRONE, GALLOP); drums in the DMX manner (HEART, CLOCK,
 * STALK, MARCH, DRIVE); the STINGER, a jump-scare cluster with a boom; a big dark hall, an echo and a chorus.
 *
 * The panel (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list):
 *   Keys          play; OCT- / OCT+ the octave
 *   EDIT OSC      WAVE, DETUNE, SUB, PIANO                                         ALGORITHM sweeps CUTOFF
 *   GLO FILTER    CUTOFF, RESO, ENV, DECAY
 *   ENV AMP       ATTACK, DECAY, SUSTAIN, RELEASE
 *   LFO PULSE     PULSE (its level, 0 off), PATTERN, TONE, OCTAVE                  SELECT turns PATTERN
 *   FX            REVERB, ECHO, CHORUS, DRIFT
 *   SEQ BEAT      TEMPO, METER (4/4 5/4 6/8), DRUMS, KIT
 *   PLAY          the drums run or stop; ARP: the chord (OFF OCTAVE FIFTH MINOR SUS2 DREAD); REC: HOLD; SCL: STINGER
 *   PRESETS       twelve sounds, then USER 1-4; SAVE: the sound into a USER slot
 * MIDI: notes, the pitch wheel, CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound;
 * start / continue / stop and the clock (F8) run the beat.
 *
 * The screen: at power-on the title comes at you slowly out of the black, in the orange of those title cards; a
 * stinger, and a street at night fades in under it (a painting made with ChatGPT's image generator,
 * carpenterian_art.h), the camera creeping along it while the fog rolls, to a 3+2 piano pulse (any key skips it).
 * Then the street over the panel: the fog drifts, the notes light it from below like headlights, the windows and
 * the lamp glow with what you play, the moon on the beat; the STINGER floods it red and tears the tape.
 *
 * Floats (single precision, the FPU's), no double, no libm. */
#include <stdint.h>
#include "hb_module.h"
#include "carpenterian_art.h"

#define SR 44100.0f
#define ISR (1.0f / 44100.0f)                  /* multiply by it: a division in the loop costs dearly */
#define NV 8
#define BLK 16
#define PI 3.14159265f
#define FI static inline __attribute__((always_inline))
#define DNZ 1e-18f                               /* in each feedback loop: never down into denormals */

/* ------------------------------------------------------------------------------------------------ the patch */
enum { W_SAW, W_SQUARE, W_SAWSQ, W_PWM, N_WAVE };
enum { P_EIGHTHS, P_SIXTEENS, P_OCTAVES, P_THREE2, P_HALF, P_ARP, P_DRONE, P_GALLOP, N_PAT };
enum { O_LOW, O_MID, O_HIGH, N_OCT };
enum { M_44, M_54, M_68, N_METER };
enum { DR_OFF, DR_HEART, DR_CLOCK, DR_STALK, DR_MARCH, DR_DRIVE, N_DRUMS };
enum { CH_OFF, CH_OCTAVE, CH_FIFTH, CH_MINOR, CH_SUS2, CH_DREAD, N_CHORD };
typedef struct {
    uint8_t wave, detune, sub, piano;
    uint8_t cutoff, reso, env, fdecay;
    uint8_t attack, decay, sustain, release;
    uint8_t pulse, pattern, tone, poct;
    uint8_t reverb, echo, chorus, drift;
    uint8_t tempo, meter, drums, kit;
    uint8_t chord, pad[3];
    char name[13];
} patch_t;
#define N_PRESETS 12
#define N_USER 4
static const patch_t PRESETS[N_PRESETS] = {
    /* wave      det sub pno  cut res env dec  atk dec sus rel  pulse pattern     ton oct     rvb ech cho drf  bpm meter drums     kit  chord */
    {W_SAW,      30, 20, 55,  45, 25, 30, 50,  30, 60, 70, 55,  70, P_THREE2,   55, O_HIGH,  60, 20, 30, 25,  150, M_54, DR_OFF,    70, CH_OFF,    {0}, "OCTOBER 5/4"},
    {W_SAWSQ,    40, 30, 0,   55, 35, 45, 35,  2,  55, 60, 30,  85, P_SIXTEENS, 45, O_LOW,   40, 30, 35, 10,  118, M_44, DR_DRIVE,  75, CH_FIFTH,  {0}, "NIGHT DRIVE"},
    {W_PWM,      50, 25, 0,   35, 15, 25, 70,  70, 70, 85, 75,  45, P_DRONE,    30, O_LOW,   90, 35, 60, 40,  70,  M_44, DR_OFF,    0,  CH_MINOR,  {0}, "FOG BANK"},
    {W_SQUARE,   20, 60, 15,  25, 30, 20, 60,  45, 70, 80, 70,  80, P_EIGHTHS,  20, O_LOW,   75, 0,  20, 20,  90,  M_44, DR_HEART,  80, CH_OFF,    {0}, "ANTARCTIC"},
    {W_SQUARE,   25, 20, 0,   60, 30, 40, 30,  0,  50, 60, 30,  80, P_EIGHTHS,  50, O_LOW,   45, 25, 20, 10,  110, M_44, DR_STALK,  70, CH_OFF,    {0}, "PRECINCT"},
    {W_SAW,      35, 40, 0,   50, 40, 55, 40,  5,  60, 55, 35,  90, P_GALLOP,   50, O_LOW,   50, 25, 30, 15,  124, M_44, DR_MARCH,  70, CH_FIFTH,  {0}, "DEAD CITY"},
    {W_SAW,      15, 0,  85,  30, 10, 10, 60,  50, 80, 50, 70,  50, P_ARP,      60, O_HIGH,  70, 45, 40, 30,  96,  M_68, DR_OFF,    0,  CH_OFF,    {0}, "SLEEPWALKER"},
    {W_PWM,      60, 30, 20,  40, 45, 50, 75,  60, 70, 80, 80,  70, P_HALF,     40, O_LOW,   85, 30, 70, 35,  100, M_44, DR_CLOCK,  60, CH_DREAD,  {0}, "DARK MATTER"},
    {W_SAWSQ,    30, 20, 0,   65, 30, 50, 30,  0,  40, 70, 25,  85, P_OCTAVES,  55, O_LOW,   40, 35, 25, 10,  128, M_44, DR_DRIVE,  80, CH_FIFTH,  {0}, "CHROME HEART"},
    {W_SAW,      25, 30, 30,  35, 35, 30, 55,  20, 60, 70, 60,  75, P_HALF,     35, O_MID,   70, 30, 30, 25,  84,  M_68, DR_STALK,  65, CH_OFF,    {0}, "THEY WATCH"},
    {W_PWM,      45, 15, 25,  50, 20, 40, 80,  68, 70, 90, 76,  0,  P_EIGHTHS,  40, O_MID,   85, 40, 70, 30,  80,  M_44, DR_OFF,    0,  CH_SUS2,   {0}, "COLD STAR"},
    {W_SAWSQ,    45, 40, 0,   45, 40, 70, 40,  8,  55, 65, 40,  85, P_THREE2,   45, O_LOW,   60, 25, 35, 15,  138, M_54, DR_MARCH,  75, CH_MINOR,  {0}, "LAST SIEGE"},
};
/* the chords: semitones over the key, up to three */
static const int8_t CHORDS[N_CHORD][3] = {
    {0, -1, -1}, {0, 12, -1}, {0, 7, -1}, {0, 3, 7}, {0, 2, 7}, {0, 6, 13},
};
static const uint8_t BAR_LEN[N_METER] = {16, 20, 12};   /* sixteenths a bar */

/* ------------------------------------------------------------------------------------------------ small maths */
typedef union { float f; int32_t i; } fu_t;
FI float fexp2(float x)                         /* 2^x, x within +-30 */
{
    int32_t ip;
    float fr, p;
    fu_t u;
    if (x < -30.0f) return 0.0f;
    if (x > 30.0f) x = 30.0f;
    ip = (int32_t)x;
    if ((float)ip > x) ip--;
    fr = x - (float)ip;
    p = 1.0f + fr * (0.6931472f + fr * (0.2402265f + fr * (0.0555041f + fr * 0.0096181f)));
    u.f = p;
    u.i += ip << 23;
    return u.f;
}
FI float note_hz(float n) { return 440.0f * fexp2((n - 69.0f) * (1.0f / 12.0f)); }
FI float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
FI float sat(float x)                           /* a soft clip: x - 4/27 x^3, flat at +-1.5 */
{
    if (x > 1.5f) return 1.0f;
    if (x < -1.5f) return -1.0f;
    return x - 0.148148f * x * x * x;
}
FI float fsin1(float t)                         /* sin(2 pi t) for t in [0, 1) */
{
    float x = t < 0.25f ? t * 4.0f : t < 0.75f ? 2.0f - t * 4.0f : t * 4.0f - 4.0f;
    return x * (1.5f - 0.5f * x * x);
}
FI float wrap1(float t) { return t >= 1.0f ? t - 1.0f : t; }
FI int32_t ifloor(float x) { int32_t i = (int32_t)x; return (float)i > x ? i - 1 : i; }
FI float frac(float x) { return x - (float)ifloor(x); }
FI float wrapm(float x) { return x < 0.0f ? x + 1.0f : x >= 1.0f ? x - 1.0f : x; }   /* x within (-1, 2) */
FI float fracp(float x) { return x - (float)(int32_t)x; }                              /* x >= 0 */
FI float em1(float x)                          /* 1 - e^-x. By its series when x is small: fexp2 is 0.08 % off just under 0,
                                                 * which made every time over 30 ms come out as 30 ms */
{
    if (x < 0.1f) return x * (1.0f - x * (0.5f - x * 0.1666667f));
    return 1.0f - fexp2(-1.442695f * x);
}
FI float k_of_s(float sec)
{
    if (sec < 0.0001f) return 1.0f;
    return em1(1.0f / (sec * SR));
}
FI float time_of(uint32_t p) { return 0.001f * fexp2((float)p * 0.1329f); }   /* 0..100: 1 ms .. 10 s */
static uint32_t seed = 19781025u;
FI float noise(void) { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed * (1.0f / 2147483648.0f); }
static uint32_t useed = 1031u;                  /* the screen's own, apart from the sound's */
FI float unoise(void) { useed = useed * 1664525u + 1013904223u; return (float)(int32_t)useed * (1.0f / 2147483648.0f); }
FI float blep(float t, float dt, float idt)
{
    if (t < dt) { t *= idt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) * idt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
FI float saw(float t, float dt, float idt) { return t + t - 1.0f - blep(t, dt, idt); }
FI float pulse(float t, float w, float dt, float idt) { return saw(t, dt, idt) - saw(wrap1(t + w), dt, idt); }
FI float fabsf_(float x) { return x < 0.0f ? -x : x; }

/* ------------------------------------------------------------------------------------------------ state */
static const hb_host_t *H;
typedef struct {
    float ph, ph2, sph;
    float inc, idt, vramp, drift;
    float amp, vel, pn;
    uint8_t stage, key, fast;                   /* stage 1 attack, 2 decay, 3 sustain, 4 release, 5 the piano only */
    uint32_t age;
} voice_t;
static voice_t vo[NV];
static uint32_t age_ctr;

static patch_t P;
static volatile uint32_t patch_rev, derived_rev = ~0u;
static struct {
    float ka, kd, kr, sus, kfd, kfa, det, sub, piano, res, rv, rv_fb, echo, fb, chorus, drift, step_inc, kit, pulse,
          ptone, kpd;
    uint32_t wave, pattern, poct, drums, chord, meter, bar_len, ec_len;
} D;

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_RUN, EV_HOLD, EV_DRUM, EV_PON, EV_POFF, EV_PNOTE, EV_STING };
enum { DRM_KICK, DRM_SNARE, DRM_HAT, DRM_OHAT, DRM_TOM, DRM_TICK, DRM_HEART, DRM_BOOM };
static struct { uint8_t k, a, b; } evq[64];
static volatile uint32_t evw, evr;
static void push(uint32_t k, uint32_t a, uint32_t b)
{
    uint32_t w = evw;
    if (w - evr >= 64u) return;
    evq[w & 63u].k = (uint8_t)k;
    evq[w & 63u].a = (uint8_t)a;
    evq[w & 63u].b = (uint8_t)b;
    evw = w + 1u;
}

static uint8_t held[128], n_held, chord_of[128];
static uint32_t phys[4], n_phys, hold, latch, ped;          /* hold: REC's latch or the sustain pedal */
static volatile uint32_t run, step, bar;
static float step_ph;
static uint32_t clk_cnt, clk_seen, pending_steps, sample_ctr, arp_i;
static float f1, f2, f3, f4, fenv;
static uint32_t fenv_up;
static float bend, wheel, chvol = 1.0f, vib_ph, pwm_ph, wow_ph;
/* the stinger: its notes, let go after a while */
static uint8_t sting_n[5];
static int32_t sting_cnt;
#define CH_N 2048
static float ch_buf[CH_N];
static uint32_t ch_w;
static float ch_lfo;
/* the ping-pong echo, at half rate in 16 bits */
#define EC_N 16384u
static int16_t ec_l[EC_N], ec_r[EC_N];
static uint32_t ec_w;
static float ec_ol, ec_or, ec_sl, ec_sr;
/* the hall: four combs and two all-passes a side, at half rate (so twice as long), darkened in the loop */
static float rv_c0[1557], rv_c1[1617], rv_c2[1491], rv_c3[1422], rv_a0[556], rv_a1[441], rv_a2[579], rv_a3[464];
static float *const RV_CB[4] = {rv_c0, rv_c1, rv_c2, rv_c3};
static float *const RV_AB[4] = {rv_a0, rv_a1, rv_a2, rv_a3};
static const uint16_t RV_C[4] = {1557, 1617, 1491, 1422}, RV_A[4] = {556, 441, 579, 464};
static uint32_t rv_ci[4], rv_ai[4], half;
static float rv_lp[4], rv_acc, rv_ol, rv_or, rv_sl, rv_sr, ec_acc;
/* the pulse: a mono synth, a saw and a square through its own filter, and a bell on top when the piano is up */
static struct { float ph, ph2, inc, amp, fe, acc, lp, bp, pn; uint32_t gate, on; } pv;
/* the drums */
static float k_ph, k_pe, k_amp, k_click, k_g, k_dec, k_hz;
static float s_p1, s_p2, s_tone, s_nz, s_lp, s_bp, s_g;
static float h_amp, h_k, h_lp, h_lp2, h_g;
static float t_ph, t_hz, t_pe, t_amp, t_g;
static float w_p1, w_p2, w_amp, w_g, w_hz;
static float b_amp, b_ph, b_lp, b_g;
static float dc_x, dc_y;

static volatile float vis_amp[NV], vis_peak, vis_beat, vis_pulse, vis_sting;
static volatile uint8_t vis_note[NV], vis_pnote;
static volatile uint32_t vis_step;

/* ------------------------------------------------------------------------------------------------ the voices */
static void derive(void)
{
    const patch_t *p = &P;
    float a = time_of(p->attack) * 0.5f, d = time_of(p->decay) * 0.5f, r = time_of(p->release) * 0.5f, beat_s;
    uint32_t bpm = p->tempo < 40u ? 40u : p->tempo;
    D.ka = k_of_s(a);
    D.kd = k_of_s(d);
    D.kr = k_of_s(r);
    D.sus = (float)p->sustain * 0.01f;
    D.kfd = k_of_s(time_of(p->fdecay) * 0.4f);
    D.kfa = clampf(k_of_s(a * 0.8f) * (float)BLK, 0.002f, 0.5f);
    D.det = 1.0f + (float)p->detune * 0.000145f;   /* up to a quarter of a semitone apart */
    D.sub = (float)p->sub * 0.009f;
    D.piano = (float)p->piano * 0.01f;
    D.res = (float)p->reso * 0.038f;
    D.rv = (float)p->reverb * 0.011f;
    D.rv_fb = 0.78f + (float)p->reverb * 0.0018f;
    D.echo = (float)p->echo * 0.008f;
    D.fb = 0.25f + (float)p->echo * 0.004f;
    D.chorus = (float)p->chorus * 0.0075f;
    D.drift = (float)p->drift * 0.01f;
    D.step_inc = (float)bpm * 4.0f / 60.0f / SR;
    D.kit = (float)p->kit * 0.01f;
    D.pulse = (float)p->pulse * 0.0062f;
    D.ptone = (float)p->tone * 0.01f;
    D.kpd = k_of_s(0.05f + D.ptone * 0.25f) * (float)BLK;
    beat_s = 60.0f / (float)bpm;
    D.ec_len = (uint32_t)(beat_s * 0.75f * SR * 0.5f);              /* a dotted eighth, in half samples */
    if (D.ec_len > EC_N - 4u) D.ec_len = EC_N - 4u;
    D.wave = p->wave < N_WAVE ? p->wave : 0;
    D.pattern = p->pattern < N_PAT ? p->pattern : 0;
    D.poct = p->poct < N_OCT ? p->poct : 0;
    D.drums = p->drums < N_DRUMS ? p->drums : 0;
    D.chord = p->chord < N_CHORD ? p->chord : 0;
    D.meter = p->meter < N_METER ? p->meter : 0;
    D.bar_len = BAR_LEN[D.meter];
}
static void v_start(voice_t *v, uint32_t note, uint32_t vel, uint32_t fast)
{
    v->key = (uint8_t)note;
    v->vel = 0.35f + 0.65f * (float)vel * (1.0f / 127.0f);
    v->age = ++age_ctr;
    v->stage = 1;
    v->fast = (uint8_t)fast;
    v->vramp = 0.0f;
    v->pn = 1.0f;
    if (!v->amp) v->ph = v->ph2 = v->sph = 0.0f;
    v->drift = noise() * 0.15f;
    fenv_up = 1;
}
static void trig(uint32_t note, uint32_t vel, uint32_t fast)
{
    uint32_t i, best = 0, bestage = ~0u;
    if (note > 127u) return;
    for (i = 0; i < NV; i++) if (vo[i].key == note && vo[i].stage) { v_start(&vo[i], note, vel, fast); return; }
    for (i = 0; i < NV; i++) if (!vo[i].stage) { v_start(&vo[i], note, vel, fast); return; }
    for (i = 0; i < NV; i++) if (vo[i].stage >= 4u && vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    if (bestage == ~0u)
        for (i = 0; i < NV; i++) if (vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    v_start(&vo[best], note, vel, fast);
}
static void untrig(uint32_t note)
{
    uint32_t i;
    for (i = 0; i < NV; i++) if (vo[i].key == note && vo[i].stage && vo[i].stage != 4u) vo[i].stage = 4;
}
static void key_on(uint32_t note, uint32_t vel)
{
    const int8_t *c = CHORDS[D.chord];
    uint32_t i;
    chord_of[note & 127u] = (uint8_t)D.chord;
    for (i = 0; i < 3u && c[i] >= 0; i++) trig(note + (uint32_t)c[i], i ? vel * 7u / 8u : vel, 0);
}
static void key_off(uint32_t note)
{
    const int8_t *c = CHORDS[chord_of[note & 127u] < N_CHORD ? chord_of[note & 127u] : 0];
    uint32_t i;
    for (i = 0; i < 3u && c[i] >= 0; i++) untrig(note + (uint32_t)c[i]);
}
static void all_voices_off(void)
{
    uint32_t i;
    for (i = 0; i < NV; i++) if (vo[i].stage) vo[i].stage = 4;
}

/* ------------------------------------------------------------------------------------------------ the drums */
static void hit(uint32_t which, uint32_t arg, float g)
{
    switch (which) {
    case DRM_KICK: k_ph = 0.0f; k_pe = 1.0f; k_amp = 1.0f; k_click = 1.0f; k_g = g; k_dec = 0.99975f; k_hz = 48.0f; vis_beat = 1.0f; break;
    case DRM_HEART: k_ph = 0.0f; k_pe = 0.5f; k_amp = 1.0f; k_click = 0.15f; k_g = g; k_dec = 0.99955f; k_hz = 42.0f; vis_beat = 0.8f; break;
    case DRM_SNARE: s_tone = 1.0f; s_nz = 1.0f; s_g = g; break;
    case DRM_HAT: h_amp = 0.55f; h_k = k_of_s(0.03f); h_g = g; break;
    case DRM_OHAT: h_amp = 0.6f; h_k = k_of_s(0.18f); h_g = g; break;
    case DRM_TOM: {
        static const float TOM_HZ[8] = {260.0f, 220.0f, 180.0f, 150.0f, 120.0f, 100.0f, 82.0f, 68.0f};
        t_hz = TOM_HZ[arg & 7u]; t_pe = 1.0f; t_amp = 1.0f; t_g = g; break;
    }
    case DRM_TICK: w_p1 = w_p2 = 0.0f; w_amp = 1.0f; w_g = g; w_hz = arg ? 1.0f : 0.78f; break;
    case DRM_BOOM: b_amp = 1.0f; b_ph = 0.0f; b_g = g; k_ph = 0.0f; k_pe = 1.4f; k_amp = 1.0f; k_click = 1.0f; k_g = g;
                   k_dec = 0.99992f; k_hz = 32.0f; vis_beat = 1.0f; break;
    default: break;
    }
}
static void drums_step(uint32_t s)
{
    uint32_t bl = D.bar_len, q = D.meter == M_68 ? 6u : 4u, nb = bl / q, beat = s / q, sub = s % q, h2 = (bl / 2u) & ~1u;
    float g = D.kit;
    if (g <= 0.0f) return;
    switch (D.drums) {
    case DR_HEART:                              /* lub-dub, twice a bar */
        if (s == 0u || s == h2) hit(DRM_HEART, 0, g);
        if (s == 2u || s == h2 + 2u) hit(DRM_HEART, 0, g * 0.6f);
        break;
    case DR_CLOCK:                              /* tick, tock, on the eighths */
        if (!(s & 1u)) hit(DRM_TICK, (s >> 1) & 1u, g * ((s >> 1) & 1u ? 0.4f : 0.55f));
        if (s == 0u) hit(DRM_HEART, 0, g * 0.6f);
        break;
    case DR_STALK:
        if (s == 0u) hit(DRM_KICK, 0, g);
        if (s == q * (nb - 1u) + 2u) hit(DRM_KICK, 0, g * 0.7f);
        if (sub == 0u && beat == (nb > 2u ? 2u : 1u)) hit(DRM_SNARE, 0, g * 0.8f);
        if (s == bl - 1u) hit(DRM_TOM, 6, g * 0.6f);
        if (sub == 0u) hit(DRM_HAT, 0, g * 0.4f);
        break;
    case DR_MARCH: {                            /* the snare drum's march: da, da-da */
        uint32_t on = q == 6u ? !(sub & 1u) : (sub != 1u);
        if (on) hit(DRM_SNARE, 0, g * (sub == 0u ? 0.75f : 0.4f));
        if (s == 0u || (sub == 0u && beat == nb / 2u)) hit(DRM_KICK, 0, g);
        if (s == bl - 2u) hit(DRM_TOM, 4, g * 0.6f);
        break;
    }
    case DR_DRIVE:                              /* the kick on every beat, the snare on the back ones */
        if (sub == 0u) hit(DRM_KICK, 0, g);
        if (sub == 0u && (beat & 1u)) hit(DRM_SNARE, 0, g);
        if (s == bl - 2u) hit(DRM_OHAT, 0, g * 0.55f);
        else if (!(s & 1u)) hit(DRM_HAT, 0, g * (sub == 0u ? 0.6f : 0.45f));
        break;
    default: break;
    }
}

/* ------------------------------------------------------------------------------------------------ the pulse */
static void pulse_note(uint32_t note, uint32_t gate, float acc)
{
    pv.inc = note_hz((float)note + bend) / SR;
    pv.fe = 1.0f;
    pv.acc = acc;
    pv.pn = 1.0f;
    pv.on = 1;
    pv.gate = gate;
    vis_pulse = acc;
    vis_pnote = (uint8_t)note;
}
static const uint8_t G8[8] = {0, 1, 2, 0, 1, 2, 0, 1}, G10[10] = {0, 1, 2, 0, 1, 0, 1, 2, 0, 1}, G6[6] = {0, 1, 2, 0, 1, 2};
static void pulse_step(uint32_t s)
{
    uint32_t bl = D.bar_len, e = s >> 1, ev = !(s & 1u), g;
    int32_t off = -1, root;
    float step_s = 1.0f / D.step_inc, gate = 0.55f, acc = 0.75f;
    if (D.pulse <= 0.0f || !n_held) return;
    switch (D.pattern) {
    case P_EIGHTHS: if (ev) { off = 0; gate = 1.1f; acc = (s % (D.meter == M_68 ? 6u : 4u)) ? 0.7f : 1.0f; } break;
    case P_SIXTEENS: off = 0; acc = (s & 3u) ? 0.6f : 1.0f; break;
    case P_OCTAVES: if (ev) { off = (e & 1u) ? 12 : 0; gate = 1.0f; acc = (e & 1u) ? 0.7f : 1.0f; } break;
    case P_THREE2:                              /* eighths in groups of three and two, the first low, the rest up */
        if (ev) {
            g = bl == 20u ? G10[e % 10u] : bl == 12u ? G6[e % 6u] : G8[e % 8u];
            off = g ? 12 : 0;
            gate = 1.2f;
            acc = g ? 0.7f : 1.0f;
        }
        break;
    case P_HALF: if (ev) { off = (e & 2u) ? 1 : 0; gate = 1.4f; acc = (e & 1u) ? 0.65f : 0.95f; } break;
    case P_ARP: off = (int32_t)held[arp_i++ % n_held] - (int32_t)held[0]; acc = (s & 3u) ? 0.6f : 0.9f; break;
    case P_DRONE: if (s == 0u) { off = 0; gate = (float)bl * 0.9f; acc = 0.8f; } break;
    case P_GALLOP: if ((s & 3u) != 1u) { off = 0; gate = 0.5f; acc = (s & 3u) ? 0.65f : 1.0f; } break;
    default: break;
    }
    if (off < 0) return;
    pv.gate = 0;
    root = held[0];
    {
        int32_t lo = D.poct == O_LOW ? 28 : D.poct == O_MID ? 40 : 52;
        while (root >= lo + 12) root -= 12;
        while (root < lo) root += 12;
    }
    pulse_note((uint32_t)(root + off), (uint32_t)(step_s * gate), acc);
}

/* ------------------------------------------------------------------------------------------------ the keys held */
static void held_add(uint32_t note)
{
    uint32_t i, j;
    for (i = 0; i < n_held; i++) if (held[i] == note) return;
    if (n_held >= 128u) return;
    for (i = 0; i < n_held && held[i] < note; i++) {}
    for (j = n_held; j > i; j--) held[j] = held[j - 1u];
    held[i] = (uint8_t)note;
    n_held++;
}
static void held_del(uint32_t note)
{
    uint32_t i, j;
    for (i = 0; i < n_held; i++)
        if (held[i] == note) {
            for (j = i; j + 1u < n_held; j++) held[j] = held[j + 1u];
            n_held--;
            return;
        }
}
FI uint32_t phys_has(uint32_t n) { return phys[n >> 5] >> (n & 31u) & 1u; }

/* ------------------------------------------------------------------------------------------------ the clock */
static void on_step(void)
{
    uint32_t s = step + 1u;
    if (s >= D.bar_len) { s = 0; bar++; }
    step = s;
    vis_step = s;
    if (run) drums_step(s);
    pulse_step(s);
}
static void restart_clock(void) { step = D.bar_len - 1u; step_ph = 0.999f; arp_i = 0; }
static void sting(uint32_t base)
{
    static const int8_t CL[5] = {-12, -11, -6, 0, 1};       /* a minor ninth on a tritone, low and loud */
    uint32_t i;
    for (i = 0; i < 5u; i++) {
        sting_n[i] = (uint8_t)((int32_t)base + CL[i]);
        trig(sting_n[i], 127, 1);
    }
    sting_cnt = (int32_t)(0.7f * SR);
    hit(DRM_BOOM, 0, 1.0f);
    hit(DRM_TOM, 7, 0.9f);
    s_tone = 0.6f; s_nz = 1.0f; s_g = 0.9f;
    vis_sting = 1.0f;
}
static void events(void)
{
    while (evr != evw) {
        uint32_t k = evq[evr & 63u].k, a = evq[evr & 63u].a, b = evq[evr & 63u].b, i;
        evr++;
        switch (k) {
        case EV_ON:
            if (hold && !ped && !n_phys) {
                for (i = 0; i < n_held; i++) key_off(held[i]);
                n_held = 0;
            }
            if (!phys_has(a)) { phys[a >> 5] |= 1u << (a & 31u); n_phys++; }
            if (D.pulse > 0.0f && !n_held && !run && !pending_steps) restart_clock();
            held_add(a);
            key_on(a, b);
            break;
        case EV_OFF:
            if (phys_has(a)) { phys[a >> 5] &= ~(1u << (a & 31u)); n_phys--; }
            if (hold) break;
            held_del(a);
            key_off(a);
            break;
        case EV_HOLD:                           /* a: on or off; 2: from the pedal (CC 64), else REC */
            if (a & 2u) ped = a & 1u; else latch = a & 1u;
            hold = latch | ped;
            if (!hold)
                for (i = 0; i < n_held;) {
                    if (phys_has(held[i])) { i++; continue; }
                    key_off(held[i]);
                    held_del(held[i]);
                }
            break;
        case EV_RUN:
            run = a;
            if (a) { restart_clock(); bar = ~0u; }
            break;
        case EV_DRUM: hit(a & 15u, a >> 4, (float)b * (1.0f / 100.0f)); break;
        case EV_PON: trig(a, b, 0); break;                       /* the intro's: the synth only */
        case EV_POFF: untrig(a); break;
        case EV_PNOTE: pulse_note(a, (uint32_t)b * 441u, b > 30u ? 1.0f : 0.7f); break;
        case EV_STING: sting(a ? a : (n_held ? held[0] : 45u)); break;
        case EV_ALLOFF:
            all_voices_off();
            n_held = 0;
            phys[0] = phys[1] = phys[2] = phys[3] = 0;
            n_phys = 0;
            pv.on = 0;
            break;
        default: break;
        }
    }
}

/* ------------------------------------------------------------------------------------------------ render */
/* voices j0..j1-1 through n samples into xb (the oscillators) and xpb (the piano): on core 0, and half of them on core 1
 * while core 0 does the other half (H->c1_run), when the host has one that takes jobs */
static void voices(uint32_t j0, uint32_t j1, uint32_t n, float w, float *xb, float *xpb)
{
    uint32_t i, j;
    for (i = 0; i < n; i++) { xb[i] = 0.0f; xpb[i] = 0.0f; }
    const uint32_t wave = D.wave;
    const float ka = D.ka, kd = D.kd, kr = D.kr, sus = D.sus, det = D.det, sub = D.sub, piano = D.piano;
    for (j = j0; j < j1; j++) {
        voice_t *v = &vo[j];
        float ph, ph2, sph, amp, pn, vel, dt, dt2, idt, kat;
        uint32_t stage;
        if (!v->stage) continue;
        ph = v->ph; ph2 = v->ph2; sph = v->sph; amp = v->amp; pn = v->pn; vel = v->vel; stage = v->stage;
        dt = v->inc; dt2 = dt * det; idt = v->idt; kat = v->fast ? 0.02f : ka;
        for (i = 0; i < n; i++) {
            float o, a, b;
            switch (stage) {
            case 1: amp += (1.2f - amp) * kat; if (amp >= 1.0f) { amp = 1.0f; stage = 2; } break;
            case 2: amp += (sus - amp) * kd; if (amp - sus < 0.001f) stage = 3; break;
            case 3: amp = sus; if (sus <= 0.0005f) { amp = 0.0f; stage = 5; } break;
            case 4: amp -= amp * kr; if (amp < 0.0003f && pn < 0.002f) { amp = 0.0f; stage = 0; } break;
            default: amp = 0.0f; if (pn < 0.002f || piano <= 0.0f) stage = 0; break;
            }
            if (!stage) break;
            ph += dt; if (ph >= 1.0f) ph -= 1.0f;
            ph2 += dt2; if (ph2 >= 1.0f) ph2 -= 1.0f;
            if (amp >= 0.0003f) {           /* (below: only the piano still rings, no oscillators to make) */
                switch (wave) {
                case W_SAW: a = saw(ph, dt, idt); b = saw(ph2, dt2, idt); break;
                case W_SQUARE: a = pulse(ph, 0.5f, dt, idt); b = pulse(ph2, 0.5f, dt2, idt); break;
                case W_SAWSQ: a = saw(ph, dt, idt); b = pulse(ph2, 0.5f, dt2, idt); break;
                default: a = pulse(ph, w, dt, idt); b = saw(ph2, dt2, idt); break;   /* PWM: a pulse that breathes, a saw beside it */
                }
                o = (a + b) * 0.5f;
                if (sub > 0.0f) {
                    sph += dt * 0.5f; if (sph >= 1.0f) sph -= 1.0f;
                    o += fsin1(sph) * sub;
                }
                xb[i] += o * amp * vel;
            }
            /* the piano: a struck sine on a sine, brighter as it starts, and a high partial that goes first */
            if (piano > 0.0f && pn > 0.002f && dt < 0.1f) {
                float m = fsin1(ph) * pn * 0.35f;
                o = fsin1(wrapm(ph + m));
                if (pn > 0.25f) o += fsin1(fracp(ph * 4.0f)) * pn * pn * 0.18f;
                xpb[i] += o * pn * vel;
            }
        }
        v->ph = ph; v->ph2 = ph2; v->sph = sph; v->amp = amp; v->stage = (uint8_t)stage;
    }
}
static struct { uint32_t n; float w; } vjob;
static float xb1[BLK], xpb1[BLK];
static void voices_c1(uint32_t arg) { (void)arg; voices(NV / 2u, NV, vjob.n, vjob.w, xb1, xpb1); }
static uint8_t c1_ok = 1;                       /* 0: core 1 missed a job's deadline, the host holds it now */

static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j;
    float cut_note, g, fk, peak = 0.0f, vib, wow, w, kfd = 1.0f - D.kfd * (float)BLK, pf, pdmp, pbell, pidt, xb[BLK], xpb[BLK];
    int midi_clk = sample_ctr - clk_seen < 22050u && clk_seen;

    if (sting_cnt > 0 && (sting_cnt -= (int32_t)n) <= 0) for (i = 0; i < 5u; i++) untrig(sting_n[i]);
    if (kfd < 0.0f) kfd = 0.0f;
    vib_ph = wrap1(vib_ph + 5.2f * (float)BLK / SR);
    pwm_ph = wrap1(pwm_ph + 0.33f * (float)BLK / SR);
    wow_ph = wrap1(wow_ph + 0.55f * (float)BLK / SR);
    vib = fsin1(vib_ph) * wheel * 0.6f;
    wow = fsin1(wow_ph) * D.drift * 0.09f;
    w = 0.5f + 0.38f * fsin1(pwm_ph);
    for (j = 0; j < NV; j++) {
        voice_t *v = &vo[j];
        float hz;
        if (!v->stage) continue;
        if (v->vramp < 1.0f) v->vramp += (float)BLK / (0.6f * SR);
        v->drift += noise() * 0.012f - v->drift * 0.004f;      /* each oscillator wanders on its own */
        hz = note_hz((float)v->key + bend + vib * v->vramp + wow + v->drift * D.drift);
        v->inc = clampf(hz / SR, 0.00001f, 0.45f);
        v->idt = 1.0f / v->inc;
        v->pn *= v->stage == 4u ? 0.93f : 0.99935f - (float)v->key * 0.000004f;   /* the piano: dampers on release */
    }
    /* the filter's envelope: up with the attack, down with DECAY */
    if (fenv_up) { fenv += (1.0f - fenv) * D.kfa; if (fenv > 0.97f) fenv_up = 0; }
    else fenv *= kfd;
    cut_note = 20.0f + (float)P.cutoff * 1.05f + fenv * (float)P.env * 0.7f;
    g = em1(2.0f * PI * note_hz(clampf(cut_note, 10.0f, 130.0f)) / (2.0f * SR));
    if (g > 0.9f) g = 0.9f;
    fk = D.res;
    /* the pulse's filter, a block at a time */
    pv.fe -= pv.fe * D.kpd;
    pv.pn *= 0.9985f;
    pf = 2.0f * PI * note_hz(clampf(30.0f + D.ptone * 55.0f + pv.fe * pv.acc * 40.0f, 20.0f, 118.0f)) / SR;
    if (pf > 0.85f) pf = 0.85f;
    pdmp = 0.55f;
    pidt = 1.0f / (pv.inc > 0.00001f ? pv.inc : 0.00001f);
    pbell = D.piano * pv.pn * 0.9f;

    /* the step clock first, for the block: what a step starts begins with it (16 samples, 0.36 ms) */
    if (!midi_clk)
        for (i = 0; i < n; i++) {
            step_ph += D.step_inc;
            if (step_ph >= 1.0f) { step_ph -= 1.0f; on_step(); }
        }
    /* the voices, each through the whole block at once, into xb / xpb */
    {
        int c1 = 0;
        if (c1_ok && HB_HOST_HAS(H, c1_wait)) { vjob.n = n; vjob.w = w; c1 = H->c1_run(voices_c1, 0); }
        voices(0, c1 ? NV / 2u : NV, n, w, xb, xpb);
        if (c1) {
            if (H->c1_wait() != 0) { c1_ok = 0; voices(NV / 2u, NV, n, w, xb1, xpb1); }   /* (on, from where it left) */
            for (i = 0; i < n; i++) { xb[i] += xb1[i]; xpb[i] += xpb1[i]; }
        }
    }

    for (i = 0; i < n; i++) {
        float x = xb[i], xp = xpb[i], l, r, d, s, rin;
        if (pv.gate && !--pv.gate) pv.on = 0;
        x *= 0.3f;
        for (j = 0; j < 2; j++) {
            float in = sat(x * (1.0f + 0.4f * fk) - fk * f4);
            f1 += g * (in - f1);
            f2 += g * (f1 - f2);
            f3 += g * (f2 - f3);
            f4 += g * (f3 - f4);
        }
        s = f4 + xp * 0.22f * D.piano;
        d = s - dc_x + 0.9975f * dc_y; dc_x = s; dc_y = d; s = d * chvol;
        l = r = s;
        /* the chorus: two taps swinging against each other */
        if (D.chorus > 0.0f) {
            float lf, dl, dr, fr, tl, tr;
            uint32_t il, ir;
            ch_buf[ch_w & (CH_N - 1u)] = s;
            ch_lfo = wrap1(ch_lfo + 0.5f * ISR);
            lf = ch_lfo < 0.5f ? ch_lfo * 4.0f - 1.0f : 3.0f - ch_lfo * 4.0f;
            dl = 320.0f + 120.0f * lf;
            dr = 320.0f - 120.0f * lf;
            il = (uint32_t)dl; fr = dl - (float)il;
            tl = ch_buf[(ch_w - il) & (CH_N - 1u)] * (1.0f - fr) + ch_buf[(ch_w - il - 1u) & (CH_N - 1u)] * fr;
            ir = (uint32_t)dr; fr = dr - (float)ir;
            tr = ch_buf[(ch_w - ir) & (CH_N - 1u)] * (1.0f - fr) + ch_buf[(ch_w - ir - 1u) & (CH_N - 1u)] * fr;
            ch_w++;
            l += tl * D.chorus;
            r += tr * D.chorus;
        }
        /* the pulse: a saw and a square, a little apart, through a two-pole low-pass; the bell over it */
        rin = s;
        if (pv.on || pv.amp > 0.0003f) {
            float dt = pv.inc, idt = pidt, o, hp;
            if (pv.on) pv.amp += (1.0f - pv.amp) * 0.08f; else pv.amp *= 0.9975f;
            pv.ph += dt; if (pv.ph >= 1.0f) pv.ph -= 1.0f;
            pv.ph2 += dt * 1.003f; if (pv.ph2 >= 1.0f) pv.ph2 -= 1.0f;
            o = saw(pv.ph, dt, idt) * 0.6f + pulse(pv.ph2, 0.5f, dt * 1.003f, idt) * 0.45f;
            pv.lp += pf * pv.bp;
            hp = o - pv.lp - pdmp * pv.bp;
            pv.bp += pf * hp;
            o = pv.lp;
            if (pbell > 0.002f) o += fsin1(wrapm(pv.ph + fsin1(pv.ph) * pv.pn * 0.4f)) * pbell;
            d = sat(o * 0.9f) * pv.amp * (0.55f + 0.45f * pv.acc) * D.pulse * chvol;
            l += d; r += d;
            rin += d * 0.6f;
        }
        /* the drums */
        if (k_amp > 0.0005f) {
            float hz = k_hz + 120.0f * k_pe;
            k_ph = wrap1(k_ph + hz * ISR);
            k_pe *= 0.9985f;
            k_amp *= k_dec;
            d = (fsin1(k_ph) * k_amp + noise() * k_click * 0.2f) * k_g * 0.9f;
            k_click *= 0.93f;
            l += d; r += d;
            rin += d * 0.15f;
        }
        if (s_nz > 0.0005f) {                   /* two tones and a noise tail, into the hall */
            float z = noise(), hp;
            s_p1 = wrap1(s_p1 + 180.0f * ISR);
            s_p2 = wrap1(s_p2 + 330.0f * ISR);
            d = (fsin1(s_p1) + 0.6f * fsin1(s_p2)) * s_tone * 0.4f;
            s_tone *= 0.999f;
            hp = z - s_lp - 0.7f * s_bp;
            s_bp += 0.3f * hp;
            s_lp += 0.3f * s_bp;
            d += (s_bp * 0.6f + z * 0.25f) * s_nz;
            s_nz *= 0.99975f;
            d *= s_g * 0.5f;
            l += d * 0.9f; r += d;
            rin += d * 0.9f;
        }
        if (h_amp > 0.0005f) {
            float z = noise(), hp;
            h_lp += (z - h_lp) * 0.45f;
            hp = z - h_lp;
            h_lp2 += (hp - h_lp2) * 0.6f;
            d = h_lp2 * h_amp * h_g * 0.28f;
            h_amp -= h_amp * h_k;
            l += d * 0.7f; r += d;
        }
        if (t_amp > 0.0005f) {                  /* the tom: a sine falling, into the hall too */
            t_ph = wrap1(t_ph + t_hz * (1.0f + 0.7f * t_pe) * ISR);
            t_pe *= 0.9996f;
            t_amp *= 0.99987f;
            d = (fsin1(t_ph) + noise() * 0.04f) * t_amp * t_g * 0.65f;
            l += d * 1.1f; r += d * 0.8f;
            rin += d * 0.6f;
        }
        if (w_amp > 0.0005f) {                  /* the tick: a woodblock, two high tones, gone in 30 ms */
            w_p1 = wrap1(w_p1 + 2150.0f * w_hz * ISR);
            w_p2 = wrap1(w_p2 + 1380.0f * w_hz * ISR);
            d = (fsin1(w_p1) * 0.7f + fsin1(w_p2)) * w_amp * w_g * 0.3f;
            w_amp *= 0.9982f;
            l += d * 0.8f; r += d * 1.1f;
            rin += d * 0.5f;
        }
        if (b_amp > 0.0005f) {                  /* the stinger's boom: dark noise, swelling into the hall */
            b_lp += (noise() - b_lp) * 0.04f;
            d = b_lp * b_amp * b_g * 2.2f;
            b_amp *= 0.99993f;
            l += d; r += d;
            rin += d * 1.5f;
        }
        /* the echo, dotted eighths, ping-pong, at half rate; and the hall, at half rate too */
        ec_acc += (l + r) * 0.25f;
        rv_acc += rin * 0.5f;
        if ((half ^= 1u) == 0u) {
            if (D.echo > 0.0f) {
                float in = ec_acc, rl, rr;
                uint32_t rd = (ec_w - D.ec_len) & (EC_N - 1u);
                rl = (float)ec_l[rd] * (1.0f / 32768.0f);
                rr = (float)ec_r[rd] * (1.0f / 32768.0f);
                ec_l[ec_w & (EC_N - 1u)] = (int16_t)(clampf(in + rr * D.fb, -0.99f, 0.99f) * 32767.0f);
                ec_r[ec_w & (EC_N - 1u)] = (int16_t)(clampf(rl * D.fb, -0.99f, 0.99f) * 32767.0f);
                ec_w++;
                ec_ol = rl; ec_or = rr;
            }
            if (D.rv > 0.0f) {
                float in = rv_acc * 0.03f, acc = 0.0f, t;
                uint32_t c;
                for (c = 0; c < 4u; c++) {
                    float *bb = RV_CB[c], y = bb[rv_ci[c]];
                    rv_lp[c] += 0.42f * (y - rv_lp[c]);
                    bb[rv_ci[c]] = in + rv_lp[c] * D.rv_fb + DNZ;
                    if (++rv_ci[c] >= RV_C[c]) rv_ci[c] = 0;
                    acc += y;
                }
                rv_ol = acc;
                for (c = 0; c < 2u; c++) {
                    float *bb = RV_AB[c], y = bb[rv_ai[c]];
                    t = rv_ol;
                    bb[rv_ai[c]] = t + y * 0.5f;
                    if (++rv_ai[c] >= RV_A[c]) rv_ai[c] = 0;
                    rv_ol = y - t;
                }
                rv_or = acc;
                for (c = 2; c < 4u; c++) {
                    float *bb = RV_AB[c], y = bb[rv_ai[c]];
                    t = rv_or;
                    bb[rv_ai[c]] = t + y * 0.5f;
                    if (++rv_ai[c] >= RV_A[c]) rv_ai[c] = 0;
                    rv_or = y - t;
                }
            }
            ec_acc = rv_acc = 0.0f;
        }
        if (D.echo > 0.0f) {
            ec_sl += (ec_ol - ec_sl) * 0.3f;
            ec_sr += (ec_or - ec_sr) * 0.3f;
            l += ec_sl * D.echo;
            r += ec_sr * D.echo;
        }
        if (D.rv > 0.0f) {
            rv_sl += (rv_ol - rv_sl) * 0.4f;
            rv_sr += (rv_or - rv_sr) * 0.4f;
            l += rv_sl * D.rv;
            r += rv_sr * D.rv;
        }
        l = sat(l * 0.85f) * 30000.0f;              /* (FOG BANK's minor chords and reverb reached the soft clip's top) */
        r = sat(r * 0.85f) * 30000.0f;
        if (fabsf_(l) > peak) peak = fabsf_(l);
        out[2 * i] += (int32_t)l;
        out[2 * i + 1u] += (int32_t)r;
    }
    sample_ctr += n;
    vis_peak = peak * (1.0f / 30000.0f);
    for (j = 0; j < NV; j++) {
        vis_amp[j] = vo[j].stage ? (vo[j].amp + vo[j].pn * D.piano * 0.5f) * vo[j].vel : 0.0f;
        vis_note[j] = vo[j].key;
    }
    if (vis_beat > 0.0f) vis_beat *= 0.9975f;  /* about 150 ms (a block is 16 samples) */
    if (vis_pulse > 0.0f) vis_pulse *= 0.9968f;
    if (vis_sting > 0.0f) vis_sting *= 0.99935f;   /* about 0.6 s */
}
#ifdef CARP_PROFILE                             /* a build to measure with: render's share of the chip, on the screen */
static volatile uint32_t prof_now, prof_max;
#endif
/* denormals: a filter or an effect left ringing down to nothing sinks into numbers the FPU takes many cycles
 * over; once a block, what is that small becomes 0 (and DNZ keeps each feedback buffer just above them) */
FI float dnz(float x) { return x > -1e-15f && x < 1e-15f ? 0.0f : x; }
static void flush_states(void)
{
    uint32_t i;
    f1 = dnz(f1);
    f2 = dnz(f2);
    f3 = dnz(f3);
    f4 = dnz(f4);
    fenv = dnz(fenv);
    ec_ol = dnz(ec_ol);
    ec_or = dnz(ec_or);
    ec_sl = dnz(ec_sl);
    ec_sr = dnz(ec_sr);
    rv_acc = dnz(rv_acc);
    rv_ol = dnz(rv_ol);
    rv_or = dnz(rv_or);
    rv_sl = dnz(rv_sl);
    rv_sr = dnz(rv_sr);
    k_amp = dnz(k_amp);
    s_lp = dnz(s_lp);
    s_bp = dnz(s_bp);
    h_amp = dnz(h_amp);
    h_lp = dnz(h_lp);
    h_lp2 = dnz(h_lp2);
    t_amp = dnz(t_amp);
    w_amp = dnz(w_amp);
    b_amp = dnz(b_amp);
    b_lp = dnz(b_lp);
    dc_x = dnz(dc_x);
    dc_y = dnz(dc_y);
    for (i = 0; i < sizeof rv_lp / sizeof(float); i++) ((float *)rv_lp)[i] = dnz(((float *)rv_lp)[i]);
    pv.fe = dnz(pv.fe);
    pv.pn = dnz(pv.pn);
    pv.amp = dnz(pv.amp);
    k_pe = dnz(k_pe);
    k_click = dnz(k_click);
    s_tone = dnz(s_tone);
    s_nz = dnz(s_nz);
    t_pe = dnz(t_pe);
    vis_beat = dnz(vis_beat);
    vis_pulse = dnz(vis_pulse);
    vis_sting = dnz(vis_sting);
    for (i = 0; i < NV; i++) { vo[i].pn = dnz(vo[i].pn); }
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o;
#ifdef CARP_PROFILE
    uint32_t t0 = H->ticks();
#endif
    if (derived_rev != patch_rev) {
        derived_rev = patch_rev;
        derive();
        if (step >= D.bar_len) step = D.bar_len - 1u;
    }
    events();
    while (pending_steps) { pending_steps--; on_step(); }
    flush_states();
    for (o = 0; o < n; o += BLK) block(out + 2u * o, n - o < BLK ? n - o : BLK);
#ifdef CARP_PROFILE
    {   /* ticks are 24 MHz: n frames have n / 44100 s */
        uint32_t pct = (H->ticks() - t0) * 100u / (n * 544u);
        prof_now = pct;
        if (pct > prof_max) prof_max = pct;
    }
#endif
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x31505243u                   /* "CRP1" */
#define BANK_MAGIC 0x42505243u                  /* "CRPB" */
static struct { uint32_t magic; uint8_t preset, oct, page, next; patch_t p; } set;   /* next: the USER slot SAVE takes next (bits 0, 1), those it took (2..5) */
static struct { uint32_t magic; patch_t p[N_USER]; } bank;
static uint32_t save_slot(void);
static uint32_t dirty, t_save, t_name;
enum { PG_OSC, PG_FILTER, PG_AMP, PG_PULSE, PG_FX, PG_BEAT, N_PAGES };
static void touched(void) { dirty = 1; t_save = H->ms(); patch_rev++; }
static void show_name(void)
{
    static char s[32];
    char *d = s;
    const char *a = "CARPENTERIAN ";
    while (*a) *d++ = *a++;
    a = P.name;
    while (*a && d < s + 31) *d++ = *a++;
    *d = 0;
    if (HB_HOST_HAS(H, sound_name)) H->sound_name(s);
}
static void load_preset(uint32_t i)
{
    set.preset = (uint8_t)i;
    P = i < N_PRESETS ? PRESETS[i] : bank.p[(i - N_PRESETS) % N_USER];
    P.name[12] = 0;
    set.p = P;
    t_name = H->ms();
    show_name();
    touched();
}

/* ------------------------------------------------------------------------------------------------ colours, font */
#define C_BLACK 0x0000u
#define C_WHITE 0xFFFFu
#define C_BONE HB_RGB(235, 225, 205)
#define C_GREY HB_RGB(140, 132, 128)
#define C_DIM HB_RGB(45, 14, 10)
#define C_RED HB_RGB(215, 30, 20)
#define C_ORANGE HB_RGB(255, 100, 24)
#define C_AMBER HB_RGB(255, 170, 40)
#define SW(c) ((uint16_t)(((uint32_t)(c) >> 8) | ((uint32_t)(c) << 8)))   /* as blit() takes it */
static const uint16_t BAR_C[4] = {HB_RGB(255, 100, 24), HB_RGB(215, 30, 20), HB_RGB(255, 150, 50), HB_RGB(180, 20, 30)};
FI uint16_t dimc(uint16_t c, uint32_t q)      /* c at q/8 */
{
    uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    return (uint16_t)(((r * q >> 3) << 11) | ((g * q >> 3) << 5) | (b * q >> 3));
}
FI uint16_t mixc(uint16_t a, uint16_t b, uint32_t q)   /* a towards b by q/16 */
{
    uint32_t ar = (a >> 11) & 31u, ag = (a >> 5) & 63u, ab = a & 31u, br = (b >> 11) & 31u, bg = (b >> 5) & 63u, bb = b & 31u;
    ar = (ar * (16u - q) + br * q) >> 4; ag = (ag * (16u - q) + bg * q) >> 4; ab = (ab * (16u - q) + bb * q) >> 4;
    return (uint16_t)(ar << 11 | ag << 5 | ab);
}
static uint16_t rgbf(float r, float g, float b)
{
    return HB_RGB((uint32_t)clampf(r, 0.0f, 255.0f), (uint32_t)clampf(g, 0.0f, 255.0f), (uint32_t)clampf(b, 0.0f, 255.0f));
}
static const uint8_t FONT[][5] = {             /* 5 x 7, a column a byte, the top row bit 0 */
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41},
    {0x7F, 0x09, 0x09, 0x09, 0x01}, {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41},
    {0x7F, 0x40, 0x40, 0x40, 0x40}, {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E},
    {0x7F, 0x09, 0x19, 0x29, 0x46}, {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F},
    {0x63, 0x14, 0x08, 0x14, 0x63}, {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43},
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39},
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36},
    {0x06, 0x49, 0x49, 0x29, 0x1E},
    {0x08, 0x08, 0x08, 0x08, 0x08}, {0x40, 0x30, 0x08, 0x06, 0x01}, {0x08, 0x08, 0x3E, 0x08, 0x08},
    {0x00, 0x60, 0x60, 0x00, 0x00}, {0x7F, 0x3E, 0x1C, 0x08, 0x00},
};
static const uint8_t *glyph(char c)
{
    if (c >= 'A' && c <= 'Z') return FONT[c - 'A' + 1];
    if (c >= '0' && c <= '9') return FONT[c - '0' + 27];
    if (c == '-') return FONT[37];
    if (c == '/') return FONT[38];
    if (c == '+') return FONT[39];
    if (c == '.') return FONT[40];
    if (c == '>') return FONT[41];
    return FONT[0];
}
static uint32_t lit(const char *s, uint32_t len, int32_t col, int32_t row)
{
    if (col < 0 || row < 0 || row > 6 || (uint32_t)col >= len * 6u || col % 6 == 5) return 0;
    return glyph(s[col / 6])[col % 6] >> row & 1u;
}

/* ------------------------------------------------------------------------------------------------ the picture */
static uint16_t strip[240 * 16];               /* a strip of the screen, drawn here, then blit() */
FI uint32_t art_ix(int32_t x, int32_t y)
{
    uint8_t b;
    if (x < 0) x = 0;
    if (x >= ART_W) x = ART_W - 1;
    b = ART_PX[(uint32_t)(y * ART_W + x) >> 1];
    return (x & 1) ? b & 15u : (uint32_t)b >> 4;
}
FI uint32_t nib(const uint8_t *m, uint32_t w, int32_t x, int32_t y)
{
    uint8_t b = m[((uint32_t)y * w + (uint32_t)x) >> 1];
    return (x & 1) ? b & 15u : (uint32_t)b >> 4;
}
FI uint32_t fog_at(int32_t u, int32_t v) { return nib(FOG, FOG_N, u & (FOG_N - 1), v & (FOG_N - 1)); }

/* what a frame of the street looks like: its colours lit, fogged and glowing, worked out once a frame
 * lut[colour][fog 0..7][glow 0..3]; the moon's colours apart */
static uint16_t lut[16][8][4], moon_c[16];
static uint8_t fog_row[ART_H];                 /* how much fog each row of the picture takes, 0..64 */
static uint8_t glow_x[240];                    /* the notes' light, a column at a time, 0..3 */
static int32_t fog_u1, fog_u2;
static struct { float bright, warm, moon, fog, sting; } L;
static void build_lut(void)
{
    uint32_t i, f, gl;
    static const float FOG_RGB[3] = {78.0f, 88.0f, 108.0f}, GLOW_RGB[3] = {255.0f, 125.0f, 45.0f}, RED[3] = {225.0f, 20.0f, 10.0f};
    for (i = 0; i < 16u; i++) {
        float c[3], k = (ART_WARM >> i & 1u) ? L.warm : 1.0f;
        uint32_t ch;
        for (ch = 0; ch < 3u; ch++) c[ch] = (float)ART_RGB[i][ch] * k;
        for (f = 0; f < 8u; f++)
            for (gl = 0; gl < 4u; gl++) {
                float t = (float)f * (1.0f / 11.0f), o[3];
                for (ch = 0; ch < 3u; ch++) {
                    float fc = FOG_RGB[ch] + GLOW_RGB[ch] * (float)gl * 0.21f * (0.4f + t);
                    o[ch] = c[ch] * (1.0f - t) + fc * t;
                    o[ch] = (o[ch] + (RED[ch] - o[ch]) * L.sting * 0.6f) * L.bright;
                }
                lut[i][f][gl] = rgbf(o[0], o[1], o[2]);
            }
        moon_c[i] = rgbf((c[0] + (255.0f - c[0]) * L.moon) * L.bright, (c[1] + (250.0f - c[1]) * L.moon) * L.bright,
                         (c[2] + (225.0f - c[2]) * L.moon) * L.bright);
    }
    for (i = 0; i < ART_H; i++) {
        float pr = i < 112u ? 0.0f : i < 170u ? (float)(i - 112u) * (1.0f / 58.0f) : 1.0f - (float)(i - 170u) * 0.005f;
        fog_row[i] = (uint8_t)(clampf(pr * L.fog, 0.0f, 1.0f) * 64.0f);
    }
}
FI uint16_t scene_px(int32_t ax, int32_t ay, uint32_t gl)
{
    uint32_t ix = art_ix(ax, ay), f = 0, k = fog_row[ay];
    if (ix >= 13u && ax >= MOON_X0 && ax < MOON_X1 && ay >= MOON_Y0 && ay < MOON_Y1) return moon_c[ix];
    if (k) {
        int32_t n = (int32_t)fog_at((ax >> 2) + fog_u1, ay >> 2) + (int32_t)fog_at((ax >> 1) - fog_u2, (ay >> 1) + 21) - 4;
        if (n > 0) { f = (uint32_t)n * k >> 7; if (f > 7u) f = 7u; }
    }
    return lut[ix][f][f ? gl : 0u];
}
/* the notes' light: a soft pool under each note that sounds, where it would sit on a keyboard */
static float gw[24];
static void glow_add(int32_t c, float v)
{
    static const float SPREAD[5] = {0.35f, 0.75f, 1.0f, 0.75f, 0.35f};
    int32_t k;
    for (k = 0; k < 5; k++) {
        int32_t i = c + k - 2;
        if (i >= 0 && i < 24 && gw[i] < v * SPREAD[k]) gw[i] = v * SPREAD[k];
    }
}
static void glow_columns(void)
{
    uint32_t j, x;
    for (j = 0; j < 24u; j++) gw[j] *= 0.8f;
    for (j = 0; j < NV; j++) {
        float a = vis_amp[j];
        int32_t c;
        if (a <= 0.02f) continue;
        c = ((int32_t)vis_note[j] - 36) * 24 / 48;
        glow_add(c, a * 3.2f);
    }
    if (vis_pulse > 0.05f) glow_add(((int32_t)vis_pnote - 24) * 24 / 48, vis_pulse * 3.5f);
    for (x = 0; x < 240u; x++) {
        float p = (float)x * (24.0f / 240.0f) - 0.5f, a, b, v;
        int32_t i = ifloor(p);
        float t = p - (float)i;
        a = gw[i < 0 ? 0 : i > 23 ? 23 : i];
        b = gw[i + 1 < 0 ? 0 : i + 1 > 23 ? 23 : i + 1];
        v = a + (b - a) * t;
        glow_x[x] = (uint8_t)clampf(v, 0.0f, 3.0f);
    }
}
FI uint32_t hash32(uint32_t h) { h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16; return h; }

/* the intro: a frame at time t (ms) */
#define SPL_LEN 10200u
#define T_TITLE 500u                            /* the title starts coming */
#define T_HIT 3600u                             /* the stinger: the street fades in */
#define T_SUB 5200u
static uint32_t splash_on, splash_t0, splash_last;
static patch_t saved_p;
static struct { int32_t ox, tcy; float z, talpha, twhite, salpha; } F;
FI float ease_io(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
static void splash_params(uint32_t t)
{
    float fade_in = t < T_HIT ? 0.0f : clampf((float)(t - T_HIT) / 1400.0f, 0.0f, 1.0f);
    float fade_out = t > SPL_LEN - 600u ? (float)(SPL_LEN - t) / 600.0f : 1.0f;
    F.z = 0.22f + 0.78f * ease_io(((float)t - (float)T_TITLE) / (float)(T_HIT - T_TITLE));
    F.talpha = clampf(((float)t - (float)T_TITLE) / 900.0f, 0.0f, 1.0f) * fade_out;
    F.twhite = t >= T_HIT && t < T_HIT + 260u ? 1.0f - (float)(t - T_HIT) / 260.0f : 0.0f;
    F.tcy = 112 - (int32_t)(86.0f * ease_io(((float)t - (float)T_HIT - 300.0f) / 1300.0f));
    F.salpha = clampf(((float)t - (float)T_SUB) / 900.0f, 0.0f, 1.0f) * fade_out;
    F.ox = (int32_t)(120.0f * ease_io(((float)t - (float)T_HIT) / (float)(SPL_LEN - T_HIT - 300u)));
    L.bright = fade_in * fade_in * fade_out;
    L.warm = 1.0f + 0.1f * unoise();
    L.moon = 0.15f + vis_beat * 0.3f;
    L.fog = 1.0f;
    L.sting = vis_sting;
    fog_u1 = (int32_t)(t / 70u);
    fog_u2 = (int32_t)(t / 41u);
    build_lut();
    glow_columns();
}
static void splash_rows(uint32_t y0, uint32_t rows)
{
    uint32_t yy, x;
    int32_t tw = (int32_t)((float)TBIG_W * F.z), th = (int32_t)((float)TBIG_H * F.z), tx0 = 120 - tw / 2, ty0 = F.tcy - th / 2;
    uint16_t tc = mixc(dimc(C_ORANGE, (uint32_t)(F.talpha * 8.0f)), C_WHITE, (uint32_t)(F.twhite * 16.0f));
    uint16_t sc = dimc(C_BONE, (uint32_t)(F.salpha * 8.0f));
    float iz = 1.0f / F.z;
    for (yy = 0; yy < rows; yy++) {
        int32_t y = (int32_t)(y0 + yy), tv = (int32_t)((float)(y - ty0) * iz), sv = y - (F.tcy + 18);
        int32_t jit = vis_sting > 0.15f ? (int32_t)(hash32((uint32_t)y * 7919u + H->ms() / 40u) % (uint32_t)(1 + (int32_t)(vis_sting * 14.0f))) : 0;
        uint16_t *o = strip + yy * 240u;
        uint32_t in_t = F.talpha > 0.0f && y >= ty0 && tv < TBIG_H && tv >= 0, in_s = F.salpha > 0.0f && sv >= 0 && sv < TSUB_H;
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint16_t c = L.bright > 0.0f ? scene_px(xi + F.ox + jit, y, glow_x[x]) : C_BLACK;
            if (L.bright <= 0.0f && vis_sting > 0.05f) c = dimc(C_RED, (uint32_t)(vis_sting * 4.0f));
            if (in_t && xi >= tx0 && xi < tx0 + tw) {
                int32_t tu = (int32_t)((float)(xi - tx0) * iz);
                if (tu >= 0 && tu < TBIG_W) {
                    uint32_t a = nib(TBIG, TBIG_W, tu, tv);
                    if (a) c = mixc(c, tc, a + (a >> 3));
                }
            }
            if (in_s) {
                int32_t su = xi - (120 - TSUB_W / 2);
                if (su >= 0 && su < TSUB_W) {
                    uint32_t a = nib(TSUB, TSUB_W, su, sv);
                    if (a) c = mixc(c, sc, a + (a >> 3));
                }
            }
            if (y & 1) c = dimc(c, 7);
            o[x] = SW(c);
        }
    }
}
static void draw_splash(uint32_t t)
{
    uint32_t y;
    splash_params(t);
    for (y = 0; y < 240u; y += 16u) {
        splash_rows(y, 16u);
        H->blit(0, (int32_t)y, 240, 16, strip);
    }
}
/* what the intro plays: a low drone, the title's swell; at the hit the stinger, then a 3+2 piano pulse in 5/4
 * (A, F, E under it) with the heart on each bar, and the chords: A minor, F, E with a flat ninth */
#define SP_E 200u                               /* an eighth at 150 */
static const uint8_t SP_ROOT[3] = {57, 53, 52};
static const uint8_t SP_CH[3][4] = {{57, 60, 64, 69}, {53, 57, 60, 65}, {52, 56, 59, 65}};
static void splash_sounds(uint32_t from, uint32_t to)
{
    uint32_t e, j;
#define CUE(ms) (from < (ms) && to >= (ms))
    if (CUE(T_TITLE)) { push(EV_PON, 33, 70); push(EV_PON, 40, 60); }
    if (CUE(T_HIT - 10u)) { push(EV_POFF, 33, 0); push(EV_POFF, 40, 0); }
    if (CUE(T_HIT)) push(EV_STING, 45, 0);
    if (CUE(SPL_LEN - 300u)) for (j = 0; j < 4u; j++) push(EV_POFF, SP_CH[2][j], 0);
    for (e = 0; e < 30u; e++) {                 /* the pulse, from the hit */
        uint32_t at = T_HIT + 400u + e * SP_E, b = e / 10u, g = (uint32_t)G10[e % 10u], root;
        root = SP_ROOT[b < 3u ? b : 2u];
        if (CUE(at)) {
            push(EV_PNOTE, g ? root + 12u : root, g ? 22 : 40);
            if (e % 10u == 0u) {
                push(EV_DRUM, DRM_HEART, 70);
                if (b) for (j = 0; j < 4u; j++) if (SP_CH[b - 1u][j]) push(EV_POFF, SP_CH[b - 1u][j], 0);
                for (j = 0; j < 4u; j++) if (SP_CH[b][j]) push(EV_PON, SP_CH[b][j], j ? 60 : 75);
            }
            if (e % 10u == 2u) push(EV_DRUM, DRM_HEART, 40);
        }
    }
#undef CUE
}

/* the street over the panel: the whole picture, two thirds its size, under the fog */
#define ST_Y 24
#define ST_H 96
#define ST_ART0 30                              /* the picture's row at the stage's top */
static char osd[24];
static uint32_t osd_len;
static void stage_rows(uint32_t y0, uint32_t rows, uint32_t now)
{
    uint32_t yy, x;
    for (yy = 0; yy < rows; yy++) {
        int32_t sy = (int32_t)(y0 + yy), ay = ST_ART0 + sy * 3 / 2, tr = sy - 5;
        int32_t jit = vis_sting > 0.15f ? (int32_t)(hash32((uint32_t)sy * 7919u + now / 40u) % (uint32_t)(1 + (int32_t)(vis_sting * 10.0f))) : 0;
        uint16_t *o = strip + yy * 240u;
        uint32_t text = tr >= -1 && tr < 16;
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint16_t c = scene_px(xi * 3 / 2 + jit, ay, glow_x[x]);
            if (text) {                         /* the sound, as a tape deck's display shows it */
                int32_t tx = xi - 6;
                if (tr >= 0 && lit(osd, osd_len, tx >> 1, tr >> 1)) c = C_AMBER;
                else if (tr >= 1 && tx >= 1 && lit(osd, osd_len, (tx - 1) >> 1, (tr - 1) >> 1)) c = C_BLACK;
            }
            if (sy & 1) c = dimc(c, 7);
            o[x] = SW(c);
        }
    }
}
static void draw_stage(void)
{
    uint32_t now = H->ms(), y;
    char *d = osd;
    const char *a;
    L.bright = 1.0f;
    L.warm = clampf(0.62f + vis_peak * 0.9f + 0.05f * unoise(), 0.5f, 1.4f);
    L.moon = clampf(0.08f + vis_beat * 0.45f, 0.0f, 0.6f);
    L.fog = 0.5f + (float)P.reverb * 0.011f;
    L.sting = vis_sting;
    fog_u1 = (int32_t)(now / 70u);
    fog_u2 = (int32_t)(now / 41u);
    build_lut();
    glow_columns();
    if (set.preset >= N_PRESETS) *d++ = 'U';
    {
        uint32_t n = set.preset < N_PRESETS ? set.preset + 1u : set.preset - N_PRESETS + 1u;
        if (n >= 10u || set.preset < N_PRESETS) *d++ = (char)('0' + n / 10u);
        *d++ = (char)('0' + n % 10u);
    }
    *d++ = ' ';
    for (a = P.name; *a && d < osd + 16; ) *d++ = *a++;
    if (run && ((now / 500u) & 1u)) { while (d < osd + 18) *d++ = ' '; *d++ = '>'; }
    *d = 0;
    osd_len = (uint32_t)(d - osd);
    for (y = 0; y < ST_H; y += 16u) {
        stage_rows(y, 16u, now);
        H->blit(0, ST_Y + (int32_t)y, 240, 16, strip);
    }
}

/* ------------------------------------------------------------------------------------------------ the panel's text */
typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const WAVE_N[N_WAVE] = {"SAW", "SQUARE", "SAW+SQ", "PWM"};
static const char *const PAT_N[N_PAT] = {"EIGHTHS", "SIXTEENS", "OCTAVES", "3+2", "HALFSTEP", "ARPEGGIO", "DRONE", "GALLOP"};
static const char *const OCT_N[N_OCT] = {"LOW", "MID", "HIGH"};
static const char *const METER_N[N_METER] = {"4/4", "5/4", "6/8"};
static const char *const DRUM_N[N_DRUMS] = {"OFF", "HEART", "CLOCK", "STALK", "MARCH", "DRIVE"};
static const char *const CHORD_N[N_CHORD] = {"OFF", "OCTAVE", "FIFTH", "MINOR", "SUS2", "DREAD"};
#define F_(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"WAVE", F_(wave), 0, N_WAVE - 1, WAVE_N}, {"DETUNE", F_(detune), 0, 100, 0}, {"SUB", F_(sub), 0, 100, 0}, {"PIANO", F_(piano), 0, 100, 0}},
    {{"CUTOFF", F_(cutoff), 0, 100, 0}, {"RESO", F_(reso), 0, 100, 0}, {"ENV", F_(env), 0, 100, 0}, {"DECAY", F_(fdecay), 0, 100, 0}},
    {{"ATTACK", F_(attack), 0, 100, 0}, {"DECAY", F_(decay), 0, 100, 0}, {"SUSTAIN", F_(sustain), 0, 100, 0}, {"RELEASE", F_(release), 0, 100, 0}},
    {{"PULSE", F_(pulse), 0, 100, 0}, {"PATTERN", F_(pattern), 0, N_PAT - 1, PAT_N}, {"TONE", F_(tone), 0, 100, 0}, {"OCTAVE", F_(poct), 0, N_OCT - 1, OCT_N}},
    {{"REVERB", F_(reverb), 0, 100, 0}, {"ECHO", F_(echo), 0, 100, 0}, {"CHORUS", F_(chorus), 0, 100, 0}, {"DRIFT", F_(drift), 0, 100, 0}},
    {{"TEMPO", F_(tempo), 50, 180, 0}, {"METER", F_(meter), 0, N_METER - 1, METER_N}, {"DRUMS", F_(drums), 0, N_DRUMS - 1, DRUM_N}, {"KIT", F_(kit), 0, 100, 0}},
};
#undef F_
static const char *const PAGE_N[N_PAGES] = {"OSCILLATORS", "FILTER", "AMP", "THE PULSE", "FX", "BEAT"};
static const char *const HINT_N[N_PAGES] = {"ALGO = CUTOFF", "ALGO SWEEPS IT", "EDIT GLO ENV LFO FX SEQ", "SELECT = PATTERN",
                                            "SCL = STINGER", "ARP CHORD  REC HOLD"};
static char *put_u(char *p, uint32_t v)
{
    char t[10];
    uint32_t n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}
static char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static void value_text(char *d, const prm_t *q, uint32_t v)
{
    if (q->names) { put_s(d, q->names[v > q->hi ? q->hi : v]); return; }
    if ((q->off == __builtin_offsetof(patch_t, pulse) || q->off == __builtin_offsetof(patch_t, piano) ||
         q->off == __builtin_offsetof(patch_t, sub)) && !v) { put_s(d, "OFF"); return; }
    put_u(d, v);
}
static uint32_t drawn_page = ~0u, drawn_vals[4], drawn_info = ~0u, drawn_step = ~0u, drawn_head = ~0u, t_frame, need_full;
static void draw_head(void)
{
    uint32_t y, x, part;
    char t[8], *p;
    for (part = 0; part < 2u; part++) {         /* the title in Optima, orange on black, in two strips */
        uint32_t rows = part ? 7u : 16u, base = part * 16u;
        for (y = 0; y < rows; y++)
            for (x = 0; x < 240u; x++) {
                int32_t ty = (int32_t)(base + y) - 6, tx = (int32_t)x - 6;
                uint16_t c = C_BLACK;
                if (ty >= 0 && ty < THEAD_H && tx >= 0 && tx < THEAD_W) {
                    uint32_t a = nib(THEAD, THEAD_W, tx, ty);
                    if (a) c = mixc(C_BLACK, C_ORANGE, a + (a >> 3));
                }
                if (base + y >= 21u) c = C_DIM;
                strip[y * 240u + x] = SW(c);
            }
        H->blit(0, (int32_t)base, 240, (int32_t)rows, strip);
    }
    p = put_s(t, set.preset < N_PRESETS ? "P" : "U");
    put_u(p, set.preset < N_PRESETS ? set.preset + 1u : set.preset - N_PRESETS + 1u);
    H->text(180, 3, 56, 0, t, C_GREY, 2);
}
static void draw_params(void)
{
    uint32_t k;
    for (k = 0; k < 4u; k++) {
        const prm_t *q = &PRM[set.page][k];
        int32_t x = 4 + (int32_t)k * 59, w;
        uint32_t v = ((const uint8_t *)&P)[q->off];
        char d[16];
        if (v == drawn_vals[k]) continue;
        drawn_vals[k] = v;
        value_text(d, q, v);
        H->fill(x, 162, 56, 58, C_BLACK);
        H->text(x, 162, 56, 0, q->name, C_GREY, 1);
        H->text(x, 182, 56, 0, d, C_BONE, 1);
        w = (int32_t)((v - q->lo) * 52u / (uint32_t)(q->hi - q->lo));
        H->fill(x + 2, 206, 52, 5, C_DIM);
        H->fill(x + 2, 206, w, 5, BAR_C[k]);
    }
}
static void draw_floor(uint32_t s, uint32_t on)
{
    uint32_t i, bl = D.bar_len, cw = 240u / bl, q = D.meter == M_68 ? 6u : 4u;
    H->fill(0, 122, 240, 16, C_BLACK);
    for (i = 0; i < bl; i++) {
        uint16_t c = on && i == s ? C_AMBER : (i % q) == 0u ? (on ? C_RED : dimc(C_RED, 3)) : (on ? HB_RGB(90, 14, 10) : C_DIM);
        H->fill((int32_t)(i * cw) + 1, 124, (int32_t)cw - 2, 12, c);
    }
}
static void draw_info(void)
{
    char t[16], *p;
    H->fill(0, 139, 240, 21, C_BLACK);
    p = put_u(t, P.tempo);
    put_s(p, " BPM");
    H->text(4, 141, 76, 0, t, run ? C_ORANGE : C_GREY, 0);
    p = put_s(t, METER_N[D.meter]);
    if (P.drums) { p = put_s(p, " "); put_s(p, DRUM_N[P.drums < N_DRUMS ? P.drums : 0]); }
    H->text(80, 141, 90, 0, t, P.drums ? C_BONE : C_GREY, 1);
    H->text(170, 141, 66, 0, hold ? "HOLD" : P.chord ? CHORD_N[P.chord < N_CHORD ? P.chord : 0] : "",
            hold ? C_RED : C_AMBER, 2);
}
static void draw_foot(void)
{
    H->fill(0, 220, 240, 20, C_BLACK);
    H->text(4, 222, 110, 0, PAGE_N[set.page], C_ORANGE, 0);
    H->text(110, 222, 126, 0, HINT_N[set.page], C_GREY, 2);
}
static uint8_t key_held[27];
static void leds(void)
{
    static const uint8_t PAGE_BTN[N_PAGES] = {HB_BTN_EDIT, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_LFO, HB_BTN_FX, HB_BTN_SEQ};
    uint32_t i, base = 53u + 12u * set.oct - 24u;
    static const uint8_t USED[] = {HB_BTN_EDIT, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_LFO, HB_BTN_FX, HB_BTN_SEQ, HB_BTN_PLAY,
                                   HB_BTN_REC, HB_BTN_ARP, HB_BTN_SAVE, HB_BTN_SEL, HB_BTN_OCT_DOWN, HB_BTN_OCT_UP};
    for (i = 0; i < sizeof USED; i++) {
        uint32_t b = USED[i], on = b == PAGE_BTN[set.page] || (b == HB_BTN_PLAY && run) || (b == HB_BTN_REC && hold) ||
                                   (b == HB_BTN_ARP && P.chord) || (b == HB_BTN_SEL && (vis_beat > 0.3f || vis_sting > 0.2f));
        H->led(b, on ? 1u : 2u);
    }
    for (i = 0; i < 27u; i++) {
        uint32_t n = base + i, on = 0, j;
        if (key_held[i] != HB_NO_NOTE) on = 1;
        for (j = 0; j < NV && !on; j++) if (vis_amp[j] > 0.02f && vis_note[j] == n) on = 1;
        H->led(HB_LED_KEY(i), on ? 2u : 0u);
    }
}
static void end_splash(void);
static void draw(uint32_t full)
{
    uint32_t now = H->ms(), info;
    hb_key0(H, (int32_t)(53u + 12u * set.oct) - 24);
    if (splash_on) {
        uint32_t t = now - splash_t0;
        if (t < SPL_LEN && HB_HOST_HAS(H, blit)) {
            if (now - t_frame >= 40u || full) {
                t_frame = now;
                splash_sounds(splash_last, t);
                splash_last = t;
                draw_splash(t);
                leds();
            }
            return;
        }
        end_splash();
    }
    if (need_full) { need_full = 0; full = 1; }
    if (full) { H->fill(0, 0, 240, 240, C_BLACK); drawn_head = drawn_page = drawn_info = drawn_step = ~0u; t_frame = 0; }
    if (drawn_head != set.preset) { drawn_head = set.preset; draw_head(); }
    if (drawn_page != set.page) {
        uint32_t k;
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        H->fill(0, 160, 240, 60, C_BLACK);
        draw_foot();
    }
    draw_params();
    info = P.tempo | (uint32_t)P.drums << 8 | run << 12 | hold << 13 | (uint32_t)P.chord << 16 | D.meter << 20;
    if (info != drawn_info) { drawn_info = info; draw_info(); drawn_step = ~0u; }
    if ((vis_step | run << 5 | D.meter << 6) != drawn_step) { drawn_step = vis_step | run << 5 | D.meter << 6; draw_floor(vis_step, run); }
    if (now - t_frame >= 45u) {
        t_frame = now;
        if (HB_HOST_HAS(H, blit)) draw_stage();
        leds();
#ifdef CARP_PROFILE
        {
            char pt[24], *pp = put_s(pt, "CPU ");
            pp = put_u(pp, prof_now);
            pp = put_s(pp, " MAX ");
            put_u(pp, prof_max);
            H->text(4, 100, 150, 0, pt, C_WHITE, 0);
        }
#endif
    }
    if (dirty && now - t_save > 2000u) {
        set.magic = SET_MAGIC;
        set.p = P;
        H->save(&set, sizeof set);
        dirty = 0;
    }
}

/* ------------------------------------------------------------------------------------------------ the panel */
static void end_splash(void)
{
    if (!splash_on) return;
    splash_on = 0;
    need_full = 1;
    t_name = H->ms();
    push(EV_ALLOFF, 0, 0);
    P = saved_p;                                /* the intro played on the first sound: back to the one kept */
    patch_rev++;
    show_name();
}
static void edit(uint32_t k, int32_t arg)
{
    const prm_t *q = &PRM[set.page][k];
    uint8_t *b = (uint8_t *)&P;
    int32_t v;
    if (q->hi - q->lo <= 12) arg = arg > 0 ? 1 : arg < 0 ? -1 : 0;
    v = (int32_t)b[q->off] + arg;
    b[q->off] = (uint8_t)(v < q->lo ? q->lo : v > q->hi ? q->hi : v);
    touched();
}
static void set_cc(uint32_t field, uint32_t val, uint32_t hi)
{
    ((uint8_t *)&P)[field] = (uint8_t)(val * hi / 127u);
    touched();
}
static void key_down(uint32_t k, uint32_t vel)
{
    uint32_t note = hb_key_note(H, 53u + 12u * set.oct - 24u + k, k, vel ? vel : 100u);
    if (k < 27u) key_held[k] = (uint8_t)note;
    if (note != HB_NO_NOTE) push(EV_ON, note, vel ? vel : 100u);
}
static void key_up(uint32_t k)
{
    if (k < 27u && key_held[k] != HB_NO_NOTE) { push(EV_OFF, key_held[k], 0); key_held[k] = HB_NO_NOTE; }
}
static void key_play(uint32_t note, uint32_t vel) { push(vel ? EV_ON : EV_OFF, note, vel); }
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: end_splash(); key_down(id, (uint32_t)arg); return;
    case HB_EV_KEY_UP: key_up(id); return;
    case HB_EV_BTN_DOWN:
        if (splash_on) { end_splash(); return; }
        switch (id) {
        case HB_BTN_EDIT: set.page = PG_OSC; break;
        case HB_BTN_GLO: set.page = PG_FILTER; break;
        case HB_BTN_ENV: set.page = PG_AMP; break;
        case HB_BTN_LFO: set.page = PG_PULSE; break;
        case HB_BTN_FX: set.page = PG_FX; break;
        case HB_BTN_SEQ: set.page = PG_BEAT; break;
        case HB_BTN_PLAY: push(EV_RUN, !run, 0); break;
        case HB_BTN_REC: push(EV_HOLD, !latch, 0); break;
        case HB_BTN_ARP: P.chord = (uint8_t)((P.chord + 1u) % N_CHORD); break;
        case HB_BTN_SEL: push(EV_STING, 0, 0); return;
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "carpenterian: saved" : "carpenterian: save failed");
            t_name = H->ms();
            break;
        }
        case HB_BTN_OCT_DOWN: if (set.oct > 0u) set.oct--; break;
        case HB_BTN_OCT_UP: if (set.oct < 4u) set.oct++; break;
        default: return;
        }
        touched();
        return;
    case HB_EV_ENC:
        if (splash_on) { end_splash(); return; }
        switch (id) {
        case HB_ENC_PRESETS: {
            int32_t v = (int32_t)set.preset + (arg > 0 ? 1 : -1);
            load_preset((uint32_t)(v < 0 ? 0 : v > N_PRESETS + N_USER - 1 ? N_PRESETS + N_USER - 1 : v));
            return;
        }
        case HB_ENC_ALGORITHM: {               /* the big slow filter sweep */
            int32_t v = (int32_t)P.cutoff + arg;
            P.cutoff = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_FILTER;
            touched();
            return;
        }
        case HB_ENC_SELECT: {
            int32_t v = (int32_t)P.pattern + (arg > 0 ? 1 : -1);
            P.pattern = (uint8_t)(v < 0 ? 0 : v > N_PAT - 1 ? N_PAT - 1 : v);
            set.page = PG_PULSE;
            touched();
            return;
        }
        default:
            if (id >= HB_ENC_KNOB1 && id <= HB_ENC_KNOB4) edit(id - HB_ENC_KNOB1, arg);
            return;
        }
    default: return;
    }
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    switch (st & 0xF0u) {
    case 0x90: if (d2) end_splash(); push(d2 ? EV_ON : EV_OFF, d1 & 127u, d2); break;
    case 0x80: push(EV_OFF, d1 & 127u, 0); break;
    case 0xE0: bend = ((float)(int32_t)((d1 | d2 << 7) - 8192u) * (2.0f / 8192.0f)); break;
    case 0xC0: if (d1 < N_PRESETS + N_USER) { end_splash(); load_preset(d1); } break;
    case 0xB0:
        switch (d1) {
        case 1: wheel = (float)d2 * (1.0f / 127.0f) * 0.5f; break;
        case 7: chvol = (float)d2 * (1.0f / 100.0f); break;
        case 64: push(EV_HOLD, 2u | (d2 >= 64u), 0); break;
        case 71: set_cc(__builtin_offsetof(patch_t, reso), d2, 100u); break;
        case 74: set_cc(__builtin_offsetof(patch_t, cutoff), d2, 100u); break;
        case 120: case 123: push(EV_ALLOFF, 0, 0); break;
        default: break;
        }
        break;
    case 0xF0:
        if (st == 0xF8u) { clk_cnt++; clk_seen = sample_ctr ? sample_ctr : 1u; if (clk_cnt % 6u == 0u) pending_steps++; }
        else if (st == 0xFAu) {
            clk_seen = sample_ctr ? sample_ctr : 1u;   /* the clock leads from here: no step of our own before its first tick */
            run = 1; step = D.bar_len - 1u; bar = ~0u; clk_cnt = 23u; pending_steps = 0;   /* step 0 on the first clock after Start */
        }
        else if (st == 0xFBu) { clk_seen = sample_ctr ? sample_ctr : 1u; run = 1; }
        else if (st == 0xFCu) run = 0;
        break;
    default: break;
    }
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { if (vel) end_splash(); push(vel ? EV_ON : EV_OFF, key & 127u, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | ch, num, val); }

/* a sound read from flash, back inside its ranges: a bank written by another version, or damaged, must not index
 * past a table or wrap a tempo */
static void patch_fix(patch_t *p)
{
    uint8_t *b = (uint8_t *)p;
    uint32_t g, r;
    for (g = 0; g < N_PAGES; g++)
        for (r = 0; r < 4u; r++) {
            const prm_t *q = &PRM[g][r];
            if (!q->name) continue;
            if (b[q->off] < q->lo) b[q->off] = q->lo;
            if (b[q->off] > q->hi) b[q->off] = q->hi;
        }
    if (p->chord >= N_CHORD) p->chord = 0;
    p->name[sizeof p->name - 1u] = 0;
}
/* SAVE from a factory sound: the first USER slot still as it came (its factory copy), then each in turn */
static uint32_t save_slot(void)
{
    uint32_t i, k;
    for (i = 0; i < N_USER; i++) {
        if (set.next >> (2u + i) & 1u) continue;   /* saved into: taken, even with a factory sound as it is */
        const uint8_t *a = (const uint8_t *)&bank.p[i], *b = (const uint8_t *)&PRESETS[i];
        for (k = 0; k < sizeof(patch_t) && a[k] == b[k]; k++) {}
        if (k == sizeof(patch_t)) { set.next |= (uint8_t)(4u << i); return i; }
    }
    i = set.next & 3u;                          /* kept with the settings: a restart goes on from here */
    set.next = (uint8_t)((set.next & ~3u) | ((i + 1u) & 3u) | 4u << i);
    return i;
}

static int init(const hb_host_t *h)
{
    uint32_t i;
    H = h;
    hb_play_entry(H, key_play);
    for (i = 0; i < 27u; i++) key_held[i] = HB_NO_NOTE;
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) bank.p[i] = PRESETS[i];
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.preset = 0;
        set.oct = 2;
        set.page = PG_OSC;
        set.p = PRESETS[0];
    }
    for (i = 0; i < N_USER; i++) patch_fix(&bank.p[i]);
    patch_fix(&set.p);
    if (set.page >= N_PAGES) set.page = PG_OSC;
    if (set.oct > 4u) set.oct = 2;
    if (set.preset >= N_PRESETS + N_USER) set.preset = 0;
    saved_p = set.p;
    saved_p.name[12] = 0;
    if (saved_p.chord >= N_CHORD) saved_p.chord = 0;
    P = PRESETS[0];                             /* the intro plays on the first sound */
    P.pulse = 75; P.piano = 70; P.reverb = 70; P.tone = 50; P.poct = O_HIGH; P.attack = 80;
    derive();
    derived_rev = patch_rev;
    step = D.bar_len - 1u;
    run = 0; hold = latch = ped = 0; n_held = 0; n_phys = 0; dirty = 0;
    splash_on = HB_HOST_HAS(H, blit) ? 1u : 0u;
    if (!splash_on) { P = saved_p; patch_rev++; }
    splash_t0 = H->ms();
    splash_last = 0;
    t_name = H->ms();
    show_name();
    H->log("carpenterian: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); run = 0; }

HB_DESC = {HB_ABI, "CARPENTERIAN", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK, midi};
