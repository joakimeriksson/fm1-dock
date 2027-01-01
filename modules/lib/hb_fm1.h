/* SPDX-License-Identifier: GPL-3.0-only */
/* Dinghy's platform calls (firmware/src/platform.c, hal/fm1_input.h) on the host's table, for a
 * firmware's own app code moved into a module with HB_F_PANEL: the panel as the firmware saw
 * it (fm1_in, the edges, the encoders, the LEDs), the time, MIDI in and out.
 *
 * The module's ui() hands every event to hbf_event(); its midi() to hbf_midi(). The app's loop
 * body then runs from draw() and reads them the way it read the hardware. Include it once,
 * after hb_module.h; the module sets H in init(). */
#ifndef HB_FM1_H
#define HB_FM1_H
#include "hb_module.h"

static const hb_host_t *H;

#define fm1_ms (H->ms())
static inline uint32_t fm1_ticks(void) { return H->ticks(); }
#define FM1_TICKS_PER_US 24u

static struct { uint32_t notes, buttons; } fm1_in;   /* bit k: note key k / button k held */
static uint32_t hbf_pressed, hbf_released, hbf_taps;
static int32_t hbf_enc[7];

static void hbf_event(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: if (id < 27u) { fm1_in.notes |= 1u << id; hbf_taps |= 1u << id; } break;
    case HB_EV_KEY_UP: if (id < 27u) fm1_in.notes &= ~(1u << id); break;
    case HB_EV_BTN_DOWN: if (id <= HB_BTN_RIGHT) { fm1_in.buttons |= 1u << id; hbf_pressed |= 1u << id; } break;
    case HB_EV_BTN_UP: if (id <= HB_BTN_RIGHT) { fm1_in.buttons &= ~(1u << id); hbf_released |= 1u << id; } break;
    case HB_EV_ENC: if (id < 7u) hbf_enc[id] += arg; break;
    default: break;
    }
}

/* buttons pressed since the last call (bit = button id); *released the ones let go */
static uint32_t fm1_input_edges(uint32_t *released)
{
    uint32_t p = hbf_pressed;
    if (released) *released = hbf_released;
    hbf_pressed = hbf_released = 0;
    return p;
}
/* note keys pressed since the last call, also those already let go again (a tap) */
static uint32_t fm1_input_note_edges(void)
{
    uint32_t t = hbf_taps;
    hbf_taps = 0;
    return t;
}
static int32_t fm1_enc_take(uint32_t e)
{
    int32_t c;
    if (e >= 7u) return 0;
    c = hbf_enc[e];
    hbf_enc[e] = 0;
    return c;
}
static void fm1_led_key(uint32_t id, int on) { H->led(id, (uint32_t)on); }

/* MIDI in (the module's midi() puts it here) and out. The app gets it in the order it came: clock and transport too,
 * though they wait on a queue of their own (with HB_F_MIDI_RT they come from the audio interrupt while the main loop
 * may be in the middle of putting a note on hbf_mq: one writer each), each with how far hbf_mq had come then.
 * A long drawing can bring more than fits. What goes then, and in what order:
 *   - a CC takes the place of the same CC's last value, where no other kind of message came between (not a data
 *     entry or its RPN / NRPN: what they set depends on their order);
 *   - then CCs, then clock ticks (hbf_tr.lost counts them), then new notes; a note's end, the pedal, a bank select,
 *     a program change, start and stop have the last room for themselves;
 *   - if one of those still went, nothing more is taken on until the app has read the rest. Then it gets, on each
 *     channel that lost one, the pedal up, all notes off, and the last bank and program that went: never a note as if
 *     a change before it had been made. */
#ifndef HBF_MQ
#define HBF_MQ 128u                             /* (a power of 2) */
#endif
#define HBF_RQ 64u
static uint32_t hbf_mq[HBF_MQ], hbf_mq_r, hbf_mq_w;
static uint32_t hbf_lost;                       /* the channels one of those was lost on (bits 0..15) */
static uint8_t hbf_step;                        /* how far the lowest of them is with what it gets for it */
static uint8_t hbf_pc[16][3];                   /* the bank (CC 0, 32) and program that went: 1 + it, 0 none */
static volatile uint8_t hbf_rq[HBF_RQ];
static volatile uint16_t hbf_rq_at[HBF_RQ];
static volatile uint32_t hbf_rq_r, hbf_rq_w;
/* What this app was given and how long it kept it waiting: tests/midi_late_test.py finds it in the RAM by its magic, so
 * it is the .dock on the page that is measured, no other build. Times in 256 ticks (10.7 us) */
static volatile struct {
    uint32_t magic[2];
    uint32_t on, on_max, off, off_max;          /* notes and their ends the app took, the longest it kept one here */
    uint32_t cc, merged, rt, lost;              /* CCs taken, CCs that took another's place, clock and transport, lost */
} hbf_tr __attribute__((used)) = {{0x51464248u, 0x31525448u}, 0, 0, 0, 0, 0, 0, 0, 0};   /* "HBFQHTR1" */
static uint16_t hbf_at[HBF_MQ];
static inline uint32_t hbf_t(void) { return (H->ticks() >> 8) & 0xFFFFu; }
/* A message the app takes (from hbf_mq, or at once from the module's midi(): that says it here itself) */
static void hbf_took(uint32_t st, uint32_t d2, uint32_t waited)
{
    uint32_t ty = st & 0xF0u;
    if (st >= 0xF8u) hbf_tr.rt++;
    else if (ty == 0x90u && d2) { hbf_tr.on++; if (waited > hbf_tr.on_max) hbf_tr.on_max = waited; }
    else if (ty == 0x80u || ty == 0x90u) { hbf_tr.off++; if (waited > hbf_tr.off_max) hbf_tr.off_max = waited; }
    else if (ty == 0xB0u) hbf_tr.cc++;
}
/* For an app whose MIDI is read only in its loop, once between its drawings: 1: nothing waits here, so what comes now
 * may be played at once from the module's midi() (from the main loop, its draw() with HB_F_DRAW_MIDI too). Not past
 * anything that waits: a CC may set how the next note sounds. So every message that is not taken at once holds up all
 * after it until the loop: take the CCs too (what they change on the screen: a flag, drawn later) */
static inline int __attribute__((unused)) hbf_now(void)
{
    return hbf_mq_r == hbf_mq_w && hbf_rq_r == hbf_rq_w && !hbf_lost;
}
static void hbf_midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t ty = st & 0xF0u, ch = st & 15u, n = hbf_mq_w - hbf_mq_r, i;
    int bank = ty == 0xB0u && (d1 == 0u || d1 == 32u);
    int keep = ty == 0x80u || (ty == 0x90u && !d2) || ty == 0xC0u || bank || (ty == 0xB0u && (d1 == 64u || d1 >= 120u));
    if (st >= 0xF8u) {
        if (hbf_rq_w - hbf_rq_r < (st == 0xF8u ? HBF_RQ - 16u : HBF_RQ)) {
            hbf_rq[hbf_rq_w % HBF_RQ] = (uint8_t)st;
            hbf_rq_at[hbf_rq_w % HBF_RQ] = (uint16_t)hbf_mq_w;
            __asm__ volatile("" ::: "memory");
            hbf_rq_w++;
        } else
            hbf_tr.lost++;
        return;
    }
    if (!hbf_lost && n < (keep ? HBF_MQ : ty == 0x90u ? HBF_MQ - HBF_MQ / 4u : HBF_MQ / 2u)) {
        hbf_at[hbf_mq_w % HBF_MQ] = (uint16_t)hbf_t();
        hbf_mq[hbf_mq_w++ % HBF_MQ] = st | d1 << 8 | d2 << 16;
        return;
    }
    if (!hbf_lost && ty == 0xB0u && !keep && d1 != 6u && d1 != 38u && !(d1 >= 96u && d1 <= 101u))
        for (i = hbf_mq_w; i != hbf_mq_r && (hbf_mq[(i - 1u) % HBF_MQ] & 0xF0u) == 0xB0u; i--)
            if ((hbf_mq[(i - 1u) % HBF_MQ] & 0xFFFFu) == (st | d1 << 8)) {
                hbf_mq[(i - 1u) % HBF_MQ] = st | d1 << 8 | d2 << 16;
                hbf_tr.merged++;
                return;
            }
    hbf_tr.lost++;
    if (keep) {
        hbf_lost |= 1u << ch;
        if (bank) hbf_pc[ch][d1 != 0u] = (uint8_t)(d2 + 1u);
        if (ty == 0xC0u) hbf_pc[ch][2] = (uint8_t)(d1 + 1u);
    }
}
/* The same for an app that reads midi_get in its render(), the audio interrupt: kept out meanwhile, since a full queue's
 * CCs take each other's places, and a loss is noted, where it reads. (Clock may come from that interrupt itself: a queue
 * of its own, nothing to keep out) */
static inline void __attribute__((unused)) hbf_midi_isr(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (st < 0xF8u) __asm__ volatile("cli" ::: "memory");
    hbf_midi(st, d1, d2);
    if (st < 0xF8u) __asm__ volatile("sti" ::: "memory");
}
static int hbf_makeup(uint8_t *st, uint8_t *d1, uint8_t *d2)   /* after a loss, all else read: the next message for it */
{
    uint32_t c = 0, k, v;
    while (hbf_lost) {
        while (!(hbf_lost >> c & 1u)) c++;
        k = hbf_step++;
        if (k >= 5u) {
            hbf_step = 0;
            hbf_pc[c][0] = hbf_pc[c][1] = hbf_pc[c][2] = 0;
            hbf_lost &= ~(1u << c);
            continue;
        }
        v = k < 2u ? 1u : hbf_pc[c][k - 2u];
        if (!v)
            continue;
        *st = (uint8_t)((k == 4u ? 0xC0u : 0xB0u) | c);
        *d1 = (uint8_t)(k == 4u ? v - 1u : k == 0u ? 64u : k == 1u ? 123u : k == 3u ? 32u : 0u);
        *d2 = (uint8_t)(k == 4u ? 0u : v - 1u);
        return 1;
    }
    return 0;
}
static int midi_get(uint8_t *st, uint8_t *d1, uint8_t *d2)
{
    uint32_t m;
    if (hbf_rq_r != hbf_rq_w && (int16_t)((uint16_t)hbf_mq_r - hbf_rq_at[hbf_rq_r % HBF_RQ]) >= 0) {
        *st = hbf_rq[hbf_rq_r % HBF_RQ];        /* clock, transport: all that came before it is read */
        *d1 = *d2 = 0;
        __asm__ volatile("" ::: "memory");
        hbf_rq_r++;
        hbf_took(*st, 0, 0);
        return 1;
    }
    if (hbf_mq_r == hbf_mq_w)
        return hbf_makeup(st, d1, d2);
    m = hbf_mq[hbf_mq_r % HBF_MQ];
    hbf_took(m & 0xFFu, m >> 16, (hbf_t() - hbf_at[hbf_mq_r % HBF_MQ]) & 0xFFFFu);
    hbf_mq_r++;
    *st = (uint8_t)m;
    *d1 = (uint8_t)(m >> 8);
    *d2 = (uint8_t)(m >> 16);
    return 1;
}
/* A message to the app at once: read is the app's own reader (its loop's, that empties midi_get). For a module with
 * HB_F_DRAW_MIDI whose reader draws nothing, loads and saves nothing. Never for the audio interrupt (HB_F_MIDI_RT's
 * clock): from the main loop only */
static void __attribute__((unused)) hbf_play(uint32_t st, uint32_t d1, uint32_t d2, void (*read)(void))
{
    static uint8_t in;
    hbf_midi(st, d1, d2);
    if (in)
        return;
    in = 1;
    read();
    in = 0;
}
/* Within a long calculation of a drawing, every 2 ms or so: MIDI that came meanwhile is taken now (a host before 1.3
 * has no such call: it waits for the next drawing call) */
static inline void __attribute__((unused)) hbf_breathe(void) { if (HB_HOST_HAS(H, breathe)) H->breathe(); }
static void midi_send(uint32_t st, uint32_t d1, uint32_t d2) { H->midi_send(st, d1, d2); }

#endif
