/* SPDX-License-Identifier: GPL-3.0-only */
/* KLINGKLANG's step sequencer, after the Synthanorma that Matten & Wiechers built for Kling Klang: a row of
 * up to 32 steps (its length is a setting), each a note and a gate, clocked in sixteenths of the tempo and
 * sample-accurate inside render(). The keys transpose a running sequence (C3 as written).
 *
 * Gates: REST, SHORT (a quarter of the step), HALF, LONG (seven eighths), TIE (into the next step, no new
 * attack). An engine calls kk_seq_tick() once a sample and acts on what it returns. */
#ifndef KK_SEQ_H
#define KK_SEQ_H
#include <stdint.h>

#define KK_SEQ_MAX 32
enum { KK_REST, KK_SHORT, KK_HALF, KK_LONG, KK_TIE, KK_N_GATES };
enum { KK_EV_NONE, KK_EV_ON, KK_EV_LEGATO, KK_EV_OFF };

typedef struct { uint8_t note, gate, accent, spare; } kk_step_t;
typedef struct {
    kk_step_t step[KK_SEQ_MAX];
    uint8_t len;                                /* 1..32 */
    uint8_t tempo;                              /* bpm 40..240 */
    uint8_t swing, spare;
    char name[12];
} kk_seq_t;                                     /* 144 bytes */

/* ---- MIDI clock (24 a quarter note, a sixteenth step every 6), shared by MINIMOOG's and ROBODRUMS's sequencers.
 * With HB_F_MIDI_RT the host calls midi() with F8 / FA / FB / FC in the audio interrupt just before render(), so
 * this state is only ever touched from the audio side. While clocks come the steps follow them: after a start (FA)
 * or a continue (FB) the first clock plays the step, then every 6th (an odd step late by the swing). Half a second
 * without a clock, the sequencer's own tempo takes over again, one step after the last. */
#define KK_XCLK_LOST 22050u                     /* samples without a clock: back to the own tempo */
typedef struct {
    int32_t cnt;                                /* clocks since the last step (-1 just after a start) */
    uint32_t pending;                           /* steps the clock has asked for, not yet played */
    uint32_t since;                             /* samples since the last clock */
    uint32_t period_q4;                         /* a clock's length in samples, smoothed, Q4 */
    int32_t delay;                              /* a swung step's wait, samples */
    uint8_t active;                             /* following the clock */
} kk_xclk_t;
static inline void kk_xclk_clock(kk_xclk_t *x)          /* F8 */
{
    if (x->since < KK_XCLK_LOST)
        x->period_q4 = x->period_q4 ? x->period_q4 + (((int32_t)(x->since << 4) - (int32_t)x->period_q4) >> 2) : x->since << 4;
    x->since = 0;
    x->active = 1;
    if (++x->cnt >= 6) { x->cnt -= 6; if (x->pending < 2u) x->pending++; }
}
static inline void kk_xclk_start(kk_xclk_t *x) { x->cnt = 5; x->pending = 0; x->delay = 0; }   /* FA, FB: the next clock plays */
/* once a sample */
static inline void kk_xclk_sample(kk_xclk_t *x)
{
    if (x->since < KK_XCLK_LOST && ++x->since == KK_XCLK_LOST) { x->active = 0; x->pending = 0; x->delay = 0; }
}
/* a step's length while following the clock, samples */
static inline int32_t kk_xclk_step(const kk_xclk_t *x) { return (int32_t)((x->period_q4 * 6u) >> 4); }
/* following the clock: is step pos (0 = the first) due now? */
static inline uint32_t kk_xclk_due(kk_xclk_t *x, uint32_t pos, uint32_t swing)
{
    if (x->delay > 0) return --x->delay == 0;
    if (!x->pending) return 0;
    x->pending--;
    if (pos & 1u) {                             /* swing: an odd sixteenth late by up to a third of a step */
        int32_t d = (int32_t)(((uint32_t)kk_xclk_step(x) / 300u) * swing);
        if (d > 0) { x->delay = d; return 0; }
    }
    return 1;
}

typedef struct {
    uint32_t sps_q8;                            /* samples a step, Q8 */
    int32_t counter_q8, gate_left;
    uint8_t pos, running, note, accent;         /* the step playing, and what it plays */
    int8_t transpose;
    volatile uint32_t req, done;                /* run / stop requests, taken up at a block's start */
    uint8_t req_on, req_from;                   /* the run asked for; from the first step even if running (FA) */
    volatile uint32_t steps;                    /* steps played */
    kk_xclk_t x;                                /* MIDI clock */
} kk_clock_t;

static inline void kk_seq_tempo(kk_clock_t *c, uint32_t bpm)
{
    bpm = bpm < 40u ? 40u : bpm > 240u ? 240u : bpm;
    c->sps_q8 = 44100u * 60u * 256u / (bpm * 4u);
}
static inline void kk_seq_run(kk_clock_t *c, uint32_t on) { c->req_on = (uint8_t)(on != 0); c->req_from = 0; c->req++; }
/* MIDI realtime (HB_F_MIDI_RT: the audio interrupt, just before render): F8 the clock, FA start from the first
 * step, FB continue from where it stopped, FC stop */
static inline void kk_seq_midi_rt(kk_clock_t *c, uint32_t st)
{
    if (st == 0xF8u) kk_xclk_clock(&c->x);
    else if (st == 0xFAu || st == 0xFBu) {
        kk_xclk_start(&c->x);
        c->req_on = 1; c->req_from = st == 0xFAu ? 1u : 2u; c->req++;
    } else if (st == 0xFCu) kk_seq_run(c, 0);
}
/* the block's start: a run or stop asked for; returns 1 when it stopped (the engine lets its voice go) */
static inline uint32_t kk_seq_block(kk_clock_t *c)
{
    uint32_t r = c->req;
    if (r == c->done) return 0;
    c->done = r;
    if (c->req_on && c->req_from == 2u && !c->running) {   /* continue: on from the step it stopped at */
        c->running = 1; c->counter_q8 = 0; c->gate_left = 0;
    } else if (c->req_on && (!c->running || c->req_from == 1u)) {
        c->running = 1; c->pos = 0; c->counter_q8 = 0; c->gate_left = 0; c->transpose = 0; c->steps = 0;
    } else if (!c->req_on && c->running) {
        c->running = 0;
        return 1;
    }
    return 0;
}
/* one sample: what to do now. KK_EV_ON / KK_EV_LEGATO: play c->note (accent c->accent); KK_EV_OFF: let go */
static inline uint32_t kk_seq_tick(kk_clock_t *c, const kk_seq_t *s)
{
    uint32_t ev = KK_EV_NONE, due;
    kk_xclk_sample(&c->x);
    if (!c->running) return ev;
    due = c->x.active ? kk_xclk_due(&c->x, c->pos, s->swing) : c->counter_q8 <= 0;
    if (due) {
        uint32_t len = s->len ? (s->len > KK_SEQ_MAX ? KK_SEQ_MAX : s->len) : 16u, nx;
        const kk_step_t *st;
        int32_t step = c->x.active ? kk_xclk_step(&c->x) : (int32_t)(c->sps_q8 >> 8), n;
        if (c->pos >= len) c->pos = 0;
        st = &s->step[c->pos];
        nx = c->pos + 1u < len ? c->pos + 1u : 0u;
        /* swing: the odd sixteenths late by up to a third of a step (on the clock: kk_xclk_due) */
        if (c->x.active) c->counter_q8 = (int32_t)c->sps_q8;   /* (should the clock stop: one step on, the own tempo) */
        else c->counter_q8 += (int32_t)c->sps_q8 + ((c->pos & 1u) ? -1 : 1) * (int32_t)((c->sps_q8 / 300u) * s->swing);
        n = (int32_t)st->note + c->transpose;
        c->note = (uint8_t)(n < 0 ? 0 : n > 127 ? 127 : n);
        c->accent = st->accent;
        switch (st->gate) {
        case KK_REST: ev = KK_EV_OFF; c->gate_left = 0; break;
        case KK_TIE: ev = KK_EV_LEGATO; c->gate_left = (int32_t)(step * 7 / 8); break;
        case KK_SHORT: ev = KK_EV_ON; c->gate_left = step / 4; break;
        case KK_HALF: ev = KK_EV_ON; c->gate_left = step / 2; break;
        default: ev = KK_EV_ON; c->gate_left = step * 7 / 8; break;
        }
        if (s->step[nx].gate == KK_TIE && st->gate != KK_REST) c->gate_left = -1;   /* held into the tie */
        c->pos = (uint8_t)(c->pos + 1u);
        c->steps++;
    }
    if (!c->x.active) c->counter_q8 -= 256;
    if (ev == KK_EV_NONE && c->gate_left > 0 && --c->gate_left == 0) ev = KK_EV_OFF;
    return ev;
}
/* the step playing now, or -1 */
static inline int kk_seq_pos(const kk_clock_t *c, const kk_seq_t *s)
{
    uint32_t len = s->len ? s->len : 16u;
    return c->running ? (int)((c->pos + len - 1u) % len) : -1;
}

#endif
