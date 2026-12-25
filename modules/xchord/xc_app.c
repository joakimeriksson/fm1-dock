/* SPDX-License-Identifier: GPL-3.0-only */
/* FM1-xchord app (xc_app.h): pages, knobs, buttons, the screen and the lights.
 *
 *   keys            play (SCALE, NOTES: lit keys; WHITE: white keys play, black keys modify), on every page
 *   HOME (tap)      PERFORMANCE: K1..K4 send the CC bank's 4 CCs; HOME again there: the other bank (A / B)
 *   SEL             EDIT on / off: a key pressed is selected (and sounds); K1..K4 its chord, inversion,
 *                   octave, sus
 *   ENV             CC EDIT bank A, again bank B, again A: K1..K4 the CC numbers (nothing sent)
 *   FX              SETUP: channel, light, strum (left of 0: down), screen; again VELOCITY: mode (keys, fixed,
 *                   random), fixed, random's min, max; again SOUND: the preview sound, sync (INT / EXT), bpm,
 *                   the steps' CC number; again BLUETOOTH (standalone): K1 the mode
 *   SEQ             SEQUENCER on / off: the lowest 16 keys are the steps (a tap: on / off; held: K1 the chord or
 *                   note, K2 the length, K3 the velocity, K4 the CC value, the black keys modify its chord)
 *   PLAY            the sequencer: INT start / stop, EXT arm / disarm (MIDI Start / Continue / Stop follow)
 *   SELECT          the preset slot (1..16): a saved one replaces the state, an empty one keeps it
 *   ALGORITHM       root          PRESETS   scale
 *   ARP             SCALE -> WHITE -> NOTES mode    LFO   HOLD on / off      REC   all notes off
 *   EDIT / GLO      MIDI channel down / up (1..16)
 *   OCT- / OCT+     every chord an octave down / up (-3 .. +3)
 *   SAVE            the state into the current preset slot (the settings and the state being played also
 *                   save by themselves 2 s after a change, when nothing sounds; a slot only with SAVE) */
#include "xc_app.h"

/* the colours: s.scheme 0 high contrast (0.2's default: black, white and bright yellow text, no grey that must be
 * read, a bold chord name), 1 soft (0.1's greys and amber) */
typedef struct {
    uint16_t bg, txt, lbl, dimt, acc, snd, sel, rule;
    uint16_t wk[4], bk[4];             /* the key map: white / black keys by XL_* level */
    uint8_t bold;
    /* SEQUENCER's columns (0.4.1): the trigger red, the length yellow, the velocity green, the CC blue; the playing
     * column's shade, the held one's frame; an off step's outline, a beat's */
    uint16_t sq[8];
} xc_pal_t;
static const xc_pal_t XC_PAL[2] = {
    {XC_RGB(0, 0, 0), XC_RGB(255, 255, 255), XC_RGB(255, 255, 255), XC_RGB(255, 230, 0), XC_RGB(255, 230, 0),
     XC_RGB(0, 255, 255), XC_RGB(255, 70, 220), XC_RGB(110, 110, 110),
     {XC_RGB(60, 60, 60), XC_RGB(130, 130, 130), XC_RGB(235, 235, 235), XC_RGB(255, 230, 0)},
     {XC_RGB(30, 30, 30), XC_RGB(110, 110, 110), XC_RGB(200, 200, 200), XC_RGB(255, 230, 0)}, 1,
     {XC_RGB(255, 40, 40), XC_RGB(255, 220, 0), XC_RGB(0, 220, 80), XC_RGB(40, 130, 255), XC_RGB(52, 52, 52),
      XC_RGB(235, 235, 235), XC_RGB(90, 90, 90), XC_RGB(170, 170, 170)}},
    {XC_RGB(0, 0, 0), XC_RGB(236, 236, 240), XC_RGB(150, 150, 158), XC_RGB(90, 90, 98), XC_RGB(255, 184, 70),
     XC_RGB(120, 230, 255), XC_RGB(255, 96, 160), XC_RGB(40, 40, 46),
     {XC_RGB(52, 52, 58), XC_RGB(100, 100, 108), XC_RGB(170, 170, 178), XC_RGB(255, 184, 70)},
     {XC_RGB(24, 24, 28), XC_RGB(70, 70, 78), XC_RGB(110, 110, 120), XC_RGB(255, 184, 70)}, 0,
     {XC_RGB(225, 70, 70), XC_RGB(230, 190, 60), XC_RGB(70, 200, 110), XC_RGB(80, 140, 240), XC_RGB(40, 40, 46),
      XC_RGB(200, 200, 208), XC_RGB(70, 70, 78), XC_RGB(130, 130, 138)}}};
static const xc_pal_t *xc_pal = &XC_PAL[0];           /* (set by xc_app_draw) */
#define C_BG (xc_pal->bg)
#define C_TXT (xc_pal->txt)
#define C_LBL (xc_pal->lbl)               /* labels, the notes line */
#define C_DIMT (xc_pal->dimt)             /* hints, cell titles */
#define C_ACC (xc_pal->acc)               /* the root, values */
#define C_SND (xc_pal->snd)               /* what sounds */
#define C_SEL (xc_pal->sel)               /* the selected key */
#define C_RULE (xc_pal->rule)

#define SAVE_AFTER_MS 2000u
#define TOAST_MS 1200u
#define FRAME_MS 33u

static void a_emit(void *ctx, uint32_t st, uint32_t d1, uint32_t d2)
{
    xc_app_t *a = ctx;
    if (a->p && a->p->midi)
        a->p->midi(st, d1, d2);
    if (a->x.s.sound)
        xc_syn_post(&a->syn, st, d1, d2);   /* (the preview: what goes out) */
}

static uint32_t put(char *b, uint32_t i, uint32_t max, const char *s)
{
    while (*s && i + 1u < max)
        b[i++] = *s++;
    b[i] = 0;
    return i;
}
static uint32_t put_int(char *b, uint32_t i, uint32_t max, int v, int plus)
{
    char t[8];
    uint32_t n = 0, u = (uint32_t)(v < 0 ? -v : v);
    if (v < 0)
        i = put(b, i, max, "-");
    else if (plus && v > 0)
        i = put(b, i, max, "+");
    do {
        t[n++] = (char)('0' + u % 10u);
        u /= 10u;
    } while (u && n < 7u);
    while (n && i + 1u < max)
        b[i++] = t[--n];
    b[i] = 0;
    return i;
}
static uint32_t put_note(char *b, uint32_t i, uint32_t max, uint32_t n)
{
    i = put(b, i, max, XC_NOTE[n % 12u]);
    return put_int(b, i, max, (int)(n / 12u) - 1, 0);
}

static void toast(xc_app_t *a, const char *s)
{
    put(a->toast, 0, sizeof a->toast, s);
    a->toast_big = 0;
    a->toast_ms = a->now;
    a->dirty |= 2u;
}

void xc_app_init(xc_app_t *a, const xc_plat_t *p, const void *saved, uint32_t saved_n, const void *pre,
                 uint32_t pre_n, uint32_t now)
{
    uint8_t *q = (uint8_t *)a;
    uint32_t i;
    for (i = 0; i < sizeof *a; i++)
        q[i] = 0;
    a->p = p;
    a->now = now;
    int v;
    xc_syn_init(&a->syn);
    xc_init(&a->x, a_emit, a);
    xc_seed(&a->x, now * 2654435761u + 0x9E3779B9u);
    for (i = 0; i < XC_NPRESETS; i++)
        xc_steps_default(a->pre[i].seq);
    if (pre && pre_n == XC_STORE_SIZE) {
        xc_store_unpack(&a->x, a->pre, pre, pre_n);   /* (a bad one: no slots, an empty sequence) */
    } else if (pre && pre_n == XC_PRESET_V3 * XC_NPRESETS) {   /* 0.2 .. 0.3's slots: everything, no sequence */
        const uint8_t *s = pre;
        for (i = 0; i < XC_NPRESETS; i++) {
            uint32_t j;
            for (j = 0; j < XC_PRESET_V3; j++)
                ((uint8_t *)&a->pre[i])[j] = s[XC_PRESET_V3 * i + j];
            if (a->pre[i].used != 1u)
                a->pre[i].used = 0;    /* (a slot only loads after xc_preset_load checks it) */
        }
        a->pre_dirty = 1;              /* (saved again, packed) */
    }
    v = saved ? xc_load(&a->x, saved, saved_n) : -1;
    if (v == 1) {                      /* 0.1's settings: its state becomes preset 1 */
        a->x.s.preset = 0;
        xc_preset_take(&a->x, &a->pre[0]);
        a->pre_dirty = 1;
    }
    a->seen_changed = a->saved_changed = a->x.changed;
    a->saved_changed -= v > 0;         /* an older version's settings: saved again (the autosave) */
    a->seen_seq = a->saved_seq = a->x.seq_changed;
    a->saved_seq -= a->pre_dirty;
    a->seen_last = -1;
    a->seen_pos = -1;
    a->step_first = a->seq_param = a->end_key = -1;
    xc_syn_sound(&a->syn, a->x.s.sound);
    a->dirty = 15u;                    /* (Bluetooth: the platform starts it from x.s.bt, behind its boot guard) */
}

static void steps_let_go(xc_app_t *a)          /* (the SEQUENCER page left: the steps held count as let go) */
{
    uint32_t s;
    for (s = 0; s < XC_NSTEPS; s++)
        if (a->steps_held >> s & 1u)
            xc_step_audition(&a->x, s, 0, a->now);
    a->steps_held = a->steps_edited = a->mod_keys = 0;
    a->step_first = a->seq_param = a->end_key = -1;
}

static void app_release(xc_app_t *a)
{
    steps_let_go(a);
    xc_seq_stop(&a->x);
    a->x.seq_armed = 0;
    xc_panic(&a->x);
    a->x.held = 0;
    a->x.mods_held = 0;
}

/* SEQUENCER (0.4.2): the 16 white keys are the steps (F3 = 1 .. G5 = 16), the 11 black keys always modifiers (of the
 * steps held; none held: nothing). Nothing plays live on this page. A tap toggles a step. With a step held:
 *   another step pressed is its END: the length of every step held = end - start + 1, wrapping round the loop;
 *   pressed again within XC_DTAP_MS: INF. (Steps pressed together, within XC_TOGETHER_MS, are held together and
 *   edited together instead.) An end step's own press never toggles it.
 * 1: the key was taken (always, but a release of a key held before this page: that one plays its note-off) */
#define XC_DTAP_MS 400u
#define XC_TOGETHER_MS 60u
static int seq_key(xc_app_t *a, uint32_t k, int down)
{
    xc_t *x = &a->x;
    int w = xc_white_index(k);
    uint32_t s;
    if (!down) {
        if (x->held >> k & 1u)
            return 0;                  /* (pressed before the page: its note ends as usual) */
        if (w >= 0 && (a->steps_held >> w & 1u)) {
            uint32_t bit = 1u << w;
            if (!(a->steps_edited & bit))
                xc_step_toggle(x, (uint32_t)w);   /* a tap */
            a->steps_held &= ~bit;
            a->steps_edited &= ~bit;
            xc_step_audition(x, (uint32_t)w, 0, a->now);
            if (a->step_first == w)
                a->step_first = (int8_t)(a->steps_held ? __builtin_ctz(a->steps_held) : -1);
            if (!a->steps_held)
                a->seq_param = -1;
        }
        return 1;                      /* (black keys, end steps: nothing on release) */
    }
    if (w < 0) {                       /* a black key: a modifier of the steps held */
        if (a->steps_held) {
            for (s = 0; s < XC_NSTEPS; s++)
                if (a->steps_held >> s & 1u)
                    xc_step_mod(x, s, xc_mod_of(k));
            a->steps_edited |= a->steps_held;
            a->seq_param = 0;          /* (the chord's name, big) */
        }
        return 1;
    }
    if (!a->steps_held || (a->now - a->step_ms < XC_TOGETHER_MS && !a->steps_edited)) {
        if (!a->steps_held) {
            a->step_first = (int8_t)w;
            a->seq_param = -1;
            a->end_key = -1;
        }
        a->steps_held |= 1u << w;
        a->step_ms = a->now;
        xc_step_audition(x, (uint32_t)w, 1, a->now);   /* (stopped: it sounds while held) */
        return 1;
    }
    /* an end step: the length of the steps held, up to it (round the loop); again at once: INF */
    {
        int inf = a->end_key == w && a->now - a->end_ms < XC_DTAP_MS;
        for (s = 0; s < XC_NSTEPS; s++)
            if (a->steps_held >> s & 1u)
                xc_step_set_len(x, s, inf ? XC_LEN_INF : ((uint32_t)w + XC_NSTEPS - s) % XC_NSTEPS + 1u);
        a->end_key = inf ? -1 : (int8_t)w;
        a->end_ms = a->now;
        a->steps_edited |= a->steps_held;
        a->seq_param = 1;
    }
    return 1;
}

/* the step the SEQUENCER page names: the first held, else the one playing */
static int seq_shown(const xc_app_t *a)
{
    if (a->steps_held)
        return a->step_first >= 0 ? a->step_first : (int)__builtin_ctz(a->steps_held);
    return a->x.seq_run && a->x.seq_pos >= 0 && a->x.seq[a->x.seq_pos].on ? a->x.seq_pos : -1;
}

/* the steps the shown held step's length covers (bit s; INF: all), 0: none held */
static uint32_t seq_span(const xc_app_t *a)
{
    int s = a->steps_held ? seq_shown(a) : -1;
    uint32_t len, i, m = 0;
    if (s < 0)
        return 0;
    len = a->x.seq[s].len >= XC_LEN_INF ? XC_NSTEPS : a->x.seq[s].len;
    for (i = 0; i < len; i++)
        m |= 1u << (((uint32_t)s + i) % XC_NSTEPS);
    return m;
}

/* a key: it plays as always (EDIT too: a key pressed there is selected and sounds while held, so you hear
 * the chord you edit; its release ends it as usual) */
static void app_key(xc_app_t *a, uint32_t k, int down, uint32_t vel)
{
    if (k >= XC_NKEYS)
        return;
    if (a->page == XP_SEQ && seq_key(a, k, down)) {
        a->dirty |= 6u;
        return;
    }
    if (down && a->page == XP_EDIT && xc_playable(&a->x, k)) {
        xc_select(&a->x, k);
        a->dirty |= 15u;
    }
    xc_key(&a->x, k, down, vel, a->now);
    a->dirty |= 6u;
}

static uint32_t put_preset(char *b, uint32_t i, uint32_t max, uint32_t slot)   /* "PRESET 3" */
{
    return put_int(b, put(b, i, max, "PRESET "), max, (int)slot + 1, 0);
}

/* SAVE: the state into the current preset slot (the only slot written), then the slots and the settings */
static void save_now(xc_app_t *a)
{
    char b[40];
    uint32_t slot = a->x.s.preset;
    int ok = 1;
    xc_preset_take(&a->x, &a->pre[slot]);
    if (a->p->save_presets) {
        uint32_t sq = a->x.seq_changed;
        xc_store_pack(&a->x, a->pre, a->store);
        ok = a->p->save_presets(a->store, sizeof a->store) == 0;
        a->pre_dirty = (uint8_t)!ok;
        if (ok)
            a->saved_seq = sq;
    }
    if (ok && a->p->save && a->p->save(&a->x.s, sizeof a->x.s) == 0)
        a->saved_changed = a->x.changed;
    else
        ok = 0;
    if (ok)
        put_preset(b, put(b, 0, sizeof b, "SAVED: "), sizeof b, slot);
    else
        put(b, 0, sizeof b, "SAVE FAILED");
    toast(a, b);
}

/* SELECT: preset slot `slot`; a saved one replaces the state (every note off first), an empty one keeps it
 * (SAVE puts it there) */
static void preset_pick(xc_app_t *a, uint32_t slot)
{
    char b[40];
    uint32_t i;
    if (slot == a->x.s.preset)
        return;
    a->x.s.preset = (uint8_t)slot;
    a->x.changed++;
    i = put(b, put_preset(b, 0, sizeof b, slot), sizeof b, ": ");
    if (xc_preset_load(&a->x, &a->pre[slot]) == 0) {
        i = put(b, i, sizeof b, XC_NOTE[a->x.s.root]);
        i = put(b, i, sizeof b, " ");
        put(b, i, sizeof b, xc_scale_name(a->x.s.scale));
    } else {
        put(b, i, sizeof b, "EMPTY");
    }
    toast(a, b);
}

static int a_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void app_button(xc_app_t *a, uint32_t b, int down)
{
    xc_t *x = &a->x;
    if (b == XB_HOME) {                /* a tap, on its release: PERFORMANCE, there the other CC bank */
        if (down) {
            a->home_ms = a->now;
        } else if (a->now - a->home_ms < XC_HOME_TAP_MS) {
            if (a->page == XP_PERF) {
                x->s.ccbank ^= 1u;
                x->changed++;
            }
            if (a->page == XP_SEQ)
                steps_let_go(a);
            a->page = XP_PERF;
            a->dirty |= 15u;
        }
        return;
    }
    if (!down)
        return;
    if (a->page == XP_SEQ && (b == XB_SEL || b == XB_ENV || b == XB_FX || b == XB_SEQ))
        steps_let_go(a);               /* (the page changes) */
    switch (b) {
    case XB_SEL:                       /* EDIT on / off */
        a->page = a->page == XP_EDIT ? XP_PERF : XP_EDIT;
        break;
    case XB_ENV:                       /* CC EDIT bank A, again B, again A */
        a->ccedit = a->page == XP_CC ? (uint8_t)!a->ccedit : 0u;
        a->page = XP_CC;
        break;
    case XB_ARP:                       /* SCALE -> WHITE -> NOTES -> SCALE */
        xc_set_mode(x, (x->s.mode + 1u) % XC_NMODES);
        toast(a, x->s.mode == XC_MODE_SCALE ? "SCALE MODE" : x->s.mode == XC_MODE_WHITE ? "WHITE KEY MODE"
                                                                                       : "NOTES MODE");
        break;
    case XB_LFO:                       /* HOLD (0.4; PLAY before) */
        xc_set_hold(x, !x->s.hold);
        toast(a, x->s.hold ? "HOLD ON" : "HOLD OFF");
        break;
    case XB_PLAY:                      /* the sequencer */
        xc_seq_play(x, a->now);
        if (x->s.sync == XC_SYNC_EXT)
            toast(a, x->seq_armed ? "SEQ: EXT ARMED" : "SEQ: EXT OFF");
        else
            toast(a, x->seq_run ? "SEQ: PLAY" : "SEQ: STOP");
        break;
    case XB_SEQ:                       /* SEQUENCER on / off */
        a->page = a->page == XP_SEQ ? XP_PERF : XP_SEQ;
        break;
    case XB_EDIT:                      /* the MIDI channel down / up, 1..16 (no wrap; notes end on the old one) */
    case XB_GLO: {
        char t[8];
        xc_set_chan(x, (uint32_t)a_clamp((int)x->s.chan + (b == XB_GLO ? 1 : -1), 0, 15));
        put_int(t, put(t, 0, sizeof t, "CH "), sizeof t, x->s.chan + 1, 0);
        toast(a, t);
        a->toast_big = 1;
        break;
    }
    case XB_REC:
        xc_panic(x);
        toast(a, "ALL NOTES OFF");
        break;
    case XB_OCT_DOWN:
        xc_set_goct(x, x->s.goct - 1);
        break;
    case XB_OCT_UP:
        xc_set_goct(x, x->s.goct + 1);
        break;
    case XB_FX:                        /* SETUP -> VELOCITY -> SOUND -> SEQ SETUP (0.4.2) -> (BLUETOOTH) ->
                                        * PERFORMANCE (0.4; SEQ before) */
        a->page = a->page == XP_SETUP ? XP_VELO : a->page == XP_VELO ? XP_SOUND : a->page == XP_SOUND ? XP_SEQSET
                  : a->page == XP_SEQSET && a->p->bt_mode ? XP_BT
                  : a->page == XP_SEQSET || a->page == XP_BT ? XP_PERF : XP_SETUP;
        break;
    case XB_SAVE:
        save_now(a);
        break;
    default:
        return;
    }
    a->dirty |= 15u;
}


static void app_enc(xc_app_t *a, uint32_t e, int32_t c)
{
    xc_t *x = &a->x;
    if (!c)
        return;
    if (e == XK_ALGORITHM) {
        xc_set_root(x, (uint32_t)((x->s.root + 120 + c) % 12));
    } else if (e == XK_PRESETS) {
        int n = (int)xc_nscales();
        xc_set_scale(x, (uint32_t)(((int)x->s.scale + c % n + n) % n));
    } else if (e == XK_SELECT) {       /* the preset slot (0.2; the key to edit: SEL + key) */
        int n = XC_NPRESETS;
        preset_pick(a, (uint32_t)(((int)x->s.preset + c % n + n) % n));
    } else if (e >= XK_K1 && e <= XK_K4) {
        uint32_t knob = e - XK_K1;
        if (a->page == XP_EDIT) {
            static const uint8_t F[4] = {XE_CPLX, XE_INV, XE_OCT, XE_SUS};
            xc_edit(x, F[knob], c);    /* (a sounding chord takes its new shape at the next press) */
        } else if (a->page == XP_PERF) {   /* the bank's CC, sent */
            uint8_t *val = x->s.ccbank ? &x->s.ccb[knob] : &x->s.cc[knob];
            int v = a_clamp((int)*val + c * ((c > 1 || c < -1) ? 2 : 1), 0, 127);
            if (v != *val) {
                *val = (uint8_t)v;
                x->changed++;
                if (a->p->midi)
                    a->p->midi(0xB0u | x->s.chan, x->s.ccnum[4u * x->s.ccbank + knob], (uint32_t)v);
            }
        } else if (a->page == XP_CC) {     /* the CC number a knob sends (nothing sent here) */
            uint8_t *n = &x->s.ccnum[4u * a->ccedit + knob];
            int v = a_clamp((int)*n + c, 0, 127);
            if (v != *n) {
                *n = (uint8_t)v;
                x->changed++;
            }
        } else if (a->page == XP_VELO) {
            int f = (c > 1 || c < -1) ? 4 : 1;
            if (knob == 0)
                xc_set_vmode(x, (uint32_t)a_clamp((int)x->s.vmode + (c > 0 ? 1 : -1), 0, XC_NVEL - 1));
            else if (knob == 1)
                xc_set_vel(x, (uint32_t)a_clamp((int)x->s.vel + c * f, 1, 127));
            else if (knob == 2) {      /* min: pushes max up with it */
                int lo = a_clamp((int)x->s.vlo + c * f, 1, 127);
                xc_set_vrange(x, (uint32_t)lo, (uint32_t)(lo > x->s.vhi ? lo : x->s.vhi));
            } else {                   /* max: pushes min down with it */
                int hi = a_clamp((int)x->s.vhi + c * f, 1, 127);
                xc_set_vrange(x, (uint32_t)(hi < x->s.vlo ? hi : x->s.vlo), (uint32_t)hi);
            }
        } else if (a->page == XP_SETUP) {
            if (knob == 0)
                xc_set_chan(x, (uint32_t)a_clamp((int)x->s.chan + c, 0, 15));
            else if (knob == 1)
                xc_set_light(x, (uint32_t)a_clamp((int)x->s.light + (c > 0 ? 1 : -1), 1, XC_LIGHT_MAX));
            else if (knob == 2) {      /* the strum, up to the right of 0 ms, down to the left */
                int v = a_clamp((x->s.strum_dir == XC_DOWN ? -(int)x->s.strum : (int)x->s.strum) + 2 * c, -60, 60);
                xc_set_strum(x, (uint32_t)(v < 0 ? -v : v), v < 0 ? XC_DOWN : v > 0 ? XC_UP : x->s.strum_dir);
            } else if ((c > 0) != (x->s.scheme == 1u)) {   /* the screen: HIGH (contrast) / SOFT */
                x->s.scheme = (uint8_t)(c > 0);
                x->changed++;
                a->dirty |= 15u;
            }
        } else if (a->page == XP_SEQ) {    /* the steps held: K1 item, K2 length, K3 velocity, K4 CC value */
            int f = knob >= 2u && (c > 1 || c < -1) ? 4 : 1;
            uint32_t s;
            for (s = 0; s < XC_NSTEPS; s++)
                if (a->steps_held >> s & 1u)
                    xc_step_edit(x, s, knob, c * f);
            if (a->steps_held) {
                a->steps_edited |= a->steps_held;
                a->seq_param = (int8_t)knob;   /* (that value, big, until let go or another knob) */
            }
        } else if (a->page == XP_SEQSET) {   /* K1 AUDITION on / off */
            if (knob == 0)
                xc_set_audition(x, c > 0);
        } else if (a->page == XP_SOUND) {  /* the sound, sync, bpm, the steps' CC number */
            if (knob == 0) {
                int v = a_clamp((int)x->s.sound + (c > 0 ? 1 : -1), 0, XC_NSND - 1);
                if (v != x->s.sound) {
                    x->s.sound = (uint8_t)v;
                    x->changed++;
                    xc_syn_sound(&a->syn, (uint32_t)v);
                }
            } else if (knob == 1) {
                xc_set_sync(x, c > 0 ? XC_SYNC_EXT : XC_SYNC_INT);
            } else if (knob == 2) {
                xc_set_bpm(x, (uint32_t)a_clamp((int)x->s.bpm + c * ((c > 1 || c < -1) ? 4 : 1), 40, 240));
            } else {
                xc_set_seqcc(x, (uint32_t)a_clamp((int)x->s.seqcc + c, 0, 127));
            }
        } else if (a->page == XP_BT && knob == 0 && a->p->bt_mode) {
            int m = a_clamp((int)x->s.bt + c, 0, 2);
            if (m != x->s.bt) {
                x->s.bt = (uint8_t)m;
                x->changed++;
                a->p->bt_mode((uint32_t)m);
            }
        }
    }
    a->dirty |= 15u;
}

static void app_midi_in(xc_app_t *a, uint32_t st, uint32_t d1, uint32_t d2)
{
    (void)d1;
    (void)d2;
    if (st >= 0xF8u)
        xc_clock(&a->x, st, a->now);   /* (EXT sync; the notes and CCs in: not used) */
}

/* 0.4.1: a platform whose timer ISR runs the sequencer (isr_poll) must not let it run in the middle of a main loop
 * call that changes the voices: the main loop's entry points mark themselves busy, and the ISR then leaves its
 * work to its next call (1 ms later). One core, the ISR never preempted by the main loop: no atomics needed */
#define APP_BARRIER() __asm__ volatile("" ::: "memory")
#define APP_LOCK(a) do { (a)->busy = 1; APP_BARRIER(); } while (0)
#define APP_UNLOCK(a) do { APP_BARRIER(); (a)->busy = 0; } while (0)
void xc_app_release(xc_app_t *a) { APP_LOCK(a); app_release(a); APP_UNLOCK(a); }
void xc_app_key(xc_app_t *a, uint32_t k, int down, uint32_t vel) { APP_LOCK(a); app_key(a, k, down, vel); APP_UNLOCK(a); }
void xc_app_button(xc_app_t *a, uint32_t b, int down) { APP_LOCK(a); app_button(a, b, down); APP_UNLOCK(a); }
void xc_app_enc(xc_app_t *a, uint32_t e, int32_t c) { APP_LOCK(a); app_enc(a, e, c); APP_UNLOCK(a); }
void xc_app_midi_in(xc_app_t *a, uint32_t st, uint32_t d1, uint32_t d2)
{
    APP_LOCK(a);
    app_midi_in(a, st, d1, d2);
    APP_UNLOCK(a);
}

void xc_app_isr(xc_app_t *a, uint32_t now)
{
    if (!a->busy)
        xc_poll(&a->x, now);           /* the sequencer and the strum, on time */
}

int xc_app_isr_clock(xc_app_t *a, uint32_t st, uint32_t now)
{
    if (a->busy)
        return 0;
    if (st >= 0xF8u)
        xc_clock(&a->x, st, now);
    return 1;
}

static void leds(xc_app_t *a)
{
    uint8_t k[XC_NKEYS], b[XB_N];
    uint32_t i, diff = !a->led_valid;
    const xc_t *x = &a->x;
    int sel = xc_selected_key(x);
    for (i = 0; i < XC_NKEYS; i++) {
        static const uint8_t L[4] = {XL_OFF, XL_GLOW, XL_SCALE, XL_LIT};   /* XC_LED_* -> XL_* */
        k[i] = L[xc_led(x, i) & 3u];
        if (a->page == XP_EDIT && sel == (int)i)
            k[i] = XL_LIT;
    }
    if (a->page == XP_SEQ) {           /* the steps on the white keys (0.4.3): off dark, on the in-scale level,
                                        * playing / held / the held step's length lit; the black keys: the held
                                        * step's modifiers, dim (as WHITE mode) */
        uint32_t span = seq_span(a) | a->steps_held;
        int f = seq_shown(a);
        for (i = 0; i < XC_NKEYS; i++) {
            int w = xc_white_index(i);
            if (w < 0)
                k[i] = a->steps_held && f >= 0 && xc_mod_lit(&x->seq[f].ks, xc_mod_of(i)) ? XL_GLOW : XL_OFF;
            else
                k[i] = (span >> w & 1u) || (x->seq_run && x->seq_pos == w) ? XL_LIT
                       : x->seq[w].on ? XL_SCALE : XL_OFF;
        }
    }
    for (i = 0; i < XB_N; i++)
        b[i] = XL_OFF;
    b[XB_SEL] = a->page == XP_EDIT ? XL_LIT : XL_GLOW;
    b[XB_ARP] = x->s.mode != XC_MODE_SCALE ? XL_LIT : XL_GLOW;
    b[XB_LFO] = x->s.hold ? XL_LIT : XL_GLOW;
    b[XB_PLAY] = x->seq_run ? XL_LIT : x->seq_armed ? XL_SCALE : XL_GLOW;   /* (EXT armed, waiting: dimmer) */
    b[XB_SEQ] = a->page == XP_SEQ ? XL_LIT : XL_GLOW;
    b[XB_FX] = a->page == XP_SETUP || a->page == XP_VELO || a->page == XP_SOUND || a->page == XP_SEQSET ||
               a->page == XP_BT ? XL_LIT
                                                                                                  : XL_GLOW;
    b[XB_ENV] = a->page == XP_CC ? XL_LIT : XL_GLOW;
    b[XB_OCT_DOWN] = x->s.goct < 0 ? XL_LIT : XL_GLOW;
    b[XB_OCT_UP] = x->s.goct > 0 ? XL_LIT : XL_GLOW;
    b[XB_HOME] = a->page == XP_PERF && x->s.ccbank ? XL_LIT : XL_GLOW;   /* (lit: bank B) */
    b[XB_SAVE] = b[XB_REC] = b[XB_EDIT] = b[XB_GLO] = XL_GLOW;
    diff |= a->led_light != x->s.light;
    for (i = 0; i < XC_NKEYS; i++)
        diff |= k[i] != a->led_k[i];
    for (i = 0; i < XB_N; i++)
        diff |= b[i] != a->led_b[i];
    if (!diff)
        return;
    for (i = 0; i < XC_NKEYS; i++)
        a->led_k[i] = k[i];
    for (i = 0; i < XB_N; i++)
        a->led_b[i] = b[i];
    a->led_light = x->s.light;
    a->led_valid = 1;
    if (a->p->leds)
        a->p->leds(k, b, x->s.light);
}

void xc_app_tick(xc_app_t *a, uint32_t now)
{
    xc_t *x = &a->x;
    a->now = now;
    if (!a->p->isr_poll) {             /* (else the platform's timer ISR polls: xc_app_isr) */
        APP_LOCK(a);
        xc_poll(x, now);
        APP_UNLOCK(a);
    }
    if (x->changed != a->seen_changed) {
        a->seen_changed = x->changed;
        a->change_ms = now;
        a->dirty |= 15u;
    }
    if (x->sounding != a->seen_sounding || x->armed != a->seen_armed || x->last != a->seen_last) {
        a->seen_sounding = x->sounding;
        a->seen_armed = x->armed;
        a->seen_last = x->last;
        a->dirty |= 6u;
    }
    if (x->seq_changed != a->seen_seq || x->seq_pos != a->seen_pos || x->seq_run != a->seen_run) {
        if (x->seq_changed != a->seen_seq)
            a->change_ms = now;
        a->seen_seq = x->seq_changed;
        a->seen_pos = x->seq_pos;
        a->seen_run = x->seq_run;
        a->dirty |= a->page == XP_SEQ ? 14u : 0u;
    }
    if ((x->changed != a->saved_changed || x->seq_changed != a->saved_seq || a->pre_dirty) &&
        now - a->change_ms >= SAVE_AFTER_MS && !xc_any_sounding(x) && !x->held && !x->seq_run && a->p->save) {
        /* the settings and the state played (not a preset slot: SAVE does that); the sequence with the slots;
         * never while the sequencer runs (a flash write stalls the loop) */
        if ((a->pre_dirty || x->seq_changed != a->saved_seq) && a->p->save_presets) {
            uint32_t sq = x->seq_changed;
            xc_store_pack(x, a->pre, a->store);
            if (a->p->save_presets(a->store, sizeof a->store) == 0) {
                a->pre_dirty = 0;      /* (0.1's state moved into slot 1; 0.3's slots packed) */
                a->saved_seq = sq;
            }
        }
        if (x->changed == a->saved_changed || a->p->save(&x->s, sizeof x->s) == 0)
            a->saved_changed = x->changed;
        else
            a->change_ms = now;        /* (again later) */
        if (a->pre_dirty || x->seq_changed != a->saved_seq)
            a->change_ms = now;
    }
    {
        uint8_t same = (uint8_t)(a->pre[x->s.preset].used && xc_preset_same(x, &a->pre[x->s.preset]));
        if (same != a->seen_same) {    /* (the "*" of a preset changed since it was saved) */
            a->seen_same = same;
            a->dirty |= 1u;
        }
    }
    if (a->page == XP_BT && now - a->drawn_ms >= 500u)
        a->dirty |= 8u;                /* (the radio's state changes by itself) */
    if (a->toast[0] && now - a->toast_ms >= TOAST_MS) {
        a->toast[0] = 0;
        a->dirty |= 2u;
    }
    leds(a);
}

/* ------------------------------------------------------------------ the screen --- */
static void text_c(const xc_plat_t *p, int32_t y, uint32_t big, const char *s, uint16_t c)
{
    p->cv_text((240 - p->text_w(big, s)) / 2, y, big, s, c);
}

static void band_top(xc_app_t *a)
{
    const xc_plat_t *p = a->p;
    const xc_t *x = &a->x;
    char b[40];
    uint32_t i;
    p->cv_begin(240, 56, C_BG);
    i = put_int(b, put(b, 0, sizeof b, "P"), sizeof b, x->s.preset + 1, 0);   /* the preset slot, "*": changed */
    i = put(b, i, sizeof b, a->pre[x->s.preset].used && !a->seen_same ? "* " : "  ");
    put(b, i, sizeof b, x->s.mode == XC_MODE_SCALE ? "SCALE" : x->s.mode == XC_MODE_WHITE ? "WHITE KEYS" : "NOTES");
    p->cv_text(8, 4, 0, b, C_LBL);
    i = 0;
    if (x->s.hold)
        i = put(b, i, sizeof b, "HOLD  ");
    i = put(b, i, sizeof b, "CH ");
    put_int(b, i, sizeof b, x->s.chan + 1, 0);
    p->cv_text(232 - p->text_w(0, b), 4, 0, b, x->s.hold ? C_ACC : C_LBL);
    i = put(b, 0, sizeof b, XC_NOTE[x->s.root]);
    i = put(b, i, sizeof b, " ");
    put(b, i, sizeof b, xc_scale_name(x->s.scale));
    p->cv_text(8, 26, 0, b, C_ACC);
    if (x->s.goct) {
        i = put(b, 0, sizeof b, "OCT ");
        put_int(b, i, sizeof b, x->s.goct, 1);
        p->cv_text(232 - p->text_w(0, b), 26, 0, b, C_TXT);
    }
    p->cv_rect(0, 52, 240, 1, C_RULE);
    p->cv_blit(0, 0);
}

/* the chord's name, big: a 5 x 7 pixel font drawn in blocks (fm1-dock's big font has no small letters, and a
 * chord name needs them: Dm9 is not DM9) */
static const struct { char c; uint8_t r[7]; } GLYPH[] = {
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}}, {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}}, {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}}, {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}}, {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}}, {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}}, {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}}, {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}}, {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}}, {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'a', {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x11, 0x0F}}, {'b', {0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x1E}},
    {'d', {0x01, 0x01, 0x0D, 0x13, 0x11, 0x11, 0x0F}}, {'g', {0x00, 0x0F, 0x11, 0x11, 0x0F, 0x01, 0x0E}},
    {'i', {0x04, 0x00, 0x0C, 0x04, 0x04, 0x04, 0x0E}}, {'j', {0x02, 0x00, 0x06, 0x02, 0x02, 0x12, 0x0C}},
    {'m', {0x00, 0x00, 0x1A, 0x15, 0x15, 0x11, 0x11}}, {'s', {0x00, 0x00, 0x0E, 0x10, 0x0E, 0x01, 0x1E}},
    {'u', {0x00, 0x00, 0x11, 0x11, 0x11, 0x13, 0x0D}}, {'#', {0x0A, 0x0A, 0x1F, 0x0A, 0x1F, 0x0A, 0x0A}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}}, {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}}, {'+', {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00}},
    {'/', {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x00}}, {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
    /* the scale degrees: I V i v, the degree sign (XC_DEG_DIM) */
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}}, {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'v', {0x00, 0x00, 0x11, 0x11, 0x11, 0x0A, 0x04}}, {'\xB0', {0x0C, 0x12, 0x12, 0x0C, 0x00, 0x00, 0x00}},
    /* SEQUENCER's values (0.4.2): LENGTH, VEL, CC, INF, OFF */
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}}, {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}}, {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}}, {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
};

char xc_app_big[40];                   /* the big text drawn last (the tests read it) */
static void big_name(const xc_plat_t *p, int32_t y, const char *s, uint16_t c)
{
    uint32_t n = 0, i, g;
    int32_t sc, x;
    put(xc_app_big, 0, sizeof xc_app_big, s);
    while (s[n])
        n++;
    sc = n * 30u <= 236u ? 5 : n * 24u <= 236u ? 4 : n * 18u <= 236u ? 3 : 2;
    x = (240 - (int32_t)n * 6 * sc + sc) / 2;
    for (i = 0; i < n; i++, x += 6 * sc) {
        for (g = 0; g < sizeof GLYPH / sizeof GLYPH[0] && GLYPH[g].c != s[i]; g++)
            ;
        if (g < sizeof GLYPH / sizeof GLYPH[0]) {
            uint32_t r;
            for (r = 0; r < 7u; r++) {
                int32_t b = 4, run;
                while (b >= 0) {   /* a row's runs of lit pixels, one rectangle each */
                    if (!(GLYPH[g].r[r] >> b & 1u)) {
                        b--;
                        continue;
                    }
                    for (run = 0; b >= 0 && (GLYPH[g].r[r] >> b & 1u); b--, run++)
                        ;
                    /* (bold: each run a third of a pixel wider, into the gap between the letters) */
                    p->cv_rect(x + (4 - b - run) * sc, y + (int32_t)r * sc, run * sc + (xc_pal->bold ? (sc + 1) / 3 : 0),
                               sc, c);
                }
            }
        }
    }
}

static void band_chord(xc_app_t *a)
{
    const xc_plat_t *p = a->p;
    const xc_t *x = &a->x;
    xc_chord_t c;
    char b[48];
    int k = a->page == XP_EDIT ? xc_selected_key(x) : x->last;
    p->cv_begin(240, 84, C_BG);
    if (a->toast[0] && a->toast_big) {                 /* "CH 5" (EDIT / GLO) */
        big_name(p, 6, a->toast, C_ACC);
    } else if ((a->page != XP_EDIT && xc_notes_chord(x, &c) == 0) ||
               (k >= 0 && xc_key_chord(x, (uint32_t)k, &c) == 0)) {
        /* (NOTES, 2+ keys pressed together: the chord they make, "Am/C (v)", 0.3) */
        int many = a->page != XP_EDIT && x->s.mode == XC_MODE_NOTES && (x->nkeys & (x->nkeys - 1u));
        const xc_keyset_t *ks = many ? 0 : xc_keyset((xc_t *)x, (uint32_t)k);
        uint32_t i, j = 0;
        uint16_t col = (many ? x->sounding & x->nkeys : x->sounding >> k & 1u) ? C_SND : C_TXT;
        big_name(p, 6, c.label, col);  /* "Dm7 (i)", NOTES "F (3)" */
        i = 0;
        if (ks && ks->inv) {
            i = put(b, i, sizeof b, "/");
            i = put_int(b, i, sizeof b, ks->inv, 0);
            i = put(b, i, sizeof b, "  ");
        }
        if (ks && ks->oct) {
            i = put(b, i, sizeof b, "OCT ");
            i = put_int(b, i, sizeof b, ks->oct, 1);
            i = put(b, i, sizeof b, "  ");
        }
        for (j = 0; j < c.n; j++) {
            i = put_note(b, i, sizeof b, c.note[j]);
            if (j + 1u < c.n)
                i = put(b, i, sizeof b, " ");
        }
        text_c(p, 45, 0, b, C_LBL);
    } else {
        big_name(p, 6, "-", C_DIMT);
        text_c(p, 45, 0, x->s.mode == XC_MODE_WHITE ? "PLAY A WHITE KEY" : "PLAY A LIT KEY", C_DIMT);
    }
    if (a->toast[0] && !a->toast_big) {
        text_c(p, 64, 0, a->toast, C_ACC);
    } else {
        xc_armed_text(x, b, sizeof b);
        if (b[0]) {
            text_c(p, 64, 0, b, C_SEL);
        } else if (a->page == XP_EDIT) {   /* "EDIT D4" */
            int s = xc_selected_key(x);
            uint32_t i = put(b, 0, sizeof b, "EDIT ");
            if (s >= 0)
                put_note(b, i, sizeof b, (uint32_t)(XC_KEY_BASE + s));
            else
                put(b, i, sizeof b, "- PRESS A KEY");
            text_c(p, 64, 0, b, C_SEL);
        } else if (a->page == XP_CC) {
            text_c(p, 64, 0, a->ccedit ? "CC EDIT  BANK B" : "CC EDIT  BANK A", C_SEL);
        }
    }
    p->cv_blit(0, 56);
}

static void band_keys(xc_app_t *a)
{
    static const int8_t BLACK_AFTER[XC_NKEYS] = {   /* black key k: right of white index n (-1: a white key) */
        -1, 0, -1, 1, -1, 2, -1, -1, 4, -1, 5, -1, -1, 7, -1, 8, -1, 9, -1, -1, 11, -1, 12, -1, -1, 14, -1};
    const xc_plat_t *p = a->p;
    const xc_t *x = &a->x;
    int sel = a->page == XP_EDIT ? xc_selected_key(x) : -1;
    uint32_t k;
    p->cv_begin(240, 56, C_BG);
    for (k = 0; k < XC_NKEYS; k++) {                /* white keys first, the black ones over them */
        int w = xc_white_index(k);
        uint32_t lv = a->led_valid ? a->led_k[k] : xc_led(x, k);
        uint16_t col;
        if (w < 0)
            continue;
        col = x->sounding >> k & 1u ? C_SND : xc_pal->wk[lv & 3u];
        p->cv_rect(w * 15, 0, 14, 48, col);
        if (sel == (int)k)
            p->cv_rect(w * 15 + 1, 50, 12, 5, C_SEL);
    }
    for (k = 0; k < XC_NKEYS; k++) {
        int w = BLACK_AFTER[k];
        uint32_t lv = a->led_valid ? a->led_k[k] : xc_led(x, k);
        uint16_t col;
        if (w < 0)
            continue;
        col = x->sounding >> k & 1u ? C_SND : xc_pal->bk[lv & 3u];
        p->cv_rect(w * 15 + 9, 0, 12, 31, C_BG);
        p->cv_rect(w * 15 + 10, 0, 10, 29, col);
        if (sel == (int)k)
            p->cv_rect(w * 15 + 10, 32, 10, 4, C_SEL);
    }
    p->cv_blit(0, 140);
}

static void cell(const xc_plat_t *p, int col, const char *lbl, const char *val, int hi)
{
    int32_t x0 = col * 60;
    p->cv_text(x0 + (60 - p->text_w(0, lbl)) / 2, 4, 0, lbl, C_DIMT);
    p->cv_text(x0 + (60 - p->text_w(0, val)) / 2, 22, 0, val, hi ? C_ACC : C_TXT);
}

static void band_bottom(xc_app_t *a)
{
    const xc_plat_t *p = a->p;
    const xc_t *x = &a->x;
    char b[16];
    p->cv_begin(240, 44, C_BG);
    p->cv_rect(0, 0, 240, 1, C_RULE);
    if (a->page == XP_EDIT) {
        int k = xc_selected_key(x);
        const xc_keyset_t *ks = k >= 0 ? xc_keyset((xc_t *)x, (uint32_t)k) : 0;
        if (ks) {
            cell(p, 0, "CHORD", XC_CPLX_NAME[ks->cplx], 0);
            put_int(b, 0, sizeof b, ks->inv, 0);
            cell(p, 1, "INV", b, ks->inv != 0);
            put_int(b, 0, sizeof b, ks->oct, 1);
            cell(p, 2, "OCT", b, ks->oct != 0);
            cell(p, 3, "SUS", XC_SUS_NAME[ks->sus], ks->sus != 0);
        } else if (x->s.mode == XC_MODE_NOTES) {
            text_c(p, 14, 0, "NOTES: NOTHING TO EDIT", C_DIMT);
        }
    } else if (a->page == XP_PERF) {   /* the bank's 4 CCs: number, value */
        uint32_t i, bk = x->s.ccbank;
        for (i = 0; i < 4u; i++) {
            char l[12];
            put_int(l, put(l, 0, sizeof l, i ? "CC " : bk ? "B CC " : "A CC "), sizeof l, x->s.ccnum[4u * bk + i], 0);
            put_int(b, 0, sizeof b, bk ? x->s.ccb[i] : x->s.cc[i], 0);
            cell(p, (int)i, l, b, 0);
        }
    } else if (a->page == XP_CC) {     /* CC EDIT: the numbers, big */
        uint32_t i;
        for (i = 0; i < 4u; i++) {
            put_int(b, 0, sizeof b, x->s.ccnum[4u * a->ccedit + i], 0);
            p->cv_text((int32_t)i * 60 + (60 - p->text_w(1, b)) / 2, 6, 1, b, C_ACC);
        }
    } else if (a->page == XP_VELO) {
        static const char *const VM[XC_NVEL] = {"KEYS", "FIXED", "RANDOM"};
        cell(p, 0, "VELO", VM[x->s.vmode % XC_NVEL], 0);
        put_int(b, 0, sizeof b, x->s.vel, 0);
        cell(p, 1, "FIXED", b, x->s.vmode == XC_VEL_FIXED);
        put_int(b, 0, sizeof b, x->s.vlo, 0);
        cell(p, 2, "MIN", b, x->s.vmode == XC_VEL_RANDOM);
        put_int(b, 0, sizeof b, x->s.vhi, 0);
        cell(p, 3, "MAX", b, x->s.vmode == XC_VEL_RANDOM);
    } else if (a->page == XP_SETUP) {
        put_int(b, 0, sizeof b, x->s.chan + 1, 0);
        cell(p, 0, "CHAN", b, 0);
        put_int(b, 0, sizeof b, x->s.light, 0);
        cell(p, 1, "LIGHT", b, 0);
        put(b, put_int(b, 0, sizeof b, x->s.strum, 0), sizeof b, " MS");
        if (x->s.strum)
            put(b, put_int(b, 0, sizeof b, x->s.strum, 0), sizeof b, x->s.strum_dir == XC_DOWN ? " DN" : " UP");
        else
            put(b, 0, sizeof b, "OFF");
        cell(p, 2, "STRUM", b, x->s.strum != 0);
        cell(p, 3, "SCREEN", x->s.scheme ? "SOFT" : "HIGH", 0);
    } else if (a->page == XP_SOUND) {
        static const char *const SN[XC_NSND] = {"OFF", "EPIANO", "DUBSTAB", "PAD"};
        cell(p, 0, "SOUND", SN[x->s.sound % XC_NSND], x->s.sound != 0);
        cell(p, 1, "SYNC", x->s.sync ? "EXT" : "INT", x->s.sync != 0);
        put_int(b, 0, sizeof b, x->s.bpm, 0);
        cell(p, 2, "BPM", b, x->s.sync == XC_SYNC_INT);
        put_int(b, 0, sizeof b, x->s.seqcc, 0);
        cell(p, 3, "SEQ CC", b, 0);
    } else if (a->page == XP_SEQSET) {
        cell(p, 0, "AUDITION", x->s.aud_off ? "OFF" : "ON", !x->s.aud_off);
        p->cv_text(70, 4, 0, "SEQ: HELD STEP + K1", C_DIMT);
        p->cv_text(70, 22, 0, "SOUNDS THE NEW CHORD", C_LBL);
    } else if (a->page == XP_BT) {
        static const char *const M[3] = {"OFF", "PERIPH", "CENTRAL"};
        cell(p, 0, "BT", M[x->s.bt % 3u], x->s.bt != 0);
        if (a->p->bt_state)
            p->cv_text(70, 22, 0, a->p->bt_state(), C_LBL);
        p->cv_text(70, 4, 0, "BLUETOOTH MIDI", C_DIMT);
    }
    p->cv_blit(0, 196);
}

/* SEQUENCER: the step named (held, else playing) big, its notes, then the clock and its state */
static void band_seq_head(xc_app_t *a)
{
    const xc_plat_t *p = a->p;
    const xc_t *x = &a->x;
    xc_chord_t c;
    char b[48];
    int s = seq_shown(a);
    uint32_t i, j;
    p->cv_begin(240, 88, C_BG);
    if (a->toast[0] && a->toast_big) {
        big_name(p, 6, a->toast, C_ACC);
    } else if (s >= 0 && xc_step_chord(x, (uint32_t)s, &c) == 0) {
        const xc_step_t *st = &x->seq[s];
        int prm = a->steps_held ? a->seq_param : -1;
        if (prm >= 1) {                /* 0.4.2: the value just changed, big: "LENGTH: 8", "VEL: 100", "CC 1: 64" */
            char v[24];
            if (prm == 1 && st->len >= XC_LEN_INF)
                put(v, 0, sizeof v, "LENGTH: INF");
            else if (prm == 1)
                put_int(v, put(v, 0, sizeof v, "LENGTH: "), sizeof v, st->len, 0);
            else if (prm == 2)
                put_int(v, put(v, 0, sizeof v, "VEL: "), sizeof v, st->vel, 0);
            else if (st->cc == XC_CC_OFF)
                put(v, 0, sizeof v, "CC: OFF");
            else
                put_int(v, put(v, put_int(v, put(v, 0, sizeof v, "CC "), sizeof v, x->s.seqcc, 0), sizeof v, ": "),
                        sizeof v, st->cc, 0);
            big_name(p, 6, v, C_ACC);
            i = put(b, put_int(b, put(b, 0, sizeof b, "STEP "), sizeof b, s + 1, 0), sizeof b, ": ");
            put(b, i, sizeof b, c.name);
        } else {
            big_name(p, 6, c.label, a->steps_held ? C_TXT : C_SND);   /* "Dm7 (ii)" */
            i = put(b, put_int(b, put(b, 0, sizeof b, "STEP "), sizeof b, s + 1, 0), sizeof b, ": ");
            for (j = 0; j < c.n; j++)
                i = put(b, put_note(b, i, sizeof b, c.note[j]), sizeof b, j + 1u < c.n ? " " : "");
        }
        text_c(p, 45, 0, b, C_LBL);
    } else {
        big_name(p, 6, "-", C_DIMT);
        text_c(p, 45, 0, "TAP A WHITE KEY: A STEP", C_DIMT);
    }
    if (a->toast[0] && !a->toast_big) {
        text_c(p, 66, 0, a->toast, C_ACC);
    } else {                           /* "INT 120 BPM  PLAYING", "EXT  ARMED" */
        if (x->s.sync == XC_SYNC_EXT)
            i = put(b, 0, sizeof b, "EXT  ");
        else
            i = put(b, put_int(b, put(b, 0, sizeof b, "INT "), sizeof b, x->s.bpm, 0), sizeof b, " BPM  ");
        put(b, i, sizeof b, x->seq_run ? "PLAYING" : x->seq_armed ? "ARMED" : "STOPPED");
        text_c(p, 66, 0, b, x->seq_run ? C_SND : C_SEL);
    }
    p->cv_blit(0, 56);
}

/* SEQUENCER: the 16 steps as columns, from the bottom up: the trigger (red, filled when on; an off step only its
 * outline, the beats' brighter), the length (yellow, wide: at least 5 px for one step; INF full with a white cap),
 * the velocity (green), the CC value (blue; none: nothing). An off step shows no bars. The playing column
 * shaded, the held ones framed. Drawn in pieces of `h` rows from row y0 of the 96 (draw_slices: two of 48) */
static const xc_plat_t *sq_p;
static int32_t sq_y0, sq_h;
static void sq_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)   /* clipped to the piece */
{
    int32_t y1 = y + h;
    y = y < sq_y0 ? sq_y0 : y;
    y1 = y1 > sq_y0 + sq_h ? sq_y0 + sq_h : y1;
    if (y1 > y)
        sq_p->cv_rect(x, y - sq_y0, w, y1 - y, c);
}

static void band_seq_cols(xc_app_t *a, int32_t y0, int32_t h)
{
    const xc_t *x = &a->x;
    const uint16_t *q = xc_pal->sq;
    uint32_t s, span = seq_span(a);
    sq_p = a->p;
    sq_y0 = y0;
    sq_h = h;
    a->p->cv_begin(240, h, C_BG);
    for (s = 0; s < XC_NSTEPS; s++) {
        const xc_step_t *st = &x->seq[s];
        int32_t x0 = (int32_t)s * 15, b;
        if (x->seq_run && x->seq_pos == (int)s)
            sq_rect(x0, 0, 15, 96, q[4]);
        if (span >> s & 1u)            /* 0.4.2: the held step's length, a yellow strip on top */
            sq_rect(x0, 0, 15, 4, q[1]);
        if (a->steps_held >> s & 1u) {
            sq_rect(x0, 0, 15, 2, q[5]);
            sq_rect(x0, 94, 15, 2, q[5]);
            sq_rect(x0, 0, 2, 96, q[5]);
            sq_rect(x0 + 13, 0, 2, 96, q[5]);
        }
        if (!st->on) {                 /* the trigger's outline, y 82..92; nothing else */
            uint16_t o = s % 4u ? q[6] : q[7];
            sq_rect(x0 + 2, 82, 11, 1, o);
            sq_rect(x0 + 2, 92, 11, 1, o);
            sq_rect(x0 + 2, 82, 1, 11, o);
            sq_rect(x0 + 12, 82, 1, 11, o);
            continue;
        }
        sq_rect(x0 + 2, 82, 11, 11, q[0]);
        /* the length: 11 wide, rows 56..77 (4 + 18 x len / 16 high: 1 step 5 px, 16 the 22) */
        b = st->len >= XC_LEN_INF ? 22 : 4 + (int32_t)st->len * 18 / 16;
        sq_rect(x0 + 2, 78 - b, 11, b, q[1]);
        if (st->len >= XC_LEN_INF)
            sq_rect(x0 + 2, 56, 11, 3, q[5]);           /* INF's cap */
        /* the velocity: 7 wide, rows 31..51; the CC rows 6..26 */
        b = (int32_t)st->vel * 20 / 127;
        sq_rect(x0 + 4, 52 - (b < 2 ? 2 : b), 7, b < 2 ? 2 : b, q[2]);
        if (st->cc != XC_CC_OFF) {
            b = (int32_t)st->cc * 20 / 127;
            sq_rect(x0 + 4, 27 - (b < 2 ? 2 : b), 7, b < 2 ? 2 : b, q[3]);
        }
    }
    a->p->cv_blit(0, 144 + y0);
}

/* the screen: what changed. draw_slices: a frame's bands one a call (the SEQUENCER's columns in two halves) */
void xc_app_draw(xc_app_t *a, int full)
{
    uint32_t piece;
    if (full) {
        a->dirty = 15u;
        a->drawing = 0;
    }
    if (!a->drawing) {
        if (!a->dirty || (!full && a->now - a->drawn_ms < FRAME_MS))
            return;
        a->drawn_ms = a->now;
        a->drawing = a->dirty | (a->page == XP_SEQ && (a->dirty & 12u) ? 12u : 0u) | (uint32_t)a->page << 8;
        a->dirty = 0;
    }
    if ((a->drawing >> 8) != a->page) {  /* (the page changed in the middle: that frame again, whole) */
        a->drawing = 15u | (uint32_t)a->page << 8;
    }
    xc_pal = &XC_PAL[a->x.s.scheme == 1u];
    do {
        for (piece = 0; piece < 4u && !(a->drawing >> piece & 1u); piece++)
            ;
        if (piece == 4u)
            break;
        a->drawing &= ~(1u << piece);
        if (piece == 0u)
            band_top(a);
        else if (a->page == XP_SEQ)
            piece == 1u ? band_seq_head(a) : band_seq_cols(a, piece == 2u ? 0 : 48, 48);
        else
            piece == 1u ? band_chord(a) : piece == 2u ? band_keys(a) : band_bottom(a);
    } while (full || !a->p->draw_slices);
    if (!(a->drawing & 15u))
        a->drawing = 0;
}
