/* SPDX-License-Identifier: GPL-3.0-only */
/* KILT: the Highland bagpipes for fm1-dock, made for Emuwave.
 *
 * One chanter (or up to four pipers in unison), conical-reed bright and nasal, over three drones (two tenors an
 * octave under the key, the bass two), on the pipe scale (just intonation against the drones, the flat high G) or
 * chromatic. The keys play as a piper does: one note, the newest held; letting go falls back to the one under it;
 * and between notes the gracenotes (G, D, E gracenotes, doublings, strikes, birls, or AUTO, which picks by the
 * interval). The drones strike in with a groan when the bag fills and die with the famous moan when it empties
 * (GROAN). WIND (ALGORITHM, the keys' pressure, the mod wheel) is the blowing: louder, brighter, sharper; GUSTS
 * blow by themselves and SELECT is one big gust, with a whoosh. A pipe band behind (PLAY): a pipe band snare with
 * its rolls, the tenor drum and the bass drum, in quick march, jig, strathspey, reel, slow air and retreat. A
 * glen's reverb and an echo.
 *
 * The panel works as MONK-1's does (HB_F_PANEL: all of it ours; HOME held 1.5 s opens fm1-dock's list): the kilt
 * fills the screen, and the knobs come up over it when a page button, a knob or PRESETS is touched, for a few s.
 *   Keys          play; OCT- / OCT+ the octave
 *   HOME PIPES    WIND, REED, GRACE (OFF G D E DOUBLING STRIKE BIRL AUTO), SPEED      ALGORITHM turns WIND anywhere
 *   EDIT BAND     PIPERS (1..4), DETUNE, SCALE (PIPE / FREE), TUNE
 *   LFO DRONES    DRONES (the tenors, 0 off), BASS (the bass drone), KEY (the drones' note), GROAN
 *   ENV           ATTACK, RELEASE, GLIDE, BAG (how long the drones last after the keys)
 *   FX GLEN       GLEN (the reverb), SIZE, ECHO, TONE
 *   SEQ DRUMS     DRUMS (OFF MARCH JIG STRATHSPEY REEL SLOW AIR RETREAT), TEMPO, SNARE, BASS (bass and tenor drum)
 *   GLO TOUCH     PRESSURE (the keys' pressure into the wind), VELOCITY (a hard key, a gust), GUSTS, LEVEL
 *   PLAY          the band plays or stops; REC: the drones hold; ARP: the next gracenote; SEL: a gust
 *   PRESETS       twelve tartans, each its own pipes, then USER 1-4; SAVE: the sound into a USER slot
 * MIDI: notes, the pitch wheel, CC 1 wind, CC 7 volume, CC 64 drone hold, aftertouch the wind, PC the sound; start /
 * stop and the clock (F8) run the band in time.
 *
 * The screen: at power-on a red tartan kilt, close up, from the front, flapping a little; its apron opens and KILT
 * comes out of it while the pipes strike up. Then a Highland glen (a painting made with ChatGPT's image generator,
 * kilt_art.h), and in front of it a piper from the waist down: the kilt in the preset's tartan, the sporran, the
 * hose and the brogues. The wind blows it: a little all the time, the more the harder you blow, and a big gust lifts
 * it to the heart-print boxers while the knees knock. The sporran jumps on each note, the bag swells with the drones.
 *
 * Floats (single precision, the FPU's), no double, no libm. */
#include <stdint.h>
#include "hb_module.h"
#include "kilt_art.h"

#define SR 44100.0f
#define BLK 16
#define PI 3.14159265f
#define FI static inline __attribute__((always_inline))
#define DNZ 1e-18f                               /* in each feedback loop: never down into denormals */
#define NPIPERS 4

/* ------------------------------------------------------------------------------------------------ the patch */
enum { GR_OFF, GR_G, GR_D, GR_E, GR_DOUBLING, GR_STRIKE, GR_BIRL, GR_AUTO, N_GRACE };
enum { DR_OFF, DR_MARCH, DR_JIG, DR_STRATH, DR_REEL, DR_AIR, DR_RETREAT, N_DRUMS };
enum { TA_ROYAL, TA_WATCH, TA_DRESS, TA_MACLEOD, TA_BUCHANAN, TA_HUNTING, TA_DOUGLAS, TA_MACDONALD, TA_GORDON,
       TA_WALLACE, TA_PRIDE, TA_ROSE, N_TARTAN };
typedef struct {
    uint8_t wind, reed, grace, speed;
    uint8_t pipers, detune, scale, tune;
    uint8_t drones, bass, key, groan;
    uint8_t attack, release, glide, bag;
    uint8_t glen, size, echo, tone;
    uint8_t drums, tempo, snare, bassdr;
    uint8_t press, velo, gusts, level;
    uint8_t tartan, pad[3];
    char name[16];
} patch_t;
#define N_PRESETS 12
#define N_USER 4
#define K_A 9
#define K_D 2
#define K_BB 10
static const patch_t PRESETS[N_PRESETS] = {
    /* wind reed grace       spd  pip det sc tune  dro bas key   grn  atk rel gli bag  glen siz ech ton  drums       bpm sn  bd   prs vel gus lvl  tartan */
    {30, 70, GR_AUTO,     50,  1, 10, 0, 50,  80, 70, K_A,  45,  5, 15, 0, 30,  30, 55, 0, 70,  DR_OFF,     84, 70, 70,  60, 50, 25, 80,  TA_ROYAL, {0}, "ROYAL STEWART"},
    {35, 75, GR_AUTO,     55,  4, 30, 0, 50,  85, 80, K_A,  40,  5, 15, 0, 35,  35, 70, 0, 70,  DR_MARCH,   84, 80, 80,  60, 50, 20, 75,  TA_WATCH, {0}, "BLACK WATCH"},
    {15, 30, GR_G,        40,  1, 10, 0, 50,  60, 50, K_A,  25,  12, 25, 0, 30, 40, 60, 0, 45,  DR_OFF,     84, 60, 60,  60, 50, 15, 80,  TA_DRESS, {0}, "DRESS STEWART"},
    {55, 85, GR_DOUBLING, 70,  2, 20, 0, 50,  80, 75, K_A,  50,  3, 10, 0, 25,  25, 45, 0, 80,  DR_REEL,    112, 75, 70, 60, 60, 30, 80,  TA_MACLEOD, {0}, "MACLEOD"},
    {35, 70, GR_AUTO,     65,  2, 20, 0, 50,  75, 70, K_A,  40,  5, 12, 0, 30,  30, 50, 0, 70,  DR_JIG,     116, 70, 65, 60, 55, 25, 80,  TA_BUCHANAN, {0}, "BUCHANAN"},
    {20, 55, GR_G,        25,  1, 10, 0, 50,  80, 75, K_A,  60,  15, 40, 10, 60, 80, 90, 25, 60, DR_AIR,     60, 50, 60,  60, 40, 20, 58,  TA_HUNTING, {0}, "HUNTING STEWART"},
    {25, 60, GR_E,        45,  1, 15, 1, 50,  55, 50, K_BB, 35,  8, 20, 15, 35, 45, 65, 20, 65, DR_OFF,     84, 60, 60,  70, 50, 20, 80,  TA_DOUGLAS, {0}, "BLUE DOUGLAS"},
    {35, 70, GR_STRIKE,   55,  2, 25, 0, 50,  80, 75, K_A,  45,  5, 15, 0, 30,  30, 55, 0, 70,  DR_STRATH,  90, 75, 75,  60, 50, 25, 80,  TA_MACDONALD, {0}, "MACDONALD"},
    {30, 70, GR_AUTO,     50,  3, 25, 0, 50,  80, 80, K_A,  40,  5, 18, 0, 35,  40, 70, 0, 70,  DR_RETREAT, 96, 70, 75,  60, 50, 20, 75,  TA_GORDON, {0}, "GORDON"},
    {70, 90, GR_AUTO,     60,  4, 35, 0, 50,  90, 95, K_A,  100, 3, 12, 0, 40,  35, 75, 0, 85,  DR_MARCH,   96, 90, 100, 70, 60, 50, 75,  TA_WALLACE, {0}, "WALLACE"},
    {25, 60, GR_E,        45,  1, 15, 0, 50,  70, 65, K_D,  40,  8, 25, 0, 40,  60, 80, 15, 65, DR_OFF,     84, 60, 60,  60, 50, 20, 68,  TA_PRIDE, {0}, "PRIDE OF SCOTS"},
    {45, 80, GR_BIRL,     60,  2, 40, 0, 50,  80, 80, K_A,  100, 3, 12, 0, 40,  30, 50, 0, 75,  DR_JIG,     132, 75, 70, 70, 80, 80, 80,  TA_ROSE, {0}, "ROSE"},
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
FI float sinw(float t) { return fsin1(frac(t)); }            /* sin(2 pi t), any t */
FI float cosw(float t) { return fsin1(frac(t + 0.25f)); }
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
static uint32_t seed = 16920213u;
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
static patch_t P;
static volatile uint32_t patch_rev, derived_rev = ~0u;
static struct {
    float ka, kr, kglide, wind, reed, duty, fmix, det, tune, tenor, bass, groan, kstrike, kdie, bag_s, glen, fb, echo,
          tone, step_inc, snare, bassdr, press, velo, gusts, level, orn_len;
    uint32_t grace, scale, key, pipers, drums, ec_len, spb;
} D;

/* the event queue: the main loop writes, render reads */
enum { EV_ON = 1, EV_OFF, EV_ALLOFF, EV_RUN, EV_HOLD, EV_DRUM, EV_GUST, EV_PRESS, EV_DSTART, EV_DSTOP };
enum { DRM_SNARE, DRM_TENOR, DRM_BASS, DRM_ROLL };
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

/* the chanter: one note (the newest key held), its gracenotes before it */
static struct {
    uint8_t stack[16];
    uint32_t n, gate, sounding;
    int32_t last;                               /* the last note it went to (-1: from silence) */
    float cur, tgt, amp, vel;
    struct { float p; int32_t len; } orn[6];
    uint32_t n_orn, i_orn;
    int32_t orn_cnt;
    float ph[NPIPERS];
    float lp1, lp2, f1l, f1b, f2l, f2b;
} ch;
/* the drones: two tenors and the bass; 0 off, 1 striking in, 2 on, 3 dying */
static struct {
    uint32_t state;
    float off, amp, ph[3], lp1, lp2, lpb1, lpb2, held_s;
} dr;
static uint32_t hold, splash_drone;
static float bend, wheel, chvol = 1.0f, at_press, velg, gust, gust_tgt, gust_wait = 3.0f, pr, wob, wob_t;
static float wn_lp, wn_bp;                      /* the wind's whoosh */
/* the band */
static volatile uint32_t run, step = 15u, bar;
static float step_ph;
static uint32_t clk_cnt, clk_seen, pending_steps, sample_ctr;
static float sn_tone, sn_tph, sn_nz, sn_lp, sn_bp, sn_g;
static float te_ph, te_pe, te_amp, te_g;
static float bd_ph, bd_pe, bd_amp, bd_g;
static uint32_t roll_n;
static int32_t roll_iv, roll_cnt;
static float roll_g, roll_inc;
/* the glen: four combs and two allpasses a side */
#define CB_N 2048u                               /* (powers of two: a mask, not a division, per sample) */
static float cb[4][CB_N];
static uint32_t cb_len[4], cb_w;
static float cb_lp[4];
static const uint16_t CB_BASE[4] = {1116, 1188, 1277, 1356};
#define AP_N 1024u
static float ap[4][AP_N];
static const uint16_t AP_LEN[4] = {278, 220, 290, 232};   /* (at half rate) */
static uint32_t ap_w[4], half;
static float rv_acc, rv_l, rv_r, dr_last, dr_ten;
/* the echo, at half rate in 16 bits */
#define EC_N 16384u
static int16_t ec_l[EC_N], ec_r[EC_N];
static uint32_t ec_w, ec_half;
static float ec_acc, ec_ol, ec_or, ec_sl, ec_sr;
static float dc_xl, dc_yl, dc_xr, dc_yr;

static volatile float vis_wind, vis_bag, vis_peak, vis_hit, vis_beat;
static volatile uint32_t vis_note = 0xFFu, vis_step;

/* ------------------------------------------------------------------------------------------------ the pipe scale */
/* the pipe scale, in cents over the key (low A): just against the drones, the high G the pipes' flat 7/4 */
static const float CENT[13] = {0.0f, 0.0f, 203.91f, 0.0f, 386.31f, 498.04f, 0.0f, 701.96f, 0.0f, 884.36f, 968.83f,
                               0.0f, 1200.0f};
static const uint8_t SNAP[12] = {0, 0, 2, 4, 4, 5, 5, 7, 7, 9, 10, 12};
FI int32_t rel_of(int32_t n) { int32_t r = (n - (int32_t)D.key) % 12; return r < 0 ? r + 12 : r; }
static int32_t snap(int32_t n) { return D.scale ? n : n - rel_of(n) + SNAP[rel_of(n)]; }
static float pitch_of(int32_t n)
{
    int32_t r = rel_of(n);
    if (D.scale) return (float)n;
    return (float)(n - r) + CENT[SNAP[r]] * 0.01f;
}
static int32_t above(int32_t t)                 /* the next note of the scale over t */
{
    static const uint8_t NEXT[13] = {2, 2, 4, 4, 5, 7, 7, 9, 9, 10, 12, 12, 14};
    if (D.scale) return t + 2;
    return t - rel_of(t) + NEXT[rel_of(t)];
}

/* ------------------------------------------------------------------------------------------------ the chanter */
static void derive(void)
{
    const patch_t *p = &P;
    uint32_t bpm = p->tempo < 40u ? 40u : p->tempo, i;
    float sz;
    D.ka = k_of_s(0.002f + time_of(p->attack) * 0.04f);
    D.kr = k_of_s(0.01f + time_of(p->release) * 0.15f);
    D.kglide = p->glide ? k_of_s(time_of(p->glide) * 0.05f) * (float)BLK : 1.0f;
    if (D.kglide > 1.0f) D.kglide = 1.0f;
    D.wind = (float)p->wind * 0.01f;
    D.reed = (float)p->reed * 0.01f;
    D.duty = 0.5f - 0.32f * D.reed;             /* a narrower pulse, a nastier reed */
    D.fmix = 0.25f + 0.9f * D.reed;
    D.det = (float)p->detune * 0.0018f;          /* in semitones, each piper a little off */
    D.tune = ((float)p->tune - 50.0f) * 0.01f;
    D.tenor = (float)p->drones * 0.0042f;
    D.bass = (float)p->bass * 0.0048f;
    D.groan = (float)p->groan * 0.075f;          /* up to 7.5 semitones of moan */
    D.kstrike = k_of_s(0.05f + (float)p->groan * 0.0025f) * (float)BLK;
    D.kdie = k_of_s(0.1f + (float)p->groan * 0.004f) * (float)BLK;
    D.bag_s = 0.05f + (float)p->bag * (float)p->bag * 0.0003f;   /* 50 ms .. 3 s */
    D.glen = (float)p->glen * 0.0075f;
    sz = 0.45f + (float)p->size * 0.0055f;
    for (i = 0; i < 4u; i++) { cb_len[i] = (uint32_t)((float)CB_BASE[i] * sz * 0.62f); if (cb_len[i] > CB_N - 1u) cb_len[i] = CB_N - 1u; }
    D.fb = 0.7f + (float)p->size * 0.0026f;
    D.echo = (float)p->echo * 0.0065f;
    D.tone = 0.35f + (float)p->tone * 0.0065f;
    D.spb = p->drums == DR_JIG ? 3u : 4u;
    D.step_inc = (float)bpm * (float)D.spb / 60.0f / SR;
    D.ec_len = (uint32_t)(60.0f / (float)bpm * 0.75f * SR * 0.5f);
    if (D.ec_len > EC_N - 4u) D.ec_len = EC_N - 4u;
    D.snare = (float)p->snare * 0.01f;
    D.bassdr = (float)p->bassdr * 0.01f;
    D.press = (float)p->press * 0.012f;
    D.velo = (float)p->velo * 0.008f;
    D.gusts = (float)p->gusts * 0.01f;
    D.level = (float)p->level * 0.0060f;          /* (0.0125 put the pipes over the soft clip's top: flat tops) */
    D.orn_len = (0.045f - 0.00034f * (float)p->speed) * SR;
    D.grace = p->grace < N_GRACE ? p->grace : 0;
    D.scale = p->scale ? 1u : 0u;
    D.key = p->key % 12u;
    D.pipers = p->pipers < 1u ? 1u : p->pipers > NPIPERS ? NPIPERS : p->pipers;
    D.drums = p->drums < N_DRUMS ? p->drums : 0;
}
static void orn_add(int32_t n, float len)
{
    if (ch.n_orn < 6u) { ch.orn[ch.n_orn].p = pitch_of(n); ch.orn[ch.n_orn].len = (int32_t)len; ch.n_orn++; }
}
/* the chanter goes to t: its gracenotes first (none when it falls back to a key still held) */
static void chanter_to(int32_t t, uint32_t graced)
{
    int32_t la, g, prev = ch.last;
    uint32_t style = D.grace;
    float d = D.orn_len;
    t = snap(t);
    la = t - rel_of(t);
    if (rel_of(t) == 0 && t > la) la = t;
    g = t >= la + 10 ? la + 12 : la + 10;        /* the G gracenote, or high A's over high G */
    if (g == t) g = t + 2;
    ch.n_orn = ch.i_orn = 0;
    ch.orn_cnt = 0;
    if (graced && style == GR_AUTO)
        style = prev < 0 || t > prev ? GR_G : t == prev ? GR_STRIKE : GR_DOUBLING;
    if (graced) switch (style) {
        case GR_G: orn_add(g, d); break;
        case GR_D: orn_add(t >= la + 5 ? g : la + 5, d); break;
        case GR_E: orn_add(t >= la + 7 ? g : la + 7, d); break;
        case GR_DOUBLING: orn_add(g, d); orn_add(t, d); orn_add(above(t), d); break;
        case GR_STRIKE: orn_add(g, d * 0.8f); orn_add(t, d); orn_add(t == la - 2 ? la : la - 2, d); break;
        case GR_BIRL: orn_add(la, d * 0.7f); orn_add(la - 2, d * 0.7f); orn_add(la, d * 0.7f); orn_add(la - 2, d * 0.7f); break;
        default: break;
    }
    ch.tgt = pitch_of(t);
    if (ch.n_orn) { ch.orn_cnt = ch.orn[0].len; ch.cur = ch.orn[0].p; }
    else if (!ch.sounding || D.kglide >= 1.0f) ch.cur = ch.tgt;
    if (!ch.sounding) ch.cur = ch.n_orn ? ch.orn[0].p : ch.tgt;
    ch.last = t;
    vis_note = (uint32_t)t;
}
static void stack_del(uint32_t note)
{
    uint32_t i, j;
    for (i = 0; i < ch.n; i++)
        if (ch.stack[i] == note) {
            for (j = i; j + 1u < ch.n; j++) ch.stack[j] = ch.stack[j + 1u];
            ch.n--;
            return;
        }
}
static void key_on(uint32_t note, uint32_t vel)
{
    stack_del(note);
    if (ch.n >= 16u) { uint32_t j; for (j = 0; j + 1u < ch.n; j++) ch.stack[j] = ch.stack[j + 1u]; ch.n--; }
    ch.stack[ch.n++] = (uint8_t)note;
    ch.vel = 0.55f + 0.45f * (float)vel * (1.0f / 127.0f);
    velg += (float)vel * (1.0f / 127.0f) * D.velo;
    if (velg > 1.2f) velg = 1.2f;
    chanter_to((int32_t)note, 1);
    ch.gate = 1;
    ch.sounding = 1;
    vis_hit = 0.4f + 0.6f * (float)vel * (1.0f / 127.0f);
}
static void key_off(uint32_t note)
{
    uint32_t top = ch.n ? ch.stack[ch.n - 1u] : 0xFFu;
    stack_del(note);
    if (!ch.n) { ch.gate = 0; ch.last = -1; vis_note = 0xFFu; return; }
    if (note == top) chanter_to(ch.stack[ch.n - 1u], 0);   /* back to the key under it */
}
static void all_off(void)
{
    ch.n = 0;
    ch.gate = 0;
    ch.last = -1;
    vis_note = 0xFFu;
}

/* ------------------------------------------------------------------------------------------------ the band */
static void hit(uint32_t which, uint32_t arg, float g)
{
    switch (which) {
    case DRM_SNARE: sn_tone = 1.0f; sn_nz = 1.0f; sn_g = g; break;
    case DRM_TENOR: te_ph = 0.0f; te_pe = 1.0f; te_amp = 1.0f; te_g = g; break;
    case DRM_BASS: bd_ph = 0.0f; bd_pe = 1.0f; bd_amp = 1.0f; bd_g = g; vis_beat = 1.0f; break;
    case DRM_ROLL:                              /* arg buzz strokes, 35 ms apart, from soft to g */
        roll_n = arg;
        roll_iv = (int32_t)(0.035f * SR);
        roll_cnt = 0;
        roll_g = g * 0.25f;
        roll_inc = arg ? (g - roll_g) / (float)arg : 0.0f;
        break;
    default: break;
    }
}
/* the grooves, a character a step: X an accent, x a stroke, g a ghost, r a roll through the step */
typedef struct { const char *sn, *te, *bd; uint8_t len; } groove_t;
static const groove_t GROOVES[N_DRUMS] = {
    {"................", "................", "................", 16},
    {"X.gxX.gxX.gxrrrx", "..x...x...x...x.", "X...x...X...x...", 16},   /* MARCH: 2/4, two bars */
    {"X.gX.gX.grrx", ".x..x..x..x.", "X..x..X..x..", 12},               /* JIG: 6/8, in threes */
    {"X..gx.g.X..grrrx", "....x.......x...", "X.......X...x...", 16},   /* STRATHSPEY: the snap */
    {"X.x.X.xgX.x.rrrx", "..x...x...x...x.", "X...X...X...X...", 16},   /* REEL: cut time */
    {"r...........", "....x...x...", "X...........", 12},               /* SLOW AIR: 3/4, soft */
    {"X.gxX.x.rrrx", "..x...x...x.", "X...x...x...", 12},               /* RETREAT: 3/4 */
};
static void drums_step(uint32_t s)
{
    const groove_t *q = &GROOVES[D.drums];
    char c;
    s %= q->len;
    vis_step = s;
    if (D.drums == DR_OFF) return;
    c = q->sn[s];
    if (D.snare > 0.0f) {
        if (c == 'X') hit(DRM_SNARE, 0, D.snare);
        else if (c == 'x') hit(DRM_SNARE, 0, D.snare * 0.7f);
        else if (c == 'g') hit(DRM_SNARE, 0, D.snare * 0.32f);
        else if (c == 'r') {                    /* the buzz: four strokes in the step */
            roll_n = 4;
            roll_iv = (int32_t)(1.0f / D.step_inc / 4.0f);
            roll_cnt = 0;
            roll_g = D.snare * (D.drums == DR_AIR ? 0.25f : 0.42f);
            roll_inc = 0.0f;
        }
    }
    if (D.bassdr > 0.0f) {
        if (q->te[s] == 'x') hit(DRM_TENOR, 0, D.bassdr * 0.7f);
        if (q->bd[s] == 'X') hit(DRM_BASS, 0, D.bassdr);
        else if (q->bd[s] == 'x') hit(DRM_BASS, 0, D.bassdr * 0.7f);
    }
}
static void on_step(void)
{
    uint32_t len = GROOVES[D.drums].len;
    step = (step + 1u) % len;
    if (!step) bar++;
    if (run) drums_step(step);
}

/* ------------------------------------------------------------------------------------------------ events */
static void events(void)
{
    while (evr != evw) {
        uint32_t k = evq[evr & 63u].k, a = evq[evr & 63u].a, b = evq[evr & 63u].b;
        evr++;
        switch (k) {
        case EV_ON: key_on(a, b); break;
        case EV_OFF: key_off(a); break;
        case EV_HOLD: hold = a; break;
        case EV_RUN:
            run = a;
            if (a) { step = GROOVES[D.drums].len - 1u; step_ph = 0.999f; bar = ~0u; }
            else roll_n = 0;
            break;
        case EV_DRUM: hit(a & 15u, a >> 4, (float)b * (1.0f / 100.0f)); break;
        case EV_GUST: gust_tgt = (float)a * 0.01f; break;
        case EV_PRESS: at_press = (float)a * (1.0f / 127.0f); break;
        case EV_DSTART: splash_drone = 1; break;
        case EV_DSTOP: splash_drone = 0; break;
        case EV_ALLOFF: all_off(); splash_drone = 0; at_press = 0.0f; break;
        default: break;
        }
    }
}

/* ------------------------------------------------------------------------------------------------ render */
static void block(int32_t *out, uint32_t n)
{
    uint32_t i, j, np = D.pipers, want;
    float inc[NPIPERS], idt[NPIPERS], pan[NPIPERS], dinc[3], didt[3], fc, g1, f1, f2, sharp, breath, wl, cg, peak = 0.0f;
    float bs = (float)BLK / SR, inv_np = 1.0f / (float)np;

    /* the wind: the patch's, the keys' pressure, the mod wheel, a hard key, the gusts */
    if (D.gusts > 0.0f) {
        gust_wait -= bs;
        if (gust_wait <= 0.0f) {
            float r = 0.5f + 0.5f * noise();
            gust_tgt = D.gusts * (0.45f + 0.55f * r);
            gust_wait = 2.5f + 6.0f * (0.5f + 0.5f * noise()) * (1.3f - D.gusts);
        }
    }
    gust += (gust_tgt - gust) * (gust_tgt > gust ? 0.006f : 0.0025f);   /* (a block is 0.36 ms) */
    gust_tgt *= 0.99972f;                                           /* a gust blows about a second and a half */
    velg *= 0.9995f;
    {
        float w = D.wind + at_press * D.press + wheel + velg * 0.6f + gust * 0.8f;
        pr += (w - pr) * 0.03f;
    }
    wob_t += bs * (3.0f + 4.0f * pr);
    if (wob_t >= 1.0f) wob_t -= 1.0f;
    wob += (noise() * pr * pr * 0.05f - wob) * 0.05f;            /* unsteady blowing: the pitch wavers */
    sharp = pr * 0.12f + wob;                                     /* blown harder, the reeds go sharp */
    breath = pr * pr * 0.04f;

    /* the chanter's gracenotes, its glide */
    if (ch.i_orn < ch.n_orn) {
        ch.orn_cnt -= (int32_t)n;
        if (ch.orn_cnt <= 0) {
            ch.i_orn++;
            if (ch.i_orn < ch.n_orn) { ch.cur = ch.orn[ch.i_orn].p; ch.orn_cnt += ch.orn[ch.i_orn].len; }
            else ch.cur = ch.tgt;
        }
    } else
        ch.cur += (ch.tgt - ch.cur) * D.kglide;
    for (j = 0; j < np; j++) {
        float sp = np > 1u ? (float)j / (float)(np - 1u) - 0.5f : 0.0f;
        float hz = note_hz(ch.cur + D.tune + bend + sharp + sp * D.det * 2.0f + (j & 1u ? 0.03f : -0.02f) * (float)(np > 1u));
        inc[j] = clampf(hz / SR, 0.00001f, 0.45f);
        idt[j] = 1.0f / inc[j];
        pan[j] = sp * 0.6f;
    }
    fc = (1800.0f + 4200.0f * D.reed + 3500.0f * pr) * D.tone;
    g1 = em1(2.0f * PI * clampf(fc, 200.0f, 14000.0f) / SR);
    f1 = 2.0f * fsin1(1150.0f / SR * 0.5f);                       /* the chanter's two formants */
    f2 = 2.0f * fsin1(2900.0f / SR * 0.5f);

    /* the drones: striking in with a groan, holding, dying with a moan */
    want = ch.gate || hold || splash_drone;
    if (want) {
        dr.held_s = 0.0f;
        if (dr.state == 0u) { dr.state = 1; dr.off = -D.groan - 0.3f; dr.amp = 0.0f; }
        else if (dr.state == 3u) dr.state = 1;
    } else if (dr.state == 1u || dr.state == 2u) {
        dr.held_s += bs;
        if (dr.held_s > D.bag_s) dr.state = 3;
    }
    if (dr.state == 1u) {
        dr.amp += (1.0f - dr.amp) * D.kstrike * 1.6f;
        if (dr.amp > 1.0f) dr.amp = 1.0f;
        dr.off += (0.0f - dr.off) * D.kstrike;
        if (dr.off > -0.01f && dr.amp > 0.97f) { dr.state = 2; dr.off = 0.0f; }
    } else if (dr.state == 3u) {
        dr.off += (-D.groan * 1.5f - 1.0f - dr.off) * D.kdie;
        dr.amp -= dr.amp * D.kdie * 0.9f;
        if (dr.amp < 0.002f) { dr.state = 0; dr.amp = 0.0f; }
    }
    {
        float tn = (float)(55 + (int32_t)((D.key + 12u - 7u) % 12u));   /* the tenors: the key in 55..66 */
        float base = tn + D.tune + bend * 0.0f + dr.off + sharp * 0.6f;
        float h0 = note_hz(base) * 1.0004f, h1 = note_hz(base) * 0.9996f, h2 = note_hz(base - 12.0f);
        dinc[0] = 2.0f * h0 / SR; dinc[1] = 2.0f * h1 / SR; dinc[2] = 2.0f * h2 / SR;
        for (j = 0; j < 3u; j++) didt[j] = 1.0f / dinc[j];
    }
    /* the chanter's level: the bag's pressure */
    cg = ch.vel * (0.55f + 0.45f * clampf(pr, 0.0f, 1.3f));
    wl = gust * 0.22f + velg * 0.03f;

    for (i = 0; i < n; i++) {
        float x = 0.0f, l, r, d, s, w, sl = 0.0f, sr = 0.0f;
        if (!(sample_ctr - clk_seen < 22050u && clk_seen)) {
            step_ph += D.step_inc;
            if (step_ph >= 1.0f) { step_ph -= 1.0f; on_step(); }
        }
        if (roll_n) {
            if (--roll_cnt <= 0) { hit(DRM_SNARE, 0, roll_g); roll_g += roll_inc; roll_cnt = roll_iv; roll_n--; }
        }
        /* the chanter */
        if (ch.gate) { ch.amp += (1.0f - ch.amp) * D.ka; }
        else { ch.amp -= ch.amp * D.kr; if (ch.amp < 0.0002f) { ch.amp = 0.0f; ch.sounding = 0; } }
        if (ch.amp > 0.0f) {
            float c = 0.0f;
            {                                   /* the lead's reed: a pulse */
                float t2, o;
                ch.ph[0] += inc[0]; if (ch.ph[0] >= 1.0f) ch.ph[0] -= 1.0f;
                t2 = ch.ph[0] + D.duty; if (t2 >= 1.0f) t2 -= 1.0f;
                o = saw(ch.ph[0], inc[0], idt[0]);
                c = 0.45f * o + 0.75f * (o - saw(t2, inc[0], idt[0]));
            }
            if (np > 1u) {                      /* the band's: a plain saw each, under the lead, spread */
                float bl = 0.0f, br = 0.0f;
                for (j = 1; j < np; j++) {
                    float o;
                    ch.ph[j] += inc[j]; if (ch.ph[j] >= 1.0f) ch.ph[j] -= 1.0f;
                    o = ch.ph[j] - 0.5f;
                    bl += o * (0.5f - pan[j]);
                    br += o * (0.5f + pan[j]);
                }
                sl = c * (0.5f - pan[0]) + bl * 1.4f;
                sr = c * (0.5f + pan[0]) + br * 1.4f;
                c += (bl + br) * 1.4f;
            }
            c = c * inv_np + noise() * breath;
            ch.lp1 += g1 * (c - ch.lp1);
            ch.lp2 += g1 * (ch.lp1 - ch.lp2);
            ch.f1l += f1 * ch.f1b; ch.f1b += f1 * (c - ch.f1l - 0.33f * ch.f1b);
            ch.f2l += f2 * ch.f2b; ch.f2b += f2 * (c - ch.f2l - 0.28f * ch.f2b);
            x = (ch.lp2 + (ch.f1b * 0.5f + ch.f2b * 0.35f) * D.fmix * D.tone) * ch.amp * cg;
            if (np > 1u) {                      /* the band spread a little across */
                float sp = (sl - sr) * inv_np * 0.35f * ch.amp * cg;
                sl = x + sp; sr = x - sp;
            } else sl = sr = x;
        }
        /* the drones: a cylinder bore's square, buzzing; at half rate (a 2.5 kHz drone needs no more), the
         * reverb too, on the other sample */
        half ^= 1u;
        if (dr.amp > 0.0f) {
            if (half) {
                float o[3], dv;
                for (j = 0; j < 3u; j++) {
                    float t2;
                    dr.ph[j] += dinc[j]; if (dr.ph[j] >= 1.0f) dr.ph[j] -= 1.0f;
                    t2 = dr.ph[j] + 0.5f; if (t2 >= 1.0f) t2 -= 1.0f;
                    o[j] = saw(dr.ph[j], dinc[j], didt[j]);
                    o[j] = 0.3f * o[j] + 0.8f * (o[j] - saw(t2, dinc[j], didt[j]));
                }
                dr.lp1 += 0.48f * ((o[0] + o[1]) * D.tenor - dr.lp1);
                dr.lp2 += 0.48f * (dr.lp1 - dr.lp2);
                dr.lpb1 += 0.36f * (o[2] * D.bass - dr.lpb1);
                dr.lpb2 += 0.36f * (dr.lpb1 - dr.lpb2);
                dv = (dr.lp2 + dr.lpb2) * dr.amp * (0.7f + 0.3f * clampf(pr, 0.0f, 1.2f));
                d = (dv + dr_last) * 0.5f;      /* between the last and this */
                dr_last = dv;
                dr_ten = dr.lp2 * dr.amp * 0.1f;
            } else d = dr_last;
            sl += d * 1.05f + dr_ten;
            sr += d * 0.95f - dr_ten;
        }
        /* the wind's whoosh */
        if (wl > 0.002f) {
            float z = noise(), hp = z - wn_lp - 0.9f * wn_bp;
            float fw = 0.05f + 0.06f * gust;
            wn_bp += fw * hp;
            wn_lp += fw * wn_bp;
            w = wn_bp * wl;
            sl += w * 1.1f; sr += w * 0.8f;
        }
        s = (sl + sr) * 0.5f;
        /* the glen: four combs, two allpasses a side */
        l = sl; r = sr;
        rv_acc += s;
        if (D.glen > 0.0f && !half) {
            float in = rv_acc * 0.15f, c[4], ol, orr;
            for (j = 0; j < 4u; j++) {
                float y = cb[j][(cb_w - cb_len[j]) & (CB_N - 1u)];
                cb_lp[j] += (y - cb_lp[j]) * 0.75f;
                cb[j][cb_w & (CB_N - 1u)] = in + cb_lp[j] * D.fb + DNZ;
                c[j] = y;
            }
            cb_w++;
            ol = c[0] - c[1] + c[2] - c[3];
            orr = c[0] + c[1] - c[2] - c[3];
            for (j = 0; j < 4u; j++) {
                float *v = j < 2u ? &ol : &orr, bo = ap[j][(ap_w[j] - AP_LEN[j]) & (AP_N - 1u)], vin = *v + bo * 0.5f;
                ap[j][ap_w[j] & (AP_N - 1u)] = vin;
                ap_w[j]++;
                *v = bo - vin * 0.5f;
            }
            rv_l = ol * D.glen;
            rv_r = orr * D.glen;
        }
        if (!half) rv_acc = 0.0f;
        if (D.glen > 0.0f) { l += rv_l; r += rv_r; }
        /* the echo: ping-pong in dotted eighths, at half rate */
        if (D.echo > 0.0f) {
            ec_acc += s;
            if ((ec_half ^= 1u) == 0u) {
                float in = ec_acc * 0.5f, rl, rr;
                uint32_t rd = (ec_w - D.ec_len) & (EC_N - 1u);
                ec_acc = 0.0f;
                rl = (float)ec_l[rd] * (1.0f / 32768.0f);
                rr = (float)ec_r[rd] * (1.0f / 32768.0f);
                ec_l[ec_w & (EC_N - 1u)] = (int16_t)(clampf(in + rr * 0.45f, -0.99f, 0.99f) * 32767.0f);
                ec_r[ec_w & (EC_N - 1u)] = (int16_t)(clampf(rl * 0.45f, -0.99f, 0.99f) * 32767.0f);
                ec_w++;
                ec_ol = rl; ec_or = rr;
            }
            ec_sl += (ec_ol - ec_sl) * 0.3f;
            ec_sr += (ec_or - ec_sr) * 0.3f;
            l += ec_sl * D.echo;
            r += ec_sr * D.echo;
        }
        /* the band: snare, tenor drum, bass drum */
        if (sn_nz > 0.0005f) {                  /* a pipe band snare: tight, high, dry */
            float z = noise(), hp;
            sn_tph = wrap1(sn_tph + 420.0f / SR);
            d = fsin1(sn_tph) * sn_tone * 0.5f;
            sn_tone *= 0.9975f;
            hp = z - sn_lp - 0.5f * sn_bp;
            sn_bp += 0.55f * hp;
            sn_lp += 0.55f * sn_bp;
            d += (hp * 0.35f + sn_bp * 0.25f) * sn_nz;
            sn_nz *= 0.9989f;
            d *= sn_g * 0.55f;
            l += d * 0.95f; r += d;
        }
        if (te_amp > 0.0005f) {                 /* the tenor drum: a soft mallet's boom */
            te_ph = wrap1(te_ph + (118.0f + 40.0f * te_pe) / SR);
            te_pe *= 0.9993f;
            te_amp *= 0.99982f;
            d = fsin1(te_ph) * te_amp * te_g * 0.5f;
            l += d * 1.1f; r += d * 0.85f;
        }
        if (bd_amp > 0.0005f) {                 /* the bass drum */
            bd_ph = wrap1(bd_ph + (48.0f + 26.0f * bd_pe) / SR);
            bd_pe *= 0.9992f;
            bd_amp *= 0.99988f;
            d = (fsin1(bd_ph) + noise() * bd_pe * 0.05f) * bd_amp * bd_g * 0.85f;
            l += d; r += d;
        }
        d = l - dc_xl + 0.9975f * dc_yl; dc_xl = l; dc_yl = d; l = d;
        d = r - dc_xr + 0.9975f * dc_yr; dc_xr = r; dc_yr = d; r = d;
        l = sat(l * D.level * chvol) * 30000.0f;
        r = sat(r * D.level * chvol) * 30000.0f;
        if (fabsf_(l) > peak) peak = fabsf_(l);
        out[2 * i] += (int32_t)l;
        out[2 * i + 1u] += (int32_t)r;
    }
    sample_ctr += n;
    vis_peak = peak * (1.0f / 30000.0f);
    vis_wind = pr;
    vis_bag = dr.amp;
}
#ifdef KILT_PROFILE
static volatile uint32_t prof_max, prof_shown;   /* render()'s share of the chip, in tenths of a %, the worst of a second */
#endif
/* denormals: a filter or an effect left ringing down to nothing sinks into numbers the FPU takes many cycles
 * over; once a block, what is that small becomes 0 (and DNZ keeps each feedback buffer just above them) */
FI float dnz(float x) { return x > -1e-15f && x < 1e-15f ? 0.0f : x; }
static void flush_states(void)
{
    uint32_t i;
    wn_lp = dnz(wn_lp);
    wn_bp = dnz(wn_bp);
    sn_lp = dnz(sn_lp);
    sn_bp = dnz(sn_bp);
    te_amp = dnz(te_amp);
    bd_amp = dnz(bd_amp);
    rv_acc = dnz(rv_acc);
    rv_l = dnz(rv_l);
    rv_r = dnz(rv_r);
    ec_ol = dnz(ec_ol);
    ec_or = dnz(ec_or);
    ec_sl = dnz(ec_sl);
    ec_sr = dnz(ec_sr);
    dc_xl = dnz(dc_xl);
    dc_yl = dnz(dc_yl);
    dc_xr = dnz(dc_xr);
    dc_yr = dnz(dc_yr);
    for (i = 0; i < sizeof cb_lp / sizeof(float); i++) ((float *)cb_lp)[i] = dnz(((float *)cb_lp)[i]);
    sn_tone = dnz(sn_tone);
    sn_nz = dnz(sn_nz);
    te_pe = dnz(te_pe);
    bd_pe = dnz(bd_pe);
    velg = dnz(velg);
    gust_tgt = dnz(gust_tgt);
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t o;
#ifdef KILT_PROFILE
    uint32_t t0 = H->ticks(), dt;
#endif
    if (derived_rev != patch_rev) { derived_rev = patch_rev; derive(); }
    events();
    while (pending_steps) { pending_steps--; on_step(); }
    flush_states();
    for (o = 0; o < n; o += BLK) block(out + 2u * o, n - o < BLK ? n - o : BLK);
#ifdef KILT_PROFILE
    dt = (H->ticks() - t0) * 1000u / (n * 24000000u / 44100u);  /* of the time n samples last */
    if (dt > prof_max) prof_max = dt;
#endif
}

/* ------------------------------------------------------------------------------------------------ the settings */
#define SET_MAGIC 0x31544C4Bu                   /* "KLT1" */
#define BANK_MAGIC 0x42544C4Bu                  /* "KLTB" */
enum { PG_PIPES, PG_BAND, PG_DRONES, PG_ENV, PG_GLEN, PG_DRUMS, PG_TOUCH, N_PAGES };
static struct { uint32_t magic; uint8_t preset, oct, page, next; patch_t p; } set;   /* next: the USER slot SAVE takes next (bits 0, 1), those it took (2..5) */
static struct { uint32_t magic; patch_t p[N_USER]; } bank;
static uint32_t save_slot(void);
static uint32_t dirty, t_save, t_menu, menu_on, need_full;
static void build_tartan(void);
static void touched(void) { dirty = 1; t_save = H->ms(); patch_rev++; }
static void show_name(void)
{
    static char s[32];
    char *d = s;
    const char *a = "KILT ";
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
    P.name[15] = 0;
    if (P.tartan >= N_TARTAN) P.tartan = 0;
    set.p = P;
    show_name();
    build_tartan();
    touched();
}

/* ------------------------------------------------------------------------------------------------ colours, tartans */
#define C_BLACK 0x0000u
#define C_WHITE 0xFFFFu
#define SW(c) ((uint16_t)(((uint32_t)(c) >> 8) | ((uint32_t)(c) << 8)))   /* as blit() takes it */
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
FI uint16_t mix2(uint16_t a, uint16_t b)       /* half and half */
{
    return (uint16_t)((((uint32_t)a & 0xF7DEu) >> 1) + (((uint32_t)b & 0xF7DEu) >> 1));
}
/* the threads */
enum { T_R, T_DR, T_N, T_K, T_G, T_DG, T_Y, T_W, T_B, T_LB, T_P, T_PK, T_GR, T_AZ, N_THREAD };
static const uint16_t THREAD[N_THREAD] = {
    HB_RGB(205, 22, 40), HB_RGB(130, 18, 32), HB_RGB(24, 34, 92), HB_RGB(22, 22, 28), HB_RGB(10, 108, 58),
    HB_RGB(14, 66, 40), HB_RGB(250, 200, 40), HB_RGB(242, 240, 232), HB_RGB(40, 92, 180), HB_RGB(120, 170, 225),
    HB_RGB(118, 62, 150), HB_RGB(245, 130, 175), HB_RGB(135, 140, 150), HB_RGB(70, 150, 215),
};
/* each tartan's half sett, thread and count (in pixels), mirrored at both ends as a sett is */
typedef struct { uint8_t t, n; } thr_t;
static const thr_t SETT[N_TARTAN][10] = {
    {{T_R, 22}, {T_N, 6}, {T_K, 2}, {T_W, 2}, {T_K, 2}, {T_Y, 1}, {T_R, 6}, {T_G, 8}, {T_K, 3}, {0, 0}},   /* ROYAL STEWART */
    {{T_N, 14}, {T_K, 2}, {T_N, 2}, {T_K, 2}, {T_N, 2}, {T_K, 8}, {T_G, 16}, {T_K, 6}, {0, 0}},            /* BLACK WATCH */
    {{T_W, 20}, {T_R, 4}, {T_N, 6}, {T_K, 2}, {T_R, 2}, {T_W, 4}, {T_G, 7}, {T_K, 2}, {0, 0}},             /* DRESS STEWART */
    {{T_Y, 20}, {T_K, 2}, {T_Y, 2}, {T_K, 12}, {T_R, 2}, {T_K, 10}, {0, 0}},                               /* MACLEOD */
    {{T_Y, 10}, {T_K, 2}, {T_R, 9}, {T_K, 1}, {T_G, 10}, {T_W, 2}, {T_G, 5}, {T_DR, 3}, {0, 0}},           /* BUCHANAN */
    {{T_G, 18}, {T_N, 8}, {T_G, 2}, {T_N, 2}, {T_R, 2}, {T_N, 8}, {T_Y, 1}, {T_DG, 4}, {0, 0}},            /* HUNTING STEWART */
    {{T_GR, 14}, {T_B, 10}, {T_K, 2}, {T_GR, 2}, {T_G, 10}, {T_K, 2}, {T_LB, 2}, {0, 0}},                  /* BLUE DOUGLAS */
    {{T_G, 14}, {T_N, 8}, {T_K, 2}, {T_R, 12}, {T_G, 2}, {T_R, 4}, {T_K, 2}, {0, 0}},                      /* MACDONALD */
    {{T_N, 12}, {T_K, 2}, {T_N, 2}, {T_K, 8}, {T_G, 14}, {T_Y, 2}, {T_G, 4}, {T_K, 2}, {0, 0}},            /* GORDON */
    {{T_R, 22}, {T_K, 14}, {T_Y, 2}, {T_K, 2}, {T_R, 3}, {0, 0}},                                          /* WALLACE */
    {{T_P, 18}, {T_G, 6}, {T_K, 2}, {T_W, 1}, {T_K, 2}, {T_N, 8}, {T_AZ, 2}, {T_P, 4}, {0, 0}},            /* PRIDE OF SCOTS */
    {{T_PK, 20}, {T_W, 3}, {T_PK, 4}, {T_DR, 8}, {T_W, 1}, {T_DR, 3}, {T_PK, 3}, {0, 0}},                  /* ROSE */
};
static uint16_t tart[256];                      /* the sett laid out: a colour a pixel, tart_len of them */
static uint32_t tart_len;
static uint16_t tart_main;                      /* its ground's colour */
static uint16_t royal[256];                     /* the Royal Stewart, for the opening */
static uint32_t royal_len;
static uint32_t lay_sett(uint32_t which, uint16_t *t)
{
    const thr_t *s = SETT[which];
    uint32_t n = 0, i, k, m;
    for (m = 0; m < 10u && s[m].n; m++) {}
    for (i = 0; i < m; i++) for (k = 0; k < s[i].n && n < 256u; k++) t[n++] = THREAD[s[i].t];
    for (i = m; i-- > 0;) for (k = 0; k < s[i].n && n < 256u; k++) t[n++] = THREAD[s[i].t];
    return n ? n : 1u;
}
static void build_tartan(void) { tart_len = lay_sett(P.tartan < N_TARTAN ? P.tartan : 0, tart); tart_main = tart[0]; }
/* the weave: a 2/2 twill, the warp's colour where it lies over, the weft's where it goes under */
FI uint16_t weave(const uint16_t *t, uint32_t len, int32_t x, int32_t y)
{
    uint32_t ux = (uint32_t)(x + 4096) % len, uy = (uint32_t)(y + 4096) % len;
    return ((x + y) & 3) < 2 ? t[ux] : t[uy];
}
FI uint32_t hash2(int32_t x, int32_t y)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

/* ------------------------------------------------------------------------------------------------ the font */
static const uint8_t FONT[][5] = {             /* 5 x 7, a column a byte, the top row bit 0 */
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x00, 0x41, 0x7F, 0x41, 0x00},
    {0x7F, 0x40, 0x40, 0x40, 0x40}, {0x01, 0x01, 0x7F, 0x01, 0x01},
};
static const uint8_t *glyph(char c)
{
    return c == 'K' ? FONT[1] : c == 'I' ? FONT[2] : c == 'L' ? FONT[3] : c == 'T' ? FONT[4] : FONT[0];
}
static uint32_t slen(const char *s) { uint32_t n = 0; while (s[n]) n++; return n; }
static uint32_t lit(const char *s, uint32_t len, int32_t col, int32_t row)
{
    if (col < 0 || row < 0 || row > 6 || (uint32_t)col >= len * 6u || col % 6 == 5) return 0;
    return glyph(s[col / 6])[col % 6] >> row & 1u;
}

/* ------------------------------------------------------------------------------------------------ the logo */
/* KILT, drawn once into a mask: round strokes (the pixel font's cells and the lines between lit neighbours), a
 * ring, an outline, a shadow; the opening zooms it out of the kilt */
enum { MK_NONE, MK_SHADOW, MK_OUTLINE, MK_RING, MK_FILL, MK_HILITE };
#define LG_SC 8
#define LG_H 72
#define LG_TOP 8
#define LG_X0 ((240 - (4 * 6 - 1) * LG_SC) / 2)
static uint8_t mask[240 * LG_H];
static float seg_d2(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay, t = (wx * vx + wy * vy) / (vx * vx + vy * vy), dx, dy;
    t = clampf(t, 0.0f, 1.0f);
    dx = wx - t * vx; dy = wy - t * vy;
    return dx * dx + dy * dy;
}
static uint8_t lg[7][32];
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
static void stamp(const char *s, int32_t ox, int32_t oy, uint32_t shadow)
{
    uint32_t len = slen(s);
    int32_t x, y, h = 7 * LG_SC;
    const float sc = (float)LG_SC, r_fill = 0.52f, r_ring = 0.72f, r_out = 0.98f;
    lg_w = (int32_t)(len * 6u > 32u ? 32u : len * 6u);
    for (y = 0; y < 7; y++) for (x = 0; x < lg_w; x++) lg[y][x] = (uint8_t)lit(s, len, x, y);
    for (y = 0; y < LG_H; y++)
        for (x = 0; x < 240; x++) {
            float ly = (float)(y - oy - LG_TOP) + 0.5f, lx = (float)(x - ox - LG_X0) + 0.5f, d;
            uint8_t *p = &mask[y * 240 + x], v;
            if (lx < -2.0f * sc || lx > (float)(len * 6u + 2u) * sc || ly < -2.0f * sc || ly > (float)h + 2.0f * sc) continue;
            d = stroke_d2(lx / sc, ly / sc);
            if (shadow) { if (d < r_out * r_out && *p == MK_NONE) *p = MK_SHADOW; continue; }
            v = d < r_fill * r_fill ? MK_FILL : d < r_ring * r_ring ? MK_RING : d < r_out * r_out ? MK_OUTLINE : MK_NONE;
            if (v > *p || (v && *p == MK_SHADOW)) *p = v;
        }
}
static void build_logo(void)
{
    uint32_t x, y;
    stamp("KILT", 4, 4, 1);
    stamp("KILT", 0, 0, 0);
    for (y = LG_H - 1u; y >= 3u; y--)           /* the fill's top-left edge catches the light */
        for (x = 3; x < 240u; x++)
            if (mask[y * 240u + x] == MK_FILL && mask[(y - 3u) * 240u + x - 2u] != MK_FILL &&
                mask[(y - 3u) * 240u + x - 2u] != MK_HILITE)
                mask[y * 240u + x] = MK_HILITE;
}

/* ------------------------------------------------------------------------------------------------ the scene */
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
#define CX 120
#define K_WAIST 46
#define K_HEM 146
#define C_OUT HB_RGB(36, 22, 22)
#define C_SKIN HB_RGB(244, 196, 166)
#define C_SKIN_D HB_RGB(214, 158, 128)
#define C_HOSE HB_RGB(238, 230, 210)
#define C_HOSE_D HB_RGB(212, 202, 180)
#define C_SHOE HB_RGB(28, 26, 30)
#define C_SILVER HB_RGB(214, 216, 226)
#define C_SILVER_D HB_RGB(140, 144, 160)
#define C_FUR HB_RGB(244, 244, 240)
#define C_FUR_D HB_RGB(214, 214, 218)
#define C_TWEED HB_RGB(70, 84, 58)
#define C_TWEED_D HB_RGB(52, 64, 44)
#define C_BELT HB_RGB(34, 26, 22)
#define C_HEART HB_RGB(225, 30, 60)
#define C_GOLD HB_RGB(236, 190, 60)
/* a small heart, 7 x 6, a row a byte (the left column bit 6) */
static const uint8_t HEART[6] = {0x36, 0x7F, 0x7F, 0x3E, 0x1C, 0x08};

/* what one frame of the scene needs, worked out before its rows */
static struct {
    float w, lift[65], sway, flare, ft, sp_th, sp_om, kin, t;
    int32_t ox, hem_min;
    uint32_t n_streak, n_petal;
} S;
static struct { int32_t x, y, len; } streak[10];
static struct { int32_t x, y; uint16_t c; } petal[16];
#define N_TUFT 22
static const uint8_t TUFT_X[N_TUFT] = {6, 22, 34, 50, 64, 78, 160, 172, 186, 200, 214, 230, 14, 44, 70, 92, 150, 178, 206, 226, 100, 140};
static const uint8_t TUFT_Y[N_TUFT] = {176, 196, 168, 214, 184, 230, 172, 220, 190, 166, 204, 182, 236, 238, 204, 238, 238, 236, 232, 222, 160, 158};

static void scene_frame(uint32_t now)
{
    uint32_t i;
    float w, L, fl, tt = (float)now * 0.001f;
    S.t = tt;
    /* the wind as the screen shows it: what the pipes blow, eased */
    w = clampf(vis_wind, 0.0f, 1.6f);
    S.w += (w - S.w) * (w > S.w ? 0.35f : 0.12f);
    w = S.w;
    S.ft += 0.04f * (1.0f + 3.5f * w);
    if (S.ft > 1000.0f) S.ft -= 1000.0f;
    L = clampf((w - 0.22f) * 1.15f, 0.0f, 1.0f);
    L = L * L * (3.0f - 2.0f * L) * 84.0f;      /* the lift at the front, in pixels: 84 shows the boxers */
    fl = 2.5f + 5.0f * w;                        /* the flutter */
    S.hem_min = K_HEM;
    for (i = 0; i <= 64u; i++) {
        float u = (float)i * (1.0f / 64.0f), shape = 0.6f + 0.4f * cosw((u - 0.5f) * 0.62f);
        float v = L * shape + fl * (0.5f + 0.5f * sinw(2.2f * u - S.ft)) + L * 0.12f * sinw(3.1f * u - S.ft * 1.7f);
        S.lift[i] = v;
        if (K_HEM - (int32_t)v < S.hem_min) S.hem_min = K_HEM - (int32_t)v;
    }
    S.sway = w * 16.0f + 3.0f * sinw(S.ft * 0.37f);
    S.flare = w * 20.0f;
    S.kin = clampf((w - 0.75f) * 14.0f, 0.0f, 7.0f) * (0.8f + 0.2f * sinw(tt * 6.0f));   /* the knees knock */
    /* the sporran: a pendulum the wind pushes and the notes kick */
    {
        float f = w * 0.22f, k = 38.0f, c = 2.2f, dt = 0.04f;
        if (vis_hit > 0.0f) { S.sp_om += (S.sp_th > 0.05f ? -1.0f : 1.0f) * vis_hit * 1.6f; vis_hit = 0.0f; }
        S.sp_om += (-k * (S.sp_th - f) - c * S.sp_om) * dt;
        S.sp_th += S.sp_om * dt;
        S.sp_th = clampf(S.sp_th, -0.6f, 0.6f);
    }
    S.ox = 60 + (int32_t)(10.0f * sinw(tt * (1.0f / 23.0f)) + w * 3.0f * sinw(tt * 2.3f));
    /* the wind's streaks in the sky, the heather it carries */
    S.n_streak = (uint32_t)clampf(1.0f + w * 7.0f, 0.0f, 10.0f);
    for (i = 0; i < S.n_streak; i++) {
        uint32_t h = hash2((int32_t)i, 7);
        float sp = 160.0f + 240.0f * w + (float)(h & 63u);
        int32_t len = 16 + (int32_t)(h >> 8 & 31u) + (int32_t)(w * 20.0f);
        streak[i].len = len;
        streak[i].y = 26 + (int32_t)(h >> 16 & 63u);
        streak[i].x = (int32_t)(frac((tt * sp + (float)(h & 1023u)) / (float)(240 + len)) * (float)(240 + len)) - len;
    }
    S.n_petal = (uint32_t)clampf(w * 12.0f - 2.0f, 0.0f, 16.0f);
    for (i = 0; i < S.n_petal; i++) {
        uint32_t h = hash2((int32_t)i, 11);
        float sp = 120.0f + 200.0f * w + (float)(h & 127u);
        petal[i].x = (int32_t)(frac((tt * sp + (float)(h & 2047u)) / 280.0f) * 280.0f) - 20;
        petal[i].y = 40 + (int32_t)(h >> 12 & 127u) + (int32_t)(12.0f * sinw(tt * 1.3f + (float)(h & 15u) * 0.1f));
        petal[i].c = (h & 3u) ? HB_RGB(190, 80, 170) : HB_RGB(120, 180, 40);
    }
}

/* a leg at row y: its centre and half width (side s: -1 left, 1 right) */
static void leg_at(int32_t y, int32_t s, float *c, float *hw)
{
    float t;
    if (y < 150) {
        t = clampf((float)(y - 96) / 54.0f, 0.0f, 1.0f);
        *c = 26.0f + (22.0f - S.kin - 26.0f) * t;
        *hw = 21.0f - 6.0f * t;
    } else {
        t = clampf((float)(y - 150) / 64.0f, 0.0f, 1.0f);
        *c = 22.0f - S.kin + (25.0f - 22.0f + S.kin) * t;
        *hw = t < 0.4f ? 15.0f + 3.5f * fsin1(t * 1.25f) : 18.5f - 7.5f * (t - 0.4f) / 0.6f;
    }
    *c = (float)CX + (float)s * *c;
}
static void scene_row(int32_t y, uint16_t *o)
{
    int32_t x, s, i;
    int32_t ay = y;
    /* the glen */
    for (x = 0; x < 240; x++) o[x] = ART_PAL[art_ix(x + S.ox, ay)];
    /* the wind in the sky */
    for (i = 0; i < (int32_t)S.n_streak; i++) {
        if (streak[i].y != y && streak[i].y + 9 != y) continue;
        for (x = streak[i].x < 0 ? 0 : streak[i].x; x < streak[i].x + streak[i].len - (streak[i].y != y ? 8 : 0) && x < 240; x++)
            o[x] = whiten(o[x], 5);
    }
    /* the grass, bent by the wind */
    if (y >= 150) {
        for (i = 0; i < N_TUFT; i++) {
            int32_t by = TUFT_Y[i], bx = TUFT_X[i], b;
            if (y > by || y < by - 16) continue;
            for (b = -1; b <= 1; b++) {
                float hgt = 11.0f + (float)(b + 1) * 2.5f, q = (float)(by - y) / hgt, bend;
                int32_t xb;
                if (q > 1.0f) continue;
                bend = (S.w * 9.0f + 2.0f * sinw(S.t * 0.8f + (float)bx * 0.03f)) * q * q + (float)b * 4.0f * q;
                xb = bx + b * 3 + (int32_t)bend;
                if (xb >= 0 && xb < 239) { o[xb] = HB_RGB(70, 120, 20); o[xb + 1] = q > 0.6f ? HB_RGB(170, 210, 40) : HB_RGB(110, 160, 30); }
            }
        }
    }
    /* the legs: skin, the hose and their diced tops, the flashes, the laces, the brogues */
    if (y >= 96) {
        for (s = -1; s <= 1; s += 2) {
            float c, hw;
            int32_t x0, x1;
            leg_at(y, s, &c, &hw);
            if (y >= 212) {                     /* the brogue: the instep, then the sole, toes out */
                float sc = c + (float)s * 5.0f, ry;
                if (y < 222) { hw = 11.0f + (float)(y - 212) * 0.8f; sc = c + (float)s * (float)(y - 212) * 0.5f; }
                else { ry = (float)(y - 228) / 9.0f; hw = 19.0f * (1.0f - ry * ry * 0.55f); }
                x0 = (int32_t)(sc - hw); x1 = (int32_t)(sc + hw);
                for (x = x0 < 0 ? 0 : x0; x <= x1 && x < 240; x++) {
                    int32_t dx = x - (int32_t)sc;
                    uint16_t col = C_SHOE;
                    if (y < 226 && dx * s < -2 && (y > 214 || dx * dx < 30)) col = HB_RGB(76, 74, 86);    /* the shine */
                    if (y >= 222 && y < 232 && ((x + (y >> 1)) % 4) == 0 && dx * s > 2) col = HB_RGB(64, 60, 70);   /* the brogueing */
                    if (y < 220 && (dx == (y - 212) / 2 || dx == -(y - 212) / 2)) col = HB_RGB(60, 56, 64);    /* the laces on top */
                    if (x <= x0 || x >= x1 || y >= 236) col = C_BLACK;
                    o[x] = col;
                }
                continue;
            }
            x0 = (int32_t)(c - hw + 0.5f); x1 = (int32_t)(c + hw - 0.5f);
            for (x = x0 < 0 ? 0 : x0; x <= x1 && x < 240; x++) {
                int32_t dx = x - (int32_t)c;
                uint16_t col;
                if (y < 166) {                  /* the knees, a little hairy */
                    col = C_SKIN;
                    if ((float)dx * (float)s > hw * 0.45f) col = C_SKIN_D;
                    if (y > 112 && (hash2(x, y) & 31u) == 0u) col = HB_RGB(120, 80, 60);
                    if (y >= 140 && y < 156 && dx * dx + (y - 148) * (y - 148) * 2 < 40 && dx * s < 0) col = HB_RGB(250, 210, 186);
                } else if (y < 177) {           /* the hose's top, diced in the tartan's ground */
                    col = (((x - x0) / 4 + (y - 166) / 4) & 1) ? tart_main : C_HOSE;
                    if (y == 166 || y == 176) col = C_OUT;
                } else {
                    col = (dx & 3) == 0 ? C_HOSE_D : C_HOSE;
                    if (y >= 196) {             /* the ghillie laces, criss-cross */
                        int32_t d = (y - 196) & 7, a = dx < 0 ? -dx : dx;
                        if (a < 9 && (a == d || a == 7 - d)) col = C_SHOE;
                    }
                }
                if (x <= x0 || x >= x1) col = C_OUT;
                o[x] = col;
            }
            /* the flash: a red tab on the outside, under the top */
            if (y >= 177 && y < 193) {
                int32_t fx = (int32_t)(c + (float)s * (hw - 5.0f)), a;
                for (a = -3; a <= 3; a++) {
                    int32_t xx = fx + a;
                    if (xx < 0 || xx >= 240) continue;
                    if (y >= 188 && (a < 0 ? -a : a) < y - 188) continue;
                    o[xx] = (a == -3 || a == 3) ? C_OUT : C_HEART;
                }
            }
        }
    }
    /* the boxers, under it all: white, red hearts */
    if (y >= K_WAIST && y < 118 && S.hem_min < 118) {
        int32_t hw = 54 - (y - K_WAIST) / 12;
        for (x = CX - hw; x <= CX + hw; x++) {
            int32_t hx, hy, cx2, cy2;
            uint16_t col = C_WHITE;
            if (y >= 100) {                      /* the legs of them */
                float c, lhw;
                int32_t in = 0;
                for (s = -1; s <= 1; s += 2) {
                    leg_at(y, s, &c, &lhw);
                    if ((float)x > c - lhw - 4.0f && (float)x < c + lhw + 4.0f) in = 1;
                }
                if (!in) continue;
            }
            cx2 = x - CX + 120; cy2 = y - K_WAIST + ((x - CX + 120) / 12 & 1) * 6;
            hx = cx2 % 12; hy = cy2 % 12;
            if (hx < 7 && hy < 6 && (HEART[hy] >> (6 - hx) & 1u)) col = C_HEART;
            if (x <= CX - hw + 1 || x >= CX + hw - 1 || y == 117) col = C_OUT;
            if (y >= 100 && y < 117) {           /* the leg openings' edges */
                float c, lhw;
                for (s = -1; s <= 1; s += 2) {
                    leg_at(y, s, &c, &lhw);
                    if (((float)x > c - lhw - 5.0f && (float)x < c - lhw - 3.0f) || ((float)x > c + lhw + 3.0f && (float)x < c + lhw + 5.0f)) col = C_OUT;
                }
            }
            if ((x - CX) * (x - CX) < 4 && y < 80) col = HB_RGB(220, 220, 225);
            o[x] = col;
        }
    }
    /* the kilt */
    if (y >= K_WAIST && y < K_HEM + 2) {
        float t = (float)(y - K_WAIST) * (1.0f / (float)(K_HEM - K_WAIST)), c = (float)CX + S.sway * t * t,
              hw = 54.0f + 10.0f * t + S.flare * t * t, left = c - hw, span = 2.0f * hw;
        int32_t x0 = (int32_t)(left + 0.999f), x1 = (int32_t)(c + hw);
        for (x = x0 < 0 ? 0 : x0; x <= x1 && x < 240; x++) {
            float u = ((float)x - left) / span, liftv, hem, pl;
            int32_t ui = (int32_t)(u * 64.0f + 0.5f), tx, ty;
            uint16_t col;
            uint32_t q = 8;
            if (ui < 0) ui = 0;
            if (ui > 64) ui = 64;
            liftv = S.lift[ui];
            hem = (float)K_HEM - liftv;
            if ((float)y >= hem) continue;
            tx = (int32_t)(u * 124.0f) + 9;
            ty = y - K_WAIST + (int32_t)(liftv * 0.45f);
            col = weave(tart, tart_len, tx, ty);
            if (u < 0.2f || u > 0.84f) {         /* the pleats at the sides */
                pl = frac(u * 26.0f + 0.4f * sinw(S.ft * 0.5f + t));
                if (pl < 0.18f) q = 5; else if (pl < 0.5f) q = 7;
            } else {                             /* the apron: a ripple, more at the hem */
                float r = sinw(u * 2.4f - S.ft * 0.6f) * t * (1.0f + S.w);
                if (r > 0.45f) q = 7;
                if (r < -0.6f) col = whiten(col, 1);
            }
            if (hem - (float)y < 4.0f && liftv > 6.0f) q = q > 4u ? 4u : q;   /* the lining shows */
            if (q < 8u) col = dimc(col, q);
            /* the apron's fringed edge, and the kilt pin */
            {
                float e = (u - 0.79f) * span;
                if (e >= 0.0f && e < 1.2f) col = dimc(col, 4);
                else if (e >= 1.2f && e < 4.0f && ((y >> 1) & 1)) col = whiten(col, 3);
                if (u > 0.68f && u < 0.76f) {
                    float py = (float)y - (hem - 36.0f), px = (u - 0.70f) * span - py * 0.18f;
                    if (py >= 0.0f && py < 22.0f && px > -1.0f && px < 1.2f) col = py < 4.0f ? HB_RGB(150, 80, 170) : C_SILVER;
                }
            }
            if ((float)x - left < 1.5f || c + hw - (float)x < 1.5f || hem - (float)y < 1.6f) col = C_OUT;
            o[x] = col;
        }
    }
    /* the jacket's tail and the belt */
    if (y < K_WAIST + 6) {
        int32_t hw = 58;
        if (y < K_WAIST - 2) {
            for (x = CX - hw; x <= CX + hw; x++) {
                uint16_t col = (hash2(x >> 1, y >> 1) & 7u) == 0u ? C_TWEED_D : C_TWEED;
                if (((x + y) & 7) == 0) col = C_TWEED_D;
                if (x <= CX - hw + 1 || x >= CX + hw - 1) col = C_OUT;
                if (x == CX || x == CX + 1) col = HB_RGB(30, 36, 26);
                {
                    int32_t bx = x - (CX - 8), b1 = y - 28, b2 = y - 38;
                    if (bx * bx + b1 * b1 < 8 || bx * bx + b2 * b2 < 8) col = C_SILVER;
                }
                o[x] = col;
            }
        } else {
            for (x = CX - hw - 1; x <= CX + hw + 1; x++) {
                uint16_t col = C_BELT;
                int32_t bx = x - CX;
                if (y == K_WAIST - 2 || y == K_WAIST + 5) col = C_BLACK;
                if (bx > -11 && bx < 11) {
                    col = (bx > -6 && bx < 6 && y > K_WAIST && y < K_WAIST + 4) ? C_BELT : C_SILVER;
                    if (bx == -10 || bx == 10) col = C_SILVER_D;
                }
                o[x] = col;
            }
        }
    }
    /* the sporran, hanging from the belt, swinging */
    if (y >= K_WAIST && y < K_WAIST + 74) {
        float th = S.sp_th, sn = th, cs = 1.0f - th * th * 0.5f, px = (float)CX + S.sway * 0.15f, py = (float)K_WAIST + 2.0f;
        int32_t xa = (int32_t)px - 36, xb = (int32_t)px + 36;
        for (x = xa < 0 ? 0 : xa; x <= xb && x < 240; x++) {
            float dx = (float)x - px, dy = (float)y - py, lx = dx * cs - dy * sn, ly = dx * sn + dy * cs, hw, alx = lx < 0.0f ? -lx : lx;
            int32_t col = -1;
            if (ly < 0.0f) continue;
            if (ly < 9.0f) { if (alx > 9.0f && alx < 11.2f) col = C_SILVER_D; }   /* the chains */
            else if (ly < 18.0f) {               /* the cantle */
                hw = 16.0f - (18.0f - ly) * 0.4f;
                if (alx < hw) col = (alx > hw - 1.3f || ly < 10.2f) ? C_OUT : ((int32_t)ly == 14 ? C_SILVER_D : C_SILVER);
            } else if (ly < 62.0f) {             /* the white horsehair, three black tassels */
                hw = 15.0f + (ly - 18.0f) * 0.07f;
                if (ly > 50.0f) hw *= 1.0f - (ly - 50.0f) * (ly - 50.0f) * 0.0045f;
                if (alx < hw) {
                    float tc = alx < 4.0f ? lx : lx < 0.0f ? lx + 8.5f : lx - 8.5f, at = tc < 0.0f ? -tc : tc;
                    col = (hash2((int32_t)(lx * 0.7f), (int32_t)(ly * 0.25f)) & 3u) == 0u ? C_FUR_D : C_FUR;
                    if (at < 2.6f && ly > 22.0f && ly < 50.0f) col = ly < 26.0f ? C_SILVER : HB_RGB(26, 24, 28);
                    if (at < 4.2f && ly >= 50.0f) col = HB_RGB(26, 24, 28);
                    if (alx > hw - 1.4f) col = HB_RGB(110, 110, 118);
                }
            }
            if (col >= 0) o[x] = (uint16_t)col;
        }
    }
    /* heather blown past */
    for (i = 0; i < (int32_t)S.n_petal; i++) {
        if (y < petal[i].y || y > petal[i].y + 1) continue;
        for (x = petal[i].x; x < petal[i].x + 3; x++) if (x >= 0 && x < 240) o[x] = petal[i].c;
    }
}
static void draw_scene(int32_t y_end)
{
    int32_t y, i;
    scene_frame(H->ms());
    for (y = 22; y < y_end; y += 16) {
        int32_t rows = y_end - y < 16 ? y_end - y : 16;
        for (i = 0; i < rows; i++) scene_row(y + i, strip + i * 240);
        for (i = 0; i < rows * 240; i++) strip[i] = SW(strip[i]);
        H->blit(0, y, 240, rows, strip);
    }
}

/* ------------------------------------------------------------------------------------------------ the opening */
/* a red tartan kilt, close up, from the front, flapping; its apron opens and KILT comes out of it */
#define SPL_LEN 6400u
#define AP_EDGE 150                             /* where the apron's fringed edge is */
static uint32_t splash_on, splash_t0, splash_last, t_frame;
FI float ease_io(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
FI float pop(float t)                           /* 0 .. 1, over and back */
{
    t = clampf(t, 0.0f, 1.0f);
    return 1.0f + 0.18f * sinw(t * 0.75f) * (1.0f - t) - (1.0f - t) * (1.0f - t) * (1.0f - t);
}
static uint16_t apron_px(int32_t sx, int32_t y, float t)   /* the apron's pixel at its own x, sx */
{
    float rip = 1.5f * sinw((float)y * 0.012f + t * 0.9f) + 1.0f * sinw((float)sx * 0.01f - t * 1.3f);
    int32_t xx = sx + (int32_t)rip;
    uint16_t c = weave(royal, royal_len, xx >> 1, y >> 1);
    int32_t e = sx - AP_EDGE;
    float sh = sinw((float)sx * 0.006f + (float)y * 0.004f - t * 0.7f);
    if (sh > 0.6f) c = dimc(c, 7);
    else if (sh < -0.7f) c = whiten(c, 1);
    if (y < 22) {                               /* the waistband, two straps and their buckles */
        if (y == 21) return C_OUT;
        if ((sx > 34 && sx < 64) || (sx > 176 && sx < 206)) {
            int32_t bx = sx < 120 ? sx - 52 : sx - 194;
            c = HB_RGB(110, 66, 36);
            if (y < 6 || y > 16) c = HB_RGB(80, 46, 24);
            if (bx > -8 && bx < 8 && y > 4 && y < 18) c = (bx > -5 && bx < 5 && y > 7 && y < 15) ? HB_RGB(110, 66, 36) : C_SILVER;
        }
        return c;
    }
    if (e >= 0 && e < 3) return dimc(c, 3);
    if (e >= 3 && e < 10 && ((y >> 1) & 1) && (e < 8 || (y & 2))) return whiten(c, 3);
    if (sx > 168 && sx < 190) {                 /* the kilt pin: a thistle on a bar */
        float py = (float)(y - 140), px = (float)(sx - 172) - py * 0.18f;
        if (py >= 0.0f && py < 70.0f && px > -2.0f && px < 2.0f) return py < 10.0f ? HB_RGB(150, 80, 170) : (px > 0.5f ? C_SILVER_D : C_SILVER);
    }
    return c;
}
static void draw_splash(uint32_t t)
{
    uint32_t yy;
    int32_t x, y;
    float tt = (float)t * 0.001f, e = ease_io(((float)t - 1500.0f) / 1100.0f), sc;
    int32_t wl = (int32_t)((float)AP_EDGE * (1.0f - e)), wr = (int32_t)((float)(240 - AP_EDGE) * (1.0f - e));
    uint32_t fade = t < 450u ? t * 8u / 450u : t > SPL_LEN - 500u ? (SPL_LEN - t) * 8u / 500u : 8u;
    sc = t < 1900u ? 0.0f : 0.12f + 0.88f * pop(((float)t - 1900.0f) / 700.0f);
    if (fade > 8u) fade = 8u;
    for (yy = 0; yy < 240u; yy += 16u) {
        for (y = (int32_t)yy; y < (int32_t)yy + 16; y++) {
            uint16_t *o = strip + (uint32_t)(y - (int32_t)yy) * 240u;
            float gy = (float)(y - 120);
            for (x = 0; x < 240; x++) {
                uint16_t c;
                if (x < wl) {                   /* the left of the apron, swinging open */
                    int32_t sx = wl ? x * AP_EDGE / wl : 0;
                    c = apron_px(sx, y, tt);
                    if (e > 0.0f) c = dimc(c, 8u - (uint32_t)(e * 4.0f) - (uint32_t)(sx * 2 / AP_EDGE));
                    if (x == wl - 1 && e > 0.0f) c = C_OUT;
                } else if (x >= 240 - wr) {     /* the right, the other way */
                    int32_t sx = AP_EDGE + (wr ? (x - (240 - wr)) * (240 - AP_EDGE) / wr : 0);
                    c = apron_px(sx, y, tt);
                    if (e > 0.0f) c = dimc(c, 8u - (uint32_t)(e * 4.0f) - (uint32_t)((240 - sx) * 2 / (240 - AP_EDGE)));
                    if (x == 240 - wr && e > 0.0f) c = C_OUT;
                } else {                        /* inside: dark, a warm glow, and KILT coming at you */
                    float gx = (float)(x - 120), r2 = (gx * gx + gy * gy) * (1.0f / 14000.0f);
                    float gl = clampf(1.0f - r2, 0.0f, 1.0f) * e;
                    c = HB_RGB((uint32_t)(14.0f + 90.0f * gl), (uint32_t)(6.0f + 14.0f * gl), (uint32_t)(10.0f + 14.0f * gl));
                    if (sc > 0.01f) {
                        int32_t mx = 120 + (int32_t)(gx / sc), my = LG_H / 2 + (int32_t)((gy + 12.0f) / sc);
                        if (mx >= 0 && mx < 240 && my >= 0 && my < LG_H) {
                            uint32_t m = mask[my * 240 + mx];
                            if (m == MK_FILL) c = weave(royal, royal_len, mx >> 1, (my + (int32_t)(tt * 6.0f)) >> 1);
                            else if (m == MK_HILITE) c = whiten(weave(royal, royal_len, mx >> 1, my >> 1), 4);
                            else if (m == MK_RING) c = C_GOLD;
                            else if (m == MK_OUTLINE) c = C_OUT;
                            else if (m == MK_SHADOW) c = HB_RGB(8, 2, 4);
                        }
                    }
                }
                if (fade < 8u) c = dimc(c, fade);
                o[x] = SW(c);
            }
        }
        H->blit(0, (int32_t)yy, 240, 16, strip);
    }
    if (t > 2900u && t < SPL_LEN - 500u) H->text(0, 186, 240, 0, "THE HIGHLAND PIPES", C_GOLD, 1);
}
/* what the opening plays: the drones strike in, a roll and the bass drum as the apron opens, a flourish of the
 * chanter's own (gracenotes as the preset has them), and the moan as the bag empties into the glen */
static const uint16_t TUNE_T[] = {1650, 1950, 2250, 2550, 3150, 3350, 3550, 3950, 4150, 4350, 5300};
static const uint8_t TUNE_N[] = {69, 73, 76, 81, 79, 78, 76, 73, 76, 69, 0};
static void splash_sounds(uint32_t from, uint32_t to)
{
    uint32_t i;
#define CUE(ms) (from < (ms) && to >= (ms))
    if (CUE(250u)) push(EV_DSTART, 0, 0);
    if (CUE(1400u)) push(EV_DRUM, DRM_ROLL | 14u << 4, 70);
    if (CUE(1900u)) { push(EV_DRUM, DRM_BASS, 100); push(EV_DRUM, DRM_SNARE, 90); }
    if (CUE(1900u)) push(EV_GUST, 60, 0);
    for (i = 0; i < sizeof TUNE_T / sizeof TUNE_T[0]; i++)
        if (CUE(TUNE_T[i])) {
            if (TUNE_N[i]) push(EV_ON, TUNE_N[i], 100);
            if (i) push(EV_OFF, TUNE_N[i - 1u], 0);
            if (i == 3u || i == 9u) push(EV_DRUM, DRM_BASS, 80);
        }
    if (CUE(4350u)) push(EV_DRUM, DRM_TENOR, 70);
    if (CUE(5300u)) push(EV_DSTOP, 0, 0);
#undef CUE
}

/* ------------------------------------------------------------------------------------------------ the panel's text */
typedef struct { const char *name; uint8_t off, lo, hi; const char *const *names; } prm_t;
static const char *const GRACE_N[N_GRACE] = {"OFF", "G", "D", "E", "DOUBLE", "STRIKE", "BIRL", "AUTO"};
static const char *const DRUM_N[N_DRUMS] = {"OFF", "MARCH", "JIG", "STRATH", "REEL", "AIR", "RETREAT"};
static const char *const SCALE_N[2] = {"PIPE", "FREE"};
static const char *const KEY_N[12] = {"C", "C#", "D", "EB", "E", "F", "F#", "G", "AB", "A", "BB", "B"};
#define F_(f) ((uint8_t)__builtin_offsetof(patch_t, f))
static const prm_t PRM[N_PAGES][4] = {
    {{"WIND", F_(wind), 0, 100, 0}, {"REED", F_(reed), 0, 100, 0}, {"GRACE", F_(grace), 0, N_GRACE - 1, GRACE_N}, {"SPEED", F_(speed), 0, 100, 0}},
    {{"PIPERS", F_(pipers), 1, NPIPERS, 0}, {"DETUNE", F_(detune), 0, 100, 0}, {"SCALE", F_(scale), 0, 1, SCALE_N}, {"TUNE", F_(tune), 0, 100, 0}},
    {{"DRONES", F_(drones), 0, 100, 0}, {"BASS", F_(bass), 0, 100, 0}, {"KEY", F_(key), 0, 11, KEY_N}, {"GROAN", F_(groan), 0, 100, 0}},
    {{"ATTACK", F_(attack), 0, 100, 0}, {"RELEASE", F_(release), 0, 100, 0}, {"GLIDE", F_(glide), 0, 100, 0}, {"BAG", F_(bag), 0, 100, 0}},
    {{"GLEN", F_(glen), 0, 100, 0}, {"SIZE", F_(size), 0, 100, 0}, {"ECHO", F_(echo), 0, 100, 0}, {"TONE", F_(tone), 0, 100, 0}},
    {{"DRUMS", F_(drums), 0, N_DRUMS - 1, DRUM_N}, {"TEMPO", F_(tempo), 50, 160, 0}, {"SNARE", F_(snare), 0, 100, 0}, {"BASS", F_(bassdr), 0, 100, 0}},
    {{"PRESS", F_(press), 0, 100, 0}, {"VELO", F_(velo), 0, 100, 0}, {"GUSTS", F_(gusts), 0, 100, 0}, {"LEVEL", F_(level), 0, 100, 0}},
};
#undef F_
static const char *const PAGE_N[N_PAGES] = {"PIPES", "BAND", "DRONES", "ENVELOPE", "GLEN", "DRUMS", "TOUCH"};
static const char *const BTN_N[N_PAGES] = {"HOME", "EDIT", "LFO", "ENV", "FX", "SEQ", "GLO"};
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
    if (q->off == __builtin_offsetof(patch_t, tune)) {
        if (v == 50u) { put_s(d, "0"); return; }
        *d++ = v > 50u ? '+' : '-';
        put_u(d, v > 50u ? v - 50u : 50u - v);
        return;
    }
    if ((q->off == __builtin_offsetof(patch_t, drones) || q->off == __builtin_offsetof(patch_t, bass) ||
         q->off == __builtin_offsetof(patch_t, gusts) || q->off == __builtin_offsetof(patch_t, glide) ||
         q->off == __builtin_offsetof(patch_t, echo) || q->off == __builtin_offsetof(patch_t, glen)) && !v) {
        put_s(d, "OFF");
        return;
    }
    put_u(d, v);
}
#define C_GREY HB_RGB(165, 160, 150)
#define C_DIM HB_RGB(52, 46, 44)
#define C_RED HB_RGB(255, 84, 96)
#define OV_Y 150
static uint32_t drawn_head = ~0u, drawn_page = ~0u, drawn_vals[4];
static void tartan_strip(int32_t y, int32_t h)  /* a band of the preset's tartan */
{
    int32_t x, r;
    for (r = 0; r < h; r++) for (x = 0; x < 240; x++) strip[r * 240 + x] = SW(weave(tart, tart_len, x, y + r));
    H->blit(0, y, 240, h, strip);
}
static void draw_head(void)
{
    char t[24], *p;
    H->fill(0, 0, 240, 19, C_BLACK);
    H->text(4, 1, 50, 0, BTN_N[set.page], C_GOLD, 0);
    H->text(4 + 9 * (int32_t)slen(BTN_N[set.page]) + 6, 1, 90, 0, PAGE_N[set.page], C_WHITE, 0);
    p = set.preset < N_PRESETS ? t : put_s(t, "U");
    if (set.preset >= N_PRESETS) { p = put_u(p, set.preset - N_PRESETS + 1u); *p++ = ' '; *p = 0; }
    put_s(p, P.name);
    H->text(104, 1, 132, 0, t, C_RED, 2);
    if (HB_HOST_HAS(H, blit)) tartan_strip(19, 3);
    else H->fill(0, 19, 240, 3, tart_main);
}
static void draw_menu(uint32_t full)
{
    uint32_t k;
    static const uint16_t BAR[4] = {HB_RGB(230, 40, 60), HB_RGB(40, 170, 90), HB_RGB(80, 130, 240), C_GOLD};
    if (full) {
        H->fill(0, OV_Y, 240, 240 - OV_Y, C_BLACK);
        if (HB_HOST_HAS(H, blit)) tartan_strip(OV_Y, 3);
        for (k = 1; k < 4u; k++) H->fill((int32_t)k * 60, OV_Y + 10, 1, 54, C_DIM);
        H->text(4, 222, 232, 0, "PRESETS TARTAN  ALGO WIND", C_GREY, 1);
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
    }
    for (k = 0; k < 4u; k++) {
        const prm_t *q = &PRM[set.page][k];
        int32_t x = (int32_t)k * 60 + 2, w;
        uint32_t v = ((const uint8_t *)&P)[q->off], big;
        char d[16];
        if (v == drawn_vals[k]) continue;
        drawn_vals[k] = v;
        value_text(d, q, v);
        big = HB_HOST_HAS(H, text_w) && H->text_w(1, d) <= 56;
        H->fill(x, OV_Y + 4, 56, 64, C_BLACK);
        H->text(x, OV_Y + 6, 56, 0, q->name, C_GREY, 1);
        H->text(x, big ? OV_Y + 23 : OV_Y + 31, 56, big, d, C_WHITE, 1);
        w = (int32_t)((v - q->lo) * 48u / (uint32_t)(q->hi - q->lo));
        H->fill(x + 4, OV_Y + 60, 48, 5, C_DIM);
        H->fill(x + 4, OV_Y + 60, w, 5, BAR[k]);
    }
}
static uint8_t key_held[27];
static void leds(void)
{
    static const uint8_t PAGE_BTN[N_PAGES] = {HB_BTN_HOME, HB_BTN_EDIT, HB_BTN_LFO, HB_BTN_ENV, HB_BTN_FX, HB_BTN_SEQ, HB_BTN_GLO};
    static const uint8_t USED[] = {HB_BTN_HOME, HB_BTN_EDIT, HB_BTN_LFO, HB_BTN_ENV, HB_BTN_FX, HB_BTN_SEQ, HB_BTN_GLO,
                                   HB_BTN_PLAY, HB_BTN_REC, HB_BTN_ARP, HB_BTN_SAVE, HB_BTN_SEL, HB_BTN_OCT_DOWN, HB_BTN_OCT_UP};
    uint32_t i;
    for (i = 0; i < sizeof USED; i++) {
        uint32_t b = USED[i], on = b == PAGE_BTN[set.page] || (b == HB_BTN_PLAY && run) || (b == HB_BTN_REC && hold) ||
                                   (b == HB_BTN_ARP && P.grace) || (b == HB_BTN_SEL && vis_wind > 0.8f);
        H->led(b, on ? 1u : 2u);
    }
    for (i = 0; i < 27u; i++) H->led(HB_LED_KEY(i), key_held[i] != HB_NO_NOTE ? 2u : 0u);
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
    }
    if (need_full) { need_full = 0; full = 1; }
    if (full) { drawn_head = drawn_page = ~0u; t_frame = 0; menu_on = 0; }
    if (drawn_head != (uint32_t)set.preset + ((uint32_t)set.page << 8)) { drawn_head = (uint32_t)set.preset + ((uint32_t)set.page << 8); draw_head(); }
    /* the knobs over the kilt, for a few seconds after a touch */
    if (now - t_menu < 4000u) {
        if (!menu_on || drawn_page != set.page) { menu_on = 1; drawn_page = set.page; draw_menu(1); }
        else draw_menu(0);
    } else menu_on = 0;
    if (now - t_frame >= 40u) {
        t_frame = now;
        if (HB_HOST_HAS(H, blit)) draw_scene(menu_on ? OV_Y : 240);
#ifdef KILT_PROFILE
        {
            static uint32_t t_prof;
            char t[12], *p;
            if (now - t_prof > 1000u) { t_prof = now; prof_shown = prof_max; prof_max = 0; }
            p = put_u(t, prof_shown / 10u); *p++ = '.'; p = put_u(p, prof_shown % 10u); put_s(p, "%");
            H->text(170, 26, 66, 0, t, C_WHITE, 2);
        }
#endif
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
    push(EV_ALLOFF, 0, 0);
}
static void menu(void) { t_menu = H->ms(); }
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
    case HB_EV_KEY_PRESSURE: push(EV_PRESS, (uint32_t)(arg < 0 ? 0 : arg > 127 ? 127 : arg), 0); return;
    case HB_EV_BTN_DOWN:
        if (splash_on) { end_splash(); return; }
        switch (id) {
        case HB_BTN_HOME: set.page = PG_PIPES; menu(); break;
        case HB_BTN_EDIT: set.page = PG_BAND; menu(); break;
        case HB_BTN_LFO: set.page = PG_DRONES; menu(); break;
        case HB_BTN_ENV: set.page = PG_ENV; menu(); break;
        case HB_BTN_FX: set.page = PG_GLEN; menu(); break;
        case HB_BTN_SEQ: set.page = PG_DRUMS; menu(); break;
        case HB_BTN_GLO: set.page = PG_TOUCH; menu(); break;
        case HB_BTN_PLAY: push(EV_RUN, !run, 0); break;
        case HB_BTN_REC: push(EV_HOLD, !hold, 0); break;
        case HB_BTN_ARP: P.grace = (uint8_t)((P.grace + 1u) % N_GRACE); set.page = PG_PIPES; menu(); break;
        case HB_BTN_SEL: push(EV_GUST, 100, 0); return;
        case HB_BTN_SAVE: {
            uint32_t u = set.preset >= N_PRESETS ? set.preset - N_PRESETS : save_slot();
            bank.p[u] = P;
            bank.magic = BANK_MAGIC;
            set.preset = (uint8_t)(N_PRESETS + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "kilt: saved" : "kilt: save failed");
            menu();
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
        menu();
        switch (id) {
        case HB_ENC_PRESETS: {
            int32_t v = (int32_t)set.preset + (arg > 0 ? 1 : -1);
            load_preset((uint32_t)(v < 0 ? 0 : v > N_PRESETS + N_USER - 1 ? N_PRESETS + N_USER - 1 : v));
            return;
        }
        case HB_ENC_ALGORITHM: {
            int32_t v = (int32_t)P.wind + arg;
            P.wind = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
            set.page = PG_PIPES;
            touched();
            return;
        }
        case HB_ENC_SELECT: {
            int32_t v = (int32_t)P.drums + (arg > 0 ? 1 : -1);
            P.drums = (uint8_t)(v < 0 ? 0 : v > N_DRUMS - 1 ? N_DRUMS - 1 : v);
            set.page = PG_DRUMS;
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
    case 0xD0: push(EV_PRESS, d1 & 127u, 0); break;
    case 0xA0: push(EV_PRESS, d2 & 127u, 0); break;
    case 0xB0:
        switch (d1) {
        case 1: wheel = (float)d2 * (1.0f / 127.0f) * 0.8f; break;
        case 7: chvol = (float)d2 * (1.0f / 100.0f); break;
        case 64: push(EV_HOLD, d2 >= 64u, 0); break;
        case 120: case 123: push(EV_ALLOFF, 0, 0); break;
        default: break;
        }
        break;
    case 0xF0:
        if (st == 0xF8u) { clk_cnt++; clk_seen = sample_ctr ? sample_ctr : 1u; if (clk_cnt % (24u / D.spb) == 0u) pending_steps++; }
        else if (st == 0xFAu) {
            clk_seen = sample_ctr ? sample_ctr : 1u;   /* the clock leads from here: no step of our own before its first tick */
            run = 1; step = GROOVES[D.drums].len - 1u; bar = ~0u; clk_cnt = 23u; pending_steps = 0;   /* step 0 on the first clock after Start */
        }
        else if (st == 0xFBu) { clk_seen = sample_ctr ? sample_ctr : 1u; run = 1; }
        else if (st == 0xFCu) { run = 0; roll_n = 0; }
        break;
    default: break;
    }
}
static void note(uint32_t c, uint32_t key, uint32_t vel) { (void)c; if (vel) end_splash(); push(vel ? EV_ON : EV_OFF, key & 127u, vel); }
static void cc(uint32_t c, uint32_t num, uint32_t val) { midi(0xB0u | c, num, val); }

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
    if (p->tartan >= N_TARTAN) p->tartan = 0;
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
    royal_len = lay_sett(TA_ROYAL, royal);
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) bank.p[i] = PRESETS[i];
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.preset = 0;
        set.oct = 2;
        set.page = PG_PIPES;
        set.p = PRESETS[0];
    }
    for (i = 0; i < N_USER; i++) patch_fix(&bank.p[i]);
    patch_fix(&set.p);
    if (set.page >= N_PAGES) set.page = PG_PIPES;
    if (set.oct > 4u) set.oct = 2;
    if (set.preset >= N_PRESETS + N_USER) set.preset = 0;
    P = set.p;
    P.name[15] = 0;
    if (P.tartan >= N_TARTAN) P.tartan = 0;
    if (P.grace >= N_GRACE) P.grace = 0;
    if (P.drums >= N_DRUMS) P.drums = 0;
    if (P.pipers < 1u || P.pipers > NPIPERS) P.pipers = 1;
    build_tartan();
    derive();
    derived_rev = patch_rev;
    ch.last = -1;
    run = 0; hold = 0; dirty = 0;
    S.w = 0.0f;
    splash_on = 1;
    splash_t0 = H->ms();
    splash_last = 0;
    t_menu = 0;
    show_name();
    H->log("kilt: ready");
    return 0;
}
static void release(void) { push(EV_ALLOFF, 0, 0); run = 0; hold = 0; }

HB_DESC = {HB_ABI, "KILT", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK, midi};
