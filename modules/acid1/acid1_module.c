/* SPDX-License-Identifier: GPL-3.0-only */
/* ACID1: a TB-303-style bass line (dsp/acid_voice.c: the ATEK303 voice, Open303 with ATEK's oscillator, diode ladder
 * and analog extras) with a 16-step sequencer of its own (seq.c), as a fm1-dock module. One voice, last-note
 * priority: a note played while another is held slides to it without a new attack; letting go goes back to the newest
 * note still held. MIDI velocity >= 100 is accented; a panel key without force sensing (velocity 0 from the host)
 * plays as velocity 90, unaccented, as a plain step does.
 *
 * The panel is the module's (HB_F_PANEL). Four pages:
 *   always       KNOB1..4 CUTOFF, RESO, ENV MOD, DECAY; FX SAW / SQUARE; ARP all notes off (and stop);
 *                PLAY play / stop (from step 1; in SONG mode from the song's first entry); REC pattern write in /
 *                out (on the SEQ page in SONG mode: song write); SEQ the sequencer page in / out
 *   play         keys play (OCT- / OCT+ the octave); while the sequencer plays a key transposes it (C2 = none)
 *                SELECT ACCENT   ALGORITHM TUNING (+-12 st)   PRESETS SLIDE (EDIT held: EXTRAS)
 * "Step keys" are the 16 lower-row (white) keys F3 G3 A3 B3 C4 D4 E4 F4 G4 A4 B4 C5 D5 E5 F5 G5 (docs/panel.md);
 * fewer choices (8 patterns, 4 songs) are the first of them.
 *   SEQ page     SELECT TEMPO (60-200 BPM)   ALGORITHM PATTERN (1-8, changes at the pattern's end), in SONG mode
 *                the SONG (1-4, from the next start)   PRESETS LENGTH (1-16; PATTERN mode)
 *                step keys 1-8 pick the pattern (SONG mode: 1-4 the song)
 *                GLO the clock: INT / EXT (MIDI clock)   SEL the play mode: PATTERN / SONG (it stops first)
 *   song write   SELECT the entry (the last place, +, appends)   ALGORITHM the song   step keys 1-8 write pattern 1..8
 *                at the entry (overwrite, or append at +) and go on; EDIT held: step keys 1-4 pick the song
 *                ENV insert a copy of the entry (pattern 1 at +)   LFO delete the entry   EDIT held + LFO clear the
 *                song   REC or SEQ back to the SEQ page; MIDI Start and Continue are ignored on this page
 *   REC (write)  SELECT the step   ALGORITHM the pattern   PRESETS the length   SEQ the pass: pitch / time
 *                EDIT held: step keys 1-8 pick the pattern
 *                pitch pass: keys C4..C5 write the step's key (heard) and go on; DOWN (F#3 or OCT-), UP (G#3 or
 *                  OCT+), ACCENT (C#5 or ENV), SLIDE (D#5 or LFO) are toggled first and written with the key
 *                time pass: a step key moves the cursor; F#3 NOTE, G#3 TIE, A#3 REST, and on
 *   MIDI         CC 3 tuning, 5 slide time, 70 wave, 71 resonance, 72 decay, 74 cutoff, 75 env mod, 76 accent,
 *                77 extras (drift, DAC error, OTA and output saturation; 0 off), 64 sustain, 120 / 123 all off;
 *                FA start, FB continue, FC stop, F8 the clock in EXT (6 a step); a note while the sequencer plays
 *                transposes it; in SONG mode FA starts the picked song at entry 1, step 1, FB continues from the entry
 *                and the step where it stopped
 *   LEDs         (btn_leds, key_leds) dark: does nothing here; glow: does something here; lit: on. On the play
 *                page the step keys are the 303's step LEDs while a pattern or a song plays
 * The patterns, the songs, the tempo and the knobs are kept in the module's record ("ACD3", 222 bytes; round 2's
 * "ACD2" is read for its knobs and patterns, with the demo song added), saved when nothing sounds.
 * Threads: the main loop (note, cc, ui, draw) queues events and writes the patterns; render() takes the events, runs
 * the sequencer and the voice; realtime MIDI (HB_F_MIDI_RT) comes in the audio interrupt, just before render(). */
#include "hb_module.h"
#include "acid_voice.h"
#include "seq.h"

#define SR 44117.647f                           /* 24 MHz / 544 */
#define BLOCK 256u
#define OUT_GAIN 31900.0f                   /* the voice's about -1..1 to Q15: an accent at -6 dBFS (default panel) */
#define REC_SIZE SEQ_REC3_SIZE                  /* 222 bytes of the record's 240 */
#define OLD_MAGIC 0x31444341u                   /* round 1's "ACD1": 16 bytes, the knobs */
#define C_ACC HB_RGB(255, 200, 40)
#define C_WHITE 0xFFFFu
#define C_GREY HB_RGB(110, 110, 110)
#define C_DIM HB_RGB(50, 50, 50)
#define C_RED HB_RGB(230, 40, 40)
#define C_BLACK 0u
#define VR(x) (*(volatile __typeof__(x) *)&(x))  /* a field the other side writes */

enum { CTL_CUTOFF, CTL_RESO, CTL_ENVMOD, CTL_DECAY, CTL_ACCENT, CTL_TUNING, CTL_SLIDE, CTL_EXTRAS, CTL_WAVE, N_CTL };
static const uint8_t CTL_CC[N_CTL] = {74, 71, 75, 72, 76, 3, 5, 77, 70};
static const uint8_t CTL_PARAM[N_CTL] = {AC_CUTOFF, AC_RESONANCE, AC_ENVMOD, AC_DECAY, AC_ACCENT, AC_TUNING, AC_SLIDE,
                                         AC_EXTRAS, AC_WAVE};
_Static_assert(N_CTL == SEQ_KNOBS, "the record keeps N_CTL knobs");
static const uint8_t CTL_DEF[N_CTL] = {44, 64, 64, 51, 64, 64, 64, 64, 0};
static const char *const CTL_NAME[N_CTL] = {"CUTOFF", "RESO", "ENV MOD", "DECAY", "ACCENT", "TUNE", "SLIDE", "EXTRAS",
                                            "WAVE"};

static const hb_host_t *H;
static uint8_t v[N_CTL];                        /* the knobs */
static uint8_t rec[REC_SIZE];
static uint32_t dirty, t_save, edit_held;
static seq_t seq;

/* ---------------------------------------------------------------- the event ring: main loop -> render --- */
enum { EV_ON = 1, EV_OFF, EV_CTL, EV_PEDAL, EV_ALLOFF, EV_START, EV_STOP, EV_MODE };
#define RING 64u
static volatile uint32_t ring[RING];
static volatile uint32_t r_head;                /* written by the main loop only */
static volatile uint32_t r_tail;                /* written by render() only */
static void post(uint32_t kind, uint32_t a, uint32_t b)
{
    uint32_t h = r_head;
    if (h - r_tail >= RING)
        return;                                 /* full: dropped */
    ring[h & (RING - 1u)] = kind << 16 | (a & 0xFFu) << 8 | (b & 0xFFu);
    r_head = h + 1u;                            /* the entry first, then the index */
}

/* ---------------------------------------------------------------- the audio interrupt's side --- */
static ac_voice_t voice;
static float mono[BLOCK];
#define STACK 16
static struct { uint8_t note, acc, sus; } stk[STACK];
static int n_stk, cur_note = -1, pedal, seq_owns;
static volatile uint32_t playing;               /* the note sounding + 1 (0: none), for the screen */

static void stk_remove(int i)
{
    for (; i < n_stk - 1; i++)
        stk[i] = stk[i + 1];
    n_stk--;
}
static int stk_find(uint32_t note)
{
    int i;
    for (i = 0; i < n_stk; i++)
        if (stk[i].note == note)
            return i;
    return -1;
}
static void restack(void)                       /* the voice follows the newest note held */
{
    if (!n_stk) {
        if (cur_note >= 0)
            ac_gate(&voice, 0, cur_note, 0, 0);
        cur_note = -1;
    } else {
        int top = stk[n_stk - 1].note;
        if (top != cur_note)                    /* gate up: a new note; already up: a slide (no retrigger) */
            ac_gate(&voice, 1, top, stk[n_stk - 1].acc, 0);
        cur_note = top;
    }
    playing = (uint32_t)(cur_note + 1);
}
static void take(uint32_t e)
{
    uint32_t kind = e >> 16, a = e >> 8 & 0xFFu, b = e & 0xFFu;
    int i;
    switch (kind) {
    case EV_ON:
        if (seq.running) {                      /* the sequencer plays: the note transposes it (C2: none) */
            int32_t t = (int32_t)a - 36;
            seq.transpose = (int8_t)(t < -24 ? -24 : t > 24 ? 24 : t);
            break;
        }
        if ((i = stk_find(a)) >= 0)
            stk_remove(i);
        if (n_stk == STACK)
            stk_remove(0);                      /* full: the oldest goes */
        stk[n_stk].note = (uint8_t)a;
        stk[n_stk].acc = b >= 100u;             /* the accent: velocity 100 and up */
        stk[n_stk].sus = 0;
        n_stk++;
        restack();
        break;
    case EV_OFF:
        if ((i = stk_find(a)) >= 0) {
            if (pedal)
                stk[i].sus = 1;
            else
                stk_remove(i);
        }
        if (!seq_owns)
            restack();
        break;
    case EV_PEDAL:
        pedal = b >= 64u;
        if (!pedal) {
            for (i = n_stk - 1; i >= 0; i--)
                if (stk[i].sus)
                    stk_remove(i);
            if (!seq_owns)
                restack();
        }
        break;
    case EV_ALLOFF:
        seq_stop(&seq);
        n_stk = 0;
        restack();
        break;
    case EV_START:
        seq_start(&seq, (int)a);
        break;
    case EV_STOP:
        seq_stop(&seq);
        break;
    case EV_MODE:                               /* SEL: PATTERN / SONG, in the same event that stops the sequencer */
        seq_stop(&seq);
        seq.mode = (uint8_t)(b ? SEQ_MSONG : SEQ_MPAT);
        break;
    case EV_CTL:
        if (a < N_CTL)
            ac_set(&voice, CTL_PARAM[a], (float)b * (1.0f / 127.0f));
#ifdef AC_PROBE
        else if (a == 0xFFu)
            voice.probe = (int)b;
#endif
        break;
    default:
        break;
    }
}
static void voice_out(int32_t *out, uint32_t m)  /* m (<= BLOCK) frames of the voice, added */
{
    uint32_t i;
    if (!m)
        return;
    ac_render(&voice, mono, m);
    for (i = 0; i < m; i++) {
        float q = mono[i] * OUT_GAIN;
        int32_t s;
        if (!(q == q))                          /* NaN */
            q = 0.0f;
        q = q > 32767.0f ? 32767.0f : q < -32767.0f ? -32767.0f : q;
        s = (int32_t)q;
        out[0] += s;
        out[1] += s;
        out += 2;
    }
}
#ifdef HB_SIM
/* the harness only: each sequencer note's frame (since init), its distance from the last, the pattern.step sounding,
 * and the note, in the log: what sim/onsets.py measures in the WAV, from the sequencer's side */
static uint32_t sim_frames, sim_last, sim_hash = 2166136261u, sim_n;   /* every step line: a hash and a count */
static char *sim_u(char *q, uint32_t x)
{
    char b[10];
    int k = 0;
    do b[k++] = (char)('0' + x % 10u); while ((x /= 10u) && k < 10);
    while (k) *q++ = b[--k];
    *q = 0;
    return q;
}
static void sim_step(uint32_t f, uint32_t note)
{
    char t[80], *q = t;
    const char *s = "acid1 step f=";
    while (*s) *q++ = *s++;
    q = sim_u(q, f);
    *q++ = ' '; *q++ = 'd'; *q++ = '=';
    q = sim_u(q, f - sim_last);
    *q++ = ' '; *q++ = 'p'; *q++ = '=';
    q = sim_u(q, (seq.pos >> 8) + 1u);
    *q++ = '.';
    q = sim_u(q, (seq.pos & 255u) + 1u);
    *q++ = ' '; *q++ = 'n'; *q++ = '=';
    sim_u(q, note);
    sim_last = f;
    for (q = t; *q; q++)
        sim_hash = (sim_hash ^ (uint8_t)*q) * 16777619u;
    sim_n++;
    H->log(t);
}
#endif
static void render(int32_t *out, uint32_t n)
{
    uint32_t t = r_tail;
    while (t != r_head) {
        take(ring[t & (RING - 1u)]);
        t++;
        r_tail = t;
    }
    while (n) {
        uint32_t m = n > BLOCK ? BLOCK : n, pos = 0;
        seq_ev_t ev[8];
        int ne, k;
        if (seq.running && !seq_owns) {         /* the sequencer starts: the live notes go */
            n_stk = 0;
            restack();
            seq_owns = 1;
        }
        ne = seq_block(&seq, m, ev, 8);
        /* the block split at each event: a step starts on its own frame */
        for (k = 0; k < ne; k++) {
            uint32_t off = ev[k].off < m ? ev[k].off : m;
            if (off > pos) {
                voice_out(out + 2u * pos, off - pos);
                pos = off;
            }
            ac_gate(&voice, ev[k].on, ev[k].note, ev[k].acc, 0);
            playing = ev[k].on ? ev[k].note + 1u : 0u;
#ifdef HB_SIM
            if (ev[k].on)
                sim_step(sim_frames + off, ev[k].note);
#endif
        }
        voice_out(out + 2u * pos, m - pos);
#ifdef HB_SIM
        sim_frames += m;
#endif
        if (!seq.running && !seq.gate)
            seq_owns = 0;
        out += 2u * m;
        n -= m;
    }
}

#ifdef HB_PART
/* a pack may render this part on the second core (modules/lib/pack.c, PACK_CORE1): all that render() changes, kept
 * before the job and put back when core 1 did not finish it, so that the same block is made again from its start.
 * Both from the pack's render() only, with no job out (the main loop is held off: nothing else writes here) */
static struct {
    ac_voice_t voice;
    seq_t seq;
    __typeof__(stk) stk;
    int n_stk, cur_note, pedal, seq_owns;
    uint32_t playing, r_tail;
} kept;
void acid1_keep(void)
{
    uint32_t i;
    kept.voice = voice;
    kept.seq = seq;
    for (i = 0; i < STACK; i++) kept.stk[i] = stk[i];
    kept.n_stk = n_stk; kept.cur_note = cur_note; kept.pedal = pedal; kept.seq_owns = seq_owns;
    kept.playing = playing; kept.r_tail = r_tail;
}
void acid1_put_back(void)
{
    uint32_t i;
    voice = kept.voice;
    seq = kept.seq;
    for (i = 0; i < STACK; i++) stk[i] = kept.stk[i];
    n_stk = kept.n_stk; cur_note = kept.cur_note; pedal = kept.pedal; seq_owns = kept.seq_owns;
    playing = kept.playing; r_tail = kept.r_tail;
}
#endif

/* realtime MIDI, in the audio interrupt (HB_F_MIDI_RT); the rest in the main loop */
static void note(uint32_t ch, uint32_t key, uint32_t vel);
static void cc(uint32_t ch, uint32_t num, uint32_t val);
#ifdef HB_SIM
static void sim_cc(uint32_t num);
#endif
static uint32_t page;                           /* the page open (the main loop's; midi() reads it) */
enum { PG_PLAY, PG_SEQ, PG_WRITE, PG_SONGW };
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    switch (st) {
    case 0xF8u: seq_clock(&seq); return;
    case 0xFAu:                                 /* Start and Continue: not while a song is being written */
    case 0xFBu:
        if (VR(page) != PG_SONGW)
            seq_start(&seq, st == 0xFAu);
        return;
    case 0xFCu: seq_stop(&seq); return;
    default: break;
    }
    switch (st & 0xF0u) {
    case 0x90u: note(st & 15u, d1, d2); break;
    case 0x80u: note(st & 15u, d1, 0); break;
    case 0xB0u: cc(st & 15u, d1, d2); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- the main loop's side --- */
static uint32_t wpass, wcur, woct = 1, wacc, wsld, scur;
static uint32_t mode_want;                      /* SEL's play mode, ahead of seq.mode until render() takes EV_MODE */
static int32_t oct;
static uint8_t key_held[27];                    /* the note each panel key plays + 1 */

static void touch(void)
{
    dirty = 1;
    t_save = H->ms();
}
static void set_ctl(uint32_t k, int32_t val)
{
    if (val < 0) val = 0;
    if (val > 127) val = 127;
    v[k] = (uint8_t)val;
    post(EV_CTL, k, (uint32_t)val);
    touch();
}
static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    (void)ch;
    if (key > 127u)
        return;
    if (vel)
        post(EV_ON, key, vel);
    else
        post(EV_OFF, key, 0);
}
static void play_entry(uint32_t n, uint32_t vel) { note(0, n & 127u, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val)
{
    uint32_t k;
    (void)ch;
    if (num == 64u) { post(EV_PEDAL, 0, val); return; }
    if (num == 120u || num == 123u) { post(EV_ALLOFF, 0, 0); return; }
#ifdef AC_PROBE
    if (num == 119u) { post(EV_CTL, 0xFFu, val); return; }   /* measurement builds only: the voice's probe */
#endif
#ifdef HB_SIM
    if (num >= 115u && num <= 117u) { sim_cc(num); return; }  /* the harness only: power cycles (sim_cc) */
#endif
    for (k = 0; k < N_CTL; k++)
        if (CTL_CC[k] == num) {
            set_ctl(k, (int32_t)val);
            return;
        }
}

static int32_t clampi(int32_t x, int32_t lo, int32_t hi) { return x < lo ? lo : x > hi ? hi : x; }
static seq_pat_t *wpat(void) { return &seq.pat[seq.next]; }
static void w_next(void)                        /* the write cursor on, within the pattern's length */
{
    wcur = wcur + 1u >= wpat()->len ? 0 : wcur + 1u;
}
/* song write: the song picked and its entries (the sequencer is stopped on this page) */
static uint8_t *sw_song(void) { return seq.song[seq.song_pick & 3u]; }
static uint8_t *sw_len(void) { return &seq.song_len[seq.song_pick & 3u]; }
static void sw_insert(uint32_t at, uint32_t pat)   /* pat at `at` (0..len), the rest moved on; full: nothing */
{
    uint8_t *e = sw_song(), *n = sw_len();
    uint32_t i;
    if (*n >= SEQ_SONG_MAX || at > *n)
        return;
    for (i = *n; i > at; i--)
        e[i] = e[i - 1u];
    e[at] = (uint8_t)(pat & 7u);
    (*n)++;
}
static void sw_delete(uint32_t at)
{
    uint8_t *e = sw_song(), *n = sw_len();
    uint32_t i;
    if (at >= *n)
        return;
    for (i = at; i + 1u < *n; i++)
        e[i] = e[i + 1u];
    e[--(*n)] = 0;
    if (scur > *n)
        scur = *n;
}
/* the 16 steps (and the choices of 8 patterns, 4 songs) on the lower row, the "white" keys (docs/panel.md) */
static const uint8_t STEP_KEY[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};
static int step_of_key(uint32_t k)              /* the step 0..15, or -1 for an upper-row key */
{
    int i;
    for (i = 0; i < 16; i++)
        if (STEP_KEY[i] == k)
            return i;
    return -1;
}
/* the upper row's functions in pattern write: the pitch pass's toggles, the time pass's times */
enum { K_DOWN = 1, K_UP = 3, K_ACC = 20, K_SLD = 22, K_NOTE = 1, K_TIE = 3, K_REST = 5 };
#define PITCH_K0 7u                             /* the pitch pass's octave: C4 (key 7) .. C5 (key 19) */
static void key_down(uint32_t k, int32_t arg)
{
    uint32_t n;
    int s = step_of_key(k);
    if (page == PG_SEQ) {                       /* the keys choose: pattern 1-8, or in SONG mode song 1-4 */
        if (mode_want == SEQ_MSONG) {
            if (s >= 0 && s < (int)SEQ_SONGS) {
                seq.song_pick = (uint8_t)s;     /* from the next start */
                touch();
            }
        } else if (s >= 0 && s < (int)SEQ_PATS) {
            seq.next = (uint8_t)s;
            if (wcur >= wpat()->len)
                wcur = 0;
            touch();
        }
        return;
    }
    if (page == PG_SONGW) {                     /* the first 8 step keys: pattern 1..8 at the entry */
        uint8_t *len = sw_len();
        if (edit_held) {                        /* EDIT held: the first 4 pick the song */
            if (s >= 0 && s < (int)SEQ_SONGS) {
                seq.song_pick = (uint8_t)s;
                scur = 0;
                touch();
            }
            return;
        }
        if (s < 0 || s >= (int)SEQ_PATS)
            return;
        if (scur < *len)
            sw_song()[scur] = (uint8_t)s;
        else if (*len < SEQ_SONG_MAX)
            sw_insert(*len, (uint32_t)s);
        else
            return;
        scur = scur + 1u > *len ? *len : scur + 1u;     /* on: the next entry, or + */
        if (scur >= SEQ_SONG_MAX)
            scur = SEQ_SONG_MAX - 1u;                   /* full: no + */
        touch();
        return;
    }
    if (page == PG_WRITE) {
        seq_pat_t *p = wpat();
        if (edit_held) {                        /* EDIT held: the first 8 step keys pick the pattern to write */
            if (s >= 0 && s < (int)SEQ_PATS) {
                seq.next = (uint8_t)s;
                wcur = 0;
                touch();
            }
            return;
        }
        if (wcur >= p->len)
            wcur = 0;
        if (wpass == 0) {                       /* the pitch pass: the step is SELECT's */
            if (k == K_DOWN) { woct = woct == 0 ? 1 : 0; return; }
            if (k == K_UP) { woct = woct == 2 ? 1 : 2; return; }
            if (k == K_ACC) { wacc ^= 1u; return; }
            if (k == K_SLD) { wsld ^= 1u; return; }
            if (k < PITCH_K0 || k > PITCH_K0 + 12u)
                return;
            p->pitch[wcur] = SEQ_PITCH(k - PITCH_K0, woct, wacc, wsld);
            if (p->time[wcur] == SEQ_REST)      /* a pitch written to a rest makes it a note */
                p->time[wcur] = SEQ_NOTE;
            n = (uint32_t)(36 + 12 * ((int32_t)woct - 1) + (int32_t)(k - PITCH_K0));
            post(EV_ON, n, wacc ? 127u : 90u);  /* heard while the key is held */
            key_held[k] = (uint8_t)(n + 1u);
            woct = 1;
            wacc = wsld = 0;
        } else {                                /* the time pass: a step key moves the cursor */
            if (s >= 0) {
                if ((uint32_t)s < p->len)
                    wcur = (uint32_t)s;
                return;
            }
            if (k == K_NOTE) p->time[wcur] = SEQ_NOTE;
            else if (k == K_TIE) p->time[wcur] = SEQ_TIE;
            else if (k == K_REST) p->time[wcur] = SEQ_REST;
            else return;
        }
        w_next();
        touch();
        return;
    }
    n = (uint32_t)clampi(53 + 12 * oct + (int32_t)k, 0, 127);
    key_held[k] = (uint8_t)(n + 1u);
    post(EV_ON, n, arg > 0 ? (uint32_t)arg : 90u);   /* no force sensed: unaccented, as a plain step */
}
static void key_up(uint32_t k)
{
    if (key_held[k]) {
        post(EV_OFF, key_held[k] - 1u, 0);
        key_held[k] = 0;
    }
}
static void enc(uint32_t id, int32_t arg)
{
    seq_pat_t *p = wpat();
    switch (id) {
    case HB_ENC_KNOB1: set_ctl(CTL_CUTOFF, v[CTL_CUTOFF] + 2 * arg); return;
    case HB_ENC_KNOB2: set_ctl(CTL_RESO, v[CTL_RESO] + 2 * arg); return;
    case HB_ENC_KNOB3: set_ctl(CTL_ENVMOD, v[CTL_ENVMOD] + 2 * arg); return;
    case HB_ENC_KNOB4: set_ctl(CTL_DECAY, v[CTL_DECAY] + 2 * arg); return;
    default: break;
    }
    if (page == PG_PLAY) {
        if (id == HB_ENC_SELECT) set_ctl(CTL_ACCENT, v[CTL_ACCENT] + 4 * arg);
        else if (id == HB_ENC_ALGORITHM) set_ctl(CTL_TUNING, v[CTL_TUNING] + arg);
        else if (id == HB_ENC_PRESETS) {
            if (edit_held) set_ctl(CTL_EXTRAS, v[CTL_EXTRAS] + 4 * arg);
            else set_ctl(CTL_SLIDE, v[CTL_SLIDE] + 4 * arg);
        }
        return;
    }
    if (page == PG_SONGW) {
        if (id == HB_ENC_SELECT) {
            uint32_t n = *sw_len();
            scur = (uint32_t)clampi((int32_t)scur + arg, 0, (int32_t)(n < SEQ_SONG_MAX ? n : SEQ_SONG_MAX - 1u));
        } else if (id == HB_ENC_ALGORITHM) {
            seq.song_pick = (uint8_t)clampi(seq.song_pick + arg, 0, SEQ_SONGS - 1);
            scur = 0;
            touch();
        }
        return;
    }
    if (id == HB_ENC_SELECT) {
        if (page == PG_SEQ)
            seq_set_bpm(&seq, (uint32_t)clampi(seq.bpm + arg, SEQ_BPM_MIN, SEQ_BPM_MAX));
        else
            wcur = (uint32_t)clampi((int32_t)wcur + arg, 0, p->len - 1);
    } else if (id == HB_ENC_ALGORITHM) {
        if (page == PG_SEQ && mode_want == SEQ_MSONG)   /* the song: from the next start */
            seq.song_pick = (uint8_t)clampi(seq.song_pick + arg, 0, SEQ_SONGS - 1);
        else
            seq.next = (uint8_t)clampi(seq.next + arg, 0, SEQ_PATS - 1);
        if (wcur >= wpat()->len)
            wcur = 0;
    } else if (id == HB_ENC_PRESETS) {
        if (page == PG_SEQ && mode_want == SEQ_MSONG)
            return;
        p->len = (uint8_t)clampi(p->len + arg, 1, SEQ_STEPS);
        if (wcur >= p->len)
            wcur = p->len - 1u;
    } else
        return;
    touch();
}
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_ENC:
        enc(id, arg);
        return;
    case HB_EV_KEY_DOWN:
        if (id < 27u)
            key_down(id, arg);
        return;
    case HB_EV_KEY_UP:
        if (id < 27u)
            key_up(id);
        return;
    case HB_EV_BTN_DOWN:
        switch (id) {
        case HB_BTN_FX: set_ctl(CTL_WAVE, v[CTL_WAVE] >= 64u ? 0 : 127); break;
        case HB_BTN_EDIT: edit_held = 1; break;
        case HB_BTN_ARP: post(EV_ALLOFF, 0, 0); break;
        case HB_BTN_PLAY:
            if (page == PG_WRITE)
                page = PG_PLAY;
            else if (page == PG_SONGW)
                page = PG_SEQ;
            if (VR(seq.running))
                post(EV_STOP, 0, 0);
            else
                post(EV_START, 1, 0);
            break;
        case HB_BTN_REC:
            if (page == PG_WRITE)
                page = PG_PLAY;
            else if (page == PG_SONGW)
                page = PG_SEQ;
            else if (page == PG_SEQ && mode_want == SEQ_MSONG) {  /* song write */
                post(EV_STOP, 0, 0);
                page = PG_SONGW;
                scur = 0;
            } else {
                post(EV_STOP, 0, 0);
                page = PG_WRITE;
                wpass = 0;
                wcur = 0;
                woct = 1;
                wacc = wsld = 0;
            }
            break;
        case HB_BTN_SEQ:
            if (page == PG_WRITE) {
                wpass ^= 1u;
                wcur = 0;
            } else
                page = page == PG_SEQ ? PG_PLAY : PG_SEQ;   /* (from song write: back to the SEQ page) */
            break;
        case HB_BTN_GLO:
            if (page == PG_SEQ) {
                post(EV_STOP, 0, 0);
                seq.src = seq.src == SEQ_INT ? SEQ_EXT : SEQ_INT;
                touch();
            }
            break;
        case HB_BTN_SEL:
            if (page == PG_SEQ) {               /* PATTERN / SONG: render() stops, then switches, in one event */
                mode_want = mode_want == SEQ_MSONG ? SEQ_MPAT : SEQ_MSONG;
                post(EV_MODE, 0, mode_want);
                touch();
            }
            break;
        case HB_BTN_OCT_DOWN:
            if (page == PG_WRITE) { if (!wpass) woct = woct == 0 ? 1 : 0; }
            else if (page == PG_PLAY && oct > -2) oct--;
            break;
        case HB_BTN_OCT_UP:
            if (page == PG_WRITE) { if (!wpass) woct = woct == 2 ? 1 : 2; }
            else if (page == PG_PLAY && oct < 2) oct++;
            break;
        case HB_BTN_ENV:
            if (page == PG_WRITE) {
                if (!wpass) wacc ^= 1u;
            }
            else if (page == PG_SONGW) {        /* insert: a copy of the entry, pattern 1 at + */
                sw_insert(scur, scur < *sw_len() ? sw_song()[scur] : 0u);
                touch();
            }
            break;
        case HB_BTN_LFO:
            if (page == PG_WRITE) {
                if (!wpass) wsld ^= 1u;
            } else if (page == PG_SONGW) {
                if (edit_held) {                /* EDIT + LFO: the song cleared */
                    while (*sw_len())
                        sw_delete(0);
                    scur = 0;
                } else
                    sw_delete(scur);
                touch();
            }
            break;
        default: break;
        }
        return;
    case HB_EV_BTN_UP:
        if (id == HB_BTN_EDIT) edit_held = 0;
        return;
    default: return;
    }
}

/* ---------------------------------------------------------------- the screen --- */
static const char *const NN[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static uint32_t drawn_ok, drawn_box[8], drawn_head, drawn_strip, drawn_info, drawn_help;

static char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *put_i(char *p, int32_t x)
{
    uint32_t u;
    if (x < 0) { *p++ = '-'; x = -x; }
    u = (uint32_t)x;
    if (u >= 100u) *p++ = (char)('0' + u / 100u % 10u);
    if (u >= 10u) *p++ = (char)('0' + u / 10u % 10u);
    *p++ = (char)('0' + u % 10u);
    *p = 0;
    return p;
}
static char *put_note(char *p, uint32_t n)
{
    p = put_s(p, NN[n % 12u]);
    return put_i(p, (int32_t)(n / 12u) - 1);
}
static int32_t tune_st(uint32_t x)              /* the tuning as the voice has it, rounded to a semitone */
{
    int32_t d = (int32_t)x - 64;
    return d < 0 ? (d * 12 - 32) / 64 : (d * 12 + 31) / 63;
}
/* box k (0..7): its name, its value as text and a bar (bar: 0..127, -1 none) */
static void draw_box(uint32_t k, const char *name, const char *t, int32_t bar)
{
    static const int32_t X[4] = {4, 63, 122, 181};
    int32_t x = X[k & 3u], y = k < 4u ? 56 : 128;
    H->fill(x, y, 56, 64, C_BLACK);
    H->text(x, y, 56, 0, name, C_GREY, 1);
    H->text(x, y + 22, 56, 0, t, C_WHITE, 1);
    if (bar >= 0) {
        H->fill(x + 2, y + 46, 52, 6, C_DIM);
        H->fill(x + 2, y + 46, bar * 52 / 127, 6, C_ACC);
    }
}
static void draw_boxes(void)
{
    uint32_t k;
    for (k = 0; k < 8u; k++) {
        char t[12];
        const char *name;
        int32_t bar = -1;
        uint32_t val, sig;
        if (k < 4u || page == PG_PLAY) {
            val = v[k];
            name = CTL_NAME[k];
            if (k == CTL_TUNING) {
                char *q = t;
                int32_t st = tune_st(val);
                if (st > 0) *q++ = '+';
                q = put_i(q, st);
                put_s(q, " ST");
            } else if (k == CTL_EXTRAS && !val)
                put_s(t, "OFF");
            else
                put_i(t, (int32_t)val);
            bar = (int32_t)val;
            sig = 0;
        } else if (page == PG_SONGW) {
            static const char *const GN[4] = {"ENTRY", "SONG", "ENTRIES", "PATTERN"};
            uint32_t n = *sw_len();
            name = GN[k - 4u];
            switch (k) {
            case 4: val = scur + 1u; break;
            case 5: val = seq.song_pick + 1u; break;
            case 6: val = n; break;
            default: val = scur < n ? sw_song()[scur] + 1u : 0u; break;
            }
            if ((k == 4u && scur >= n) || (k == 7u && !val))
                put_s(t, k == 4u ? "+" : "-");
            else
                put_i(t, (int32_t)val);
            sig = page | (k == 4u && scur >= n) << 4;
        } else {
            static const char *const SN[4] = {"TEMPO", "PATTERN", "LENGTH", "CLOCK"};
            static const char *const WN[4] = {"STEP", "PATTERN", "LENGTH", "PASS"};
            uint32_t song = page == PG_SEQ && mode_want == SEQ_MSONG;
            name = page == PG_SEQ ? SN[k - 4u] : WN[k - 4u];
            if (song && k == 5u) name = "SONG";
            if (song && k == 6u) name = "ENTRIES";
            switch (k) {
            case 4: val = page == PG_SEQ ? seq.bpm : wcur + 1u; break;
            case 5: val = song ? seq.song_pick + 1u : seq.next + 1u; break;
            case 6: val = song ? seq.song_len[seq.song_pick & 3u] : wpat()->len; break;
            default: val = page == PG_SEQ ? seq.src : wpass; break;
            }
            if (k == 7u)
                put_s(t, page == PG_SEQ ? (val ? "EXT" : "INT") : (val ? "TIME" : "PITCH"));
            else
                put_i(t, (int32_t)val);
            sig = page | song << 4;
        }
        sig = 0x80000000u | sig << 12 | val;
        if (drawn_box[k] != sig) {
            draw_box(k, name, t, bar);
            drawn_box[k] = sig;
        }
    }
}
static void draw_song_strip(void)              /* song write: the entries as digits, the cursor red, + to append */
{
    const uint8_t *e = sw_song();
    uint32_t i, n = *sw_len(), sig = 2166136261u;
    for (i = 0; i < SEQ_SONG_MAX; i++)
        sig = (sig ^ (i < n ? e[i] + 1u : 0u)) * 16777619u;
    sig = (sig ^ n << 8 ^ scur << 16 ^ 0x5000000u) * 16777619u;
    if (sig == drawn_strip)
        return;
    drawn_strip = sig;
    H->fill(0, 24, 240, 22, C_BLACK);
    for (i = 0; i < SEQ_SONG_MAX; i++) {
        int32_t x = 1 + 15 * (int32_t)i;
        char d[2] = {i < n ? (char)('1' + e[i]) : '+', 0};
        if (i > n)
            break;
        if (i == scur)
            H->fill(x, 25, 13, 20, C_RED);
        H->text(x, 26, 13, 0, d, i == scur ? C_WHITE : i < n ? C_ACC : C_GREY, 1);
    }
}
static void draw_strip(uint32_t running, uint32_t pos)
{
    const seq_pat_t *p = &seq.pat[running ? (pos >> 8) & 7u : seq.next];
    uint32_t i, sig = 2166136261u, mark = page == PG_WRITE ? wcur : running ? (pos & 15u) : 99u;
    static uint32_t was_song;
    if (page == PG_SONGW) {
        draw_song_strip();
        was_song = 1;
        return;
    }
    if (was_song) {                             /* the song strip's digits away */
        H->fill(0, 24, 240, 22, C_BLACK);
        was_song = 0;
        drawn_strip = 0;
    }
    for (i = 0; i < SEQ_STEPS; i++)
        sig = (sig ^ p->pitch[i] ^ (uint32_t)p->time[i] << 8) * 16777619u;
    sig = (sig ^ p->len ^ mark << 8 ^ (uint32_t)(p - seq.pat) << 16) * 16777619u;
    if (sig == drawn_strip)
        return;
    drawn_strip = sig;
    for (i = 0; i < SEQ_STEPS; i++) {
        uint16_t c = C_BLACK;
        int32_t x = 1 + 15 * (int32_t)i;
        if (i < p->len)
            c = p->time[i] == SEQ_REST ? C_DIM : p->time[i] == SEQ_TIE ? C_GREY
                : (p->pitch[i] & SEQ_ACC) ? C_ACC : C_WHITE;
        H->fill(x, 26, 13, 12, c);
        if (i < p->len && (p->pitch[i] & SEQ_SLIDE))
            H->fill(x + 9, 26, 4, 12, C_RED);
        H->fill(x, 40, 13, 4, i == mark ? (page == PG_WRITE ? C_RED : C_ACC) : C_BLACK);
    }
}
/* ---------------------------------------------------------------- the LEDs (docs/panel.md) --- */
/* 0 dark (does nothing here), 2 the glow (does something here), 1 lit (its state is on). Set from draw() only, each
 * sent only when it changes (the caches; 0xFF: unknown, sent again), all off at release(). HOME is the host's. */
#define N_BTN 14u
#define N_KEY 27u
#define L_OFF 0u
#define L_ON 1u
#define L_GLOW 2u
static uint8_t btn_led[N_BTN], key_led[N_KEY];
static uint32_t lit_if(uint32_t on) { return on ? L_ON : L_GLOW; }
static void btn_leds(uint32_t running)
{
    uint8_t want[N_BTN];
    uint32_t i, w = page == PG_WRITE, pitch = w && !wpass, sw = page == PG_SONGW, sq = page == PG_SEQ;
    want[HB_BTN_FX] = (uint8_t)lit_if(v[CTL_WAVE] >= 64u);            /* SAW / SQUARE: lit on SQUARE */
    want[HB_BTN_ARP] = L_GLOW;                                        /* all notes off (and stop) */
    want[HB_BTN_PLAY] = (uint8_t)lit_if(running);
    want[HB_BTN_REC] = (uint8_t)lit_if(w || sw);
    want[HB_BTN_SEQ] = (uint8_t)lit_if(sq || (w && wpass));          /* the SEQ page; in write, the time pass */
    want[HB_BTN_SEL] = (uint8_t)(sq ? lit_if(mode_want == SEQ_MSONG) : L_OFF);
    want[HB_BTN_GLO] = (uint8_t)(sq ? lit_if(seq.src == SEQ_EXT) : L_OFF);
    want[HB_BTN_OCT_DOWN] = (uint8_t)(page == PG_PLAY ? lit_if(oct < 0) : pitch ? lit_if(woct == 0) : L_OFF);
    want[HB_BTN_OCT_UP] = (uint8_t)(page == PG_PLAY ? lit_if(oct > 0) : pitch ? lit_if(woct == 2) : L_OFF);
    want[HB_BTN_ENV] = (uint8_t)(pitch ? lit_if(wacc) : sw ? L_GLOW : L_OFF);   /* ACCENT; song write: insert */
    want[HB_BTN_LFO] = (uint8_t)(pitch ? lit_if(wsld) : sw ? L_GLOW : L_OFF);   /* SLIDE; song write: delete */
    want[HB_BTN_EDIT] = (uint8_t)(sq ? L_OFF : lit_if(edit_held));
    want[HB_BTN_SAVE] = L_OFF;
    for (i = 0; i < N_BTN; i++) {
        if (i == HB_BTN_HOME || want[i] == btn_led[i])
            continue;
        H->led(i, want[i]);
        btn_led[i] = want[i];
    }
}
/* the keys: one meaning per key on each page, and the LEDs show it.
 *   play page, playing      the steps on the lower row: the step sounding lit, note and tie steps glow (a tie holds a
 *                           note), rests and steps past the length dark; stopped: all dark
 *   SEQ page                the choice: patterns 1-8 (SONG mode songs 1-4) on the first lower-row keys glow, the one
 *                           picked lit (the choice is shown while playing too: the steps are the play page's)
 *   write, EDIT held        patterns 1-8, the one written lit
 *   write, pitch pass       the pitch octave C4..C5 glows, the step's pitch lit; DOWN UP ACCENT SLIDE (F#3 G#3 C#5 D#5)
 *                           glow, lit while set for the step at the cursor
 *   write, time pass        the steps as in play, the cursor lit; NOTE TIE REST (F#3 G#3 A#3) glow, the step's lit
 *   song write              patterns 1-8, the entry's lit (none at +); EDIT held: songs 1-4, the one picked lit */
static void steps_want(uint8_t *want, const seq_pat_t *p, uint32_t mark)
{
    uint32_t i;
    for (i = 0; i < SEQ_STEPS; i++)
        want[STEP_KEY[i]] = (uint8_t)(i == mark ? L_ON : i < p->len && p->time[i] != SEQ_REST ? L_GLOW : L_OFF);
}
static void choice_want(uint8_t *want, uint32_t n, uint32_t pick)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        want[STEP_KEY[i]] = (uint8_t)(i == pick ? L_ON : L_GLOW);
}
static void key_leds(uint32_t running, uint32_t pos)
{
    uint8_t want[N_KEY];
    uint32_t i;
    for (i = 0; i < N_KEY; i++)
        want[i] = L_OFF;
    if (page == PG_PLAY) {
        if (running)
            steps_want(want, &seq.pat[(pos >> 8) & 7u], pos & 15u);
    } else if (page == PG_SEQ) {
        if (mode_want == SEQ_MSONG)
            choice_want(want, SEQ_SONGS, seq.song_pick);
        else
            choice_want(want, SEQ_PATS, seq.next);
    } else if (page == PG_SONGW) {
        if (edit_held)
            choice_want(want, SEQ_SONGS, seq.song_pick);
        else
            choice_want(want, SEQ_PATS, scur < *sw_len() ? sw_song()[scur] : 99u);
    } else if (edit_held) {
        choice_want(want, SEQ_PATS, seq.next);
    } else {
        const seq_pat_t *p = wpat();
        uint32_t c = wcur < p->len ? wcur : 0u;
        if (!wpass) {
            for (i = 0; i <= 12u; i++)
                want[PITCH_K0 + i] = L_GLOW;
            want[PITCH_K0 + SEQ_KEY(p->pitch[c])] = L_ON;
            want[K_DOWN] = (uint8_t)lit_if(woct == 0);
            want[K_UP] = (uint8_t)lit_if(woct == 2);
            want[K_ACC] = (uint8_t)lit_if(wacc);
            want[K_SLD] = (uint8_t)lit_if(wsld);
        } else {
            steps_want(want, p, c);
            want[K_NOTE] = (uint8_t)lit_if(p->time[c] == SEQ_NOTE);
            want[K_TIE] = (uint8_t)lit_if(p->time[c] == SEQ_TIE);
            want[K_REST] = (uint8_t)lit_if(p->time[c] == SEQ_REST);
        }
    }
    for (i = 0; i < N_KEY; i++)
        if (want[i] != key_led[i]) {
            H->led(HB_LED_KEY(i), want[i]);
            key_led[i] = want[i];
        }
}
static void leds_unknown(void)                  /* a full redraw: every LED sent again */
{
    uint32_t i;
    for (i = 0; i < N_BTN; i++)
        btn_led[i] = 0xFFu;
    for (i = 0; i < N_KEY; i++)
        key_led[i] = 0xFFu;
}
static void leds_off(void)
{
    uint32_t i;
    for (i = 0; i < N_KEY; i++)
        H->led(HB_LED_KEY(i), L_OFF);
    for (i = 0; i < N_BTN; i++)
        if (i != HB_BTN_HOME)
            H->led(i, L_OFF);
    leds_unknown();
}
static void save_record(void)
{
    seq_rec_pack(&seq, v, rec);
    H->save(rec, REC_SIZE);
    dirty = 0;
}
static const char *help_line(uint32_t pg, uint32_t pass, uint32_t song)
{
    if (pg == PG_WRITE)
        return pass ? "STEP  F# NOTE G# TIE A# REST" : "C4-C5 F#DN G#UP C#ACC D#SLD";
    if (pg == PG_SONGW)
        return "KEYS 1-8 PAT  EDIT+KEY SONG";
    if (pg == PG_SEQ)
        return song ? "KEYS SONG  SEL PAT  REC SONG" : "KEYS PAT  SEL SONG  GLO CLK";
    return "SEQ PAGE  REC WRITE";
}
static void draw(uint32_t full)
{
    uint32_t pl = playing, running = VR(seq.running), pos = seq.pos, sig, k;
    uint32_t wr = page == PG_WRITE || page == PG_SONGW, song = mode_want == SEQ_MSONG;
    char t[32], *q;
    if (full || !drawn_ok) {
        H->fill(0, 0, 240, 240, C_BLACK);
        H->text(6, 4, 60, 0, "ACID1", C_ACC, 0);
        H->fill(0, 48, 240, 2, C_ACC);
        for (k = 0; k < 8u; k++)
            drawn_box[k] = 0;
        leds_unknown();                         /* the LEDs sent again */
        drawn_head = drawn_strip = drawn_info = drawn_help = 0;
        drawn_ok = 1;
    }
    /* the header: the wave, the clock (INT and its tempo; EXT alone: the clock is MIDI's), the song, the transport */
    sig = 0x80000000u | (v[CTL_WAVE] >= 64u) | seq.src << 1 | running << 2 | wr << 3 | song << 4 |
          (uint32_t)seq.song_pick << 5 | (seq.src == SEQ_INT ? (uint32_t)seq.bpm << 8 : 0u);
    if (sig != drawn_head) {
        H->fill(66, 4, 174, 18, C_BLACK);
        H->text(66, 4, 60, 0, v[CTL_WAVE] >= 64u ? "SQUARE" : "SAW", C_WHITE, 0);
        q = t;
        if (seq.src == SEQ_EXT)
            q = put_s(q, "EXT");
        else {
            q = put_s(q, "INT ");
            q = put_i(q, seq.bpm);
        }
        if (song) {
            q = put_s(q, " S");
            q = put_i(q, seq.song_pick + 1);
        }
        put_s(q, wr ? " REC" : running ? " PLAY" : " STOP");   /* "INT 200 S4 REC": 112 px of 114 */
        H->text(126, 4, 114, 0, t, running ? C_ACC : wr ? C_RED : C_GREY, 0);
        drawn_head = sig;
#ifdef HB_SIM
        H->log(t);                              /* the harness's record of the header */
#endif
    }
    draw_strip(running, pos);
    key_leds(running, pos);
    draw_boxes();
    /* the info line: the note sounding, or the step at the write cursor, or the song's entry */
    if (page == PG_SONGW) {
        uint32_t n = *sw_len();
        sig = 0x20000000u | scur << 16 | n << 8 | seq.song_pick << 4 | (scur < n ? sw_song()[scur] + 1u : 0u);
        q = put_s(t, "SONG ");
        q = put_i(q, seq.song_pick + 1);
        q = put_s(q, "  E");
        if (scur < n)
            q = put_i(q, (int32_t)scur + 1);
        else
            q = put_s(q, "+");
        q = put_s(q, "/");
        q = put_i(q, (int32_t)n);
        q = put_s(q, "  PAT ");
        if (scur < n)
            put_i(q, sw_song()[scur] + 1);
        else
            put_s(q, "-");
    } else if (page == PG_WRITE) {
        const seq_pat_t *p = wpat();
        uint32_t pb = p->pitch[wcur < p->len ? wcur : 0], tm = p->time[wcur < p->len ? wcur : 0];
        sig = 0x40000000u | wcur << 16 | pb << 8 | tm;
        q = put_s(t, "S");
        q = put_i(q, (int32_t)wcur + 1);
        q = put_s(q, " ");
        q = put_note(q, (uint32_t)(36 + 12 * ((int32_t)SEQ_OCT(pb) - 1) + (int32_t)SEQ_KEY(pb)));
        q = put_s(q, SEQ_OCT(pb) == 0 ? " DN" : SEQ_OCT(pb) == 2 ? " UP" : "");
        q = put_s(q, (pb & SEQ_ACC) ? " ACC" : "");
        q = put_s(q, (pb & SEQ_SLIDE) ? " SLD" : "");
        put_s(q, tm == SEQ_REST ? " REST" : tm == SEQ_TIE ? " TIE" : " NOTE");
    } else {
        int32_t tr = running ? VR(seq.transpose) : 0;
        sig = pl | (uint32_t)(tr + 64) << 8;
        q = t;
        *q = 0;
        if (pl)
            q = put_note(q, pl - 1u);
        if (tr) {
            q = put_s(q, "  TR ");
            if (tr > 0) *q++ = '+';
            put_i(q, tr);
        }
    }
    if (sig != drawn_info) {
        H->fill(0, 196, 240, 18, C_BLACK);
        H->text(4, 196, 232, 0, t, wr ? C_WHITE : C_ACC, 0);
        drawn_info = sig;
    }
    /* the help line */
    sig = page | wpass << 4 | song << 5 | 0x80000000u;
    if (sig != drawn_help) {
        H->fill(0, 216, 240, 22, C_BLACK);
        H->text(4, 216, 232, 0, help_line(page, wpass, song), C_DIM, 1);
        drawn_help = sig;
    }
    btn_leds(running);
    hb_key0(H, 53 + 12 * oct);
    /* the record, when nothing sounds */
    if (dirty && !running && !pl && !wr && H->ms() - t_save > 2000u)
        save_record();
}

/* the knobs, the patterns and the songs from the record: 3 "ACD3", 2 round 2's "ACD2" (the host gives a record back
 * only at the length it was saved with, so each is asked for at its own), 0 none good */
static int load_record(void)
{
    if (!H->load(rec, SEQ_REC3_SIZE) && !seq_rec_unpack(&seq, v, rec, SEQ_REC3_SIZE))
        return 3;
    if (!H->load(rec, SEQ_REC2_SIZE) && !seq_rec_unpack(&seq, v, rec, SEQ_REC2_SIZE))
        return 2;
    return 0;
}
static uint32_t rec_from;                       /* what init() loaded: 3 ACD3, 2 ACD2, 1 ACD1's knobs, 0 none */

#ifdef HB_SIM
/* the harness only (hbsim.py defines HB_SIM; never in a .dock): what a power cycle keeps, in the log.
 *   CC 117: release() and init(), as a power cycle (release saves what is not saved yet)
 *   CC 116: a record with one entry nibble of 9 saved, then the same: init() must refuse it (the factory content)
 *   CC 115: the state saved as a round 2 "ACD2" record (184 bytes), then the same: its knobs and patterns kept */
static int init(const hb_host_t *h);
static void release(void);
static uint32_t fnv(const uint8_t *p, uint32_t n)
{
    uint32_t x = 2166136261u;
    while (n--)
        x = (x ^ *p++) * 16777619u;
    return x;
}
static void sim_report(void)
{
    uint8_t r[SEQ_REC3_SIZE];
    uint32_t p, i;
    seq_rec_pack(&seq, v, r);
    H->log_u32("acid1 rec: the whole pack's hash ", fnv(r, SEQ_REC3_SIZE));
    H->log_u32("acid1 rec: knobs + patterns hash ", fnv(r + 4, SEQ_REC2_SIZE - 4u));
    H->log_u32("acid1 rec: songs + mode hash ", fnv(r + SEQ_REC2_SIZE, SEQ_REC3_SIZE - SEQ_REC2_SIZE));
    H->log_u32("acid1 rec: song 1 length ", seq.song_len[0]);
    for (p = 0; p < 4u; p++) {                  /* rests, slides + ties, DOWN/UP notes, accents */
        const seq_pat_t *q = &seq.pat[p];
        uint32_t re = 0, st = 0, oc = 0, ac = 0;
        for (i = 0; i < q->len; i++) {
            re += q->time[i] == SEQ_REST;
            st += q->time[i] == SEQ_TIE || (q->time[i] == SEQ_NOTE && (q->pitch[i] & SEQ_SLIDE));
            oc += q->time[i] == SEQ_NOTE && SEQ_OCT(q->pitch[i]) != 1u;
            ac += q->time[i] == SEQ_NOTE && (q->pitch[i] & SEQ_ACC);
        }
        H->log_u32("acid1 pattern 1-4 (n, rests, slides+ties, DN/UP, accents) ",
                   (p + 1u) << 28 | re << 24 | st << 16 | oc << 8 | ac);
    }
}
static void sim_cc(uint32_t num)
{
    const hb_host_t *h = H;
    H->log_u32("acid1 power cycle, CC ", num);
    sim_report();
    if (num != 117u) {
        seq_rec_pack(&seq, v, rec);
        if (num == 116u)
            rec[SEQ_REC2_SIZE + 1u] = 0x99u;    /* song 1's entries 1 and 2: pattern 9 */
        else {
            rec[3] = (uint8_t)(SEQ_MAGIC2 >> 24);
        }
        H->save(rec, num == 116u ? SEQ_REC3_SIZE : SEQ_REC2_SIZE);
        dirty = 0;
    }
    release();
    init(h);
}
#endif

static int init(const hb_host_t *h)
{
    uint32_t k;
    H = h;
    r_head = r_tail = 0;
    n_stk = 0;
    cur_note = -1;
    pedal = 0;
    playing = 0;
    seq_owns = 0;
    ac_init(&voice, SR);
    seq_clear(&seq);
    rec_from = load_record();
    if (!rec_from) {                            /* none, or none good: the factory's patterns and song */
        struct { uint32_t magic; uint8_t v[N_CTL]; uint8_t pad[3]; } old;
        seq_clear(&seq);
        seq_factory(&seq);
        for (k = 0; k < N_CTL; k++)
            v[k] = CTL_DEF[k];
        if (!H->load(&old, sizeof old) && old.magic == OLD_MAGIC) {   /* round 1's record: its knobs */
            rec_from = 1;
            for (k = 0; k < N_CTL; k++)
                if (old.v[k] <= 127u)
                    v[k] = old.v[k];
        }
    }
    for (k = 0; k < N_CTL; k++)
        post(EV_CTL, k, v[k]);
    dirty = 0;
    edit_held = 0;
    page = PG_PLAY;
    wpass = wcur = 0;
    woct = 1;
    wacc = wsld = 0;
    scur = 0;
    oct = 0;
    for (k = 0; k < 27u; k++)
        key_held[k] = 0;
    mode_want = seq.mode;
    leds_unknown();
    drawn_ok = 0;
    hb_play_entry(H, play_entry);
    H->log("acid1: TB-303-style bass and sequencer (ATEK303 voice, Open303)");
#ifdef HB_SIM
    H->log_u32("acid1 rec: loaded (3 ACD3, 2 ACD2, 1 ACD1 knobs, 0 factory) ", rec_from);
    H->log_u32("acid1 header width (of 114) ", (uint32_t)H->text_w(0, "INT 200 S4 REC"));
    for (k = 0; k < 8u; k++)                    /* the help lines' widths (of 232) */
        H->log_u32("acid1 help width (of 232) ", (uint32_t)H->text_w(0, help_line(k >> 1 & 3u, k & 1u, k & 1u)));
    sim_report();
#endif
    return 0;
}
static void release(void)                       /* switched away: what was not saved yet is (the sound is cut) */
{
    post(EV_ALLOFF, 0, 0);
    leds_off();
#ifdef HB_SIM
    H->log_u32("acid1 steps so far ", sim_n);  /* the step lines' count and hash: a script's sequence in one line */
    H->log_u32("acid1 steps hash ", sim_hash);
#endif
    if (dirty)
        save_record();
}

HB_DESC = {HB_ABI, "ACID1", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT, midi};
