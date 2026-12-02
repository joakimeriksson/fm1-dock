/* SPDX-License-Identifier: GPL-3.0-only */
/* An input stage (hb_module.h "Input stages"): an add-on in the input path (docs/INPUT-PLAN.md 10), between
 * TRANSPOSE and what the synth gets: PLAY's arpeggiator, sequencer and scale lock. It runs in place from flash, in
 * the main loop only, with RAM of its own (HB_ST_RAM, 1 KiB), and keeps its values and anything else (a pattern) in
 * its own settings record (load / save, up to 240 bytes).
 *
 * The host gives it the unit's own notes as they go down and up (the keys, the SMK-37's outer keys, an HB_F_ASK
 * synth's keys; not MIDI in, not pads): key() answers with the note to play, or -1 when it takes the key (an
 * arpeggio plays from what it holds). What it plays it plays with host->play(), from tick(): to the synth (its
 * note(), or an ASK synth's play entry, so a panel synth plays it as its own key) and MIDI out as the keys would.
 * stop() ends what it plays now (the synth changes, LOCAL, MIDI CH); it may play on from its next step. */
#ifndef HB_STAGE_H
#define HB_STAGE_H
#include <stdint.h>
#include "hb_module.h"                          /* hb_fx_param_t: a value's name, range, start, step, unit */

#define HB_ST_MAGIC 0x54534248u                 /* "HBST" */
#define HB_ST_ABI   3u                          /* 2: toggle(); 3: channels (play_ch, ch) */
#define HB_ST_PARAMS 16u                        /* the lines of its page, at most */

#define HB_ST_LINE 0xFFu                        /* show()'s k for what its line in OPTIONS says ("ARP UP", "OFF") */
enum { HB_ST_SRC_KEYS = 0, HB_ST_SRC_OUTER = 1 };
enum {                                          /* toggle()'s what: HOME held + a button, on the panel */
    HB_ST_T_ARP = 0,                            /* + ARP: the arpeggio on / off */
    HB_ST_T_REC,                                /* + REC: record a new sequence; again: play it */
    HB_ST_T_PLAY,                               /* + PLAY: the sequence plays / stops */
    HB_ST_T_REST                                /* + SEQ: while recording, a rest */
};   /* key()'s src: the keys (an ASK synth's too), the outer keys */

typedef struct {
    void (*play)(uint32_t note, uint32_t vel); /* vel 0: let go. Every note it starts it must end (stop() too) */
    uint32_t (*ms)(void);                       /* ms since power-on */
    int  (*load)(void *p, uint32_t n);          /* its record: 0 loaded */
    void (*save)(const void *p, uint32_t n);    /* (kept in flash when nothing plays, as a synth's) */
    uint32_t (*can_play)(void);                 /* 1: play() reaches the synth now (0: a panel synth without a play
                                                 * entry, or a RAW one: take no keys then, only change them) */
    void (*redraw)(void);                       /* its values changed by themselves (REC's steps): the page again */
    /* channels (ABI 3): a synth of parts (hb_host_t.key_ch) hears each part on its own channel (0 for any other
     * synth). ch(): in key(), the channel of the note it is given (a key let go: the one it went down on); else the
     * channel the keys play on now. play_ch(): a note on channel ch (play(): on the keys' channel now) */
    uint32_t (*ch)(void);
    void (*play_ch)(uint32_t ch, uint32_t note, uint32_t vel);
} hb_stage_host_t;

typedef struct {
    uint32_t magic, abi;                        /* HB_ST_MAGIC, HB_ST_ABI */
    const char *name;                           /* its line in OPTIONS */
    uint32_t n_params;                          /* its page's lines, 1..HB_ST_PARAMS */
    const hb_fx_param_t *params;
    int  (*init)(const hb_stage_host_t *h);     /* at boot: its .data copied, .bss cleared; 0 ready */
    int32_t (*get)(uint32_t k);                 /* value k (it keeps them) */
    void (*set)(uint32_t k, int32_t v);         /* value k, within its range: the player turned it */
    void (*sel)(uint32_t k);                    /* SEL on line k (0: none: the value goes back to its start) */
    void (*show)(uint32_t k, int32_t v, char *out);   /* value k as text, up to 11 characters (out[0] 0: the number) */
    int32_t (*key)(uint32_t note, uint32_t vel, uint32_t src);   /* a note goes down (vel > 0) / up: what to play, -1 taken */
    void (*tick)(uint32_t ms);                  /* every pass of the main loop */
    void (*clock)(uint32_t st);                 /* MIDI clock and transport from any input (F8 FA FB FC), in order */
    void (*stop)(void);                         /* end what it plays now */
    void (*toggle)(uint32_t what, char *say);   /* HB_ST_T_*; say: what it did, up to 11 characters ("ARP UP"). 0: none */
} hb_stage_t;

#ifdef __APPLE__                                /* (a test on a Mac: no such section there) */
#define HB_STAGE const hb_stage_t hb_module __attribute__((used))
#else
#define HB_STAGE const hb_stage_t hb_module __attribute__((section(".hb_desc"), used))
#endif

#endif
