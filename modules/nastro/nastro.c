/* SPDX-License-Identifier: GPL-3.0-only */
/* NASTRO: a tape-loop instrument for fm1-dock, made for Emuwave.
 *
 * A 1970s reel-to-reel deck on a desk in the afternoon sun. You play a small keyboard synth (an FM electric piano, a
 * felt piano, an organ, tape strings or a music-box bell) and the deck records it into a loop of tape, 7.3 seconds of
 * it, then plays it round and round while you play over it or layer more on (sound on sound). Each pass the tape
 * wears: WEAR takes the top off, lets the hiss in, and drops the sound out here and there, so a phrase slowly comes
 * apart. FREEZE stops the wear; the joystick (pitch bend) and SELECT run the tape faster or slower; it plays
 * backwards too, at half speed, and slows to a stop and spins back up when you press PLAY.
 *
 * The panel (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list):
 *   Keys          play the synth; OCT- / OCT+ the octave
 *   REC           empty tape: starts the first take; again: closes the loop there; after: overdub on / off
 *   PLAY          the motor (the tape slows to a stop, or spins up); during the first take it closes the loop too
 *   ARP           FREEZE (the loop stays as it is: no wear, no recording)
 *   SEQ           REVERSE        SEL  HALF SPEED        LFO  ERASE (press twice)
 *   EDIT SOURCE   SOURCE (PIANO FELT ORGAN STRINGS BELL), TONE, ATTACK, RELEASE
 *   GLO TAPE      WEAR, WOW, FLUTTER, HISS                ALGORITHM turns WEAR on any page
 *   ENV DECK      SPEED, REC LVL, MIX (the synth .. the tape), SATURATE    SELECT turns SPEED on any page
 *   FX SPACE      ECHO, TIME, FEEDBK, AGE (the playback's top end, gone with the years)
 *   PRESETS       twelve sounds, then USER 1-4; SAVE: the sound into a USER slot
 * MIDI: notes, the pitch wheel (the tape's speed, an octave either way), CC 1 more wow, CC 74 tone, CC 64 sustain,
 * CC 7 volume, PC the sound.
 *
 * The screen: at power-on the deck in the afternoon light (a painting made with ChatGPT's image generator,
 * nastro_art.h) pans across the desk, a strip of masking tape with NASTRO on it slaps down and TAPE LOOP types itself
 * under it while a chord plays. Then the deck itself: the reels turn at the tape's speed (backwards, slower, still),
 * the tape between them shows the loop going past the heads, its sound as the oxide's sheen, getting dirtier and
 * gappier as it wears; the REC lamp, two needle meters, the counter.
 *
 * Floats (single precision, the FPU's), no double, no libm. */
#include <stdint.h>
#include "hb_module.h"
#include "nastro_art.h"

#define SR 44100.0f
#define NV 6
#define BLK 16
#define FI static inline __attribute__((always_inline))

/* ------------------------------------------------------------------------------------------------ the patch */
enum { S_PIANO, S_FELT, S_ORGAN, S_STRINGS, S_BELL, N_SRC };
typedef struct {
    uint8_t source, tone, attack, release;
    uint8_t wear, wow, flutter, hiss;
    uint8_t speed, reclvl, mix, sat;
    uint8_t echo, time, feedbk, age;
    char name[13];
} patch_t;
#define N_PRESETS 12
#define N_USER 4
static const patch_t PRESETS[N_PRESETS] = {
    /* src        ton atk rel  wear wow flt hiss  spd rec mix sat  ech tim fbk age */
    {S_PIANO,    45, 0,  40,  20, 30, 20, 20,  100, 80, 55, 30,  15, 50, 30, 30, "SUNDAY TAPE"},
    {S_STRINGS,  50, 40, 70,  85, 35, 15, 30,  100, 80, 70, 35,  20, 60, 40, 45, "DISINTEGRATE"},
    {S_FELT,     30, 3,  60,  35, 45, 25, 35,  100, 85, 60, 25,  25, 55, 35, 50, "FELT DIARY"},
    {S_ORGAN,    55, 2,  30,  25, 55, 40, 40,  100, 80, 55, 45,  10, 40, 25, 55, "CASSETTE ORG"},
    {S_PIANO,    60, 0,  50,  30, 25, 15, 25,  50,  85, 65, 30,  20, 70, 35, 40, "HALF SPEED"},
    {S_BELL,     40, 0,  60,  40, 50, 35, 30,  100, 75, 60, 20,  30, 45, 40, 35, "MUSIC BOX"},
    {S_STRINGS,  65, 25, 60,  50, 40, 30, 45,  100, 80, 65, 40,  15, 50, 30, 60, "LOFT STRINGS"},
    {S_PIANO,    50, 0,  40,  5,  10, 8,  10,  100, 80, 50, 20,  10, 40, 20, 15, "SOUND ON SND"},
    {S_FELT,     40, 5,  70,  45, 90, 45, 30,  100, 85, 60, 30,  20, 60, 40, 45, "SEASICK"},
    {S_ORGAN,    40, 2,  35,  30, 30, 25, 35,  100, 80, 60, 50,  60, 75, 65, 50, "DUB ECHO"},
    {S_BELL,     55, 0,  40,  25, 20, 20, 20,  200, 75, 60, 25,  25, 35, 35, 25, "DOUBLE TIME"},
    {S_STRINGS,  35, 50, 80,  65, 60, 25, 50,  100, 85, 75, 35,  30, 80, 50, 70, "LAST SUMMER"},
};
/* the sources: what kind of voice, the modulator's ratio, the FM depth (scaled by TONE), how fast it falls, the
 * amp's decay and its sustain */
enum { K_FM, K_ORGAN, K_SAW };
typedef struct { uint8_t kind; float ratio, idx, idx_s, dec_s, sus, tine; } src_t;
/* each source's level, so they sit together */
static const float SGAIN[N_SRC] = {1.25f, 1.35f, 0.9f, 1.4f, 1.1f};
static const src_t SRC[N_SRC] = {
    {K_FM, 1.0f, 0.9f, 0.7f, 3.0f, 0.0f, 0.25f},     /* PIANO: a tine electric piano */
    {K_FM, 2.0f, 0.25f, 0.15f, 1.6f, 0.0f, 0.0f},    /* FELT: a felted upright, soft and short */
    {K_ORGAN, 0.0f, 0.0f, 0.0f, 0.1f, 1.0f, 0.0f},   /* ORGAN: four drawbars and a click */
    {K_SAW, 0.0f, 0.0f, 0.0f, 1.0f, 0.85f, 0.0f},    /* STRINGS: two detuned saws, filtered */
    {K_FM, 3.5f, 0.8f, 1.5f, 4.5f, 0.0f, 0.0f},      /* BELL: a music box's comb */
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
FI float wrapa(float t) { while (t >= 1.0f) t -= 1.0f; while (t < 0.0f) t += 1.0f; return t; }
FI int32_t ifloor(float x) { int32_t i = (int32_t)x; return (float)i > x ? i - 1 : i; }
FI float frac(float x) { return x - (float)ifloor(x); }
FI float k_of_s(float sec)                      /* a one-pole's step for a time constant of sec: 1 - e^-x. By its series
                                                 * when x is small: fexp2 is 0.08 % off just under 0, which made every
                                                 * time over 30 ms come out as 30 ms */
{
    float x;
    if (sec < 0.0001f) return 1.0f;
    x = 1.0f / (sec * SR);
    if (x < 0.1f) return x * (1.0f - x * (0.5f - x * 0.1666667f));
    return 1.0f - fexp2(-1.442695f * x);
}
FI float time_of(uint32_t p) { return 0.001f * fexp2((float)p * 0.1329f); }   /* 0..100: 1 ms .. 10 s */
static uint32_t seed = 19760704u;
FI uint32_t rnd(void) { seed = seed * 1664525u + 1013904223u; return seed; }
FI float noise(void) { return (float)(int32_t)rnd() * (1.0f / 2147483648.0f); }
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
    float ph, mph, ph2, inc, amp, vel, ienv, lp, pan, out;
    uint8_t stage, key, sus;
    uint32_t age;
} voice_t;
static voice_t vo[NV];
static uint32_t age_ctr;
static float tail_l, tail_r;                     /* what a voice cut short was at, let down in a few ms: no click */

static patch_t P;
static volatile uint32_t patch_rev, derived_rev = ~0u;
static struct {
    float ka, kd, kr, sus, kidx, tone, keep, wk, hissw, drop_p, wow, flut, hiss, speed, rec, gdry, gtape, sat, satn,
          echo, fb, kage, sgain;
    uint32_t ec_len, src;
} D;

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_REC, EV_PLAY, EV_FREEZE, EV_REV, EV_HALF, EV_CLEAR, EV_SUS };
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

/* ------------------------------------------------------------------------------------------------ the tape */
/* The loop lives in 16 bits at a third of the sample rate (14.7 kHz, a warm 7 kHz of top end): 108000 cells, 7.3 s.
 * The heads sit at pos (in cells, a float): render reads there between two cells, and when the tape leaves a cell
 * it writes that cell again, worn by a pass (and with what was played over it while it went by, when recording). */
#define TAPE_N 108000
#define TAPE_RATE (SR / 3.0f)
#define TAPE_SCALE 24000.0f
#define N_SEG 512u                              /* the loop as the screen sees it: its level and its grime */
static int16_t tape[TAPE_N];
enum { T_EMPTY, T_REC1, T_LOOP };
static volatile uint32_t tstate, run, dub, frozen, rev, half;
static float pos, spd, segk = (float)N_SEG / (float)TAPE_N;
static volatile int32_t len;
static int32_t cell = -1, drop_left;
static float acc, wl, drop_g = 1.0f, drop_c = 1.0f;   /* a dropout's level, and the level now on its way there */
static float recg;                              /* the record head's current: up and down in a few ms, no click */
static uint32_t nacc, cur_seg = ~0u;
static volatile uint8_t env_seg[N_SEG], grime[N_SEG], gap[N_SEG];
static float wph, fph, wdrift, age_s, bend, wheel, chvol = 1.0f;
static uint32_t sustain;
/* the echo: a tape echo, at half rate in 16 bits */
#define EC_N 16384u
static int16_t ec[EC_N];
static uint32_t ec_w, ec_half;
static float ec_acc, ec_out, ec_lp;
static float dc_x, dc_y;

static volatile float vis_pos, vis_spd, vis_in, vis_out, vis_amp[NV];
static volatile uint8_t vis_note[NV];

/* ------------------------------------------------------------------------------------------------ derive */
static void derive(void)
{
    const patch_t *p = &P;
    const src_t *s;
    float w = (float)p->wear * 0.01f, m = (float)p->mix * 0.01f;
    D.src = p->source < N_SRC ? p->source : 0;
    D.sgain = SGAIN[D.src];
    s = &SRC[D.src];
    D.ka = k_of_s(time_of(p->attack) * 0.4f);
    D.kd = k_of_s(s->dec_s);
    D.kr = k_of_s(0.01f + time_of(p->release) * 0.4f);
    D.sus = s->sus;
    D.kidx = k_of_s(s->idx_s);
    D.tone = (float)p->tone * 0.01f;
    /* the wear of one pass: the level kept, the low-pass the cells go through, the hiss let in, the dropouts */
    D.keep = 1.0f - w * 0.035f;
    D.wk = 1.0f - w * 0.3f;
    D.hissw = w * (0.0004f + (float)p->hiss * 0.00003f);
    D.drop_p = w * w * 40000.0f;                 /* in 2^-32 per cell: at 100, a dropout or so a pass of the whole tape */
    D.wow = (float)p->wow * 0.00016f;
    D.flut = (float)p->flutter * 0.00004f;
    D.hiss = (float)p->hiss * 0.0004f;
    D.speed = (float)(p->speed < 25u ? 25u : p->speed) * 0.01f;
    D.rec = (float)p->reclvl * 0.012f;
    D.gdry = m < 0.5f ? 1.0f : 2.0f - 2.0f * m;
    D.gtape = m > 0.5f ? 1.0f : 2.0f * m;
    D.sat = 1.0f + (float)p->sat * 0.025f;
    D.satn = 1.0f / (1.0f + (float)p->sat * 0.006f);
    D.echo = (float)p->echo * 0.006f;
    D.fb = (float)p->feedbk * 0.0085f;
    D.ec_len = (uint32_t)((0.06f + (float)p->time * 0.0068f) * SR * 0.5f);
    if (D.ec_len > EC_N - 4u) D.ec_len = EC_N - 4u;
    D.kage = k_of_s(1.0f / (6.2832f * (13000.0f - (float)p->age * 115.0f))) * 3.0f;   /* at the tape's rate */
    if (D.kage > 1.0f) D.kage = 1.0f;
}

/* ------------------------------------------------------------------------------------------------ the voices */
static void v_start(voice_t *v, uint32_t note, uint32_t vel)
{
    if (v->stage) {
        tail_l += v->out * (1.0f - v->pan);
        tail_r += v->out * (1.0f + v->pan);
        v->amp = 0.0f;
        v->lp = 0.0f;
    }
    v->out = 0.0f;
    v->key = (uint8_t)note;
    v->vel = 0.3f + 0.7f * (float)vel * (1.0f / 127.0f);
    v->age = ++age_ctr;
    v->stage = 1;
    v->sus = 0;
    v->ienv = 1.0f;
    v->ph = v->mph = 0.0f;
    v->ph2 = 0.37f;
    v->pan = clampf(((float)note - 60.0f) * (1.0f / 40.0f), -0.6f, 0.6f);
    v->amp = 0.0f;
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
    for (i = 0; i < NV; i++)
        if (vo[i].key == note && vo[i].stage && vo[i].stage != 4u) {
            if (sustain) vo[i].sus = 1; else vo[i].stage = 4;
        }
}
static void all_voices_off(void)
{
    uint32_t i;
    for (i = 0; i < NV; i++) if (vo[i].stage) vo[i].stage = 4;
}

/* ------------------------------------------------------------------------------------------------ the deck */
static void tape_clear(void)
{
    uint32_t i;
    uint32_t *t = (uint32_t *)tape;
    for (i = 0; i < TAPE_N / 2u; i++) t[i] = 0;
    for (i = 0; i < N_SEG; i++) { env_seg[i] = 0; grime[i] = 0; gap[i] = 0; }
    pos = 0.0f;
    len = 0;
    cell = -1;
    acc = 0.0f;
    nacc = 0;
    wl = 0.0f;
    drop_left = 0;
    drop_c = 1.0f;
    recg = 0.0f;
    segk = (float)N_SEG / (float)TAPE_N;
}
static void close_loop(void)
{
    int32_t l = ifloor(pos);
    if (l < 1470) l = 1470;                     /* a tenth of a second at least */
    if (l > TAPE_N) l = TAPE_N;
    len = l;
    segk = (float)N_SEG / (float)l;
    tstate = T_LOOP;
    dub = 0;
    while (pos >= (float)len) pos -= (float)len;
    cell = -1;
}
static void events(void)
{
    while (evr != evw) {
        uint32_t k = evq[evr & 63u].k, a = evq[evr & 63u].a, b = evq[evr & 63u].b, i;
        evr++;
        switch (k) {
        case EV_ON: trig(a, b); break;
        case EV_OFF: untrig(a); break;
        case EV_SUS:
            sustain = a;
            if (!a) for (i = 0; i < NV; i++) if (vo[i].sus && vo[i].stage) { vo[i].sus = 0; vo[i].stage = 4; }
            break;
        case EV_REC:
            if (tstate == T_EMPTY) {
                tape_clear();
                tstate = T_REC1;
                run = 1; dub = 1; frozen = 0; rev = 0;
                spd = D.speed * (half ? 0.5f : 1.0f);   /* the first take starts at speed: no spin-up in it */
            } else if (tstate == T_REC1) close_loop();
            else { dub = !dub; if (dub) { frozen = 0; run = 1; } }
            break;
        case EV_PLAY:
            if (tstate == T_REC1) close_loop();
            else run = !run;
            break;
        case EV_FREEZE:
            if (tstate == T_REC1) close_loop();     /* in the first take: the loop closes there, and stays */
            frozen = !frozen;
            if (frozen) dub = 0;
            break;
        case EV_REV: if (tstate != T_REC1) rev = !rev; break;
        case EV_HALF: half = !half; break;
        case EV_CLEAR: tape_clear(); tstate = T_EMPTY; run = 0; dub = 0; frozen = 0; break;
        case EV_ALLOFF: all_voices_off(); sustain = 0; break;
        default: break;
        }
    }
}
/* the tape leaves cell c: write it again, one pass older, with what was played while it went by */
static void write_cell(int32_t c)
{
    float old, v, in = 0.0f;
    uint32_t sg;
    int writing_in;
    if (c < 0 || c >= TAPE_N) { acc = 0.0f; nacc = 0; return; }
    recg += ((dub ? 1.0f : 0.0f) - recg) * 0.03f;
    if (recg < 0.001f || frozen) recg = 0.0f;
    writing_in = recg > 0.0f && nacc;
    if (writing_in) in = acc / (float)nacc * recg;
    acc = 0.0f;
    nacc = 0;
    sg = (uint32_t)((float)c * segk);
    if (sg >= N_SEG) sg = N_SEG - 1u;
    if (sg != cur_seg) {                        /* a new stretch of the loop: its level is measured again */
        cur_seg = sg;
        env_seg[sg] = 0;
        if (!frozen && D.keep < 1.0f && grime[sg] < 250u && (rnd() >> 24) < (uint32_t)(P.wear >> 1)) grime[sg]++;
    }
    if (frozen || (!writing_in && D.keep >= 1.0f && tstate != T_REC1)) {
        int32_t lv = tape[c] < 0 ? -tape[c] : tape[c];
        lv >>= 7;
        if (lv > env_seg[sg]) env_seg[sg] = (uint8_t)(lv > 255 ? 255 : lv);
        return;
    }
    old = (float)tape[c] * (1.0f / TAPE_SCALE);
    wl += (old - wl) * D.wk;                    /* the wear's low-pass, along the tape */
    v = wl * D.keep;
    if (D.keep < 1.0f) {
        v += noise() * D.hissw;
        if (drop_left > 0) { drop_left--; if (!gap[sg]) gap[sg] = 1; }
        else if (rnd() < (uint32_t)D.drop_p) {  /* a dropout: the oxide gone, for a few ms .. a tenth of a second */
            drop_left = 60 + (int32_t)(rnd() >> 21);
            drop_g = 0.15f + 0.5f * (float)(rnd() >> 8) * (1.0f / 16777216.0f);
            if (gap[sg] < 8u) gap[sg]++;
        }
        drop_c += ((drop_left > 0 ? drop_g : 1.0f) - drop_c) * 0.03f;   /* its edges soft: a dip, not a click */
        v *= drop_c;
    }
    if (writing_in) v = sat(v + in * D.rec);
    v = clampf(v, -1.3f, 1.3f) * TAPE_SCALE;
    tape[c] = (int16_t)(v >= 0.0f ? v + 0.5f : v - 0.5f);
    {
        int32_t lv = tape[c] < 0 ? -tape[c] : tape[c];
        lv >>= 7;
        if (lv > env_seg[sg]) env_seg[sg] = (uint8_t)(lv > 255 ? 255 : lv);
    }
}
FI float tape_read(float p)
{
    int32_t i0, i1, l = len;
    float f, a, b;
    if (tstate == T_REC1) l = TAPE_N;
    if (l <= 1) return 0.0f;
    i0 = ifloor(p);
    f = p - (float)i0;
    if (i0 < 0) i0 += l;
    if (i0 >= l) i0 -= l;
    i1 = i0 + 1;
    if (i1 >= l) i1 = 0;
    a = (float)tape[i0];
    b = (float)tape[i1];
    return (a + (b - a) * f) * (1.0f / TAPE_SCALE);
}

/* ------------------------------------------------------------------------------------------------ render */
static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j;
    float tgt, mod, cps, headg, bendf = fexp2(bend), pk_in = 0.0f, pk_out = 0.0f;
    const src_t *s = &SRC[D.src];
    /* the voices: their pitch for the block */
    for (j = 0; j < NV; j++) {
        voice_t *v = &vo[j];
        if (!v->stage) continue;
        v->inc = note_hz((float)v->key) * (1.0f / SR);
        if (v->inc > 0.45f) v->inc = 0.45f;
    }
    /* the motor: it runs at the speed asked for, varied by the joystick, and takes its time to get there */
    tgt = run ? (rev ? -1.0f : 1.0f) * D.speed * (half ? 0.5f : 1.0f) * bendf : 0.0f;
    tgt = clampf(tgt, -2.9f, 2.9f);
    spd += (tgt - spd) * (run ? 0.006f : 0.0035f);
    if (!run && fabsf_(spd) < 0.002f) spd = 0.0f;
    /* wow (the capstan, slow and a little wandering) and flutter (fast) */
    wdrift += (noise() * 0.5f - wdrift) * 0.002f;
    wph = wrapa(wph + (0.55f + wdrift) * (float)BLK / SR);
    fph = wrap1(fph + 7.3f * (float)BLK / SR);
    mod = 1.0f + (D.wow + wheel * 0.02f) * fsin1(wph) + D.flut * fsin1(fph);
    cps = spd * mod * (1.0f / 3.0f);            /* cells a frame */
    headg = clampf(fabsf_(spd) * 12.0f, 0.0f, 1.0f);   /* a head hears the tape move: silent as it comes to rest */
    for (i = 0; i < n; i++) {
        float dry = 0.0f, dl = 0.0f, dr = 0.0f, t = 0.0f, l, r, e;
        int32_t c;
        for (j = 0; j < NV; j++) {
            voice_t *v = &vo[j];
            float x;
            if (!v->stage) continue;
            /* the envelope */
            if (v->stage == 1u) { v->amp += (1.15f - v->amp) * D.ka; if (v->amp >= 1.0f) { v->amp = 1.0f; v->stage = 2; } }
            else if (v->stage == 2u) { v->amp += (D.sus - v->amp) * D.kd; if (D.sus <= 0.0f && v->amp < 0.0005f) v->stage = 0; }
            else if (v->stage == 4u) { v->amp -= v->amp * D.kr; if (v->amp < 0.0003f) { v->stage = 0; v->amp = 0.0f; continue; } }
            v->ph = wrap1(v->ph + v->inc);
            if (s->kind == K_FM) {
                float idx = s->idx * (0.2f + 1.6f * D.tone) * v->ienv * (0.5f + 0.5f * v->vel);
                v->ienv -= v->ienv * D.kidx;
                v->mph = wrap1(v->mph + v->inc * s->ratio);
                x = fsin1(wrapa(v->ph + idx * fsin1(v->mph)));
                if (s->tine > 0.0f) {           /* the tine's ping: a high partial gone in a moment */
                    v->ph2 = wrapa(v->ph2 + v->inc * 7.0f);
                    x += fsin1(v->ph2) * s->tine * v->ienv * v->ienv * D.tone;
                }
            } else if (s->kind == K_ORGAN) {
                float p2 = frac(v->ph * 2.0f), p3 = frac(v->ph * 3.0f), p4 = frac(v->ph * 4.0f);
                x = fsin1(v->ph) * 0.6f + D.tone * (fsin1(p2) * 0.4f + fsin1(p3) * 0.3f + fsin1(p4) * 0.22f);
                if (v->ienv > 0.01f) { x += noise() * v->ienv * 0.15f * D.tone; v->ienv *= 0.996f; }
            } else {
                float i2 = v->inc * 1.0058f, f;
                v->ph2 = wrap1(v->ph2 + i2);
                x = (saw(v->ph, v->inc, 1.0f / v->inc) + saw(v->ph2, i2, 1.0f / i2)) * 0.4f;
                f = 0.02f + D.tone * D.tone * 0.5f;
                v->lp += (x - v->lp) * f;
                x = v->lp;
            }
            x *= v->amp * v->vel * 0.28f * D.sgain;
            v->out = x;
            dry += x;
            dl += x * (1.0f - v->pan);
            dr += x * (1.0f + v->pan);
        }
        dry += (tail_l + tail_r) * 0.5f;
        dl += tail_l;
        dr += tail_r;
        tail_l *= 0.994f;
        tail_r *= 0.994f;
        /* the tape: the heads move, the cell they leave is written again */
        if (cps != 0.0f && tstate != T_EMPTY) {
            acc += dry;
            nacc++;
            pos += cps;
            if (tstate == T_LOOP) {
                if (pos >= (float)len) pos -= (float)len;
                else if (pos < 0.0f) pos += (float)len;
            } else if (pos >= (float)(TAPE_N - 2)) close_loop();
            else if (pos < 0.0f) pos = 0.0f;
            c = ifloor(pos);
            if (c != cell) { write_cell(cell); cell = c; }
            t = tape_read(pos);
            age_s += (t - age_s) * D.kage;
            t = age_s + noise() * D.hiss * fabsf_(spd > 1.0f ? 1.0f : spd);
            t = sat(t * D.sat) * D.satn * headg;
        } else if (tstate == T_EMPTY && cps != 0.0f) {
            t = noise() * D.hiss * 0.5f * fabsf_(spd > 1.0f ? 1.0f : spd);   /* blank tape: just its hiss */
        }
        if (fabsf_(dry) > pk_in) pk_in = fabsf_(dry);
        if (fabsf_(t) > pk_out) pk_out = fabsf_(t);
        /* the echo, a tape echo's: darker each time round */
        if (!ec_half) {
            uint32_t rp = (ec_w - D.ec_len) & (EC_N - 1u);
            float fb = (float)ec[rp] * (1.0f / 16384.0f);
            ec_out = fb;
            ec_lp += (fb - ec_lp) * 0.45f;
            ec_acc += (dry * 0.6f + t) * D.echo;
            ec[ec_w] = (int16_t)(clampf(ec_acc * 0.5f + sat(ec_lp * D.fb), -1.9f, 1.9f) * 16384.0f);
            ec_w = (ec_w + 1u) & (EC_N - 1u);
            ec_acc = 0.0f;
        } else ec_acc += (dry * 0.6f + t) * D.echo;
        ec_half ^= 1u;
        e = ec_out;
        l = (dl * D.gdry + t * D.gtape + e * 0.9f) * chvol;
        r = (dr * D.gdry + t * D.gtape + e * 0.7f) * chvol;
        /* a DC block over all of it */
        {
            float m = (l + r) * 0.5f, y = m - dc_x + 0.995f * dc_y;
            dc_x = m; dc_y = y;
            l += y - m; r += y - m;
        }
        out[2 * i] += (int32_t)(sat(l) * 30000.0f);
        out[2 * i + 1u] += (int32_t)(sat(r) * 30000.0f);
    }
    vis_pos = pos;
    vis_spd = spd;
    if (pk_in > vis_in) vis_in = pk_in; else vis_in *= 0.97f;
    if (pk_out > vis_out) vis_out = pk_out; else vis_out *= 0.97f;
    for (j = 0; j < NV; j++) { vis_amp[j] = vo[j].stage ? vo[j].amp * vo[j].vel : 0.0f; vis_note[j] = vo[j].key; }
}
#ifdef NASTRO_PROFILE
static volatile uint32_t prof_us, prof_max;
#endif
/* denormals: a filter or an effect left ringing down to nothing sinks into numbers the FPU takes many cycles
 * over; once a block, what is that small becomes 0 */
FI float dnz(float x) { return x > -1e-15f && x < 1e-15f ? 0.0f : x; }
static void flush_states(void)
{
    ec_lp = dnz(ec_lp);
    tail_l = dnz(tail_l);
    tail_r = dnz(tail_r);
    age_s = dnz(age_s);
    wl = dnz(wl);
    dc_x = dnz(dc_x);
    dc_y = dnz(dc_y);
    vis_in = dnz(vis_in);
    vis_out = dnz(vis_out);
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o;
#ifdef NASTRO_PROFILE
    uint32_t t0 = H->ticks();
#endif
    if (derived_rev != patch_rev) { derived_rev = patch_rev; derive(); }
    events();
    flush_states();
    for (o = 0; o < n; o += BLK) block(out + 2u * o, n - o < BLK ? n - o : BLK);
#ifdef NASTRO_PROFILE
    {
        uint32_t us = (H->ticks() - t0) / 24u;
        prof_us = us;
        if (us > prof_max) prof_max = us;
    }
#endif
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x3154534Eu                   /* "NST1" */
#define BANK_MAGIC 0x4254534Eu                  /* "NSTB" */
static struct { uint32_t magic; uint8_t preset, oct, page, next; patch_t p; } set;   /* next: the USER slot SAVE takes next (bits 0, 1), those it took (2..5) */
static struct { uint32_t magic; patch_t p[N_USER]; } bank;
static uint32_t save_slot(void);
static uint32_t dirty, t_save, t_name, t_erase;
enum { PG_SOURCE, PG_TAPE, PG_DECK, PG_SPACE, N_PAGES };
static void touched(void) { dirty = 1; t_save = H->ms(); patch_rev++; }
static void show_name(void)
{
    static char s[32];
    char *d = s;
    const char *a = "NASTRO ";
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
#define C_CREAM HB_RGB(238, 222, 190)
#define C_PAPER HB_RGB(226, 208, 168)
#define C_INK HB_RGB(70, 42, 26)
#define C_WALNUT HB_RGB(70, 42, 24)
#define C_WALNUT_D HB_RGB(40, 24, 14)
#define C_MUSTARD HB_RGB(214, 170, 70)
#define C_ORANGE HB_RGB(226, 122, 58)
#define C_TEAL HB_RGB(80, 150, 140)
#define C_GREY HB_RGB(190, 172, 140)
#define C_DIM HB_RGB(96, 70, 48)
#define C_RED HB_RGB(236, 52, 36)
#define SW(c) ((uint16_t)(((uint32_t)(c) >> 8) | ((uint32_t)(c) << 8)))   /* as blit() takes it */
static const uint16_t BAR_C[4] = {HB_RGB(226, 122, 58), HB_RGB(214, 170, 70), HB_RGB(80, 150, 140), HB_RGB(238, 222, 190)};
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
FI uint16_t sepia(uint16_t c)                  /* an old photograph's: the light of c, in brown */
{
    uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u, y = r * 2u + g + b * 2u / 3u;   /* 0..~126 */
    uint32_t rr = y * 31u / 110u, gg = y * 52u / 126u, bb = y * 18u / 126u;
    if (rr > 31u) rr = 31u;
    return (uint16_t)(rr << 11 | gg << 5 | bb);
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
};
static const uint8_t *glyph(char c)
{
    if (c >= 'A' && c <= 'Z') return FONT[c - 'A' + 1];
    return FONT[0];
}
static uint32_t slen(const char *s) { uint32_t n = 0; while (s[n]) n++; return n; }
/* the font's cell (col, row) of a string: lit? (6 columns a character, the sixth empty) */
static uint32_t lit(const char *s, uint32_t len, int32_t col, int32_t row)
{
    if (col < 0 || row < 0 || row > 6 || (uint32_t)col >= len * 6u || col % 6 == 5) return 0;
    return glyph(s[col / 6])[col % 6] >> row & 1u;
}
FI uint32_t hash2(uint32_t a, uint32_t b)
{
    uint32_t h = a * 2654435761u ^ b * 40503u;
    h ^= h >> 15;
    h *= 2246822519u;
    return h ^ (h >> 13);
}

/* ------------------------------------------------------------------------------------------------ the intro */
static uint16_t strip[240 * 16];               /* a strip of the screen, drawn here, then blit() */
static uint16_t palc[16];
#define SPL_LEN 5200u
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
static uint32_t splash_on, splash_t0, splash_last;
static struct { int32_t ox, lab_x, typed; uint32_t fade; } F;
FI float ease_out(float t) { t = clampf(t, 0.0f, 1.0f); return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }
FI float ease_io(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
/* the label: a strip of masking tape, torn at both ends, NASTRO on it in ballpoint capitals */
#define LB_Y 84
#define LB_H 44
#define LB_W 196
#define LB_SC 4
static const char TITLE[] = "NASTRO";
static const char SUB[] = "TAPE LOOP";
#define SUB_Y 140
#define SUB_SC 3
static void splash_params(uint32_t t)
{
    uint32_t i;
    F.fade = t < 700u ? t * 8u / 700u : t > SPL_LEN - 450u ? (SPL_LEN - t) * 8u / 450u : 8u;
    if (F.fade > 8u) F.fade = 8u;
    F.ox = (int32_t)((float)(ART_W - 240) * ease_io((float)t / (float)(SPL_LEN - 400u)));
    F.lab_x = t < 1200u ? -999 : (int32_t)(22.0f - 260.0f * (1.0f - ease_out(((float)t - 1200.0f) / 380.0f)));
    F.typed = t < 2000u ? 0 : (int32_t)((t - 2000u) / 120u + 1u);
    if (F.typed > (int32_t)sizeof SUB - 1) F.typed = (int32_t)sizeof SUB - 1;
    for (i = 0; i < 16u; i++) palc[i] = F.fade < 8u ? dimc(ART_PAL[i], F.fade) : ART_PAL[i];
}
/* 0 nothing, 1 the paper, 2 the ink, 3 the shadow under it */
FI uint32_t label_at(int32_t x, int32_t y)
{
    int32_t lx, ly, el, er;
    uint32_t h;
    for (int32_t pass = 0; pass < 2; pass++) {
        int32_t xx = x - (pass ? 3 : 0), yy = y - (pass ? 4 : 0);
        lx = xx - F.lab_x;
        ly = yy - LB_Y;
        if (ly < 0 || ly >= LB_H || lx < -6 || lx >= LB_W + 6) continue;
        h = hash2((uint32_t)ly, 77u);
        el = (int32_t)(h & 7u) - 3;             /* the torn ends */
        er = (int32_t)((h >> 4) & 7u) - 3;
        if (lx < el || lx >= LB_W + er) continue;
        if (pass) return 3u;
        {
            int32_t tx = lx - (LB_W - (int32_t)(sizeof TITLE - 1) * 6 * LB_SC + LB_SC) / 2, ty = ly - (LB_H - 7 * LB_SC) / 2;
            int32_t wob = (int32_t)((hash2((uint32_t)(tx / LB_SC), 5u) & 1u));   /* a hand's wobble */
            if (ty - wob >= 0 && lit(TITLE, sizeof TITLE - 1, tx / LB_SC, (ty - wob) / LB_SC)) return 2u;
        }
        return 1u;
    }
    return 0u;
}
FI uint32_t sub_at(int32_t x, int32_t y)       /* the typed line: 1 lit, 2 its shadow */
{
    int32_t w = (int32_t)(sizeof SUB - 1) * 6 * SUB_SC - SUB_SC, x0 = (240 - w) / 2, r;
    for (r = 1; r <= 2; r++) {
        int32_t xx = x - x0 - (r == 2 ? 2 : 0), yy = y - SUB_Y - (r == 2 ? 2 : 0), col;
        if (xx < 0 || yy < 0 || yy >= 7 * SUB_SC) continue;
        col = xx / SUB_SC;
        if (col / 6 >= F.typed) continue;
        if (lit(SUB, sizeof SUB - 1, col, yy / SUB_SC)) return (uint32_t)r;
    }
    return 0u;
}
static void splash_rows(uint32_t y0, uint32_t rows)
{
    uint32_t yy, x;
    for (yy = 0; yy < rows; yy++) {
        int32_t y = (int32_t)(y0 + yy);
        uint16_t *o = strip + yy * 240u;
        uint32_t in_l = F.lab_x > -999 && y >= LB_Y && y < LB_Y + LB_H + 4, in_s = F.typed && y >= SUB_Y && y < SUB_Y + 7 * SUB_SC + 2;
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint32_t m = 0, ai = art_ix(xi + F.ox, y);
            uint16_t c = palc[ai];
            if (in_l && (m = label_at(xi, y)) != 0u) {
                if (m == 1u) {
                    uint32_t h = hash2(x, (uint32_t)y) & 7u;
                    c = h == 0u ? C_CREAM : h == 1u ? HB_RGB(214, 194, 152) : C_PAPER;
                } else if (m == 2u) c = C_INK;
                else c = dimc(c, 3);
                if (F.fade < 8u && m != 3u) c = dimc(c, F.fade);
            } else if (in_s && (m = sub_at(xi, y)) != 0u) {
                c = m == 1u ? C_CREAM : C_WALNUT_D;
                if (F.fade < 8u) c = dimc(c, F.fade);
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
/* what the intro plays: an F major 9th, one note after another, as the label lands */
static const uint8_t JN[6] = {41, 53, 57, 60, 64, 67};
static void splash_sounds(uint32_t from, uint32_t to)
{
    uint32_t i;
    for (i = 0; i < 6u; i++) {
        uint32_t at = 1250u + i * 140u;
        if (from < at && to >= at) push(EV_ON, JN[i], i ? 80u : 95u);
    }
    if (from < 4300u && to >= 4300u) for (i = 0; i < 6u; i++) push(EV_OFF, JN[i], 0);
}

/* ------------------------------------------------------------------------------------------------ the deck */
/* rows 24..139 of the screen: the deck's top plate, brushed aluminium in walnut cheeks; two reels; the tape between
 * them going past the heads, the loop's sound on it */
#define DK_Y 24
#define DK_H 116
#define REEL_Y 50
#define REEL_R 46
#define TP_Y 100                               /* the tape's band, rows TP_Y .. TP_Y + TP_H - 1 of the deck */
#define TP_H 11
static const int32_t REEL_X[2] = {62, 178};
static uint16_t alu_row[DK_H];
static float reel_a[2], pack_f = 0.5f;
static struct { float c[3], s[3]; int32_t pr2, pr; } RL[2];
static uint32_t head_seg, deck_frozen;
static int32_t tape_shift;
static void build_alu(void)
{
    uint32_t y;
    for (y = 0; y < DK_H; y++) {
        uint32_t h = hash2(y, 3u), v = 150u + (h & 15u) + y * 30u / DK_H;   /* lighter to the bottom, the sun's */
        alu_row[y] = HB_RGB(v, v - 6u, v - 18u);
    }
}
FI float seg_d2(float px, float py, float ax, float ay, float bx, float by)
{
    float dx = bx - ax, dy = by - ay, t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy);
    t = clampf(t, 0.0f, 1.0f);
    dx = ax + t * dx - px;
    dy = ay + t * dy - py;
    return dx * dx + dy * dy;
}
FI uint16_t tape_px(int32_t x, int32_t ly)     /* the band of tape at the heads: the loop going by */
{
    int32_t sg = (int32_t)head_seg + tape_shift - (x - 120);   /* the right of the heads has been played */
    uint32_t s, h, e, g;
    int32_t mid2 = 2 * TP_Y + TP_H - 1, d2 = 2 * ly - mid2;
    uint16_t c = HB_RGB(92, 54, 30);
    if (d2 < 0) d2 = -d2;
    if (len <= 0 && tstate != T_REC1) {
        h = hash2((uint32_t)(x - tape_shift * 0), (uint32_t)ly);
        return (h & 31u) == 0u ? HB_RGB(110, 66, 38) : c;
    }
    s = (uint32_t)(sg & (int32_t)(N_SEG - 1u));
    e = (uint32_t)env_seg[s] * 5u;             /* a loud loop fills the band */
    if (e > 255u) e = 255u;
    g = grime[s];
    if (gap[s]) c = HB_RGB(150, 112, 78);       /* where the oxide came off */
    if ((uint32_t)d2 <= (e * (TP_H - 1)) >> 8) c = gap[s] ? HB_RGB(170, 130, 92) : HB_RGB(158, 104, 58);
    h = hash2(s * 13u + (uint32_t)ly, 91u);
    if ((h & 255u) < g) c = (h & 256u) ? HB_RGB(40, 24, 16) : HB_RGB(70, 44, 26);   /* the dust, the creases */
    if (ly == TP_Y || ly == TP_Y + TP_H - 1) c = dimc(c, 6);
    return c;
}
static void deck_rows(uint32_t y0, uint32_t rows, uint32_t rec_lamp)
{
    uint32_t yy, x, r;
    for (yy = 0; yy < rows; yy++) {
        int32_t ly = (int32_t)(y0 + yy);
        uint16_t *o = strip + yy * 240u, bg = alu_row[ly];
        int32_t in_band = ly >= TP_Y && ly < TP_Y + TP_H;
        for (x = 0; x < 240u; x++) {
            int32_t xi = (int32_t)x;
            uint16_t c = bg;
            int done = 0;
            if (xi < 6 || xi >= 234) {           /* the walnut cheeks */
                uint32_t gr = hash2((uint32_t)(xi * 3), (uint32_t)(ly >> 3)) & 3u;
                o[x] = SW(gr ? C_WALNUT : C_WALNUT_D);
                continue;
            }
            if ((uint32_t)(xi - 1) % 59u == 0u && ly > 104) c = dimc(bg, 6);   /* the plate's seams */
            /* the reels */
            for (r = 0; r < 2u && !done; r++) {
                int32_t dx = xi - REEL_X[r], dy = ly - REEL_Y, d2 = dx * dx + dy * dy;
                if (d2 >= REEL_R * REEL_R) {
                    if (d2 < (REEL_R + 3) * (REEL_R + 3) && dx + dy > 0) { c = dimc(bg, 5); done = 1; }   /* its shadow */
                    continue;
                }
                done = 1;
                if (d2 < 16) { c = HB_RGB(60, 58, 56); break; }   /* the spindle */
                if (d2 < 100) { c = HB_RGB(210, 206, 196); break; }  /* the hub */
                {
                    int spoke = 0, k;
                    float fx = (float)dx, fy = (float)dy;
                    for (k = 0; k < 3 && !spoke; k++) {
                        float along = fx * RL[r].c[k] + fy * RL[r].s[k], perp = fabsf_(fx * RL[r].s[k] - fy * RL[r].c[k]);
                        if (along > 0.0f && perp < 7.0f) spoke = 1;
                    }
                    if (spoke || d2 < 18 * 18 || d2 > (REEL_R - 5) * (REEL_R - 5)) {
                        int32_t sh = 6 - (dx + dy) / 18;   /* the light from the top left */
                        c = whiten(HB_RGB(150, 148, 142), (uint32_t)(sh < 0 ? 0 : sh > 7 ? 7 : sh));
                        if (d2 > (REEL_R - 2) * (REEL_R - 2)) c = HB_RGB(110, 108, 104);
                    } else if (d2 < RL[r].pr2) {
                        uint32_t ring = ((uint32_t)d2 >> 5) & 3u;   /* the pack's turns */
                        c = ring == 0u ? HB_RGB(76, 44, 24) : HB_RGB(88, 52, 30);
                        if (d2 > RL[r].pr2 - 3 * RL[r].pr) c = HB_RGB(116, 72, 40);   /* its edge, catching the light */
                    } else c = dimc(bg, 3);     /* through the reel: the deck below */
                }
            }
            if (!done) {
                /* the guides and the tape from them to the reels */
                int32_t gdx = xi < 120 ? xi - 12 : xi - 228, gdy = ly - 104;
                if (gdx * gdx + gdy * gdy < 30) c = gdx * gdx + gdy * gdy < 6 ? HB_RGB(90, 88, 84) : HB_RGB(220, 216, 206);
                else if (in_band && xi >= 12 && xi <= 228) c = tape_px(xi, ly);
                else if (ly > REEL_Y && ly < 104) {
                    uint32_t side = xi < 120 ? 0u : 1u;
                    float ax = side ? (float)(REEL_X[1] + RL[1].pr) : (float)(REEL_X[0] - RL[0].pr);
                    float bx = side ? 228.0f : 12.0f;
                    if (seg_d2((float)xi, (float)ly, ax, (float)REEL_Y, bx, 101.0f) < 2.2f) c = HB_RGB(92, 54, 30);
                }
            }
            /* the heads: a pressure pad above the tape, the head block below, the REC lamp on it */
            if (xi >= 106 && xi < 134) {
                if (ly >= 94 && ly < TP_Y) c = xi >= 112 && xi < 128 ? HB_RGB(60, 50, 44) : c;
                else if (ly >= TP_Y + TP_H && ly < DK_H) {
                    int32_t ldx = xi - 120, ldy = ly - 108;
                    (void)ldx; (void)ldy;
                    c = ly == TP_Y + TP_H ? HB_RGB(230, 228, 222) : HB_RGB(56, 52, 50);
                }
            }
            /* the REC lamp, on the plate between the reels: a chrome bezel, the red glass */
            {
                int32_t ldx = xi - 120, ldy = ly - 12, d = ldx * ldx + ldy * ldy;
                if (d < 42) c = HB_RGB(200, 196, 188);
                if (d < 24) c = rec_lamp ? C_RED : HB_RGB(80, 22, 18);
                if (rec_lamp && d < 24) {        /* lit: it glows, brighter to the middle */
                    if (d < 10) c = HB_RGB(255, 120, 90);
                    if (d < 3) c = HB_RGB(255, 230, 200);
                }
            }
            if (deck_frozen) c = sepia(c);
            o[x] = SW(c);
        }
    }
}
static void draw_deck(void)
{
    uint32_t now = H->ms(), y, r, rec_lamp;
    static uint32_t last;
    float dt = (float)(now - last) * 0.001f, sp = vis_spd, tgt;
    int32_t k;
    if (dt > 0.2f) dt = 0.2f;
    last = now;
    /* the packs: the supply's tape goes over to the take-up as the loop plays (back when it starts again) */
    if (tstate == T_LOOP && len > 0) tgt = 0.22f + 0.56f * vis_pos / (float)len;
    else if (tstate == T_REC1) tgt = 0.22f + 0.56f * vis_pos / (float)TAPE_N;
    else tgt = 0.22f;
    pack_f += (tgt - pack_f) * clampf(dt * 9.0f, 0.0f, 1.0f);
    for (r = 0; r < 2u; r++) {
        float f = r ? pack_f : 1.0f - pack_f, rr = 19.0f + 21.0f * f;
        RL[r].pr = (int32_t)rr;
        RL[r].pr2 = (int32_t)(rr * rr);
        /* the angle: the tape's speed over the pack's radius (a full reel turns slowly) */
        reel_a[r] = wrapa(reel_a[r] + sp * dt * 9.5f / rr);
        for (k = 0; k < 3; k++) {
            float a = wrapa(reel_a[r] + (float)k * (1.0f / 3.0f));
            RL[r].s[k] = fsin1(a);
            RL[r].c[k] = fsin1(wrapa(a + 0.25f));
        }
    }
    head_seg = (uint32_t)(vis_pos * segk);
    tape_shift = 0;
    rec_lamp = dub && (tstate != T_REC1 || ((now / 250u) & 1u));   /* lit while it records, blinking in the first take */
    deck_frozen = frozen;
    for (y = 0; y < DK_H; y += 16u) {
        uint32_t rows = DK_H - y < 16u ? DK_H - y : 16u;
        deck_rows(y, rows, rec_lamp);
        H->blit(0, DK_Y + (int32_t)y, 240, (int32_t)rows, strip);
    }
}

/* ------------------------------------------------------------------------------------------------ the panel's text */
typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const SRC_N[N_SRC] = {"PIANO", "FELT", "ORGAN", "STRINGS", "BELL"};
#define F_(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"SOURCE", F_(source), 0, N_SRC - 1, SRC_N}, {"TONE", F_(tone), 0, 100, 0}, {"ATTACK", F_(attack), 0, 100, 0}, {"RELEASE", F_(release), 0, 100, 0}},
    {{"WEAR", F_(wear), 0, 100, 0}, {"WOW", F_(wow), 0, 100, 0}, {"FLUTTER", F_(flutter), 0, 100, 0}, {"HISS", F_(hiss), 0, 100, 0}},
    {{"SPEED", F_(speed), 25, 200, 0}, {"REC LVL", F_(reclvl), 0, 100, 0}, {"MIX", F_(mix), 0, 100, 0}, {"SATUR", F_(sat), 0, 100, 0}},
    {{"ECHO", F_(echo), 0, 100, 0}, {"TIME", F_(time), 0, 100, 0}, {"FEEDBK", F_(feedbk), 0, 100, 0}, {"AGE", F_(age), 0, 100, 0}},
};
#undef F_
static const char *const PAGE_N[N_PAGES] = {"SOURCE", "TAPE", "DECK", "SPACE"};
static const char *const HINT_N[N_PAGES] = {"EDIT GLO ENV FX", "ALGO = WEAR", "SELECT = SPEED", "LFO TWICE = ERASE"};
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
    if (q->off == __builtin_offsetof(patch_t, speed)) { put_s(put_u(d, v), "%"); return; }
    if (q->off == __builtin_offsetof(patch_t, echo) && !v) { put_s(d, "OFF"); return; }
    put_u(d, v);
}
static char *put_time(char *p, float cells)    /* 3.2 */
{
    uint32_t ds = (uint32_t)(cells * (10.0f / TAPE_RATE));
    p = put_u(p, ds / 10u);
    *p++ = '.';
    return put_u(p, ds % 10u);
}
static uint32_t drawn_page = ~0u, drawn_vals[4], drawn_head = ~0u, t_frame, t_meter, need_full;
static void draw_head(void)
{
    char t[24], *p;
    H->fill(0, 0, 240, 23, C_WALNUT_D);
    H->text(4, 3, 90, 0, "NASTRO", C_ORANGE, 0);
    p = set.preset < N_PRESETS ? put_s(t, "") : put_s(t, "U");
    p = put_u(p, set.preset < N_PRESETS ? set.preset + 1u : set.preset - N_PRESETS + 1u);
    *p++ = ' ';
    put_s(p, P.name);
    H->text(80, 3, 156, 0, t, C_CREAM, 2);
    H->fill(0, 22, 240, 2, C_WALNUT);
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
        H->fill(x, 164, 56, 56, C_BLACK);
        H->text(x, 164, 56, 0, q->name, C_GREY, 1);
        H->text(x, 184, 56, 0, d, C_CREAM, 1);
        w = (int32_t)((v - q->lo) * 52u / (uint32_t)(q->hi - q->lo));
        H->fill(x + 2, 208, 52, 6, C_DIM);
        H->fill(x + 2, 208, w, 6, BAR_C[k]);
    }
}
/* a needle meter on cream: a pivot under it, the needle swung by v (0..1) over 100 degrees */
static void meter(int32_t x0, float v, const char *lab)
{
    float a = clampf(v, 0.0f, 1.2f) * (100.0f / 360.0f / 1.2f) - (50.0f / 360.0f), s = fsin1(wrapa(a)), c = fsin1(wrapa(a + 0.25f));
    int32_t px = x0 + 30, py = 21, i;
    H->cv_rect(x0, 1, 60, 21, C_CREAM);
    for (i = 0; i < 9; i++) {                   /* the scale's ticks, the last three red */
        float ta = (float)i * (100.0f / 8.0f / 360.0f) - (50.0f / 360.0f), ts = fsin1(wrapa(ta)), tc = fsin1(wrapa(ta + 0.25f));
        H->cv_line(px + (int32_t)(ts * 17.0f), py - (int32_t)(tc * 17.0f), px + (int32_t)(ts * 20.0f), py - (int32_t)(tc * 20.0f),
                   i >= 6 ? C_RED : C_INK);
    }
    {                                           /* its name, in the small capitals, under the scale */
        uint32_t n = slen(lab);
        int32_t cx, cy;
        for (cy = 0; cy < 7; cy++)
            for (cx = 0; cx < (int32_t)n * 6; cx++)
                if (lit(lab, n, cx, cy)) H->cv_pixel(x0 + 3 + cx, 13 + cy, C_DIM);
    }
    H->cv_line(px, py, px + (int32_t)(s * 19.0f), py - (int32_t)(c * 19.0f), C_INK);
    H->cv_rect(px - 2, py - 2, 5, 3, C_INK);
}
static void draw_meters(void)
{
    char t[24], *p;
    const char *st;
    uint16_t sc;
    H->cv_begin(240, 24, C_WALNUT_D);
    meter(4, vis_in * 1.6f, "IN");
    meter(176, vis_out * 1.6f, "TAPE");
    if (t_erase && H->ms() - t_erase < 2500u) { st = "ERASE"; sc = C_RED; }
    else if (tstate == T_EMPTY) { st = "BLANK"; sc = C_GREY; }
    else if (tstate == T_REC1) { st = "REC"; sc = C_RED; }
    else if (!run) { st = "STOP"; sc = C_GREY; }
    else if (frozen) { st = "FROZEN"; sc = C_TEAL; }
    else if (dub) { st = "DUB"; sc = C_RED; }
    else { st = rev ? "REVERSE" : "PLAY"; sc = C_MUSTARD; }
    H->cv_text(68, -2, 0, st, sc);
    p = t;
    if (tstate == T_EMPTY) p = put_s(p, "7.3S TAPE");
    else {
        p = put_time(p, vis_pos);
        *p++ = '/';
        p = put_time(p, tstate == T_REC1 ? (float)TAPE_N : (float)len);
    }
    if (half) p = put_s(p, " H");
    (void)p;
    H->cv_text(68, 8, 0, t, C_CREAM);
    H->cv_blit(0, DK_Y + DK_H);
}
static void draw_foot(void)
{
    H->fill(0, 220, 240, 20, C_WALNUT_D);
    H->text(4, 222, 100, 0, PAGE_N[set.page], C_ORANGE, 0);
    H->text(96, 222, 140, 0, t_erase && H->ms() - t_erase < 2500u ? "LFO AGAIN = ERASE" : HINT_N[set.page], C_GREY, 2);
}
static uint8_t key_held[27];
static void leds(void)
{
    static const uint8_t PAGE_BTN[N_PAGES] = {HB_BTN_EDIT, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_FX};
    uint32_t i, base = 53u + 12u * set.oct - 24u, blink = (H->ms() / 250u) & 1u;
    static const uint8_t USED[] = {HB_BTN_EDIT, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_FX, HB_BTN_LFO, HB_BTN_SEQ, HB_BTN_PLAY,
                                   HB_BTN_REC, HB_BTN_ARP, HB_BTN_SAVE, HB_BTN_SEL, HB_BTN_OCT_DOWN, HB_BTN_OCT_UP};
    for (i = 0; i < sizeof USED; i++) {
        uint32_t b = USED[i], on = b == PAGE_BTN[set.page] || (b == HB_BTN_PLAY && run) ||
                                   (b == HB_BTN_REC && dub && (tstate != T_REC1 || blink)) || (b == HB_BTN_ARP && frozen) ||
                                   (b == HB_BTN_SEQ && rev) || (b == HB_BTN_SEL && half) ||
                                   (b == HB_BTN_LFO && t_erase && blink);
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
    uint32_t now = H->ms();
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
        push(EV_ALLOFF, 0, 0);
        splash_on = 0;
        full = 1;
        t_name = now;
    }
    if (t_erase && now - t_erase >= 2500u) { t_erase = 0; drawn_page = ~0u; }
    if (need_full) { need_full = 0; full = 1; }
    if (full) { H->fill(0, 0, 240, 240, C_BLACK); drawn_head = drawn_page = ~0u; t_frame = 0; }
    if (drawn_head != set.preset + (patch_rev << 8)) { drawn_head = set.preset + (patch_rev << 8); draw_head(); }
    if (drawn_page != set.page) {
        uint32_t k;
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        H->fill(0, 162, 240, 58, C_BLACK);
        draw_foot();
    }
    draw_params();
    if (now - t_frame >= 45u) {
        t_frame = now;
        if (HB_HOST_HAS(H, blit)) draw_deck();
        leds();
    }
    if (now - t_meter >= 60u) { t_meter = now; draw_meters(); }
#ifdef NASTRO_PROFILE
    {
        char t[16];
        put_s(put_u(t, prof_max), "US");
        H->fill(150, 3, 70, 16, C_WALNUT_D);
        H->text(150, 3, 70, 0, t, C_RED, 0);
    }
#endif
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
        if (id != HB_BTN_LFO && t_erase) { t_erase = 0; drawn_page = ~0u; }
        switch (id) {
        case HB_BTN_EDIT: set.page = PG_SOURCE; break;
        case HB_BTN_GLO: set.page = PG_TAPE; break;
        case HB_BTN_ENV: set.page = PG_DECK; break;
        case HB_BTN_FX: set.page = PG_SPACE; break;
        case HB_BTN_PLAY: push(EV_PLAY, 0, 0); return;
        case HB_BTN_REC: push(EV_REC, 0, 0); return;
        case HB_BTN_ARP: push(EV_FREEZE, 0, 0); return;
        case HB_BTN_SEQ: push(EV_REV, 0, 0); return;
        case HB_BTN_SEL: push(EV_HALF, 0, 0); return;
        case HB_BTN_LFO:
            if (t_erase && H->ms() - t_erase < 2500u) { push(EV_CLEAR, 0, 0); t_erase = 0; }
            else t_erase = (H->ms() - 1u) | 1u;     /* never 0, never ahead of now: ahead, it ran out at once */
            drawn_page = ~0u;
            return;
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "nastro: saved" : "nastro: save failed");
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
            int32_t v = (int32_t)P.wear + arg;
            P.wear = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_TAPE;
            touched();
            return;
        }
        case HB_ENC_SELECT: {
            int32_t v = (int32_t)P.speed + arg * 5;
            P.speed = (uint8_t)(v < 25 ? 25 : v > 200 ? 200 : v);
            set.page = PG_DECK;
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
    case 0xE0: bend = (float)(int32_t)((d1 | d2 << 7) - 8192u) * (1.0f / 8192.0f); break;   /* an octave either way */
    case 0xC0: if (d1 < N_PRESETS + N_USER) load_preset(d1); break;
    case 0xB0:
        switch (d1) {
        case 1: wheel = (float)d2 * (1.0f / 127.0f); break;
        case 7: chvol = (float)d2 * (1.0f / 100.0f); break;
        case 64: push(EV_SUS, d2 >= 64u, 0); break;
        case 74: set_cc(__builtin_offsetof(patch_t, tone), d2, 100u); break;
        case 120: case 123: push(EV_ALLOFF, 0, 0); break;
        default: break;
        }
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
    build_alu();
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) bank.p[i] = PRESETS[i];
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.preset = 0;
        set.oct = 2;
        set.page = PG_TAPE;
        set.p = PRESETS[0];
    }
    for (i = 0; i < N_USER; i++) patch_fix(&bank.p[i]);
    patch_fix(&set.p);
    if (set.page >= N_PAGES) set.page = PG_TAPE;
    if (set.oct > 4u) set.oct = 2;
    if (set.preset >= N_PRESETS + N_USER) set.preset = 0;
    P = set.p;
    P.name[12] = 0;
    if (P.source >= N_SRC) P.source = 0;
    if (P.speed < 25u || P.speed > 200u) P.speed = 100;
    derive();
    derived_rev = patch_rev;
    tape_clear();
    tstate = T_EMPTY; run = 0; dub = 0; frozen = 0; rev = 0; half = 0; spd = 0.0f; dirty = 0;
    splash_on = 1;
    splash_t0 = H->ms();
    splash_last = 0;
    t_name = H->ms();
    show_name();
    H->log("nastro: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); run = 0; }

HB_DESC = {HB_ABI, "NASTRO", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_ASK, midi};
