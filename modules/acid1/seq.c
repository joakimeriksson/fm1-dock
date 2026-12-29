/* SPDX-License-Identifier: GPL-3.0-only */
/* ACID1's sequencer (seq.h): new code, written from the TB-303 Owner's Manual's description of its behaviour. */
#include "seq.h"

#define SR 44117.647f                   /* 24 MHz / 544 */
#define EXT_TIMEOUT 44118u              /* EXT: 1 s without a clock and it stops */

void seq_set_bpm(seq_t *s, uint32_t bpm)
{
    if (bpm < SEQ_BPM_MIN) bpm = SEQ_BPM_MIN;
    if (bpm > SEQ_BPM_MAX) bpm = SEQ_BPM_MAX;
    s->bpm = (uint8_t)bpm;
    /* a sixteenth: SR * 15 / bpm frames (5294.1 at 125 BPM), Q16; one word, for render() to read */
    s->step_q16 = (uint32_t)(SR * 15.0f / (float)bpm * 65536.0f);
}

void seq_clear(seq_t *s)
{
    uint32_t p, i;
    for (p = 0; p < SEQ_PATS; p++) {
        s->pat[p].len = SEQ_STEPS;
        for (i = 0; i < SEQ_STEPS; i++) {
            s->pat[p].pitch[i] = SEQ_PITCH(0, 1, 0, 0);
            s->pat[p].time[i] = SEQ_REST;
        }
    }
    for (p = 0; p < SEQ_SONGS; p++) {
        s->song_len[p] = 0;
        for (i = 0; i < SEQ_SONG_MAX; i++)
            s->song[p][i] = 0;
    }
    s->mode = SEQ_MPAT;
    s->song_pick = s->song_cur = s->entry = 0;
    s->next = s->cur = 0;
    s->src = SEQ_INT;
    seq_set_bpm(s, SEQ_BPM_DEF);
    s->pos = 0;
    s->running = s->kick = s->step = 0;
    s->gate = s->note = s->off_pend = s->clk = s->pend = 0;
    s->transpose = 0;
    s->t_next = s->t_off = s->since = 0;
}

/* the factory lines: written for this module (not a transcription of a record, a manual or anyone's pattern) */
#define N_ SEQ_NOTE
#define T_ SEQ_TIE
#define R_ SEQ_REST
#define P SEQ_PITCH
static const uint8_t F_PITCH[4][SEQ_STEPS] = {
    /* 1: a driving sixteenth line around E, 15 notes and a rest */
    {P(4, 1, 1, 0), P(4, 1, 0, 0), P(4, 2, 0, 0), P(4, 1, 0, 0), P(7, 1, 0, 0), P(4, 1, 0, 0), P(2, 1, 1, 0),
     P(4, 1, 0, 0), P(4, 1, 0, 0), P(4, 1, 0, 0), P(11, 0, 0, 0), P(4, 1, 0, 0), P(4, 2, 1, 0), P(7, 1, 0, 0),
     P(9, 1, 0, 0), P(4, 1, 0, 0)},
    /* 2: slides and ties carrying a line in C minor */
    {P(0, 1, 0, 1), P(3, 1, 0, 0), P(3, 1, 0, 0), P(7, 1, 0, 1), P(10, 1, 0, 1), P(0, 2, 0, 0), P(0, 2, 0, 0),
     P(0, 1, 0, 0), P(5, 1, 0, 1), P(7, 1, 0, 1), P(8, 1, 1, 0), P(8, 1, 0, 0), P(7, 1, 0, 1), P(5, 1, 0, 0),
     P(3, 1, 0, 1), P(0, 1, 0, 0)},
    /* 3: octave jumps on F, and accents */
    {P(5, 0, 1, 0), P(5, 1, 0, 0), P(5, 2, 0, 0), P(5, 0, 0, 0), P(8, 1, 1, 0), P(5, 2, 1, 0), P(5, 1, 0, 0),
     P(0, 1, 0, 0), P(5, 0, 1, 0), P(5, 2, 0, 0), P(3, 1, 0, 0), P(5, 1, 1, 0), P(5, 0, 0, 0), P(10, 2, 1, 0),
     P(5, 1, 0, 0), P(0, 2, 0, 0)},
    /* 4: a sparser line on D, with rests */
    {P(2, 1, 1, 0), P(2, 1, 0, 0), P(2, 1, 0, 0), P(2, 1, 0, 0), P(9, 1, 0, 1), P(2, 2, 0, 0), P(2, 1, 0, 0),
     P(5, 1, 0, 0), P(5, 1, 0, 0), P(2, 1, 1, 0), P(2, 1, 0, 0), P(2, 1, 0, 0), P(0, 2, 0, 0), P(9, 1, 0, 0),
     P(9, 1, 0, 0), P(4, 1, 0, 0)}};
static const uint8_t F_TIME[4][SEQ_STEPS] = {
    {N_, N_, N_, N_, N_, N_, N_, N_, N_, R_, N_, N_, N_, N_, N_, N_},
    {N_, N_, T_, N_, N_, N_, T_, R_, N_, N_, N_, T_, N_, N_, N_, N_},
    {N_, N_, N_, N_, N_, N_, R_, N_, N_, N_, N_, N_, N_, N_, R_, N_},
    {N_, R_, R_, N_, N_, N_, R_, N_, R_, N_, T_, R_, N_, N_, R_, N_}};
#undef P

void seq_demo_song(seq_t *s)
{
    static const uint8_t SONG1[8] = {0, 0, 1, 1, 2, 2, 3, 0};
    uint32_t i;
    for (i = 0; i < SEQ_SONG_MAX; i++)
        s->song[0][i] = i < 8u ? SONG1[i] : 0u;
    s->song_len[0] = 8;
}

void seq_factory(seq_t *s)
{
    uint32_t p, i;
    for (p = 0; p < 4u; p++) {
        s->pat[p].len = SEQ_STEPS;
        for (i = 0; i < SEQ_STEPS; i++) {
            s->pat[p].pitch[i] = F_PITCH[p][i];
            s->pat[p].time[i] = F_TIME[p][i];
        }
    }
    seq_demo_song(s);
}

/* SONG mode: the song's length now (0: none to play) */
static uint32_t song_n(const seq_t *s)
{
    uint32_t n = s->song_len[s->song_cur & 3u];
    return n > SEQ_SONG_MAX ? SEQ_SONG_MAX : n;
}
/* the pattern after the one playing: PATTERN mode the one picked, SONG mode the song's next entry */
static uint32_t follow(const seq_t *s)
{
    uint32_t n = song_n(s);
    if (s->mode == SEQ_MSONG && n)
        return s->song[s->song_cur & 3u][(s->entry + 1u) % n] & 7u;
    return s->next & 7u;
}

void seq_start(seq_t *s, int from_top)
{
    if (s->running && !from_top)
        return;                         /* Continue while playing: nothing */
    if (s->mode == SEQ_MSONG) {
        /* Start, a song picked since, or the song shortened under its entry: the picked song from entry 1, step 1;
         * Continue: the entry and the step where it stopped */
        if (from_top || s->song_cur != s->song_pick || s->entry >= s->song_len[s->song_pick & 3u]) {
            s->song_cur = s->song_pick & 3u;
            s->entry = 0;
            s->step = 0;
        }
        if (!song_n(s))
            return;                     /* an empty song: nothing to play */
        s->cur = s->song[s->song_cur][s->entry] & 7u;
    } else {
        if (from_top)
            s->step = 0;
        s->cur = s->next & 7u;
    }
    if (s->step >= s->pat[s->cur].len)
        s->step = 0;
    s->pos = (uint16_t)(s->cur << 8 | s->step);
    s->running = 1;
    s->kick = 1;                        /* seq_block drops a gate still up before the first step */
    s->clk = s->pend = 0;
    s->since = 0;
    s->t_next = 0;
    s->off_pend = 0;
}

void seq_stop(seq_t *s)
{
    s->running = 0;                     /* seq_block drops the gate at the next block's first frame */
    s->pend = 0;
    s->off_pend = 0;
    s->transpose = 0;
}

void seq_clock(seq_t *s)
{
    if (s->running && s->src == SEQ_EXT && s->pend < 32u)
        s->pend++;
}

static int put(seq_ev_t *ev, int k, int max, uint32_t off, int on, uint32_t note, uint32_t acc)
{
    if (k >= max)
        return k;
    ev[k].off = (uint16_t)off;
    ev[k].on = (uint8_t)on;
    ev[k].note = (uint8_t)note;
    ev[k].acc = (uint8_t)acc;
    return k + 1;
}

/* step `step` starts at frame off: its gate event, and whether the gate is held through its end */
static int do_step(seq_t *s, uint32_t off, seq_ev_t *ev, int k, int max, int *hold)
{
    const seq_pat_t *p = &s->pat[s->cur & 7u], *np = p;
    uint32_t i = s->step, len = p->len, ni, nx = s->cur & 7u;
    uint8_t pb, tm, ntm;
    if (len < 1u || len > SEQ_STEPS) len = SEQ_STEPS;
    if (i >= len) i = 0;
    pb = p->pitch[i];
    tm = p->time[i];
    ni = i + 1u;
    if (ni >= len) {                    /* the pattern's end: the next pattern (picked, or the song's) follows */
        ni = 0;
        nx = follow(s);
        np = &s->pat[nx];
    }
    ntm = np->time[ni];
    s->pos = (uint16_t)((s->cur & 7u) << 8 | i);   /* the step sounding, before cur moves on */
    s->step = (uint8_t)ni;
    if (!ni) {
        uint32_t n = song_n(s);
        s->cur = (uint8_t)nx;
        if (s->mode == SEQ_MSONG && n)
            s->entry = (uint8_t)((s->entry + 1u) % n);
    }
    *hold = 0;
    if (tm == SEQ_REST) {
        if (s->gate)
            k = put(ev, k, max, off, 0, s->note, 0);
        s->gate = 0;
    } else if (tm == SEQ_TIE) {         /* the note sounding goes on */
        *hold = s->gate && ((pb & SEQ_SLIDE) || ntm == SEQ_TIE);
    } else {
        int32_t n = 36 + 12 * ((int32_t)SEQ_OCT(pb) - 1) + (int32_t)SEQ_KEY(pb) + s->transpose;
        n = n < 0 ? 0 : n > 127 ? 127 : n;
        /* the gate up: a new note; already up (the last step slid): the voice glides to it, no new attack */
        k = put(ev, k, max, off, 1, (uint32_t)n, (pb & SEQ_ACC) ? 1u : 0u);
        s->gate = 1;
        s->note = (uint8_t)n;
        *hold = (pb & SEQ_SLIDE) || ntm == SEQ_TIE;
    }
    s->off_pend = s->gate && !*hold;
    return k;
}

int seq_block(seq_t *s, uint32_t n, seq_ev_t *ev, int max)
{
    int k = 0, hold;
    if ((!s->running || s->kick) && s->gate) {   /* stopped, or started again: the gate down first */
        k = put(ev, k, max, 0, 0, s->note, 0);
        s->gate = 0;
        s->off_pend = 0;
    }
    s->kick = 0;
    if (!s->running)
        return k;
    if (s->src == SEQ_INT) {
        uint32_t end = n << 16, q = s->step_q16;
        for (;;) {
            if (s->off_pend && s->t_off < end && s->t_off <= s->t_next) {
                k = put(ev, k, max, s->t_off >> 16, 0, s->note, 0);
                s->gate = 0;
                s->off_pend = 0;
            } else if (s->t_next < end && k < max - 1) {
                uint32_t t = s->t_next;
                k = do_step(s, t >> 16, ev, k, max, &hold);
                s->t_off = t + q / 2u;  /* a plain note's gate: half a step */
                s->t_next = t + q;
            } else
                break;
        }
        s->t_next -= s->t_next < end ? s->t_next : end;   /* (only short of end if the events ran out) */
        if (s->off_pend)
            s->t_off -= s->t_off < end ? s->t_off : end;
    } else {
        while (s->pend && k < max - 1) {   /* the clocks that came before this block, at its first frame */
            if (s->clk == 0)
                k = do_step(s, 0, ev, k, max, &hold);
            else if (s->clk == 3 && s->off_pend) {   /* half a step: the third clock */
                k = put(ev, k, max, 0, 0, s->note, 0);
                s->gate = 0;
                s->off_pend = 0;
            }
            s->clk = (uint8_t)(s->clk == 5 ? 0 : s->clk + 1);
            s->pend--;
            s->since = 0;
        }
        s->since += n;
        if (s->since > EXT_TIMEOUT) {   /* no clock for 1 s: stopped (the gate drops at the next block) */
            seq_stop(s);
            if (s->gate) {
                k = put(ev, k, max, 0, 0, s->note, 0);
                s->gate = 0;
            }
        }
    }
    return k;
}

/* ------------------------------------------------------------------------------------------------ the record --- */
/* rec: magic (4, little-endian), the knobs (9), bpm, src, next, the lengths (8), the pitches (128), the times (32,
 * four a byte); "ACD3" then: 4 songs of (length, 8 bytes of entries + 1 two a byte, low nibble first, 0 past the
 * length), the mode, the song picked */
static uint32_t rd32(const uint8_t *r) { return r[0] | r[1] << 8 | r[2] << 16 | (uint32_t)r[3] << 24; }

void seq_rec_pack(const seq_t *s, const uint8_t *v, uint8_t *rec)
{
    uint32_t p, i, k;
    for (k = 0; k < 4u; k++)
        *rec++ = (uint8_t)(SEQ_MAGIC3 >> (8u * k));
    for (k = 0; k < SEQ_KNOBS; k++)
        *rec++ = v[k];
    *rec++ = s->bpm;
    *rec++ = s->src;
    *rec++ = s->next;
    for (p = 0; p < SEQ_PATS; p++)
        *rec++ = s->pat[p].len;
    for (p = 0; p < SEQ_PATS; p++)
        for (i = 0; i < SEQ_STEPS; i++)
            *rec++ = s->pat[p].pitch[i];
    for (p = 0; p < SEQ_PATS; p++)
        for (i = 0; i < SEQ_STEPS; i += 4u)
            *rec++ = (uint8_t)(s->pat[p].time[i] | s->pat[p].time[i + 1u] << 2 | s->pat[p].time[i + 2u] << 4 |
                               s->pat[p].time[i + 3u] << 6);
    for (p = 0; p < SEQ_SONGS; p++) {
        uint32_t n = s->song_len[p] > SEQ_SONG_MAX ? SEQ_SONG_MAX : s->song_len[p];
        *rec++ = (uint8_t)n;
        for (i = 0; i < SEQ_SONG_MAX; i += 2u) {
            uint32_t lo = i < n ? (s->song[p][i] & 7u) + 1u : 0u, hi = i + 1u < n ? (s->song[p][i + 1u] & 7u) + 1u : 0u;
            *rec++ = (uint8_t)(lo | hi << 4);
        }
    }
    *rec++ = s->mode;
    *rec = s->song_pick;
}

int seq_rec_unpack(seq_t *s, uint8_t *v, const uint8_t *rec, uint32_t n)
{
    const uint8_t *kn = rec + 4, *sq = kn + SEQ_KNOBS, *len = sq + 3, *pitch = len + SEQ_PATS,
                  *time = pitch + SEQ_PATS * SEQ_STEPS, *song = time + SEQ_PATS * SEQ_STEPS / 4u, *tail = song + 36;
    uint32_t p, i, v3;
    if (n == SEQ_REC3_SIZE && rd32(rec) == SEQ_MAGIC3)
        v3 = 1;
    else if (n == SEQ_REC2_SIZE && rd32(rec) == SEQ_MAGIC2)
        v3 = 0;
    else
        return 1;
    for (i = 0; i < SEQ_KNOBS; i++)
        if (kn[i] > 127u)
            return 1;
    if (sq[0] < SEQ_BPM_MIN || sq[0] > SEQ_BPM_MAX || sq[1] > SEQ_EXT || sq[2] >= SEQ_PATS)
        return 1;
    for (p = 0; p < SEQ_PATS; p++)
        if (len[p] < 1u || len[p] > SEQ_STEPS)
            return 1;
    for (i = 0; i < SEQ_PATS * SEQ_STEPS; i++)
        if (SEQ_KEY(pitch[i]) > 12u || SEQ_OCT(pitch[i]) > 2u)
            return 1;
    for (i = 0; i < SEQ_PATS * SEQ_STEPS; i++)
        if ((time[i >> 2] >> (2u * (i & 3u)) & 3u) > SEQ_REST)
            return 1;
    if (v3) {
        for (p = 0; p < SEQ_SONGS; p++) {
            const uint8_t *sg = song + 9u * p;
            if (sg[0] > SEQ_SONG_MAX)
                return 1;
            for (i = 0; i < SEQ_SONG_MAX; i++) {
                uint32_t e = sg[1u + (i >> 1)] >> (4u * (i & 1u)) & 15u;
                if (i < sg[0] ? (e < 1u || e > SEQ_PATS) : e != 0u)
                    return 1;
            }
        }
        if (tail[0] > SEQ_MSONG || tail[1] >= SEQ_SONGS)
            return 1;
    }
    /* all good: taken */
    for (i = 0; i < SEQ_KNOBS; i++)
        v[i] = kn[i];
    seq_set_bpm(s, sq[0]);
    s->src = sq[1];
    s->next = s->cur = sq[2];
    for (p = 0; p < SEQ_PATS; p++) {
        s->pat[p].len = len[p];
        for (i = 0; i < SEQ_STEPS; i++) {
            uint32_t j = p * SEQ_STEPS + i;
            s->pat[p].pitch[i] = pitch[j];
            s->pat[p].time[i] = (uint8_t)(time[j >> 2] >> (2u * (j & 3u)) & 3u);
        }
    }
    if (v3) {
        for (p = 0; p < SEQ_SONGS; p++) {
            const uint8_t *sg = song + 9u * p;
            s->song_len[p] = sg[0];
            for (i = 0; i < SEQ_SONG_MAX; i++)
                s->song[p][i] = i < sg[0] ? (uint8_t)((sg[1u + (i >> 1)] >> (4u * (i & 1u)) & 15u) - 1u) : 0u;
        }
        s->mode = tail[0];
        s->song_pick = tail[1];
    } else {                            /* round 2's record: its patterns, and the demo song */
        for (p = 0; p < SEQ_SONGS; p++) {
            s->song_len[p] = 0;
            for (i = 0; i < SEQ_SONG_MAX; i++)
                s->song[p][i] = 0;
        }
        seq_demo_song(s);
        s->mode = SEQ_MPAT;
        s->song_pick = 0;
    }
    s->song_cur = s->song_pick;
    s->entry = 0;
    return 0;
}
