/* SPDX-License-Identifier: GPL-3.0-only */
/* The input path (docs/INPUT-PLAN.md, part of dock.c): what comes in to be played -- the keys, the SMK-37's outer
 * keys, pads, faders and wheels, K1..K4 as CCs (KNOBS CC), MASTER as CC 7 (MASTER CC7), and MIDI from USB, BLE and
 * the DIN jack -- is one event (in_ev_t) and goes through in_route(): the stages in a fixed order, then the sinks.
 *
 *   FILTER     MIDI CH: MIDI in on that channel only, as channel 1; LOCAL OFF: the unit's own go out only;
 *              PROG CHG OFF: MIDI in's program change (USB, BLE, the jack, any channel) is dropped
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
 * interrupt; a synth without HB_F_MIDI_RT gets them here, as MIDI in, in their place among the notes: in_next). */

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
static uint8_t in_held[IN_HELD_N], in_held_ch[IN_HELD_N], in_held_sch[IN_HELD_N];   /* (sch: the synth's channel) */
static uint8_t in_keys_ch;                      /* the channel the keys play the synth on (hb_host_t.key_ch: a band's
                                                 * part; 0 for every other synth) */
#define IN_TAKEN 0x80u                          /* in_held_ch: the stage took the key (in_held: the note it was given) */
static uint32_t in_t_notes;                     /* the last note on / off from MIDI in (ms): settings wait for quiet */

static uint32_t in_local(void) { return !(st.spare[1] & OPT_LOCAL_OFF); }

/* the input stage (PLAY, hb_stage.h): a note of the unit's own goes down / up: the note to play, or -1: it took it */
static uint8_t in_st_ch = 0xFFu;                /* the channel of the note the stage's key() is given (0xFF: none) */
static uint8_t in_depth;                        /* in the input path or the stage now (in_yield waits for it) */
static int32_t in_stage_key(int32_t note, uint32_t vel, uint32_t src, uint32_t ch)
{
    int32_t n;
    if (!stg)
        return note;
    in_depth++;
    in_st_ch = (uint8_t)ch;
    n = stg->key((uint32_t)note, vel, src);
    in_st_ch = 0xFFu;
    in_depth--;
    return n < 0 ? -1 : n > 127 ? note : n;
}

/* ASK (hb_module.h "Keys and notes"): an HB_F_ASK module's key k asks for its note (h_key_note). ask_held: the note
 * it was given + 1 (0: none); ask_taken: keys the stage took (their note to it in ask_pre); the host ends what is
 * left when the key goes up (in_ask_up, after the module's KEY_UP) */
static uint8_t ask_held[27], ask_pre[27];
static uint32_t ask_taken;
static void (*mod_play)(uint32_t note, uint32_t vel);   /* the module's play entry (PUSH), 0: none */
static uint32_t h_key_note(uint32_t note, uint32_t k, uint32_t vel)
{
    int32_t n;
    if (k >= 27u || note > 127u)
        return note;
#if BOARD_SMK37
    if (vel && !mod_key0_told && note >= k)     /* (key k asks for its own note before TRANSPOSE, hb_key_note: so the
                                                 * module's key 0 is note - k, for the outer keys beside them, when it
                                                 * does not tell it: an add-on built without hb_key0, #149) */
        mod_key0 = note - k;
#endif
    if (!vel || ask_held[k] || (ask_taken >> k & 1u))   /* up (or down again, unlet): what it was given */
        return ask_held[k] ? ask_held[k] - 1u : (ask_taken >> k & 1u) ? HB_NO_NOTE : note;
    n = (int32_t)note + in_tr();
    if (n < 0 || n > 127)
        return HB_NO_NOTE;                      /* (past MIDI's notes: none, and none at its key up: nothing held) */
    n = in_stage_key(n, vel, HB_ST_SRC_KEYS, in_keys_ch);
    if (n < 0) {
        ask_taken |= 1u << k;
        ask_pre[k] = (uint8_t)((int32_t)note + in_tr());
        return HB_NO_NOTE;
    }
    ask_held[k] = (uint8_t)(n + 1);
    return (uint32_t)n;
}
static uint32_t ask_up;                         /* keys up whose memory goes after the module's next draw() */
static void in_ask_up(uint32_t k)               /* key k is up, its KEY_UP given: what it held is over once the module
                                                 * has seen it (a module that reads its keys in draw(), as CS-1, asks
                                                 * there: in_ask_settle, after draw()) */
{
    if (k < 27u)
        ask_up |= 1u << k;
}
static void in_ask_settle(void)
{
    uint32_t k;
    for (k = 0; ask_up && k < 27u; k++) {
        if (!(ask_up >> k & 1u))
            continue;
        ask_up &= ~(1u << k);
        if (ask_taken >> k & 1u)
            in_stage_key(ask_pre[k], 0, HB_ST_SRC_KEYS, in_keys_ch);
        ask_taken &= ~(1u << k);
        ask_held[k] = 0;
    }
}
static void h_play_entry(void (*play)(uint32_t note, uint32_t vel)) { mod_play = play; }
static void h_key_ch(uint32_t ch) { in_keys_ch = (uint8_t)(ch & 15u); }
static void in_queues_cut(void);
static void in_module_start(void)               /* before a module's init: nothing of the last one's is kept */
{
    in_keys_ch = 0;
    memset(ask_held, 0, sizeof ask_held);
    ask_taken = ask_up = 0;
    mod_play = 0;
    in_queues_cut();
}
static uint32_t in_asks(const hb_module_t *m)   /* the module plays its keys and asks for their notes */
{
    return m && (m->flags & (HB_F_PANEL | HB_F_ASK)) == (HB_F_PANEL | HB_F_ASK);
}

/* what the stage gets of the host (hb_stage_host_t). Its notes go where the keys' would: a panel synth that plays
 * its keys gets them through its play entry (and sends them out itself), else the synth's note() and MIDI out */
static uint16_t st_on[128];                     /* the notes it sounds (note n: bit ch), so they can be ended for it */
static void st_play_ch(uint32_t ch, uint32_t note, uint32_t vel)
{
    const hb_module_t *m = hb_active;
    in_ev_t e;
    if (note > 127u)
        return;
    in_depth++;
    ch &= 15u;
    if (vel) st_on[note] |= (uint16_t)(1u << ch);
    else st_on[note] &= (uint16_t)~(1u << ch);
    if (m && (m->flags & HB_F_PANEL) && in_local()) {
        if (in_asks(m) && mod_play)
            mod_play(note, vel > 127u ? 127u : vel);
        in_depth--;
        return;
    }
    e.src = IN_STAGE; e.st = vel ? 0x90u : 0x80u; e.d1 = (uint8_t)note; e.d2 = (uint8_t)(vel > 127u ? 127u : vel);
    e.key = IN_NOKEY; e.ch = (uint8_t)(opt_ch() ? opt_ch() - 1u : ch); e.sch = (uint8_t)ch;   /* (out: MIDI CH's, ALL: the synth's) */
    in_route(e);
    in_depth--;
}
static void st_play(uint32_t note, uint32_t vel) { st_play_ch(in_keys_ch, note, vel); }
static uint32_t st_ch(void) { return in_st_ch < 16u ? in_st_ch : in_keys_ch; }   /* (in key(): its note's) */
static uint32_t st_ms(void) { return fm1_ms; }
static int st_load(void *p, uint32_t n) { return rec_load(ST_KEY_REC, p, n); }
static void st_save(const void *p, uint32_t n) { rec_save(ST_KEY_REC, p, n); }
static uint32_t st_can_play(void)
{
    const hb_module_t *m = hb_active;
    if (!m)
        return 0;
    return !((m->flags & HB_F_PANEL) && in_local()) || (in_asks(m) && mod_play);
}
static void st_ask_redraw(void) { st_redraw = 1; }
static const hb_stage_host_t st_host = {st_play, st_ms, st_load, st_save, st_can_play, st_ask_redraw, st_ch, st_play_ch};
static void st_end_all(void)                    /* whatever it left sounding ends */
{
    uint32_t n, c;
    for (n = 0; n < 128u; n++)
        for (c = 0; st_on[n] && c < 16u; c++)
            if (st_on[n] >> c & 1u)
                st_play_ch(c, n, 0);
}
static void in_stage_boot(uint32_t safe)        /* after the module table and the boot guard (as BIG SCREEN) */
{
    const hb_file_t *f = st_file;
    const hb_stage_t *x;
    if (!f)
        return;
    if (bootguard.failed || safe) {
        hb_log("stage held this boot");
        return;
    }
    ran_mark(FL_OF((uint32_t)f), (uint32_t)((const uint8_t *)f->base - (const uint8_t *)f) + f->code_size + f->data_size);
    memcpy((void *)HB_ST_RAM, (const uint8_t *)f->base + f->code_size, f->data_size);
    memset((uint8_t *)HB_ST_RAM + f->data_size, 0, f->bss_size);
    x = (const hb_stage_t *)(f->base + f->desc);
    if (x->init(&st_host)) {
        hb_log("stage: init failed");
        return;
    }
    stg = x;
    lcd_yield = in_yield;
    hb_log("stage started");
    hb_log(f->name);
}
static void in_stage_halt(void)                 /* what it plays now ends (the synth changes, LOCAL, MIDI CH) */
{
    if (stg)
        stg->stop();
    st_end_all();
}
static void in_stage_off(void)                  /* it is being deleted: nothing of it runs again */
{
    lcd_yield = 0;
    in_stage_halt();
    stg = 0;
}
static void in_stage_poll(void)                 /* the main loop: clock and transport in, then its tick */
{
    in_depth++;
    while (st_r != st_w) {
        uint32_t c = st_q[st_r % RTQ];
        RING_PUBLISH();
        st_r++;
        if (stg)
            stg->clock(c);
    }
    if (stg)
        stg->tick(fm1_ms);
    in_depth--;
}
/* lcd_yield: a screen transfer is going out (the main loop waits for it): the stage's tick meanwhile, once a ms, so
 * the arpeggio and the steps keep their time under a full screen's drawing; not from within the input path or the
 * stage (a module that draws from note(), a stage whose play reaches one) */
static void in_yield(void)
{
    static uint32_t last;
    if (in_depth || !stg || fm1_ms == last)
        return;
    last = fm1_ms;
    in_stage_poll();
}

static void in_synth(const hb_module_t *m, const in_ev_t *e)   /* the synth sink, the unit's own */
{
    uint32_t kind = e->st & 0xF0u;
    if (!in_local())
        return;                                 /* LOCAL OFF: MIDI only (#53, #61, #88) */
    if (e->src == IN_KEY || e->src == IN_STAGE) {   /* the keys (and the stage's notes): on channel 1 (a band: its part's) */
        if (kind == 0x90u || kind == 0x80u)
            play_note(e->sch, e->d1, kind == 0x90u ? e->d2 : 0u);
        else if (kind == 0xA0u && m && opt_at())
            at_route(m, 0xA0u, e->d1, e->d2);
        else if (kind == 0xA0u && m && m->midi)
            m->midi(0xA0u, e->d1, e->d2);
    } else if (e->src == IN_KNOB) {             /* (as CC on channel 1; a band: its front part's) */
        if (m && m->midi) m->midi(0xB0u | in_keys_ch, e->d1, e->d2);
        else if (m && m->cc) m->cc(in_keys_ch, e->d1, e->d2);
    } else if (e->src == IN_OUTER && (kind == 0x90u || kind == 0x80u) && m && !(m->flags & HB_F_PANEL)) {
        /* the SMK-37's outer keys to a synth with no keys of its own: as the middle keys, into its note() (they
         * went into midi(), and a synth that puts its patch's octave on note() only played them an octave or more
         * from the middle ones: FMINI-1, #149) */
        play_note(e->sch, e->d1, kind == 0x90u ? e->d2 : 0u);
    } else if (e->src != IN_MASTER) {           /* the SMK-37's extras: as they are (a pad's on channel 10) */
        if (m && m->midi)
            m->midi(e->st, e->d1, e->d2);
        else if (kind == 0x90u || kind == 0x80u)
            play_note(e->st & 15u, e->d1, kind == 0x90u ? e->d2 : 0u);
        else if (kind == 0xB0u && m && m->cc)
            m->cc(e->st & 15u, e->d1, e->d2);
    }
}

static void in_midi_out(const in_ev_t *e)            /* MIDI out, the unit's own: on its channel (a pad's note: 10) */
{
    midi_send((e->st & 15u) == 9u ? e->st : (uint32_t)(e->st & 0xF0u) | e->ch, e->d1, e->d2);
}

static uint32_t in_drops(uint32_t s)            /* FILTER: MIDI in the synth does not get (it holds nothing up either) */
{
    return ((s & 0xF0u) == 0xC0u && (st.spare[1] & OPT_PC_OFF)) ||   /* PROG CHG OFF (#214; bank select CCs still go) */
           (opt_ch() && s < 0xF0u && (s & 15u) != opt_ch() - 1u);    /* MIDI CH: that channel only */
}
static uint32_t in_on[16][4];                   /* the notes MIDI in holds in the synth, as it was given them (bit note) */
static void in_midi_in(const hb_module_t *m, in_ev_t *e)   /* MIDI in: FILTER, MAP, the synth */
{
    uint32_t s = e->st, d1 = e->d1, d2 = e->d2, ch;
    if (e->src == IN_DIN && (st.spare[1] & OPT_THRU))
        midi_send(s, d1, d2);                   /* MIDI THRU: on to USB and BLE as it came */
    if (in_drops(s))
        return;
    if (opt_ch() && s < 0xF0u)                  /* MIDI CH: to the synth as channel 1 */
        s &= 0xF0u;
    ch = s & 15u;
    if ((s & 0xE0u) == 0x80u) {
        uint32_t *w = &in_on[ch][(d1 >> 5) & 3u], b = 1u << (d1 & 31u);
        *w = (s & 0x10u) && d2 ? *w | b : *w & ~b;
        in_t_notes = fm1_ms;
    }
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

static void in_route_(in_ev_t e)
{
    const hb_module_t *m = hb_active;
    uint32_t kind = e.st & 0xF0u, h = e.key == IN_NOKEY ? IN_HELD_N : e.src == IN_OUTER ? 27u + e.key : e.key;
    if (!IN_OWN(e.src)) {
        in_midi_in(m, &e);
        return;
    }
    if ((e.src == IN_KEY || e.src == IN_OUTER) && h < IN_HELD_N) {
        if (kind == 0x90u && e.d2) {            /* a key down: HELD keeps the note it plays */
            int32_t n;
            if (in_held[h]) {                   /* (struck again without a let-go: that one ends first) */
                in_ev_t off = e;
                off.st = 0x80u; off.d2 = 0;
                in_route_(off);
            }
            e.sch = in_keys_ch;                 /* (a band's part: the key plays it until it is let go) */
            if (in_keys_ch && !opt_ch())
                e.ch = in_keys_ch;
            in_held_sch[h] = e.sch;
            n = in_stage_key(e.d1, e.d2, e.src == IN_OUTER ? HB_ST_SRC_OUTER : HB_ST_SRC_KEYS, e.sch);
            in_held[h] = e.d1;
            if (n < 0) {                        /* the stage took it (an arpeggio's): HELD tells it of the key up */
                in_held_ch[h] = (uint8_t)(e.ch | IN_TAKEN);
                return;
            }
            e.d1 = (uint8_t)n;
            in_held[h] = e.d1;
            in_held_ch[h] = e.ch;
        } else if (kind == 0x80u || kind == 0x90u) {   /* a key up: the note it started, where it started it */
            if (!in_held[h])
                return;
            if (in_held_ch[h] & IN_TAKEN) {
                in_stage_key(in_held[h], 0, e.src == IN_OUTER ? HB_ST_SRC_OUTER : HB_ST_SRC_KEYS, in_held_sch[h]);
                in_held[h] = 0;
                return;
            }
            e.st = 0x80u; e.d1 = in_held[h]; e.d2 = 0; e.ch = in_held_ch[h]; e.sch = in_held_sch[h];
            in_held[h] = 0;
        } else if (kind == 0xA0u) {             /* its pressure: on the note it plays */
            if (!in_held[h] || (in_held_ch[h] & IN_TAKEN))
                return;
            e.d1 = in_held[h]; e.ch = in_held_ch[h]; e.sch = in_held_sch[h];
        }
        if (e.src == IN_OUTER && e.sch)         /* (an outer key to a band: on its part's channel) */
            e.st = (uint8_t)((e.st & 0xF0u) | e.sch);
    }
    if (e.src == IN_KNOB || e.src == IN_MASTER) {   /* (the knobs: out first) */
        in_midi_out(&e);
        in_synth(m, &e);
    } else {
        in_synth(m, &e);
        in_midi_out(&e);
    }
}
static void in_route(in_ev_t e)                 /* (in_depth: no stage tick from a screen transfer meanwhile) */
{
    in_depth++;
    in_route_(e);
    in_depth--;
}

/* the unit's own, for its sources. A key's note (transposed): vel 0 lets go of what the key started (note unused) */
static void in_note(uint32_t src, uint32_t key, int32_t note, uint32_t vel, uint32_t ch)
{
    in_ev_t e = {(uint8_t)src, (uint8_t)(vel ? 0x90u : 0x80u), 0, (uint8_t)vel, (uint8_t)key, (uint8_t)ch};
    if (vel && (note < 0 || note > 127))        /* (past MIDI's notes, either way: no note, not another one) */
        return;
    e.d1 = (uint8_t)(vel ? note : 0);
    in_route(e);
}
static void in_event(uint32_t src, uint32_t st_, uint32_t d1, uint32_t d2, uint32_t key, uint32_t ch)
{
    in_ev_t e = {(uint8_t)src, (uint8_t)st_, (uint8_t)d1, (uint8_t)d2, (uint8_t)key, (uint8_t)ch};
    in_route(e);
}
static void in_let_go(uint32_t src)             /* what the keys (or the outer keys) hold ends, as it began */
{
    uint32_t h;
    for (h = src == IN_OUTER ? 27u : 0u; h < (src == IN_OUTER ? IN_HELD_N : 27u); h++)
        if (in_held[h])
            in_note(src, src == IN_OUTER ? h - 27u : h, 0, 0, 0);
}

/* MIDI in, handed over in the order it came, whichever input it came by. In the main loop, all that waits; with
 * drawing (in_idle, within the draw() of a synth with HB_F_DRAW_MIDI) up to a bank select or a program change: that
 * loads a sound, so it stays where it is until draw()'s end, and all that came after it with it, from every input
 * (the notes after it are for that sound). What the synth does not get at all (in_drops) holds nothing up. */
static struct { uint8_t on, st, d1, d2; uint16_t end; } in_dj;   /* the jack's next message, read from its fifo already;
                                                 * end: how far the fifo's bytes had come with its last one */
enum { IN_Q_NONE, IN_Q_RT, IN_Q_USB, IN_Q_DIN };
static uint8_t in_cut;                          /* a module started: the jack's messages up to in_cut_at were for the last */
static uint16_t in_cut_at;
static void in_queues_cut(void)                 /* before a module's init: what waited for the last one is not this one's (a
                                                 * program change would load a sound in it). The jack's SysEx, a deploy, stays */
{
    mi_r = mi_w;                                /* (the main loop reads both; the audio interrupt empties rt_q itself) */
    rl_r = rl_w;
    in_cut_at = (uint16_t)din_fw;
    in_cut = 1;
    in_dj.on = 0;
    memset(in_on, 0, sizeof in_on);
}
static uint32_t in_next(in_ev_t *e)             /* the oldest message that waits (it stays there: in_pop), or IN_Q_NONE */
{
    /* (how far all had come, first: what comes while these are read is the next call's, else a note that came
     * after a clock, both just now, could be seen without it) */
    uint32_t seq = in_seq, din = din_fw, q = IN_Q_NONE, at = 0;
    uint32_t rl = rl_r != rl_w, mi = mi_r != mi_w;
    RING_PUBLISH();
    if (rl) {
        at = rl_at[rl_r % RTQ];
        if ((int16_t)(at - seq) < 0) q = IN_Q_RT;
    }
    if (mi) {
        uint32_t t = mi_at[mi_r % MIQ];
        if ((int16_t)(t - seq) < 0 && (q == IN_Q_NONE || (int16_t)(t - at) < 0)) q = IN_Q_USB, at = t;
    }
    while (!in_dj.on && din_get(&in_dj.st, &in_dj.d1, &in_dj.d2)) {
        in_dj.end = (uint16_t)din_fr;
        in_dj.on = !in_cut || (int16_t)(in_dj.end - in_cut_at) > 0;
        if (in_dj.on) in_cut = 0;
    }
    if (in_cut && din_fr == din_fw) in_cut = 0;  /* (all read: before the numbers come round) */
    if (in_dj.on && (int16_t)(in_dj.end - din) <= 0 && (q == IN_Q_NONE || (int16_t)(in_dj.end - (at >> 16)) <= 0))
        q = IN_Q_DIN;
    e->src = q == IN_Q_DIN ? IN_DIN : IN_MIDI;
    e->key = IN_NOKEY;
    e->ch = e->sch = 0;
    if (q == IN_Q_RT) {
        e->st = rt_late[rl_r % RTQ];
        e->d1 = e->d2 = 0;
    } else if (q == IN_Q_USB) {
        uint32_t pk = midi_in_q[mi_r % MIQ];
        e->st = (uint8_t)(pk >> 8); e->d1 = (uint8_t)(pk >> 16); e->d2 = (uint8_t)(pk >> 24);
    } else if (q == IN_Q_DIN) {
        e->st = in_dj.st; e->d1 = in_dj.d1; e->d2 = in_dj.d2;
    }
    return q;
}
static void in_pop(uint32_t q)
{
    RING_PUBLISH();
    if (q == IN_Q_RT) rl_r++;
    else if (q == IN_Q_USB) mi_r++;
    else in_dj.on = 0;
}
#ifdef MIDI_LAT
static void lat_note(const in_ev_t *e, uint32_t q)   /* a message is handed over: how long it waited */
{
    uint32_t now = fm1_ticks();                 /* (once: a render between two readings would move one of them) */
    uint32_t w, src = q == IN_Q_DIN ? 0u : q == IN_Q_RT ? 3u : 1u + (lat_mi[mi_r % MIQ] & 1u);
    if (q == IN_Q_DIN) w = (uint32_t)(uint16_t)((now >> 8) - lat_ts[(in_dj.end - 1u) % DIN_FIFO]) << 8;
    else w = now - (q == IN_Q_USB ? lat_mi[mi_r % MIQ] : lat_rl[rl_r % RTQ]);
    w = w / FM1_TICKS_PER_US / 16u;
    if (lat_n < LAT_N) {
        /* (the time from the timer: fm1_ms stands still while a long render keeps TIMER5 out) */
        static uint32_t ms, t0;
        if (!lat_n) ms = fm1_ms, t0 = now;
        while (now - t0 >= 1000u * FM1_TICKS_PER_US) ms++, t0 += 1000u * FM1_TICKS_PER_US;
        lat_log[lat_n][0] = ms << 16 | (w > 0xFFFFu ? 0xFFFFu : w);
        lat_log[lat_n++][1] = src << 24 | (uint32_t)e->st << 16 | (uint32_t)e->d1 << 8 | e->d2;
    }
}
#endif
static void in_midi_take(const hb_module_t *drawing)   /* drawing: the module whose draw() this is within, or 0 */
{
    in_ev_t e;
    uint32_t q, n = 0;
    /* (within a draw(): 32 at a time, then the arpeggio's tick and the screen, and the rest moments later; and only
     * while that module plays: the audio interrupt stops one that is too slow, hb_active = 0) */
    while ((!drawing || (n++ < 32u && hb_active == drawing)) && (q = in_next(&e)) != IN_Q_NONE) {
        uint32_t ty = e.st & 0xF0u;
        if (drawing && (ty == 0xC0u || (ty == 0xB0u && (e.d1 == 0u || e.d1 == 32u))) && !in_drops(e.st))
            return;
#ifdef MIDI_LAT
        lat_note(&e, q);
#endif
        in_pop(q);                              /* (before it is played: nothing plays it twice) */
        in_route(e);                            /* (MIDI THRU, MIDI CH, CC7 VOLUME, AFTERTOUCH, the synth) */
    }
    if (drawing)
        return;
    if (rt_lost) {
        rt_lost = 0;
        hb_log("MIDI clock: ticks lost");       /* (what follows it is behind until the next start) */
    }
    if (din_lost) {                             /* the jack sent more than its fifo holds while the main loop was away: a
                                                 * note's end may be among what went, so all that MIDI in holds ends */
        const hb_module_t *m = hb_active;
        uint32_t c, k;
        din_lost = 0;
        hb_log("MIDI IN: too much at once, notes ended");
        in_depth++;
        for (c = 0; m && c < 16u; c++) {
            for (k = 0; k < 128u; k++)          /* (each by its note-off: a synth with no midi() has no other, and not
                                                 * every one knows CC 123) */
                if (in_on[c][k >> 5] >> (k & 31u) & 1u) {
                    if (m->midi) m->midi(0x80u | c, k, 0);
                    else play_note(c, k, 0);
                    at_note_off(m, c, k);       /* (its pressure ends with it) */
                }
            if (m->midi && (!c || !opt_ch())) {
                m->midi(0xB0u | c, 64, 0);
                m->midi(0xB0u | c, 123, 0);
            }
        }
        in_depth--;
        memset(in_on, 0, sizeof in_on);
    }
}
/* lcd_idle: within the draw() of a synth with HB_F_DRAW_MIDI, while the LCD is sent to: MIDI in. What it draws from its
 * handlers does nothing (the transfer and the canvas are its draw()'s): the host sees it and has all drawn again
 * (idle_drew). For any other synth this is not called: its MIDI waits for draw()'s end, as it always has */
static const hb_module_t *in_drawing;
static void in_idle(void)
{
    uint32_t w, h;
    uint8_t hid;
#ifdef MIDI_LAT
    uint32_t t = fm1_ticks();
    if (t - lat_last > lat_gap) lat_gap = t - lat_last;
    lat_last = t;
    if (!(in_drawing->flags & HB_F_DRAW_MIDI))
        return;                                 /* (a test build: only how long it draws without a wait) */
#endif
    if (in_depth || (rl_r == rl_w && mi_r == mi_w && din_fr == din_fw && !in_dj.on))
        return;
    w = cv_w; h = cv_h; hid = scr_hidden;
    cv_w = cv_h = 0;                            /* (nothing drawn into the canvas either) */
    scr_hidden = hid ? hid : 2u;
    idle_in = 1;
    in_midi_take(in_drawing);
    idle_in = 0;
    scr_hidden = hid;
    cv_w = w; cv_h = h;
}
static void draw_top(int32_t oct);
/* the host's top line, twice a second (6 ms, 11 with the CPU busy): MIDI in within it as within the module's draw(),
 * then what is left, before the module draws */
static void in_top(const hb_module_t *m)
{
    if (m && m->flags & HB_F_DRAW_MIDI) {
        in_drawing = m;
        lcd_idle = in_idle;
    }
    draw_top(st.oct);
    lcd_sync();                                 /* (its pixels out: the wait is here, not in the module's first blit) */
    lcd_idle = 0;
    in_midi_take(0);
}
static void in_draw(const hb_module_t *m, uint32_t full)
{
#ifdef MIDI_LAT
    uint32_t t0 = lat_last = fm1_ticks(), t;
    lat_gap = lat_wait = 0;
    in_drawing = m;
    lcd_idle = in_idle;
#else
    if (m->flags & HB_F_DRAW_MIDI) {
        in_drawing = m;
        lcd_idle = in_idle;
    }
#endif
    m->draw(full);
    lcd_idle = 0;
#ifdef MIDI_LAT
    t = fm1_ticks();
    if (t - lat_last > lat_gap) lat_gap = t - lat_last;
    if (lat_n && t - lat_pass > 2000u * FM1_TICKS_PER_US && lat_dn < 512u) {
        uint16_t *d = lat_draw[lat_dn++];
        d[0] = (uint16_t)fm1_ms;
        d[1] = (uint16_t)((t - t0) / FM1_TICKS_PER_US / 16u);
        d[2] = (uint16_t)(lat_wait / FM1_TICKS_PER_US / 16u);
        d[3] = (uint16_t)(lat_gap / FM1_TICKS_PER_US / 16u);
        d[4] = (uint16_t)((t0 - lat_pass) / FM1_TICKS_PER_US / 16u);   /* (from the last draw()'s end) */
    }
    lat_pass = t;
#endif
}
