/* SPDX-License-Identifier: GPL-3.0-only */
/* FXBOX: ORRERY's effects box (md/instruments/electronic_fx.c, from orrery-fm1 unchanged) as a module, played as
 * ORRERY's PARTS page plays it (orrery-fm1 module/orrery.c fx_key, the runs): thirteen electronic sounds, the
 * gestures made of them, and a wind, in stereo. From F3 (the FM-1's lowest key at OCT 0), three octaves:
 *   - the white keys: gestures, through the minor pentatonic two octaves up from the key: RISE, FALL, ARC (up and
 *     back) and SPARKLE on glass pings, DROPS UP, DROPS DOWN, METAL FALL, BUBBLE RISE, then round again;
 *   - the first F#: a wind gust while held;
 *   - the other black keys: one hit each, at the key's pitch: DROP PING BUBBLE CHIRP METAL ZAP WHISTLE GULL TWITTER
 *     BLEEPS WHOOSH SURF THUNDER, round (the long ones at twice the strength, as ORRERY plays them by hand);
 *   - a gesture or a hit plays to its end, whatever the key does; a new gesture ends the one before;
 *   - the notes below F3 and from F6 play the sound ALGORITHM picks at their pitch, held while the key is.
 * SELECT the gestures' speed (-4 slow .. +4 fast), KNOB1..4 the ALGORITHM sound's decay, sweep and tone and the
 * wind's level, PRESETS the stereo spread.
 * CC (MIDI, a pack's tracker): 70 the sound, 72 decay, 73 sweep, 74 tone, 71 resonance, 1 mod depth, 12 the wind,
 * 13 its colour, 10 the spread, 14 the gestures' speed.
 * Everything reaches the instrument through one queue the render takes first, and the gestures step in the render,
 * to the sample: notes may come from the main loop (on its own) or the audio interrupt (in a pack,
 * modules/lib/pack.c), and a gesture plays on with its part out of sight (the tracker in front). The settings are the
 * module's record (the instrument's own 19 bytes and the speed). */
#include "hb_module.h"
#include "electronic_fx.h"

#define SET_MAGIC 0x32584246u                   /* "FBX2" */
static const hb_host_t *H;
static md_electronic_fx_state_t fx;
static struct { uint32_t magic; uint8_t b[MD_ELECTRONIC_FX_SETTINGS_BYTES]; int8_t speed; uint8_t wind; uint8_t spare; } set;
static uint32_t t_save, dirty, drawn = ~0u;
static const char *const NAME[MD_FX_RECIPES] = {"DROP", "PING", "BUBBLE", "CHIRP", "METAL", "ZAP", "WHISTLE",
    "GULL", "TWITTER", "BLEEPS", "WHOOSH", "SURF", "THUNDER"};
static const uint8_t OWN_KEY[MD_FX_RECIPES] = {72, 84, 55, 96, 88, 84, 84, 91, 96, 84, 60, 67, 60};   /* (each
                                                 * sound's own pitch: electronic_fx.c's kit) */
/* the hits' strengths in a sequence (orrery-fm1 band.c md_band_fx_velocity: a PING the quietest, the long tones
 * heard well under a droplet's peak, noise wanting all it can get) */
static const uint8_t SEQ_VEL[MD_FX_RECIPES] = {50, 127, 46, 66, 56, 50, 14, 24, 22, 18, 80, 127, 127};
enum { SH_UP, SH_DOWN, SH_ARC, SH_SPARKLE };
#define N_GEST 8u
static const struct { const char *name; uint8_t recipe, shape, step; } GEST[N_GEST] = {   /* (orrery.c FX_RUN) */
    {"RISE", MD_FX_PING, SH_UP, 55}, {"FALL", MD_FX_PING, SH_DOWN, 55}, {"ARC", MD_FX_PING, SH_ARC, 50},
    {"SPARKLE", MD_FX_PING, SH_SPARKLE, 75}, {"DROPS UP", MD_FX_DROP, SH_UP, 60}, {"DROPS DOWN", MD_FX_DROP, SH_DOWN, 60},
    {"METAL FALL", MD_FX_METAL, SH_DOWN, 85}, {"BUBBLE RISE", MD_FX_BUBBLE, SH_UP, 70}};
static const uint16_t PACE[9] = {400, 280, 200, 140, 100, 75, 55, 40, 30};   /* a step's percent, slow .. fast */
#define BASE 53u                                /* F3: the layout's first key */
#define SPAN 36u                                /* three octaves of it */
#define GUST 1u                                 /* (its first F#) */
#define RUN_MAX 24u
#define S (fx.settings)
#define C_ACC HB_RGB(120, 220, 200)
#define C_OFF HB_RGB(90, 90, 90)
#define C_WHITE 0xFFFFu

/* ---- the queues: everything for the instrument, taken by the render. Two, each with one writer: note() and cc()
 * (the main loop on its own, the audio interrupt in a pack) and ui() (the main loop) */
enum { Q_NOTE, Q_PARAM };
typedef struct { uint8_t kind, a; uint16_t id; int32_t v; } qe_t;
#define QN 64u
typedef struct { qe_t e[QN]; volatile uint32_t w, r; } ring_t;
static ring_t q_in, q_ui, *q_cur = &q_ui;       /* (q_cur: the caller's) */
static void q_put(uint32_t kind, uint32_t a, uint32_t id, int32_t v)
{
    ring_t *q = q_cur;
    uint32_t w = q->w;
    if (w - q->r >= QN) return;                 /* (full: dropped) */
    q->e[w % QN] = (qe_t){(uint8_t)kind, (uint8_t)a, (uint16_t)id, v};
    __asm__ volatile("" ::: "memory");
    q->w = w + 1u;
}

/* ---- the render's side */
static md_note_token_t tok[128], tok_next;
static struct { uint8_t notes[RUN_MAX], n, i, vel, recipe, shape; uint32_t wait, step; } run;   /* the gesture */
static volatile int8_t speed;                   /* (set.speed, for the render) */
static volatile uint8_t gust;
static volatile uint32_t shown = ~0u;           /* what was played last: a gesture (0x100 | g), a hit, the gust */
static uint32_t rng = 0x2545f491u;

static int ev(const md_event_t *e) { return MD_ELECTRONIC_FX.event(&fx, e); }
static void set_p(md_param_id_t id, int32_t v)
{
    md_event_t e = {MD_EVENT_PARAM, 0, 0, 0, MD_SOURCE_NONE, MD_TOKEN_NONE, {{0}}};
    e.data.param.id = id;
    e.data.param.value = v;
    ev(&e);
}
static md_note_token_t token(void) { if (!++tok_next) ++tok_next; return tok_next; }
static void hit(uint32_t recipe, uint32_t pitch, uint32_t vel)   /* a sound as it is made, at a pitch: a one-shot */
{
    md_event_t e = {MD_EVENT_NOTE_ON, 0, 0, 0, 0, 0, {{0}}};
    set_p(MD_FX_KIT, (int32_t)(recipe % MD_FX_RECIPES) + 1);
    e.token = token();
    e.data.note.key = (uint8_t)(pitch > 127u ? 127u : pitch);
    e.data.note.velocity = (uint8_t)(vel < 1u ? 1u : vel > 127u ? 127u : vel);
    ev(&e);
    set_p(MD_FX_KIT, 0);
}
static void gesture(uint32_t g, uint32_t key, uint32_t vel)   /* (orrery.c run_fill, run_shape: minor pentatonic on
                                                 * the key, two octaves up) */
{
    static const uint16_t PENTA = 1u << 0 | 1u << 3 | 1u << 5 | 1u << 7 | 1u << 10;
    uint8_t up[RUN_MAX];
    uint32_t n = 0, m, k;
    for (m = key; m <= key + 24u && m <= 127u && n < RUN_MAX; m++)
        if (PENTA >> ((m - key) % 12u) & 1u) up[n++] = (uint8_t)m;
    run.n = 0;
    for (k = 0; k < n; k++) {
        if (GEST[g].shape == SH_DOWN) run.notes[run.n++] = up[n - 1u - k];
        else if (GEST[g].shape != SH_SPARKLE) run.notes[run.n++] = up[k];
    }
    if (GEST[g].shape == SH_ARC)
        for (k = 1; k < n && run.n < RUN_MAX; k++) run.notes[run.n++] = up[n - 1u - k];
    if (GEST[g].shape == SH_SPARKLE && n)
        for (k = 0; k < (n > 6u ? 14u : n + 1u); k++) {
            uint32_t j;
            do { rng = rng * 1664525u + 1013904223u; j = (rng >> 16) % n; } while (k && up[j] == run.notes[k - 1u] && n > 1u);
            run.notes[run.n++] = up[j];
        }
    run.i = 0;
    run.wait = 0;
    run.vel = (uint8_t)vel;
    run.recipe = GEST[g].recipe;
    run.shape = GEST[g].shape;
    run.step = GEST[g].step;
}
static void run_step(void)                      /* the gesture's next hit, and the time to the one after */
{
    uint32_t v = run.vel;
    if (run.shape == SH_SPARKLE) { rng = rng * 1664525u + 1013904223u; v = v * (55u + (rng >> 24) % 46u) / 100u; }
    hit(run.recipe, run.notes[run.i], v);
    run.i++;
    run.wait = run.step * PACE[(speed + 4) % 9] * 441u / 1000u;   /* (ms x percent: samples) */
    if (run.i >= run.n) run.n = 0;
}
static void play(uint32_t key, uint32_t vel)    /* a note: the layout's key, else the ALGORITHM sound at its pitch */
{
    md_event_t e = {MD_EVENT_NOTE_ON, 0, 0, 0, 0, 0, {{0}}};
    uint32_t k = key - BASE, j, count = 0, black;
    static const uint16_t BLACK = 0x54au;       /* the pitch classes C# D# F# G# A# (bits from C) */
    if (key >= BASE && k < SPAN) {
        black = BLACK >> (key % 12u) & 1u;
        if (k == GUST) {                        /* the wind at full while held, then its own level again */
            gust = vel != 0;
            set_p(MD_FX_WIND, vel ? 100 : set.wind);
            if (vel) shown = 0x200u;
            return;
        }
        if (!vel) return;                       /* (the rest play to their end) */
        for (j = 0; j < k; j++) count += (BLACK >> ((BASE + j) % 12u) & 1u) == black;
        if (black) {
            uint32_t r = (count - 1u) % MD_FX_RECIPES;
            if (r > MD_FX_METAL) vel = vel * 2u * SEQ_VEL[r] / 100u;
            hit(r, key, vel);
            shown = r;
        } else {
            gesture(count % N_GEST, key, vel);
            shown = 0x100u | count % N_GEST;
        }
        return;
    }
    if (tok[key]) {                             /* (struck again without a let-go: that one ends first) */
        e.kind = MD_EVENT_NOTE_OFF;
        e.token = tok[key];
        ev(&e);
        tok[key] = 0;
    }
    if (!vel) return;
    e.kind = MD_EVENT_NOTE_ON;
    e.token = tok[key] = token();
    e.data.note.key = (uint8_t)key;
    e.data.note.velocity = (uint8_t)vel;
    if (ev(&e)) tok[key] = 0;
    shown = 0x300u;
}
static void panic(void)
{
    md_event_t e = {MD_EVENT_PANIC, MD_ALL_TRACKS, 0, 0, MD_SOURCE_NONE, MD_TOKEN_NONE, {{0}}};
    uint32_t k;
    ev(&e);
    for (k = 0; k < 128u; k++) tok[k] = 0;
    run.n = 0;
    if (gust) { gust = 0; set_p(MD_FX_WIND, set.wind); }
}
static void q_take(ring_t *q)
{
    uint32_t r = q->r;
    while (r != q->w) {
        const qe_t *e = &q->e[r % QN];
        if (e->kind == Q_NOTE) play(e->a, (uint32_t)e->v);
        else if (e->id == 0xFFFu) panic();
        else if (e->id != MD_FX_WIND || !gust) set_p(e->id, e->v);
        q->r = ++r;
    }
}
static void render(int32_t *out, uint32_t n)
{
    uint32_t k;
    q_take(&q_ui);
    q_take(&q_in);
    while (n) {                                 /* the gesture's hits, to the sample */
        if (run.n && !run.wait) run_step();
        k = run.n && run.wait < n ? run.wait : n;
        if (k) MD_ELECTRONIC_FX.render_add(&fx, out, k);
        if (run.n) run.wait -= k;
        out += 2u * k;
        n -= k;
    }
}

/* ---- the main loop's side (and a pack's interrupt, for notes and CCs) */
static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    ring_t *o = q_cur;
    (void)ch;
    q_cur = &q_in;
    q_put(Q_NOTE, key & 127u, 0, (int32_t)(vel > 127u ? 127u : vel));
    q_cur = o;
}
static void param(md_param_id_t id, int32_t v)  /* a setting (saved two seconds on) */
{
    q_put(Q_PARAM, 0, id, v);
    dirty = 1;
    t_save = H->ms();
}
static int32_t lim(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static int32_t decay_of(uint32_t v) { return 20 + (int32_t)(v * v * 3980u / 16129u); }   /* 0..127: 20 ms .. 4 s */
static uint32_t recipe_now;                     /* (the ALGORITHM sound as the main loop set it last) */
static int32_t decay_now, sweep_now, tone_now;
static void sound(uint32_t r)                   /* ALGORITHM / CC 70: a sound's factory settings (the wind and the
                                                 * spread kept) */
{
    int16_t m[6];
    r %= MD_FX_RECIPES;
    md_electronic_fx_macros(r, m);
    recipe_now = r;
    decay_now = m[0];
    sweep_now = m[1];
    tone_now = m[3];
    param(MD_FX_RECIPE, (int32_t)r);
    param(MD_FX_BASE_PITCH, OWN_KEY[r]);
    param(MD_FX_DECAY_MS, m[0]);
    param(MD_FX_SWEEP_SEMITONES, m[1]);
    param(MD_FX_SWEEP_MS, m[2]);
    param(MD_FX_TONE, m[3]);
    param(MD_FX_RESONANCE, m[4]);
    param(MD_FX_MOD_DEPTH, m[5]);
}
static void wind(int32_t v) { set.wind = (uint8_t)lim(v, 0, 100); param(MD_FX_WIND, set.wind); }
static void spread_to(int32_t v) { set.spare = (uint8_t)lim(v, 0, 100); param(MD_FX_SPREAD, set.spare); }
static void speed_to(int32_t v) { set.speed = (int8_t)lim(v, -4, 4); speed = set.speed; dirty = 1; t_save = H->ms(); }
static void cc_(uint32_t num, uint32_t val)
{
    switch (num) {
    case 70: sound(val * MD_FX_RECIPES / 128u); break;
    case 72: param(MD_FX_DECAY_MS, decay_now = decay_of(val)); break;
    case 73: param(MD_FX_SWEEP_SEMITONES, sweep_now = (int32_t)val * 96 / 127 - 48); break;
    case 74: param(MD_FX_TONE, tone_now = (int32_t)val * 100 / 127); break;
    case 71: param(MD_FX_RESONANCE, (int32_t)val * 90 / 127); break;
    case 1:  param(MD_FX_MOD_DEPTH, (int32_t)val * 100 / 127); break;
    case 12: wind((int32_t)val * 100 / 127); break;
    case 13: param(MD_FX_WIND_COLOUR, (int32_t)val * 100 / 127); break;
    case 10: spread_to((int32_t)val * 100 / 127); break;
    case 14: speed_to((int32_t)val * 9 / 128 - 4); break;
    case 120: case 123: q_put(Q_PARAM, 0, 0xFFFu, 0); break;   /* all sound / all notes off */
    default: break;
    }
}
static void cc(uint32_t ch, uint32_t num, uint32_t val)
{
    ring_t *o = q_cur;                          /* (an interrupt's cc() in the main loop's ui(): its queue, then back) */
    (void)ch;
    q_cur = &q_in;
    cc_(num, val & 127u);
    q_cur = o;
}
static void ui(uint32_t ev_, int32_t arg)
{
    int32_t d;
    if (HB_EV_KIND(ev_) != HB_EV_ENC) return;
    q_cur = &q_ui;
    switch (HB_EV_ID(ev_)) {
    case HB_ENC_ALGORITHM: sound(recipe_now + MD_FX_RECIPES + (arg > 0 ? 1u : MD_FX_RECIPES - 1u)); break;
    case HB_ENC_KNOB1:                          /* decay: about 6 % a detent */
        d = decay_now + arg * (decay_now / 16 > 5 ? decay_now / 16 : 5);
        param(MD_FX_DECAY_MS, decay_now = lim(d, 20, 4000));
        break;
    case HB_ENC_KNOB2: param(MD_FX_SWEEP_SEMITONES, sweep_now = lim(sweep_now + arg, -48, 48)); break;
    case HB_ENC_KNOB3: param(MD_FX_TONE, tone_now = lim(tone_now + 2 * arg, 0, 100)); break;
    case HB_ENC_KNOB4: wind((int32_t)set.wind + 2 * arg); break;
    case HB_ENC_SELECT: speed_to(set.speed + (arg > 0 ? 1 : -1)); break;
    case HB_ENC_PRESETS: spread_to((int32_t)set.spare + 5 * arg); break;
    default: break;
    }
}
static void num(char *t, int32_t v, const char *head, const char *tail)
{
    uint32_t n = 0, u;
    char d[8];
    int i = 0;
    while (*head) t[n++] = *head++;
    if (v < 0) { t[n++] = '-'; v = -v; } else if (*tail == '+') t[n++] = '+';
    if (*tail == '+') tail++;
    u = (uint32_t)v;
    do d[i++] = (char)('0' + u % 10u); while ((u /= 10u) && i < 8);
    while (i) t[n++] = d[--i];
    while (*tail) t[n++] = *tail++;
    t[n] = 0;
}
static void line(int32_t x, int32_t y, const char *key, const char *name, uint16_t c)
{
    char t[20];
    uint32_t n = 0;
    while (*key) t[n++] = *key++;
    t[n++] = ' ';
    while (*name && n < 19u) t[n++] = *name++;
    t[n] = 0;
    H->text(x, y, 120, 0, t, c, 0);
}
static void draw(uint32_t full)
{
    static const char *const WKEY[N_GEST] = {"F3", "G3", "A3", "B3", "C4", "D4", "E4", "F4"};
    static const char *const BKEY[6] = {"G#3", "A#3", "C#4", "D#4", "F#4", "G#4"};
    uint32_t st, k, s = shown;
    char t[24];
    st = recipe_now | (uint32_t)decay_now << 4 | (uint32_t)(uint8_t)sweep_now << 16 | (s & 0x3FFu) << 22;
    st ^= ((uint32_t)tone_now | (uint32_t)set.wind << 7 | (uint32_t)set.spare << 14 | (uint32_t)(set.speed + 4) << 21)
          * 2654435761u;
    if (full) {                                 /* the keys: the gestures on the white, the gust and the hits on the black */
        H->fill(0, HB_TOP, 240, 240 - HB_TOP, 0);
        for (k = 0; k < N_GEST; k++) line(4, 118 + 13 * (int32_t)k, WKEY[k], GEST[k].name, C_OFF);
        line(124, 118, "F#3", "GUST", C_OFF);
        for (k = 0; k < 6u; k++) line(124, 131 + 13 * (int32_t)k, BKEY[k], NAME[k], C_OFF);
        H->text(124, 209, 116, 0, "... THUNDER", C_OFF, 0);
        drawn = ~st;
    }
    if (st != drawn) {
        H->fill(0, 30, 240, 84, 0);
        H->text(0, 30, 240, 1, s == 0x200u ? "GUST" : s >= 0x300u ? NAME[recipe_now % MD_FX_RECIPES] :
                s & 0x100u ? GEST[s & 7u].name : NAME[s % MD_FX_RECIPES], C_ACC, 1);
        num(t, set.speed, "SPEED ", "+");
        H->text(0, 64, 120, 0, t, C_WHITE, 1);
        num(t, set.wind, "WIND ", "");
        H->text(120, 64, 120, 0, t, C_WHITE, 1);
        num(t, decay_now, "", " MS");           /* the ALGORITHM sound (the notes outside the layout) and its decay */
        H->text(0, 82, 120, 0, NAME[recipe_now % MD_FX_RECIPES], C_OFF, 1);
        H->text(120, 82, 120, 0, t, C_OFF, 1);
        num(t, sweep_now, "SWEEP ", "+");
        H->text(0, 98, 120, 0, t, C_OFF, 1);
        num(t, tone_now, "TONE ", "");
        H->text(120, 98, 120, 0, t, C_OFF, 1);
        drawn = st;
    }
    if (dirty && H->ms() - t_save > 2000u) {
        dirty = 0;
        if (MD_ELECTRONIC_FX.encode(&fx, set.b, sizeof set.b) > 0) {
            set.b[16] = set.wind;               /* (its own level, not a gust's) */
            H->save(&set, sizeof set);
        }
    }
}
static int init(const hb_host_t *h)
{
    uint32_t k;
    int16_t m[6];
    H = h;
    if (MD_ELECTRONIC_FX.init(&fx, MD_SAMPLE_RATE)) return -1;
    for (k = 0; k < 128u; k++) tok[k] = 0;
    q_in.w = q_in.r = q_ui.w = q_ui.r = 0;
    q_cur = &q_ui;
    run.n = 0;
    gust = 0;
    if (!H->load(&set, sizeof set) && set.magic == SET_MAGIC && !MD_ELECTRONIC_FX.apply(&fx, set.b, sizeof set.b)) {
        recipe_now = S.recipe % MD_FX_RECIPES;
        decay_now = S.decay_ms;
        sweep_now = S.sweep;
        tone_now = S.tone;
        set.wind = S.wind;
        set.spare = S.spread;
    } else {
        set.magic = SET_MAGIC;
        set.speed = 0;
        set.wind = 0;
        md_electronic_fx_macros(MD_FX_BUBBLE, m);
        recipe_now = MD_FX_BUBBLE;
        S.recipe = MD_FX_BUBBLE;
        S.pitch = OWN_KEY[MD_FX_BUBBLE];
        S.decay_ms = (uint16_t)(decay_now = m[0]);
        S.sweep = (int8_t)(sweep_now = m[1]);
        S.sweep_ms = (uint16_t)m[2];
        S.tone = (uint8_t)(tone_now = m[3]);
        S.resonance = (uint8_t)m[4];
        S.mod_depth = (uint8_t)m[5];
        S.spread = set.spare = 40;
    }
    set.speed = (int8_t)lim(set.speed, -4, 4);
    speed = set.speed;
    shown = 0x300u;
    dirty = 0;
    H->log("fxbox: the effects box (ORRERY)");
    return 0;
}
static void release(void) { q_cur = &q_ui; q_put(Q_PARAM, 0, 0xFFFu, 0); }

HB_DESC = {HB_ABI, "FXBOX", init, release, note, cc, render, ui, draw, 0, 0, 0, 0};
