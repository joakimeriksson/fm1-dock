/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA DRUMS (va_drums.h): 16 instruments, 38 types, 7 kits, three generators, one voice an instrument. All of it
 * computed: no samples, no tables but the recipes and kits below. A sounding DRUM voice costs ~35 operations a
 * sample, a SNARE one ~55, a METAL one ~65; a silent kit nothing (vd_render returns at once). */
#include "va_drums.h"
#include "va_math.h"

#define SR 44100.0f
#define KDC 0.9850f                             /* the retrigger's fade: the old sound's last value out in ~1.5 ms */
enum { T_DRUM, T_SNARE, T_METAL };

/* a type's recipe, packed (x100: q mix aux drv gain r; 0.1 ms: tau tau2 att), by generator:
 *   f     DRUM the pitch the sweep ends on; SNARE body 1 (0: none); METAL the squares' base
 *   r     DRUM the sweep's start, times f; SNARE body 2 / body 1
 *   tau   the main decay (DRUM the amp, SNARE the noise, METAL the slow part); tau2 DRUM the sweep, SNARE the
 *         bodies (CLAP: a burst), METAL the fast part
 *   fc q hp  the band-pass and the high-pass the noise (and METAL's squares) go through (DRUM: fc 0, no noise layer)
 *   mix   the noise (SNARE: the bodies 1 - mix; METAL: the squares 1 - mix)
 *   aux   SNARE body 2's level; METAL the fast part's share
 *   att   METAL the attack; DRUM the click's level
 *   n     METAL the squares (0..6); SNARE the noise's bursts (CLAP); DRUM the click's length, ms (0: 1.2)
 *   drv   the drive into the voice's saturation (0: 1) */
typedef struct {
    uint8_t type, n, q, mix, aux, drv, gain, pad;
    uint16_t f, r, tau, tau2, fc, hp, att;
} rec_t;
#define C1(x) (uint8_t)((x) * 100.0f + 0.5f)
#define C2(x) (uint16_t)((x) * 10000.0f + 0.5f)
#define R(ty, n, f, r, tau, tau2, fc, q, hp, mix, aux, att, drv, gain) \
    {ty, n, C1(q), C1(mix), C1(aux), C1(drv), C1(gain), 0, f, (uint16_t)((r) * 100.0f + 0.5f), C2(tau), C2(tau2), fc, hp, C2(att)}
#define DR T_DRUM
#define SN T_SNARE
#define ME T_METAL
static const rec_t REC[] = {
    /*        n     f    r     tau     tau2     fc    q    hp   mix   aux    att   drv  gain */
    R(DR, 0,   48, 5.0f,  0.60f,  0.045f,    0, 0.0f,    0, 0.0f, 0.0f, 0.25f,  1.2f, 0.62f),   /*  0 KICK BOOM */
    R(DR, 0,   52, 7.0f,  0.30f,  0.028f,    0, 0.0f,    0, 0.0f, 0.0f, 0.60f,  1.8f, 0.62f),   /*  1 PUNCH */
    R(DR, 0,   60, 5.0f,  0.14f,  0.015f,    0, 0.0f,    0, 0.0f, 0.0f, 0.80f,  1.5f, 0.62f),   /*  2 TIGHT */
    R(DR, 0,   50, 8.0f,  0.35f,  0.035f,    0, 0.0f,    0, 0.0f, 0.0f, 0.40f,  2.5f, 0.55f),   /*  3 DIST */
    R(DR, 4,   52, 8.0f,  0.30f,  0.007f,    0, 0.0f,    0, 0.0f, 0.0f, 1.20f,  1.4f, 0.66f),   /*  4 EDM: a 4 ms click, a
                                                                             * fast drop, a driven sub held ~0.15 s */
    R(DR, 2,   55, 6.0f,  0.08f,  0.010f,    0, 0.0f,    0, 0.0f, 0.0f, 1.00f,  2.0f, 0.64f),   /*  5 DNB: a 2 ms click, a
                                                                             * sweep from ~330 Hz in ~10 ms, a short body */
    R(SN, 0,  480, 3.5f,  0.014f, 0.016f, 5000, 1.0f, 2500, 0.35f, 0.7f, 0.0f,  1.0f, 0.55f),   /*  6 RIM */
    R(SN, 0,  820, 2.2f,  0.008f, 0.010f, 6000, 1.0f, 3500, 0.60f, 0.5f, 0.0f,  1.0f, 0.55f),   /*  7 STICK */
    R(SN, 0,  185, 1.78f, 0.12f,  0.110f, 4000, 0.8f, 1200, 0.35f, 0.6f, 0.0f,  1.0f, 0.55f),   /*  8 SNARE TONAL */
    R(SN, 0,  200, 1.7f,  0.18f,  0.050f, 6500, 0.7f, 2000, 0.75f, 0.5f, 0.0f,  1.0f, 0.55f),   /*  9 SNAPPY */
    R(SN, 0,  150, 1.6f,  0.28f,  0.140f, 3000, 0.7f,  700, 0.55f, 0.7f, 0.0f,  1.4f, 0.55f),   /* 10 FAT */
    R(SN, 0,  210, 1.62f, 0.13f,  0.022f, 3200, 0.5f,  900, 0.62f, 0.5f, 0.0f,  1.6f, 0.60f),   /* 11 BREAK: short bodies, wide noise */
    R(SN, 0,  240, 1.5f,  0.09f,  0.015f, 5000, 0.6f, 1600, 0.75f, 0.4f, 0.0f,  2.2f, 0.60f),   /* 12 CRACK: brighter, harder */
    R(SN, 4,    0, 1.0f,  0.18f,  0.004f, 1100, 1.6f,  600, 1.0f,  0.0f, 0.0f,  1.0f, 0.90f),   /* 13 CLAP CLASSIC */
    R(SN, 3,    0, 1.0f,  0.07f,  0.003f, 1500, 1.4f,  800, 1.0f,  0.0f, 0.0f,  1.0f, 0.90f),   /* 14 TIGHT */
    R(SN, 6,    0, 1.0f,  0.45f,  0.005f,  900, 1.2f,  400, 1.0f,  0.0f, 0.0f,  1.0f, 0.85f),   /* 15 BIG */
    R(SN, 0, 2450, 1.0f,  0.005f, 0.045f, 5000, 1.0f, 2000, 0.0f,  0.0f, 0.0f,  1.0f, 0.35f),   /* 16 CLAVE */
    R(SN, 0, 1100, 2.4f,  0.006f, 0.060f, 3000, 1.0f, 1000, 0.05f, 0.4f, 0.0f,  1.0f, 0.40f),   /* 17 WOOD */
    R(DR, 0,  128, 1.6f,  0.32f,  0.050f,    0, 0.0f,    0, 0.0f,  0.0f, 0.15f, 1.0f, 0.45f),   /* 18 TOM SINE */
    R(DR, 0,  128, 1.5f,  0.30f,  0.040f, 1800, 0.8f,  200, 0.35f, 0.0f, 0.20f, 1.0f, 0.45f),   /* 19 NOISY */
    R(DR, 0,  115, 3.0f,  0.40f,  0.120f,    0, 0.0f,    0, 0.0f,  0.0f, 0.10f, 1.3f, 0.45f),   /* 20 SWEEP */
    R(ME, 6,  330, 0.0f,  0.045f, 0.008f, 9500, 1.2f, 7000, 0.25f, 0.4f, 0.0f,  1.0f, 0.80f),   /* 21 HAT METAL */
    R(ME, 0,    0, 0.0f,  0.040f, 0.006f, 10000, 0.8f, 7500, 1.0f, 0.3f, 0.0f,  1.0f, 0.80f),   /* 22 NOISE */
    R(ME, 6,  520, 0.0f,  0.035f, 0.005f, 12000, 1.0f, 9000, 0.4f, 0.5f, 0.0f,  1.0f, 0.75f),   /* 23 BRIGHT */
    R(ME, 6,  600, 0.0f,  0.030f, 0.004f, 11000, 0.9f, 8000, 0.55f, 0.5f, 0.0f, 1.0f, 0.90f),   /* 24 CRISP: short, high, hard */
    R(DR, 0,  300, 1.25f, 0.16f,  0.020f,    0, 0.0f,    0, 0.0f,  0.0f, 0.08f, 1.2f, 0.40f),   /* 25 CONGA */
    R(DR, 0,  420, 1.3f,  0.10f,  0.012f,    0, 0.0f,    0, 0.0f,  0.0f, 0.12f, 1.2f, 0.40f),   /* 26 BONGO */
    R(ME, 0,    0, 0.0f,  0.070f, 0.010f, 7500, 1.0f, 4500, 1.0f,  0.0f, 0.012f, 1.0f, 0.60f),  /* 27 SHAKER */
    R(ME, 0,    0, 0.0f,  0.045f, 0.010f, 10000, 1.5f, 6500, 1.0f, 0.0f, 0.004f, 1.0f, 0.60f),  /* 28 CABASA */
    R(ME, 2,  560, 0.0f,  0.28f,  0.012f,  820, 2.5f,  300, 0.0f,  0.6f, 0.0f,  1.0f, 0.45f),   /* 29 COWBELL */
    R(ME, 4,  620, 0.0f,  0.35f,  0.010f, 1400, 2.0f,  500, 0.0f,  0.5f, 0.0f,  1.0f, 0.45f),   /* 30 METAL */
    R(ME, 6,  410, 0.0f,  1.40f,  0.050f, 7000, 0.7f, 3800, 0.5f,  0.5f, 0.0f,  1.0f, 0.45f),   /* 31 CRASH */
    R(ME, 6,  520, 0.0f,  0.55f,  0.020f, 9000, 0.8f, 5000, 0.55f, 0.5f, 0.0f,  1.0f, 0.45f),   /* 32 SPLASH */
    R(ME, 0,    0, 0.0f,  1.60f,  0.080f, 6000, 0.5f, 3000, 1.0f,  0.4f, 0.0f,  1.0f, 0.45f),   /* 33 NOISE */
    R(ME, 6, 1150, 0.0f,  0.22f,  0.020f, 8500, 1.2f, 5500, 0.5f,  0.3f, 0.004f, 1.0f, 0.50f),  /* 34 TAMB */
    R(ME, 6, 1600, 0.0f,  0.35f,  0.030f, 10000, 1.5f, 7000, 0.3f, 0.3f, 0.002f, 1.0f, 0.50f),  /* 35 JINGLE */
    R(ME, 6,  370, 0.0f,  1.30f,  0.030f, 5200, 1.0f, 2600, 0.15f, 0.3f, 0.0f,  1.0f, 0.60f),   /* 36 RIDE */
    R(ME, 3,  600, 0.0f,  0.90f,  0.010f, 2600, 2.2f,  900, 0.05f, 0.5f, 0.0f,  1.0f, 0.55f),   /* 37 BELL */
};
static const char TNAME[][7] = {"BOOM", "PUNCH", "TIGHT", "DIST", "EDM", "DNB", "RIM", "STICK", "TONAL", "SNAPPY",
    "FAT", "BREAK", "CRACK", "CLASSC", "TIGHT", "BIG", "CLAVE", "WOOD", "SINE", "NOISY", "SWEEP", "METAL", "NOISE",
    "BRIGHT", "CRISP", "CONGA", "BONGO",
    "SHAKER", "CABASA", "BELL", "METAL", "CRASH", "SPLASH", "NOISE", "TAMB", "JINGLE", "RIDE", "BELL"};
/* an instrument: its first type, how many, its pitch (x 1/64: the toms share their types) and decay (x 1/4: the
 * hats share theirs), its pan as made */
static const struct { uint8_t first, n, fm, dm, pan; } SL[VD_N] = {
    {0, 6, 64, 4, 64}, {6, 2, 64, 4, 56}, {8, 5, 64, 4, 64}, {13, 3, 64, 4, 67}, {16, 2, 64, 4, 74}, {18, 3, 44, 4, 46},
    {21, 4, 64, 4, 72}, {25, 2, 64, 4, 74}, {27, 2, 64, 4, 75}, {18, 3, 64, 4, 62}, {21, 4, 64, 40, 72},
    {29, 2, 64, 4, 56}, {18, 3, 88, 4, 78}, {31, 3, 64, 4, 54}, {34, 2, 64, 4, 78}, {36, 2, 64, 4, 74}};
const char vd_name[VD_N][7] = {"KICK", "RIM", "SNARE", "CLAP", "CLAVE", "LO TOM", "CL HAT", "CONGA",
                               "SHAKER", "MD TOM", "OP HAT", "COWBEL", "HI TOM", "CRASH", "TAMB", "RIDE"};
static const float RAT[6] = {1.0f, 1.4471f, 1.6170f, 1.9265f, 2.5028f, 2.6637f};   /* the squares, inharmonic */
int vd_types(int s) { return SL[s].n; }
const char *vd_type_name(int s, int t) { return TNAME[SL[s].first + t]; }

/* the kits: what each changes from STANDARD (every instrument's type 0, its parameters as made): (instrument << 4 |
 * parameter, value) pairs; parameter 9 the kit's CHARACTER, 10 its LEVEL; 0xFF ends a kit */
const char vd_kit_name[VD_NKITS][8] = {"STANDRD", "CLUB", "BOOMY", "TIGHT", "LOFI", "ELECTRO", "EDM", "DNB"};
#define K(s, p, v) (uint8_t)((s) << 4 | (p)), (v)
#define KCHAR 9
#define KLEV 10
static const uint8_t KITS[] = {
    0xFF,
    K(VD_KICK, VD_TYPE, 1), K(VD_KICK, VD_DRIVE, 80), K(VD_SNARE, VD_TYPE, 1), K(VD_CLAP, VD_DECAY, 72),
    K(VD_CHH, VD_TONE, 76), K(VD_OHH, VD_TONE, 76), K(VD_OHH, VD_DECAY, 56), K(0, KCHAR, 30), 0xFF,
    K(VD_KICK, VD_DECAY, 84), K(VD_KICK, VD_TUNE, 61), K(VD_LTOM, VD_TYPE, 2), K(VD_MTOM, VD_TYPE, 2),
    K(VD_HTOM, VD_TYPE, 2), K(VD_LTOM, VD_DECAY, 80), K(VD_MTOM, VD_DECAY, 80), K(VD_HTOM, VD_DECAY, 80),
    K(VD_SNARE, VD_TYPE, 2), K(VD_CLAP, VD_TYPE, 2), K(VD_CRASH, VD_DECAY, 80), K(0, KCHAR, 20), 0xFF,
    K(VD_KICK, VD_TYPE, 2), K(VD_SNARE, VD_TYPE, 1), K(VD_SNARE, VD_DECAY, 44), K(VD_CLAP, VD_TYPE, 1),
    K(VD_CHH, VD_DECAY, 48), K(VD_OHH, VD_DECAY, 48), K(VD_LTOM, VD_DECAY, 44), K(VD_MTOM, VD_DECAY, 44),
    K(VD_HTOM, VD_DECAY, 44), K(0, KCHAR, 10), 0xFF,
    K(VD_KICK, VD_TONE, 50), K(VD_SNARE, VD_TUNE, 60), K(VD_CHH, VD_TYPE, 1), K(VD_OHH, VD_TYPE, 1),
    K(VD_CHH, VD_TONE, 40), K(VD_OHH, VD_TONE, 40), K(VD_CRASH, VD_TYPE, 2), K(VD_CRASH, VD_TONE, 40),
    K(VD_RIDE, VD_TONE, 44), K(0, KCHAR, 90), K(0, KLEV, 118), 0xFF,
    K(VD_KICK, VD_TYPE, 3), K(VD_KICK, VD_TUNE, 66), K(VD_SNARE, VD_TYPE, 1), K(VD_SNARE, VD_TONE, 80),
    K(VD_SNARE, VD_NOISE, 80), K(VD_CHH, VD_TYPE, 2), K(VD_OHH, VD_TYPE, 2), K(VD_LTOM, VD_TYPE, 2),
    K(VD_MTOM, VD_TYPE, 2), K(VD_HTOM, VD_TYPE, 2), K(VD_COWBELL, VD_TYPE, 1), K(VD_RIDE, VD_TYPE, 1),
    K(0, KCHAR, 50), K(0, KLEV, 108), 0xFF,
    K(VD_KICK, VD_TYPE, 4), K(VD_KICK, VD_TUNE, 65), K(VD_SNARE, VD_TYPE, 3), K(VD_SNARE, VD_LEVEL, 124),
    K(VD_SNARE, VD_TONE, 84), K(VD_SNARE, VD_DECAY, 76), K(VD_SNARE, VD_DRIVE, 80),
    K(VD_CLAP, VD_LEVEL, 104), K(VD_CLAP, VD_TONE, 84), K(VD_CLAP, VD_DECAY, 58), K(VD_CHH, VD_TYPE, 2), K(VD_OHH, VD_TYPE, 2),
    K(VD_OHH, VD_DECAY, 60), K(VD_CRASH, VD_DECAY, 76), 0xFF,   /* (CHARACTER as STANDRD's: at 36 the kick, clap and
                                                                    * snare together clipped the bus flat on 2 and 4) */
    K(VD_KICK, VD_TYPE, 5), K(VD_KICK, VD_CLICK, 76), K(VD_KICK, VD_LEVEL, 112), K(VD_SNARE, VD_TYPE, 3),
    K(VD_SNARE, VD_TUNE, 66), K(VD_SNARE, VD_DECAY, 60), K(VD_SNARE, VD_CLICK, 96), K(VD_SNARE, VD_LEVEL, 110),
    K(VD_CLAP, VD_TYPE, 1), K(VD_CLAP, VD_DECAY, 50), K(VD_CLAP, VD_TONE, 60), K(VD_CLAP, VD_LEVEL, 80),
    K(VD_CHH, VD_TYPE, 3), K(VD_CHH, VD_LEVEL, 122), K(VD_OHH, VD_TYPE, 3), K(VD_OHH, VD_DECAY, 50),
    K(VD_OHH, VD_LEVEL, 110), K(VD_SHAKER, VD_DECAY, 40), K(VD_SHAKER, VD_LEVEL, 92), K(VD_RIDE, VD_DECAY, 50),
    K(VD_RIDE, VD_TONE, 76), K(VD_RIDE, VD_LEVEL, 84), K(VD_HTOM, VD_TYPE, 1), K(VD_HTOM, VD_TUNE, 66),
    K(VD_HTOM, VD_DECAY, 40), K(VD_HTOM, VD_LEVEL, 96), K(VD_MTOM, VD_TYPE, 1), K(VD_MTOM, VD_TUNE, 62),
    K(VD_LTOM, VD_TYPE, 1), K(VD_LTOM, VD_TUNE, 57), K(VD_LTOM, VD_DECAY, 40), K(VD_LTOM, VD_LEVEL, 96),
    K(VD_MTOM, VD_DECAY, 40), K(VD_MTOM, VD_LEVEL, 96), K(VD_CRASH, VD_DECAY, 52), K(VD_CRASH, VD_LEVEL, 84),
    K(0, KCHAR, 24), K(0, KLEV, 104), 0xFF};   /* DNB: short kicks and snares, crisp hats (172 BPM breaks) */
void vd_kit_load(vd_cfg_t *c, int kit)
{
    const uint8_t *q = KITS;
    for (int s = 0; s < VD_N; s++) {
        for (int i = 0; i < VD_NP; i++) c->p[s][i] = 64;
        c->p[s][VD_TYPE] = 0; c->p[s][VD_LEVEL] = 100; c->p[s][VD_PAN] = SL[s].pan;
    }
    c->level = 88; c->character = 16; c->magic = VD_MAGIC;
    while (kit-- > 0 && kit < VD_NKITS) while (*q++ != 0xFFu) q++;
    for (; *q != 0xFFu; q += 2) {
        uint32_t p = q[0] & 15u;
        if (p == KCHAR) c->character = q[1]; else if (p == KLEV) c->level = q[1]; else c->p[q[0] >> 4][p] = q[1];
    }
}
int vd_cfg_ok(vd_cfg_t *c)
{
    if (c->magic != VD_MAGIC || c->map > 1u || c->level > 127u || c->character > 127u) return 0;
    for (int s = 0; s < VD_N; s++) {
        uint8_t *p = c->p[s];
        for (int i = 0; i < VD_NP; i++) if (p[i] > 127u) p[i] = 64;
        if (p[VD_TYPE] >= SL[s].n) p[VD_TYPE] = 0;
        if (p[VD_TUNE] < 40u) p[VD_TUNE] = 40; else if (p[VD_TUNE] > 88u) p[VD_TUNE] = 88;
    }
    return 1;
}

/* notes 35..82 (GM's drum notes): the instrument each plays; 36..51 are the pads, one instrument each (PADS). GM
 * (map 1): its second snare, low tom, pedal hat, low-mid tom and high tom (40 43 44 47 50) on the snare, the toms and
 * the closed hat instead of CLAVE, CONGA, SHAKER, COWBELL and TAMB (which GM has on 75, 63, 82, 56 and 54) */
#define X 255u
static const uint8_t MAP[48] = {
    VD_KICK, VD_KICK, VD_RIM, VD_SNARE, VD_CLAP, VD_CLAVE, VD_LTOM, VD_CHH, VD_CONGA, VD_SHAKER,       /* 35..44 */
    VD_MTOM, VD_OHH, VD_COWBELL, VD_HTOM, VD_CRASH, VD_TAMB, VD_RIDE, VD_CRASH, VD_RIDE, VD_TAMB,      /* 45..54 */
    VD_CRASH, VD_COWBELL, VD_CRASH, X, VD_RIDE, VD_CONGA, VD_CONGA, VD_CONGA, VD_CONGA, VD_CONGA,      /* 55..64 */
    X, X, VD_COWBELL, VD_COWBELL, VD_SHAKER, VD_SHAKER, X, X, X, X,                                    /* 65..74 */
    VD_CLAVE, VD_CLAVE, VD_CLAVE, X, X, X, X, VD_SHAKER};                                               /* 75..82 */
int vd_sound(uint32_t note, uint32_t map)
{
    static const uint8_t GM[5][2] = {{40, VD_SNARE}, {43, VD_LTOM}, {44, VD_CHH}, {47, VD_MTOM}, {50, VD_HTOM}};
    if (note < 35u || note > 82u) return -1;
    if (map) for (int i = 0; i < 5; i++) if (GM[i][0] == note) return GM[i][1];
    return MAP[note - 35u] == X ? -1 : MAP[note - 35u];
}

void vd_init(vd_kit_t *k, const vd_cfg_t *c)
{
    k->cfg = c;
    k->rng = 0x6C8E9CF5u;
    k->genv = 0.0f;
    vd_stop(k);
}
void vd_stop(vd_kit_t *k) { for (int s = 0; s < VD_N; s++) { k->v[s].on = 0; k->v[s].dc = k->v[s].last = 0.0f; } }
int vd_active(const vd_kit_t *k)
{
    for (int s = 0; s < VD_N; s++) if (k->v[s].on) return 1;
    return 0;
}

__attribute__((noinline)) static float dk(float tau) { return va_exp2(-VA_LOG2E / (tau * SR)); }   /* a decay's factor a sample */
__attribute__((noinline)) static float ex(const uint8_t *p, int i, float per) { return va_exp2((float)((int32_t)p[i] - 64) * per); }
static void svf_set(float *c, float fc, float q)    /* TPT state-variable: a1 a2 a3 k */
{
    if (fc > 18000.0f) fc = 18000.0f;
    float g = va_tan(VA_PI * fc / SR), k = 1.0f / q;
    c[0] = 1.0f / (1.0f + g * (g + k)); c[1] = g * c[0]; c[2] = g * c[1]; c[3] = k;
}
/* x through the band-pass (its peak at 1) and then the high-pass */
static inline float bphp(vd_voice_t *v, float x)
{
    float *c = v->bc, *s = v->bs;
    float v3 = x - s[1], v1 = c[0] * s[0] + c[1] * v3, v2 = s[1] + c[1] * s[0] + c[2] * v3;
    s[0] = 2.0f * v1 - s[0]; s[1] = 2.0f * v2 - s[1];
    x = v1 * c[3];
    c = v->hc; s = v->hs;
    v3 = x - s[1]; v1 = c[0] * s[0] + c[1] * v3; v2 = s[1] + c[1] * s[0] + c[2] * v3;
    s[0] = 2.0f * v1 - s[0]; s[1] = 2.0f * v2 - s[1];
    return x - c[3] * v1 - v2;
}
static inline float vsin(float ph)              /* sin(2 pi ph), ph 0..1: a parabola, refined (~0.1 %) */
{
    float x = 1.0f - 2.0f * ph, y = 4.0f * x * (1.0f - va_abs(x));
    return y + 0.225f * (y * va_abs(y) - y);
}
static inline float sat(float x)                /* a cubic soft clip, no division: x - 4x^3/27, ~linear below 0.3,
                                                 * 1 (and flat) from 1.5 */
{
    x = va_clamp(x, -1.5f, 1.5f);
    return x - 0.148148148f * x * x * x;
}
static inline float noise(uint32_t *r)
{
    uint32_t x = *r;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *r = x;
    return (float)(int32_t)x * 4.656613e-10f;
}

void vd_trigger(vd_kit_t *k, int s, uint32_t vel)
{
    if (s < 0 || s >= VD_N || !vel) return;
    const uint8_t *p = k->cfg->p[s];
    const rec_t *d = &REC[SL[s].first + (p[VD_TYPE] < SL[s].n ? p[VD_TYPE] : 0)];
    vd_voice_t *v = &k->v[s];
    float tune = ex(p, VD_TUNE, 1.0f / 12.0f) * (float)SL[s].fm * (1.0f / 64.0f), dm = ex(p, VD_DECAY, 1.0f / 32.0f);
    float cf = ex(p, VD_CLICK, 1.0f / 32.0f), t = (float)((int32_t)p[VD_TONE] - 64) * (1.0f / 64.0f), tm = va_exp2(t);
    float mix = va_clamp((float)d->mix * 0.01f + (float)((int32_t)p[VD_NOISE] - 64) * (1.0f / 128.0f), 0.0f, 1.0f);
    float tau = (float)d->tau * 1e-4f, tau2 = (float)d->tau2 * 1e-4f, att = (float)d->att * 1e-4f;
    float g = (float)vel * (1.0f / 127.0f), lv = (float)p[VD_LEVEL] * 0.01f, gv = g;
    /* the velocity is the tone too, not the level alone: softer, the noise's band lower (vel 64 -0.35 octave), the
     * kick's click and sweep less; a ghost note is a darker hit, not a quieter copy */
    float fc = (float)d->fc * tm * va_exp2(0.7f * (gv - 1.0f)), q = (float)d->q * 0.01f;
    float pan = (float)((int32_t)p[VD_PAN] - 64) * (1.0f / 128.0f);
    g = g * (0.35f + 0.65f * g) * lv * lv * (float)d->gain * 0.01f;
    v->dc = v->on ? v->last : 0.0f;             /* (what the old hit had reached: faded out, not cut) */
    v->on = 1;
    v->rc = d;
    v->gl = g * (1.0f - pan); v->gr = g * (1.0f + pan);
    v->pre = (d->drv ? (float)d->drv * 0.01f : 1.0f) * ex(p, VD_DRIVE, 1.0f / 32.0f);
    v->nrm = 1.0f / sat(v->pre);
    v->env = v->e2 = v->pe = 1.0f;
    v->ke = dk(tau * dm * (float)SL[s].dm * 0.25f);
    v->ph = v->ph2 = 0.0f;
    v->bs[0] = v->bs[1] = v->hs[0] = v->hs[1] = 0.0f;
    v->at = 0.0f;
    v->cnt = 0; v->burst = 0; v->knee = 0;
    v->inc = (float)d->f * tune * (1.0f / SR);
    v->mix = mix;
    v->aux = (float)d->aux * 0.01f;
    if (d->type == T_DRUM) {
        v->dep = ((float)d->r * 0.01f - 1.0f) * tm * (0.6f + 0.4f * gv);   /* TONE: the sweep's depth */
        v->kp = dk(tau2);
        v->k2 = dk(d->n ? (float)d->n * 0.001f : 0.0012f);   /* the click's length (n ms; 1.2 ms as made) */
        v->aux = att * cf * (0.3f + 0.7f * gv); /* CLICK: the click */
        if (!d->fc) v->mix = 0.0f;
        fc = (float)d->fc;
    } else if (d->type == T_SNARE) {
        v->inc2 = v->inc * (float)d->r * 0.01f;
        v->dep = 0.25f * cf;                    /* CLICK: the bodies' drop (x 1.25 to 1 in ~8 ms, as made) */
        v->kp = dk(0.008f);
        v->k2 = dk(d->n ? tau2 : tau2 * (0.5f + 0.5f * dm));   /* (CLAP: a burst's decay) */
        v->kb = d->f ? 1.0f - mix : 0.0f;
        v->burst = d->n ? (uint8_t)(d->n - 1u) : 0u;
    } else {
        for (int i = 0; i < 6; i++) {
            v->minc[i] = (uint32_t)((float)d->f * tune * RAT[i] * (4294967296.0f / SR));
            v->mph[i] = k->rng = k->rng * 1664525u + 1013904223u;
        }
        v->k2 = dk(tau2 * dm);
        if (!d->n) v->mix = 1.0f;
        v->kb = d->n ? (1.0f - v->mix) / (float)d->n : 0.0f;
        att = (att + 0.0003f) * va_exp2((float)(64 - (int32_t)p[VD_CLICK]) * (1.0f / 12.0f));   /* CLICK: the attack */
        if (att > 0.0004f) { v->at = 1.0f; v->kat = dk(att); }
    }
    if (fc > 0.0f) {
        svf_set(v->bc, fc, q);
        svf_set(v->hc, (float)d->hp * (d->type == T_DRUM ? 1.0f : va_exp2(0.5f * t)), 0.707f);
    }
    if (s == VD_CHH && k->v[VD_OHH].on)         /* the closed hat chokes the open one (out in ~6 ms) */
        k->v[VD_OHH].ke = k->v[VD_OHH].k2 = dk(0.006f);
    v->wait = 0;
}
void vd_trigger_at(vd_kit_t *k, int s, uint32_t vel, uint32_t at)
{
    vd_trigger(k, s, vel);
    if (s >= 0 && s < VD_N && vel) k->v[s].wait = (uint16_t)(at < 256u ? at : 0u);
}

static void voice(vd_kit_t *k, vd_voice_t *v, int n)
{
    const rec_t *d = (const rec_t *)v->rc;
    float *bl = k->bl, *br = k->br, gl = v->gl, gr = v->gr, dc = v->dc, y = 0.0f, pre = v->pre, nrm = v->nrm;
    uint32_t r = k->rng;
    int i, i0 = v->wait < (uint32_t)n ? (int)v->wait : 0;
    v->wait = 0;
    for (i = 0; i < i0; i++) { bl[i] += dc; br[i] += dc; dc *= KDC; }   /* (a hit later in the block: the last fades) */
    /* the knee: a tone 24 dB down decays 4 x faster from there (a block's start), its length as heard the same but no
     * low tail ringing on under the next hits (an exponential to -60 dB: a 0.6 s kick sounded for 4 s) */
    if (d->type == T_DRUM && !(v->knee & 1u) && v->env < 0.063f) { v->ke *= v->ke; v->ke *= v->ke; v->knee |= 1u; }
    if (d->type == T_SNARE && !d->n && !(v->knee & 2u) && v->e2 < 0.063f) { v->k2 *= v->k2; v->k2 *= v->k2; v->knee |= 2u; }
    if (d->type == T_DRUM) {
        for (i = i0; i < n; i++) {
            v->ph += v->inc * (1.0f + v->dep * v->pe);
            if (v->ph >= 1.0f) v->ph -= 1.0f;
            v->pe *= v->kp;
            float z = noise(&r);
            y = vsin(v->ph) * v->env + z * v->e2 * v->aux;
            if (v->mix > 0.0f) y += bphp(v, z) * v->env * v->mix;
            y = sat(y * pre) * nrm;
            v->env *= v->ke; v->e2 *= v->k2;
            bl[i] += y * gl + dc; br[i] += y * gr + dc; dc *= KDC;
        }
    } else if (d->type == T_SNARE) {
        for (i = i0; i < n; i++) {
            y = bphp(v, noise(&r)) * v->env * v->mix;
            if (v->burst) {                     /* CLAP: a new burst every 10 ms, then the tail */
                v->env *= v->k2;
                if (++v->cnt >= 441u) { v->cnt = 0; v->env = 1.0f; v->burst--; }
            } else v->env *= v->ke;
            if (v->kb > 0.0f) {
                float m = 1.0f + v->dep * v->pe;
                v->pe *= v->kp;
                v->ph += v->inc * m; if (v->ph >= 1.0f) v->ph -= 1.0f;
                v->ph2 += v->inc2 * m; if (v->ph2 >= 1.0f) v->ph2 -= 1.0f;
                y += (vsin(v->ph) + v->aux * vsin(v->ph2)) * v->e2 * v->kb;
                v->e2 *= v->k2;
            }
            y = sat(y * pre) * nrm;
            bl[i] += y * gl + dc; br[i] += y * gr + dc; dc *= KDC;
        }
        if (v->kb <= 0.0f) v->e2 = 0.0f;
    } else {
        int no = d->n;
        for (i = i0; i < n; i++) {
            int32_t c = 0;
            for (int j = 0; j < no; j++) { v->mph[j] += v->minc[j]; c += (int32_t)v->mph[j] >> 31; }
            float x = (float)(no + 2 * c) * v->kb + noise(&r) * v->mix;
            y = bphp(v, x) * (v->env * (1.0f - v->aux) + v->e2 * v->aux) * (1.0f - v->at);
            y = sat(y * pre) * nrm;
            v->env *= v->ke; v->e2 *= v->k2; v->at *= v->kat;
            bl[i] += y * gl + dc; br[i] += y * gr + dc; dc *= KDC;
        }
    }
    k->rng = r;
    v->dc = dc;
    v->last = y * 0.5f * (gl + gr) + dc;
    if (v->env < 1e-3f && v->e2 < 1e-3f && !v->burst) v->on = 0;   /* (-60 dB: gone under any mix; the crash's and the ride's
                                                 * tails 30 % shorter in time, not in sound) */
}

void vd_render(vd_kit_t *k, float *L, float *R, int n)
{
    int s, i;
    const float TH = 0.30f, KA = 0.0056f, KR = 0.00025f;   /* (the bus's compressor, below) */
    if (n > 256) n = 256;
    if (!vd_active(k)) { k->genv *= 1.0f - KR * (float)n; if (k->genv < 1e-9f) k->genv = 0.0f; return; }   /* (it lets go in the silence too) */
    for (i = 0; i < n; i++) k->bl[i] = k->br[i] = 0.0f;
    for (s = 0; s < VD_N; s++) if (k->v[s].on) voice(k, &k->v[s], n);
    /* the bus: CHARACTER drives it into a compressor (the glue: a peak follower, 4 ms up, 90 ms down, its ratio and
     * the drive rising together; the hits' first milliseconds through before it closes, the punch) and then the
     * saturation (made up for in part), LEVEL after */
    float c = (float)k->cfg->character * (1.0f / 127.0f), pre = 1.0f + 4.0f * c;
    float lv = (float)k->cfg->level * (1.0f / 127.0f), post = lv * lv / (1.0f + 2.4f * c);
    float e = k->genv, s1 = 2.4f * c * (1.0f - c), mk = 1.0f + s1;           /* (s1: most at CHARACTER 64, ~4:1; less above, where the saturation crushes) */
    /* (KA, KR: 1 - exp(-1 / (44100 x 4 ms)), x 90 ms) */
    for (i = 0; i < n; i++) {
        float l = k->bl[i] * pre, r = k->br[i] * pre, a = va_max(l > 0.0f ? l : -l, r > 0.0f ? r : -r);
        e += (a - e) * (a > e ? KA : KR);
        float g = mk / (1.0f + s1 * va_max(e - TH, 0.0f) * (1.0f / TH));   /* (and made up for: the body back up) */
        l *= g; r *= g;
        L[i] += sat(l) * post; R[i] += sat(r) * post;
    }
    k->genv = e < 1e-9f ? 0.0f : e;
}
