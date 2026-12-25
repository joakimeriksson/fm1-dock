/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>

#include "kr1_mailbox.h"

/* A small single-producer / single-consumer ring: ui() is the only writer of
 * `head` and render() is the only reader of requests and writer of `tail`.
 * The audio interrupt preempts the main loop, so each side sees the other's
 * index only after it was published with the barriers below. Monotonic
 * 32-bit indices make the full/empty tests wrap-safe. Every posted record is
 * applied: a knob detent and a START posted in the same audio block both
 * survive.
 *
 * The pattern view snapshot keeps the seqlock: the writer makes
 * `snapshot_seq` odd, writes the fields, then makes it even; the reader
 * retries if the sequence changed under it. */
#define KR1_REQ_QUEUE 8u

static kr1_request_t request_ring[KR1_REQ_QUEUE];
static volatile uint32_t request_head;
static volatile uint32_t request_tail;
static kr1_snapshot_t snapshot;
static volatile uint32_t snapshot_seq;

void kr1_request_reset(void)
{
    request_head = 0u;
    request_tail = 0u;
    request_ring[0].kind = KR1_REQ_NONE;
}

void kr1_request_post(uint32_t kind, int32_t a, int32_t b)
{
    uint32_t h = request_head;
    kr1_request_t *r;

    if (h - request_tail >= KR1_REQ_QUEUE)
        return;                                /* a full ring can only lose knobs, never wait */
    r = &request_ring[h % KR1_REQ_QUEUE];
    r->kind = kind;
    r->a = a;
    r->b = b;
    __asm__ volatile("" ::: "memory");
    request_head = h + 1u;
}

int kr1_request_take(kr1_request_t *out)
{
    const kr1_request_t *r;
    uint32_t t = request_tail;

    if (request_head == t)
        return 0;
    r = &request_ring[t % KR1_REQ_QUEUE];
    out->kind = r->kind;
    out->a = r->a;
    out->b = r->b;
    __asm__ volatile("" ::: "memory");
    request_tail = t + 1u;
    return 1;
}

void kr1_snapshot_clear(uint32_t group, uint32_t variation)
{
    uint32_t i;
    uint32_t seq = snapshot_seq;

    snapshot_seq = seq + 1u;
    __asm__ volatile("" ::: "memory");
    snapshot.group = group;
    snapshot.variation = variation;
    snapshot.group_buttons = group < KRYPTON_RHYTHM_GROUP_COUNT ? (1u << group) : 0u;
    snapshot.variation_buttons = variation;
    snapshot.step_count = 0u;
    snapshot.beats_per_measure = 0u;
    snapshot.intro_available = 0u;
    snapshot.fill_available = 0u;
    snapshot.running = 0u;
    snapshot.phase = KRYPTON_PLAY_MAIN;
    snapshot.step = 0u;
    snapshot.step_length = 0u;
    snapshot.lamps = 0u;
    for (i = 0; i < KRYPTON_PATTERN_MAX_STEPS; i++)
        snapshot.step_voices[i] = 0u;
    __asm__ volatile("" ::: "memory");
    snapshot_seq = seq + 2u;
}

void kr1_snapshot_publish(const struct krypton_pattern_view *view)
{
    uint32_t i;
    uint32_t seq = snapshot_seq;

    snapshot_seq = seq + 1u;
    __asm__ volatile("" ::: "memory");
    snapshot.group = (uint32_t)view->group;
    snapshot.variation = (uint32_t)view->variation;
    snapshot.group_buttons = view->group_buttons;
    snapshot.variation_buttons = view->variation_buttons;
    snapshot.step_count = view->step_count;
    snapshot.beats_per_measure = view->beats_per_measure;
    snapshot.intro_available = view->intro_available;
    snapshot.fill_available = view->fill_available;
    snapshot.running = view->running;
    snapshot.phase = (uint32_t)view->phase;
    snapshot.step = view->step;
    snapshot.step_length = view->step_length;
    snapshot.lamps = view->lamps;
    for (i = 0; i < KRYPTON_PATTERN_MAX_STEPS; i++)
        snapshot.step_voices[i] = view->step_voices[i];
    __asm__ volatile("" ::: "memory");
    snapshot_seq = seq + 2u;
}

int kr1_snapshot_take(kr1_snapshot_t *out)
{
    uint32_t i;
    uint32_t seq = snapshot_seq;

    if (seq & 1u)
        return 0;
    out->group = snapshot.group;
    out->variation = snapshot.variation;
    out->group_buttons = snapshot.group_buttons;
    out->variation_buttons = snapshot.variation_buttons;
    out->step_count = snapshot.step_count;
    out->beats_per_measure = snapshot.beats_per_measure;
    out->intro_available = snapshot.intro_available;
    out->fill_available = snapshot.fill_available;
    out->running = snapshot.running;
    out->phase = snapshot.phase;
    out->step = snapshot.step;
    out->step_length = snapshot.step_length;
    out->lamps = snapshot.lamps;
    for (i = 0; i < KRYPTON_PATTERN_MAX_STEPS; i++)
        out->step_voices[i] = snapshot.step_voices[i];
    __asm__ volatile("" ::: "memory");
    return snapshot_seq == seq;
}
