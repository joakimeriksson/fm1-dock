/* SPDX-License-Identifier: GPL-3.0-only */
/* ROBOTIQUE: a French-touch robot synth for fm1-dock, made for Emuwave.
 *
 * The sound of late-90s Paris filter house and its robots, from the gear those records were made with: a six-voice
 * Juno-style synth (saw, square, PWM, a detuned supersaw, a sub) into one resonant low-pass over the whole of it (the
 * filter sweep on the loop), a talk box (three formant filters sweeping U O A E I, by hand, per note, from an LFO or
 * on the steps), drive, a slow phaser, a Juno-style stereo chorus and the side-chain pump; an arpeggiator (UP, the
 * disco OCTAVE bass, a 16th-note SEQ line, chord STABs) and a 909-style beat (kick, hats, clap) that drives the pump.
 *
 * The panel (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list):
 *   Keys          play; OCT- / OCT+ the octave
 *   EDIT OSC      WAVE (SAW SQUARE PWM SUPER), DETUNE, SUB, GLIDE (0: poly, more: mono legato with glide)
 *   GLO FILTER    CUTOFF, RESO, ENV, DECAY                ALGORITHM turns CUTOFF on any page
 *   ENV AMP       ATTACK, DECAY, SUSTAIN, RELEASE
 *   LFO TALK      TALK (the talk box's mix), VOWEL, MOVE (HAND ENV LFO STEP), RATE    SELECT turns VOWEL
 *   FX            PHASER, CHORUS, DRIVE, PUMP
 *   SEQ BEAT      ARP (OFF UP OCTAVE SEQ STAB), TEMPO, KICK, PERC
 *   PLAY          the beat runs or stops (and with it the pump); ARP: the next arpeggio; REC: HOLD (latch)
 *   PRESETS       thirteen sounds, then USER 1-4; SAVE: the sound into a USER slot
 * MIDI: notes, the pitch wheel, CC 1 the vowel (the mod wheel opens the robot's mouth), CC 74 cutoff, CC 71 reso,
 * CC 64 hold, CC 7 volume, PC the sound; start / continue / stop and the clock (F8) run the beat in time.
 *
 * The screen is all ours: a robot's helmet whose LED visor talks (the mouth follows the vowel), shows the voices as
 * bars or scrolls the sound's name; a disco floor lights up with the steps.
 *
 * Floats (single precision, the FPU's), no double, no libm: the few curves it needs are below. */
#include <stdint.h>
#include "hb_module.h"

#define SR 44100.0f
#define NV 6
#define BLK 16
#define PI 3.14159265f
#define FI static inline __attribute__((always_inline))

/* ------------------------------------------------------------------------------------------------ the patch */
enum { W_SAW, W_SQUARE, W_PWM, W_SUPER };
enum { MV_HAND, MV_ENV, MV_LFO, MV_STEP };
enum { ARP_OFF, ARP_UP, ARP_OCT, ARP_SEQ, ARP_STAB, N_ARP };
typedef struct {
    uint8_t wave, detune, sub, glide;
    uint8_t cutoff, reso, env, fdecay;
    uint8_t attack, decay, sustain, release;
    uint8_t talk, vowel, move, rate;
    uint8_t phaser, chorus, drive, pump;
    uint8_t arp, tempo, kick, perc;
    char name[13];
} patch_t;
#define N_FIELDS 24
#define N_PRESETS 13
#define N_USER 4
static const patch_t PRESETS[N_PRESETS] = {
    /*  wave      det sub gli  cut res env dec  atk dec sus rel  tlk vow move     rate  pha cho drv pmp  arp      bpm kck prc */
    {W_SUPER,  40, 30, 0,  38, 55, 25, 35,  0, 40, 80, 25,  0, 50, MV_HAND, 30,  35, 60, 15, 70, ARP_STAB, 124, 85, 55, "FILTER DISCO"},
    {W_SAW,    15, 20, 18, 75, 15, 10, 40,  2, 50, 90, 20,  100, 62, MV_ENV, 45,  0, 35, 10, 0,  ARP_OFF,  110, 0, 0,   "ROBOT VOX"},
    {W_PWM,    20, 0,  25, 65, 30, 20, 40,  4, 50, 85, 25,  85, 50, MV_LFO,  35,  0, 40, 35, 0,  ARP_OFF,  112, 0, 0,   "TALK SOLO"},
    {W_SAW,    0,  0,  12, 46, 82, 70, 30,  0, 60, 70, 10,  0, 50, MV_HAND, 30,  0, 0, 55, 0,   ARP_OFF,  126, 0, 0,   "ACID FUNK"},
    {W_SAW,    10, 50, 0,  45, 35, 35, 25,  0, 45, 60, 10,  0, 50, MV_HAND, 30,  20, 30, 10, 45, ARP_OCT,  118, 80, 45, "OCTAVE DISCO"},
    {W_SAW,    8,  40, 0,  42, 50, 45, 22,  0, 40, 50, 8,   0, 50, MV_HAND, 30,  0, 25, 15, 30,  ARP_SEQ,  120, 75, 30, "SEQUENCE 77"},
    {W_SQUARE, 12, 0,  20, 70, 20, 15, 50,  3, 60, 85, 30,  0, 50, MV_HAND, 30,  0, 55, 10, 0,   ARP_OFF,  100, 0, 0,   "DIGI SOLO"},
    {W_SUPER,  35, 20, 0,  45, 25, 45, 45,  12, 55, 75, 30, 0, 50, MV_HAND, 30,  0, 70, 10, 0,   ARP_OFF,  120, 0, 0,   "HELMET BRASS"},
    {W_SAW,    25, 15, 0,  58, 20, 15, 50,  3, 60, 80, 45,  0, 50, MV_HAND, 30,  90, 40, 0, 20,  ARP_OFF,  118, 0, 0,   "PHASE CHORDS"},
    {W_SQUARE, 15, 35, 0,  68, 25, 25, 30,  0, 50, 80, 12,  0, 50, MV_HAND, 30,  0, 10, 95, 0,   ARP_OFF,  112, 0, 0,   "CRUNCH RIFF"},
    {W_PWM,    30, 0,  0,  55, 10, 10, 50,  40, 60, 85, 60, 0, 50, MV_HAND, 30,  25, 100, 0, 0,  ARP_OFF,  110, 0, 0,   "STRINGS 79"},
    {W_SUPER,  40, 35, 0,  40, 60, 40, 40,  0, 50, 80, 30,  55, 40, MV_STEP, 50, 45, 60, 20, 65, ARP_UP,   126, 85, 60, "PYRAMID"},
    {W_SUPER,  38, 30, 0,  34, 60, 20, 40,  0, 45, 85, 30,  70, 40, MV_LFO,  22,  30, 55, 20, 85, ARP_STAB, 123, 90, 50, "LA BOUCHE"},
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
    float x = t < 0.25f ? t * 4.0f : t < 0.75f ? 2.0f - t * 4.0f : t * 4.0f - 4.0f;   /* a triangle, 1 at t = 0.25 */
    return x * (1.5f - 0.5f * x * x);                                                /* bent towards a sine */
}
FI float wrap1(float t) { return t >= 1.0f ? t - 1.0f : t; }
FI float em1(float x)                          /* 1 - e^-x. By its series when x is small: fexp2 is 0.08 % off just under 0,
                                                 * which made every time over 30 ms come out as 30 ms */
{
    if (x < 0.1f) return x * (1.0f - x * (0.5f - x * 0.1666667f));
    return 1.0f - fexp2(-1.442695f * x);
}
FI float k_of_s(float sec)                      /* a one-pole's coefficient for a time constant in seconds */
{
    if (sec < 0.0001f) return 1.0f;
    return em1(1.0f / (sec * SR));
}
FI float time_of(uint32_t p) { return 0.001f * fexp2((float)p * 0.1329f); }   /* 0..100: 1 ms .. 10 s */
static uint32_t seed = 22222u;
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
    float inc, idt, pwph;
    float amp, vel;
    uint8_t stage, key;
    uint32_t age;
} voice_t;
static voice_t vo[NV];
static uint32_t age_ctr;

static patch_t P;                               /* the sound playing (the main loop edits it, render reads it) */
static volatile uint32_t patch_rev, derived_rev = ~0u;
/* what render derives from the patch */
static struct {
    float ka, kd, kr, sus, kfd, kglide, det, sub, res, talk, drive, drive_n, phaser, chorus, pump, step_inc, kick, perc;
    float vowel, ktalk_lfo, ktalk_env;
    uint32_t wave, mono, move, arp;
} D;

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_RUN, EV_HOLD, EV_ARP, EV_KICK };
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

/* the keys held (sorted, for the arpeggio), the ones physically down, the mono stack */
static uint8_t held[128], n_held, mono_st[128], n_mono;
static uint32_t phys[4], n_phys, hold, latch, ped;          /* hold: REC's latch or the sustain pedal */
/* the clock and the beat */
static volatile uint32_t run, step = 15u;
static float step_ph;
static uint32_t clk_cnt, clk_seen, pending_steps, sample_ctr;
static uint32_t arp_i, arp_gate, arp_notes[8], n_arp_notes;
/* the global filter, its envelope, the talk box */
static float f1, f2, f3, f4, fenv, fenv_stage;
static float tk_lp[3], tk_bp[3], tk_env, tk_vow, tk_lfo, tk_step_target;
static float bend, wheel, chvol = 1.0f, cut_live;
/* the effects */
static float ph_x[2][4], ph_y[2][4], ph_fb[2], ph_lfo;
#define CH_N 2048
static float ch_buf[CH_N];
static uint32_t ch_w;
static float ch_lfo;
/* the beat */
static float k_ph, k_pe, k_amp, k_click, h_amp, h_k, h_lp, h_lp2, c_amp, c_burst, c_lp, c_bp;
static uint32_t c_t;
static float pump_g = 1.0f, dc_x, dc_y;

/* what the screen shows, from render */
static volatile float vis_amp[NV], vis_peak, vis_beat, vis_vowel;
static volatile uint8_t vis_note[NV];
static volatile uint32_t vis_step;

/* ------------------------------------------------------------------------------------------------ the voices */
static void derive(void)
{
    const patch_t *p = &P;
    float a = time_of(p->attack) * 0.35f, d = time_of(p->decay) * 0.5f, r = time_of(p->release) * 0.5f;
    uint32_t mono = p->glide > 0u;
    D.ka = k_of_s(a);
    D.kd = k_of_s(d);
    D.kr = k_of_s(r);
    D.sus = (float)p->sustain * 0.01f;
    D.kfd = k_of_s(time_of(p->fdecay) * 0.3f);
    D.kglide = mono ? em1((float)BLK / (0.004f * fexp2((float)p->glide * 0.075f) * SR)) : 1.0f;
    D.det = (float)p->detune * (p->wave == W_SUPER ? 0.00025f : 0.00012f);
    D.sub = (float)p->sub * 0.007f;
    D.res = (float)p->reso * 0.039f;                    /* 0 .. 3.9 */
    D.talk = (float)p->talk * 0.01f;
    D.drive = 1.0f + (float)p->drive * 0.09f;
    D.drive_n = 1.0f / sat(D.drive * 0.5f) * 0.5f;      /* the same loudness at a half-scale input */
    D.phaser = (float)p->phaser * 0.01f;
    D.chorus = (float)p->chorus * 0.0075f;
    D.pump = (float)p->pump * 0.0085f;
    D.step_inc = (float)(p->tempo < 40u ? 40u : p->tempo) * 4.0f / 60.0f / SR;
    D.kick = (float)p->kick * 0.01f;
    D.perc = (float)p->perc * 0.01f;
    D.vowel = (float)p->vowel * 0.04f;
    D.ktalk_lfo = 0.05f * fexp2((float)p->rate * 0.075f) / SR * (float)BLK;   /* 0.05 .. 9 Hz, a block's step */
    D.ktalk_env = clampf(k_of_s(0.012f + (float)p->rate * 0.0035f) * (float)BLK, 0.0f, 1.0f);
    D.move = p->move;
    D.wave = p->wave;
    if (mono != D.mono) {                       /* poly <-> mono: start clean */
        uint32_t i;
        for (i = 0; i < NV; i++) if (vo[i].stage) vo[i].stage = 4;
        n_mono = 0;
    }
    D.mono = mono;
}
static void trig_env(void) { fenv_stage = 1.0f; tk_env = 0.0f; }
static void v_start(voice_t *v, uint32_t note, uint32_t vel, uint32_t legato)
{
    v->key = (uint8_t)note;
    v->target = (float)note;
    if (!legato) {
        if (!v->stage || !D.mono) v->note = (float)note;
        v->vel = 0.35f + 0.65f * (float)vel * (1.0f / 127.0f);
        v->age = ++age_ctr;
        v->stage = 1;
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
    static const uint8_t STAB_STEPS[16] = {1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0};
    static const int8_t SEQ[4] = {0, 12, 7, 12};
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
    case ARP_OCT:
        arp_play(held[(arp_i >> 1) % n] + ((arp_i & 1u) ? 12u : 0u), (arp_i & 1u) ? 90 : 120);
        arp_i++;
        arp_gate = (uint32_t)(step_s * 0.45f);
        break;
    case ARP_SEQ:
        arp_play((uint32_t)((int32_t)held[(arp_i >> 2) % n] + SEQ[arp_i & 3u]), (arp_i & 3u) ? 95 : 120);
        arp_i++;
        arp_gate = (uint32_t)(step_s * 0.5f);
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
    static const uint8_t VOW_STEPS[16] = {2, 0, 3, 1, 2, 4, 1, 0, 2, 3, 0, 4, 1, 2, 4, 3};
    step = s;
    vis_step = s;
    if (run) {
        if ((s & 3u) == 0u) { k_ph = 0.0f; k_pe = 1.0f; k_amp = 1.0f; k_click = 1.0f; vis_beat = 1.0f; }
        if ((s & 3u) == 2u) { h_amp = 0.7f; h_k = k_of_s(0.07f); }
        else if (s & 1u) { h_amp = 0.35f; h_k = k_of_s(0.018f); }
        if (s == 4u || s == 12u) { c_amp = 1.0f; c_burst = 1.0f; c_t = 0; }
    }
    tk_step_target = (float)VOW_STEPS[s];
    if (D.arp != ARP_OFF) arp_step(s);
}
static void events(void)
{
    while (evr != evw) {
        uint32_t k = evq[evr & 63u].k, a = evq[evr & 63u].a, b = evq[evr & 63u].b, i;
        evr++;
        switch (k) {
        case EV_ON:
            if (hold && !ped && !n_phys) {             /* a new chord over the latched one */
                if (D.arp == ARP_OFF) for (i = 0; i < n_held; i++) untrig(held[i]);
                n_held = 0;
            }
            if (!phys_has(a)) { phys[a >> 5] |= 1u << (a & 31u); n_phys++; }
            if (D.arp != ARP_OFF && !n_held && !run && !pending_steps) { step = 15u; step_ph = 0.999f; arp_i = 0; }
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
            if (a) { step = 15u; step_ph = 0.999f; }
            break;
        case EV_KICK:                           /* the opening's last hit */
            k_ph = 0.0f; k_pe = 1.0f; k_amp = 1.0f; k_click = 1.0f; vis_beat = 1.0f;
            break;
        case EV_ALLOFF:
            all_voices_off();
            n_held = 0;
            phys[0] = phys[1] = phys[2] = phys[3] = 0;
            n_phys = 0;
            break;
        default: break;
        }
    }
}

/* ------------------------------------------------------------------------------------------------ render */
static const float FORMANTS[5][3] = {           /* Hz: U O A E I, dark to bright */
    {300.0f, 870.0f, 2240.0f}, {570.0f, 840.0f, 2410.0f}, {730.0f, 1090.0f, 2440.0f},
    {530.0f, 1840.0f, 2480.0f}, {270.0f, 2290.0f, 3010.0f},
};
static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j;
    float cut_note, g, fk, tf[3], v, a_ph[2], peak = 0.0f, pg0, pg1, dpg;
    int midi_clk = sample_ctr - clk_seen < 22050u && clk_seen;

    /* the voices' pitch, a block at a time */
    for (j = 0; j < NV; j++) {
        voice_t *w = &vo[j];
        float hz;
        if (!w->stage) continue;
        w->note += (w->target - w->note) * D.kglide;
        hz = note_hz(w->note + bend);
        w->inc = clampf(hz / SR, 0.00001f, 0.45f);
        w->idt = 1.0f / w->inc;
        w->pwph = wrap1(w->pwph + 0.8f * (float)BLK / SR + (float)j * 0.0000113f);
    }
    /* the filter: the cutoff, its envelope, the resonance */
    if (fenv_stage > 0.5f) { fenv += (1.0f - fenv) * 0.35f; if (fenv > 0.98f) fenv_stage = 0.0f; }
    else fenv *= 1.0f - D.kfd * (float)BLK > 0.0f ? 1.0f - D.kfd * (float)BLK : 0.0f;
    cut_note = 22.0f + (float)P.cutoff * 1.12f + fenv * (float)P.env * 0.62f;
    cut_live = cut_note;
    g = em1(2.0f * PI * note_hz(clampf(cut_note, 10.0f, 132.0f)) / (2.0f * SR));
    if (g > 0.9f) g = 0.9f;
    fk = D.res;
    /* the talk box: where the mouth is */
    switch (D.move) {
    case MV_ENV:
        tk_env += (1.0f - tk_env) * D.ktalk_env;
        v = D.vowel * clampf(tk_env * 2.2f, 0.0f, 1.0f) * (1.0f - 0.35f * clampf(tk_env * 1.2f - 0.4f, 0.0f, 1.0f));
        break;
    case MV_LFO:
        tk_lfo = wrap1(tk_lfo + D.ktalk_lfo);
        v = D.vowel + 1.6f * fsin1(tk_lfo);
        break;
    case MV_STEP:
        v = tk_step_target * (0.4f + 0.6f * D.vowel * 0.25f);
        break;
    default: v = D.vowel; break;
    }
    v = clampf(v + wheel * 4.0f, 0.0f, 4.0f);
    tk_vow += (v - tk_vow) * (D.move == MV_STEP ? 0.25f : 0.5f);
    vis_vowel = tk_vow;
    {
        uint32_t lo = (uint32_t)tk_vow;
        float fr;
        if (lo > 3u) lo = 3u;
        fr = tk_vow - (float)lo;
        for (j = 0; j < 3; j++) {
            float hz = FORMANTS[lo][j] + (FORMANTS[lo + 1u][j] - FORMANTS[lo][j]) * fr, w = PI * hz / (2.0f * SR);
            tf[j] = 2.0f * (w - w * w * w * (1.0f / 6.0f));
        }
    }
    /* the phaser's sweep, both sides a quarter turn apart */
    ph_lfo = wrap1(ph_lfo + 0.23f * (float)BLK / SR);
    for (j = 0; j < 2; j++) {
        float lf = fsin1(wrap1(ph_lfo + (float)j * 0.25f)) * 0.5f + 0.5f;
        float hz = 250.0f * fexp2(lf * 3.6f), w = PI * hz / SR, t = w + w * w * w * (1.0f / 3.0f);
        a_ph[j] = (t - 1.0f) / (t + 1.0f);
    }
    /* the pump: down on the beat, back up over the next half of it */
    pg0 = pump_g;
    {
        float bp, d;
        if (midi_clk) bp = (float)(clk_cnt % 24u) * (1.0f / 24.0f);
        else bp = ((float)(step & 3u) + step_ph) * 0.25f;
        d = bp < 0.02f ? bp * 50.0f : 1.0f - (bp - 0.02f) * 2.0f;
        d = clampf(d, 0.0f, 1.0f);
        pg1 = run && D.pump > 0.0f ? 1.0f - D.pump * d * d : 1.0f;
    }
    pump_g = pg1;
    dpg = (pg1 - pg0) / (float)n;

    for (i = 0; i < n; i++) {
        float x = 0.0f, l, r, d, s;
        /* the clock */
        if (!midi_clk) {
            step_ph += D.step_inc;
            if (step_ph >= 1.0f) { step_ph -= 1.0f; on_step(); }
        }
        if (arp_gate && !--arp_gate) arp_release();
        /* the voices */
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
                float pw = D.wave == W_PWM ? 0.5f + 0.38f * fsin1(w->pwph) : 0.5f;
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
        x *= 0.52f;
        /* the filter, twice a sample */
        for (j = 0; j < 2; j++) {
            float in = sat(x * (1.0f + 0.4f * fk) - fk * f4);
            f1 += g * (in - f1);
            f2 += g * (f1 - f2);
            f3 += g * (f2 - f3);
            f4 += g * (f3 - f4);
        }
        s = f4;
        /* the talk box */
        if (D.talk > 0.0f) {
            float t = 0.0f;
            static const float GAIN[3] = {1.0f, 0.7f, 0.35f}, DAMP[3] = {0.12f, 0.09f, 0.08f};
            for (j = 0; j < 3; j++) {
                uint32_t h;
                for (h = 0; h < 2; h++) {
                    float hp = s - tk_lp[j] - DAMP[j] * tk_bp[j];
                    tk_bp[j] += tf[j] * hp;
                    tk_lp[j] += tf[j] * tk_bp[j];
                }
                t += tk_bp[j] * DAMP[j] * GAIN[j];
            }
            s += (t * 5.0f - s) * D.talk;
        }
        /* the drive, the DC, the pump */
        if (P.drive) s = sat(s * D.drive) * D.drive_n;
        d = s - dc_x + 0.9975f * dc_y; dc_x = s; dc_y = d; s = d;
        pg0 += dpg;
        s *= pg0 * chvol;
        /* the phaser */
        l = r = s;
        if (D.phaser > 0.0f) {
            float y[2];
            for (j = 0; j < 2; j++) {
                float z = s + ph_fb[j] * 0.55f * D.phaser;
                uint32_t q;
                for (q = 0; q < 4; q++) {
                    float yy = a_ph[j] * z + ph_x[j][q] - a_ph[j] * ph_y[j][q];
                    ph_x[j][q] = z;
                    ph_y[j][q] = yy;
                    z = yy;
                }
                ph_fb[j] = z;
                y[j] = s + z * D.phaser;
            }
            l = y[0] * 0.75f;
            r = y[1] * 0.75f;
        }
        /* the chorus: two taps swinging against each other */
        if (D.chorus > 0.0f) {
            float m = (l + r) * 0.5f, lf, dl, dr, fr, tl, tr;
            uint32_t il, ir;
            ch_buf[ch_w & (CH_N - 1u)] = m;
            ch_lfo = wrap1(ch_lfo + 0.6f / SR);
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
        /* the beat */
        if (k_amp > 0.0005f) {
            float hz = 46.0f + 115.0f * k_pe;
            k_ph = wrap1(k_ph + hz / SR);
            k_pe *= 0.9985f;
            k_amp *= 0.99985f;
            d = (fsin1(k_ph) * k_amp + noise() * k_click * 0.35f) * D.kick * 0.9f;
            k_click *= 0.96f;
            l += d; r += d;
        }
        if (h_amp > 0.0005f) {
            float z = noise(), hp;
            h_lp += (z - h_lp) * 0.45f;
            hp = z - h_lp;
            h_lp2 += (hp - h_lp2) * 0.6f;
            d = h_lp2 * h_amp * D.perc * 0.35f;
            h_amp -= h_amp * h_k;
            l += d * 0.7f; r += d;
        }
        if (c_amp > 0.0005f) {
            float z = noise(), hp = z - c_lp - 0.8f * c_bp;
            c_bp += 0.17f * hp;
            c_lp += 0.17f * c_bp;
            c_t++;
            if (c_t == 420u || c_t == 840u) c_burst = 1.0f;
            if (c_t < 1260u) c_burst *= 0.993f; else c_amp *= 0.9997f;
            d = c_bp * (c_t < 1260u ? c_burst : c_amp) * D.perc * 0.5f;
            l += d; r += d;
        }
        /* out, Q15 */
        l = sat(l) * 30000.0f;
        r = sat(r) * 30000.0f;
        if (fabsf_(l) > peak) peak = fabsf_(l);
        out[2 * i] += (int32_t)l;
        out[2 * i + 1u] += (int32_t)r;
    }
    sample_ctr += n;
    vis_peak = peak * (1.0f / 30000.0f);
    for (j = 0; j < NV; j++) { vis_amp[j] = vo[j].stage ? vo[j].amp * vo[j].vel : 0.0f; vis_note[j] = vo[j].key; }
    if (vis_beat > 0.0f) vis_beat *= 0.82f;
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
    tk_env = dnz(tk_env);
    k_amp = dnz(k_amp);
    h_amp = dnz(h_amp);
    h_lp = dnz(h_lp);
    h_lp2 = dnz(h_lp2);
    c_amp = dnz(c_amp);
    c_lp = dnz(c_lp);
    c_bp = dnz(c_bp);
    dc_x = dnz(dc_x);
    dc_y = dnz(dc_y);
    for (i = 0; i < sizeof tk_lp / sizeof(float); i++) ((float *)tk_lp)[i] = dnz(((float *)tk_lp)[i]);
    for (i = 0; i < sizeof tk_bp / sizeof(float); i++) ((float *)tk_bp)[i] = dnz(((float *)tk_bp)[i]);
    for (i = 0; i < sizeof ph_x / sizeof(float); i++) ((float *)ph_x)[i] = dnz(((float *)ph_x)[i]);
    for (i = 0; i < sizeof ph_y / sizeof(float); i++) ((float *)ph_y)[i] = dnz(((float *)ph_y)[i]);
    for (i = 0; i < sizeof ph_fb / sizeof(float); i++) ((float *)ph_fb)[i] = dnz(((float *)ph_fb)[i]);
    k_pe = dnz(k_pe);
    k_click = dnz(k_click);
    c_burst = dnz(c_burst);
    tk_vow = dnz(tk_vow);
    vis_beat = dnz(vis_beat);
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o;
    if (derived_rev != patch_rev) { derived_rev = patch_rev; derive(); if (D.arp != P.arp && P.arp < N_ARP) { uint32_t i; arp_release(); all_voices_off(); D.arp = P.arp; arp_i = 0; if (D.arp == ARP_OFF) for (i = 0; i < n_held; i++) trig(held[i], 100); } }
    events();
    while (pending_steps) { pending_steps--; on_step(); }
    flush_states();
    for (o = 0; o < n; o += BLK) block(out + 2u * o, n - o < BLK ? n - o : BLK);
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x31424F52u                   /* "ROB1" */
#define BANK_MAGIC 0x42424F52u                  /* "ROBB" */
static struct { uint32_t magic; uint8_t preset, oct, page, next; patch_t p; } set;   /* next: the USER slot SAVE takes next (bits 0, 1), those it took (2..5) */
static struct { uint32_t magic; patch_t p[N_USER]; } bank;
static uint32_t save_slot(void);
static uint32_t dirty, t_save, t_name;
enum { PG_OSC, PG_FILTER, PG_AMP, PG_TALK, PG_FX, PG_BEAT, N_PAGES };
static void touched(void) { dirty = 1; t_save = H->ms(); patch_rev++; }
static void show_name(void)
{
    static char s[32];
    char *d = s;
    const char *a = "ROBOTIQUE ";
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

/* ------------------------------------------------------------------------------------------------ the screen */
#define C_BLACK 0x0000u
#define C_WHITE 0xFFFFu
#define C_GREY HB_RGB(120, 120, 128)
#define C_DIM HB_RGB(40, 40, 46)
#define C_GOLD HB_RGB(236, 186, 72)
#define C_RED HB_RGB(255, 46, 36)
static const uint16_t BAR_C[4] = {HB_RGB(255, 70, 60), HB_RGB(255, 190, 40), HB_RGB(60, 220, 255), HB_RGB(230, 90, 255)};
static const uint16_t FLOOR_C[16] = {
    HB_RGB(255, 40, 60), HB_RGB(255, 110, 30), HB_RGB(255, 200, 30), HB_RGB(150, 240, 40),
    HB_RGB(40, 230, 120), HB_RGB(30, 210, 230), HB_RGB(60, 120, 255), HB_RGB(170, 70, 255),
    HB_RGB(255, 60, 200), HB_RGB(255, 40, 60), HB_RGB(255, 140, 30), HB_RGB(240, 230, 40),
    HB_RGB(60, 240, 80), HB_RGB(30, 190, 255), HB_RGB(110, 90, 255), HB_RGB(230, 60, 255),
};
FI uint16_t dimc(uint16_t c, uint32_t q)      /* c at q/8 */
{
    uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    return (uint16_t)(((r * q >> 3) << 11) | ((g * q >> 3) << 5) | (b * q >> 3));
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
    /* 27.. 0-9 */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00}, {0x42, 0x61, 0x51, 0x49, 0x46},
    {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10}, {0x27, 0x45, 0x45, 0x45, 0x39},
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03}, {0x36, 0x49, 0x49, 0x49, 0x36},
    {0x06, 0x49, 0x49, 0x29, 0x1E},
    /* 37 '-', 38 '*' a heart, 39 '.' */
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

/* the helmet: 240 x 96, its shell's half-width a row; the visor's LEDs 47 x 12 */
#define CV_W 240
#define CV_H 96
#define VX 26
#define VY 30
#define VC 47
#define VR 12
static uint8_t shell_hw[CV_H];
static uint16_t shell_c[CV_H][3];
static uint32_t helmet_gold = ~0u;
static float bars[VC];
static uint8_t led[VR][VC];                     /* 0 off .. 8 full */
static uint16_t led_c[VR][VC];
static void shell_shape(void)
{
    uint32_t y;
    for (y = 0; y < CV_H; y++) {
        float hw;
        if (y < 46u) {
            float t = (46.0f - (float)y) / 44.0f, q = 1.0f - t * t, s = q;
            uint32_t k;
            if (q <= 0.0f) { shell_hw[y] = 0; continue; }
            for (k = 0; k < 6; k++) s = 0.5f * (s + q / s);   /* sqrt */
            hw = 106.0f * s;
        } else hw = 106.0f - ((float)y - 46.0f) * 0.42f;
        shell_hw[y] = (uint8_t)(hw < 0.0f ? 0.0f : hw);
    }
}
static void shell_colours(uint32_t gold)
{
    uint32_t y;
    for (y = 0; y < CV_H; y++) {
        float b = 1.05f - (float)y * 0.0045f;
        uint32_t base_r = gold ? 214u : 168u, base_g = gold ? 168u : 174u, base_b = gold ? 64u : 186u, k;
        uint32_t r[3] = {base_r * 45u / 100u, base_r, 255u}, gg[3] = {base_g * 45u / 100u, base_g, gold ? 236u : 250u},
                 bb[3] = {base_b * 45u / 100u, base_b, gold ? 160u : 255u};
        for (k = 0; k < 3; k++) {
            float fr = (float)r[k] * b, fg = (float)gg[k] * b, fb = (float)bb[k] * b;
            shell_c[y][k] = HB_RGB((uint32_t)clampf(fr, 0.0f, 255.0f), (uint32_t)clampf(fg, 0.0f, 255.0f),
                                   (uint32_t)clampf(fb, 0.0f, 255.0f));
        }
    }
    helmet_gold = gold;
}
static void visor_text(const char *msg, uint32_t off)
{
    uint32_t len = 0, c, r;
    while (msg[len]) len++;
    for (c = 0; c < VC; c++) {
        int32_t tc = (int32_t)(c + off) - VC;
        uint32_t bits = 0;
        if (tc >= 0 && (uint32_t)tc < len * 6u && (uint32_t)tc % 6u < 5u) bits = glyph(msg[(uint32_t)tc / 6u])[(uint32_t)tc % 6u];
        for (r = 0; r < 7u; r++) if (bits >> r & 1u) { led[r + 2u][c] = 8; led_c[r + 2u][c] = C_RED; }
    }
}
static void visor_mouth(float vowel, float open)
{
    static const float AW[5] = {3.5f, 6.0f, 10.0f, 15.0f, 19.0f}, AH[5] = {3.2f, 4.6f, 5.6f, 3.6f, 2.2f};
    uint32_t lo = (uint32_t)vowel, c, r;
    float fr, a, b;
    if (lo > 3u) lo = 3u;
    fr = vowel - (float)lo;
    a = AW[lo] + (AW[lo + 1u] - AW[lo]) * fr;
    b = (AH[lo] + (AH[lo + 1u] - AH[lo]) * fr) * (0.35f + 0.65f * open);
    if (b < 0.6f) b = 0.6f;
    for (r = 0; r < VR; r++)
        for (c = 0; c < VC; c++) {
            float dx = ((float)c - 23.0f) / a, dy = ((float)r - 5.5f) / b, d = dx * dx + dy * dy;
            if (d <= 1.0f && d > 0.55f) { led[r][c] = 8; led_c[r][c] = C_RED; }
            else if (d <= 0.55f) { led[r][c] = 2; led_c[r][c] = C_RED; }
        }
}
static void visor_bars(uint32_t rainbow)
{
    uint32_t c, r, j;
    for (c = 0; c < VC; c++) bars[c] *= 0.78f;
    for (j = 0; j < NV; j++) {
        float a = vis_amp[j], h;
        int32_t col;
        if (a <= 0.01f) continue;
        col = ((int32_t)vis_note[j] - 36) * 46 / 44;
        if (col < 0) col = 0;
        if (col > VC - 1) col = VC - 1;
        h = clampf(a * 15.0f * (0.7f + 1.5f * vis_peak), 0.0f, 12.0f);
        if (bars[col] < h) bars[col] = h;
        if (col > 0 && bars[col - 1] < h * 0.6f) bars[col - 1] = h * 0.6f;
        if (col < VC - 1 && bars[col + 1] < h * 0.6f) bars[col + 1] = h * 0.6f;
        if (col > 1 && bars[col - 2] < h * 0.3f) bars[col - 2] = h * 0.3f;
        if (col < VC - 2 && bars[col + 2] < h * 0.3f) bars[col + 2] = h * 0.3f;
    }
    if (vis_peak > 0.01f)
        for (c = 0; c < VC; c++) {
            float sh = (float)(H->rand() & 255u) * (1.0f / 255.0f) * vis_peak * 14.0f;
            if (bars[c] < sh) bars[c] = sh;
        }
    for (c = 0; c < VC; c++) {
        uint32_t h = (uint32_t)bars[c];
        for (r = 0; r < h && r < VR; r++) {
            uint32_t row = VR - 1u - r;
            led[row][c] = 8;
            led_c[row][c] = rainbow ? FLOOR_C[(c * 16u / VC + (uint32_t)(H->ms() / 120u)) & 15u]
                                    : r < 5u ? C_RED : r < 9u ? HB_RGB(255, 140, 30) : HB_RGB(255, 220, 60);
        }
    }
    if (vis_beat > 0.3f)
        for (c = 0; c < VC; c++) if (!led[VR - 1u][c]) { led[VR - 1u][c] = (uint8_t)(vis_beat * 6.0f); led_c[VR - 1u][c] = C_RED; }
}
static uint32_t last_activity;
static void draw_helmet(void)
{
    uint32_t y, r, c, gold = set.preset % 2u, now = H->ms();
    uint32_t playing = vis_peak > 0.004f || run;
    if (gold != helmet_gold) shell_colours(gold);
    if (playing) last_activity = now;
    H->cv_begin(CV_W, CV_H, C_BLACK);
    /* the shell, row by row: dark rim, the body, a highlight down its left */
    for (y = 0; y < CV_H; y++) {
        int32_t hw = shell_hw[y], x0 = 120 - hw;
        if (!hw) continue;
        H->cv_rect(x0, (int32_t)y, 2 * hw, 1, shell_c[y][0]);
        H->cv_rect(x0 + 4, (int32_t)y, 2 * hw - 8, 1, shell_c[y][1]);
        if (y > 6u && y < 88u) H->cv_rect(x0 + hw / 3, (int32_t)y, hw / 6 + 2, 1, shell_c[y][2]);
    }
    /* the ear lights, beating */
    {
        uint16_t e = dimc(FLOOR_C[(vis_step * 3u) & 15u], 2u + (uint32_t)(vis_beat * 6.0f));
        H->cv_rect(10, 44, 8, 22, shell_c[50][0]);
        H->cv_rect(222, 44, 8, 22, shell_c[50][0]);
        H->cv_rect(12, 46, 4, 18, e);
        H->cv_rect(224, 46, 4, 18, e);
    }
    /* the visor */
    H->cv_rect(VX - 4, VY - 4, VC * 4 + 8, VR * 4 + 8, C_BLACK);
    H->cv_rect(VX - 6, VY - 2, 2, VR * 4 + 4, C_BLACK);
    H->cv_rect(VX + VC * 4 + 4, VY - 2, 2, VR * 4 + 4, C_BLACK);
    for (r = 0; r < VR; r++) for (c = 0; c < VC; c++) led[r][c] = 0;
    if (now - t_name < 2600u || now - last_activity > 3000u) {
        static char msg[40];
        char *d = msg;
        const char *a = "ROBOTIQUE * ";
        while (*a) *d++ = *a++;
        a = P.name;
        while (*a) *d++ = *a++;
        *d++ = ' '; *d++ = '*'; *d = 0;
        visor_text(msg, (now / 55u) % ((uint32_t)(d - msg) * 6u + VC));
    } else if (P.talk >= 40u) visor_mouth(vis_vowel, clampf(vis_peak * 3.0f, 0.0f, 1.0f));
    else visor_bars(gold);
    for (r = 0; r < VR; r++)
        for (c = 0; c < VC; c++) {
            uint32_t q = led[r][c];
            uint16_t col = q ? dimc(led_c[r][c], q) : (gold ? HB_RGB(28, 22, 10) : HB_RGB(34, 6, 6));
            if (((r == 0u || r == VR - 1u) && (c == 0u || c == VC - 1u))) continue;
            H->cv_rect(VX + (int32_t)c * 4, VY + (int32_t)r * 4, 3, 3, col);
        }
    H->cv_blit(0, 24);
}

typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const WAVE_N[] = {"SAW", "SQUARE", "PWM", "SUPER"};
static const char *const MOVE_N[] = {"HAND", "ENV", "LFO", "STEP"};
static const char *const ARP_N[] = {"OFF", "UP", "OCTAVE", "SEQ", "STAB"};
#define F(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"WAVE", F(wave), 0, 3, WAVE_N}, {"DETUNE", F(detune), 0, 100, 0}, {"SUB", F(sub), 0, 100, 0}, {"GLIDE", F(glide), 0, 100, 0}},
    {{"CUTOFF", F(cutoff), 0, 100, 0}, {"RESO", F(reso), 0, 100, 0}, {"ENV", F(env), 0, 100, 0}, {"DECAY", F(fdecay), 0, 100, 0}},
    {{"ATTACK", F(attack), 0, 100, 0}, {"DECAY", F(decay), 0, 100, 0}, {"SUSTAIN", F(sustain), 0, 100, 0}, {"RELEASE", F(release), 0, 100, 0}},
    {{"TALK", F(talk), 0, 100, 0}, {"VOWEL", F(vowel), 0, 100, 0}, {"MOVE", F(move), 0, 3, MOVE_N}, {"RATE", F(rate), 0, 100, 0}},
    {{"PHASER", F(phaser), 0, 100, 0}, {"CHORUS", F(chorus), 0, 100, 0}, {"DRIVE", F(drive), 0, 100, 0}, {"PUMP", F(pump), 0, 100, 0}},
    {{"ARP", F(arp), 0, 4, ARP_N}, {"TEMPO", F(tempo), 60, 180, 0}, {"KICK", F(kick), 0, 100, 0}, {"PERC", F(perc), 0, 100, 0}},
};
#undef F
static const char *const PAGE_N[N_PAGES] = {"OSC", "FILTER", "AMP", "TALK BOX", "FX", "BEAT"};
static const char *const HINT_N[N_PAGES] = {"GLIDE 0 = POLY", "ALGO = CUTOFF", "EDIT GLO ENV LFO FX SEQ", "SELECT = VOWEL",
                                            "PUMP RIDES THE BEAT", "PLAY BEAT  REC HOLD"};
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
    static const char *const VOW[5] = {"U", "O", "A", "E", "I"};
    if (q->names) { put_s(d, q->names[v > q->hi ? q->hi : v]); return; }
    if (q->off == __builtin_offsetof(patch_t, glide) && !v) { put_s(d, "POLY"); return; }
    if (q->off == __builtin_offsetof(patch_t, vowel)) { char *p = put_s(d, VOW[(v * 4u + 50u) / 100u]); *p++ = ' '; put_u(p, v); return; }
    put_u(d, v);
}
static uint32_t drawn_page = ~0u, drawn_vals[4], drawn_info = ~0u, drawn_step = ~0u, drawn_head = ~0u, t_frame;
static void draw_head(void)
{
    char t[24], *p;
    H->fill(0, 0, 240, 23, C_BLACK);
    H->text(4, 3, 110, 0, "ROBOTIQUE", C_GOLD, 0);
    p = set.preset < N_PRESETS ? put_s(t, "") : put_s(t, "U");
    p = put_u(p, set.preset < N_PRESETS ? set.preset + 1u : set.preset - N_PRESETS + 1u);
    *p++ = ' ';
    put_s(p, P.name);
    H->text(100, 3, 136, 0, t, C_WHITE, 2);
    H->fill(0, 22, 240, 1, C_DIM);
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
        uint16_t c = FLOOR_C[i];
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
    H->text(4, 141, 80, 0, t, run ? C_GOLD : C_GREY, 0);
    p = put_s(t, "ARP ");
    put_s(p, ARP_N[P.arp < N_ARP ? P.arp : 0]);
    H->text(80, 141, 90, 0, t, P.arp ? C_WHITE : C_GREY, 1);
    H->text(170, 141, 66, 0, hold ? "HOLD" : run ? "PLAY" : "", hold ? C_RED : C_GOLD, 2);
}
static void draw_foot(void)
{
    H->fill(0, 220, 240, 20, C_BLACK);
    H->text(4, 222, 100, 0, PAGE_N[set.page], C_GOLD, 0);
    H->text(96, 222, 140, 0, HINT_N[set.page], C_GREY, 2);
}
static uint8_t key_held[27];
static void leds(void)
{
    static const uint8_t PAGE_BTN[N_PAGES] = {HB_BTN_EDIT, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_LFO, HB_BTN_FX, HB_BTN_SEQ};
    uint32_t i, base = 53u + 12u * set.oct - 24u;
    static const uint8_t USED[] = {HB_BTN_EDIT, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_LFO, HB_BTN_FX, HB_BTN_SEQ, HB_BTN_PLAY,
                                   HB_BTN_REC, HB_BTN_ARP, HB_BTN_SAVE, HB_BTN_OCT_DOWN, HB_BTN_OCT_UP};
    for (i = 0; i < sizeof USED; i++) {
        uint32_t b = USED[i], on = b == PAGE_BTN[set.page] || (b == HB_BTN_PLAY && run) || (b == HB_BTN_REC && hold) ||
                                   (b == HB_BTN_ARP && P.arp);
        H->led(b, on ? 1u : 2u);
    }
    for (i = 0; i < 27u; i++) {
        uint32_t n = base + i, on = 0, j;
        if (key_held[i] != HB_NO_NOTE) on = 1;
        for (j = 0; j < NV && !on; j++) if (vis_amp[j] > 0.02f && vis_note[j] == n) on = 1;
        H->led(HB_LED_KEY(i), on ? 2u : 0u);
    }
}
/* ------------------------------------------------------------------------------------------------ the opening */
/* Four and a half seconds when the module starts, any key, button or knob skips it:
 *   0.0  dark; a red line lights across where the visor will be (the robot waking up)
 *   0.7  the helmet comes down into place, light rays turning behind it; a chord rises out of a closed filter,
 *        the talk box wobbling, the keys' lights chasing along the keyboard
 *   1.7  the robot says its name: the mouth on the visor shapes RO-BO-TI-QUE as the letters appear under it
 *   2.9  the visor turns to a rainbow wave, the disco floor lights up from the middle out
 *   3.45 the whole picture holds for half a second
 *   3.95 a kick and a white flash, and the synth's own screen */
static const patch_t INTRO = {W_SUPER, 40, 30, 0, 4, 62, 20, 60, 30, 60, 90, 55, 45, 60, MV_LFO, 22, 60, 70, 20, 0,
                              ARP_OFF, 120, 95, 0, "ROBOTIQUE"};
static const uint8_t INTRO_CHORD[6] = {41, 53, 56, 60, 63, 67};   /* F minor, wide open */
static uint32_t intro_on, t_intro, intro_stage, intro_letters;
FI float ease(float x) { x = clampf(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
static void draw(uint32_t full);
static void intro_end(void)
{
    uint32_t i;
    if (!intro_on) return;
    intro_on = 0;
    if (intro_stage & 1u && !(intro_stage & 2u)) for (i = 0; i < 6u; i++) push(EV_OFF, INTRO_CHORD[i], 0);
    P = set.p;
    P.name[12] = 0;
    patch_rev++;
    for (i = 0; i < 27u; i++) H->led(HB_LED_KEY(i), 0);
    draw(1);
}
static void intro_canvas(uint32_t t)
{
    int32_t yoff = t < 1500u ? -100 + (int32_t)(100.0f * ease((float)((int32_t)t - 700) / 800.0f)) : 0, y, r, c;
    uint32_t k;
    H->cv_begin(CV_W, CV_H, C_BLACK);
    if (t >= 900u)                              /* the rays, turning */
        for (k = 0; k < 12u; k++) {
            float a = (float)k * (1.0f / 12.0f) + (float)t * 0.00006f, fx, fy;
            a -= (float)(int32_t)a;
            fx = fsin1(wrap1(a + 0.25f));
            fy = fsin1(a);
            H->cv_line(120, 50 + yoff, 120 + (int32_t)(fx * 200.0f), 50 + yoff + (int32_t)(fy * 200.0f),
                       dimc(FLOOR_C[(k + t / 200u) & 15u], t < 1500u ? 1u + (t - 900u) / 200u : 4u));
        }
    for (y = 0; y < CV_H; y++) {                /* the shell, coming down */
        int32_t hw = shell_hw[y], x0 = 120 - hw, cy = y + yoff;
        if (!hw || cy < 0 || cy >= CV_H) continue;
        H->cv_rect(x0, cy, 2 * hw, 1, shell_c[y][0]);
        H->cv_rect(x0 + 4, cy, 2 * hw - 8, 1, shell_c[y][1]);
        if (y > 6 && y < 88) H->cv_rect(x0 + hw / 3, cy, hw / 6 + 2, 1, shell_c[y][2]);
    }
    H->cv_rect(VX - 4, VY - 4 + yoff, VC * 4 + 8, VR * 4 + 8, C_BLACK);
    for (r = 0; r < VR; r++) for (c = 0; c < VC; c++) led[r][c] = 0;
    if (t < 1700u) {                            /* a scan across the visor */
        int32_t sc = (int32_t)((t / 18u) % (2u * VC));
        if (sc >= VC) sc = 2 * VC - 1 - sc;
        for (r = 0; r < VR; r++)
            for (c = sc - 3; c <= sc; c++)
                if (c >= 0 && c < VC) { led[r][c] = (uint8_t)(8 - 2 * (sc - c)); led_c[r][c] = C_RED; }
    } else if (t < 2800u) {                     /* RO - BO - TI - QUE */
        static const float SYL_V[4] = {1.0f, 1.0f, 4.0f, 3.0f};
        uint32_t i = (t - 1700u) / 260u, ph = (t - 1700u) % 260u;
        float open = i < 4u ? fsin1((float)ph * (0.5f / 260.0f)) : 0.0f;
        visor_mouth(SYL_V[i < 4u ? i : 3u], open);
    } else                                      /* the rainbow wave */
        for (c = 0; c < VC; c++) {
            float a = (float)c * (1.0f / 23.0f) + (float)t * 0.0012f, w;
            a -= (float)(int32_t)a;
            w = fsin1(a);
            int32_t h = 6 + (int32_t)(w * 5.0f);
            for (r = VR - 1; r >= VR - h && r >= 0; r--) { led[r][c] = 8; led_c[r][c] = FLOOR_C[((uint32_t)c / 3u + t / 60u) & 15u]; }
        }
    for (r = 0; r < VR; r++)
        for (c = 0; c < VC; c++) {
            uint32_t q = led[r][c];
            int32_t yy = VY + r * 4 + yoff;
            if ((r == 0 || r == VR - 1) && (c == 0 || c == VC - 1)) continue;
            if (yy < 0 || yy + 3 > CV_H) continue;
            H->cv_rect(VX + c * 4, yy, 3, 3, q ? dimc(led_c[r][c], q) : HB_RGB(34, 6, 6));
        }
    H->cv_blit(0, 36);
}
static void intro_draw(uint32_t full)
{
    uint32_t t = H->ms() - t_intro, i;
    static const char NAME[] = "ROBOTIQUE";
    /* the sound */
    if (t >= 600u && !(intro_stage & 1u)) {
        intro_stage |= 1u;
        for (i = 0; i < 6u; i++) push(EV_ON, INTRO_CHORD[i], 96);
    }
    if (t >= 600u && t < 3950u) {
        uint32_t cut = 4u + (uint32_t)(82.0f * ease((float)(t - 600u) / 2800.0f));
        if (cut != P.cutoff) { P.cutoff = (uint8_t)cut; patch_rev++; }
    }
    if (t >= 3950u && !(intro_stage & 2u)) {
        intro_stage |= 2u;
        push(EV_KICK, 0, 0);
        for (i = 0; i < 6u; i++) push(EV_OFF, INTRO_CHORD[i], 0);
    }
    if (t >= 4300u) { intro_end(); return; }
    if (full) { H->fill(0, 0, 240, 240, C_BLACK); intro_letters = 0; intro_stage &= 3u; }
    if (t < 700u) {                             /* the line wakes up */
        int32_t w = (int32_t)(200.0f * ease((float)t / 650.0f)), yc = 36 + VY + VR * 2;
        H->fill(0, yc - 3, 240, 7, C_BLACK);
        H->fill(120 - w / 2 - 6, yc - 1, w + 12, 3, HB_RGB(90, 10, 10));
        H->fill(120 - w / 2, yc, w, 1, C_RED);
        return;
    }
    if (t >= 3950u && t < 4100u) {              /* the flash */
        if (!(intro_stage & 4u)) { intro_stage |= 4u; H->fill(0, 0, 240, 240, C_WHITE); }
        return;
    }
    if (t >= 4100u) {
        if (!(intro_stage & 8u)) { intro_stage |= 8u; H->fill(0, 0, 240, 240, C_BLACK); }
        return;
    }
    if (t - t_frame < 33u && !full) return;
    t_frame = t;
    intro_canvas(t);
    /* the name, a letter a syllable's quarter */
    if (t >= 1700u) {
        uint32_t n = (t - 1700u) / 110u + 1u, gold = t >= 2900u;
        int32_t x0 = 120 - H->text_w(1, NAME) / 2;
        if (n > 9u) n = 9u;
        if (gold && !(intro_stage & 16u)) { intro_stage |= 16u; intro_letters = 0; }
        for (; intro_letters < n; intro_letters++) {
            char pre[10], one[2];
            for (i = 0; i < intro_letters; i++) pre[i] = NAME[i];
            pre[intro_letters] = 0;
            one[0] = NAME[intro_letters];
            one[1] = 0;
            H->text(x0 + (intro_letters ? H->text_w(1, pre) : 0), 142, 40, 1, one,
                    gold ? C_GOLD : FLOOR_C[(intro_letters * 2u) & 15u], 0);
        }
    }
    if (t >= 3000u && !(intro_stage & 32u)) {
        intro_stage |= 32u;
        H->text(0, 180, 240, 0, "FRENCH TOUCH ROBOT SYNTH", C_GREY, 1);
    }
    if (t >= 2900u)                             /* the floor, from the middle out */
        for (i = 0; i < 16u; i++) {
            int32_t d = (int32_t)i * 2 - 15;
            uint32_t lit = (uint32_t)(d < 0 ? -d : d) <= (t - 2900u) / 20u;
            H->fill((int32_t)i * 15, 208, 14, 14, lit ? dimc(FLOOR_C[(i + t / 80u) & 15u], 8u) : C_BLACK);
        }
    /* the lights: a chase along the keys while the chord rises */
    for (i = 0; i < 27u; i++) H->led(HB_LED_KEY(i), ((t / 45u) % 27u) == i || ((t / 45u + 13u) % 27u) == i ? 1u : 0u);
    for (i = 0; i < 14u; i++) if (i != HB_BTN_SEL && i != HB_BTN_HOME) H->led(i, ((t / 120u) + i) % 4u == 0u ? 1u : 0u);
}

static void draw(uint32_t full)
{
    uint32_t now = H->ms(), info;
    if (intro_on) { intro_draw(full); return; }
    hb_key0(H, (int32_t)(53u + 12u * set.oct) - 24);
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
    info = P.tempo | (uint32_t)P.arp << 8 | run << 12 | hold << 13;
    if (info != drawn_info) { drawn_info = info; draw_info(); }
    if ((vis_step | run << 5) != drawn_step) { drawn_step = vis_step | run << 5; draw_floor(vis_step, run); }
    if (now - t_frame >= 40u) { t_frame = now; draw_helmet(); leds(); }
    if (dirty && now - t_save > 2000u) {
        set.magic = SET_MAGIC;
        set.p = P;
        H->save(&set, sizeof set);
        dirty = 0;
    }
}

/* ------------------------------------------------------------------------------------------------ the panel */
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
    if (intro_on) {                             /* the opening: anything pressed or turned skips it */
        if (HB_EV_KIND(ev) == HB_EV_BTN_DOWN || HB_EV_KIND(ev) == HB_EV_KEY_DOWN || HB_EV_KIND(ev) == HB_EV_ENC) intro_end();
        return;
    }
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: key_down(id, (uint32_t)arg); return;
    case HB_EV_KEY_UP: key_up(id); return;
    case HB_EV_BTN_DOWN:
        switch (id) {
        case HB_BTN_EDIT: set.page = PG_OSC; break;
        case HB_BTN_GLO: set.page = PG_FILTER; break;
        case HB_BTN_ENV: set.page = PG_AMP; break;
        case HB_BTN_LFO: set.page = PG_TALK; break;
        case HB_BTN_FX: set.page = PG_FX; break;
        case HB_BTN_SEQ: set.page = PG_BEAT; break;
        case HB_BTN_PLAY: push(EV_RUN, !run, 0); break;
        case HB_BTN_REC: push(EV_HOLD, !latch, 0); break;
        case HB_BTN_ARP: P.arp = (uint8_t)((P.arp + 1u) % N_ARP); break;
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "robotique: saved" : "robotique: save failed");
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
        switch (id) {
        case HB_ENC_PRESETS: {
            int32_t v = (int32_t)set.preset + (arg > 0 ? 1 : -1);
            load_preset((uint32_t)(v < 0 ? 0 : v > N_PRESETS + N_USER - 1 ? N_PRESETS + N_USER - 1 : v));
            return;
        }
        case HB_ENC_ALGORITHM: {
            int32_t v = (int32_t)P.cutoff + arg;
            P.cutoff = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            if (set.page != PG_FILTER) { set.page = PG_FILTER; }
            touched();
            return;
        }
        case HB_ENC_SELECT: {
            int32_t v = (int32_t)P.vowel + arg * 2;
            P.vowel = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_TALK;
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
    if (intro_on && (st & 0xF0u) == 0x90u && d2) intro_end();   /* (not from the audio interrupt: notes come in the main loop) */
    switch (st & 0xF0u) {
    case 0x90: push(d2 ? EV_ON : EV_OFF, d1 & 127u, d2); break;
    case 0x80: push(EV_OFF, d1 & 127u, 0); break;
    case 0xE0: bend = ((float)(int32_t)((d1 | d2 << 7) - 8192u) * (2.0f / 8192.0f)); break;
    case 0xC0: if (d1 < N_PRESETS + N_USER) load_preset(d1); break;
    case 0xB0:
        switch (d1) {
        case 1: wheel = (float)d2 * (1.0f / 127.0f); break;
        case 7: chvol = (float)d2 * (1.0f / 100.0f); break;
        case 64: push(EV_HOLD, 2u | (d2 >= 64u), 0); break;
        case 71: set_cc(__builtin_offsetof(patch_t, reso), d2, 100u); break;
        case 74: set_cc(__builtin_offsetof(patch_t, cutoff), d2, 100u); break;
        case 120: case 123: push(EV_ALLOFF, 0, 0); break;
        default: break;
        }
        break;
    case 0xF0:                                  /* the clock, in the audio interrupt (HB_F_MIDI_RT) */
        if (st == 0xF8u) { clk_cnt++; clk_seen = sample_ctr ? sample_ctr : 1u; if (clk_cnt % 6u == 0u) pending_steps++; }
        else if (st == 0xFAu) {
            clk_seen = sample_ctr ? sample_ctr : 1u;   /* the clock leads from here: no step of our own before its first tick */
            run = 1; step = 15u; clk_cnt = 23u; pending_steps = 0;   /* step 0 on the first clock after Start */
        }
        else if (st == 0xFBu) { clk_seen = sample_ctr ? sample_ctr : 1u; run = 1; }
        else if (st == 0xFCu) run = 0;
        break;
    default: break;
    }
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { push(vel ? EV_ON : EV_OFF, key & 127u, vel); }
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
    shell_shape();
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) bank.p[i] = PRESETS[i];
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.preset = 0;
        set.oct = 2;
        set.page = PG_FILTER;
        set.p = PRESETS[0];
    }
    for (i = 0; i < N_USER; i++) patch_fix(&bank.p[i]);
    patch_fix(&set.p);
    if (set.page >= N_PAGES) set.page = PG_FILTER;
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
    t_name = H->ms();
    show_name();
    /* the opening plays its own sound, then hands the synth back its own */
    shell_colours(1u);                          /* the opening's helmet is gold */
    intro_on = 1;
    intro_stage = 0;
    intro_letters = 0;
    t_intro = H->ms();
    t_frame = 0;
    P = INTRO;
    D.arp = ARP_OFF;
    patch_rev++;
    H->log("robotique: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); run = 0; }

HB_DESC = {HB_ABI, "ROBOTIQUE", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK, midi};
