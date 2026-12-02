/* SPDX-License-Identifier: GPL-3.0-only */
/* PLAY (hb_module.h "Input stages", firmware/dock/hb_stage.h, docs/INPUT-PLAN.md 10): an arpeggiator, a simple step
 * sequencer and scale lock, as one add-on in the input path. It gets the unit's own notes (the keys, the SMK-37's
 * outer keys, an ASK synth's keys) as they go down and up, and plays through the host: to the synth as its keys would
 * (a panel synth's play entry) and to MIDI out.
 *
 *   SCALE, ROOT   a key's note snapped down to the scale (before the rest: the arpeggio and the steps are in it)
 *   ARP           the keys held (LATCH: the last chord, until a new one) played one at a time, at RATE, over
 *                 OCTAVES, GATE long: UP, DOWN, UP-DN, ORDER (as pressed), RANDOM. It takes the keys it plays
 *   SEQ REC       each key press is a step (keys pressed within 40 ms of each other: one step, up to 4 notes); SEL
 *                 on the SEQ line: a rest. STEPS shows how many; turned down it cuts from the end, 0 clears
 *   SEQ PLAY      the steps over and over at SEQ RATE; SEQ KEYS: PLAY (the keys play over it) or TRANSPOSE (a key
 *                 moves it, from its first note; it takes the key)
 *   LANES         the steps are kept by channel: a lane each (up to 4, 48 steps among them). A synth of parts
 *                 (modules/lib/pack.c) records each part's steps in its own lane, all the lanes play at once, each
 *                 over its own length (a lane of 3 against one of 4 goes round in 12), and STEPS, a rest and
 *                 TRANSPOSE are the lane of the part in front's. Any other synth: one lane, as before
 *   TEMPO         40..240 BPM; MIDI clock in (any input), while it comes, sets the pace instead (MIDI start: from
 *                 the first step, stop: the sequence waits)
 * Channels (a synth of parts: each part on its own): the arpeggio is the part's it was switched on in (it takes that
 * part's keys; the others' play as they are) and plays there; the steps play in their lane's.
 * Its values and the steps are its record (240 bytes at most), kept over power-off. */
#include <stdint.h>
#include "hb_module.h"
#include "hb_stage.h"

enum { P_ARP, P_RATE, P_OCT, P_GATE, P_LATCH, P_SEQ, P_STEPS, P_SRATE, P_SKEYS, P_SCALE, P_ROOT, P_TEMPO, N_P };
enum { ARP_OFF, ARP_UP, ARP_DOWN, ARP_UPDN, ARP_ORDER, ARP_RANDOM };
enum { SEQ_OFF, SEQ_REC, SEQ_PLAY };

static const hb_fx_param_t PARAMS[N_P] = {
    {"ARP", "", 0, 5, 0, 1},
    {"RATE", "", 0, 5, 3, 1},
    {"OCTAVES", "", 1, 4, 1, 1},
    {"GATE", "%", 10, 100, 50, 10},
    {"LATCH", "", 0, 1, 0, 1},
    {"SEQ", "", 0, 2, 0, 1},
    {"STEPS", "", 0, 48, 0, 1},
    {"SEQ RATE", "", 0, 5, 3, 1},
    {"SEQ KEYS", "", 0, 1, 0, 1},
    {"SCALE", "", 0, 8, 0, 1},
    {"ROOT", "", 0, 11, 0, 1},
    {"TEMPO", "BPM", 40, 240, 120, 1},
};
static const char *const ARP_NAME[] = {"OFF", "UP", "DOWN", "UP-DN", "ORDER", "RANDOM"};
static const char *const RATE_NAME[] = {"1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"};
static const uint8_t RATE_DIV[] = {1, 2, 3, 4, 6, 8};   /* steps a quarter note */
static const char *const SEQ_NAME[] = {"OFF", "REC", "PLAY"};
static const char *const SCALE_NAME[] = {"OFF", "MAJOR", "MINOR", "DORIAN", "MIXOLYD", "PENTA", "MIN PENTA", "BLUES",
                                         "HARM MIN"};
static const uint16_t SCALE_BITS[] = {0xFFFu, 0xAB5u, 0x5ADu, 0x6ADu, 0x6B5u, 0x295u, 0x4A9u, 0x4E9u, 0x9ADu};   /* bit i: semitone i */
static const char *const NOTE_NAME[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

#define POOL 48u                                /* steps, all the lanes' */
#define LANES 4u
#define CHORD 4u
#define REC_MAGIC 0x33504C50u                   /* "PLP3" */
typedef struct {
    uint32_t magic;
    int16_t v[N_P];
    uint8_t n_lane;                             /* lanes in use, lane 0 first */
    uint8_t spare[3];
    uint8_t lane_ch[LANES], lane_len[LANES];    /* a lane's channel (0..15), its steps (lane i's follow lane i-1's) */
    uint8_t step[POOL][CHORD];                  /* their notes, 0: none (a rest: all 0) */
} rec_t;                                        /* 4 + 24 + 4 + 8 + 192 = 232 bytes (at most 240) */

static const hb_stage_host_t *host;
static rec_t r;

/* the clock: MIDI clock while it comes (24 a quarter), else TEMPO by the ms */
static uint32_t clk_ms;                         /* the last F8 (ms) */
static uint8_t clk_seen, clk_run = 1;           /* F8 heard lately; transport (FC stops the sequence, FA / FB go) */
static uint32_t clocked(void) { return clk_seen && host->ms() - clk_ms < 300u; }

typedef struct {                                /* a lane: the arpeggio's or the sequence's */
    uint8_t on;                                 /* stepping */
    uint32_t next_us, off_us;                   /* by the ms: the next step, its notes' end */
    uint8_t ticks, off_tick;                    /* by MIDI clock: F8s since the step, when its notes end */
    uint8_t sounding[CHORD * LANES], snd_ch[CHORD * LANES], n_snd;   /* what it plays now, on which channel */
} lane_t;
static lane_t arp, seq;

/* the arpeggio's keys, as pressed */
#define HELD 16u
static uint8_t held[HELD], held_vel[HELD], n_held, keys_down, arp_idx, arp_dir, arp_last;
static uint8_t arp_ch;                          /* the channel it was switched on in: its keys, where it plays */
#define GATHER_US 15000u                        /* the first step waits this long for the rest of a chord */
static uint32_t rnd = 0x1234567u;
/* the sequence: a place and a transposition a lane */
static uint8_t seq_pos[LANES];
static int8_t seq_tr[LANES];
static uint32_t rec_ms;                         /* the last step recorded (ms), for chords */
static uint8_t rec_lane;                        /* (its lane) */

static uint32_t period_us(uint32_t rate) { return 60000000u / ((uint32_t)r.v[P_TEMPO] * RATE_DIV[rate]); }
static uint32_t period_ticks(uint32_t rate) { return 24u / RATE_DIV[rate]; }

static void lane_off(lane_t *l)                 /* its notes end */
{
    uint32_t i;
    for (i = 0; i < l->n_snd; i++)
        host->play_ch(l->snd_ch[i], l->sounding[i], 0);
    l->n_snd = 0;
}
static void lane_play(lane_t *l, uint32_t ch, uint32_t note, uint32_t vel)
{
    if (note > 127u || l->n_snd >= CHORD * LANES)
        return;
    host->play_ch(ch, note, vel ? vel : 1u);
    l->snd_ch[l->n_snd] = (uint8_t)ch;
    l->sounding[l->n_snd++] = (uint8_t)note;
}
static void lane_start(lane_t *l, uint32_t rate, uint32_t now_us)   /* a step now: when the next comes, when it ends */
{
    uint32_t p = period_us(rate);
    l->next_us = now_us + p;
    l->off_us = now_us + p / 100u * (uint32_t)r.v[P_GATE];
    l->ticks = 0;
    l->off_tick = (uint8_t)(period_ticks(rate) * (uint32_t)r.v[P_GATE] / 100u);
    if (!l->off_tick) l->off_tick = 1;
}

/* scale lock: the note snapped down to the scale from ROOT */
static uint32_t snap(uint32_t n)
{
    uint32_t bits = SCALE_BITS[r.v[P_SCALE]], i;
    for (i = 0; i < 12u && n >= i; i++)
        if (bits >> ((n - i + 12u - (uint32_t)r.v[P_ROOT]) % 12u) & 1u)
            return n - i;
    return n;
}

/* the arpeggio: its notes in order (the held ones over OCTAVES), the next of them */
static uint32_t arp_list(uint8_t *out)
{
    uint8_t s[HELD];
    uint32_t i, j, n = n_held, o, m = 0;
    for (i = 0; i < n; i++) s[i] = held[i];
    if (r.v[P_ARP] != ARP_ORDER)                /* sorted, low to high */
        for (i = 1; i < n; i++)
            for (j = i; j > 0 && s[j - 1] > s[j]; j--) { uint8_t t = s[j]; s[j] = s[j - 1]; s[j - 1] = t; }
    for (o = 0; o < (uint32_t)r.v[P_OCT]; o++)
        for (i = 0; i < n && m < HELD * 4u; i++)
            if (s[i] + 12u * o < 128u)
                out[m++] = (uint8_t)(s[i] + 12u * o);
    return m;
}
static void arp_step(void)
{
    uint8_t l[HELD * 4u];
    uint32_t n = arp_list(l), k, vel = n_held ? held_vel[n_held - 1u] : 100u;
    lane_off(&arp);
    if (!n)
        return;
    switch (r.v[P_ARP]) {                       /* UP, DOWN, UP-DN go on from the note played last (keys added or let go
                                                 * meanwhile do not throw them), ORDER by its place */
    case ARP_UP: case ARP_DOWN: case ARP_UPDN: {
        uint32_t up = r.v[P_ARP] == ARP_UP || (r.v[P_ARP] == ARP_UPDN && !arp_dir), i;
        if (!arp_idx) {                         /* the first: the lowest (the highest going down) */
            k = up ? 0 : n - 1u;
        } else if (up) {
            for (i = 0; i < n && l[i] <= arp_last; i++) ;
            if (i == n && r.v[P_ARP] == ARP_UPDN && n > 1u) { arp_dir = 1; for (i = n; i > 0 && l[i - 1u] >= arp_last; i--) ; k = i ? i - 1u : 0; }
            else k = i == n ? 0 : i;
        } else {
            for (i = n; i > 0 && l[i - 1u] >= arp_last; i--) ;
            if (!i && r.v[P_ARP] == ARP_UPDN && n > 1u) { arp_dir = 0; for (i = 0; i < n && l[i] <= arp_last; i++) ; k = i == n ? n - 1u : i; }
            else k = i ? i - 1u : n - 1u;
        }
        arp_idx = 1;
        break; }
    case ARP_RANDOM: rnd = rnd * 1664525u + 1013904223u; k = (rnd >> 16) % n; break;
    default: k = arp_idx % n; arp_idx++; break;
    }
    arp_last = l[k];
    lane_play(&arp, arp_ch, l[k], vel);
}

/* the lanes: lane i's steps start after lane i-1's */
static uint32_t lane_at(uint32_t i) { uint32_t a = 0, k; for (k = 0; k < i; k++) a += r.lane_len[k]; return a; }
static uint32_t used(void) { return lane_at(r.n_lane); }
static void step_copy(uint32_t to, uint32_t from) { uint32_t j; for (j = 0; j < CHORD; j++) r.step[to][j] = from < POOL ? r.step[from][j] : 0; }
static int32_t lane_of(uint32_t ch)             /* ch's lane, -1: none */
{
    uint32_t i;
    for (i = 0; i < r.n_lane; i++)
        if (r.lane_ch[i] == ch) return (int32_t)i;
    return -1;
}
static int32_t lane_add_step(uint32_t ch)       /* an empty step at the end of ch's lane (a lane for it if need be):
                                                 * its place in the pool, -1: no room */
{
    int32_t i = lane_of(ch);
    uint32_t at, k, n = used();
    if (n >= POOL || (i < 0 && r.n_lane >= LANES))
        return -1;
    if (i < 0) {
        i = r.n_lane++;
        r.lane_ch[i] = (uint8_t)ch;
        r.lane_len[i] = 0;
        seq_pos[i] = 0;
        seq_tr[i] = 0;
    }
    at = lane_at((uint32_t)i) + r.lane_len[i];
    for (k = n; k > at; k--)                    /* (the lanes after it move up one) */
        step_copy(k, k - 1u);
    step_copy(at, POOL);
    r.lane_len[i]++;
    return (int32_t)at;
}
static void lane_cut(uint32_t i, uint32_t len)  /* lane i down to len steps (0: gone, the ones after move down) */
{
    uint32_t from = lane_at(i) + len, cut = r.lane_len[i] - len, k, n = used();
    for (k = from; k + cut < n; k++)
        step_copy(k, k + cut);
    r.lane_len[i] = (uint8_t)len;
    if (seq_pos[i] >= len) seq_pos[i] = 0;
    if (!len) {
        for (k = i; k + 1u < r.n_lane; k++) {
            r.lane_ch[k] = r.lane_ch[k + 1u]; r.lane_len[k] = r.lane_len[k + 1u];
            seq_pos[k] = seq_pos[k + 1u]; seq_tr[k] = seq_tr[k + 1u];
        }
        r.n_lane--;
    }
}

/* the sequence: each lane's step at its place, then on */
static void seq_step(void)
{
    uint32_t l, i, at;
    lane_off(&seq);
    for (l = 0; l < r.n_lane; l++) {
        if (!r.lane_len[l])
            continue;
        if (seq_pos[l] >= r.lane_len[l]) seq_pos[l] = 0;
        at = lane_at(l) + seq_pos[l];
        for (i = 0; i < CHORD; i++)
            if (r.step[at][i]) {
                int32_t n = (int32_t)r.step[at][i] + seq_tr[l];
                if (n >= 0 && n < 128)
                    lane_play(&seq, r.lane_ch[l], (uint32_t)n, 100);
            }
        seq_pos[l] = (uint8_t)((seq_pos[l] + 1u) % r.lane_len[l]);
    }
}
static uint32_t seq_first(uint32_t l)           /* the first note of lane l (TRANSPOSE is from it), 0: none */
{
    uint32_t s, i, a = lane_at(l);
    for (s = a; s < a + r.lane_len[l]; s++)
        for (i = 0; i < CHORD; i++)
            if (r.step[s][i]) return r.step[s][i];
    return 0;
}
static void seq_home(void) { uint32_t l; for (l = 0; l < LANES; l++) seq_pos[l] = 0; }

static void keep(void) { r.magic = REC_MAGIC; host->save(&r, sizeof r); }
static uint32_t arp_on(void) { return r.v[P_ARP] != ARP_OFF && host->can_play(); }
static uint32_t seq_playing(void) { return r.v[P_SEQ] == SEQ_PLAY && r.n_lane && host->can_play(); }

static void seq_go(void)                        /* the sequence from its first step, now */
{
    seq_home();
    seq.on = 1;
    lane_start(&seq, (uint32_t)r.v[P_SRATE], host->ms() * 1000u);
    seq_step();
}

static int init(const hb_stage_host_t *h)
{
    uint32_t k;
    host = h;
    if (host->load(&r, sizeof r) || r.magic != REC_MAGIC || r.n_lane > LANES || used() > POOL) {
        for (k = 0; k < N_P; k++) r.v[k] = PARAMS[k].def;
        r.n_lane = 0;
    }
    for (k = 0; k < N_P; k++)                   /* (within their ranges, whatever was kept) */
        if (r.v[k] < PARAMS[k].min || r.v[k] > PARAMS[k].max) r.v[k] = PARAMS[k].def;
    if (r.v[P_SEQ] == SEQ_REC) r.v[P_SEQ] = SEQ_OFF;   /* (REC does not outlive a power-off) */
    return 0;
}

static int32_t front_lane(void) { return lane_of(host->ch() & 15u); }   /* the part in front's (any other synth: the one) */
static int32_t get(uint32_t k)
{
    int32_t l = front_lane();
    return k == P_STEPS ? (l < 0 ? 0 : (int32_t)r.lane_len[l]) : k < N_P ? r.v[k] : 0;
}

static void set(uint32_t k, int32_t v)
{
    if (k >= N_P)
        return;
    if (k == P_STEPS) {                         /* down: the front lane cut from the end (0: cleared); up: nothing */
        int32_t l = front_lane();
        if (l >= 0 && v >= 0 && v < (int32_t)r.lane_len[l]) {
            lane_off(&seq);
            lane_cut((uint32_t)l, (uint32_t)v);
            keep();
        }
        return;
    }
    if (k == P_ARP && v != ARP_OFF && r.v[P_ARP] == ARP_OFF)
        arp_ch = (uint8_t)host->ch();           /* (on: the part playing now's) */
    r.v[k] = (int16_t)v;
    if (k == P_ARP && v == ARP_OFF) {           /* off: what it played ends, the keys it held are let go */
        lane_off(&arp);
        arp.on = 0;
        n_held = keys_down = 0;
    }
    if (k == P_LATCH && !v && !keys_down) {     /* LATCH off with nothing down: the latched chord ends */
        n_held = 0;
        lane_off(&arp);
        arp.on = 0;
    }
    if (k == P_SEQ) {
        lane_off(&seq);
        seq.on = 0;
        uint32_t l;
        for (l = 0; l < LANES; l++) seq_tr[l] = 0;
        if (v == SEQ_REC) rec_ms = 0;
        if (v == SEQ_PLAY && r.n_lane) seq_go();
    }
    keep();
}

static void sel(uint32_t k)
{
    if (k == P_SEQ && r.v[P_SEQ] == SEQ_REC) {  /* REC: a rest, in the front part's lane */
        if (lane_add_step(host->ch() & 15u) >= 0) {
            rec_ms = 0;
            keep();
        }
        return;
    }
    if (k != P_STEPS && k < N_P)
        set(k, PARAMS[k].def);
}

static void put(char *o, const char *s) { uint32_t i = 0; while (s[i] && i < 11u) { o[i] = s[i]; i++; } o[i] = 0; }
static void show(uint32_t k, int32_t v, char *out)
{
    out[0] = 0;
    if (k == HB_ST_LINE) {                      /* its line in OPTIONS */
        uint32_t busy = r.v[P_ARP] != ARP_OFF || r.v[P_SEQ] != SEQ_OFF;
        if (busy && !host->can_play()) put(out, "NOT HERE");
        else if (r.v[P_ARP] != ARP_OFF) { put(out, "ARP "); put(out + 4, ARP_NAME[r.v[P_ARP]]); }
        else if (r.v[P_SEQ] != SEQ_OFF) { put(out, "SEQ "); put(out + 4, SEQ_NAME[r.v[P_SEQ]]); }
        else if (r.v[P_SCALE]) put(out, SCALE_NAME[r.v[P_SCALE]]);
        else put(out, "OFF");
        return;
    }
    switch (k) {
    case P_ARP: put(out, ARP_NAME[v]); break;
    case P_RATE: case P_SRATE: put(out, RATE_NAME[v]); break;
    case P_LATCH: put(out, v ? "ON" : "OFF"); break;
    case P_SEQ: put(out, SEQ_NAME[v]); break;
    case P_SKEYS: put(out, v ? "TRANSPOSE" : "PLAY"); break;
    case P_SCALE: put(out, SCALE_NAME[v]); break;
    case P_ROOT: put(out, NOTE_NAME[v]); break;
    case P_TEMPO: if (clocked()) put(out, "MIDI"); break;
    default: break;                             /* (the number, as the host writes it) */
    }
}

static void held_add(uint32_t note, uint32_t vel)
{
    uint32_t i;
    for (i = 0; i < n_held && held[i] != note; i++) ;
    if (i < n_held)
        return;
    if (n_held == HELD) {                       /* (full: the oldest goes) */
        for (i = 1; i < HELD; i++) { held[i - 1] = held[i]; held_vel[i - 1] = held_vel[i]; }
        n_held--;
    }
    held[n_held] = (uint8_t)note;
    held_vel[n_held++] = (uint8_t)vel;
}
static void held_drop(uint32_t note)
{
    uint32_t i;
    for (i = 0; i < n_held && held[i] != note; i++) ;
    if (i == n_held)
        return;
    for (; i + 1u < n_held; i++) { held[i] = held[i + 1u]; held_vel[i] = held_vel[i + 1u]; }
    n_held--;
}

static int32_t key(uint32_t note, uint32_t vel, uint32_t src)
{
    uint32_t n = r.v[P_SCALE] ? snap(note) : note, now = host->ms(), ch = host->ch() & 15u;
    (void)src;
    if (vel && r.v[P_SEQ] == SEQ_REC) {         /* REC: a step in its channel's lane (with the one before, when
                                                 * pressed together) */
        int32_t l = lane_of(ch), at;
        uint32_t i;
        if (rec_ms && now - rec_ms < 40u && l >= 0 && l == (int32_t)rec_lane && r.lane_len[l]) {
            at = (int32_t)(lane_at((uint32_t)l) + r.lane_len[l] - 1u);
            for (i = 0; i < CHORD && r.step[at][i]; i++) ;
            if (i < CHORD) r.step[at][i] = (uint8_t)n;
        } else if ((at = lane_add_step(ch)) >= 0) {
            r.step[at][0] = (uint8_t)n;
            rec_lane = (uint8_t)lane_of(ch);
        }
        rec_ms = now;
        keep();
        host->redraw();
    }
    if (seq_playing() && r.v[P_SKEYS] && lane_of(ch) >= 0) {   /* TRANSPOSE: a key moves its part's lane (taken:
                                                 * it plays nothing; a part with no lane plays as it is) */
        int32_t l = lane_of(ch);
        uint32_t f = seq_first((uint32_t)l);
        if (vel && f) seq_tr[l] = (int8_t)((int32_t)n - (int32_t)f);
        return -1;
    }
    if (arp_on() && ch == arp_ch) {             /* the arpeggio takes the keys (its part's) */
        if (vel) {
            if (!keys_down && r.v[P_LATCH]) n_held = 0;   /* (LATCH: a new chord replaces the last) */
            keys_down++;
            held_add(n, vel);
            if (!arp.on) {                      /* the first key: it starts as soon as the chord is down */
                arp.on = 1;
                arp_idx = 0;
                arp_dir = 0;
                arp.n_snd = 0;
                arp.next_us = now * 1000u + GATHER_US;
                arp.off_us = arp.next_us;
                arp.ticks = (uint8_t)(period_ticks((uint32_t)r.v[P_RATE]) - 1u);   /* (MIDI clock: on the next F8) */
            }
        } else {
            if (keys_down) keys_down--;
            if (!r.v[P_LATCH]) held_drop(n);
            if (!n_held) {
                lane_off(&arp);
                arp.on = 0;
            }
        }
        return -1;
    }
    return (int32_t)n;
}

static void lane_tick(lane_t *l, uint32_t rate, uint32_t now_us, void (*step)(void))
{
    if (!l->on)
        return;
    if (l->n_snd && (int32_t)(now_us - l->off_us) >= 0)
        lane_off(l);
    if ((int32_t)(now_us - l->next_us) >= 0) {
        uint32_t p = period_us(rate), at = l->next_us;
        if ((int32_t)(now_us - at) > (int32_t)p) at = now_us;   /* (far behind: from now) */
        l->next_us = at + p;
        l->off_us = at + p / 100u * (uint32_t)r.v[P_GATE];
        step();
    }
}
static void tick(uint32_t ms)
{
    uint32_t us = ms * 1000u;
    if (arp.on && !arp_on()) {                  /* (the synth changed to one it cannot play: let go) */
        lane_off(&arp);
        arp.on = 0;
        n_held = keys_down = 0;
    }
    if (seq.on && !seq_playing()) {
        lane_off(&seq);
        seq.on = 0;
    } else if (!seq.on && seq_playing() && clk_run) {
        seq_go();
    }
    if (clocked())
        return;                                 /* (MIDI clock paces them: clock()) */
    lane_tick(&arp, (uint32_t)r.v[P_RATE], us, arp_step);
    lane_tick(&seq, (uint32_t)r.v[P_SRATE], us, seq_step);
}

static void lane_clock(lane_t *l, uint32_t rate, void (*step)(void))
{
    if (!l->on)
        return;
    l->ticks++;
    if (l->n_snd && l->ticks >= l->off_tick)
        lane_off(l);
    if (l->ticks >= period_ticks(rate)) {
        l->ticks = 0;
        l->off_tick = (uint8_t)(period_ticks(rate) * (uint32_t)r.v[P_GATE] / 100u);
        if (!l->off_tick) l->off_tick = 1;
        step();
    }
}
static void clock(uint32_t st)
{
    if (st == 0xF8u) {
        clk_ms = host->ms();
        clk_seen = 1;
        lane_clock(&arp, (uint32_t)r.v[P_RATE], arp_step);
        if (clk_run)
            lane_clock(&seq, (uint32_t)r.v[P_SRATE], seq_step);
    } else if (st == 0xFAu) {                   /* start: the sequence from its first step, on the next F8 */
        clk_run = 1;
        if (seq_playing()) {
            lane_off(&seq);
            seq.on = 1;
            seq_home();
            seq.ticks = (uint8_t)(period_ticks((uint32_t)r.v[P_SRATE]) - 1u);
        }
    } else if (st == 0xFBu) {
        clk_run = 1;
    } else if (st == 0xFCu) {                   /* stop: the sequence waits */
        clk_run = 0;
        lane_off(&seq);
    }
}

static void stop(void)
{
    lane_off(&arp);
    lane_off(&seq);
}

static void toggle(uint32_t what, char *say)    /* HOME held + ARP / REC / PLAY / SEQ: no page needed */
{
    static int16_t was = ARP_UP;                /* (the arpeggio comes back as it was, UP the first time) */
    say[0] = 0;
    switch (what) {
    case HB_ST_T_ARP:
        if (r.v[P_ARP] != ARP_OFF) { was = r.v[P_ARP]; set(P_ARP, ARP_OFF); put(say, "ARP OFF"); return; }
        set(P_ARP, was);
        break;
    case HB_ST_T_REC:                           /* a new sequence; again: it plays (nothing recorded: off) */
        if (r.v[P_SEQ] == SEQ_REC) { set(P_SEQ, r.n_lane ? SEQ_PLAY : SEQ_OFF); if (!r.n_lane) { put(say, "SEQ EMPTY"); return; } break; }
        r.n_lane = 0;
        set(P_SEQ, SEQ_REC);
        break;
    case HB_ST_T_PLAY:
        if (r.v[P_SEQ] == SEQ_PLAY) { set(P_SEQ, SEQ_OFF); put(say, "SEQ STOP"); return; }
        if (!r.n_lane) { if (r.v[P_SEQ] == SEQ_REC) set(P_SEQ, SEQ_OFF); put(say, "SEQ EMPTY"); return; }
        set(P_SEQ, SEQ_PLAY);
        break;
    case HB_ST_T_REST:
        if (r.v[P_SEQ] != SEQ_REC) return;
        sel(P_SEQ);
        put(say, "REST");
        host->redraw();
        return;
    default:
        return;
    }
    show(HB_ST_LINE, 0, say);                   /* ("ARP UP", "SEQ REC", "SEQ PLAY"; "NOT HERE" where it cannot play) */
}

HB_STAGE = {
    HB_ST_MAGIC, HB_ST_ABI, "PLAY", N_P, PARAMS,
    init, get, set, sel, show, key, tick, clock, stop, toggle,
};
