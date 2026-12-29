/* SPDX-License-Identifier: GPL-3.0-only */
/* The groove song (groove.c; docs/GROOVE.md): clips, scenes and a chain, beside the tracker's patterns (tracker.h).
 * A module takes one or the other; both speak through tr_cb_t, with the same FX numbers.
 *
 *   clip    16 rows of one track, 64 bytes: a note clip (3 notes and a velocity a row) or an FX clip (2 FX a row)
 *   scene   for each track a note clip, an FX clip and a transpose; its length in rows
 *   chain   the song: scenes in order, each played 1..16 times with tracks muted, and up to 4 loops over it */
#ifndef GROOVE_H
#define GROOVE_H
#include <stdint.h>
#include "tracker.h"                            /* tr_cb_t, TR_OFF, TR_PC, TR_RPT, TR_SWG, TR_STARTED .. TR_OWN */

#ifndef GR_TRACKS
#define GR_TRACKS 5u
#endif
#ifndef GR_PITCHED
#define GR_PITCHED 4u                           /* tracks 0..GR_PITCHED-1 transpose; the others (drums) never do */
#endif
#ifndef GR_CLIPS
#define GR_CLIPS 255u                           /* the pool: ids 1..GR_CLIPS, 0 is no clip (an empty one) */
#endif
#ifndef GR_SCENES
#define GR_SCENES 64u
#endif
#ifndef GR_CHAIN
#define GR_CHAIN 128u
#endif
#define GR_LOOPS 4u
#define GR_ROWS 16u
#define GR_NOTES 3u
#define GR_FX 2u
#define GR_TIMES 16u                            /* an entry's times, a loop's passes, at most */
#define GR_MAGIC 0x31565247u                    /* "GRV1" */

typedef union {
    struct { uint8_t n[GR_NOTES], vel; } note[GR_ROWS];   /* as tr_cell_t's: n[0] 0 nothing, TR_OFF; vel 0: 100 */
    uint8_t fx[GR_ROWS][GR_FX][2];              /* as tr_cell_t's: CC / TR_PC / TR_RPT / TR_SWG, value */
    uint8_t b[64];
} gr_clip_t;
typedef struct {
    uint8_t note[GR_TRACKS], fx[GR_TRACKS];     /* clip ids, 0: none */
    int8_t semi[GR_PITCHED];                    /* added to the note clip's notes; one outside 1..127 is not played */
    uint8_t len, spare;                         /* rows, 1..GR_ROWS */
} gr_scene_t;
typedef struct { uint8_t scene, times, mute, spare; } gr_entry_t;   /* mute: bit t, track t strikes no note (its FX go on:
                                                 * its sound is right when it comes back) */
typedef struct { uint8_t first, last, times, spare; } gr_loop_t;    /* entries first..last, times passes in all; sorted,
                                                 * never overlapping */
typedef struct {
    uint32_t magic;
    uint8_t bpm, n_chain, n_loops, spare;
    gr_loop_t loop[GR_LOOPS];
    gr_entry_t chain[GR_CHAIN];
    gr_scene_t scene[GR_SCENES];
    gr_clip_t clip[GR_CLIPS];                   /* id i is clip[i - 1] */
} gr_song_t;

extern gr_song_t gr_song;
extern volatile uint8_t gr_run;

void gr_init(const hb_host_t *h, const tr_cb_t *cb, const uint8_t *ch);
void gr_new(void);                              /* an empty song: one empty scene */
int gr_check(void);                             /* 0: gr_song is sound (every id and count within its range); a song
                                                 * from outside is played only after this */
void gr_load(void);                             /* cb->load and gr_check, else a new one */
uint32_t gr_uses(uint32_t id);                  /* how many scene slots name a clip: an editor says so, or copies it */
/* the main loop's requests, taken at the next gr_begin() */
void gr_play(uint32_t entry);                   /* the song from an entry */
void gr_loop_scene(uint32_t scene);             /* one scene round and round */
void gr_halt(void);
/* taken where the scene playing ends (a scene sounds, or the song goes round) */
void gr_queue(uint32_t scene);                  /* this scene next, then round and round */
void gr_transpose(int32_t semi);                /* every pitched track by this much more, live (not in the song) */
/* render(), midi() and the main loop: as tr_begin, tr_step, tr_rt, tr_stop, tr_set_mask, tr_flush */
uint32_t gr_begin(void);
uint32_t gr_step(uint32_t k);
void gr_rt(uint32_t st);
void gr_stop(void);
void gr_set_mask(uint32_t m);
void gr_flush(void);
#endif
