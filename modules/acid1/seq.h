/* SPDX-License-Identifier: GPL-3.0-only */
/* ACID1's sequencer: 8 patterns of 16 steps as the TB-303's, chained into 4 songs as its track mode (the TB-303
 * Owner's Manual, Roland 1981, for the behaviour only; no code of anyone's), its own tempo (INT) or MIDI clock (EXT,
 * 24 ppqn: 6 clocks a step). New code for this module. Plain C: no host calls, no allocation, no double.
 *
 * A step's pitch byte: bits 0-3 the key (0..12, C..C), bits 4-5 the octave (0 DOWN, 1 normal, 2 UP), bit 6 accent,
 * bit 7 slide. Its time: 0 note, 1 tie, 2 rest. The note played is 36 + 12 * (octave - 1) + key + transpose (C2 the
 * pattern's C), within 0..127.
 *
 * A song: up to 16 entries, each a pattern (0..7 here, 1..8 on the screen); in SONG mode each pattern plays its own
 * length and the next entry follows on the next step, the song looping to its start.
 *
 * Threads: seq_block(), seq_start(), seq_stop() and seq_clock() run in the audio interrupt only (render() and the
 * realtime MIDI the host hands the module just before it). The main loop writes the patterns, `next`, `src`,
 * `step_q16` (a byte or a word at a time), and the songs, `mode` and `song_pick` (only while stopped); it reads the
 * rest, the step sounding from `pos` alone. */
#pragma once
#include <stdint.h>

#define SEQ_STEPS 16u
#define SEQ_PATS 8u
#define SEQ_SONGS 4u
#define SEQ_SONG_MAX 16u
#define SEQ_KNOBS 9u                    /* the module's knobs, kept in the record before the sequencer's part */
#define SEQ_BPM_MIN 60u
#define SEQ_BPM_MAX 200u
#define SEQ_BPM_DEF 125u
#define SEQ_REC_SIZE (3u + SEQ_PATS + SEQ_PATS * SEQ_STEPS + SEQ_PATS * SEQ_STEPS / 4u)   /* 171: the patterns */
#define SEQ_REC2_SIZE (4u + SEQ_KNOBS + SEQ_REC_SIZE)                   /* 184: round 2's "ACD2" record */
#define SEQ_REC3_SIZE (SEQ_REC2_SIZE + SEQ_SONGS * 9u + 2u)             /* 222: "ACD3", with the songs */
#define SEQ_MAGIC2 0x32444341u          /* "ACD2" */
#define SEQ_MAGIC3 0x33444341u          /* "ACD3" */

#define SEQ_KEY(p) ((p) & 15u)
#define SEQ_OCT(p) (((p) >> 4) & 3u)
#define SEQ_ACC 0x40u
#define SEQ_SLIDE 0x80u
#define SEQ_PITCH(key, oct, acc, slide) ((uint8_t)((key) | (oct) << 4 | ((acc) ? SEQ_ACC : 0u) | ((slide) ? SEQ_SLIDE : 0u)))
enum { SEQ_NOTE = 0, SEQ_TIE = 1, SEQ_REST = 2 };
enum { SEQ_INT = 0, SEQ_EXT = 1 };
enum { SEQ_MPAT = 0, SEQ_MSONG = 1 };

typedef struct {
    uint8_t len;                        /* 1..16 */
    uint8_t pitch[SEQ_STEPS];
    uint8_t time[SEQ_STEPS];
} seq_pat_t;

typedef struct {                        /* what render() does at frame `off` of the block */
    uint16_t off;
    uint8_t on;                         /* 1: the gate up (or a slide to `note` if it is up already); 0: down */
    uint8_t note, acc;
} seq_ev_t;

typedef struct {
    seq_pat_t pat[SEQ_PATS];
    uint8_t song[SEQ_SONGS][SEQ_SONG_MAX];   /* pattern indices 0..7 */
    uint8_t song_len[SEQ_SONGS];        /* 0..16 */
    uint8_t mode;                       /* SEQ_MPAT / SEQ_MSONG (the main loop's, while stopped) */
    uint8_t song_pick;                  /* the song a start plays (the main loop's, while stopped) */
    uint8_t next;                       /* PATTERN mode: the pattern picked, from the start or the next pattern's end */
    uint8_t cur;                        /* the pattern playing */
    uint8_t src;                        /* SEQ_INT / SEQ_EXT */
    uint8_t bpm;                        /* INT's tempo (the main loop's: step_q16 follows it) */
    uint32_t step_q16;                  /* INT: frames a step, Q16 */
    /* the audio interrupt's */
    volatile uint16_t pos;              /* the step sounding: its pattern << 8 | its step (one halfword) */
    uint8_t song_cur, entry;            /* SONG mode: the song playing and its entry playing */
    uint8_t running, kick, step;
    uint8_t gate, note, off_pend, clk, pend;
    int8_t transpose;
    uint32_t t_next, t_off;             /* INT: the next step's start and the gate's end, Q16 frames from the block */
    uint32_t since;                     /* EXT: frames since the last clock */
} seq_t;

void seq_clear(seq_t *s);               /* 8 empty patterns, 4 empty songs, PATTERN mode, INT at 125 BPM, stopped */
void seq_factory(seq_t *s);             /* patterns 1-4 and song 1 (written for this module); the rest untouched */
void seq_demo_song(seq_t *s);           /* song 1 alone: 1-1-2-2-3-3-4-1 */
void seq_set_bpm(seq_t *s, uint32_t bpm);
void seq_start(seq_t *s, int from_top);
void seq_stop(seq_t *s);
void seq_clock(seq_t *s);               /* one F8 */
/* the gate events of the next n frames, in order of offset; returns their number (at most max) */
int seq_block(seq_t *s, uint32_t n, seq_ev_t *ev, int max);
/* the record: magic, the knobs (SEQ_KNOBS), the patterns, the tempo, the clock, the pattern picked, the songs, the
 * mode and the song picked: SEQ_REC3_SIZE bytes. Unpack takes "ACD3" (n SEQ_REC3_SIZE) or round 2's "ACD2"
 * (n SEQ_REC2_SIZE: its knobs and patterns, and the demo song); it checks every field and changes nothing (neither
 * s nor v) unless all are good (0: unpacked) */
void seq_rec_pack(const seq_t *s, const uint8_t *v, uint8_t *rec);
int seq_rec_unpack(seq_t *s, uint8_t *v, const uint8_t *rec, uint32_t n);
