/* SPDX-License-Identifier: GPL-3.0-only */
/* The VOCODER engine (vc_engine.h): the speaker, the analysis, the carrier and the synthesis. */
#include "vc_engine.h"
#include "vc_lpc.h"
#include "vc_tts.h"

#define VC_DIV 2                                /* the engine runs at 44.1 kHz / 2 */
#define VC_RATE (KK_SR / VC_DIV)
#define VC_F0 90                                /* the speaker's own pitch, Hz: a low man's monotone */
#define VC_ASP 60                               /* the breath after a voiceless plosive, and an H: its level */
#define VC_ASP_MS 40                            /* the breath after a voiceless plosive: its length */
#ifndef VC_NOISE_PINK
#define VC_NOISE_PINK 1
#endif
#ifndef VC_UV_BASE
#define VC_UV_BASE (Q16 / 8)
#endif
#ifndef VC_NOISE_LP
#define VC_NOISE_LP 44600
#endif
#ifndef VC_UV_SIBIL
#define VC_UV_SIBIL (Q16 / 2)
#endif
#ifndef VC_UNVOICED
#define VC_UNVOICED 1
#endif
#ifndef VC_LPC_LEVEL
#define VC_LPC_LEVEL (Q16 / 3)                  /* the LPC voice's level out of its lattice: forward, to carry over a band */
#endif
#ifndef VC_LPC_HISS
#define VC_LPC_HISS (2 * Q16)                   /* LPC: the hiss on unvoiced frames against the keys' buzz: the
                                                 * fricatives as loud against the vowels as in Kokoro's own voice */
#endif
#ifndef VC_LPC_SPEECH
#define VC_LPC_SPEECH (Q16 / 2)                 /* the same as the twenty bands' voice (VOCODER) */
#endif
#ifndef VC_FLOOR
#define VC_FLOOR 20000                          /* the scale of the gains never under it: a quiet voice and the
                                                 * silence after a phrase stay quiet (not raised into a hiss) */
#endif

#ifndef VC_HOT
#define VC_HOT
#endif

/* The phonemes: formants of a man's voice (Peterson & Barney's vowels, the German ones from the standard
 * tables), the consonants as a formant set (0: keep the vowel's), a voicing, a hiss and its colour, a length and,
 * for a plosive, its closure. The codes below, in the same order. */
const char *const VC_CODES[] = {
    "_", ",", "A", "E", "EH", "I", "IH", "O", "OH", "U", "UH", "Y", "OE", "AE", "ER", "@",
    "M", "N", "NG", "L", "R", "W", "J",
    "S", "Z", "SH", "F", "V", "CH", "X", "H",
    "P", "T", "K", "B", "D", "G", "TS", "DJ", "ZH", "EI", 0,
};
const vc_phoneme_t VC_PHONEMES[] = {
    /*  f1    f2    f3   av  af  ff  fq dur clo */
    {   0,    0,    0,   0,  0,  0,  0, 45, 0 },   /* _  a pause, 90 ms */
    {   0,    0,    0,   0,  0,  0,  0, 125, 0 },  /* ,  a longer one */
    { 730, 1100, 2450, 100,  0,  0,  0, 60, 0 },   /* A  (Vater) */
    { 400, 2000, 2600, 100,  0,  0,  0, 55, 0 },   /* E  (See) */
    { 550, 1800, 2500, 100,  0,  0,  0, 48, 0 },   /* EH (Bett) */
    { 280, 2250, 2900,  95,  0,  0,  0, 50, 0 },   /* I  (vier) */
    { 390, 1990, 2550,  95,  0,  0,  0, 38, 0 },   /* IH (ich) */
    { 450,  800, 2400, 100,  0,  0,  0, 58, 0 },   /* O  (so) */
    { 570,  840, 2410, 100,  0,  0,  0, 48, 0 },   /* OH (Sonne) */
    { 300,  750, 2250,  95,  0,  0,  0, 55, 0 },   /* U  (gut) */
    { 440, 1020, 2240,  95,  0,  0,  0, 40, 0 },   /* UH (und) */
    { 250, 1750, 2150,  95,  0,  0,  0, 55, 0 },   /* Y  (über) */
    { 370, 1500, 2300,  95,  0,  0,  0, 55, 0 },   /* OE (schön) */
    { 660, 1720, 2410, 100,  0,  0,  0, 55, 0 },   /* AE (cat) */
    { 490, 1350, 1690,  90,  0,  0,  0, 50, 0 },   /* ER (bird; -er) */
    { 500, 1500, 2500,  80,  0,  0,  0, 30, 0 },   /* @  (the schwa) */
    { 250, 1100, 2200,  55,  0,  0,  0, 35, 0 },   /* M */
    { 250, 1700, 2600,  55,  0,  0,  0, 35, 0 },   /* N */
    { 250, 2000, 2700,  50,  0,  0,  0, 40, 0 },   /* NG */
    { 360, 1300, 2700,  75,  0,  0,  0, 30, 0 },   /* L */
    { 500, 1300, 1800,  65,  0,  0,  0, 25, 0 },   /* R */
    { 290,  610, 2150,  75,  0,  0,  0, 30, 0 },   /* W */
    { 260, 2100, 3000,  75,  0,  0,  0, 30, 0 },   /* J */
    {   0,    0,    0,   0, 70, 55, 30, 55, 0 },   /* S */
    {   0,    0,    0,  35, 45, 55, 30, 45, 0 },   /* Z  (English z) */
    {   0,    0,    0,   0, 75, 27, 20, 55, 0 },   /* SH (Schule) */
    {   0,    0,    0,   0, 35, 45,  8, 50, 0 },   /* F */
    {   0,    0,    0,  40, 25, 45,  8, 35, 0 },   /* V  (wie) */
    {   0,    0,    0,   0, 55, 32, 30, 50, 0 },   /* CH (ich) */
    {   0,    0,    0,   0, 50, 14, 20, 50, 0 },   /* X  (ach) */
    {   0,    0,    0,   0, 30, 15,  7, 35, 0 },   /* H */
    {   0,    0,    0,   0, 55,  9, 10, 10, 30 },  /* P */
    {   0,    0,    0,   0, 60, 45, 15, 12, 28 },  /* T */
    {   0,    0,    0,   0, 55, 22, 20, 14, 30 },  /* K */
    {   0,    0,    0,  25, 35,  9, 10,  8, 20 },  /* B */
    {   0,    0,    0,  25, 40, 40, 15,  8, 18 },  /* D */
    {   0,    0,    0,  25, 40, 20, 20, 10, 20 },  /* G */
    {   0,    0,    0,   0, 65, 55, 25, 50, 25 },  /* TS (Zeit) */
    {   0,    0,    0,  0, 85, 30, 20, 24, 18 },  /* DJ (agent, John): a closure, then a long SH-coloured hiss */
    {   0,    0,    0,  45, 50, 26, 18, 45, 0 },   /* ZH (vision, Journal) */
    { 520, 1900, 2550, 100,  0,  0,  0, 70, 0 },   /* EI (agent, day): a long open E, gliding on into the next I */
};

void vc_init(vc_t *v)
{
    uint32_t i, *w = (uint32_t *)v;
    for (i = 0; i < sizeof *v / 4; i++) w[i] = 0;
    v->ch_vol = Q16;
    v->seed = 0x13579BDFu;
    v->ginc = kk_inc(VC_F0 * Q16) * VC_DIV;       /* the speaker's own pitch */
    v->f1 = 500 * Q16; v->f2 = 1500 * Q16; v->f3 = 2500 * Q16;
    v->tf1 = v->f1; v->tf2 = v->f2; v->tf3 = v->f3;
    v->ffreq = v->tff = 4000 * Q16;
    v->fdamp = v->tfd = Q16 / 2;
}

void vc_set_patch(vc_t *v, const vc_patch_t *p)
{
    if (p != &v->patch) v->patch = *p;
    p = &v->patch;
    /* (kk_k_of_ms counts samples at 44.1 kHz; these run at half the rate, so half the time gives the time) */
    v->k_att = kk_k_of_ms(2 * Q16 / VC_DIV);
    v->k_rel = kk_k_of_ms((5 + (int32_t)p->release * 3) * Q16 / VC_DIV);      /* 5 .. 305 ms */
    v->k_cat = kk_k_of_ms(kk_ms_of(p->attack) / 3 / VC_DIV);
    v->k_crel = kk_k_of_ms(kk_ms_of(p->rel) / 3 / VC_DIV);
}

static uint32_t same(const char *a, const char *b, uint32_t n)   /* a's first n characters are all of b */
{
    uint32_t i;
    for (i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return b[n] == 0;
}
static uint32_t vc_load_tts(vc_t *v, const char *t);
uint32_t vc_load_phrase(vc_t *v, const char *t)
{
    uint32_t n = 0;
    if (t[0] == '~') return vc_load_tts(v, t);
    uint8_t seq[VC_PHRASE_MAX], dur[VC_PHRASE_MAX];
    while (*t && n < VC_PHRASE_MAX) {
        uint32_t len = 0, k, longer = 0;
        while (*t == ' ') t++;
        while (t[len] && t[len] != ' ' && t[len] != ':') len++;
        if (!len) break;
        for (k = 0; VC_CODES[k]; k++) if (same(t, VC_CODES[k], len)) break;
        t += len;
        if (*t == ':') { longer = 1; t++; }
        if (!VC_CODES[k]) continue;             /* (an unknown code is passed over) */
        seq[n] = (uint8_t)k;
        dur[n] = (uint8_t)(longer ? (VC_PHONEMES[k].dur * 3u / 2u > 255u ? 255u : VC_PHONEMES[k].dur * 3u / 2u) : VC_PHONEMES[k].dur);
        n++;
    }
    /* hand over with the speaker stopped (the render reads seq only while speaking) */
    v->speaking = 0;
    {
        uint32_t i;
        for (i = 0; i < n; i++) { v->seq[i] = seq[i]; v->dur2[i] = dur[i]; }
    }
    v->n_seq = (uint8_t)n;
    v->lpc = 0;                                 /* (the formant speaker: no frames) */
    return n;
}
/* a frame's seven bytes (vc_lpc.h, vc_tts.h: the same layout, each its own k tables): k Q15, loudness 0..31, voiced */
static void unpack(const uint8_t *f, const int16_t *const *kt, int32_t *k, int32_t *e, int32_t *vo)
{
    uint64_t bits = 0;
    uint32_t i, sh = 44;
    for (i = 0; i < 7u; i++) bits = bits << 8 | f[i];
    *e = (int32_t)(bits >> 51 & 31u);
    *vo = (int32_t)(bits >> 50 & 1u);
    for (i = 0; i < VC_LPC_K; i++) {
        sh -= VC_LPC_KBITS[i];
        k[i] = kt[i][(uint32_t)(bits >> sh) & ((1u << VC_LPC_KBITS[i]) - 1u)];
    }
}
#ifdef KK_SONG_LPC
/* Shared English quantizers, recorded-voice hop. The tracker supplies pitch. */
void vc_song_frames(vc_t *v, const uint8_t *data, uint32_t count)
{
    v->speaking = 0;
    v->lpc = 0;
    if (!data || count > VC_FR_MAX) return;
    for (unsigned j = 0; j < count; j++) {
        int32_t k[VC_LPC_K], e, vo;
        unpack(data + 7u * j, VC_TTS_KT, k, &e, &vo);
        for (unsigned q = 0; q < VC_LPC_K; q++) v->fr[j].k[q] = (int16_t)k[q];
        v->fr[j].g = VC_LPC_GAIN[e];
        v->fr[j].vo = (uint8_t)vo;
    }
    v->lpc_hop = VC_LPC_FRAME;
    v->lpc = count;
}
#endif

uint32_t vc_load_lpc(vc_t *v, const char *name)
{
    uint32_t i, j, n;
    v->speaking = 0;                            /* (the render reads the frames only while speaking) */
    v->lpc = 0;
    if (!name) return 0;
#if VC_LPC_N                                    /* (no recordings in this build: none to find) */
    for (i = 0; i < VC_LPC_N; i++) {
        const char *a = VC_LPC_PHRASES[i].name, *b = name;
        while (*a && *a == *b) { a++; b++; }
        if (*a || *b) continue;
        n = VC_LPC_PHRASES[i].n < VC_FR_MAX ? VC_LPC_PHRASES[i].n : VC_FR_MAX;
        for (j = 0; j < n; j++) {
            int32_t k[VC_LPC_K], e, vo;
            uint32_t q;
            unpack(VC_LPC_DATA + 7u * (VC_LPC_PHRASES[i].at + j), VC_LPC_KT, k, &e, &vo);
            for (q = 0; q < VC_LPC_K; q++) v->fr[j].k[q] = (int16_t)k[q];
            v->fr[j].g = VC_LPC_GAIN[e];
            v->fr[j].vo = (uint8_t)vo;
        }
        v->lpc_hop = VC_LPC_FRAME;
        v->lpc = n;
        return 1;
    }
#else
    (void)i; (void)j; (void)n;
#endif
    return 0;
}

/* ---- the English speaker (vc_tts.h): a phrase's frames built from its phonemes. Each pair of sounds the table
 * keeps: its join as Kokoro said it (J frames either side of the boundary); a pair it does not: blended from the
 * first sound's end to the second's start; between its joins each sound runs through its middle, as long as its
 * stress and place make it (a stressed vowel as said, a secondary one 0.85, an unstressed one 0.65; the last
 * syllable 1.4). Built as k (Q15), loudness (x 16, 2 dB steps), voicing; the k blended as they are (stable: each
 * stays within +-1) */
typedef struct { int32_t k[VC_LPC_K], e, vo; } tts_f_t;
static uint32_t tts_n;                          /* (the frames built so far into the vc_t being loaded) */
static void tts_put(vc_t *v, const tts_f_t *f)
{
    uint32_t q;
    int32_t e = f->e >> 4, fr = f->e & 15;
    vc_frame_t *o;
    if (tts_n >= VC_FR_MAX) return;
    o = &v->fr[tts_n++];
    for (q = 0; q < VC_LPC_K; q++) o->k[q] = (int16_t)f->k[q];
    o->g = e <= 0 ? 0 : e >= 31 ? VC_LPC_GAIN[31] : VC_LPC_GAIN[e] + (((VC_LPC_GAIN[e + 1] - VC_LPC_GAIN[e]) * fr) >> 4);
    o->vo = (uint8_t)(o->g && f->vo);
}
static void tts_tgt(uint32_t p, uint32_t q, tts_f_t *f)   /* phoneme p's target q (0 start, 1 middle, 2 end) */
{
    uint32_t i;
    if (p >= VC_TTS_N) { for (i = 0; i < VC_LPC_K; i++) f->k[i] = 0; f->e = 0; f->vo = 0; return; }
    unpack(VC_TTS_TGT + 7u * (3u * p + q), VC_TTS_KT, f->k, &f->e, &f->vo);
    f->e <<= 4;
}
static void tts_blend(vc_t *v, const tts_f_t *a, const tts_f_t *b, uint32_t n)   /* n frames from a to b, no ends */
{
    uint32_t i, q;
    for (i = 1; i <= n; i++) {
        tts_f_t f;
        int32_t w = (int32_t)((i << 12) / (n + 1u));   /* Q12 */
        for (q = 0; q < VC_LPC_K; q++) f.k[q] = a->k[q] + (((b->k[q] - a->k[q]) * w) >> 12);
        f.e = a->e + (((b->e - a->e) * w) >> 12);
        f.vo = w < 2048 ? a->vo : b->vo;
        tts_put(v, &f);
    }
}
/* the join between sounds a and b (VC_TTS_N: silence): its frames before the boundary into l, after it into r */
static void tts_join(uint32_t a, uint32_t b, tts_f_t *l, uint32_t *nl, tts_f_t *r, uint32_t *nr)
{
    uint32_t key = a * 41u + b, lo = 0, hi = VC_TTS_NP, i;
    while (lo < hi) { uint32_t m = (lo + hi) / 2u; if (VC_TTS_KEY[m] < key) lo = m + 1u; else hi = m; }
    if (lo < VC_TTS_NP && VC_TTS_KEY[lo] == key) {
        const uint8_t *f = VC_TTS_FR + 7u * VC_TTS_AT[lo];
        *nl = VC_TTS_LR[lo] >> 4; *nr = VC_TTS_LR[lo] & 15u;
        for (i = 0; i < *nl + *nr; i++) {
            tts_f_t *o = i < *nl ? &l[i] : &r[i - *nl];
            unpack(f + 7u * i, VC_TTS_KT, o->k, &o->e, &o->vo);
            o->e <<= 4;
        }
    } else {                                    /* not kept: the two sounds' targets blended, J frames a side */
        tts_f_t s, e;
        uint32_t q;
        tts_tgt(a, 2, &s); tts_tgt(b, 0, &e);
        *nl = *nr = VC_TTS_J;
        for (i = 0; i < 2u * VC_TTS_J; i++) {
            tts_f_t *o = i < VC_TTS_J ? &l[i] : &r[i - VC_TTS_J];
            int32_t w = (int32_t)(((i + 1u) << 12) / (2u * VC_TTS_J + 1u));
            for (q = 0; q < VC_LPC_K; q++) o->k[q] = s.k[q] + (((e.k[q] - s.k[q]) * w) >> 12);
            o->e = s.e + (((e.e - s.e) * w) >> 12);
            o->vo = w < 2048 ? s.vo : e.vo;
        }
    }
}
typedef char vc_tts_j_fits[VC_TTS_J <= 8 ? 1 : -1];   /* (vc_load_tts's jl, jr: 8 frames a side) */
/* In a pack this runs inside the render (a song's CC 75 or program change reaches the part there): bounded, at most
 * VC_TTS_MAX sounds' frames (~0.1 ms on the FM-1, counted in the pack's render time), ~2 KB of stack */
static uint32_t vc_load_tts(vc_t *v, const char *t)
{
    uint8_t ph[VC_TTS_MAX + 2], st[VC_TTS_MAX + 2];
    uint16_t len[VC_TTS_MAX + 2];               /* each sound's frames */
    uint32_t n = 1, i, last = 0;
    tts_f_t jl[2][8], jr[2][8], sil;            /* (a join's frames a side: at most VC_TTS_J, kept or blended) */
    uint32_t nl[2], nr[2];
    ph[0] = VC_TTS_N; st[0] = 0;                /* silence before */
    for (t++; *t && n <= VC_TTS_MAX; t++) {     /* (past the '~') */
        uint32_t k;
        if (*t == '1' || *t == '2') { if (n > 1) st[n - 1] = (uint8_t)(*t - '0'); continue; }
        if (*t == ',') { ph[n] = VC_TTS_N; st[n] = 3; n++; continue; }   /* a pause (st 3) */
        for (k = 0; k < VC_TTS_N && VC_TTS_CODE[k] != *t; k++) {}
        if (k == VC_TTS_N) continue;            /* (a space, or a character not a sound) */
        ph[n] = (uint8_t)k; st[n] = 0; n++;
    }
    ph[n] = VC_TTS_N; st[n] = 0; n++;           /* silence after */
    for (i = 1; i + 1u < n; i++) if (ph[i] < VC_TTS_N && VC_TTS_VOWEL[ph[i]]) last = i;
    for (i = 1; i + 1u < n; i++) {              /* the lengths: as said, by stress and place, in frames */
        uint32_t f = 256;
        if (ph[i] == VC_TTS_N) { len[i] = 13; continue; }   /* a pause: 150 ms */
        if (VC_TTS_VOWEL[ph[i]]) f = st[i] == 1 ? 256u : st[i] == 2 ? 218u : ph[i] == VC_TTS_AX ? 256u : 166u;
        if (last && i >= last) f = f * 358u >> 8;
        /* ms / 2 x 2 x f / 256, at 11025 / 128 frames a second */
        len[i] = (uint16_t)((VC_TTS_DUR[ph[i]] * 2u * f * 11025u / 256u + 64000u) / 128000u);
    }
    v->n_seq = 0;                               /* first: a say pending can't start the old phrase's sounds */
    v->speaking = 0;                            /* (the render reads the frames only while speaking) */
    v->lpc = 0;
    tts_n = 0;
    tts_tgt(VC_TTS_N, 1, &sil);
    for (i = 0; i < 4u; i++) tts_put(v, &sil);
    tts_join(ph[0], ph[1], jl[0], &nl[0], jr[0], &nr[0]);
    for (i = 0; i < nl[0]; i++) tts_put(v, &jl[0][i]);
    for (i = 1; i + 1u < n; i++) {
        uint32_t x = i & 1u, k, m, h, odd;      /* join i (this sound to the next) in slot i & 1, the one
                                                 * before it (into this sound) in the other */
        const tts_f_t *a, *b;
        tts_f_t mid, ta, tb;
        int32_t steady;
        tts_join(ph[i], ph[i + 1], jl[x], &nl[x], jr[x], &nr[x]);
        {
            uint32_t pv = (i - 1u) & 1u;
            tts_f_t *L_ = jr[pv];
            uint32_t nL = nr[pv];
            tts_tgt(ph[i], 1, &mid); tts_tgt(ph[i], 0, &ta); tts_tgt(ph[i], 2, &tb);
            a = nL ? &L_[nL - 1u] : &ta;
            b = nl[x] ? &jl[x][0] : &tb;
            steady = (int32_t)len[i] - (int32_t)nL - (int32_t)nl[x];
            for (k = 0; k < nL; k++) tts_put(v, &L_[k]);
            m = steady > 0 ? (uint32_t)steady : 0u;
            h = m / 2u; odd = m & 1u;
            tts_blend(v, a, &mid, h);
            if (odd) tts_put(v, &mid);
            tts_blend(v, &mid, b, m - h - odd);
            for (k = 0; k < nl[x]; k++) tts_put(v, &jl[x][k]);
        }
    }
    {
        uint32_t pv = (n - 2u) & 1u;
        for (i = 0; i < nr[pv]; i++) tts_put(v, &jr[pv][i]);
    }
    for (i = 0; i < 4u; i++) tts_put(v, &sil);
    v->lpc_hop = VC_TTS_HOP;
    v->lpc = tts_n;
    return n - 2u;
}
static int32_t log2_8(uint64_t x)                /* log2 in eighths (x > 0) */
{
    int32_t e = 63;
    while (e > 0 && !(x >> e)) e--;
    return e * 8 + (int32_t)((e >= 3 ? x >> (e - 3) : x << (3 - e)) & 7u);
}
void vc_lpc_levels(const vc_t *v, int32_t *lv)
{
    int32_t a[VC_LPC_K + 1], t[VC_LPC_K + 1], g = v->lg;
    uint32_t m, i, b;
    a[0] = 1 << 14;                             /* the filter's polynomial from its reflections, Q14 (step-up) */
    for (m = 1; m <= VC_LPC_K; m++) {
        int32_t k = v->lk[m - 1];
        for (i = 1; i < m; i++) t[i] = a[i] + KK_MUL(k, a[m - i], 15);
        for (i = 1; i < m; i++) a[i] = t[i];
        a[m] = k >> 1;
    }
    for (b = 0; b < VC_BANDS; b++) {             /* 1 / |A| at the band's centre, times the gain */
        int64_t re = 1 << 14, im = 0;
        for (i = 1; i <= VC_LPC_K; i++) {
            re += ((int64_t)a[i] * VC_LPC_COS[b][i - 1]) >> 14;
            im += ((int64_t)a[i] * VC_LPC_SIN[b][i - 1]) >> 14;
        }
        lv[b] = g > 0 ? log2_8((uint64_t)g) - 16 * 8 - (log2_8((uint64_t)(re * re + im * im) + 1u) - 28 * 8) / 2 : -1000;
    }
}
void vc_say(vc_t *v) { v->req_say++; }
void vc_ext_band(vc_t *v, uint32_t band, uint32_t val)
{
    if (band >= VC_BANDS) return;
    /* 0..127 on a 48 dB scale (6 dB per 16 steps) to the analysis's Q24: 127 ~ a loud vowel's band */
    v->ext[band] = val ? (int32_t)((32u << 16 | (val & 15u) << 17) >> (7u - (val >> 4))) : 0;
    v->ext_left = VC_RATE / 4;                    /* a quarter second without frames: back to the speaker */
}
void vc_hush(vc_t *v) { v->speaking = 0; }

void vc_note_on(vc_t *v, uint32_t note, uint32_t vel)
{
    uint32_t i, pick = 0, best = 0xFFFFFFFFu;
    (void)vel;
    if (note > 127u) return;
    for (i = 0; i < VC_VOICES; i++) {           /* the same note, a free voice, else the oldest */
        uint32_t s = v->v[i].note == (int32_t)note && v->v[i].gate ? 0u : v->v[i].gate ? 0x80000000u + v->age[i] : (uint32_t)(v->v[i].env >> 8) + 1u;
        if (s < best) { best = s; pick = i; }
    }
    v->v[pick].note = (int32_t)note;
    v->v[pick].inc = kk_inc_note((int32_t)note * Q16) * VC_DIV;
    v->v[pick].gate = Q20;
    v->age[pick] = ++v->ages;
    v->held++;
}
void vc_note_off(vc_t *v, uint32_t note)
{
    uint32_t i;
    for (i = 0; i < VC_VOICES; i++)
        if (v->v[i].note == (int32_t)note && v->v[i].gate) { v->v[i].gate = 0; if (v->held) v->held--; }
}
void vc_all_off(vc_t *v)
{
    uint32_t i;
    for (i = 0; i < VC_VOICES; i++) v->v[i].gate = 0;
    v->held = 0;
}

/* the speaker's next phoneme: its targets */
KK_IN void phoneme_start(vc_t *v)
{
    const vc_phoneme_t *q = &VC_PHONEMES[v->seq[v->idx]];
    int32_t speed = 25 + (int32_t)v->patch.speed;   /* 25 .. 125: 75 as written */
    int32_t samples = ((int32_t)v->dur2[v->idx] + q->closure) * 2 * (VC_RATE / 100) / 10;   /* a plosive: its closure, then its burst */
    v->left = samples * 75 / speed;
    v->t_in = 0;
    if (q->f1) { v->tf1 = q->f1 * Q16; v->tf2 = q->f2 * Q16; v->tf3 = q->f3 * Q16; }
    v->tav = (int32_t)q->av * (Q20 / 100);
    v->taf = q->closure ? 0 : (int32_t)q->af * (Q20 / 100);
    if (q->closure) v->tav = v->tav / 2;        /* a voiced plosive's bar; a voiceless one is silent */
    if (q->ff) { v->tff = q->ff * 100 * Q16; v->tfd = (int32_t)(Q16 * 10 / (q->fq ? q->fq : 10)); }
    v->tasp = 0;
    if (q == &VC_PHONEMES[30]) {        /* H: breath through the next vowel's formants */
        uint32_t k;
        for (k = v->idx + 1u; k < v->n_seq; k++) {
            const vc_phoneme_t *nq = &VC_PHONEMES[v->seq[k]];
            if (nq->f1) { v->tf1 = nq->f1 * Q16; v->tf2 = nq->f2 * Q16; v->tf3 = nq->f3 * Q16; break; }
        }
        v->tasp = VC_ASP * (Q20 / 100); v->taf = v->taf / 2;
    }
}

/* the LPC voice: frame i's k (Q15), its gain (Q16), voiced or not */
KK_IN void lpc_read(const vc_t *v, uint32_t i, int32_t *k, int32_t *g, int32_t *vo)
{
    uint32_t q;
    const vc_frame_t *f = &v->fr[i];
    for (q = 0; q < VC_LPC_K; q++) k[q] = f->k[q];
    *g = f->g;
    *vo = f->vo;
}
KK_IN void lpc_voicing(vc_t *v, int32_t g, int32_t vo)   /* the frame's voicing: the switch's buzz or hiss */
{
    v->tav = g && vo ? Q20 : 0;
    v->taf = g && !vo ? Q20 : 0;
}
KK_IN void lpc_next(vc_t *v)                   /* the frame after this one, or silence after the last */
{
    if (v->lpc_fi + 1u < v->lpc) lpc_read(v, v->lpc_fi + 1u, v->lk1, &v->lg1, &v->lv1);
    else { uint32_t i; for (i = 0; i < VC_LPC_K; i++) v->lk1[i] = v->lk0[i]; v->lg1 = 0; v->lv1 = 0; }
}
static void lpc_start(vc_t *v)
{
    uint32_t i;
    int32_t vo;
    v->lpc_fi = 0;
    v->lpc_t = 0;
    v->lpc_len = (int32_t)v->lpc_hop * 75 / (25 + (int32_t)v->patch.speed);   /* SPEED: 75 as written */
    lpc_read(v, 0, v->lk0, &v->lg0, &vo);
    lpc_voicing(v, v->lg0, vo);
    lpc_next(v);
    for (i = 0; i < VC_LPC_K; i++) v->lk[i] = v->lk0[i];
    v->lg = v->lg0;
}
/* a sample of the LPC voice at 11.025 kHz: its clock (the frames, their k and gain gliding) and the lattice on x */
KK_IN int32_t lpc_tick(vc_t *v, int32_t x)
{
    int32_t f, i;
    if (v->speaking && v->lpc_len) {            /* (lpc_len 0: frames set but not started) */
        if ((v->lpc_t & 31) == 0) {             /* the coefficients, eight steps a frame */
            int32_t fr = (int32_t)(((uint32_t)v->lpc_t << 15) / (uint32_t)v->lpc_len);   /* Q15 */
            for (i = 0; i < VC_LPC_K; i++) v->lk[i] = v->lk0[i] + ((v->lk1[i] - v->lk0[i]) * fr >> 15);
            v->lg = v->lg0 + KK_MUL(v->lg1 - v->lg0, fr, 15);
        }
        if (++v->lpc_t >= v->lpc_len) {
            v->lpc_t = 0;
            if (++v->lpc_fi >= v->lpc) {
                if (v->patch.loop) lpc_start(v);
                else { v->speaking = 0; v->tav = v->taf = 0; v->lg = 0; }
            } else {
                for (i = 0; i < VC_LPC_K; i++) v->lk0[i] = v->lk1[i];
                v->lg0 = v->lg1;
                lpc_voicing(v, v->lg1, v->lv1);
                lpc_next(v);
            }
        }
    } else {
        v->lg -= v->lg >> 6;                    /* (hushed: away in a few ms) */
    }
    f = KK_MUL(x, v->lg, 16);
    for (i = VC_LPC_K - 1; i >= 0; i--) {       /* the all-pole lattice: the ten reflections, the top one first */
        f -= KK_MUL(v->lk[i], v->lb[i], 15);
        v->lb[i + 1] = v->lb[i] + KK_MUL(v->lk[i], f, 15);
    }
    v->lb[0] = f;
    return f;
}

VC_HOT void vc_render(vc_t *v, int32_t *out, uint32_t n)
{
    const vc_patch_t *p = &v->patch;
    uint32_t i, b;
    int32_t shift = (int32_t)p->shift - 6, vol, dry, sib, emph_mix, wave = p->wave, sub, lpcm;
    uint32_t r = v->req_say;
    if (r != v->said) {
        v->said = r;
        if (v->lpc) { v->speaking = 1; lpc_start(v); }
        else if (v->n_seq) { v->speaking = 1; v->idx = 0; phoneme_start(v); }
    }
    vol = KK_MUL((int32_t)p->volume * 655, v->ch_vol, 16);
    dry = (int32_t)p->dry * 655;
    sib = (int32_t)p->sibil * 655;
    emph_mix = (int32_t)p->emph * 655;
    sub = (int32_t)p->sub * 655;
    lpcm = v->lpc && p->mode == VC_MODE_LPC;   /* LPC: the recording's own filter on the carrier, no bands */
    for (i = 0; i < n; i += VC_DIV) {         /* a sample at 22.05 kHz, two out */
        int32_t g, nz, pink, voiced, speech = 0, carrier, clevel, y, sum = 0, lpc_out = 0;
        uint32_t j = i / VC_DIV;
        /* the speaker: its clock (a recorded phrase keeps its own, lpc_tick) */
        if (v->speaking && !v->lpc) {
            const vc_phoneme_t *q = &VC_PHONEMES[v->seq[v->idx]];
            if (q->closure && v->t_in == (int32_t)q->closure * 2 * (VC_RATE / 100) / 10 * 75 / (25 + (int32_t)p->speed)) {
                v->taf = (int32_t)q->af * (Q20 / 100);   /* the burst */
                v->tav = 0;
                if (!q->av) {                    /* a voiceless one: then breath, into the next vowel */
                    uint32_t k;
                    for (k = v->idx + 1u; k < v->n_seq; k++) {
                        const vc_phoneme_t *nq = &VC_PHONEMES[v->seq[k]];
                        if (nq->f1) { v->tf1 = nq->f1 * Q16; v->tf2 = nq->f2 * Q16; v->tf3 = nq->f3 * Q16; break; }
                    }
                    v->tasp = VC_ASP * (Q20 / 100);
                    v->left += VC_ASP_MS * (VC_RATE / 1000) * 75 / (25 + (int32_t)p->speed);
                }
            }
            v->t_in++;
            if (--v->left <= 0) {
                if (++v->idx >= v->n_seq) {
                    if (p->loop) { v->idx = 0; phoneme_start(v); }
                    else { v->speaking = 0; v->tav = v->taf = 0; }
                } else phoneme_start(v);
            }
        }
        if ((j & 15u) == 0 && !v->lpc) {        /* the formants glide (~15 ms), their filters retuned */
            v->f1 += (v->tf1 - v->f1) >> 4; v->f2 += (v->tf2 - v->f2) >> 4; v->f3 += (v->tf3 - v->f3) >> 4;
            v->ffreq += (v->tff - v->ffreq) >> 2; v->fdamp += (v->tfd - v->fdamp) >> 2;
            {                                   /* f Hz Q16 -> 2 pi f / (2 fs), Q30, at 22.05 kHz run twice */
                v->k1 = (int32_t)(((int64_t)v->f1 * 152982) >> 16);
                v->k2 = (int32_t)(((int64_t)v->f2 * 152982) >> 16);
                v->k3 = (int32_t)(((int64_t)v->f3 * 152982) >> 16);
                v->kf = (int32_t)(((int64_t)v->ffreq * 152982) >> 16);
                if (v->kf > (int32_t)(Q30 * 0.85)) v->kf = (int32_t)(Q30 * 0.85);
            }
            /* bandwidths 70, 100, 150 Hz: damping = bw / f, Q16 */
            v->d1 = (int32_t)((70u << 16) / (uint32_t)(v->f1 >> 16 ? v->f1 >> 16 : 1));
            v->d2 = (int32_t)((100u << 16) / (uint32_t)(v->f2 >> 16 ? v->f2 >> 16 : 1));
            v->d3 = (int32_t)((150u << 16) / (uint32_t)(v->f3 >> 16 ? v->f3 >> 16 : 1));
        }
        v->av += (v->tav - v->av) >> 6;         /* ~3 ms */
        v->af += (v->taf - v->af) >> 6;
        v->asp += (v->tasp - v->asp) >> 6;
        v->gph += v->ginc;
        g = kk_saw(v->gph, v->ginc);
        nz = kk_noise(&v->seed);
        {                                       /* the carrier's hiss pink (-3 dB an octave, Kellet's three poles), as
                                                 * the keys' saw falls in the bands: the bands' compensation then makes
                                                 * it as even as the notes, not 11 dB brighter at the top */
            v->pk0 = KK_MUL(v->pk0, 65382, 16) + KK_MUL(nz, 6491, 16);
            v->pk1 = KK_MUL(v->pk1, 63111, 16) + KK_MUL(nz, 19432, 16);
            v->pk2 = KK_MUL(v->pk2, 37356, 16) + KK_MUL(nz, 68989, 16);
            pink = (v->pk0 + v->pk1 + v->pk2 + KK_MUL(nz, 12111, 16)) >> 2;
            v->pk3 += KK_MUL(pink - v->pk3, VC_NOISE_LP, 16);   /* and a gentle lowpass (~4 kHz): a soft hiss, not a hard one */
            pink = v->pk3;
        }
        if (!v->lpc) {                          /* the speaker's formants (a recorded phrase: its lattice, below) */
            voiced = KK_MUL(g, v->av, 20) + KK_MUL(nz, v->asp, 20);
            kk_svf_run(&v->r1, voiced, v->k1, v->d1);
            kk_svf_run(&v->r2, voiced, v->k2, v->d2);
            kk_svf_run(&v->r3, voiced, v->k3, v->d3);
            kk_svf_run(&v->rf, KK_MUL(nz, v->af, 20), v->kf, v->fdamp);
            speech = KK_MUL(v->r1.bp, v->d1, 16) + KK_MUL(KK_MUL(v->r2.bp, v->d2, 16), 52000, 16)
                   + KK_MUL(KK_MUL(v->r3.bp, v->d3, 16), 30000, 16) + KK_MUL(v->rf.bp, v->fdamp, 16);
            speech = KK_MUL(speech, 3 * Q16 / 2, 16);
        }
        /* the carrier: the keys (or the drone), the hiss on the voice's hiss */
        carrier = 0;
        clevel = 0;
        if (v->ext_left) v->ext_left--;
        {
            uint32_t k;
            int32_t drone_gate = p->drone_on && !v->held && (v->speaking || v->ext_left) ? Q20 : 0;
            for (k = 0; k <= VC_VOICES; k++) {
                vc_voice_t *c = k < VC_VOICES ? &v->v[k] : &v->drone;
                int32_t s, gt = k < VC_VOICES ? c->gate : drone_gate;
                if (k == VC_VOICES && (j & 127u) == 0) c->inc = kk_inc_note((int32_t)p->drone * Q16) * VC_DIV;
                c->env += KK_MUL(gt - c->env, gt > c->env ? v->k_cat : v->k_crel, 30);
                if (c->env < 64 && !gt) { c->env = 0; continue; }
                if (c->ph + c->inc < c->ph) c->sub ^= 1u;   /* the sub-octave square flips each cycle */
                c->ph += c->inc;
                s = wave == VC_SAW ? kk_saw(c->ph, c->inc)
                  : wave == VC_PULSE ? kk_pulse(c->ph, c->inc, 0x60000000u)
                  : (kk_saw(c->ph, c->inc) >> 1) + (kk_pulse(c->ph, c->inc, 0x30000000u) >> 1);
                s += KK_MUL(c->sub ? Q20 : -Q20, sub, 16);
                carrier += KK_MUL(s, c->env, 20) >> 1;   /* (four notes and a drone: half each) */
                clevel += c->env >> 1;
            }
        }
        /* the VSM 201's voiced / unvoiced switch: while the voice hisses (S, SH, F, a plosive's burst) its share of
         * the carrier is noise, so the consonants come out as hiss, not as the keys' buzz; SIBIL sets how far */
#if VC_UNVOICED
        if ((j & 15u) == 0) {                   /* (every 16 samples: 32-bit division only, fm1-dock's RULES) */
            int32_t hiss = v->ext_left ? 0 : v->af, sum_v = v->av + hiss;
            v->uv = sum_v > (Q20 >> 6) ? (int32_t)(((uint32_t)hiss << 10) / ((uint32_t)sum_v >> 6)) : 0;   /* Q16 */
            if (!lpcm) v->uv = KK_MUL(v->uv, VC_UV_BASE + KK_MUL(sib, VC_UV_SIBIL, 16), 16);   /* (SIBIL 30: about 28 % of
                                                 * the way to hiss; LPC: all the way, as the chip's unvoiced frames) */
        }
        if (clevel > Q20) clevel = Q20;         /* (the noise as loud as the notes sounding: none without them) */
        carrier = KK_MUL(carrier, Q16 - v->uv, 16)
                + KK_MUL(KK_MUL(VC_NOISE_PINK ? pink : nz, lpcm ? KK_MUL(clevel, VC_LPC_HISS, 16) : clevel, 20), v->uv, 16);
#else
        carrier += KK_MUL(KK_MUL(nz, v->af, 20), sib, 16);
#endif
        /* a recorded phrase: its lattice at half the rate (the excitation two samples averaged, the output halfway
         * between). LPC: the excitation is the carrier, switched to hiss on the unvoiced frames, and that is the
         * output; VOCODER: the speaker's buzz or hiss through it is the voice the bands analyse */
        if (v->lpc) {
            int32_t x = lpcm ? carrier : KK_MUL(g, v->av, 20) + KK_MUL(pink, v->af, 20);
            if (j & 1u) { v->l_yp = v->l_y; v->l_y = lpc_tick(v, (x + v->l_x) >> 1); lpc_out = v->l_yp; }
            else lpc_out = (v->l_yp + v->l_y) >> 1;
            v->l_x = x;
            if (!lpcm) speech = KK_MUL(lpc_out, VC_LPC_SPEECH, 16);
        }
        if (lpcm) {
            y = KK_MUL(lpc_out, VC_LPC_LEVEL, 16);
            if ((j & 31u) == 0) for (b = 0; b < VC_BANDS; b++) v->meter[b] -= v->meter[b] >> 3;
        } else {
            /* the bands' gains, every 16 samples: each band's level in the voice, raised by the carrier's compensation
             * (VC_COMP) and the EMPHASIS knob's presence (VC_EMPH), over the voice's held loudness: a vowel and a hiss
             * keep the levels they have against each other, and the loudest sound gets gains summing to one */
            if ((j & 15u) == 0) {
                int32_t ec[VC_BANDS], t = 0, inv;
                for (b = 0; b < VC_BANDS; b++) {
                    int32_t e = KK_MUL(v->env[b] >> 8, VC_COMP[b], 16);   /* Q16 */
                    ec[b] = KK_MUL(e, Q16 + KK_MUL(VC_EMPH[b] - Q16, emph_mix, 16), 16);
                    t += ec[b];
                }
                /* held: up at once, down over about a third of a second */
                if (t > v->peak) v->peak = t; else v->peak -= v->peak >> 9;
                inv = (int32_t)((1u << 30) / (uint32_t)(v->peak > VC_FLOOR ? v->peak : VC_FLOOR));   /* Q14 */
                for (b = 0; b < VC_BANDS; b++) v->gain[b] = KK_MUL(ec[b], inv, 14);   /* Q16 */
            }
            /* the twenty bands, each two biquads in a row: analyse the speech, put it on the carrier */
            {
                int32_t xm = speech * 32, xc = carrier * 8;   /* Q24 (the carrier with a little headroom) */
                for (b = 0; b < VC_BANDS; b++) {
                    const int32_t *c = VC_COEF[b];
                    int32_t a, e, ym, zm, yc, zc;
                    int32_t src;
                    ym = KK_MUL(c[0], xm - v->mx2[b], 28) - KK_MUL(c[1], v->my1[b], 28) - KK_MUL(c[2], v->my2[b], 28);
                    v->mx2[b] = v->mx1[b]; v->mx1[b] = xm;
                    zm = KK_MUL(c[0], ym - v->my2[b], 28) - KK_MUL(c[1], v->mz1[b], 28) - KK_MUL(c[2], v->mz2[b], 28);
                    v->my2[b] = v->my1[b]; v->my1[b] = ym; v->mz2[b] = v->mz1[b]; v->mz1[b] = zm;
                    a = zm < 0 ? -zm : zm;
                    if (v->ext_left) a = v->ext[b];   /* the external voice's level instead (vc_ext_band) */
                    e = v->env[b];
                    e += KK_MUL(a - e, a > e ? v->k_att : v->k_rel, 30);
                    v->env[b] = e;
                    yc = KK_MUL(c[0], xc - v->cx2[b], 28) - KK_MUL(c[1], v->cy1[b], 28) - KK_MUL(c[2], v->cy2[b], 28);
                    v->cx2[b] = v->cx1[b]; v->cx1[b] = xc;
                    zc = KK_MUL(c[0], yc - v->cy2[b], 28) - KK_MUL(c[1], v->cz1[b], 28) - KK_MUL(c[2], v->cz2[b], 28);
                    v->cy2[b] = v->cy1[b]; v->cy1[b] = yc; v->cz2[b] = v->cz1[b]; v->cz1[b] = zc;
                    src = (int32_t)b - shift;
                    if (src >= 0 && src < VC_BANDS) sum += KK_MUL(zc, v->gain[src], 16);
                }
                if ((j & 31u) == 0) for (b = 0; b < VC_BANDS; b++) v->meter[b] = v->env[b];
            }
            y = sum + (sum >> 1) + (sum >> 2) + KK_MUL(speech, dry, 16);   /* the bands (x 1.75, as loud as a vowel was before) and the dry voice */
        }
        y = KK_MUL(y, vol, 16);
        y = kk_dc_run(&v->dc, y);
        {                                       /* up to 44.1 kHz: half way, then the sample */
            int32_t m = kk_out((v->y_prev >> 1) + (y >> 1)), z = kk_out(y);
            out[2 * i] += m;
            out[2 * i + 1] += m;
            if (i + 1u < n) { out[2 * i + 2] += z; out[2 * i + 3] += z; }
        }
        v->y_prev = y;
    }
}
