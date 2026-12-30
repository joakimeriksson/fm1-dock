/* SPDX-License-Identifier: GPL-3.0-only */
/* The tracker (tracker.h; docs/TRACKER.md): its song, its playing (the audio interrupt's) and its page (the main
 * loop's). Moved here from pack.c, as it was: a pack built with the defaults plays and draws as before.
 *
 *   PRESETS (K4)   the row                    PLAY        play / stop (the pattern, or in SONG the song)
 *   SELECT (K2)    the track (its part: the keys)          REC         edit: the keys write the cell, then the next row
 *   ALGORITHM (K3) the tempo                  FX          OFF in the cell (edit)
 *   KNOB1 (K5)     the cell's note +- 1       EDIT (PARA) the cell cleared
 *   KNOB2 (K6)     its velocity               SEQ         the next row (a rest)
 *   KNOB3 (K7)     its FX: the CC number      ENV, LFO    (CHORD, NOTE REPEAT) the pattern before, after
 *                  (left from none: PC)
 *   KNOB4 (K8)     its FX: the CC value       ARP         the pattern copied into the next, and there
 *                  (PC: the program)
 *   SAVE (BT)      the song to flash          GLO (GLOBE) SONG: PRESETS the place, SELECT its pattern, KNOB1 that
 *                                                         pattern's length, FX a place inserted, EDIT one gone
 *   (TR_FX > 1)    SEL (SCALE) the FX slot KNOB3 and KNOB4 edit */
#include "tracker.h"

#define BARRIER() __asm__ volatile("" ::: "memory")
#define SONG1_MAGIC 0x31534B50u                 /* "PKS1": 8 patterns, 16 places (a pack's first songs) */

tr_song_t tr_song;
#define S tr_song
#if TR_TRACKS == 4u && TR_PATS == 16u && TR_ROWS == 16u && TR_ORDER == 128u && TR_NOTES == 3u && TR_FX == 1u && TR_WORDS == 24u
#if TR_TEXT
typedef char song_size_ok[sizeof(tr_song_t) == 8024u && __builtin_offsetof(tr_song_t, text) == 7448u ? 1 : -1];
#else
typedef char song_size_ok[sizeof(tr_song_t) == 7448u ? 1 : -1];   /* (the layout a pack's songs have) */
#endif
#endif
static const hb_host_t *H;
static const tr_cb_t *CB;
static uint8_t CH[TR_TRACKS];
static uint32_t Y0, LINES, mask = (1u << TR_TRACKS) - 1u, rf;

/* playing (the audio interrupt's; the main loop asks by t_req) */
#define CLK_UNIT (44100u * 60u / 6u * 256u)     /* a clock, six a row: when acc reaches it (acc += frames x BPM x 4,
                                                 * x 256: a swung step's fraction) */
enum { REQ_NONE, REQ_PAT, REQ_SONG, REQ_STOP };
static volatile uint8_t t_req, t_pat, t_row, t_opos, t_song, t_next = 0xFF;
volatile uint8_t tr_run;
static volatile uint8_t t_lp = 0xFF, t_lr, t_lo;   /* the row played last (its pattern, its place), for the page */
static uint32_t acc, step;
static uint8_t swing = 50;                      /* TR_SWG's: % of a row pair the even row lasts */
static uint8_t clk_age = 0xFF, clk_tick, clk_off;   /* blocks since the last F8; F8s since the last row (theirs or
                                                 * ours), the clocks that row came late (swing) */
static uint8_t snd[TR_TRACKS][TR_NOTES];        /* what each track plays now */
static uint8_t svel[TR_TRACKS], rpt[TR_TRACKS], rpt_n[TR_TRACKS], fresh[TR_TRACKS];   /* its velocity; its repeat:
                                                 * every rpt clocks (0: none), the clocks since; struck on this clock */
#define OQ 64u                                  /* to MIDI out, from the interrupt to the main loop */
static struct { uint8_t st, d1, d2; } oq[OQ];
static volatile uint32_t oq_w, oq_r;
static void out_put(uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t w = oq_w;
    if (w - oq_r >= OQ)
        return;
    oq[w % OQ].st = (uint8_t)st; oq[w % OQ].d1 = (uint8_t)d1; oq[w % OQ].d2 = (uint8_t)d2;
    BARRIER();
    oq_w = w + 1u;
}
static void t_note(uint32_t tr, uint32_t n, uint32_t vel)
{
    CB->note(tr, n, vel);
    out_put((vel ? 0x90u : 0x80u) | CH[tr], n, vel);
}
static void t_off(uint32_t tr)
{
    uint32_t i;
    for (i = 0; i < TR_NOTES; i++)
        if (snd[tr][i]) { t_note(tr, snd[tr][i], 0); snd[tr][i] = 0; }
}
static void t_all_off(void) { uint32_t tr; for (tr = 0; tr < TR_TRACKS; tr++) t_off(tr); }
/* a song may start with a setup: a first pattern shorter than TR_ROWS without a note, only FX (tools/midi2hbk.py makes
 * it). Played in time once, before the first bar, when the song starts on our own clock (a new patch gets time to
 * load); by MIDI clock, and each time the song goes round, it takes none: its FX just before the next row's */
static uint8_t t_setup;                         /* due before the next row */
static uint32_t has_setup(void)
{
    uint32_t p = S.order[0], r, tr;
    if (S.n_order < 2u || S.len[p] >= TR_ROWS) return 0;
    for (r = 0; r < S.len[p]; r++) for (tr = 0; tr < TR_TRACKS; tr++) if (S.c[p][r][tr].n[0]) return 0;
    return 1;
}
static uint8_t t_fine = TR_TIMED;               /* latched on transport start */
static uint32_t tr_timing(void)
{
    if (!has_setup()) return TR_TIMED;
    for (uint32_t t = 0; t < TR_TRACKS; t++)
        for (uint32_t i = 0; i < TR_FX; i++) {
            const uint8_t *f = S.c[S.order[0]][0][t].fx[i];
            if (f[0] == TR_FAST && f[1] < 100u) return f[1];
        }
    return TR_TIMED;
}
static void setup_fire(void)
{
    uint32_t p = S.order[0], r, tr, k;
    t_setup = 0;
    for (r = 0; r < S.len[p]; r++)
        for (tr = 0; tr < TR_TRACKS; tr++)
            for (k = 0; k < TR_FX; k++) {
                const uint8_t *f = S.c[p][r][tr].fx[k];
                if (!f[0] || !(mask >> tr & 1u)) continue;
                if (f[0] == TR_SWG) swing = (uint8_t)(f[1] < 50u ? 50u : f[1] > 75u ? 75u : f[1]);
                else if (f[0] <= TR_PC) {
                    CB->fx(tr, f[0], f[1]);
                    if (f[0] == TR_PC) out_put(0xC0u | CH[tr], f[1], 0); else out_put(0xB0u | CH[tr], f[0], f[1]);
                }
            }
}
static void row_fire(void)
{
    uint32_t tr, i, k;
    if (t_setup) setup_fire();
    for (tr = 0; tr < TR_TRACKS; tr++) {
        const tr_cell_t *c = &S.c[t_pat][t_row][tr];
        if (!(mask >> tr & 1u))
            continue;
        for (k = 0; k < TR_FX; k++) {           /* the FX first: a program change before the row's note plays the new
                                                 * sound, a CC what the note is to be */
            uint32_t fc = c->fx[k][0], fv = c->fx[k][1];
            if (fc == TR_PC) {
                CB->fx(tr, TR_PC, fv);
                out_put(0xC0u | CH[tr], fv, 0);
            } else if (fc == TR_SWG) {
                swing = (uint8_t)(fv < 50u ? 50u : fv > 75u ? 75u : fv);
            } else if (fc == TR_RPT) {
                rpt[tr] = (uint8_t)fv; rpt_n[tr] = 0; fresh[tr] = 1;   /* (from this row: the notes held, or the row's) */
            } else if (fc && fc < 128u) {
                CB->fx(tr, fc, fv);
                out_put(0xB0u | CH[tr], fc, fv);
            }
        }
        if (c->n[0]) {
            t_off(tr);
            for (k = 0; k < TR_FX && c->fx[k][0] != TR_RPT; k++) ;
            if (k == TR_FX || c->n[0] == TR_OFF) rpt[tr] = 0;   /* (a new note ends a repeat, unless it has its own) */
            rpt_n[tr] = 0; fresh[tr] = 1;
            svel[tr] = c->vel ? c->vel : 100u;
            if (c->n[0] != TR_OFF)
                for (i = 0; i < TR_NOTES; i++)
                    if (c->n[i] && c->n[i] < 128u) { snd[tr][i] = c->n[i]; t_note(tr, c->n[i], svel[tr]); }
        }
    }
    t_lp = t_pat;
    t_lr = t_row;
    t_lo = t_opos;
    if (++t_row >= S.len[t_pat]) {             /* the pattern's end: the next */
        t_row = 0;
        if (t_song) {
            t_opos = (uint8_t)((t_opos + 1u) % S.n_order);
            if (!t_opos && has_setup()) { t_setup = 1; t_opos = 1; }
            t_pat = S.order[t_opos];
        } else if (t_next < TR_PATS) {
            t_pat = t_next;
        }
        t_next = 0xFF;
    }
}
/* a clock: the row on every sixth, then the repeats due (a note struck on this clock is not struck again) */
static void t_clock(void)
{
    uint32_t tr, i;
    /* the row on every sixth clock; swung by MIDI clock (whole clocks): an odd row 1 or 2 late, the row after it as much
     * sooner. (What the last row was late, not the next one's number: after a pattern of an odd length two even rows
     * follow each other) */
    uint32_t late = clk_age > 50u || swing < 55u || !(t_row & 1u) ? 0u : swing < 63u ? 1u : 2u;
    if (++clk_tick >= 6u + late - clk_off) { clk_tick = 0; clk_off = (uint8_t)late; row_fire(); }
    for (tr = 0; tr < TR_TRACKS; tr++) {
        if (fresh[tr]) { fresh[tr] = 0; continue; }
        if (!rpt[tr] || !(mask >> tr & 1u) || ++rpt_n[tr] < rpt[tr]) continue;
        rpt_n[tr] = 0;
        for (i = 0; i < TR_NOTES; i++)
            if (snd[tr][i]) { t_note(tr, snd[tr][i], 0); t_note(tr, snd[tr][i], svel[tr]); }
    }
}
static void t_start(uint32_t song, uint32_t pat, uint32_t ext)   /* ext: by MIDI clock */
{
    uint32_t tr;
    t_all_off();
    for (tr = 0; tr < TR_TRACKS; tr++) rpt[tr] = 0;
    t_fine = (uint8_t)tr_timing();
    t_song = (uint8_t)song;
    t_setup = (uint8_t)(song && (ext || t_fine != TR_TIMED) && has_setup());
    t_opos = t_setup;
    t_pat = (uint8_t)(song ? S.order[t_opos] : pat);
    t_row = 0;
    t_next = 0xFF;
    acc = CLK_UNIT;                             /* (the first row now, with its clock) */
    swing = 50;
    clk_off = 0;
    clk_tick = 5;                               /* (by MIDI clock: on the next F8) */
    tr_run = 1;
}
void tr_stop(void)
{
    tr_run = 0;
    t_lp = 0xFF;
    t_all_off();
}
void tr_set_mask(uint32_t m) { mask = m & ((1u << TR_TRACKS) - 1u); }

void tr_rt(uint32_t st)
{
    if (st == 0xF8u) {
        clk_age = 0;
        if (tr_run) t_clock();
    } else if (st == 0xFAu) {
        t_start(t_song, t_pat, 1);
    } else if (st == 0xFBu) {
        tr_run = 1;
    } else if (st == 0xFCu) {
        tr_stop();
    }
}
uint32_t tr_begin(void)
{
    uint32_t r = 0;
    if (t_req) {
        uint32_t req = t_req;
        if (req == REQ_STOP) tr_stop();
        else t_start(req == REQ_SONG, t_pat, clk_age <= 50u);
        r = (req == REQ_STOP ? TR_STOPPED : TR_STARTED) | (clk_age > 50u ? TR_OWN : 0u);
        t_req = REQ_NONE;
    }
    step = tr_increment(S.bpm, t_fine);
    if (clk_age < 0xFFu) clk_age++;
    return r;
}
uint32_t tr_step(uint32_t k)
{
    if (tr_run && clk_age > 50u) {              /* (no MIDI clock for ~0.3 s: the tempo's, and our clock) */
        static uint32_t was;                    /* the last clock's step */
        uint32_t f, fired = 0;
        if (acc >= CLK_UNIT) {
            acc -= CLK_UNIT;
            fired = 1;
            if (CB->tick) CB->tick();
            t_clock();
        }
        /* swing: an odd row's clocks shorter (the row that last fired, t_lr), those of the even row before one (t_row,
         * the next) longer; an even row before another even one (a pattern of an odd length ends): straight */
        uint32_t st = swing == 50u || !((t_lr | t_row) & 1u) ? step : step * 50u / (t_lr & 1u ? 100u - swing : swing);
        if (fired && was && st != was) acc = (uint32_t)((float)acc * ((float)st / (float)was));   /* (the frames past the
                                                 * clock, at the new one's pace: swing kept no tempo without) */
        was = st;
        f = (CLK_UNIT - acc + st - 1u) / st;    /* frames to the next clock, on the 32-frame grid */
        f = (f + 31u) & ~31u;
        if (f < k) k = f;
        acc += k * st;
    }
    return k;
}

/* ---- the page (the main loop) */
static uint8_t e_pat, e_row, editing, song_view, o_pos, e_fx;
uint8_t tr_e_tr;
#define e_tr tr_e_tr
static uint8_t last_row = 0xFF;                 /* the cell the last key wrote (a chord's next notes go there too) */
static uint32_t last_ms, say_t;
static const char *say;
#define MAXL 11u
static uint32_t row_key[MAXL], top_key, bot_key;   /* what each line shows (drawn again when it changes) */

static void say_it(const char *s) { say = s; say_t = H->ms() | 1u; }
static void keys_to_track(void) { if (HB_HOST_HAS(H, key_ch)) H->key_ch(CH[e_tr]); }
static void next_row(void) { e_row = (uint8_t)((e_row + 1u) % S.len[e_pat]); }

static void t_write(uint32_t key, uint32_t vel)  /* edit: a key writes the cell (with the last within 40 ms: a chord) */
{
    uint32_t now = H->ms(), i;
    tr_cell_t *c;
    if (last_row < TR_ROWS && now - last_ms < 40u) {
        c = &S.c[e_pat][last_row][e_tr];
        for (i = 0; i < TR_NOTES && c->n[i] && c->n[i] != TR_OFF; i++) ;
        if (i < TR_NOTES) c->n[i] = (uint8_t)key;
        last_ms = now;
        return;
    }
    c = &S.c[e_pat][e_row][e_tr];
    c->n[0] = (uint8_t)key;
    for (i = 1; i < TR_NOTES; i++) c->n[i] = 0;
    c->vel = (uint8_t)(vel ? vel : 100u);
    last_row = e_row;
    last_ms = now;
    next_row();
}
void tr_key(uint32_t ch, uint32_t key, uint32_t vel)
{
    if (editing && vel && !song_view && (ch & 15u) == CH[e_tr])
        t_write(key, vel);
}

static int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
void tr_ui(uint32_t ev, int32_t arg)
{
    uint32_t kind = HB_EV_KIND(ev), id = HB_EV_ID(ev), i;
    tr_cell_t *c = &S.c[e_pat][e_row][e_tr];
    uint8_t *fx = c->fx[e_fx];
    last_row = 0xFF;
    if (kind == HB_EV_ENC) {
        if (song_view) {
            if (id == HB_ENC_PRESETS) o_pos = (uint8_t)clampi((int32_t)o_pos + arg, 0, (int32_t)S.n_order - 1);
            else if (id == HB_ENC_SELECT) S.order[o_pos] = (uint8_t)clampi((int32_t)S.order[o_pos] + arg, 0, TR_PATS - 1);
            else if (id == HB_ENC_KNOB1) { uint32_t p = S.order[o_pos]; S.len[p] = (uint8_t)clampi((int32_t)S.len[p] + arg, 1, TR_ROWS); }
            else if (id == HB_ENC_ALGORITHM) S.bpm = (uint8_t)clampi((int32_t)S.bpm + arg, 40, 240);
            return;
        }
        switch (id) {
        case HB_ENC_PRESETS: {
            int32_t l = (int32_t)S.len[e_pat];
            e_row = (uint8_t)((((int32_t)e_row + arg) % l + l) % l);
            break; }
        case HB_ENC_SELECT: e_tr = (uint8_t)clampi((int32_t)e_tr + arg, 0, (int32_t)TR_TRACKS - 1); keys_to_track(); break;
        case HB_ENC_ALGORITHM: S.bpm = (uint8_t)clampi((int32_t)S.bpm + arg, 40, 240); break;
        case HB_ENC_KNOB1:                      /* (a note's, a chord's all) */
            if (c->n[0] && c->n[0] != TR_OFF)
                for (i = 0; i < TR_NOTES; i++)
                    if (c->n[i]) c->n[i] = (uint8_t)clampi((int32_t)c->n[i] + arg, 1, 127);
            break;
        case HB_ENC_KNOB2: c->vel = (uint8_t)clampi((int32_t)(c->vel ? c->vel : 100u) + arg, 1, 127); break;
        case HB_ENC_KNOB3:                      /* none, CC 1..127; left from none: PC, a program change; then RPT, SWG */
            if (fx[0] == TR_SWG) fx[0] = arg > 0 ? (uint8_t)TR_RPT : 127u;
            else if (fx[0] == TR_RPT) fx[0] = arg > 0 ? (uint8_t)TR_PC : (uint8_t)TR_SWG;
            else if (fx[0] == TR_PC) fx[0] = arg > 0 ? 0u : (uint8_t)TR_RPT;
            else if (!fx[0] && arg < 0) fx[0] = (uint8_t)TR_PC;
            else fx[0] = (uint8_t)clampi((int32_t)fx[0] + arg, 0, 127);
            break;
        case HB_ENC_KNOB4: fx[1] = (uint8_t)clampi((int32_t)fx[1] + arg, 0, 127); break;
        default: break;
        }
        return;
    }
    if (kind != HB_EV_BTN_DOWN)
        return;
    switch (id) {
    case HB_BTN_PLAY:
        if (!tr_run) t_pat = e_pat;
        BARRIER();
        t_req = tr_run ? REQ_STOP : song_view ? REQ_SONG : REQ_PAT;
        break;
    case HB_BTN_REC: editing ^= 1u; break;
    case HB_BTN_GLO: song_view ^= 1u; rf = 1; break;
#if TR_FX > 1
    case HB_BTN_SEL: e_fx = (uint8_t)((e_fx + 1u) % TR_FX); break;
#endif
    case HB_BTN_SAVE:
        S.magic = TR_MAGIC;
        say_it(CB->save && !CB->save(&S, sizeof S) ? "SAVED" : "NOT SAVED");
        break;
    case HB_BTN_FX:
        if (song_view) {                        /* a place inserted after this one (its pattern again) */
            if (S.n_order < TR_ORDER) {
                for (i = S.n_order; i > o_pos + 1u; i--) S.order[i] = S.order[i - 1u];
                S.order[o_pos + 1u] = S.order[o_pos];
                S.n_order++;
                o_pos++;
            }
        } else if (editing) {
            c->n[0] = TR_OFF;
            for (i = 1; i < TR_NOTES; i++) c->n[i] = 0;
            next_row();
        }
        break;
    case HB_BTN_EDIT:
        if (song_view) {
            if (S.n_order > 1u) {
                for (i = o_pos; i + 1u < S.n_order; i++) S.order[i] = S.order[i + 1u];
                S.n_order--;
                if (o_pos >= S.n_order) o_pos = (uint8_t)(S.n_order - 1u);
            }
        } else {
            uint8_t *b = (uint8_t *)c;
            for (i = 0; i < sizeof *c; i++) b[i] = 0;
        }
        break;
    case HB_BTN_SEQ: if (!song_view) next_row(); break;
    case HB_BTN_ENV: case HB_BTN_LFO:
        e_pat = (uint8_t)((e_pat + (id == HB_BTN_LFO ? 1u : TR_PATS - 1u)) % TR_PATS);
        if (e_row >= S.len[e_pat]) e_row = 0;
        if (tr_run && !t_song) t_next = e_pat;  /* (playing: it follows at the pattern's end) */
        break;
    case HB_BTN_ARP:                            /* the pattern copied into the next, and there */
        if (e_pat + 1u < TR_PATS) {
            for (i = 0; i < sizeof S.c[0]; i++) ((uint8_t *)S.c[e_pat + 1u])[i] = ((const uint8_t *)S.c[e_pat])[i];
            S.len[e_pat + 1u] = S.len[e_pat];
            e_pat++;
            if (tr_run && !t_song) t_next = e_pat;
            say_it("COPIED");
        }
        break;
    default: break;
    }
}

/* drawing: a line a canvas (240 x 16), what it shows hashed, drawn again when that changes */
#define C_BG   0x0000u
#define C_DIM  HB_RGB(110, 110, 120)
#define C_HI   HB_RGB(60, 50, 110)
#define C_REC  HB_RGB(120, 30, 40)
#define C_PLAY HB_RGB(25, 50, 35)
static const uint16_t TCOL[5] = {HB_RGB(110, 170, 240), HB_RGB(240, 150, 90), HB_RGB(110, 210, 140), HB_RGB(190, 150, 240),
                                 HB_RGB(240, 220, 110)};
static const char NOTE_N[] = "C-C#D-D#E-F-F#G-G#A-A#B-";
static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static uint32_t mix_cell(uint32_t h, const tr_cell_t *c)
{
    uint32_t k;
    for (k = 0; k < TR_NOTES; k++) h = mix(h, c->n[k]);
    h = mix(h, c->vel);
    for (k = 0; k < TR_FX; k++) h = mix(mix(h, c->fx[k][0]), c->fx[k][1]);
    return h;
}
static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }
static char *num(char *o, uint32_t v, uint32_t w)   /* v in w digits at least */
{
    char b[4];
    uint32_t n = 0;
    do { b[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 4u);
    while (n < w) b[n++] = '0';
    while (n) *o++ = b[--n];
    *o = 0;
    return o;
}
static char *note_name(char *o, uint32_t n)
{
    *o++ = NOTE_N[(n % 12u) * 2u];
    *o++ = NOTE_N[(n % 12u) * 2u + 1u];
    *o++ = (char)('0' + (n / 12u ? n / 12u - 1u : 0u));
    *o = 0;
    return o;
}
static void cell_text(char *o, const tr_cell_t *c)
{
    uint32_t i, k = 0, f = 0;
    if (!c->n[0]) { o = put(o, "..."); }
    else if (c->n[0] == TR_OFF) { o = put(o, "OFF"); }
    else {
        o = note_name(o, c->n[0]);
        for (i = 1; i < TR_NOTES; i++) if (c->n[i]) k++;
        if (k) { *o++ = '+'; *o++ = (char)('0' + k); *o = 0; }
    }
    for (i = 0; i < TR_FX; i++) f |= c->fx[i][0];
    if (f) put(o, "*");
}
static const char *tname(uint32_t tr)
{
    static char t[8];
    const char *s = CB->name ? CB->name(tr) : 0;
    if (s) return s;
    num(put(t, "TRACK "), tr + 1u, 1);
    return t;
}
static int32_t col_x(uint32_t tr) { return 24 + (int32_t)(tr * ((240u - 24u) / TR_TRACKS)); }
#define COL_W ((int32_t)((240u - 24u) / TR_TRACKS))

static void draw_row(uint32_t line, uint32_t row, uint32_t full)
{
    char t[16];
    uint32_t tr, h = 2166136261u, play = t_lp == e_pat && t_lr == row && tr_run;
    if (row < S.len[e_pat]) {
        h = mix(mix(mix(mix(h, row + 1u), play), row == e_row ? e_tr + 1u : 0u), editing);
        for (tr = 0; tr < TR_TRACKS; tr++) h = mix_cell(h, &S.c[e_pat][row][tr]);
    }
    if (!full && row_key[line] == h)
        return;
    row_key[line] = h;
    H->cv_begin(240, 16, play ? C_PLAY : C_BG);
    if (row < S.len[e_pat]) {
        num(t, row, 2);
        H->cv_text(2, 0, 0, t, row % 4u ? C_DIM : 0xFFFFu);
        for (tr = 0; tr < TR_TRACKS; tr++) {
            if (row == e_row && tr == e_tr)
                H->cv_rect(col_x(tr), 0, COL_W - 2, 16, editing ? C_REC : C_HI);
            cell_text(t, &S.c[e_pat][row][tr]);
            H->cv_text(col_x(tr) + 3, 0, 0, t, TCOL[tr % 5u]);
        }
    }
    H->cv_blit(0, (int32_t)Y0 + 40 + 16 * (int32_t)line);
}
static void draw_song_row(uint32_t line, uint32_t at, uint32_t full)   /* line: on the screen; at: the song's place */
{
    char t[24], *o;
    uint32_t h = 2166136261u, p = at < S.n_order ? S.order[at] : 0, play = tr_run && t_song && t_opos == at;
    if (at < S.n_order) h = mix(mix(mix(mix(mix(h, at + 1u), p), S.len[p]), play), at == o_pos);
    if (!full && row_key[line] == h)
        return;
    row_key[line] = h;
    H->cv_begin(240, 16, play ? C_PLAY : C_BG);
    if (at < S.n_order) {
        if (at == o_pos) H->cv_rect(0, 0, 240, 16, C_HI);
        num(t, at + 1u, 2);
        H->cv_text(4, 0, 0, t, C_DIM);
        o = put(t, "PATTERN ");
        o = num(o, p + 1u, 1);
        o = put(o, "   ");
        o = num(o, S.len[p], 2);
        put(o, " ROWS");
        H->cv_text(40, 0, 0, t, 0xFFFFu);
    }
    H->cv_blit(0, (int32_t)Y0 + 40 + 16 * (int32_t)line);
}
void tr_draw(uint32_t full)
{
    char t[40], *o;
    uint32_t i, first, h, now = H->ms();
    const tr_cell_t *c = &S.c[e_pat][e_row][e_tr];
    if (rf) {                                   /* (the view changed: all of it again) */
        rf = 0;
        H->fill(0, (int32_t)Y0, 240, 240 - (int32_t)Y0, 0);
        full = 1;
    }
    if (say_t && now - say_t > 1500u) { say_t = 0; say = 0; }
    if (tr_run && t_song && !editing && t_lp < TR_PATS) {  /* a song playing: the page follows it (its place, its pattern, its row) */
        o_pos = t_lo;
        e_pat = t_lp;
        e_row = t_lr;
        c = &S.c[e_pat][e_row][e_tr];
    }
    h = mix(mix(mix(mix(mix(mix(2166136261u, e_pat), S.bpm), tr_run), editing), song_view), say ? 1u + (uint32_t)say[0] : 0u);
    uint32_t fine = tr_timing();
    h = mix(h, fine);
    if (full || h != top_key) {
        top_key = h;
        H->cv_begin(240, 36, C_BG);
        o = put(t, song_view ? "SONG" : "PAT ");
        if (!song_view) o = num(o, e_pat + 1u, 1);
        o = put(o, "  ");
        o = num(o, S.bpm, 1);
        if (fine < 100u && S.bpm < 240u) { *o++ = '.'; num(o, fine, 2); }
        else put(o, " BPM");
        H->cv_text(4, 2, 0, t, 0xFFFFu);
        H->cv_text(140, 2, 0, say ? say : tr_run ? "PLAY" : "STOP", say ? HB_RGB(255, 210, 80) : tr_run ? HB_RGB(110, 220, 120) : C_DIM);
        if (editing) H->cv_text(204, 2, 0, "REC", HB_RGB(255, 90, 90));
        if (!song_view)
            for (i = 0; i < TR_TRACKS; i++) {
                const char *s = tname(i);
                uint32_t k, w = TR_TRACKS > 4u ? 5u : 7u;
                for (k = 0; s[k] && k < w; k++) t[k] = s[k];
                t[k] = 0;
                H->cv_text(col_x(i) + 3, 20, 0, t, TCOL[i % 5u]);
            }
        H->cv_blit(0, (int32_t)Y0);
    }
    if (song_view) {
        first = o_pos < 5u ? 0u : o_pos - 5u;  /* (the place kept in view) */
        if (first + LINES > S.n_order) first = S.n_order > LINES ? S.n_order - LINES : 0u;
        for (i = 0; i < LINES; i++) draw_song_row(i, first + i, full);
    } else {
        first = e_row < 5u ? 0u : e_row - 5u;   /* (the cursor's row kept in view) */
        if (first + LINES > S.len[e_pat]) first = S.len[e_pat] > LINES ? S.len[e_pat] - LINES : 0u;
        for (i = 0; i < LINES; i++) draw_row(i, first + i, full);
    }
    h = song_view ? 1u : mix(mix_cell(mix(2166136261u, e_tr), c), e_fx);   /* the bottom line: the cell under the cursor */
    if (full || h != bot_key) {
        bot_key = h;
        o = t;
        if (!song_view) {
            const uint8_t *fx = c->fx[e_fx];
            o = put(o, tname(e_tr));
            o = put(o, "  V");
            o = num(o, c->vel ? c->vel : 100u, 1);
            if (TR_FX > 1u) { o = put(o, "  F"); o = num(o, e_fx + 1u, 1); }
            if (fx[0] == TR_PC) { o = put(o, "  PC "); num(o, fx[1], 1); }
            else if (fx[0] == TR_RPT) { o = put(o, "  RPT "); num(o, fx[1], 1); }
            else if (fx[0] == TR_FAST) { o = put(o, " FAST "); num(o, fx[1], 2); }
            else if (fx[0] == TR_SWG) { o = put(o, "  SWG "); num(o, fx[1], 1); }
            else if (fx[0]) { o = put(o, "  CC"); o = num(o, fx[0], 1); o = put(o, "="); num(o, fx[1], 1); }
        } else {
            put(o, "PLAY: the song from the top");
        }
        H->cv_begin(240, 16, C_BG);
        H->cv_text(4, 0, 0, t, C_DIM);
        H->cv_blit(0, 222);
    }
    H->led(HB_BTN_PLAY, tr_run);
    H->led(HB_BTN_REC, editing);
    H->led(HB_BTN_GLO, song_view);
}

uint32_t tr_buttons(uint32_t *lit)
{
    *lit = (tr_run ? 1u << HB_BTN_PLAY : 0u) | (editing ? 1u << HB_BTN_REC : 0u) | (song_view ? 1u << HB_BTN_GLO : 0u);
    return (1u << HB_BTN_PLAY | 1u << HB_BTN_REC | 1u << HB_BTN_GLO | 1u << HB_BTN_SAVE | 1u << HB_BTN_EDIT |
            1u << HB_BTN_ENV | 1u << HB_BTN_LFO | 1u << HB_BTN_ARP) | (song_view || editing ? 1u << HB_BTN_FX : 0u) |
           (song_view ? 0u : 1u << HB_BTN_SEQ);
}

void tr_flush(void)                             /* the tracker's notes out over MIDI (before, between and after
                                                 * the drawing: a page drawn takes some ms) */
{
    while (oq_r != oq_w) {
        uint32_t r = oq_r;
        BARRIER();
        H->midi_send(oq[r % OQ].st, oq[r % OQ].d1, oq[r % OQ].d2);
        oq_r = r + 1u;
    }
}

static void song_new(void)
{
    uint32_t i;
    uint8_t *b = (uint8_t *)&S;
    for (i = 0; i < sizeof S; i++) b[i] = 0;
    S.magic = TR_MAGIC;
    S.bpm = 120;
    S.n_order = 1;
    S.w_part = 0xFFu;
    for (i = 0; i < TR_PATS; i++) S.len[i] = TR_ROWS;
}

/* the song from flash: one of this layout as it is; a pack's "PKS1" (3104 bytes: 8 patterns, 16 places) moved into
 * place with the rest empty; else a new one */
#define SONG1_SIZE (8u + 8u + 16u + 8u * TR_ROWS * 4u * sizeof(tr_cell_t))   /* magic bpm n_order spare[2], len, order, c */
/* a module's own first song (TR_DEFAULT_SONG: its tr_default_song.h, found by its include path, has
 * tr_default_song[], a song of this layout): what plays when there is none in flash, as the module comes. SAVE
 * keeps one of the player's instead; the page's Presets box or tools/dock.py bank-put puts another there */
#ifdef TR_DEFAULT_SONG
#include "tr_default_song.h"
typedef char default_song_ok[sizeof tr_default_song == sizeof(tr_song_t) ? 1 : -1];
#endif
static void song_first(void)
{
#ifdef TR_DEFAULT_SONG
    uint8_t *b = (uint8_t *)&S;
    uint32_t i;
    for (i = 0; i < sizeof S; i++) b[i] = tr_default_song[i];
    if (S.magic == TR_MAGIC) return;
#endif
    song_new();
}

void tr_load(void)
{
    uint8_t *b = (uint8_t *)&S;
    uint32_t i;
    (void)b;
    if (!CB->load) { song_first(); goto checked; }
    if (!CB->load(&S, sizeof S) && S.magic == TR_MAGIC) {
#if TR_WORDS
        if (S.n_words > TR_WORDS) S.n_words = TR_WORDS;
#endif
    }
#if TR_WORDS && TR_TEXT
    else if (!CB->load(&S, __builtin_offsetof(tr_song_t, text)) && S.magic == TR_MAGIC) {   /* (saved without the
                                                 * words as written: they stay empty) */
        for (i = __builtin_offsetof(tr_song_t, text); i < sizeof S; i++) b[i] = 0;
        if (S.n_words > TR_WORDS) S.n_words = TR_WORDS;
    }
#endif
#if TR_TRACKS == 4u && TR_FX == 1u && TR_NOTES == 3u && TR_PATS >= 8u && TR_ORDER >= 16u
    else if (!CB->load(&S, SONG1_SIZE) && S.magic == SONG1_MAGIC) {
        /* PKS1: magic bpm n_order spare[2] len[8] order[16] c[8] at 0, 4, 5, 6, 8, 16, 32 */
        const uint32_t c_old = 32u, c_new = (uint32_t)((uint8_t *)S.c - b), n_c = 8u * sizeof S.c[0];
        for (i = n_c; i--; ) b[c_new + i] = b[c_old + i];          /* (upwards, from the end) */
        for (i = 16u; i--; ) S.order[i] = b[16u + i];
        for (i = 16u; i < TR_ORDER; i++) S.order[i] = 0;
        for (i = 8u; i < TR_PATS; i++) S.len[i] = TR_ROWS;
        for (i = c_new + n_c; i < sizeof S; i++) b[i] = 0;       /* (patterns 9-16, the words) */
        S.magic = TR_MAGIC;
        S.w_part = 0xFFu;
        S.n_words = 0;
    }
#endif
    else {
        song_first();                           /* (none in flash: the module's own, or a new one) */
        goto checked;
    }
    if (S.bpm < 40u || S.bpm > 240u || !S.n_order || S.n_order > TR_ORDER)
        song_first();
checked:
    for (i = 0; i < TR_PATS; i++)               /* (whatever was kept, within its ranges) */
        if (!S.len[i] || S.len[i] > TR_ROWS) S.len[i] = TR_ROWS;
    for (i = 0; i < TR_ORDER; i++)
        if (S.order[i] >= TR_PATS) S.order[i] = 0;
}

void tr_init(const hb_host_t *h, const tr_cb_t *cb, const uint8_t *ch, uint32_t y0)
{
    uint32_t i;
    H = h;
    CB = cb;
    for (i = 0; i < TR_TRACKS; i++) CH[i] = ch[i];
    Y0 = y0;
    LINES = (222u - 40u - y0) / 16u;
    if (LINES > MAXL) LINES = MAXL;
    oq_w = oq_r = 0;
    tr_run = 0; t_req = REQ_NONE; t_lp = 0xFF; clk_age = 0xFF;
    for (i = 0; i < sizeof snd; i++) ((uint8_t *)snd)[i] = 0;
    e_pat = e_row = e_tr = 0; editing = song_view = 0; o_pos = 0; t_pat = 0; e_fx = 0;
}
