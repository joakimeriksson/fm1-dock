/* SPDX-License-Identifier: GPL-3.0-only */
/* The main-loop -> audio-interrupt hand-off and the audio-interrupt -> screen
 * snapshot of the KR-1 module.
 *
 * libkrypton is not thread-safe: every setter and krypton_process() must run
 * on one thread. UI events therefore only enqueue a request; render() applies
 * them at the start of the next block. The pattern view is published in the
 * other direction, and only while the transport runs. */
#ifndef KR1_MAILBOX_H
#define KR1_MAILBOX_H

#include <stdint.h>

#include "krypton.h"

enum {
    KR1_REQ_NONE = 0,
    KR1_REQ_START,
    KR1_REQ_STOP,
    KR1_REQ_RHYTHM,
    KR1_REQ_TEMPO,
    KR1_REQ_SWING,
    KR1_REQ_SWING_MODE,
    KR1_REQ_MASTER,
    KR1_REQ_GROUP_VOLUME,
    KR1_REQ_GROUP_PAN,
    KR1_REQ_INTRO_FILL,
    KR1_REQ_SELECT,                            /* a = group-button mask, b = variation */
    KR1_REQ_MIDI                               /* a = on | sync<<1 | channel<<8, b = tempo | frac<<16 */
};

typedef struct kr1_request {
    volatile uint32_t kind;
    volatile int32_t a;
    volatile int32_t b;
} kr1_request_t;

typedef struct kr1_snapshot {
    uint32_t group;
    uint32_t variation;
    uint32_t group_buttons;
    uint32_t variation_buttons;
    uint32_t step_count;
    uint32_t beats_per_measure;
    uint32_t intro_available;
    uint32_t fill_available;
    uint32_t running;
    uint32_t phase;
    uint32_t step;
    uint32_t step_length;
    uint32_t lamps;
    uint32_t step_voices[KRYPTON_PATTERN_MAX_STEPS];
} kr1_snapshot_t;

void kr1_request_reset(void);
void kr1_request_post(uint32_t kind, int32_t a, int32_t b);
int kr1_request_take(kr1_request_t *out);

void kr1_snapshot_clear(uint32_t group, uint32_t variation);
void kr1_snapshot_publish(const struct krypton_pattern_view *view);
int kr1_snapshot_take(kr1_snapshot_t *out);

#endif /* KR1_MAILBOX_H */
