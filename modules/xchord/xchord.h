/* SPDX-License-Identifier: GPL-3.0-only */
/* FM1-xchord core: a chord / scale MIDI controller for the M-VAVE FM-1's 27 keys (F3 .. G5).
 * Platform-free (no HAL, no libc beyond what is written here): the standalone firmware, the
 * fm1-dock module and the host tests all build this same file.
 *
 *   xc_init(x, emit, ctx)        defaults; emit() receives every MIDI message (status, d1, d2)
 *   xc_key(x, k, down, vel, now) a note key (0 = F3 .. 26 = G5) pressed / released; vel 1..127 or 0
 *   xc_poll(x, now)              sends the strummed notes that are due (call it every few ms)
 *   xc_set_*()                   the global settings (mode, scale, root, channel, ...)
 *   xc_edit(x, field, delta)     the selected key's chord (the knobs)
 *   xc_led(x, k)                 a key's light: XC_LED_* (off, info, in scale, bright)
 *   xc_key_chord(x, ..)          the chord a key plays (notes, name, scale degree)
 *
 * Three modes:
 *   SCALE  every key in the scale is lit (the root bright) and plays the diatonic chord built on
 *          its own pitch; keys outside the scale are dark and send nothing.
 *   WHITE  the 16 white keys play the scale's diatonic chords in order from F3 (F3 = I, G3 = ii,
 *          ..., E4 = vii, F4 = I an octave up, ... G5 = ii); the 11 black keys are modifiers (xc_mod_of()).
 *   NOTES  as SCALE, but every lit key sends its own note alone (no chord, no per-key settings;
 *          only the global octave applies). Two or more keys pressed together show the chord they make
 *          (xc_notes_chord). */
#ifndef XCHORD_H
#define XCHORD_H
#include <stdint.h>

#define XC_NKEYS 27
#define XC_NWHITE 16
#define XC_KEY_BASE 53                 /* key 0 = F3 = MIDI 53 */
#define XC_MAXN 8                      /* notes in a chord, at most */
#define XC_QN 64                       /* strummed notes waiting */
#define XC_VERSION 3u                  /* 3 (0.4): sound, sync, bpm, seqcc appended; 2 (0.2) and 1 (0.1) still load */
#define XC_MAGIC 0x44524843u           /* "CHRD" */

enum { XC_MODE_SCALE, XC_MODE_WHITE, XC_MODE_NOTES, XC_NMODES };
enum { XC_TRIAD, XC_SIX, XC_SEVEN, XC_NINE, XC_ELEVEN, XC_ADD11, XC_NCPLX };
enum { XC_SUS_NONE, XC_SUS2, XC_SUS4, XC_NSUS };
enum { XC_UP, XC_DOWN };
enum { XC_VEL_KEYS, XC_VEL_FIXED, XC_VEL_RANDOM, XC_NVEL };   /* the velocity: the keys' own, fixed, random */
enum { XC_LED_OFF, XC_LED_INFO, XC_LED_SCALE, XC_LED_BRIGHT };  /* xc_led(): what a key's light says */
#define XC_LIGHT_MAX 4u                /* s.light: the in-scale keys' brightness 1..4 (the platform's levels) */
/* white mode modifiers (black keys) */
enum { XM_NONE, XM_TRIAD, XM_SEVEN, XM_NINE, XM_ELEVEN, XM_ADD11,
       XM_INV1, XM_INV2, XM_INV3, XM_OCT_DN, XM_OCT_UP, XM_CLEAR };
/* xc_edit fields */
enum { XE_CPLX, XE_INV, XE_OCT, XE_SUS };

#define XC_OCT_MAX 3                   /* every octave setting -3 .. +3 (0.4.2); the notes past MIDI's 0..127: a
                                        * chord drops them, a single note folds back by octaves */
typedef struct {                       /* one key's chord (stored) */
    uint8_t cplx, inv, sus;
    int8_t oct;                        /* -XC_OCT_MAX .. +XC_OCT_MAX (0.4.2: 3; before 2) */
} xc_keyset_t;

typedef struct {                       /* everything that is saved (fits the dock's 240-byte record) */
    uint32_t magic;
    uint16_t version, size;
    uint8_t mode, scale, root, chan;   /* chan 0..15 */
    uint8_t vel;                       /* the fixed velocity 1..127 (also for keys that sense none) */
    uint8_t strum, strum_dir;          /* ms between notes 0..60, XC_UP / XC_DOWN */
    uint8_t hold;                      /* chords stay after the keys are let go, until the next */
    int8_t goct;                       /* all chords -3 .. +3 octaves (OCT- / OCT+; 0.4.2, -2 .. +2 before) */
    uint8_t bt;                        /* standalone: Bluetooth 0 off, 1 peripheral, 2 central */
    uint8_t aud_off;                   /* 0.4.2: SEQ's AUDITION off (0: on, the default; a held step's K1 sounds) */
    uint8_t rsv1;
    uint8_t cc[4];                     /* the CC page's values */
    xc_keyset_t sk[XC_NKEYS];          /* SCALE mode: per key */
    xc_keyset_t wk[XC_NWHITE];         /* WHITE mode: per white key */
    /* version 2 (0.2): appended, so version 1's record is this one's start */
    uint8_t vmode;                     /* XC_VEL_* */
    uint8_t vlo, vhi;                  /* RANDOM: 1..127, vlo <= vhi */
    uint8_t light;                     /* the in-scale keys' brightness 1..XC_LIGHT_MAX */
    uint8_t preset;                    /* the current preset slot 0..XC_NPRESETS-1 (shown 1..) */
    uint8_t scheme;                    /* the screen's colours: 0 high contrast (default), 1 soft (0.1's) */
    uint8_t ccbank;                    /* PERFORMANCE's knobs: bank 0 A (cc[], ccnum[0..3]), 1 B (ccb[], ccnum[4..7]) */
    uint8_t rsv2;
    uint8_t ccnum[8];                  /* the CC numbers K1..K4 send, bank A then B (in the presets too) */
    uint8_t ccb[4];                    /* bank B's values (bank A's: cc[] above) */
    /* version 3 (0.4): appended */
    uint8_t sound;                     /* the preview sound: XC_SND_* (OFF: none) */
    uint8_t sync;                      /* the sequencer's clock: XC_SYNC_INT (bpm) / XC_SYNC_EXT (MIDI clock in) */
    uint8_t bpm;                       /* INT's tempo 40..240 */
    uint8_t seqcc;                     /* the CC number the steps' K4 values go out on (default 1, mod wheel) */
} xc_settings_t;
#define XC_SETTINGS_V1 196u            /* version 1's size (0.1) */
#define XC_SETTINGS_V2 216u            /* version 2's size (0.2 .. 0.3); version 3's: 220 */
enum { XC_SND_OFF, XC_SND_EPIANO, XC_SND_DUBSTAB, XC_SND_PAD, XC_NSND };
enum { XC_SYNC_INT, XC_SYNC_EXT };

/* the sequencer (0.4): 16 steps of 16th notes. A step plays one item of the K1 list (xc_seq_nitems): the scale's
 * 7 diatonic chords as WHITE mode builds them (I .. vii, with the step's own keyset: the black keys' modifiers),
 * then the scale's single notes over two octaves from the same tonic (the keyset's octave applies) */
#define XC_NSTEPS 16
#define XC_LEN_INF 17u                 /* len 1..16 steps, or INF: starts on its first pass, ends only at stop */
#define XC_CC_OFF 0xFFu                /* a step's cc: 0..127 sent with it, or none */
#define XC_SEQ_CHORDS 7u
#define XC_AUD_VOICE (XC_NKEYS + XC_NSTEPS)   /* 0.4.2: the held step's audition, apart from the steps' playing */
typedef struct {
    uint8_t on;                        /* plays (an off step keeps its contents) */
    uint8_t idx;                       /* the K1 list's item */
    uint8_t len, vel, cc;
    xc_keyset_t ks;
} xc_step_t;

/* a preset (0.2): the playing state SELECT recalls and SAVE stores, kept apart from the settings above (whose
 * copy of it is the state being played, autosaved) */
#define XC_NPRESETS 16
typedef struct {
    uint8_t used;                      /* 0: an empty slot */
    uint8_t mode, scale, root;
    xc_keyset_t sk[XC_NKEYS];
    xc_keyset_t wk[XC_NWHITE];
    uint8_t ccnum[8];                  /* the knobs' CC numbers, banks A and B */
    xc_step_t seq[XC_NSTEPS];          /* 0.4: the sequence (empty in a 0.3 slot) */
} xc_preset_t;
#define XC_PRESET_V3 184u              /* 0.2 .. 0.3's slot: this one without seq[] (16 of them: 2,944 B) */
/* the slots and the sequence played, packed for the flash (xc_store_pack): 0.4's record no longer fits the
 * standalone's one sector unpacked */
#define XC_STEP_PACKED 5u
#define XC_PRESET_PACKED (4u + 2u * (XC_NKEYS + XC_NWHITE) + 8u + XC_STEP_PACKED * XC_NSTEPS)   /* 178 */
#define XC_STORE_MAGIC 0x53504358u     /* "XCPS" */
#define XC_STORE_SIZE (8u + XC_STEP_PACKED * XC_NSTEPS + XC_PRESET_PACKED * XC_NPRESETS)        /* 2,936 */

typedef struct {
    uint8_t n;
    uint8_t note[XC_MAXN];             /* MIDI notes, low to high */
    uint8_t vel;
    uint8_t on;                        /* bit i: note[i] was sent (counted in ref) */
} xc_voice_t;

typedef struct {
    uint32_t due;
    uint8_t key, idx;
} xc_ev_t;

typedef void (*xc_emit_fn)(void *ctx, uint32_t st, uint32_t d1, uint32_t d2);

typedef struct {
    xc_settings_t s;
    uint32_t held;                     /* note keys held (bit k) */
    uint32_t sounding;                 /* keys whose chord sounds (held, or kept by HOLD) */
    xc_voice_t v[XC_NKEYS + XC_NSTEPS + 1];   /* voice id: a key 0..26, a step XC_NKEYS + s, the audition */
    uint8_t ref[128];                  /* how many sounding chords have each note */
    xc_ev_t q[XC_QN];
    uint32_t qn;
    uint8_t sent_chan;                 /* the channel the sounding notes went out on */
    /* WHITE mode: armed modifiers (tapped alone, for the next white key) */
    uint8_t armed;                     /* anything armed */
    int8_t arm_cplx;                   /* -1 none, else XC_* */
    int8_t arm_oct;                    /* steps */
    int8_t arm_inv;                    /* -1 none, else the inversion 0..3 (0: root position) */
    uint8_t arm_clear;
    uint32_t rng;                      /* RANDOM velocity's state (xc_seed) */
    uint8_t mods_held;                 /* modifier keys held now (count) */
    int8_t sel[XC_NMODES];             /* the selected key per mode (scale: key 0..26, white: 0..15) */
    int8_t last;                       /* the key last played / selected / changed (key 0..26), -1 none */
    uint32_t changed;                  /* settings changed (counter: the platform saves later) */
    uint32_t nkeys;                    /* NOTES mode: the keys sounding at the last press (the chord shown) */
    /* the sequencer (0.4) */
    xc_step_t seq[XC_NSTEPS];          /* the sequence played (a preset's, and autosaved with the slots) */
    uint32_t seq_changed;              /* the sequence changed (counter: the platform saves later) */
    uint8_t seq_run;                   /* running */
    uint8_t seq_armed;                 /* EXT: PLAY armed it (Start / Continue run it, Stop stops it) */
    int8_t seq_pos;                    /* the step playing now, -1 none */
    uint32_t seq_snd;                  /* steps whose voice sounds (bit s) */
    uint32_t seq_inf;                  /* INF steps started this run */
    int8_t aud_step;                   /* the step its own voice (XC_AUD_VOICE) auditions now, -1 none (0.4.2) */
    uint8_t aud_inf;                   /* the audition lasts until let go (INF), else until aud_end */
    uint32_t aud_end;
    uint16_t seq_rem[XC_NSTEPS];       /* clock ticks (24 ppqn) left of each step's voice; 0xFFFF: INF */
    uint32_t seq_tick;                 /* the next clock tick (6 a step) */
    uint32_t seq_acc, seq_ms;          /* INT: ms x bpm since the last tick, the last poll */
    xc_emit_fn emit;
    void *ctx;
} xc_t;

typedef struct {
    uint8_t n;
    uint8_t note[XC_MAXN];
    char name[24];                     /* "Dm9"; NOTES mode: the note, "F" */
    char full[32];                     /* "Dm9 /1 -1" */
    char deg[8];                       /* the scale degree: "i", "ii\xB0", "III+", "bv\xB0"; NOTES: "3", "b5" */
    char label[36];                    /* name and degree: "Dm9 (i)", "F (3)" */
} xc_chord_t;
#define XC_DEG_DIM "\xB0"              /* the degree sign (diminished), one byte (Latin-1) */

extern const char *const XC_NOTE[12];
extern const char *const XC_CPLX_NAME[XC_NCPLX];
extern const char *const XC_SUS_NAME[XC_NSUS];
uint32_t xc_nscales(void);
const char *xc_scale_name(uint32_t i);

void xc_defaults(xc_settings_t *s);
void xc_init(xc_t *x, xc_emit_fn emit, void *ctx);
int xc_load(xc_t *x, const void *p, uint32_t n);   /* 0: taken (checked, clamped), 1: taken from 0.1's
                                                    * version 1 (worth saving again), < 0: not taken */

void xc_key(xc_t *x, uint32_t k, int down, uint32_t vel, uint32_t now);
void xc_poll(xc_t *x, uint32_t now);
void xc_panic(xc_t *x);                            /* every chord off, CC 123, HOLD's chords dropped */

void xc_set_mode(xc_t *x, uint32_t mode);
void xc_set_scale(xc_t *x, uint32_t scale);
void xc_set_root(xc_t *x, uint32_t root);
void xc_set_chan(xc_t *x, uint32_t chan);
void xc_set_hold(xc_t *x, int on);
void xc_set_goct(xc_t *x, int oct);
void xc_set_vel(xc_t *x, uint32_t vel);           /* the fixed velocity 1..127 */
void xc_set_vmode(xc_t *x, uint32_t mode);         /* XC_VEL_* */
void xc_set_vrange(xc_t *x, uint32_t lo, uint32_t hi);   /* RANDOM's range (clamped 1..127, lo <= hi) */
void xc_set_light(xc_t *x, uint32_t light);        /* 1..XC_LIGHT_MAX */
void xc_seed(xc_t *x, uint32_t seed);              /* RANDOM's state (nonzero) */
uint32_t xc_velocity(xc_t *x, uint32_t keyvel);    /* what a press of velocity keyvel (0: not sensed) sends */
void xc_set_strum(xc_t *x, uint32_t ms, uint32_t dir);

void xc_preset_take(const xc_t *x, xc_preset_t *p);        /* the state into p (used) */
int xc_preset_load(xc_t *x, const xc_preset_t *p);         /* p (used) as the state, every note off first; 0 ok */
int xc_preset_same(const xc_t *x, const xc_preset_t *p);   /* the state is p's */

void xc_select(xc_t *x, uint32_t k);             /* key k (0..26) the knobs edit, if it can be */
void xc_select_step(xc_t *x, int d);               /* the next / previous selectable key */
int xc_selected_key(const xc_t *x);                /* key 0..26, -1 none */
void xc_edit(xc_t *x, uint32_t field, int delta);  /* the selected key's XE_* */
xc_keyset_t *xc_keyset(xc_t *x, uint32_t k);       /* key k's stored chord (0: none in this mode) */

int xc_playable(const xc_t *x, uint32_t k);        /* key k plays a chord in this mode */
int xc_is_white(uint32_t k);
int xc_white_index(uint32_t k);                    /* 0..15, -1 for a black key */
uint32_t xc_mod_of(uint32_t k);                    /* XM_* of a black key */
const char *xc_mod_name(uint32_t m);
uint32_t xc_led(const xc_t *x, uint32_t k);
int xc_key_chord(const xc_t *x, uint32_t k, xc_chord_t *c);   /* 0: k plays c */
/* NOTES mode (0.3): the chord the notes held make, named in this scale and root. Octave doublings count once;
 * the lowest note is the bass ("Am/C (v)"). One pitch class: the note and its degree ("F (3)"); a set no chord
 * matches: the note names from the bass up ("C C# D"), no degree. A root outside the scale: the degree a
 * semitone above flattened ("bVII"), else the one below sharpened. note[] need not be sorted; c->note gets the
 * distinct notes low to high (at most XC_MAXN). 0: c filled, -1: n == 0. */
int xc_detect(const xc_t *x, const uint8_t *note, uint32_t n, xc_chord_t *c);
int xc_notes_chord(const xc_t *x, xc_chord_t *c);  /* NOTES mode: 2+ keys at the last press, their chord (0) */
void xc_armed_text(const xc_t *x, char *b, uint32_t max);    /* "NEXT: 9 OCT-1" or "" */
int xc_any_sounding(const xc_t *x);

/* the sequencer (0.4). Timing: 24 clock ticks a quarter, 6 a step. INT: xc_poll counts them from the bpm; EXT:
 * xc_clock gets the MIDI real-time bytes. A step's voice ends exactly len steps after it began (before the notes
 * that tick starts), so a 16-step note ties into the next pass; INF sounds from its first pass to the stop. */
void xc_set_sync(xc_t *x, uint32_t sync);          /* XC_SYNC_*: the sequencer stops (EXT: disarmed) */
void xc_set_bpm(xc_t *x, uint32_t bpm);            /* 40..240 */
void xc_set_seqcc(xc_t *x, uint32_t num);          /* 0..127 */
void xc_seq_play(xc_t *x, uint32_t now);           /* PLAY: INT start / stop; EXT arm / disarm (disarm stops) */
void xc_seq_stop(xc_t *x);                         /* stopped: every step's voice off */
void xc_clock(xc_t *x, uint32_t st, uint32_t now); /* MIDI in 0xF8 clock, 0xFA start, 0xFB continue, 0xFC stop */
uint32_t xc_seq_nitems(const xc_t *x);             /* the K1 list's length: 7 chords + 2 octaves of notes + 1 */
int xc_step_chord(const xc_t *x, uint32_t s, xc_chord_t *c);   /* what step s plays (0) */
void xc_step_edit(xc_t *x, uint32_t s, uint32_t knob, int delta);   /* K1 item, K2 len (.. INF), K3 vel, K4 cc
                                                                     * (left of 0: off); the step turns on */
void xc_step_mod(xc_t *x, uint32_t s, uint32_t m); /* a black key's XM_* onto step s's keyset (it turns on) */
void xc_step_toggle(xc_t *x, uint32_t s);
void xc_step_set_len(xc_t *x, uint32_t s, uint32_t len);   /* 1..16, XC_LEN_INF (0.4.2: the end step); turns it on */
int xc_mod_lit(const xc_keyset_t *ks, uint32_t m); /* the keyset has modifier m (its black key glows) */
uint32_t xc_white_key(uint32_t w);                 /* white key w (0..15)'s key number (F3 = 0 .. G5 = 26) */
/* the audition (0.4.2; AUDITION on: s.aud_off 0): a step pressed while stopped, and every K1 change of a held step
 * (running too), sound on their own voice while held or for the step's length, whichever ends first; on 0 ends it */
void xc_step_audition(xc_t *x, uint32_t s, int on, uint32_t now);
void xc_set_audition(xc_t *x, int on);
void xc_steps_default(xc_step_t *st);              /* 16 empty steps (off, I, 1 step, 100, no CC) */
/* the flash's packed slots (xc_preset_t[XC_NPRESETS]) and sequence: XC_STORE_SIZE bytes */
void xc_store_pack(const xc_t *x, const xc_preset_t *pre, uint8_t *out);
int xc_store_unpack(xc_t *x, xc_preset_t *pre, const uint8_t *in, uint32_t n);   /* 0: taken */

#endif
