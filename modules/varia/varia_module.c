/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA: a four-partial virtual-analog synth as a fm1-dock module, with its editor. Its engine is va-fm1's
 * (engine/, from take.py: a measured model of a VA voice in single-precision C), its patches the engine's .vap
 * patches: nine of its own (make_presets.py), the ones a computer sends (send.py) and the ones edited here, five
 * kept in the module's flash bank. The pages (README.md has the cheat sheet):
 *   PLAY (HOME, PLAY)  SELECT / PRESETS: the patch; KNOB1..4 cutoff, resonance, attack, release on every partial
 *   SEL     the partial the pages edit (1..4, ALL) and its mute
 *   EDIT    oscillator, filter, amp          ENV  amp, filter, pitch envelopes, the curve drawn
 *   LFO     shape, rate, depths, times (ALGORITHM: LFO1 / LFO2); LFO again: the step editor
 *   GLO     unison, mono / legato / portamento, pitch and bend, tempo, the pairs
 *   SAVE    a name; SAVE again stores the patch in the bank
 * On every page but PLAY: KNOB1..4 the four values shown, PRESETS the next page, SELECT the partial.
 * The keys ask the host for their notes (HB_F_ASK, hb_key_note: TRANSPOSE, PLAY's scale lock) and play the part
 * MULTI's KEYS picks (key_ch); PLAY's arpeggio and steps come in through key_play, past VARIA's own arp.
 * The voices render on both cores (the host's c1_run): a new voice on the core with fewer, a unison one on both. How many voices a patch gets
 * follows what its voices cost as they play (both cores timed, a fitted model until then: limit()); keys that would
 * only be stolen do not start; a core over its budget sheds the oldest voice.
 * Every waveform is drawn at run time by the engine (no wave tables), so a patch or a new form plays at once. */
#include "hb_module.h"
#include "engine/va_engine.h"
#include "engine/va_math.h"
#include "engine/va_mfx.h"
#include "varia_presets.h"
#include "engine/vaz_default.h"

static const hb_host_t *H;

#define VMAX     12u                            /* voices */
#ifndef VA_UNITS
#define VA_UNITS 16u                            /* partials both cores carry at the half-core line (saw + VCF) */
#endif
#define PMAX     32u                            /* partials in the pool */
#define NBANK    9u                             /* the module's flash banks: patches as VAZ records (tools/vapz.py) */
#define USER_MAX 64u                            /* patches in them (sent and saved) */
#define BLOCK_TICKS ((uint32_t)(256ull * 24000000ull / 44100ull))   /* one 256-frame block in the 24 MHz ticks
                                                 * (139 319): 100 %. (In 32 bits 256 x 24 000 000 wrapped: 41 928, every
                                                 * load VARIA reckoned 3.3 times what it was) */
#define CHUNK 32u                               /* frames between portamento steps */

/* -- the patch playing and its tables */
static va_patch_t cur;
static va_tbuild_t tb;
enum { S_PLAY, S_STOPPING, S_BUILDING };
static volatile uint32_t state = S_BUILDING, stopped;   /* main -> render: STOPPING; render -> main: stopped */
static int32_t tables_missing;                  /* waveforms without tables (no room): they play analytic */
static uint32_t build_t0;
static int8_t ext_busy = -1, pend_form[4] = {-1, -1, -1, -1};   /* a waveform being added for an edit, and the
                                                 * partials waiting for it (their new form, as FORM's value) */
static uint32_t idle_ms;                        /* since when nothing sounds (a full rebuild when the pool is full) */

/* -- voices: render() owns them; the main loop only queues events */
static va_voice_t voice[VMAX];
static va_voice_t *slot[VMAX];                  /* sounding voices (0: free); voice v renders on lane v & 1 */
static uint16_t vstart[VMAX], voff[VMAX];      /* this block: where a voice starts (the arp's sample), where it
                                                 * is let go (+1; 0 none) */
static uint8_t vfade[VMAX], vpend[VMAX], vpnote[VMAX], vpvel[VMAX], vpart[VMAX], vppart[VMAX];   /* a voice taken for another note (or shed):
                                                 * faded out over this block, then (vpend) the new note starts */
static float FL[2][256], FR[2][256];            /* a fading voice's block, per lane */
static uint32_t vlast, song;                    /* the voice started last; samples since the arp / the clock started */
static uint8_t vnote[VMAX], vheld[VMAX], vlane[VMAX], vsplit[VMAX];   /* vlane: the lane a voice renders on; vsplit:
                                                 * on both (va_voice_lanes: unison, or both pairs of partials) */
static uint32_t vage[VMAX], ages;
static va_partial_t part[PMAX];
static uint32_t per_voice, weight;
/* 4 parts on MIDI channels 1..4: part 1 is the keyboard's (cur: the patch the pages edit, the arp, mono); parts 2..4
 * each a patch of the set (pxp, decoded when nothing of the part sounds) and a level. The voices are shared, each
 * knows its part; each part has its own controllers (bend, CCs, the sustain pedal) */
#define NPARTS 4
static va_patch_t pxp[NPARTS - 1];
static va_patch_t *const PP[NPARTS] = {&cur, &pxp[0], &pxp[1], &pxp[2]};
static va_ctl_t pctl[NPARTS];
#define ctl pctl[0]
static float plv[NPARTS] = {1.0f, 1.0f, 1.0f, 1.0f};   /* a part's level as a gain on its voices ((L/127)^2) */
static volatile uint8_t pblock[NPARTS];         /* a part's patch being decoded: no note of it starts */
static uint32_t cpart;                          /* the part the note / controller being handled is for */
static va_scratch_t sc0, sc1;
static float L0[256], R0[256], L1[256], R1[256];
static uint32_t rng[VMAX][2];                   /* each voice's random streams, one a lane (cores never share one) */
static uint32_t ppedal[4];

/* mono, legato, portamento: each part by its own patch (a mono part one voice, the others as many as fit) */
static uint8_t hstack[NPARTS][16], hn[NPARTS];  /* a mono part: the keys held, the last on top */
static uint8_t mv[NPARTS] = {255, 255, 255, 255};   /* the voice a mono part plays in */
static int32_t last_note[NPARTS] = {-1, -1, -1, -1};
static float glide_kp[NPARTS];                  /* portamento: each part's glide factor per CHUNK (0: none) */

/* events: the main loop writes, render() reads */
typedef struct { uint8_t kind, a, b, c; } ev_t;   /* c: the part */
enum { E_ON = 1, E_OFF, E_CC, E_BEND, E_AFT, E_ALLOFF, E_PARTOFF };
static uint32_t post_part;                      /* the part post() marks its events with (| P_DIRECT) */
#define P_DIRECT 0x10u                          /* ev_t.c: a note PLAY plays (the host's arpeggio, sequence): straight
                                                 * to the voices, past VARIA's own arp (no arpeggio of an arpeggio) */
static ev_t evq[64];
static volatile uint32_t ev_w, ev_r;
static void post(uint32_t kind, uint32_t a, uint32_t b)
{
    uint32_t w = ev_w;
    if (w - ev_r >= 64u) return;
    evq[w & 63u].kind = (uint8_t)kind; evq[w & 63u].a = (uint8_t)a; evq[w & 63u].b = (uint8_t)b;
    evq[w & 63u].c = (uint8_t)post_part;
    ev_w = w + 1u;
}
static volatile uint32_t edit_gen;              /* bumped by an edit: render() refreshes the sounding voices */
static uint32_t edit_seen;

/* the CPU: core 0's render and core 1's job, the worst block of the last second, in ticks */
static volatile uint32_t c1_ticks, cpu0_pub, cpu1_pub, voices_pub;
static uint32_t c1_ok = 1;

/* -- patches: own ones, then the banks'. A bank holds VAZ records back to back: [varint length][record], a record
 * its kind (0 the fields that differ from VAZ_DEFAULT, 1 all of them), its name, its fields. Only the patch playing
 * is decoded (into cur); a bank is read through zb when one is needed */
typedef struct { uint32_t magic; uint16_t count, used; uint8_t d[HB_BANK_MAX - 8u]; } zbank_t;
#define ZB_MAGIC 0x31425A56u                    /* "VZB1" */
static zbank_t zb;
static int32_t zb_at = -1;                      /* the bank zb holds, -1 none (or changed) */
static uint8_t bank_n[NBANK];
static uint32_t n_user;
static int32_t sel = -1, sel_want;
static uint32_t n_patches(void) { return VARIA_N_PRESETS + n_user; }
static struct { int32_t sel, tempo; uint32_t gen; int16_t psel[3]; uint8_t plevel[4], keys; } settings =
    {0, 120, 0, {0, 0, 0}, {127, 127, 127, 127}, 0};   /* (gen: below); parts 2..4's patches, the parts' levels;
                                                 * the part the keys play (0..3: MULTI's KEYS; in what was padding, so
                                                 * the record keeps its size and an older one reads as part 1) */
_Static_assert(sizeof settings == 24u, "the settings record's size");
/* DRUMS: VARIA DRUMS (engine/va_drums.c), a synthesized kit on MIDI channel 10 (the SMK-37's pads), its own DRUMS page
 * (FX after MULTI's pages; EDIT when MULTI's KEYS is the kit). Not VARIA's voices: one voice an instrument, rendered on the core with more room (inside its timing, so
 * shedding sees it; its time is taken out of a voice's measured cost). Its settings follow VARIA's 24 bytes in the
 * same record (172 bytes; a record of 24 reads as the STANDARD kit). Every hook is marked DRUMS; VARIA_DRUMS=0 builds
 * without it */
#ifndef VARIA_DRUMS
#define VARIA_DRUMS 1
#endif
#if VARIA_DRUMS
#define DRUMS(...) __VA_ARGS__
#include "engine/va_drums.h"
#include "engine/va_space.h"
static vd_kit_t dkit;
static vd_cfg_t dcfg;
static va_space_t space;                        /* SPACE: the shared delay and reverb (on core 0, after the MFX) */
static float DSB[256], RSB[256], DKL[256], DKR[256];   /* the delay's and the reverb's sends; the kit's own bus */
/* SPACE runs on core 0 while it waits for core 1 (the lane with more voices), on the last block's sends: its wet sound
 * a block late (va_space_set takes the block off the delay), through a ring (blocks of other lengths) */
#define WRING 512u
static float WRL[WRING], WRR[WRING];
static uint32_t w_in, w_out, ds_n, sp_ticks;    /* the ring's positions; the frames in DSB / RSB; SPACE's time */
static uint32_t kit_bus, mix_seen;              /* the kit on DKL / DKR this block (its reverb send) */
static uint16_t duck_at[8];                     /* the kick's hits this block (where), for the parts' duck */
static uint32_t duck_n;
static float duck_e;                            /* the duck's envelope: 1 at a hit, falling */
static uint32_t duck_a;                         /* (its attack: samples left) */
static void duck_hit(uint32_t at) { if (duck_n < 8u) duck_at[duck_n++] = (uint16_t)at; }
static uint16_t dq[32];                         /* hits, main loop -> render(): the instrument | the velocity << 8 */
static volatile uint32_t dq_w, dq_r, d_lit;     /* d_lit: the instruments hit since the page last drew them */
static uint32_t d_lane, d_last, d_ticks;        /* the lane the kit renders on; its time this block */
static void drum_hit(int s, uint32_t vel)
{
    uint32_t w = dq_w;
    if (s < 0 || !vel || w - dq_r >= 32u) return;
    dq[w & 31u] = (uint16_t)((uint32_t)s | (vel > 127u ? 127u : vel) << 8);
    dq_w = w + 1u;
}
static void drums_hits(void)                    /* render(), on core 0 before the lanes start */
{
    while (dq_r != dq_w) {
        uint32_t e = dq[dq_r & 31u];
        vd_trigger(&dkit, (int)(e & 15u), e >> 8);
        d_lit |= 1u << (e & 15u);
        if ((e & 15u) == VD_KICK) duck_hit(0);
        dq_r++;
    }
}
static void drums_run(float *L, float *R, uint32_t n)   /* on lane d_lane (either core: ticks() only) */
{
    uint32_t t = H->ticks();
    if (kit_bus) {                              /* (SPACE: the kit's reverb send: on its own bus, core 0 mixes it) */
        for (uint32_t i = 0; i < n; i++) DKL[i] = DKR[i] = 0.0f;
        L = DKL; R = DKR;
    }
    vd_render(&dkit, L, R, (int)n);
    d_ticks = H->ticks() - t;
}
/* SPACE (engine/va_space.c): the mix MULTI's PANS, SENDS, DUCK, DELAY and REVERB pages set: each part's pan, its sends
 * to the shared delay and reverb, how far the kick ducks it; the delay's and the reverb's settings, the kit's reverb
 * send; each part's WIDTH (engine/va_engine.c: voice_image). Kept after the kit in the same record (200 bytes; one of
 * 196 has no widths, one of 172 no mix: the defaults, dry, centred) */
typedef struct { int8_t pan[4]; uint8_t dsend[4], rsend[4], duck[4], dtime, dfb, dtone, dlev, rsize, rdamp, rlev, rdrum, width[4]; } mix_t;
#define WIDTH0 90                               /* WIDTH as it comes */
static const mix_t MIX0 = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, 7, 40, 80, 100, 80, 50, 100, 0,
                          {WIDTH0, WIDTH0, WIDTH0, WIDTH0}};
static mix_t mix = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, 7, 40, 80, 100, 80, 50, 100, 0,
                          {WIDTH0, WIDTH0, WIDTH0, WIDTH0}};
_Static_assert(sizeof(mix_t) == 28u, "the mix's size");
static volatile uint32_t mix_gen;               /* bumped by a change of the mix (render: the SPACE set again) */
/* the user's mix while a song plays: kept before the song's first row can change it, given back when the song has
 * stopped. Both in the audio interrupt, where the rows are: the main loop would come after the first row's CCs. What the
 * user changes meanwhile (the MIX pages, a CC from outside) goes into both */
static mix_t mix_was;
static volatile uint32_t mix_kept;
/* (a knob's change, on both sides of the mix's own: the song may start or stop between) */
#define MIXSET(F, X) do { mix_was.F = (X); mix.F = (X); mix_was.F = (X); } while (0)
static struct { int32_t sel; int16_t psel[3]; uint8_t plevel[4], keys; vd_cfg_t kit; } mine;   /* (pc_sync: the user's */
static uint32_t was_run;                        /* setup before the song; kept while this is set) */
static struct { uint8_t s[sizeof settings]; vd_cfg_t d; mix_t m; } srec;
static void settings_save(void)
{
    __typeof__(settings) s = settings;
    const vd_cfg_t *d = &dcfg;
    if (was_run) {                              /* (a song plays: its parts, levels, kit and mix are not the user's: */
        s.sel = mine.sel; s.keys = mine.keys;   /* VARIA left now, or started again, finds the user's) */
        __builtin_memcpy(s.psel, mine.psel, sizeof s.psel);
        __builtin_memcpy(s.plevel, mine.plevel, sizeof s.plevel);
        d = &mine.kit;
    }
    __builtin_memcpy(srec.s, &s, sizeof s);
    __builtin_memcpy(&srec.d, d, sizeof *d);
    srec.m = mix;
    if (mix_kept) srec.m = mix_was;
    H->save(&srec, sizeof srec);
}
static int drums_load(void)                     /* 0: the record with the kit (VARIA's part in settings) */
{
    vd_defaults(&dcfg);
    mix = MIX0;
    uint32_t m = H->load(&srec, sizeof srec) == 0 ? sizeof mix
               : H->load(&srec, __builtin_offsetof(__typeof__(srec), m.width)) == 0 ? __builtin_offsetof(mix_t, width) : 0u;
    if (m) {
        if (srec.m.dtime < VS_NDIV) __builtin_memcpy(&mix, &srec.m, m);
    } else if (H->load(&srec, __builtin_offsetof(__typeof__(srec), m)) != 0) return -1;
    __builtin_memcpy(&settings, srec.s, sizeof settings);
    if (vd_cfg_ok(&srec.d)) __builtin_memcpy(&dcfg, &srec.d, sizeof dcfg);
    mix_gen++;
    return 0;
}
#define SETTINGS_SAVE() settings_save()
#define D_TICKS d_ticks
#else
#define DRUMS(...)
#define SETTINGS_SAVE() H->save(&settings, sizeof settings)
#define D_TICKS 0u
#endif
/* TRACKER: fm1-dock's tracker (modules/lib/tracker.c, docs/TRACKER.md) plays VARIA: five tracks, parts 1..4 and the
 * drums (channel 10), 64 patterns, two FX slots a cell (module.cfg: TR_*). Its page after DRUMS on FX. A row plays at its
 * place in the block (the 32-frame grid); a program change takes a part's patch from the set (0..8 OWN, 9.. the set's),
 * CC 74 moves a part's cutoffs as K5 does, CC 7 its level (MULTI's); the drum track's program change a kit. The song
 * is kept in banks 10..11, its empty cells packed (tk_save). Every hook is marked TRACKER; VARIA_TRACKER=0 leaves it out */
#ifndef VARIA_TRACKER
#define VARIA_TRACKER VARIA_DRUMS
#endif
#if VARIA_TRACKER
#if !VARIA_DRUMS
#error "VARIA_TRACKER needs VARIA_DRUMS"
#endif
#define TRACK(...) __VA_ARGS__
#include "tracker.h"
#if TR_TRACKS != 5u
#error "VARIA's tracker: TR_TRACKS=5 (module.cfg)"
#endif
static const uint8_t TCH[TR_TRACKS] = {0, 1, 2, 3, 9};   /* the tracks' channels: parts 1..4, the drums */
static volatile uint16_t pc_req[NPARTS + 1];    /* a program change to do (the main loop): the program + 1 */
static volatile uint8_t lvl_req[NPARTS];       /* a CC 7 to do (the main loop): the level + 1 */
static volatile uint32_t cut_reset;             /* the song stopped: every part's cutoffs back (render) */
static int16_t cbase[NPARTS][4];                /* each part's cutoffs as its patch has them (CC 74 moves from them) */
static uint8_t cut_cc[NPARTS] = {64, 64, 64, 64};
static uint32_t tk_off;                         /* where in the block the row plays */
static int splash(void);
static uint32_t t_sv, t_ed;                     /* the tracker's song view, its editing (its GLO, its REC: followed) */
static void cut_base(uint32_t k)                /* part k's patch as loaded: CC 74 moves its cutoffs from here */
{
    for (uint32_t i = 0; i < 4u; i++) cbase[k][i] = PP[k]->p[i][VP_CUTOFF];
    cut_cc[k] = 64;
}
#else
#define TRACK(...)
#endif
static int32_t ploaded[NPARTS] = {-1, -1, -1, -1};   /* the patch each part 2..4 holds (-1: none yet) */
/* The settings record (the patch picked, the tempo) is written to flash by the host when nothing has changed it for 2 s
 * and no key has played for 2 s: an erase that stops the sound for its time. A release still sounding then is cut: a
 * click. So VARIA does not hand it a change at once: while a change is waiting and VARIA sounds (a voice, a release, the
 * arp), it hands the record again every half second with `gen` moved (a change: the host's 2 s start again); once VARIA
 * has been silent, the last hand-over stands and the host writes it in the silence. A power-off before then loses the
 * change (the patch picked: the one before comes back). */
static uint32_t set_pending, set_t, set_quiet;
static void settings_changed(void)
{
#ifdef VARIA_SAVE_NOW                           /* (a test build: handed over at once, as before, to test the host's wait) */
    SETTINGS_SAVE();
    return;
#endif
    set_pending = 1;
    set_quiet = 0;                              /* (handed over anew, even when the last change was long ago) */
}

static int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

/* the module's banks 1..NBANK (bank_load_n / bank_save_n: a bank's length as saved; the first bank's bank_load
 * takes only the exact length saved, so it is not used) */
static int bank_read(uint32_t b)                /* bank b (0..NBANK-1) into zb: 0 there, else an empty one */
{
    int r;
    if (zb_at == (int32_t)b) return 0;
    r = HB_HOST_HAS(H, bank_load_n) && H->bank_load_n(b + 1u, &zb, sizeof zb) >= 8 ? 0 : -1;
    if (r || zb.magic != ZB_MAGIC || zb.used > sizeof zb.d || zb.count > USER_MAX) {
        zb.magic = ZB_MAGIC; zb.count = 0; zb.used = 0;
        r = -1;
    }
    zb_at = (int32_t)b;
    return r;
}
static int bank_write(uint32_t b)               /* zb into bank b: 0 kept (an empty one: the bank given back) */
{
    zb_at = (int32_t)b;
    if (!HB_HOST_HAS(H, bank_save_n)) return -1;
    return H->bank_save_n(b + 1u, zb.count ? (const void *)&zb : (const void *)0, zb.count ? 8u + zb.used : 0u) < 0 ? -1 : 0;
}
static uint32_t rd_varint(const uint8_t *p, uint32_t *at)
{
    uint32_t n = 0, s = 0;
    for (;;) { uint8_t b = p[(*at)++]; n |= (uint32_t)(b & 0x7Fu) << s; s += 7u; if (!(b & 0x80u) || s > 28u) return n; }
}
static uint32_t wr_varint(uint8_t *p, uint32_t n)
{
    uint32_t k = 0;
    do { uint8_t b = (uint8_t)(n & 0x7Fu); n >>= 7; p[k++] = (uint8_t)(b | (n ? 0x80u : 0u)); } while (n);
    return k;
}
/* a record -> a VAP3 in out (VA_PATCH_BYTES): 0 done. After its fields a record may have trailers, a tag and its bytes:
 * 'A' the arpeggiator's settings: VARIA's own, kept with a patch ('A' and these 8 bytes; a record without one: the arp
 * off), written first (a VARIA before the MFX reads it only there); 'M' n, n x int8: the MFX fields (none: MFX off) */
typedef struct { uint8_t on, mode, oct, rate, gate, swing, vel, hold; } arp_t;
static const arp_t ARP0 = {0, 0, 1, 3, 50, 50, 0, 0};   /* off, UP, 1 octave, 1/16, gate 50 %, straight, as played */
static arp_t arp = {0, 0, 1, 3, 50, 50, 0, 0}, arp_rx;
_Static_assert(20u + 2u * VAZ_NF == VA_PATCH_BYTES_V2 && sizeof(va_patch_t) == VA_PATCH_BYTES, "VAP3: VAP2 and the MFX");
static void vaz_trailers(const uint8_t *r, uint32_t at, uint32_t len, va_patch_t *out)
{
    while (at < len) {
        if (r[at] == 'A' && at + 9u <= len) { __builtin_memcpy(&arp_rx, r + at + 1u, 8); at += 9u; }
        else if (r[at] == 'M' && at + 2u <= len && at + 2u + r[at + 1u] <= len) {
            uint32_t k = r[at + 1u] < VX_N ? r[at + 1u] : VX_N;
            for (uint32_t j = 0; j < k; j++) out->x[j] = (int8_t)r[at + 2u + j];
            at += 2u + r[at + 1u];
        } else break;
    }
}
static int vaz_decode(const uint8_t *r, uint32_t len, va_patch_t *out)
{
    arp_rx = ARP0;
    int16_t *f = (int16_t *)(void *)((uint8_t *)out + 20);
    uint32_t at = 17u;
    if (len < 17u) return -1;
    out->magic[0] = 'V'; out->magic[1] = 'A'; out->magic[2] = 'P'; out->magic[3] = '3';
    __builtin_memcpy(out->name, r + 1, 16);
    __builtin_memset(out->x, 0, sizeof out->x);
    if (r[0] == 1u) {
        if (len < 17u + 2u * VAZ_NF) return -1;
        __builtin_memcpy(f, r + 17, 2u * VAZ_NF);
        vaz_trailers(r, 17u + 2u * VAZ_NF, len, out);
        return 0;
    }
    __builtin_memcpy(f, VAZ_DEFAULT, sizeof VAZ_DEFAULT);
    uint32_t n = rd_varint(r, &at);
    int32_t i = -1;
    while (n-- && at < len) {
        i += (int32_t)rd_varint(r, &at);
        uint32_t z = rd_varint(r, &at);
        if (i < 0 || i >= (int32_t)VAZ_NF) return -1;
        f[i] = (int16_t)(VAZ_DEFAULT[i] + (int32_t)((z >> 1) ^ (0u - (z & 1u))));
    }
    vaz_trailers(r, at, len, out);
    return 0;
}
static uint32_t mfx_trailer(const va_patch_t *p, uint8_t *out)   /* the 'M' trailer (MFX off: none): its length */
{
    if (!p->x[VX_MFX_TYPE]) return 0;
    out[0] = 'M'; out[1] = VX_N;
    for (uint32_t j = 0; j < VX_N; j++) out[2u + j] = (uint8_t)(int8_t)p->x[j];
    return 2u + VX_N;
}
static void preset_decode(uint32_t i, va_patch_t *out)   /* VARIA's own patch i (varia_presets.h's records) */
{
    vaz_decode(VARIA_PRESETS_Z + VARIA_PRESET_AT[i], (uint32_t)(VARIA_PRESET_AT[i + 1u] - VARIA_PRESET_AT[i]), out);
}
/* a VAP2's fields (after its name) -> a record at out (room: 17 + 2 VAZ_NF); returns its length */
static uint32_t vaz_encode(const uint8_t *name, const int16_t *f, uint8_t *out)
{
    uint32_t n = 0, k = 17u, i;
    for (i = 0; i < VAZ_NF; i++) n += f[i] != VAZ_DEFAULT[i];
    out[0] = 0;
    __builtin_memcpy(out + 1, name, 16);
    k += wr_varint(out + k, n);
    int32_t last = -1;
    for (i = 0; i < VAZ_NF && k + 10u < 17u + 2u * VAZ_NF; i++) {
        if (f[i] == VAZ_DEFAULT[i]) continue;
        int32_t d = f[i] - VAZ_DEFAULT[i];
        k += wr_varint(out + k, (uint32_t)((int32_t)i - last));
        k += wr_varint(out + k, d >= 0 ? (uint32_t)d << 1 : ((uint32_t)(-d) << 1) - 1u);
        last = (int32_t)i;
    }
    if (i < VAZ_NF || k >= 17u + 2u * VAZ_NF) {   /* no smaller: raw */
        out[0] = 1;
        __builtin_memcpy(out + 17, f, 2u * VAZ_NF);
        k = 17u + 2u * VAZ_NF;
    }
    return k;
}
static uint32_t user_bank(uint32_t u, uint32_t *j)   /* user patch u: its bank and its place there */
{
    uint32_t b = 0;
    while (b < NBANK && u >= bank_n[b]) u -= bank_n[b++];
    *j = u;
    return b;
}
static int user_decode(uint32_t u, va_patch_t *out)
{
    uint32_t j, b = user_bank(u, &j), at = 0;
    if (b >= NBANK || bank_read(b) != 0) return -1;
    for (uint32_t k = 0; k < zb.count && at < zb.used; k++) {
        uint32_t len = rd_varint(zb.d, &at);
        if (k == j) return at + len <= zb.used ? vaz_decode(zb.d + at, len, out) : -1;
        at += len;
    }
    return -1;
}
/* a record appended after the last bank's: 0 kept, -1 no room, -2 the flash */
static int user_append(const uint8_t *rec, uint32_t len)
{
    uint8_t vl[5];
    uint32_t lb = 0, nv = wr_varint(vl, len);
    for (uint32_t b = 0; b < NBANK; b++) if (bank_n[b]) lb = b;
    if (n_user >= USER_MAX) return -1;
    for (uint32_t b = lb; b < NBANK; b++) {
        bank_read(b);
        if (zb.used + nv + len > sizeof zb.d) continue;
        __builtin_memcpy(zb.d + zb.used, vl, nv);
        __builtin_memcpy(zb.d + zb.used + nv, rec, len);
        zb.used = (uint16_t)(zb.used + nv + len);
        zb.count++;
        if (bank_write(b) != 0) { zb_at = -1; return -2; }
        bank_n[b] = (uint8_t)zb.count;
        n_user++;
        return 0;
    }
    return -1;
}
/* user patch u replaced by a record, in its bank, if it fits there: 0 kept, -1 not (then it goes in new) */
static int user_replace(uint32_t u, const uint8_t *rec, uint32_t len)
{
    uint8_t vl[5];
    uint32_t j, b = user_bank(u, &j), at = 0, nv = wr_varint(vl, len), k;
    if (b >= NBANK || bank_read(b) != 0) return -1;
    for (k = 0; k < zb.count && at < zb.used; k++) {
        uint32_t s0 = at, l0 = rd_varint(zb.d, &at), end = at + l0;
        if (k != j) { at = end; continue; }
        uint32_t used = zb.used - (end - s0) + nv + len;
        if (used > sizeof zb.d) return -1;
        __builtin_memmove(zb.d + s0 + nv + len, zb.d + end, zb.used - end);
        __builtin_memcpy(zb.d + s0, vl, nv);
        __builtin_memcpy(zb.d + s0 + nv, rec, len);
        zb.used = (uint16_t)used;
        if (bank_write(b) != 0) { zb_at = -1; return -2; }
        return 0;
    }
    return -1;
}
static void user_scan(void)                     /* how many patches each bank holds */
{
    n_user = 0;
    for (uint32_t b = 0; b < NBANK; b++) {
        bank_n[b] = bank_read(b) == 0 ? (uint8_t)zb.count : 0u;
        n_user += bank_n[b];
    }
}
static void patch_label(char *s, int32_t i)     /* "OWN 3", or a set's patch by its number in the set, "51" */
{
    if (i < (int32_t)VARIA_N_PRESETS) { s[0] = 'O'; s[1] = 'W'; s[2] = 'N'; s[3] = ' '; s[4] = (char)('1' + i); s[5] = 0; return; }
    uint32_t n = (uint32_t)i - VARIA_N_PRESETS + 1u;
    s[0] = (char)('0' + n / 10u); s[1] = (char)('0' + n % 10u); s[2] = 0;
    if (n < 10u) { s[0] = s[1]; s[1] = 0; }
}

static uint32_t patch_weight(const va_patch_t *p)
{
    uint32_t w = 0;
    for (int i = 0; i < 4; i++)
        if (p->p[i][VP_INCL]) w += p->p[i][VP_OSC_KIND] == 1 ? 2u : 1u;
    uint32_t uni = p->c[VC_UNISON_SW] ? (uint32_t)clampi(p->c[VC_UNISON_SIZE], 2, VA_MAX_UNISON) : 1u;
    return w ? w * uni : 1u;
}
/* a voice's cost before it is measured: a fit to 128 patches' loads in fm1-emu (load_check.py; % of a core in
 * instructions, x 1.5 for the chip's cycles under FM1_STRICT): per partial 1.75, a SuperSAW 1.4 more (9.7 in a pair: sync, ring, XMOD), -24 SVF 0.3,
 * EQ 0.9, a moving PW 1.7, an XMOD carrier 2.9, 0.45 a matrix route, 0.97 an LFO with a depth; 1.05 a voice */
static float model_cost(const va_patch_t *p)
{
    float c = 0.0f;
    for (int i = 0; i < 4; i++) {
        const int16_t *q = p->p[i];
        if (!q[VP_INCL]) continue;
        c += 1.75f;
        if (q[VP_OSC_KIND] == 1) c += p->c[i < 2 ? VC_PAIR12 : VC_PAIR34] ? 9.71f : 1.4f;   /* (paired: its slower loop) */
        if (q[VP_FMODE] == 0 && q[VP_POLES] == 4) c += 0.28f;
        if (q[VP_EQ_SW]) c += 0.89f;
        if (q[VP_OSC_KIND] == 0 && q[VP_VA_FORM] <= 1 && (q[VP_PW] != 64 || q[VP_PWM_DEPTH])) c += 1.7f;
        if ((i == 0 || i == 2) && (p->c[i ? VC_PAIR34 : VC_PAIR12] == 3 || p->c[i ? VC_PAIR34 : VC_PAIR12] == 4)) c += 2.89f;
        for (int m = 0; m < 4; m++)
            for (int k = 0; k < 4; k++)
                if (q[VP_MX1_SRC + m * VP_MX_STRIDE] && q[VP_MX1_DST1 + m * VP_MX_STRIDE + k] && q[VP_MX1_SENS1 + m * VP_MX_STRIDE + k]) c += 0.45f;
        for (int n = 0; n < 2; n++) {
            const int16_t *l = &q[VP_LFO1_FORM + n * VP_LFO2_OFS];
            if (l[VP_LFO1_PIT - VP_LFO1_FORM] || l[VP_LFO1_FLT - VP_LFO1_FORM] || l[VP_LFO1_AMP - VP_LFO1_FORM] || l[VP_LFO1_PAN - VP_LFO1_FORM]) c += 0.97f;
        }
    }
    uint32_t uni = p->c[VC_UNISON_SW] ? (uint32_t)clampi(p->c[VC_UNISON_SIZE], 2, VA_MAX_UNISON) : 1u;
    return (c * (float)uni + 1.05f) * 1.5f / 100.0f;
}
static float porta_k(const va_patch_t *p)       /* the glide's factor per CHUNK: an RC at PORTA_TIME (unmeasured) */
{
    if (!p->c[VC_PORTA_SW]) return 0.0f;
    float s = va_unit_env_s(2, p->c[VC_PORTA_TIME]) / 4.6f;
    if (s <= 0.0f) return 0.0f;
    float x = -(float)CHUNK / (s * 44100.0f);   /* exp(x), x <= 0: (1 + x/16)^16 is near enough for a glide */
    float e = 1.0f + x / 16.0f;
    if (e <= 0.0f) return 0.0f;
    e *= e; e *= e; e *= e; e *= e;
    return e;
}

/* ---- render (audio interrupt) ------------------------------------------------------------------------------ */
static uint32_t mono_part(uint32_t k)           /* part k's patch is mono (parts 2..4: once one is loaded) */
{
    return k < NPARTS && (!k || ploaded[k] >= 0) && PP[k]->c[VC_MONO];
}
static void stop_all(void)
{
    for (uint32_t v = 0; v < VMAX; v++) { slot[v] = 0; vfade[v] = vpend[v] = 0; }
    for (uint32_t k = 0; k < NPARTS; k++) { hn[k] = 0; mv[k] = 255; }
}
/* What a voice of this patch costs, as a share of one core's block, and so how many fit: CORE_BUDGET of each core
 * (both when core 1 is lent). The cost is measured as it plays (render() times both lanes: vcost follows a rise
 * at once, a fall slowly); before a patch has played it is model_cost's guess. */
#define CORE_BUDGET 0.60f
#define SHED_AT 0.72f                           /* a core over this 8 blocks running: its oldest voice is shed */
static uint32_t vsplit_patch;                   /* this patch's voices take both cores */
static float vcost = 0.05f, vshare = 0.5f;     /* a voice's cost (both cores); the busier core's share of it */
static uint32_t uni_now = 1;                    /* the unison stacks a voice gets now (the patch's, or capped) */
/* MFX: each part's patch may have one (va_mfx.c). A part with one has its voices rendered into its own bus (a lane
 * each), the lanes' buses added on core 0 after the join, the effect run, the result added to the mix: its time
 * (mfx_ticks) is core 0's, so the voices get that much less of core 0 (mfx_cost: a model of it, measured below) */
static va_mfx_t mfx[NPARTS];
static float PBL[2][NPARTS][256], PBR[2][NPARTS][256];
static uint8_t bus_on[NPARTS];                  /* a part's voices on its own bus: its MFX, or the mix's pan, sends, duck */
static uint8_t mfx_live[NPARTS];                /* this block: the part's voices go to its bus, its effect runs */
static uint16_t mfx_tail[NPARTS];               /* blocks its effect runs on after its last voice */
static uint32_t mfx_ticks;
static float mfx_cost(void)                     /* the effects' share of core 0's block (load_check.py at 360 MHz) */
{
    /* (measured: the type's run and its bus's adds, held chords at 360 MHz, FM1_STRICT; a little over) */
    static const float C[VA_MFX_N] = {0.0f, 0.024f, 0.028f, 0.027f, 0.038f, 0.024f, 0.014f, 0.019f, 0.016f, 0.013f};
    float c = 0.0f;
    for (uint32_t k = 0; k < NPARTS; k++) {
        int t = PP[k]->x[VX_MFX_TYPE];
        if (t > 0 && t < VA_MFX_N && (!k || ploaded[k] >= 0)) c += C[t];
    }
    return c;
}
static uint32_t settle;                         /* blocks before a voice's cost is read again */
static float last_load, load0, load1;           /* the busier lane's share of the last block; each lane's */
static volatile uint32_t n_guard, n_steal;      /* new notes the load guard sent to a sounding voice; voices taken */
static uint32_t limit(void)
{
    /* (a mono part takes one voice of these; it no longer makes every part mono) */
    /* a voice's cost on the busier core: a voice on both cores, its share there (a 3-partial voice splits 2 + 1); one
     * on one core, half (the voices take the cores in turn) */
    float per = (vcost > 0.001f ? vcost : 0.001f) * (!c1_ok ? 1.0f : vsplit_patch ? vshare : 0.5f);
    float fx = mfx_cost();                      /* (MFX: core 0's, after the voices) */
    float n = (CORE_BUDGET - fx) / per;
    if (c1_ok && vsplit_patch && vshare > 0.6f) n *= 0.88f;   /* (a 2 + 1 split: its burst on the busier core, kept) */
    uint32_t k = n > 0.0f ? (uint32_t)n : 0u, room = per_voice ? PMAX / per_voice : 1u;
    if (c1_ok && !vsplit_patch)                 /* (a core holds whole voices; core 0 less the effects') */
        k = (uint32_t)(va_max(CORE_BUDGET - fx, 0.0f) / (2.0f * per)) + (uint32_t)(CORE_BUDGET / (2.0f * per));
    /* two voices at least while two fit under the shedding line (a voice on one core each, or both halves of two
     * on both): a heavy patch (a 4-partial voice is ~30 % of each core at 360 MHz) plays chords of two, not one */
    if (k < 2u && c1_ok && 2.0f * per <= SHED_AT - 0.05f) k = 2u;
    if (k > room) k = room;
    return k < 1u ? 1u : k > VMAX ? VMAX : k;
}
/* a voice's start in two: start_voice() takes the voice (what the allocation reads), voice_prep() makes it (its
 * partials, the note), some 2 % of a block each. That is the voice's lane's work, on either core, before it renders:
 * eight notes struck at once cost a sixth of a block on core 0 before core 1 had anything to do. A voice that renders on
 * both lanes (or a patch not seen yet) is made at once. ready(v): before anything reads a voice's state */
enum { V_MADE, V_NEW };
static uint8_t vnew[VMAX], vwhole[VMAX], vref[VMAX], pboth[NPARTS];   /* vref: its patch changed: read again;
                                                 * pboth: the part's voices are on one lane (1), on both (2), unknown (0) */
static int32_t vfrom[VMAX];                     /* the note it glides from, -1 none */
static uint32_t vclk[VMAX], vcst[VMAX], pcst[NPARTS], prep_cst;   /* ticks: a voice's last block, a part's voices', a start */
/* what a slot's partials were last made of (its part and that part's patch as it was): a note there again keeps them */
static uint32_t vmade[VMAX], pgen[NPARTS] = {1, 1, 1, 1};
static uint32_t made_key(uint32_t k) { return pgen[k] << 2 | k; }
static void remake(void) { for (uint32_t k = 0; k < NPARTS; k++) { pgen[k]++; pboth[k] = 0; } }
static uint8_t vlike[VMAX];                     /* share(): 1 + the slot whose partials a new voice copies (0: none) */
static void voice_prep(uint32_t v)
{
    uint32_t k = vpart[v];
    if (vlike[v]) {                             /* (what a sounding voice moves is set back in the copy: va_voice_again) */
        __builtin_memcpy(&part[v * per_voice], &part[(vlike[v] - 1u) * per_voice], per_voice * sizeof part[0]);
        vmade[v] = made_key(k);
        vlike[v] = 0;
    }
    vnew[v] = V_MADE;
    vref[v] = 0;
    va_voice_again(&voice[v], PP[k], &pctl[k], &part[v * per_voice], vmade[v] == made_key(k));
    vmade[v] = made_key(k);
    if (!rng[v][0]) { rng[v][0] = 0x2545F491u + v * 0x6C078965u; rng[v][1] = 0x9E3779B9u + v * 0x5D588B65u; }
    va_voice_set_rng(&voice[v], &rng[v][0]);
#if VARIA_DRUMS
    voice[v].width = (float)mix.width[k] * (1.0f / 127.0f);   /* (MIX's WIDTH; from the next note on) */
#else
    voice[v].width = 0.7f;
#endif
    voice[v].spread = !PP[k]->c[VC_MONO];
    va_voice_note_on(&voice[v], (int)vnote[v], (int)vpvel[v], vclk[v]);   /* (free LFOs run on from the arp's / clock's start) */
    voice[v].glide = glide_kp[k] > 0.0f && vfrom[v] >= 0 ? (float)(vfrom[v] - (int32_t)vnote[v]) : 0.0f;
    voice[v].tone_level *= plv[k];
}
static inline void ready(uint32_t v) { if (vnew[v]) voice_prep(v); }
static void reread(uint32_t v)                  /* a sounding voice's patch changed */
{
    vref[v] = 0;
    va_voice_refresh(slot[v]);
    slot[v]->tone_level *= plv[vpart[v]];
}
static void start_voice(uint32_t v, uint32_t note, uint32_t vel)
{
    vpart[v] = (uint8_t)cpart;
    vnote[v] = (uint8_t)note;
    vpvel[v] = (uint8_t)vel;
    vclk[v] = song;
    vfrom[v] = last_note[cpart];
    vsplit[v] = 0;
    vcst[v] = 0;
    vnew[v] = V_NEW;
    if (pboth[cpart] != 1u) {
        voice_prep(v);
        vsplit[v] = (uint8_t)(va_voice_lanes(&voice[v]) == 2);
        pboth[cpart] = vsplit[v] ? 2u : 1u;
        if (vsplit[v]) {                        /* (both lanes: lane 1's units, the 3-4 pairs or the odd stacks, draw */
            va_voice_t *vo = &voice[v];         /* from its own stream) */
            for (int u = 0; u < vo->s.n; u++)
                for (int i = 0; i < 4; i++) {
                    va_partial_t *pt = vo->s.pt[u][i];
                    if (pt && va_partial_lane(vo, u, i, 2) == 1) pt->rng = pt->osc.rng = pt->lfo1.rng = pt->lfo2.rng = pt->drift.rng = &rng[v][1];
                }
        }
    }
    vsplit_patch = vsplit[v];
    slot[v] = &voice[v];
    vlast = v;
    vheld[v] = 1;
    vage[v] = ++ages;
    last_note[cpart] = (int32_t)note;
}
/* a sounding voice taken for a new note: not cut (a click: its waveform where it stood), faded out over this block,
 * the new note starting at the next (5.8 ms later) */
static void steal(uint32_t v, uint32_t note, uint32_t vel)
{
    if (vnew[v] && !vfade[v]) {                 /* started in this very block, not heard yet: the new note in its place */
        vstart[v] = voff[v] = 0;
        start_voice(v, note, vel);
        return;
    }
#ifdef VARIA_CUT                                /* (a test build: cut as before, to measure the difference) */
    start_voice(v, note, vel);
    return;
#endif
    vfade[v] = 1; vpend[v] = 1; vpnote[v] = (uint8_t)note; vpvel[v] = (uint8_t)vel; vppart[v] = (uint8_t)cpart;
    vnote[v] = (uint8_t)note; vheld[v] = 1; vage[v] = ++ages; vlast = v;
}
static uint32_t note_start(uint32_t note, uint32_t vel)   /* a voice for this note (of cpart): the one it plays in */
{
    uint32_t v, pick = VMAX, oldest = ~0u, lim = limit(), on = 0;
    for (v = 0; v < VMAX; v++) if (slot[v]) on++;
    /* the last block's load: no voice more (a new key takes the oldest) when even the lighter core, where the new
     * voice goes, would pass the shedding line with it (a voice on both cores: half on each), whatever the estimate
     * said. (It was the busier core against the whole budget: a voice of 30 % made every patch that heavy mono.) */
    if (on && lim > on) {
        uint32_t split = 0;
        for (v = 0; v < VMAX; v++) split |= slot[v] && vsplit[v];
        float lighter = c1_ok ? (load0 < load1 ? load0 : load1) : load0;
        if (lighter + (split ? 0.5f : 1.0f) * vcost > SHED_AT - 0.05f) { lim = on; n_guard++; }
    }
    for (v = 0; v < VMAX && v * per_voice + per_voice <= PMAX; v++) {
        if (vfade[v]) continue;                 /* (one being faded is taken already) */
        if (slot[v] && vnote[v] == note && vheld[v] && vpart[v] == cpart) { pick = v; break; }
        if (!slot[v] && on < lim && (pick == VMAX || (!slot[pick] && vmade[pick] != made_key(cpart) && vmade[v] == made_key(cpart)))) pick = v;
    }                                           /* (a free one: the first that played this part's patch, else the first) */
    for (v = 0; pick == VMAX && v < VMAX; v++)  /* a tail on its way out already, no note waiting for it: its place */
        if (slot[v] && vfade[v] && !vpend[v]) { steal(v, note, vel); return v; }
    if (pick == VMAX) {                         /* this part's own oldest tail, when it has two: made for this patch */
        uint32_t tails = 0;
        for (v = 0; v < VMAX; v++)
            if (slot[v] && !vfade[v] && !vheld[v] && vmade[v] == made_key(cpart)) { tails++; if (vage[v] < oldest) { oldest = vage[v]; pick = v; } }
        if (tails < 2u) { pick = VMAX; oldest = ~0u; }
    }
    if (pick == VMAX)                           /* the oldest released voice (a tail); none: the oldest held */
        for (uint32_t held = 0; held < 2 && pick == VMAX; held++)
            for (v = 0; v < VMAX; v++)
                if (slot[v] && !vfade[v] && vheld[v] == held && vage[v] < oldest) { oldest = vage[v]; pick = v; }
    if (pick == VMAX) return VMAX;
    if (slot[pick]) { steal(pick, note, vel); n_steal++; } else start_voice(pick, note, vel);
    return pick;
}
static void mono_to(uint32_t note, uint32_t vel)  /* a mono part's voice (cpart's) to this note: legato glides, else a
                                                 * new note in it; none (or another part's now): one as any note gets */
{
    uint32_t k = cpart, v = mv[k];
    if (v < VMAX && (slot[v] || vpend[v]) && (vpend[v] ? vppart[v] : vpart[v]) == k) {
        if (slot[v] && !vfade[v] && vheld[v] && PP[k]->c[VC_LEGATO]) {
            ready(v);
            voice[v].glide += (float)((int32_t)vnote[v] - (int32_t)note);
            if (glide_kp[k] <= 0.0f) voice[v].glide = 0.0f;
            voice[v].note = (int)note;
            va_voice_image(&voice[v]);          /* (its place and width: the new note's, over some ms) */
            vnote[v] = (uint8_t)note;
            last_note[k] = (int32_t)note;
            return;
        }
        if (slot[v] && !vfade[v]) { steal(v, note, vel); return; }
        if (vfade[v]) { vpend[v] = 1; vpnote[v] = (uint8_t)note; vpvel[v] = (uint8_t)vel; vnote[v] = (uint8_t)note; vheld[v] = 1; vppart[v] = (uint8_t)k; return; }
    }
    mv[k] = (uint8_t)note_start(note, vel);
}
static void note_on(uint32_t note, uint32_t vel)
{
#if VF_BARS
    if (note != bar_note) { bar_note = (uint8_t)note; note_gen++; }
#endif
    if (mono_part(cpart)) {
        uint32_t i, j = 0, k = cpart;
        for (i = 0; i < hn[k]; i++) if (hstack[k][i] != note) hstack[k][j++] = hstack[k][i];
        hn[k] = (uint8_t)j;
        if (hn[k] < 16u) hstack[k][hn[k]++] = (uint8_t)note;
        mono_to(note, vel);
        return;
    }
    note_start(note, vel);
}
static void note_off(uint32_t note)
{
    if (mono_part(cpart)) {
        uint32_t i, j = 0, k = cpart, v = mv[k], was_top = hn[k] && hstack[k][hn[k] - 1u] == note;
        for (i = 0; i < hn[k]; i++) if (hstack[k][i] != note) hstack[k][j++] = hstack[k][i];
        hn[k] = (uint8_t)j;
        if (was_top && hn[k] && v < VMAX && slot[v] && vheld[v] && vpart[v] == k) { mono_to(hstack[k][hn[k] - 1u], 100); return; }
        if (hn[k]) return;
    }
    for (uint32_t v = 0; v < VMAX; v++)
        if (slot[v] && vheld[v] && vnote[v] == note && (vpend[v] ? vppart[v] : vpart[v]) == cpart) {
            if (vpend[v]) vpend[v] = 0;         /* (not started yet: it does not; the old one fades out) */
            else { ready(v); va_voice_note_off(slot[v], (int)ppedal[cpart]); }
            vheld[v] = 0;
        }
}
static uint32_t starts;                         /* voices started in this block */
/* a MIDI clock's tempo, for what is in time (the delay, the duck, the synced LFOs): the clocks come a block apart
 * (5.8 ms), so over a window that grows to 8..16 beats, moved only when it is off by more than that can explain, by
 * half a BPM; a new tempo (the last beat 5 % off) starts it again. 0: none yet, or none for 0.3 s (clk_quiet: blocks) */
static float clk_bpm;
static volatile uint32_t clk_quiet = 255u;
static void clk_tempo(void)                     /* (at every F8) */
{
    static uint32_t n, t0, tb, tm;              /* clocks since t0 (24 MHz); the last beat's place; clock 192's */
    uint32_t t = H->ticks();
    if (clk_quiet > 50u) { n = 0; clk_bpm = 0.0f; t0 = tb = t; }
    clk_quiet = 0;
    if (!n++) return;                           /* (the first: where it starts) */
    if ((n - 1u) % 24u) return;
    float k = (float)(n - 1u) * (60.0f * 24000000.0f / 24.0f), e = k / (float)(t - t0), b = 60.0f * 24000000.0f / (float)(t - tb);
    float d = b / e;
    if (d > 1.05f || d < 0.95f) { t0 = tb; n = 25u; e = b; clk_bpm = 0.0f; }
    tb = t;
    float off = e - clk_bpm, may = 0.26f + e * e * 0.0058f * 24.0f / (60.0f * (float)(n - 1u));
    if (clk_bpm == 0.0f || off > may || off < -may) clk_bpm = (float)(int32_t)(va_clamp(e, 20.0f, 400.0f) * 2.0f + 0.5f) * 0.5f;
    if (n - 1u == 192u) tm = t;
    if (n - 1u == 384u) { t0 = tm; tm = t; n = 193u; }
}
static float play_bpm(void)
{
    if (clk_quiet <= 50u && clk_bpm > 0.0f) return clk_bpm;
    return (float)(TRACK(tr_run && tr_song.bpm >= 40u ? tr_song.bpm :) (uint32_t)settings.tempo);
}
#if VARIA_TRACKER
/* (render) CC 74: part k's cutoffs (every partial taking part) at their patch's + (v - 64) x 8, as K5 moves them; the
 * sounding voices take it at once. CC 7: its level, as MULTI's LEVELS (kept with the settings) */
static void cut_apply(uint32_t k, uint32_t v)
{
    int32_t off = ((int32_t)v - 64) * 8;
    cut_cc[k] = (uint8_t)v;
    for (uint32_t i = 0; i < 4u; i++)
        if (PP[k]->p[i][VP_INCL]) PP[k]->p[i][VP_CUTOFF] = (int16_t)clampi(cbase[k][i] + off, 0, 1023);
    for (uint32_t w = 0; w < VMAX; w++)
        if (slot[w] && !vnew[w] && vpart[w] == k) va_voice_recut(slot[w]);   /* (its cutoffs alone: a song moves them
                                                 * with every stroke, just as the next chord starts) */
}
/* (render) the mix's CCs: CC 10 the part's pan, 91 its reverb send, 94 its delay send, 95 its duck; on any part CC 85
 * the delay's time (0..127 over its notes), 86 its feedback, 87 the reverb's size; CC 91 on the drums the kit's reverb
 * send (k = NPARTS). Kept with the settings as a level is (the main loop: mix_req) */
static volatile uint32_t mix_req;
static void mix_keep(void) { if (!mix_kept) { mix_was = mix; mix_kept = 1; } }
static void mix_back(void) { if (mix_kept) { mix = mix_was; mix_kept = 0; mix_gen++; } }
/* the drums' CCs, a song's own kit: CC 14 the instrument (0..15, the pads' order) the next ones set, CC 20..28 its
 * TYPE .. PAN (VD_TYPE ..), CC 29 the kit's CHARACTER, 30 its LEVEL. Applied by the main loop after a program change
 * of the same row (the kit it loads first), into the kit the song's stop gives back */
#define DCC_P 20u
static uint8_t d_csel;
static volatile uint8_t dov[VD_N][VD_NP + 2u], dov_new[VD_N][VD_NP + 2u], dov_req;   /* (the value; 1: to do. The main
                                                 * loop clears that first, then reads: one that comes between is done) */
static uint32_t cc_song;                        /* this CC is the song's (tk_fx), not the user's */
static int mix_put(mix_t *m, uint32_t k, uint32_t a, uint32_t b)
{
    if (k >= NPARTS) { m->rdrum = (uint8_t)b; return 1; }
    switch (a) {
    case 10: m->pan[k] = (int8_t)((int32_t)b - 64); return 1;
    case 91: m->rsend[k] = (uint8_t)b; return 1;
    case 93: m->width[k] = (uint8_t)b; return 1;
    case 94: m->dsend[k] = (uint8_t)b; return 1;
    case 95: m->duck[k] = (uint8_t)b; return 1;
    case 85: m->dtime = (uint8_t)(b * VS_NDIV / 128u); return 1;
    case 86: m->dfb = (uint8_t)b; return 1;
    case 87: m->rsize = (uint8_t)b; return 1;
    default: return 0;
    }
}
static void mix_cc(uint32_t k, uint32_t a, uint32_t b)
{
    if (b > 127u) b = 127u;
    if (k >= NPARTS) {
        if (a == 14u) { d_csel = (uint8_t)(b & 15u); return; }
        if (a >= DCC_P && a < DCC_P + VD_NP + 2u) { dov[d_csel][a - DCC_P] = (uint8_t)b; dov_new[d_csel][a - DCC_P] = 1; dov_req = 1; return; }
        if (a != 91u) return;
    }
    if (!mix_put(&mix, k, a, b)) return;
    if (mix_kept && !cc_song) mix_put(&mix_was, k, a, b);   /* (the user's hand while a song plays: it stays) */
    mix_gen++;
    mix_req = 1;
}
static void cc_part(uint32_t k, uint32_t a, uint32_t b)   /* (render) a CC to part k: E_CC's, and the tracker's */
{
    va_ctl_midi(&pctl[k], 0xB0u, a, b);
    if (a == 64u) {
        ppedal[k] = b >= 64u;
        if (!ppedal[k]) for (uint32_t v = 0; v < VMAX; v++) if (slot[v] && vpart[v] == k) { ready(v); va_voice_pedal_up(slot[v]); }
    }
    if (a == 123u || a == 120u) {
        for (uint32_t v = 0; v < VMAX; v++)
            if (slot[v] && vheld[v] && vpart[v] == k) { ready(v); va_voice_note_off(slot[v], 0); vheld[v] = 0; }
        hn[k] = 0;
    }
    if (k < NPARTS && a == 74u && b != cut_cc[k]) cut_apply(k, b);
    if (k < NPARTS && a == 7u) lvl_req[k] = (uint8_t)(b + 1u);   /* (the main loop: after a song's start is noted) */
    if (k < NPARTS) mix_cc(k, a, b);
}
/* a part's notes that came while its patch changed (a program change in the song: the main loop loads the patch a
 * few frames later): held back, and started with the new patch when it is in (tk_flush), not with the old one */
#define TK_HOLD 6u
static uint8_t tk_hn[NPARTS], tk_hk[NPARTS][TK_HOLD][2];
static void tk_flush(void)                      /* (render, a block's start) the held notes of a part loaded now */
{
    for (uint32_t tr = 0; tr < NPARTS; tr++) {
        if (!tk_hn[tr] || pblock[tr]) continue;
        cpart = tr;
        for (uint32_t i = 0; i < tk_hn[tr]; i++) { note_on(tk_hk[tr][i][0], tk_hk[tr][i][1]); starts++; }
        tk_hn[tr] = 0;
    }
}
/* (render) the tracker's rows: notes start where the row falls in the block (as the arp's), let go there too */
static void tk_note(uint32_t tr, uint32_t note, uint32_t vel)
{
    if (tr >= NPARTS) {                         /* the drums: hits, at their place */
        int s = vd_sound(note, dcfg.map);
        if (vel && s >= 0) { vd_trigger_at(&dkit, s, vel, tk_off); d_lit |= 1u << s; if (s == VD_KICK) duck_hit(tk_off); }
        return;
    }
    cpart = tr;
    if (pblock[tr]) {                           /* (its patch changing: held back; one let go before it starts: gone) */
        uint32_t i, n = tk_hn[tr];
        for (i = 0; i < n && tk_hk[tr][i][0] != note; i++) ;
        if (i < n) { tk_hk[tr][i][0] = tk_hk[tr][n - 1u][0]; tk_hk[tr][i][1] = tk_hk[tr][n - 1u][1]; tk_hn[tr] = (uint8_t)--n; }
        if (vel && n < TK_HOLD) { tk_hk[tr][n][0] = (uint8_t)note; tk_hk[tr][n][1] = (uint8_t)vel; tk_hn[tr] = (uint8_t)(n + 1u); }
        if (vel) return;
    }
    if (vel) {
        uint32_t was = ages;
        note_on(note, vel);
        starts++;
        if (ages != was && tk_off && !vfade[vlast]) vstart[vlast] = (uint16_t)tk_off;
        return;
    }
    if (mono_part(tr)) { note_off(note); return; }
    for (uint32_t v = 0; v < VMAX; v++)
        if (slot[v] && vheld[v] && vnote[v] == note && (vpend[v] ? vppart[v] : vpart[v]) == tr) {
            vheld[v] = 0;
            if (vpend[v]) { vpend[v] = 0; continue; }
            if (vsplit[v] || !tk_off) { ready(v); va_voice_note_off(slot[v], (int)ppedal[tr]); }
            else voff[v] = (uint16_t)((tk_off > vstart[v] ? tk_off : vstart[v]) + 1u);
        }
}
static void tk_fx(uint32_t tr, uint32_t c, uint32_t v)
{
    mix_keep();                                 /* (by MIDI clock a song's first row comes before render()) */
    if (c == TR_PC) {
        /* the part's notes from here held back until its new patch is in (the main loop clears pblock): none of them
         * with the old sound. (Not when the patch is the one it has: nothing would clear it.) */
        if (tr < NPARTS) {
            int32_t idx = clampi((int32_t)v, 0, (int32_t)n_patches() - 1);
            if (idx != (tr ? ploaded[tr] : sel)) pblock[tr] = 1;
        }
        pc_req[tr < NPARTS ? tr : NPARTS] = (uint16_t)(v + 1u);
        return;
    }
    cc_song = 1;
    if (tr < NPARTS) cc_part(tr, c, v);
    else mix_cc(NPARTS, c, v);                  /* (the drums: CC 91 the kit's reverb send) */
    cc_song = 0;
}
#endif

/* ---- the arpeggiator: in render(), its notes at their sample in the block (a voice rendered from there: no
 * 5.8 ms grid), through the voices as keys are. Its clock: GLO's tempo, or MIDI clock while one comes (24 a beat;
 * Start restarts the pattern and the free LFOs with it) --------------------------------------------------------- */
enum { A_UP, A_DOWN, A_UPDN, A_UPDN2, A_RAND, A_PLAYED, A_CHORD };
static const uint8_t TPS[6] = {24, 12, 8, 6, 4, 3};   /* MIDI clocks a step: 1/4 1/8 1/8T 1/16 1/16T 1/32 */
static uint8_t ah[16], av[16], asnd[16];
static volatile uint8_t an, ai_pub;             /* held (as played), their velocities; the notes sounding */
static uint8_t aphys, asn;
static uint32_t ai;                             /* the step */
static float anext, tick_iv = 919.0f;           /* samples to the next step (own clock); a MIDI clock's interval */
static int32_t agate = -1, edue = -1;           /* samples to the sounding step's end; to a MIDI clock's step */
static uint32_t ext_tick, ext_run, ext_seen = 1u << 31, ext_t;   /* ext_t: the last clock's 24 MHz ticks */
static volatile uint32_t arp_reset, arp_gen;
static int ext_on(void) { return ext_run && song - ext_seen < 22050u; }
static void arp_sorted(uint8_t *o, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        uint8_t x = ah[i];
        uint32_t j = i;
        while (j && o[j - 1u] > x) { o[j] = o[j - 1u]; j--; }
        o[j] = x;
    }
}
/* step k's note of n held, `oct` octaves (o: sorted, or as played): o's index | the octave << 8 */
static uint32_t arp_note(uint32_t k, const uint8_t *o, uint32_t n, uint32_t mode, uint32_t oct, uint32_t r)
{
    uint32_t N = n * oct, P;
    switch (mode) {
    case A_DOWN: k = N - 1u - k % N; break;
    case A_UPDN: P = N > 1u ? 2u * N - 2u : 1u; k %= P; if (k >= N) k = P - k; break;
    case A_UPDN2: P = 2u * N; k %= P; if (k >= N) k = P - 1u - k; break;
    case A_RAND: k = r % N; break;
    default: k %= N;
    }
    return k % n | (k / n) << 8;
}
static void arp_off(int32_t t)                  /* the arp's sounding notes let go at sample t of the block */
{
#ifdef ARP_QUANT                                /* (a test build: on the 256-frame grid, to measure the difference) */
    t = 0;
#endif
    for (uint32_t k = 0; k < asn; k++) {
        if (mono_part(0)) { note_off(asnd[k]); continue; }
        for (uint32_t v = 0; v < VMAX; v++)
            if (slot[v] && vheld[v] && vnote[v] == asnd[k] && !vpart[v]) {
                vheld[v] = 0;
                if (vpend[v]) { vpend[v] = 0; continue; }
                if (vsplit[v] || t <= 0) { ready(v); va_voice_note_off(slot[v], (int)ppedal[0]); }   /* (on both lanes: now) */
                else voff[v] = (uint16_t)((t > vstart[v] ? t : vstart[v]) + 1);
            }
    }
    asn = 0;
    agate = -1;
}
static float arp_len(uint32_t k)                /* step k's length in samples: the rate at the tempo, swung */
{
    float L = (float)TPS[arp.rate] * (ext_on() ? tick_iv : 110250.0f / (float)settings.tempo);
    float sw = (float)arp.swing * 0.02f;
    return k & 1u ? L * (2.0f - sw) : L * sw;
}
static void arp_step(int32_t t)
{
#ifdef ARP_QUANT
    int32_t t_exact = t;
    t = 0;
#define T_EXACT t_exact
#else
#define T_EXACT t
#endif
    static uint8_t o[16];
    uint32_t n = an;
    if (arp.mode == A_PLAYED) __builtin_memcpy(o, ah, n); else arp_sorted(o, n);
    uint32_t r = H->rand(), cnt = arp.mode == A_CHORD ? n : 1u;
    float L = arp_len(ai);
    for (uint32_t c = 0; c < cnt; c++) {
        uint32_t q = arp.mode == A_CHORD ? c | (ai % arp.oct) << 8 : arp_note(ai, o, n, arp.mode, arp.oct, r);
        uint32_t nt = o[q & 255u] + 12u * (q >> 8), vel = 100;
        if (nt > 127u) continue;
        if (arp.vel == 0) for (uint32_t i = 0; i < n; i++) if (ah[i] == o[q & 255u]) vel = av[i];   /* as played */
        if (arp.vel == 2) vel = ai % 4u == 0u ? 127u : 80u;                                          /* accents */
        uint32_t was = ages;
        note_on(nt, vel);
        if (ages != was && t > 0 && !vfade[vlast]) vstart[vlast] = (uint16_t)t;   /* (a taken voice: the next block) */
        asnd[asn++] = (uint8_t)nt;
    }
    int32_t g = (int32_t)(L * (float)arp.gate * 0.01f);
    agate = T_EXACT + (g < 64 ? 64 : g);
    if (!ext_on()) anext += L;
    ai++;
    ai_pub = (uint8_t)ai;
    arp_gen++;
}
static void arp_key(uint32_t note, uint32_t vel)   /* a key while the arp is on: into the held notes, or out */
{
    uint32_t i, j;
    if (vel) {
        if (arp.hold && !aphys) an = 0;         /* (HOLD: a new chord after all keys were up replaces the last) */
        aphys++;
        for (i = 0; i < an; i++) if (ah[i] == note) return;
        if (an < 16u) {
            if (!an) { ai = 0; anext = 0.0f; if (!ext_on()) song = 0; }   /* the first: at once */
            ah[an] = (uint8_t)note; av[an] = (uint8_t)vel; an++;
        }
    } else {
        if (aphys) aphys--;
        if (arp.hold) return;
        for (i = j = 0; i < an; i++) if (ah[i] != note) { ah[j] = ah[i]; av[j] = av[i]; j++; }
        an = (uint8_t)j;
        if (!an) arp_off(0);
    }
    arp_gen++;
}
static void arp_block(uint32_t n)
{
    cpart = 0;
    if (arp_reset) { arp_reset = 0; arp_off(0); an = 0; aphys = 0; ai = 0; arp_gen++; }
    for (uint32_t guard = 0; arp.on && guard < 8u; guard++) {
        int32_t toff = asn ? agate : -1, ton = an ? (ext_on() ? edue : (int32_t)anext) : -1;
        int off = toff >= 0 && toff < (int32_t)n, on = ton >= 0 && ton < (int32_t)n;
        if (!off && !on) break;
        if (off && (!on || toff <= ton)) { arp_off(toff); continue; }
        if (asn) arp_off(ton);                  /* (gate 100 %: the last note ends as this one starts) */
        if (ext_on()) edue = -1;
        arp_step(ton);
    }
    if (agate >= 0) agate -= (int32_t)n;
    if (!ext_on()) { anext -= (float)n; if (anext < 0.0f && !an) anext = 0.0f; }
    if (edue >= 0) edue -= (int32_t)n;
    song += n;
}
static void midi_rt(uint32_t st)                /* (HB_F_MIDI_RT: in the audio interrupt, before render()) */
{
    if (st == 0xF8u) {
        clk_tempo();
        uint32_t t = H->ticks();                /* (the interval in samples, from the 24 MHz counter) */
        if (ext_run && song - ext_seen < 22050u) tick_iv += ((float)(t - ext_t) * (44100.0f / 24000000.0f) - tick_iv) * 0.25f;
        ext_t = t;
        ext_seen = song;
        if (ext_run && ext_tick++ % TPS[arp.rate] == 0u)
            edue = ai & 1u ? (int32_t)((float)(arp.swing - 50) * 0.02f * (float)TPS[arp.rate] * tick_iv) : 0;
    } else if (st == 0xFAu) {                   /* Start: the pattern and the free LFOs from their beginning */
        ext_run = 1; ext_tick = 0; ai = 0; song = 0; ext_seen = 0; edue = -1;
    } else if (st == 0xFBu) ext_run = 1;
    else if (st == 0xFCu) { ext_run = 0; arp_off(0); }
}

/* the voices have stopped (another patch, another room): the notes that wait are gone, but not the pedal, the bend and
 * the other CCs. A pedal up thrown away here left every later note hanging */
static void events_drop(void)
{
    for (; ev_r != ev_w; ev_r++) {
        ev_t e = evq[ev_r & 63u];
        uint32_t k = e.c & 15u;
        if (e.kind == E_CC) {
            TRACK(if (k < NPARTS) cc_part(k, e.a, e.b); else mix_cc(NPARTS, e.a, e.b); continue;)
            va_ctl_midi(&pctl[k], 0xB0u, e.a, e.b);
            if (e.a == 64u) ppedal[k] = e.b >= 64u;
        } else if (e.kind == E_BEND) va_ctl_midi(&pctl[k], 0xE0u, e.a, e.b);
        else if (e.kind == E_AFT) va_ctl_midi(&pctl[k], 0xD0u, e.a, 0);
    }
}
static void events(void)
{
    starts = 0;
    while (ev_r != ev_w) {
        ev_t e = evq[ev_r & 63u];
        cpart = e.c & 15u;
        if (!cpart && !(e.c & P_DIRECT) && arp.on && (e.kind == E_ON || e.kind == E_OFF)) { ev_r++; arp_key(e.a, e.kind == E_ON ? e.b : 0u); continue; }
        if (e.kind == E_ON && pblock[cpart]) { ev_r++; continue; }   /* (its patch being changed) */
        if (e.kind == E_ON && starts >= 2u) break;   /* two new voices a block: a chord's starts spread (<= 6 ms) */
        ev_r++;
        if (e.kind == E_ON && !mono_part(cpart)) {
            /* more keys waiting than the patch has voices: the ones that would be stolen before they sound do not
             * start at all (a block of twelve keys on a one-voice patch: one start, not twelve) */
            uint32_t later = 0, lim = limit();
            for (uint32_t k = ev_r; k != ev_w; k++) later += evq[k & 63u].kind == E_ON;
            if (later >= lim) continue;
        }
        switch (e.kind) {
        case E_ON: note_on(e.a, e.b); starts++; break;
        case E_OFF: note_off(e.a); break;
        case E_CC:
            TRACK(if (cpart < NPARTS) cc_part(cpart, e.a, e.b); else mix_cc(NPARTS, e.a, e.b); break;)
            va_ctl_midi(&pctl[cpart], 0xB0u, e.a, e.b);
            if (e.a == 64u) {
                ppedal[cpart] = e.b >= 64u;
                if (!ppedal[cpart]) for (uint32_t v = 0; v < VMAX; v++) if (slot[v] && vpart[v] == cpart) { ready(v); va_voice_pedal_up(slot[v]); }
            }
            if (e.a == 123u || e.a == 120u) {
                for (uint32_t v = 0; v < VMAX; v++)
                    if (slot[v] && vheld[v] && vpart[v] == cpart) { ready(v); va_voice_note_off(slot[v], 0); vheld[v] = 0; }
                hn[cpart] = 0;
            }
            break;
        case E_BEND: va_ctl_midi(&pctl[cpart], 0xE0u, e.a, e.b); break;
        case E_AFT: va_ctl_midi(&pctl[cpart], 0xD0u, e.a, 0); break;
        case E_ALLOFF: stop_all(); break;
        case E_PARTOFF:                         /* a part's voices faded out (its patch is to change) */
            for (uint32_t v = 0; v < VMAX; v++)
                if (slot[v] && !vfade[v] && (e.a == 255u || vpart[v] == e.a)) { vfade[v] = 1; vpend[v] = 0; vheld[v] = 0; }
            break;
        }
    }
}

/* one lane's voices: the unison ones' stacks of this lane (they glide a block at a time: render() steps them before
 * the lanes start), and every other voice of the rest, in CHUNKs while one of them glides (a voice rendered in pieces
 * gives the same bits) */
static uint32_t fade_n, blk_prev;             /* blk_prev: the last block's render, all of it (ticks) */
static void vrender(uint32_t v, uint32_t l, float *L, float *R, uint32_t a, uint32_t k, va_scratch_t *sc)
{
    if (!k) return;
    if (bus_on[vpart[v]]) { L = PBL[l][vpart[v]]; R = PBR[l][vpart[v]]; }   /* (MFX, the mix: its part's bus) */
    float *tl = vfade[v] ? FL[l] : L + a, *tr = vfade[v] ? FR[l] : R + a;
    if (vfade[v]) for (uint32_t i = 0; i < k; i++) tl[i] = tr[i] = 0.0f;
    if (vsplit[v]) va_voice_process_lane(slot[v], tl, tr, (int)k, sc, (int)l, 2);
    else {
        uint32_t t = H->ticks();
        va_voice_process(slot[v], tl, tr, (int)k, sc);
        vcst[v] += H->ticks() - t;
    }
    if (!vfade[v]) return;
    float g = 1.0f - (float)a / (float)fade_n, dg = 1.0f / (float)fade_n;   /* (to 0 at the block's end) */
    for (uint32_t i = 0; i < k; i++) { g -= dg; L[a + i] += tl[i] * g; R[a + i] += tr[i] * g; }
}
static void lane(uint32_t l, float *L, float *R, uint32_t n, va_scratch_t *sc)
{
    uint32_t i, v, glide = 0;
    for (i = 0; i < n; i++) L[i] = R[i] = 0.0f;
    for (v = 0; v < NPARTS; v++) if (bus_on[v]) for (i = 0; i < n; i++) PBL[l][v][i] = PBR[l][v][i] = 0.0f;
    for (v = 0; v < VMAX; v++)
        if (slot[v] && vsplit[v]) vrender(v, l, L, R, vstart[v], n - vstart[v], sc);
    for (v = 0; v < VMAX; v++) {                /* this lane's voices: made, or their patch read again, first */
        if (!slot[v] || vlane[v] != l || vsplit[v]) continue;
        if (vnew[v]) {
            uint32_t t = H->ticks();
            voice_prep(v);
            t = H->ticks() - t;
            prep_cst += ((int32_t)t - (int32_t)prep_cst) / 4;
        } else if (vref[v]) reread(v);
        vcst[v] = 0;
        vwhole[v] = !vstart[v];
        if (slot[v]->glide != 0.0f) glide = 1;
    }
    if (!glide) {
        for (v = 0; v < VMAX; v++) {
            if (!slot[v] || vlane[v] != l || vsplit[v]) continue;
            uint32_t a = vstart[v], o = voff[v] ? voff[v] - 1u : n;   /* (the arp's: from its start, let go at o) */
            if (o > a) vrender(v, l, L, R, a, o - a, sc);
            if (voff[v]) { va_voice_note_off(slot[v], (int)ppedal[vpart[v]]); if (n > o) vrender(v, l, L, R, o, n - o, sc); }
        }
        return;
    }
    for (v = 0; v < VMAX; v++)                  /* (a glide: the arp's let go at the block's start) */
        if (slot[v] && vlane[v] == l && !vsplit[v] && voff[v]) va_voice_note_off(slot[v], (int)ppedal[vpart[v]]);
    for (i = 0; i < n; i += CHUNK) {
        uint32_t k = n - i < CHUNK ? n - i : CHUNK;
        for (v = 0; v < VMAX; v++) {
            va_voice_t *vo = slot[v];
            if (!vo || vlane[v] != l || vsplit[v]) continue;
            if (vo->glide != 0.0f) { vo->glide *= glide_kp[vpart[v]]; if (vo->glide < 0.003f && vo->glide > -0.003f) vo->glide = 0.0f; }
            vrender(v, l, L, R, i, k, sc);
        }
    }
}
static uint32_t c1_n;
#if VARIA_DRUMS
static uint32_t s_lane, sp_last;                /* the lane SPACE renders on; what it took last */
static void space_run(uint32_t n)               /* SPACE on the last block's sends, on either lane */
{
    static float wl[256], wr[256], zs[256];
    uint32_t t = H->ticks(), m = ds_n ? ds_n : n, i;
    for (i = 0; i < m; i++) wl[i] = wr[i] = 0.0f;
    va_space_run(&space, ds_n ? DSB : zs, ds_n ? RSB : zs, wl, wr, (int)m);
    if (w_in - w_out + m > WRING) w_out = w_in + m - WRING;   /* (never: the ring holds two blocks) */
    for (i = 0; i < m; i++) { WRL[(w_in + i) % WRING] = wl[i]; WRR[(w_in + i) % WRING] = wr[i]; }
    w_in += m;
    sp_ticks = H->ticks() - t;
}
#endif
/* the block's work shared out: every voice on one lane by what it took last (a new one: what its part's take, and its
 * start), the kit and SPACE, the longest first, each to the lane with less so far. (It was a count of voices, chosen
 * when they started, with SPACE always on core 0: one core at 115 % of a block, the other at 55.)
 * bias: what core 0 took longer than reckoned, against core 1, in the blocks before (the USB's interrupts and the main
 * loop are its; 10..20 % of a block): it gets that much less */
static int32_t bias, reck0, reck1;
static void share(void)
{
    uint32_t w[VMAX + 2u], id[VMAX + 2u], n = 0, i, j, b0 = bias > 0 ? (uint32_t)bias : 0u, t0 = b0, t1 = 0;
    for (uint32_t v = 0; v < VMAX; v++) {
        if (!slot[v] || vsplit[v]) continue;
        uint32_t k = vpart[v], c = vcst[v];
        if (c && vwhole[v]) pcst[k] += ((int32_t)c - (int32_t)pcst[k]) / 8;
        else c = pcst[k] ? pcst[k] : BLOCK_TICKS / 20u;   /* (new, or started within the last block: that says little) */
        if (vnew[v]) {
            c += prep_cst;
            vlike[v] = 0;                       /* made of another patch: one made of this, not itself about to be
                                                 * made again (maybe on the other core, while this one copies it) */
            if (vmade[v] != made_key(k))
                for (uint32_t o = 0; o < VMAX; o++)
                    if (vmade[o] == made_key(k) && (o + 1u) * per_voice <= PMAX && !vnew[o]) { vlike[v] = (uint8_t)(o + 1u); break; }
        } else if (vref[v]) c += prep_cst / 2u;
        w[n] = c; id[n++] = v;
    }
    DRUMS(if (vd_active(&dkit)) { w[n] = d_last > BLOCK_TICKS / 50u ? d_last : BLOCK_TICKS / 50u; id[n++] = VMAX; })
    DRUMS(if (ds_n || va_space_awake(&space)) { w[n] = sp_last; id[n++] = VMAX + 1u; })
    for (i = 1; i < n; i++) {
        uint32_t a = w[i], b = id[i];
        for (j = i; j && w[j - 1u] < a; j--) { w[j] = w[j - 1u]; id[j] = id[j - 1u]; }
        w[j] = a; id[j] = b;
    }
    for (i = 0; i < n; i++) {
        uint32_t l = c1_ok && t1 < t0;
        if (l) t1 += w[i]; else t0 += w[i];
        if (id[i] < VMAX) vlane[id[i]] = (uint8_t)l;
        DRUMS(else if (id[i] == VMAX) d_lane = l; else s_lane = l;)
    }
    reck0 = (int32_t)(t0 - b0); reck1 = (int32_t)t1;
}
static void c1_job(uint32_t arg)                /* on core 1: lane 1 (no host call but ticks) */
{
    uint32_t t0 = H->ticks();
    (void)arg;
    lane(1, L1, R1, c1_n, &sc1);
    DRUMS(if (d_lane) drums_run(L1, R1, c1_n);)
    DRUMS(if (s_lane) space_run(c1_n);)
    c1_ticks = H->ticks() - t0;
}

/* the way out: as it is up to 0.75, above it bent towards full scale (a tanh from there, no corner), not cut off */
static inline int32_t to_out(float x)
{
    float a = va_abs(x);
    if (a > 0.75f) { a = 0.75f + 0.25f * va_tanh((a - 0.75f) * 4.0f); x = x < 0.0f ? -a : a; }
    return (int32_t)(x * 32767.0f);
}
#if VARIA_DRUMS
static void wet_out(uint32_t n)                 /* SPACE's wet sound (the last block's sends), a block late */
{
    uint32_t m = w_in - w_out;
    if (m > n) m = n;
    for (uint32_t i = 0; i < m; i++) { L0[i] += WRL[(w_out + i) % WRING]; R0[i] += WRR[(w_out + i) % WRING]; }
    w_out += m;
}
#endif
static void render(int32_t *out, uint32_t n)
{
    static uint32_t worst0, worst1, blocks;
    uint32_t t0 = H->ticks(), i, lanes = 1;
    if (n > 256u) n = 256u;
    if (clk_quiet < 255u) clk_quiet++;
    DRUMS(drums_hits();)
    if (state != S_PLAY) {
        if (state == S_STOPPING) { stop_all(); events_drop(); stopped = 1; an = asn = 0; aphys = 0; agate = -1; }
#if VARIA_DRUMS                                 /* DRUMS: the kit plays on while a patch loads */
        duck_n = 0;
        uint32_t kit = (uint32_t)vd_active(&dkit), wet = ds_n || va_space_awake(&space) || w_out != w_in;
        if (kit || wet) {                       /* (and the delay and the reverb ring on, the kit's send into them) */
            for (i = 0; i < n; i++) L0[i] = R0[i] = 0.0f;
            if (ds_n || va_space_awake(&space)) space_run(n);
            ds_n = 0;
            if (kit) drums_run(L0, R0, n);
            if (kit && kit_bus) {
                float rs = (float)mix.rdrum * (1.0f / 127.0f);
                for (i = 0; i < n; i++) { L0[i] += DKL[i]; R0[i] += DKR[i]; DSB[i] = 0.0f; RSB[i] = (DKL[i] + DKR[i]) * 0.5f * rs; }
                ds_n = n;
            }
            wet_out(n);
            for (i = 0; i < n; i++) {
                out[2u * i] += to_out(L0[i]);
                out[2u * i + 1u] += to_out(R0[i]);
            }
        }
#endif
        return;
    }
    events();
    arp_block(n);
#if VARIA_TRACKER
    if (cut_reset) { cut_reset = 0; for (uint32_t k = 0; k < NPARTS; k++) if (cut_cc[k] != 64u) cut_apply(k, 64); }
    tr_begin();                                 /* the tracker's rows due in this block, each at its place */
    if (tr_run) mix_keep(); else mix_back();
    {   /* a song playing: the synced LFOs and effects follow its tempo (stopped: GLO's again) */
        static float t_bpm;
        float want = play_bpm();
        if (want != t_bpm) { t_bpm = want; va_set_tempo(want); remake(); }
    }
    tk_flush();
    for (uint32_t d = 0, k; d < n; d += k) { tk_off = d; k = tr_step(n - d); }
    tk_off = 0;
#endif
    if (edit_gen != edit_seen) {                /* an edit: the sounding voices take it at once */
        edit_seen = edit_gen;
        for (i = 0; i < VMAX; i++) vref[i] = slot[i] != 0;
        remake();                               /* (its voices may split otherwise now, too) */
        for (i = 0; i < VMAX; i++) if (slot[i] && vsplit[i]) reread(i);   /* (on both lanes: before they start) */
    }
    for (i = 0; i < VMAX; i++) {                /* the unison voices' glide: a block's step, before the lanes */
        va_voice_t *vo = slot[i];
        if (!vo || !vsplit[i] || vo->glide == 0.0f) continue;
        for (uint32_t k = 0; k < n; k += CHUNK) vo->glide *= glide_kp[vpart[i]];
        if (vo->glide < 0.003f && vo->glide > -0.003f) vo->glide = 0.0f;
    }
    {   /* MFX: a part's effect runs while it has voices, and its tail after (then its state is cleared); its fields read
         * again when the patch changed them (an edit, a new patch: a new type clears the state) */
        uint8_t has[NPARTS] = {0, 0, 0, 0};
        for (i = 0; i < VMAX; i++) if (slot[i]) has[vpart[i]] = 1;
        for (uint32_t k = 0; k < NPARTS; k++) {
            const int16_t *x = PP[k]->x;
            int t = (!k || ploaded[k] >= 0) && x[VX_MFX_TYPE] > 0 && x[VX_MFX_TYPE] < VA_MFX_N ? x[VX_MFX_TYPE] : 0;
            if (__builtin_memcmp(mfx[k].x, x, sizeof mfx[k].x)) va_mfx_set(&mfx[k], x);
            if (!t) { mfx_live[k] = 0; mfx_tail[k] = 0; continue; }
            if (has[k]) { if (!mfx_live[k] && !mfx_tail[k]) va_mfx_reset(&mfx[k]); mfx_tail[k] = (uint16_t)(va_mfx_tail(t) + 1); }
            else if (mfx_tail[k]) mfx_tail[k]--;
            mfx_live[k] = mfx_tail[k] != 0;
        }
        for (uint32_t k = 0; k < NPARTS; k++)
            bus_on[k] = (uint8_t)(mfx_live[k] DRUMS(|| mix.pan[k] || mix.dsend[k] || mix.rsend[k] || mix.duck[k]));
    }
#if VARIA_DRUMS
    {   /* SPACE: its settings when the mix or the tempo changed; the kit's bus while it sends to the reverb */
        static float s_bpm;
        float bpm = play_bpm();
        if (mix_gen != mix_seen || bpm != s_bpm) {
            mix_seen = mix_gen; s_bpm = bpm;
            va_space_set(&space, mix.dtime, mix.dfb, mix.dtone, mix.dlev, mix.rsize, mix.rdamp, mix.rlev, bpm, 256);
        }
        kit_bus = mix.rdrum != 0;
    }
#endif
    c1_n = n;
    fade_n = n;
    c1_ticks = 0;
    DRUMS(d_last = d_ticks > d_last ? d_ticks : d_last - (d_last >> 4); if (sp_ticks) sp_last = sp_ticks;)
    DRUMS(d_lane = s_lane = 0;)
    share();
    DRUMS(d_ticks = sp_ticks = 0;)
    DRUMS(uint32_t s_on = ds_n || va_space_awake(&space); if (!s_on) s_lane = 0;)
#ifdef VARIA_NO_C1                              /* (a test build: everything on core 0) */
    int c1 = 0;
#else
    int c1 = HB_HOST_HAS(H, c1_wait) && H->c1_run(c1_job, 0);
#endif
    uint32_t tl = H->ticks();
    lane(0, L0, R0, n, &sc0);
    DRUMS(if (!d_lane) drums_run(L0, R0, n);)
    DRUMS(if (s_on && !s_lane) space_run(n);)
    tl = H->ticks() - tl;
    if (c1) {
        if (H->c1_wait() != 0) c1_job(0);
        lanes = 2;
        if (reck0 + reck1 > (int32_t)(BLOCK_TICKS / 4u))
            bias = clampi(bias + ((((int32_t)tl - reck0) - ((int32_t)c1_ticks - reck1)) - bias) / 16, 0, (int32_t)(BLOCK_TICKS / 4u));
    } else {
        c1_job(0);
    }
#ifdef VARIA_NO_C1
    c1_ok = 1;
#else
    c1_ok = (uint32_t)c1;
#endif
    for (i = 0; i < VMAX; i++) {
        vstart[i] = voff[i] = 0;
        if (!vfade[i]) continue;                /* faded out: gone; a note waiting for it starts now */
        vfade[i] = 0;
        settle = 8u;
        slot[i] = 0;
        if (vpend[i]) { vpend[i] = 0; cpart = vppart[i]; start_voice(i, vpnote[i], vpvel[i]); }
    }
    va_mix_lanes(L0, R0, L1, R1, (int)n);
    mfx_ticks = 0;
    DRUMS(ds_n = 0;)                             /* (no sends this block, unless the stage below makes them) */
    if (bus_on[0] | bus_on[1] | bus_on[2] | bus_on[3] DRUMS(| kit_bus)) {
        /* each part on its bus (both lanes): through its MFX, the kick's duck and its pan into the mix, and its sends
         * into the delay's and the reverb's; the kit's reverb send; then SPACE, on core 0 (none of it: not timed) */
        uint32_t t = H->ticks();
#if VARIA_DRUMS
        static float dg[256];                   /* the duck's envelope this block (1 at a hit, falling a 16th's time) */
        uint32_t ducks = mix.duck[0] | mix.duck[1] | mix.duck[2] | mix.duck[3];
        for (i = 0; i < n; i++) DSB[i] = RSB[i] = 0.0f;
        ds_n = n;
        if (ducks) {
            float rel = va_exp(-play_bpm() / (15.0f * 44100.0f) * 1.6f), e = duck_e;   /* (to 20 % in a 16th) */
            uint32_t h = 0, a = duck_a;
            for (i = 0; i < n; i++) {
                while (h < duck_n && duck_at[h] <= i) { h++; a = 88u; }   /* (a hit: 2 ms down, from where it is) */
                if (a) { e += (1.0f - e) / (float)a; a--; } else e *= rel;
                dg[i] = e;
            }
            duck_e = e; duck_a = a;
        }
#endif
        for (uint32_t k = 0; k < NPARTS; k++) {
            if (!bus_on[k]) continue;
            float *pl = PBL[0][k], *pr = PBR[0][k];
            if (mfx_live[k]) {
                for (i = 0; i < n; i++) { pl[i] += PBL[1][k][i]; pr[i] += PBR[1][k][i]; }
                va_mfx_run(&mfx[k], pl, pr, (int)n, last_note[k] >= 0 ? 440.0f * va_exp2((float)(last_note[k] - 69) * (1.0f / 12.0f)) : 0.0f);
            }
#if VARIA_DRUMS
            float p = (float)mix.pan[k] * (1.0f / 64.0f);   /* (a balance: the far side down, the near one as it was) */
            va_bus_t bus = {pl, pr, mfx_live[k] ? 0 : PBL[1][k], PBR[1][k], mix.duck[k] ? dg : 0,
                            p > 0.0f ? 1.0f - p : 1.0f, p < 0.0f ? 1.0f + p : 1.0f, (float)mix.dsend[k] * (1.0f / 127.0f),
                            (float)mix.rsend[k] * (1.0f / 127.0f), (float)mix.duck[k] * (0.9f / 127.0f)};
            va_bus_mix(&bus, L0, R0, DSB, RSB, (int)n);
#else
            for (i = 0; i < n; i++) { L0[i] += pl[i]; R0[i] += pr[i]; }
            if (!mfx_live[k]) for (i = 0; i < n; i++) { L0[i] += PBL[1][k][i]; R0[i] += PBR[1][k][i]; }
#endif
        }
#if VARIA_DRUMS
        if (kit_bus) {
            float rs = (float)mix.rdrum * (1.0f / 127.0f);
            for (i = 0; i < n; i++) { L0[i] += DKL[i]; R0[i] += DKR[i]; RSB[i] += (DKL[i] + DKR[i]) * 0.5f * rs; }
        }
#endif
        mfx_ticks = H->ticks() - t;
    }
#if VARIA_DRUMS
    wet_out(n);
    duck_n = 0;
#endif
    for (i = 0; i < n; i++) {
        out[2u * i] += to_out(L0[i]);
        out[2u * i + 1u] += to_out(R0[i]);
    }
    {   /* the voices' cost, measured: both lanes' time over the voices sounding (not a block that started one) */
        uint32_t nv = 0;
        for (i = 0; i < VMAX; i++) nv += slot[i] != 0;
        /* (not while a voice starts or fades, nor 8 blocks after: a voice's first blocks, and a block that renders a
         * fading voice beside the one taking its place, read far above what it costs held; the steal they caused
         * lowered the limit, which caused more: a heavy patch went mono) */
        uint32_t fading = 0;
        for (i = 0; i < VMAX; i++) fading |= vfade[i] | vpend[i];
        if (starts || fading) settle = 8u; else if (settle) settle--;
        if (nv && !settle) {
            float x = (float)(tl + c1_ticks - D_TICKS DRUMS(- sp_ticks)) / ((float)BLOCK_TICKS * (float)nv);   /* (DRUMS: not a voice's) */
            vcost += (x - vcost) * (x > vcost ? 0.125f : 1.0f / 32.0f);
            if (c1_ok && vsplit_patch && tl + c1_ticks > 0u) {
                float sh = (float)(tl > c1_ticks ? tl : c1_ticks) / (float)(tl + c1_ticks);
                vshare += (sh - vshare) * (1.0f / 16.0f);
            }
            /* one voice, more than both cores' budget: fewer unison stacks from the next note */
            if (uni_now > 2u && vcost > 2.1f * CORE_BUDGET) {
                uint32_t cap = (uint32_t)(2.0f * CORE_BUDGET / (vcost / (float)uni_now));
                if (cap < uni_now) {
                    vcost = vcost * (float)(cap < 2u ? 2u : cap) / (float)uni_now;
                    uni_now = cap < 2u ? 2u : cap;
                    va_set_unison_cap((int)uni_now);
                    remake();
                }
            }
        }
        /* a core over SHED_AT of its block 8 blocks running (more voices than the estimate allowed when they
         * started): the oldest released voice is cut, else the oldest held one let go */
        static uint32_t over;
        uint32_t tl0 = tl + mfx_ticks, busy = tl0 > c1_ticks ? tl0 : c1_ticks;   /* (core 0: the effects too) */
        if (blk_prev > busy) busy = blk_prev;   /* (the whole block as it ran last: events, the tracker, the wait
                                                 * for core 1, the mix too; the unit's overruns are of that) */
        last_load = (float)busy / (float)BLOCK_TICKS;
        load0 = (float)tl0 / (float)BLOCK_TICKS;
        load1 = (float)c1_ticks / (float)BLOCK_TICKS;
        over = (float)busy > SHED_AT * (float)BLOCK_TICKS && nv > 1u ? over + 1u : 0u;
        if (over >= 8u) {
            uint32_t pick = VMAX, oldest = ~0u, rel = 0;
            for (i = 0; i < VMAX; i++) if (slot[i] && !vheld[i] && vage[i] < oldest) { oldest = vage[i]; pick = i; rel = 1; }
            if (!rel) for (i = 0; i < VMAX; i++) if (slot[i] && vage[i] < oldest) { oldest = vage[i]; pick = i; }
            if (pick < VMAX) { if (rel) vfade[pick] = 1; else { ready(pick); va_voice_note_off(slot[pick], 0); vheld[pick] = 0; } }
            over = 0;
        }
    }
    for (i = 0; i < VMAX; i++) {
        if (!slot[i] || vheld[i] || vnew[i]) continue;
        if (va_voice_done(slot[i])) slot[i] = 0;
        else if (!vfade[i] && va_voice_faint(slot[i])) vfade[i] = 1;   /* (a tail nobody hears: out over the next block) */
    }
    {
        uint32_t d0 = H->ticks() - t0, d1 = lanes == 2 ? c1_ticks : 0u, nv = 0;
        blk_prev = d0;
        if (d0 > worst0) worst0 = d0;
        if (d1 > worst1) worst1 = d1;
        for (i = 0; i < VMAX; i++) nv += slot[i] != 0;
        voices_pub = nv;
        if (++blocks >= 172u) { cpu0_pub = worst0; cpu1_pub = worst1; worst0 = worst1 = blocks = 0; }
    }
}

/* ---- loading, tables ----------------------------------------------------------------------------------------- */
enum { REQ_LOAD = 1, REQ_REBUILD };
static uint32_t req;
static uint16_t mute_level[4];                  /* a muted partial's LEVEL while cur holds 0 */
static uint8_t muted;
static void start_patch(uint32_t i) { sel_want = (int32_t)i; req = REQ_LOAD; stopped = 0; state = S_STOPPING; }
static void start_rebuild(void) { req = REQ_REBUILD; stopped = 0; state = S_STOPPING; }
static void patch_changed(void)                 /* what follows a new cur */
{
    weight = patch_weight(&cur);
    remake();
    per_voice = (uint32_t)va_voice_partials_needed(&cur);
    for (int k = 1; k < NPARTS; k++)              /* (the voices' partials: room for every part's patch) */
        if (ploaded[k] >= 0 && (uint32_t)va_voice_partials_needed(PP[k]) > per_voice) per_voice = (uint32_t)va_voice_partials_needed(PP[k]);
    if (per_voice < 1u) per_voice = 1u;
    for (int k = 0; k < NPARTS; k++) glide_kp[k] = !k || ploaded[k] >= 0 ? porta_k(PP[k]) : 0.0f;
    vcost = model_cost(&cur);
    {   /* the busier core's share of a voice on both, until measured: its pairs' partials (1-2 on one core, 3-4 on
         * the other; a SuperSAW ~6 plain ones), a unison voice's stacks alternating: half */
        float w[2] = {0.0f, 0.0f};
        for (int i = 0; i < 4; i++)
            if (cur.p[i][VP_INCL]) w[i >> 1] += cur.p[i][VP_OSC_KIND] == 1 ? 6.0f : 1.0f;
        vshare = cur.c[VC_UNISON_SW] || w[0] == 0.0f || w[1] == 0.0f ? 0.5f : (w[0] > w[1] ? w[0] : w[1]) / (w[0] + w[1]);
    }
    /* a voice heavier than both cores' budget: fewer unison stacks (a voice's stacks cost alike) */
    uni_now = cur.c[VC_UNISON_SW] ? (uint32_t)clampi(cur.c[VC_UNISON_SIZE], 2, VA_MAX_UNISON) : 1u;
    if (uni_now > 1u && vcost > 2.0f * CORE_BUDGET) {
        uint32_t cap = (uint32_t)(2.0f * CORE_BUDGET / (vcost / (float)uni_now));
        uni_now = cap < 2u ? 2u : cap;
        vcost = vcost * (float)uni_now / (float)(cur.c[VC_UNISON_SIZE]);
    }
    va_set_unison_cap((int)(uni_now > 1u ? uni_now : VA_MAX_UNISON));
}
static void build_step(void)
{
    if (state == S_STOPPING) {
        if (!stopped) return;
        if (req == REQ_LOAD) {
            sel = sel_want;
            if (sel < (int32_t)VARIA_N_PRESETS) preset_decode((uint32_t)sel, &cur);
            else if (user_decode((uint32_t)sel - VARIA_N_PRESETS, &cur) != 0) {
                H->log("varia: a bank patch did not decode");
                preset_decode(0, &cur);
            }
            {   /* (its fields' CRC in the log: emu checks against the .vap) */
                uint32_t c = 0xFFFFFFFFu;
                const uint8_t *q = (const uint8_t *)&cur;
                for (uint32_t k = 0; k < VA_PATCH_BYTES; k++) { c ^= q[k]; for (int t = 0; t < 8; t++) c = c >> 1 ^ (0xEDB88320u & (0u - (c & 1u))); }
                H->log_u32("vz", ~c);   /* (emu_check: = the .vap's CRC-32) */
            }
            muted = 0;
            for (int i = 0; i < 4; i++) pend_form[i] = -1;
            arp = arp_rx;                       /* (the record's, or off) */
            TRACK(cut_base(0);)
        }
        patch_changed();
        va_tables_begin(&tb, &cur, 0, 0);     /* (nothing to build: the waveforms are drawn) */
        build_t0 = H->ms();
        tables_missing = 0;
        ext_busy = -1;
        last_note[0] = -1;
        state = S_BUILDING;
        return;
    }
    uint32_t t0 = H->ms();
    int r;
    if (state == S_BUILDING) {
        do r = va_tables_step(&tb); while (r == 0 && H->ms() - t0 < 20u);
        if (r == 0) return;
        tables_missing = tb.forms - tb.built;
        if (r < 0) H->log_u32("varia: waveforms without tables (no room)", (uint32_t)tables_missing);
        H->log_u32("tb ms", H->ms() - build_t0);
        state = S_PLAY;
        return;
    }
    if (ext_busy >= 0) {                        /* a waveform an edit asked for, while the patch plays on */
        do r = va_tables_step(&tb); while (r == 0 && H->ms() - t0 < 15u);
        if (r == 0) return;
        if (r < 0 || !va_tables_has(ext_busy)) tables_missing++;
        for (int i = 0; i < 4; i++)
            if (pend_form[i] >= 0) {            /* the partials waiting: their new form now */
                int16_t *c = cur.p[i];
                c[VP_OSC_KIND] = (int16_t)(pend_form[i] == 9 ? 1 : pend_form[i] == 10 ? 2 : 0);
                if (pend_form[i] <= 8) c[VP_VA_FORM] = pend_form[i];
                pend_form[i] = -1;
            }
        ext_busy = -1;
        patch_changed();
        edit_gen++;
    }
}

static char *put_int(char *s, int32_t v, int sign)
{
    char t[12];
    int i = 0;
    if (v < 0) { *s++ = '-'; v = -v; } else if (sign && v) *s++ = '+';
    do { t[i++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (i) *s++ = t[--i];
    *s = 0;
    return s;
}
static char *cat(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }

/* ---- the editor ----------------------------------------------------------------------------------------------- */
enum { SEC_PLAY, SEC_SEL, SEC_EDIT, SEC_ENV, SEC_LFO, SEC_STEP, SEC_GLO, SEC_SAVE, SEC_MTX, SEC_ARP, SEC_MULTI, DRUMS(SEC_MIX, SEC_DRUMS,) TRACK(SEC_TRACK,) N_SEC };
enum { U_INT, U_SIGN, U_HZ, U_TA, U_TT, U_TR, U_TPF, U_LFOHZ, U_PAN, U_SEMI, U_ONOFF, U_DB, U_FORM, U_FTYPE,
       U_MODE, U_SLOPE, U_NOTE, U_FADE, U_LFORM, U_PAIR, U_BPM, U_LFOPIT, U_PENV, U_PART, U_MUTE, U_AMODE, U_ARATE, U_PCT, U_AVEL, U_PATCH, U_NONE, U_KEYS, U_MFX, U_DIV };
/* field: a partial's VP_ (scope 0), the patch's VC_ (1), LFO n's VP_LFO1_ + n's offset (2), a special (3), or the
 * patch's MFX field (4: VX_MFX_TYPE, VX_MFX_P1.. : its name, range and unit the type's, va_mfx_prm) */
enum { X_FORM, X_FTYPE, X_TEMPO, X_PART, X_MUTE, X_AMODE, X_AOCT, X_ARATE, X_AGATE, X_ASWING, X_AVEL, X_AHOLD,
       X_PP1, X_PP2, X_PP3, X_PP4, X_PL1, X_PL2, X_PL3, X_PL4, X_KEYS,
       X_PAN1, X_DS1 = X_PAN1 + 4, X_RS1 = X_DS1 + 4, X_DK1 = X_RS1 + 4, X_DTIME = X_DK1 + 4, X_DFB, X_DTONE, X_DLEV,
       X_RSIZE, X_RDAMP, X_RLEV, X_RDRUM, X_WD1 };   /* (SPACE: MULTI's mix pages; X_PAN1.., X_WD1.. 4 each) */
typedef struct { char name[7]; uint8_t scope, unit; int16_t field, lo, hi; uint8_t step; } prm_t;
typedef struct { const char *title; uint8_t env; prm_t p[4]; } page_t;
#define PP(n, f, lo, hi, st, u) {n, 0, u, f, lo, hi, st}
#define PC(n, f, lo, hi, st, u) {n, 1, u, f, lo, hi, st}
#define PL(n, f, lo, hi, st, u) {n, 2, u, f, lo, hi, st}
#define PX(n, f, lo, hi, st, u) {n, 3, u, f, lo, hi, st}
#define P0 {"", 3, U_NONE, -1, 0, 0, 0}
#define PMX(f) {"", 4, U_MFX, f, 0, 0, 1}
static const page_t EDIT_P[] = {
    {"OSC", 0, {PX("FORM", X_FORM, 0, 10, 1, U_FORM), PP("PW", VP_PW, 0, 127, 1, U_INT),
                PP("PWM", VP_PWM_DEPTH, -63, 63, 1, U_SIGN), PP("SSAW", VP_SSAW_DETUNE, 0, 127, 1, U_INT)}},
    {"OSC 2", 0, {PP("FAT", VP_FAT, 0, 127, 1, U_INT), PP("COARSE", VP_PIT_CRS, -48, 48, 1, U_SIGN),
                  PP("FINE", VP_PIT_FINE, -50, 50, 1, U_SIGN), PP("GAIN", VP_WAV_GAIN, 0, 5, 1, U_DB)}},
    {"FILTER", 0, {PP("MODE", VP_FMODE, 0, 1, 1, U_MODE), PX("TYPE", X_FTYPE, 0, 6, 1, U_FTYPE),
                   PP("CUTOFF", VP_CUTOFF, 0, 1023, 4, U_HZ), PP("RESO", VP_RESO, 0, 1023, 8, U_INT)}},
    {"FILTER 2", 0, {PP("SLOPE", VP_POLES, 2, 4, 1, U_SLOPE), PP("KEYF", VP_CUTOFF_KF, -200, 200, 5, U_SIGN),
                     PP("VEL", VP_CUTOFF_VSENS, -63, 63, 1, U_SIGN), PP("HPF", VP_HPF_CUTOFF, 0, 1023, 8, U_INT)}},
    {"AMP", 0, {PP("LEVEL", VP_LEVEL, 0, 127, 1, U_INT), PP("PAN", VP_PAN, -64, 63, 1, U_PAN),
                PP("VEL", VP_LEVEL_VSENS, -100, 100, 2, U_SIGN), PP("OSCATT", VP_OSC_ATT, 0, 255, 4, U_INT)}},
};
static const page_t ENV_P[] = {
    {"AMP ENV", 1, {PP("T1", VP_AENV_T1, 0, 1023, 8, U_TA), PP("T2", VP_AENV_T2, 0, 1023, 8, U_TT),
                    PP("T3", VP_AENV_T3, 0, 1023, 8, U_TT), PP("T4", VP_AENV_T4, 0, 1023, 8, U_TR)}},
    {"AMP ENV 2", 1, {PP("L1", VP_AENV_L1, 0, 1023, 8, U_INT), PP("L2", VP_AENV_L2, 0, 1023, 8, U_INT),
                      PP("L3", VP_AENV_L3, 0, 1023, 8, U_INT), PP("ADSR", VP_ADSR, 0, 1, 1, U_ONOFF)}},
    {"FILTER ENV", 2, {PP("T1", VP_FENV_T1, 0, 1023, 8, U_TPF), PP("T2", VP_FENV_T2, 0, 1023, 8, U_TPF),
                       PP("T3", VP_FENV_T3, 0, 1023, 8, U_TPF), PP("T4", VP_FENV_T4, 0, 1023, 8, U_TPF)}},
    {"FILTER ENV 2", 2, {PP("L1", VP_FENV_L1, 0, 1023, 8, U_INT), PP("L2", VP_FENV_L2, 0, 1023, 8, U_INT),
                         PP("L3", VP_FENV_L3, 0, 1023, 8, U_INT), PP("DEPTH", VP_FENV_DEPTH, -63, 63, 1, U_SIGN)}},
    {"FILTER ENV 3", 2, {PP("L0", VP_FENV_L0, 0, 1023, 8, U_INT), PP("L4", VP_FENV_L4, 0, 1023, 8, U_INT), P0, P0}},
    {"PITCH ENV", 3, {PP("T1", VP_PENV_T1, 0, 1023, 8, U_TPF), PP("T2", VP_PENV_T2, 0, 1023, 8, U_TPF),
                      PP("T3", VP_PENV_T3, 0, 1023, 8, U_TPF), PP("T4", VP_PENV_T4, 0, 1023, 8, U_TPF)}},
    {"PITCH ENV 2", 3, {PP("L1", VP_PENV_L1, -511, 511, 8, U_SIGN), PP("L2", VP_PENV_L2, -511, 511, 8, U_SIGN),
                        PP("L3", VP_PENV_L3, -511, 511, 8, U_SIGN), PP("DEPTH", VP_PENV_DEPTH, -100, 100, 1, U_PENV)}},
    {"PITCH ENV 3", 3, {PP("L0", VP_PENV_L0, -511, 511, 8, U_SIGN), PP("L4", VP_PENV_L4, -511, 511, 8, U_SIGN), P0, P0}},
};
static const page_t LFO_P[] = {
    {"LFO", 0, {PL("SHAPE", VP_LFO1_FORM, 0, 10, 1, U_LFORM), PL("RATE", VP_LFO1_RATE, 0, 1023, 4, U_LFOHZ),
                PL("SYNC", VP_LFO1_SYNC, 0, 1, 1, U_ONOFF), PL("NOTE", VP_LFO1_NOTE, 0, 22, 1, U_NOTE)}},
    {"LFO DEPTH", 0, {PL("PITCH", VP_LFO1_PIT, -100, 100, 1, U_LFOPIT), PL("CUTOFF", VP_LFO1_FLT, -100, 100, 1, U_SIGN),
                      PL("LEVEL", VP_LFO1_AMP, -100, 100, 1, U_SIGN), PL("PAN", VP_LFO1_PAN, -63, 63, 1, U_SIGN)}},
    {"LFO TIME", 0, {PL("DELAY", VP_LFO1_DELAY, 0, 1023, 8, U_TPF), PL("FADE", VP_LFO1_FADE, 0, 1023, 8, U_TPF),
                     PL("MODE", VP_LFO1_FADE_MODE, 0, 3, 1, U_FADE), PL("KEYTRG", VP_LFO1_KEY_TRIG, 0, 1, 1, U_ONOFF)}},
    {"LFO MORE", 0, {PL("OFFSET", VP_LFO1_OFST, -100, 100, 1, U_SIGN), PL("PHASE", VP_LFO1_PHASE_POS, 0, 3, 1, U_INT),
                     PL("DETUNE", VP_LFO1_DETN, 0, 127, 1, U_INT), PL("STEPS", VP_LFO1_STEP_MAX, 0, 15, 1, U_INT)}},
};
static const page_t GLO_P[] = {
    {"UNISON", 0, {PC("UNISON", VC_UNISON_SW, 0, 1, 1, U_ONOFF), PC("SIZE", VC_UNISON_SIZE, 2, 8, 1, U_INT),
                   PC("DETUNE", VC_UNISON_DETN, 0, 100, 1, U_INT), PC("LEVEL", VC_LEVEL, 0, 127, 1, U_INT)}},
    {"MONO", 0, {PC("MONO", VC_MONO, 0, 1, 1, U_ONOFF), PC("LEGATO", VC_LEGATO, 0, 1, 1, U_ONOFF),
                 PC("PORTA", VC_PORTA_SW, 0, 1, 1, U_ONOFF), PC("TIME", VC_PORTA_TIME, 0, 1023, 8, U_TT)}},
    {"PITCH", 0, {PC("OCTAVE", VC_OCTAVE, -3, 3, 1, U_SIGN), PC("COARSE", VC_PIT_CRS, -48, 48, 1, U_SIGN),
                  PC("BENDUP", VC_BEND_UP, 0, 48, 1, U_INT), PC("BENDDN", VC_BEND_DW, 0, 48, 1, U_INT)}},
    {"TEMPO", 0, {PX("TEMPO", X_TEMPO, 40, 250, 1, U_BPM), PC("PAIR12", VC_PAIR12, 0, 4, 1, U_PAIR),
                  PC("PAIR34", VC_PAIR34, 0, 4, 1, U_PAIR), P0}},
    {"MFX", 0, {PMX(VX_MFX_TYPE), PMX(VX_MFX_P1), PMX(VX_MFX_P2), PMX(VX_MFX_P3)}},   /* (GLO_MFX: the first) */
    {"MFX 2", 0, {PMX(VX_MFX_P4), PMX(VX_MFX_P5), PMX(VX_MFX_P6), P0}},
};
#define GLO_MFX 4u                              /* GLO's first MFX page */
static const page_t SEL_P[] = {
    {"PARTIAL", 0, {PX("PART", X_PART, 0, 4, 1, U_PART), PX("MUTE", X_MUTE, 0, 1, 1, U_MUTE), P0, P0}},
};
static const page_t ARP_P[] = {
    {"", 0, {PX("MODE", X_AMODE, 0, 6, 1, U_AMODE), PX("OCT", X_AOCT, 1, 4, 1, U_INT),
             PX("RATE", X_ARATE, 0, 5, 1, U_ARATE), PX("GATE", X_AGATE, 5, 100, 5, U_PCT)}},
    {"", 0, {PX("SWING", X_ASWING, 50, 75, 1, U_PCT), PX("VELO", X_AVEL, 0, 2, 1, U_AVEL),
             PX("HOLD", X_AHOLD, 0, 1, 1, U_ONOFF), PX("TEMPO", X_TEMPO, 40, 250, 1, U_BPM)}},
};
static const page_t MULTI_P[] = {             /* the 4 parts (MIDI channels 1..4): their patches, their levels */
    {"PATCHES", 0, {PX("PART 1", X_PP1, 0, 127, 1, U_PATCH), PX("PART 2", X_PP2, 0, 127, 1, U_PATCH),
                    PX("PART 3", X_PP3, 0, 127, 1, U_PATCH), PX("PART 4", X_PP4, 0, 127, 1, U_PATCH)}},
    {"LEVELS", 0, {PX("LEVEL 1", X_PL1, 0, 127, 1, U_INT), PX("LEVEL 2", X_PL2, 0, 127, 1, U_INT),
                   PX("LEVEL 3", X_PL3, 0, 127, 1, U_INT), PX("LEVEL 4", X_PL4, 0, 127, 1, U_INT)}},
    {"KEYS", 0, {PX("KEYS", X_KEYS, 1, NPARTS DRUMS(+ 1), 1, U_KEYS), P0, P0, P0}},   /* (DRUMS: 5 the kit) */   /* the part the unit's keys (and PLAY) play */
};
#if VARIA_DRUMS                                 /* SPACE: MIX (FX held 0.6 s): each part's pan, width, sends and duck (5 pages, a
                                                 * part a knob), the delay and the reverb */
static const page_t MIX_P[] = {
    {"PANS", 0, {PX("PAN 1", X_PAN1, -64, 63, 1, U_PAN), PX("PAN 2", X_PAN1 + 1, -64, 63, 1, U_PAN),
                 PX("PAN 3", X_PAN1 + 2, -64, 63, 1, U_PAN), PX("PAN 4", X_PAN1 + 3, -64, 63, 1, U_PAN)}},
    {"WIDTH", 0, {PX("WID 1", X_WD1, 0, 127, 1, U_INT), PX("WID 2", X_WD1 + 1, 0, 127, 1, U_INT),
                  PX("WID 3", X_WD1 + 2, 0, 127, 1, U_INT), PX("WID 4", X_WD1 + 3, 0, 127, 1, U_INT)}},
    {"DELAY SEND", 0, {PX("DLY 1", X_DS1, 0, 127, 1, U_INT), PX("DLY 2", X_DS1 + 1, 0, 127, 1, U_INT),
                       PX("DLY 3", X_DS1 + 2, 0, 127, 1, U_INT), PX("DLY 4", X_DS1 + 3, 0, 127, 1, U_INT)}},
    {"REVERB SEND", 0, {PX("REV 1", X_RS1, 0, 127, 1, U_INT), PX("REV 2", X_RS1 + 1, 0, 127, 1, U_INT),
                        PX("REV 3", X_RS1 + 2, 0, 127, 1, U_INT), PX("REV 4", X_RS1 + 3, 0, 127, 1, U_INT)}},
    {"KICK DUCK", 0, {PX("DUCK 1", X_DK1, 0, 127, 1, U_INT), PX("DUCK 2", X_DK1 + 1, 0, 127, 1, U_INT),
                      PX("DUCK 3", X_DK1 + 2, 0, 127, 1, U_INT), PX("DUCK 4", X_DK1 + 3, 0, 127, 1, U_INT)}},
    {"DELAY", 0, {PX("TIME", X_DTIME, 0, VS_NDIV - 1, 1, U_DIV), PX("FDBK", X_DFB, 0, 127, 1, U_INT),
                  PX("TONE", X_DTONE, 0, 127, 1, U_INT), PX("LEVEL", X_DLEV, 0, 127, 1, U_INT)}},
    {"REVERB", 0, {PX("SIZE", X_RSIZE, 0, 127, 1, U_INT), PX("DAMP", X_RDAMP, 0, 127, 1, U_INT),
                   PX("LEVEL", X_RLEV, 0, 127, 1, U_INT), PX("DRUMS", X_RDRUM, 0, 127, 1, U_INT)}},
};
#endif

static const struct { const page_t *p; uint8_t n; const char *name; } SECS[] = {
    {0, 0, "PLAY"}, {SEL_P, 1, "SEL"}, {EDIT_P, 5, "EDIT"}, {ENV_P, 8, "ENV"}, {LFO_P, 4, "LFO"}, {0, 0, "STEP"},
    {GLO_P, 6, "GLO"}, {0, 0, "SAVE"}, {0, 0, "MATRIX"}, {ARP_P, 2, "ARP"}, {MULTI_P, 3, "MULTI"} DRUMS(, {MIX_P, 7, "MIX"}) DRUMS(, {0, 0, "DRUMS"}) TRACK(, {0, 0, "TRACKER"})};

static uint32_t sec, pg[N_SEC], psel = 4, lfo_n, step_sel, step_tgt, keys_play, octave_k;
static volatile uint32_t ui_gen = 1;            /* bumped by anything the page shows */
static char save_name[17];
static uint32_t save_pos, save_new, save_msg;

/* The part the unit's keys play (MULTI's KEYS; 0 part 1): its MIDI channel, told to the host (hb_host_t.key_ch), so
 * PLAY's arpeggio and steps, K1..K4 as CCs and the SMK-37's outer keys go to it too. The pages still edit part 1 */
static void keys_to(uint32_t k)
{
    settings.keys = (uint8_t)(k < NPARTS DRUMS(+ 1u) ? k : 0u);   /* (DRUMS: NPARTS, the kit on channel 10) */
    if (HB_HOST_HAS(H, key_ch)) H->key_ch(settings.keys DRUMS(== NPARTS ? 9u : settings.keys));
    ui_gen++;
}
static uint32_t shown_part(void)                /* the partial a page shows: the selected one, or the first playing */
{
    if (psel < 4u) return psel;
    for (uint32_t i = 0; i < 4u; i++) if (cur.p[i][VP_INCL]) return i;
    return 0;
}
static int16_t *pfield(uint32_t i, const prm_t *p)
{
    return p->scope == 1 ? &cur.c[p->field] : &cur.p[i][p->field + (p->scope == 2 ? (int)lfo_n * VP_LFO2_OFS : 0)];
}
static int32_t form_of(const int16_t *c) { return c[VP_OSC_KIND] == 1 ? 9 : c[VP_OSC_KIND] == 2 ? 10 : c[VP_VA_FORM]; }
/* the MFX (scope 4): the patch's type, its parameters (an empty one: none) */
static int32_t f_mfx_get(int f) { return cur.x[f]; }
static int mfx_type(const va_patch_t *pt) { int t = pt->x[VX_MFX_TYPE]; return t > 0 && t < VA_MFX_N ? t : 0; }
static const va_mfx_prm_t *mfx_prm(int f)       /* field f's parameter (VX_MFX_P1..), 0 for the type or none */
{
    if (f < VX_MFX_P1 || f > VX_MFX_P6) return 0;
    const va_mfx_prm_t *q = &va_mfx_prm[mfx_type(&cur)][f - VX_MFX_P1];
    return q->name[0] ? q : 0;
}
static int mfx_range(int f, int32_t *lo, int32_t *hi)   /* 0: nothing there */
{
    const va_mfx_prm_t *q = mfx_prm(f);
    if (f == VX_MFX_TYPE) { *lo = 0; *hi = VA_MFX_N - 1; return 1; }
    if (!q) return 0;
    *lo = q->lo; *hi = q->hi;
    return 1;
}
static int32_t prm_get(const prm_t *p)
{
    uint32_t i = shown_part();
    if (p->scope == 4) return f_mfx_get(p->field);
    if (p->scope == 3) {
        switch (p->field) {
        case X_FORM: return pend_form[i] >= 0 ? pend_form[i] : form_of(cur.p[i]);
        case X_FTYPE: return cur.p[i][VP_FMODE] ? cur.p[i][VP_VCF_TYPE] : cur.p[i][VP_SVF_TYPE];
        case X_TEMPO: return settings.tempo;
        case X_PART: return (int32_t)psel;
        case X_MUTE: return psel < 4u && (muted >> psel & 1u);
        case X_PP1: return sel_want;
        case X_PP2: case X_PP3: case X_PP4: return settings.psel[p->field - X_PP2];
        case X_PL1: case X_PL2: case X_PL3: case X_PL4: return settings.plevel[p->field - X_PL1];
        case X_KEYS: return (int32_t)settings.keys + 1;
#if VARIA_DRUMS
        case X_PAN1: case X_PAN1 + 1: case X_PAN1 + 2: case X_PAN1 + 3: return mix.pan[p->field - X_PAN1];
        case X_WD1: case X_WD1 + 1: case X_WD1 + 2: case X_WD1 + 3: return mix.width[p->field - X_WD1];
        case X_DS1: case X_DS1 + 1: case X_DS1 + 2: case X_DS1 + 3: return mix.dsend[p->field - X_DS1];
        case X_RS1: case X_RS1 + 1: case X_RS1 + 2: case X_RS1 + 3: return mix.rsend[p->field - X_RS1];
        case X_DK1: case X_DK1 + 1: case X_DK1 + 2: case X_DK1 + 3: return mix.duck[p->field - X_DK1];
        case X_DTIME: case X_DFB: case X_DTONE: case X_DLEV: case X_RSIZE: case X_RDAMP: case X_RLEV: case X_RDRUM:
            return (&mix.dtime)[p->field - X_DTIME];
#endif
        default: return ((const uint8_t *)&arp)[p->field - X_AMODE + 1];   /* (arp_t's fields after `on`) */
        }
        return 0;
    }
    if (p->scope == 0 && p->field == VP_LEVEL && (muted >> i & 1u)) return mute_level[i];
    return *pfield(i, p);
}

/* a waveform the partial needs tables of, and has none: added in the main loop; the partial keeps its old form
 * meanwhile (pend_form). No room (or a build already going): the new form now, analytic until a rebuild */
static void set_form(uint32_t i, int32_t f)
{
    int16_t probe[VP_N];
    __builtin_memcpy(probe, cur.p[i], sizeof probe);
    probe[VP_OSC_KIND] = (int16_t)(f == 9 ? 1 : f == 10 ? 2 : 0);
    if (f <= 8) probe[VP_VA_FORM] = (int16_t)f;
    int need = va_tables_form(probe);
    if (need >= 0 && !va_tables_has(need)) {
        if (ext_busy == need || (ext_busy < 0 && va_tables_extend(&tb, need) == 0)) {
            ext_busy = (int8_t)need;
            pend_form[i] = (int8_t)f;
            return;
        }
        tables_missing++;
    }
    __builtin_memcpy(cur.p[i], probe, sizeof probe);
    pend_form[i] = -1;
}
static void prm_set(const prm_t *p, int32_t v)
{
    if (p->scope == 4) {                        /* the MFX: a new type with its defaults; the render takes it */
        int32_t lo, hi;
        if (!mfx_range(p->field, &lo, &hi)) return;
        v = clampi(v, lo, hi);
        if (p->field == VX_MFX_TYPE) { if (v != mfx_type(&cur)) va_mfx_defaults(cur.x, (int)v); }
        else cur.x[p->field] = (int16_t)v;
        ui_gen++;
        return;
    }
    v = clampi(v, p->lo, p->hi);
    if (p->scope == 3) {
        switch (p->field) {
        case X_TEMPO: settings.tempo = v; va_set_tempo(play_bpm()); remake(); settings_changed(); break;
        case X_PART: psel = (uint32_t)v; break;
        case X_AMODE: case X_AOCT: case X_ARATE: case X_AGATE: case X_ASWING: case X_AVEL:
            ((uint8_t *)&arp)[p->field - X_AMODE + 1] = (uint8_t)v;
            break;
        case X_AHOLD: arp.hold = (uint8_t)v; if (!v) arp_reset = 1; break;
        case X_PP1: v = clampi(v, 0, (int32_t)n_patches() - 1); start_patch((uint32_t)v); settings.sel = v; settings_changed(); break;
        case X_PP2: case X_PP3: case X_PP4:
            settings.psel[p->field - X_PP2] = (int16_t)clampi(v, 0, (int32_t)n_patches() - 1); settings_changed(); break;
        case X_PL1: case X_PL2: case X_PL3: case X_PL4: settings.plevel[p->field - X_PL1] = (uint8_t)v; settings_changed(); break;
        case X_KEYS: keys_to((uint32_t)v - 1u); settings_changed(); break;
#if VARIA_DRUMS
        case X_PAN1: case X_PAN1 + 1: case X_PAN1 + 2: case X_PAN1 + 3:
            MIXSET(pan[p->field - X_PAN1], (int8_t)v); mix_gen++; settings_changed(); break;
        case X_WD1: case X_WD1 + 1: case X_WD1 + 2: case X_WD1 + 3:
            MIXSET(width[p->field - X_WD1], (uint8_t)v); settings_changed(); break;
        case X_DS1: case X_DS1 + 1: case X_DS1 + 2: case X_DS1 + 3:
            MIXSET(dsend[p->field - X_DS1], (uint8_t)v); mix_gen++; settings_changed(); break;
        case X_RS1: case X_RS1 + 1: case X_RS1 + 2: case X_RS1 + 3:
            MIXSET(rsend[p->field - X_RS1], (uint8_t)v); mix_gen++; settings_changed(); break;
        case X_DK1: case X_DK1 + 1: case X_DK1 + 2: case X_DK1 + 3:
            MIXSET(duck[p->field - X_DK1], (uint8_t)v); mix_gen++; settings_changed(); break;
        case X_DTIME: case X_DFB: case X_DTONE: case X_DLEV: case X_RSIZE: case X_RDAMP: case X_RLEV: case X_RDRUM:
            (&mix_was.dtime)[p->field - X_DTIME] = (uint8_t)v;
            (&mix.dtime)[p->field - X_DTIME] = (uint8_t)v;
            (&mix_was.dtime)[p->field - X_DTIME] = (uint8_t)v; mix_gen++; settings_changed(); break;
#endif
        case X_MUTE:
            if (psel < 4u && v != (int32_t)(muted >> psel & 1u)) {
                if (v) { mute_level[psel] = (uint16_t)cur.p[psel][VP_LEVEL]; cur.p[psel][VP_LEVEL] = 0; muted |= (uint8_t)(1u << psel); }
                else { cur.p[psel][VP_LEVEL] = (int16_t)mute_level[psel]; muted &= (uint8_t)~(1u << psel); }
            }
            break;
        default:
            for (uint32_t i = 0; i < 4u; i++) {
                if (psel < 4u ? i != psel : !cur.p[i][VP_INCL]) continue;
                if (p->field == X_FORM) set_form(i, v);
                else if (cur.p[i][VP_FMODE]) cur.p[i][VP_VCF_TYPE] = (int16_t)clampi(v, 0, 3);
                else cur.p[i][VP_SVF_TYPE] = (int16_t)v;
            }
        }
    } else if (p->scope == 1) {
        cur.c[p->field] = (int16_t)v;
    } else {
        for (uint32_t i = 0; i < 4u; i++) {
            if (psel < 4u ? i != psel : !cur.p[i][VP_INCL]) continue;
            if (p->scope == 0 && p->field == VP_LEVEL && (muted >> i & 1u)) { mute_level[i] = (uint16_t)v; continue; }
            *pfield(i, p) = (int16_t)v;
            /* a PW or PWM that frees or fixes the saw / square: its tables may be needed now */
            if (p->field == VP_PW || p->field == VP_PWM_DEPTH) {
                int need = va_tables_form(cur.p[i]);
                if (need >= 0 && !va_tables_has(need) && ext_busy < 0 && va_tables_extend(&tb, need) == 0) ext_busy = (int8_t)need;
            }
        }
    }
    if (p->scope == 1 && (p->field == VC_UNISON_SW || p->field == VC_UNISON_SIZE)) {
        /* (a voice's partials are laid out at note-on: the next notes get the new unison) */
    }
    patch_changed();
    edit_gen++;
    ui_gen++;
}

/* PLAY's knobs: offsets on every partial, as edits */
static void play_knob(uint32_t k, int32_t clicks)
{
    static const int16_t F[4] = {VP_CUTOFF, VP_RESO, VP_AENV_T1, VP_AENV_T4};
    for (uint32_t i = 0; i < 4u; i++)
        if (cur.p[i][VP_INCL]) cur.p[i][F[k]] = (int16_t)clampi(cur.p[i][F[k]] + clicks * 8, 0, 1023);
    edit_gen++;
    ui_gen++;
}

/* the step editor: LFO n of the shown partial */
static int16_t *step_cfg(void) { return &cur.p[shown_part()][VP_LFO1_FORM + (int)lfo_n * VP_LFO2_OFS]; }
#define SC(f) (VP_LFO1_##f - VP_LFO1_FORM)
static void step_enter(void)
{
    int16_t *l = step_cfg();
    if (l[SC(FORM)] != 10) { l[SC(FORM)] = 10; if (l[SC(NSTEPS)] < 16) l[SC(NSTEPS)] = 16; edit_gen++; }
    sec = SEC_STEP;
    keys_play = 0;
    ui_gen++;
}
static void step_knob(uint32_t k, int32_t c)
{
    int16_t *l = step_cfg();
    static const int16_t TGT[4] = {SC(FLT), SC(PIT), SC(AMP), SC(PAN)};
    switch (k) {
    case 0: l[SC(STEP0) + (int)step_sel] = (int16_t)clampi(l[SC(STEP0) + (int)step_sel] + c * 4, -72, 72); break;
    case 1: l[SC(STEP_MAX)] = (int16_t)clampi(l[SC(STEP_MAX)] + c, 0, 15); break;
    case 2:
        if (l[SC(SYNC)]) l[SC(NOTE)] = (int16_t)clampi(l[SC(NOTE)] + c, 0, 22);
        else l[SC(RATE)] = (int16_t)clampi(l[SC(RATE)] + c * 4, 0, 1023);
        break;
    case 3: l[TGT[step_tgt]] = (int16_t)clampi(l[TGT[step_tgt]] + c, step_tgt == 3 ? -63 : -100, step_tgt == 3 ? 63 : 100); break;
    }
    l[SC(NSTEPS)] = 16;
    edit_gen++;
    ui_gen++;
}

/* ---- MATRIX: the shown partial's MCTL slots, one a page: a source, four destinations with their sens ---------- */
static uint32_t mx_slot, mx_row;
static const char *const MXS[10] = {"OFF", "VELO", "KEY", "LFO1", "LFO2", "P-ENV", "F-ENV", "A-ENV", "BEND", "AFT"};
static const char *const MXD[19] = {"OFF", "PW", "PWM", "PITCH", "CUTOFF", "RESO", "LEVEL", "PAN", "OSC ATT", "L1>PIT",
                                    "L2>PIT", "L1>CUT", "L2>CUT", "L1>AMP", "L2>AMP", "L1 RATE", "L2 RATE", "SSAW DET", "FAT"};
static const char *const MXX[VA_MX_XN] = {VA_MX_XNAMES};   /* what the engine does not model: kept, not heard */
#define MX_SRC_N 105                            /* OFF .. AFT, then CC 1 .. 95 (the engine's 101 .. 195) */
static int16_t *mx_at(uint32_t i) { return &cur.p[i][VP_MX1_SRC + (int)mx_slot * VP_MX_STRIDE]; }   /* [0] the source,
                                                 * [1 + r] row r's destination, [5 + r] its sens */
static void mx_src_name(char *b, int v)
{
    if (v >= 0 && v < 10) cat(b, MXS[v]);
    else if (v > 100) { char *e = put_int(cat(b, "CC"), v - 100, 0); if (v == 101) cat(e, " MOD"); }
    else cat(b, "?");
}
static const char *mx_dst_name(int v)
{
    return v >= 0 && v <= 18 ? MXD[v] : v >= VA_MX_X0 && v < VA_MX_X0 + VA_MX_XN ? MXX[v - VA_MX_X0] : "?";
}
static void mx_set(int off, int32_t v)          /* the shown slot's field, in the partial chosen (or all playing) */
{
    for (uint32_t i = 0; i < 4u; i++) {
        if (psel < 4u ? i != psel : !cur.p[i][VP_INCL]) continue;
        mx_at(i)[off] = (int16_t)v;
    }
    patch_changed();
    edit_gen++;
    ui_gen++;
}
static void mx_knob(uint32_t k, int32_t c)
{
    const int16_t *m = mx_at(shown_part());
    if (k == 0) {
        int32_t p = m[0] < 10 ? m[0] : m[0] > 100 ? m[0] - 91 : 0;
        p = ((p + c) % MX_SRC_N + MX_SRC_N) % MX_SRC_N;
        mx_set(0, p < 10 ? p : p + 91);
    } else if (k == 1) {                        /* (a destination not modelled is left for the modelled ones) */
        int32_t d = m[1 + mx_row] > 18 ? 0 : m[1 + mx_row];
        mx_set(1 + (int)mx_row, ((d + c) % 19 + 19) % 19);
    } else if (k == 2) {
        mx_set(5 + (int)mx_row, clampi(m[5 + mx_row] + c, -63, 63));
    } else {
        mx_row = (uint32_t)clampi((int32_t)mx_row + c, 0, 3);
        ui_gen++;
    }
}

/* ---- the SMK-37's faders (CC 70 .. 73) and its own buttons (HB_F_XBTN) ----------------------------------------
 * FADER BANK: PAGE (the four values the knobs edit on this page; MATRIX: the four rows' sens), PERF (cutoff,
 * resonance, attack, release of every partial, moved together as PLAY's knobs move them), MIX (the four partials'
 * levels). A fader takes its value over only once it meets it (soft takeover: no jump), anew after any change of
 * what it edits. An FM-1 gets CC 70 .. 73 over MIDI the same way */
enum { FM_PAGE, FM_PERF, FM_MIX };
static uint32_t fmode, fkey, smk;
static int16_t fpos[4] = {-1, -1, -1, -1};
static uint8_t fpick[4];
static volatile uint32_t fad_gen;
static const int16_t PERF_F[4] = {VP_CUTOFF, VP_RESO, VP_AENV_T1, VP_AENV_T4};
static uint32_t fkey_now(void)
{
    return fmode | sec << 2 | pg[sec] << 6 | psel << 11 | mx_slot << 14 | lfo_n << 16 | step_sel << 17 | step_tgt << 21
         | (uint32_t)sel << 23;
}
static int ftarget(uint32_t i, int32_t *v, int32_t *lo, int32_t *hi)   /* fader i's value now and its range; 0: none */
{
    uint32_t sp = shown_part();
    if (fmode == FM_MIX) {
        if (!cur.p[i][VP_INCL]) return 0;
        *lo = 0; *hi = 127; *v = (muted >> i & 1u) ? mute_level[i] : cur.p[i][VP_LEVEL];
        return 1;
    }
    if (fmode == FM_PERF || sec == SEC_PLAY) { *lo = 0; *hi = 1023; *v = cur.p[sp][PERF_F[i]]; return 1; }
    if (sec == SEC_MTX) { *lo = -63; *hi = 63; *v = mx_at(sp)[5 + i]; return 1; }
    if (sec == SEC_STEP) {
        const int16_t *l = step_cfg();
        static const int16_t TGT[4] = {SC(FLT), SC(PIT), SC(AMP), SC(PAN)};
        switch (i) {
        case 0: *lo = -72; *hi = 72; *v = l[SC(STEP0) + (int)step_sel]; return 1;
        case 1: *lo = 0; *hi = 15; *v = l[SC(STEP_MAX)]; return 1;
        case 2: *lo = 0; *hi = l[SC(SYNC)] ? 22 : 1023; *v = l[SC(SYNC)] ? l[SC(NOTE)] : l[SC(RATE)]; return 1;
        default: *hi = step_tgt == 3u ? 63 : 100; *lo = -*hi; *v = l[TGT[step_tgt]]; return 1;
        }
    }
    if (!SECS[sec].n) return 0;
    const prm_t *p = &SECS[sec].p[pg[sec]].p[i];
    if (p->unit == U_NONE) return 0;
    if (p->scope == 4) { *v = prm_get(p); return mfx_range(p->field, lo, hi); }
    *lo = p->lo; *hi = p->hi; *v = prm_get(p);
    return 1;
}
static void fset(uint32_t i, int32_t v)
{
    uint32_t sp = shown_part();
    if (fmode == FM_MIX) {
        if (muted >> i & 1u) mute_level[i] = (uint16_t)v; else cur.p[i][VP_LEVEL] = (int16_t)v;
    } else if (fmode == FM_PERF || sec == SEC_PLAY) {
        int32_t d = v - cur.p[sp][PERF_F[i]];
        for (uint32_t k = 0; k < 4u; k++)
            if (cur.p[k][VP_INCL]) cur.p[k][PERF_F[i]] = (int16_t)clampi(cur.p[k][PERF_F[i]] + d, 0, 1023);
    } else if (sec == SEC_MTX) {
        mx_row = i;
        mx_set(5 + (int)i, v);
        return;
    } else if (sec == SEC_STEP) {
        int16_t *l = step_cfg();
        static const int16_t TGT[4] = {SC(FLT), SC(PIT), SC(AMP), SC(PAN)};
        int16_t *f = i == 0 ? &l[SC(STEP0) + (int)step_sel] : i == 1 ? &l[SC(STEP_MAX)]
                   : i == 2 ? &l[l[SC(SYNC)] ? SC(NOTE) : SC(RATE)] : &l[TGT[step_tgt]];
        *f = (int16_t)v;
        l[SC(NSTEPS)] = 16;
    } else {
        const prm_t *p = &SECS[sec].p[pg[sec]].p[i];
        prm_set(p, p->lo + (v - p->lo) / p->step * p->step);
        return;
    }
    edit_gen++;
    ui_gen++;
}
static void fader(uint32_t i, uint32_t val)
{
    int32_t v, lo, hi, was = fpos[i];
    if (fkey_now() != fkey) { fkey = fkey_now(); fpick[0] = fpick[1] = fpick[2] = fpick[3] = 0; }
    fpos[i] = (int16_t)val;
    fad_gen++;
    if (!ftarget(i, &v, &lo, &hi) || hi <= lo) return;
    int32_t pv = (v - lo) * 127 / (hi - lo), d = (int32_t)val - pv;
    if (!fpick[i]) {                            /* soft takeover: once the fader meets (or crosses) the value */
        if (d * d <= 4 || (was >= 0 && (was - pv) * d <= 0)) fpick[i] = 1;
        else return;
    }
    int32_t nv = lo + ((int32_t)val * (hi - lo) + 63) / 127;
    if (nv != v) fset(i, nv);
}
/* < and >: every page in turn, section after section */
static const uint8_t NAV[] = {SEC_PLAY, SEC_SEL, SEC_EDIT, SEC_MTX, SEC_ENV, SEC_LFO, SEC_STEP, SEC_GLO, SEC_ARP, SEC_MULTI DRUMS(, SEC_DRUMS) TRACK(, SEC_TRACK) DRUMS(, SEC_MIX)};
static uint32_t nav_pages(uint32_t s) { return s == SEC_MTX ? 4u : SECS[s].n ? SECS[s].n : 1u; }
static void nav(int32_t d)
{
    uint32_t at = 0, n = sizeof NAV;
    for (uint32_t k = 0; k < n; k++) if (NAV[k] == sec) at = k;
    if (sec == SEC_SAVE) return;
    int32_t p = (int32_t)(sec == SEC_MTX ? mx_slot : SECS[sec].n ? pg[sec] : 0u) + d;
    uint32_t s = sec;
    if (p < 0) { s = NAV[(at + n - 1u) % n]; p = (int32_t)nav_pages(s) - 1; }
    else if (p >= (int32_t)nav_pages(s)) { s = NAV[(at + 1u) % n]; p = 0; }
    if (s == SEC_MTX) mx_slot = (uint32_t)p; else if (SECS[s].n) pg[s] = (uint32_t)p;
    if (s == SEC_STEP) step_enter();
    else { sec = s; ui_gen++; }
}

static va_patch_t cur_rx;                       /* a .vap from the computer, on its way into the banks */
/* SAVE: the edited patch into the banks, as a new patch or over the one it came from */
static uint8_t rx[17u + 2u * VAZ_NF + 24u];   /* (a record, then its trailers: 'A' 9 bytes, 'M' 10) */
static void do_save(void)
{
    va_patch_t *pp = &cur_rx;                   /* (a copy in the receive buffer, not in use now: muted partials and */
    __builtin_memcpy(pp, &cur, VA_PATCH_BYTES); /* waiting forms as they will be) */
    for (uint32_t i = 0; i < 4u; i++) if (muted >> i & 1u) pp->p[i][VP_LEVEL] = (int16_t)mute_level[i];
    for (uint32_t i = 0; i < 4u; i++)
        if (pend_form[i] >= 0) {
            pp->p[i][VP_OSC_KIND] = (int16_t)(pend_form[i] == 9 ? 1 : pend_form[i] == 10 ? 2 : 0);
            if (pend_form[i] <= 8) pp->p[i][VP_VA_FORM] = pend_form[i];
        }
    for (int i = 0; i < 16; i++) pp->name[i] = save_name[i] ? save_name[i] : ' ';
    uint32_t len = vaz_encode((const uint8_t *)pp->name, (const int16_t *)(void *)((uint8_t *)pp + 20), rx);
    if (__builtin_memcmp(&arp, &ARP0, sizeof arp)) { rx[len] = 'A'; __builtin_memcpy(rx + len + 1u, &arp, 8); len += 9u; }
    len += mfx_trailer(pp, rx + len);           /* (after the arp's: a VARIA before the MFX finds that one) */
    int r = -1;
    int32_t at;
    if (!save_new && sel >= (int32_t)VARIA_N_PRESETS && user_replace((uint32_t)sel - VARIA_N_PRESETS, rx, len) == 0) {
        at = sel;
        r = 0;
    } else {
        r = user_append(rx, len);
        at = (int32_t)(VARIA_N_PRESETS + n_user - 1u);
    }
    save_msg = r == 0 ? 1u : r == -1 ? 3u : 2u;
    if (r == 0) {
        sel = sel_want = at;
        settings.sel = sel;
        settings_changed();
    }
    H->log(r == 0 ? "varia: saved" : r == -1 ? "varia: not saved (the banks are full)" : "varia: not saved (the flash)");
    ui_gen++;
}
static const char NAME_CH[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.#";
static void save_enter(void)
{
    for (int i = 0; i < 16; i++) save_name[i] = cur.name[i];
    save_name[16] = 0;
    if (sel < (int32_t)VARIA_N_PRESETS) {        /* an own patch: a new name for the copy */
        save_name[0] = 'U'; save_name[1] = 'S'; save_name[2] = 'E'; save_name[3] = 'R'; save_name[4] = ' ';
        save_name[5] = (char)('1' + (n_user % 9u));
        for (int i = 6; i < 16; i++) save_name[i] = ' ';
    }
    save_pos = 0;
    save_new = sel < (int32_t)VARIA_N_PRESETS;
    save_msg = 0;
    sec = SEC_SAVE;
    ui_gen++;
}
static void save_knob(uint32_t k, int32_t c)
{
    if (k == 0) save_pos = (uint32_t)clampi((int32_t)save_pos + c, 0, 15);
    else if (k == 1) {
        int32_t n = (int32_t)sizeof NAME_CH - 1, at = 0;
        for (int32_t i = 0; i < n; i++) if (NAME_CH[i] == save_name[save_pos]) at = i;
        save_name[save_pos] = NAME_CH[((at + c) % n + n) % n];
    } else if (k == 2 && sel >= (int32_t)VARIA_N_PRESETS) save_new = c > 0;
    ui_gen++;
}

#if VARIA_DRUMS
/* ---- DRUMS: the page, after MULTI's three (FX: PATCHES, LEVELS, KEYS, then SOUND, SHAPE, MIX, KIT, PATCHES again);
 * EDIT when the keys play the kit (KEYS 5: edit what the keys play), EDIT again its next page. REC is left to the host
 * (record). SELECT or SEL (the next) the instrument, or a pad; KNOB1..4 the page's four, PRESETS the page, ALGORITHM
 * plays the instrument. The faders (PAGE) edit SHAPE on the SOUND page, SOUND on the
 * others: with K5..K8, eight at once on an SMK-37. KIT: K1 a preset kit, K2 turned right loads it (over the kit) */
static uint32_t d_sel, d_pg, d_kit;
enum { DK_LEVEL = VD_NP, DK_CHAR, DK_MAP, DK_KIT, DK_LOAD, DK_NONE };
static const uint8_t DPG[4][4] = {{VD_TYPE, VD_TUNE, VD_DECAY, VD_LEVEL}, {VD_CLICK, VD_TONE, VD_NOISE, VD_DRIVE},
                                  {VD_PAN, DK_LEVEL, DK_CHAR, DK_MAP}, {DK_KIT, DK_LOAD, DK_NONE, DK_NONE}};
static const char *const DPN[4] = {"SOUND", "SHAPE", "MIX", "KIT"};
static int32_t d_get(uint32_t id)
{
    return id < VD_NP ? dcfg.p[d_sel][id] : id == DK_LEVEL ? dcfg.level : id == DK_CHAR ? dcfg.character
         : id == DK_MAP ? dcfg.map : id == DK_KIT ? (int32_t)d_kit : 0;
}
static int32_t d_hi(uint32_t id)
{
    return id == VD_TYPE ? vd_types((int)d_sel) - 1 : id == VD_TUNE ? 88 : id == DK_MAP ? 1 : id == DK_KIT ? VD_NKITS - 1
         : id == DK_NONE ? 0 : 127;
}
static void d_set(uint32_t id, int32_t v)
{
    v = clampi(v, id == VD_TUNE ? 40 : 0, d_hi(id));
    if (id == DK_KIT) d_kit = (uint32_t)v;
    else if (id == DK_LOAD) { if (v > 0) vd_kit_load(&dcfg, (int)d_kit); }
    else if (id < VD_NP) dcfg.p[d_sel][id] = (uint8_t)v;
    else if (id == DK_LEVEL) dcfg.level = (uint8_t)v;
    else if (id == DK_CHAR) dcfg.character = (uint8_t)v;
    else if (id == DK_MAP) dcfg.map = (uint8_t)v;
    if (id != DK_KIT && id != DK_NONE) settings_changed();
    ui_gen++;
}
static void drum_midi(uint32_t note, uint32_t vel)   /* channel 10: plays; on the page a pad picks its instrument */
{
    int s = vd_sound(note, dcfg.map);
    if (s < 0 || !vel) return;
    drum_hit(s, vel);
    if (sec == SEC_DRUMS && (uint32_t)s != d_sel) { d_sel = (uint32_t)s; ui_gen++; }
}
static int drums_btn(uint32_t id)                /* FX, EDIT, SEL on the way to and on the DRUMS page: 1 taken */
{
    uint32_t keys = settings.keys == NPARTS;
    if (id == HB_BTN_SEL && sec == SEC_DRUMS) d_sel = (d_sel + 1u) & 15u;   /* SEL: the next instrument */
#if VARIA_TRACKER
    else if (id == HB_BTN_FX && sec == SEC_DRUMS && d_pg == 3u) sec = SEC_TRACK;   /* KIT: the tracker (HOME: PLAY) */
#else
    else if (id == HB_BTN_FX && sec == SEC_DRUMS && d_pg == 3u) { sec = SEC_MULTI; pg[SEC_MULTI] = 0; }   /* KIT: MULTI */
#endif
    else if (sec == SEC_DRUMS && (id == HB_BTN_FX || (id == HB_BTN_EDIT && keys))) d_pg = (d_pg + 1u) & 3u;
    else if ((id == HB_BTN_FX && sec == SEC_MULTI && pg[SEC_MULTI] == SECS[SEC_MULTI].n - 1u) || (id == HB_BTN_EDIT && keys)) {
        sec = SEC_DRUMS;                        /* MULTI's KEYS page, FX: DRUMS; EDIT while the keys play the kit */
        d_pg = 0;
    } else return 0;
    ui_gen++;
    return 1;
}
static void drums_enc(uint32_t id, int32_t arg)
{
    if (id >= HB_ENC_KNOB1 && id <= HB_ENC_KNOB4) { uint32_t p = DPG[d_pg][id - HB_ENC_KNOB1]; d_set(p, d_get(p) + arg); return; }
    if (id == HB_ENC_ALGORITHM) { drum_hit((int)d_sel, 100); return; }
    if (id == HB_ENC_PRESETS) d_pg = (uint32_t)(((int32_t)d_pg + arg) & 3);
    else d_sel = (uint32_t)(((int32_t)d_sel + arg) & 15);
    ui_gen++;
}
static void drums_fader(uint32_t i, uint32_t val)
{
    uint32_t p = DPG[d_pg ? 0 : 1][i];
    int32_t lo = p == VD_TUNE ? 40 : 0;
    d_set(p, lo + ((int32_t)val * (d_hi(p) - lo) + 63) / 127);
}
static void draw_drums(void);
static void drums_tick(void);
#endif

/* ---- input ------------------------------------------------------------------------------------------------- */
static uint32_t part_of(uint32_t ch) { return (ch & 15u) < NPARTS ? ch & 15u : 0u; }
static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    post_part = part_of(ch);
    post(vel ? E_ON : E_OFF, key & 127u, vel);
    post_part = 0;
}
static void cc(uint32_t ch, uint32_t num, uint32_t val)
{
    /* channel 10: the drums', as the tracker's drum track (not part 1's; the faders' 70..73 are below) */
    TRACK(if ((ch & 15u) == 9u && (num < 70u || num > 73u)) { post_part = NPARTS; post(E_CC, num & 127u, val & 127u); post_part = 0; return; })
    post_part = part_of(ch);
    DRUMS(if (!post_part && sec == SEC_DRUMS && fmode == FM_PAGE && num >= 70u && num <= 73u) { drums_fader(num - 70u, val & 127u); return; })
    if (!post_part && num >= 70u && num <= 73u) fader(num - 70u, val & 127u);   /* (the engine gets them too: a matrix source) */
    post(E_CC, num & 127u, val & 127u);
    post_part = 0;
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (st >= 0xF8u) { midi_rt(st); TRACK(tr_rt(st);) return; }
    if ((st & 0xE0u) == 0x80u && (st & 15u) == 9u && d1 >= 36u && d1 <= 51u && sec == SEC_STEP && !keys_play) {
        /* the step editor: the pads pick the steps, the top row 1 .. 8, the bottom row 9 .. 16 */
        if ((st & 0xF0u) == 0x90u && d2) { step_sel = d1 >= 44u ? d1 - 44u : d1 - 28u; ui_gen++; }
        return;
    }
    DRUMS(if ((st & 0xE0u) == 0x80u && (st & 15u) == 9u) { drum_midi(d1, (st & 0xF0u) == 0x90u ? d2 : 0u); return; })
    switch (st & 0xF0u) {
    case 0x90: note(st & 15u, d1, d2); break;
    case 0x80: note(st & 15u, d1, 0); break;
    case 0xB0: cc(st & 15u, d1, d2); break;
    case 0xE0: post_part = part_of(st); post(E_BEND, d1 & 127u, d2 & 127u); post_part = 0; break;
    case 0xD0: post_part = part_of(st); post(E_AFT, d1 & 127u, 0); post_part = 0; break;
    TRACK(case 0xC0: pc_req[(st & 15u) == 9u ? NPARTS : part_of(st)] = (uint16_t)((d1 & 127u) + 1u); break;)   /* (a part's patch; ch 10: the kit) */
    }
}
static uint32_t key_note(uint32_t k) { return (uint32_t)clampi(53 + (int32_t)k + 12 * (int32_t)octave_k - 24, 0, 127); }
static uint8_t key_on[27], key_pt[27];          /* the note each key's down played (HB_NO_NOTE: none), and its part */
static uint8_t play_pt[128];                    /* the part each of PLAY's notes went to */
static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and steps: a note on the keys' part */
{
    note &= 127u;
    if (vel) play_pt[note] = (uint8_t)settings.keys;
    DRUMS(if (play_pt[note] == NPARTS) { drum_hit(vd_sound(note, dcfg.map), vel); return; })   /* (KEYS 5: the kit) */
    post_part = play_pt[note] | P_DIRECT;       /* (its end: the part it began on, whatever KEYS is now) */
    post(vel ? E_ON : E_OFF, note, vel > 127u ? 127u : vel);
    post_part = 0;
}
static uint32_t edit_held, edit_long, edit_t0;  /* EDIT held 0.6 s: MATRIX (and back) */
static uint32_t arp_held, arp_long, arp_t0;     /* ARP held 0.6 s: its page */
static uint32_t glo_held, glo_long, glo_t0;     /* GLO held 0.6 s: its MFX page */
DRUMS(static uint32_t fx_held, fx_long, fx_t0;)  /* FX held 0.6 s: MIX (SPACE) */
static void goto_sec(uint32_t s)
{
    if (s == SEC_SAVE) { save_enter(); return; }
    sec = s;
    ui_gen++;
}
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev), kind = HB_EV_KIND(ev);
    DRUMS(if (kind == HB_EV_BTN_UP && id == HB_BTN_FX) fx_held = 0;)   /* (wherever it is let go: the tracker's page too) */
#if VARIA_TRACKER                               /* the tracker's page: its controls (docs/TRACKER.md), but HOME (back to
                                                 * PLAY), OCT- / OCT+ (the keys) and the SMK-37's own buttons (< >) */
    if (sec == SEC_TRACK && (kind == HB_EV_ENC || ((kind == HB_EV_BTN_DOWN || kind == HB_EV_BTN_UP) && id != HB_BTN_HOME
                                                   && id != HB_BTN_OCT_DOWN && id != HB_BTN_OCT_UP && id < HB_BTN_KNOB_BANK))) {
        if (kind == HB_EV_BTN_DOWN && id == HB_BTN_FX && !t_ed) {   /* FX (not editing):
                                                 * on round the pages, to MULTI (as from DRUMS' KIT to here) */
            sec = SEC_MULTI; pg[SEC_MULTI] = 0; ui_gen++;
            return;
        }
        if (id == HB_BTN_EDIT && t_sv && !t_ed && kind != HB_EV_ENC) return;   /* (the song's order: changed with REC on only) */
        if (kind == HB_EV_BTN_DOWN && id == HB_BTN_GLO) t_sv ^= 1u;   /* (its song view, its editing, followed) */
        if (kind == HB_EV_BTN_DOWN && id == HB_BTN_REC) t_ed ^= 1u;
        tr_ui(ev, arg);
        return;
    }
#endif
    if (kind == HB_EV_KEY_DOWN || kind == HB_EV_KEY_UP) {
        if (id >= 27u) return;
        if (kind == HB_EV_KEY_UP) {             /* what its down played, on its part, whatever changed since */
            if (key_on[id] != HB_NO_NOTE DRUMS(&& key_pt[id] != NPARTS)) { post_part = key_pt[id]; post(E_OFF, key_on[id], 0); post_part = 0; }
            key_on[id] = HB_NO_NOTE;
            return;
        }
        if (sec == SEC_STEP && !keys_play && id < 16u) {   /* the step editor: the 16 lowest keys pick a step */
            step_sel = id; ui_gen++;
            return;
        }
        {   /* its note asked of the host (TRANSPOSE, PLAY's scale lock; HB_NO_NOTE: PLAY's arpeggio took it) */
            uint32_t vel = arg > 0 ? (uint32_t)arg : 100u;
            key_on[id] = (uint8_t)hb_key_note(H, key_note(id), id, vel);
            key_pt[id] = settings.keys;
            TRACK(if (sec == SEC_TRACK) {   /* (the tracker's page: the keys play the track's part, and write its cells) */
                key_pt[id] = (uint8_t)(tr_e_tr < NPARTS ? tr_e_tr : NPARTS);
                if (key_on[id] != HB_NO_NOTE) tr_key(TCH[tr_e_tr], key_on[id], vel);
            })
            DRUMS(if (key_pt[id] == NPARTS) { if (key_on[id] != HB_NO_NOTE) drum_hit(vd_sound(key_on[id], dcfg.map), vel); return; })
            if (key_on[id] != HB_NO_NOTE) { post_part = key_pt[id]; post(E_ON, key_on[id], vel); post_part = 0; }
        }
        return;
    }
    if (kind == HB_EV_KEY_PRESSURE) return;
    if (kind == HB_EV_BTN_DOWN) {
        switch (id) {
        case HB_BTN_OCT_DOWN: if (octave_k > 0u) octave_k--; ui_gen++; return;
        case HB_BTN_OCT_UP: if (octave_k < 4u) octave_k++; ui_gen++; return;
        case HB_BTN_SEL: DRUMS(if (drums_btn(id)) return;) if (sec == SEC_SEL) psel = (psel + 1u) % 5u; goto_sec(SEC_SEL); ui_gen++; return;
        case HB_BTN_EDIT: edit_held = 1; edit_long = 0; edit_t0 = H->ms(); return;   /* (on its release, or held) */
        case HB_BTN_KNOB_BANK: psel = (psel + 1u) % 5u; ui_gen++; return;
        case HB_BTN_FADER_BANK: fmode = (fmode + 1u) % 3u; fad_gen++; return;
        case HB_BTN_LEFT: nav(-1); return;
        case HB_BTN_RIGHT: nav(1); return;
        case HB_BTN_ENV: if (sec == SEC_ENV) pg[SEC_ENV] = (pg[SEC_ENV] + 1u) % SECS[SEC_ENV].n; goto_sec(SEC_ENV); return;
        case HB_BTN_GLO:
            glo_held = 1; glo_long = 0; glo_t0 = H->ms();
            if (sec == SEC_GLO) pg[SEC_GLO] = (pg[SEC_GLO] + 1u) % SECS[SEC_GLO].n;
            goto_sec(SEC_GLO);
            return;
        case HB_BTN_LFO:
            if (sec == SEC_LFO) step_enter();   /* LFO twice: the step editor */
            else goto_sec(SEC_LFO);
            return;
        case HB_BTN_SAVE: if (sec == SEC_SAVE) do_save(); else goto_sec(SEC_SAVE); return;
        case HB_BTN_PLAY:
            if (sec == SEC_STEP) { keys_play ^= 1u; ui_gen++; }   /* the step editor's keys: steps / notes */
            TRACK(else if (sec == SEC_PLAY && !splash()) { if (tr_run || tr_has_song()) tr_song_key(); })   /* the song: from the top / stopped */
            else goto_sec(SEC_PLAY);
            return;
        case HB_BTN_FX:                         /* MULTI: the parts; again: its next page (DRUMS: after KEYS) */
            DRUMS(fx_held = 1; fx_long = 0; fx_t0 = H->ms();   /* (held 0.6 s: MIX) */
                  if (sec == SEC_MIX) { pg[SEC_MIX] = (pg[SEC_MIX] + 1u) % SECS[SEC_MIX].n; ui_gen++; return; }
                  if (drums_btn(id)) return;)
            if (sec == SEC_MULTI) pg[SEC_MULTI] = (pg[SEC_MULTI] + 1u) % SECS[SEC_MULTI].n;
            goto_sec(SEC_MULTI);
            return;
        case HB_BTN_SEQ:                        /* the step editor: the LFO's sync on / off */
            if (sec == SEC_STEP) { int16_t *l = step_cfg(); l[SC(SYNC)] ^= 1; edit_gen++; ui_gen++; }
            return;
        case HB_BTN_ARP: arp_held = 1; arp_long = 0; arp_t0 = H->ms(); return;   /* (on its release, or held) */
        }
        return;
    }
    if (kind == HB_EV_BTN_UP) {
        if (id == HB_BTN_HOME) goto_sec(SEC_PLAY);   /* a short HOME: back to PLAY (held: the host's picker) */
        if (id == HB_BTN_EDIT && edit_held && !edit_long DRUMS(&& !drums_btn(id))) {   /* a short EDIT: its next page (MATRIX: the next slot) */
            if (sec == SEC_MTX) { mx_slot = (mx_slot + 1u) & 3u; ui_gen++; }
            else { if (sec == SEC_EDIT) pg[SEC_EDIT] = (pg[SEC_EDIT] + 1u) % SECS[SEC_EDIT].n; goto_sec(SEC_EDIT); }
        }
        if (id == HB_BTN_EDIT) edit_held = 0;
        if (id == HB_BTN_ARP && arp_held && !arp_long) {   /* ARP: on; on: its page; on its page: off */
            if (!arp.on) arp.on = 1;
            else if (sec != SEC_ARP) goto_sec(SEC_ARP);
            else { arp.on = 0; arp_reset = 1; }
            ui_gen++;
        }
        if (id == HB_BTN_ARP) arp_held = 0;
        if (id == HB_BTN_GLO) glo_held = 0;
        DRUMS(if (id == HB_BTN_FX) fx_held = 0;)
        return;
    }
    if (kind != HB_EV_ENC) return;
    DRUMS(if (sec == SEC_DRUMS) { drums_enc(id, arg); return; })
    if (id >= HB_ENC_KNOB1 && id <= HB_ENC_KNOB4) {
        uint32_t k = id - HB_ENC_KNOB1;
        if (sec == SEC_PLAY) play_knob(k, arg);
        else if (sec == SEC_MTX) mx_knob(k, arg);
        else if (sec == SEC_STEP) step_knob(k, arg);
        else if (sec == SEC_SAVE) save_knob(k, arg);
        else {
            const prm_t *p = &SECS[sec].p[pg[sec]].p[k];
            if (p->unit != U_NONE) prm_set(p, prm_get(p) + arg * p->step);
        }
        return;
    }
    if (id == HB_ENC_ALGORITHM) {
        if (sec == SEC_LFO) lfo_n ^= 1u;
        else if (sec == SEC_MTX) mx_row = (uint32_t)clampi((int32_t)mx_row + (arg > 0 ? 1 : -1), 0, 3);
        else if (sec == SEC_STEP) step_tgt = (step_tgt + (arg > 0 ? 1u : 3u)) & 3u;
        ui_gen++;
        return;
    }
    if (sec == SEC_PLAY || (id == HB_ENC_SELECT && sec == SEC_SAVE)) {
        if (sec == SEC_SAVE) return;
        int32_t n = (int32_t)n_patches(), i = ((sel_want + arg) % n + n) % n;
        start_patch((uint32_t)i);
        settings.sel = i;
        settings_changed();
        return;
    }
    if (id == HB_ENC_PRESETS && sec == SEC_MTX) { mx_slot = (uint32_t)(((int32_t)mx_slot + arg) % 4 + 4) % 4; ui_gen++; return; }
    if (id == HB_ENC_PRESETS && SECS[sec].n) { pg[sec] = (uint32_t)(((int32_t)pg[sec] + arg) % SECS[sec].n + SECS[sec].n) % SECS[sec].n; ui_gen++; return; }
    if (id == HB_ENC_SELECT) {
        if (sec == SEC_STEP) step_sel = (uint32_t)(((int32_t)step_sel + arg) % 16 + 16) % 16;
        else psel = (uint32_t)(((int32_t)psel + arg) % 5 + 5) % 5;
        ui_gen++;
    }
}

/* what the computer sends (tools/dock.py send, send.py): B [size][arg], D [at][bytes]..., E.
 *   a .vap (VAP1 or VAP2): kept in the banks as a new patch, played
 *   a VAZP pack ("VAZP", then [varint length][record]...): the banks' whole set, in its place, streamed bank by bank */
static struct { uint32_t size, got, mode, st, need, rl, rn, shift, b, count; int err; } rxs;
static void pack_flush(void)                    /* the bank being filled: written */
{
    if (!zb.count) return;
    if (bank_write(rxs.b) != 0) rxs.err = 6;
    bank_n[rxs.b] = (uint8_t)zb.count;
    rxs.b++;
    zb.count = 0; zb.used = 0; zb.magic = ZB_MAGIC;
}
static void pack_byte(uint8_t c)
{
    if (rxs.st == 0) {                          /* a record's length */
        rxs.rl |= (uint32_t)(c & 0x7Fu) << rxs.shift;
        rxs.shift += 7u;
        if (c & 0x80u) return;
        if (rxs.rl < 17u || rxs.rl > sizeof rx) { rxs.err = 4; return; }
        rxs.st = 1; rxs.rn = 0;
        return;
    }
    rx[rxs.rn++] = c;
    if (rxs.rn < rxs.rl) return;
    rxs.st = 0; rxs.shift = 0;
    uint8_t vl[5];
    uint32_t nv = wr_varint(vl, rxs.rl);
    if (zb.used + nv + rxs.rl > sizeof zb.d) pack_flush();
    if (rxs.b >= NBANK || rxs.count >= USER_MAX) { rxs.err = 5; rxs.rl = 0; return; }
    __builtin_memcpy(zb.d + zb.used, vl, nv);
    __builtin_memcpy(zb.d + zb.used + nv, rx, rxs.rl);
    zb.used = (uint16_t)(zb.used + nv + rxs.rl);
    zb.count++;
    rxs.count++;
    rxs.rl = 0;
}
static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
#define V1_BYTES (VA_PATCH_BYTES_V2 - 8u)
static int data(const uint8_t *p, uint32_t n)
{
    if (!n) return 1;
    if (p[0] == HB_FILE_BEGIN) {
        if (n < 9u) return 3;
        __builtin_memset(&rxs, 0, sizeof rxs);
        rxs.size = rd32(p + 1);
        return 0;
    }
    if (p[0] == HB_FILE_DATA) {
        uint32_t at = n >= 5u ? rd32(p + 1) : ~0u, k = n - 5u, i = 0;
        if (at + k == rxs.got && at < rxs.got && k) return 0;   /* the last frame again (its answer was lost): taken already */
        if (at != rxs.got || k > rxs.size - at) return 4;
        if (at == 0u && k >= 4u) {
            if (p[5] == 'V' && p[6] == 'A' && p[7] == 'Z' && p[8] == 'P') {
                rxs.mode = 2;                   /* a pack: the banks from the first */
                zb_at = -1; zb.magic = ZB_MAGIC; zb.count = 0; zb.used = 0;
                i = 4;
            } else if (p[5] == 'V' && p[6] == 'A' && p[7] == 'P'
                       && (rxs.size == VA_PATCH_BYTES || rxs.size == VA_PATCH_BYTES_V2 || rxs.size == V1_BYTES)) {
                rxs.mode = 1;
                __builtin_memset(&cur_rx, 0, sizeof cur_rx);   /* (a VAP2 or VAP1: MFX off) */
            } else return 3;
        }
        if (rxs.mode == 1) __builtin_memcpy((uint8_t *)&cur_rx + at, p + 5, k);
        else for (; i < k && !rxs.err; i++) pack_byte(p[5 + i]);
        rxs.got += k;
        return rxs.err;
    }
    if (p[0] != HB_FILE_END) return 1;
    if (rxs.got != rxs.size) return 7;
    if (rxs.mode == 2) {                        /* the pack's last bank; every one after it emptied */
        pack_flush();
        zb.count = 0; zb.used = 0;
        /* (every bank after the pack's given back, whatever VARIA believed it held: a bank left by an earlier
         * send, an older build or a save is gone too - the pack replaces all; then the count read from the banks) */
        for (uint32_t b = rxs.b; b < NBANK; b++) {
            if (bank_read(b) == 0 || bank_n[b]) { zb.count = 0; zb.used = 0; bank_write(b); }
            bank_n[b] = 0;
        }
        zb_at = -1;
        user_scan();
        zb_at = -1;
        if (n_user != rxs.count) H->log_u32("varia: pack: patches sent", rxs.count);
        H->log_u32("varia: pack in, patches", n_user);
        for (int k = 1; k < NPARTS; k++) ploaded[k] = -1;
        if (n_user) start_patch(VARIA_N_PRESETS);
        ui_gen++;
        return rxs.err;
    }
    uint8_t *v = (uint8_t *)&cur_rx;            /* a .vap: VAP1 grows its common part by the four fields */
    if (rxs.size != VA_PATCH_BYTES) __builtin_memset(cur_rx.x, 0, sizeof cur_rx.x);
    if (v[3] == '1') {
        uint32_t common = 20u + 2u * (VC_N - 4u);
        __builtin_memmove(v + common + 8u, v + common, V1_BYTES - common);
        __builtin_memset(v + common, 0, 8u);
    }
    uint32_t len = vaz_encode(v + 4, (const int16_t *)(void *)(v + 20), rx);
    len += mfx_trailer(&cur_rx, rx + len);
    int r = user_append(rx, len);
    if (r == 0) start_patch(VARIA_N_PRESETS + n_user - 1u);
    H->log(r == 0 ? "varia: patch in, kept" : "varia: patch in, not kept (the banks)");
    ui_gen++;
    return r == 0 ? 0 : r == -1 ? 5 : 6;
}

/* ---- the screen ---------------------------------------------------------------------------------------------- */
static char *put_f(char *s, float v, const char *unit)   /* 3 significant digits, k above 1000 */
{
    int32_t k = 0;
    if (v >= 1000.0f) { v /= 1000.0f; k = 1; }
    if (v < 0.0f) { *s++ = '-'; v = -v; }
    if (v >= 100.0f) s = put_int(s, (int32_t)(v + 0.5f), 0);
    else if (v >= 10.0f) { int32_t t = (int32_t)(v * 10.0f + 0.5f); s = put_int(s, t / 10, 0); *s++ = '.'; s = put_int(s, t % 10, 0); }
    else { int32_t t = (int32_t)(v * 100.0f + 0.5f); s = put_int(s, t / 100, 0); *s++ = '.'; *s++ = (char)('0' + t / 10 % 10); *s++ = (char)('0' + t % 10); *s = 0; }
    if (k) *s++ = 'k';
    *s = 0;
    return cat(s, unit);
}
static const char *const AMODES[7] = {"UP", "DOWN", "UP-DN", "UP-DN2", "RANDOM", "PLAYED", "CHORD"};
static const char *const ARATES[6] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
static const char *const FORMS[11] = {"SAW", "SQR", "TRI", "SIN", "RAMP", "SAWPLS", "TRI2", "TRI3", "SIN2", "SSAW", "NOISE"};
static const char *const VCFS[4] = {"VCF1", "JP", "MG", "P5"};
static const char *const SVFS[7] = {"OFF", "LPF", "BPF", "HPF", "PKG", "LPF2", "LPF3"};
static const char *const LFORMS[11] = {"SIN", "TRI", "SAWUP", "SAWDN", "SQR", "RND", "TRP", "S&H", "CHS", "VSIN", "STEP"};
static const char *const NOTES[23] = {"1/64T", "1/64", "1/32T", "1/32", "1/16T", "1/32.", "1/16", "1/8T", "1/16.", "1/8",
                                      "1/4T", "1/8.", "1/4", "1/2T", "1/4.", "1/2", "1T", "1/2.", "1", "2T", "1.", "2", "4"};
static const char *const FADES[4] = {"ON-IN", "ONOUT", "OFFIN", "OFOUT"};
static const char *const PAIRS[5] = {"OFF", "SYNC", "RING", "XMOD", "XMOD2"};
static const char *const MCURVES[3] = {"SOFT", "HARD", "TUBE"};
static const char *const MSHAPES[4] = {"SIN", "TRI", "SQR", "SAW"};
static void mfx_fmt(char *s, int f, int32_t v)  /* an MFX field's value as the screen shows it */
{
    const va_mfx_prm_t *q = mfx_prm(f);
    if (f == VX_MFX_TYPE) { cat(s, va_mfx_name[clampi(v, 0, VA_MFX_N - 1)]); return; }
    if (!q) { s[0] = 0; return; }
    switch (q->unit) {
    case MU_PCT: cat(put_int(s, (v * 100 + 63) / 127, 0), "%"); return;
    case MU_SIGN: put_int(s, v, 1); return;
    case MU_RATE:                               /* (SYNC on: the note value rules) */
        if (cur.x[VX_MFX_P4] && va_mfx_prm[mfx_type(&cur)][3].unit == MU_SYNC) { cat(s, "SYNC"); return; }
        put_f(s, va_mfx_rate_hz((int)v), "Hz");
        return;
    case MU_SYNC: cat(s, v ? NOTES[clampi(v - 1, 0, 22)] : "OFF"); return;
    case MU_PHZ: put_f(s, va_mfx_phaser_hz((int)v), "Hz"); return;
    case MU_CMS: put_f(s, va_mfx_chorus_ms((int)v), "ms"); return;
    case MU_FMS: put_f(s, va_mfx_flanger_ms((int)v), "ms"); return;
    case MU_CURVE: cat(s, MCURVES[clampi(v, 0, 2)]); return;
    case MU_SHAPE: cat(s, MSHAPES[clampi(v, 0, 3)]); return;
    case MU_BITS: put_int(s, v, 0); return;
    case MU_SRATE: put_f(s, 44100.0f / (float)(v < 1 ? 1 : v), "Hz"); return;
    case MU_RFREQ:                              /* (TRACK on: a ratio to the note) */
        if (cur.x[VX_MFX_P3]) { put_f(cat(s, "x"), va_mfx_ring_ratio((int)v), ""); return; }
        put_f(s, va_mfx_ring_hz((int)v), "Hz");
        return;
    case MU_ONOFF: cat(s, v ? "ON" : "OFF"); return;
    default: put_int(s, v, 0); return;
    }
}
static void fmt(char *s, const prm_t *p, int32_t v)
{
    uint32_t i = shown_part();
    const int16_t *c = cur.p[i];
    switch (p->unit) {
    case U_SIGN: put_int(s, v, 1); return;
    case U_HZ: put_f(s, va_unit_cutoff_hz(c[VP_FMODE] ? c[VP_VCF_TYPE] : 0, v), "Hz"); return;
    case U_TA: put_f(s, va_unit_env_s(c[VP_ADSR] ? 1 : 0, v), "s"); return;
    case U_TT: put_f(s, va_unit_env_s(2, v), "s"); return;
    case U_TR: put_f(s, va_unit_env_s(3, v), "s"); return;
    case U_TPF: put_f(s, va_unit_env_s(4, v), "s"); return;
    case U_LFOHZ: {
        const int16_t *l = &c[VP_LFO1_FORM + (int)lfo_n * VP_LFO2_OFS];
        if (l[SC(SYNC)]) { cat(s, "SYNC"); return; }
        put_f(s, va_unit_lfo_hz(v, 0, 0), "Hz");
        return;
    }
#if VARIA_DRUMS
    case U_DIV: {                               /* (too long for the delay's line at this tempo: what plays, in brackets) */
        int32_t d = clampi(v, 0, VS_NDIV - 1), q = va_space_div((int)d, play_bpm());
        if (q == d) cat(s, vs_div_name[d]); else cat(cat(cat(s, "("), vs_div_name[q]), ")");
        return;
    }
#endif
    case U_PAN: if (!v) { cat(s, "C"); return; } s = cat(s, v < 0 ? "L" : "R"); put_int(s, v < 0 ? -v : v, 0); return;
    case U_ONOFF: cat(s, v ? "ON" : "OFF"); return;
    case U_AMODE: cat(s, AMODES[clampi(v, 0, 6)]); return;
    case U_ARATE: cat(s, ARATES[clampi(v, 0, 5)]); return;
    case U_PCT: cat(put_int(s, v, 0), "%"); return;
    case U_PATCH: patch_label(s, v); return;
    case U_AVEL: cat(s, v == 1 ? "FIXED" : v == 2 ? "ACCENT" : "PLAYED"); return;
    case U_DB: cat(put_int(s, 6 * (v - 2), 1), "dB"); return;   /* (the engine's gain: 2^(GAIN - 2)) */
    case U_FORM: cat(s, FORMS[clampi(v, 0, 10)]); if (pend_form[i] >= 0) { char *e = s; while (*e) e++; cat(e, "*"); } return;
    case U_FTYPE: cat(s, c[VP_FMODE] ? VCFS[clampi(v, 0, 3)] : SVFS[clampi(v, 0, 6)]); return;
    case U_MODE: cat(s, v ? "VCF" : "SVF"); return;
    case U_SLOPE: cat(s, v == 2 ? "-12" : v == 3 ? "-18" : "-24"); return;
    case U_NOTE: cat(s, NOTES[clampi(v, 0, 22)]); return;
    case U_FADE: cat(s, FADES[clampi(v, 0, 3)]); return;
    case U_LFORM: cat(s, LFORMS[clampi(v, 0, 10)]); return;
    case U_PAIR: cat(s, PAIRS[clampi(v, 0, 4)]); return;
    case U_BPM: put_int(s, v, 0); return;
    case U_LFOPIT: put_f(s, va_unit_lfo_pitch(v), "st"); return;
    case U_PENV: put_f(s, va_unit_penv_semis(v), "st"); return;
    case U_PART: if (v >= 4) cat(s, "ALL"); else put_int(s, v + 1, 0); return;
    case U_MUTE: cat(s, psel >= 4u ? "-" : v ? "MUTED" : "ON"); return;
    case U_NONE: s[0] = 0; return;
    DRUMS(case U_KEYS: if (v > NPARTS) cat(s, "DRUMS"); else put_int(s, v, 0); return;)
    case U_MFX: mfx_fmt(s, p->field, v); return;
    default: put_int(s, v, 0); return;
    }
}

#define COL_HEAD HB_RGB(120, 200, 255)
#define COL_DIM HB_RGB(110, 110, 110)
#define COL_WARN HB_RGB(255, 160, 60)
static uint8_t head_keep;                       /* 1: the FILTER page's strip (4..235 x 45..62) is drawn over at once */
static void draw_head(const char *title)
{
    char b[48], *e = b;
    e = cat(e, SECS[sec].name);
    e = cat(e, "  ");
    e = cat(e, title);
    if (!head_keep) H->fill(0, HB_TOP, 240, 40, 0);
    else {                                      /* (all but the strip's box: it stays up until its new one) */
        H->fill(0, HB_TOP, 240, 45 - HB_TOP, 0);
        H->fill(0, 45, 4, 18, 0);
        H->fill(236, 45, 4, 18, 0);
        H->fill(0, 63, 240, HB_TOP + 40 - 63, 0);
    }
    H->text(4, HB_TOP + 2, 180, 0, b, COL_HEAD, 0);
    e = cat(b, psel >= 4u ? "ALL" : "P");
    if (psel < 4u) put_int(e, (int32_t)psel + 1, 0);
    H->text(180, HB_TOP + 2, 56, 0, b, (psel < 4u && (muted >> psel & 1u)) ? COL_WARN : 0xFFFFu, 2);
    if (state != S_PLAY || ext_busy >= 0) H->text(4, HB_TOP + 20, 232, 0, "LOADING", COL_WARN, 0);
}
static void draw_params(const page_t *pgp)
{
    char b[24];
    H->fill(0, 168, 240, 48, 0);
    for (int k = 0; k < 4; k++) {
        const prm_t *p = &pgp->p[k];
        if (p->unit == U_NONE) continue;
        fmt(b, p, prm_get(p));
        H->text(k * 60, 170, 60, 0, p->name, COL_DIM, 1);
        H->text(k * 60, 192, 60, 0, b, 0xFFFFu, 1);
    }
}
static void draw_env(uint32_t which)            /* the envelope's shape: times on the table's seconds, levels */
{
    uint32_t i = shown_part();
    const int16_t *c = cur.p[i];
    int adsr = c[VP_ADSR] != 0;
    float t[4], L[5], top = which == 3 ? 511.0f : 1023.0f, total = 0.0f;
    int16_t T0 = which == 1 ? VP_AENV_T1 : which == 2 ? VP_FENV_T1 : VP_PENV_T1;
    for (int k = 0; k < 4; k++) {
        int kind = which == 1 ? (k == 0 ? (adsr ? 1 : 0) : k == 3 ? 3 : 2) : (k == 0 && adsr ? 1 : 4);
        t[k] = adsr && k == 1 ? 0.0f : va_unit_env_s(kind, c[T0 + k]);
    }
    if (which == 1) { L[0] = 0; L[1] = adsr ? top : c[VP_AENV_L1]; L[2] = adsr ? top : c[VP_AENV_L2]; L[3] = c[VP_AENV_L3]; L[4] = 0; }
    else {
        int16_t L0i = which == 2 ? VP_FENV_L0 : VP_PENV_L0;
        for (int k = 0; k < 5; k++) L[k] = (float)c[L0i + k];
        if (adsr) { L[0] = 0; L[1] = L[2] = top; L[4] = 0; }
    }
    float hold = 0.25f * (t[0] + t[1] + t[2]) + 0.1f;   /* a sustain to draw */
    total = t[0] + t[1] + t[2] + hold + t[3];
    if (total <= 0.0f) total = 1.0f;
    const int W = 232, Hh = 96;
    float lo = which == 3 ? -top : 0.0f;
    H->cv_begin(W, Hh, 0);
    if (which == 3) H->cv_line(0, Hh / 2, W - 1, Hh / 2, HB_RGB(40, 40, 40));
    float x = 0.0f, px = 0.0f, py = (float)(Hh - 1) - (L[0] - lo) / (top - lo) * (float)(Hh - 1);
    float seg[5] = {t[0], t[1], t[2], hold, t[3]};
    int lv[5] = {1, 2, 3, 3, 4};
    for (int k = 0; k < 5; k++) {
        x += seg[k] / total * (float)(W - 1);
        float y = (float)(Hh - 1) - (L[lv[k]] - lo) / (top - lo) * (float)(Hh - 1);
        H->cv_line((int32_t)px, (int32_t)py, (int32_t)x, (int32_t)y, k == 3 ? COL_DIM : COL_HEAD);
        px = x; py = y;
    }
    H->cv_blit(4, 66);
}
/* EDIT's filter pages: how the filter works, drawn when a value (or the note) changes, never in render():
 *  - a strip: the signal's path through this model (OSC, HPF, the ladder's four stages and the tap the slope takes, its
 *    feedback k; or the state-variable filter's outputs: which this type takes), and the model's name;
 *  - the response (va_filter_curve: the engine's model at its coefficients) on 20 Hz .. 20 kHz, -48 .. +24 dB, filled
 *    by level; above 0 dB (the resonance) in a hot colour, the peak's dB marked;
 *  - the last played note's harmonics (va_harmonics: the oscillator's own) as bars: dim the level they come in with,
 *    bright what the filter passes, hot what it lifts;
 *  - the cutoff with its handle and Hz, the slope (dB/oct) beside its edge, the HPF's low cut shaded.
 * VF_*: each part can be left out of a build (the code space: see README) */
#ifndef VF_FLOW
#define VF_FLOW 1
#endif
#ifndef VF_BARS
#define VF_BARS 1
#endif
#ifndef VF_FILL
#define VF_FILL 1
#endif
#ifndef VF_MARKS
#define VF_MARKS 1                              /* the cutoff's handle and Hz, the peak's dB, the slope, the HPF's shade */
#endif
#define CV_W 232
#define CV_H 96
#define CV_N 117                                /* the curve's points: every 2 px */
#define DB_TOP 24.0f
#define DB_SPAN 72.0f
static uint8_t cv_y[CV_W];
static int8_t cv_db[CV_W];
#if VF_BARS
static int8_t bar_raw[CV_W], bar_flt[CV_W];     /* a column's strongest harmonic, dB (-128: none) */
static volatile uint32_t note_gen;              /* render(): a note-on (the bars' note) */
static volatile uint8_t bar_note = 48;          /* the last note played (C3 until one is) */
#endif
static float lg(float hz) { return (va_log2(hz) - 4.32192809f) * (1.0f / 9.96578428f); }   /* 20 Hz .. 20 kHz: 0..1 */
static int32_t hz_x(float hz) { return (int32_t)(lg(hz) * (float)(CV_W - 1) + 0.5f); }
static int32_t db_y(float db)
{
    float y = (DB_TOP - db) * ((float)(CV_H - 1) / DB_SPAN);
    return (int32_t)(y < 0.0f ? 0.0f : y > (float)(CV_H - 1) ? (float)(CV_H - 1) : y + 0.5f);
}
static int filter_page(void) { return sec == SEC_EDIT && (pg[SEC_EDIT] == 2u || pg[SEC_EDIT] == 3u); }
static void curve_compute(void)
{
    static float hz[CV_N], db[CV_N];
    const int16_t *c = cur.p[shown_part()];
    for (int i = 0; i < CV_N; i++) hz[i] = 20.0f * va_exp2((float)i * (9.96578428f / (float)(CV_N - 1)));
    va_filter_curve(c, (float)c[VP_CUTOFF], -1.0f, hz, CV_N, db);
    for (int x = 0; x < CV_W; x++) {            /* (between two points: the line between them) */
        int i = x >> 1;
        float d = (x & 1) && i + 1 < CV_N ? 0.5f * (db[i] + db[i + 1]) : db[i];
        cv_db[x] = (int8_t)(d < -127.0f ? -127.0f : d > 127.0f ? 127.0f : d);
        cv_y[x] = (uint8_t)db_y(d);
    }
#if VF_BARS
    static float hd[160], hf[160], hh[160];
    float f0 = 440.0f * va_exp2(((float)bar_note - 69.0f) / 12.0f);
    int n = va_harmonics(c, (float)bar_note, hd, 160);
    for (int k = 0; k < n; k++) hf[k] = f0 * (float)(k + 1);
    va_filter_curve(c, (float)c[VP_CUTOFF], -1.0f, hf, n, hh);
    for (int x = 0; x < CV_W; x++) bar_raw[x] = bar_flt[x] = -128;
    for (int k = 0; k < n && hf[k] < 20000.0f; k++) {
        int32_t x = hz_x(hf[k]);
        if (x < 0 || x >= CV_W || hd[k] < -60.0f) continue;
        float r = hd[k], f = hd[k] + hh[k];
        if (r > (float)bar_raw[x]) bar_raw[x] = (int8_t)r;
        if (f > (float)bar_flt[x]) bar_flt[x] = (int8_t)(f < -127.0f ? -127.0f : f > 127.0f ? 127.0f : f);
    }
#endif
}
static void draw_curve(void)
{
    const int16_t *c = cur.p[shown_part()];
    char b[16];
    int vcf = c[VP_FMODE] == 1, type = vcf ? c[VP_VCF_TYPE] & 3 : c[VP_SVF_TYPE];
    int32_t y0 = db_y(0.0f), xc = hz_x(va_unit_cutoff_hz(vcf ? type : 0, c[VP_CUTOFF]));
    H->cv_begin(CV_W, CV_H, 0);
#if VF_MARKS
    if (vcf && c[VP_HPF_CUTOFF] > 0) {          /* the HPF's low cut (its corner, as the engine sets it) */
        float hhz = va_unit_hpf_hz(c[VP_HPF_CUTOFF]);
        H->cv_rect(0, 0, hz_x(hhz), CV_H, HB_RGB(48, 16, 24));
    }
#endif
    static const float GRID[3] = {100.0f, 1000.0f, 10000.0f};
    for (int g = 0; g < 3; g++) { int32_t x = hz_x(GRID[g]); H->cv_line(x, 0, x, CV_H - 1, HB_RGB(40, 40, 48)); }
    H->cv_line(0, db_y(-24.0f), CV_W - 1, db_y(-24.0f), HB_RGB(28, 28, 36));
    int32_t px = 0, pk = -127;
    for (int32_t x = 0; x < CV_W; x++) {
        int d = cv_db[x];
        if (d > pk) { pk = d; px = x; }
#if VF_FILL                                     /* under the curve: brighter where it passes, fading below */
        if (d > -48) {
            int t = d >= 0 ? 8 : (d + 48) / 6;  /* (9 steps: no banding to speak of in RGB565) */
            H->cv_line(x, cv_y[x], x, CV_H - 1, HB_RGB(0, 24 + 9 * t, 48 + 16 * t));
        }
#endif
    }
    H->cv_line(0, y0, CV_W - 1, y0, HB_RGB(90, 90, 100));      /* 0 dB */
#if VF_BARS
    for (int32_t x = 0; x < CV_W; x++) {
        if (bar_raw[x] == -128) continue;
        int32_t yr = db_y((float)bar_raw[x]), yf = db_y((float)bar_flt[x]);
        if (yf >= yr) {                         /* cut: the part eaten dim, what passes bright */
            H->cv_line(x, yr, x, yf, HB_RGB(110, 110, 130));
            if (yf < CV_H - 1) H->cv_line(x, yf, x, CV_H - 1, HB_RGB(230, 250, 255));
        } else {                                /* lifted: the lift hot */
            H->cv_line(x, yr, x, CV_H - 1, HB_RGB(230, 250, 255));
            H->cv_line(x, yf, x, yr, HB_RGB(255, 150, 40));
        }
    }
#endif
    for (int32_t x = 1; x < CV_W; x++)          /* the curve; above 0 dB hot */
        H->cv_line(x - 1, cv_y[x - 1], x, cv_y[x], cv_db[x] > 0 ? (cv_db[x] > 9 ? HB_RGB(255, 70, 40) : HB_RGB(255, 170, 40)) : COL_HEAD);
#if VF_MARKS
    H->cv_line(xc, 6, xc, CV_H - 1, HB_RGB(150, 110, 40));      /* the cutoff, its handle, its Hz */
    H->cv_rect(xc - 2, 0, 5, 5, HB_RGB(255, 190, 60));
    H->cv_rect(xc - 1, 1, 3, 3, 0);
    put_f(b, va_unit_cutoff_hz(vcf ? type : 0, c[VP_CUTOFF]), "Hz");
    {
        int32_t w = H->text_w(0, b), tx = xc + 5 + w < CV_W ? xc + 5 : xc - 4 - w;
        H->cv_text(tx, 0, 0, b, HB_RGB(255, 190, 60));
    }
    if (pk > 1) {                               /* the resonance: its peak, its dB */
        int32_t py = cv_y[px];
        H->cv_rect(px - 2, py - 2, 5, 5, HB_RGB(255, 70, 40));
        cat(put_int(cat(b, "+"), pk, 0), "dB");
        int32_t w = H->text_w(0, b), tx = px - 5 - w >= 0 ? px - 5 - w : px + 6;   /* (left of it: the Hz is right) */
        H->cv_text(tx, py < 18 ? 18 : py - 8, 0, b, HB_RGB(255, 120, 80));
    }
    {   /* the slope beside its edge (where it falls through -12 dB): the lowpass's right, the highpass's left */
        int poles = c[VP_POLES] < 2 ? 2 : c[VP_POLES] > 4 ? 4 : c[VP_POLES];
        int hp = !vcf && type == 3, lp = vcf || type == 1 || type >= 5;
        int32_t ex = -1;
        if (lp) for (int32_t x = xc; x < CV_W - 1; x++) if (cv_db[x] < -12) { ex = x; break; }
        if (hp) for (int32_t x = xc; x > 0; x--) if (cv_db[x] < -12) { ex = x; break; }
        if (ex > 0) {
            cat(put_int(b, -6 * poles, 1), "dB/oct");
            int32_t w = H->text_w(0, b), ey = cv_y[ex], tx = hp ? ex - w - 6 : ex + 6, ty = ey - 18 < 18 ? 18 : ey - 18;
            if (tx >= 0 && tx + w <= CV_W) {
                H->cv_line(hp ? ex - 2 : ex + 2, ty + 15, hp ? ex - 5 : ex + 5, ty + 15, COL_DIM);   /* (its tick) */
                H->cv_text(tx, ty, 0, b, HB_RGB(200, 200, 210));
            }
        }
    }
    if (!vcf && (type == 5 || type == 6)) H->cv_text(2, CV_H - 16, 0, "RESO IGNORED", COL_WARN);
#endif
    H->cv_blit(4, 64);
}
#if VF_FLOW
/* the strip: OSC > [HPF] > LADDER (4 stages, the tap lit) ~k > AMP, or OSC > SVF (LP BP HP, the type's lit) > AMP */
static void draw_flow(void)
{
    const int16_t *c = cur.p[shown_part()];
    static const char *const VM[4] = {"VCF1", "JP", "MG", "P5"};
    int vcf = c[VP_FMODE] == 1, poles = c[VP_POLES] < 2 ? 2 : c[VP_POLES] > 4 ? 4 : c[VP_POLES];
    const uint16_t on = HB_RGB(120, 200, 255), off = HB_RGB(60, 60, 70), arr = HB_RGB(90, 90, 100);
    int32_t x = 0;
    H->cv_begin(CV_W, 18, 0);
    H->cv_text(x, 1, 0, "OSC", 0xFFFFu);
    x += H->text_w(0, "OSC") + 2;
#define ARROW() do { H->cv_line(x, 9, x + 6, 9, arr); H->cv_line(x + 4, 7, x + 6, 9, arr); H->cv_line(x + 4, 11, x + 6, 9, arr); x += 9; } while (0)
    ARROW();
    if (vcf) {
        int hpf = c[VP_HPF_CUTOFF] > 0;
        H->cv_text(x, 1, 0, "HPF", hpf ? on : off);
        if (!hpf) H->cv_line(x, 9, x + H->text_w(0, "HPF"), 9, off);
        x += H->text_w(0, "HPF") + 2;
        ARROW();
        int32_t x0 = x;
        for (int k = 0; k < 4; k++) {           /* the stages; the tap after stage `poles` */
            H->cv_rect(x, 4, 8, 10, k < poles ? on : off);
            if (k < 3) H->cv_line(x + 8, 9, x + 10, 9, arr);
            x += 10;
        }
        H->cv_line(x0 + poles * 10 - 3, 14, x0 + poles * 10 - 3, 17, 0xFFFFu);   /* the tap */
        int fb = c[VP_RESO] > 0;                /* the feedback k, from the 4th stage back to the input */
        uint16_t kc = fb ? HB_RGB(255, 150, 40) : off;
        H->cv_line(x - 2, 3, x - 2, 1, kc); H->cv_line(x - 2, 1, x0 - 2, 1, kc); H->cv_line(x0 - 2, 1, x0 - 2, 4, kc);
        x += 2;
        H->cv_text(x, 1, 0, "k", kc);
        x += H->text_w(0, "k") + 2;
    } else {
        int t = c[VP_SVF_TYPE];
        static const char *const OUT[3] = {"LP", "BP", "HP"};
        int lit[3] = {t == 1 || t >= 4, t == 2 || t == 4, t == 3 || t == 4};
        if (t == 0) lit[0] = lit[1] = lit[2] = 0;
        H->cv_line(x, 2, x, 15, arr);
        x += 3;
        for (int k = 0; k < 3; k++) { H->cv_text(x, 1, 0, OUT[k], lit[k] ? on : off); x += H->text_w(0, OUT[k]) + 3; }
        H->cv_line(x - 1, 2, x - 1, 15, arr);
        x += 2;
        if (poles == 4 && t) { H->cv_text(x, 1, 0, "x2", on); x += H->text_w(0, "x2") + 2; }
    }
    ARROW();
#undef ARROW
    H->cv_text(x, 1, 0, "AMP", 0xFFFFu);
    const char *mn = vcf ? VM[c[VP_VCF_TYPE] & 3] : "SVF";
    x += H->text_w(0, "AMP") + 4;
    if (x + H->text_w(0, mn) <= CV_W) H->cv_text(CV_W - H->text_w(0, mn), 1, 0, mn, COL_DIM);
    H->cv_blit(4, 45);
}
#endif
static uint32_t step_phase_drawn = ~0u;
static int32_t step_now(void)                   /* the step a sounding note of this partial plays now, -1 none */
{
    uint32_t i = shown_part();
    for (uint32_t v = 0; v < VMAX; v++) {
        va_voice_t *vo = slot[v];
        if (!vo || vnew[v] || !vo->s.pt[0][i]) continue;
        const va_lfo_t *l = lfo_n ? &vo->s.pt[0][i]->lfo2 : &vo->s.pt[0][i]->lfo1;
        int n = l->step_count < 1 ? 1 : l->step_count > 16 ? 16 : l->step_count;
        int k = (int)(l->phase * (float)n);
        return k > n - 1 ? n - 1 : k;
    }
    return -1;
}
static void draw_steps(void)
{
    const int16_t *l = step_cfg();
    int n = l[SC(STEP_MAX)] + 1, now = step_now();
    const int W = 232, Hh = 96, bw = W / 16;
    H->cv_begin(W, Hh, 0);
    H->cv_line(0, Hh / 2, W - 1, Hh / 2, HB_RGB(50, 50, 50));
    for (int k = 0; k < 16; k++) {
        int v = l[SC(STEP0) + k], h = v * (Hh / 2 - 2) / 72, x = k * bw + 1;
        uint16_t col = k >= n ? HB_RGB(45, 45, 45) : k == (int)step_sel ? 0xFFFFu : HB_RGB(80, 170, 230);
        if (h >= 0) H->cv_rect(x, Hh / 2 - h, bw - 2, h ? h : 1, col);
        else H->cv_rect(x, Hh / 2, bw - 2, -h, col);
        if (k == now) H->cv_rect(x, Hh - 4, bw - 2, 4, HB_RGB(255, 200, 60));
        if (k == (int)step_sel) H->cv_rect(x, 0, bw - 2, 2, 0xFFFFu);
    }
    H->cv_blit(4, 66);
    step_phase_drawn = (uint32_t)now;
}
static void draw_step_page(void)
{
    char b[48], *e;
    const int16_t *l = step_cfg();
    static const char *const TG[4] = {"CUTOFF", "PITCH", "LEVEL", "PAN"};
    static const int16_t TGF[4] = {SC(FLT), SC(PIT), SC(AMP), SC(PAN)};
    e = cat(b, "LFO");
    e = put_int(e, (int32_t)lfo_n + 1, 0);
    e = cat(e, "  STEP ");
    e = put_int(e, (int32_t)step_sel + 1, 0);
    e = cat(e, "/");
    put_int(e, l[SC(STEP_MAX)] + 1, 0);
    draw_head(b);
    H->fill(0, 164, 240, 76, 0);
    H->text(0, 164, 240, 0, keys_play ? "KEYS: NOTES  PLAY>STEPS" : "LOW KEYS: STEPS PLAY>NOTES",
            keys_play ? COL_DIM : COL_WARN, 1);
    const char *nm[4] = {"VALUE", "STEPS", l[SC(SYNC)] ? "NOTE" : "RATE", TG[step_tgt]};
    char v[4][16];
    put_int(v[0], l[SC(STEP0) + (int)step_sel], 1);
    put_int(v[1], l[SC(STEP_MAX)] + 1, 0);
    if (l[SC(SYNC)]) cat(v[2], NOTES[clampi(l[SC(NOTE)], 0, 22)]); else put_f(v[2], va_unit_lfo_hz(l[SC(RATE)], 0, 0), "Hz");
    put_int(v[3], l[TGF[step_tgt]], 1);
    for (int k = 0; k < 4; k++) {
        H->text(k * 60, 186, 60, 0, nm[k], COL_DIM, 1);
        H->text(k * 60, 206, 60, 0, v[k], 0xFFFFu, 1);
    }
}
/* PLAY: a splash while VARIA starts (its wordmark, its version, the tables' build as a bar), then the patch: its
 * label and number, its name, its partials as waveform icons (the pairs' link between), the voices and both cores as
 * bars (at most every 200 ms: draw()), the four knobs' values */
#define VARIA_VERSION "0.4.2"
static uint32_t t_start;
static uint32_t played;                         /* VARIA has played since it started (a patch change: no splash) */
static int splash(void)
{
    if (!played && state == S_PLAY && H->ms() - t_start >= 1200u) played = 1;
    return !played;
}
static void draw_splash(void)
{
    H->cv_begin(CV_W, CV_H, 0);
    for (int32_t x = 0; x < CV_W; x++) {       /* a wave turning from a sine into a saw across the width */
        float ph = (float)x * (1.0f / 29.0f), fr = ph - (float)(int32_t)ph, m = (float)x / (float)CV_W;
        float sn = va_sin(6.2831853f * fr), sw = 1.0f - 2.0f * fr, y = sn + (sw - sn) * m;
        int32_t yy = 70 + (int32_t)(y * 12.0f);
        H->cv_line(x, yy, x, yy + 1, HB_RGB(80 + (uint32_t)(150.0f * m), 120 + (uint32_t)(60.0f * (1.0f - m)), 255 - (uint32_t)(120.0f * m)));
    }
    H->cv_text((CV_W - H->text_w(1, "VARIA")) / 2, 6, 1, "VARIA", COL_HEAD);
    H->cv_text((CV_W - H->text_w(0, "V I R T U A L   A N A L O G")) / 2, 42, 0, "V I R T U A L   A N A L O G", COL_DIM);
    H->cv_blit(4, 50);
    H->cv_begin(CV_W, 20, 0);                   /* the tables' build */
    float f = state == S_PLAY ? 1.0f : tb.forms ? (float)tb.built / (float)tb.forms : 0.0f;
    H->cv_rect(0, 12, CV_W, 6, HB_RGB(40, 44, 56));
    H->cv_rect(0, 12, (int32_t)(f * (float)CV_W), 6, COL_HEAD);
    H->cv_text(0, 0, 0, state == S_PLAY ? "READY" : "LOADING", COL_DIM);
    H->cv_text(CV_W - H->text_w(0, "V" VARIA_VERSION), 0, 0, "V" VARIA_VERSION, COL_DIM);
    H->cv_blit(4, 160);
}
static void icon(int32_t x0, int form, int on)  /* a partial's waveform, 28 x 16 */
{
    uint16_t c = on ? 0xFFFFu : HB_RGB(60, 60, 70);
    int32_t py = 8;
    for (int32_t x = 0; x <= 28; x++) {
        float t = (float)(x % 14) / 14.0f, y;
        switch (form) {
        case 0: y = 1.0f - 2.0f * t; break;                       /* SAW */
        case 1: y = t < 0.5f ? 1.0f : -1.0f; break;               /* SQR */
        case 2: y = t < 0.5f ? 4.0f * t - 1.0f : 3.0f - 4.0f * t; break;   /* TRI */
        case 3: y = va_sin(6.2831853f * t); break;                /* SIN */
        case 9: y = 1.0f - 2.0f * (float)((x * 3) % 14) / 14.0f * 0.7f - 0.3f * t; break;   /* SSAW */
        case 10: y = (float)((x * 37 + 11) % 17) / 8.5f - 1.0f; break;   /* NOISE */
        default: y = va_sin(6.2831853f * t) * 0.6f + (t < 0.5f ? 0.4f : -0.4f);   /* a captured form */
        }
        int32_t yy = 8 - (int32_t)(y * 6.0f);
        if (x) H->cv_line(x0 + x - 1, py, x0 + x, yy, c);
        py = yy;
    }
}
static void draw_parts(void)                    /* the partials and the pairs' links */
{
    static const char *const LK[5] = {"", "SYNC", "RING", "XMOD", "XM2"};
    H->cv_begin(CV_W, 30, 0);
    for (int i = 0; i < 4; i++) icon(8 + i * 58, form_of(cur.p[i]), cur.p[i][VP_INCL] != 0);
    for (int k = 0; k < 2; k++) {
        int m = clampi(cur.c[k ? VC_PAIR34 : VC_PAIR12], 0, 4);
        if (!m) continue;
        int32_t x = 38 + k * 116;
        H->cv_line(x, 8, x + 26, 8, COL_WARN);
        H->cv_text(x + 13 - H->text_w(0, LK[m]) / 2, 13, 0, LK[m], COL_WARN);
    }
    H->cv_blit(4, 92);
}
static void draw_bars(void)                     /* voices of the limit, and each core's load */
{
    H->cv_begin(CV_W, 36, 0);
    uint32_t lim = limit();
    float v[3] = {(float)voices_pub / (float)(lim ? lim : 1u), (float)cpu0_pub / (float)BLOCK_TICKS, (float)cpu1_pub / (float)BLOCK_TICKS};
    static const char *const L[3] = {"VOICES", "CORE 1", "CORE 2"};
    for (int r = 0; r < 3; r++) {
        int32_t y = r * 12, w = (int32_t)(va_min(v[r], 1.0f) * 160.0f);
        H->cv_text(0, y - 2, 0, L[r], COL_DIM);
        H->cv_rect(70, y + 3, 160, 6, HB_RGB(32, 36, 46));
        H->cv_rect(70, y + 3, w, 6, r == 0 ? COL_HEAD : v[r] > 0.55f ? COL_WARN : HB_RGB(110, 200, 120));
    }
    H->cv_blit(4, 126);
}
static void draw_legend(int32_t y);
static const char *legend(void);
static uint8_t play_drawn;                      /* the PLAY page is on the screen whole: its redraws draw over it */
static void cv_center(int32_t x, int32_t y, int32_t w, uint32_t big, const char *s, uint16_t c)
{
    H->cv_text(x + (w - H->text_w(big, s)) / 2, y, big, s, c);
}
static void draw_play(void)
{
    char b[48], name[17], *e;
    if (!play_drawn || splash()) {              /* (the page arrived: cleared once; the SMK-37's fader strip again) */
        H->fill(0, HB_TOP, 240, 240 - HB_TOP, 0);
        fad_gen++;
    }
    if (splash()) { play_drawn = 0; draw_splash(); return; }
    play_drawn = 1;
    for (int i = 0; i < 16; i++) name[i] = cur.name[i];
    name[16] = 0;
    for (int i = 15; i >= 0 && name[i] == ' '; i--) name[i] = 0;
    patch_label(b, sel < 0 ? 0 : sel);
    e = b; while (*e) e++;
    if (sel >= (int32_t)VARIA_N_PRESETS) { e = cat(e, "/"); e = put_int(e, (int32_t)n_user, 0); }   /* "51/64" */
    e = cat(e, "   OCT ");
    e = put_int(e, (int32_t)octave_k - 2, 1);
    if (mfx_type(&cur)) { e = cat(e, "   "); cat(e, va_mfx_name[mfx_type(&cur)]); }
    /* every row drawn off screen and put on in one go (a knob turned redraws the page: no blank page between) */
    H->cv_begin(240, 68, 0);                    /* the patch's number and octave, its name: rows 24..91 */
    cv_center(0, 6, 240, 0, b, COL_HEAD);
    cv_center(0, 28, 240, 1, name[0] ? name : "-", 0xFFFFu);
    H->cv_blit(0, HB_TOP);
    draw_parts();
    draw_bars();
    static const char *const lab[4] = {"CUT", "RES", "ATK", "REL"};
    static const int16_t F[4] = {VP_CUTOFF, VP_RESO, VP_AENV_T1, VP_AENV_T4};
    H->cv_begin(240, 44, 0);                    /* the four values: rows 176..219 */
    for (int k = 0; k < 4; k++) {
        put_int(b, cur.p[shown_part()][F[k]], 0);
        cv_center(k * 60, 0, 60, 0, lab[k], COL_DIM);
        cv_center(k * 60, 20, 60, 0, b, 0xFFFFu);
    }
    H->cv_blit(0, 176);
    {                                           /* the legend (as draw_legend(220); beside the SMK-37's faders) */
        int32_t w = smk ? 152 : 240;
        H->cv_begin(w, 18, 0);
        cv_center(0, 1, w, 0, legend(), TRACK(tr_run ? HB_RGB(110, 220, 120) :) HB_RGB(235, 200, 110));
        H->cv_blit(0, 220);
    }
}
static void draw_save(void)
{
    char b[40], *e;
    draw_head("STORE");
    H->fill(0, 64, 240, 176, 0);
    H->text(0, 70, 240, 1, save_name, 0xFFFFu, 1);
    H->cv_begin(232, 4, 0);
    {
        int32_t w = H->text_w(1, "M"), x0 = (232 - (int32_t)16 * w) / 2;
        H->cv_rect(x0 + (int32_t)save_pos * w, 0, w - 2, 3, COL_WARN);
    }
    H->cv_blit(4, 104);
    e = cat(b, sel >= (int32_t)VARIA_N_PRESETS && !save_new ? "OVER " : "NEW (");
    if (!(sel >= (int32_t)VARIA_N_PRESETS && !save_new)) { e = put_int(e, (int32_t)n_user + 1, 0); e = cat(e, " OF 64)"); }
    else patch_label(e, sel);
    H->text(0, 120, 240, 0, b, COL_DIM, 1);
    H->text(0, 146, 240, 0, "K1 POS  K2 CHAR  K3 NEW/OVER", COL_DIM, 1);
    H->text(0, 166, 240, 0, "SAVE AGAIN: STORE", COL_HEAD, 1);
    if (save_msg) H->text(0, 196, 240, 1, save_msg == 1u ? "SAVED" : save_msg == 3u ? "BANKS FULL" : "NOT SAVED",
                          save_msg == 1u ? HB_RGB(120, 255, 120) : COL_WARN, 1);
}
static void draw_matrix(void)
{
    char b[24], *e;
    e = put_int(cat(b, "SLOT "), (int32_t)mx_slot + 1, 0);
    cat(e, "/4");
    draw_head(b);
    const int16_t *m = mx_at(shown_part());
    int src = m[0], xn = 0;
    H->cv_begin(CV_W, CV_H, 0);
    b[0] = 0;
    mx_src_name(b, src);                        /* the source, in its box */
    uint16_t sc = src ? 0xFFFFu : COL_DIM;
    H->cv_line(0, 34, 72, 34, sc); H->cv_line(0, 60, 72, 60, sc); H->cv_line(0, 34, 0, 60, sc); H->cv_line(72, 34, 72, 60, sc);
    H->cv_text((73 - H->text_w(0, b)) / 2, 39, 0, b, sc);
    for (int r = 0; r < 4; r++) {               /* its four rows: where to, how much */
        int32_t y = 2 + r * 24;
        int d = m[1 + r], sn = m[5 + r], x = d >= VA_MX_X0, live = src && d && sn && !x;
        uint16_t pc = sn > 0 ? HB_RGB(80, 200, 255) : HB_RGB(255, 150, 40), lc = live ? pc : HB_RGB(55, 55, 65);
        xn |= x && sn;
        H->cv_line(73, 47, 88, y + 8, lc);
        if (r == (int)mx_row) { H->cv_line(90, y - 1, CV_W - 1, y - 1, HB_RGB(70, 110, 140)); H->cv_line(90, y + 17, CV_W - 1, y + 17, HB_RGB(70, 110, 140)); }
        e = cat(b, mx_dst_name(d));
        if (x) cat(e, "*");
        H->cv_text(92, y, 0, b, x ? COL_WARN : r == (int)mx_row ? 0xFFFFu : live ? COL_HEAD : COL_DIM);
        if (x) continue;                        /* (not modelled: no bar) */
        H->cv_line(196, y + 3, 196, y + 13, HB_RGB(80, 80, 90));
        int32_t w = sn * 32 / 63;
        if (w) H->cv_rect(w > 0 ? 197 : 196 + w, y + 4, w > 0 ? w : -w, 9, live ? pc : HB_RGB(70, 70, 80));
    }
    H->cv_blit(4, 64);
    if (xn && state == S_PLAY && ext_busy < 0 && !tables_missing) H->text(4, HB_TOP + 20, 232, 0, "* NOT MODELLED: KEPT ON SAVE", COL_WARN, 0);
    static const char *const NM[4] = {"SOURCE", "DEST", "SENS", "ROW"};
    H->fill(0, 168, 240, 48, 0);
    for (int k = 0; k < 4; k++) {
        b[0] = 0;
        if (k == 0) mx_src_name(b, src);
        else if (k == 1) cat(b, mx_dst_name(m[1 + mx_row]));
        else put_int(b, k == 2 ? m[5 + mx_row] : (int32_t)mx_row + 1, k == 2);
        H->text(k * 60, 170, 60, 0, NM[k], COL_DIM, 1);
        H->text(k * 60, 192, 60, 0, b, k == 1 && m[1 + mx_row] >= VA_MX_X0 ? COL_WARN : 0xFFFFu, 1);
    }
}
/* MFX (GLO's last two pages): the head with the legend's row, the type and a picture of what it does, the four
 * values; each a canvas put on in one go, only their margins filled (a knob turned: no blank frame) */
static int mfx_page(void) { return sec == SEC_GLO && pg[SEC_GLO] >= GLO_MFX; }
static float mfx_lfo_y(int t, float u)          /* the picture's LFO: the type's own shape, -1..1 */
{
    u -= va_floor(u);
    float tri = u < 0.5f ? 4.0f * u - 1.0f : 3.0f - 4.0f * u, sn = va_sin(6.2831853f * u);
    if (t == MFX_PHASER || t == MFX_FLANGER) return tri;
    if (t == MFX_TREMOLO || t == MFX_AUTOPAN)
        switch (cur.x[VX_MFX_P3]) {
        case 1: return tri;
        case 2: return va_clamp(3.0f * sn, -1.0f, 1.0f);
        case 3: return 1.0f - 2.0f * u;
        default: return sn;
        }
    return sn;
}
static void draw_mfx(const page_t *pgp, const char *title)
{
    char b[48], *e;
    int t = mfx_type(&cur);
    const int16_t *x = cur.x;
    uint16_t hc = t ? COL_HEAD : COL_DIM, wc = t ? HB_RGB(80, 200, 255) : HB_RGB(55, 55, 65);
    H->cv_begin(240, 40, 0);                    /* the head: rows 24..63 */
    e = cat(b, SECS[sec].name);
    e = cat(e, "  ");
    cat(e, title);
    H->cv_text(4, 2, 0, b, COL_HEAD);
    H->cv_text(236 - H->text_w(0, "PATCH"), 2, 0, "PATCH", 0xFFFFu);
    if (state != S_PLAY || ext_busy >= 0) H->cv_text(4, 20, 0, "LOADING", COL_WARN);
    else cv_center(0, 21, 240, 0, legend(), HB_RGB(235, 200, 110));
    H->cv_blit(0, HB_TOP);
    H->cv_begin(CV_W, CV_H, 0);                 /* the type, a picture: 4..235 x 64..159 */
    cv_center(0, 0, CV_W, 1, t ? va_mfx_name[t] : "MFX OFF", t ? 0xFFFFu : COL_DIM);
    {
        const int32_t y0 = 66, A = 26;          /* the picture's middle row, its half height */
        int32_t py = y0;
        H->cv_line(0, y0, CV_W - 1, y0, HB_RGB(40, 40, 48));
        for (int32_t xx = 0; xx < CV_W; xx++) {
            float u = (float)xx / (float)(CV_W - 1), y;
            switch (t) {
            case MFX_DRIVE: {                   /* the curve: in -1..1 (x) to out, at DRIVE, by CURVE */
                float in = (2.0f * u - 1.0f) * va_exp2((float)x[VX_MFX_P1] * (5.5f / 127.0f)) * 0.5f;
                y = x[VX_MFX_P4] == 1 ? va_clamp(in, -0.8f, 0.8f) / 0.8f : x[VX_MFX_P4] == 2 ? va_tanh(in + 0.35f) - va_tanh(0.35f)
                  : va_tanh(in);
                break;
            }
            case MFX_CRUSH: {                   /* a sine, held DOWN frames (of 2 cycles' 232) and rounded to BITS */
                int32_t hd = x[VX_MFX_P2] > 1 ? x[VX_MFX_P2] / 2 + 1 : 1;
                float q = va_exp2((float)(x[VX_MFX_P1] - 1));
                float uh = (float)((xx / hd) * hd) / (float)(CV_W - 1);
                y = va_floor(va_sin(12.5663706f * uh) * q + 0.5f) / q;
                break;
            }
            case MFX_RINGMOD:                   /* a slow sine times a fast one */
                y = va_sin(12.5663706f * u) * va_sin(6.2831853f * u * (4.0f + (float)x[VX_MFX_P1] / 8.0f));
                break;
            case MFX_THRU: y = 0.0f; break;
            default: {                          /* the LFO: two cycles, DEPTH high */
                float d = (float)x[VX_MFX_P2] / 127.0f;
                y = mfx_lfo_y(t, 2.0f * u) * (0.15f + 0.85f * d);
            }
            }
            int32_t yy = y0 - (int32_t)(y * (float)A);
            if (xx) H->cv_line(xx - 1, py, xx, yy, wc);
            py = yy;
        }
        (void)hc;
    }
    H->cv_blit(4, 64);
    H->fill(0, 64, 4, 104, 0);                  /* (the margins round it: never drawn on) */
    H->fill(4 + CV_W, 64, 240 - 4 - CV_W, 104, 0);
    H->fill(4, 64 + CV_H, CV_W, 104 - CV_H, 0);
    H->cv_begin(240, 48, 0);                    /* the four values: rows 168..215 */
    for (int k = 0; k < 4; k++) {
        const prm_t *q = &pgp->p[k];
        int32_t lo, hi;
        if (q->unit == U_NONE || !mfx_range(q->field, &lo, &hi)) continue;
        const char *nm = q->field == VX_MFX_TYPE ? "TYPE" : mfx_prm(q->field)->name;
        mfx_fmt(b, q->field, prm_get(q));
        int dim = q->field != VX_MFX_TYPE && !t;
        cv_center(k * 60, 2, 60, 0, nm, COL_DIM);
        cv_center(k * 60, 24, 60, 0, b, dim ? COL_DIM : 0xFFFFu);
    }
    H->cv_blit(0, 168);
}
/* the SMK-37: the faders' mode, and each fader's place (bright: it edits; dim: not met yet) with the value's mark */
static void draw_faders(void)
{
    static const char *const FMN[3] = {"PAGE", "PERF", "MIX"};
    if (fkey_now() != fkey) { fkey = fkey_now(); fpick[0] = fpick[1] = fpick[2] = fpick[3] = 0; }
    H->cv_begin(86, 18, 0);
    H->cv_text(0, 1, 0, FMN[fmode], fmode ? COL_WARN : COL_DIM);
    for (uint32_t i = 0; i < 4u; i++) {
        int32_t x = 40 + (int32_t)i * 12, v, lo, hi, t = ftarget(i, &v, &lo, &hi);
        H->cv_rect(x, 0, 8, 18, HB_RGB(50, 50, 60));
        H->cv_rect(x + 1, 1, 6, 16, 0);
        if (fpos[i] >= 0) { int32_t h = fpos[i] * 16 / 127; H->cv_rect(x + 1, 17 - h, 6, h, fpick[i] ? COL_HEAD : HB_RGB(70, 70, 90)); }
        if (t && hi > lo) H->cv_rect(x, 16 - (v - lo) * 16 / (hi - lo), 8, 2, fpick[i] ? 0xFFFFu : COL_WARN);
    }
    H->cv_blit(154, 221);
}
/* ARP: on / off, its clock, and a cycle of its notes as bars (the step playing lit) */
static uint32_t arp_drawn;
static void draw_arp(void)
{
    static uint8_t o[16];
    char b[32], *e;
    uint32_t n = an, N, cur_k;
    if (arp.mode == A_PLAYED) __builtin_memcpy(o, ah, n); else arp_sorted(o, n);
    H->cv_begin(CV_W, CV_H, 0);
    e = cat(b, arp.on ? "ON  " : "OFF  ");
    e = cat(e, ext_on() ? "MIDI " : "");
    e = put_int(e, ext_on() ? (int32_t)(110250.0f / tick_iv / 24.0f * 24.0f + 0.5f) : settings.tempo, 0);
    e = cat(e, " BPM");
    if (arp.hold) cat(e, "  HOLD");
    H->cv_text(0, 0, 0, b, arp.on ? 0xFFFFu : COL_DIM);
    N = arp.mode == A_UPDN ? (n * arp.oct > 1u ? 2u * n * arp.oct - 2u : 1u) : arp.mode == A_UPDN2 ? 2u * n * arp.oct
      : arp.mode == A_CHORD ? arp.oct : n * arp.oct;
    if (!n) H->cv_text(0, 40, 0, arp.on ? "HOLD KEYS" : "ARP: ON / OFF", COL_DIM);
    else {
        if (N > 32u) N = 32u;
        int32_t w = CV_W / (int32_t)N, lo = o[0], hi = o[n - 1u] + 12 * (int32_t)(arp.oct - 1u);
        cur_k = ((uint32_t)ai_pub + 255u) % (arp.mode == A_RAND ? 1000u : (N ? N : 1u));
        for (uint32_t k = 0; k < N; k++) {
            uint32_t q = arp.mode == A_CHORD ? (n - 1u) | k << 8 : arp_note(k, o, n, arp.mode == A_RAND ? A_UP : arp.mode, arp.oct, 0);
            int32_t nt = o[q & 255u] + 12 * (int32_t)(q >> 8), h = 8 + (hi > lo ? (nt - lo) * 60 / (hi - lo) : 30);
            H->cv_rect((int32_t)k * w + 1, CV_H - h, w - 2, h, k == cur_k && arp.on ? 0xFFFFu : HB_RGB(80, 170, 230));
        }
    }
    H->cv_blit(4, 64);
    arp_drawn = arp_gen;
}
static void draw_cpu(void)
{
    char b[40], *e;
    e = cat(b, "CPU ");
    e = put_int(e, (int32_t)(cpu0_pub * 100u / BLOCK_TICKS), 0);
    e = cat(e, "+");
    e = put_int(e, (int32_t)(cpu1_pub * 100u / BLOCK_TICKS), 0);
    e = cat(e, "%  V ");
    e = put_int(e, (int32_t)voices_pub, 0);
    e = cat(e, "/");
    e = put_int(e, (int32_t)limit(), 0);
    if (cur.c[VC_UNISON_SW] && uni_now < (uint32_t)clampi(cur.c[VC_UNISON_SIZE], 2, VA_MAX_UNISON)) {
        e = cat(e, " UNI");
        put_int(e, (int32_t)uni_now, 0);
    }
    H->fill(0, 220, smk ? 152 : 240, 20, 0);
    H->text(0, 222, smk ? 152 : 240, 0, b, COL_DIM, smk ? 0 : 1);
}

#if VARIA_DRUMS
/* DRUMS: the instrument and its type, the 16 pads as the SMK-37 has them (top row 44..51 over 36..43; lit: hit),
 * the page's four values */
static void draw_pads(uint32_t lit)
{
    H->cv_begin(CV_W, 52, 0);
    for (uint32_t s = 0; s < VD_N; s++) {
        int32_t x = (int32_t)(s & 7u) * 29, y = s < 8u ? 27 : 0;
        if (s == d_sel) H->cv_rect(x, y, 27, 25, 0xFFFFu);
        H->cv_rect(x + 2, y + 2, 23, 21, lit >> s & 1u ? COL_WARN : s == d_sel ? COL_HEAD : HB_RGB(40, 56, 84));
    }
    H->cv_blit(4, 108);
}
static void draw_drums(void)
{
    static const char *const NM[DK_NONE + 1] = {"TYPE", "TUNE", "DECAY", "CLICK", "TONE", "NOISE", "DRIVE", "LEVEL",
                                                "PAN", "KIT LV", "CHAR", "MAP", "KIT", "LOAD", ""};
    char b[40], *e;
    e = cat(b, DPN[d_pg]);
    e = put_int(cat(e, " "), (int32_t)d_pg + 1, 0);
    cat(e, "/4");
    draw_head(b);
    H->fill(180, HB_TOP, 60, 20, 0);            /* (the partial: not the drums') */
    H->fill(0, 64, 240, 104, 0);
    e = cat(cat(b, vd_name[d_sel]), " ");
    cat(e, vd_type_name((int)d_sel, dcfg.p[d_sel][VD_TYPE]));
    H->text(0, 70, 240, 1, b, 0xFFFFu, 1);
    draw_pads(0);
    H->fill(0, 168, 240, 48, 0);
    for (int k = 0; k < 4; k++) {
        uint32_t p = DPG[d_pg][k];
        int32_t v = d_get(p);
        b[0] = 0;
        if (p == VD_TYPE) cat(b, vd_type_name((int)d_sel, v));
        else if (p == VD_TUNE) put_int(b, v - 64, 1);
        else if (p == VD_PAN) { if (v == 64) cat(b, "C"); else put_int(cat(b, v < 64 ? "L" : "R"), v < 64 ? 64 - v : v - 64, 0); }
        else if (p == DK_MAP) cat(b, v ? "GM" : "PADS");
        else if (p == DK_KIT) cat(b, vd_kit_name[v]);
        else if (p == DK_LOAD) cat(b, "TURN >");
        else if (p != DK_NONE) put_int(b, v, 0);
        H->text(k * 60, 170, 60, 0, NM[p], COL_DIM, 1);
        H->text(k * 60, 192, 60, 0, b, 0xFFFFu, 1);
    }
}
static void drums_tick(void)                    /* the pads hit, lit for 60..120 ms */
{
    static uint32_t t, shown;
    if (sec != SEC_DRUMS || H->ms() - t < 60u) return;
    t = H->ms();
    uint32_t m = d_lit;
    d_lit = 0;
    if (m != shown) { shown = m; draw_pads(m); }
}
#endif
#if VARIA_TRACKER
/* the room a voice needs (the most partials of any part's patch) with part k's patch p */
static uint32_t pv_with(uint32_t k, const va_patch_t *p)
{
    uint32_t pv = 1;
    for (uint32_t j = 0; j < NPARTS; j++) {
        const va_patch_t *q = j == k ? p : j && ploaded[j] < 0 ? 0 : PP[j];
        if (q && (uint32_t)va_voice_partials_needed(q) > pv) pv = (uint32_t)va_voice_partials_needed(q);
    }
    return pv;
}
/* program changes (the tracker's, MIDI in's): parts 2..4 by MULTI's PATCHES (parts_sync), part 1 here: its voices out,
 * its patch decoded into cur, nothing of part 1 started until render has let the old template go; the drums: a kit */
static uint32_t pc0_wait;
static void pc_sync(void)
{
    static va_patch_t ptmp0;
    static arp_t arp0;
    static int32_t tmp_for = -1;
    uint32_t r, busy = 0, busy0 = 0, room;
    int32_t idx;
    if (state != S_PLAY) return;
    if (pc0_wait && edit_seen == edit_gen) { pblock[0] = 0; pc0_wait = 0; }
    /* a song started: the parts, levels, KEYS and kit as they are now kept; it stopped: they come back (its program
     * changes, levels, kit and CC 74 were the song's, not the user's) */
    if (tr_run && !was_run) {
        mine.sel = sel_want;
        for (uint32_t k = 0; k < 3u; k++) mine.psel[k] = settings.psel[k];
        for (uint32_t k = 0; k < NPARTS; k++) mine.plevel[k] = settings.plevel[k];
        mine.keys = settings.keys;
        __builtin_memcpy(&mine.kit, &dcfg, sizeof dcfg);
        was_run = 1;
        ui_gen++;                               /* (PLAY's page says it plays) */
    } else if (!tr_run && was_run) {
        was_run = 0;
        for (uint32_t k = 0; k <= NPARTS; k++) pc_req[k] = 0;
        for (uint32_t k = 0; k < NPARTS; k++) { lvl_req[k] = 0; tk_hn[k] = 0; }
        if (mine.sel != sel) pc_req[0] = (uint16_t)(mine.sel + 1);
        else if (!pc0_wait) pblock[0] = 0;      /* (a change the tracker held, not done) */
        for (uint32_t k = 0; k < 3u; k++) settings.psel[k] = mine.psel[k];
        for (uint32_t k = 0; k < NPARTS; k++) settings.plevel[k] = mine.plevel[k];
        if (settings.keys != mine.keys) keys_to(mine.keys);
        __builtin_memcpy(&dcfg, &mine.kit, sizeof dcfg);
        dov_req = 0;                            /* (a kit setting of the song's not done yet: not into the user's kit) */
        __builtin_memset((void *)dov_new, 0, sizeof dov_new);
        mix_req = 0;                            /* (the mix: render, mix_back) */
        cut_reset = 1;
        settings_changed();
        ui_gen++;
    }
    /* (a song that starts from here on: its first row's requests wait until what they change is kept, above. Each is
     * read first, then tr_run, which is set before any of them) */
#define SONG_NEW (tr_run && !was_run)
    for (uint32_t k = 0; k < NPARTS; k++)
        if (lvl_req[k]) {
            uint32_t v = lvl_req[k] - 1u;
            if (SONG_NEW) return;
            lvl_req[k] = 0;
            if (settings.plevel[k] != v) { settings.plevel[k] = (uint8_t)v; settings_changed(); ui_gen++; }
        }
    if (mix_req) { mix_req = 0; settings_changed(); ui_gen++; }
    if ((r = pc_req[NPARTS]) != 0) { if (SONG_NEW) return; pc_req[NPARTS] = 0; vd_kit_load(&dcfg, (int)((r - 1u) % VD_NKITS)); settings_changed(); ui_gen++; }
    if (dov_req) {                              /* (after the kit: a song's own settings over it) */
        if (SONG_NEW) return;
        dov_req = 0;
        for (uint32_t s = 0; s < VD_N; s++)
            for (uint32_t i = 0; i < VD_NP + 2u; i++) {
                if (!dov_new[s][i]) continue;
                dov_new[s][i] = 0;
                uint8_t v = dov[s][i];
                if (i < VD_NP) dcfg.p[s][i] = v;
                else if (i == VD_NP) dcfg.character = v;
                else dcfg.level = v;
            }
        vd_cfg_ok(&dcfg);
        settings_changed(); ui_gen++;
    }
    for (uint32_t k = 1; k < NPARTS; k++)
        if ((r = pc_req[k]) != 0) {
            if (SONG_NEW) return;
            pc_req[k] = 0;
            idx = clampi((int32_t)r - 1, 0, (int32_t)n_patches() - 1);
            if (settings.psel[k - 1] != idx) { settings.psel[k - 1] = (int16_t)idx; settings_changed(); ui_gen++; }
        }
    if (!(r = pc_req[0]) || pc0_wait || SONG_NEW) return;
    idx = clampi((int32_t)r - 1, 0, (int32_t)n_patches() - 1);
    if (idx == sel) { pc_req[0] = 0; pblock[0] = 0; return; }
    if (tmp_for != idx) {
        if (idx < (int32_t)VARIA_N_PRESETS) preset_decode((uint32_t)idx, &ptmp0);
        else if (user_decode((uint32_t)idx - VARIA_N_PRESETS, &ptmp0) != 0) preset_decode(0, &ptmp0);
        zb_at = -1;
        arp0 = arp_rx;
        tmp_for = idx;
    }
    room = pv_with(0, &ptmp0);
    for (uint32_t v = 0; v < VMAX; v++) { busy |= slot[v] != 0; busy0 |= slot[v] && (!vpart[v] || (vpend[v] && !vppart[v])); }
    pblock[0] = 1;
    if (room != per_voice ? busy : busy0) { post_part = 0; post(E_PARTOFF, room != per_voice ? 255u : 0u, 0); return; }
    __builtin_memcpy(&cur, &ptmp0, sizeof cur);
    tmp_for = -1;
    pc_req[0] = 0;
    if (arp.on || arp0.on) arp_reset = 1;
    arp = arp0;
    muted = 0;
    for (int i = 0; i < 4; i++) pend_form[i] = -1;
    sel = sel_want = idx;
    settings.sel = idx;
    settings_changed();
    cut_base(0);
    patch_changed();
    edit_gen++;                                 /* (render: the template let go, the voices refreshed) */
    pc0_wait = 1;
    ui_gen++;
}
/* the song in banks 10..11: its bytes with every run of zeros (the empty cells) as 0 and the run's length: "VRZ1", the
 * song's length, then that (tools/midi2hbk.py writes the same); through zb, a bank at a time */
#define TK_IDX 10u
#define TK_BANKS 2u
#define TK_MAGIC 0x315A5256u                    /* "VRZ1" */
static uint8_t *tk_b;
static uint32_t tk_at, tk_bank, tk_tot, tk_w, tk_err;
static void tk_emit(uint32_t x)
{
    tk_tot++;
    if (!tk_w) return;
    tk_b[tk_at++] = (uint8_t)x;
    if (tk_at == HB_BANK_MAX) { if (H->bank_save_n(TK_IDX + tk_bank, tk_b, tk_at) < 0) tk_err = 1; tk_bank++; tk_at = 0; }
}
static uint32_t tk_pack(const uint8_t *p, uint32_t n, uint32_t w)
{
    uint32_t i, j, hdr[2] = {TK_MAGIC, n};
    tk_b = (uint8_t *)(void *)&zb; tk_at = tk_bank = tk_tot = tk_err = 0; tk_w = w;
    for (i = 0; i < 8u; i++) tk_emit(((const uint8_t *)hdr)[i]);
    for (i = 0; i < n; ) {
        if (p[i]) { tk_emit(p[i++]); continue; }
        for (j = i; j < n && !p[j] && j - i < 255u; j++) ;
        tk_emit(0); tk_emit(j - i);
        i = j;
    }
    if (w && tk_at) { if (H->bank_save_n(TK_IDX + tk_bank, tk_b, tk_at) < 0) tk_err = 1; tk_bank++; }
    return tk_tot;
}
static int tk_save(const void *p, uint32_t n)
{
    if (!HB_HOST_HAS(H, bank_save_n) || tk_pack(p, n, 0) > TK_BANKS * HB_BANK_MAX) return -1;
    tk_pack(p, n, 1);
    for (uint32_t b = tk_bank; b < TK_BANKS; b++) H->bank_save_n(TK_IDX + b, 0, 0);   /* (a bank it no longer needs) */
    zb_at = -1;
    return tk_err ? -1 : 0;
}
static int tk_load(void *p, uint32_t n)
{
    uint8_t *o = (uint8_t *)p, *b = (uint8_t *)(void *)&zb, h[8];
    uint32_t out = 0, run = 0, hn = 0;
    if (!HB_HOST_HAS(H, bank_load_n)) return -1;
    for (uint32_t bk = 0; bk < TK_BANKS && out < n; bk++) {
        int r = H->bank_load_n(TK_IDX + bk, b, HB_BANK_MAX);
        if (r <= 0) break;
        for (int i = 0; i < r; i++) {
            uint32_t c = b[i];
            if (hn < 8u) { h[hn++] = (uint8_t)c; continue; }
            if (hn == 8u) {
                hn++;
                if ((h[0] | h[1] << 8 | (uint32_t)h[2] << 16 | (uint32_t)h[3] << 24) != TK_MAGIC
                    || (h[4] | h[5] << 8 | (uint32_t)h[6] << 16 | (uint32_t)h[7] << 24) != n) { zb_at = -1; return -1; }
            }
            if (run) { if (out + c > n) break; for (uint32_t z = 0; z < c; z++) o[out++] = 0; run = 0; }
            else if (!c) run = 1;
            else if (out < n) o[out++] = (uint8_t)c;
        }
    }
    zb_at = -1;
    return out == n ? 0 : -1;
}
static const char *tk_name(uint32_t tr)        /* a track's name on the page: its part's patch, the drums */
{
    static char nm[NPARTS][8];
    uint32_t i;
    if (tr >= NPARTS) return "DRUMS";
    for (i = 0; i < 7u; i++) nm[tr][i] = tr && ploaded[tr] < 0 ? 0 : PP[tr]->name[i];
    nm[tr][7] = 0;
    for (i = 7; i && (nm[tr][i - 1u] == ' ' || !nm[tr][i - 1u]); i--) nm[tr][i - 1u] = 0;
    return nm[tr][0] ? nm[tr] : "-";
}
static const tr_cb_t TKCB = {tk_note, tk_fx, 0, tk_name, tk_load, tk_save};
#endif
/* ---- the buttons lit, so they are found in the dark: the page's own (or an active state) lit, every button that does
 * something on the page in the glow (the FM-1's dim light; the SMK-37 has none: off); and a line saying what they do */
#define LED_DIM 2u
static volatile uint8_t led_lv[14];                      /* (what each button was given: emu_check reads it) */
static void leds(void)
{
    static const uint8_t OWN[N_SEC] = {HB_BTN_PLAY, HB_BTN_SEL, HB_BTN_EDIT, HB_BTN_ENV, HB_BTN_LFO, HB_BTN_LFO, HB_BTN_GLO,
                                       HB_BTN_SAVE, HB_BTN_EDIT, HB_BTN_ARP, HB_BTN_FX DRUMS(, HB_BTN_FX) TRACK(, HB_BTN_FX)};
    uint8_t lv[14];
    uint32_t b;
    for (b = 0; b < 14u; b++) lv[b] = LED_DIM;  /* (every page: they lead somewhere, or OCT- / OCT+ the keys) */
    lv[HB_BTN_REC] = 0;                         /* (the host's record) */
    lv[HB_BTN_SEQ] = sec == SEC_STEP ? LED_DIM : 0u;
#if VARIA_TRACKER
    if (sec == SEC_TRACK) {                     /* its own controls (docs/TRACKER.md) */
        lv[HB_BTN_SEQ] = LED_DIM;
        lv[HB_BTN_PLAY] = tr_run ? 1u : LED_DIM;
        lv[HB_BTN_REC] = t_ed ? 1u : LED_DIM;
        lv[HB_BTN_GLO] = t_sv ? 1u : LED_DIM;
    } else
#endif
        lv[OWN[sec]] = 1;
    if (arp.on) lv[HB_BTN_ARP] = 1;
    for (b = 0; b < 14u; b++) { H->led(b, lv[b]); led_lv[b] = lv[b]; }
    if (smk) {
        H->led(HB_LED_XBTN(HB_BTN_FADER_BANK), fmode != FM_PAGE);
        H->led(HB_LED_XBTN(HB_BTN_KNOB_BANK), psel < 4u);
    }
}
static const char *legend(void)                 /* what the buttons do on this page, a line */
{
    switch (sec) {
    case SEC_PLAY:
        TRACK(if (tr_run) return smk ? "SEQ PLAY: STOP" : "PLAYING   PLAY: STOP";
              if (tr_has_song()) return smk ? "SEQ PLAY: SONG" : "PLAY: SONG   FX: MULTI";)
        return smk ? "FX: MULTI > DRUMS" : "FX: MULTI > DRUMS > TRACK";
    case SEC_SEL: return "SEL: PART   K2: MUTE";
    case SEC_EDIT: return "EDIT: NEXT   HOLD: MATRIX";
    case SEC_MTX: return "EDIT: SLOT   ALG: ROW";
    case SEC_ENV: return "ENV: NEXT PAGE";
    case SEC_LFO: return "LFO: STEPS   ALG: LFO 1/2";
    case SEC_STEP: return "PLAY: KEYS   SEQ: SYNC";
    case SEC_GLO: return pg[SEC_GLO] >= GLO_MFX ? "K1: TYPE   GLO: NEXT PAGE" : "GLO: NEXT   HOLD GLO: MFX";
    case SEC_SAVE: return "SAVE: STORE   HOME: BACK";
    case SEC_ARP: return "ARP: OFF   HOLD ARP: PAGE";
    case SEC_MULTI: return "FX: NEXT > DRUMS  HOLD FX: MIX";
    DRUMS(case SEC_MIX: return "FX: NEXT PAGE   HOME: PLAY";)
    DRUMS(case SEC_DRUMS: return "SEL: DRUM  ALG: HIT  FX: NEXT";)
    TRACK(case SEC_TRACK: return "PLAY REC GLO:SONG FX:OUT";)
    default: return "";
    }
}
static void draw_legend(int32_t y)
{
    int32_t w = y >= 210 && smk ? 152 : 240;    /* (the SMK-37's fader strip at the bottom right) */
    H->fill(0, y, w, 18, 0);
    H->text(0, y + 1, w, 0, legend(), HB_RGB(235, 200, 110), 1);
}
/* parts 2..4: the patch each should hold, decoded when nothing of the part sounds (its voices faded first); its forms'
 * tables added as an edit's are; the voices' partials laid out anew (all voices faded) when the room changes */
static void parts_sync(void)
{
    if (state != S_PLAY || ext_busy >= 0) return;
    for (int k = 1; k < NPARTS; k++) {
        int32_t want = clampi(settings.psel[k - 1], 0, (int32_t)n_patches() - 1);
        plv[k] = ((float)settings.plevel[k] / 127.0f) * ((float)settings.plevel[k] / 127.0f);
        if (want == ploaded[k]) { if (!pc_req[k]) pblock[k] = 0; continue; }   /* (one the tracker held: none to load) */
#if VARIA_TRACKER                               /* (TRACKER: only the part's voices out, unless the room changes: a
                                                 * program change in a song does not stop the other parts) */
        {
            static va_patch_t ptmp;
            static int32_t ptmp_for = -1, ptmp_k;
            uint32_t busy = 0, busy_k = 0, room;
            if (ptmp_for != want || ptmp_k != k) {
                if (want < (int32_t)VARIA_N_PRESETS) preset_decode((uint32_t)want, &ptmp);
                else if (user_decode((uint32_t)want - VARIA_N_PRESETS, &ptmp) != 0) preset_decode(0, &ptmp);
                zb_at = -1;
                ptmp_for = want; ptmp_k = k;
            }
            room = pv_with((uint32_t)k, &ptmp);
            for (uint32_t v = 0; v < VMAX; v++) { busy |= slot[v] != 0; busy_k |= slot[v] && (vpart[v] == (uint8_t)k || (vpend[v] && vppart[v] == (uint8_t)k)); }
            pblock[k] = 1;
            if (room != per_voice ? busy : busy_k) { post_part = 0; post(E_PARTOFF, room != per_voice ? 255u : (uint32_t)k, 0); return; }
            __builtin_memcpy(PP[k], &ptmp, sizeof ptmp);
            ptmp_for = -1;
            ploaded[k] = want; pboth[k] = 0; pgen[k]++;
            cut_base((uint32_t)k);
        }
#else
        uint32_t busy = 0;
        for (uint32_t v = 0; v < VMAX; v++) busy |= slot[v] != 0;
        if (busy) { post_part = 0; post(E_PARTOFF, 255u, 0); return; }   /* (all voices out: the room may change) */
        pblock[k] = 1;
        if (want < (int32_t)VARIA_N_PRESETS) preset_decode((uint32_t)want, PP[k]);
        else if (user_decode((uint32_t)want - VARIA_N_PRESETS, PP[k]) != 0) preset_decode(0, PP[k]);
        zb_at = -1;
        ploaded[k] = want; pboth[k] = 0; pgen[k]++;
#endif
        for (int i = 0; i < 4; i++) {
            int f = va_tables_form(PP[k]->p[i]);
            if (f >= 0 && !va_tables_has(f) && ext_busy < 0 && va_tables_extend(&tb, f) == 0) ext_busy = (int8_t)f;
        }
        patch_changed();
        pblock[k] = 0;
        return;
    }
    plv[0] = ((float)settings.plevel[0] / 127.0f) * ((float)settings.plevel[0] / 127.0f);
}
static void draw(uint32_t full)
{
    parts_sync();
    static uint32_t d_ui = ~0u, d_state = 99, d_cpu = ~0u, d_sel = ~0u, d_ext = 99;
    static uint32_t d_tick;
    build_step();
    DRUMS(drums_tick();)
#if VARIA_TRACKER
    pc_sync();
    tr_flush();                                 /* (the tracker's notes out over MIDI) */
    {
        static uint32_t was;
        if (was == SEC_TRACK && sec != SEC_TRACK) keys_to(settings.keys);   /* (its SELECT told the host a track's) */
        was = sec;
    }
#endif
    if (state == S_PLAY && tables_missing && ext_busy < 0) {   /* a full pool: rebuild once nothing has sounded for 1 s */
        uint32_t any = 0;
        for (uint32_t v = 0; v < VMAX; v++) any |= slot[v] != 0;
        if (any) idle_ms = H->ms();
        else if (H->ms() - idle_ms > 1000u) { start_rebuild(); idle_ms = H->ms(); }
    }
    hb_key0(H, (int32_t)key_note(0));
    if (full) { d_ui = ~0u; d_cpu = ~0u; play_drawn = 0; }
    if (sec != SEC_PLAY) play_drawn = 0;        /* (another page: PLAY's next draw clears first) */
    uint32_t st = state | (uint32_t)(ext_busy >= 0) << 4 | (uint32_t)(tables_missing != 0) << 5;
    if (ui_gen != d_ui || st != d_state || (uint32_t)sel != d_sel || (uint32_t)ext_busy != d_ext) {
        d_ui = ui_gen; d_state = st; d_sel = (uint32_t)sel; d_ext = (uint32_t)ext_busy;
        leds();
        if (sec == SEC_PLAY) draw_play();
        DRUMS(else if (sec == SEC_DRUMS) draw_drums();)
        TRACK(else if (sec == SEC_TRACK) { H->fill(0, HB_TOP, 240, 240 - HB_TOP, 0); tr_draw(1); leds(); })
        else if (sec == SEC_MTX) { H->fill(0, 64, 240, 104, 0); draw_matrix(); }
        else if (sec == SEC_STEP) { draw_step_page(); draw_steps(); }
        else if (sec == SEC_SAVE) draw_save();
        else {
            const page_t *p = &SECS[sec].p[pg[sec]];
            char t[32], *e = cat(t, p->title);
            if (sec == SEC_LFO) { e = cat(e, " "); e = put_int(e, (int32_t)lfo_n + 1, 0); }
            e = cat(e, "  ");
            e = put_int(e, (int32_t)pg[sec] + 1, 0);
            e = cat(e, "/");
            put_int(e, SECS[sec].n, 0);
            if (mfx_page()) draw_mfx(p, t);
            else {
                /* The FILTER page: its curve computed before anything is cleared (it takes a while), then the head, the
                   curve and the strip drawn back to back, the curve's canvas over its own box: no blank graph or strip
                   while a knob turns. */
                int fp = filter_page();
                if (fp) curve_compute();
#if VF_FLOW
                head_keep = fp && state == S_PLAY && ext_busy < 0 && !tables_missing;   /* (draw_flow below covers it) */
#endif
                draw_head(t);
                head_keep = 0;
                if (!fp) H->fill(0, 64, 240, 104, 0);
                else {                              /* (only around the curve's canvas: 4..235 x 64..159) */
                    H->fill(0, 64, 4, 104, 0);
                    H->fill(4 + CV_W, 64, 240 - 4 - CV_W, 104, 0);
                    H->fill(4, 64 + CV_H, CV_W, 104 - CV_H, 0);
                }
                if (sec == SEC_MULTI DRUMS(|| sec == SEC_MIX)) {
                    for (int k = 0; k < NPARTS; k++) {
                        char b[40], *e2 = put_int(b, k + 1, 0);
                        e2 = cat(e2, k == (int)settings.keys ? "* " : "  ");   /* (*: the keys play it) */
                        patch_label(e2, k ? (ploaded[k] >= 0 ? ploaded[k] : settings.psel[k - 1]) : sel);
                        while (*e2) e2++;
                        e2 = cat(e2, " ");
                        const char *nm = k ? (ploaded[k] >= 0 ? PP[k]->name : "") : cur.name;
                        for (int i = 0; i < 16 && nm[i]; i++) *e2++ = nm[i];
                        *e2 = 0;
                        H->text(6, 70 + k * 22, 200, 0, b, k ? 0xFFFFu : COL_HEAD, 0);
                        put_int(b, settings.plevel[k], 0);
                        DRUMS(if (sec == SEC_MIX) {     /* (MIX: the page's value of each part; DELAY, REVERB: the sends) */
                            const prm_t *q = &MIX_P[pg[SEC_MIX] < 5u ? pg[SEC_MIX] : pg[SEC_MIX] - 3u].p[k];
                            fmt(b, q, prm_get(q));
                        })
                        H->text(200, 70 + k * 22, 36, 0, b, COL_DIM, 2);
                    }
                } else if (sec == SEC_ARP) draw_arp();
                else if (p->env) draw_env(p->env);
                else if (fp) {
#if VF_FLOW
                    if (state == S_PLAY && ext_busy < 0 && !tables_missing) draw_flow();   /* (first: the head cleared its row) */
#endif
                    draw_curve();
                }
                else if (sec == SEC_SEL) {
                    char b[40], *e2;
                    for (uint32_t i = 0; i < 4u; i++) {
                        e2 = put_int(b, (int32_t)i + 1, 0);
                        e2 = cat(e2, " ");
                        if (!cur.p[i][VP_INCL]) cat(e2, "-");
                        else { e2 = cat(e2, FORMS[clampi(form_of(cur.p[i]), 0, 10)]); if (muted >> i & 1u) cat(e2, " MUTED"); }
                        H->text(20, 70 + (int32_t)i * 22, 200, 0, b, i == psel ? 0xFFFFu : COL_DIM, 0);
                    }
                }
                draw_params(p);
            }
        }
        if (sec != SEC_PLAY && !filter_page() && !mfx_page() && state == S_PLAY && ext_busy < 0 && !tables_missing)
            draw_legend(TRACK(sec == SEC_TRACK ? HB_TOP :) HB_TOP + 20);   /* (the tracker's page starts under it) */
        d_cpu = ~0u;
    }
#if VF_BARS
    {   /* a new note: the bars at it */
        static uint32_t d_note;
        if (note_gen != d_note) { d_note = note_gen; if (filter_page()) { curve_compute(); draw_curve(); } }
    }
#endif
    if (sec == SEC_ARP && arp_gen != arp_drawn && H->ms() - d_tick > 60u) { d_tick = H->ms(); draw_arp(); }
    if (sec == SEC_STEP && H->ms() - d_tick > 40u) {   /* the playhead, ~25 times a second */
        d_tick = H->ms();
        if ((uint32_t)step_now() != step_phase_drawn) draw_steps();
    }
    if (set_pending && H->ms() - set_t >= 500u) {   /* the settings to the host: in silence (above) */
        uint32_t sounding = an || asn DRUMS(|| vd_active(&dkit)) TRACK(|| tr_run);
        for (uint32_t v = 0; v < VMAX; v++) sounding |= slot[v] != 0;
        set_t = H->ms();
        if (sounding) { settings.gen++; SETTINGS_SAVE(); set_quiet = 0; }
        else if (!set_quiet) { SETTINGS_SAVE(); set_quiet = H->ms() | 1u; }
        else if (H->ms() - set_quiet > 3000u) set_pending = 0;   /* (silent since: the host has written it) */
    }
    if (arp_held && !arp_long && H->ms() - arp_t0 >= 600u) { arp_long = 1; goto_sec(SEC_ARP); }
    if (glo_held && !glo_long && H->ms() - glo_t0 >= 600u) { glo_long = 1; pg[SEC_GLO] = GLO_MFX; goto_sec(SEC_GLO); }
    DRUMS(if (fx_held && !fx_long && H->ms() - fx_t0 >= 600u) { fx_long = 1; if (sec != SEC_MIX) { pg[SEC_MIX] = 0; goto_sec(SEC_MIX); } })
    if (edit_held && !edit_long && H->ms() - edit_t0 >= 600u) {   /* EDIT held: MATRIX, or back to EDIT */
        edit_long = 1;
        goto_sec(sec == SEC_MTX ? SEC_EDIT : SEC_MTX);
    }
    {   /* the voice budget in the log (dock.py logs): the limit, a voice's cost and the cores' loads (per mille), and
         * how many notes took a sounding voice (by the load guard, in all) since the last line */
        static uint32_t t_log, d_guard, d_steal, d_sel = ~0u;
        if (state == S_PLAY && voices_pub && ((uint32_t)sel != d_sel || (H->ms() - t_log > 30000u && n_steal != d_steal))) {
            t_log = H->ms();
            H->log_u32("varia: limit", limit());
            H->log_u32("varia: cost/1000", (uint32_t)(vcost * 1000.0f));
            H->log_u32("varia: load0/1000", (uint32_t)(load0 * 1000.0f));
            H->log_u32("varia: load1/1000", (uint32_t)(load1 * 1000.0f));
            if (mfx_cost() > 0.0f) H->log_u32("varia: mfx/1000", mfx_ticks * 1000u / BLOCK_TICKS);   /* (core 0's) */
            H->log_u32("varia: by guard", n_guard - d_guard);
            H->log_u32("varia: taken", n_steal - d_steal);
            d_guard = n_guard; d_steal = n_steal; d_sel = (uint32_t)sel;
        }
    }
    TRACK(if (sec == SEC_TRACK) { tr_draw(0); leds(); tr_flush(); })   /* (its PLAY REC GLO lights: ours again) */
    uint32_t cpu = cpu0_pub << 16 ^ cpu1_pub ^ voices_pub << 28;
    if (cpu != d_cpu TRACK(&& sec != SEC_TRACK)) {
        d_cpu = cpu;
        if (sec != SEC_PLAY || splash()) draw_cpu();
        static uint32_t t_bars;
        if (sec == SEC_PLAY && !splash() && H->ms() - t_bars >= 200u) { t_bars = H->ms(); draw_bars(); }
    }
    if (sec == SEC_PLAY) {                      /* the splash: its bar while the tables build, and its end */
        static uint32_t t_spl, was = 1;
        uint32_t sp = (uint32_t)splash();
        if ((sp && H->ms() - t_spl >= 100u) || sp != was) { t_spl = H->ms(); if (sp) draw_splash(); else draw_play(); was = sp; }
    }
    if (smk TRACK(&& sec != SEC_TRACK)) {
        static uint32_t d_fad = ~0u;
        uint32_t g = fad_gen ^ ui_gen << 12 ^ fkey_now() << 3;
        if (g != d_fad || full) { d_fad = g; draw_faders(); }
    }
}

static int init(const hb_host_t *h)
{
    H = h;
    t_start = h->ms();
    smk = HB_HOST_HAS(H, board) && H->board == HB_BOARD_SMK37;
    va_set_cr(16);
    for (int k = 0; k < NPARTS; k++) va_ctl_reset(&pctl[k]);
    user_scan();
    DRUMS(vd_init(&dkit, &dcfg); va_space_init(&space);)
    if ((DRUMS(drums_load() != 0 &&) H->load(&settings, sizeof settings) != 0 && H->load(&settings, 12u) != 0 && H->load(&settings, 8u) != 0) || settings.sel < 0 || settings.sel >= (int32_t)n_patches()
        || settings.tempo < 40 || settings.tempo > 250) { settings.sel = 0; settings.tempo = 120; }
    va_set_tempo((float)settings.tempo);
    __builtin_memset(key_on, HB_NO_NOTE, sizeof key_on);
    hb_play_entry(H, key_play);                 /* PLAY's arpeggio and sequencer play VARIA (key_play) */
    TRACK(tr_init(H, &TKCB, TCH, HB_TOP + 16); tr_load(); tr_set_mask(0x1Fu); tr_view(t_sv = tr_has_song());)   /* (its page under the legend) */
    keys_to(settings.keys);
    octave_k = 2;
    sec = SEC_PLAY;
    sel = -1;
    start_patch((uint32_t)settings.sel);
    stopped = 1;                                /* nothing plays yet: build at once */
    H->log("varia: ready");
    return 0;
}
static void release(void)
{
    post(E_ALLOFF, 0, 0);
    for (uint32_t b = 0; b < 14u; b++) H->led(b, 0);   /* (the buttons dark: the next module lights its own) */
    if (smk) { H->led(HB_LED_XBTN(HB_BTN_FADER_BANK), 0); H->led(HB_LED_XBTN(HB_BTN_KNOB_BANK), 0); }
}

HB_DESC = {HB_ABI, "VARIA", init, release, note, cc, render, ui, draw, 0, 0, HB_F_PANEL | HB_F_DATA | HB_F_XBTN | HB_F_MIDI_RT | HB_F_ASK | HB_F_DRAW_MIDI, midi, data};
