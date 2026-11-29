/* SPDX-License-Identifier: GPL-3.0-only */
/* The input path (docs/INPUT-PLAN.md, part of dock.c): what comes in to be played -- the keys, the SMK-37's outer
 * keys, pads, faders and wheels, K1..K4 as CCs (KNOBS CC), MASTER as CC 7 (MASTER CC7), and MIDI from USB, BLE and
 * the DIN jack -- is one event (in_ev_t) and goes through in_put(): the stages in a fixed order, then the sinks.
 *
 *   FILTER     MIDI CH: MIDI in on that channel only, as channel 1; LOCAL OFF: the unit's own go out only
 *   MAP        CC7 VOLUME (MIDI in's CC 7: the host's level); AFTERTOUCH (pressure as one value: at_route)
 *   TRANSPOSE  the unit's own notes, where they are made (in_tr): the host's keys, the SMK-37's outer keys and
 *              pad chords beside them; not a panel synth's own keys (it plays them itself) nor the outer keys and
 *              chords beside those, until it asks (INPUT-PLAN 4)
 *   HELD       what a key or an outer key started (its note, its channel), so its end is that note's whatever has
 *              changed since (TRANSPOSE, the octave, MIDI CH); in_let_go ends all of them
 *   sinks      the synth (its midi(), else note() / cc()); MIDI out (USB, BLE, the jack)
 *
 * Each source keeps what it had before this path (1.1), as it was: the keys play the synth on channel 1 and send on
 * MIDI CH's; the SMK-37's extras go to the synth's midi() as they are (no CC7 VOLUME, AFTERTOUCH for them); a pad's
 * note on channel 10 stays there; K1..K4 go out before the synth hears them. A panel synth's own keys are not
 * events: they go to its ui() (it plays them itself). Clock and transport keep their own path (rt_in, the audio
 * interrupt; what a synth without HB_F_MIDI_RT gets late comes here as MIDI in). */

/* TRANSPOSE: semitones (-12..12) for the unit's own notes. The setting is the input path's record (IN_KEY_REC,
 * rec_save: not st.spare's bits), read at power-on */
#define IN_REC_VER 1u
typedef struct { uint8_t ver, tr, tr_src, spare; } in_rec_t;   /* tr: int8_t; tr_src: 0 KEYS (the unit's own) */
static in_rec_t in_rec = {IN_REC_VER, 0, 0, 0};
static int32_t in_tr(void) { int32_t t = (int8_t)in_rec.tr; return t < -12 ? -12 : t > 12 ? 12 : t; }
static void in_tr_set(int32_t t)
{
    in_rec.tr = (uint8_t)(int8_t)(t < -12 ? -12 : t > 12 ? 12 : t);
    rec_save(IN_KEY_REC, &in_rec, sizeof in_rec);
}
static void in_load(void)
{
    in_rec_t r;
    if (!rec_load(IN_KEY_REC, &r, sizeof r) && r.ver == IN_REC_VER)
        in_rec = r;
}

/* HELD: the note each key (0..26) and outer key (27 + its keybed number: the SMK-37's 0..4 and 32..36) started, and
 * its channel; 0: none (note 0 is never a key's) */
#define IN_HELD_N (27u + 37u)
static uint8_t in_held[IN_HELD_N], in_held_ch[IN_HELD_N];
static uint32_t in_t_notes;                     /* the last note on / off from MIDI in (ms): settings wait for quiet */

static uint32_t in_local(void) { return !(st.spare[1] & OPT_LOCAL_OFF); }

static void in_synth(const hb_module_t *m, const in_ev_t *e)   /* the synth sink, the unit's own */
{
    uint32_t kind = e->st & 0xF0u;
    if (!in_local())
        return;                                 /* LOCAL OFF: MIDI only (#53, #61, #88) */
    if (e->src == IN_KEY) {                     /* the keys: on channel 1 */
        if (kind == 0x90u || kind == 0x80u)
            play_note(0, e->d1, kind == 0x90u ? e->d2 : 0u);
        else if (kind == 0xA0u && m && opt_at())
            at_route(m, 0xA0u, e->d1, e->d2);
        else if (kind == 0xA0u && m && m->midi)
            m->midi(0xA0u, e->d1, e->d2);
    } else if (e->src == IN_KNOB) {             /* (as CC on channel 1) */
        if (m && m->midi) m->midi(0xB0u, e->d1, e->d2);
        else if (m && m->cc) m->cc(0, e->d1, e->d2);
    } else if (e->src != IN_MASTER) {           /* the SMK-37's extras: as they are (a pad's on channel 10) */
        if (m && m->midi)
            m->midi(e->st, e->d1, e->d2);
        else if (kind == 0x90u || kind == 0x80u)
            play_note(e->st & 15u, e->d1, kind == 0x90u ? e->d2 : 0u);
        else if (kind == 0xB0u && m && m->cc)
            m->cc(e->st & 15u, e->d1, e->d2);
    }
}

static void in_out(const in_ev_t *e)            /* MIDI out, the unit's own: on its channel (a pad's note: 10) */
{
    midi_send((e->st & 15u) == 9u ? e->st : (uint32_t)(e->st & 0xF0u) | e->ch, e->d1, e->d2);
}

static void in_midi_in(const hb_module_t *m, in_ev_t *e)   /* MIDI in: FILTER, MAP, the synth */
{
    uint32_t s = e->st, d1 = e->d1, d2 = e->d2, ch;
    if (e->src == IN_DIN && (st.spare[1] & OPT_THRU))
        midi_send(s, d1, d2);                   /* MIDI THRU: on to USB and BLE as it came */
    if (opt_ch() && s < 0xF0u) {                /* MIDI CH: that channel only, to the synth as channel 1 */
        if ((s & 15u) != opt_ch() - 1u)
            return;
        s &= 0xF0u;
    }
    ch = s & 15u;
    if ((s & 0xE0u) == 0x80u) in_t_notes = fm1_ms;
    if ((s & 0xF0u) == 0xB0u && d1 == 7u && (st.spare[1] & OPT_CC7)) { cc7_set(d2); return; }   /* CC7 VOLUME: the host's */
    if (opt_at() && ((s & 0xF0u) == 0xA0u || (s & 0xF0u) == 0xD0u)) { at_route(m, s, d1, d2); return; }
    if ((s & 0xF0u) == 0x80u || ((s & 0xF0u) == 0x90u && !d2)) {
        if (m && m->midi) { m->midi(s, d1, d2); at_note_off(m, ch, d1); return; }
    }
    if (m && m->midi) { m->midi(s, d1, d2); return; }
    switch (s & 0xF0u) {
    case 0x90: play_note(ch, d1, d2); break;
    case 0x80: play_note(ch, d1, 0); break;
    case 0xB0: if (m && m->cc) m->cc(ch, d1, d2); break;
    default: break;
    }
}

static void in_put(in_ev_t e)
{
    const hb_module_t *m = hb_active;
    uint32_t kind = e.st & 0xF0u, h = e.key == IN_NOKEY ? IN_HELD_N : e.src == IN_OUTER ? 27u + e.key : e.key;
    if (!IN_OWN(e.src)) {
        in_midi_in(m, &e);
        return;
    }
    if ((e.src == IN_KEY || e.src == IN_OUTER) && h < IN_HELD_N) {
        if (kind == 0x90u && e.d2) {            /* a key down: HELD keeps the note it plays */
            if (in_held[h]) {                   /* (struck again without a let-go: that one ends first) */
                in_ev_t off = e;
                off.st = 0x80u; off.d2 = 0;
                in_put(off);
            }
            in_held[h] = e.d1;
            in_held_ch[h] = e.ch;
        } else if (kind == 0x80u || kind == 0x90u) {   /* a key up: the note it started, where it started it */
            if (!in_held[h])
                return;
            e.st = 0x80u; e.d1 = in_held[h]; e.d2 = 0; e.ch = in_held_ch[h];
            in_held[h] = 0;
        } else if (kind == 0xA0u) {             /* its pressure: on the note it plays */
            if (!in_held[h])
                return;
            e.d1 = in_held[h]; e.ch = in_held_ch[h];
        }
    }
    if (e.src == IN_KNOB || e.src == IN_MASTER) {   /* (the knobs: out first) */
        in_out(&e);
        in_synth(m, &e);
    } else {
        in_synth(m, &e);
        in_out(&e);
    }
}

/* the unit's own, for its sources. A key's note (transposed): vel 0 lets go of what the key started (note unused) */
static void in_note(uint32_t src, uint32_t key, int32_t note, uint32_t vel, uint32_t ch)
{
    in_ev_t e = {(uint8_t)src, (uint8_t)(vel ? 0x90u : 0x80u), 0, (uint8_t)vel, (uint8_t)key, (uint8_t)ch};
    if (vel && (note < 0 || note > 127))        /* (past MIDI's notes, either way: no note, not another one) */
        return;
    e.d1 = (uint8_t)(vel ? note : 0);
    in_put(e);
}
static void in_send(uint32_t src, uint32_t st_, uint32_t d1, uint32_t d2, uint32_t key, uint32_t ch)
{
    in_ev_t e = {(uint8_t)src, (uint8_t)st_, (uint8_t)d1, (uint8_t)d2, (uint8_t)key, (uint8_t)ch};
    in_put(e);
}
static void in_let_go(uint32_t src)             /* what the keys (or the outer keys) hold ends, as it began */
{
    uint32_t h;
    for (h = src == IN_OUTER ? 27u : 0u; h < (src == IN_OUTER ? IN_HELD_N : 27u); h++)
        if (in_held[h])
            in_note(src, src == IN_OUTER ? h - 27u : h, 0, 0, 0);
}
