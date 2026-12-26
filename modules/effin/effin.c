/* SPDX-License-Identifier: GPL-3.0-only */
/* EFFIN GUITARS: an electric guitar for fm1-dock, made for Emuwave.
 *
 * Six strings (plucked-string models: a delay line a period long, a loop filter, the pick's shape and where the
 * pickups sit on the string), into a pedalboard and an amp: COMP, WAH, DRIVE, PHASER, then the amp (two gain stages,
 * BASS MID TREBLE, PRESENCE, the power stage), the cabinet, a noise GATE, then FLANGER, CHORUS, TREMOLO, DELAY and
 * REVERB. Twelve styles on PRESETS.
 *
 * The panel (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list):
 *   Keys          play (OCT- / OCT+ the octave; the lowest key starts on F2, near the guitar's low E)
 *   ALGORITHM     BEND, on every page: turn it up while you hold a note to bend it (a quarter tone a click), down for
 *                 the whammy. Let go of every key and it springs back. The mod wheel, the keys' pressure and the
 *                 VIBRATO knob shake the note
 *   SELECT        the WAH pedal, on every page (down to 0: the wah off)
 *   EDIT GUITAR   PICKUP (NECK N+M MIDDLE M+B BRIDGE HB NECK HB BRIDGE), PICK, SUSTAIN, MUTE (palm mute)
 *   SEQ  PLAY     MODE (POLY LEGATO POWER OCTAVES), STRUM, RING, VIBRATO
 *   GLO  AMP      GAIN, BASS, MID, TREBLE
 *   ENV  CAB      CAB (DI 1X12 2X12 4X12), PRESENCE, GATE, LEVEL
 *   FX   STOMP    COMP, DRIVE, WAH, TOUCH (the wah follows how hard you play: an auto-wah)
 *   LFO  MOD      CHORUS, FLANGER, PHASER, TREMOLO
 *   ARP  SPACE    DELAY, TIME, FEEDBACK, REVERB              SCL taps the delay's time
 *   REC           held: palm mute.   PLAY: the solo BOOST.   PRESETS: the style; SAVE: into a USER slot
 * MIDI: notes, the pitch wheel (+-2), CC 1 vibrato, CC 4 / CC 11 the wah pedal, CC 64 let ring, CC 7 volume,
 * channel pressure vibrato, PC the style.
 *
 * The screen: at power-on a painted electric guitar lights up zone by zone with the lick it plays,
 * electric arcs run over it, then EFFIN GUITARS (any key skips it). Then the guitar again, lit by the notes, with
 * arcs as hot as the gain, the bend, and the pedalboard.
 *
 * Floats (single precision, the FPU's), no double, no libm. */
#include <stdint.h>
#include "hb_module.h"
#include "effin_art.h"

#define SR 44100.0f
#define NV 6
#define BLK 16
#define PI 3.14159265f
#define FI static inline __attribute__((always_inline))
#define DNZ 1e-18f                               /* in each feedback loop: never down into denormals */

/* ------------------------------------------------------------------------------------------------ the patch */
enum { PU_NECK, PU_NM, PU_MID, PU_MB, PU_BRIDGE, PU_HBN, PU_HBB, N_PU };
enum { MD_POLY, MD_LEGATO, MD_POWER, MD_OCT, N_MD };
enum { CB_DI, CB_1X12, CB_2X12, CB_4X12, N_CB };
typedef struct {
    uint8_t pickup, pick, sustain, mute;
    uint8_t mode, strum, ring, vibrato;
    uint8_t gain, bass, mid, treble;
    uint8_t cab, presence, gate, level;
    uint8_t comp, drive, wah, touch;
    uint8_t chorus, flanger, phaser, trem;
    uint8_t delay, time, feedbk, reverb;
    char name[13];
} patch_t;
#define N_PRESETS 12
#define N_USER 4
static const patch_t PRESETS[N_PRESETS] = {
    /* pickup     pck sus mut  mode       str rng vib  gain bas mid tre  cab      prs gat lev  cmp drv wah tch  cho flg pha trm  dly tim fbk rev */
    {PU_NM,       50, 55, 0,   MD_POLY,   25, 45, 0,   12,  55, 50, 60,  CB_2X12, 55, 0,  74,  35, 0,  0,  0,   40, 0,  0,  0,   20, 42, 25, 35, "CLEAN"},
    {PU_BRIDGE,   60, 60, 0,   MD_POLY,   15, 30, 10,  48,  55, 60, 60,  CB_4X12, 60, 0,  66,  0,  0,  0,  0,   0,  0,  0,  0,   0,  40, 20, 20, "CRUNCH"},
    {PU_HBB,      65, 70, 0,   MD_POWER,  10, 25, 25,  66,  60, 65, 58,  CB_4X12, 60, 15, 62,  0,  30, 0,  0,   0,  0,  0,  0,   15, 50, 25, 20, "ROCK"},
    {PU_HBB,      75, 75, 20,  MD_POWER,  5,  5,  20,  90,  70, 30, 65,  CB_4X12, 70, 45, 68,  0,  55, 0,  0,   0,  0,  0,  0,   0,  40, 20, 15, "HEAVY METAL"},
    {PU_NECK,     45, 70, 0,   MD_POLY,   20, 40, 40,  45,  55, 65, 50,  CB_1X12, 45, 0,  66,  15, 40, 0,  0,   0,  0,  0,  0,   10, 34, 15, 35, "BLUES"},
    {PU_MB,       70, 30, 25,  MD_POLY,   5,  10, 0,   15,  45, 55, 70,  CB_2X12, 65, 0,  74,  70, 0,  55, 75,  0,  0,  0,  0,   0,  30, 20, 15, "FUNK"},
    {PU_HBN,      25, 55, 0,   MD_POLY,   30, 50, 0,   8,   60, 45, 30,  CB_1X12, 30, 0,  77,  20, 0,  0,  0,   0,  0,  0,  0,   0,  40, 20, 30, "JAZZ"},
    {PU_BRIDGE,   70, 55, 0,   MD_POLY,   10, 35, 0,   20,  50, 50, 70,  CB_2X12, 65, 0,  70,  0,  0,  0,  0,   0,  0,  0,  55,  0,  40, 20, 75, "SURF"},
    {PU_HBB,      70, 70, 0,   MD_POWER,  15, 30, 10,  60,  70, 45, 55,  CB_4X12, 55, 20, 66,  0,  90, 0,  0,   0,  0,  0,  0,   0,  40, 20, 15, "GRUNGE"},
    {PU_HBB,      60, 90, 0,   MD_LEGATO, 0,  40, 55,  80,  55, 60, 60,  CB_4X12, 65, 25, 60,  30, 35, 0,  0,   35, 0,  0,  0,   45, 46, 40, 35, "80S LEAD"},
    {PU_MID,      40, 75, 0,   MD_POLY,   35, 80, 15,  15,  45, 50, 60,  CB_2X12, 50, 0,  68,  20, 0,  0,  0,   70, 0,  0,  20,  55, 48, 55, 85, "DREAM POP"},
    {PU_HBB,      65, 70, 0,   MD_POLY,   10, 25, 20,  62,  45, 70, 55,  CB_4X12, 55, 15, 62,  0,  20, 38, 0,   0,  0,  0,  0,   10, 36, 20, 20, "MONEY WAH"},
};
#define DEF_PRESET 2u                           /* ROCK, the first time */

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
FI float fabsf_(float x) { return x < 0.0f ? -x : x; }
FI float sat(float x)                           /* a soft clip: x - 4/27 x^3, flat at +-1.5 */
{
    if (x > 1.5f) return 1.0f;
    if (x < -1.5f) return -1.0f;
    return x - 0.148148f * x * x * x;
}
FI float tanh_r(float x)                        /* tanh, near enough, flat at +-3 */
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    return x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
}
FI float fsin1(float t)                         /* sin(2 pi t) for t in [0, 1), a little rounded */
{
    float x = t < 0.25f ? t * 4.0f : t < 0.75f ? 2.0f - t * 4.0f : t * 4.0f - 4.0f;
    return x * (1.5f - 0.5f * x * x);
}
FI float wrap1(float t) { return t >= 1.0f ? t - 1.0f : t; }
static float sin_s(float x)                     /* sin x, |x| <= pi / 2 */
{
    float x2 = x * x;
    return x * (1.0f - x2 * (1.0f / 6.0f - x2 * (1.0f / 120.0f - x2 * (1.0f / 5040.0f))));
}
static float cos_s(float x)                     /* cos x, |x| <= pi / 2 */
{
    float x2 = x * x;
    return 1.0f - x2 * (0.5f - x2 * (1.0f / 24.0f - x2 * (1.0f / 720.0f)));
}
FI float em1(float x)                          /* 1 - e^-x. By its series when x is small: fexp2 is 0.08 % off just under 0,
                                                 * which made every time over 30 ms come out as 30 ms */
{
    if (x < 0.1f) return x * (1.0f - x * (0.5f - x * 0.1666667f));
    return 1.0f - fexp2(-1.442695f * x);
}
FI float k_of_s(float sec)                      /* a one-pole's coefficient for a time constant, per sample */
{
    if (sec < 0.00001f) return 1.0f;
    return em1(1.0f / (sec * SR));
}
FI float k_of_hz(float hz, float rate) { return em1(6.2831853f * hz / rate); }
static float fsqrt(float x)
{
    fu_t u;
    if (x <= 0.0f) return 0.0f;
    u.f = x;
    u.i = 0x1FBD1DF5 + (u.i >> 1);
    u.f = 0.5f * (u.f + x / u.f);
    return 0.5f * (u.f + x / u.f);
}
FI int32_t ifloor(float x) { int32_t i = (int32_t)x; return (float)i > x ? i - 1 : i; }
static uint32_t seed = 19850601u;
FI float noise(void) { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed * (1.0f / 2147483648.0f); }

/* biquads, RBJ's cookbook (coefficients worked out in the audio interrupt when the patch changes) */
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } bq_t;
FI float bq(bq_t *f, float x)
{
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}
static void bq_set(bq_t *f, float b0, float b1, float b2, float a0, float a1, float a2)
{
    float ia = 1.0f / a0;
    f->b0 = b0 * ia; f->b1 = b1 * ia; f->b2 = b2 * ia; f->a1 = a1 * ia; f->a2 = a2 * ia;
}
enum { BQ_LP, BQ_HP, BQ_PEAK, BQ_LOW, BQ_HIGH };
static void bq_design(bq_t *f, uint32_t kind, float hz, float q, float db)
{
    float w = 2.0f * PI * clampf(hz, 10.0f, 15000.0f) / SR, sn, cs, al, A, sa;
    sn = w < PI * 0.5f ? sin_s(w) : cos_s(w - PI * 0.5f);
    cs = w < PI * 0.5f ? cos_s(w) : -sin_s(w - PI * 0.5f);
    al = sn / (2.0f * q);
    A = fexp2(db * (3.3219281f / 40.0f));
    sa = 2.0f * fsqrt(A) * al;
    switch (kind) {
    case BQ_LP: bq_set(f, (1.0f - cs) * 0.5f, 1.0f - cs, (1.0f - cs) * 0.5f, 1.0f + al, -2.0f * cs, 1.0f - al); break;
    case BQ_HP: bq_set(f, (1.0f + cs) * 0.5f, -(1.0f + cs), (1.0f + cs) * 0.5f, 1.0f + al, -2.0f * cs, 1.0f - al); break;
    case BQ_PEAK: bq_set(f, 1.0f + al * A, -2.0f * cs, 1.0f - al * A, 1.0f + al / A, -2.0f * cs, 1.0f - al / A); break;
    case BQ_LOW:
        bq_set(f, A * ((A + 1.0f) - (A - 1.0f) * cs + sa), 2.0f * A * ((A - 1.0f) - (A + 1.0f) * cs),
               A * ((A + 1.0f) - (A - 1.0f) * cs - sa), (A + 1.0f) + (A - 1.0f) * cs + sa,
               -2.0f * ((A - 1.0f) + (A + 1.0f) * cs), (A + 1.0f) + (A - 1.0f) * cs - sa);
        break;
    default:
        bq_set(f, A * ((A + 1.0f) + (A - 1.0f) * cs + sa), -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cs),
               A * ((A + 1.0f) + (A - 1.0f) * cs - sa), (A + 1.0f) - (A - 1.0f) * cs + sa,
               2.0f * ((A - 1.0f) - (A + 1.0f) * cs), (A + 1.0f) - (A - 1.0f) * cs - sa);
        break;
    }
}

/* ------------------------------------------------------------------------------------------------ the strings */
#define SL 2048u                                /* a string's delay line: down to F1 bent an octave down */
#define SM (SL - 1u)
typedef struct {
    float buf[SL];
    uint32_t w;
    float P;                                    /* the period, in samples, now */
    float g, a;                                 /* the loop's gain a period, its filter (a, 1 - 2a, a) */
    float y1, y2;
    float note, bend, env, vel;
    uint8_t key, held, on, sus;
    uint32_t age;
} str_t;
static str_t vo[NV];
static uint32_t age_ctr;
static float ex[SL];                            /* the pluck, while it is made */

static const hb_host_t *H;
static patch_t P;
static volatile uint32_t patch_rev, derived_rev = ~0u;
static struct {
    float t60_sus, t60_rel, mute, pick, a_open;
    float pu1, pu2, pu_mix, pu_gain;            /* the pickups: where (a fraction of the period) and how loud */
    float strum_s;
    uint32_t mode;
    float comp_k, comp_make;
    float wah, wah_touch;
    float d_gain, d_lev, d_fuzz, d_lp;
    float ph_amt;
    float g1, g2, bias, bias_t, k_tight, a_norm, p_gain;
    uint32_t two;
    float gate_thr;
    float lev;
    float fl_amt, ch_amt, tr_amt;
    float dl_amt, dl_fb;
    uint32_t dl_len;
    float rv_amt, rv_fb;
    uint32_t cab;
} D;
static bq_t f_pick, f_bass, f_mid, f_treb, f_pres, f_cab[5];

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_BEND, EV_PON, EV_POFF, EV_RING, EV_MUTE, EV_BOOST, EV_INTRO, EV_INTRO_END };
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

static float bend_now, bend_tgt;               /* semitones: the BEND knob (ALGORITHM) */
static volatile float wheel_bend, cc_vib, press_vib, chvol = 1.0f;
static uint32_t ring_ped, mute_hold, boost, boost_ui;
static uint32_t sample_ctr, last_on, strum_n;
static float vib_ph, vib_env;
#define N_PEND 24u
static struct { uint8_t key, note, vel; int32_t wait; } pend[N_PEND];
static uint32_t n_pend, n_struck;                /* strings waiting for the pick; struck in this buffer so far */
#define MAX_STRUCK 2u                           /* a pluck costs: two a buffer (5.8 ms), the next one takes the rest */
static uint8_t lg_stack[8];
static uint32_t n_lg;
static int32_t lg_v = -1;
/* the intro's lick, played here in time (render's own clock) */
static uint32_t intro_on, intro_i, intro_smp;

/* the effects' memory */
static float cenv, genv, gate_g = 1.0f, w_lp, w_bp, wenv, d_lo, d_post, ph_z[4], ph_y, ph_lfo, ph_c;
static float tight, os_prev, is_lp, dc_x, dc_y;
#define FL_N 512u
static float fl_buf[FL_N];
static uint32_t fl_w;
static float fl_lfo, fl_last;
#define CH_N 1024u
static float ch_buf[CH_N];
static uint32_t ch_w;
static float ch_lfo, tr_lfo;
#define EC_N 45056u                             /* the delay at half rate, mono, ping-pong taps: T and 2T, 1 s */
static int16_t ec[EC_N];
static uint32_t ec_w, ec_half;
static float ec_in, ec_l, ec_r, ec_sl, ec_sr, ec_lp;
static const uint16_t RV_C[4] = {1116, 1188, 1277, 1356}, RV_A[4] = {556, 441, 579, 464};
static float rv_c0[1116], rv_c1[1188], rv_c2[1277], rv_c3[1356], rv_a0[556], rv_a1[441], rv_a2[579], rv_a3[464];
static float *const RV_CB[4] = {rv_c0, rv_c1, rv_c2, rv_c3};
static float *const RV_AB[4] = {rv_a0, rv_a1, rv_a2, rv_a3};
static uint32_t rv_ci[4], rv_ai[4];
static float rv_lp[4];

static volatile float vis_amp[NV], vis_level, vis_bend, vis_hit;
static volatile uint8_t vis_note[NV];

/* ------------------------------------------------------------------------------------------------ the voices */
static const float PU_POS[N_PU][2] = {         /* the pickups' places on the string (from the bridge, of its length) */
    {0.25f, 0.25f}, {0.25f, 0.15f}, {0.15f, 0.15f}, {0.15f, 0.065f}, {0.065f, 0.065f}, {0.22f, 0.27f}, {0.05f, 0.085f},
};
static const float PU_RES[N_PU][3] = {         /* the pickup's resonance (Hz, Q) and its level */
    {3300.0f, 1.4f, 0.95f}, {3900.0f, 1.6f, 1.05f}, {4300.0f, 1.8f, 1.1f}, {4700.0f, 1.8f, 1.2f},
    {5200.0f, 2.0f, 1.35f}, {2600.0f, 1.1f, 1.15f}, {3300.0f, 1.25f, 1.7f},
};
static void derive(void)
{
    const patch_t *p = &P;
    float x, g01 = (float)p->gain * 0.01f, cab_lp, cab_hp, cab_res, cab_rq, cab_db;
    uint32_t pu = p->pickup < N_PU ? p->pickup : PU_BRIDGE;
    D.t60_sus = 1.2f + (float)p->sustain * 0.11f;
    D.t60_rel = 0.035f + (float)(p->ring * p->ring) * 0.00045f;
    D.mute = (float)p->mute * 0.01f;
    D.pick = (float)p->pick * 0.01f;
    D.a_open = 0.035f + (1.0f - D.pick) * 0.05f;
    D.pu1 = PU_POS[pu][0];
    D.pu2 = PU_POS[pu][1];
    D.pu_mix = 0.5f;
    x = 2.0f * sin_s(PI * 0.5f * (D.pu1 + D.pu2));          /* the comb's gain at the fundamental, about */
    D.pu_gain = PU_RES[pu][2] / (0.35f + 0.65f * x);
    bq_design(&f_pick, BQ_LP, PU_RES[pu][0], PU_RES[pu][1], 0.0f);
    D.strum_s = (float)p->strum * 0.00028f * SR;              /* up to 28 ms a string */
    D.mode = p->mode < N_MD ? p->mode : MD_POLY;
    /* the pedals */
    D.comp_k = (float)p->comp * 0.06f;
    D.comp_make = 1.0f + (float)p->comp * 0.012f;
    D.wah = (float)p->wah * 0.01f;
    D.wah_touch = (float)p->touch * 0.012f;
    x = (float)p->drive * 0.01f;
    D.d_gain = 1.0f + x * x * 90.0f;
    D.d_lev = p->drive ? 0.55f / (0.4f + 0.6f * tanh_r(D.d_gain * 0.25f)) : 1.0f;
    D.d_fuzz = x > 0.75f ? (x - 0.75f) * 4.0f : 0.0f;
    D.d_lp = k_of_hz(2600.0f + 2800.0f * (1.0f - x), SR);
    D.ph_amt = (float)p->phaser * 0.01f;
    /* the amp */
    D.g1 = 1.4f * fexp2(g01 * 6.6f) * (boost ? 1.8f : 1.0f);
    D.two = p->gain > 52u;
    D.g2 = D.two ? 1.0f + (g01 - 0.52f) * 18.0f : 1.0f;
    D.bias = 0.15f + 0.1f * g01;
    D.bias_t = tanh_r(D.bias);
    D.k_tight = k_of_hz(45.0f + g01 * g01 * 260.0f, SR);
    D.a_norm = 0.55f / tanh_r(D.g1 * 0.3f);
    D.p_gain = 0.9f + g01 * 0.6f;
    bq_design(&f_bass, BQ_LOW, 110.0f, 0.7f, ((float)p->bass - 50.0f) * 0.26f);
    bq_design(&f_mid, BQ_PEAK, 650.0f, 0.7f, ((float)p->mid - 50.0f) * 0.26f);
    bq_design(&f_treb, BQ_HIGH, 2800.0f, 0.7f, ((float)p->treble - 50.0f) * 0.26f);
    bq_design(&f_pres, BQ_HIGH, 4800.0f, 0.7f, ((float)p->presence - 50.0f) * 0.22f);
    D.cab = p->cab < N_CB ? p->cab : CB_4X12;
    switch (D.cab) {
    case CB_1X12: cab_hp = 70.0f; cab_res = 120.0f; cab_rq = 1.6f; cab_db = 3.0f; cab_lp = 5600.0f; break;
    case CB_2X12: cab_hp = 75.0f; cab_res = 110.0f; cab_rq = 1.8f; cab_db = 4.0f; cab_lp = 5000.0f; break;
    case CB_4X12: cab_hp = 80.0f; cab_res = 100.0f; cab_rq = 2.0f; cab_db = 5.5f; cab_lp = 4300.0f; break;
    default: cab_hp = 40.0f; cab_res = 1000.0f; cab_rq = 1.0f; cab_db = 0.0f; cab_lp = 9000.0f; break;
    }
    bq_design(&f_cab[0], BQ_HP, cab_hp, 0.7f, 0.0f);
    bq_design(&f_cab[1], BQ_PEAK, cab_res, cab_rq, cab_db);
    bq_design(&f_cab[2], BQ_LP, cab_lp, 0.9f, 0.0f);         /* a speaker falls away fast past its top: 24 dB an octave */
    bq_design(&f_cab[3], BQ_LP, cab_lp * 1.25f, 0.6f, 0.0f);
    bq_design(&f_cab[4], BQ_PEAK, D.cab == CB_4X12 ? 420.0f : 600.0f, 1.2f,
              D.cab == CB_4X12 ? -3.0f : D.cab == CB_2X12 ? -1.5f : 0.0f);
    x = (float)p->gate * 0.01f;
    D.gate_thr = x * x * 0.03f;
    x = (float)p->level * 0.01f;
    D.lev = (0.15f + 1.7f * x * x) * (boost ? 1.4f : 1.0f);
    D.fl_amt = (float)p->flanger * 0.01f;
    D.ch_amt = (float)p->chorus * 0.01f;
    D.tr_amt = (float)p->trem * 0.01f;
    D.dl_amt = (float)p->delay * 0.008f;
    D.dl_fb = (float)p->feedbk * 0.0085f;
    D.dl_len = (uint32_t)((float)(p->time < 4u ? 4u : p->time) * 0.01f * SR * 0.5f);
    if (D.dl_len * 2u > EC_N - 4u) D.dl_len = (EC_N - 4u) / 2u;
    D.rv_amt = (float)p->reverb * 0.01f;
    D.rv_fb = 0.72f + (float)p->reverb * 0.0024f;
}
static float voice_P(const str_t *v, float b)
{
    float pp = SR / note_hz(v->note + b);
    return clampf(pp, 4.0f, (float)SL - 8.0f);
}
/* the pick hits the string: a short burst, as bright as the pick and the velocity, shaped by where it hits */
static void pluck(str_t *v, float amp, float bright, float keep)
{
    uint32_t n = (uint32_t)v->P, k, pd;
    float c = 0.04f + 0.9f * bright * bright, e = 0.0f, mean = 0.0f, norm;
    if (n > SL - 4u) n = SL - 4u;
    pd = (uint32_t)((float)n * 0.13f);
    if (pd < 1u) pd = 1u;
    norm = amp * 1.7f / fsqrt(c / (2.0f - c) + 0.0001f);
    for (k = 0; k < n; k++) {
        e += c * (noise() - e);
        ex[k] = e;
    }
    for (k = n - 1u; k >= pd; k--) ex[k] -= ex[k - pd];
    for (k = 0; k < n; k++) mean += ex[k];
    mean /= (float)n;
    for (k = 0; k < n; k++) {
        float *b = &v->buf[(v->w - n + k) & SM];
        *b = *b * keep + (ex[k] - mean) * norm;
    }
    v->y1 = v->y2 = 0.0f;
}
static void v_start(uint32_t key, uint32_t note, uint32_t vel)
{
    uint32_t i, best = 0;
    float bv = 1e9f, vv = (float)vel * (1.0f / 127.0f), m;
    str_t *v;
    for (i = 0; i < NV; i++) if (vo[i].on && vo[i].note == (float)note) { best = i; bv = -1.0f; break; }   /* the same string */
    if (bv > 0.0f) {
        for (i = 0; i < NV; i++) {
            float s = !vo[i].on ? -1.0f + (float)vo[i].age * 1e-9f : vo[i].held ? 10.0f + (float)vo[i].age * 1e-6f : vo[i].env;
            if (s < bv) { bv = s; best = i; }
        }
        if (vo[best].on && vo[best].held) {     /* all six held: the oldest goes */
            uint32_t old = ~0u;
            for (i = 0; i < NV; i++) if (vo[i].age < old) { old = vo[i].age; best = i; }
        }
    }
    v = &vo[best];
    if ((int32_t)best == lg_v) lg_v = -1;
    if (!v->on) for (i = 0; i < SL; i++) v->buf[i] = 0.0f;   /* nothing old comes back when it is bent down */
    m = mute_hold ? (D.mute > 0.85f ? D.mute : 0.85f) : D.mute;
    v->note = (float)note;
    v->key = (uint8_t)key;
    v->held = 1;
    v->sus = 0;
    v->bend = bend_now;
    v->P = voice_P(v, bend_now + wheel_bend);
    v->vel = vv;
    v->env = 0.5f;
    v->age = ++age_ctr;
    pluck(v, 0.3f + 0.7f * vv, clampf(D.pick * (0.45f + 0.55f * vv) * (1.0f - 0.55f * m), 0.03f, 1.0f), v->on ? 0.25f : 0.0f);
    v->on = 1;
    last_on = sample_ctr;
    vis_hit = 1.0f;
}
static void v_release(str_t *v)
{
    if (!v->held) return;
    v->held = 0;
    v->sus = (uint8_t)ring_ped;
    v->bend = bend_now;
}
static void v_hammer(str_t *v, uint32_t note, float amt)   /* legato: the string's length changes, a little pluck */
{
    float vv = v->vel;
    v->note = (float)note;
    v->P = voice_P(v, bend_now + wheel_bend);
    pluck(v, amt * (0.3f + 0.7f * vv), 0.15f + 0.3f * D.pick, 1.0f);
    v->env = v->env > 0.3f ? v->env : 0.3f;
    last_on = sample_ctr;
}
static void all_off(void)
{
    uint32_t i;
    for (i = 0; i < NV; i++) { vo[i].on = 0; vo[i].held = 0; vo[i].env = 0.0f; }
    n_pend = 0;
    n_lg = 0;
    lg_v = -1;
}
static void queue(uint32_t key, uint32_t note, uint32_t vel, float wait)
{
    if (note > 127u) return;
    if (wait < 1.0f && n_struck < MAX_STRUCK) { v_start(key, note, vel); n_struck++; return; }
    if (n_pend >= N_PEND) return;
    pend[n_pend].key = (uint8_t)key;
    pend[n_pend].note = (uint8_t)note;
    pend[n_pend].vel = (uint8_t)vel;
    pend[n_pend].wait = (int32_t)wait;
    n_pend++;
}
static void key_on(uint32_t key, uint32_t vel)
{
    float s;
    uint32_t i;
    switch (D.mode) {
    case MD_LEGATO:
        if (n_lg && lg_v >= 0 && vo[lg_v].on) v_hammer(&vo[lg_v], key, 0.35f);
        else {
            v_start(key, key, vel);
            for (i = 0; i < NV; i++) if (vo[i].age == age_ctr) lg_v = (int32_t)i;
        }
        if (n_lg < 8u) lg_stack[n_lg++] = (uint8_t)key;
        if (lg_v >= 0) vo[lg_v].key = (uint8_t)key;
        return;
    case MD_POWER:
        s = D.strum_s > 0.004f * SR ? D.strum_s : 0.004f * SR;
        queue(key, key, vel, 0.0f);
        queue(key, key + 7u, vel * 15u / 16u, s);
        queue(key, key + 12u, vel * 7u / 8u, s * 2.0f);
        return;
    case MD_OCT:
        queue(key, key, vel, 0.0f);
        queue(key, key + 12u, vel, D.strum_s > 0.002f * SR ? D.strum_s : 0.002f * SR);
        return;
    default:
        if (sample_ctr - last_on < (uint32_t)(0.035f * SR)) strum_n++; else strum_n = 0;
        queue(key, key, vel, D.strum_s * (float)strum_n);
        if (strum_n) last_on = sample_ctr;
        return;
    }
}
static void key_off(uint32_t key)
{
    uint32_t i, j;
    for (i = 0; i < n_pend;)
        if (pend[i].key == key) { for (j = i; j + 1u < n_pend; j++) pend[j] = pend[j + 1u]; n_pend--; }
        else i++;
    if (D.mode == MD_LEGATO) {
        uint32_t top;
        for (i = 0; i < n_lg; i++) if (lg_stack[i] == key) break;
        if (i == n_lg) { for (i = 0; i < NV; i++) if (vo[i].key == key) v_release(&vo[i]); return; }
        top = i == n_lg - 1u;
        for (j = i; j + 1u < n_lg; j++) lg_stack[j] = lg_stack[j + 1u];
        n_lg--;
        if (lg_v < 0) return;
        if (!n_lg) { v_release(&vo[lg_v]); lg_v = -1; return; }
        if (top) { v_hammer(&vo[lg_v], lg_stack[n_lg - 1u], 0.25f); vo[lg_v].key = lg_stack[n_lg - 1u]; }
        return;
    }
    for (i = 0; i < NV; i++) if (vo[i].on && vo[i].key == key) v_release(&vo[i]);
}

/* ------------------------------------------------------------------------------------------------ the intro's lick */
/* an E minor lick (power chord, a run up, a whole-step bend and its release, a vibrato, the big chord) */
enum { SC_ON, SC_OFF, SC_BEND, SC_END };
static const struct { uint16_t ms; uint8_t k, a; } SCORE[] = {
    {450, SC_ON, 40}, {470, SC_ON, 47}, {490, SC_ON, 52},
    {1150, SC_OFF, 40}, {1150, SC_OFF, 47}, {1150, SC_OFF, 52},
    {1250, SC_ON, 62}, {1420, SC_OFF, 62}, {1420, SC_ON, 64}, {1590, SC_OFF, 64}, {1590, SC_ON, 67},
    {1760, SC_ON, 69}, {1775, SC_OFF, 67},
    {1950, SC_BEND, 64 + 8}, {2600, SC_BEND, 64}, {2800, SC_OFF, 69}, {2800, SC_ON, 67},
    {2960, SC_OFF, 67}, {2960, SC_ON, 64}, {3500, SC_OFF, 64},
    {3660, SC_ON, 40}, {3675, SC_ON, 47}, {3690, SC_ON, 52}, {3705, SC_ON, 59}, {3720, SC_ON, 64},
    {5500, SC_OFF, 40}, {5500, SC_OFF, 47}, {5500, SC_OFF, 52}, {5500, SC_OFF, 59}, {5500, SC_OFF, 64},
    {5600, SC_END, 0},
};
#define N_SCORE (sizeof SCORE / sizeof SCORE[0])
static void intro_step(void)
{
    uint32_t ms = (uint32_t)((float)intro_smp * (1000.0f / SR)), i;
    while (intro_on && intro_i < N_SCORE && SCORE[intro_i].ms <= ms) {
        uint32_t a = SCORE[intro_i].a;
        switch (SCORE[intro_i].k) {
        case SC_ON: v_start(a, a, 112); break;
        case SC_OFF: for (i = 0; i < NV; i++) if (vo[i].on && vo[i].key == a) v_release(&vo[i]); break;
        case SC_BEND: bend_tgt = (float)((int32_t)a - 64) * 0.25f; break;
        default: intro_on = 0; bend_tgt = 0.0f; break;
        }
        intro_i++;
    }
}

/* ------------------------------------------------------------------------------------------------ render */
static void events(void)
{
    while (evr != evw) {
        uint32_t k = evq[evr & 63u].k, a = evq[evr & 63u].a, b = evq[evr & 63u].b, i;
        evr++;
        switch (k) {
        case EV_ON: key_on(a, b); break;
        case EV_OFF: key_off(a); break;
        case EV_PON: v_start(a, a, b); break;
        case EV_POFF: for (i = 0; i < NV; i++) if (vo[i].on && vo[i].key == a) v_release(&vo[i]); break;
        case EV_BEND: bend_tgt = (float)((int32_t)a - 128) * 0.25f; break;
        case EV_RING:
            ring_ped = a;
            if (!a) for (i = 0; i < NV; i++) vo[i].sus = 0;
            break;
        case EV_MUTE: mute_hold = a; break;
        case EV_BOOST: boost = a; derive(); break;
        case EV_INTRO: intro_on = 1; intro_i = 0; intro_smp = 0; break;
        case EV_INTRO_END:
            if (intro_on) {
                intro_on = 0;
                for (i = 0; i < NV; i++) v_release(&vo[i]);
                bend_tgt = 0.0f;
            }
            break;
        case EV_ALLOFF: all_off(); break;
        default: break;
        }
    }
}
/* the pickup sees the string a little way from the bridge: the comb of that distance */
FI float tap(const str_t *v, float d)
{
    int32_t di = (int32_t)d;
    float fr = d - (float)di;
    float a = v->buf[(v->w - 1u - (uint32_t)di) & SM], b = v->buf[(v->w - 2u - (uint32_t)di) & SM];
    return a + (b - a) * fr;
}
static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j;
    float strs[BLK], vib, peak = 0.0f, wk, ph_k, ws, x;
    int32_t ti;

    /* the strings, a block of each */
    for (i = 0; i < n; i++) strs[i] = 0.0f;
    bend_now += (bend_tgt - bend_now) * 0.012f * (float)BLK / 16.0f;
    vib_ph = wrap1(vib_ph + 5.4f * (float)BLK / SR);
    {
        float auto_v = (float)P.vibrato * 0.0045f, since = (float)(sample_ctr - last_on) * (1.0f / SR), d;
        auto_v *= clampf((since - 0.3f) * 2.0f, 0.0f, 1.0f);
        d = auto_v;
        if (cc_vib > d) d = cc_vib;
        if (press_vib > d) d = press_vib;
        vib_env += (d - vib_env) * 0.05f;
        vib = vib_env * (0.5f - 0.5f * fsin1(vib_ph));          /* a guitarist's vibrato goes up, not down */
    }
    for (j = 0; j < NV; j++) {
        str_t *v = &vo[j];
        float b, Pt, dP, t60, g, a, m, q1, q2, mix, pg, env = 0.0f;
        if (!v->on) { vis_amp[j] = 0.0f; continue; }
        if (v->held) v->bend = bend_now;
        b = (v->held ? bend_now + vib : v->bend) + wheel_bend;
        Pt = voice_P(v, b);
        dP = (Pt - v->P) * (1.0f / (float)BLK);
        m = mute_hold ? (D.mute > 0.85f ? D.mute : 0.85f) : D.mute;
        if (v->held || v->sus) t60 = D.t60_sus + (0.1f - D.t60_sus) * m;
        else t60 = D.t60_rel;
        g = 1.0f - em1(6.90776f * Pt / (t60 * SR));
        a = v->held || v->sus ? D.a_open + 0.2f * m : 0.22f;
        q1 = D.pu1 * Pt;
        q2 = D.pu2 * Pt;
        if (q1 < 0.5f) q1 = 0.5f;
        if (q2 < 0.5f) q2 = 0.5f;
        mix = D.pu_mix;
        pg = D.pu_gain;
        for (i = 0; i < n; i++) {
            float d, y, f, s, fr;
            int32_t di;
            v->P += dP;
            d = v->P - 1.0f;
            di = (int32_t)d;
            fr = d - (float)di;
            y = v->buf[(v->w - (uint32_t)di) & SM];
            y += (v->buf[(v->w - (uint32_t)di - 1u) & SM] - y) * fr;
            f = a * (y + v->y2) + (1.0f - 2.0f * a) * v->y1;
            v->y2 = v->y1;
            v->y1 = y;
            s = g * f;
            v->buf[v->w & SM] = s;
            v->w++;
            s = s - mix * tap(v, q1) - (1.0f - mix) * tap(v, q2);
            strs[i] += s * pg;
            if (fabsf_(f) > env) env = fabsf_(f);
        }
        v->P = Pt;
        v->env = env;
        vis_amp[j] = env;
        vis_note[j] = (uint8_t)(v->note + b + 0.5f);
        if (!v->held && !v->sus && env < 0.0004f) { v->on = 0; vis_amp[j] = 0.0f; }
    }

    /* per block: the wah's place, the phaser's sweep, the modulations */
    ws = clampf(D.wah + D.wah_touch * wenv, 0.0f, 1.0f);
    wk = 2.0f * sin_s(PI * clampf(350.0f * fexp2(ws * 2.6f), 300.0f, 2600.0f) / SR);
    ph_lfo = wrap1(ph_lfo + 0.45f * (float)BLK / SR);
    {
        float fc = 220.0f * fexp2(2.6f * (0.5f + 0.5f * fsin1(ph_lfo))), w = PI * fc / SR;
        ph_c = (1.0f - w) / (1.0f + w);
    }
    ph_k = ph_c;
    fl_lfo = wrap1(fl_lfo + 0.17f * (float)BLK / SR);
    ch_lfo = wrap1(ch_lfo + 0.75f * (float)BLK / SR);
    tr_lfo = wrap1(tr_lfo + 5.3f * (float)BLK / SR);

    for (i = 0; i < n; i++) {
        float l, r, e;
        x = strs[i] * 0.42f;
        x = bq(&f_pick, x);
        /* COMP */
        if (D.comp_k > 0.0f) {
            e = fabsf_(x);
            cenv += (e > cenv ? 0.02f : 0.00025f) * (e - cenv);
            x *= D.comp_make / (1.0f + D.comp_k * cenv);
        }
        e = fabsf_(x);
        genv += (e > genv ? 0.05f : 0.0006f) * (e - genv);
        /* WAH: a resonant band-pass (state variable), its place from the pedal and how hard you play */
        if (D.wah > 0.0f || D.wah_touch > 0.0f) {
            float hp;
            wenv += (e * 3.0f - wenv) * (e * 3.0f > wenv ? 0.004f : 0.0002f);
            w_lp += wk * w_bp;
            hp = x - w_lp - 0.22f * w_bp;
            w_bp += wk * hp;
            x = w_bp * 1.6f + x * 0.08f;
        }
        /* DRIVE: a mid hump into a soft clip (into a harder, lopsided one past 75: the fuzz) */
        if (D.d_gain > 1.0f) {
            float hpx, y;
            d_lo += 0.09f * (x - d_lo);
            hpx = x - d_lo;
            y = tanh_r((x * 0.35f + hpx) * D.d_gain);
            if (D.d_fuzz > 0.0f) {
                float h = x * D.d_gain * 3.0f + 0.25f;
                h = h > 1.0f ? 1.0f : h < -0.6f ? -0.6f : h;
                y += (h - y) * D.d_fuzz;
            }
            d_post += D.d_lp * (y - d_post);
            x = d_post * D.d_lev;
        }
        /* PHASER: four all-passes swept, half wet */
        if (D.ph_amt > 0.0f) {
            float y = x + ph_y * 0.5f * D.ph_amt, t;
            uint32_t s;
            for (s = 0; s < 4u; s++) { t = ph_z[s] - ph_k * y; ph_z[s] = y + ph_k * t; y = t; }
            ph_y = y;
            x = x + (y - x) * 0.5f * D.ph_amt;
        }
        /* the AMP: tighten the lows, two gain stages at twice the rate, the tone, the power stage */
        tight += D.k_tight * (x - tight);
        x -= tight;
        {
            float xm = 0.5f * (x + os_prev), s1, s2;
            os_prev = x;
            s1 = tanh_r(xm * D.g1 + D.bias) - D.bias_t;
            is_lp += 0.4f * (s1 - is_lp);
            s1 = D.two ? tanh_r(is_lp * D.g2) : is_lp;
            s2 = tanh_r(x * D.g1 + D.bias) - D.bias_t;
            is_lp += 0.4f * (s2 - is_lp);
            s2 = D.two ? tanh_r(is_lp * D.g2) : is_lp;
            x = 0.5f * (s1 + s2) * D.a_norm;
        }
        dc_y = x - dc_x + 0.997f * dc_y;
        dc_x = x;
        x = bq(&f_bass, dc_y);
        x = bq(&f_mid, x);
        x = bq(&f_treb, x);
        x = bq(&f_pres, x);
        x = tanh_r(x * D.p_gain) * 0.9f;
        /* the CAB */
        x = bq(&f_cab[0], x);
        x = bq(&f_cab[1], x);
        x = bq(&f_cab[2], x);
        x = bq(&f_cab[3], x);
        x = bq(&f_cab[4], x);
        /* the GATE */
        if (D.gate_thr > 0.0f) {
            float tg = genv > D.gate_thr ? 1.0f : 0.0f;
            gate_g += (tg - gate_g) * (tg > gate_g ? 0.02f : 0.0008f);
            x *= gate_g;
        }
        /* FLANGER (mono) */
        if (D.fl_amt > 0.0f) {
            float tri = fl_lfo < 0.5f ? fl_lfo * 2.0f : 2.0f - fl_lfo * 2.0f, dd = 12.0f + 190.0f * tri * tri, fr, y;
            int32_t di = (int32_t)dd;
            fr = dd - (float)di;
            y = fl_buf[(fl_w - (uint32_t)di) & (FL_N - 1u)];
            y += (fl_buf[(fl_w - (uint32_t)di - 1u) & (FL_N - 1u)] - y) * fr;
            fl_buf[fl_w++ & (FL_N - 1u)] = x + y * 0.6f * D.fl_amt + DNZ;
            x = x + y * 0.75f * D.fl_amt;
            fl_last = y;
        }
        /* CHORUS: two taps swinging the other way round, left and right */
        l = r = x;
        ch_buf[ch_w & (CH_N - 1u)] = x;
        if (D.ch_amt > 0.0f) {
            float s = fsin1(ch_lfo), dl = 330.0f + 110.0f * s, dr = 330.0f - 110.0f * s, fr, y;
            ti = (int32_t)dl;
            fr = dl - (float)ti;
            y = ch_buf[(ch_w - (uint32_t)ti) & (CH_N - 1u)];
            y += (ch_buf[(ch_w - (uint32_t)ti - 1u) & (CH_N - 1u)] - y) * fr;
            l = x + y * 0.8f * D.ch_amt;
            ti = (int32_t)dr;
            fr = dr - (float)ti;
            y = ch_buf[(ch_w - (uint32_t)ti) & (CH_N - 1u)];
            y += (ch_buf[(ch_w - (uint32_t)ti - 1u) & (CH_N - 1u)] - y) * fr;
            r = x + y * 0.8f * D.ch_amt;
        }
        ch_w++;
        /* TREMOLO */
        if (D.tr_amt > 0.0f) {
            float s = 0.5f + 0.5f * fsin1(tr_lfo), g = 1.0f - D.tr_amt * s * s;
            l *= g; r *= g;
        }
        /* DELAY: at half rate, ping-pong (T to the left, 2T to the right), darker each time round */
        if (D.dl_amt > 0.0f) {
            ec_in += 0.5f * (l + r);
            if (ec_half ^= 1u) {
                uint32_t t1 = ec_w + EC_N - D.dl_len, t2 = ec_w + EC_N - 2u * D.dl_len;
                float a = (float)ec[t1 % EC_N] * (1.0f / 16384.0f), b = (float)ec[t2 % EC_N] * (1.0f / 16384.0f), wv;
                ec_lp += 0.45f * (b - ec_lp);
                wv = clampf(ec_in * 0.5f + ec_lp * D.dl_fb, -1.9f, 1.9f);
                ec[ec_w] = (int16_t)(wv * 16384.0f);
                if (++ec_w >= EC_N) ec_w = 0;
                ec_in = 0.0f;
                ec_l = a;
                ec_r = b;
            }
            ec_sl += 0.5f * (ec_l - ec_sl);
            ec_sr += 0.5f * (ec_r - ec_sr);
            l += ec_sl * D.dl_amt;
            r += ec_sr * D.dl_amt;
        }
        /* REVERB: four combs, two all-passes each side */
        if (D.rv_amt > 0.0f) {
            float in = (l + r) * 0.035f, acc = 0.0f, ol, orr, t;
            uint32_t c;
            for (c = 0; c < 4u; c++) {
                float *bb = RV_CB[c], y = bb[rv_ci[c]];
                rv_lp[c] += 0.6f * (y - rv_lp[c]);
                bb[rv_ci[c]] = in + rv_lp[c] * D.rv_fb + DNZ;
                if (++rv_ci[c] >= RV_C[c]) rv_ci[c] = 0;
                acc += y;
            }
            ol = acc;
            for (c = 0; c < 2u; c++) {
                float *bb = RV_AB[c], y = bb[rv_ai[c]];
                t = ol;
                bb[rv_ai[c]] = t + y * 0.5f;
                if (++rv_ai[c] >= RV_A[c]) rv_ai[c] = 0;
                ol = y - t;
            }
            orr = acc;
            for (c = 2; c < 4u; c++) {
                float *bb = RV_AB[c], y = bb[rv_ai[c]];
                t = orr;
                bb[rv_ai[c]] = t + y * 0.5f;
                if (++rv_ai[c] >= RV_A[c]) rv_ai[c] = 0;
                orr = y - t;
            }
            l += ol * D.rv_amt;
            r += orr * D.rv_amt;
        }
        l = sat(l * D.lev * chvol) * 30000.0f;
        r = sat(r * D.lev * chvol) * 30000.0f;
        if (fabsf_(l) > peak) peak = fabsf_(l);
        out[2u * i] += (int32_t)l;
        out[2u * i + 1u] += (int32_t)r;
    }
    sample_ctr += n;
    if (intro_on) intro_smp += n;
    vis_level = peak * (1.0f / 30000.0f);
    vis_bend = bend_now + wheel_bend;
    if (vis_hit > 0.0f) vis_hit *= 0.9f;
}
#ifdef EFFIN_PROFILE                            /* a build to measure with: render's share of the chip, on the screen */
static volatile uint32_t prof_now, prof_max;
#endif
/* denormals: a filter or an effect left ringing down to nothing sinks into numbers the FPU takes many cycles
 * over; once a block, what is that small becomes 0 (and DNZ keeps each feedback buffer just above them) */
FI float dnz(float x) { return x > -1e-15f && x < 1e-15f ? 0.0f : x; }
static void bq_flush(bq_t *f) { f->z1 = dnz(f->z1); f->z2 = dnz(f->z2); }
static void flush_states(void)
{
    uint32_t i;
    vib_env = dnz(vib_env);
    cenv = dnz(cenv);
    genv = dnz(genv);
    w_lp = dnz(w_lp);
    w_bp = dnz(w_bp);
    wenv = dnz(wenv);
    d_lo = dnz(d_lo);
    d_post = dnz(d_post);
    ph_y = dnz(ph_y);
    os_prev = dnz(os_prev);
    is_lp = dnz(is_lp);
    dc_x = dnz(dc_x);
    dc_y = dnz(dc_y);
    ec_sl = dnz(ec_sl);
    ec_sr = dnz(ec_sr);
    ec_lp = dnz(ec_lp);
    for (i = 0; i < sizeof ph_z / sizeof(float); i++) ((float *)ph_z)[i] = dnz(((float *)ph_z)[i]);
    for (i = 0; i < sizeof rv_lp / sizeof(float); i++) ((float *)rv_lp)[i] = dnz(((float *)rv_lp)[i]);
    vis_hit = dnz(vis_hit);
    gate_g = dnz(gate_g);
    tight = dnz(tight);
    bq_flush(&f_pick); bq_flush(&f_bass); bq_flush(&f_mid); bq_flush(&f_treb); bq_flush(&f_pres);
    for (i = 0; i < 5u; i++) bq_flush(&f_cab[i]);
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o, i, j;
#ifdef EFFIN_PROFILE
    uint32_t t0 = H->ticks();
#endif
    if (derived_rev != patch_rev) {
        uint32_t md = P.mode;
        derived_rev = patch_rev;
        if (md != D.mode) { for (i = 0; i < NV; i++) v_release(&vo[i]); n_lg = 0; lg_v = -1; }
        derive();
    }
    n_struck = 0;
    events();
    if (intro_on) intro_step();
    for (o = 0; o < n; o += BLK) {
        uint32_t m = n - o < BLK ? n - o : BLK;
        for (i = 0; i < n_pend;) {                   /* the strum: the strings that are due */
            pend[i].wait -= (int32_t)m;
            if (pend[i].wait <= 0 && n_struck < MAX_STRUCK) {
                n_struck++;
                v_start(pend[i].key, pend[i].note, pend[i].vel);
                for (j = i; j + 1u < n_pend; j++) pend[j] = pend[j + 1u];
                n_pend--;
            } else i++;
        }
        flush_states();
        block(out + 2u * o, m);
    }
#ifdef EFFIN_PROFILE
    {   /* ticks are 24 MHz: n frames have n / 44100 s */
        uint32_t pct = (H->ticks() - t0) * 100u / (n * 544u);
        prof_now = pct;
        if (pct > prof_max) prof_max = pct;
    }
#endif
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x31464645u                   /* "EFF1" */
#define BANK_MAGIC 0x42464645u                  /* "EFFB" */
static struct { uint32_t magic; uint8_t preset, oct, page, next; patch_t p; } set;   /* next: the USER slot SAVE takes next (bits 0, 1), those it took (2..5) */
static struct { uint32_t magic; patch_t p[N_USER]; } bank;
static uint32_t save_slot(void);
static uint32_t dirty, t_save, t_name, t_quiet;
enum { PG_GUITAR, PG_PLAY, PG_AMP, PG_CAB, PG_STOMP, PG_MOD, PG_SPACE, N_PAGES };
static void touched(void) { dirty = 1; t_save = H->ms(); patch_rev++; }
static void show_name(void)
{
    static char s[32];
    char *d = s;
    const char *a = "EFFIN GUITARS ";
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
#define C_GREY HB_RGB(150, 140, 175)
#define C_DIM HB_RGB(40, 24, 70)
#define C_PINK HB_RGB(255, 60, 160)
#define C_ORANGE HB_RGB(255, 140, 40)
#define C_CYAN HB_RGB(80, 220, 255)
#define C_NAVY HB_RGB(14, 10, 40)
#define SW(c) ((uint16_t)(((uint32_t)(c) >> 8) | ((uint32_t)(c) << 8)))   /* as blit() takes it */
static const uint16_t BAR_C[4] = {HB_RGB(255, 60, 160), HB_RGB(255, 150, 40), HB_RGB(80, 220, 255), HB_RGB(190, 90, 255)};
FI uint16_t dimc(uint16_t c, uint32_t q)      /* c at q/8 */
{
    uint32_t r = (c >> 11) & 31u, g = (c >> 5) & 63u, b = c & 31u;
    return (uint16_t)(((r * q >> 3) << 11) | ((g * q >> 3) << 5) | (b * q >> 3));
}
FI uint16_t mixc(uint16_t c, uint16_t d, uint32_t q)   /* c towards d by q/16 */
{
    int32_t r = (int32_t)((c >> 11) & 31u), g = (int32_t)((c >> 5) & 63u), b = (int32_t)(c & 31u);
    int32_t r2 = (int32_t)((d >> 11) & 31u), g2 = (int32_t)((d >> 5) & 63u), b2 = (int32_t)(d & 31u);
    if (q > 16u) q = 16u;
    r += (r2 - r) * (int32_t)q / 16; g += (g2 - g) * (int32_t)q / 16; b += (b2 - b) * (int32_t)q / 16;
    return (uint16_t)((uint32_t)r << 11 | (uint32_t)g << 5 | (uint32_t)b);
}
FI uint16_t addc(uint16_t c, uint16_t d, uint32_t q)   /* c + d * q/16, saturating */
{
    uint32_t r = ((c >> 11) & 31u) + (((d >> 11) & 31u) * q >> 4), g = ((c >> 5) & 63u) + (((d >> 5) & 63u) * q >> 4),
             b = (c & 31u) + ((d & 31u) * q >> 4);
    if (r > 31u) r = 31u;
    if (g > 63u) g = 63u;
    if (b > 31u) b = 31u;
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
    {0x08, 0x08, 0x08, 0x08, 0x08}, {0x08, 0x08, 0x3E, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
};
static const uint8_t *glyph(char c)
{
    if (c >= 'A' && c <= 'Z') return FONT[c - 'A' + 1];
    if (c >= '0' && c <= '9') return FONT[c - '0' + 27];
    if (c == '-') return FONT[37];
    if (c == '+') return FONT[38];
    if (c == '.') return FONT[39];
    return FONT[0];
}
static uint32_t slen(const char *s) { uint32_t n = 0; while (s[n]) n++; return n; }
static uint32_t lit(const char *s, uint32_t len, int32_t col, int32_t row)
{
    if (col < 0 || row < 0 || row > 6 || (uint32_t)col >= len * 6u || col % 6 == 5) return 0;
    return glyph(s[col / 6])[col % 6] >> row & 1u;
}

/* ------------------------------------------------------------------------------------------------ the pictures */
static uint16_t strip[240 * 16];               /* a strip of the screen, drawn here (as blit() takes it), then blit() */
FI uint32_t art_ix(int32_t x, int32_t y)        /* the picture's colour index at (x, y), 0 outside */
{
    uint8_t b;
    if ((uint32_t)x >= ART_W || (uint32_t)y >= ART_H) return 5u;
    b = ART_PX[(uint32_t)y * (ART_W / 2u) + ((uint32_t)x >> 1)];
    return x & 1 ? b & 15u : b >> 4;
}
/* the picture's colours as they are this frame: [vignette 0..2][scan line][edge][index] */
static uint16_t lut[3][2][2][16];
static uint8_t zl[ART_NZ];                     /* each zone's light, 0..16 */
static void build_lut(uint32_t bright, uint32_t edge, uint32_t elec, uint32_t flash)
{
    uint32_t v, s, e, i;
    for (i = 0; i < 16u; i++) {
        uint32_t z = ART_ZONE[i], l = z ? zl[z] : zl[0] / 3u;
        uint16_t c = dimc(ART_PAL[i], bright), nz = ART_NEON[z], ce;
        if (l) c = mixc(c, nz, l * 3u / 4u);
        if (elec) c = addc(c, HB_RGB(140, 230, 255), elec);
        ce = mixc(c, mixc(nz, C_WHITE, 6u), edge + l / 2u);
        if (flash) { c = mixc(c, C_WHITE, flash); ce = mixc(ce, C_WHITE, flash); }
        for (v = 0; v < 3u; v++)
            for (s = 0; s < 2u; s++)
                for (e = 0; e < 2u; e++) {
                    uint16_t k = e ? ce : c;
                    uint32_t q = (v == 0u ? 8u : v == 1u ? 6u : 4u) - (s ? 1u : 0u);
                    lut[v][s][e][i] = SW(dimc(k, q));
                }
    }
}

/* the electric arcs: hops between the picture's edge points, each a jagged line; drawn as points */
#define NBP 2400u
static uint8_t bp_x[NBP], bp_y[NBP], bp_k[NBP];
static uint32_t n_bp;
static uint32_t hsh(uint32_t x) { x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15; x *= 0x846CA68Bu; x ^= x >> 16; return x; }
FI float hf(uint32_t x) { return (float)(hsh(x) & 0xFFFFu) * (1.0f / 65536.0f); }
static struct { float ox, oy, sc; int32_t x0, y0, x1, y1; } view;   /* art -> screen: (ax - ox) * sc */
static void bp_line(float ax, float ay, float bx, float by, uint32_t kind)
{
    float dx = bx - ax, dy = by - ay, m = fabsf_(dx) > fabsf_(dy) ? fabsf_(dx) : fabsf_(dy), t, st;
    if (m < 1.0f) m = 1.0f;
    st = 1.0f / m;
    for (t = 0.0f; t <= 1.0f && n_bp < NBP; t += st) {
        int32_t x = (int32_t)(ax + dx * t), y = (int32_t)(ay + dy * t);
        if (x < view.x0 || x >= view.x1 || y < view.y0 || y >= view.y1) continue;
        bp_x[n_bp] = (uint8_t)x; bp_y[n_bp] = (uint8_t)y; bp_k[n_bp] = (uint8_t)kind; n_bp++;
    }
}
static void arcs(uint32_t n_arc, uint32_t frame, uint32_t flick, float e)
{
    uint32_t a, h, k, lv;
    float px[17], py[17], qx[17], qy[17];
    n_bp = 0;
    for (a = 0; a < n_arc; a++) {
        uint32_t sd = (frame / 4u) * 7919u + a * 104729u, cur = hsh(sd) % ART_NE, kind;
        float cx = ((float)ART_EX[cur] - view.ox) * view.sc, cy = ((float)ART_EY[cur] - view.oy) * view.sc;
        if (cx < (float)view.x0 || cx >= (float)view.x1 || cy < (float)view.y0 || cy >= (float)view.y1) continue;
        kind = (a % 3u == 1u ? 1u : 0u) | (hf(flick * 17u + a) * e > 0.25f ? 2u : 0u);
        for (h = 0; h < 4u; h++) {
            uint32_t best = ~0u;
            float bd = 1e9f, want = (14.0f + hf(sd + h) * 20.0f) * view.sc, bx = 0.0f, by = 0.0f;
            for (k = 0; k < 24u; k++) {
                uint32_t q = hsh(sd + h * 17u + k * 131u) % ART_NE;
                float x = ((float)ART_EX[q] - view.ox) * view.sc, y = ((float)ART_EY[q] - view.oy) * view.sc,
                      d = fabsf_(x - cx) + fabsf_(y - cy), s = fabsf_(d - want);
                if (x < (float)view.x0 || x >= (float)view.x1 || y < (float)view.y0 || y >= (float)view.y1) continue;
                if (s < bd) { bd = s; best = q; bx = x; by = y; }
            }
            if (best == ~0u) break;
            /* a jagged line: the midpoints pushed aside, four times over */
            {
                uint32_t np = 2, i;
                px[0] = cx; py[0] = cy; px[1] = bx; py[1] = by;
                for (lv = 0; lv < 4u; lv++) {
                    uint32_t nq = 0;
                    for (i = 0; i + 1u < np; i++) {
                        float dx = px[i + 1u] - px[i], dy = py[i + 1u] - py[i], len = fabsf_(dx) + fabsf_(dy) + 0.001f,
                              o = (hf(flick * 3u + a * 11u + h * 5u + lv * 13u + i * 7u) - 0.5f) * 0.5f;
                        qx[nq] = px[i]; qy[nq] = py[i]; nq++;
                        qx[nq] = 0.5f * (px[i] + px[i + 1u]) - dy / len * o * len;
                        qy[nq] = 0.5f * (py[i] + py[i + 1u]) + dx / len * o * len;
                        nq++;
                    }
                    qx[nq] = px[np - 1u]; qy[nq] = py[np - 1u]; nq++;
                    for (i = 0; i < nq; i++) { px[i] = qx[i]; py[i] = qy[i]; }
                    np = nq;
                }
                for (i = 0; i + 1u < np; i++) bp_line(px[i], py[i], px[i + 1u], py[i + 1u], kind);
                /* sparks thrown off the landing point */
                for (i = 0; i < 4u && n_bp < NBP; i++) {
                    float u = hf(frame + a * 9u + h * 5u + i * 3u), ang = hf(frame / 3u + a * 3u + h + i * 7u) * 6.28f, r = u * 9.0f;
                    float sx = bx + r * (ang < 3.14f ? 1.0f : -1.0f) * (0.3f + hf(i + a) * 0.7f), sy = by - r * 0.4f + u * u * 7.0f;
                    if (sx >= (float)view.x0 && sx < (float)view.x1 && sy >= (float)view.y0 && sy < (float)view.y1) {
                        bp_x[n_bp] = (uint8_t)sx; bp_y[n_bp] = (uint8_t)sy; bp_k[n_bp] = 4u; n_bp++;
                    }
                }
            }
            cx = bx; cy = by;
        }
    }
}
/* the arcs' points over a strip: a white core, a coloured glow round it */
static void arcs_rows(int32_t y0, uint32_t rows, uint32_t q)
{
    uint32_t i;
    static const uint16_t GLOW[2] = {HB_RGB(110, 220, 255), HB_RGB(255, 80, 200)};
    for (i = 0; i < n_bp; i++) {
        int32_t x = bp_x[i], y = (int32_t)bp_y[i] - y0, dx, dy;
        uint32_t k = bp_k[i];
        if (y < -2 || y > (int32_t)rows + 1) continue;
        if (k == 4u) {                              /* a spark */
            if (y >= 0 && y < (int32_t)rows) { uint16_t *o = &strip[(uint32_t)y * 240u + (uint32_t)x]; *o = SW(addc(SW(*o), HB_RGB(255, 240, 200), q)); }
            continue;
        }
        for (dy = -1; dy <= 1; dy++) {
            int32_t yy = y + dy;
            if (yy < 0 || yy >= (int32_t)rows) continue;
            for (dx = -1; dx <= 1; dx++) {
                int32_t xx = x + dx;
                uint16_t *o, c;
                if (xx < 0 || xx >= 240) continue;
                o = &strip[(uint32_t)yy * 240u + (uint32_t)xx];
                c = SW(*o);
                if (!dx && !dy) c = addc(c, k & 2u ? C_WHITE : GLOW[k & 1u], q);
                else if (!dx || !dy) c = addc(c, GLOW[k & 1u], q / 3u);
                else c = addc(c, GLOW[k & 1u], q / 6u);
                *o = SW(c);
            }
        }
    }
}
/* the picture over a strip: (sx, sy) its top-left in the art (16.16), dd the step (16.16) */
static void picture_rows(int32_t y0, uint32_t rows, int32_t sx, int32_t sy, int32_t dd, int32_t vcx, int32_t vcy, uint32_t vig)
{
    uint32_t yy, x;
    for (yy = 0; yy < rows; yy++) {
        int32_t y = y0 + (int32_t)yy, ay = (sy + (y - view.y0) * dd) >> 16, ax16 = sx, dyv = y - vcy;
        uint32_t scan = (uint32_t)y & 1u, ay2 = (uint32_t)(ay + 1);
        uint16_t *o = strip + yy * 240u;
        int32_t dy2 = dyv * dyv;
        for (x = 0; x < 240u; x++, ax16 += dd) {
            int32_t ax = ax16 >> 16, dxv = (int32_t)x - vcx;
            uint32_t i = art_ix(ax, ay), e, v = 0;
            uint32_t zi = ART_ZONE[i];
            e = ART_ZONE[art_ix(ax + 1, ay)] != zi || ART_ZONE[art_ix(ax, (int32_t)ay2)] != zi;
            if (vig) { int32_t d = dxv * dxv + dy2; v = d > 16000 ? 2u : d > 10000 ? 1u : 0u; }
            o[x] = lut[v][scan][e][i];
        }
    }
}

/* the title, drawn once into masks: EFFIN (hot, like the guitar) and GUITARS (electric) */
enum { MK_NONE, MK_SHADOW, MK_OUTLINE, MK_RING, MK_FILL, MK_HILITE };
#define TA_H 54
#define TA_TOP 6
#define TA_SC 6
#define TA_X0 34
#define TB_H 40
#define TB_TOP 5
#define TB_SC 4
#define TB_X0 38
static uint8_t mask_a[240 * TA_H], mask_b[240 * TB_H];
static uint8_t letter_of[240];
static float seg_d2(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay, t = (wx * vx + wy * vy) / (vx * vx + vy * vy), dx, dy;
    t = clampf(t, 0.0f, 1.0f);
    dx = wx - t * vx; dy = wy - t * vy;
    return dx * dx + dy * dy;
}
static uint8_t lg[7][64];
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
static void hilite(uint8_t *m, uint32_t rows)
{
    uint32_t x, y;
    for (y = rows - 1u; y >= 2u; y--)
        for (x = 2; x < 240u; x++)
            if (m[y * 240u + x] == MK_FILL && m[(y - 2u) * 240u + x - 1u] != MK_FILL && m[(y - 2u) * 240u + x - 1u] != MK_HILITE)
                m[y * 240u + x] = MK_HILITE;
}
static uint16_t hot_c[TA_H], ele_c[TB_H];
static void build_logo(void)
{
    uint32_t i, x;
    stamp(mask_a, TA_H, "EFFIN", TA_X0, TA_TOP, TA_SC, 0.22f, 4, 4, 1, 0.52f, 0.74f, 1.05f);
    stamp(mask_a, TA_H, "EFFIN", TA_X0, TA_TOP, TA_SC, 0.22f, 0, 0, 0, 0.52f, 0.74f, 1.05f);
    stamp(mask_b, TB_H, "GUITARS", TB_X0, TB_TOP, TB_SC, 0.22f, 3, 3, 1, 0.5f, 0.74f, 1.05f);
    stamp(mask_b, TB_H, "GUITARS", TB_X0, TB_TOP, TB_SC, 0.22f, 0, 0, 0, 0.5f, 0.74f, 1.05f);
    hilite(mask_a, TA_H);
    hilite(mask_b, TB_H);
    for (x = 0; x < 240u; x++) {
        int32_t k = ((int32_t)x - TB_X0 - 4) / (6 * TB_SC);
        letter_of[x] = (uint8_t)((int32_t)x < TB_X0 - 2 || k > 6 ? 7 : k < 0 ? 0 : k);
    }
    for (i = 0; i < TA_H; i++) {                /* the guitar's body: amber at the top, red, then magenta */
        float t = clampf(((float)i - (float)TA_TOP) / (float)(7 * TA_SC), 0.0f, 1.0f);
        hot_c[i] = t < 0.5f ? rgbf(255.0f, 220.0f - 300.0f * t, 70.0f - 60.0f * t)
                            : rgbf(255.0f - 40.0f * (t - 0.5f), 70.0f - 60.0f * (t - 0.5f), 10.0f + 300.0f * (t - 0.5f));
    }
    for (i = 0; i < TB_H; i++) {                /* electric: white to cyan to blue */
        float t = clampf(((float)i - (float)TB_TOP) / (float)(7 * TB_SC), 0.0f, 1.0f);
        ele_c[i] = rgbf(230.0f - 180.0f * t, 250.0f - 60.0f * t, 255.0f);
    }
}
FI uint16_t title_px(uint16_t c, uint32_t m, uint16_t fill, uint32_t q)   /* c under a mask's pixel, at q/16 */
{
    uint16_t t;
    switch (m) {
    case MK_SHADOW: t = mixc(c, HB_RGB(8, 4, 24), 12u); break;
    case MK_OUTLINE: t = HB_RGB(20, 8, 40); break;
    case MK_RING: t = C_WHITE; break;
    case MK_FILL: t = fill; break;
    case MK_HILITE: t = mixc(fill, C_WHITE, 10u); break;
    default: return c;
    }
    return q >= 16u ? t : mixc(c, t, q);
}

/* ------------------------------------------------------------------------------------------------ the intro */
#define SPL_LEN 6000u
#define T_CHORD 3660u
static uint32_t splash_on, splash_t0, t_frame, frame_n;
FI float ease_io(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
FI float bounce(float t)
{
    t = clampf(t, 0.0f, 1.0f);
    if (t < 0.6f) return t * t * (1.0f / 0.36f);
    t = (t - 0.8f) * 5.0f;
    return 1.0f - 0.12f * (1.0f - t * t);
}
static void draw_splash(uint32_t t)
{
    uint32_t i, n_on = 0, n_tot = 0, bright, edge, elec, flash = 0, y, tq_a = 0, tq_b = 0, shown = 0, zap = 0;
    float zoom, cx, cy, sc, riff = 0.0f, reveal, e;
    int32_t drop = -999, open_h;
    /* the lick lights the zones, one note after another (as the riff drew itself on the guitar) */
    for (i = 0; i < ART_NZ; i++) zl[i] = 0;
    for (i = 0; i < N_SCORE; i++) {
        uint32_t ms = SCORE[i].ms;
        if (SCORE[i].k != SC_ON) continue;
        n_tot++;
        if (ms > t) continue;
        n_on++;
        {
            float a = fexp2(-(float)(t - ms) * 0.005f) * 16.0f;
            uint32_t z = 1u + (n_on * 2u) % (ART_NZ - 1u), q = (uint32_t)a;
            if (q > zl[z]) zl[z] = (uint8_t)q;
            if (a * (1.0f / 16.0f) > riff) riff = a * (1.0f / 16.0f);
        }
    }
    reveal = (float)n_on / (float)(n_tot - 4u);
    if (reveal > 1.0f) reveal = 1.0f;
    /* the camera: in on the hand and the pickups, then along the neck */
    zoom = 1.0f + 0.16f * ease_io((float)t / (float)SPL_LEN);
    cx = 150.0f + 52.0f * ease_io((float)t / (float)SPL_LEN);
    cy = 128.0f - 8.0f * ease_io((float)t / (float)SPL_LEN);
    sc = zoom;
    view.sc = sc;
    view.ox = cx - 120.0f / sc;
    view.oy = cy - 120.0f / sc;
    view.x0 = 0; view.y0 = 0; view.x1 = 240; view.y1 = 240;
    bright = (uint32_t)(8.0f * (0.5f + 0.5f * reveal));
    edge = (uint32_t)(16.0f * (0.1f + 0.45f * reveal));
    e = clampf(0.15f + 0.25f * reveal + riff * 0.9f, 0.0f, 1.0f);
    if (t >= T_CHORD) {
        float k = (float)(t - T_CHORD);
        if (k < 450.0f) flash = (uint32_t)(16.0f * (1.0f - k / 450.0f));
        tq_a = k < 120.0f ? 0u : 16u;
        drop = (int32_t)(-70.0f * (1.0f - bounce(k / 420.0f)));
        shown = k < 300.0f ? 0u : (uint32_t)((k - 300.0f) / 90.0f) + 1u;
        if (shown > 7u) shown = 7u;
        zap = shown && shown < 7u + 1u && (uint32_t)(k - 300.0f) % 90u < 50u ? shown : 0u;
        tq_b = 16u;
        bright = 5u;
        e = clampf(0.6f + riff * 0.4f, 0.0f, 1.0f);
        for (i = 1; i < ART_NZ; i++) if (zl[i] < 4u) zl[i] = (uint8_t)(4u + ((t / 120u + i) % 3u));
    }
    elec = (uint32_t)(e * 2.0f * (0.6f + 0.4f * hf(frame_n)));
    if (t > SPL_LEN - 450u) {                   /* the end: fade to black */
        uint32_t f = (SPL_LEN - t) * 8u / 450u;
        bright = bright * f / 8u;
        tq_a = tq_a * f / 8u; tq_b = tq_b * f / 8u;
        e *= (float)f / 8.0f;
    }
    build_lut(bright, edge, elec, flash);
    arcs(1u + (uint32_t)(e * 5.0f), frame_n, frame_n * 3u, e);
    /* the tube turns on: a line, then the picture opens from it */
    open_h = t < 120u ? 1 : t < 420u ? (int32_t)((t - 120u) * 120u / 300u) : 120;
    for (y = 0; y < 240u; y += 16u) {
        uint32_t yy;
        picture_rows((int32_t)y, 16u, (int32_t)(view.ox * 65536.0f), (int32_t)(view.oy * 65536.0f),
                     (int32_t)(65536.0f / sc), 120, 120, 1u);
        arcs_rows((int32_t)y, 16u, (uint32_t)(16.0f * e));
        for (yy = 0; yy < 16u; yy++) {
            int32_t ys = (int32_t)(y + yy), d = ys - 120, x;
            uint16_t *o = strip + yy * 240u;
            if (d < 0) d = -d;
            if (d > open_h) { for (x = 0; x < 240; x++) o[x] = 0; continue; }
            if (t < 420u && d >= open_h - 1) {
                int32_t w = t < 120u ? (int32_t)(t * 2u) : 240;
                for (x = 0; x < 240; x++) o[x] = (x > 120 - w / 2 && x < 120 + w / 2) ? SW(C_WHITE) : 0;
            }
            /* the title */
            {
                int32_t ra = ys - (58 + drop), rb = ys - 128;
                if (tq_a && ra >= 0 && ra < TA_H) {
                    const uint8_t *m = &mask_a[ra * 240];
                    for (x = 0; x < 240; x++) if (m[x]) o[x] = SW(title_px(SW(o[x]), m[x], hot_c[ra], tq_a));
                }
                if (tq_b && rb >= 0 && rb < TB_H) {
                    const uint8_t *m = &mask_b[rb * 240];
                    for (x = 0; x < 240; x++) {
                        uint32_t L = letter_of[x];
                        uint16_t f;
                        if (!m[x] || L >= shown) continue;
                        f = zap && L + 1u == zap ? C_WHITE : ele_c[rb];
                        o[x] = SW(title_px(SW(o[x]), m[x], f, tq_b));
                    }
                }
            }
        }
        H->blit(0, (int32_t)y, 240, 16, strip);
    }
    frame_n++;
}

/* ------------------------------------------------------------------------------------------------ the stage */
static char *put_u(char *p, uint32_t v);
static char *put_s(char *p, const char *s);
#define ST_Y 24
#define ST_H 96
#define ST_AX 108                               /* the part of the picture shown: the strings over the pickups */
#define ST_AY 86
static float zlf[ART_NZ];
static uint32_t t_bend;
/* a little text into a strip (the 5 x 7 font, at scale sc), its colour added */
static void strip_text(int32_t y0, uint32_t rows, int32_t x, int32_t y, uint32_t sc, const char *s, uint16_t c, uint32_t solid)
{
    uint32_t len = slen(s), yy;
    for (yy = 0; yy < rows; yy++) {
        int32_t ry = (y0 + (int32_t)yy - y), row, col, xx;
        if (ry < 0 || ry >= 7 * (int32_t)sc) continue;
        row = ry / (int32_t)sc;
        for (col = 0; col < (int32_t)(len * 6u); col++) {
            uint32_t on = lit(s, len, col, row);
            for (xx = 0; xx < (int32_t)sc; xx++) {
                int32_t px = x + col * (int32_t)sc + xx;
                uint16_t *o;
                if (px < 0 || px >= 240) continue;
                o = &strip[yy * 240u + (uint32_t)px];
                if (on) *o = SW(c);
                else if (solid) *o = SW(mixc(SW(*o), C_BLACK, 10u));
            }
        }
    }
}
static void draw_stage(void)
{
    uint32_t now = H->ms(), j, y, n_arc, show_b;
    float lvl = vis_level, heat, b = vis_bend, ab;
    static char bt[12];
    /* each note lights the zone of its string, as long as it rings */
    for (j = 0; j < ART_NZ; j++) zlf[j] *= 0.8f;
    for (j = 0; j < NV; j++) {
        float a = vis_amp[j] * 40.0f;
        uint32_t z;
        if (a < 0.3f) continue;
        z = 1u + (uint32_t)vis_note[j] % (ART_NZ - 1u);
        if (a > 16.0f) a = 16.0f;
        if (zlf[z] < a) zlf[z] = a;
    }
    for (j = 0; j < ART_NZ; j++) zl[j] = (uint8_t)zlf[j];
    heat = clampf(((float)P.gain * 0.01f + (float)P.drive * 0.007f - 0.35f) * 1.6f, 0.0f, 1.0f) * clampf(lvl * 2.5f, 0.0f, 1.0f);
    view.sc = 1.0f; view.ox = (float)ST_AX; view.oy = (float)ST_AY - (float)ST_Y;
    view.x0 = 0; view.x1 = 240; view.y0 = ST_Y; view.y1 = ST_Y + ST_H;
    build_lut(4u + (uint32_t)(clampf(lvl * 6.0f, 0.0f, 3.0f)), (uint32_t)clampf(2.0f + lvl * 20.0f, 0.0f, 12.0f),
              (uint32_t)(heat * 2.0f), (uint32_t)(vis_hit * heat * 4.0f));
    n_arc = (uint32_t)(heat * 5.0f + 0.5f);
    if (n_arc) arcs(n_arc, frame_n, frame_n * 3u, heat);
    else n_bp = 0;
    ab = b < 0.0f ? -b : b;
    if (ab > 0.05f) t_bend = now;
    show_b = now - t_bend < 900u;
    if (show_b) {
        uint32_t q = (uint32_t)(ab * 4.0f + 0.5f);
        char *d = bt;
        *d++ = b < -0.05f ? '-' : '+';
        if (q / 4u >= 10u) *d++ = (char)('0' + q / 40u);
        *d++ = (char)('0' + (q / 4u) % 10u);
        *d++ = '.';
        *d++ = (char)('0' + (q % 4u) * 25u / 10u);
        *d++ = (char)('0' + (q % 4u) * 25u % 10u);
        *d = 0;
    }
    for (y = 0; y < ST_H; y += 16u) {
        int32_t y0 = ST_Y + (int32_t)y;
        picture_rows(y0, 16u, ST_AX << 16, ST_AY << 16, 65536, 120, ST_Y + ST_H / 2, 0u);
        if (n_bp) arcs_rows(y0, 16u, (uint32_t)(16.0f * heat));
        if (show_b) {
            int32_t bh = (int32_t)(clampf(b, -12.0f, 12.0f) * 7.0f / 2.0f), cy = ST_Y + ST_H / 2, yy, x;
            strip_text(y0, 16u, 162, ST_Y + 6, 2u, "BEND", C_WHITE, 1u);
            strip_text(y0, 16u, 162, ST_Y + 24, 2u, bt, b > 0.0f ? C_ORANGE : C_CYAN, 1u);
            for (yy = 0; yy < 16; yy++) {               /* the gauge: a bar up (or down) from the middle */
                int32_t ys = y0 + yy;
                int32_t lo = bh > 0 ? cy - bh : cy, hi = bh > 0 ? cy : cy - bh;
                for (x = 226; x < 236; x++) {
                    uint16_t *o = &strip[(uint32_t)yy * 240u + (uint32_t)x];
                    if (ys >= lo && ys <= hi) *o = SW(b > 0.0f ? C_ORANGE : C_CYAN);
                    else if (ys == cy || x == 226 || x == 235) *o = SW(C_WHITE);
                    else *o = SW(mixc(SW(*o), C_BLACK, 10u));
                }
            }
        }
        if (boost_ui) strip_text(y0, 16u, 6, ST_Y + 6, 2u, "BOOST", C_ORANGE, 1u);
        if (mute_hold) strip_text(y0, 16u, 6, ST_Y + ST_H - 20, 2u, "MUTE", C_CYAN, 1u);
#ifdef EFFIN_PROFILE
        {
            char pt[24], *pp = put_s(pt, "CPU ");
            pp = put_u(pp, prof_now);
            pp = put_s(pp, " MAX ");
            put_u(pp, prof_max);
            strip_text(y0, 16u, 4, ST_Y + ST_H - 10, 1u, pt, C_WHITE, 1u);
        }
#endif
        H->blit(0, y0, 240, 16, strip);
    }
    frame_n++;
}

/* the pedalboard: a pedal for each effect, its LED lit as far as it is turned up */
#define PB_Y 122
#define PB_H 36
static const char *const PED_N[9] = {"CMP", "WAH", "DRV", "PHS", "FLG", "CHO", "TRM", "DLY", "REV"};
static const uint16_t PED_C[9] = {
    HB_RGB(40, 90, 200), HB_RGB(70, 70, 80), HB_RGB(40, 170, 80), HB_RGB(240, 120, 30), HB_RGB(140, 60, 200),
    HB_RGB(60, 170, 230), HB_RGB(220, 200, 150), HB_RGB(200, 200, 210), HB_RGB(30, 150, 150),
};
static uint32_t ped_amt(uint32_t i)
{
    switch (i) {
    case 0: return P.comp; case 1: return P.wah > P.touch ? P.wah : P.touch; case 2: return P.drive;
    case 3: return P.phaser; case 4: return P.flanger; case 5: return P.chorus; case 6: return P.trem;
    case 7: return P.delay; default: return P.reverb;
    }
}
static void draw_pedals(void)
{
    uint32_t y, i, yy, x;
    for (y = 0; y < PB_H; y += 16u) {
        uint32_t rows = PB_H - y < 16u ? PB_H - y : 16u;
        int32_t y0 = PB_Y + (int32_t)y;
        for (yy = 0; yy < rows * 240u; yy++) strip[yy] = 0;
        for (i = 0; i < 9u; i++) {
            int32_t px = 3 + (int32_t)i * 26, amt = (int32_t)ped_amt(i);
            uint16_t body = amt ? PED_C[i] : dimc(PED_C[i], 3u);
            for (yy = 0; yy < rows; yy++) {
                int32_t ry = (int32_t)(y + yy);
                for (x = 0; x < 24u; x++) {
                    uint16_t c = 0;
                    int32_t rx = (int32_t)x;
                    if (ry >= 1 && ry < 35 && !((rx == 0 || rx == 23) && (ry == 1 || ry == 34))) {
                        c = body;
                        if (ry >= 26 && ry <= 32 && rx >= 4 && rx <= 19) c = dimc(body, 4u);   /* the footswitch's plate */
                        if (ry >= 3 && ry <= 7 && rx >= 9 && rx <= 14) {                      /* the LED */
                            uint32_t q = amt ? 4u + (uint32_t)amt * 12u / 100u : 0u;
                            c = q ? mixc(HB_RGB(90, 0, 0), HB_RGB(255, 40, 40), q) : HB_RGB(50, 10, 10);
                        }
                        if (ry >= 28 && ry <= 30 && rx >= 9 && rx <= 14) c = HB_RGB(200, 200, 210);
                    }
                    strip[yy * 240u + (uint32_t)(px + rx)] = SW(c);
                }
            }
            strip_text(y0, rows, px + 3, PB_Y + 14, 1u, PED_N[i], amt ? C_WHITE : C_GREY, 0u);
        }
        H->blit(0, y0, 240, (int32_t)rows, strip);
    }
}

/* ------------------------------------------------------------------------------------------------ the panel's text */
typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const PU_NAMES[] = {"NECK", "N+M", "MIDDLE", "M+B", "BRIDGE", "HB NECK", "HB BRDG"};
static const char *const MD_NAMES[] = {"POLY", "LEGATO", "POWER", "OCTAVES"};
static const char *const CB_NAMES[] = {"DI", "1X12", "2X12", "4X12"};
#define F_(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"PICKUP", F_(pickup), 0, N_PU - 1, PU_NAMES}, {"PICK", F_(pick), 0, 100, 0}, {"SUSTAIN", F_(sustain), 0, 100, 0}, {"MUTE", F_(mute), 0, 100, 0}},
    {{"MODE", F_(mode), 0, N_MD - 1, MD_NAMES}, {"STRUM", F_(strum), 0, 100, 0}, {"RING", F_(ring), 0, 100, 0}, {"VIBRATO", F_(vibrato), 0, 100, 0}},
    {{"GAIN", F_(gain), 0, 100, 0}, {"BASS", F_(bass), 0, 100, 0}, {"MID", F_(mid), 0, 100, 0}, {"TREBLE", F_(treble), 0, 100, 0}},
    {{"CAB", F_(cab), 0, N_CB - 1, CB_NAMES}, {"PRESENCE", F_(presence), 0, 100, 0}, {"GATE", F_(gate), 0, 100, 0}, {"LEVEL", F_(level), 0, 100, 0}},
    {{"COMP", F_(comp), 0, 100, 0}, {"DRIVE", F_(drive), 0, 100, 0}, {"WAH", F_(wah), 0, 100, 0}, {"TOUCH", F_(touch), 0, 100, 0}},
    {{"CHORUS", F_(chorus), 0, 100, 0}, {"FLANGER", F_(flanger), 0, 100, 0}, {"PHASER", F_(phaser), 0, 100, 0}, {"TREMOLO", F_(trem), 0, 100, 0}},
    {{"DELAY", F_(delay), 0, 100, 0}, {"TIME", F_(time), 4, 100, 0}, {"FEEDBACK", F_(feedbk), 0, 100, 0}, {"REVERB", F_(reverb), 0, 100, 0}},
};
#undef F_
static const char *const PAGE_N[N_PAGES] = {"GUITAR", "PLAY", "AMP", "CAB", "STOMP", "MOD", "SPACE"};
static const char *const HINT_N[N_PAGES] = {"REC HELD = MUTE", "ALGO = BEND", "PLAY = BOOST", "ALGO = BEND",
                                            "SELECT = WAH", "ALGO = BEND", "SCL = TAP"};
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
    if (q->off == __builtin_offsetof(patch_t, time)) { put_s(put_u(d, v * 10u), "MS"); return; }
    if (q->off == __builtin_offsetof(patch_t, strum) && !v) { put_s(d, "OFF"); return; }
    if (!v && q->off >= __builtin_offsetof(patch_t, comp)) { put_s(d, "OFF"); return; }
    if (!v && q->off == __builtin_offsetof(patch_t, gate)) { put_s(d, "OFF"); return; }
    put_u(d, v);
}
static uint32_t drawn_page = ~0u, drawn_vals[4], drawn_head = ~0u, drawn_peds = ~0u, need_full, t_tap, t_stage;
static void draw_head(void)
{
    char t[24], *p;
    const char *logo = "EFFIN GUITARS";
    int32_t wn;
    H->fill(0, 0, 240, 23, C_BLACK);
    p = set.preset < N_PRESETS ? put_s(t, "") : put_s(t, "U");
    p = put_u(p, set.preset < N_PRESETS ? set.preset + 1u : set.preset - N_PRESETS + 1u);
    *p++ = ' ';
    put_s(p, P.name);
    wn = H->text_w(0, t);
    if (H->text_w(0, logo) + wn > 226) logo = "EFFIN";    /* the whole name when there is room */
    H->text(4, 3, 120, 0, logo, C_PINK, 0);
    H->text(236 - wn, 3, wn, 0, t, C_WHITE, 0);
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
static void draw_foot(void)
{
    H->fill(0, 220, 240, 20, C_BLACK);
    H->text(4, 222, 100, 0, PAGE_N[set.page], C_PINK, 0);
    H->text(100, 222, 136, 0, HINT_N[set.page], C_GREY, 2);
}
static uint8_t key_held[27];
static uint8_t note_dn[16];                    /* the notes held down, keys and MIDI: when none is, BEND goes home */
static uint32_t n_dn, rec_dn;
static int32_t bend_q;                          /* the BEND knob, in quarter tones */
static const uint8_t PAGE_BTN[N_PAGES] = {HB_BTN_EDIT, HB_BTN_SEQ, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_FX, HB_BTN_LFO, HB_BTN_ARP};
static void leds(void)
{
    uint32_t i, base = 53u + 12u * set.oct - 24u, now = H->ms();
    static const uint8_t USED[] = {HB_BTN_EDIT, HB_BTN_GLO, HB_BTN_ENV, HB_BTN_LFO, HB_BTN_FX, HB_BTN_SEQ, HB_BTN_PLAY,
                                   HB_BTN_REC, HB_BTN_ARP, HB_BTN_SAVE, HB_BTN_SEL, HB_BTN_OCT_DOWN, HB_BTN_OCT_UP};
    for (i = 0; i < sizeof USED; i++) {
        uint32_t b = USED[i], on = b == PAGE_BTN[set.page] || (b == HB_BTN_PLAY && boost_ui) || (b == HB_BTN_REC && rec_dn) ||
                                   (b == HB_BTN_SEL && P.delay && (now - t_tap) % ((uint32_t)P.time * 10u + 1u) < 60u);
        H->led(b, on ? 1u : 2u);
    }
    for (i = 0; i < 27u; i++) {
        uint32_t n = base + i, on = 0, j;
        if (key_held[i] != HB_NO_NOTE) on = 1;
        for (j = 0; j < NV && !on; j++) if (vis_amp[j] > 0.01f && vis_note[j] == n) on = 1;
        H->led(HB_LED_KEY(i), on ? 2u : 0u);
    }
}
static void draw(uint32_t full)
{
    uint32_t now = H->ms(), peds = 0, i;
    hb_key0(H, (int32_t)(53u + 12u * set.oct) - 24);
    if (splash_on) {
        uint32_t t = now - splash_t0;
        if (t < SPL_LEN && HB_HOST_HAS(H, blit)) {
            if (now - t_frame >= 40u || full) {
                t_frame = now;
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
    if (full) { H->fill(0, 0, 240, 240, C_BLACK); drawn_head = drawn_page = drawn_peds = ~0u; t_stage = 0; }
    if (drawn_head != set.preset + (patch_rev << 8)) { drawn_head = set.preset + (patch_rev << 8); draw_head(); }
    if (drawn_page != set.page) {
        uint32_t k;
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        H->fill(0, 160, 240, 60, C_BLACK);
        draw_foot();
    }
    draw_params();
    for (i = 0; i < 9u; i++) peds = peds * 3u + (ped_amt(i) ? 1u + (ped_amt(i) > 50u) : 0u);
    if (peds != drawn_peds && HB_HOST_HAS(H, blit)) { drawn_peds = peds; draw_pedals(); }
    if (now - t_stage >= 45u) {
        t_stage = now;
        if (HB_HOST_HAS(H, blit)) draw_stage();
        leds();
    }
    /* the settings go to flash when nothing has changed for 2 s and nothing plays (an erase stops the sound) */
    if (vis_level > 0.002f) t_quiet = now;
    if (dirty && now - t_save > 2000u && now - t_quiet > 600u) {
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
    push(EV_INTRO_END, 0, 0);
}
static void set_bend(int32_t q)
{
    bend_q = q < -48 ? -48 : q > 48 ? 48 : q;
    push(EV_BEND, (uint32_t)(128 + bend_q), 0);
}
static void note_down(uint32_t n)
{
    if (!(note_dn[n >> 3] >> (n & 7u) & 1u)) { note_dn[n >> 3] |= (uint8_t)(1u << (n & 7u)); n_dn++; }
}
static void note_up(uint32_t n)
{
    if (note_dn[n >> 3] >> (n & 7u) & 1u) {
        note_dn[n >> 3] &= (uint8_t)~(1u << (n & 7u));
        if (n_dn) n_dn--;
        if (!n_dn && bend_q) set_bend(0);       /* every key let go: the string goes back */
    }
}
static void play_on(uint32_t note, uint32_t vel) { note_down(note & 127u); push(EV_ON, note & 127u, vel); }
static void play_off(uint32_t note) { push(EV_OFF, note & 127u, 0); note_up(note & 127u); }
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
static void key_down(uint32_t k, uint32_t vel)
{
    uint32_t note = hb_key_note(H, 53u + 12u * set.oct - 24u + k, k, vel ? vel : 100u);
    if (k < 27u) key_held[k] = (uint8_t)note;
    if (note != HB_NO_NOTE) play_on(note, vel ? vel : 100u);
}
static void key_up(uint32_t k)
{
    if (k < 27u && key_held[k] != HB_NO_NOTE) { play_off(key_held[k]); key_held[k] = HB_NO_NOTE; }
    press_vib = 0.0f;
}
static void key_play(uint32_t note, uint32_t vel) { if (vel) play_on(note, vel); else play_off(note); }
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: end_splash(); key_down(id, (uint32_t)arg); return;
    case HB_EV_KEY_UP: key_up(id); return;
    case HB_EV_KEY_PRESSURE: press_vib = (float)arg * (0.6f / 127.0f); return;
    case HB_EV_BTN_UP:
        if (id == HB_BTN_REC) { rec_dn = 0; push(EV_MUTE, 0, 0); }
        return;
    case HB_EV_BTN_DOWN:
        if (splash_on) { end_splash(); return; }
        switch (id) {
        case HB_BTN_EDIT: set.page = PG_GUITAR; break;
        case HB_BTN_SEQ: set.page = PG_PLAY; break;
        case HB_BTN_GLO: set.page = PG_AMP; break;
        case HB_BTN_ENV: set.page = PG_CAB; break;
        case HB_BTN_FX: set.page = PG_STOMP; break;
        case HB_BTN_LFO: set.page = PG_MOD; break;
        case HB_BTN_ARP: set.page = PG_SPACE; break;
        case HB_BTN_REC: rec_dn = 1; push(EV_MUTE, 1, 0); return;
        case HB_BTN_PLAY: boost_ui = !boost_ui; push(EV_BOOST, boost_ui, 0); return;
        case HB_BTN_SEL: {                      /* TAP: the time between two taps is the delay's */
            uint32_t now = H->ms(), d = now - t_tap;
            t_tap = now;
            if (d >= 40u && d <= 1000u) { P.time = (uint8_t)((d + 5u) / 10u); if (!P.delay) P.delay = 30; set.page = PG_SPACE; break; }
            return;
        }
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "effin: saved" : "effin: save failed");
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
        case HB_ENC_ALGORITHM:                  /* BEND: a quarter tone a click, faster when turned fast */
            set_bend(bend_q + (arg > 1 || arg < -1 ? arg * 2 : arg));
            return;
        case HB_ENC_SELECT: {                   /* the WAH pedal */
            int32_t v = (int32_t)P.wah + arg * 3;
            P.wah = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_STOMP;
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
    case 0x90: if (d2) { end_splash(); play_on(d1, d2); } else play_off(d1); break;
    case 0x80: play_off(d1); break;
    case 0xE0: wheel_bend = ((float)(int32_t)((d1 | d2 << 7) - 8192u) * (2.0f / 8192.0f)); break;
    case 0xC0: if (d1 < N_PRESETS + N_USER) load_preset(d1); break;
    case 0xD0: press_vib = (float)d1 * (0.6f / 127.0f); break;
    case 0xB0:
        switch (d1) {
        case 1: cc_vib = (float)d2 * (0.6f / 127.0f); break;
        case 4: case 11: P.wah = (uint8_t)(d2 * 100u / 127u); touched(); break;
        case 7: chvol = (float)d2 * (1.0f / 100.0f); break;
        case 64: push(EV_RING, d2 >= 64u, 0); break;
        case 120: case 123: push(EV_ALLOFF, 0, 0); n_dn = 0; for (d1 = 0; d1 < 16u; d1++) note_dn[d1] = 0; break;
        default: break;
        }
        break;
    default: break;
    }
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi((vel ? 0x90u : 0x80u) | ch, key, vel); }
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
        set.preset = DEF_PRESET;
        set.oct = 1;
        set.page = PG_AMP;
        set.p = PRESETS[DEF_PRESET];
    }
    for (i = 0; i < N_USER; i++) patch_fix(&bank.p[i]);
    patch_fix(&set.p);
    if (set.page >= N_PAGES) set.page = PG_AMP;
    if (set.oct > 4u) set.oct = 1;
    if (set.preset >= N_PRESETS + N_USER) set.preset = DEF_PRESET;
    P = set.p;
    P.name[12] = 0;
    D.mode = P.mode;
    derive();
    derived_rev = patch_rev;
    boost = boost_ui = 0; dirty = 0; bend_q = 0; n_dn = 0;
    splash_on = 1;
    splash_t0 = H->ms();
    t_name = H->ms();
    push(EV_INTRO, 0, 0);
    show_name();
    H->log("effin: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); }

HB_DESC = {HB_ABI, "EFFIN GUITARS", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_ASK, midi};
