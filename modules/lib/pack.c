/* SPDX-License-Identifier: GPL-3.0-only */
/* A pack: several synths at once, each on its own MIDI channel, as one module, with a tracker that plays them. A pack
 * is a module.cfg with `parts = ensemble:1 arp2600:2 minipops:10` (BAND): tools/hbmod.py builds each part from its
 * own directory with its own flags, under its own descriptor's name (HB_PART, hb_module.h), and this file with
 * pack_parts.h, the list. The host sees one synth; the pack is the host to its parts:
 *
 *   notes, CCs    by channel to the part on it. The keys play the part in front (hb_host_t.key_ch tells the host its
 *                 channel), and so do PLAY's arpeggio (the part it was switched on in) and steps (each lane on its
 *                 part). They reach the parts in the audio interrupt, just before the parts render (a queue), where
 *                 the tracker's notes are given too: a part never gets a note in the middle of another
 *   SEL           (the SMK-37's SCALE) the next part in front; after the last, the tracker's page, then MIX
 *   the screen    the part in front draws it and gets the knobs and buttons; the others run with a host whose
 *                 drawing, LEDs and settings do nothing (each starts from its defaults)
 *   the sound     every part renders into the block (each adds into it), at its level (MIX: KNOB1..4 the parts'
 *                 levels, 0..100 %, SELECT the next four; SEQ: the part last turned keeps its own sequencer with
 *                 the tracker, or leaves it off for the tracker to play; the pack's settings, apart from the song)
 *
 * The tracker (its page, after the parts): a track for each of the first four parts, 16 patterns of up to 16
 * rows, a song of up to 128 patterns in order (4 minutes at 123 BPM). The song may carry words: up to 24 lines
 * of text that the pack hands at its start to one part (w_part) by that part's data(): 'w' (all cleared), then
 * 'W' [index] [text, NUL-terminated] each (VOCODER's song words, its CC 75 64..87), and where the song has them, the
 * words as written for the part's screen: 'T' [index] [text, NUL-terminated] (a part without them takes no 'T': it
 * is not missed). A cell is a note (or a chord of up to 3, OFF, or nothing: the note
 * before goes on), its velocity, and a CC or a program change to the track's part (FX). It plays in the audio interrupt, a row at a time,
 * on a 32-frame grid (0.7 ms); MIDI clock (any input), while it comes, paces it instead (6 a row), start and stop
 * too. What it plays also goes out over MIDI, on the part's channel. Its song is the pack's bank (SAVE).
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
 *                                                         pattern's length, FX a place inserted, EDIT one gone */
#include <stdint.h>
#include "hb_module.h"
#include "pack_parts.h"                         /* PACK_NAME, PACK_SAYS, PACK_PARTS: X(descriptor, channel - 1) ... */

#define X(d, c) extern const hb_module_t d;
PACK_PARTS
#undef X
static const struct { const hb_module_t *m; uint8_t ch; } PART[] = {
#define X(d, c) {&d, c},
    PACK_PARTS
#undef X
};
#define N_PART (sizeof PART / sizeof PART[0])
#define TRK N_PART                              /* the tracker's page: focus after the parts */
#define MIXP (N_PART + 1u)                      /* the mix page: after the tracker */
#define N_PAGES (N_PART + 2u)
#define BARRIER() __asm__ volatile("" ::: "memory")

static const hb_host_t *H;
static hb_host_t ph;                            /* the parts' host: H's, drawing only for the part in front */
static uint32_t focus, on_mask, refresh = 1, banner_t;
static volatile uint32_t cur = N_PART;          /* the part being called (N_PART: none drawn; the audio interrupt's) */
#define BANNER_MS 900u

/* a part draws only while it is the one called and in front (cur N_PART, none called, is also the tracker's page:
 * with the tracker in front, no part is) */
static uint32_t front(void) { return cur == focus && focus < N_PART; }
static void p_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c) { if (front()) H->fill(x, y, w, h, c); }
static void p_text(int32_t x, int32_t y, int32_t w, uint32_t big, const char *s, uint16_t fg, uint32_t c)
{
    if (front()) H->text(x, y, w, big, s, fg, c);
}
static void p_cv_begin(int32_t w, int32_t h, uint16_t bg) { if (front()) H->cv_begin(w, h, bg); }
static void p_cv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c) { if (front()) H->cv_rect(x, y, w, h, c); }
static void p_cv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c) { if (front()) H->cv_line(x0, y0, x1, y1, c); }
static void p_cv_pixel(int32_t x, int32_t y, uint16_t c) { if (front()) H->cv_pixel(x, y, c); }
static void p_cv_text(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t fg) { if (front()) H->cv_text(x, y, big, s, fg); }
static void p_cv_blit(int32_t x, int32_t y) { if (front()) H->cv_blit(x, y); }
static void p_blit(int32_t x, int32_t y, int32_t w, int32_t h, const uint16_t *px) { if (front()) H->blit(x, y, w, h, px); }
static void p_led(uint32_t id, uint32_t on) { if (front()) H->led(id, on); }
static uint8_t in_irq;                          /* (a part called from the audio interrupt: no log) */
static void p_log(const char *s) { if (!in_irq) H->log(s); }
static void p_log_u32(const char *s, uint32_t v) { if (!in_irq) H->log_u32(s, v); }
/* settings and banks: the pack's are its own; a part starts from its defaults and keeps nothing */
static int p_load(void *p, uint32_t n) { (void)p; (void)n; return -1; }
static void p_save(const void *p, uint32_t n) { (void)p; (void)n; }
static int p_bank_load(void *p, uint32_t n) { (void)p; (void)n; return -1; }
static int p_bank_save(const void *p, uint32_t n) { (void)p; (void)n; return -1; }
static int p_bank_load_n(uint32_t i, void *p, uint32_t n) { (void)i; (void)p; (void)n; return -1; }
static int p_bank_save_n(uint32_t i, const void *p, uint32_t n) { (void)i; (void)p; (void)n; return -1; }
static uint32_t p_bank_free(void) { return 0; }
static void p_sense_set(uint32_t on, uint32_t d, uint32_t c, uint32_t x) { (void)on; (void)d; (void)c; (void)x; }
/* keys: the pack's, played by note(); a part asks for nothing and has no play entry of its own */
static void p_key_base(uint32_t n) { (void)n; }
static uint32_t p_key_note(uint32_t note, uint32_t k, uint32_t vel) { (void)k; (void)vel; return note; }
static void p_play_entry(void (*play)(uint32_t note, uint32_t vel)) { (void)play; }
static void p_key_ch(uint32_t ch) { (void)ch; }

static int32_t part_of(uint32_t ch)             /* the part on channel ch, -1: none (or it did not start) */
{
    uint32_t i;
    for (i = 0; i < N_PART; i++)
        if (PART[i].ch == ch)
            return on_mask >> i & 1u ? (int32_t)i : -1;
    return -1;
}

/* ---- to the parts: in the audio interrupt only. note(), cc(), midi() from the main loop queue what they get */
enum { Q_NOTE, Q_CC, Q_MIDI };
#define QN 256u
static struct { uint8_t how, st, d1, d2; } q[QN];
static volatile uint32_t q_w, q_r;
static void q_put(uint32_t how, uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t w = q_w;
    if (w - q_r >= QN)
        return;
    q[w % QN].how = (uint8_t)how; q[w % QN].st = (uint8_t)st; q[w % QN].d1 = (uint8_t)d1; q[w % QN].d2 = (uint8_t)d2;
    BARRIER();
    q_w = w + 1u;
}
static void give(uint32_t how, uint32_t st, uint32_t d1, uint32_t d2)   /* (to the part on st's channel) */
{
    int32_t i = part_of(st & 15u);
    const hb_module_t *m;
    uint32_t kind = st & 0xF0u;
    if (i < 0)
        return;
    m = PART[i].m;
    if (how == Q_NOTE) {
        m->note(0, d1, d2);
    } else if (how == Q_CC) {
        if (m->midi) m->midi(0xB0u, d1, d2);
        else if (m->cc) m->cc(0, d1, d2);
    } else if (m->midi) {
        m->midi(kind, d1, d2);                  /* (to the part as channel 1, as a synth of its own hears the keys) */
    } else if (kind == 0x90u || kind == 0x80u) {
        m->note(0, d1, kind == 0x90u ? d2 : 0u);
    } else if (kind == 0xB0u && m->cc) {
        m->cc(0, d1, d2);
    }
}

/* ---- the tracker's song (the pack's bank) */
#define T_ROWS 16u
#define T_PATS 16u
#define T_ORDER 128u
#define T_WORDS 24u
#define T_WLEN 48u
#define T_TLEN 24u                              /* a word as written (for the part's screen), its NUL in it */
#define T_TR (N_PART < 4u ? N_PART : 4u)
#define T_NOTES 3u
#define T_OFF 0xFFu
#define SONG_MAGIC 0x32534B50u                  /* "PKS2" (a "PKS1" song, 8 patterns and 16 places, is taken too) */
#define SONG1_MAGIC 0x31534B50u
typedef struct { uint8_t n[T_NOTES], vel, fxc, fxv; } cell_t;   /* n[0] 0: nothing, T_OFF: OFF; fxc 0: no FX,
                                                 * 1..127 that CC, T_PC a program change (fxv the program) */
#define T_PC 128u
typedef struct {
    uint32_t magic;
    uint8_t bpm, n_order, w_part, n_words;      /* w_part: the part the words go to, 0xFF none */
    uint8_t len[T_PATS], order[T_ORDER];
    cell_t c[T_PATS][T_ROWS][4];
    char words[T_WORDS][T_WLEN];                /* NUL-padded; the first n_words of them */
    char text[T_WORDS][T_TLEN];                 /* the words as written, NUL-padded; none in a song saved without */
} song_t;                                       /* 8 + 16 + 128 + 16 x 16 x 4 x 6 + 24 x 48 + 24 x 24 = 8024 bytes,
                                                 * at: len 8, order 24, c 152, words 6296, text 7448 */
static song_t S;
#define SONG2_SIZE 7448u                        /* a PKS2 song without the text (tools/song.py --no-text, or older) */
typedef char song_size_ok[sizeof(song_t) == 8024u && __builtin_offsetof(song_t, text) == SONG2_SIZE ? 1 : -1];

/* playing (the audio interrupt's; the main loop asks by t_req) */
#define CLK_UNIT (44100u * 60u / 6u)            /* a clock, six a row: when acc reaches it (acc += frames x BPM x 4) */
enum { REQ_NONE, REQ_PAT, REQ_SONG, REQ_STOP };
static volatile uint8_t t_req, t_run, t_pat, t_row, t_opos, t_song, t_next = 0xFF;
static volatile uint8_t t_lp = 0xFF, t_lr;      /* the row played last (its pattern), for the page */
static uint32_t acc;
static uint8_t clk_age = 0xFF, clk_tick;        /* blocks since the last F8; F8s since the last row (theirs or ours) */
static uint8_t snd[4][T_NOTES];                 /* what each track plays now */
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
    uint32_t ch = PART[tr].ch;
    give(Q_NOTE, ch, n, vel);
    out_put((vel ? 0x90u : 0x80u) | ch, n, vel);
}
static void t_off(uint32_t tr)
{
    uint32_t i;
    for (i = 0; i < T_NOTES; i++)
        if (snd[tr][i]) { t_note(tr, snd[tr][i], 0); snd[tr][i] = 0; }
}
static void t_all_off(void) { uint32_t tr; for (tr = 0; tr < T_TR; tr++) t_off(tr); }
static void row_fire(void)
{
    uint32_t tr, i;
    for (tr = 0; tr < T_TR; tr++) {
        const cell_t *c = &S.c[t_pat][t_row][tr];
        if (!(on_mask >> tr & 1u))
            continue;
        if (c->fxc == T_PC) {                   /* the program first: the row's note plays the new sound */
            give(Q_MIDI, 0xC0u | PART[tr].ch, c->fxv, 0);
            out_put(0xC0u | PART[tr].ch, c->fxv, 0);
        } else if (c->fxc && c->fxc < 128u) {   /* the CC first too: what the row's note is to be (the VOCODER's phrase) */
            give(Q_CC, PART[tr].ch, c->fxc, c->fxv);
            out_put(0xB0u | PART[tr].ch, c->fxc, c->fxv);
        }
        if (c->n[0]) {
            t_off(tr);
            if (c->n[0] != T_OFF)
                for (i = 0; i < T_NOTES; i++)
                    if (c->n[i] && c->n[i] < 128u) { snd[tr][i] = c->n[i]; t_note(tr, c->n[i], c->vel ? c->vel : 100u); }
        }
    }
    t_lp = t_pat;
    t_lr = t_row;
    if (++t_row >= S.len[t_pat]) {             /* the pattern's end: the next */
        t_row = 0;
        if (t_song) {
            t_opos = (uint8_t)((t_opos + 1u) % S.n_order);
            t_pat = S.order[t_opos];
        } else if (t_next < T_PATS) {
            t_pat = t_next;
        }
        t_next = 0xFF;
    }
}
/* the parts' levels and sequencers (the mix page; the pack's own settings, not the song's) */
#define LV_MAGIC 0x324D4B50u                    /* "PKM2" */
static struct { uint32_t magic; uint8_t lvl[8]; uint8_t own, spare[3]; } lv;   /* own: bit i, part i's own sequencer
                                                 * starts and stops with the tracker (else stays off: the tracker
                                                 * plays the part) */
static volatile uint32_t rt_stop;               /* parts whose sequencer the mix page switched off: FC, by render */
static void rt_parts(uint32_t st)                /* clock and transport to the parts that keep time by them (start,
                                                 * continue, stop: those whose own sequencer goes with the tracker) */
{
    uint32_t i;
    for (i = 0; i < N_PART; i++)
        if ((on_mask >> i & 1u) && (PART[i].m->flags & HB_F_MIDI_RT) && PART[i].m->midi &&
            (st == 0xF8u || (lv.own >> i & 1u)))
            PART[i].m->midi(st, 0, 0);
}
static void t_start(uint32_t song, uint32_t pat)
{
    t_all_off();
    t_song = (uint8_t)song;
    t_opos = 0;
    t_pat = (uint8_t)(song ? S.order[0] : pat);
    t_row = 0;
    t_next = 0xFF;
    acc = CLK_UNIT;                             /* (the first row now, with its clock) */
    clk_tick = 5;                               /* (by MIDI clock: on the next F8) */
    t_run = 1;
}
static void t_stop(void)
{
    t_run = 0;
    t_lp = 0xFF;
    t_all_off();
}

/* ---- the pack's descriptor calls */
static void note(uint32_t ch, uint32_t key, uint32_t vel);
static void cc(uint32_t ch, uint32_t num, uint32_t val) { q_put(Q_CC, ch & 15u, num, val); }
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    (void)d1; (void)d2;
    if (st >= 0xF8u) {                          /* clock, transport: here in the audio interrupt (HB_F_MIDI_RT) */
        in_irq = 1;
        if (st == 0xF8u) {
            clk_age = 0;
            if (t_run && ++clk_tick >= 6u) { clk_tick = 0; row_fire(); }
        } else if (st == 0xFAu) {
            t_start(t_song, t_pat);
        } else if (st == 0xFBu) {
            t_run = 1;
        } else if (st == 0xFCu) {
            t_stop();
        }
        rt_parts(st);                           /* (a part that keeps time by them: as it would get them) */
        in_irq = 0;
        return;
    }
    if (st >= 0xF0u)
        return;
    q_put(Q_MIDI, st, d1, d2);
}

/* a part's level: 0..100 %, a square law (100: as the part makes it, rendered straight into the block; 0: rendered
 * all the same, its time kept, and not heard) */
static int32_t pbuf[2u * 256u];                 /* (a part below 100 %: rendered here first) */
static void render_part(uint32_t i, int32_t *out, uint32_t k)
{
    uint32_t l = lv.lvl[i], j;
    int32_t g;
    if (l >= 100u) { PART[i].m->render(out, k); return; }
    for (j = 0; j < 2u * k; j++) pbuf[j] = 0;
    PART[i].m->render(pbuf, k);
    g = (int32_t)(l * l * 4096u / 10000u);     /* Q12 */
    if (g)
        for (j = 0; j < 2u * k; j++) out[j] += (pbuf[j] * g) >> 12;
}

static void render(int32_t *out, uint32_t n)
{
    uint32_t i, done = 0, step = (uint32_t)S.bpm * 4u, c = cur;
    cur = N_PART;
    in_irq = 1;
    while (q_r != q_w) {                        /* what the main loop gave: first */
        uint32_t r = q_r;
        BARRIER();
        give(q[r % QN].how, q[r % QN].st, q[r % QN].d1, q[r % QN].d2);
        q_r = r + 1u;
    }
    if (rt_stop) {                              /* (switched to the tracker on the mix page: its own one stops) */
        uint32_t m = rt_stop;
        rt_stop = 0;
        for (i = 0; i < N_PART; i++)
            if ((m >> i & 1u) && (on_mask >> i & 1u) && PART[i].m->midi) PART[i].m->midi(0xFCu, 0, 0);
    }
    if (t_req) {
        uint32_t req = t_req;
        if (req == REQ_STOP) t_stop();
        else t_start(req == REQ_SONG, t_pat);
        if (clk_age > 50u) rt_parts(req == REQ_STOP ? 0xFCu : 0xFAu);   /* (on our own time: the parts' sequencers
                                                 * start and stop with the tracker; by MIDI clock they have the clock's) */
        t_req = REQ_NONE;
    }
    if (clk_age < 0xFFu) clk_age++;
    while (done < n) {
        uint32_t k = n - done;
        if (t_run && clk_age > 50u) {           /* (no MIDI clock for ~0.3 s: the tempo's, and our clock to the parts) */
            uint32_t f;
            if (acc >= CLK_UNIT) {
                acc -= CLK_UNIT;
                rt_parts(0xF8u);
                if (++clk_tick >= 6u) { clk_tick = 0; row_fire(); }
            }
            f = (CLK_UNIT - acc + step - 1u) / step;   /* frames to the next clock, on the 32-frame grid */
            f = (f + 31u) & ~31u;
            if (f < k) k = f;
            acc += k * step;
        }
        for (i = 0; i < N_PART; i++)
            if (on_mask >> i & 1u)
                render_part(i, out + 2u * done, k);
        done += k;
    }
    in_irq = 0;
    cur = c;
}

/* ---- the tracker's page (the main loop) */
static uint8_t e_pat, e_row, e_tr, editing, song_view, o_pos;
static uint8_t last_row = 0xFF;                 /* the cell the last key wrote (a chord's next notes go there too) */
static uint32_t last_ms, say_t;
static const char *say;
#define LINES 11u
static uint32_t row_key[LINES], top_key, bot_key;   /* what each line shows (drawn again when it changes) */

static void say_it(const char *s) { say = s; say_t = H->ms() | 1u; }
static void keys_to_track(void) { if (HB_HOST_HAS(H, key_ch)) H->key_ch(PART[e_tr].ch); }
static void next_row(void) { e_row = (uint8_t)((e_row + 1u) % S.len[e_pat]); }

static void t_write(uint32_t key, uint32_t vel)  /* edit: a key writes the cell (with the last within 40 ms: a chord) */
{
    uint32_t now = H->ms(), i;
    cell_t *c;
    if (last_row < T_ROWS && now - last_ms < 40u) {
        c = &S.c[e_pat][last_row][e_tr];
        for (i = 0; i < T_NOTES && c->n[i] && c->n[i] != T_OFF; i++) ;
        if (i < T_NOTES) c->n[i] = (uint8_t)key;
        last_ms = now;
        return;
    }
    c = &S.c[e_pat][e_row][e_tr];
    c->n[0] = (uint8_t)key;
    for (i = 1; i < T_NOTES; i++) c->n[i] = 0;
    c->vel = (uint8_t)(vel ? vel : 100u);
    last_row = e_row;
    last_ms = now;
    next_row();
}

static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    ch &= 15u;
    if (focus == TRK && editing && vel && !song_view && ch == PART[e_tr].ch)
        t_write(key, vel);
    q_put(Q_NOTE, ch, key, vel);
}

static int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static void t_ui(uint32_t ev, int32_t arg)
{
    uint32_t kind = HB_EV_KIND(ev), id = HB_EV_ID(ev), i;
    cell_t *c = &S.c[e_pat][e_row][e_tr];
    last_row = 0xFF;
    if (kind == HB_EV_ENC) {
        if (song_view) {
            if (id == HB_ENC_PRESETS) o_pos = (uint8_t)clampi((int32_t)o_pos + arg, 0, (int32_t)S.n_order - 1);
            else if (id == HB_ENC_SELECT) S.order[o_pos] = (uint8_t)clampi((int32_t)S.order[o_pos] + arg, 0, T_PATS - 1);
            else if (id == HB_ENC_KNOB1) { uint32_t p = S.order[o_pos]; S.len[p] = (uint8_t)clampi((int32_t)S.len[p] + arg, 1, T_ROWS); }
            else if (id == HB_ENC_ALGORITHM) S.bpm = (uint8_t)clampi((int32_t)S.bpm + arg, 40, 240);
            return;
        }
        switch (id) {
        case HB_ENC_PRESETS: {
            int32_t l = (int32_t)S.len[e_pat];
            e_row = (uint8_t)((((int32_t)e_row + arg) % l + l) % l);
            break; }
        case HB_ENC_SELECT: e_tr = (uint8_t)clampi((int32_t)e_tr + arg, 0, (int32_t)T_TR - 1); keys_to_track(); break;
        case HB_ENC_ALGORITHM: S.bpm = (uint8_t)clampi((int32_t)S.bpm + arg, 40, 240); break;
        case HB_ENC_KNOB1:                      /* (a note's, a chord's all) */
            if (c->n[0] && c->n[0] != T_OFF)
                for (i = 0; i < T_NOTES; i++)
                    if (c->n[i]) c->n[i] = (uint8_t)clampi((int32_t)c->n[i] + arg, 1, 127);
            break;
        case HB_ENC_KNOB2: c->vel = (uint8_t)clampi((int32_t)(c->vel ? c->vel : 100u) + arg, 1, 127); break;
        case HB_ENC_KNOB3:                      /* none, CC 1..127; left from none: PC, a program change */
            if (c->fxc == T_PC) c->fxc = arg > 0 ? 0u : 127u;
            else if (!c->fxc && arg < 0) c->fxc = (uint8_t)T_PC;
            else c->fxc = (uint8_t)clampi((int32_t)c->fxc + arg, 0, 127);
            break;
        case HB_ENC_KNOB4: c->fxv = (uint8_t)clampi((int32_t)c->fxv + arg, 0, 127); break;
        default: break;
        }
        return;
    }
    if (kind != HB_EV_BTN_DOWN)
        return;
    switch (id) {
    case HB_BTN_PLAY:
        if (!t_run) t_pat = e_pat;
        BARRIER();
        t_req = t_run ? REQ_STOP : song_view ? REQ_SONG : REQ_PAT;
        break;
    case HB_BTN_REC: editing ^= 1u; break;
    case HB_BTN_GLO: song_view ^= 1u; refresh = 1; break;
    case HB_BTN_SAVE:
        S.magic = SONG_MAGIC;
        say_it(HB_HOST_HAS(H, bank_save) && !H->bank_save(&S, sizeof S) ? "SAVED" : "NOT SAVED");
        break;
    case HB_BTN_FX:
        if (song_view) {                        /* a place inserted after this one (its pattern again) */
            if (S.n_order < T_ORDER) {
                for (i = S.n_order; i > o_pos + 1u; i--) S.order[i] = S.order[i - 1u];
                S.order[o_pos + 1u] = S.order[o_pos];
                S.n_order++;
                o_pos++;
            }
        } else if (editing) {
            c->n[0] = T_OFF; c->n[1] = c->n[2] = 0;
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
            c->n[0] = c->n[1] = c->n[2] = 0; c->vel = 0; c->fxc = c->fxv = 0;
        }
        break;
    case HB_BTN_SEQ: if (!song_view) next_row(); break;
    case HB_BTN_ENV: case HB_BTN_LFO:
        e_pat = (uint8_t)((e_pat + (id == HB_BTN_LFO ? 1u : T_PATS - 1u)) % T_PATS);
        if (e_row >= S.len[e_pat]) e_row = 0;
        if (t_run && !t_song) t_next = e_pat;   /* (playing: it follows at the pattern's end) */
        break;
    case HB_BTN_ARP:                            /* the pattern copied into the next, and there */
        if (e_pat + 1u < T_PATS) {
            for (i = 0; i < sizeof S.c[0]; i++) ((uint8_t *)S.c[e_pat + 1u])[i] = ((const uint8_t *)S.c[e_pat])[i];
            S.len[e_pat + 1u] = S.len[e_pat];
            e_pat++;
            if (t_run && !t_song) t_next = e_pat;
            say_it("COPIED");
        }
        break;
    default: break;
    }
}

/* the lights on the tracker's and the mix page: the buttons that do something there glow (the host's dim light: what
 * can be pressed), those in lit lit; the keys dark (a part's page lights them while its notes sound). SEL and HOME
 * are the host's. Set every draw: the part in front before had its own */
static void leds(uint32_t use, uint32_t lit)
{
    uint32_t i;
    for (i = 0; i < 14u; i++)
        if (i != HB_BTN_SEL && i != HB_BTN_HOME)
            H->led(i, lit >> i & 1u ? 1u : use >> i & 1u ? 2u : 0u);
    for (i = 0; i < 27u; i++)
        H->led(HB_LED_KEY(i), 0u);
}

/* drawing: a line a canvas (240 x 16), what it shows hashed, drawn again when that changes */
#define C_BG   0x0000u
#define C_DIM  HB_RGB(110, 110, 120)
#define C_HI   HB_RGB(60, 50, 110)
#define C_REC  HB_RGB(120, 30, 40)
#define C_PLAY HB_RGB(25, 50, 35)
static const uint16_t TCOL[4] = {HB_RGB(110, 170, 240), HB_RGB(240, 150, 90), HB_RGB(110, 210, 140), HB_RGB(190, 150, 240)};
static const char NOTE_N[] = "C-C#D-D#E-F-F#G-G#A-A#B-";
static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static uint32_t mix_cell(uint32_t h, const cell_t *c)
{
    uint32_t k;
    for (k = 0; k < T_NOTES; k++) h = mix(h, c->n[k]);
    return mix(mix(mix(h, c->vel), c->fxc), c->fxv);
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
static void cell_text(char *o, const cell_t *c)
{
    uint32_t i, k = 0;
    if (!c->n[0]) { o = put(o, "..."); }
    else if (c->n[0] == T_OFF) { o = put(o, "OFF"); }
    else {
        o = note_name(o, c->n[0]);
        for (i = 1; i < T_NOTES; i++) if (c->n[i]) k++;
        if (k) { *o++ = '+'; *o++ = (char)('0' + k); *o = 0; }
    }
    if (c->fxc) put(o, "*");
}
static int32_t col_x(uint32_t tr) { return 24 + (int32_t)(tr * ((240u - 24u) / T_TR)); }
#define COL_W ((int32_t)((240u - 24u) / T_TR))

static void draw_row(uint32_t line, uint32_t row, uint32_t full)
{
    char t[16];
    uint32_t tr, h = 2166136261u, play = t_lp == e_pat && t_lr == row && t_run;
    if (row < S.len[e_pat]) {
        h = mix(mix(mix(mix(h, row + 1u), play), row == e_row ? e_tr + 1u : 0u), editing);
        for (tr = 0; tr < T_TR; tr++) h = mix_cell(h, &S.c[e_pat][row][tr]);
    }
    if (!full && row_key[line] == h)
        return;
    row_key[line] = h;
    H->cv_begin(240, 16, play ? C_PLAY : C_BG);
    if (row < S.len[e_pat]) {
        num(t, row, 2);
        H->cv_text(2, 0, 0, t, row % 4u ? C_DIM : 0xFFFFu);
        for (tr = 0; tr < T_TR; tr++) {
            if (row == e_row && tr == e_tr)
                H->cv_rect(col_x(tr), 0, COL_W - 2, 16, editing ? C_REC : C_HI);
            cell_text(t, &S.c[e_pat][row][tr]);
            H->cv_text(col_x(tr) + 3, 0, 0, t, TCOL[tr]);
        }
    }
    H->cv_blit(0, 40 + 16 * (int32_t)line);
}
static void draw_song_row(uint32_t line, uint32_t at, uint32_t full)   /* line: on the screen; at: the song's place */
{
    char t[24], *o;
    uint32_t h = 2166136261u, p = at < S.n_order ? S.order[at] : 0, play = t_run && t_song && t_opos == at;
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
    H->cv_blit(0, 40 + 16 * (int32_t)line);
}
static void t_draw(uint32_t full)
{
    char t[40], *o;
    uint32_t i, first, h, now = H->ms();
    const cell_t *c = &S.c[e_pat][e_row][e_tr];
    if (say_t && now - say_t > 1500u) { say_t = 0; say = 0; }
    h = mix(mix(mix(mix(mix(mix(2166136261u, e_pat), S.bpm), t_run), editing), song_view), say ? 1u + (uint32_t)say[0] : 0u);
    if (full || h != top_key) {
        top_key = h;
        H->cv_begin(240, 36, C_BG);
        o = put(t, song_view ? "SONG" : "PAT ");
        if (!song_view) o = num(o, e_pat + 1u, 1);
        o = put(o, "  ");
        o = num(o, S.bpm, 1);
        put(o, " BPM");
        H->cv_text(4, 2, 0, t, 0xFFFFu);
        H->cv_text(140, 2, 0, say ? say : t_run ? "PLAY" : "STOP", say ? HB_RGB(255, 210, 80) : t_run ? HB_RGB(110, 220, 120) : C_DIM);
        if (editing) H->cv_text(204, 2, 0, "REC", HB_RGB(255, 90, 90));
        if (!song_view)
            for (i = 0; i < T_TR; i++) {
                const char *s = PART[i].m->name;
                uint32_t k;
                for (k = 0; s[k] && k < 7u; k++) t[k] = s[k];
                t[k] = 0;
                H->cv_text(col_x(i) + 3, 20, 0, t, TCOL[i]);
            }
        H->cv_blit(0, 0);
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
    h = song_view ? 1u : mix_cell(mix(2166136261u, e_tr), c);   /* the bottom line: the cell under the cursor */
    if (full || h != bot_key) {
        bot_key = h;
        o = t;
        if (!song_view) {
            o = put(o, PART[e_tr].m->name);
            o = put(o, "  V");
            o = num(o, c->vel ? c->vel : 100u, 1);
            if (c->fxc == T_PC) { o = put(o, "  PC "); num(o, c->fxv, 1); }
            else if (c->fxc) { o = put(o, "  CC"); o = num(o, c->fxc, 1); o = put(o, "="); num(o, c->fxv, 1); }
        } else {
            put(o, "PLAY: the song from the top");
        }
        H->cv_begin(240, 16, C_BG);
        H->cv_text(4, 0, 0, t, C_DIM);
        H->cv_blit(0, 222);
    }
    leds((1u << HB_BTN_PLAY | 1u << HB_BTN_REC | 1u << HB_BTN_GLO | 1u << HB_BTN_SAVE | 1u << HB_BTN_EDIT |
          1u << HB_BTN_ENV | 1u << HB_BTN_LFO | 1u << HB_BTN_ARP) | (song_view || editing ? 1u << HB_BTN_FX : 0u) |
         (song_view ? 0u : 1u << HB_BTN_SEQ),
         (t_run ? 1u << HB_BTN_PLAY : 0u) | (editing ? 1u << HB_BTN_REC : 0u) | (song_view ? 1u << HB_BTN_GLO : 0u));
}

/* ---- the mix page (after the tracker): KNOB1..4 the levels of four parts, SELECT the next four (more than four
 * parts); SEQ the sequencer of the part last turned (one with its own, kept by clock): OWN, it runs with the
 * tracker, or TRACKER, it stays off and the tracker's notes play the part; PLAY the tracker's. Kept two seconds after
 * a change */
static uint32_t m_off, lv_dirty, lv_t, m_key[4], m_top, m_sel;
static uint32_t has_seq(uint32_t p) { return p < N_PART && (PART[p].m->flags & HB_F_MIDI_RT) && PART[p].m->midi; }
static void m_ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev), p;
    if (ev == (HB_EV_BTN_DOWN | HB_BTN_PLAY)) { t_ui(ev, arg); return; }
    if (ev == (HB_EV_BTN_DOWN | HB_BTN_SEQ)) {  /* the part last turned: its own sequencer or the tracker */
        if (has_seq(m_sel)) {
            lv.own ^= (uint8_t)(1u << m_sel);
            if (!(lv.own >> m_sel & 1u)) rt_stop |= 1u << m_sel;
            lv_dirty = 1;
            lv_t = H->ms();
        }
        return;
    }
    if (HB_EV_KIND(ev) != HB_EV_ENC) return;
    if (id == HB_ENC_SELECT) {
        m_off = N_PART > 4u && arg > 0 ? 4u : 0u;
        refresh = 1;
        return;
    }
    if (id < HB_ENC_KNOB1 || id > HB_ENC_KNOB4) return;
    p = m_off + id - HB_ENC_KNOB1;
    if (p >= N_PART) return;
    m_sel = p;
    lv.lvl[p] = (uint8_t)clampi((int32_t)lv.lvl[p] + 2 * arg, 0, 100);
    lv_dirty = 1;
    lv_t = H->ms();
}
static void m_draw(uint32_t full)
{
    static const char *const KN[2][4] = {{"KNOB1", "KNOB2", "KNOB3", "KNOB4"}, {"K5", "K6", "K7", "K8"}};
    uint32_t r, smk = HB_HOST_HAS(H, board) && H->board == HB_BOARD_SMK37, h;
    char t[24], *o;
    if (full) { m_top = ~0u; for (r = 0; r < 4u; r++) m_key[r] = ~0u; }
    h = mix(mix(2166136261u, t_run), m_off);
    if (h != m_top) {
        m_top = h;
        H->cv_begin(240, 36, C_BG);
        H->cv_text(4, 2, 1, "MIX", 0xFFFFu);
        H->cv_text(140, 2, 0, t_run ? "PLAY" : "STOP", t_run ? HB_RGB(110, 220, 120) : C_DIM);
        if (N_PART > 4u) H->cv_text(140, 20, 0, m_off ? "SELECT: 1-4" : "SELECT: 5-8", C_DIM);
        H->cv_blit(0, 0);
        H->led(HB_BTN_PLAY, t_run);
    }
    for (r = 0; r < 4u; r++) {                  /* a part a row: its name, channel, level and knob */
        uint32_t p = m_off + r, l = p < N_PART ? lv.lvl[p] : 0u;
        h = p < N_PART ? mix(mix(mix(mix(2166136261u, p + 1u), l), lv.own >> p & 1u), p == m_sel) : 1u;
        if (h == m_key[r]) continue;
        m_key[r] = h;
        H->cv_begin(240, 44, C_BG);
        if (p < N_PART) {
            o = put(t, PART[p].m->name);
            o = put(o, "  CH ");
            num(o, PART[p].ch + 1u, 1);
            H->cv_text(4, 2, 0, t, !(on_mask >> p & 1u) ? C_DIM : p == m_sel ? HB_RGB(255, 210, 80) : 0xFFFFu);
            if (has_seq(p))
                H->cv_text(120, 2, 0, lv.own >> p & 1u ? "SEQ OWN" : "SEQ TRACKER", lv.own >> p & 1u ? C_DIM : TCOL[p % 4u]);
            H->cv_text(196, 2, 0, KN[smk][r], C_DIM);
            H->cv_rect(4, 22, 180, 14, HB_RGB(40, 40, 48));
            H->cv_rect(4, 22, (int32_t)(180u * l / 100u), 14, TCOL[p % 4u]);
            o = num(t, l, 1);
            put(o, " %");
            H->cv_text(192, 22, 0, t, 0xFFFFu);
        }
        H->cv_blit(0, 40 + 46 * (int32_t)r);
    }
    if (lv_dirty && H->ms() - lv_t > 2000u) {
        lv_dirty = 0;
        H->save(&lv, sizeof lv);
    }
    leds(1u << HB_BTN_PLAY | (has_seq(m_sel) ? 1u << HB_BTN_SEQ : 0u), t_run ? 1u << HB_BTN_PLAY : 0u);
}

/* ---- the pack */
static void say_front(void)                     /* the part in front: its channel to the host, its name a moment */
{
    if (HB_HOST_HAS(H, key_ch))
        H->key_ch(focus >= TRK ? PART[e_tr].ch : PART[focus].ch);
    if (focus < N_PART)                         /* a part in front: the tracker's or the mix page's lights off, the */
        leds(0u, 0u);                           /* part's full draw sets its own (one using fewer would keep them) */
    banner_t = H->ms() | 1u;
    refresh = 1;
}

static void ui(uint32_t ev, int32_t arg)
{
    if (ev == (HB_EV_BTN_DOWN | HB_BTN_SEL)) {
        uint32_t i;
        for (i = 1; i <= N_PAGES; i++) {        /* (the next that started; the tracker and the mix after the last) */
            uint32_t f = (focus + i) % N_PAGES;
            if (f >= TRK || (on_mask >> f & 1u)) { focus = f; break; }
        }
        say_front();
        return;
    }
    if (ev == (HB_EV_BTN_UP | HB_BTN_SEL))
        return;
    if (focus == TRK) {
        t_ui(ev, arg);
        return;
    }
    if (focus == MIXP) {
        m_ui(ev, arg);
        return;
    }
    if ((on_mask >> focus & 1u) && PART[focus].m->ui) {
        cur = focus;
        PART[focus].m->ui(ev, arg);
        cur = N_PART;
    }
}

static const char *front_name(void) { return focus == TRK ? "TRACKER" : focus == MIXP ? "MIX" : PART[focus].m->name; }
static void top(void)                           /* a part that leaves the top rows to the host: the pack's line there */
{
    char t[24] = PACK_NAME;
    uint32_t k = 0;
    while (t[k] && k < 12u) k++;
    num(put(t + k, " CH "), PART[focus].ch + 1u, 1);
    H->fill(0, 0, 240, HB_TOP, 0);
    H->text(4, 4, 100, 0, t, HB_RGB(180, 140, 255), 0);
    H->text(104, 4, 132, 0, PART[focus].m->name, 0xFFFFu, 0);
}

static void oq_flush(void)                      /* the tracker's notes out over MIDI (before, between and after
                                                 * the drawing: a page drawn takes some ms) */
{
    while (oq_r != oq_w) {
        uint32_t r = oq_r;
        BARRIER();
        H->midi_send(oq[r % OQ].st, oq[r % OQ].d1, oq[r % OQ].d2);
        oq_r = r + 1u;
    }
}
static void draw(uint32_t full)
{
    uint32_t i, now = H->ms();
    oq_flush();
    if (banner_t && now - banner_t < BANNER_MS) {   /* (the front's name over its screen, a moment: then all of it) */
        if (refresh) {
            char t[8] = "";
            H->fill(20, 92, 200, 56, HB_RGB(40, 30, 70));
            H->text(20, 96, 200, 1, front_name(), 0xFFFFu, 1);
            if (focus < N_PART) num(put(t, "CH "), PART[focus].ch + 1u, 1);
            H->text(20, 128, 200, 0, t, HB_RGB(180, 140, 255), 1);
            refresh = 0;
        }
        cur = N_PART;                           /* (the parts run, nothing of theirs is drawn meanwhile) */
        for (i = 0; i < N_PART; i++)
            if ((on_mask >> i & 1u) && PART[i].m->draw) PART[i].m->draw(0);
        return;
    }
    if (banner_t) {
        banner_t = 0;
        full = 1;
    }
    if (full || refresh) {
        H->fill(0, 0, 240, 240, 0);
        full = 1;
        refresh = 0;
    }
    for (i = 0; i < N_PART; i++) {
        if (!(on_mask >> i & 1u) || !PART[i].m->draw)
            continue;
        cur = i;
        PART[i].m->draw(i == focus ? full : 0u);
    }
    cur = N_PART;
    oq_flush();
    if (focus == TRK)
        t_draw(full);
    else if (focus == MIXP)
        m_draw(full);
    else if (full && !(PART[focus].m->flags & HB_F_SCREEN))
        top();
    oq_flush();
}

static void song_new(void)
{
    uint32_t i;
    uint8_t *b = (uint8_t *)&S;
    for (i = 0; i < sizeof S; i++) b[i] = 0;
    S.magic = SONG_MAGIC;
    S.bpm = 120;
    S.n_order = 1;
    S.w_part = 0xFFu;
    for (i = 0; i < T_PATS; i++) S.len[i] = T_ROWS;
}

/* the song from the bank: a "PKS2" one as it is, a "PKS1" one (3104 bytes: 8 patterns, 16 places) moved into
 * place with the rest empty; else a new one */
#define SONG1_SIZE (8u + 8u + 16u + 8u * T_ROWS * 4u * sizeof(cell_t))   /* magic bpm n_order spare[2], len, order, c */
static void song_load(void)
{
    uint8_t *b = (uint8_t *)&S;
    uint32_t i;
    if (!HB_HOST_HAS(H, bank_load)) { song_new(); return; }
    if (!H->bank_load(&S, sizeof S) && S.magic == SONG_MAGIC) {
        if (S.n_words > T_WORDS) S.n_words = T_WORDS;
    } else if (!H->bank_load(&S, SONG2_SIZE) && S.magic == SONG_MAGIC) {   /* (without the text) */
        for (i = SONG2_SIZE; i < sizeof S; i++) b[i] = 0;
        if (S.n_words > T_WORDS) S.n_words = T_WORDS;
    } else if (!H->bank_load(&S, SONG1_SIZE) && S.magic == SONG1_MAGIC) {
        /* PKS1: magic bpm n_order spare[2] len[8] order[16] c[8] at 0, 4, 5, 6, 8, 16, 32 */
        const uint32_t c_old = 32u, c_new = (uint32_t)((uint8_t *)S.c - b), n_c = 8u * sizeof S.c[0];
        for (i = n_c; i--; ) b[c_new + i] = b[c_old + i];          /* (upwards, from the end) */
        for (i = 16u; i--; ) S.order[i] = b[16u + i];
        for (i = 16u; i < T_ORDER; i++) S.order[i] = 0;
        for (i = 8u; i < T_PATS; i++) S.len[i] = T_ROWS;
        for (i = c_new + n_c; i < sizeof S; i++) b[i] = 0;       /* (patterns 9-16, the words) */
        S.magic = SONG_MAGIC;
        S.w_part = 0xFFu;
        S.n_words = 0;
    } else {
        song_new();
        return;
    }
    if (S.bpm < 40u || S.bpm > 240u || !S.n_order || S.n_order > T_ORDER)
        song_new();
}

/* the song's words to their part (by its data(), if it has one): all cleared, then each line */
static void words_give(void)
{
    uint8_t m[2u + T_WLEN];
    uint32_t i, k, p = S.w_part;
    if (p >= N_PART || !(on_mask >> p & 1u) || !(PART[p].m->flags & HB_F_DATA) || !PART[p].m->data)
        return;
    cur = p;
    m[0] = 'w';
    PART[p].m->data(m, 1u);
    for (i = 0; i < S.n_words; i++) {
        const char *w = S.words[i];
        if (!w[0]) continue;
        m[0] = 'W'; m[1] = (uint8_t)i;
        for (k = 0; k + 1u < T_WLEN && w[k]; k++) m[2u + k] = (uint8_t)w[k];
        m[2u + k] = 0;
        if (PART[p].m->data(m, 3u + k)) H->log("pack: a word not taken");
        if (S.text[i][0]) {                     /* (as written, for its screen: a part may not take it) */
            m[0] = 'T';
            for (k = 0; k + 1u < T_TLEN && S.text[i][k]; k++) m[2u + k] = (uint8_t)S.text[i][k];
            m[2u + k] = 0;
            PART[p].m->data(m, 3u + k);
        }
    }
    cur = N_PART;
}

static int init(const hb_host_t *h)
{
    uint32_t i, n = h->size < sizeof ph ? h->size : sizeof ph;
    const uint8_t *s = (const uint8_t *)h;
    uint8_t *d = (uint8_t *)&ph;
    H = h;
    for (i = 0; i < sizeof ph; i++)             /* (what this host has; the rest stays 0, and size says so) */
        d[i] = i < n ? s[i] : 0;
    ph.fill = p_fill; ph.text = p_text; ph.cv_begin = p_cv_begin; ph.cv_rect = p_cv_rect; ph.cv_line = p_cv_line;
    ph.cv_pixel = p_cv_pixel; ph.cv_text = p_cv_text; ph.cv_blit = p_cv_blit; ph.led = p_led;
    ph.log = p_log; ph.log_u32 = p_log_u32;
    ph.load = p_load; ph.save = p_save;
    if (HB_HOST_HAS(&ph, blit)) ph.blit = p_blit;
    if (HB_HOST_HAS(&ph, bank_save)) { ph.bank_load = p_bank_load; ph.bank_save = p_bank_save; }
    if (HB_HOST_HAS(&ph, sense_set)) ph.sense_set = p_sense_set;
    if (HB_HOST_HAS(&ph, bank_free)) { ph.bank_load_n = p_bank_load_n; ph.bank_save_n = p_bank_save_n; ph.bank_free = p_bank_free; }
    if (HB_HOST_HAS(&ph, key_base)) ph.key_base = p_key_base;
    if (HB_HOST_HAS(&ph, play_entry)) { ph.key_note = p_key_note; ph.play_entry = p_play_entry; }
    if (HB_HOST_HAS(&ph, key_ch)) ph.key_ch = p_key_ch;
    q_w = q_r = 0;
    oq_w = oq_r = 0;
    t_run = 0; t_req = REQ_NONE; t_lp = 0xFF; clk_age = 0xFF; in_irq = 0;
    for (i = 0; i < sizeof snd; i++) ((uint8_t *)snd)[i] = 0;
    e_pat = e_row = e_tr = 0; editing = song_view = 0; o_pos = 0; t_pat = 0;
    song_load();
    for (i = 0; i < T_PATS; i++)                /* (whatever was kept, within its ranges) */
        if (!S.len[i] || S.len[i] > T_ROWS) S.len[i] = T_ROWS;
    for (i = 0; i < T_ORDER; i++)
        if (S.order[i] >= T_PATS) S.order[i] = 0;
    if (H->load(&lv, sizeof lv) || lv.magic != LV_MAGIC) {   /* (the levels: all as the parts make them; their
                                                 * own sequencers with the tracker) */
        lv.magic = LV_MAGIC;
        for (i = 0; i < 8u; i++) lv.lvl[i] = 100;
        lv.own = 0xFFu;
    }
    rt_stop = 0;
    m_sel = 0;
    for (i = 0; i < 8u; i++) if (lv.lvl[i] > 100u) lv.lvl[i] = 100;
    lv_dirty = 0;
    m_off = 0;
    focus = 0;
    on_mask = 0;
    for (i = 0; i < N_PART; i++) {
        cur = i;
        if (!PART[i].m->init(&ph))
            on_mask |= 1u << i;
        else
            H->log(PART[i].m->name);
    }
    cur = N_PART;
    if (!on_mask)
        return 1;
    words_give();
    if (!(on_mask & 1u))
        for (focus = 0; !(on_mask >> focus & 1u); focus++) ;
    say_front();
    banner_t = 0;
    H->log(PACK_SAYS);
    return 0;
}

static void release(void)
{
    uint32_t i;
    t_run = 0;
    for (i = 0; i < N_PART; i++)
        if ((on_mask >> i & 1u) && PART[i].m->release) PART[i].m->release();
    if (HB_HOST_HAS(H, key_ch))
        H->key_ch(0);
}

HB_DESC = {HB_ABI, PACK_NAME, init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_MIDI_RT, midi};
