/* SPDX-License-Identifier: GPL-3.0-only */
/* TOKYO TWILIGHT: a Japanese City Pop machine for fm1-dock, made for Emuwave.
 *
 * What a 1983 Tokyo record needs from one keyboard: an eight-voice FM electric piano in the DX manner (a carrier, a
 * modulator at a chosen ratio whose depth falls as the note sounds, and the high "tine" ping), with an analog layer of
 * detuned saws for brass, strings and pads, through a resonant low-pass; CHORD, so one key plays a major 9th, a
 * minor 9th, a 13th, lightly strummed; the AUTO BASS, an FM bass that slaps and walks under the lowest key you hold;
 * drums in the LinnDrum manner (kick, snare, clap, hats, rimshot, toms), with swing and a half-time shuffle; a stereo
 * chorus and a ping-pong echo in dotted eighths.
 *
 * The panel (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list):
 *   Keys          play; OCT- / OCT+ the octave
 *   EDIT OSC      RATIO (the modulator's: X0.5 .. X14), INDEX (the FM depth), TINE, LAYER (the saws)
 *   GLO FILTER    CUTOFF, RESO, ENV, DECAY (the filter's and the FM depth's)      ALGORITHM turns INDEX on any page
 *   ENV AMP       ATTACK, DECAY, SUSTAIN, RELEASE
 *   LFO BASS      BASS (its level, 0 off), LINE, TONE, SNAP                      SELECT turns LINE
 *   FX            CHORUS, ECHO, FEEDBK, VIBRATO
 *   SEQ BEAT      CHORD (OFF MAJ7 MAJ9 MIN7 MIN9 DOM13 SUS4), TEMPO, DRUMS (OFF CITY FUNK DISCO SHUFFLE BALLAD
 *                 FUSION), KIT
 *   PLAY          the drums run or stop; ARP: the next chord; REC: HOLD (latch); SCL: a tom fill
 *   PRESETS       twelve sounds, then USER 1-4; SAVE: the sound into a USER slot
 * MIDI: notes, the pitch wheel, CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound;
 * start / continue / stop and the clock (F8) run the drums in time.
 *
 * The screen: at power-on a resort at sunset (a painting made with ChatGPT's image generator, citypop_art.h) pans
 * from the villa to the city across the bay, the sea and the pool ripple, TOKYO drops in, TWILIGHT slides after it,
 * and the katakana for "city pop" type themselves under them while the band plays a ii-V-I (any key skips it). Then
 * the bay at dusk: the city's windows light up with what you play, the notes rise as light on the water.
 *
 * Floats (single precision, the FPU's), no double, no libm. */
#include <stdint.h>
#include "hb_module.h"
#include "citypop_art.h"

#define SR 44100.0f
#define NV 8
#define BLK 16
#define PI 3.14159265f
#define FI static inline __attribute__((always_inline))

/* ------------------------------------------------------------------------------------------------ the patch */
enum { L_ROOT, L_FUNK, L_SLAP, L_WALK, L_OCTAVE, L_SYNC, N_LINE };
enum { CH_OFF, CH_MAJ7, CH_MAJ9, CH_MIN7, CH_MIN9, CH_DOM13, CH_SUS4, N_CHORD };
enum { DR_OFF, DR_CITY, DR_FUNK, DR_DISCO, DR_SHUFFLE, DR_BALLAD, DR_FUSION, N_DRUMS };
#define N_RATIO 8
static const float RATIO_V[N_RATIO] = {0.5f, 1.0f, 2.0f, 3.0f, 3.5f, 4.0f, 7.0f, 14.0f};
typedef struct {
    uint8_t ratio, index, tine, layer;
    uint8_t cutoff, reso, env, fdecay;
    uint8_t attack, decay, sustain, release;
    uint8_t bass, line, tone, snap;
    uint8_t chorus, echo, feedbk, vibrato;
    uint8_t chord, tempo, drums, kit;
    char name[13];
} patch_t;
#define N_PRESETS 12
#define N_USER 4
static const patch_t PRESETS[N_PRESETS] = {
    /* rat idx tin lay  cut res env dec  atk dec sus rel  bass line     ton snp  cho ech fbk vib  chord     bpm drums       kit */
    {1, 45, 55, 0,   80, 5,  10, 45,  0, 75, 20, 40,  75, L_FUNK,   40, 40,  55, 25, 30, 0,  CH_MAJ9,  102, DR_CITY,    70, "TWILIGHT EP"},
    {1, 60, 70, 0,   90, 5,  15, 35,  0, 70, 15, 35,  70, L_ROOT,   35, 35,  70, 35, 40, 8,  CH_MIN9,  96,  DR_BALLAD,  65, "MIDNIGHT FM"},
    {1, 35, 40, 0,   75, 10, 20, 40,  0, 65, 25, 30,  95, L_SLAP,   70, 70,  40, 20, 25, 0,  CH_MIN7,  112, DR_FUNK,    75, "SLAP KING"},
    {1, 50, 0,  70,  55, 20, 50, 30,  4, 55, 75, 25,  80, L_OCTAVE, 45, 40,  40, 25, 30, 5,  CH_DOM13, 120, DR_DISCO,   75, "SUMMER BRASS"},
    {1, 10, 0,  85,  55, 10, 15, 60,  50, 60, 85, 65, 0,  L_ROOT,   40, 30,  100, 30, 35, 15, CH_MAJ7, 90,  DR_OFF,     0,  "STRINGS 1984"},
    {4, 55, 30, 0,   95, 0,  0,  50,  0, 85, 0,  70,  0,  L_ROOT,   40, 30,  60, 45, 45, 0,  CH_OFF,   100, DR_OFF,     0,  "GLASS BELL"},
    {2, 20, 0,  60,  50, 15, 20, 70,  40, 70, 80, 60, 60, L_WALK,   30, 25,  90, 40, 40, 10, CH_SUS4,  84,  DR_BALLAD,  60, "RESORT PAD"},
    {1, 45, 50, 0,   85, 5,  10, 45,  0, 70, 20, 40,  75, L_SYNC,   45, 45,  60, 30, 30, 0,  CH_MAJ9,  108, DR_SHUFFLE, 70, "CITY LIGHTS"},
    {5, 40, 0,  0,   90, 0,  0,  25,  0, 45, 0,  30,  70, L_WALK,   40, 50,  50, 40, 40, 0,  CH_MAJ7,  116, DR_FUSION,  70, "SEA BREEZE"},
    {1, 50, 30, 40,  70, 15, 35, 35,  2, 60, 60, 30,  85, L_FUNK,   50, 55,  55, 30, 35, 0,  CH_MAJ9,  118, DR_FUNK,    75, "TOKYO 1985"},
    {7, 30, 40, 0,   95, 0,  0,  40,  0, 70, 10, 50,  0,  L_ROOT,   40, 30,  70, 50, 50, 0,  CH_MAJ9,  100, DR_OFF,     0,  "CRYSTAL"},
    {1, 30, 45, 20,  70, 5,  10, 55,  5, 80, 30, 60,  65, L_ROOT,   30, 25,  80, 35, 45, 12, CH_MIN9,  76,  DR_BALLAD,  55, "LATE SHOW"},
};
/* the chords: semitones over the key, up to five */
static const int8_t CHORDS[N_CHORD][5] = {
    {0, -1, -1, -1, -1}, {0, 4, 7, 11, -1}, {0, 7, 11, 14, 16}, {0, 3, 7, 10, -1},
    {0, 7, 10, 14, 15}, {0, 10, 16, 21, -1}, {0, 5, 10, 14, -1},
};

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
FI float fsqrt(float x)
{
    fu_t u;
    if (x <= 0.0f) return 0.0f;
    u.f = x;
    u.i = 0x1FBD1DF5 + (u.i >> 1);
    u.f = 0.5f * (u.f + x / u.f);
    return 0.5f * (u.f + x / u.f);
}
static uint32_t seed = 19850621u;
FI float noise(void) { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed * (1.0f / 2147483648.0f); }
FI float blep(float t, float dt, float idt)
{
    if (t < dt) { t *= idt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) * idt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
FI float saw(float t, float dt, float idt) { return t + t - 1.0f - blep(t, dt, idt); }
FI float fabsf_(float x) { return x < 0.0f ? -x : x; }

/* ------------------------------------------------------------------------------------------------ state */
static const hb_host_t *H;
typedef struct {
    float ph, mph, tph, lph[2];
    float inc, idt, vramp;
    float amp, vel, br, tn, idx, tidx;
    uint8_t stage, key;
    uint32_t age;
} voice_t;
static voice_t vo[NV];
static uint32_t age_ctr;

static patch_t P;
static volatile uint32_t patch_rev, derived_rev = ~0u;
static struct {
    float ka, kd, kr, sus, kfd, ratio, idx, tine, layer, res, chorus, echo, fb, vib, step_inc, kit, bass, btone, bsnap,
          swing;
    uint32_t line, drums, chord, ec_len;
} D;

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_RUN, EV_HOLD, EV_DRUM, EV_PON, EV_POFF, EV_BNOTE, EV_FILL };
enum { DRM_KICK, DRM_SNARE, DRM_CLAP, DRM_CH, DRM_OH, DRM_TOM, DRM_RIM };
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
static volatile uint32_t run, step = 15u, bar;
static float step_ph, step_len = 1.0f;
static uint32_t clk_cnt, clk_seen, pending_steps, sample_ctr, fill;
static float f1, f2, f3, f4, fenv, fenv_stage;
static float bend, wheel, chvol = 1.0f, vib_ph;
/* the strum: chord notes wait their turn here */
#define STRUM ((int32_t)(0.007f * SR))
static struct { uint8_t note, vel; int32_t cnt; } sq[24];
static uint32_t n_sq;
#define CH_N 2048
static float ch_buf[CH_N];
static uint32_t ch_w;
static float ch_lfo;
/* the ping-pong echo, at half rate in 16 bits */
#define EC_N 16384u
static int16_t ec_l[EC_N], ec_r[EC_N];
static uint32_t ec_w, ec_half;
static float ec_acc, ec_ol, ec_or, ec_sl, ec_sr;
/* the auto bass: FM, a sine on a sine */
static struct { float ph, inc, amp, fenv, vel, idx, pop; uint32_t gate, on; } bs;
/* the drums */
static float k_ph, k_pe, k_amp, k_click, k_g;
static float s_p1, s_p2, s_tone, s_nz, s_lp, s_bp, s_g;
static float c_amp, c_burst, c_lp, c_bp, c_g;
static uint32_t c_t;
static float h_amp, h_k, h_lp, h_lp2, h_g;
static float t_ph, t_hz, t_pe, t_amp, t_g;
static float r_p1, r_p2, r_amp, r_g;
static float dc_x, dc_y;

static volatile float vis_amp[NV], vis_peak, vis_beat, vis_bass;
static volatile uint8_t vis_note[NV];
static volatile uint32_t vis_step;

/* ------------------------------------------------------------------------------------------------ the voices */
static void derive(void)
{
    const patch_t *p = &P;
    float a = time_of(p->attack) * 0.35f, d = time_of(p->decay) * 0.5f, r = time_of(p->release) * 0.5f, beat_s;
    uint32_t bpm = p->tempo < 40u ? 40u : p->tempo;
    static const float SWING[N_DRUMS] = {0.0f, 0.0f, 0.1f, 0.0f, 0.3f, 0.12f, 0.0f};
    D.ka = k_of_s(a);
    D.kd = k_of_s(d);
    D.kr = k_of_s(r);
    D.sus = (float)p->sustain * 0.01f;
    D.kfd = k_of_s(time_of(p->fdecay) * 0.3f);
    D.ratio = RATIO_V[p->ratio < N_RATIO ? p->ratio : 1];
    D.idx = (float)p->index * 0.0075f;                  /* in cycles: 0.75 at 100, about 4.7 radians */
    D.tine = (float)p->tine * 0.0035f;
    D.layer = (float)p->layer * 0.0045f;
    D.res = (float)p->reso * 0.037f;
    D.chorus = (float)p->chorus * 0.0075f;
    D.echo = (float)p->echo * 0.008f;
    D.fb = (float)p->feedbk * 0.0085f;
    D.vib = (float)p->vibrato * 0.005f;
    D.step_inc = (float)bpm * 4.0f / 60.0f / SR;
    D.kit = (float)p->kit * 0.01f;
    D.bass = (float)p->bass * 0.0062f;
    D.btone = (float)p->tone * 0.006f;
    D.bsnap = k_of_s(0.03f + (float)(100u - (p->snap > 100u ? 100u : p->snap)) * 0.004f);
    beat_s = 60.0f / (float)bpm;
    D.ec_len = (uint32_t)(beat_s * 0.75f * SR * 0.5f);              /* a dotted eighth, in half samples */
    if (D.ec_len > EC_N - 4u) D.ec_len = EC_N - 4u;
    D.line = p->line < N_LINE ? p->line : 0;
    D.drums = p->drums < N_DRUMS ? p->drums : 0;
    D.chord = p->chord < N_CHORD ? p->chord : 0;
    D.swing = SWING[D.drums];
}
static void v_start(voice_t *v, uint32_t note, uint32_t vel)
{
    v->key = (uint8_t)note;
    v->vel = 0.35f + 0.65f * (float)vel * (1.0f / 127.0f);
    v->age = ++age_ctr;
    v->stage = 1;
    v->vramp = 0.0f;
    v->br = 1.0f;
    v->tn = 1.0f;
    v->ph = v->mph = v->tph = 0.0f;              /* the DX's keys start their operators at zero: the same attack */
    fenv_stage = 1.0f;
}
static void trig(uint32_t note, uint32_t vel)
{
    uint32_t i, best = 0, bestage = ~0u;
    if (note > 127u) return;
    for (i = 0; i < NV; i++) if (vo[i].key == note && vo[i].stage) { v_start(&vo[i], note, vel); return; }
    for (i = 0; i < NV; i++) if (!vo[i].stage) { v_start(&vo[i], note, vel); return; }
    for (i = 0; i < NV; i++) if (vo[i].stage == 4u && vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    if (bestage == ~0u)
        for (i = 0; i < NV; i++) if (vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    v_start(&vo[best], note, vel);
}
static void untrig(uint32_t note)
{
    uint32_t i;
    for (i = 0; i < n_sq;) {                    /* a strummed note not played yet: never mind it */
        if (sq[i].note == note) { sq[i] = sq[--n_sq]; continue; }
        i++;
    }
    for (i = 0; i < NV; i++) if (vo[i].key == note && vo[i].stage && vo[i].stage != 4u) vo[i].stage = 4;
}
static void strum(uint32_t note, uint32_t vel, int32_t wait)
{
    if (note > 127u) return;
    if (wait <= 0 || n_sq >= 24u) { trig(note, vel); return; }
    sq[n_sq].note = (uint8_t)note;
    sq[n_sq].vel = (uint8_t)vel;
    sq[n_sq].cnt = wait;
    n_sq++;
}
/* a key: its chord, strummed upwards, the upper notes a little softer */
static void key_on(uint32_t note, uint32_t vel)
{
    const int8_t *c = CHORDS[D.chord];
    uint32_t i;
    chord_of[note & 127u] = (uint8_t)D.chord;
    for (i = 0; i < 5u && c[i] >= 0; i++)
        strum(note + (uint32_t)c[i], i ? vel * 7u / 8u : vel, (int32_t)i * STRUM);
}
static void key_off(uint32_t note)
{
    const int8_t *c = CHORDS[chord_of[note & 127u] < N_CHORD ? chord_of[note & 127u] : 0];
    uint32_t i;
    for (i = 0; i < 5u && c[i] >= 0; i++) untrig(note + (uint32_t)c[i]);
}
static void all_voices_off(void)
{
    uint32_t i;
    for (i = 0; i < NV; i++) if (vo[i].stage) vo[i].stage = 4;
    n_sq = 0;
}

/* ------------------------------------------------------------------------------------------------ the drums */
static void hit(uint32_t which, uint32_t arg, float g)
{
    switch (which) {
    case DRM_KICK: k_ph = 0.0f; k_pe = 1.0f; k_amp = 1.0f; k_click = 1.0f; k_g = g; vis_beat = 1.0f; break;
    case DRM_SNARE: s_tone = 1.0f; s_nz = 1.0f; s_g = g; break;
    case DRM_CLAP: c_amp = 1.0f; c_burst = 1.0f; c_t = 0; c_g = g; break;
    case DRM_CH: h_amp = 0.55f; h_k = k_of_s(0.025f); h_g = g; break;     /* and it chokes the open one */
    case DRM_OH: h_amp = 0.65f; h_k = k_of_s(0.14f); h_g = g; break;
    case DRM_TOM: {
        static const float TOM_HZ[8] = {300.0f, 255.0f, 215.0f, 180.0f, 150.0f, 128.0f, 110.0f, 95.0f};
        t_hz = TOM_HZ[arg & 7u]; t_pe = 1.0f; t_amp = 1.0f; t_g = g; break;
    }
    case DRM_RIM: r_p1 = r_p2 = 0.0f; r_amp = 1.0f; r_g = g; break;
    default: break;
    }
}
/* sixteen steps a bar, bit i step i: kick, snare, clap, closed hat, open hat, rimshot */
static const uint16_t PAT[N_DRUMS][6] = {
    {0, 0, 0, 0, 0, 0},
    {0x0501, 0x1010, 0x0000, 0x5555, 0x4000, 0x0000},   /* CITY: the eight beat, the kick pushing the third */
    {0x0509, 0x1010, 0x0000, 0xFFFF, 0x0000, 0x8080},   /* FUNK: sixteenths, the rim ghosting */
    {0x1111, 0x1010, 0x1010, 0xAAAA, 0x4444, 0x0000},   /* DISCO: four on the floor */
    {0x0441, 0x0100, 0x0000, 0xFFFF, 0x0000, 0x8888},   /* SHUFFLE: half time, swung, ghost notes */
    {0x0401, 0x1010, 0x0000, 0x5555, 0x0000, 0x0000},   /* BALLAD */
    {0x0441, 0x9010, 0x0000, 0xFFFF, 0x0004, 0x0800},   /* FUSION: and a tom fill every fourth bar */
};
static void drums_step(uint32_t s)
{
    const uint16_t *p = PAT[D.drums];
    uint32_t b = 1u << s;
    float g = D.kit;
    if (g <= 0.0f) return;
    if (fill || (D.drums == DR_FUSION && (bar & 3u) == 3u && s >= 12u)) {   /* down the toms */
        hit(DRM_TOM, (4u - (fill ? fill : 16u - s)) * 2u, g);
        if (s == 12u || fill == 4u) hit(DRM_KICK, 0, g);
        if (fill) fill--;
        return;
    }
    if (D.drums == DR_OFF) return;
    if (p[0] & b) hit(DRM_KICK, 0, g);
    if (p[1] & b) hit(DRM_SNARE, 0, g);
    if (p[2] & b) hit(DRM_CLAP, 0, g);
    if (p[5] & b) hit(DRM_RIM, 0, g * (D.drums == DR_FUSION ? 0.8f : 0.45f));
    if (p[4] & b) hit(DRM_OH, 0, g * 0.7f);
    else if (p[3] & b) hit(DRM_CH, 0, g * ((s & 1u) ? 0.45f : (s & 2u) ? 0.6f : 0.75f));
}

/* ------------------------------------------------------------------------------------------------ the auto bass */
static const int8_t LINES[N_LINE][16] = {    /* semitones over the root, -1 a rest */
    {0, -1, 0, -1, 0, -1, 0, -1, 0, -1, 0, -1, 0, -1, 7, -1},             /* ROOT */
    {0, -1, -1, 0, 12, -1, 0, -1, -1, 0, -1, 10, 12, -1, 7, -1},          /* FUNK */
    {0, -1, 12, 0, -1, 12, 0, -1, 0, -1, 12, -1, 0, 12, -1, 12},          /* SLAP: thumb and pop */
    {0, -1, 7, -1, 12, -1, 7, -1, 0, -1, 7, -1, 10, -1, 12, -1},          /* WALK */
    {0, -1, 12, -1, 0, -1, 12, -1, 0, -1, 12, -1, 0, -1, 12, -1},         /* OCTAVE */
    {0, -1, -1, 0, -1, -1, 0, -1, 0, -1, -1, 0, -1, -1, 7, -1},           /* 3-3-2 */
};
static void bass_note(uint32_t note, uint32_t gate, float vel)
{
    bs.inc = note_hz((float)note + bend) / SR;
    bs.fenv = 1.0f;
    bs.vel = vel;
    bs.on = 1;
    bs.gate = gate;
    vis_bass = 1.0f;
}
static void bass_step(uint32_t s)
{
    int32_t off = LINES[D.line][s & 15u], root;
    float step_s = 1.0f / D.step_inc;
    if (bs.gate) bs.gate = 0, bs.on = 0;
    if (D.bass <= 0.0f || !n_held || off < 0) return;
    root = held[0];
    while (root > 45) root -= 12;
    while (root < 33) root += 12;
    bs.pop = off >= 12 && D.line == L_SLAP ? 1.0f : 0.0f;       /* the pop: brighter, harder */
    bass_note((uint32_t)(root + off), (uint32_t)(step_s * (D.line == L_SLAP ? 0.45f : 0.7f)),
              (s & 3u) == 0u ? 1.0f : 0.82f);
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
    uint32_t s = (step + 1u) & 15u;
    step = s;
    if (!s) bar++;
    vis_step = s;
    step_len = (s & 1u) ? 1.0f - D.swing : 1.0f + D.swing;    /* the swing: the off sixteenths late */
    if (run) drums_step(s);
    bass_step(s);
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
            if (D.bass > 0.0f && !n_held && !run && !pending_steps) { step = 15u; step_ph = 0.999f; step_len = 1.0f; }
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
            if (a) { step = 15u; step_ph = 0.999f; step_len = 1.0f; bar = ~0u; }
            break;
        case EV_DRUM:
            hit(a & 15u, a >> 4, (float)b * (1.0f / 100.0f));
            break;
        case EV_PON: strum(a, b, (int32_t)n_sq * STRUM); break;   /* the intro's chords: the synth only */
        case EV_POFF: untrig(a); break;
        case EV_BNOTE: bs.pop = 0.0f; bass_note(a, (uint32_t)b * 441u, 1.0f); break;
        case EV_FILL: fill = 4; break;
        case EV_ALLOFF:
            all_voices_off();
            n_held = 0;
            phys[0] = phys[1] = phys[2] = phys[3] = 0;
            n_phys = 0;
            bs.on = 0;
            break;
        default: break;
        }
    }
}

/* ------------------------------------------------------------------------------------------------ render */
/* voices j0..j1-1 through n samples, each a whole block at once, into xb (core 1 makes the upper half, when it takes
 * the job) */
static void voices(uint32_t j0, uint32_t j1, uint32_t n, float *xb)
{
    uint32_t i, j;
    for (i = 0; i < n; i++) xb[i] = 0.0f;
    for (j = j0; j < j1; j++) {
        voice_t *w = &vo[j];
        if (!w->stage) continue;
        for (i = 0; i < n; i++) {
                float o, m, dt;
                if (!w->stage) break;
                switch (w->stage) {
                case 1: w->amp += (1.25f - w->amp) * D.ka; if (w->amp >= 1.0f) { w->amp = 1.0f; w->stage = 2; } break;
                case 2: w->amp += (D.sus - w->amp) * D.kd; if (w->amp - D.sus < 0.001f) w->stage = 3; break;
                case 3: w->amp = D.sus; if (D.sus <= 0.0005f) w->stage = 0; break;
                default: w->amp -= w->amp * D.kr; if (w->amp < 0.0003f) { w->amp = 0.0f; w->stage = 0; } break;
                }
                dt = w->inc;
                w->ph += dt; if (w->ph >= 1.0f) w->ph -= 1.0f;
                w->mph = frac(w->mph + dt * D.ratio);
                m = fsin1(w->mph) * w->idx;
                if (w->tidx > 0.0001f) {
                    w->tph = frac(w->tph + dt * 14.0f);
                    m += fsin1(w->tph) * w->tidx;
                }
                o = fsin1(frac(w->ph + m));
                if (D.layer > 0.0f) {                   /* the analog layer: two saws, a little apart */
                    float d1 = dt * 1.0041f, d2 = dt * 0.9962f;
                    w->lph[0] += d1; if (w->lph[0] >= 1.0f) w->lph[0] -= 1.0f;
                    w->lph[1] += d2; if (w->lph[1] >= 1.0f) w->lph[1] -= 1.0f;
                    o += (saw(w->lph[0], d1, w->idt) + saw(w->lph[1], d2, w->idt)) * D.layer * 0.9f;
                }
                xb[i] += o * w->amp * w->vel;
        }
    }
}
static struct { uint32_t n; } vjob;
static float xb1[BLK];
static void voices_c1(uint32_t arg) { (void)arg; voices(NV / 2u, NV, vjob.n, xb1); }
static uint8_t c1_ok = 1;                       /* 0: core 1 missed a job's deadline, the host holds it now */

static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j;
    float cut_note, g, fk, peak = 0.0f, vib, bidx, kbr = 1.0f - D.kfd * (float)BLK, xb[BLK];
    int midi_clk = sample_ctr - clk_seen < 22050u && clk_seen;

    for (i = 0; i < n_sq;) {                     /* the strum's notes come due */
        sq[i].cnt -= (int32_t)n;
        if (sq[i].cnt <= 0) { trig(sq[i].note, sq[i].vel); sq[i] = sq[--n_sq]; continue; }
        i++;
    }
    if (kbr < 0.0f) kbr = 0.0f;
    vib_ph = wrap1(vib_ph + 5.4f * (float)BLK / SR);
    vib = fsin1(vib_ph) * (D.vib + wheel * 0.6f);
    for (j = 0; j < NV; j++) {
        voice_t *w = &vo[j];
        float hz, v;
        if (!w->stage) continue;
        if (w->vramp < 1.0f) w->vramp += (float)BLK / (0.5f * SR);
        hz = note_hz((float)w->key + bend + vib * w->vramp);
        w->inc = clampf(hz / SR, 0.00001f, 0.45f);
        w->idt = 1.0f / w->inc;
        /* the FM depth: harder keys brighter, and it falls as the note sounds (the filter's DECAY) */
        v = 0.45f + 0.55f * w->vel;
        w->idx = w->inc * D.ratio < 0.4f ? D.idx * (0.12f + 0.88f * w->br) * v : 0.0f;
        w->tidx = w->inc * 14.0f < 0.4f ? D.tine * w->tn * v * v : 0.0f;
        w->br *= kbr;
        w->tn *= 0.9935f;                       /* the tine rings about 55 ms */
    }
    if (fenv_stage > 0.5f) { fenv += (1.0f - fenv) * 0.35f; if (fenv > 0.98f) fenv_stage = 0.0f; }
    else fenv *= kbr;
    cut_note = 22.0f + (float)P.cutoff * 1.12f + fenv * (float)P.env * 0.62f;
    g = em1(2.0f * PI * note_hz(clampf(cut_note, 10.0f, 132.0f)) / (2.0f * SR));
    if (g > 0.9f) g = 0.9f;
    fk = D.res;
    /* the bass's FM depth, a block at a time: its tone, the snap, the pop */
    bs.fenv -= bs.fenv * D.bsnap * (float)BLK;
    if (bs.fenv < 0.0f) bs.fenv = 0.0f;
    bidx = (D.btone * (0.25f + 0.75f * bs.fenv) + bs.pop * bs.fenv * 0.35f) * bs.vel;

    /* the step clock first, for the block: what a step starts begins with it (16 samples, 0.36 ms) */
    if (!midi_clk)
        for (i = 0; i < n; i++) {
            step_ph += D.step_inc;
            if (step_ph >= step_len) { step_ph -= step_len; on_step(); }
        }
    /* the voices: half on core 1, when it takes the job */
    {
        int c1 = 0;
        if (c1_ok && HB_HOST_HAS(H, c1_wait)) { vjob.n = n; c1 = H->c1_run(voices_c1, 0); }
        voices(0, c1 ? NV / 2u : NV, n, xb);
        if (c1) {
            if (H->c1_wait() != 0) { c1_ok = 0; voices(NV / 2u, NV, n, xb1); }   /* (on, from where it left) */
            for (i = 0; i < n; i++) xb[i] += xb1[i];
        }
    }

    for (i = 0; i < n; i++) {
        float x = xb[i], l, r, d, s;
        if (bs.gate && !--bs.gate) bs.on = 0;
        x *= 0.32f;
        for (j = 0; j < 2; j++) {
            float in = sat(x * (1.0f + 0.4f * fk) - fk * f4);
            f1 += g * (in - f1);
            f2 += g * (f1 - f2);
            f3 += g * (f2 - f3);
            f4 += g * (f3 - f4);
        }
        s = f4;
        d = s - dc_x + 0.9975f * dc_y; dc_x = s; dc_y = d; s = d * chvol;
        l = r = s;
        /* the chorus: two taps swinging against each other */
        if (D.chorus > 0.0f) {
            float lf, dl, dr, fr, tl, tr;
            uint32_t il, ir;
            ch_buf[ch_w & (CH_N - 1u)] = s;
            ch_lfo = wrap1(ch_lfo + 0.45f / SR);
            lf = ch_lfo < 0.5f ? ch_lfo * 4.0f - 1.0f : 3.0f - ch_lfo * 4.0f;
            dl = 300.0f + 110.0f * lf;
            dr = 300.0f - 110.0f * lf;
            il = (uint32_t)dl; fr = dl - (float)il;
            tl = ch_buf[(ch_w - il) & (CH_N - 1u)] * (1.0f - fr) + ch_buf[(ch_w - il - 1u) & (CH_N - 1u)] * fr;
            ir = (uint32_t)dr; fr = dr - (float)ir;
            tr = ch_buf[(ch_w - ir) & (CH_N - 1u)] * (1.0f - fr) + ch_buf[(ch_w - ir - 1u) & (CH_N - 1u)] * fr;
            ch_w++;
            l += tl * D.chorus;
            r += tr * D.chorus;
        }
        /* the ping-pong echo, dotted eighths, at half rate; the snare goes in too (below, next sample) */
        if (D.echo > 0.0f) {
            ec_acc += (l + r) * 0.5f;
            if ((ec_half ^= 1u) == 0u) {
                float in = ec_acc * 0.5f, rl, rr;
                int32_t vl, vr;
                uint32_t rd = (ec_w - D.ec_len) & (EC_N - 1u);
                ec_acc = 0.0f;
                rl = (float)ec_l[rd] * (1.0f / 32768.0f);
                rr = (float)ec_r[rd] * (1.0f / 32768.0f);
                vl = (int32_t)(clampf(in + rr * D.fb, -0.99f, 0.99f) * 32767.0f);
                vr = (int32_t)(clampf(rl * D.fb, -0.99f, 0.99f) * 32767.0f);
                ec_l[ec_w & (EC_N - 1u)] = (int16_t)vl;
                ec_r[ec_w & (EC_N - 1u)] = (int16_t)vr;
                ec_w++;
                ec_ol = rl; ec_or = rr;
            }
            ec_sl += (ec_ol - ec_sl) * 0.3f;
            ec_sr += (ec_or - ec_sr) * 0.3f;
            l += ec_sl * D.echo;
            r += ec_sr * D.echo;
        }
        /* the auto bass: a sine on a sine, a little sub under it */
        if (bs.on || bs.amp > 0.0003f) {
            float o;
            if (bs.on) bs.amp += (1.0f - bs.amp) * 0.05f; else bs.amp *= 0.9982f;
            bs.ph += bs.inc; if (bs.ph >= 1.0f) bs.ph -= 1.0f;
            o = fsin1(frac(bs.ph + fsin1(bs.ph) * bidx)) + 0.3f * fsin1(bs.ph);
            d = sat(o * 0.95f) * bs.amp * bs.vel * D.bass * chvol;
            l += d; r += d;
        }
        /* the drums */
        if (k_amp > 0.0005f) {
            float hz = 50.0f + 110.0f * k_pe;
            k_ph = wrap1(k_ph + hz / SR);
            k_pe *= 0.9982f;
            k_amp *= 0.99978f;
            d = (fsin1(k_ph) * k_amp + noise() * k_click * 0.25f) * k_g * 0.85f;
            k_click *= 0.94f;
            l += d; r += d;
        }
        if (s_nz > 0.0005f) {                   /* two tones and a noise tail, long: the room is big */
            float z = noise(), hp;
            s_p1 = wrap1(s_p1 + 190.0f / SR);
            s_p2 = wrap1(s_p2 + 340.0f / SR);
            d = (fsin1(s_p1) + 0.6f * fsin1(s_p2)) * s_tone * 0.42f;
            s_tone *= 0.9991f;
            hp = z - s_lp - 0.7f * s_bp;
            s_bp += 0.3f * hp;
            s_lp += 0.3f * s_bp;
            d += (s_bp * 0.6f + z * 0.22f) * s_nz;
            s_nz *= 0.99978f;
            d *= s_g * 0.5f;
            l += d * 0.9f; r += d;
        }
        if (c_amp > 0.0005f) {
            float z = noise(), hp = z - c_lp - 0.8f * c_bp;
            c_bp += 0.17f * hp;
            c_lp += 0.17f * c_bp;
            c_t++;
            if (c_t == 420u || c_t == 840u) c_burst = 1.0f;
            if (c_t < 1260u) c_burst *= 0.993f; else c_amp *= 0.9997f;
            d = c_bp * (c_t < 1260u ? c_burst : c_amp) * c_g * 0.42f;
            l += d * 0.85f; r += d;
        }
        if (h_amp > 0.0005f) {
            float z = noise(), hp;
            h_lp += (z - h_lp) * 0.45f;
            hp = z - h_lp;
            h_lp2 += (hp - h_lp2) * 0.6f;
            d = h_lp2 * h_amp * h_g * 0.3f;
            h_amp -= h_amp * h_k;
            l += d * 0.7f; r += d;
        }
        if (t_amp > 0.0005f) {                  /* the tom: a sine falling a little */
            t_ph = wrap1(t_ph + t_hz * (1.0f + 0.6f * t_pe) / SR);
            t_pe *= 0.9997f;
            t_amp *= 0.99985f;
            d = (fsin1(t_ph) + noise() * 0.04f) * t_amp * t_g * 0.6f;
            l += d * 1.1f; r += d * 0.8f;
        }
        if (r_amp > 0.0005f) {                  /* the rimshot: two high tones and a click, gone in 20 ms */
            r_p1 = wrap1(r_p1 + 1720.0f / SR);
            r_p2 = wrap1(r_p2 + 505.0f / SR);
            d = (fsin1(r_p1) * 0.6f + fsin1(r_p2) + noise() * r_amp * 0.6f) * r_amp * r_g * 0.3f;
            r_amp *= 0.9978f;
            l += d * 1.1f; r += d * 0.8f;
        }
        l = sat(l) * 30000.0f;
        r = sat(r) * 30000.0f;
        if (fabsf_(l) > peak) peak = fabsf_(l);
        out[2 * i] += (int32_t)l;
        out[2 * i + 1u] += (int32_t)r;
    }
    sample_ctr += n;
    vis_peak = peak * (1.0f / 30000.0f);
    for (j = 0; j < NV; j++) { vis_amp[j] = vo[j].stage ? vo[j].amp * vo[j].vel : 0.0f; vis_note[j] = vo[j].key; }
    if (vis_beat > 0.0f) vis_beat *= 0.85f;
    if (vis_bass > 0.0f) vis_bass *= 0.8f;
}
/* denormals: a filter or an effect left ringing down to nothing sinks into numbers the FPU takes many cycles
 * over; once a block, what is that small becomes 0 */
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
    k_amp = dnz(k_amp);
    s_lp = dnz(s_lp);
    s_bp = dnz(s_bp);
    c_amp = dnz(c_amp);
    c_lp = dnz(c_lp);
    c_bp = dnz(c_bp);
    h_amp = dnz(h_amp);
    h_lp = dnz(h_lp);
    h_lp2 = dnz(h_lp2);
    t_amp = dnz(t_amp);
    r_amp = dnz(r_amp);
    dc_x = dnz(dc_x);
    dc_y = dnz(dc_y);
    bs.fenv = dnz(bs.fenv);
    bs.amp = dnz(bs.amp);
    k_pe = dnz(k_pe);
    k_click = dnz(k_click);
    s_tone = dnz(s_tone);
    s_nz = dnz(s_nz);
    c_burst = dnz(c_burst);
    t_pe = dnz(t_pe);
    vis_beat = dnz(vis_beat);
    vis_bass = dnz(vis_bass);
    for (i = 0; i < NV; i++) { vo[i].br = dnz(vo[i].br); vo[i].tn = dnz(vo[i].tn); }
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o;
    if (derived_rev != patch_rev) { derived_rev = patch_rev; derive(); }
    events();
    while (pending_steps) { pending_steps--; on_step(); }
    flush_states();
    for (o = 0; o < n; o += BLK) block(out + 2u * o, n - o < BLK ? n - o : BLK);
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x31544B54u                   /* "TKT1" */
#define BANK_MAGIC 0x42544B54u                  /* "TKTB" */
static struct { uint32_t magic; uint8_t preset, oct, page, next; patch_t p; } set;   /* next: the USER slot SAVE takes next (bits 0, 1), those it took (2..5) */
static struct { uint32_t magic; patch_t p[N_USER]; } bank;
static uint32_t save_slot(void);
static uint32_t dirty, t_save, t_name;
enum { PG_OSC, PG_FILTER, PG_AMP, PG_BASS, PG_FX, PG_BEAT, N_PAGES };
static void touched(void) { dirty = 1; t_save = H->ms(); patch_rev++; }
static void show_name(void)
{
    static char s[32];
    char *d = s;
    const char *a = "TWILIGHT ";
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
#define C_GREY HB_RGB(170, 160, 195)
#define C_DIM HB_RGB(40, 30, 80)
#define C_PINK HB_RGB(255, 110, 150)
#define C_PEACH HB_RGB(255, 180, 140)
#define C_TEAL HB_RGB(60, 220, 215)
#define C_NAVY HB_RGB(25, 20, 70)
#define SW(c) ((uint16_t)(((uint32_t)(c) >> 8) | ((uint32_t)(c) << 8)))   /* as blit() takes it */
static const uint16_t BAR_C[4] = {HB_RGB(255, 110, 150), HB_RGB(255, 180, 140), HB_RGB(60, 220, 215), HB_RGB(160, 130, 255)};
static const uint16_t SUNSET[16] = {      /* the steps: from the sun down into the pool */
    HB_RGB(255, 225, 120), HB_RGB(255, 200, 120), HB_RGB(255, 170, 125), HB_RGB(255, 140, 130),
    HB_RGB(250, 115, 140), HB_RGB(235, 100, 160), HB_RGB(205, 100, 185), HB_RGB(170, 105, 205),
    HB_RGB(135, 110, 220), HB_RGB(105, 125, 230), HB_RGB(80, 150, 230), HB_RGB(60, 175, 225),
    HB_RGB(45, 195, 215), HB_RGB(50, 210, 205), HB_RGB(90, 225, 210), HB_RGB(150, 240, 220),
};
FI uint16_t dimc(uint16_t c, uint32_t q)      /* c at q/8 */
{
    uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    return (uint16_t)(((r * q >> 3) << 11) | ((g * q >> 3) << 5) | (b * q >> 3));
}
FI uint16_t whiten(uint16_t c, uint32_t q)    /* c towards white by q/8 */
{
    uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    r += (31u - r) * q >> 3; g += (63u - g) * q >> 3; b += (31u - b) * q >> 3;
    return (uint16_t)(r << 11 | g << 5 | b);
}
FI uint16_t warm(uint16_t c, uint32_t q)      /* c towards the sun's gold by q/8 */
{
    uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    r += (31u - r) * q >> 3; g += (52u - (g > 52u ? 52u : g)) * q >> 3; b = b * (8u - q) >> 3;
    return (uint16_t)(r << 11 | g << 5 | b);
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
    {0x08, 0x08, 0x08, 0x08, 0x08}, {0x0C, 0x1E, 0x3C, 0x1E, 0x0C}, {0x00, 0x60, 0x60, 0x00, 0x00},
};
static const uint8_t *glyph(char c)
{
    if (c >= 'A' && c <= 'Z') return FONT[c - 'A' + 1];
    if (c >= '0' && c <= '9') return FONT[c - '0' + 27];
    if (c == '-') return FONT[37];
    if (c == '*') return FONT[38];
    if (c == '.') return FONT[39];
    return FONT[0];
}
static uint32_t slen(const char *s) { uint32_t n = 0; while (s[n]) n++; return n; }
/* the font's cell (col, row) of a string: lit? (6 columns a character, the sixth empty) */
static uint32_t lit(const char *s, uint32_t len, int32_t col, int32_t row)
{
    if (col < 0 || row < 0 || row > 6 || (uint32_t)col >= len * 6u || col % 6 == 5) return 0;
    return glyph(s[col / 6])[col % 6] >> row & 1u;
}
/* "city pop" in katakana, shi te i (small) . po tsu (small) pu: 5 x 7, a row a byte, the left column bit 4 */
#define N_KANA 7
static const uint8_t KANA[N_KANA][7] = {
    {0x10, 0x09, 0x01, 0x12, 0x0A, 0x04, 0x18},   /* shi */
    {0x0E, 0x00, 0x1F, 0x04, 0x04, 0x08, 0x10},   /* te */
    {0x00, 0x00, 0x02, 0x06, 0x0A, 0x02, 0x02},   /* small i */
    {0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00},   /* the dot between */
    {0x05, 0x1E, 0x04, 0x04, 0x0E, 0x15, 0x0C},   /* po */
    {0x00, 0x00, 0x00, 0x15, 0x01, 0x02, 0x0C},   /* small tsu */
    {0x01, 0x1E, 0x02, 0x02, 0x04, 0x08, 0x10},   /* pu */
};

/* ------------------------------------------------------------------------------------------------ the picture */
static uint16_t strip[240 * 16];               /* a strip of the screen, drawn here, then blit() */
static uint16_t palc[16];                       /* the picture's colours as this frame shows them */
static int8_t rip[ART_H];                       /* each row's ripple, in pixels */
FI uint32_t art_ix(int32_t x, int32_t y)
{
    uint8_t b;
    if (x < 0) x = 0;
    if (x >= ART_W) x = ART_W - 1;
    b = ART_PX[(uint32_t)(y * ART_W + x) >> 1];
    return (x & 1) ? b & 15u : (uint32_t)b >> 4;
}
static void ripples(uint32_t t)                 /* the sea's slow and small, the pool's closer and bigger */
{
    uint32_t y;
    for (y = 0; y < ART_H; y++) {
        float a = 0.0f, ph = 0.0f;
        if (y >= ART_SEA && y < ART_SEA_END) { a = 0.6f + (float)(y - ART_SEA) * 0.05f; ph = (float)y * 0.21f + (float)t * 0.0006f; }
        else if (y >= ART_POOL) { a = 1.2f + (float)(y - ART_POOL) * 0.055f; ph = (float)y * 0.13f + (float)t * 0.0009f; }
        rip[y] = (int8_t)(a > 0.0f ? (int32_t)(a * fsin1(frac(ph)) + (a + 0.5f)) - (int32_t)(a + 0.5f) : 0);
    }
}

/* the title, drawn once into masks: TOKYO (sunset letters) and TWILIGHT (the pool's, slanted) */
enum { MK_NONE, MK_SHADOW, MK_OUTLINE, MK_RING, MK_FILL, MK_HILITE };
#define TA_Y0 12                                /* TOKYO's mask rows */
#define TA_H 40
#define TA_TOP 6
#define TA_SC 4
#define TA_X0 62
#define TB_Y0 54                                /* TWILIGHT's */
#define TB_H 30
#define TB_TOP 4
#define TB_SC 3
#define TB_X0 44
#define KA_Y 92                                 /* the katakana's top row, and their scale */
#define KA_SC 3
#define KA_X0 58
static uint8_t mask_a[240 * TA_H], mask_b[240 * TB_H];
static float seg_d2(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay, t = (wx * vx + wy * vy) / (vx * vx + vy * vy), dx, dy;
    t = clampf(t, 0.0f, 1.0f);
    dx = wx - t * vx; dy = wy - t * vy;
    return dx * dx + dy * dy;
}
/* the distance (in cells) from a point of the font's grid to the nearest stroke of s: the cells and the lines
 * between lit neighbours, so the pixel font becomes round strokes */
static uint8_t lg[7][64];                      /* the string's font grid, while a mask is drawn */
static int32_t lg_w;
FI uint32_t lgl(int32_t col, int32_t row) { return col >= 0 && row >= 0 && row < 7 && col < lg_w ? lg[row][col] : 0u; }
static float stroke_d2(float fx, float fy)
{
    int32_t cx = ifloor(fx), cy = ifloor(fy), x, y;
    float best = 99.0f;
    for (y = cy - 2; y <= cy + 2; y++)
        for (x = cx - 2; x <= cx + 2; x++) {
            float ax = (float)x + 0.5f, ay = (float)y + 0.5f, d;
            if (!lgl(x, y)) continue;
            d = (fx - ax) * (fx - ax) + (fy - ay) * (fy - ay);
            if (d < best) best = d;
            if (lgl(x + 1, y) && (d = seg_d2(fx, fy, ax, ay, ax + 1.0f, ay)) < best) best = d;
            if (lgl(x, y + 1) && (d = seg_d2(fx, fy, ax, ay, ax, ay + 1.0f)) < best) best = d;
            if (lgl(x + 1, y + 1) && !lgl(x + 1, y) && !lgl(x, y + 1) &&
                (d = seg_d2(fx, fy, ax, ay, ax + 1.0f, ay + 1.0f)) < best) best = d;
            if (lgl(x - 1, y + 1) && !lgl(x - 1, y) && !lgl(x, y + 1) &&
                (d = seg_d2(fx, fy, ax, ay, ax - 1.0f, ay + 1.0f)) < best) best = d;
        }
    return best;
}
static void stamp(uint8_t *m, uint32_t rows, const char *s, int32_t x0, int32_t top, int32_t sc, float slant,
                  int32_t ox, int32_t oy, uint32_t shadow, float r_fill, float r_ring, float r_out)
{
    uint32_t len = slen(s);
    int32_t x, y, h = 7 * sc;
    lg_w = (int32_t)(len * 6u > 64u ? 64u : len * 6u);
    for (y = 0; y < 7; y++) for (x = 0; x < lg_w; x++) lg[y][x] = (uint8_t)lit(s, len, x, y);
    for (y = 0; y < (int32_t)rows; y++)
        for (x = 0; x < 240; x++) {
            float ly = (float)(y - oy - top) + 0.5f, lx = (float)(x - ox - x0) + 0.5f - slant * ((float)h - ly), d;
            uint8_t *p = &m[y * 240 + x], v;
            if (lx < -2.0f * (float)sc || lx > (float)(len * 6u + 2u) * (float)sc || ly < -2.0f * (float)sc ||
                ly > (float)h + 2.0f * (float)sc) continue;
            d = stroke_d2(lx / (float)sc, ly / (float)sc);
            if (shadow) { if (d < r_out * r_out && *p == MK_NONE) *p = MK_SHADOW; continue; }
            v = d < r_fill * r_fill ? MK_FILL : d < r_ring * r_ring ? MK_RING : d < r_out * r_out ? MK_OUTLINE : MK_NONE;
            if (v > *p || (v && *p == MK_SHADOW)) *p = v;
        }
}
static void hilite(uint8_t *m, uint32_t rows)  /* the fill's top-left edge catches the light */
{
    uint32_t x, y;
    for (y = rows - 1u; y >= 2u; y--)
        for (x = 2; x < 240u; x++)
            if (m[y * 240u + x] == MK_FILL && m[(y - 2u) * 240u + x - 1u] != MK_FILL && m[(y - 2u) * 240u + x - 1u] != MK_HILITE)
                m[y * 240u + x] = MK_HILITE;
}
static uint16_t tokyo_c[TA_H], twil_c[TB_H];
static void build_logo(void)
{
    uint32_t i;
    stamp(mask_a, TA_H, "TOKYO", TA_X0, TA_TOP, TA_SC, 0.0f, 3, 3, 1, 0.5f, 0.72f, 1.0f);
    stamp(mask_a, TA_H, "TOKYO", TA_X0, TA_TOP, TA_SC, 0.0f, 0, 0, 0, 0.5f, 0.72f, 1.0f);
    stamp(mask_b, TB_H, "TWILIGHT", TB_X0, TB_TOP, TB_SC, 0.28f, 3, 3, 1, 0.46f, 0.7f, 1.0f);
    stamp(mask_b, TB_H, "TWILIGHT", TB_X0, TB_TOP, TB_SC, 0.28f, 0, 0, 0, 0.46f, 0.7f, 1.0f);
    hilite(mask_a, TA_H);
    hilite(mask_b, TB_H);
    /* TOKYO: the sun's yellow at the top, through coral to magenta */
    for (i = 0; i < TA_H; i++) {
        float t = clampf(((float)i - (float)TA_TOP) / (float)(7 * TA_SC), 0.0f, 1.0f);
        tokyo_c[i] = t < 0.5f ? rgbf(255.0f, 236.0f - 220.0f * t, 140.0f - 40.0f * t)
                              : rgbf(255.0f - 40.0f * (t - 0.5f), 126.0f - 100.0f * (t - 0.5f), 120.0f + 80.0f * (t - 0.5f));
    }
    /* TWILIGHT: the pool, light at the top */
    for (i = 0; i < TB_H; i++) {
        float t = clampf(((float)i - (float)TB_TOP) / (float)(7 * TB_SC), 0.0f, 1.0f);
        twil_c[i] = rgbf(170.0f - 140.0f * t, 250.0f - 60.0f * t, 255.0f - 45.0f * t);
    }
}

/* the intro: a frame at time t (ms) */
#define SPL_LEN 6600u
static uint32_t splash_on, splash_t0, splash_last;
static struct { int32_t ox, drop_a, off_b, glint, kana; uint32_t fade; } F;
FI float ease_out(float t) { t = clampf(t, 0.0f, 1.0f); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }
FI float ease_io(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
FI float bounce(float t)                        /* 0 .. 1 with a bounce at the end */
{
    t = clampf(t, 0.0f, 1.0f);
    if (t < 0.6f) return t * t * (1.0f / 0.36f);
    t = (t - 0.8f) * 5.0f;                      /* -1 .. 1 */
    return 1.0f - 0.12f * (1.0f - t * t);
}
static void splash_params(uint32_t t)
{
    uint32_t i;
    F.fade = t < 700u ? t * 8u / 700u : t > SPL_LEN - 450u ? (SPL_LEN - t) * 8u / 450u : 8u;
    if (F.fade > 8u) F.fade = 8u;
    F.ox = (int32_t)(120.0f * ease_io((float)t / (float)(SPL_LEN - 600u)));
    F.drop_a = t < 900u ? -999 : (int32_t)(-70.0f * (1.0f - bounce(((float)t - 900.0f) / 500.0f)));
    F.off_b = t < 1400u ? 999 : (int32_t)(260.0f * (1.0f - ease_out(((float)t - 1400.0f) / 450.0f)));
    F.kana = t < 2000u ? 0 : (int32_t)((t - 2000u) / 110u + 1u);
    if (F.kana > N_KANA) F.kana = N_KANA;
    F.glint = t > 3000u && t < 3700u ? (int32_t)((t - 3000u) * 330u / 700u) : 9999;
    for (i = 0; i < 16u; i++) palc[i] = F.fade < 8u ? dimc(ART_PAL[i], F.fade) : ART_PAL[i];
    ripples(t);
}
FI uint32_t kana_at(int32_t x, int32_t y)      /* the katakana: 1 lit, 2 its shadow, 0 none */
{
    int32_t cx, cy, k;
    uint32_t r;
    for (r = 1; r <= 2u; r++) {
        int32_t xx = x - (r == 2u ? 2 : 0), yy = y - (r == 2u ? 2 : 0);
        cx = xx - KA_X0; cy = yy - KA_Y;
        if (cx < 0 || cy < 0 || cy >= 7 * KA_SC) continue;
        k = cx / (6 * KA_SC);
        if (k >= F.kana || cx % (6 * KA_SC) >= 5 * KA_SC) continue;
        if (KANA[k][cy / KA_SC] >> (4 - (cx % (6 * KA_SC)) / KA_SC) & 1u) return r;
    }
    return 0;
}
static void splash_rows(uint32_t y0, uint32_t rows)
{
    uint32_t yy, x;
    for (yy = 0; yy < rows; yy++) {
        int32_t y = (int32_t)(y0 + yy), sx = F.ox + rip[y];
        uint16_t *o = strip + yy * 240u;
        uint32_t in_a = F.drop_a > -999 && y - TA_Y0 - F.drop_a >= 0 && y - TA_Y0 - F.drop_a < TA_H,
                 in_b = F.off_b < 999 && y >= TB_Y0 && y < TB_Y0 + TB_H,
                 in_k = F.kana && y >= KA_Y && y < KA_Y + 7 * KA_SC + 2;
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint16_t c = 0;
            uint32_t m = 0;
            if (in_b && xi - F.off_b >= 0 && xi - F.off_b < 240) {
                m = mask_b[(y - TB_Y0) * 240 + xi - F.off_b];
                if (m) c = m == MK_SHADOW ? HB_RGB(15, 10, 45) : m == MK_OUTLINE ? C_NAVY : m == MK_RING ? C_WHITE
                         : m == MK_HILITE ? C_WHITE : twil_c[y - TB_Y0];
            }
            if (!m && in_a) {
                int32_t my = y - TA_Y0 - F.drop_a;
                m = mask_a[my * 240 + xi];
                if (m) {
                    if (m == MK_FILL) {
                        int32_t g = xi + my - F.glint;
                        c = tokyo_c[my];
                        if (g > -30 && g < -22) c = whiten(c, 7);
                    } else c = m == MK_SHADOW ? HB_RGB(15, 10, 45) : m == MK_OUTLINE ? C_NAVY : C_WHITE;
                }
            }
            if (!m && in_k && (m = kana_at(xi, y)) != 0) c = m == 1u ? C_WHITE : C_NAVY;
            if (!m) c = palc[art_ix(xi + sx, y)];
            else if (F.fade < 8u) c = dimc(c, F.fade);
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
/* what the intro plays: a rimshot as each katakana lands, then IV - iii - ii - V - I in ninths and thirteenths */
static const uint8_t JC[5][5] = {
    {53, 57, 64, 67, 72}, {52, 55, 62, 67, 71}, {50, 60, 64, 65, 69}, {55, 65, 71, 76, 0}, {48, 59, 62, 64, 67},
};
static const uint8_t JB[5] = {41, 40, 38, 43, 36};
static const uint16_t JT[6] = {2300, 2950, 3600, 4250, 4900, 6200};
static void splash_sounds(uint32_t from, uint32_t to)
{
    uint32_t i, j;
#define CUE(ms) (from < (ms) && to >= (ms))
    for (i = 0; i < N_KANA; i++) if (CUE(2000u + i * 110u)) push(EV_DRUM, DRM_RIM, 22);
    if (CUE(900u)) push(EV_DRUM, DRM_TOM | 2u << 4, 35);
    if (CUE(1400u)) push(EV_DRUM, DRM_TOM | 5u << 4, 35);
    for (i = 0; i < 5u; i++) {
        if (CUE(JT[i])) {
            if (i) for (j = 0; j < 5u; j++) if (JC[i - 1u][j]) push(EV_POFF, JC[i - 1u][j], 0);
            for (j = 0; j < 5u; j++) if (JC[i][j]) push(EV_PON, JC[i][j], j ? 80 : 95);
            push(EV_BNOTE, JB[i], i == 4u ? 120 : 55);
            push(EV_DRUM, DRM_KICK, 60);
            push(EV_DRUM, i & 1u ? DRM_SNARE : DRM_CH, 45);
        }
        if (CUE(JT[i] + 325u)) push(EV_DRUM, DRM_CH, 35);
    }
    if (CUE(JT[5])) for (j = 0; j < 5u; j++) push(EV_POFF, JC[4][j], 0);
#undef CUE
}

/* the bay over the panel: the sun and the city across the water, the notes as light on it, the name going by */
#define ST_Y 24
#define ST_H 96
#define ST_ART0 102                             /* the picture's row at the stage's top */
static float eq[14];
static uint32_t eq_h[14];
static const char *stage_msg;
static uint32_t stage_len;
static int32_t stage_off;
static void stage_rows(uint32_t y0, uint32_t rows, uint32_t now, int32_t ox, uint32_t show, uint32_t city, uint32_t sun)
{
    uint32_t yy, x;
    for (yy = 0; yy < rows; yy++) {
        int32_t sy = (int32_t)(y0 + yy), ay = ST_ART0 + sy, sx = ox + rip[ay];
        uint16_t *o = strip + yy * 240u;
        uint32_t lights = ay >= 116 && ay < 143, text = show && sy >= 4 && sy < 4 + 7 * 3 + 1, bar_row = (uint32_t)(ST_H - 1 - sy);
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x, ax = xi + sx;
            uint32_t ix = art_ix(ax, ay), k;
            uint16_t c = ART_PAL[ix];
            /* the city's windows: the bright ones light with the music, each in its own time */
            if (lights && ax >= 228 && ix >= 13u && city) {
                uint32_t h = (uint32_t)ax * 2654435761u ^ (uint32_t)ay * 40503u;
                h ^= h >> 15;
                if (((h >> 7) & 7u) < city) c = (h & 1u) ? C_WHITE : HB_RGB(255, 240, 170);
            }
            /* the sun, warmer on the beat */
            if (sun && ix >= 14u && ay < 130 && ax >= 205 && ax < 245) c = warm(c, sun);
            /* the notes: columns of light on the water */
            k = x * 14u / 240u;
            if (ay >= ART_SEA && bar_row < eq_h[k] * 4u && (x % 17u) > 2u)
                c = bar_row + 4u >= eq_h[k] * 4u ? whiten(c, 6) : whiten(c, 3);
            if (text) {
                int32_t tx = xi + stage_off, tr = sy - 4;
                if (tx >= 0 && lit(stage_msg, stage_len, tx / 3, tr / 3)) c = C_WHITE;
                else if (tx >= 2 && tr >= 2 && lit(stage_msg, stage_len, (tx - 2) / 3, (tr - 2) / 3)) c = C_NAVY;
            }
            o[x] = SW(c);
        }
    }
}
static void draw_stage(void)
{
    uint32_t now = H->ms(), j, y, show, city, sun;
    static char msg[16];
    int32_t ox = 96 + (int32_t)(24.0f * fsin1(frac((float)(now % 60000u) * (1.0f / 60000.0f))));
    for (j = 0; j < 14u; j++) eq[j] *= 0.78f;
    for (j = 0; j < NV; j++) {
        float a = vis_amp[j], h;
        int32_t col;
        if (a <= 0.01f) continue;
        col = ((int32_t)vis_note[j] - 40) * 14 / 48;
        if (col < 0) col = 0;
        if (col > 13) col = 13;
        h = clampf(a * 9.0f * (0.6f + 1.4f * vis_peak), 0.0f, 10.0f);
        if (eq[col] < h) eq[col] = h;
    }
    if (vis_bass > 0.05f && eq[0] < vis_bass * 7.0f) eq[0] = vis_bass * 7.0f;
    for (j = 0; j < 14u; j++) eq_h[j] = (uint32_t)eq[j];
    city = (uint32_t)clampf(1.0f + vis_peak * 9.0f, 0.0f, 8.0f);
    sun = (uint32_t)clampf(vis_beat * 5.0f, 0.0f, 5.0f);
    show = now - t_name < 2600u;
    if (show) {                                 /* the sound's name, centred over the sky */
        char *d = msg;
        const char *a = P.name;
        while (*a) *d++ = *a++;
        *d = 0;
        stage_msg = msg;
        stage_len = (uint32_t)(d - msg);
        stage_off = -(int32_t)(240u - (stage_len * 18u - 3u)) / 2;
    }
    ripples(now);
    for (y = 0; y < ST_H; y += 16u) {
        stage_rows(y, 16u, now, ox, show, city, sun);
        H->blit(0, ST_Y + (int32_t)y, 240, 16, strip);
    }
}

/* ------------------------------------------------------------------------------------------------ the panel's text */
typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const RATIO_N[N_RATIO] = {"X0.5", "X1", "X2", "X3", "X3.5", "X4", "X7", "X14"};
static const char *const LINE_N[] = {"ROOT", "FUNK", "SLAP", "WALK", "OCTAVE", "3-3-2"};
static const char *const CHORD_N[] = {"OFF", "MAJ7", "MAJ9", "MIN7", "MIN9", "DOM13", "SUS4"};
static const char *const DRUM_N[] = {"OFF", "CITY", "FUNK", "DISCO", "SHUFFLE", "BALLAD", "FUSION"};
#define F_(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"RATIO", F_(ratio), 0, N_RATIO - 1, RATIO_N}, {"INDEX", F_(index), 0, 100, 0}, {"TINE", F_(tine), 0, 100, 0}, {"LAYER", F_(layer), 0, 100, 0}},
    {{"CUTOFF", F_(cutoff), 0, 100, 0}, {"RESO", F_(reso), 0, 100, 0}, {"ENV", F_(env), 0, 100, 0}, {"DECAY", F_(fdecay), 0, 100, 0}},
    {{"ATTACK", F_(attack), 0, 100, 0}, {"DECAY", F_(decay), 0, 100, 0}, {"SUSTAIN", F_(sustain), 0, 100, 0}, {"RELEASE", F_(release), 0, 100, 0}},
    {{"BASS", F_(bass), 0, 100, 0}, {"LINE", F_(line), 0, N_LINE - 1, LINE_N}, {"TONE", F_(tone), 0, 100, 0}, {"SNAP", F_(snap), 0, 100, 0}},
    {{"CHORUS", F_(chorus), 0, 100, 0}, {"ECHO", F_(echo), 0, 100, 0}, {"FEEDBK", F_(feedbk), 0, 100, 0}, {"VIBRATO", F_(vibrato), 0, 100, 0}},
    {{"CHORD", F_(chord), 0, N_CHORD - 1, CHORD_N}, {"TEMPO", F_(tempo), 60, 180, 0}, {"DRUMS", F_(drums), 0, N_DRUMS - 1, DRUM_N}, {"KIT", F_(kit), 0, 100, 0}},
};
#undef F_
static const char *const PAGE_N[N_PAGES] = {"FM PIANO", "FILTER", "AMP", "AUTO BASS", "FX", "BEAT"};
static const char *const HINT_N[N_PAGES] = {"ALGO = INDEX", "DECAY = FM TOO", "EDIT GLO ENV LFO FX SEQ", "LOW KEY = ROOT",
                                            "SCL = TOM FILL", "ARP CHORD  REC HOLD"};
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
    if ((q->off == __builtin_offsetof(patch_t, bass) || q->off == __builtin_offsetof(patch_t, tine) ||
         q->off == __builtin_offsetof(patch_t, layer)) && !v) { put_s(d, "OFF"); return; }
    put_u(d, v);
}
static uint32_t drawn_page = ~0u, drawn_vals[4], drawn_info = ~0u, drawn_step = ~0u, drawn_head = ~0u, t_frame, need_full;
static void draw_head(void)
{
    char t[24], *p;
    H->fill(0, 0, 240, 23, C_BLACK);
    H->text(4, 3, 100, 0, "TWILIGHT", C_PINK, 0);
    p = set.preset < N_PRESETS ? put_s(t, "") : put_s(t, "U");
    p = put_u(p, set.preset < N_PRESETS ? set.preset + 1u : set.preset - N_PRESETS + 1u);
    *p++ = ' ';
    put_s(p, P.name);
    H->text(92, 3, 144, 0, t, C_WHITE, 2);
    H->fill(0, 22, 240, 2, C_DIM);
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
        H->text(x, 182, 56, 0, d, C_WHITE, 1);
        w = (int32_t)((v - q->lo) * 52u / (uint32_t)(q->hi - q->lo));
        H->fill(x + 2, 206, 52, 6, C_DIM);
        H->fill(x + 2, 206, w, 6, BAR_C[k]);
    }
}
static void draw_floor(uint32_t s, uint32_t on)
{
    uint32_t i;
    for (i = 0; i < 16u; i++) {
        uint32_t q = on ? (i == s ? 8u : (i & 3u) == 0u ? 3u : 2u) : 1u;
        H->fill((int32_t)i * 15, 123, 14, 14, dimc(SUNSET[i], q));
        if (on && i == s) H->fill((int32_t)i * 15 + 3, 126, 8, 8, C_WHITE);
    }
}
static void draw_info(void)
{
    char t[16], *p;
    H->fill(0, 140, 240, 20, C_BLACK);
    p = put_u(t, P.tempo);
    put_s(p, " BPM");
    H->text(4, 141, 76, 0, t, run ? C_PEACH : C_GREY, 0);
    H->text(80, 141, 90, 0, DRUM_N[P.drums < N_DRUMS ? P.drums : 0], P.drums ? C_TEAL : C_GREY, 1);
    H->text(170, 141, 66, 0, hold ? "HOLD" : P.chord ? CHORD_N[P.chord < N_CHORD ? P.chord : 0] : run ? "PLAY" : "",
            hold ? C_PINK : P.chord ? C_PEACH : C_TEAL, 2);
}
static void draw_foot(void)
{
    H->fill(0, 220, 240, 20, C_BLACK);
    H->text(4, 222, 110, 0, PAGE_N[set.page], C_PINK, 0);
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
                                   (b == HB_BTN_ARP && P.chord) || (b == HB_BTN_SEL && vis_beat > 0.3f);
        H->led(b, on ? 1u : 2u);
    }
    for (i = 0; i < 27u; i++) {
        uint32_t n = base + i, on = 0, j;
        if (key_held[i] != HB_NO_NOTE) on = 1;
        for (j = 0; j < NV && !on; j++) if (vis_amp[j] > 0.02f && vis_note[j] == n) on = 1;
        H->led(HB_LED_KEY(i), on ? 2u : 0u);
    }
}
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
        if (splash_on) push(EV_ALLOFF, 0, 0);
        splash_on = 0;
        full = 1;
        t_name = now;
    }
    if (need_full) { need_full = 0; full = 1; }
    if (full) { H->fill(0, 0, 240, 240, C_BLACK); drawn_head = drawn_page = drawn_info = drawn_step = ~0u; t_frame = 0; }
    if (drawn_head != set.preset + (patch_rev << 8)) { drawn_head = set.preset + (patch_rev << 8); draw_head(); }
    if (drawn_page != set.page) {
        uint32_t k;
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        H->fill(0, 160, 240, 60, C_BLACK);
        draw_foot();
    }
    draw_params();
    info = P.tempo | (uint32_t)P.drums << 8 | run << 12 | hold << 13 | (uint32_t)P.chord << 16;
    if (info != drawn_info) { drawn_info = info; draw_info(); }
    if ((vis_step | run << 5) != drawn_step) { drawn_step = vis_step | run << 5; draw_floor(vis_step, run); }
    if (now - t_frame >= 45u) {
        t_frame = now;
        if (HB_HOST_HAS(H, blit)) draw_stage();
        leds();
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
        case HB_BTN_LFO: set.page = PG_BASS; break;
        case HB_BTN_FX: set.page = PG_FX; break;
        case HB_BTN_SEQ: set.page = PG_BEAT; break;
        case HB_BTN_PLAY: push(EV_RUN, !run, 0); break;
        case HB_BTN_REC: push(EV_HOLD, !latch, 0); break;
        case HB_BTN_ARP: P.chord = (uint8_t)((P.chord + 1u) % N_CHORD); break;
        case HB_BTN_SEL: if (run) push(EV_FILL, 0, 0); else push(EV_DRUM, DRM_TOM | 2u << 4, 70); return;
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "twilight: saved" : "twilight: save failed");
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
        case HB_ENC_ALGORITHM: {
            int32_t v = (int32_t)P.index + arg;
            P.index = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_OSC;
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
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    switch (st & 0xF0u) {
    case 0x90: if (d2) end_splash(); push(d2 ? EV_ON : EV_OFF, d1 & 127u, d2); break;
    case 0x80: push(EV_OFF, d1 & 127u, 0); break;
    case 0xE0: bend = ((float)(int32_t)((d1 | d2 << 7) - 8192u) * (2.0f / 8192.0f)); break;
    case 0xC0: if (d1 < N_PRESETS + N_USER) load_preset(d1); break;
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
            run = 1; step = 15u; bar = ~0u; clk_cnt = 23u; pending_steps = 0;   /* step 0 on the first clock after Start */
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
    build_logo();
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
    P = set.p;
    P.name[12] = 0;
    if (P.chord >= N_CHORD) P.chord = 0;
    if (P.ratio >= N_RATIO) P.ratio = 1;
    derive();
    derived_rev = patch_rev;
    run = 0; hold = latch = ped = 0; n_held = 0; n_phys = 0; dirty = 0;
    splash_on = 1;
    splash_t0 = H->ms();
    splash_last = 0;
    t_name = H->ms();
    show_name();
    H->log("twilight: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); run = 0; }

HB_DESC = {HB_ABI, "TOKYO TWILIGHT", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK, midi};
