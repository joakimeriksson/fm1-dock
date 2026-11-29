/* SPDX-License-Identifier: GPL-3.0-only */
/* The input path's event and what the rest of dock.c calls before input.c (its stages and sinks) */
#ifndef DOCK_INPUT_H
#define DOCK_INPUT_H
#include <stdint.h>

enum { IN_KEY, IN_OUTER, IN_PAD, IN_CTRL, IN_KNOB, IN_MASTER, IN_MIDI, IN_DIN };   /* where an event comes from */
#define IN_OWN(src) ((src) < IN_MIDI)           /* the unit's own (LOCAL, MIDI CH's channel out), not MIDI in */
#define IN_NOKEY 0xFFu

typedef struct {
    uint8_t src;                                /* IN_* */
    uint8_t st, d1, d2;                         /* MIDI: the status (MIDI in: with its channel; the unit's own:
                                                 * channel 1, a pad's note 10), data 1, data 2 */
    uint8_t key;                                /* the key / outer key that made it (HELD's), IN_NOKEY: none */
    uint8_t ch;                                 /* the unit's own: the channel it goes out on */
} in_ev_t;

static void in_send(uint32_t src, uint32_t st_, uint32_t d1, uint32_t d2, uint32_t key, uint32_t ch);
static int32_t in_tr(void);
#endif
