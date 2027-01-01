/* SPDX-License-Identifier: GPL-3.0-only */
/* BLE-MIDI in (hx.c): from the stack, in the BLE interrupts, through a queue to TIMER5, which hands it to the host's ring
 * (that one full: again at the next tick). A central can send more than fits while the main loop is away for long. Then
 * CCs go first, clock ticks and new notes next; a note's end, the pedal, a bank select, a program change, start and
 * stop have the last room for themselves. If one of those still went, all notes the central holds end once the rest
 * is through. Of hx.c: host, on, release, fm1-dock's RING_PUBLISH, BLE_API, BMQ. tests/midi_in_test.py builds it. */
static uint32_t in_q[BMQ];
static volatile uint32_t in_w, in_r;
static volatile uint8_t in_lost;
static uint8_t held[16][16];                    /* the notes a central has on: bit per note, per channel (TIMER5's) */
static uint16_t held_ped;                       /* ... and its pedals down, bit per channel */

BLE_API void ble_app_midi_in(uint32_t pkt, uint16_t ts, uint16_t last_ts)
{
    uint32_t cin = pkt & 15u, st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, room = BMQ;
    (void)ts, (void)last_ts;
    if (!on || (!(cin >= 8u && cin <= 0xEu) && !(cin == 0xFu && (st == 0xF8u || (st >= 0xFAu && st <= 0xFCu)))))
        return;                                 /* channel messages, clock and transport only (as usb.c's) */
    if (st == 0xF8u || ((st & 0xF0u) == 0x90u && ((pkt >> 24) & 0x7Fu)))
        room = BMQ - BMQ / 4u;
    else if ((st >= 0xA0u && st < 0xC0u && d1 != 64u && d1 != 0u && d1 != 32u && d1 < 120u) || (st >= 0xD0u && st < 0xF0u))
        room = BMQ / 2u;
    if (in_w - in_r >= room) {
        if (room == BMQ)
            in_lost = 1;
        return;
    }
    in_q[in_w % BMQ] = pkt;
    RING_PUBLISH();
    in_w++;
}

static void note_seen(uint32_t pkt)
{
    uint32_t st = (pkt >> 8) & 0xF0u, ch = (pkt >> 8) & 15u, n = (pkt >> 16) & 0x7Fu, v = (pkt >> 24) & 0x7Fu;
    if (st == 0x90u && v)
        held[ch][n >> 3] |= (uint8_t)(1u << (n & 7u));
    else if (st == 0x80u || st == 0x90u)
        held[ch][n >> 3] &= (uint8_t)~(1u << (n & 7u));
    else if (st == 0xB0u && n == 64u)
        held_ped = (uint16_t)(v >= 64u ? held_ped | 1u << ch : held_ped & ~(1u << ch));
}

static void notes_end(void)                     /* a note-off for each note a central left on, its pedal up (the next tick if full) */
{
    uint32_t ch, n, left = 0;
    for (ch = 0; ch < 16u; ch++) {
        for (n = 0; n < 128u; n++) {
            if (!(held[ch][n >> 3] & (1u << (n & 7u))))
                continue;
            if (host->midi_in(8u | (0x80u | ch) << 8 | n << 16))
                held[ch][n >> 3] &= (uint8_t)~(1u << (n & 7u));
            else
                left = 1;
        }
        if (held_ped >> ch & 1u) {
            if (host->midi_in(0xBu | (0xB0u | ch) << 8 | 64u << 16))
                held_ped &= (uint16_t)~(1u << ch);
            else
                left = 1;
        }
    }
    if (!left)
        release = 0;
}

static void hx_in_poll(void)                    /* TIMER5 */
{
    while (in_r != in_w) {
        RING_PUBLISH();
        if (!host->midi_in(in_q[in_r % BMQ]))
            return;                             /* the host's ring is full: the next tick */
        note_seen(in_q[in_r % BMQ]);
        RING_PUBLISH();
        in_r++;
    }
    if (in_lost)
        in_lost = 0, release = 1;
    if (release)
        notes_end();                            /* (after what the central had sent) */
}
