/* SPDX-License-Identifier: GPL-3.0-only */
/* The input path's event and what the rest of dock.c calls before input.c (its stages and sinks) */
#ifndef DOCK_INPUT_H
#define DOCK_INPUT_H
#include <stdint.h>

enum { IN_KEY, IN_OUTER, IN_PAD, IN_CTRL, IN_KNOB, IN_MASTER, IN_STAGE, IN_MIDI, IN_DIN };   /* where an event comes from */
#define IN_OWN(src) ((src) < IN_MIDI)           /* the unit's own (LOCAL, MIDI CH's channel out), not MIDI in */
#define IN_NOKEY 0xFFu

typedef struct {
    uint8_t src;                                /* IN_* */
    uint8_t st, d1, d2;                         /* MIDI: the status (MIDI in: with its channel; the unit's own:
                                                 * channel 1, a pad's note 10), data 1, data 2 */
    uint8_t key;                                /* the key / outer key that made it (HELD's), IN_NOKEY: none */
    uint8_t ch;                                 /* the unit's own: the channel it goes out on */
    uint8_t sch;                                /* the unit's own notes: the synth's channel (key_ch: a band's part) */
} in_ev_t;

static void in_event(uint32_t src, uint32_t st_, uint32_t d1, uint32_t d2, uint32_t key, uint32_t ch);
static void in_route(in_ev_t e);
static void in_yield(void);
static int32_t in_tr(void);
static uint32_t h_key_note(uint32_t note, uint32_t k, uint32_t vel);   /* hb_host_t's (ASK, PUSH) */
static void h_play_entry(void (*play)(uint32_t note, uint32_t vel));
static void h_key_ch(uint32_t ch);
static void in_module_start(void);
static void in_ask_up(uint32_t k);
static void in_ask_settle(void);
static uint32_t in_asks(const hb_module_t *m);
static uint32_t in_local(void);
static void in_stage_boot(uint32_t safe);       /* the input stage (PLAY, hb_stage.h) */
static void in_stage_halt(void);
static void in_stage_off(void);
static void in_stage_poll(void);
#endif
