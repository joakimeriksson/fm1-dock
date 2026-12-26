/* SPDX-License-Identifier: GPL-3.0-only */
/* LA DISCO GIGIQUE: an Italodisco machine for fm1-dock, made for Emuwave.
 *
 * Everything a 1983 Italo record needs from one keyboard: a six-voice polysynth (saw, square, PWM, a detuned
 * supersaw, an octave below) through a resonant low-pass, the AUTO BASS that runs a sequenced bass line under the
 * lowest key you hold (octaves, the gallop, sixteenth rolls, the Hi-NRG off-beat, a walk, a sequenza), an
 * arpeggiator, a drum machine in the LinnDrum / Simmons manner (kick, a gated snare, clap, hats, the electronic toms
 * and the syndrum laser), a stereo chorus and a ping-pong echo in dotted eighths.
 *
 * The panel (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list):
 *   Keys          play; OCT- / OCT+ the octave
 *   EDIT OSC      WAVE (SAW SQUARE PWM SUPER), DETUNE, OCTAVE (a square an octave down), GLIDE (0 poly, more mono)
 *   GLO FILTER    CUTOFF, RESO, ENV, DECAY                ALGORITHM turns CUTOFF on any page
 *   ENV AMP       ATTACK, DECAY, SUSTAIN, RELEASE
 *   LFO BASS      BASS (its level, 0 off), LINE, TONE, SNAP          SELECT turns LINE
 *   FX            CHORUS, ECHO, FEEDBACK, VIBRATO
 *   SEQ BEAT      ARP (OFF UP DOWN OCTAVE STAB), TEMPO, DRUMS (OFF DISCO ITALO HI-NRG SIMMONS LENTO), KIT
 *   PLAY          the drums run or stop; ARP: the next arpeggio; REC: HOLD (latch); SCL: the laser
 *   PRESETS       thirteen sounds, then USER 1-4; SAVE: the sound into a USER slot
 * MIDI: notes, the pitch wheel, CC 1 vibrato, CC 74 cutoff, CC 71 reso, CC 64 hold, CC 7 volume, PC the sound;
 * start / continue / stop and the clock (F8) run the drums in time.
 *
 * The screen: at power-on a seventies disco logo (a mirror ball drops on its string, LA DISCO slides in in chrome,
 * GIGIQUE's bubble letters fall one by one onto a rainbow, a dance floor lights up, the marquee bulbs chase; any key
 * skips it). Then a stage: the mirror ball turning over its rays, the voices as rainbow bars, the steps as a floor.
 *
 * Floats (single precision, the FPU's), no double, no libm. */
#include <stdint.h>
#include "hb_module.h"

#define SR 44100.0f
#define NV 6
#define BLK 16
#define PI 3.14159265f
#define FI static inline __attribute__((always_inline))

/* ------------------------------------------------------------------------------------------------ the patch */
enum { W_SAW, W_SQUARE, W_PWM, W_SUPER };
enum { L_OCTAVE, L_GALLOP, L_ROLL, L_OFFBEAT, L_WALK, L_SEQUENZA, N_LINE };
enum { ARP_OFF, ARP_UP, ARP_DOWN, ARP_OCT, ARP_STAB, N_ARP };
enum { DR_OFF, DR_DISCO, DR_ITALO, DR_HINRG, DR_SIMMONS, DR_LENTO, N_DRUMS };
typedef struct {
    uint8_t wave, detune, sub, glide;
    uint8_t cutoff, reso, env, fdecay;
    uint8_t attack, decay, sustain, release;
    uint8_t bass, line, tone, snap;
    uint8_t chorus, echo, feedbk, vibrato;
    uint8_t arp, tempo, drums, kit;
    char name[13];
} patch_t;
#define N_PRESETS 13
#define N_USER 4
static const patch_t PRESETS[N_PRESETS] = {
    /*  wave      det sub gli  cut res env dec  atk dec sus rel  bass line        ton snp  cho ech fbk vib  arp       bpm drums       kit */
    {W_SUPER,  35, 20, 0,  55, 25, 30, 40,  2, 50, 80, 25,  80, L_OCTAVE,   45, 35,  60, 35, 40, 0,  ARP_OFF,  120, DR_ITALO,   80, "GIGI DISCO"},
    {W_SAW,    15, 10, 0,  60, 30, 40, 30,  0, 40, 60, 15,  85, L_OFFBEAT,  50, 30,  40, 25, 30, 0,  ARP_STAB, 128, DR_HINRG,   85, "HI-NRG"},
    {W_SAW,    8,  0,  0,  45, 45, 45, 25,  0, 40, 50, 10,  80, L_SEQUENZA, 55, 25,  30, 30, 35, 0,  ARP_OFF,  118, DR_DISCO,   75, "SEQUENZA"},
    {W_SQUARE, 12, 0,  25, 70, 15, 20, 50,  3, 60, 85, 30,  0,  L_OCTAVE,   45, 35,  30, 55, 55, 35, ARP_OFF,  116, DR_OFF,     0,  "SPACE LEAD"},
    {W_PWM,    30, 0,  0,  60, 10, 10, 50,  45, 60, 85, 60, 0,  L_OCTAVE,   45, 35,  100, 20, 30, 10, ARP_OFF, 110, DR_OFF,     0,  "STRINGS 83"},
    {W_SUPER,  40, 25, 0,  40, 30, 55, 30,  0, 45, 60, 15,  70, L_GALLOP,   45, 30,  50, 30, 35, 0,  ARP_STAB, 124, DR_ITALO,   80, "BRASS STAB"},
    {W_SQUARE, 10, 0,  0,  65, 35, 35, 20,  0, 30, 30, 15,  0,  L_OCTAVE,   45, 35,  20, 60, 55, 0,  ARP_UP,   122, DR_SIMMONS, 70, "LASER ARP"},
    {W_SAW,    20, 15, 0,  50, 30, 30, 35,  0, 45, 70, 20,  85, L_GALLOP,   40, 35,  50, 30, 30, 0,  ARP_OFF,  124, DR_HINRG,   80, "GALOPPO"},
    {W_SQUARE, 18, 30, 0,  85, 10, 15, 40,  0, 70, 20, 50,  60, L_ROLL,     50, 25,  60, 50, 45, 0,  ARP_OCT,  120, DR_DISCO,   60, "CRISTALLO"},
    {W_PWM,    25, 0,  0,  50, 20, 25, 45,  10, 60, 80, 45, 75, L_WALK,     40, 40,  80, 40, 40, 5,  ARP_OFF,  108, DR_LENTO,   75, "NOTTE ROSA"},
    {W_SAW,    18, 20, 20, 65, 30, 30, 40,  2, 50, 85, 30,  0,  L_OCTAVE,   45, 35,  40, 45, 45, 30, ARP_OFF,  120, DR_OFF,     0,  "LEAD 1984"},
    {W_SUPER,  35, 15, 0,  50, 20, 25, 45,  8, 55, 85, 40,  80, L_ROLL,     45, 30,  70, 40, 40, 0,  ARP_OFF,  126, DR_SIMMONS, 80, "AMORE MIO"},
    {W_SUPER,  30, 10, 12, 60, 25, 40, 22,  0, 45, 70, 18,  75, L_OCTAVE,   50, 30,  40, 50, 45, 0,  ARP_OFF,  140, DR_ITALO,   75, "CAPTAIN"},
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
FI int32_t ifloor(float x) { int32_t i = (int32_t)x; return (float)i > x ? i - 1 : i; }
static uint32_t seed = 19830101u;
FI float noise(void) { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed * (1.0f / 2147483648.0f); }
FI float blep(float t, float dt, float idt)
{
    if (t < dt) { t *= idt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) * idt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
FI float saw(float t, float dt, float idt) { return t + t - 1.0f - blep(t, dt, idt); }
FI float pulse(float t, float dt, float idt, float pw)
{
    float t2 = t - pw;
    if (t2 < 0.0f) t2 += 1.0f;
    return (t < pw ? 1.0f : -1.0f) + blep(t, dt, idt) - blep(t2, dt, idt);
}
FI float fabsf_(float x) { return x < 0.0f ? -x : x; }

/* ------------------------------------------------------------------------------------------------ state */
static const hb_host_t *H;
typedef struct {
    float ph[3], sub;
    float note, target;
    float inc, idt, pwph, vramp;
    float amp, vel;
    uint8_t stage, key;
    uint32_t age;
} voice_t;
static voice_t vo[NV];
static uint32_t age_ctr;

static patch_t P;
static volatile uint32_t patch_rev, derived_rev = ~0u;
static struct {
    float ka, kd, kr, sus, kfd, kglide, det, sub, res, chorus, echo, fb, vib, step_inc, kit, bass, btone, bsnap;
    uint32_t wave, mono, arp, line, drums, ec_len;
} D;

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_RUN, EV_HOLD, EV_ARP, EV_DRUM, EV_PON, EV_POFF };
enum { DRM_KICK, DRM_SNARE, DRM_CLAP, DRM_CH, DRM_OH, DRM_TOM, DRM_LASER };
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

static uint8_t held[128], n_held, mono_st[128], n_mono;
static uint32_t phys[4], n_phys, hold, latch, ped;          /* hold: REC's latch or the sustain pedal */
static volatile uint32_t run, step = 15u, bar;
static float step_ph;
static uint32_t clk_cnt, clk_seen, pending_steps, sample_ctr;
static uint32_t arp_i, arp_gate, arp_notes[8], n_arp_notes;
static float f1, f2, f3, f4, fenv, fenv_stage;
static float bend, wheel, chvol = 1.0f, vib_ph;
#define CH_N 2048
static float ch_buf[CH_N];
static uint32_t ch_w;
static float ch_lfo;
/* the ping-pong echo, at half rate in 16 bits */
#define EC_N 16384u
static int16_t ec_l[EC_N], ec_r[EC_N];
static uint32_t ec_w, ec_half;
static float ec_acc, ec_ol, ec_or, ec_sl, ec_sr;
/* the auto bass */
static struct { float ph, inc, amp, fenv, lp, bp, vel; uint32_t gate, on; } bs;
/* the drums */
static float k_ph, k_pe, k_amp, k_click, k_g;
static float s_p1, s_p2, s_tone, s_nz, s_lp, s_bp, s_g;
static uint32_t s_t;
static float c_amp, c_burst, c_lp, c_bp, c_g;
static uint32_t c_t;
static float h_amp, h_k, h_lp, h_lp2, h_g;
static float t_ph, t_hz, t_pe, t_amp, t_g;
static float z_ph, z_hz, z_amp, z_g;
static float dc_x, dc_y;

static volatile float vis_amp[NV], vis_peak, vis_beat, vis_bass;
static volatile uint8_t vis_note[NV];
static volatile uint32_t vis_step;

/* ------------------------------------------------------------------------------------------------ the voices */
static void derive(void)
{
    const patch_t *p = &P;
    float a = time_of(p->attack) * 0.35f, d = time_of(p->decay) * 0.5f, r = time_of(p->release) * 0.5f, beat_s;
    uint32_t mono = p->glide > 0u, bpm = p->tempo < 40u ? 40u : p->tempo;
    D.ka = k_of_s(a);
    D.kd = k_of_s(d);
    D.kr = k_of_s(r);
    D.sus = (float)p->sustain * 0.01f;
    D.kfd = k_of_s(time_of(p->fdecay) * 0.3f);
    D.kglide = mono ? em1((float)BLK / (0.004f * fexp2((float)p->glide * 0.075f) * SR)) : 1.0f;
    D.det = (float)p->detune * (p->wave == W_SUPER ? 0.00025f : 0.00012f);
    D.sub = (float)p->sub * 0.007f;
    D.res = (float)p->reso * 0.037f;
    D.chorus = (float)p->chorus * 0.0075f;
    D.echo = (float)p->echo * 0.008f;
    D.fb = (float)p->feedbk * 0.0085f;
    D.vib = (float)p->vibrato * 0.005f;
    D.step_inc = (float)bpm * 4.0f / 60.0f / SR;
    D.kit = (float)p->kit * 0.01f;
    D.bass = (float)p->bass * 0.0062f;
    D.btone = (float)p->tone;
    D.bsnap = k_of_s(0.04f + (float)p->snap * 0.006f);
    beat_s = 60.0f / (float)bpm;
    D.ec_len = (uint32_t)(beat_s * 0.75f * SR * 0.5f);              /* a dotted eighth, in half samples */
    if (D.ec_len > EC_N - 4u) D.ec_len = EC_N - 4u;
    D.wave = p->wave;
    D.line = p->line < N_LINE ? p->line : 0;
    D.drums = p->drums < N_DRUMS ? p->drums : 0;
    if (mono != D.mono) {
        uint32_t i;
        for (i = 0; i < NV; i++) if (vo[i].stage) vo[i].stage = 4;
        n_mono = 0;
    }
    D.mono = mono;
}
static void trig_env(void) { fenv_stage = 1.0f; }
static void v_start(voice_t *v, uint32_t note, uint32_t vel, uint32_t legato)
{
    v->key = (uint8_t)note;
    v->target = (float)note;
    if (!legato) {
        if (!v->stage || !D.mono) v->note = (float)note;
        v->vel = 0.35f + 0.65f * (float)vel * (1.0f / 127.0f);
        v->age = ++age_ctr;
        v->stage = 1;
        v->vramp = 0.0f;
        trig_env();
    }
}
static void trig(uint32_t note, uint32_t vel)
{
    uint32_t i, best = 0, bestage = ~0u;
    if (D.mono) {
        voice_t *v = &vo[0];
        uint32_t legato = v->stage >= 1u && v->stage <= 3u;
        for (i = 0; i < n_mono; i++) if (mono_st[i] == note) break;
        if (i == n_mono && n_mono < 128u) mono_st[n_mono++] = (uint8_t)note;
        v_start(v, note, vel, legato);
        return;
    }
    for (i = 0; i < NV; i++) if (vo[i].key == note && vo[i].stage) { v_start(&vo[i], note, vel, 0); return; }
    for (i = 0; i < NV; i++) if (!vo[i].stage) { v_start(&vo[i], note, vel, 0); return; }
    for (i = 0; i < NV; i++) if (vo[i].stage == 4u && vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    if (bestage == ~0u)
        for (i = 0; i < NV; i++) if (vo[i].age < bestage) { best = i; bestage = vo[i].age; }
    v_start(&vo[best], note, vel, 0);
}
static void untrig(uint32_t note)
{
    uint32_t i, j;
    if (D.mono) {
        for (i = 0; i < n_mono; i++)
            if (mono_st[i] == note) {
                for (j = i; j + 1u < n_mono; j++) mono_st[j] = mono_st[j + 1u];
                n_mono--;
                break;
            }
        if (n_mono) { vo[0].key = mono_st[n_mono - 1u]; vo[0].target = (float)vo[0].key; }
        else if (vo[0].stage && vo[0].stage != 4u) vo[0].stage = 4;
        return;
    }
    for (i = 0; i < NV; i++) if (vo[i].key == note && vo[i].stage && vo[i].stage != 4u) vo[i].stage = 4;
}
static void all_voices_off(void)
{
    uint32_t i;
    for (i = 0; i < NV; i++) if (vo[i].stage) vo[i].stage = 4;
    n_mono = 0;
    n_arp_notes = 0;
}

/* ------------------------------------------------------------------------------------------------ the drums */
static void hit(uint32_t which, uint32_t arg, float g)
{
    switch (which) {
    case DRM_KICK: k_ph = 0.0f; k_pe = 1.0f; k_amp = 1.0f; k_click = 1.0f; k_g = g; vis_beat = 1.0f; break;
    case DRM_SNARE: s_tone = 1.0f; s_nz = 1.0f; s_t = 0; s_g = g; break;
    case DRM_CLAP: c_amp = 1.0f; c_burst = 1.0f; c_t = 0; c_g = g; break;
    case DRM_CH: h_amp = 0.55f; h_k = k_of_s(0.022f); h_g = g; break;     /* and it chokes the open one */
    case DRM_OH: h_amp = 0.7f; h_k = k_of_s(0.11f); h_g = g; break;
    case DRM_TOM: {
        static const float TOM_HZ[8] = {330.0f, 280.0f, 240.0f, 205.0f, 175.0f, 150.0f, 128.0f, 110.0f};
        t_hz = TOM_HZ[arg & 7u]; t_pe = 1.0f; t_amp = 1.0f; t_g = g; break;
    }
    case DRM_LASER: z_hz = 2600.0f; z_amp = 1.0f; z_g = g; vis_beat = 1.0f; break;
    default: break;
    }
}
/* sixteen steps a bar, bit i step i: kick, snare, clap, closed hat, open hat */
static const uint16_t PAT[N_DRUMS][5] = {
    {0, 0, 0, 0, 0},
    {0x1111, 0x1010, 0x0000, 0xAAAA, 0x4444},         /* DISCO: four on the floor, the open hat between */
    {0x1111, 0x1010, 0x1010, 0xBBBB, 0x4444},         /* ITALO: sixteenths on the hat, clap with the snare */
    {0x1111, 0x9010, 0x1010, 0xAAAA, 0x4444},         /* HI-NRG: and a pickup snare */
    {0x1111, 0x1010, 0x1010, 0xBBBB, 0x4444},         /* SIMMONS: ITALO, the toms and the laser fill in */
    {0x0501, 0x1010, 0x0000, 0x5555, 0x0000},         /* LENTO: a slow one */
};
static void drums_step(uint32_t s)
{
    const uint16_t *p = PAT[D.drums];
    uint32_t b = 1u << s;
    float g = D.kit;
    if (D.drums == DR_OFF || g <= 0.0f) return;
    if (D.drums == DR_SIMMONS && (bar & 3u) == 3u && s >= 12u) {   /* the fill: down the toms */
        hit(DRM_TOM, (s - 12u) * 2u + 1u, g);
        if (s == 12u) hit(DRM_KICK, 0, g);
        return;
    }
    if (p[0] & b) hit(DRM_KICK, 0, g);
    if (p[1] & b) hit(DRM_SNARE, 0, g);
    if (p[2] & b) hit(DRM_CLAP, 0, g);
    if (p[4] & b) hit(DRM_OH, 0, g * 0.8f);
    else if (p[3] & b) hit(DRM_CH, 0, g * ((s & 1u) ? 0.75f : 0.5f));
    if (D.drums == DR_SIMMONS && (bar & 1u) == 1u && s == 14u) hit(DRM_LASER, 0, g * 0.6f);
}

/* ------------------------------------------------------------------------------------------------ the auto bass */
static const int8_t LINES[N_LINE][16] = {    /* semitones over the root, -1 a rest */
    {0, -1, 12, -1, 0, -1, 12, -1, 0, -1, 12, -1, 0, -1, 12, -1},          /* OCTAVE */
    {0, -1, 0, 12, 0, -1, 0, 12, 0, -1, 0, 12, 0, -1, 0, 12},              /* GALLOP */
    {0, 0, 12, 0, 0, 0, 12, 0, 0, 0, 12, 0, 0, 0, 12, 0},                  /* ROLL */
    {-1, -1, 0, -1, -1, -1, 12, -1, -1, -1, 0, -1, -1, -1, 12, -1},        /* OFFBEAT */
    {0, -1, 7, -1, 12, -1, 7, -1, 0, -1, 7, -1, 10, -1, 12, -1},           /* WALK */
    {0, 0, 12, 0, 7, 0, 12, 7, 0, 0, 12, 0, 3, 5, 7, 12},                  /* SEQUENZA */
};
static void bass_step(uint32_t s)
{
    int32_t off = LINES[D.line][s & 15u], root;
    float step_s = 1.0f / D.step_inc;
    if (bs.gate) bs.gate = 0, bs.on = 0;
    if (D.bass <= 0.0f || !n_held || off < 0) return;
    root = held[0];
    while (root > 45) root -= 12;
    while (root < 34) root += 12;
    bs.inc = note_hz((float)(root + off) + bend) / SR;
    bs.amp = 1.0f;
    bs.fenv = 1.0f;
    bs.vel = (s & 3u) == 0u ? 1.0f : 0.8f;
    bs.on = 1;
    bs.gate = (uint32_t)(step_s * 0.62f);
    vis_bass = 1.0f;
}

/* ------------------------------------------------------------------------------------------------ the arpeggio */
static void arp_release(void)
{
    uint32_t i;
    for (i = 0; i < n_arp_notes; i++) untrig(arp_notes[i]);
    n_arp_notes = 0;
}
static void arp_play(uint32_t note, uint32_t vel)
{
    if (note > 127u || n_arp_notes >= 8u) return;
    trig(note, vel);
    arp_notes[n_arp_notes++] = note;
}
static void arp_step(uint32_t s)
{
    static const uint8_t STAB_STEPS[16] = {0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0};
    float step_s = 1.0f / D.step_inc;
    uint32_t i, n = n_held;
    arp_release();
    if (!n || D.arp == ARP_OFF) { arp_i = 0; return; }
    switch (D.arp) {
    case ARP_UP:
        arp_play(held[arp_i % n] + 12u * ((arp_i / n) & 1u), 100);
        arp_i = (arp_i + 1u) % (2u * n);
        arp_gate = (uint32_t)(step_s * 0.55f);
        break;
    case ARP_DOWN: {
        uint32_t k = (2u * n - 1u) - arp_i % (2u * n);
        arp_play(held[k % n] + 12u * (k / n), 100);
        arp_i++;
        arp_gate = (uint32_t)(step_s * 0.55f);
        break;
    }
    case ARP_OCT:
        arp_play(held[(arp_i >> 1) % n] + ((arp_i & 1u) ? 12u : 0u), (arp_i & 1u) ? 90 : 120);
        arp_i++;
        arp_gate = (uint32_t)(step_s * 0.45f);
        break;
    case ARP_STAB:
        if (STAB_STEPS[s & 15u]) {
            for (i = 0; i < n; i++) arp_play(held[i], 110);
            arp_gate = (uint32_t)(step_s * 0.6f);
        }
        break;
    default: break;
    }
}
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
    if (run) drums_step(s);
    bass_step(s);
    if (D.arp != ARP_OFF) arp_step(s);
}
static void events(void)
{
    while (evr != evw) {
        uint32_t k = evq[evr & 63u].k, a = evq[evr & 63u].a, b = evq[evr & 63u].b, i;
        evr++;
        switch (k) {
        case EV_ON:
            if (hold && !ped && !n_phys) {
                if (D.arp == ARP_OFF) for (i = 0; i < n_held; i++) untrig(held[i]);
                n_held = 0;
            }
            if (!phys_has(a)) { phys[a >> 5] |= 1u << (a & 31u); n_phys++; }
            if ((D.arp != ARP_OFF || D.bass > 0.0f) && !n_held && !run && !pending_steps) {
                step = 15u; step_ph = 0.999f; arp_i = 0;   /* the line starts with the first key */
            }
            held_add(a);
            if (D.arp == ARP_OFF) trig(a, b);
            break;
        case EV_OFF:
            if (phys_has(a)) { phys[a >> 5] &= ~(1u << (a & 31u)); n_phys--; }
            if (hold) break;
            held_del(a);
            if (D.arp == ARP_OFF) untrig(a);
            break;
        case EV_HOLD:                           /* a: on or off; 2: from the pedal (CC 64), else REC */
            if (a & 2u) ped = a & 1u; else latch = a & 1u;
            hold = latch | ped;
            if (!hold)
                for (i = 0; i < n_held;) {
                    if (phys_has(held[i])) { i++; continue; }
                    if (D.arp == ARP_OFF) untrig(held[i]);
                    held_del(held[i]);
                }
            break;
        case EV_ARP:
            arp_release();
            all_voices_off();
            D.arp = a;
            arp_i = 0;
            if (D.arp == ARP_OFF) for (i = 0; i < n_held; i++) trig(held[i], 100);
            break;
        case EV_RUN:
            run = a;
            if (a) { step = 15u; step_ph = 0.999f; bar = ~0u; }
            break;
        case EV_DRUM:
            hit(a & 15u, a >> 4, (float)b * (1.0f / 100.0f));
            break;
        case EV_PON: trig(a, b); break;          /* the intro's chords: the synth only, not the keys held */
        case EV_POFF: untrig(a); break;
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
static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j;
    float cut_note, g, fk, peak = 0.0f, vib, bf, bq;
    int midi_clk = sample_ctr - clk_seen < 22050u && clk_seen;

    vib_ph = wrap1(vib_ph + 5.6f * (float)BLK / SR);
    vib = fsin1(vib_ph) * (D.vib + wheel * 0.6f);
    for (j = 0; j < NV; j++) {
        voice_t *w = &vo[j];
        float hz;
        if (!w->stage) continue;
        w->note += (w->target - w->note) * D.kglide;
        if (w->vramp < 1.0f) w->vramp += (float)BLK / (0.45f * SR);
        hz = note_hz(w->note + bend + vib * w->vramp);
        w->inc = clampf(hz / SR, 0.00001f, 0.45f);
        w->idt = 1.0f / w->inc;
        w->pwph = wrap1(w->pwph + 0.7f * (float)BLK / SR + (float)j * 0.0000113f);
    }
    if (fenv_stage > 0.5f) { fenv += (1.0f - fenv) * 0.35f; if (fenv > 0.98f) fenv_stage = 0.0f; }
    else fenv *= 1.0f - D.kfd * (float)BLK > 0.0f ? 1.0f - D.kfd * (float)BLK : 0.0f;
    cut_note = 22.0f + (float)P.cutoff * 1.12f + fenv * (float)P.env * 0.62f;
    g = em1(2.0f * PI * note_hz(clampf(cut_note, 10.0f, 132.0f)) / (2.0f * SR));
    if (g > 0.9f) g = 0.9f;
    fk = D.res;
    /* the bass's filter, a block at a time: its tone and a snappy envelope */
    bs.fenv -= bs.fenv * D.bsnap * (float)BLK;
    if (bs.fenv < 0.0f) bs.fenv = 0.0f;
    bf = note_hz(clampf(30.0f + D.btone * 0.75f + bs.fenv * 34.0f * bs.vel, 20.0f, 120.0f));
    bf = clampf(2.0f * PI * bf / (2.0f * SR), 0.001f, 0.85f);
    bq = 0.55f;

    for (i = 0; i < n; i++) {
        float x = 0.0f, l, r, d, s, b;
        if (!midi_clk) {
            step_ph += D.step_inc;
            if (step_ph >= 1.0f) { step_ph -= 1.0f; on_step(); }
        }
        if (arp_gate && !--arp_gate) arp_release();
        if (bs.gate && !--bs.gate) bs.on = 0;
        for (j = 0; j < NV; j++) {
            voice_t *w = &vo[j];
            float o, dt;
            if (!w->stage) continue;
            switch (w->stage) {
            case 1: w->amp += (1.25f - w->amp) * D.ka; if (w->amp >= 1.0f) { w->amp = 1.0f; w->stage = 2; } break;
            case 2: w->amp += (D.sus - w->amp) * D.kd; if (w->amp - D.sus < 0.001f) w->stage = 3; break;
            case 3: w->amp = D.sus; if (D.sus <= 0.0005f) w->stage = 0; break;
            default: w->amp -= w->amp * D.kr; if (w->amp < 0.0003f) { w->amp = 0.0f; w->stage = 0; } break;
            }
            dt = w->inc;
            w->ph[0] += dt; if (w->ph[0] >= 1.0f) w->ph[0] -= 1.0f;
            switch (D.wave) {
            case W_SQUARE:
            case W_PWM: {
                float pw = D.wave == W_PWM ? 0.5f + 0.36f * fsin1(w->pwph) : 0.5f;
                o = pulse(w->ph[0], dt, w->idt, pw);
                if (D.det > 0.0f) {
                    float d1 = dt * (1.0f + D.det);
                    w->ph[1] += d1; if (w->ph[1] >= 1.0f) w->ph[1] -= 1.0f;
                    o = (o + pulse(w->ph[1], d1, w->idt, pw)) * 0.6f;
                }
                break;
            }
            case W_SUPER: {
                float d1 = dt * (1.0f + D.det), d2 = dt * (1.0f - D.det);
                w->ph[1] += d1; if (w->ph[1] >= 1.0f) w->ph[1] -= 1.0f;
                w->ph[2] += d2; if (w->ph[2] >= 1.0f) w->ph[2] -= 1.0f;
                o = (saw(w->ph[0], dt, w->idt) + saw(w->ph[1], d1, w->idt) + saw(w->ph[2], d2, w->idt)) * 0.45f;
                break;
            }
            default:
                o = saw(w->ph[0], dt, w->idt);
                if (D.det > 0.0f) {
                    float d1 = dt * (1.0f + D.det);
                    w->ph[1] += d1; if (w->ph[1] >= 1.0f) w->ph[1] -= 1.0f;
                    o = (o + saw(w->ph[1], d1, w->idt)) * 0.6f;
                }
                break;
            }
            if (D.sub > 0.0f) {
                w->sub += dt * 0.5f; if (w->sub >= 1.0f) w->sub -= 1.0f;
                o += (w->sub < 0.5f ? D.sub : -D.sub);
            }
            x += o * w->amp * w->vel;
        }
        x *= 0.5f;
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
            ch_lfo = wrap1(ch_lfo + 0.5f / SR);
            lf = ch_lfo < 0.5f ? ch_lfo * 4.0f - 1.0f : 3.0f - ch_lfo * 4.0f;
            dl = 280.0f + 100.0f * lf;
            dr = 280.0f - 100.0f * lf;
            il = (uint32_t)dl; fr = dl - (float)il;
            tl = ch_buf[(ch_w - il) & (CH_N - 1u)] * (1.0f - fr) + ch_buf[(ch_w - il - 1u) & (CH_N - 1u)] * fr;
            ir = (uint32_t)dr; fr = dr - (float)ir;
            tr = ch_buf[(ch_w - ir) & (CH_N - 1u)] * (1.0f - fr) + ch_buf[(ch_w - ir - 1u) & (CH_N - 1u)] * fr;
            ch_w++;
            l += tl * D.chorus;
            r += tr * D.chorus;
        }
        /* the laser goes into the echo too */
        b = 0.0f;
        if (z_amp > 0.0005f) {
            z_ph = wrap1(z_ph + z_hz / SR);
            z_hz *= 0.99978f;
            if (z_hz < 90.0f) z_hz = 90.0f;
            z_amp *= 0.99992f;
            b = fsin1(z_ph) * z_amp * z_g * 0.45f;
            l += b; r += b;
        }
        /* the ping-pong echo, dotted eighths, at half rate */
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
        /* the auto bass: a saw and a square into a snappy low-pass */
        if (bs.amp > 0.0003f) {
            float o, hp;
            uint32_t q;
            if (bs.on) bs.amp += (1.0f - bs.amp) * 0.02f; else bs.amp *= 0.9975f;
            bs.ph += bs.inc; if (bs.ph >= 1.0f) bs.ph -= 1.0f;
            o = saw(bs.ph, bs.inc, 1.0f / bs.inc) * 0.7f + (bs.ph < 0.5f ? 0.35f : -0.35f);
            for (q = 0; q < 2; q++) {
                hp = o - bs.lp - bq * bs.bp;
                bs.bp += bf * hp;
                bs.lp += bf * bs.bp;
            }
            d = sat(bs.lp * 1.3f) * bs.amp * bs.vel * D.bass * chvol;
            l += d; r += d;
        }
        /* the drums */
        if (k_amp > 0.0005f) {
            float hz = 48.0f + 120.0f * k_pe;
            k_ph = wrap1(k_ph + hz / SR);
            k_pe *= 0.9984f;
            k_amp *= 0.99983f;
            d = (fsin1(k_ph) * k_amp + noise() * k_click * 0.3f) * k_g * 0.85f;
            k_click *= 0.95f;
            l += d; r += d;
        }
        if (s_nz > 0.0005f) {                   /* two tones and a gated noise tail */
            float z = noise(), hp;
            s_p1 = wrap1(s_p1 + 185.0f / SR);
            s_p2 = wrap1(s_p2 + 330.0f / SR);
            d = (fsin1(s_p1) + 0.6f * fsin1(s_p2)) * s_tone * 0.45f;
            s_tone *= 0.9992f;
            hp = z - s_lp - 0.7f * s_bp;
            s_bp += 0.32f * hp;
            s_lp += 0.32f * s_bp;
            d += (s_bp * 0.6f + z * 0.25f) * s_nz;
            s_t++;
            s_nz *= s_t < 7500u ? 0.99985f : 0.9965f;
            d *= s_g * 0.55f;
            l += d * 0.9f; r += d;
        }
        if (c_amp > 0.0005f) {
            float z = noise(), hp = z - c_lp - 0.8f * c_bp;
            c_bp += 0.17f * hp;
            c_lp += 0.17f * c_bp;
            c_t++;
            if (c_t == 420u || c_t == 840u) c_burst = 1.0f;
            if (c_t < 1260u) c_burst *= 0.993f; else c_amp *= 0.9997f;
            d = c_bp * (c_t < 1260u ? c_burst : c_amp) * c_g * 0.45f;
            l += d; r += d * 0.85f;
        }
        if (h_amp > 0.0005f) {
            float z = noise(), hp;
            h_lp += (z - h_lp) * 0.45f;
            hp = z - h_lp;
            h_lp2 += (hp - h_lp2) * 0.6f;
            d = h_lp2 * h_amp * h_g * 0.32f;
            h_amp -= h_amp * h_k;
            l += d * 0.75f; r += d;
        }
        if (t_amp > 0.0005f) {                  /* the electronic tom: a sine falling an octave */
            t_ph = wrap1(t_ph + t_hz * (1.0f + t_pe) / SR);
            t_pe *= 0.99985f;
            t_amp *= 0.99987f;
            d = (fsin1(t_ph) + noise() * 0.05f) * t_amp * t_g * 0.6f;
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
    z_amp = dnz(z_amp);
    dc_x = dnz(dc_x);
    dc_y = dnz(dc_y);
    bs.fenv = dnz(bs.fenv);
    bs.amp = dnz(bs.amp);
    k_pe = dnz(k_pe);
    k_click = dnz(k_click);
    s_tone = dnz(s_tone);
    c_burst = dnz(c_burst);
    t_pe = dnz(t_pe);
    vis_beat = dnz(vis_beat);
    vis_bass = dnz(vis_bass);
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o;
    if (derived_rev != patch_rev) {
        derived_rev = patch_rev;
        derive();
        if (D.arp != P.arp && P.arp < N_ARP) { uint32_t i; arp_release(); all_voices_off(); D.arp = P.arp; arp_i = 0; if (D.arp == ARP_OFF) for (i = 0; i < n_held; i++) trig(held[i], 100); }
    }
    events();
    while (pending_steps) { pending_steps--; on_step(); }
    flush_states();
    for (o = 0; o < n; o += BLK) block(out + 2u * o, n - o < BLK ? n - o : BLK);
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x31474947u                   /* "GIG1" */
#define BANK_MAGIC 0x42474947u                  /* "GIGB" */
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
    const char *a = "GIGIQUE ";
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
#define C_GREY HB_RGB(150, 130, 160)
#define C_DIM HB_RGB(50, 20, 60)
#define C_PINK HB_RGB(255, 60, 170)
#define C_GOLD HB_RGB(255, 200, 60)
#define C_CYAN HB_RGB(60, 220, 255)
#define SW(c) ((uint16_t)(((uint32_t)(c) >> 8) | ((uint32_t)(c) << 8)))   /* as blit() takes it */
#define RGBS(r, g, b) SW(HB_RGB(r, g, b))
static const uint16_t BAR_C[4] = {HB_RGB(255, 60, 170), HB_RGB(255, 200, 60), HB_RGB(60, 220, 255), HB_RGB(170, 90, 255)};
static const uint16_t RAINBOW[16] = {
    HB_RGB(255, 40, 90), HB_RGB(255, 90, 40), HB_RGB(255, 160, 30), HB_RGB(255, 220, 40),
    HB_RGB(190, 240, 40), HB_RGB(60, 230, 90), HB_RGB(30, 220, 200), HB_RGB(40, 170, 255),
    HB_RGB(80, 100, 255), HB_RGB(150, 70, 255), HB_RGB(220, 60, 255), HB_RGB(255, 50, 200),
    HB_RGB(255, 40, 90), HB_RGB(255, 120, 40), HB_RGB(255, 200, 40), HB_RGB(120, 240, 60),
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

/* ------------------------------------------------------------------------------------------------ the pictures */
static uint16_t strip[240 * 16];               /* a strip of the screen, drawn here, then blit() */
static uint8_t ang_t[121 * 121];                /* the angle of (dx, dy) in a quadrant, 0 .. 64 */
static void build_angles(void)
{
    uint32_t x, y;
    for (y = 0; y <= 120u; y++)
        for (x = 0; x <= 120u; x++) {
            float a, z, mx = (float)(x > y ? x : y), mn = (float)(x > y ? y : x);
            if (!x && !y) { ang_t[0] = 0; continue; }
            z = mn / mx;
            a = 0.7853982f * z - z * (z - 1.0f) * (0.2447f + 0.0663f * z);   /* atan(z) */
            if (y > x) a = 1.5707963f - a;
            ang_t[y * 121u + x] = (uint8_t)(a * (64.0f / 1.5707963f) + 0.5f);
        }
}
FI uint32_t angle(int32_t dx, int32_t dy)       /* 0..255 around */
{
    uint32_t ax = (uint32_t)(dx < 0 ? -dx : dx), ay = (uint32_t)(dy < 0 ? -dy : dy), q;
    if (ax > 120u || ay > 120u) { ax >>= 1; ay >>= 1; }
    if (ax > 120u) ax = 120u;
    if (ay > 120u) ay = 120u;
    q = ang_t[ay * 121u + ax];
    if (dx >= 0) return dy >= 0 ? q : (256u - q) & 255u;
    return dy >= 0 ? 128u - q : 128u + q;
}
FI float asin01(float u)                        /* asin(u) / (pi / 2), u in [-1, 1] */
{
    float a = u < 0.0f ? -u : u, r;
    if (a > 1.0f) a = 1.0f;
    r = 1.0f - fsqrt(1.0f - a) * (1.5707288f - a * (0.2121144f - a * (0.0742610f - a * 0.0187293f))) * 0.6366198f;
    return u < 0.0f ? -r : r;
}
/* the mirror ball: (dx, dy) from its centre, inside its radius; spin turns it, tw makes its tiles twinkle */
static uint16_t ball_px(float nx, float ny, float spin, uint32_t tw)
{
    float d2 = nx * nx + ny * ny, nz = fsqrt(1.0f - d2), ring, u, lon, lat, tc, tr, fc, fr, light;
    int32_t ic, ir;
    uint32_t h, base;
    if (d2 > 1.0f) d2 = 1.0f;
    ring = fsqrt(1.0f - ny * ny);
    u = ring > 0.02f ? nx / ring : 0.0f;
    lon = asin01(u);
    lat = asin01(ny);
    tc = lon * 5.0f + spin;
    tr = lat * 7.0f + 7.0f;
    ic = ifloor(tc); ir = ifloor(tr);
    fc = tc - (float)ic; fr = tr - (float)ir;
    light = -0.45f * nx - 0.55f * ny + 0.70f * nz;
    light = 0.22f + 0.78f * clampf(light, 0.0f, 1.0f);
    if (fc < 0.1f || fr < 0.12f) return dimc(HB_RGB(70, 60, 90), (uint32_t)(light * 8.0f));
    h = (uint32_t)(ic & 1023) * 73856093u ^ (uint32_t)ir * 19349663u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    if (((h ^ (tw * 2654435761u)) >> 27) == 0u && light > 0.4f) return C_WHITE;   /* a glint */
    base = 120u + (h & 63u);
    switch ((h >> 8) % 7u) {
    case 0: return rgbf((float)base * light * 1.4f, (float)base * light * 0.5f, (float)base * light * 1.2f);
    case 1: return rgbf((float)base * light * 0.5f, (float)base * light * 1.1f, (float)base * light * 1.4f);
    default: return rgbf((float)base * light * 1.05f, (float)base * light * 1.05f, (float)base * light * 1.15f);
    }
}

/* the logo, drawn once into masks: LA DISCO (chrome, slanted) and GIGIQUE (bubble letters) */
enum { MK_NONE, MK_SHADOW, MK_OUTLINE, MK_RING, MK_FILL, MK_HILITE };
#define GA_Y0 78                                /* LA DISCO's mask rows */
#define GA_H 32
#define GA_TOP 5                                /* the letters' top in it */
#define GA_SC 3
#define GA_X0 46
#define GB_Y0 108                               /* GIGIQUE's */
#define GB_H 54
#define GB_TOP 8
#define GB_SC 5
#define GB_X0 17
static uint8_t mask_a[240 * GA_H], mask_b[240 * GB_H];
static uint8_t letter_of[240];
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
static uint16_t chrome_c[GA_H], gigi_c[GB_H];
static void build_logo(void)
{
    uint32_t i, x;
    stamp(mask_a, GA_H, "LA DISCO", GA_X0, GA_TOP, GA_SC, 0.3f, 3, 3, 1, 0.5f, 0.72f, 1.02f);
    stamp(mask_a, GA_H, "LA DISCO", GA_X0, GA_TOP, GA_SC, 0.3f, 0, 0, 0, 0.5f, 0.72f, 1.02f);
    stamp(mask_b, GB_H, "GIGIQUE", GB_X0, GB_TOP, GB_SC, 0.0f, 3, 4, 1, 0.56f, 0.76f, 1.02f);
    stamp(mask_b, GB_H, "GIGIQUE", GB_X0, GB_TOP, GB_SC, 0.0f, 0, 0, 0, 0.56f, 0.76f, 1.02f);
    hilite(mask_a, GA_H);
    hilite(mask_b, GB_H);
    for (x = 0; x < 240u; x++) {
        int32_t k = ((int32_t)x - GB_X0 + 3) / (6 * GB_SC);
        letter_of[x] = (uint8_t)((int32_t)x < GB_X0 - 3 || k > 6 ? 7 : k);
    }
    /* chrome: a sky over a horizon, a sunset under it */
    for (i = 0; i < GA_H; i++) {
        float t = ((float)i - (float)GA_TOP) / (float)(7 * GA_SC);
        if (t < 0.5f) { float q = t * 2.0f; chrome_c[i] = rgbf(255.0f - 200.0f * q, 255.0f - 120.0f * q, 255.0f - 30.0f * q); }
        else if (t < 0.56f) chrome_c[i] = HB_RGB(255, 255, 255);
        else { float q = clampf((t - 0.56f) * 2.3f, 0.0f, 1.0f); chrome_c[i] = rgbf(90.0f + 165.0f * q, 40.0f + 190.0f * q, 20.0f + 120.0f * q); }
    }
    /* GIGIQUE: yellow at the top through orange to hot pink */
    for (i = 0; i < GB_H; i++) {
        float t = clampf(((float)i - (float)GB_TOP) / (float)(7 * GB_SC), 0.0f, 1.0f);
        gigi_c[i] = t < 0.5f ? rgbf(255.0f, 235.0f - 230.0f * t, 60.0f - 40.0f * t)
                             : rgbf(255.0f, 120.0f - 160.0f * (t - 0.5f), 40.0f + 300.0f * (t - 0.5f));
    }
}

/* the intro: a frame at time t (ms) */
#define SPL_LEN 5800u
static uint32_t splash_on, splash_t0, splash_last;
static struct {
    int32_t ball_y, off_a, drop[8], wipe, lit_letter;
    uint32_t fade, flash, rot, tw, floor_q, bulbs, bulb_ph, glint, beat;
    float spin, ball_r, ball_ir;
    int8_t wave[240];
} F;
#define N_STARS 7
static const int16_t STAR_XY[N_STARS][3] = {     /* x, y, phase */
    {40, 22, 0}, {196, 30, 300}, {72, 66, 650}, {170, 70, 900}, {24, 150, 450}, {214, 176, 150}, {118, 6, 800},
};
FI float ease_out(float t) { t = clampf(t, 0.0f, 1.0f); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }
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
    F.fade = t < 400u ? t * 8u / 400u : 8u;
    F.flash = t > SPL_LEN - 500u ? (t - (SPL_LEN - 500u)) * 8u / 500u : 0u;
    if (F.flash > 8u) F.flash = 8u;
    F.ball_r = 30.0f;
    F.ball_ir = 1.0f / F.ball_r;
    F.ball_y = (int32_t)(-40.0f + 84.0f * bounce(((float)t - 200.0f) / 900.0f));
    F.spin = (float)t * 0.0011f;
    F.tw = t / 90u;
    F.rot = (t / 14u) & 255u;
    F.off_a = t < 1100u ? -260 : (int32_t)(-260.0f * (1.0f - ease_out(((float)t - 1100.0f) / 450.0f)));
    for (i = 0; i < 7u; i++) {
        int32_t t0 = 1500 + (int32_t)i * 110;
        F.drop[i] = (int32_t)t < t0 ? -999 : (int32_t)(-120.0f * (1.0f - bounce(((float)t - (float)t0) / 330.0f)));
    }
    F.drop[7] = -999;
    F.wipe = t < 1300u ? 0 : (int32_t)(250.0f * ease_out(((float)t - 1300.0f) / 450.0f));
    F.floor_q = t < 1700u ? 0u : t < 2100u ? (t - 1700u) * 8u / 400u : 8u;
    F.bulbs = t > 2300u;
    F.bulb_ph = t / 110u;
    F.glint = t > 2500u && t < 3100u ? (t - 2500u) * 400u / 600u : t > 3900u && t < 4500u ? (t - 3900u) * 400u / 600u : 9999u;
    F.lit_letter = t > 2600u ? (int32_t)((t / 140u) % 10u) : 99;
    F.beat = t / 250u;
    for (i = 0; i < 240u; i++) F.wave[i] = (int8_t)(2.4f * fsin1(wrap1((float)(i % 70u) * (1.0f / 70.0f) + (float)(t % 1667u) * (1.0f / 1667.0f))));
}
FI uint32_t star_at(int32_t x, int32_t y, uint32_t t, uint32_t i)   /* 0 none, 1 dim, 2 bright */
{
    int32_t sx = STAR_XY[i][0], sy = STAR_XY[i][1], dx = x - sx, dy = y - sy, s;
    uint32_t ph = (t + (uint32_t)STAR_XY[i][2]) % 1100u;
    s = ph < 550u ? (int32_t)(ph * 7u / 550u) : (int32_t)((1100u - ph) * 7u / 550u);
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    if ((dy == 0 && dx <= s) || (dx == 0 && dy <= s)) return dx + dy <= s / 2 + 1 ? 2u : 1u;
    if (dx == dy && dx <= s / 3) return 1u;
    return 0u;
}
FI uint16_t floor_px(int32_t x, int32_t y, uint32_t beat)
{
    int32_t dz = y - 146, fx, fz, col, row;
    uint32_t q, h;
    uint16_t c;
    fz = (int32_t)(1400 * 256 / dz);            /* the depth, 8.8 */
    fx = (x - 120) * fz / 56;                   /* across, 8.8 */
    col = (fx + (64 << 8)) >> 8;                /* tiles a unit wide */
    row = fz >> 8;
    col = col >> 3; row = row >> 2;
    if (((fx + (64 << 8)) & 0x7FF) < 0x0C0 || (fz & 0x3FF) < (0x3FF * 8 / (dz + 8))) return HB_RGB(20, 0, 30);
    h = (uint32_t)(col * 7 + row * 13) & 15u;
    q = ((uint32_t)(col * 3 + row * 5) + beat) % 4u == 0u ? 8u : 2u;
    c = dimc(RAINBOW[h], q);
    return c;
}
static void splash_rows(uint32_t y0, uint32_t rows, uint32_t t)
{
    uint32_t yy, x;
    int32_t bcy = F.ball_y, br = (int32_t)F.ball_r;
    for (yy = 0; yy < rows; yy++) {
        int32_t y = (int32_t)(y0 + yy), dyb = y - bcy, bhw = -1;
        uint16_t *o = strip + yy * 240u;
        uint32_t stars = 0, i;
        if (dyb > -br && dyb < br) {
            float q = F.ball_r * F.ball_r - (float)(dyb * dyb);
            bhw = (int32_t)fsqrt(q);
        }
        for (i = 0; i < N_STARS; i++) { int32_t d = y - STAR_XY[i][1]; if (d >= -7 && d <= 7) stars |= 1u << i; }
        for (x = 0; x < 240u; x++) {
            uint16_t c = 0;
            uint32_t done = 0;
            int32_t xi = (int32_t)x;
            /* the marquee's bulbs */
            if (F.bulbs && (x < 10u || x >= 230u || y < 10 || y >= 230)) {
                int32_t bx, by, k, ddx, ddy;
                if (y < 10 || y >= 230) { bx = 6 + 12 * ((xi - 6 + 6) / 12); by = y < 10 ? 5 : 234; k = y < 10 ? bx / 12 : 60 - bx / 12; }
                else { by = 6 + 12 * ((y - 6 + 6) / 12); bx = x < 10u ? 5 : 234; k = x < 10u ? 80 - by / 12 : 20 + by / 12; }
                ddx = xi - bx; ddy = y - by;
                if (ddx * ddx + ddy * ddy <= 6) {
                    c = ((uint32_t)k + F.bulb_ph) % 3u == 0u ? HB_RGB(255, 245, 150) : HB_RGB(150, 70, 0);
                    if (ddx * ddx + ddy * ddy <= 1 && ((uint32_t)k + F.bulb_ph) % 3u == 0u) c = C_WHITE;
                    done = 1;
                }
            }
            /* GIGIQUE */
            if (!done && y >= GB_Y0 - 130 && y < GB_Y0 + GB_H) {
                uint32_t li = letter_of[x];
                if (li < 7u && F.drop[li] > -999) {
                    int32_t my = y - GB_Y0 - F.drop[li];
                    if (my >= 0 && my < GB_H) {
                        uint32_t m = mask_b[my * 240 + xi];
                        if (m) {
                            done = 1;
                            switch (m) {
                            case MK_SHADOW: c = HB_RGB(30, 0, 40); break;
                            case MK_OUTLINE: c = HB_RGB(45, 0, 70); break;
                            case MK_RING: c = HB_RGB(255, 245, 215); break;
                            case MK_HILITE: c = C_WHITE; break;
                            default:
                                c = gigi_c[my];
                                if ((int32_t)li == F.lit_letter) c = whiten(c, 5);
                                break;
                            }
                        }
                    }
                }
            }
            /* LA DISCO */
            if (!done && y >= GA_Y0 && y < GA_Y0 + GA_H) {
                int32_t mx = xi - F.off_a;
                if (mx >= 0 && mx < 240) {
                    uint32_t m = mask_a[(y - GA_Y0) * 240 + mx];
                    if (m) {
                        done = 1;
                        switch (m) {
                        case MK_SHADOW: c = HB_RGB(20, 0, 30); break;
                        case MK_OUTLINE: c = HB_RGB(30, 10, 50); break;
                        case MK_RING: c = HB_RGB(255, 205, 80); break;
                        case MK_HILITE: c = C_WHITE; break;
                        default: {
                            int32_t g = mx + (y - GA_Y0) - (int32_t)F.glint;
                            c = chrome_c[y - GA_Y0];
                            if (g > -40 && g < -30) c = whiten(c, 7);
                            break;
                        }
                        }
                    }
                }
            }
            /* the ball and its string */
            if (!done && bhw >= 0 && xi >= 120 - bhw && xi <= 120 + bhw) {
                c = ball_px((float)(xi - 120) * F.ball_ir, (float)dyb * F.ball_ir, F.spin, F.tw);
                done = 1;
            }
            if (!done && (x == 120u || x == 121u) && y < bcy - br + 1) { c = x == 120u ? HB_RGB(200, 200, 210) : HB_RGB(90, 90, 100); done = 1; }
            /* the stars */
            if (!done && stars)
                for (i = 0; i < N_STARS; i++)
                    if (stars >> i & 1u) {
                        uint32_t s = star_at(xi, y, t, i);
                        if (s) { c = s == 2u ? C_WHITE : HB_RGB(255, 200, 255); done = 1; break; }
                    }
            /* the rainbow under GIGIQUE */
            if (!done && y >= 110 && y < 160 && xi < F.wipe) {
                int32_t sy = y - 110 + F.wave[x];
                if (sy >= 0 && sy < 48 && sy % 8 < 6) {
                    static const uint16_t ST[6] = {HB_RGB(255, 225, 50), HB_RGB(255, 160, 30), HB_RGB(250, 95, 40),
                                                   HB_RGB(230, 40, 70), HB_RGB(190, 30, 130), HB_RGB(120, 40, 170)};
                    c = ST[sy / 8];
                    done = 1;
                }
            }
            /* the dance floor */
            if (!done && y >= 162) {
                if (F.floor_q) { c = floor_px(xi, y, F.beat); if (F.floor_q < 8u) c = dimc(c, F.floor_q); }
                else c = HB_RGB(10, 0, 18);
                done = 1;
            }
            /* the rays */
            if (!done) {
                uint32_t a = angle(xi - 120, y - (bcy > 0 ? bcy : 0));
                c = ((a + F.rot) * 12u >> 8) & 1u ? HB_RGB(95, 10, 120) : HB_RGB(45, 0, 75);
            }
            if (F.fade < 8u) c = dimc(c, F.fade);
            if (F.flash) c = whiten(c, F.flash);
            o[x] = SW(c);
        }
    }
}
static void draw_splash(uint32_t t)
{
    uint32_t y;
    splash_params(t);
    for (y = 0; y < 240u; y += 16u) {
        splash_rows(y, 16u, t);
        H->blit(0, (int32_t)y, 240, 16, strip);
    }
}
/* what the intro plays as it goes: the ball lands with a laser, the letters on the toms, then the band */
static const uint8_t J1[4] = {65, 69, 72, 76}, J2[4] = {64, 67, 71, 74}, J3[4] = {57, 64, 67, 72};   /* Fmaj7 Em7 Am */
static void splash_sounds(uint32_t from, uint32_t to)
{
    uint32_t i;
#define CUE(ms) (from < (ms) && to >= (ms))
    if (CUE(950u)) push(EV_DRUM, DRM_LASER, 55);
    for (i = 0; i < 7u; i++) if (CUE(1500u + i * 110u + 200u)) push(EV_DRUM, DRM_TOM | i << 4, 45);
    if (CUE(2450u)) { push(EV_DRUM, DRM_KICK, 70); push(EV_DRUM, DRM_CLAP, 60); push(EV_DRUM, DRM_OH, 60); }
    if (CUE(2450u)) for (i = 0; i < 4u; i++) push(EV_PON, (uint32_t)J1[i], 90);
    if (CUE(2800u)) for (i = 0; i < 4u; i++) push(EV_POFF, (uint32_t)J1[i], 0);
    if (CUE(3050u)) for (i = 0; i < 4u; i++) push(EV_PON, (uint32_t)J2[i], 80);
    if (CUE(3350u)) for (i = 0; i < 4u; i++) push(EV_POFF, (uint32_t)J2[i], 0);
    if (CUE(3600u)) for (i = 0; i < 4u; i++) push(EV_PON, (uint32_t)J3[i], 90);
    if (CUE(4700u)) for (i = 0; i < 4u; i++) push(EV_POFF, (uint32_t)J3[i], 0);
    if (CUE(SPL_LEN - 500u)) push(EV_DRUM, DRM_LASER, 40);
#undef CUE
}

/* the stage over the panel: the ball over its rays, the voices as rainbow bars, the name going by */
#define ST_Y 24
#define ST_H 96
static float eq[14];
static uint32_t eq_h[14];
static const char *stage_msg;
static uint32_t stage_len, stage_off;
static void stage_rows(uint32_t y0, uint32_t rows, uint32_t now, float spin, uint32_t rot, uint32_t tw, uint32_t show)
{
    uint32_t yy, x;
    const float r = 38.0f, ir = 1.0f / 38.0f;
    uint32_t beat = (uint32_t)(vis_beat * 6.0f);
    for (yy = 0; yy < rows; yy++) {
        int32_t y = (int32_t)(y0 + yy), dyb = y - 48, bhw = -1;
        uint16_t *o = strip + yy * 240u;
        if (dyb > -38 && dyb < 38) bhw = (int32_t)fsqrt(r * r - (float)(dyb * dyb));
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint16_t c;
            if (bhw >= 0 && xi >= 50 - bhw && xi <= 50 + bhw) c = ball_px((float)(xi - 50) * ir, (float)dyb * ir, spin, tw);
            else if (show && xi >= 96 && y >= 34 && y < 34 + 28) {
                /* the name, big, going by */
                int32_t col = (xi - 96 + (int32_t)stage_off) / 4, row = (y - 34) / 4, ch = col / 6;
                uint32_t on = 0;
                if (col >= 0 && ch < (int32_t)stage_len && col % 6 < 5) on = glyph(stage_msg[ch])[col % 6] >> row & 1u;
                c = on ? (((y - 34) & 3) == 3 || ((xi - 96 + (int32_t)stage_off) & 3) == 3 ? HB_RGB(120, 30, 90) : RAINBOW[(ch + now / 150u) & 15u])
                       : (((angle(xi - 50, dyb) + rot) * 12u >> 8) & 1u ? HB_RGB(60, 6, 80) : HB_RGB(30, 0, 50));
            } else if (!show && xi >= 98 && xi < 238 && ((xi - 98) % 10) < 8) {
                uint32_t k = (uint32_t)(xi - 98) / 10u, seg = (uint32_t)(ST_H - 4 - y) / 6u, in = (uint32_t)(ST_H - 4 - y) % 6u;
                if (y < ST_H - 4 && seg < eq_h[k] && in < 4u) c = RAINBOW[(k + seg) & 15u];
                else if (y < ST_H - 4 && in < 4u && seg < 14u) c = HB_RGB(40, 10, 55);
                else c = (((angle(xi - 50, dyb) + rot) * 12u >> 8) & 1u) ? HB_RGB(60, 6, 80) : HB_RGB(30, 0, 50);
            } else {
                uint32_t a = angle(xi - 50, dyb);
                c = ((a + rot) * 12u >> 8) & 1u ? HB_RGB(70 + beat * 12u, 8, 95 + beat * 8u) : HB_RGB(30, 0, 50);
            }
            o[x] = SW(c);
        }
    }
}
static void draw_stage(void)
{
    uint32_t now = H->ms(), j, y, show;
    static char msg[40];
    float spin = (float)now * 0.0008f;
    uint32_t rot = (now / 30u) & 255u, tw = now / 110u;
    for (j = 0; j < 14u; j++) eq[j] *= 0.75f;
    for (j = 0; j < NV; j++) {
        float a = vis_amp[j], h;
        int32_t col;
        if (a <= 0.01f) continue;
        col = ((int32_t)vis_note[j] - 40) * 14 / 48;
        if (col < 0) col = 0;
        if (col > 13) col = 13;
        h = clampf(a * 12.0f * (0.6f + 1.4f * vis_peak), 0.0f, 13.0f);
        if (eq[col] < h) eq[col] = h;
        if (col > 0 && eq[col - 1] < h * 0.55f) eq[col - 1] = h * 0.55f;
        if (col < 13 && eq[col + 1] < h * 0.55f) eq[col + 1] = h * 0.55f;
    }
    if (vis_bass > 0.05f && eq[0] < vis_bass * 10.0f) eq[0] = vis_bass * 10.0f;
    if (vis_beat > 0.05f) for (j = 0; j < 14u; j++) if (eq[j] < vis_beat * 3.0f) eq[j] = vis_beat * 3.0f;
    for (j = 0; j < 14u; j++) eq_h[j] = (uint32_t)eq[j];
    show = now - t_name < 3600u;
    if (show) {
        char *d = msg;
        const char *a = "LA DISCO GIGIQUE * ";
        while (*a) *d++ = *a++;
        a = P.name;
        while (*a) *d++ = *a++;
        *d++ = ' '; *d++ = ' '; *d = 0;
        stage_msg = msg;
        stage_len = (uint32_t)(d - msg);
        stage_off = ((now - t_name) / 12u) % (stage_len * 24u + 140u);
        stage_off = stage_off < 140u ? 0u : stage_off - 140u;
    }
    for (y = 0; y < ST_H; y += 16u) {
        stage_rows(y, 16u, now, spin, rot, tw, show);
        H->blit(0, ST_Y + (int32_t)y, 240, 16, strip);
    }
}

/* ------------------------------------------------------------------------------------------------ the panel's text */
typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const WAVE_N[] = {"SAW", "SQUARE", "PWM", "SUPER"};
static const char *const LINE_N[] = {"OCTAVE", "GALLOP", "ROLL", "OFFBEAT", "WALK", "SEQUENZA"};
static const char *const ARP_N[] = {"OFF", "UP", "DOWN", "OCTAVE", "STAB"};
static const char *const DRUM_N[] = {"OFF", "DISCO", "ITALO", "HI-NRG", "SIMMONS", "LENTO"};
#define F_(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"WAVE", F_(wave), 0, 3, WAVE_N}, {"DETUNE", F_(detune), 0, 100, 0}, {"OCTAVE", F_(sub), 0, 100, 0}, {"GLIDE", F_(glide), 0, 100, 0}},
    {{"CUTOFF", F_(cutoff), 0, 100, 0}, {"RESO", F_(reso), 0, 100, 0}, {"ENV", F_(env), 0, 100, 0}, {"DECAY", F_(fdecay), 0, 100, 0}},
    {{"ATTACK", F_(attack), 0, 100, 0}, {"DECAY", F_(decay), 0, 100, 0}, {"SUSTAIN", F_(sustain), 0, 100, 0}, {"RELEASE", F_(release), 0, 100, 0}},
    {{"BASS", F_(bass), 0, 100, 0}, {"LINE", F_(line), 0, N_LINE - 1, LINE_N}, {"TONE", F_(tone), 0, 100, 0}, {"SNAP", F_(snap), 0, 100, 0}},
    {{"CHORUS", F_(chorus), 0, 100, 0}, {"ECHO", F_(echo), 0, 100, 0}, {"FEEDBK", F_(feedbk), 0, 100, 0}, {"VIBRATO", F_(vibrato), 0, 100, 0}},
    {{"ARP", F_(arp), 0, N_ARP - 1, ARP_N}, {"TEMPO", F_(tempo), 60, 180, 0}, {"DRUMS", F_(drums), 0, N_DRUMS - 1, DRUM_N}, {"KIT", F_(kit), 0, 100, 0}},
};
#undef F_
static const char *const PAGE_N[N_PAGES] = {"OSC", "FILTER", "AMP", "AUTO BASS", "FX", "BEAT"};
static const char *const HINT_N[N_PAGES] = {"GLIDE 0 = POLY", "ALGO = CUTOFF", "EDIT GLO ENV LFO FX SEQ", "HOLD A CHORD",
                                            "SCL = LASER", "PLAY DRUMS  REC HOLD"};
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
    if (q->off == __builtin_offsetof(patch_t, glide) && !v) { put_s(d, "POLY"); return; }
    if (q->off == __builtin_offsetof(patch_t, bass) && !v) { put_s(d, "OFF"); return; }
    put_u(d, v);
}
static uint32_t drawn_page = ~0u, drawn_vals[4], drawn_info = ~0u, drawn_step = ~0u, drawn_head = ~0u, t_frame, need_full;
static void draw_head(void)
{
    char t[24], *p;
    H->fill(0, 0, 240, 23, C_BLACK);
    H->text(4, 3, 100, 0, "GIGIQUE", C_PINK, 0);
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
        uint16_t c = RAINBOW[i];
        uint32_t q = on ? (i == s ? 8u : (i & 3u) == 0u ? 3u : 2u) : 1u;
        H->fill((int32_t)i * 15, 123, 14, 14, dimc(c, q));
        if (on && i == s) H->fill((int32_t)i * 15 + 3, 126, 8, 8, C_WHITE);
    }
}
static void draw_info(void)
{
    char t[16], *p;
    H->fill(0, 140, 240, 20, C_BLACK);
    p = put_u(t, P.tempo);
    put_s(p, " BPM");
    H->text(4, 141, 76, 0, t, run ? C_GOLD : C_GREY, 0);
    H->text(80, 141, 90, 0, DRUM_N[P.drums < N_DRUMS ? P.drums : 0], P.drums ? C_CYAN : C_GREY, 1);
    H->text(170, 141, 66, 0, hold ? "HOLD" : run ? "PLAY" : "", hold ? C_PINK : C_GOLD, 2);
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
                                   (b == HB_BTN_ARP && P.arp) || (b == HB_BTN_SEL && vis_beat > 0.3f);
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
    info = P.tempo | (uint32_t)P.drums << 8 | run << 12 | hold << 13;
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
        case HB_BTN_ARP: P.arp = (uint8_t)((P.arp + 1u) % N_ARP); break;
        case HB_BTN_SEL: push(EV_DRUM, DRM_LASER, 70); return;
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "gigique: saved" : "gigique: save failed");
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
            int32_t v = (int32_t)P.cutoff + arg;
            P.cutoff = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_FILTER;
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
    build_angles();
    build_logo();
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) bank.p[i] = PRESETS[i];
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.preset = 0;
        set.oct = 2;
        set.page = PG_BASS;
        set.p = PRESETS[0];
    }
    for (i = 0; i < N_USER; i++) patch_fix(&bank.p[i]);
    patch_fix(&set.p);
    if (set.page >= N_PAGES) set.page = PG_BASS;
    if (set.oct > 4u) set.oct = 2;
    if (set.preset >= N_PRESETS + N_USER) set.preset = 0;
    P = set.p;
    P.name[12] = 0;
    if (P.arp >= N_ARP) P.arp = 0;
    D.mono = P.glide > 0u;
    D.arp = P.arp;
    derive();
    derived_rev = patch_rev;
    run = 0; hold = latch = ped = 0; n_held = 0; n_phys = 0; dirty = 0;
    splash_on = 1;
    splash_t0 = H->ms();
    splash_last = 0;
    t_name = H->ms();
    show_name();
    H->log("gigique: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); run = 0; }

HB_DESC = {HB_ABI, "LA DISCO GIGIQUE", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK, midi};
