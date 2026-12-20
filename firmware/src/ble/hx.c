/* SPDX-License-Identifier: GPL-3.0-only */
/* HX (hx.h): Optimist's BLE-MIDI stack (ble_stack.c, ble_vm.c; w0ts/optimist) and fm1-dock's glue around
 * it, after Optimist's io/midi/midi_ble.c without what fm1-dock does not have (CLOCK OUT, the mirror, the
 * central role, the second core):
 *   in   the stack decodes a central's writes in the BLE interrupts into USB-MIDI event packets (channel
 *        messages, clock and transport); they wait in in_q until TIMER5 (poll) hands them to the host's
 *        MIDI ring, where a module gets them as it gets USB's. No timing: they play when they arrive.
 *   out  the host's midi_out_event (the audio ISR) queues each packet with its millisecond while a central
 *        listens; the stack packs them into notifications at the next connection event.
 *   OFF  (the default) the radio is never started: no BLE / RF register written. A central's notes are
 *        ended with note-offs when it goes.
 * The settings record (HX_KEPT, the host keeps it): the random static address made once, so a central
 * finds the same device after a power-off, and the radio's trims copy (ble_vm.c). */
#define BLE_API static
#define BLE_DEVICE_NAME "FM1-DOCK"
#define BLE_NAME_SEP " "
#ifndef BLE_CENTRAL
#define BLE_CENTRAL 3                           /* MINIMAL: connecting out without pairing (SMK-37, FM-1, controllers) */
#endif
#define FM1_IRQ_UNIT 1                          /* hal/fm1_irq.h: registers and attach only (the host has the rest) */
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#include "hx.h"
#define FM1_RF_CAL_FULL HX_RF_CAL_FULL          /* (hal/fm1_rf_cal.h) */
#define BLE_HW_IRQ_PRIO HX_IRQ_PRIO             /* (ble_hw_wl82.c: stock's 2 unless set) */
/* (ble_hw_wl82.c) a connection event counts as heard only with an RX interrupt. On an FM-1 (2026-10-31, ble_dg read
 * from RAM) EVTCOUNT equalled the event counter in every event of a link where nothing came after the central's first
 * packet: 1,337 events with no RX interrupt, the supervision timeout (720 ms) never ran out, the link was held for 40 s
 * until our LL_LENGTH_REQ's procedure timeout (0x22), and nothing advertised meanwhile (with no procedure of ours
 * pending: never again). A repeat the engine drops raises no RX interrupt, so a central that keeps repeating (it never
 * hears our acknowledgement) now ends the link after the timeout, as it does on its side */
#define BLE_HW_RX_OK_EVTCOUNT 0

#include "ble_stack.c"
#include "ble_vm.c"

#define BMQ 64u
#define ADDR_KEPT 0xA5u                         /* kept[6]: kept[0..5] is the address */
static const hx_host_t *host;
static uint32_t in_q[BMQ], out_q[BMQ], out_ms[BMQ];
static volatile uint32_t in_w, in_r, out_w, out_r, hx_ms;
static volatile uint8_t out_on, release;
static uint8_t was_conn, on, up, rf_src, held_boot, kept_new;
static uint8_t held[16][16];                    /* the notes a central has on: bit per note, per channel (TIMER5's) */
static uint8_t kept[HX_KEPT];
static struct ble_rf_trims use;
/* rf_src past ble_vm.h's: no stored set (no VM, no copy), the radio started with the SDK board's constants for 106, 107
 * and 108 (fm1-base 62b1ad5, its docs/bt/RF-CALIBRATION.md §3.1, §3.3, §3.4: crystal load 0B 0B, PA bias, Wi-Fi gains 0);
 * 187 is measured anyway (HX_RF_CAL 2). Stock writes no 187 on some units, and firmwares that use the flash at 0xE5000
 * (fm1-base's PLAT_XDATA1, fm1-base#14) erase its VM at 0x0E8000: those units had NO CAL (#210) */
#define HX_RF_CONST 3u
#if HX_RF_CAL == 2u
static const struct ble_rf_trims HX_TRIMS = {{0x0B, 0x0B}, {1, 7, 4, 7, 11, 1, 7}, {0}, {0}};
#endif
#include "hx_dev.c"                             /* DEVICES: connecting out (BLE_CENTRAL) */
_Static_assert(HX_DEVREC == BLE_DEV_STORE_SIZE, "the device record");

BLE_API void ble_app_state(void)                /* the BLE interrupts, or the main loop with them held */
{
    uint8_t c = (uint8_t)ble_connected();
    out_on = (uint8_t)ble_midi_ready();
    if (!out_on)
        out_r = out_w;                          /* nothing waits for a central that does not listen */
    if (was_conn && !c)
        release = 1;
    was_conn = c;
}

BLE_API int ble_app_midi_peek(uint32_t *pkt, uint32_t *t_ms)
{
    if (out_r == out_w)
        return 0;
    RING_PUBLISH();                             /* the slot read after the index (the audio ISR fills it) */
    *pkt = out_q[out_r % BMQ];
    *t_ms = out_ms[out_r % BMQ];
    return 1;
}

BLE_API void ble_app_midi_pop(void)
{
    RING_PUBLISH();
    out_r++;
}

BLE_API void ble_app_midi_in(uint32_t pkt, uint16_t ts, uint16_t last_ts)
{
    uint32_t cin = pkt & 15u, st = (pkt >> 8) & 0xFFu;
    (void)ts, (void)last_ts;
    if (!on || (!(cin >= 8u && cin <= 0xEu) && !(cin == 0xFu && (st == 0xF8u || (st >= 0xFAu && st <= 0xFCu)))))
        return;                                 /* channel messages, clock and transport only (as usb.c's) */
    if (in_w - in_r >= BMQ)
        return;
    in_q[in_w % BMQ] = pkt;
    RING_PUBLISH();
    in_w++;
}

static void note_seen(uint32_t pkt)
{
    uint32_t st = (pkt >> 8) & 0xF0u, ch = (pkt >> 8) & 15u, n = (pkt >> 16) & 0x7Fu;
    if (st == 0x90u && ((pkt >> 24) & 0x7Fu))
        held[ch][n >> 3] |= (uint8_t)(1u << (n & 7u));
    else if (st == 0x80u || st == 0x90u)
        held[ch][n >> 3] &= (uint8_t)~(1u << (n & 7u));
}

static void notes_end(void)                     /* a note-off for each note a central left on (the next tick if full) */
{
    uint32_t ch, n, left = 0;
    for (ch = 0; ch < 16u; ch++)
        for (n = 0; n < 128u; n++) {
            if (!(held[ch][n >> 3] & (1u << (n & 7u))))
                continue;
            if (host->midi_in(8u | (0x80u | ch) << 8 | n << 16))
                held[ch][n >> 3] &= (uint8_t)~(1u << (n & 7u));
            else
                left = 1;
        }
    if (!left)
        release = 0;
}

static void hx_poll(void)                       /* TIMER5, 2 kHz */
{
    static uint32_t last, acc;
    uint32_t t = fm1_ticks();
    acc += t - last;
    last = t;
    while (acc >= 1000u * FM1_TICKS_PER_US) {   /* the milliseconds of the BLE-MIDI timestamps */
        acc -= 1000u * FM1_TICKS_PER_US;
        hx_ms++;
    }
    while (in_r != in_w) {
        RING_PUBLISH();
        if (!host->midi_in(in_q[in_r % BMQ]))
            return;                             /* the host's ring is full: the next tick */
        note_seen(in_q[in_r % BMQ]);
        RING_PUBLISH();
        in_r++;
    }
    if (release)
        notes_end();                            /* (after what the central had sent) */
}

static void hx_out(uint32_t pkt)                /* the audio ISR */
{
    if (!out_on || out_w - out_r >= BMQ)
        return;
    out_q[out_w % BMQ] = pkt;
    out_ms[out_w % BMQ] = hx_ms;
    RING_PUBLISH();
    out_w++;
}

static int vm_rd(void *ctx, uint32_t off, uint8_t *dst, uint32_t n)   /* the flash as stored (no XIP decryption) */
{
    (void)ctx;
    return host->flash_read(off, dst, n);
}

/* the radio, the baseband and the stack, the first time BLUETOOTH is ON, the BLE interrupts masked -> 1 */
static int radio_start(void)
{
    uint8_t a[6], rnd;
    uint32_t i;
    if (up)
        return 1;
    if (rf_src == BLE_RF_NONE)
        return 0;
    rnd = ble_hw_addr(a);                       /* (0: the VM's public address) */
    if (rnd && kept[6] == ADDR_KEPT && (kept[5] >> 6) == 3u) {
        for (i = 0; i < 6u; i++)
            a[i] = kept[i];
    } else if (rnd) {
        for (i = 0; i < 6u; i++)
            kept[i] = a[i];
        kept[6] = ADDR_KEPT;
        kept_new = 1;
    }
    ble_init(a, rnd);
    if (rf_src != HX_RF_CONST)
        ble_rf_copy_get(kept + 8, &use);        /* (the VM's set: ble_rf_choose made the copy from it) */
    fm1_rf_cal_mode = HX_RF_CAL;
    ble_hw_wl82_start(&use);
    up = 1;
    return 1;
}

static void hx_set(uint32_t want)               /* the main loop */
{
    want = want ? 1u : 0u;
    if (want == on)
        return;
    on = (uint8_t)want;
    if (on && (held_boot || !radio_start()))
        return;                                 /* (no trims, or a failed boot: only the setting) */
    if (!up)
        return;
    if (!on)
        rc_none();                              /* (our central link and the search end) */
    fm1_ble_irqs_hold(1);
    ble_enable((int)on);
    if (!on)
        release = 1;
    fm1_ble_irqs_hold(0);
}

static uint32_t hx_state(void)
{
    if (!on)
        return HX_S_OFF;
    if (!up)
        return rf_src == BLE_RF_NONE ? HX_S_NOCAL : HX_S_HELD;
    return ble_midi_ready() ? HX_S_READY : ble_connected() ? HX_S_LINK : HX_S_ADV;
}

static int hx_kept(uint8_t rec[HX_KEPT])
{
    uint32_t i;
    if (!kept_new)
        return 0;
    kept_new = 0;
    for (i = 0; i < HX_KEPT; i++)
        rec[i] = kept[i];
    return 1;
}

static void hx_stop(void)                       /* before flash under HX is written: nothing of HX runs after it */
{
    fm1_ble_irqs_hold(1);
    out_on = 0;
}

static uint32_t sat(uint32_t v, uint32_t max) { return v > max ? max : v; }
static void hx_diag(uint32_t d[HX_DIAG_N])      /* the main loop (reads only) */
{
    /* d[3]: the radio's start (fm1_rf_cal.h): mode << 28 | scan failed << 27 | trim failed << 26 | the mid bank << 16
     * | where 106 / 107 / 108 came from << 24 (1 the VM, 2 the copy, 3 the board's constants) | the bank at fbds 121 << 8
     * | the scan in ms (8 bits); d[4]: the trim in ms << 16 | the BT TX trims' 0x2FC10 [15:0]
     * as written (CMPUK2 << 8 | CMPUK1); d[5]: limit[0] << 24 | limit[23] << 16 | limit[46] << 8 | the top bank */
    d[3] = (uint32_t)fm1_rf_cal_mode << 28 | (uint32_t)(fm1_rfc_scan_rc != 0) << 27 | (uint32_t)(fm1_rfc_trim_rc != 0) << 26
           | (uint32_t)(rf_src & 3u) << 24 | (uint32_t)fm1_rfc.mid << 16 | (uint32_t)fm1_rfc.bank121 << 8 | sat(fm1_rfc.us_scan / 1000u, 255u);
    d[4] = sat(fm1_rfc.us_total / 1000u, 0xFFFFu) << 16 | (up ? FM1_BT_C10 & 0xFFFFu : 0u);
    d[5] = (uint32_t)fm1_rfc.limit[0] << 24 | (uint32_t)fm1_rfc.limit[23] << 16 | (uint32_t)fm1_rfc.limit[46] << 8
           | fm1_rfc.top;
#if BLE_DIAG
    d[0] = sat(ble_dg.cind_rx, 255u) << 24 | sat(ble_dg.cind_ok, 255u) << 16 | sat(ble_dg.cind_rej, 255u) << 8 |
           ble_dg.cind_rej_why;
    d[1] = sat(ble_dg.closes, 255u) << 24 | (uint32_t)(ble_dg.close_by & 15u) << 20 | (uint32_t)ble_dg.close_reason << 12 |
           sat(ble_dg.isr_max_us / 16u, 255u) << 4 | sat(ble_dg.busy_timeouts, 15u);
    d[2] = sat(ble_dg.rx_good, 0xFFFFu) << 16 | sat(ble_dg.tx_acked, 0xFFFFu);
#else
    d[0] = d[1] = d[2] = 0;
#endif
}

#ifndef HX_MODULE
#define HX_MODULE 0                             /* 1: BLUETOOTH, the add-on (modules/ble); 0: in the image (before 1.1) */
#endif
#if !HX_MODULE
extern uint32_t _hx_data_start[], _hx_data_end[], _hx_data_load[];
#endif
static uint32_t hx_init(const hx_host_t *h, const uint8_t rec[HX_KEPT], uint32_t want, uint32_t failed)
{
    struct ble_vm_info info;
    struct ble_rf_trims vm;
    uint32_t i;
    int complete, save;
#if !HX_MODULE
    uint32_t *d = _hx_data_start;
    const uint32_t *s = _hx_data_load;
    while (d < _hx_data_end)                    /* HX's .data: the host's crt0 copies only its own */
        *d++ = *s++;
#endif                                          /* (the add-on: the host set up its RAM, hb_module.h "BLUETOOTH") */
    host = h;
    for (i = 0; i < HX_KEPT; i++)
        kept[i] = rec[i];
    info.area = 0;
    complete = h->board ? 0 : ble_vm_scan(vm_rd, 0, &info, &vm, 0, 0);   /* (the SMK-37: the host's copy, kept[8..]) */
    rf_src = (uint8_t)ble_rf_choose(complete, &vm, info.area, kept + 8, &use, &save);
    if (save)
        kept_new = 1;
#if HX_RF_CAL == 2u
    if (rf_src == BLE_RF_NONE) {                /* (nothing kept: the constants are the same at every start) */
        ble_cpy((uint8_t *)&use, (const uint8_t *)&HX_TRIMS, BLE_RF_TRIMS_SIZE);   /* (no memcpy here) */
        rf_src = HX_RF_CONST;
    }
#endif
    ble_hw_wl82_attach();                       /* the two vectors, masked: no BLE / RF register written */
    held_boot = (uint8_t)(want && rf_src != BLE_RF_NONE && !ble_boot_radio((int)want, failed, 1));
    on = 0;
    if (want && !held_boot)
        hx_set(1);
    else
        on = (uint8_t)(want ? 1u : 0u);
    return hx_state();
}

#if HX_MODULE
__attribute__((section(".hb_desc"), used))
const hx_api_t hb_module = {
#else
__attribute__((section(".hx_head"), used))
const hx_api_t hx_head = {
#endif
    HX_MAGIC, 0, 0, HX_ABI, hx_init, hx_set, hx_poll, hx_out, hx_state, hx_kept, hx_stop, hx_diag,
                          hx_tick, hx_scan, hx_list, hx_pick, hx_cstatus, hx_rec};
