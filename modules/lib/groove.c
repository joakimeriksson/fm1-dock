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
static volatile uint8_t t_req, t_arg, t_next = NONE, t_next_e = NONE;
static volatile int8_t live_want;
volatile uint8_t gr_run;
static uint8_t t_song, t_scene, t_row, t_at, t_time, t_setup, t_muted;   /* t_at: the entry; t_time: its times done */
static uint8_t t_pass[GR_LOOPS];                /* each loop's passes done */
static int32_t live;                            /* gr_transpose's, as it sounds now */
static uint8_t t_shown;                         /* the scene of the row played last */
static uint32_t acc, step, last_lr;
static uint8_t swing = 50, clk_age = 0xFF, clk_off;
static volatile uint8_t clk_tick;
static volatile uint32_t now_at, fired;         /* for a take: the row played last and the next, each scene | row << 8, the
                                                 * next in the upper half; the rows played, ever */
#define AHEAD 4u
static volatile uint16_t ahead[GR_TRACKS][AHEAD];   /* notes a key struck before their row: AH(row, note), 0 none */
#define AH(r, n) (uint16_t)(0x8000u | (r) << 8 | (n))
static uint16_t hit[GR_TRACKS];                 /* the drum notes a track's hits left on (bits) */
static volatile uint8_t mute_want, go_want;
static uint8_t t_live;                          /* gr_mute's, as it sounds now */
static uint8_t snd[GR_TRACKS][GR_NOTES], svel[GR_TRACKS], rpt[GR_TRACKS], rpt_n[GR_TRACKS], fresh[GR_TRACKS];

#define OQ 128u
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
    for (uint32_t i = 0; hit[tr]; i++)
        if (hit[tr] >> i & 1u) { hit[tr] &= (uint16_t)~(1u << i); t_note(tr, S.drum[i], 0); }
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
static uint8_t t_fine = TR_TIMED;               /* latched on transport start */
uint32_t gr_timing(void)
{
    if (!has_setup()) return TR_TIMED;
    for (uint32_t t = 0; t < GR_TRACKS; t++)
        for (uint32_t i = 0; i < GR_FX; i++) {
            const uint8_t *f = clip(S.scene[S.chain[0].scene].fx[t])->fx[0][i];
            if (f[0] == TR_FAST && f[1] < 100u) return f[1];
        }
    return TR_TIMED;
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
    if (t_next_e != NONE) {                     /* the song queued: from its entry */
        t_at = t_next_e < S.n_chain ? t_next_e : 0u;
        t_next_e = NONE;
        t_song = 1;
        clear_loops();
        if (has_setup()) { t_setup = 1; if (!t_at) t_at = 1; }
        enter();
        return;
    }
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
static void now_is(uint32_t s, uint32_t r) { now_at = s | r << 8 | (uint32_t)t_scene << 16 | (uint32_t)t_row << 24; fired++; }
static uint32_t is_ahead(const uint16_t *a, uint32_t n)
{
    for (uint32_t i = 0; i < AHEAD; i++) if (a[i] == AH(t_row, n)) return 1;
    return 0;
}
static void row_fire(void)
{
    const gr_scene_t *s = &S.scene[t_scene];
    uint32_t tr, i, k;
    if (t_setup) setup_fire();
    for (tr = 0; tr < GR_TRACKS; tr++) {
        const uint8_t (*f)[2] = clip(s->fx[tr])->fx[t_row];
        const uint8_t *n = clip(s->note[tr])->note[t_row].n;
        uint32_t vel = clip(s->note[tr])->note[t_row].vel, own = 0, sld = 0;
        uint16_t ah[AHEAD];
        for (i = 0; i < AHEAD; i++) { ah[i] = ahead[tr][i]; if (ah[i]) ahead[tr][i] = 0; }
        if (!(mask >> tr & 1u)) continue;
        for (k = 0; k < GR_FX; k++) {           /* the FX first (tracker.c row_fire) */
            uint32_t fc = f[k][0], fv = f[k][1];
            if (fc == TR_SWG) swing = swing_of(fv);
            else if (fc == TR_RPT) { rpt[tr] = (uint8_t)fv; rpt_n[tr] = 0; fresh[tr] = 1; own = 1; }
            else if (fc == GR_SLD) sld = 1;
            else if (fc && fc <= TR_PC) fx_out(tr, fc, fv);
        }
        if (!n[0]) continue;
        for (i = 0; i < GR_NOTES; i++)          /* (a note the key struck again just now is the key's to let go) */
            if (snd[tr][i] && is_ahead(ah, snd[tr][i])) snd[tr][i] = 0;
        uint8_t was[GR_NOTES] = {0, 0, 0};      /* a slide's: let go after the new ones */
        if (sld && n[0] < 128u && !((t_muted | t_live) >> tr & 1u))
            for (i = 0; i < GR_NOTES; i++) { was[i] = snd[tr][i]; snd[tr][i] = 0; }
        t_off(tr);
        if (!own || n[0] == TR_OFF) rpt[tr] = 0;
        rpt_n[tr] = 0; fresh[tr] = 1;
        svel[tr] = (uint8_t)(vel ? vel : S.vel);
        if (n[0] == TR_OFF || ((t_muted | t_live) >> tr & 1u)) continue;
        if (n[0] == GR_HITS) {
            uint32_t m = n[1] | (uint32_t)n[2] << 8;
            for (i = 0; i < 16u; i++)
                if ((m >> i & 1u) && S.drum[i] && !is_ahead(ah, S.drum[i])) { hit[tr] |= (uint16_t)(1u << i); t_note(tr, S.drum[i], svel[tr]); }
            continue;
        }
        for (i = 0; i < GR_NOTES; i++)
            if (n[i] && n[i] < 128u) {
                int32_t p = (int32_t)n[i] + (tr < GR_PITCHED ? s->semi[tr] + live : 0);
                if (p < 1 || p > 127 || is_ahead(ah, (uint32_t)p)) continue;
                snd[tr][i] = (uint8_t)p;
                if (p == was[0] || p == was[1] || p == was[2]) {   /* (a slide to a note held: it goes on) */
                    for (k = 0; k < GR_NOTES; k++) if (was[k] == p) was[k] = 0;
                    continue;
                }
                t_note(tr, (uint32_t)p, svel[tr]);
            }
        for (i = 0; i < GR_NOTES; i++) if (was[i]) t_note(tr, was[i], 0);
    }
    last_lr = t_row;
    t_shown = t_scene;
    if (++t_row >= s->len) scene_end();
    now_is(t_shown, last_lr);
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
        for (i = 0; i < 16u; i++)
            if (hit[tr] >> i & 1u) { t_note(tr, S.drum[i], 0); t_note(tr, S.drum[i], svel[tr]); }
    }
}
static void t_start(uint32_t song, uint32_t at, uint32_t ext)
{
    t_all_off();
    for (uint32_t tr = 0; tr < GR_TRACKS; tr++) rpt[tr] = 0;
    clear_loops();
    t_fine = (uint8_t)gr_timing();
    t_song = (uint8_t)song;
    t_setup = 0;
    t_muted = 0;
    t_next = t_next_e = NONE;
    live = live_want;
    if (song) {
        t_at = (uint8_t)(at < S.n_chain ? at : 0u);
        if (has_setup() && (ext || t_at || t_fine != TR_TIMED)) { t_setup = 1; if (!t_at) t_at = 1; }   /* (from the middle: the sounds first) */
        enter();
    } else {
        t_scene = (uint8_t)at;
        t_setup = (uint8_t)(has_setup() && S.chain[0].scene != at);   /* (a scene alone has its sounds too) */
    }
    t_row = 0;
    acc = CLK_UNIT;
    swing = 50;
    clk_off = 0;
    clk_tick = 5;
    now_is(t_scene, 0);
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
void gr_queue(uint32_t scene) { if (scene < GR_SCENES) { t_next_e = NONE; t_next = (uint8_t)scene; } }
void gr_queue_song(uint32_t entry) { if (entry < S.n_chain) { t_next = NONE; t_next_e = (uint8_t)entry; } }
void gr_transpose(int32_t semi) { live_want = (int8_t)(semi < -48 ? -48 : semi > 48 ? 48 : semi); }

void gr_mute(uint32_t bits) { mute_want = (uint8_t)bits; }
void gr_let_go(uint32_t tr) { go_want |= (uint8_t)(1u << tr); }
void gr_where(gr_pos_t *p)
{
    p->song = t_song; p->scene = t_shown; p->row = (uint8_t)last_lr; p->entry = t_at; p->next = t_next_e != NONE ? S.chain[t_next_e].scene : t_next;
    p->muted = (uint8_t)(t_muted | mute_want); p->semi = live_want;
}

uint32_t gr_begin(void)
{
    uint32_t r = 0, req = t_req, go = go_want | (uint32_t)(mute_want & ~t_live);
    if (go) {
        go_want = 0;                            /* (a bit set again by a race only lets go once more) */
        for (uint32_t tr = 0; tr < GR_TRACKS; tr++) if (go >> tr & 1u) t_off(tr);
    }
    t_live = mute_want;
    if (req) {
        if (req == REQ_STOP) gr_stop();
        else t_start(req == REQ_SONG, t_arg, clk_age <= 50u);
        r = (req == REQ_STOP ? TR_STOPPED : TR_STARTED) | (clk_age > 50u ? TR_OWN : 0u);
        t_req = REQ_NONE;
    }
    step = tr_increment(S.bpm, t_fine);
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

/* a new song's hits: DUNKA's eleven first, by their General MIDI notes */
static const uint8_t GM16[16] = {36, 38, 39, 42, 46, 49, 41, 45, 48, 37, 56, 51, 54, 70, 75, 76};
void gr_new(void)
{
    uint8_t *b = (uint8_t *)&S;
    for (uint32_t i = 0; i < sizeof S; i++) b[i] = 0;
    S.magic = GR_MAGIC;
    S.bpm = 120;
    S.vel = 90;                                 /* (100 is an accent to ACID1 and DUNKA) */
    for (uint32_t i = 0; i < 16u; i++) S.drum[i] = GM16[i];
    S.n_chain = 1;
    S.chain[0].times = 1;
    for (uint32_t i = 0; i < GR_SCENES; i++) S.scene[i].len = GR_ROWS;
}
int gr_check(void)
{
    uint32_t i, t;
    if (S.magic != GR_MAGIC || S.bpm < 40u || S.bpm > 240u || !S.n_chain || S.n_chain > GR_CHAIN || S.n_loops > GR_LOOPS ||
        !S.vel || S.vel > 127u)
        return -1;
    for (i = 0; i < 16u; i++) if (S.drum[i] > 127u) return -1;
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
#define Z_MAGIC 0x315A5256u                     /* "VRZ1" */
void gr_pack(void (*put)(uint32_t b))
{
    const uint8_t *p = (const uint8_t *)&S;
    uint32_t i, j;
    for (i = 0; i < 4u; i++) put(Z_MAGIC >> 8u * i & 255u);
    for (i = 0; i < 4u; i++) put((uint32_t)sizeof S >> 8u * i & 255u);
    for (i = 0; i < sizeof S; ) {
        if (p[i]) { put(p[i++]); continue; }
        for (j = i; j < sizeof S && !p[j] && j - i < 255u; j++) ;
        put(0); put(j - i);
        i = j;
    }
}
int gr_unpack(int (*get)(void))
{
    uint8_t *o = (uint8_t *)&S;
    uint32_t i, h[2] = {0, 0}, at = 0;
    int c, n;
    for (i = 0; i < 8u; i++) { if ((c = get()) < 0) return -1; h[i / 4u] |= (uint32_t)c << 8u * (i & 3u); }
    if (h[0] != Z_MAGIC || h[1] != sizeof S) return -1;
    while (at < sizeof S) {
        if ((c = get()) < 0) return -1;
        if (c) { o[at++] = (uint8_t)c; continue; }
        if ((n = get()) <= 0 || (uint32_t)n > sizeof S - at) return -1;
        while (n--) o[at++] = 0;
    }
    return 0;
}
#ifdef GR_DEFAULT_SONG
#include "gr_default_song.h"
static uint32_t def_at;
static int def_get(void) { return def_at < sizeof gr_default_song ? gr_default_song[def_at++] : -1; }
#endif
void gr_load(void)
{
    if (CB->load && !CB->load(&S, sizeof S) && !gr_check()) return;
#ifdef GR_DEFAULT_SONG
    def_at = 0;
    if (!gr_unpack(def_get) && !gr_check()) return;
#endif
    gr_new();
}
uint32_t gr_uses(uint32_t id)
{
    uint32_t n = 0;
    for (uint32_t i = 0; id && i < GR_SCENES; i++)
        for (uint32_t t = 0; t < GR_TRACKS; t++) n += (S.scene[i].note[t] == id) + (S.scene[i].fx[t] == id);
    return n;
}

/* ---- writing (groove.h) */
typedef uint32_t __attribute__((may_alias)) row_t;
typedef char gr_rows_ok[(sizeof(uint32_t) * 2u + 16u + sizeof(gr_loop_t) * GR_LOOPS + sizeof(gr_entry_t) * GR_CHAIN +
                         sizeof(gr_scene_t) * GR_SCENES) % 4u == 0 && sizeof(gr_song_t) % 4u == 0 ? 1 : -1];
static void row_put(gr_clip_t *c, uint32_t r, const uint8_t *b)
{
    union { uint8_t b[4]; uint32_t w; } u = {{b[0], b[1], b[2], b[3]}};
    row_t *w = (row_t *)(void *)c->note[r].n;
    BARRIER();                                  /* (one store of an aligned word: the audio interrupt reads the old row or the new) */
    *w = u.w;
    BARRIER();
}
static struct { uint8_t tr, note; } held[8];    /* the take's keys down */
static uint32_t n_held, on_at, on_fired;        /* where the last one was written (scene | row << 8), and when */

static uint32_t free_clip(void)
{
    for (uint32_t i = 1; i <= GR_CLIPS; i++) if (!gr_uses(i)) return i;
    return 0;
}
static uint32_t is_setup(uint32_t scene) { return S.chain[0].scene == scene && has_setup(); }
/* the scene's own note clip, to write in: a shared one copied, none started; 0: no clip free */
static gr_clip_t *own_clip(uint32_t scene, uint32_t tr, uint32_t copy)
{
    uint32_t id = S.scene[scene].note[tr], to;
    if (id && gr_uses(id) == 1u) return &S.clip[id - 1u];
    if (!(to = free_clip())) return 0;
    S.clip[to - 1u] = id && copy ? S.clip[id - 1u] : EMPTY;
    BARRIER();
    S.scene[scene].note[tr] = (uint8_t)to;
    return &S.clip[to - 1u];
}
uint32_t gr_empty(uint32_t scene, uint32_t tr)
{
    static const uint8_t none[4];
    gr_clip_t *c;
    if (scene >= GR_SCENES || tr >= GR_TRACKS) return GR_W_NO;
    if (is_setup(scene)) return GR_W_SETUP;
    if (!(c = own_clip(scene, tr, 0))) return GR_W_FULL;
    for (uint32_t r = 0; r < GR_ROWS; r++) row_put(c, r, none);
    gr_let_go(tr);
    return GR_W_OK;
}
/* the row nearest now, scene | row << 8; *next: it is still to be played */
static uint32_t nearest(uint32_t *next, uint32_t *f)
{
    uint32_t w, k;
    do { *f = fired; BARRIER(); w = now_at; k = clk_tick; BARRIER(); } while (*f != fired);
    *next = k >= 3u;                            /* (six clocks a row: past its middle) */
    return *next ? w >> 16 : w & 0xFFFFu;
}
static uint32_t note_in(uint8_t *b, uint32_t n)     /* one more in the row; the oldest goes when it is full */
{
    uint32_t i;
    if (b[0] >= 128u) b[0] = b[1] = b[2] = 0;
    for (i = 0; i < GR_NOTES; i++) if (b[i] == n) return GR_W_OK;
    for (i = 0; i < GR_NOTES && b[i]; i++) ;
    if (i == GR_NOTES) { b[0] = b[1]; b[1] = b[2]; i = 2; }
    b[i] = (uint8_t)n;
    return GR_W_OK;
}
static uint32_t hit_in(uint8_t *b, uint32_t n)      /* one more hit; a row of plain notes becomes hits */
{
    uint32_t i, k, m = b[0] == GR_HITS ? b[1] | (uint32_t)b[2] << 8 : 0u, bit = 0;
    for (i = 0; i < 16u; i++) {
        if (!S.drum[i]) continue;
        if (S.drum[i] == n && !bit) bit = 1u << i;
        if (b[0] < 128u) for (k = 0; k < GR_NOTES; k++) if (b[k] == S.drum[i]) m |= 1u << i;
    }
    if (!bit) return GR_W_RANGE;
    m |= bit;
    b[0] = GR_HITS; b[1] = (uint8_t)m; b[2] = (uint8_t)(m >> 8);
    return GR_W_OK;
}
static uint32_t key_on(uint32_t tr, uint32_t n, uint32_t vel)
{
    uint32_t next, f, at = nearest(&next, &f), sc = at & 255u, r = at >> 8, i, e;
    int32_t p = (int32_t)n - (tr < GR_PITCHED ? S.scene[sc].semi[tr] + live : 0);
    uint8_t b[4];
    gr_clip_t *c;
    if (is_setup(sc)) return GR_W_SETUP;
    if (p < 1 || p > 127) return GR_W_RANGE;
    for (i = 0; i < 4u; i++) b[i] = clip(S.scene[sc].note[tr])->b[r * 4u + i];
    if ((e = tr < GR_PITCHED ? note_in(b, (uint32_t)p) : hit_in(b, n)) != GR_W_OK) return e;
    b[3] = (uint8_t)vel;
    if (!(c = own_clip(sc, tr, 1))) return GR_W_FULL;
    if (next)                                   /* (before the row is written: its turn may come between) */
        for (i = 0; i < AHEAD; i++) if (!ahead[tr][i]) { ahead[tr][i] = AH(r, n); break; }
    BARRIER();
    row_put(c, r, b);
    if (tr < GR_PITCHED && n_held < 8u) { held[n_held].tr = (uint8_t)tr; held[n_held].note = (uint8_t)n; n_held++; }
    on_at = at; on_fired = f;
    return GR_W_OK;
}
static uint32_t key_off(uint32_t tr, uint32_t n)
{
    static const uint8_t none[4], off[4] = {TR_OFF, 0, 0, 0};
    uint32_t i, next, f, at, sc, r, k;
    gr_clip_t *c;
    for (i = 0; i < n_held && (held[i].tr != tr || held[i].note != n); i++) ;
    if (i == n_held) return GR_W_NO;
    held[i] = held[--n_held];
    if (n_held || !gr_run) return GR_W_NO;      /* (a chord ends with its last key) */
    at = nearest(&next, &f);
    if (f - on_fired >= GR_ROWS) return GR_W_NO;   /* (held all the way round: it rings on) */
    sc = on_at & 255u; k = on_at >> 8;
    if (at == on_at) at = k + 1u < S.scene[sc].len ? sc | (k + 1u) << 8 : sc;   /* (a row long at least) */
    r = at >> 8;
    if ((at & 255u) == sc && gr_uses(S.scene[sc].note[tr]) == 1u)   /* the OFFs of before under the key: gone */
        for (c = &S.clip[S.scene[sc].note[tr] - 1u], k = (k + 1u) % S.scene[sc].len; k != r; k = (k + 1u) % S.scene[sc].len)
            if (c->note[k].n[0] == TR_OFF) row_put(c, k, none);
    sc = at & 255u;
    if (is_setup(sc)) return GR_W_SETUP;
    if (clip(S.scene[sc].note[tr])->note[r].n[0]) return GR_W_NO;
    if (!(c = own_clip(sc, tr, 1))) return GR_W_FULL;
    row_put(c, r, off);
    return GR_W_OK;
}
uint32_t gr_key(uint32_t tr, uint32_t note, uint32_t vel)
{
    if (tr >= GR_TRACKS || note - 1u > 126u) return GR_W_NO;
    if (!vel) return key_off(tr, note);
    return gr_run ? key_on(tr, note, vel > 127u ? 127u : vel) : GR_W_NO;
}
void gr_key_end(void) { n_held = 0; }

void gr_init(const hb_host_t *h, const tr_cb_t *cb, const uint8_t *ch)
{
    H = h; CB = cb;
    for (uint32_t i = 0; i < GR_TRACKS; i++) {
        CH[i] = ch[i];
        rpt[i] = fresh[i] = 0;
        hit[i] = 0;
        for (uint32_t k = 0; k < GR_NOTES; k++) snd[i][k] = 0;
        for (uint32_t k = 0; k < AHEAD; k++) ahead[i][k] = 0;
    }
    n_held = 0;
    oq_w = oq_r = 0;
    gr_run = 0; t_req = REQ_NONE; t_next = t_next_e = NONE; clk_age = 0xFF; live_want = 0; live = 0;
    mute_want = go_want = t_live = t_muted = 0;
    t_song = t_scene = t_row = t_at = t_shown = 0; last_lr = 0;
}
