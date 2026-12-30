/* SPDX-License-Identifier: GPL-3.0-only */
/* The tracker: a song of patterns played on a few tracks, a row a 16th, from the audio interrupt, with its page (edit,
 * song view, save). Packs play their parts with it (modules/lib/pack.c); a module can host it too (VARIA). What it
 * plays goes to the module through callbacks, and out over MIDI on each track's channel. docs/TRACKER.md says how to
 * use it.
 *
 * Its size is set when it is built (the defaults are a pack's: its song is the "PKS2" layout, 8024 bytes with the
 * words as written, 7448 without; a song saved without them loads too):
 *   TR_TRACKS  tracks (4)            TR_PATS  patterns (16)        TR_ROWS  rows a pattern, at most (16)
 *   TR_ORDER   places in the song (128)                           TR_NOTES notes a cell, a chord (3)
 *   TR_FX      FX slots a cell (1): each a CC or a program change  TR_WORDS lines of words (24; 0 none)
 *   TR_TEXT    the words as written too, for the part's screen (1; 0 none)
 *   TR_MAGIC   the song's magic ("PKS2"); a module with another layout gives its own
 * A module builds tracker.c with the same values as the files that include this header (module.cfg cflags). */
#ifndef TRACKER_H
#define TRACKER_H
#include <stdint.h>
#include "hb_module.h"

#ifndef TR_TRACKS
#define TR_TRACKS 4u
#endif
#ifndef TR_PATS
#define TR_PATS 16u
#endif
#ifndef TR_ROWS
#define TR_ROWS 16u
#endif
#ifndef TR_ORDER
#define TR_ORDER 128u
#endif
#ifndef TR_NOTES
#define TR_NOTES 3u
#endif
#ifndef TR_FX
#define TR_FX 1u
#endif
#ifndef TR_WORDS
#define TR_WORDS 24u
#endif
#define TR_WLEN 48u
#ifndef TR_TEXT
#define TR_TEXT 1
#endif
#define TR_TLEN 24u                             /* a line as written, its NUL in it */
#ifndef TR_MAGIC
#define TR_MAGIC 0x32534B50u                    /* "PKS2" */
#endif
#define TR_OFF 0xFFu                            /* a cell's n[0]: OFF (0: nothing, the note before goes on) */
#define TR_PC 128u                              /* an FX's CC number: a program change (its value the program) */
/* Song timing metadata, first row of an FX-only setup. A valid marker
 * opts in to immediate setup and carries hundredths of a BPM (0..99).
 * Older readers ignore the tag. Never forward it as a MIDI controller. */
#define TR_FAST 132u
#define TR_TIMED 255u
static inline uint32_t tr_increment(uint32_t bpm, uint32_t fine)
{
    /* The existing clock uses 1024 units/BPM. Keep its residual and swing. */
    return bpm * 1024u + (fine < 100u && bpm < 240u ? (fine * 1024u + 50u) / 100u : 0u);
}

#define TR_RPT 129u                             /* an FX's CC number: a repeat: the track's notes struck again every
                                                 * value clocks (6 a row: 3 32nds, 2 triplets, 4 16th triplets), while
                                                 * they last; 0 stops it */
#define TR_SWG 130u                             /* an FX's CC number: swing, every track's, from this row: the odd
                                                 * rows late, value % of a row pair the even row lasts (50 straight ..
                                                 * 75; 67 a triplet feel); on the tracker's own clock (by MIDI clock:
                                                 * whole clocks, 58 or 67) */

typedef struct { uint8_t n[TR_NOTES], vel; uint8_t fx[TR_FX][2]; } tr_cell_t;   /* fx[k]: 0 none, 1..127 that CC,
                                                 * TR_PC a program change, TR_RPT a repeat; and its value */
typedef struct {
    uint32_t magic;
    uint8_t bpm, n_order, w_part, n_words;      /* w_part: the part (track) the words are for, 0xFF none */
    uint8_t len[TR_PATS], order[TR_ORDER];
    tr_cell_t c[TR_PATS][TR_ROWS][TR_TRACKS];
#if TR_WORDS
    char words[TR_WORDS][TR_WLEN];              /* NUL-padded; the first n_words of them */
#if TR_TEXT
    char text[TR_WORDS][TR_TLEN];               /* each as written (NUL-padded): empty in a song saved without */
#endif
#endif
} tr_song_t;

typedef struct {
    void (*note)(uint32_t tr, uint32_t note, uint32_t vel);   /* (audio interrupt) a track's note; vel 0: let go */
    void (*fx)(uint32_t tr, uint32_t cc, uint32_t val);       /* (audio interrupt) a CC (cc 1..127) or a program
                                                 * change (cc TR_PC), before the row's notes */
    void (*tick)(void);                         /* (audio interrupt) each clock the tracker makes itself (6 a row) */
    const char *(*name)(uint32_t tr);           /* (main loop) a track's name on the page; 0: TRACK n */
    int (*load)(void *p, uint32_t n);           /* the song from flash (0: loaded, n bytes as saved); 0: none */
    int (*save)(const void *p, uint32_t n);     /* to flash (0: kept); 0: none */
} tr_cb_t;

extern tr_song_t tr_song;
extern volatile uint8_t tr_run;                 /* playing */
extern uint8_t tr_e_tr;                         /* the track the cursor is on (the keys' part) */

/* init(): h, the callbacks, each track's MIDI channel (0..15), the page's top row (0: the whole screen) */
void tr_init(const hb_host_t *h, const tr_cb_t *cb, const uint8_t *ch, uint32_t y0);
void tr_load(void);                             /* the song (cb->load), else a new one */
void tr_set_mask(uint32_t m);                   /* the tracks that play (bit t) */
/* render(): tr_begin once a block (what the page asked: started / stopped; TR_OWN: on its own clock), then tr_step
 * for each piece: it plays the rows due and returns the frames to render before the next (at most k) */
#define TR_STARTED 1u
#define TR_STOPPED 2u
#define TR_OWN 4u
uint32_t tr_begin(void);
uint32_t tr_step(uint32_t k);
void tr_rt(uint32_t st);                        /* MIDI clock, start, continue, stop (audio interrupt) */
void tr_stop(void);                             /* (audio interrupt) */
void tr_key(uint32_t ch, uint32_t key, uint32_t vel);   /* a key on channel ch (editing: it writes the cell) */
void tr_ui(uint32_t ev, int32_t arg);           /* the page's controls (docs/TRACKER.md) */
void tr_draw(uint32_t full);                    /* the page */
uint32_t tr_buttons(uint32_t *lit);             /* the page's buttons that do something now (bit id), *lit those lit
                                                 * (PLAY playing, REC editing, GLO the song): for a host of its own lights */
void tr_flush(void);                            /* what it played, out over MIDI (main loop: before and after drawing) */

#endif
