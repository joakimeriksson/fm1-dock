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
 * The tracker (modules/lib/tracker.c, docs/TRACKER.md; its page after the parts): a track for each of the first four parts, 16 patterns of up to 16
 * rows, a song of up to 128 patterns in order (4 minutes at 123 BPM). The song may carry words: up to 24 lines
 * of text that the pack hands at its start to one part (w_part) by that part's data(): 'w' (all cleared), then
 * 'W' [index] [text, NUL-terminated] each (VOCODER's song words, its CC 75 64..87), and after each, where the song
 * has it, the line as written for the part's screen: 'T' [index] [text, NUL-terminated] (a part may not take it).
 * A cell is a note (or a chord of up to 3, OFF, or nothing: the note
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
#include "tracker.h"                             /* the tracker (modules/lib/tracker.c): its song, playing, page */
#ifdef PACK_GROOVE                              /* module.cfg `cflags = -DPACK_GROOVE`: the groove (docs/GROOVE.md) plays */
#include "groove_page.h"                        /* the parts in the tracker's place, its page where the tracker's was */
#define tr_run gr_run
#define tr_begin gr_begin
#define tr_step gr_step
#define tr_rt gr_rt
#define tr_ui gp_ui
#define tr_draw gp_draw
#define tr_buttons gp_buttons
#define tr_flush gr_flush
#define tr_set_mask gr_set_mask
#endif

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

/* ---- the tracker's song (the pack's bank): tracker.c plays the first four parts, by these */
#define S tr_song
#ifdef PACK_GROOVE
static uint8_t cut[8];                          /* what a song takes off a part's level, 0..127: 127 less its CC 7 */
static uint8_t drv[8];                          /* a part's DRIVE, 0..127: a song's CC 12 on its track (0: off) */
#endif
#ifdef PACK_GROOVE
/* the groove's tracks: the part on channel 10 is the drums' (the last), the others the pitched ones, in their order */
static uint8_t tpart[GR_TRACKS];                /* a track's part; 0xFF none */
static uint32_t tracks_of(uint8_t *ch)          /* fills tpart and each track's channel (0xFF none); the tracks played */
{
    uint32_t i, t = 0, m = 0;
    for (i = 0; i < GR_TRACKS; i++) tpart[i] = ch[i] = 0xFFu;
    for (i = 0; i < N_PART; i++) {
        uint32_t at = PART[i].ch == 9u ? GR_PITCHED : t < GR_PITCHED ? t++ : GR_TRACKS;
        if (at < GR_TRACKS) { tpart[at] = (uint8_t)i; ch[at] = PART[i].ch; if (on_mask >> i & 1u) m |= 1u << at; }
    }
    return m;
}
static void tr_note_cb(uint32_t tr, uint32_t n, uint32_t vel) { if (tpart[tr] < N_PART) give(Q_NOTE, PART[tpart[tr]].ch, n, vel); }
static void tr_fx_cb(uint32_t tr, uint32_t c, uint32_t v)
{
    if (tpart[tr] >= N_PART) return;
    if (c == 12u) { drv[tpart[tr]] = (uint8_t)(v & 127u); return; }
    if (c == 7u && PART[tpart[tr]].ch != 9u) { cut[tpart[tr]] = (uint8_t)(127u - (v & 127u)); return; }   /* (the drums have their own) */
    if (c == TR_PC) give(Q_MIDI, 0xC0u | PART[tpart[tr]].ch, v, 0);
    else give(Q_CC, PART[tpart[tr]].ch, c, v);
}
static const char *tr_name_cb(uint32_t tr) { return tpart[tr] < N_PART ? PART[tpart[tr]].m->name : "-"; }
/* the song, packed, over the pack's banks 1 and 2 (a bank at a time through zb) */
#define Z_BANKS 2u
static uint8_t zb[HB_BANK_MAX];
static uint32_t z_n, z_bank, z_len, z_err;
static void z_count(uint32_t b) { (void)b; z_n++; }
static void z_flush(void) { if (z_n && H->bank_save_n(1u + z_bank, zb, z_n) < 0) z_err = 1; z_bank++; z_n = 0; }
static void z_put(uint32_t b) { zb[z_n++] = (uint8_t)b; if (z_n == sizeof zb) z_flush(); }
static int z_get(void)
{
    if (z_n == z_len) {
        int r = z_bank < Z_BANKS ? H->bank_load_n(1u + z_bank, zb, sizeof zb) : -1;
        z_bank++;
        if (r <= 0) return -1;
        z_len = (uint32_t)r;
        z_n = 0;
    }
    return zb[z_n++];
}
static int tr_load_cb(void *p, uint32_t n)      /* (into gr_song, which is p) */
{
    (void)p; (void)n;
    if (!HB_HOST_HAS(H, bank_free)) return -1;
    z_n = z_len = z_bank = 0;
    return gr_unpack(z_get);
}
static int tr_save_cb(const void *p, uint32_t n)
{
    (void)p; (void)n;
    if (!HB_HOST_HAS(H, bank_free)) return -1;
    z_n = 0;
    gr_pack(z_count);
    if (z_n > Z_BANKS * sizeof zb) return -1;
    z_n = z_bank = z_err = 0;
    gr_pack(z_put);
    if (z_n) z_flush();
    while (z_bank < Z_BANKS) H->bank_save_n(1u + z_bank++, 0, 0);   /* (a bank it no longer needs) */
    return z_err ? -1 : 0;
}
#else
#define T_TR (N_PART < TR_TRACKS ? N_PART : TR_TRACKS)
static void tr_note_cb(uint32_t tr, uint32_t n, uint32_t vel) { give(Q_NOTE, PART[tr].ch, n, vel); }
static void tr_fx_cb(uint32_t tr, uint32_t c, uint32_t v)
{
    if (c == TR_PC) give(Q_MIDI, 0xC0u | PART[tr].ch, v, 0);
    else give(Q_CC, PART[tr].ch, c, v);
}
static const char *tr_name_cb(uint32_t tr) { return PART[tr].m->name; }
static int tr_load_cb(void *p, uint32_t n) { return HB_HOST_HAS(H, bank_load) ? H->bank_load(p, n) : -1; }
static int tr_save_cb(const void *p, uint32_t n) { return HB_HOST_HAS(H, bank_save) ? H->bank_save(p, n) : -1; }
#endif
static void rt_parts(uint32_t st);
static void tr_tick_cb(void) { rt_parts(0xF8u); }
static tr_cb_t TCB = {tr_note_cb, tr_fx_cb, tr_tick_cb, tr_name_cb, tr_load_cb, tr_save_cb};

#define C_BG   0x0000u
#define C_DIM  HB_RGB(110, 110, 120)
static const uint16_t TCOL[4] = {HB_RGB(110, 170, 240), HB_RGB(240, 150, 90), HB_RGB(110, 210, 140), HB_RGB(190, 150, 240)};
static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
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
static int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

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
/* ---- the pack's descriptor calls */
static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    ch &= 15u;
#ifndef PACK_GROOVE
    if (focus == TRK)
        tr_key(ch, key, vel);                   /* (editing: the key writes the tracker's cell) */
#endif
    q_put(Q_NOTE, ch, key, vel);
}
static void cc(uint32_t ch, uint32_t num, uint32_t val) { q_put(Q_CC, ch & 15u, num, val); }
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    (void)d1; (void)d2;
    if (st >= 0xF8u) {                          /* clock, transport: here in the audio interrupt (HB_F_MIDI_RT) */
        in_irq = 1;
        tr_rt(st);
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
static uint32_t part_level(uint32_t i)
{
#ifdef PACK_GROOVE
    return lv.lvl[i] * (127u - cut[i]) / 127u;  /* (the song's own balance, under the mix page's) */
#else
    return lv.lvl[i];
#endif
}
/* a part's own overdrive, before its level: lifted 1x to 20x (slowly at first), shaped by FXDRIVE's smooth cubic
 * (1.5 x - 0.5 x^3, flat at the top), and set back so that it gets dense rather than loud. It keeps nothing from one
 * sample to the next: a block made again (c1_take) is the same */
#ifdef PACK_GROOVE
static uint32_t driven(uint32_t i) { return drv[i]; }
static void drive(uint32_t i, int32_t *b, uint32_t k)
{
    int32_t d = drv[i], g = 256 + d * d * 4864 / 16129, back;
    uint32_t j;
    if (!d) return;
    back = 256 * 256 / (256 + (g - 256) * 2 / 5);   /* Q8: 1 / (1 + 0.4 (g - 1)), at least 0.42 */
    if (back < 108) back = 108;
    for (j = 0; j < 2u * k; j++) {
        int32_t t = (b[j] * g) >> 8;            /* (a part's peaks are below 2^18: no overflow) */
        if (t > 32767) t = 32767;
        if (t < -32767) t = -32767;
        t = (3 * t - ((((t * t) >> 15) * t) >> 15)) >> 1;
        b[j] = (t * back) >> 8;
    }
}
#else
static uint32_t driven(uint32_t i) { (void)i; return 0; }
static void drive(uint32_t i, int32_t *b, uint32_t k) { (void)i; (void)b; (void)k; }
#endif
static void render_part(uint32_t i, int32_t *out, uint32_t k)
{
    uint32_t l = part_level(i), j;
    int32_t g;
    if (l >= 100u && !driven(i)) { PART[i].m->render(out, k); return; }
    for (j = 0; j < 2u * k; j++) pbuf[j] = 0;
    PART[i].m->render(pbuf, k);
    drive(i, pbuf, k);
    g = (int32_t)(l * l * 4096u / 10000u);     /* Q12 */
    if (g)
        for (j = 0; j < 2u * k; j++) out[j] += (pbuf[j] * g) >> 12;
}

#ifdef PACK_CORE1
/* one part on the second core while core 0 renders the others: module.cfg's -DPACK_CORE1=acid1, a part whose render()
 * calls nothing of the host's and that has acid1_keep() / acid1_put_back(): what its render() changes, kept before the
 * job and put back when core 1 did not finish it (then it is held for good, and the part renders here, as it does
 * when there is no second core). The samples are the same either way */
#define C1_CAT_(a, b) a##b
#define C1_CAT(a, b) C1_CAT_(a, b)
#define C1_PART C1_CAT(pack_, PACK_CORE1)
#define C1_KEEP C1_CAT(PACK_CORE1, _keep)
#define C1_PUT_BACK C1_CAT(PACK_CORE1, _put_back)
void C1_KEEP(void);
void C1_PUT_BACK(void);
static int32_t c1_buf[2u * 256u];
static uint8_t c1_held;                         /* core 1 let a job go: not asked again */
static uint32_t c1_i;                           /* its number */
static void c1_job(uint32_t k)
{
    uint32_t j;
    for (j = 0; j < 2u * k; j++) c1_buf[j] = 0;
    C1_PART.render(c1_buf, k);
    drive(c1_i, c1_buf, k);
}
static int c1_give(uint32_t i, uint32_t k)      /* 1: core 1 has part i */
{
    c1_i = i;
    if (c1_held || k > 256u || !HB_HOST_HAS(H, c1_wait))
        return 0;
    C1_KEEP();
    return H->c1_run(c1_job, k);
}
static void c1_take(uint32_t i, int32_t *out, uint32_t k)   /* waited for, and added at the part's level */
{
    uint32_t l = part_level(i), j;
    int32_t g = (int32_t)(l * l * 4096u / 10000u), bad = H->c1_wait();
    if (bad) c1_held = 1;
#ifdef PACK_C1_REDO                             /* (a test build: every job made again, as if it had not been finished) */
    bad = 1;
#endif
    if (bad) {
        C1_PUT_BACK();
        c1_job(k);
    }
    if (l >= 100u)
        for (j = 0; j < 2u * k; j++) out[j] += c1_buf[j];
    else if (g)
        for (j = 0; j < 2u * k; j++) out[j] += (c1_buf[j] * g) >> 12;
}
#endif

static void render(int32_t *out, uint32_t n)
{
    uint32_t i, done = 0, c = cur, r;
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
    r = tr_begin();                             /* (on our own time: the parts' sequencers start and stop with the
                                                 * tracker; by MIDI clock they have the clock's) */
    if ((r & TR_OWN) && (r & (TR_STARTED | TR_STOPPED))) rt_parts(r & TR_STOPPED ? 0xFCu : 0xFAu);
    while (done < n) {
        uint32_t k = tr_step(n - done);         /* (the rows due: played; with our clock to the parts) */
        uint32_t c1 = N_PART;                   /* the part core 1 has (N_PART: none) */
#ifdef PACK_CORE1
        for (i = 0; i < N_PART; i++)
            if (PART[i].m == &C1_PART && (on_mask >> i & 1u) && c1_give(i, k)) c1 = i;
#endif
        for (i = 0; i < N_PART; i++)
            if ((on_mask >> i & 1u) && i != c1)
                render_part(i, out + 2u * done, k);
#ifdef PACK_CORE1
        if (c1 < N_PART) c1_take(c1, out + 2u * done, k);
#endif
        done += k;
    }
    in_irq = 0;
    cur = c;
}

/* ---- the mix page (after the tracker): KNOB1..4 the levels of four parts, SELECT the next four (more than four
 * parts); SEQ the sequencer of the part last turned (one with its own, kept by clock): OWN, it runs with the
 * tracker, or TRACKER, it stays off and the tracker's notes play the part; PLAY the tracker's. Kept two seconds after
 * a change */
#ifdef PACK_GROOVE
#define SEQ_SAYS "SEQ GROOVE"
#else
#define SEQ_SAYS "SEQ TRACKER"
#endif
static uint32_t m_off, lv_dirty, lv_t, m_key[4], m_top, m_sel;
static uint32_t has_seq(uint32_t p) { return p < N_PART && (PART[p].m->flags & HB_F_MIDI_RT) && PART[p].m->midi; }
static void m_ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev), p;
    if (ev == (HB_EV_BTN_DOWN | HB_BTN_PLAY)) { tr_ui(ev, arg); return; }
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

static void m_draw(uint32_t full)
{
    static const char *const KN[2][4] = {{"KNOB1", "KNOB2", "KNOB3", "KNOB4"}, {"K5", "K6", "K7", "K8"}};
    uint32_t r, smk = HB_HOST_HAS(H, board) && H->board == HB_BOARD_SMK37, h;
    char t[24], *o;
    if (full) { m_top = ~0u; for (r = 0; r < 4u; r++) m_key[r] = ~0u; }
    h = mix(mix(2166136261u, tr_run), m_off);
    if (h != m_top) {
        m_top = h;
        H->cv_begin(240, 36, C_BG);
        H->cv_text(4, 2, 1, "MIX", 0xFFFFu);
        H->cv_text(140, 2, 0, tr_run ? "PLAY" : "STOP", tr_run ? HB_RGB(110, 220, 120) : C_DIM);
        if (N_PART > 4u) H->cv_text(140, 20, 0, m_off ? "SELECT: 1-4" : "SELECT: 5-8", C_DIM);
        H->cv_blit(0, 0);
        H->led(HB_BTN_PLAY, tr_run);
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
                H->cv_text(120, 2, 0, lv.own >> p & 1u ? "SEQ OWN" : SEQ_SAYS, lv.own >> p & 1u ? C_DIM : TCOL[p % 4u]);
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
    leds(1u << HB_BTN_PLAY | (has_seq(m_sel) ? 1u << HB_BTN_SEQ : 0u), tr_run ? 1u << HB_BTN_PLAY : 0u);
}

/* ---- the pack */
static void say_front(void)                     /* the part in front: its channel to the host, its name a moment */
{
    if (HB_HOST_HAS(H, key_ch))
#ifdef PACK_GROOVE
        H->key_ch(PART[focus < TRK ? focus : tpart[gp_tr] < N_PART ? tpart[gp_tr] : 0u].ch);
#else
        H->key_ch(focus >= TRK ? PART[tr_e_tr].ch : PART[focus].ch);
#endif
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
        if (ev == (HB_EV_BTN_DOWN | HB_BTN_GLO)) refresh = 1;   /* (the song view: all of the screen again) */
        tr_ui(ev, arg);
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

static const char *front_name(void) { return focus == TRK ?
#ifdef PACK_GROOVE
    "GROOVE"
#else
    "TRACKER"
#endif
     : focus == MIXP ? "MIX" : PART[focus].m->name; }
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

#define oq_flush tr_flush                       /* the tracker's notes out over MIDI (around the drawing) */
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
    if (focus == TRK) {
        uint32_t lit, use;
        tr_draw(full);
        use = tr_buttons(&lit);
        leds(use, lit);
    } else if (focus == MIXP)
        m_draw(full);
    else if (full && !(PART[focus].m->flags & HB_F_SCREEN))
        top();
    oq_flush();
}

#ifndef PACK_GROOVE
/* the song's words to their part (by its data(), if it has one): all cleared, then each line */
static void words_give(void)
{
    uint8_t m[2u + TR_WLEN];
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
        for (k = 0; k + 1u < TR_WLEN && w[k]; k++) m[2u + k] = (uint8_t)w[k];
        m[2u + k] = 0;
        if (PART[p].m->data(m, 3u + k)) H->log("pack: a word not taken");
#if TR_TEXT
        if (S.text[i][0]) {                     /* (as written, for its screen: a part may not take it) */
            m[0] = 'T';
            for (k = 0; k + 1u < TR_TLEN && S.text[i][k]; k++) m[2u + k] = (uint8_t)S.text[i][k];
            m[2u + k] = 0;
            PART[p].m->data(m, 3u + k);
        }
#endif
    }
    cur = N_PART;
}
#endif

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
    in_irq = 0;
#ifdef PACK_GROOVE
    on_mask = 0;
    {
        uint8_t ch[GR_TRACKS];
        tracks_of(ch);
        gp_init(H, &TCB, ch);
    }
    gr_load();
#else
    {
        uint8_t ch[TR_TRACKS];
        for (i = 0; i < TR_TRACKS; i++) ch[i] = PART[i < N_PART ? i : 0].ch;
        tr_init(H, &TCB, ch, 0);
    }
    tr_load();
#endif
    if (H->load(&lv, sizeof lv) || lv.magic != LV_MAGIC) {   /* (the levels: all as the parts make them; their
                                                 * own sequencers with the tracker) */
        lv.magic = LV_MAGIC;
#ifdef PACK_LEVELS                              /* module.cfg's: each part's level at first, so that all at once fit */
        {
            static const uint8_t L[8] = {PACK_LEVELS};
            for (i = 0; i < 8u; i++) lv.lvl[i] = L[i];
        }
#else
        for (i = 0; i < 8u; i++) lv.lvl[i] = 100;
#endif
#ifdef PACK_GROOVE
        lv.own = 0;                             /* (the groove plays them: ACID1's own sequencer would play its song) */
#else
        lv.own = 0xFFu;
#endif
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
#ifdef PACK_GROOVE
    {
        uint8_t ch[GR_TRACKS];
        tr_set_mask(tracks_of(ch));
    }
#else
    tr_set_mask(on_mask & ((1u << T_TR) - 1u));
    words_give();
#endif
    if (!(on_mask & 1u))
        for (focus = 0; !(on_mask >> focus & 1u); focus++) ;
#ifdef PACK_GROOVE
    focus = TRK;                                /* (a groovebox starts on its scenes) */
#endif
    say_front();
    banner_t = 0;
    H->log(PACK_SAYS);
    return 0;
}

static void release(void)
{
    uint32_t i;
    tr_run = 0;
    for (i = 0; i < N_PART; i++)
        if ((on_mask >> i & 1u) && PART[i].m->release) PART[i].m->release();
    if (HB_HOST_HAS(H, key_ch))
        H->key_ch(0);
}

HB_DESC = {HB_ABI, PACK_NAME, init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_MIDI_RT, midi};
