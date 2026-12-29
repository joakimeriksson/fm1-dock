/* SPDX-License-Identifier: GPL-3.0-only */
/* COSMIQUE: a space disco machine for fm1-dock, made for Emuwave.
 *
 * The sound of late-seventies space disco, the French and Italian records that put a string machine, a sequenced
 * octave bass and a whistling lead synth over a four-on-the-floor kick and sent it all into orbit. Not any one record:
 * the gear and the habits. An eight-voice orchestra (STRINGS, a divide-down string machine; BRASS; GLASS, an FM
 * crystal; VOX, a breathing pulse choir) with 16' and 4' layers, an ENSEMBLE in three phases and a resonant low-pass;
 * THE LEAD, a mono whistle that sings the top note you hold, gliding, with a vibrato that comes in late; THE BASS, a
 * sequenced line under the lowest key (OCTAVES, SEQUENCE, GALLOP, OFFBEAT, ORBIT, PEDAL); STARS, a bell twinkling the
 * notes you hold two octaves up; drums with the syndrum's pew (GALAXY, HUSTLE, SYNDRUM, STARSHIP, SLOW); LIFTOFF, a
 * noise riser into a boom and a laser; a phaser, a ping-pong echo and a hall the size of space.
 *
 * The panel (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list):
 *   Keys          play; OCT- / OCT+ the octave
 *   EDIT ORCH     WAVE, DETUNE, OCTAVE (8' 16'+8' 8'+4' 16+8+4), ENSEMBLE           ALGORITHM sweeps CUTOFF
 *   GLO SHAPE     CUTOFF, RESO, ATTACK, RELEASE
 *   ENV BASS      BASS (its level, 0 off), LINE, TONE, DECAY                         SELECT turns LINE
 *   LFO LEAD      LEAD (its level, 0 off), GLIDE, VIBRATO, TONE
 *   FX SPACE      REVERB, ECHO, PHASER, SWEEP
 *   SEQ BEAT      TEMPO, DRUMS, KIT, STARS
 *   PLAY          the drums run or stop; ARP: the chord (OFF OCTAVE FIFTH MIN7 MAJ7 SUS4); REC: HOLD; SCL: LIFTOFF
 *   PRESETS       twelve sounds, then USER 1-4; SAVE: the sound into a USER slot
 * MIDI: notes, the pitch wheel, CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound;
 * start / continue / stop and the clock (F8) run the beat.
 *
 * The screen: at power-on the stars rush past, COSMIQUE comes at you in chrome over a riser, and at the boom a space
 * disco fades in under it (a painting made with ChatGPT's image generator, cosmique_art.h): a ringed planet, a mirror
 * ball and a neon floor, to the machine's own four bars (any key skips it). Then the painting over the panel: the
 * stars drift by, the floor lights up under the notes in the bar's colour, the neon pulses and the mirror ball
 * flashes on the kick, STARS sparkle; LIFTOFF shakes it and the stars go to warp.
 *
 * Floats (single precision, the FPU's), no double, no libm. */
#include <stdint.h>
#include "hb_module.h"
#include "cosmique_art.h"

#define SR 44100.0f
#define ISR (1.0f / 44100.0f)                  /* multiply by it: a division in the loop costs dearly */
#define NV 8
#define BLK 16
#define PI 3.14159265f
#define FI static inline __attribute__((always_inline))
#define DNZ 1e-18f                               /* in each feedback loop: never down into denormals */

/* ------------------------------------------------------------------------------------------------ the patch */
enum { W_STRINGS, W_BRASS, W_GLASS, W_VOX, N_WAVE };
enum { OC_8, OC_16, OC_4, OC_ALL, N_OCTL };
enum { L_OCTAVES, L_SEQUENCE, L_GALLOP, L_OFFBEAT, L_ORBIT, L_PEDAL, N_LINE };
enum { DR_OFF, DR_GALAXY, DR_HUSTLE, DR_SYNDRUM, DR_STARSHIP, DR_SLOW, N_DRUMS };
enum { CH_OFF, CH_OCTAVE, CH_FIFTH, CH_MIN7, CH_MAJ7, CH_SUS4, N_CHORD };
typedef struct {
    uint8_t wave, detune, octave, ensemble;
    uint8_t cutoff, reso, attack, release;
    uint8_t bass, line, btone, bdecay;
    uint8_t lead, glide, vibrato, ltone;
    uint8_t reverb, echo, phaser, sweep;
    uint8_t tempo, drums, kit, stars;
    uint8_t chord, pad[3];
    char name[13];
} patch_t;
#define N_PRESETS 12
#define N_USER 4
static const patch_t PRESETS[N_PRESETS] = {
    /* wave       det oct     ens  cut res atk rel  bass line         ton dec  lead gli vib ton  rvb ech pha swp  bpm drums       kit stars chord */
    {W_STRINGS,   35, OC_16,  80,  70, 15, 45, 55,  80, L_OCTAVES,    55, 30,  65, 45, 60, 15,  60, 35, 30, 25,  124, DR_GALAXY,   80, 0,  CH_OFF,  {0}, "MAGIC ORBIT"},
    {W_BRASS,     30, OC_8,   40,  50, 30, 8,  35,  85, L_SEQUENCE,   60, 25,  0,  0,  0,  0,   40, 30, 20, 40,  128, DR_STARSHIP, 80, 0,  CH_FIFTH, {0}, "STARSHIP"},
    {W_VOX,       45, OC_16,  90,  55, 20, 68, 80,  0,  L_PEDAL,      40, 60,  40, 60, 70, 10,  90, 40, 55, 10,  100, DR_OFF,      0,  55, CH_MAJ7, {0}, "NEBULA"},
    {W_STRINGS,   30, OC_4,   70,  65, 20, 35, 45,  85, L_OCTAVES,    50, 20,  0,  0,  0,  0,   45, 25, 35, 30,  120, DR_HUSTLE,   80, 0,  CH_MIN7, {0}, "COSMO HUSTLE"},
    {W_GLASS,     25, OC_8,   60,  80, 10, 5,  60,  60, L_PEDAL,      35, 50,  55, 55, 65, 5,   75, 45, 20, 15,  96,  DR_SLOW,     70, 60, CH_OFF,  {0}, "ZERO GRAVITY"},
    {W_BRASS,     35, OC_16,  50,  55, 35, 10, 40,  85, L_GALLOP,     65, 20,  50, 25, 50, 40,  45, 35, 25, 45,  126, DR_SYNDRUM,  85, 0,  CH_OFF,  {0}, "LASER LOVE"},
    {W_STRINGS,   40, OC_16,  85,  60, 15, 55, 60,  80, L_OFFBEAT,    45, 40,  0,  0,  0,  0,   55, 30, 70, 20,  118, DR_GALAXY,   75, 30, CH_OFF,  {0}, "SATELLITE"},
    {W_VOX,       35, OC_8,   75,  60, 25, 40, 55,  80, L_OCTAVES,    55, 25,  60, 35, 55, 25,  55, 35, 40, 30,  122, DR_HUSTLE,   80, 0,  CH_MIN7, {0}, "LUNAR DANCE"},
    {W_STRINGS,   30, OC_ALL, 80,  65, 20, 50, 60,  80, L_ORBIT,      55, 30,  55, 50, 60, 20,  60, 35, 30, 20,  122, DR_STARSHIP, 75, 40, CH_OFF,  {0}, "ANDROMEDA"},
    {W_BRASS,     25, OC_8,   45,  60, 40, 5,  30,  90, L_SEQUENCE,   70, 15,  0,  0,  0,  0,   40, 25, 15, 50,  132, DR_HUSTLE,   85, 0,  CH_SUS4, {0}, "ION DRIVE"},
    {W_STRINGS,   45, OC_ALL, 90,  75, 15, 60, 70,  80, L_OCTAVES,    50, 30,  45, 40, 60, 10,  75, 35, 45, 15,  126, DR_GALAXY,   80, 45, CH_MAJ7, {0}, "SUPERNOVA"},
    {W_GLASS,     40, OC_8,   80,  70, 10, 30, 80,  55, L_PEDAL,      30, 80,  40, 70, 70, 0,   90, 55, 50, 8,   84,  DR_OFF,      0,  70, CH_SUS4, {0}, "DEEP SPACE"},
};
/* the chords: semitones over the key, up to four */
static const int8_t CHORDS[N_CHORD][4] = {
    {0, -1, -1, -1}, {0, 12, -1, -1}, {0, 7, -1, -1}, {0, 3, 7, 10}, {0, 4, 7, 11}, {0, 5, 7, -1},
};
/* how each orchestra wave behaves: sustain, decay (s), the filter envelope's depth, its decay (s) */
static const float WSUS[N_WAVE] = {1.0f, 0.75f, 0.3f, 1.0f};
static const float WDEC[N_WAVE] = {0.3f, 0.45f, 1.8f, 0.3f};
static const float WENV[N_WAVE] = {14.0f, 50.0f, 0.0f, 10.0f};
static const float WFDEC[N_WAVE] = {0.9f, 0.45f, 0.3f, 1.2f};
#define BAR 16u                                 /* sixteenths a bar */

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
static uint32_t seed = 19770707u;
FI float noise(void) { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed * (1.0f / 2147483648.0f); }
static uint32_t useed = 1977u;                  /* the screen's own, apart from the sound's */
FI uint32_t urand(void) { useed = useed * 1664525u + 1013904223u; return useed >> 8; }
FI float blep(float t, float dt, float idt)
{
    if (t < dt) { t *= idt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) * idt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
FI float saw(float t, float dt, float idt) { return t + t - 1.0f - blep(t, dt, idt); }
FI float pulse(float t, float w, float dt, float idt) { return saw(t, dt, idt) - saw(wrap1(t + w), dt, idt); }
FI float fabsf_(float x) { return x < 0.0f ? -x : x; }
FI float tri1(float t) { t = fracp(t); return t < 0.5f ? t * 4.0f - 1.0f : 3.0f - t * 4.0f; }
FI uint32_t hash32(uint32_t h) { h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16; return h; }

/* ------------------------------------------------------------------------------------------------ state */
static const hb_host_t *H;
typedef struct {
    float ph, ph2, ph3, ph4;
    float inc, idt, vramp;
    float amp, vel, bell;
    uint8_t stage, key;                         /* stage 1 attack, 2 decay, 3 sustain, 4 release */
    uint32_t age;
} voice_t;
static voice_t vo[NV];
static uint32_t age_ctr;

static patch_t P;
static volatile uint32_t patch_rev, derived_rev = ~0u;
static struct {
    float ka, kd, kr, sus, kfd, fenv_amt, det, ens, res, rv, rv_fb, echo, fb, ph, sweep, step_inc, kit, stars, bass,
          btone, bdm, lead, kglide, vib, ltone;
    uint32_t wave, octave, line, drums, chord, ec_len;
} D;

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_RUN, EV_HOLD, EV_PON, EV_POFF, EV_LIFT, EV_INTRO };
enum { DRM_KICK, DRM_CLAP, DRM_SNARE, DRM_HAT, DRM_OHAT, DRM_SYN, DRM_SHAKE, DRM_ZAP, DRM_CRASH };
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
static uint32_t clk_cnt, clk_seen, pending_steps, sample_ctr, arp_i, intro_seq;
static float f1, f2, f3, f4, fenv;
static uint32_t fenv_up;
static float bend, wheel, chvol = 1.0f, pwm_ph, ens_s, ens_f, ph_lfo;
/* the ensemble: three taps on one line, swinging 120 degrees apart */
#define CH_N 2048
static float ch_buf[CH_N];
static uint32_t ch_w;
/* the phaser: four all-passes a side */
static float ap_x[2][4], ap_y[2][4], ap_fb[2], ap_a[2];
/* the ping-pong echo, at half rate in 16 bits */
#define EC_N 16384u
static int16_t ec_l[EC_N], ec_r[EC_N];
static uint32_t ec_w;
static float ec_ol, ec_or, ec_sl, ec_sr;
/* the hall: four combs and two all-passes a side, at half rate (so twice as long) */
static float rv_c0[1557], rv_c1[1617], rv_c2[1491], rv_c3[1422], rv_a0[556], rv_a1[441], rv_a2[579], rv_a3[464];
static float *const RV_CB[4] = {rv_c0, rv_c1, rv_c2, rv_c3};
static float *const RV_AB[4] = {rv_a0, rv_a1, rv_a2, rv_a3};
static const uint16_t RV_C[4] = {1557, 1617, 1491, 1422}, RV_A[4] = {556, 441, 579, 464};
static uint32_t rv_ci[4], rv_ai[4], half;
static float rv_lp[4], rv_acc, rv_ol, rv_or, rv_sl, rv_sr, ec_acc;
/* the bass: a saw and a square through their own filter */
static struct { float ph, ph2, inc, amp, env, fe, acc, lp, bp; uint32_t gate, on; } bv;
/* the lead: a mono FM whistle with glide and a late vibrato */
static struct { float ph, cur, tgt, amp, vd, vph, inc; uint32_t on; } ld;
/* the stars: a bell, two octaves up */
static struct { float ph, mph, inc, amp, pan; } st;
/* the drums */
static float k_ph, k_pe, k_amp, k_click, k_g;
static float c_lp, c_bp, c_g, c_amp;
static uint32_t c_n;
static float s_p1, s_tone, s_nz, s_lp, s_bp, s_g;
static float h_amp, h_k, h_lp, h_g;
static float y_ph, y_hz, y_amp, y_g;
static float sh_amp, sh_lp, sh_g;
static float z_ph, z_hz, z_amp, z_g;
/* LIFTOFF: a riser of noise, then the boom */
#define LIFT_N 70560u                           /* 1.6 s */
static uint32_t lift_t = LIFT_N;
static float l_lp, l_bp, l_f;
static float dc_x[2], dc_y[2];

static volatile float vis_amp[NV], vis_peak, vis_beat, vis_lift, vis_star, vis_lead;
static volatile uint8_t vis_note[NV], vis_snote, vis_lnote;
static volatile uint32_t vis_step, vis_kicks;

/* ------------------------------------------------------------------------------------------------ the voices */
static void derive(void)
{
    const patch_t *p = &P;
    float beat_s;
    uint32_t bpm = p->tempo < 40u ? 40u : p->tempo;
    D.wave = p->wave < N_WAVE ? p->wave : 0;
    D.octave = p->octave < N_OCTL ? p->octave : 0;
    D.line = p->line < N_LINE ? p->line : 0;
    D.drums = p->drums < N_DRUMS ? p->drums : 0;
    D.chord = p->chord < N_CHORD ? p->chord : 0;
    D.ka = k_of_s(time_of(p->attack) * 0.5f);
    D.kd = k_of_s(WDEC[D.wave]);
    D.kr = k_of_s(time_of(p->release) * 0.5f);
    D.sus = WSUS[D.wave];
    D.kfd = k_of_s(WFDEC[D.wave]) * (float)BLK;
    D.fenv_amt = WENV[D.wave];
    D.det = 1.0f + (float)p->detune * 0.00013f;
    D.ens = (float)p->ensemble * 0.01f;
    D.res = (float)p->reso * 0.036f;
    D.rv = (float)p->reverb * 0.011f;
    D.rv_fb = 0.8f + (float)p->reverb * 0.0015f;
    D.echo = (float)p->echo * 0.008f;
    D.fb = 0.25f + (float)p->echo * 0.0042f;
    D.ph = (float)p->phaser * 0.01f;
    D.sweep = 0.03f * fexp2((float)p->sweep * 0.06f) * (float)BLK * ISR;
    D.step_inc = (float)bpm * 4.0f / 60.0f / SR;
    D.kit = (float)p->kit * 0.01f;
    D.stars = (float)p->stars * 0.0055f;
    D.bass = (float)p->bass * 0.0055f;
    D.btone = (float)p->btone * 0.01f;
    D.bdm = 1.0f - k_of_s(0.06f * fexp2((float)p->bdecay * 0.05f));
    D.lead = (float)p->lead * 0.0055f;
    D.kglide = p->glide ? clampf(k_of_s(0.004f * fexp2((float)p->glide * 0.072f)) * (float)BLK, 0.0f, 1.0f) : 1.0f;
    D.vib = (float)p->vibrato * 0.008f;
    D.ltone = (float)p->ltone * 0.01f;
    beat_s = 60.0f / (float)bpm;
    D.ec_len = (uint32_t)(beat_s * 0.75f * SR * 0.5f);              /* a dotted eighth, in half samples */
    if (D.ec_len > EC_N - 4u) D.ec_len = EC_N - 4u;
}
static void v_start(voice_t *v, uint32_t note, uint32_t vel)
{
    v->key = (uint8_t)note;
    v->vel = 0.4f + 0.6f * (float)vel * (1.0f / 127.0f);
    v->age = ++age_ctr;
    v->stage = 1;
    v->vramp = 0.0f;
    v->bell = 1.0f;
    if (!v->amp) v->ph = v->ph2 = v->ph3 = v->ph4 = 0.0f;
    fenv_up = 1;
}
static void trig(uint32_t note, uint32_t vel)
{
    uint32_t i, best = 0, bestage = ~0u;
    if (note > 127u) return;
    for (i = 0; i < NV; i++) if (vo[i].key == note && vo[i].stage) { v_start(&vo[i], note, vel); return; }
    for (i = 0; i < NV; i++) if (!vo[i].stage) { v_start(&vo[i], note, vel); return; }
    for (i = 0; i < NV; i++) if (vo[i].stage >= 4u && vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    if (bestage == ~0u)
        for (i = 0; i < NV; i++) if (vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    v_start(&vo[best], note, vel);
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
    for (i = 0; i < 4u && c[i] >= 0; i++) trig(note + (uint32_t)c[i], i ? vel * 7u / 8u : vel);
}
static void key_off(uint32_t note)
{
    const int8_t *c = CHORDS[chord_of[note & 127u] < N_CHORD ? chord_of[note & 127u] : 0];
    uint32_t i;
    for (i = 0; i < 4u && c[i] >= 0; i++) untrig(note + (uint32_t)c[i]);
}
static void all_voices_off(void)
{
    uint32_t i;
    for (i = 0; i < NV; i++) if (vo[i].stage) vo[i].stage = 4;
}

/* ------------------------------------------------------------------------------------------------ the drums */
static void hit(uint32_t which, uint32_t arg, float g)
{
    static const float SYN_HZ[8] = {1100.0f, 880.0f, 700.0f, 560.0f, 440.0f, 330.0f, 240.0f, 150.0f};
    switch (which) {
    case DRM_KICK: k_ph = 0.0f; k_pe = 1.0f; k_amp = 1.0f; k_click = 1.0f; k_g = g; vis_beat = 1.0f; vis_kicks++; break;
    case DRM_CLAP: c_n = 0; c_amp = 1.0f; c_g = g; break;
    case DRM_SNARE: s_tone = 1.0f; s_nz = 1.0f; s_g = g; break;
    case DRM_HAT: h_amp = 0.6f; h_k = k_of_s(0.025f); h_g = g; break;
    case DRM_OHAT: h_amp = 0.6f; h_k = k_of_s(0.2f); h_g = g; break;
    case DRM_CRASH: h_amp = 0.7f; h_k = k_of_s(0.9f); h_g = g; break;
    case DRM_SYN: y_ph = 0.0f; y_hz = SYN_HZ[arg & 7u]; y_amp = 1.0f; y_g = g; break;
    case DRM_SHAKE: sh_amp = 1.0f; sh_g = g; break;
    case DRM_ZAP: z_ph = 0.0f; z_hz = 3200.0f; z_amp = 1.0f; z_g = g; break;
    default: break;
    }
}
static void drums_step(uint32_t s)
{
    uint32_t sub = s & 3u, fill = (bar & 3u) == 3u;
    float g = D.kit;
    if (g <= 0.0f) return;
    switch (D.drums) {
    case DR_GALAXY:                             /* four on the floor, the open hat on the off-beat, the clap on 2 and 4 */
        if (sub == 0u) hit(DRM_KICK, 0, g);
        if (s == 4u || s == 12u) hit(DRM_CLAP, 0, g * 0.8f);
        if (sub == 2u) hit(DRM_OHAT, 0, g * 0.55f);
        else if (sub) hit(DRM_HAT, 0, g * 0.3f);
        if (fill && s >= 12u) hit(DRM_SYN, s - 10u, g * 0.6f);   /* a syndrum fill every fourth bar */
        break;
    case DR_HUSTLE:                             /* the snare and the clap together, sixteenth hats */
        if (sub == 0u) hit(DRM_KICK, 0, g);
        if (s == 4u || s == 12u) { hit(DRM_SNARE, 0, g * 0.7f); hit(DRM_CLAP, 0, g * 0.6f); }
        if (sub == 2u) hit(DRM_OHAT, 0, g * 0.5f);
        else hit(DRM_HAT, 0, g * (sub ? 0.3f : 0.45f));
        if (s == 14u || s == 15u) hit(DRM_SYN, s == 14u ? 2u : 4u, g * 0.5f);
        break;
    case DR_SYNDRUM:                            /* the pew on every off-beat */
        if (sub == 0u) hit(DRM_KICK, 0, g);
        if (s == 4u || s == 12u) hit(DRM_CLAP, 0, g * 0.75f);
        if (sub == 2u) hit(DRM_SYN, (s >> 2) & 1u ? 1u : 3u, g * 0.55f);
        hit(DRM_SHAKE, 0, g * (sub == 2u ? 0.5f : 0.3f));
        break;
    case DR_STARSHIP:
        if (s == 0u || s == 8u || s == 10u || s == 4u || s == 12u) hit(DRM_KICK, 0, g * (s == 10u ? 0.75f : 1.0f));
        if (s == 4u || s == 12u) hit(DRM_CLAP, 0, g * 0.8f);
        if (s == 2u || s == 10u) hit(DRM_OHAT, 0, g * 0.5f);
        hit(DRM_SHAKE, 0, g * (sub == 2u ? 0.45f : 0.25f));
        if (s >= 12u && (bar & 1u)) hit(DRM_SYN, s - 9u, g * 0.55f);      /* the toms going down */
        break;
    case DR_SLOW:                               /* half time */
        if (s == 0u || s == 7u || s == 10u) hit(DRM_KICK, 0, g * (s ? 0.7f : 1.0f));
        if (s == 8u) { hit(DRM_SNARE, 0, g * 0.8f); hit(DRM_CLAP, 0, g * 0.6f); }
        if (!(s & 1u)) hit(DRM_HAT, 0, g * (sub ? 0.25f : 0.35f));
        if (s == 14u) hit(DRM_OHAT, 0, g * 0.5f);
        if (fill && s == 15u) hit(DRM_SYN, 6, g * 0.6f);
        break;
    default: break;
    }
}

/* ------------------------------------------------------------------------------------------------ bass, stars */
static void bass_note(uint32_t note, uint32_t gate, float acc)
{
    bv.inc = note_hz((float)note + bend) * ISR;
    bv.fe = 1.0f;
    bv.env = 1.0f;
    bv.acc = acc;
    bv.on = 1;
    bv.gate = gate;
}
static void bass_step(uint32_t s)
{
    static const int8_t SEQ[4] = {0, 12, 7, 12};
    uint32_t e = s >> 1, ev = !(s & 1u);
    int32_t off = -1, root;
    float step_s = 1.0f / D.step_inc, gate = 0.6f, acc = 0.8f;
    if (D.bass <= 0.0f || !n_held) return;
    switch (D.line) {
    case L_OCTAVES: if (ev) { off = (e & 1u) ? 12 : 0; gate = 0.9f; acc = (e & 1u) ? 0.75f : 1.0f; } break;
    case L_SEQUENCE: off = SEQ[s & 3u]; gate = 0.7f; acc = (s & 3u) ? 0.65f : 1.0f; break;
    case L_GALLOP: if ((s & 3u) != 1u) { off = (s & 3u) == 3u ? 12 : 0; gate = 0.6f; acc = (s & 3u) ? 0.7f : 1.0f; } break;
    case L_OFFBEAT: if ((s & 3u) == 2u) { off = s == 14u ? 12 : 0; gate = 1.3f; acc = 1.0f; } break;
    case L_ORBIT: {
        uint32_t i = arp_i++ % (n_held * 2u);
        off = (int32_t)held[i % n_held] - (int32_t)held[0] + (i >= n_held ? 12 : 0);
        acc = (s & 3u) ? 0.65f : 1.0f;
        break;
    }
    case L_PEDAL: if (ev) { off = 0; gate = 0.5f; acc = (e & 1u) ? 0.7f : 1.0f; } break;
    default: break;
    }
    if (off < 0) return;
    root = held[0];
    while (root >= 40) root -= 12;
    while (root < 28) root += 12;
    bass_note((uint32_t)(root + off), (uint32_t)(step_s * gate), acc);
}
static void stars_step(uint32_t s)
{
    uint32_t h = hash32(sample_ctr + s * 7919u), n;
    if (D.stars <= 0.0f || !n_held) return;
    if ((h & 7u) < 3u && (s & 3u)) return;      /* not every sixteenth: they twinkle */
    n = held[(h >> 3) % n_held] + 24u;
    while (n > 98u) n -= 12u;
    st.inc = note_hz((float)n + bend) * ISR;
    st.amp = 0.6f + 0.4f * (float)((h >> 9) & 15u) * (1.0f / 15.0f);
    st.pan = (h >> 13) & 1u ? 0.8f : 0.2f;
    st.ph = st.mph = 0.0f;
    vis_star = 1.0f;
    vis_snote = (uint8_t)n;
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

/* ------------------------------------------------------------------------------------------------ the intro's bars */
/* A minor, F, G, E minor, the whistle on top singing E, F, G, then down to B */
static const uint8_t INTRO_CH[4][5] = {{45, 60, 64, 69, 76}, {41, 57, 60, 65, 77}, {43, 59, 62, 67, 79}, {40, 55, 59, 64, 71}};
static void intro_bar(uint32_t b)
{
    uint32_t i;
    for (i = 0; i < n_held; i++) untrig(held[i]);
    n_held = 0;
    if (b >= 4u) { intro_seq = 0; return; }
    for (i = 0; i < 5u; i++) { held_add(INTRO_CH[b][i]); trig(INTRO_CH[b][i], i ? 85u : 100u); }
}

/* ------------------------------------------------------------------------------------------------ the clock */
static void on_step(void)
{
    uint32_t s = step + 1u;
    if (s >= BAR) { s = 0; bar++; }
    step = s;
    vis_step = s;
    if (intro_seq && s == 0u) intro_bar(bar);
    if (run) drums_step(s);
    bass_step(s);
    stars_step(s);
}
static void restart_clock(void) { step = BAR - 1u; step_ph = 0.999f; arp_i = 0; }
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
            if ((D.bass > 0.0f || D.stars > 0.0f) && !n_held && !run && !pending_steps) restart_clock();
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
        case EV_PON: trig(a, b); break;         /* the intro's: the orchestra only */
        case EV_POFF: untrig(a); break;
        case EV_LIFT: lift_t = 0; break;
        case EV_INTRO: intro_seq = 1; run = 1; restart_clock(); bar = ~0u; break;
        case EV_ALLOFF:
            all_voices_off();
            n_held = 0;
            phys[0] = phys[1] = phys[2] = phys[3] = 0;
            n_phys = 0;
            bv.on = 0;
            intro_seq = 0;
            break;
        default: break;
        }
    }
}

/* ------------------------------------------------------------------------------------------------ render */
/* voices j0..j1-1 through n samples, each a whole block at once, into xb: on core 0,
 * and half of them on core 1 (H->c1_run) while core 0 does the other half, when the host has one that takes jobs */
static void voices(uint32_t j0, uint32_t j1, uint32_t n, float w, float *xb)
{
    uint32_t i, j;
    for (i = 0; i < n; i++) xb[i] = 0.0f;
    for (j = j0; j < j1; j++) {
        voice_t *v = &vo[j];
        if (!v->stage) continue;
        for (i = 0; i < n; i++) {
                float o, dt, dt2, a, b;
                if (!v->stage) break;
                switch (v->stage) {
                case 1: v->amp += (1.15f - v->amp) * D.ka; if (v->amp >= 1.0f) { v->amp = 1.0f; v->stage = 2; } break;
                case 2: v->amp += (D.sus - v->amp) * D.kd; if (v->amp - D.sus < 0.001f) v->stage = 3; break;
                case 3: v->amp = D.sus; break;
                default: v->amp -= v->amp * D.kr; if (v->amp < 0.0003f) { v->amp = 0.0f; v->stage = 0; } break;
                }
                dt = v->inc;
                dt2 = dt * D.det;
                v->ph += dt; if (v->ph >= 1.0f) v->ph -= 1.0f;
                v->ph2 += dt2; if (v->ph2 >= 1.0f) v->ph2 -= 1.0f;
                switch (D.wave) {
                case W_STRINGS: o = (saw(v->ph, dt, v->idt) + saw(v->ph2, dt2, v->idt)) * 0.5f; break;
                case W_BRASS: o = (saw(v->ph, dt, v->idt) + pulse(v->ph2, 0.5f, dt2, v->idt) * 0.8f) * 0.5f; break;
                case W_GLASS: {                     /* a carrier and its detuned twin on a modulator at 3.5 */
                    float m;
                    v->ph3 += dt * 3.5f; if (v->ph3 >= 1.0f) v->ph3 -= (float)(int32_t)v->ph3;
                    m = fsin1(v->ph3) * (0.06f + 0.24f * v->bell);
                    o = (fsin1(wrapm(v->ph + m)) + fsin1(wrapm(v->ph2 + m))) * 0.75f;
                    xb[i] += o * v->amp * v->vel;
                    continue;
                }
                default: o = (pulse(v->ph, w, dt, v->idt) + pulse(v->ph2, 1.0f - w, dt2, v->idt)) * 0.45f; break;
                }
                if (D.octave == OC_16 || D.octave == OC_ALL) {       /* 16': a saw an octave down */
                    a = dt * 0.5f;
                    v->ph3 += a; if (v->ph3 >= 1.0f) v->ph3 -= 1.0f;
                    o += saw(v->ph3, a, v->idt * 2.0f) * 0.42f;
                }
                if ((D.octave == OC_4 || D.octave == OC_ALL) && dt < 0.2f) {   /* 4': a saw an octave up */
                    b = dt * 2.0f;
                    v->ph4 += b; if (v->ph4 >= 1.0f) v->ph4 -= 1.0f;
                    o += saw(v->ph4, b, v->idt * 0.5f) * 0.3f;
                }
                xb[i] += o * v->amp * v->vel;
        }
    }
}
static struct { uint32_t n; float w; } vjob;
static float xb1[BLK];
#ifndef VSPLIT
#define VSPLIT 6u                            /* the voices core 0 makes; core 1 the rest, and the band (measured best) */
#endif
FI float vnoise(uint32_t *s) { *s = *s * 1664525u + 1013904223u; return (float)(int32_t)*s * (1.0f / 2147483648.0f); }
/* the lead, the stars, the bass and the drums through n samples into pl / pr / prin / pein: core 1's job after its
 * voices (their own noise) */
static uint32_t pseed = 0x6C8E9CF5u;
static float pl[BLK], pr[BLK], prin[BLK], pein[BLK];
static struct { float bf, bidt, lI, sidt; } pj;
static void band(uint32_t n)
{
    uint32_t i, j;
    float d, bf = pj.bf, bidt = pj.bidt, lI = pj.lI, sidt = pj.sidt;
    (void)j;
    for (i = 0; i < n; i++) {
        pl[i] = pr[i] = prin[i] = pein[i] = 0.0f;
        if (bv.gate && !--bv.gate) bv.on = 0;
        /* the lead */
        if (ld.on || ld.amp > 0.0003f) {
            float o;
            ld.amp += ((ld.on ? 1.0f : 0.0f) - ld.amp) * (ld.on ? 0.0035f : 0.0004f);
            ld.ph += ld.inc; if (ld.ph >= 1.0f) ld.ph -= 1.0f;
            o = fsin1(wrapm(ld.ph + fsin1(ld.ph) * lI));
            d = o * ld.amp * D.lead * chvol;
            pl[i] += d; pr[i] += d;
            prin[i] += d * 0.8f;
            pein[i] += d * 1.3f;
        }
        /* the stars: a bell, ratio 3, panned */
        if (st.amp > 0.0005f) {
            float o;
            st.ph += st.inc; if (st.ph >= 1.0f) st.ph -= 1.0f;
            st.mph += sidt; if (st.mph >= 1.0f) st.mph -= (float)(int32_t)st.mph;
            o = fsin1(wrapm(st.ph + fsin1(st.mph) * st.amp * 0.18f)) * st.amp * D.stars * chvol;
            st.amp *= 0.99978f;
            pl[i] += o * (1.0f - st.pan) * 1.6f; pr[i] += o * st.pan * 1.6f;
            prin[i] += o;
            pein[i] += o * 1.4f;
        }
        /* the bass: a saw and a square, a little apart, through a two-pole low-pass */
        if (bv.on || bv.amp > 0.0003f) {
            float dt = bv.inc, o, hp;
            bv.amp += ((bv.on ? 1.0f : 0.0f) - bv.amp) * (bv.on ? 0.08f : 0.004f);
            bv.env *= D.bdm;
            bv.ph += dt; if (bv.ph >= 1.0f) bv.ph -= 1.0f;
            bv.ph2 += dt * 1.004f; if (bv.ph2 >= 1.0f) bv.ph2 -= 1.0f;
            o = saw(bv.ph, dt, bidt) * 0.6f + pulse(bv.ph2, 0.5f, dt * 1.004f, bidt) * 0.4f;
            bv.lp += bf * bv.bp;
            hp = o - bv.lp - 0.5f * bv.bp;
            bv.bp += bf * hp;
            d = sat(bv.lp * 1.1f) * bv.amp * (0.25f + 0.75f * bv.env) * (0.6f + 0.4f * bv.acc) * D.bass * chvol;
            pl[i] += d; pr[i] += d;
            prin[i] += d * 0.08f;
        }
        /* the drums */
        if (k_amp > 0.0005f) {                  /* the kick: a sine falling fast, a click on top */
            k_ph = wrap1(k_ph + (50.0f + 150.0f * k_pe) * ISR);
            k_pe *= 0.9986f;
            k_amp *= 0.99968f;
            d = (fsin1(k_ph) * k_amp * 1.1f + vnoise(&pseed) * k_click * 0.15f) * k_g;
            k_click *= 0.9f;
            pl[i] += d; pr[i] += d;
        }
        if (c_amp > 0.0005f) {                  /* the clap: three bursts of band-passed noise, then a tail */
            float z = vnoise(&pseed), hp, e;
            hp = z - c_lp - 0.5f * c_bp;
            c_bp += 0.18f * hp;
            c_lp += 0.18f * c_bp;
            e = c_n < 1323u ? 1.0f - (float)(c_n % 441u) * (1.0f / 441.0f) : c_amp;
            if (c_n >= 1323u) c_amp *= 0.99955f;
            c_n++;
            d = c_bp * e * c_g * 0.9f;
            pl[i] += d; pr[i] += d * 0.9f;
            prin[i] += d * 1.1f;
        }
        if (s_nz > 0.0005f) {                   /* the snare: a tone and a noise tail */
            float z = vnoise(&pseed), hp;
            s_p1 = wrap1(s_p1 + 190.0f * ISR);
            d = fsin1(s_p1) * s_tone * 0.4f;
            s_tone *= 0.9992f;
            hp = z - s_lp - 0.7f * s_bp;
            s_bp += 0.35f * hp;
            s_lp += 0.35f * s_bp;
            d += (s_bp * 0.5f + z * 0.3f) * s_nz;
            s_nz *= 0.9997f;
            d *= s_g * 0.5f;
            pl[i] += d; pr[i] += d;
            prin[i] += d * 0.7f;
        }
        if (h_amp > 0.0005f) {                  /* the hats: noise, high-passed twice */
            float z = vnoise(&pseed), hp;
            h_lp += (z - h_lp) * 0.5f;
            hp = z - h_lp;
            d = hp * h_amp * h_g * 0.3f;
            h_amp -= h_amp * h_k;
            pl[i] += d * 0.75f; pr[i] += d;
            prin[i] += d * 0.3f;
        }
        if (sh_amp > 0.0005f) {                 /* the shaker: soft noise, gone in 50 ms */
            float z = vnoise(&pseed);
            sh_lp += (z - sh_lp) * 0.6f;
            d = (z - sh_lp) * sh_amp * sh_g * 0.16f;
            sh_amp *= sh_amp > 0.5f ? 0.9995f : 0.9985f;
            pl[i] += d; pr[i] += d * 0.7f;
        }
        if (y_amp > 0.0005f) {                  /* the syndrum: a sine diving, the pew, into the echo */
            y_ph = wrap1(y_ph + y_hz * ISR);
            y_hz *= 0.99988f;
            y_amp *= 0.99985f;
            d = (fsin1(y_ph) + vnoise(&pseed) * 0.05f) * y_amp * y_g * 0.55f;
            pl[i] += d * 0.8f; pr[i] += d * 1.1f;
            prin[i] += d * 0.7f;
            pein[i] += d * 0.6f;
        }
        if (z_amp > 0.0005f) {                  /* the laser: a squared sine falling */
            z_ph = wrap1(z_ph + z_hz * ISR);
            z_hz *= 0.99975f;
            z_amp *= 0.99992f;
            d = sat(fsin1(z_ph) * 2.5f) * z_amp * z_g * 0.3f;
            pl[i] += d * 1.1f; pr[i] += d * 0.8f;
            prin[i] += d;
            pein[i] += d;
        }
        if (lift_t < LIFT_N) {                  /* LIFTOFF: noise through a band that climbs, louder as it goes */
            float z = vnoise(&pseed), hp, a = (float)lift_t * (1.0f / (float)LIFT_N);
            hp = z - l_lp - 0.25f * l_bp;
            l_bp += l_f * hp;
            l_lp += l_f * l_bp;
            d = (l_bp * 0.7f + z * 0.08f) * a * a * 0.55f;
            pl[i] += d; pr[i] += d;
            prin[i] += d;
            if (++lift_t == LIFT_N) {           /* the top: the boom, the laser, a crash */
                hit(DRM_KICK, 0, 1.0f);
                hit(DRM_SYN, 7, 1.0f);
                hit(DRM_ZAP, 0, 0.9f);
                hit(DRM_CRASH, 0, 0.8f);
                vis_lift = 1.5f;
            }
        }
    }
}
static void voices_c1(uint32_t arg) { (void)arg; voices(VSPLIT, NV, vjob.n, vjob.w, xb1); band(vjob.n); }
static uint8_t c1_ok = 1;                       /* 0: core 1 missed a job's deadline, the host holds it now */

static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j, c;
    float cut_note, g, fk, peak = 0.0f, vib, w, kfd = 1.0f - D.kfd, bf, bidt, lidt, lI, sidt, xb[BLK];
    int midi_clk = sample_ctr - clk_seen < 22050u && clk_seen;

    if (kfd < 0.0f) kfd = 0.0f;
    pwm_ph = wrap1(pwm_ph + 0.4f * (float)BLK * ISR);
    w = 0.5f + 0.36f * fsin1(pwm_ph);
    vib = 0.0f;
    for (j = 0; j < NV; j++) {
        voice_t *v = &vo[j];
        float hz;
        if (!v->stage) continue;
        if (v->vramp < 1.0f) v->vramp += (float)BLK / (0.8f * SR);
        hz = note_hz((float)v->key + bend + wheel * v->vramp * 0.3f * fsin1(ld.vph));
        v->inc = clampf(hz * ISR, 0.00001f, 0.45f);
        v->idt = 1.0f / v->inc;
        v->bell *= 0.9985f;
    }
    /* the filter's envelope: up with the attack, down after it */
    if (fenv_up) { fenv += (1.0f - fenv) * clampf(D.ka * (float)BLK, 0.002f, 0.6f); if (fenv > 0.97f) fenv_up = 0; }
    else fenv *= kfd;
    cut_note = 24.0f + (float)P.cutoff * 1.0f + fenv * D.fenv_amt;
    g = em1(2.0f * PI * note_hz(clampf(cut_note, 10.0f, 130.0f)) / (2.0f * SR));
    if (g > 0.9f) g = 0.9f;
    fk = D.res;
    /* the phaser's sweep: a coefficient a side, a block at a time */
    ph_lfo = wrap1(ph_lfo + D.sweep);
    for (c = 0; c < 2u; c++) {
        float lf = 0.5f + 0.5f * fsin1(wrap1(ph_lfo + (c ? 0.25f : 0.0f))), x = PI * 250.0f * fexp2(lf * 4.6f) * ISR, t;
        t = x * (1.0f + x * x * 0.3333f);
        ap_a[c] = (t - 1.0f) / (t + 1.0f);
    }
    /* the bass's filter */
    bv.fe -= bv.fe * 0.006f * (float)BLK;
    if (bv.fe < 0.0f) bv.fe = 0.0f;
    bf = 2.0f * PI * note_hz(clampf(30.0f + D.btone * 50.0f + bv.fe * bv.acc * 38.0f, 20.0f, 118.0f)) * ISR;
    if (bf > 0.85f) bf = 0.85f;
    bidt = 1.0f / (bv.inc > 0.00001f ? bv.inc : 0.00001f);
    /* the lead: the top key, gliding there, the vibrato coming in late */
    {
        uint32_t want = D.lead > 0.0f && n_held;
        if (want) {
            float t = (float)held[n_held - 1u];
            if (!ld.on && ld.amp < 0.02f) ld.cur = t;
            if (t != ld.tgt) { ld.vd = 0.0f; ld.tgt = t; }
        }
        ld.on = want;
        ld.cur += (ld.tgt - ld.cur) * D.kglide;
        ld.vph = wrap1(ld.vph + 5.6f * (float)BLK * ISR);
        if (ld.vd < 1.0f) ld.vd += (float)BLK * ISR * 1.6f;
        vib = fsin1(ld.vph) * (D.vib * ld.vd * ld.vd + wheel);
        ld.inc = clampf(note_hz(ld.cur + bend + vib) * ISR, 0.00001f, 0.45f);
        lidt = 0.05f + D.ltone * 0.42f;         /* the FM's depth: a whistle to a reed */
        lI = lidt;
        vis_lead = ld.amp;
        vis_lnote = (uint8_t)ld.tgt;
    }
    sidt = st.inc * 3.0f;
    if (lift_t < LIFT_N) {                      /* the riser's band climbs */
        float x = (float)lift_t * (1.0f / (float)LIFT_N);
        l_f = clampf(2.0f * PI * 180.0f * fexp2(x * 5.3f) * ISR, 0.0f, 0.9f);
        vis_lift = x;
    }

    /* the step clock first, for the block: what a step starts begins with it (16 samples, 0.36 ms) */
    if (!midi_clk)
        for (i = 0; i < n; i++) {
                step_ph += D.step_inc;
                if (step_ph >= 1.0f) { step_ph -= 1.0f; on_step(); }
        }
    /* the voices, half of them on core 1 when it takes the job */
    {
        int c1 = 0;
        pj.bf = bf; pj.bidt = bidt; pj.lI = lI; pj.sidt = sidt;
        if (c1_ok && HB_HOST_HAS(H, c1_wait)) { vjob.n = n; vjob.w = w; c1 = H->c1_run(voices_c1, 0); }
        voices(0, c1 ? VSPLIT : NV, n, w, xb);
        if (!c1) band(n);
        if (c1) {
            if (H->c1_wait() != 0) { c1_ok = 0; voices(VSPLIT, NV, n, w, xb1); band(n); }   /* (on, from where it left) */
            for (i = 0; i < n; i++) { xb[i] += xb1[i]; }
        }
    }

    for (i = 0; i < n; i++) {
        float x = xb[i], l, r, d, s, rin = 0.0f, ein = 0.0f, ol, or_;
        x *= 0.28f;
        for (j = 0; j < 2; j++) {
            float in = sat(x * (1.0f + 0.4f * fk) - fk * f4);
            f1 += g * (in - f1);
            f2 += g * (f1 - f2);
            f3 += g * (f2 - f3);
            f4 += g * (f3 - f4);
        }
        s = f4;
        d = s - dc_x[0] + 0.9975f * dc_y[0]; dc_x[0] = s; dc_y[0] = d; s = d * chvol;
        ol = or_ = s;
        /* the ensemble: three taps, each on a slow and a fast swing, 120 degrees apart */
        if (D.ens > 0.0f) {
            float tp[3];
            uint32_t k;
            ch_buf[ch_w & (CH_N - 1u)] = s;
            ens_s = wrap1(ens_s + 0.62f * ISR);
            ens_f = wrap1(ens_f + 6.1f * ISR);
            for (k = 0; k < 3u; k++) {
                float o3 = (float)k * 0.33333f, dl = 330.0f + 150.0f * tri1(ens_s + o3) + 14.0f * tri1(ens_f + o3), fr;
                uint32_t il = (uint32_t)dl;
                fr = dl - (float)il;
                tp[k] = ch_buf[(ch_w - il) & (CH_N - 1u)] * (1.0f - fr) + ch_buf[(ch_w - il - 1u) & (CH_N - 1u)] * fr;
            }
            ch_w++;
            ol = s * (1.0f - D.ens * 0.45f) + (tp[0] + tp[1] * 0.5f) * D.ens * 0.62f;
            or_ = s * (1.0f - D.ens * 0.45f) + (tp[2] + tp[1] * 0.5f) * D.ens * 0.62f;
        }
        /* the phaser, on the orchestra */
        if (D.ph > 0.0f) {
            float *ins[2], yv;
            uint32_t k;
            ins[0] = &ol; ins[1] = &or_;
            for (c = 0; c < 2u; c++) {
                float in = *ins[c] + ap_fb[c] * D.ph * 0.55f, a = ap_a[c];
                for (k = 0; k < 4u; k++) {
                    yv = a * in + ap_x[c][k] - a * ap_y[c][k];
                    ap_x[c][k] = in;
                    ap_y[c][k] = yv;
                    in = yv;
                }
                ap_fb[c] = in;
                *ins[c] = *ins[c] * (1.0f - D.ph * 0.5f) + in * D.ph * 0.5f;
            }
        }
        l = ol; r = or_;
        rin = (ol + or_) * 0.5f;
        ein = rin * 0.4f;
        /* the lead, the stars, the bass, the drums (made for the block beforehand, by core 1 when it takes the job) */
        l += pl[i]; r += pr[i]; rin += prin[i]; ein += pein[i];
        /* the echo, dotted eighths, ping-pong, at half rate; and the hall, at half rate too */
        ec_acc += ein * 0.5f;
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
                for (c = 0; c < 4u; c++) {
                    float *bb = RV_CB[c], y = bb[rv_ci[c]];
                    rv_lp[c] += 0.55f * (y - rv_lp[c]);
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
        l = sat(l * 0.72f) * 30000.0f;
        r = sat(r * 0.72f) * 30000.0f;
        if (fabsf_(l) > peak) peak = fabsf_(l);
        out[2 * i] += (int32_t)l;
        out[2 * i + 1u] += (int32_t)r;
    }
    sample_ctr += n;
    vis_peak = peak * (1.0f / 30000.0f);
    for (j = 0; j < NV; j++) {
        vis_amp[j] = vo[j].stage ? vo[j].amp * vo[j].vel : 0.0f;
        vis_note[j] = vo[j].key;
    }
    if (vis_beat > 0.0f) vis_beat *= 0.9975f;  /* about 150 ms (a block is 16 samples) */
    if (vis_star > 0.0f) vis_star *= 0.996f;
    if (lift_t >= LIFT_N && vis_lift > 0.0f) vis_lift *= 0.9985f;
}
#ifdef COSMIQUE_PROFILE                         /* a build to measure with: render's share of the chip, on the screen */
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
    ens_s = dnz(ens_s);
    ens_f = dnz(ens_f);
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
    c_lp = dnz(c_lp);
    c_bp = dnz(c_bp);
    c_amp = dnz(c_amp);
    s_lp = dnz(s_lp);
    s_bp = dnz(s_bp);
    h_amp = dnz(h_amp);
    h_lp = dnz(h_lp);
    y_amp = dnz(y_amp);
    sh_amp = dnz(sh_amp);
    sh_lp = dnz(sh_lp);
    z_amp = dnz(z_amp);
    l_lp = dnz(l_lp);
    l_bp = dnz(l_bp);
    for (i = 0; i < sizeof ap_x / sizeof(float); i++) ((float *)ap_x)[i] = dnz(((float *)ap_x)[i]);
    for (i = 0; i < sizeof ap_y / sizeof(float); i++) ((float *)ap_y)[i] = dnz(((float *)ap_y)[i]);
    for (i = 0; i < sizeof ap_fb / sizeof(float); i++) ((float *)ap_fb)[i] = dnz(((float *)ap_fb)[i]);
    for (i = 0; i < sizeof rv_lp / sizeof(float); i++) ((float *)rv_lp)[i] = dnz(((float *)rv_lp)[i]);
    for (i = 0; i < sizeof dc_x / sizeof(float); i++) ((float *)dc_x)[i] = dnz(((float *)dc_x)[i]);
    for (i = 0; i < sizeof dc_y / sizeof(float); i++) ((float *)dc_y)[i] = dnz(((float *)dc_y)[i]);
    bv.fe = dnz(bv.fe);
    bv.env = dnz(bv.env);
    k_pe = dnz(k_pe);
    k_click = dnz(k_click);
    s_tone = dnz(s_tone);
    s_nz = dnz(s_nz);
    vis_beat = dnz(vis_beat);
    vis_star = dnz(vis_star);
    vis_lift = dnz(vis_lift);
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o;
#ifdef COSMIQUE_PROFILE
    uint32_t t0 = H->ticks();
#endif
    if (derived_rev != patch_rev) {
        derived_rev = patch_rev;
        derive();
    }
    events();
    while (pending_steps) { pending_steps--; on_step(); }
    flush_states();
    for (o = 0; o < n; o += BLK) block(out + 2u * o, n - o < BLK ? n - o : BLK);
#ifdef COSMIQUE_PROFILE
    {   /* ticks are 24 MHz: n frames have n / 44100 s */
        uint32_t pct = (H->ticks() - t0) * 100u / (n * 544u);
        prof_now = pct;
        if (pct > prof_max) prof_max = pct;
    }
#endif
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x31515343u                   /* "CSQ1" */
#define BANK_MAGIC 0x42515343u                  /* "CSQB" */
static struct { uint32_t magic; uint8_t preset, oct, page, next; patch_t p; } set;   /* next: the USER slot SAVE takes next (bits 0, 1), those it took (2..5) */
static struct { uint32_t magic; patch_t p[N_USER]; } bank;
static uint32_t save_slot(void);
static uint32_t dirty, t_save;
enum { PG_ORCH, PG_SHAPE, PG_BASS, PG_LEAD, PG_FX, PG_BEAT, N_PAGES };
static void touched(void) { dirty = 1; t_save = H->ms(); patch_rev++; }
static void show_name(void)
{
    static char s[32];
    char *d = s;
    const char *a = "COSMIQUE ";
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
    show_name();
    touched();
}

/* ------------------------------------------------------------------------------------------------ colours, font */
#define C_BLACK 0x0000u
#define C_WHITE 0xFFFFu
#define C_SILVER HB_RGB(210, 215, 235)
#define C_GREY HB_RGB(140, 130, 165)
#define C_DIM HB_RGB(34, 16, 58)
#define C_VIOLET HB_RGB(180, 92, 255)
#define C_PINK HB_RGB(255, 60, 170)
#define C_CYAN HB_RGB(60, 225, 215)
#define C_GOLD HB_RGB(255, 180, 60)
#define SW(c) ((uint16_t)(((uint32_t)(c) >> 8) | ((uint32_t)(c) << 8)))   /* as blit() takes it */
static const uint16_t BAR_C[4] = {HB_RGB(255, 60, 170), HB_RGB(255, 160, 50), HB_RGB(60, 225, 215), HB_RGB(180, 92, 255)};
/* the floor's colours, one a beat */
static const uint8_t TINT[6][3] = {{255, 40, 160}, {255, 150, 30}, {40, 230, 200}, {170, 70, 255}, {255, 90, 60}, {80, 160, 255}};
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
/* chrome, top to bottom: a pale sky, white at the line, a magenta ground, gold at the foot */
static uint16_t chrome(uint32_t y, uint32_t h)
{
    static const uint8_t CHR[6][3] = {{120, 170, 255}, {210, 230, 255}, {255, 255, 255}, {200, 60, 200}, {255, 90, 150}, {255, 200, 80}};
    uint32_t q = y * 5u * 16u / (h ? h : 1u), i = q >> 4, f = q & 15u;
    if (i >= 5u) return HB_RGB(CHR[5][0], CHR[5][1], CHR[5][2]);
    return mixc(HB_RGB(CHR[i][0], CHR[i][1], CHR[i][2]), HB_RGB(CHR[i + 1u][0], CHR[i + 1u][1], CHR[i + 1u][2]), f);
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
    if (y < 0) y = 0;
    if (y >= ART_H) y = ART_H - 1;
    b = ART_PX[(uint32_t)(y * ART_W + x) >> 1];
    return (x & 1) ? b & 15u : (uint32_t)b >> 4;
}
FI uint32_t nib(const uint8_t *m, uint32_t w, int32_t x, int32_t y)
{
    uint8_t b = m[((uint32_t)y * w + (uint32_t)x) >> 1];
    return (x & 1) ? b & 15u : (uint32_t)b >> 4;
}
/* what a frame of the painting looks like, worked out once a frame: lut[colour][glow 0..3] for the floor, the
 * neon pulsing, and the mirror ball's own */
static uint16_t lut[16][4], ball_c[16];
static uint8_t glow_x[240];                    /* the notes' light on the floor, a column at a time, 0..3 */
static struct { float bright, hot, ball, flash; uint32_t tint; } L;
static void build_lut(void)
{
    uint32_t i, gl, ch;
    const uint8_t *tn = TINT[L.tint % 6u];
    for (i = 0; i < 16u; i++) {
        float c[3], k = (ART_HOT >> i & 1u) ? L.hot : 1.0f;
        for (ch = 0; ch < 3u; ch++) c[ch] = (float)ART_RGB[i][ch] * k;
        for (gl = 0; gl < 4u; gl++) {
            float o[3];
            for (ch = 0; ch < 3u; ch++) {
                o[ch] = c[ch] + ((float)tn[ch] - c[ch] * 0.5f) * (float)gl * 0.17f;
                o[ch] = (o[ch] + (255.0f - o[ch]) * L.flash) * L.bright;
            }
            lut[i][gl] = rgbf(o[0], o[1], o[2]);
        }
        ball_c[i] = rgbf((c[0] + (255.0f - c[0]) * L.ball + (255.0f - c[0]) * L.flash) * L.bright,
                         (c[1] + (245.0f - c[1]) * L.ball + (255.0f - c[1]) * L.flash) * L.bright,
                         (c[2] + (255.0f - c[2]) * L.ball + (255.0f - c[2]) * L.flash) * L.bright);
    }
}
FI uint16_t scene_px(int32_t ax, int32_t ay, uint32_t gl)
{
    uint32_t ix = art_ix(ax, ay);
    if (ix >= 11u && ax >= BALL_X0 && ax < BALL_X1 && ay >= BALL_Y0 && ay < BALL_Y1) return ball_c[ix];
    return lut[ix][ay >= FLOOR_Y ? gl : 0u];
}
/* the notes' light: a pool on the floor under each note that sounds, where it would sit on a keyboard */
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
    for (j = 0; j < 24u; j++) gw[j] *= 0.75f;
    for (j = 0; j < NV; j++) {
        float a = vis_amp[j];
        if (a <= 0.02f) continue;
        glow_add(((int32_t)vis_note[j] - 36) * 24 / 48, a * 3.0f);
    }
    if (vis_lead > 0.05f) glow_add(((int32_t)vis_lnote - 36) * 24 / 48, vis_lead * 3.4f);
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

/* the stars: a field in 3D, flying at us; drawn as points, as streaks when they go fast */
#define N_STARS 60
#define N_SPTS 480
static struct { float x, y, z; } star[N_STARS];
static struct { int16_t x, y; uint16_t c; } spt[N_SPTS];
static uint32_t n_spt;
static void star_new(uint32_t i, uint32_t far)
{
    star[i].x = (float)(int32_t)(urand() % 2001u) * 0.001f - 1.0f;
    star[i].y = (float)(int32_t)(urand() % 2001u) * 0.001f - 1.0f;
    star[i].z = far ? 1.0f : 0.1f + (float)(urand() % 900u) * 0.001f;
}
static void stars_frame(float speed, int32_t cx, int32_t cy, int32_t y_hi, float glow)
{
    uint32_t i;
    n_spt = 0;
    for (i = 0; i < N_STARS; i++) {
        float z = star[i].z, z2, iz, iz2, b;
        int32_t px, py, qx, qy, k, nk, dx, dy;
        uint16_t c;
        star[i].z = z - speed;
        if (star[i].z <= 0.04f) { star_new(i, 1); continue; }
        z = star[i].z;
        z2 = z + speed * 3.0f + 0.004f;
        iz = 1.0f / z;
        iz2 = 1.0f / z2;
        px = cx + (int32_t)(star[i].x * 70.0f * iz);
        py = cy + (int32_t)(star[i].y * 70.0f * iz);
        if (px < 0 || px >= 240 || py < 0 || py >= y_hi) { star_new(i, 1); continue; }
        qx = cx + (int32_t)(star[i].x * 70.0f * iz2);
        qy = cy + (int32_t)(star[i].y * 70.0f * iz2);
        b = clampf((1.1f - z) * (0.7f + glow), 0.15f, 1.0f);
        c = (i % 5u) == 0u ? rgbf(255.0f * b, 150.0f * b, 230.0f * b) : (i % 5u) == 1u ? rgbf(150.0f * b, 200.0f * b, 255.0f * b)
                                                                                      : rgbf(255.0f * b, 255.0f * b, 255.0f * b);
        dx = qx - px; dy = qy - py;
        nk = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy) ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
        if (nk > 14) nk = 14;
        for (k = 0; k <= nk && n_spt < N_SPTS; k++) {
            int32_t x = nk ? px + dx * k / nk : px, y = nk ? py + dy * k / nk : py;
            spt[n_spt].x = (int16_t)x;
            spt[n_spt].y = (int16_t)y;
            spt[n_spt].c = k ? dimc(c, (uint32_t)(8 - k * 6 / (nk + 1))) : c;
            n_spt++;
        }
        if (z < 0.3f && n_spt + 2u < N_SPTS && py + 1 < y_hi && px + 1 < 240) {   /* near ones are bigger */
            spt[n_spt].x = (int16_t)(px + 1); spt[n_spt].y = (int16_t)py; spt[n_spt++].c = c;
            spt[n_spt].x = (int16_t)px; spt[n_spt].y = (int16_t)(py + 1); spt[n_spt++].c = c;
        }
    }
}
/* the stars' points that fall on rows y0 .. y0 + rows - 1 of the screen, into the strip */
static void stars_put(int32_t y0, int32_t rows)
{
    uint32_t i;
    for (i = 0; i < n_spt; i++) {
        int32_t y = spt[i].y - y0;
        if (y >= 0 && y < rows && spt[i].x >= 0 && spt[i].x < 240) strip[(uint32_t)y * 240u + (uint32_t)spt[i].x] = SW(spt[i].c);
    }
}
/* a sparkle: a cross of light, for STARS' bell */
static void sparkle(int32_t sx, int32_t sy, int32_t y0, int32_t rows, float a)
{
    int32_t k, n = 2 + (int32_t)(a * 6.0f);
    uint16_t c = rgbf(255.0f, 240.0f, 255.0f);
    for (k = -n; k <= n; k++) {
        uint16_t cc = dimc(c, (uint32_t)(8 - (k < 0 ? -k : k) * 7 / (n + 1)));
        int32_t y = sy - y0, x = sx + k;
        if (y >= 0 && y < rows && x >= 0 && x < 240) strip[(uint32_t)y * 240u + (uint32_t)x] = SW(cc);
        y = sy + k - y0;
        if (y >= 0 && y < rows && sx >= 0 && sx < 240) strip[(uint32_t)y * 240u + (uint32_t)sx] = SW(cc);
    }
}

/* the intro: a frame at time t (ms) */
#define T_TITLE 300u                            /* the title starts coming */
#define T_HIT 2400u                             /* the boom: the painting fades in, four bars start */
#define T_SUB 3800u
#define SPL_LEN (T_HIT + 4u * 1935u + 180u)      /* four bars at 124 */
static uint32_t splash_on, splash_t0, splash_last;
static patch_t saved_p;
static struct { int32_t ox, tcy; float z, talpha, twhite, salpha; } F;
FI float ease_io(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
static void splash_params(uint32_t t)
{
    float fade_in = t < T_HIT ? 0.0f : clampf((float)(t - T_HIT) / 900.0f, 0.0f, 1.0f);
    float fade_out = t > SPL_LEN - 600u ? (float)(SPL_LEN - t) / 600.0f : 1.0f;
    float warp = t < T_HIT ? 0.004f + 0.05f * ease_io((float)t / (float)T_HIT) : 0.004f + 0.05f * (1.0f - ease_io((float)(t - T_HIT) / 1200.0f));
    F.z = 0.15f + 0.85f * ease_io(((float)t - (float)T_TITLE) / (float)(T_HIT - T_TITLE));
    F.talpha = clampf(((float)t - (float)T_TITLE) / 700.0f, 0.0f, 1.0f) * fade_out;
    F.twhite = t >= T_HIT && t < T_HIT + 300u ? 1.0f - (float)(t - T_HIT) / 300.0f : 0.0f;
    F.tcy = 120 - (int32_t)(78.0f * ease_io(((float)t - (float)T_HIT - 200.0f) / 1200.0f));
    F.salpha = clampf(((float)t - (float)T_SUB) / 800.0f, 0.0f, 1.0f) * fade_out;
    F.ox = (int32_t)(120.0f * ease_io(((float)t - (float)T_HIT) / (float)(SPL_LEN - T_HIT - 200u)));
    L.bright = fade_in * fade_out;
    L.hot = 1.0f + vis_beat * 0.25f;
    L.ball = vis_beat * 0.5f;
    L.flash = F.twhite * 0.8f;
    L.tint = vis_kicks;
    build_lut();
    glow_columns();
    stars_frame(warp, 120, 110, 240, F.twhite + 0.4f);
}
static void splash_rows(uint32_t y0, uint32_t rows)
{
    uint32_t yy, x;
    int32_t tw = (int32_t)((float)TBIG_W * F.z), th = (int32_t)((float)TBIG_H * F.z), tx0 = 120 - tw / 2, ty0 = F.tcy - th / 2;
    uint16_t sc = dimc(C_CYAN, (uint32_t)(F.salpha * 8.0f));
    float iz = 1.0f / F.z;
    for (yy = 0; yy < rows; yy++) {             /* the painting (or the black) first */
        int32_t y = (int32_t)(y0 + yy);
        uint16_t *o = strip + yy * 240u;
        for (x = 0; x < 240u; x++) o[x] = SW(L.bright > 0.0f ? scene_px((int32_t)x + F.ox, y, glow_x[x]) : C_BLACK);
    }
    stars_put((int32_t)y0, (int32_t)rows);      /* the stars on it, the titles over both */
    for (yy = 0; yy < rows; yy++) {
        int32_t y = (int32_t)(y0 + yy), tv = (int32_t)((float)(y - ty0) * iz), sv = y - (F.tcy + 26);
        uint16_t *o = strip + yy * 240u;
        uint32_t in_t = F.talpha > 0.0f && y >= ty0 && tv < TBIG_H && tv >= 0, in_s = F.salpha > 0.0f && sv >= 0 && sv < TSUB_H;
        uint16_t tc;
        if (!in_t && !in_s) continue;
        tc = in_t ? mixc(dimc(chrome((uint32_t)tv, TBIG_H), (uint32_t)(F.talpha * 8.0f)), C_WHITE, (uint32_t)(F.twhite * 16.0f)) : 0;
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint16_t c = SW(o[x]);
            uint32_t a;
            if (in_t && xi >= tx0 && xi < tx0 + tw) {
                int32_t tu = (int32_t)((float)(xi - tx0) * iz);
                if (tu >= 0 && tu < TBIG_W && (a = nib(TBIG, TBIG_W, tu, tv)) != 0u) c = mixc(c, tc, a + (a >> 3));
            }
            if (in_s) {
                int32_t su = xi - (120 - TSUB_W / 2);
                if (su >= 0 && su < TSUB_W && (a = nib(TSUB, TSUB_W, su, sv)) != 0u) c = mixc(c, sc, a + (a >> 3));
            }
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
/* what the intro plays: a string chord swelling under a riser; at the boom the machine's own four bars */
static void splash_sounds(uint32_t from, uint32_t to)
{
#define CUE(ms) (from < (ms) && to >= (ms))
    if (CUE(T_TITLE)) { push(EV_PON, 57, 70); push(EV_PON, 64, 60); push(EV_PON, 69, 60); push(EV_PON, 45, 70); }
    if (CUE(T_HIT - (uint32_t)(LIFT_N / 44u))) push(EV_LIFT, 0, 0);
    if (CUE(T_HIT - 20u)) { push(EV_POFF, 57, 0); push(EV_POFF, 64, 0); push(EV_POFF, 69, 0); push(EV_POFF, 45, 0); }
    if (CUE(T_HIT)) push(EV_INTRO, 0, 0);
#undef CUE
}

/* the painting over the panel: all of it, two thirds its size, the stars drifting over its sky */
#define ST_Y 24
#define ST_H 96
#define ST_ART0 92                              /* the picture's row at the stage's top: the floor comes into view */
static char osd[24];
static uint32_t osd_len;
static int32_t shake;
static void stage_rows(uint32_t y0, uint32_t rows)
{
    uint32_t yy, x;
    for (yy = 0; yy < rows; yy++) {
        int32_t sy = (int32_t)(y0 + yy), ay = ST_ART0 + (sy + shake) * 3 / 2 - 48, tr = sy - 5;
        uint16_t *o = strip + yy * 240u;
        uint32_t text = tr >= -1 && tr < 16;
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint16_t c = scene_px(xi * 3 / 2, ay, glow_x[x]);
            if (text) {                         /* the sound, as a seventies display shows it */
                int32_t tx = xi - 6;
                if (tr >= 0 && lit(osd, osd_len, tx >> 1, tr >> 1)) c = C_CYAN;
                else if (tr >= 1 && tx >= 1 && lit(osd, osd_len, (tx - 1) >> 1, (tr - 1) >> 1)) c = C_BLACK;
            }
            o[x] = SW(c);
        }
    }
}
static void draw_stage(void)
{
    uint32_t now = H->ms(), y;
    char *d = osd;
    const char *a;
    float lift = vis_lift;
    L.bright = 1.0f;
    L.hot = clampf(0.85f + vis_beat * 0.35f + vis_peak * 0.2f, 0.7f, 1.4f);
    L.ball = clampf(vis_beat * 0.55f + vis_star * 0.2f, 0.0f, 0.8f);
    L.flash = lift > 1.0f ? (lift - 1.0f) * 1.2f : 0.0f;
    L.tint = vis_kicks;
    shake = lift > 0.3f && lift <= 1.0f ? (int32_t)(hash32(now / 30u) % (uint32_t)(1 + (int32_t)(lift * 6.0f))) - (int32_t)(lift * 3.0f) : 0;
    build_lut();
    glow_columns();
    stars_frame(0.0025f + (lift <= 1.0f ? lift * lift * 0.11f : 0.0f) + vis_beat * 0.003f, 120, 30, ST_H - 30, vis_peak);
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
        stage_rows(y, 16u);
        stars_put((int32_t)y, 16);
        if (vis_star > 0.1f) {
            int32_t sx = ((int32_t)vis_snote - 60) * 240 / 40, sy = 18 + (int32_t)(hash32(vis_snote) % 40u);
            sparkle(sx < 4 ? 4 : sx > 236 ? 236 : sx, sy, (int32_t)y, 16, vis_star);
        }
        H->blit(0, ST_Y + (int32_t)y, 240, 16, strip);
    }
}

/* ------------------------------------------------------------------------------------------------ the panel's text */
typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const WAVE_N[N_WAVE] = {"STRINGS", "BRASS", "GLASS", "VOX"};
static const char *const OCT_N[N_OCTL] = {"8", "16+8", "8+4", "16+8+4"};
static const char *const LINE_N[N_LINE] = {"OCTAVES", "SEQUENCE", "GALLOP", "OFFBEAT", "ORBIT", "PEDAL"};
static const char *const DRUM_N[N_DRUMS] = {"OFF", "GALAXY", "HUSTLE", "SYNDRUM", "STARSHIP", "SLOW"};
static const char *const CHORD_N[N_CHORD] = {"OFF", "OCTAVE", "FIFTH", "MIN7", "MAJ7", "SUS4"};
#define F_(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"WAVE", F_(wave), 0, N_WAVE - 1, WAVE_N}, {"DETUNE", F_(detune), 0, 100, 0}, {"OCTAVE", F_(octave), 0, N_OCTL - 1, OCT_N}, {"ENSEMBLE", F_(ensemble), 0, 100, 0}},
    {{"CUTOFF", F_(cutoff), 0, 100, 0}, {"RESO", F_(reso), 0, 100, 0}, {"ATTACK", F_(attack), 0, 100, 0}, {"RELEASE", F_(release), 0, 100, 0}},
    {{"BASS", F_(bass), 0, 100, 0}, {"LINE", F_(line), 0, N_LINE - 1, LINE_N}, {"TONE", F_(btone), 0, 100, 0}, {"DECAY", F_(bdecay), 0, 100, 0}},
    {{"LEAD", F_(lead), 0, 100, 0}, {"GLIDE", F_(glide), 0, 100, 0}, {"VIBRATO", F_(vibrato), 0, 100, 0}, {"TONE", F_(ltone), 0, 100, 0}},
    {{"REVERB", F_(reverb), 0, 100, 0}, {"ECHO", F_(echo), 0, 100, 0}, {"PHASER", F_(phaser), 0, 100, 0}, {"SWEEP", F_(sweep), 0, 100, 0}},
    {{"TEMPO", F_(tempo), 60, 160, 0}, {"DRUMS", F_(drums), 0, N_DRUMS - 1, DRUM_N}, {"KIT", F_(kit), 0, 100, 0}, {"STARS", F_(stars), 0, 100, 0}},
};
#undef F_
static const char *const PAGE_N[N_PAGES] = {"ORCHESTRA", "SHAPE", "THE BASS", "THE LEAD", "SPACE", "BEAT"};
static const char *const HINT_N[N_PAGES] = {"ALGO = CUTOFF", "ALGO SWEEPS IT", "SELECT = LINE", "THE TOP KEY SINGS",
                                            "SCL = LIFTOFF", "ARP CHORD  REC HOLD"};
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
    static const uint8_t OFFS[] = {__builtin_offsetof(patch_t, bass), __builtin_offsetof(patch_t, lead),
                                   __builtin_offsetof(patch_t, stars), __builtin_offsetof(patch_t, glide),
                                   __builtin_offsetof(patch_t, ensemble), __builtin_offsetof(patch_t, phaser)};
    uint32_t i;
    if (q->names) { put_s(d, q->names[v > q->hi ? q->hi : v]); return; }
    for (i = 0; i < sizeof OFFS; i++) if (q->off == OFFS[i] && !v) { put_s(d, "OFF"); return; }
    put_u(d, v);
}
static uint32_t drawn_page = ~0u, drawn_vals[4], drawn_info = ~0u, drawn_step = ~0u, drawn_head = ~0u, t_frame, need_full;
static void draw_head(void)
{
    uint32_t y, x, part;
    char t[8], *p;
    for (part = 0; part < 2u; part++) {         /* the title in chrome on black, in two strips */
        uint32_t rows = part ? 8u : 16u, base = part * 16u;
        for (y = 0; y < rows; y++)
            for (x = 0; x < 240u; x++) {
                int32_t ty = (int32_t)(base + y) - 3, tx = (int32_t)x - 6;
                uint16_t c = C_BLACK;
                if (ty >= 0 && ty < THEAD_H && tx >= 0 && tx < THEAD_W) {
                    uint32_t a = nib(THEAD, THEAD_W, tx, ty);
                    if (a) c = mixc(C_BLACK, chrome((uint32_t)ty, THEAD_H), a + (a >> 3));
                }
                if (base + y >= 22u) c = mixc(C_PINK, C_VIOLET, x * 16u / 240u);   /* a neon line under it */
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
        H->text(x, 182, 56, 0, d, C_SILVER, 1);
        w = (int32_t)((v > q->hi ? q->hi : v < q->lo ? q->lo : v) - q->lo) * 52 / (int32_t)(q->hi - q->lo);
        H->fill(x + 2, 206, 52, 5, C_DIM);
        H->fill(x + 2, 206, w, 5, BAR_C[k]);
    }
}
static void draw_floor(uint32_t s, uint32_t on)
{
    uint32_t i;
    H->fill(0, 122, 240, 16, C_BLACK);
    for (i = 0; i < BAR; i++) {
        const uint8_t *tn = TINT[(i >> 2) % 6u];
        uint16_t c = HB_RGB(tn[0], tn[1], tn[2]);
        c = on && i == s ? C_WHITE : dimc(c, on ? ((i & 3u) ? 4u : 7u) : ((i & 3u) ? 1u : 2u));
        H->fill((int32_t)(i * 15u) + 1, 124, 13, 12, c);
    }
}
static void draw_info(void)
{
    char t[16], *p;
    H->fill(0, 139, 240, 21, C_BLACK);
    p = put_u(t, P.tempo);
    put_s(p, " BPM");
    H->text(4, 141, 76, 0, t, run ? C_PINK : C_GREY, 0);
    H->text(80, 141, 90, 0, P.drums ? DRUM_N[P.drums < N_DRUMS ? P.drums : 0] : "NO DRUMS", P.drums ? C_SILVER : C_GREY, 1);
    H->text(170, 141, 66, 0, hold ? "HOLD" : P.chord ? CHORD_N[P.chord < N_CHORD ? P.chord : 0] : "",
            hold ? C_PINK : C_GOLD, 2);
}
static void draw_foot(void)
{
    H->fill(0, 220, 240, 20, C_BLACK);
    H->text(4, 222, 110, 0, PAGE_N[set.page], C_VIOLET, 0);
    H->text(100, 222, 136, 0, HINT_N[set.page], C_GREY, 2);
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
                                   (b == HB_BTN_ARP && P.chord) || (b == HB_BTN_SEL && (vis_beat > 0.3f || vis_lift > 0.05f));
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
    info = P.tempo | (uint32_t)P.drums << 8 | run << 12 | hold << 13 | (uint32_t)P.chord << 16;
    if (info != drawn_info) { drawn_info = info; draw_info(); drawn_step = ~0u; }
    if ((vis_step | run << 5) != drawn_step) { drawn_step = vis_step | run << 5; draw_floor(vis_step, run); }
    if (now - t_frame >= 45u) {
        t_frame = now;
        if (HB_HOST_HAS(H, blit)) draw_stage();
        leds();
#ifdef COSMIQUE_PROFILE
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
    push(EV_ALLOFF, 0, 0);
    push(EV_RUN, 0, 0);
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
        case HB_BTN_EDIT: set.page = PG_ORCH; break;
        case HB_BTN_GLO: set.page = PG_SHAPE; break;
        case HB_BTN_ENV: set.page = PG_BASS; break;
        case HB_BTN_LFO: set.page = PG_LEAD; break;
        case HB_BTN_FX: set.page = PG_FX; break;
        case HB_BTN_SEQ: set.page = PG_BEAT; break;
        case HB_BTN_PLAY: push(EV_RUN, !run, 0); break;
        case HB_BTN_REC: push(EV_HOLD, !latch, 0); break;
        case HB_BTN_ARP: P.chord = (uint8_t)((P.chord + 1u) % N_CHORD); break;
        case HB_BTN_SEL: push(EV_LIFT, 0, 0); return;
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "cosmique: saved" : "cosmique: save failed");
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
        case HB_ENC_ALGORITHM: {               /* the big filter sweep */
            int32_t v = (int32_t)P.cutoff + arg;
            P.cutoff = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_SHAPE;
            touched();
            return;
        }
        case HB_ENC_SELECT: {
            int32_t v = (int32_t)P.line + (arg > 0 ? 1 : -1);
            P.line = (uint8_t)(v < 0 ? 0 : v > N_LINE - 1 ? N_LINE - 1 : v);
            set.page = PG_BASS;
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
static void midi(uint32_t st_, uint32_t d1, uint32_t d2)
{
    switch (st_ & 0xF0u) {
    case 0x90: if (d2) end_splash(); push(d2 ? EV_ON : EV_OFF, d1 & 127u, d2); break;
    case 0x80: push(EV_OFF, d1 & 127u, 0); break;
    case 0xE0: bend = ((float)(int32_t)((d1 | d2 << 7) - 8192u) * (2.0f / 8192.0f)); break;
    case 0xC0: if (d1 < N_PRESETS + N_USER) { end_splash(); load_preset(d1); } break;
    case 0xB0:
        switch (d1) {
        case 1: wheel = (float)d2 * (1.0f / 127.0f) * 0.6f; break;
        case 7: chvol = (float)d2 * (1.0f / 100.0f); break;
        case 64: push(EV_HOLD, 2u | (d2 >= 64u), 0); break;
        case 71: set_cc(__builtin_offsetof(patch_t, reso), d2, 100u); break;
        case 74: set_cc(__builtin_offsetof(patch_t, cutoff), d2, 100u); break;
        case 120: case 123: push(EV_ALLOFF, 0, 0); break;
        default: break;
        }
        break;
    case 0xF0:
        if (st_ == 0xF8u) { clk_cnt++; clk_seen = sample_ctr ? sample_ctr : 1u; if (clk_cnt % 6u == 0u) pending_steps++; }
        else if (st_ == 0xFAu) {
            clk_seen = sample_ctr ? sample_ctr : 1u;   /* the clock leads from here: no step of our own before its first tick */
            run = 1; step = BAR - 1u; bar = ~0u; clk_cnt = 23u; pending_steps = 0;   /* step 0 on the first clock after Start */
        }
        else if (st_ == 0xFBu) { clk_seen = sample_ctr ? sample_ctr : 1u; run = 1; }
        else if (st_ == 0xFCu) run = 0;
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
    for (i = 0; i < N_STARS; i++) star_new(i, 0);
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) bank.p[i] = PRESETS[i];
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.preset = 0;
        set.oct = 2;
        set.page = PG_ORCH;
        set.p = PRESETS[0];
    }
    for (i = 0; i < N_USER; i++) patch_fix(&bank.p[i]);
    patch_fix(&set.p);
    if (set.page >= N_PAGES) set.page = PG_ORCH;
    if (set.oct > 4u) set.oct = 2;
    if (set.preset >= N_PRESETS + N_USER) set.preset = 0;
    saved_p = set.p;
    saved_p.name[12] = 0;
    if (saved_p.chord >= N_CHORD) saved_p.chord = 0;
    P = PRESETS[0];                             /* the intro plays on the first sound */
    P.stars = 35;
    derive();
    derived_rev = patch_rev;
    step = BAR - 1u;
    run = 0; hold = latch = ped = 0; n_held = 0; n_phys = 0; dirty = 0;
    splash_on = HB_HOST_HAS(H, blit) ? 1u : 0u;
    if (!splash_on) { P = saved_p; patch_rev++; }
    splash_t0 = H->ms();
    splash_last = 0;
    show_name();
    H->log("cosmique: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); run = 0; }

HB_DESC = {HB_ABI, "COSMIQUE", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK, midi};
