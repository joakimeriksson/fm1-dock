/* SPDX-License-Identifier: GPL-3.0-only */
/* FM1-xchord core (xchord.h): scales, chords, the key map, the modifiers, HOLD, strum and the
 * MIDI they send. No platform in here. */
#include "xchord.h"

/* ------------------------------------------------------------------ tables --- */
const char *const XC_NOTE[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
const char *const XC_CPLX_NAME[XC_NCPLX] = {"TRIAD", "6", "7", "9", "11", "ADD11"};
const char *const XC_SUS_NAME[XC_NSUS] = {"-", "SUS2", "SUS4"};

typedef struct {
    const char *name;
    uint8_t n;                         /* notes in the scale (lit) */
    uint8_t iv[7];                     /* the scale's notes above the root */
    uint8_t harm;                      /* the heptatonic scale its chords come from (an index here) */
} xc_scale_t;

static const xc_scale_t SC[] = {
    {"MAJOR", 7, {0, 2, 4, 5, 7, 9, 11}, 0},
    {"MINOR", 7, {0, 2, 3, 5, 7, 8, 10}, 1},
    {"DORIAN", 7, {0, 2, 3, 5, 7, 9, 10}, 2},
    {"PHRYGIAN", 7, {0, 1, 3, 5, 7, 8, 10}, 3},
    {"LYDIAN", 7, {0, 2, 4, 6, 7, 9, 11}, 4},
    {"MIXOLYDIAN", 7, {0, 2, 4, 5, 7, 9, 10}, 5},
    {"LOCRIAN", 7, {0, 1, 3, 5, 6, 8, 10}, 6},
    {"HARMONIC MINOR", 7, {0, 2, 3, 5, 7, 8, 11}, 7},
    {"MELODIC MINOR", 7, {0, 2, 3, 5, 7, 9, 11}, 8},
    {"HARMONIC MAJOR", 7, {0, 2, 4, 5, 7, 8, 11}, 9},
    {"PHRYGIAN DOM", 7, {0, 1, 4, 5, 7, 8, 10}, 10},
    {"HUNGARIAN MINOR", 7, {0, 2, 3, 6, 7, 8, 11}, 11},
    {"DOUBLE HARMONIC", 7, {0, 1, 4, 5, 7, 8, 11}, 12},
    {"MAJOR PENTA", 5, {0, 2, 4, 7, 9}, 0},      /* chords: the major scale's */
    {"MINOR PENTA", 5, {0, 3, 5, 7, 10}, 1},     /* chords: natural minor's */
    {"BLUES", 6, {0, 3, 5, 6, 7, 10}, 1},        /* natural minor's; the b5 a diminished chord */
};
#define NSC (sizeof SC / sizeof SC[0])
/* a key outside its scale's chord scale (the blues' b5): stacked minor thirds (a diminished chord) */
static const uint8_t DIMSC[7] = {0, 2, 3, 5, 6, 8, 9};

uint32_t xc_nscales(void) { return NSC; }
const char *xc_scale_name(uint32_t i) { return i < NSC ? SC[i].name : "?"; }

/* white keys F3 G3 A3 B3 C4 ... G5 as key numbers; black keys and their modifiers */
static const uint8_t WHITE_KEY[XC_NWHITE] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
/* the 11 black keys F#3 G#3 A#3 C#4 D#4 | F#4 G#4 A#4 | C#5 D#5 | F#5 (owner's map, 0.2): the lower five set
 * the chord, the next three its inversion (1st, 2nd, 3rd; the one it has again: root position), C#5 / D#5
 * its octave, the top one clears. Sus is in the key's own edit (SEL + key, K4). */
static const uint8_t BLACK_KEY[11] = {1, 3, 5, 8, 10, 13, 15, 17, 20, 22, 25};
static const uint8_t BLACK_MOD[11] = {XM_TRIAD, XM_SEVEN, XM_NINE, XM_ELEVEN, XM_ADD11,
                                      XM_INV1, XM_INV2, XM_INV3, XM_OCT_DN, XM_OCT_UP, XM_CLEAR};

/* ----------------------------------------------------------------- helpers --- */
static int mod12(int v) { v %= 12; return v < 0 ? v + 12 : v; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static int fold(int n)                  /* a single note past MIDI's 0..127: back by octaves into it (0.4.2) */
{
    while (n > 127)
        n -= 12;
    while (n < 0)
        n += 12;
    return n;
}

static uint32_t s_put(char *b, uint32_t i, uint32_t max, const char *s)
{
    while (*s && i + 1u < max)
        b[i++] = *s++;
    b[i] = 0;
    return i;
}
static uint32_t s_int(char *b, uint32_t i, uint32_t max, int v, int plus)
{
    char t[8];
    uint32_t n = 0, u = (uint32_t)(v < 0 ? -v : v);
    if (v < 0)
        i = s_put(b, i, max, "-");
    else if (plus && v > 0)
        i = s_put(b, i, max, "+");
    do {
        t[n++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u && n < 7u);
    while (n && i + 1u < max)
        b[i++] = t[--n];
    b[i] = 0;
    return i;
}

#define WHITE_MASK 0x5AD5AD5u          /* the white keys' bits (WHITE_KEY) */
int xc_is_white(uint32_t k) { return k < XC_NKEYS && ((WHITE_MASK >> k) & 1u); }
int xc_white_index(uint32_t k)
{
    uint32_t i;
    for (i = 0; i < XC_NWHITE; i++)
        if (WHITE_KEY[i] == k)
            return (int)i;
    return -1;
}
uint32_t xc_mod_of(uint32_t k)
{
    uint32_t i;
    for (i = 0; i < 11u; i++)
        if (BLACK_KEY[i] == k)
            return BLACK_MOD[i];
    return XM_NONE;
}
const char *xc_mod_name(uint32_t m)
{
    static const char *const N[] = {"", "TRIAD/6", "7", "9", "11", "ADD11", "INV1", "INV2", "INV3", "OCT-",
                                    "OCT+", "CLEAR"};
    return m < sizeof N / sizeof N[0] ? N[m] : "";
}

static const xc_scale_t *scale_of(const xc_t *x) { return &SC[x->s.scale < NSC ? x->s.scale : 0]; }

static int in_set(const uint8_t *iv, uint32_t n, int rel)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        if (iv[i] == rel)
            return (int)i;
    return -1;
}

/* ---------------------------------------------------------------- settings --- */
void xc_defaults(xc_settings_t *s)
{
    uint8_t *p = (uint8_t *)s;
    uint32_t i;
    for (i = 0; i < sizeof *s; i++)
        p[i] = 0;
    s->magic = XC_MAGIC;
    s->version = XC_VERSION;
    s->size = sizeof *s;
    s->mode = XC_MODE_SCALE;
    s->vel = 100;
    s->vmode = XC_VEL_KEYS;
    s->vlo = 64;
    s->vhi = 110;
    s->light = 3;
    s->strum_dir = XC_UP;
    s->bt = 1;
    s->cc[0] = 0;
    s->cc[1] = s->cc[2] = 64;
    s->cc[3] = 127;
    {   /* bank A: mod wheel, cutoff, resonance, expression; B: volume, pan, reverb, chorus */
        static const uint8_t N[8] = {1, 74, 71, 11, 7, 10, 91, 93}, V[4] = {100, 64, 0, 0};
        for (i = 0; i < 8u; i++)
            s->ccnum[i] = N[i];
        for (i = 0; i < 4u; i++)
            s->ccb[i] = V[i];
    }
    s->sound = XC_SND_OFF;
    s->sync = XC_SYNC_INT;
    s->bpm = 120;
    s->seqcc = 1;
}

void xc_steps_default(xc_step_t *st)
{
    uint32_t i;
    for (i = 0; i < XC_NSTEPS; i++) {
        xc_step_t e = {0, 0, 1, 100, XC_CC_OFF, {XC_TRIAD, 0, XC_SUS_NONE, 0}};
        st[i] = e;
    }
}

static void keyset_fix(xc_keyset_t *k)
{
    if (k->cplx >= XC_NCPLX) k->cplx = XC_TRIAD;
    if (k->inv > 3u) k->inv = 0;
    if (k->sus >= XC_NSUS) k->sus = XC_SUS_NONE;
    k->oct = (int8_t)clampi(k->oct, -XC_OCT_MAX, XC_OCT_MAX);
}

static void settings_fix(xc_settings_t *s)
{
    uint32_t i;
    if (s->mode >= XC_NMODES) s->mode = XC_MODE_SCALE;
    if (s->scale >= NSC) s->scale = 0;
    if (s->root > 11u) s->root = 0;
    if (s->chan > 15u) s->chan = 0;
    if (s->vel < 1u || s->vel > 127u) s->vel = 100;
    if (s->vmode >= XC_NVEL) s->vmode = XC_VEL_KEYS;
    s->vlo = (uint8_t)clampi(s->vlo, 1, 127);
    s->vhi = (uint8_t)clampi(s->vhi, s->vlo, 127);
    if (s->light < 1u || s->light > XC_LIGHT_MAX) s->light = 3;
    if (s->preset >= XC_NPRESETS) s->preset = 0;
    s->scheme = s->scheme == 1u;
    s->ccbank = s->ccbank == 1u;
    for (i = 0; i < 8u; i++)
        s->ccnum[i] &= 127u;
    for (i = 0; i < 4u; i++)
        s->ccb[i] &= 127u;
    if (s->strum > 60u) s->strum = 0;
    if (s->strum_dir > XC_DOWN) s->strum_dir = XC_UP;
    s->hold = s->hold != 0;
    s->goct = (int8_t)clampi(s->goct, -XC_OCT_MAX, XC_OCT_MAX);
    if (s->bt > 2u) s->bt = 1;
    for (i = 0; i < 4u; i++)
        if (s->cc[i] > 127u) s->cc[i] = 64;
    for (i = 0; i < XC_NKEYS; i++)
        keyset_fix(&s->sk[i]);
    for (i = 0; i < XC_NWHITE; i++)
        keyset_fix(&s->wk[i]);
    if (s->sound >= XC_NSND) s->sound = XC_SND_OFF;
    s->sync = s->sync == XC_SYNC_EXT;
    if (s->bpm < 40u || s->bpm > 240u) s->bpm = 120;
    s->seqcc &= 127u;
    s->aud_off = s->aud_off != 0;
}

static void step_fix(xc_step_t *st)
{
    st->on = st->on != 0;
    st->idx &= 127u;
    if (st->len < 1u || st->len > XC_LEN_INF) st->len = 1;
    if (st->vel < 1u || st->vel > 127u) st->vel = 100;
    if (st->cc > 127u) st->cc = XC_CC_OFF;
    keyset_fix(&st->ks);
}

void xc_init(xc_t *x, xc_emit_fn emit, void *ctx)
{
    uint8_t *p = (uint8_t *)x;
    uint32_t i;
    for (i = 0; i < sizeof *x; i++)
        p[i] = 0;
    xc_defaults(&x->s);
    x->emit = emit;
    x->ctx = ctx;
    x->arm_cplx = -1;
    x->arm_inv = -1;
    x->rng = 0x2545F491u;
    x->last = -1;
    x->sel[XC_MODE_SCALE] = 7;         /* C4 */
    x->sel[XC_MODE_WHITE] = 0;         /* F3 (I) */
    x->sel[XC_MODE_NOTES] = 7;
    x->seq_pos = -1;
    x->aud_step = -1;
    xc_steps_default(x->seq);
}

/* version 3, 2 (0.2 .. 0.3: 3's start, its new fields the defaults) or 1 (0.1: 2's start; its vel 0 meant the keys'
 * own). Returns 0 (version 3), else the older version taken */
int xc_load(xc_t *x, const void *p, uint32_t n)
{
    const xc_settings_t *s = p;
    xc_settings_t t;
    uint32_t i;
    if (n < XC_SETTINGS_V1 || s->magic != XC_MAGIC)
        return -1;
    if (!(s->version == XC_VERSION && s->size == sizeof *s && n == sizeof *s) &&
        !(s->version == 2u && s->size == XC_SETTINGS_V2 && n == XC_SETTINGS_V2) &&
        !(s->version == 1u && s->size == XC_SETTINGS_V1 && n == XC_SETTINGS_V1))
        return -1;
    xc_defaults(&t);
    for (i = 8; i < s->size; i++)      /* (past magic, version, size) */
        ((uint8_t *)&t)[i] = ((const uint8_t *)s)[i];
    if (s->version == 1u) {
        t.vmode = t.vel ? XC_VEL_FIXED : XC_VEL_KEYS;
        if (!t.vel)
            t.vel = 100;
    }
    xc_panic(x);
    x->s = t;
    settings_fix(&x->s);
    return s->version != XC_VERSION ? (int)s->version : 0;   /* an older version's: the platform saves it again */
}

/* ---------------------------------------------------------------- presets --- */
static void disarm(xc_t *x);
void xc_preset_take(const xc_t *x, xc_preset_t *p)
{
    uint32_t i;
    p->used = 1;
    p->mode = x->s.mode;
    p->scale = x->s.scale;
    p->root = x->s.root;
    for (i = 0; i < XC_NKEYS; i++)
        p->sk[i] = x->s.sk[i];
    for (i = 0; i < XC_NWHITE; i++)
        p->wk[i] = x->s.wk[i];
    for (i = 0; i < 8u; i++)
        p->ccnum[i] = x->s.ccnum[i];
    for (i = 0; i < XC_NSTEPS; i++)
        p->seq[i] = x->seq[i];
}

int xc_preset_load(xc_t *x, const xc_preset_t *p)
{
    uint32_t i;
    if (p->used != 1u)
        return -1;
    xc_panic(x);
    disarm(x);
    x->mods_held = 0;
    x->s.mode = p->mode;
    x->s.scale = p->scale;
    x->s.root = p->root;
    for (i = 0; i < XC_NKEYS; i++)
        x->s.sk[i] = p->sk[i];
    for (i = 0; i < XC_NWHITE; i++)
        x->s.wk[i] = p->wk[i];
    for (i = 0; i < 8u; i++)
        x->s.ccnum[i] = p->ccnum[i];
    for (i = 0; i < XC_NSTEPS; i++) {
        x->seq[i] = p->seq[i];
        step_fix(&x->seq[i]);
    }
    x->seq_changed++;
    settings_fix(&x->s);
    x->last = -1;
    x->nkeys = 0;
    x->changed++;
    return 0;
}

int xc_preset_same(const xc_t *x, const xc_preset_t *p)
{
    xc_preset_t t;
    const uint8_t *a = (const uint8_t *)&t, *b = (const uint8_t *)p;
    uint32_t i;
    xc_preset_take(x, &t);
    for (i = 0; i < sizeof t; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

/* ---------------------------------------------------------------- chords --- */
/* the chord on degree d of the 7-note scale h (above its tonic): semitones above the chord's root */
static uint32_t build(const uint8_t *h, uint32_t d, const xc_keyset_t *ks, int *iv)
{
    static const uint8_t TONES[XC_NCPLX][7] = {
        {0, 2, 4}, {0, 2, 4, 5}, {0, 2, 4, 6}, {0, 2, 4, 6, 8}, {0, 2, 4, 6, 8, 10}, {0, 2, 4, 10}};
    static const uint8_t NT[XC_NCPLX] = {3, 4, 4, 5, 6, 4};
    uint32_t i, j, m = 0;
    for (i = 0; i < NT[ks->cplx]; i++) {
        uint32_t t = TONES[ks->cplx][i];
        int v;
        if (t == 2u && ks->sus)
            t = ks->sus == XC_SUS2 ? 1u : 3u;
        v = h[(d + t) % 7u] + 12 * (int)((d + t) / 7u) - h[d];
        for (j = 0; j < m && (iv[j] - v) % 12; j++)
            ;
        if (j == m)                    /* (a sus tone is the 9th or 11th again: once) */
            iv[m++] = v;
    }
    return m;
}

/* a chord tone t (0 root, 2 third, 4 fifth ...) above the root of degree d */
static int role(const uint8_t *h, uint32_t d, uint32_t t) { return h[(d + t) % 7u] + 12 * (int)((d + t) / 7u) - h[d]; }

/* scale degree num (0 = the tonic) as a roman numeral, cased by the triad on degree d of h: upper case a
 * major third, lower case a minor one; lower with a smaller fifth: diminished (the degree sign), upper with a
 * larger one: augmented (+). flat: a "b" first (a note between the chord scale's: the blues' b5) */
static void roman(const uint8_t *h, uint32_t d, uint32_t num, int flat, char *b, uint32_t max)
{
    static const char *const R[7] = {"I", "II", "III", "IV", "V", "VI", "VII"};
    int t3 = role(h, d, 2), t5 = role(h, d, 4), up = t3 >= 4;
    const char *r = R[num % 7u];
    uint32_t i = flat ? s_put(b, 0, max, "b") : 0;
    for (; *r && i + 1u < max; r++)
        b[i++] = up ? *r : (char)(*r + ('a' - 'A'));
    b[i] = 0;
    if (!up && t5 < 7)
        s_put(b, i, max, XC_DEG_DIM);
    else if (up && t5 > 7)
        s_put(b, i, max, "+");
}

/* the degree of a note rel semitones above the root in the chord scale h: its index (0 = the tonic), or
 * the index of the note a semitone above with *flat set (the blues' b5 is the 5 lowered) */
static uint32_t degree_in(const uint8_t *h, int rel, int *flat)
{
    int d = in_set(h, 7, rel);
    *flat = d < 0;
    if (d < 0)
        d = in_set(h, 7, mod12(rel + 1));
    return d < 0 ? 0u : (uint32_t)d;
}

static void label_of(xc_chord_t *c)            /* "Dm7 (i)" */
{
    uint32_t p = s_put(c->label, 0, sizeof c->label, c->name);
    p = s_put(c->label, p, sizeof c->label, " (");
    p = s_put(c->label, p, sizeof c->label, c->deg);
    s_put(c->label, p, sizeof c->label, ")");
}

/* the chord's name from its tones' places in the scale (before the inversion) */
static void name_of(int root_pc, const uint8_t *h, uint32_t d, const xc_keyset_t *ks, char *b, uint32_t max)
{
    int iv[6];
    int t3, t5;
    iv[1] = role(h, d, 2); iv[2] = role(h, d, 4); iv[3] = ks->cplx == XC_ADD11 ? role(h, d, 10) : ks->cplx == XC_SIX
          ? role(h, d, 5) : role(h, d, 6);
    iv[4] = role(h, d, 8); iv[5] = role(h, d, 10);
    t3 = ks->sus ? -1 : iv[1];
    t5 = iv[2];
    int maj = t3 == 4, min = t3 == 3;
    const char *sus = ks->sus == XC_SUS2 ? "sus2" : ks->sus == XC_SUS4 ? "sus4" : "";
    char tri[12];
    uint32_t i = s_put(b, 0, max, XC_NOTE[mod12(root_pc)]);
    /* the triad */
    tri[0] = 0;
    if (ks->sus)
        s_put(tri, s_put(tri, 0, sizeof tri, sus), sizeof tri, t5 == 6 ? "b5" : t5 == 8 ? "#5" : "");
    else if (maj)
        s_put(tri, 0, sizeof tri, t5 == 7 ? "" : t5 == 8 ? "aug" : "(b5)");
    else if (min)
        s_put(tri, 0, sizeof tri, t5 == 7 ? "m" : t5 == 6 ? "dim" : "m(#5)");
    else
        s_put(tri, 0, sizeof tri, "?");
    if (ks->cplx == XC_TRIAD) {
        s_put(b, i, max, tri);
        return;
    }
    if (ks->cplx == XC_SIX) {
        if (!ks->sus)
            i = s_put(b, i, max, tri);
        i = s_put(b, i, max, iv[3] == 9 ? "6" : "b6");
        if (ks->sus)
            s_put(b, i, max, sus);
        return;
    }
    if (ks->cplx == XC_ADD11) {
        int t11 = iv[3] - 12;
        i = s_put(b, i, max, tri);
        s_put(b, i, max, t11 == 5 ? "add11" : t11 == 6 ? "add#11" : "addb11");
        return;
    }
    {   /* 7, 9, 11: head + number + tail */
        int t7 = iv[3], t9 = ks->cplx >= XC_NINE ? iv[4] - 12 : 2, t11 = ks->cplx == XC_ELEVEN ? iv[5] - 12 : 5;
        const char *head = "", *num = "7";
        char tail[20];
        uint32_t ti = 0;
        tail[0] = 0;
        if (ks->sus) {
            head = t7 == 11 ? "maj" : "";
            ti = s_put(tail, ti, sizeof tail, t5 == 6 ? "b5" : t5 == 8 ? "#5" : "");
        } else if (min && t5 == 6 && t7 == 9) {
            head = "dim";
        } else {
            head = min ? (t7 == 11 ? "mMaj" : "m") : (t7 == 11 ? "maj" : "");
            if (t7 == 9)
                head = min ? "m" : "", ti = s_put(tail, ti, sizeof tail, "bb7");
            ti = s_put(tail, ti, sizeof tail, t5 == 6 ? "b5" : t5 == 8 ? "#5" : "");
            if (!maj && !min)
                ti = s_put(tail, ti, sizeof tail, "?");
        }
        if (ks->cplx == XC_NINE && t9 == 2)
            num = "9";
        if (ks->cplx == XC_ELEVEN)
            num = t11 == 5 ? "11" : t9 == 2 ? "9" : "7";
        if (ks->cplx >= XC_NINE && t9 != 2)
            ti = s_put(tail, ti, sizeof tail, t9 == 1 ? "b9" : "#9");
        if (ks->cplx == XC_ELEVEN && t11 != 5)
            ti = s_put(tail, ti, sizeof tail, t11 == 6 ? "#11" : "b11");
        if (ks->sus)
            s_put(tail, ti, sizeof tail, sus);
        i = s_put(b, i, max, head);
        i = s_put(b, i, max, num);
        s_put(b, i, max, tail);
    }
}

/* the chord key k plays in mode `mode`, from the keyset ks (0: none); the sequencer's chords are WHITE mode's */
static int chord_mode(const xc_t *x, uint32_t k, const xc_keyset_t *ks, xc_chord_t *c, uint32_t mode)
{
    const xc_scale_t *sc = scale_of(x);
    const uint8_t *h = SC[sc->harm].iv;
    int iv[XC_MAXN], root, deg, i, n, inv, flat = 0;
    uint32_t num;
    if (k >= XC_NKEYS)
        return -1;
    if (mode != XC_MODE_WHITE) {
        int pitch = XC_KEY_BASE + (int)k, rel = mod12(pitch - x->s.root);
        if (in_set(sc->iv, sc->n, rel) < 0)
            return -1;                 /* outside the scale: nothing */
        num = degree_in(h, rel, &flat);
        deg = (int)num;
        root = pitch;
        if (flat) {                    /* the blues' b5: a diminished chord on it */
            h = DIMSC;
            deg = 0;
        }
    } else {
        /* owner's map (0.2): the first degree on F3, the lowest key, in the register 0.1's C4 = I had (the
         * tonic C4 .. F4 for roots C .. F, F#3 .. B3 for F# .. B); F4 = I an octave up, F5 two, G5 = ii */
        int w = xc_white_index(k), o, tonic = 60 + x->s.root - (x->s.root >= 6u ? 12 : 0);
        if (w < 0)
            return -1;                 /* a modifier */
        o = w / 7;
        deg = w - 7 * o;
        num = (uint32_t)deg;
        root = tonic + h[deg] + 12 * o;
    }
    roman(h, (uint32_t)deg, num, flat, c->deg, sizeof c->deg);
    n = (int)build(h, (uint32_t)deg, ks, iv);
    name_of(root, h, (uint32_t)deg, ks, c->name, sizeof c->name);
    label_of(c);
    root += 12 * (ks->oct + x->s.goct);
    {   /* the inversion: chord tone inv (root, third, fifth, seventh / sixth / eleventh; at most n - 1) in
         * the bass, the tones below it up an octave or two, and all of it within an octave of the root */
        int notes[XC_MAXN], j, m;
        for (i = 0; i < n; i++)
            notes[i] = root + iv[i];
        inv = ks->inv < n ? ks->inv : n - 1;
        for (i = 0; i < inv; i++)
            while (notes[i] < notes[inv])
                notes[i] += 12;
        while (inv) {
            int lo = notes[0];
            for (i = 1; i < n; i++)
                lo = notes[i] < lo ? notes[i] : lo;
            if (lo - root < 12)
                break;
            for (i = 0; i < n; i++)
                notes[i] -= 12;
        }
        for (i = 1; i < n; i++)        /* sort, then drop doubles and what MIDI cannot carry */
            for (j = i; j > 0 && notes[j] < notes[j - 1]; j--) {
                int t = notes[j];
                notes[j] = notes[j - 1];
                notes[j - 1] = t;
            }
        for (i = 0, m = 0; i < n; i++)
            if (notes[i] >= 0 && notes[i] <= 127 && (m == 0 || notes[i] != c->note[m - 1]))
                c->note[m++] = (uint8_t)notes[i];
        c->n = (uint8_t)m;
    }
    {
        uint32_t p = s_put(c->full, 0, sizeof c->full, c->name);
        if (inv) {
            p = s_put(c->full, p, sizeof c->full, " /");
            p = s_int(c->full, p, sizeof c->full, inv, 0);
        }
        if (ks->oct) {
            p = s_put(c->full, p, sizeof c->full, " ");
            s_int(c->full, p, sizeof c->full, ks->oct, 1);
        }
    }
    return 0;
}
static int chord_for(const xc_t *x, uint32_t k, const xc_keyset_t *ks, xc_chord_t *c)
{
    return chord_mode(x, k, ks, c, x->s.mode);
}

xc_keyset_t *xc_keyset(xc_t *x, uint32_t k)
{
    int w;
    if (k >= XC_NKEYS || x->s.mode == XC_MODE_NOTES)
        return 0;
    if (x->s.mode == XC_MODE_SCALE)
        return &x->s.sk[k];
    w = xc_white_index(k);
    return w < 0 ? 0 : &x->s.wk[w];
}

/* NOTES mode: a lit key's own note (and the global octave), "F (3)" */
static int note_at(const xc_t *x, int pitch, int oct, xc_chord_t *c)   /* pitch's name and degree, sent oct up */
{
    const xc_scale_t *sc = scale_of(x);
    int rel = mod12(pitch - x->s.root), flat;
    uint32_t d, p;
    if (in_set(sc->iv, sc->n, rel) < 0)
        return -1;
    d = degree_in(SC[sc->harm].iv, rel, &flat);
    c->n = 1;
    c->note[0] = (uint8_t)fold(pitch + 12 * oct);
    s_put(c->name, 0, sizeof c->name, XC_NOTE[mod12(pitch)]);
    s_put(c->full, 0, sizeof c->full, c->name);
    p = s_put(c->deg, 0, sizeof c->deg, flat ? "b" : "");
    s_int(c->deg, p, sizeof c->deg, (int)d + 1, 0);
    label_of(c);
    return 0;
}
static int note_for(const xc_t *x, uint32_t k, xc_chord_t *c)
{
    return k < XC_NKEYS ? note_at(x, XC_KEY_BASE + (int)k, x->s.goct, c) : -1;
}

/* ------------------------------------------------- NOTES mode: the chord held --- */
/* the chords named, as pitch-class sets above their root (bit i: i semitones up), in the order preferred when
 * two roots name the same notes (only when the bass is neither root: a chord on the bass wins) */
#define P(a) (1u << (a))
static const struct { uint16_t m; char suf[8]; } TPL[] = {
    {P(0) | P(4) | P(7), ""}, {P(0) | P(3) | P(7), "m"}, {P(0) | P(3) | P(6), "dim"}, {P(0) | P(4) | P(8), "aug"},
    {P(0) | P(5) | P(7), "sus4"}, {P(0) | P(2) | P(7), "sus2"}, {P(0) | P(7), "5"},
    {P(0) | P(4) | P(7) | P(10), "7"}, {P(0) | P(4) | P(7) | P(11), "maj7"}, {P(0) | P(3) | P(7) | P(10), "m7"},
    {P(0) | P(3) | P(6) | P(10), "m7b5"}, {P(0) | P(3) | P(6) | P(9), "dim7"}, {P(0) | P(3) | P(7) | P(11), "mMaj7"},
    {P(0) | P(5) | P(7) | P(10), "7sus4"},   /* (no 7sus2: madd11's inversion) */
    {P(0) | P(4) | P(7) | P(9), "6"}, {P(0) | P(3) | P(7) | P(9), "m6"},
    {P(0) | P(2) | P(4) | P(7), "add9"}, {P(0) | P(2) | P(3) | P(7), "madd9"},
    {P(0) | P(4) | P(5) | P(7), "add11"}, {P(0) | P(3) | P(5) | P(7), "madd11"},
    {P(0) | P(4) | P(8) | P(10), "7#5"}, {P(0) | P(4) | P(8) | P(11), "maj7#5"}, {P(0) | P(4) | P(6) | P(10), "7b5"},
    /* 9, 11, 7b9 / 7#9, 6add9 */
    {P(0) | P(2) | P(4) | P(7) | P(10), "9"}, {P(0) | P(2) | P(4) | P(7) | P(11), "maj9"},
    {P(0) | P(2) | P(3) | P(7) | P(10), "m9"}, {P(0) | P(2) | P(5) | P(7) | P(10), "9sus4"},
    {P(0) | P(1) | P(4) | P(7) | P(10), "7b9"}, {P(0) | P(3) | P(4) | P(7) | P(10), "7#9"},
    {P(0) | P(2) | P(4) | P(7) | P(9), "6add9"},
    {P(0) | P(2) | P(4) | P(5) | P(7) | P(10), "11"}, {P(0) | P(2) | P(3) | P(5) | P(7) | P(10), "m11"},
    {P(0) | P(2) | P(4) | P(5) | P(7) | P(11), "maj11"}, {P(0) | P(3) | P(5) | P(7) | P(10), "m11"},
    /* without the fifth: the shells 7, maj7, m7 and the 9ths */
    {P(0) | P(4) | P(10), "7"}, {P(0) | P(4) | P(11), "maj7"}, {P(0) | P(3) | P(10), "m7"},
    {P(0) | P(2) | P(4) | P(10), "9"}, {P(0) | P(2) | P(4) | P(11), "maj9"}, {P(0) | P(2) | P(3) | P(10), "m9"},
    {P(0) | P(4) | P(6), "(b5)"},
};
#define NTPL (sizeof TPL / sizeof TPL[0])

/* the scale degree a pitch class rel semitones above the tonic is in the chord scale h: its index, *acc ""
 * (in it), "#" (the degree below sharpened, when that one is lower than in the major scale: minor's #vi, #vii)
 * or "b" (the degree above flattened: bVII, bIII, bVI, bII in major), else "#" */
static int deg_acc(const uint8_t *h, int rel, const char **acc)
{
    static const uint8_t MAJ[7] = {0, 2, 4, 5, 7, 9, 11};
    int d = in_set(h, 7, rel), lo = in_set(h, 7, mod12(rel - 1));
    *acc = "";
    if (d >= 0)
        return d;
    if (lo >= 0 && h[lo] < MAJ[lo])
        return *acc = "#", lo;
    if ((d = in_set(h, 7, mod12(rel + 1))) >= 0)
        return *acc = "b", d;
    *acc = "#";
    return lo < 0 ? 0 : lo;
}

/* the detected chord's degree: the roman numeral cased by its own third (upper: major, lower: minor; none:
 * the scale's triad there, upper outside the scale), the degree sign for a minor third with a b5 and no 5, a
 * "+" for a major third with a #5 and no 5 */
static void roman_det(const uint8_t *h, int rel, uint32_t m, char *b, uint32_t max)
{
    static const char *const R[7] = {"I", "II", "III", "IV", "V", "VI", "VII"};
    const char *acc, *r;
    int d = deg_acc(h, rel, &acc), up;
    uint32_t i = s_put(b, 0, max, acc);
    if (m & P(4))
        up = 1;
    else if (m & P(3))
        up = 0;
    else
        up = acc[0] ? 1 : role(h, (uint32_t)d, 2) >= 4;
    for (r = R[d]; *r && i + 1u < max; r++)
        b[i++] = up ? *r : (char)(*r + ('a' - 'A'));
    b[i] = 0;
    if (!up && (m & P(6)) && !(m & P(7)))
        s_put(b, i, max, XC_DEG_DIM);
    else if (up && (m & P(8)) && !(m & P(7)))
        s_put(b, i, max, "+");
}

int xc_detect(const xc_t *x, const uint8_t *note, uint32_t n, xc_chord_t *c)
{
    const uint8_t *h = SC[scale_of(x)->harm].iv;
    uint32_t i, j, mask = 0, m = 0, best = 0xFFFFu, br = 0, bm = 0, npc = 0;
    int bass = 128, r, p;
    if (!n)
        return -1;
    for (i = 0; i < n; i++) {
        uint32_t v = note[i] & 127u;
        mask |= 1u << (v % 12u);
        bass = (int)v < bass ? (int)v : bass;
        for (j = 0; j < m && c->note[j] < v; j++)   /* c->note: distinct, low to high, the lowest XC_MAXN */
            ;
        if ((j < m && c->note[j] == v) || j >= XC_MAXN)
            continue;
        for (p = (int)(m < XC_MAXN ? m : XC_MAXN - 1u); p > (int)j; p--)
            c->note[p] = c->note[p - 1];
        c->note[j] = (uint8_t)v;
        m += m < XC_MAXN;
    }
    c->n = (uint8_t)m;
    bass %= 12;
    for (i = 0; i < 12u; i++)
        npc += mask >> i & 1u;
    c->deg[0] = 0;
    if (npc == 1u) {                   /* one note (in octaves): "F (3)" */
        const char *acc;
        int d = deg_acc(h, mod12(bass - x->s.root), &acc);
        s_put(c->name, 0, sizeof c->name, XC_NOTE[bass]);
        s_int(c->deg, s_put(c->deg, 0, sizeof c->deg, acc), sizeof c->deg, d + 1, 0);
    } else {
        for (i = 0; i < 12u; i++) {    /* every note as the root, from the bass up */
            uint32_t rt = (uint32_t)mod12(bass + (int)i), rm, t;
            if (!(mask >> rt & 1u))
                continue;
            rm = ((mask >> rt) | (mask << (12u - rt))) & 0xFFFu;
            for (t = 0; t < NTPL && TPL[t].m != rm; t++)
                ;
            if (t < NTPL && (i ? 0x100u : 0u) + t < best)
                best = (i ? 0x100u : 0u) + t, br = rt, bm = rm;
        }
        if (best != 0xFFFFu) {         /* "Am/C (v)" */
            uint32_t q = s_put(c->name, 0, sizeof c->name, XC_NOTE[br]);
            q = s_put(c->name, q, sizeof c->name, TPL[best & 0xFFu].suf);
            if ((int)br != bass)
                s_put(c->name, s_put(c->name, q, sizeof c->name, "/"), sizeof c->name, XC_NOTE[bass]);
            roman_det(h, mod12((int)br - x->s.root), bm, c->deg, sizeof c->deg);
        } else {                       /* no chord: the notes, "C C# D" */
            uint32_t q = 0;
            c->name[0] = 0;
            for (i = 0; i < 12u; i++) {
                r = mod12(bass + (int)i);
                if (mask >> r & 1u) {
                    if (q)
                        q = s_put(c->name, q, sizeof c->name, " ");
                    q = s_put(c->name, q, sizeof c->name, XC_NOTE[r]);
                }
            }
        }
    }
    s_put(c->full, 0, sizeof c->full, c->name);
    if (c->deg[0])
        label_of(c);
    else
        s_put(c->label, 0, sizeof c->label, c->name);
    return 0;
}

int xc_notes_chord(const xc_t *x, xc_chord_t *c)
{
    uint8_t nt[XC_NKEYS];
    uint32_t k, n = 0;
    if (x->s.mode != XC_MODE_NOTES)
        return -1;
    for (k = 0; k < XC_NKEYS; k++)
        if (x->nkeys >> k & 1u)
            nt[n++] = (uint8_t)fold(XC_KEY_BASE + (int)k + 12 * x->s.goct);
    return n >= 2u ? xc_detect(x, nt, n, c) : -1;
}

int xc_key_chord(const xc_t *x, uint32_t k, xc_chord_t *c)
{
    const xc_keyset_t *ks;
    if (x->s.mode == XC_MODE_NOTES)
        return note_for(x, k, c);
    ks = xc_keyset((xc_t *)x, k);
    return ks ? chord_for(x, k, ks, c) : -1;
}

int xc_playable(const xc_t *x, uint32_t k)
{
    xc_chord_t c;
    return xc_key_chord(x, k, &c) == 0;
}

/* -------------------------------------------------------------- MIDI out --- */
static void emit(xc_t *x, uint32_t st, uint32_t d1, uint32_t d2)
{
    if (x->emit)
        x->emit(x->ctx, st, d1 & 127u, d2 & 127u);
}

static void note_send(xc_t *x, uint32_t k, uint32_t i)
{
    xc_voice_t *v = &x->v[k];
    uint32_t n = v->note[i];
    if ((v->on >> i) & 1u)
        return;
    v->on |= (uint8_t)(1u << i);
    if (x->ref[n]++ == 0u)
        emit(x, 0x90u | x->sent_chan, n, v->vel);
}

static void q_drop(xc_t *x, uint32_t k)        /* key k's notes still waiting: never sent */
{
    uint32_t i, j = 0;
    for (i = 0; i < x->qn; i++)
        if (x->q[i].key != k)
            x->q[j++] = x->q[i];
    x->qn = j;
}

/* a voice: a key's chord (id k 0..26) or a step's (XC_NKEYS + s) */
static uint32_t *snd_mask(xc_t *x, uint32_t id, uint32_t *bit)
{
    *bit = 1u << (id < XC_NKEYS ? id : id - XC_NKEYS);
    return id < XC_NKEYS ? &x->sounding : &x->seq_snd;
}

static void chord_off(xc_t *x, uint32_t k)
{
    xc_voice_t *v = &x->v[k];
    uint32_t i, bit, *m = snd_mask(x, k, &bit);
    q_drop(x, k);
    for (i = 0; i < v->n; i++)
        if ((v->on >> i) & 1u) {
            uint32_t n = v->note[i];
            if (x->ref[n] && --x->ref[n] == 0u)
                emit(x, 0x80u | x->sent_chan, n, 0);
        }
    v->on = 0;
    v->n = 0;
    *m &= ~bit;
}

static void voice_on(xc_t *x, uint32_t k, const xc_chord_t *c, uint32_t vel, uint32_t now)
{
    xc_voice_t *v = &x->v[k];
    uint32_t i, bit, *m = snd_mask(x, k, &bit);
    if (*m & bit)
        chord_off(x, k);
    if (!x->sounding && !x->seq_snd)
        x->sent_chan = x->s.chan;
    v->n = c->n;
    v->on = 0;
    v->vel = (uint8_t)(vel < 1u ? 1u : vel > 127u ? 127u : vel);
    for (i = 0; i < c->n; i++)
        v->note[i] = c->note[i];
    *m |= bit;
    for (i = 0; i < c->n; i++) {
        uint32_t idx = x->s.strum_dir == XC_DOWN ? c->n - 1u - i : i, due = now + i * x->s.strum;
        if (i == 0u || !x->s.strum || x->qn >= XC_QN) {
            note_send(x, k, idx);
        } else {
            x->q[x->qn].due = due;
            x->q[x->qn].key = (uint8_t)k;
            x->q[x->qn].idx = (uint8_t)idx;
            x->qn++;
        }
    }
}

static void chord_on(xc_t *x, uint32_t k, uint32_t vel, uint32_t now)   /* vel: what is sent (xc_velocity) */
{
    xc_chord_t c;
    if (x->sounding >> k & 1u)
        chord_off(x, k);
    if (xc_key_chord(x, k, &c))
        return;
    voice_on(x, k, &c, vel, now);
}

/* ------------------------------------------------------------- the sequencer --- */
static void step_on(xc_t *x, uint32_t s, uint32_t now)
{
    xc_chord_t c;
    if (xc_step_chord(x, s, &c) == 0)
        voice_on(x, XC_NKEYS + s, &c, x->seq[s].vel, now);
    else if (x->seq_snd >> s & 1u)
        chord_off(x, XC_NKEYS + s);
}

/* one clock tick (24 ppqn): the voices whose length is up end, then on a step's tick (every 6th) that step */
static void seq_tick(xc_t *x, uint32_t now)
{
    uint32_t s, t = x->seq_tick++;
    for (s = 0; s < XC_NSTEPS; s++)
        if ((x->seq_snd >> s & 1u) && x->seq_rem[s] != 0xFFFFu &&
            (x->seq_rem[s] <= 1u || !--x->seq_rem[s]))
            chord_off(x, XC_NKEYS + s);
    if (t % 6u)
        return;
    s = (t / 6u) % XC_NSTEPS;
    x->seq_pos = (int8_t)s;
    if (!x->seq[s].on)
        return;
    if (x->seq[s].cc != XC_CC_OFF)
        emit(x, 0xB0u | x->s.chan, x->s.seqcc, x->seq[s].cc);
    if (x->seq[s].len == XC_LEN_INF) {
        if (x->seq_inf >> s & 1u)
            return;                    /* (INF: its first pass only) */
        x->seq_inf |= 1u << s;
        step_on(x, s, now);
        x->seq_rem[s] = 0xFFFFu;
    } else {
        step_on(x, s, now);
        x->seq_rem[s] = (uint16_t)(6u * x->seq[s].len);
    }
}

static void seq_voices_off(xc_t *x)
{
    uint32_t s;
    for (s = 0; s < XC_NSTEPS; s++)
        if (x->seq_snd >> s & 1u)
            chord_off(x, XC_NKEYS + s);
    x->seq_inf = 0;
}

static void aud_off(xc_t *x)
{
    if (x->seq_snd >> XC_NSTEPS & 1u)
        chord_off(x, XC_AUD_VOICE);
    x->aud_step = -1;
}

void xc_seq_stop(xc_t *x)
{
    seq_voices_off(x);
    x->seq_run = 0;
    x->seq_pos = -1;
}

static void seq_start(xc_t *x, uint32_t now)
{
    seq_voices_off(x);
    x->seq_run = 1;
    x->seq_tick = 0;
    x->seq_acc = 0;
    x->seq_ms = now;
}

void xc_seq_play(xc_t *x, uint32_t now)
{
    if (x->s.sync == XC_SYNC_EXT) {    /* arm / disarm: Start runs it */
        x->seq_armed = (uint8_t)!x->seq_armed;
        if (!x->seq_armed)
            xc_seq_stop(x);
        return;
    }
    if (x->seq_run) {
        xc_seq_stop(x);
    } else {
        seq_start(x, now);
        seq_tick(x, now);              /* step 1 at once */
    }
}

void xc_clock(xc_t *x, uint32_t st, uint32_t now)
{
    if (x->s.sync != XC_SYNC_EXT)
        return;
    if (st == 0xF8u) {
        if (x->seq_run)
            seq_tick(x, now);          /* (the first clock after Start: step 1) */
    } else if (st == 0xFAu) {
        if (x->seq_armed)
            seq_start(x, now);
    } else if (st == 0xFBu) {
        if (x->seq_armed)
            x->seq_run = 1;
    } else if (st == 0xFCu) {
        if (x->seq_run) {
            seq_voices_off(x);
            x->seq_run = 0;            /* (the position kept for Continue) */
        }
    }
}

void xc_poll(xc_t *x, uint32_t now)
{
    uint32_t i, j = 0;
    if (x->seq_run && x->s.sync == XC_SYNC_INT) {   /* 2,500 ms x bpm a tick (24 a quarter) */
        x->seq_acc += (now - x->seq_ms) * x->s.bpm;
        if (x->seq_acc > 2500u * 48u)
            x->seq_acc = 2500u * 48u;  /* (a long stall: at most two quarters caught up) */
        while (x->seq_acc >= 2500u) {
            x->seq_acc -= 2500u;
            seq_tick(x, now);
        }
    }
    x->seq_ms = now;
    if (x->aud_step >= 0 && !x->aud_inf && (int32_t)(now - x->aud_end) >= 0)
        aud_off(x);                    /* (the audition: its step's length is up) */
    for (i = 0; i < x->qn; i++) {
        xc_ev_t e = x->q[i];
        if ((int32_t)(now - e.due) >= 0)
            note_send(x, e.key, e.idx);
        else
            x->q[j++] = e;
    }
    x->qn = j;
}

static void all_off(xc_t *x)
{
    uint32_t k;
    for (k = 0; k < XC_NKEYS; k++)
        if (x->sounding >> k & 1u)
            chord_off(x, k);
    seq_voices_off(x);                 /* (INF steps start again on their next pass) */
    aud_off(x);
    x->qn = 0;
}

void xc_panic(xc_t *x)
{
    uint32_t n;
    int had = x->sounding != 0 || x->seq_snd != 0;
    all_off(x);
    for (n = 0; n < 128u; n++)
        x->ref[n] = 0;
    emit(x, 0xB0u | x->sent_chan, 123, 0);         /* all notes off */
    if (had && x->sent_chan != x->s.chan)
        emit(x, 0xB0u | x->s.chan, 123, 0);
    x->sent_chan = x->s.chan;
}

int xc_any_sounding(const xc_t *x) { return x->sounding != 0 || x->seq_snd != 0 || x->qn != 0; }

/* ---------------------------------------------------------------- white keys' modifiers --- */
static void mod_apply(xc_keyset_t *ks, uint32_t m)
{
    switch (m) {
    case XM_TRIAD: ks->cplx = ks->cplx == XC_TRIAD ? XC_SIX : XC_TRIAD; break;  /* again: the 6 */
    case XM_SEVEN: ks->cplx = XC_SEVEN; break;
    case XM_NINE: ks->cplx = XC_NINE; break;
    case XM_ELEVEN: ks->cplx = XC_ELEVEN; break;
    case XM_ADD11: ks->cplx = XC_ADD11; break;
    case XM_INV1: case XM_INV2: case XM_INV3: {   /* that inversion; the one it has: root position */
        uint8_t n = (uint8_t)(m - XM_INV1 + 1u);
        ks->inv = ks->inv == n ? 0 : n;
        break;
    }
    case XM_OCT_DN: ks->oct = (int8_t)clampi(ks->oct - 1, -XC_OCT_MAX, XC_OCT_MAX); break;
    case XM_OCT_UP: ks->oct = (int8_t)clampi(ks->oct + 1, -XC_OCT_MAX, XC_OCT_MAX); break;
    case XM_CLEAR: ks->cplx = XC_TRIAD; ks->inv = 0; ks->sus = 0; ks->oct = 0; break;
    }
}

static void disarm(xc_t *x)
{
    x->armed = 0;
    x->arm_cplx = -1;
    x->arm_oct = 0;
    x->arm_inv = -1;
    x->arm_clear = 0;
}

static void arm(xc_t *x, uint32_t m)
{
    if (m == XM_CLEAR) {
        if (x->armed && !x->arm_clear) {
            disarm(x);                 /* CLEAR alone with something armed: nothing armed any more */
            return;
        }
        disarm(x);
        x->arm_clear = 1;
        x->armed = 1;
        return;
    }
    x->armed = 1;
    switch (m) {
    case XM_TRIAD: x->arm_cplx = x->arm_cplx == XC_TRIAD ? XC_SIX : XC_TRIAD; break;
    case XM_SEVEN: x->arm_cplx = XC_SEVEN; break;
    case XM_NINE: x->arm_cplx = XC_NINE; break;
    case XM_ELEVEN: x->arm_cplx = XC_ELEVEN; break;
    case XM_ADD11: x->arm_cplx = XC_ADD11; break;
    case XM_INV1: case XM_INV2: case XM_INV3: {   /* armed again: root position armed */
        int8_t n = (int8_t)(m - XM_INV1 + 1u);
        x->arm_inv = x->arm_inv == n ? 0 : n;
        break;
    }
    case XM_OCT_DN: x->arm_oct = (int8_t)clampi(x->arm_oct - 1, -2 * XC_OCT_MAX, 2 * XC_OCT_MAX); break;
    case XM_OCT_UP: x->arm_oct = (int8_t)clampi(x->arm_oct + 1, -2 * XC_OCT_MAX, 2 * XC_OCT_MAX); break;
    }
}

static void arm_take(xc_t *x, xc_keyset_t *ks)  /* the armed modifiers onto a white key, for good */
{
    if (!x->armed)
        return;
    if (x->arm_clear)
        mod_apply(ks, XM_CLEAR);
    if (x->arm_cplx >= 0)
        ks->cplx = (uint8_t)x->arm_cplx;
    ks->oct = (int8_t)clampi(ks->oct + x->arm_oct, -XC_OCT_MAX, XC_OCT_MAX);
    if (x->arm_inv > 0)                /* as the key pressed with it held: the one it has is root position */
        mod_apply(ks, XM_INV1 + (uint32_t)x->arm_inv - 1u);
    else if (x->arm_inv == 0)
        ks->inv = 0;
    disarm(x);
    x->changed++;
}

void xc_armed_text(const xc_t *x, char *b, uint32_t max)
{
    uint32_t i;
    b[0] = 0;
    if (!x->armed)
        return;
    i = s_put(b, 0, max, "NEXT:");
    if (x->arm_clear)
        i = s_put(b, i, max, " CLEAR");
    if (x->arm_cplx >= 0) {
        i = s_put(b, i, max, " ");
        i = s_put(b, i, max, XC_CPLX_NAME[x->arm_cplx]);
    }
    if (x->arm_oct) {
        i = s_put(b, i, max, " OCT");
        i = s_int(b, i, max, x->arm_oct, 1);
    }
    if (x->arm_inv > 0) {
        i = s_put(b, i, max, " INV");
        s_int(b, i, max, x->arm_inv, 0);
    } else if (x->arm_inv == 0) {
        s_put(b, i, max, " ROOT");
    }
}

/* ------------------------------------------------------------------- keys --- */
static void retrigger(xc_t *x, uint32_t k, uint32_t now)   /* a sounding chord with its new settings */
{
    if (x->sounding >> k & 1u)
        chord_on(x, k, x->v[k].vel, now);
}

void xc_seed(xc_t *x, uint32_t seed) { x->rng = seed ? seed : 0x2545F491u; }

uint32_t xc_velocity(xc_t *x, uint32_t keyvel)
{
    if (x->s.vmode == XC_VEL_RANDOM) {     /* xorshift32, vlo..vhi */
        uint32_t r = x->rng, span = (uint32_t)(x->s.vhi - x->s.vlo) + 1u;
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        x->rng = r;
        return x->s.vlo + (r >> 8) % span;
    }
    if (x->s.vmode == XC_VEL_KEYS && keyvel)
        return keyvel > 127u ? 127u : keyvel;
    return x->s.vel;                   /* FIXED, or a key that senses none */
}

void xc_key(xc_t *x, uint32_t k, int down, uint32_t vel, uint32_t now)
{
    uint32_t bit;
    if (k >= XC_NKEYS)
        return;
    bit = 1u << k;
    if (down) {
        if (x->held & bit)
            return;
        x->held |= bit;
    } else {
        if (!(x->held & bit))
            return;
        x->held &= ~bit;
    }
    if (x->s.mode == XC_MODE_WHITE && !xc_is_white(k)) {   /* a modifier */
        uint32_t m = xc_mod_of(k), w, any = 0;
        if (!down) {
            if (x->mods_held)
                x->mods_held--;
            return;
        }
        x->mods_held++;
        for (w = 0; w < XC_NWHITE; w++) {        /* white keys held: onto them, for good */
            uint32_t wk = WHITE_KEY[w];
            if (x->held >> wk & 1u) {
                mod_apply(&x->s.wk[w], m);
                retrigger(x, wk, now);
                x->last = (int8_t)wk;
                any = 1;
            }
        }
        if (any)
            x->changed++;
        else
            arm(x, m);                 /* alone: for the next white key */
        xc_poll(x, now);
        return;
    }
    if (down) {
        xc_keyset_t *ks = xc_keyset(x, k);
        if (!xc_playable(x, k))
            return;                    /* outside the scale: nothing at all */
        if (x->s.mode == XC_MODE_WHITE && ks)
            arm_take(x, ks);
        if (x->s.hold && !(x->held & ~bit & (x->s.mode == XC_MODE_WHITE ? WHITE_MASK : 0x7FFFFFFu))) {
            uint32_t j;                /* HOLD: a new chord alone replaces the kept ones */
            for (j = 0; j < XC_NKEYS; j++)
                if ((x->sounding >> j & 1u) && j != k)
                    chord_off(x, j);
        }
        chord_on(x, k, xc_velocity(x, vel), now);
        x->last = (int8_t)k;
        if (x->s.mode == XC_MODE_NOTES)
            x->nkeys = x->sounding;    /* the chord shown: what sounds now (a release keeps it) */
        xc_poll(x, now);
    } else if (!x->s.hold && (x->sounding & bit)) {
        chord_off(x, k);
    }
}

/* ---------------------------------------------------------------- settings --- */
void xc_set_mode(xc_t *x, uint32_t mode)
{
    if (mode >= XC_NMODES || mode == x->s.mode)
        return;
    xc_panic(x);
    disarm(x);
    x->mods_held = 0;
    x->s.mode = (uint8_t)mode;
    x->last = -1;
    x->nkeys = 0;
    x->changed++;
}

void xc_set_scale(xc_t *x, uint32_t scale)
{
    if (scale >= NSC || scale == x->s.scale)
        return;
    xc_panic(x);
    x->s.scale = (uint8_t)scale;
    x->changed++;
}

void xc_set_root(xc_t *x, uint32_t root)
{
    if (root > 11u || root == x->s.root)
        return;
    xc_panic(x);
    x->s.root = (uint8_t)root;
    x->changed++;
}

void xc_set_chan(xc_t *x, uint32_t chan)
{
    if (chan > 15u || chan == x->s.chan)
        return;
    xc_panic(x);                       /* (the notes end on the channel they went out on) */
    x->s.chan = (uint8_t)chan;
    x->sent_chan = (uint8_t)chan;
    x->changed++;
}

void xc_set_hold(xc_t *x, int on)
{
    uint32_t k;
    on = on != 0;
    if (on == x->s.hold)
        return;
    x->s.hold = (uint8_t)on;
    if (!on)                           /* off: what only HOLD kept goes */
        for (k = 0; k < XC_NKEYS; k++)
            if ((x->sounding >> k & 1u) && !(x->held >> k & 1u))
                chord_off(x, k);
    x->changed++;
}

void xc_set_goct(xc_t *x, int oct)
{
    oct = clampi(oct, -XC_OCT_MAX, XC_OCT_MAX);
    if (oct == x->s.goct)
        return;
    x->s.goct = (int8_t)oct;
    x->changed++;
}

void xc_set_vel(xc_t *x, uint32_t vel)
{
    vel = vel < 1u ? 1u : vel > 127u ? 127u : vel;
    if (vel == x->s.vel)
        return;
    x->s.vel = (uint8_t)vel;
    x->changed++;
}

void xc_set_vmode(xc_t *x, uint32_t mode)
{
    if (mode >= XC_NVEL || mode == x->s.vmode)
        return;
    x->s.vmode = (uint8_t)mode;
    x->changed++;
}

void xc_set_vrange(xc_t *x, uint32_t lo, uint32_t hi)
{
    lo = (uint32_t)clampi((int)lo, 1, 127);
    hi = (uint32_t)clampi((int)hi, (int)lo, 127);
    if (lo == x->s.vlo && hi == x->s.vhi)
        return;
    x->s.vlo = (uint8_t)lo;
    x->s.vhi = (uint8_t)hi;
    x->changed++;
}

void xc_set_light(xc_t *x, uint32_t light)
{
    light = light < 1u ? 1u : light > XC_LIGHT_MAX ? XC_LIGHT_MAX : light;
    if (light == x->s.light)
        return;
    x->s.light = (uint8_t)light;
    x->changed++;
}

void xc_set_strum(xc_t *x, uint32_t ms, uint32_t dir)
{
    if (ms > 60u)
        ms = 60u;
    if (dir > XC_DOWN)
        dir = XC_UP;
    if (ms == x->s.strum && dir == x->s.strum_dir)
        return;
    x->s.strum = (uint8_t)ms;
    x->s.strum_dir = (uint8_t)dir;
    x->changed++;
}

/* ---------------------------------------------------------------- the selected key --- */
int xc_selected_key(const xc_t *x)
{
    int s = x->sel[x->s.mode];
    if (x->s.mode == XC_MODE_WHITE)
        return s >= 0 && s < XC_NWHITE ? WHITE_KEY[s] : -1;
    return s >= 0 && s < XC_NKEYS && xc_playable(x, (uint32_t)s) ? s : -1;
}

void xc_select(xc_t *x, uint32_t k)
{
    if (!xc_playable(x, k))
        return;
    x->sel[x->s.mode] = (int8_t)(x->s.mode == XC_MODE_WHITE ? xc_white_index(k) : (int)k);
    x->last = (int8_t)k;
}

void xc_select_step(xc_t *x, int d)
{
    int k = xc_selected_key(x), i;
    if (k < 0)
        k = d > 0 ? -1 : XC_NKEYS;
    for (i = 0; i < XC_NKEYS; i++) {
        k += d > 0 ? 1 : -1;
        if (k < 0 || k >= XC_NKEYS)
            return;
        if (xc_playable(x, (uint32_t)k)) {
            xc_select(x, (uint32_t)k);
            return;
        }
    }
}

void xc_edit(xc_t *x, uint32_t field, int delta)
{
    int k = xc_selected_key(x);
    xc_keyset_t *ks;
    if (k < 0 || !delta || !(ks = xc_keyset(x, (uint32_t)k)))
        return;
    switch (field) {
    case XE_CPLX: ks->cplx = (uint8_t)clampi(ks->cplx + delta, 0, XC_NCPLX - 1); break;
    case XE_INV: ks->inv = (uint8_t)clampi(ks->inv + delta, 0, 3); break;
    case XE_OCT: ks->oct = (int8_t)clampi(ks->oct + delta, -XC_OCT_MAX, XC_OCT_MAX); break;
    case XE_SUS: ks->sus = (uint8_t)clampi(ks->sus + delta, 0, XC_NSUS - 1); break;
    default: return;
    }
    x->last = (int8_t)k;
    x->changed++;
}

/* --------------------------------------------------------------------- LEDs --- */
uint32_t xc_led(const xc_t *x, uint32_t k)
{
    if (k >= XC_NKEYS)
        return XC_LED_OFF;
    if (x->s.mode != XC_MODE_WHITE) {          /* SCALE, NOTES: the scale lit, the root bright */
        int rel = mod12(XC_KEY_BASE + (int)k - x->s.root);
        if (in_set(scale_of(x)->iv, scale_of(x)->n, rel) < 0)
            return XC_LED_OFF;
        return rel == 0 || (x->sounding >> k & 1u) ? XC_LED_BRIGHT : XC_LED_SCALE;
    }
    if (xc_is_white(k)) {
        int w = xc_white_index(k);
        return w % 7 == 0 || (x->sounding >> k & 1u) ? XC_LED_BRIGHT : XC_LED_SCALE;   /* I (F3 F4 F5) bright */
    }
    {   /* a modifier: bright while armed, dim (info) where the last white key's chord has it */
        uint32_t m = xc_mod_of(k);
        const xc_keyset_t *ks = 0;
        if (x->armed) {
            if ((m == XM_CLEAR && x->arm_clear) || (m == XM_OCT_DN && x->arm_oct < 0) ||
                (m == XM_OCT_UP && x->arm_oct > 0) ||
                (m >= XM_INV1 && m <= XM_INV3 && x->arm_inv == (int)(m - XM_INV1 + 1u)) ||
                (x->arm_cplx >= 0 && m == (uint32_t)(x->arm_cplx <= XC_SIX ? XM_TRIAD : x->arm_cplx)))
                return XC_LED_BRIGHT;
        }
        if (x->last >= 0 && xc_is_white((uint32_t)x->last))
            ks = &x->s.wk[xc_white_index((uint32_t)x->last)];
        return ks && xc_mod_lit(ks, m) ? XC_LED_INFO : XC_LED_OFF;
    }
}

int xc_mod_lit(const xc_keyset_t *ks, uint32_t m)
{
    return m == (uint32_t)(ks->cplx <= XC_SIX ? XM_TRIAD : ks->cplx) || (m == XM_OCT_DN && ks->oct < 0) ||
           (m == XM_OCT_UP && ks->oct > 0) || (m >= XM_INV1 && m <= XM_INV3 && ks->inv == m - XM_INV1 + 1u);
}

uint32_t xc_white_key(uint32_t w) { return w < XC_NWHITE ? WHITE_KEY[w] : 0u; }

void xc_step_set_len(xc_t *x, uint32_t s, uint32_t len)
{
    if (s >= XC_NSTEPS)
        return;
    x->seq[s].len = (uint8_t)(len < 1u ? 1u : len > XC_LEN_INF ? XC_LEN_INF : len);
    x->seq[s].on = 1;
    x->seq_changed++;
}

/* ------------------------------------------------------------ the sequencer's steps --- */
uint32_t xc_seq_nitems(const xc_t *x) { return XC_SEQ_CHORDS + 2u * scale_of(x)->n + 1u; }

int xc_step_chord(const xc_t *x, uint32_t s, xc_chord_t *c)
{
    const xc_step_t *st;
    const xc_scale_t *sc = scale_of(x);
    uint32_t i, j;
    int tonic = 60 + x->s.root - (x->s.root >= 6u ? 12 : 0);   /* WHITE mode's register: F3 = I */
    if (s >= XC_NSTEPS)
        return -1;
    st = &x->seq[s];
    i = st->idx < xc_seq_nitems(x) ? st->idx : xc_seq_nitems(x) - 1u;
    if (i < XC_SEQ_CHORDS)
        return chord_mode(x, WHITE_KEY[i], &st->ks, c, XC_MODE_WHITE);
    j = i - XC_SEQ_CHORDS;              /* a note: the scale's j-th from the tonic up */
    return note_at(x, tonic + sc->iv[j % sc->n] + 12 * (int)(j / sc->n), st->ks.oct + x->s.goct, c);
}

/* the audition (0.4.2): step s's chord or note on its own voice (the steps' playing goes on undisturbed: a note both
 * have is sent once and ends with the last), until let go or for the step's length at the tempo */
static void aud_start(xc_t *x, uint32_t s, uint32_t now)
{
    xc_chord_t c;
    uint32_t len = x->seq[s].len;
    if (x->s.aud_off || xc_step_chord(x, s, &c))
        return;
    voice_on(x, XC_AUD_VOICE, &c, x->seq[s].vel, now);
    x->aud_step = (int8_t)s;
    x->aud_inf = len >= XC_LEN_INF;
    x->aud_end = now + len * 15000u / x->s.bpm;
    xc_poll(x, now);
}

static void step_changed(xc_t *x, uint32_t s, uint32_t now, int chord)
{
    x->seq[s].on = 1;
    x->seq_changed++;
    if (chord || x->aud_step == (int)s)
        aud_start(x, s, now);          /* K1 / a modifier: the new chord sounds; else the one sounding, changed */
}

void xc_step_edit(xc_t *x, uint32_t s, uint32_t knob, int delta)
{
    xc_step_t *st;
    if (s >= XC_NSTEPS || !delta)
        return;
    st = &x->seq[s];
    switch (knob) {
    case 0: st->idx = (uint8_t)clampi((int)(st->idx < xc_seq_nitems(x) ? st->idx : xc_seq_nitems(x) - 1u) + delta,
                                      0, (int)xc_seq_nitems(x) - 1); break;
    case 1: st->len = (uint8_t)clampi(st->len + delta, 1, XC_LEN_INF); break;
    case 2: st->vel = (uint8_t)clampi(st->vel + delta, 1, 127); break;
    case 3: st->cc = (uint8_t)(clampi((st->cc == XC_CC_OFF ? -1 : st->cc) + delta, -1, 127) & 0xFF); break;
    default: return;
    }
    step_changed(x, s, x->seq_ms, knob == 0u);
}

void xc_step_mod(xc_t *x, uint32_t s, uint32_t m)
{
    if (s >= XC_NSTEPS || m == XM_NONE)
        return;
    mod_apply(&x->seq[s].ks, m);
    step_changed(x, s, x->seq_ms, 1);
}

void xc_step_toggle(xc_t *x, uint32_t s)
{
    if (s >= XC_NSTEPS)
        return;
    x->seq[s].on = (uint8_t)!x->seq[s].on;
    x->seq_changed++;
}

void xc_step_audition(xc_t *x, uint32_t s, int on, uint32_t now)
{
    if (s >= XC_NSTEPS)
        return;
    if (on && !x->seq_run)
        aud_start(x, s, now);
    else if (!on && x->aud_step == (int)s)
        aud_off(x);
}

void xc_set_audition(xc_t *x, int on)
{
    uint8_t off = (uint8_t)!on;
    if (off == x->s.aud_off)
        return;
    x->s.aud_off = off;
    if (off)
        aud_off(x);
    x->changed++;
}

void xc_set_sync(xc_t *x, uint32_t sync)
{
    sync = sync == XC_SYNC_EXT;
    if (sync == x->s.sync)
        return;
    xc_seq_stop(x);
    x->seq_armed = 0;
    x->s.sync = (uint8_t)sync;
    x->changed++;
}

void xc_set_bpm(xc_t *x, uint32_t bpm)
{
    bpm = (uint32_t)clampi((int)bpm, 40, 240);
    if (bpm == x->s.bpm)
        return;
    x->s.bpm = (uint8_t)bpm;
    x->changed++;
}

void xc_set_seqcc(xc_t *x, uint32_t num)
{
    num &= 127u;
    if (num == x->s.seqcc)
        return;
    x->s.seqcc = (uint8_t)num;
    x->changed++;
}

/* ------------------------------------------------------------- the flash's packed record --- */
static int st_oct0 = XC_OCT_MAX;       /* the record being unpacked: what an octave of 0 is stored as */
static uint8_t *ks_pack(const xc_keyset_t *k, uint8_t *o)
{
    o[0] = (uint8_t)(k->cplx | k->inv << 3 | k->sus << 5);
    o[1] = (uint8_t)(k->oct + XC_OCT_MAX);
    return o + 2;
}
static const uint8_t *ks_unpack(xc_keyset_t *k, const uint8_t *i)
{
    k->cplx = i[0] & 7u;
    k->inv = i[0] >> 3 & 3u;
    k->sus = i[0] >> 5 & 3u;
    k->oct = (int8_t)((i[1] & 7) - st_oct0);
    keyset_fix(k);
    return i + 2;
}
static uint8_t *steps_pack(const xc_step_t *st, uint8_t *o)
{
    uint32_t s;
    for (s = 0; s < XC_NSTEPS; s++, st++, o += XC_STEP_PACKED) {
        o[0] = (uint8_t)(st->on << 7 | (st->idx & 127u));
        o[1] = (uint8_t)(st->ks.cplx | st->ks.inv << 3 | st->ks.sus << 5);
        o[2] = (uint8_t)((st->ks.oct + XC_OCT_MAX) | st->len << 3);
        o[3] = st->vel;
        o[4] = st->cc;
    }
    return o;
}
static const uint8_t *steps_unpack(xc_step_t *st, const uint8_t *i)
{
    uint32_t s;
    for (s = 0; s < XC_NSTEPS; s++, st++, i += XC_STEP_PACKED) {
        st->on = i[0] >> 7;
        st->idx = i[0] & 127u;
        st->ks.cplx = i[1] & 7u;
        st->ks.inv = i[1] >> 3 & 3u;
        st->ks.sus = i[1] >> 5 & 3u;
        st->ks.oct = (int8_t)((i[2] & 7) - st_oct0);
        st->len = i[2] >> 3;
        st->vel = i[3];
        st->cc = i[4];
        step_fix(st);
    }
    return i;
}

void xc_store_pack(const xc_t *x, const xc_preset_t *pre, uint8_t *o)
{
    uint32_t p, i;
    o[0] = (uint8_t)XC_STORE_MAGIC;
    o[1] = (uint8_t)(XC_STORE_MAGIC >> 8);
    o[2] = (uint8_t)(XC_STORE_MAGIC >> 16);
    o[3] = (uint8_t)(XC_STORE_MAGIC >> 24);
    o[4] = 2;                          /* the record's version (2, 0.4.2: octaves stored + 3; 1: + 2) */
    o[5] = 0;
    o[6] = (uint8_t)XC_STORE_SIZE;
    o[7] = (uint8_t)(XC_STORE_SIZE >> 8);
    o = steps_pack(x->seq, o + 8);
    for (p = 0; p < XC_NPRESETS; p++, pre++) {
        o[0] = pre->used == 1u;
        o[1] = pre->mode;
        o[2] = pre->scale;
        o[3] = pre->root;
        o += 4;
        for (i = 0; i < XC_NKEYS; i++)
            o = ks_pack(&pre->sk[i], o);
        for (i = 0; i < XC_NWHITE; i++)
            o = ks_pack(&pre->wk[i], o);
        for (i = 0; i < 8u; i++)
            *o++ = pre->ccnum[i];
        o = steps_pack(pre->seq, o);
    }
}

int xc_store_unpack(xc_t *x, xc_preset_t *pre, const uint8_t *in, uint32_t n)
{
    uint32_t p, i;
    if (n != XC_STORE_SIZE || (in[0] | in[1] << 8 | in[2] << 16 | (uint32_t)in[3] << 24) != XC_STORE_MAGIC ||
        (in[4] != 1u && in[4] != 2u) || (in[6] | in[7] << 8) != XC_STORE_SIZE)
        return -1;
    st_oct0 = in[4] == 1u ? 2 : XC_OCT_MAX;   /* (0.4 .. 0.4.1 kept -2..+2 as 0..4) */
    in = steps_unpack(x->seq, in + 8);
    for (p = 0; p < XC_NPRESETS; p++, pre++) {
        pre->used = in[0] == 1u;
        pre->mode = in[1];
        pre->scale = in[2];
        pre->root = in[3];
        in += 4;
        for (i = 0; i < XC_NKEYS; i++)
            in = ks_unpack(&pre->sk[i], in);
        for (i = 0; i < XC_NWHITE; i++)
            in = ks_unpack(&pre->wk[i], in);
        for (i = 0; i < 8u; i++)
            pre->ccnum[i] = *in++ & 127u;
        in = steps_unpack(pre->seq, in);
    }
    return 0;
}
