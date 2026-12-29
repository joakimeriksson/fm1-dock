/* SPDX-License-Identifier: GPL-3.0-only */
/* The groove song's playing (groove.h; docs/GROOVE.md). Its clock, swing, repeats and setup are tracker.c's, so a
 * tracker song converted (tools/hbk2groove.py) plays the same notes and FX on the same frames
 * (tests/groove_test.py). No page yet: the module draws its own. */
#include "groove.h"

#define BARRIER() __asm__ volatile("" ::: "memory")
#define CLK_UNIT (44100u * 60u / 6u * 256u)     /* a clock, six a row (tracker.c) */
#define NONE 0xFFu

gr_song_t gr_song;
#define S gr_song
typedef char gr_clip_ok[sizeof(gr_clip_t) == 64u ? 1 : -1];
typedef char gr_ids_ok[GR_CLIPS <= 255u && GR_SCENES < 255u && GR_CHAIN < 255u && GR_TRACKS <= 8u && GR_PITCHED <= GR_TRACKS ? 1 : -1];

static const hb_host_t *H;
static const tr_cb_t *CB;
static uint8_t CH[GR_TRACKS];
static uint32_t mask = (1u << GR_TRACKS) - 1u;
static const gr_clip_t EMPTY;

enum { REQ_NONE, REQ_SONG, REQ_SCENE, REQ_STOP };
static volatile uint8_t t_req, t_arg, t_next = NONE;
static volatile int8_t live_want;
volatile uint8_t gr_run;
static uint8_t t_song, t_scene, t_row, t_at, t_time, t_setup, t_muted;   /* t_at: the entry; t_time: its times done */
static uint8_t t_pass[GR_LOOPS];                /* each loop's passes done */
static int32_t live;                            /* gr_transpose's, as it sounds now */
static uint32_t acc, step, last_lr;
static uint8_t swing = 50, clk_age = 0xFF, clk_tick, clk_off;
static uint8_t snd[GR_TRACKS][GR_NOTES], svel[GR_TRACKS], rpt[GR_TRACKS], rpt_n[GR_TRACKS], fresh[GR_TRACKS];

#define OQ 64u
static struct { uint8_t st, d1, d2; } oq[OQ];
static volatile uint32_t oq_w, oq_r;
static void out_put(uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t w = oq_w;
    if (w - oq_r >= OQ) return;
    oq[w % OQ].st = (uint8_t)st; oq[w % OQ].d1 = (uint8_t)d1; oq[w % OQ].d2 = (uint8_t)d2;
    BARRIER();
    oq_w = w + 1u;
}
void gr_flush(void)
{
    while (oq_r != oq_w) {
        uint32_t r = oq_r;
        BARRIER();
        H->midi_send(oq[r % OQ].st, oq[r % OQ].d1, oq[r % OQ].d2);
        oq_r = r + 1u;
    }
}
static const gr_clip_t *clip(uint32_t id) { return id ? &S.clip[id - 1u] : &EMPTY; }

static void t_note(uint32_t tr, uint32_t n, uint32_t vel)
{
    CB->note(tr, n, vel);
    out_put((vel ? 0x90u : 0x80u) | CH[tr], n, vel);
}
static void t_off(uint32_t tr)                  /* (what was struck, whatever the transpose is now) */
{
    for (uint32_t i = 0; i < GR_NOTES; i++)
        if (snd[tr][i]) { t_note(tr, snd[tr][i], 0); snd[tr][i] = 0; }
}
static void t_all_off(void) { for (uint32_t tr = 0; tr < GR_TRACKS; tr++) t_off(tr); }
static void fx_out(uint32_t tr, uint32_t fc, uint32_t fv)   /* a CC or a program change */
{
    CB->fx(tr, fc, fv);
    if (fc == TR_PC) out_put(0xC0u | CH[tr], fv, 0); else out_put(0xB0u | CH[tr], fc, fv);
}
static uint8_t swing_of(uint32_t v) { return (uint8_t)(v < 50u ? 50u : v > 75u ? 75u : v); }

/* the setup: the chain's first scene when it is shorter than GR_ROWS and has no note (tracker.c has_setup) */
static uint32_t has_setup(void)
{
    const gr_scene_t *s = &S.scene[S.chain[0].scene];
    if (S.n_chain < 2u || s->len >= GR_ROWS) return 0;
    for (uint32_t tr = 0; tr < GR_TRACKS; tr++)
        for (uint32_t r = 0; r < s->len; r++) if (clip(s->note[tr])->note[r].n[0]) return 0;
    return 1;
}
static void setup_fire(void)
{
    const gr_scene_t *s = &S.scene[S.chain[0].scene];
    t_setup = 0;
    for (uint32_t r = 0; r < s->len; r++)
        for (uint32_t tr = 0; tr < GR_TRACKS; tr++)
            for (uint32_t k = 0; k < GR_FX; k++) {
                const uint8_t *f = clip(s->fx[tr])->fx[r][k];
                if (!f[0] || !(mask >> tr & 1u)) continue;
                if (f[0] == TR_SWG) swing = swing_of(f[1]);
                else if (f[0] <= TR_PC) fx_out(tr, f[0], f[1]);
            }
}
/* onto entry t_at (the song) from its first time */
static void enter(void)
{
    t_time = 0;
    t_scene = S.chain[t_at].scene;
    t_muted = S.chain[t_at].mute;
    for (uint32_t tr = 0; tr < GR_TRACKS; tr++) if (t_muted >> tr & 1u) t_off(tr);
}
static void clear_loops(void) { for (uint32_t i = 0; i < GR_LOOPS; i++) t_pass[i] = 0; }
/* the scene's end */
static void scene_end(void)
{
    uint32_t i, q = t_next;
    t_row = 0;
    live = live_want;
    if (q != NONE) {                            /* one queued: it, round and round */
        t_next = NONE;
        t_song = 0; t_muted = 0;
        t_scene = (uint8_t)q;
        return;
    }
    if (!t_song || ++t_time < S.chain[t_at].times) return;
    for (i = 0; i < S.n_loops; i++)
        if (S.loop[i].last == t_at) {
            if (++t_pass[i] < S.loop[i].times) { t_at = S.loop[i].first; enter(); return; }
            t_pass[i] = 0;
        }
    t_at = (uint8_t)((t_at + 1u) % S.n_chain);
    if (!t_at && has_setup()) { t_setup = 1; t_at = 1; }
    enter();
}
static void row_fire(void)
{
    const gr_scene_t *s = &S.scene[t_scene];
    uint32_t tr, i, k;
    if (t_setup) setup_fire();
    for (tr = 0; tr < GR_TRACKS; tr++) {
        const uint8_t (*f)[2] = clip(s->fx[tr])->fx[t_row];
        const uint8_t *n = clip(s->note[tr])->note[t_row].n;
        uint32_t vel = clip(s->note[tr])->note[t_row].vel, own = 0;
        if (!(mask >> tr & 1u)) continue;
        for (k = 0; k < GR_FX; k++) {           /* the FX first (tracker.c row_fire) */
            uint32_t fc = f[k][0], fv = f[k][1];
            if (fc == TR_SWG) swing = swing_of(fv);
            else if (fc == TR_RPT) { rpt[tr] = (uint8_t)fv; rpt_n[tr] = 0; fresh[tr] = 1; own = 1; }
            else if (fc && fc <= TR_PC) fx_out(tr, fc, fv);
        }
        if (!n[0]) continue;
        t_off(tr);
        if (!own || n[0] == TR_OFF) rpt[tr] = 0;
        rpt_n[tr] = 0; fresh[tr] = 1;
        svel[tr] = (uint8_t)(vel ? vel : 100u);
        if (n[0] == TR_OFF || (t_muted >> tr & 1u)) continue;
        for (i = 0; i < GR_NOTES; i++)
            if (n[i] && n[i] < 128u) {
                int32_t p = (int32_t)n[i] + (tr < GR_PITCHED ? s->semi[tr] + live : 0);
                if (p < 1 || p > 127) continue;
                snd[tr][i] = (uint8_t)p;
                t_note(tr, (uint32_t)p, svel[tr]);
            }
    }
    last_lr = t_row;
    if (++t_row >= s->len) scene_end();
}
static void t_clock(void)                       /* tracker.c t_clock */
{
    uint32_t tr, i;
    uint32_t late = clk_age > 50u || swing < 55u || !(t_row & 1u) ? 0u : swing < 63u ? 1u : 2u;
    if (++clk_tick >= 6u + late - clk_off) { clk_tick = 0; clk_off = (uint8_t)late; row_fire(); }
    for (tr = 0; tr < GR_TRACKS; tr++) {
        if (fresh[tr]) { fresh[tr] = 0; continue; }
        if (!rpt[tr] || !(mask >> tr & 1u) || ++rpt_n[tr] < rpt[tr]) continue;
        rpt_n[tr] = 0;
        for (i = 0; i < GR_NOTES; i++)
            if (snd[tr][i]) { t_note(tr, snd[tr][i], 0); t_note(tr, snd[tr][i], svel[tr]); }
    }
}
static void t_start(uint32_t song, uint32_t at, uint32_t ext)
{
    t_all_off();
    for (uint32_t tr = 0; tr < GR_TRACKS; tr++) rpt[tr] = 0;
    clear_loops();
    t_song = (uint8_t)song;
    t_setup = 0;
    t_muted = 0;
    t_next = NONE;
    live = live_want;
    if (song) {
        t_at = (uint8_t)(at < S.n_chain ? at : 0u);
        if (has_setup() && (ext || t_at)) { t_setup = 1; if (!t_at) t_at = 1; }   /* (from the middle: the sounds first) */
        enter();
    } else t_scene = (uint8_t)at;
    t_row = 0;
    acc = CLK_UNIT;
    swing = 50;
    clk_off = 0;
    clk_tick = 5;
    gr_run = 1;
}
void gr_stop(void) { gr_run = 0; t_all_off(); }
void gr_set_mask(uint32_t m)
{
    mask = m & ((1u << GR_TRACKS) - 1u);
}
void gr_rt(uint32_t st)
{
    if (st == 0xF8u) { clk_age = 0; if (gr_run) t_clock(); }
    else if (st == 0xFAu) t_start(t_song, t_song ? 0u : t_scene, 1);
    else if (st == 0xFBu) gr_run = 1;
    else if (st == 0xFCu) gr_stop();
}
static void ask(uint32_t req, uint32_t arg) { t_req = REQ_NONE; BARRIER(); t_arg = (uint8_t)arg; BARRIER(); t_req = (uint8_t)req; }
void gr_play(uint32_t entry) { ask(REQ_SONG, entry < S.n_chain ? entry : 0u); }
void gr_loop_scene(uint32_t scene) { if (scene < GR_SCENES) ask(REQ_SCENE, scene); }
void gr_halt(void) { ask(REQ_STOP, 0); }
void gr_queue(uint32_t scene) { if (scene < GR_SCENES) t_next = (uint8_t)scene; }
void gr_transpose(int32_t semi) { live_want = (int8_t)(semi < -48 ? -48 : semi > 48 ? 48 : semi); }

uint32_t gr_begin(void)
{
    uint32_t r = 0, req = t_req;
    step = (uint32_t)S.bpm * 4u * 256u;
    if (req) {
        if (req == REQ_STOP) gr_stop();
        else t_start(req == REQ_SONG, t_arg, clk_age <= 50u);
        r = (req == REQ_STOP ? TR_STOPPED : TR_STARTED) | (clk_age > 50u ? TR_OWN : 0u);
        t_req = REQ_NONE;
    }
    if (clk_age < 0xFFu) clk_age++;
    return r;
}
uint32_t gr_step(uint32_t k)                    /* tracker.c tr_step */
{
    if (gr_run && clk_age > 50u) {
        static uint32_t was;
        uint32_t f, st, fired = 0;
        if (acc >= CLK_UNIT) {
            acc -= CLK_UNIT;
            fired = 1;
            if (CB->tick) CB->tick();
            t_clock();
        }
        st = swing == 50u || !((last_lr | t_row) & 1u) ? step : step * 50u / (last_lr & 1u ? 100u - swing : swing);
        if (fired && was && st != was) acc = (uint32_t)((float)acc * ((float)st / (float)was));
        was = st;
        f = (CLK_UNIT - acc + st - 1u) / st;
        f = (f + 31u) & ~31u;
        if (f < k) k = f;
        acc += k * st;
    }
    return k;
}

void gr_new(void)
{
    uint8_t *b = (uint8_t *)&S;
    for (uint32_t i = 0; i < sizeof S; i++) b[i] = 0;
    S.magic = GR_MAGIC;
    S.bpm = 120;
    S.n_chain = 1;
    S.chain[0].times = 1;
    for (uint32_t i = 0; i < GR_SCENES; i++) S.scene[i].len = GR_ROWS;
}
int gr_check(void)
{
    uint32_t i, t;
    if (S.magic != GR_MAGIC || S.bpm < 40u || S.bpm > 240u || !S.n_chain || S.n_chain > GR_CHAIN || S.n_loops > GR_LOOPS)
        return -1;
    for (i = 0; i < S.n_chain; i++)
        if (S.chain[i].scene >= GR_SCENES || !S.chain[i].times || S.chain[i].times > GR_TIMES) return -1;
    for (i = 0; i < S.n_loops; i++) {
        const gr_loop_t *l = &S.loop[i];
        if (l->first > l->last || l->last >= S.n_chain || !l->times || l->times > GR_TIMES) return -1;
        if (i && l->first <= S.loop[i - 1u].last) return -1;
    }
    for (i = 0; i < GR_SCENES; i++) {
        const gr_scene_t *s = &S.scene[i];
        if (!s->len || s->len > GR_ROWS) return -1;
        for (t = 0; t < GR_TRACKS; t++) if ((uint32_t)s->note[t] >= GR_CLIPS + 1u || (uint32_t)s->fx[t] >= GR_CLIPS + 1u) return -1;
    }
    return 0;
}
void gr_load(void) { if (!CB->load || CB->load(&S, sizeof S) || gr_check()) gr_new(); }
uint32_t gr_uses(uint32_t id)
{
    uint32_t n = 0;
    for (uint32_t i = 0; id && i < GR_SCENES; i++)
        for (uint32_t t = 0; t < GR_TRACKS; t++) n += (S.scene[i].note[t] == id) + (S.scene[i].fx[t] == id);
    return n;
}
void gr_init(const hb_host_t *h, const tr_cb_t *cb, const uint8_t *ch)
{
    H = h; CB = cb;
    for (uint32_t i = 0; i < GR_TRACKS; i++) {
        CH[i] = ch[i];
        rpt[i] = fresh[i] = 0;
        for (uint32_t k = 0; k < GR_NOTES; k++) snd[i][k] = 0;
    }
    oq_w = oq_r = 0;
    gr_run = 0; t_req = REQ_NONE; t_next = NONE; clk_age = 0xFF; live_want = 0; live = 0;
    t_song = t_scene = t_row = t_at = 0;
}
