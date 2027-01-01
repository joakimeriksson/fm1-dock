/* fm1-dock: FLAT-20's firmware/src/flat20.c, split by modules/flat20/take.py: do not edit */
/* SPDX-License-Identifier: GPL-3.0-only */
/* FLAT-20: Korg MS-20 firmware for the M-VAVE FM-1, built on Dinghy (Felucca/SLOOP/OberVave platform).
 * The synth engine is in ms20.h; this file implements the UI, parameter pages, patch panel, presets, and MIDI.
 *
 *   SELECT                 parameter page (the panel's sections in its order: SECT)
 *   ALGORITHM              mod wheel (-5..+5 V, stays where left)
 *   KNOB 1..4              the page's knobs (PATCH PANEL: cable, one end, the other end, turn left to unplug)
 *   SEL (held)             KNOB 1..4 fine: a sixteenth of a step a detent (not the switches, not the patch panel);
 *                          a coarse turn after them snaps to the next even step
 *   HOME/FX/ENV/LFO/EDIT   jump to VCOs, filters, envelopes, MG, or patch panel/ESP
 *   PRESETS / SAVE         select/save one of 27 presets
 *   REC                    momentary switch (shorts to ground while held)
 *   PLAY                   key hold
 *   OCT- / OCT+            octave shift (MS-20 keyboard is C3..C6 at 8')
 *   MIDI IN                notes, pitch bend = the whole wheel (8192 = 0 V; the MS-20 has no bender: patch WHEEL to FREQ),
 *                          CC 1 = wheel upper half, CC 2 = full wheel (64 = center), CC 16..51 = knobs,
 *                          NRPN 1 / knob (CC 99 1, CC 98 0..35, CC 6 0..15) = a knob's sixteenths past its CC value
 *
 * High-note priority, single-trigger. Main loop is integer-only; float is restricted to the audio ISR. */
#if BOARD_SMK37
#error "FLAT-20 is for the FM-1 only: the platform's SMK-37 port is not supported (its board layer is not in this tree)"
#endif
static void app_idle(void);
#define LCD_IDLE app_idle
#include <stdint.h>
static int app_sysex(const uint8_t *p, uint32_t n);
#define APP_SYSEX app_sysex          /* (platform.c: a SysEx from the computer, F0 and F7 left off) */
static void app_tick(void);
#define APP_TICK app_tick            /* (platform.c: the timer interrupt, after each step of the key scan) */
#define APP_MONO 1                   /* (platform.c: app_audio gives one channel; the MS-20 has one, the DAC and the USB get it twice) */
#define APP_NAME "FLAT-20"
static uint32_t sync_out_on, sync_out_mask;
#define APP_SYNC_ON()   (sync_out_on)
#define APP_SYNC_MASK() (sync_out_mask)
#include "platform.c"
#include "ms20.h"
#include "ms20_link.h"
#if defined(FLAT20_DIAG) && defined(DINGHY_HOST)
#error "FLAT20_DIAG times the FM-1's interrupts: not on the host"
#endif

/* ---- the sound */
static ms20_t syn;
static ms20_patch_t patch;                      /* the main loop's view of the patch: the audio side's (ap) as it last
                                                   published it, with the main loop's own edits on it until they are in */
static struct { uint8_t on, c, end, k, m, j; } bump;   /* the patch page's last plug out of its jack (plug_end) */
static volatile uint32_t cpu_peak;              /* the render's time for 256 frames, of 5800 us: the screen's, each 500 ms */
static volatile uint32_t cpu_link;              /* ... the link's (STATE's cpu): since the computer's last CPU message */
static volatile uint32_t cpu_min = ~0u, cpu_n;  /* ... the shortest since then, and how many blocks */
static volatile uint32_t cpu_hist[LINK_NHIST];  /* ... how many in each bin of the window (cpu_hbase, 65536 / cpu_hmul us) */
static volatile uint32_t cpu_hbase = LINK_HIST_BASE, cpu_hmul = 65536u / LINK_HIST_WIDTH, cpu_hwidth = LINK_HIST_WIDTH;
#ifdef FLAT20_DIAG
static volatile uint32_t diag_page = ~0u;       /* (CC 3: the page to show, as SELECT would) */
static volatile uint32_t diag_save, diag_saves, diag_save_us;   /* (CC 9: the settings saved again once quiet, as after a
                                                   preset change: a flash erase to measure against; how many, the longest) */
#endif
static uint8_t syn_ok;

/* ---- events: every key, MIDI message, knob and cable change, at a constant time after it happened, to the sample.
 *
 * Where they come from, each stamped with TIMER4's ticks (fm1_ticks) where it arrives, in an interrupt:
 *   the keys and the PLAY / REC buttons: APP_TICK (app_tick) in the 10 kHz timer, right after the scan sees them change;
 *   USB MIDI: usb.c, as EP1 hands it over (polled at 2 kHz, nested in the render too); the TRS jack: midi_uart.c (2 kHz).
 * Those three share the platform's MIDI in ring (midi_in_q, midi_in_t: the timer interrupt its one writer), as USB-MIDI
 * packets: cable 0 USB, 1 the TRS jack, 2 the FM-1's keys (notes; CC 64: REC, the momentary switch; EV_HOLD: PLAY).
 * What only the main loop makes (an encoder turned, a cable moved on the patch page or by the computer's CABLES, a
 * preset loaded) goes into a ring of its own (mr_*: the main loop its one writer; cable 3), stamped when the encoder's
 * detent was scanned or the program change arrived.
 *
 * The audio interrupt owns what the player does (the keys held, the note, the gate, HOLD, the wheel, the switch) and the
 * patch the render plays (ap): it reads both rings once a half buffer (ev_block, at its first call), and puts each event
 * at the frame it arrived at plus EV_L: the frame clock is the render's (ev_frame: frames rendered since boot), and the
 * platform's audio_anchor says when the DMA freed the half being filled (the frame playing then is ev_frame -
 * HALF_FRAMES, the one rendered a half before). An event that arrived x ticks after that anchor arrived at frame
 * ev_frame - HALF_FRAMES + floor(x / FRAME_TICKS) and is applied at EV_L frames after.
 *
 * EV_L, the smallest that always works: the ring is read at a half's start (the anchor, or the entry if a little
 * later); an event that just missed that read (it arrived at the anchor of half k, frame R_k - HALF_FRAMES) is read
 * at the next half's start and can be played no earlier than that half's first frame, R_k + HALF_FRAMES: 2 halves on.
 * The anchor itself may be late by its slack (platform.c: ANCHOR_SLACK a half, only while every entry is late; a few
 * ticks), and frames are whole: so 2 HALF_FRAMES + 2 (one for the anchor's error, one for the rounding down). 514
 * frames: 11.65 ms at 44,117.6 Hz. An event read later than that allows (the main loop's, handed over late; more than
 * EV_SLOTS in a half; the ring held up by a flash erase) is played at the first frame it can be, and counted (DIAG).
 *
 * Cost: what there is to do, bounded (the measure is the costliest block: docs/RULES.md). ev_block works through a slot
 * an event, EV_SLOTS at most, each slot the same arithmetic whatever the event (what an event changes is selected, not
 * branched to); each 32-frame call (ev_call) applies its patch changes, EV_OPS at most (a knob, a cable), copies a
 * preset only at the call it is loaded at, and fills the 32 frames of the player's word from the changes ev_block left
 * (ev_chg) only in a call that has one (else the word as it was: app_audio's fr already, unless the last call changed
 * it). With no event, a few hundred instructions a half. The render takes the player a frame at a time (ms20_run,
 * working it out where the word changes). The main loop sees every event after it is played (the forward ring, fq_*:
 * the audio interrupt its one writer) for the screen, the LEDs, MIDI out (the keys' echo) and `edited`; the patch the
 * render plays is published after every half (apub[]), and the main loop's view of it (patch) is that copy whenever
 * none of its own events is still on its way (pub_mr == mr_w): it cannot drift from what plays, and SAVE stores it only
 * then. */
#define KEY0 53u                                /* key 0 = F3 */
#define EV_L (2u * HALF_FRAMES + 2u)            /* frames from an event's arrival to the frame it is played at */
#define EV_SLOTS 10u                            /* events a half buffer takes, at most (ev_block's work: as many slots as
                                                   there are events, so a burst costs a block EV_SLOTS slots at the most):
                                                   10 in 5.8 ms, 1,723 a second, so the TRS jack at its fastest (31,250
                                                   baud: 1,560 a second with running status) is never late. More in a
                                                   half (a USB burst) wait in their ring (MIQ, MRQ) for the next: played
                                                   late, at the first frame they can be, and counted (ev.late; DIAG's
                                                   latencies); lost only if the ring itself fills */
#define EV_OPS 2u                               /* knob and cable changes a 32-frame call takes, at most */
#define EV_NCALL (HALF_FRAMES / 32u)
#define EV_CHG 0x80000000u                      /* (ev_chg: the player changed at this frame) */
#define EV_HOLD 102u                            /* (cable 2, the keys: PLAY pressed, HOLD on or off: a CC no MIDI sends here) */
enum { EVM_KNOB = 1, EVM_WHEEL, EVM_CABLE, EVM_LOAD };   /* the main loop's (cable 3: kind in the CIN's place, a, b) */
#define EV_ENUM ((1u << P_V1WAVE) | (1u << P_V1SCALE) | (1u << P_V2WAVE) | (1u << P_V2SCALE))   /* (no sixteenths) */
_Static_assert(HALF_FRAMES % 32u == 0u && EV_NCALL <= 8u, "a half is whole 32-frame calls");
_Static_assert(sizeof(ms20_patch_t) == 100u, "the patch is 25 words (ev_call copies it a word at a time)");
typedef union { ms20_patch_t p; uint32_t w[25]; } ev_patch_t;
static ev_patch_t ap, apub[2], mbox;            /* the patch the render plays; as published; a preset on its way (EVM_LOAD) */
static volatile uint32_t apub_i;                /* (apub: the main loop reads [apub_i]) */
static volatile uint32_t pub_word, pub_last = 255u, pub_hold, pub_mr, pub_bpm10;   /* the player after the last half (ms20_frame's word;
                                                   the last note played, 255 none; HOLD); the main ring read up to there; MIDI BPM * 10 */
/* MG sync: a division's cycle in MIDI clocks (24 a quarter), and ceil(2^20 / that): pos / L as a multiply and a shift (exact for
 * pos < CLK_GRID). CLK_GRID: the least common multiple of them, so the grid from 0xFA repeats without a seam. */
#define CLK_GRID 1152u
static const uint16_t MG_TICKS[13] = {384, 192, 96, 48, 36, 24, 18, 16, 12, 8, 6, 4, 3};
static const uint32_t MG_RECIP[13] = {2731, 5462, 10923, 21846, 29128, 43691, 58255, 65536, 87382, 131072, 174763, 262144, 349526};
#define MRQ 64u
static uint32_t mr_q[MRQ], mr_t[MRQ];           /* the main loop's events and their stamps */
static volatile uint32_t mr_w, mr_r;
#define FQ 128u
static uint32_t fq_p[FQ + 1u], fq_t[FQ + 1u], fq_f[FQ + 1u];   /* played: the packet, its stamp, its frame ([FQ]: no slot) */
static volatile uint32_t fq_w, fq_r, fq_lost;
static volatile uint32_t key_base = KEY0;       /* the note of the lowest key (the octave: the main loop's) */
static struct {
    uint32_t held[4], last, hold, gate, wheel, button, nrpn, note;   /* (wheel + 127) */
    uint32_t frame, pos, cur, rep, late;        /* ev_frame; the next call's in the half; the player's word; EVM_LOAD's calls */
    uint32_t cm, fru;                           /* the calls with a change in ev_chg (a bit each); app_audio's fr all ev.cur */
    uint32_t chg[HALF_FRAMES + 1u];             /* the player's word from each frame on | EV_CHG ([HALF_FRAMES]: no frame) */
    uint32_t op[EV_NCALL + 1u][EV_OPS + 1u], nop[EV_NCALL + 1u];   /* each call's changes ([.][EV_OPS], [EV_NCALL]: none) */
    uint32_t clk_last_t, clk_dt, clk_cnt, clk_seen, clk_timeout;   /* MIDI clock (0xF8 / 0xFA) tracking */
    uint32_t clk_pulse, clk_mg, clk_pos;        /* bit c (0..7) = 1 if call c has a 2-PPQN pulse / an MG phase reset (a division's
                                                   downbeat); clk_pos: the next 0xF8's tick since 0xFA, mod CLK_GRID */
} ev = {.last = 255u, .wheel = 127u, .nrpn = 0x3FFFu};
#ifdef FLAT20_DIAG
/* from arrival to the frame played, in frames (EV_L, unless late): 0 the keys, 1 MIDI (USB, TRS), 2 the main loop's */
static volatile uint32_t lat_n[4], lat_min[4] = {~0u, ~0u, ~0u, ~0u}, lat_max[4], lat_sum[4];   /* ([3]: none) */
static uint32_t diag_f0;                        /* (the frame DIAG counts the halves from: the last CPU message's) */
#endif

#define EV_SEL(c, a, b) ((b) ^ (((a) ^ (b)) & (0u - (uint32_t)(c))))   /* c 0 or 1: a or b, without a branch */
/* the highest note held (128 bits), without a branch: the highest word with a bit, then its highest bit */
static inline FM1_HOT __attribute__((always_inline)) uint32_t ev_top(uint32_t h0, uint32_t h1, uint32_t h2, uint32_t h3)
{
    uint32_t n3 = h3 != 0u, n2 = (h2 != 0u) | n3, n1 = (h1 != 0u) | n2, b = 32u * (n1 + n2 + n3), m;
    uint32_t x = EV_SEL(n3, h3, EV_SEL(n2, h2, EV_SEL(n1, h1, h0)));
    m = (x >> 16 != 0u) << 4; b += m; x >>= m;
    m = (x >> 8 != 0u) << 3; b += m; x >>= m;
    m = (x >> 4 != 0u) << 2; b += m; x >>= m;
    m = (x >> 2 != 0u) << 1; b += m; x >>= m;
    return b + (x >> 1);
}
/* an event's frame, from its stamp, against the half's start (0 its first frame; < 0: late), exactly floor / FRAME_TICKS */
static inline FM1_HOT __attribute__((always_inline)) int32_t ev_rel(uint32_t t, uint32_t anchor)
{
    const int32_t span = (int32_t)(FRAME_TICKS << 16);   /* (+-1.5 s: older is late anyway) */
    int32_t x = (int32_t)(t - anchor);
    uint32_t u;
    x = (int32_t)EV_SEL(x < -span, (uint32_t)-span, EV_SEL(x > span - 1, (uint32_t)(span - 1), (uint32_t)x));
    u = (uint32_t)(x + span) >> 5;              /* (FRAME_TICKS = 32 x 17; / 17 by its reciprocal, exact for 32 bits) */
    u = (uint32_t)(((uint64_t)u * 0xF0F0F0F1u) >> 36);
    return (int32_t)u - (int32_t)(1u << 16) - (int32_t)HALF_FRAMES + (int32_t)EV_L;
}
_Static_assert(FRAME_TICKS == 32u * 17u, "ev_rel divides by 32 x 17");

/* The half's events (ev_block: its first call). For each event there is, EV_SLOTS at most: the two rings' oldest, the
 * earlier of them, if it falls in this half; what it does to the player (the notes held, HOLD, the wheel, the switch,
 * NRPN's state) worked out and selected; the player's word from its frame on (ev_chg, its call marked in ev.cm); a knob
 * or cable change queued for its call (ev_call); the event forwarded to the main loop. An event for a later half, or a
 * call with no room for another change, ends it: the rest wait, in order. */
static FM1_HOT void ev_block(void)
{
    uint32_t anchor = audio_anchor, wt = mi_w, wm = mr_w, rt = mi_r, rm = mr_r, fw = fq_w, fr = fq_r, go = 1, s, k;
    uint32_t h0 = ev.held[0], h1 = ev.held[1], h2 = ev.held[2], h3 = ev.held[3], ehold = ev.hold, gate = ev.gate;
    uint32_t wheel = ev.wheel, button = ev.button, nrpn = ev.nrpn, last = ev.last, note = ev.note, lost = 0, late = 0;
    uint32_t clk_last_t = ev.clk_last_t, clk_dt = ev.clk_dt, clk_cnt = ev.clk_cnt;
    uint32_t clk_seen = ev.clk_seen, clk_to = ev.clk_timeout + 1u, clk_pulse = 0u, clk_mg = 0u, clk_pos = ev.clk_pos;
    uint32_t mgdiv = ((uint32_t)ap.p.p[P_MG_RATE] * 13u) >> 7, mgon = syn.mg_midi_en;
    mgdiv = EV_SEL(mgdiv > 12u, 12u, mgdiv);
    RING_PUBLISH();                             /* (the slots after the indices) */
    for (k = 0; k <= EV_NCALL; k++)
        ev.nop[k] = 0;
    ev.rep = ev.cm = 0;
    for (s = 0; s < EV_SLOTS && go & ((rt != wt) | (rm != wm)); s++) {   /* (the events there are, EV_SLOTS at most) */
        /* (all of it worked out every time, then selected: EV_SEL, comparisons as 0 / 1 and'ed together, no && or ?:
         * around work, which the compiler would make a branch) */
        uint32_t it = rt % MIQ, im = rm % MRQ, pt = midi_in_q[it], tt = midi_in_t[it], pm = mr_q[im], tm = mr_t[im];
        uint32_t at = rt != wt, am = rm != wm;  /* (the earlier of the two, by stamp; the other ring's if one is empty) */
        uint32_t um = am & ((at ^ 1u) | ((int32_t)(tm - tt) < 0)), p = EV_SEL(um, pm, pt), t = EV_SEL(um, tm, tt);
        int32_t d = (int32_t)EV_SEL(at | am, (uint32_t)ev_rel(t, anchor), 0x7FFFFFFFu), v, wb;
        uint32_t f = EV_SEL(d < 0, 0u, (uint32_t)d);   /* (late: the first frame it can be) */
        uint32_t cable = p >> 4 & 15u, cin = p & 15u, st = p >> 8 & 255u, d1 = p >> 16 & 127u, d2 = p >> 24 & 127u;
        uint32_t a = p >> 8 & 255u, b = p >> 16, mn = cable == 3u, ty = EV_SEL(mn, 0u, st & 0xF0u), nk = nrpn & 127u;
        uint32_t non = (ty == 0x90u) & (d2 != 0u), nof = (ty == 0x80u) | ((ty == 0x90u) & (d2 == 0u)), cc = ty == 0xB0u;
        uint32_t kn = cc & (d1 >= 16u) & (d1 < 16u + MS_NPARAM), c123 = cc & (d1 == 123u);
        uint32_t fine = cc & (d1 == 6u) & (nrpn >> 7 == 1u) & (nk < MS_NPARAM) & ((EV_ENUM >> (nk & 31u) & (nk < 32u)) ^ 1u);
        uint32_t hold = cc & (d1 == EV_HOLD) & (cable == 2u), bend = ty == 0xE0u;
        uint32_t mk = mn & (cin == EVM_KNOB), mw = mn & (cin == EVM_WHEEL), mc = mn & (cin == EVM_CABLE), ml = mn & (cin == EVM_LOAD);
        uint32_t op = kn | fine | mk | mc, take = go & (d < (int32_t)HALF_FRAMES), ci, j, c, w, bit, top, any, nr;
        uint32_t rt_msg, f8, fa;
        ci = EV_SEL(take, f >> 5, EV_NCALL);
        take &= (op ^ 1u) | (ev.nop[ci] < EV_OPS);
        go = take;
        ci = EV_SEL(take, ci, EV_NCALL);
        rt_msg = take & (mn ^ 1u) & (cin == 0xFu);
        f8 = rt_msg & (st == 0xF8u);
        fa = rt_msg & (st == 0xFAu);
        /* the keys held: one bit a note (a key down twice is held once; the highest is the one that counts) */
        w = d1 >> 5; bit = 1u << (d1 & 31u);
        {
            uint32_t on = 0u - (take & non), off = 0u - (take & nof), all = ~(0u - (take & c123)), m;
            m = EV_SEL(w == 0u, bit, 0u); h0 = (h0 | (m & on)) & ~(m & off) & all;
            m = EV_SEL(w == 1u, bit, 0u); h1 = (h1 | (m & on)) & ~(m & off) & all;
            m = EV_SEL(w == 2u, bit, 0u); h2 = (h2 | (m & on)) & ~(m & off) & all;
            m = EV_SEL(w == 3u, bit, 0u); h3 = (h3 | (m & on)) & ~(m & off) & all;
        }
        ehold = (ehold ^ (take & hold)) & ((take & c123) ^ 1u);
        /* the wheel: the bender all of it (-5 .. +5 V, 8192 = 0 V), CC 1 its upper half, CC 2 all of it (64 = 0 V); the
         * ALGORITHM knob's (the main loop's) */
        v = (int32_t)(d1 | d2 << 7) - 8192;
        v = (v * 127 + (4096 - (8192 & (v >> 31)))) / 8191;
        wb = (int32_t)EV_SEL(bend, (uint32_t)v, EV_SEL(cc & (d1 == 1u), d2, EV_SEL(cc & (d1 == 2u), (uint32_t)(((int32_t)d2 - 64) * 2),
                                                                                b - 127u)));
        wb = (int32_t)EV_SEL(wb < -127, (uint32_t)-127, EV_SEL(wb > 127, 127u, (uint32_t)wb));
        wheel = EV_SEL(take & (bend | (cc & ((d1 == 1u) | (d1 == 2u))) | mw), (uint32_t)(wb + 127), wheel);
        button = EV_SEL(take & cc & (d1 == 64u), d2 >= 64u, button);
        /* NRPN 1 / knob: CC 99 1, CC 98 the knob, then CC 6 its sixteenths; an RPN (CC 101 / 100) lets go of it */
        nr = EV_SEL(d1 == 99u, (nrpn & 127u) | d2 << 7, EV_SEL(d1 == 98u, (nrpn & ~127u) | d2,
                    EV_SEL((d1 == 101u) | (d1 == 100u), 0x3FFFu, nrpn)));
        nrpn = EV_SEL(take & cc, nr, nrpn);
        /* the note and the gate (the MS-20's keyboard: the highest key down; its trigger is "a key is down", so legato
         * does not start the envelopes again; HOLD keeps the gate after the last key) */
        top = ev_top(h0, h1, h2, h3);
        any = (h0 | h1 | h2 | h3) != 0u;
        last = EV_SEL(any, top, last);
        gate = any | (ehold & gate);
        note = EV_SEL(last < 128u, last * 256u, note);
        ev.chg[EV_SEL(take, f, HALF_FRAMES)] = note | gate << 15 | button << 16 | wheel << MS_FR_WSH | EV_CHG;   /* (ms20_frame's) */
        ev.cm |= take << (f >> 5 & 7u);
        /* a knob (its step in sixteenths, or NRPN's sixteenths on its step) or a cable end, for its call; a preset
         * (EVM_LOAD) from its call's start, what was queued for that call before it overwritten */
        j = EV_SEL(ev.nop[ci] < EV_OPS, ev.nop[ci], EV_OPS);
        ev.op[ci][EV_SEL(op, j, EV_OPS)] = EV_SEL(mc, 3u, EV_SEL(fine, 2u, 1u)) | (f & 31u) << 2 |
                                           EV_SEL(kn, d1 - 16u, EV_SEL(fine, nk, a)) << 8 |
                                           EV_SEL(kn, d2 * MS_FINE, EV_SEL(fine, EV_SEL(d2 < MS_FINE, d2, MS_FINE - 1u), b)) << 16;
        ev.nop[ci] = EV_SEL(ml & take, 0u, ev.nop[ci] + (op & take));
        ev.rep |= (ml & take) << ci;
        /* MIDI clock (0xF8 / 0xFA): 2 PPQN S-trigger and smoothed beat interval. 0xFA only starts the count over: the
         * first 0xF8 after it is the downbeat, and pulses (a pulse at the 0xFA too would step a PO twice at a start) */
        {
            uint32_t dt = t - clk_last_t;
            uint32_t valid_dt = f8 & clk_seen & (dt >= 150000u) & (dt <= 3000000u);
            uint32_t new_dt = (uint32_t)((int32_t)clk_dt + (((int32_t)dt - (int32_t)clk_dt) >> 3));
            uint32_t next_cnt = clk_cnt + 1u;
            next_cnt = EV_SEL(next_cnt >= 12u, 0u, next_cnt);
            clk_dt = EV_SEL(valid_dt, EV_SEL(clk_dt == 0u, dt, new_dt), clk_dt);
            clk_last_t = EV_SEL(f8, t, clk_last_t);
            clk_seen = EV_SEL(f8, 1u, clk_seen);
            clk_to = EV_SEL(f8, 0u, clk_to);
            clk_pulse |= (f8 & (clk_cnt == 0u)) << (ci & 7u);
            {   /* the MG's downbeats: ticks since 0xFA, a multiple of the division's cycle: its phase starts over */
                uint32_t L = MG_TICKS[mgdiv], R = MG_RECIP[mgdiv], pos = EV_SEL(fa, 0u, clk_pos), q = (pos * R) >> 20;
                uint32_t nx = pos + 1u;
                clk_mg |= (f8 & mgon & (pos == q * L)) << (ci & 7u);
                nx = EV_SEL(nx >= CLK_GRID, 0u, nx);
                clk_pos = EV_SEL(f8 | fa, EV_SEL(f8, nx, 0u), clk_pos);
            }
            clk_cnt = EV_SEL(fa, 0u, EV_SEL(f8, next_cnt, clk_cnt));
        }
        /* the main loop's copy */
        c = take & (rt_msg ^ 1u) & (fw - fr < FQ);
        j = EV_SEL(c, fw % FQ, FQ);
        fq_p[j] = p; fq_t[j] = t; fq_f[j] = ev.frame + f;
        fw += c;
        lost += take & (c ^ 1u);
        late += take & (d < 0);
#ifdef FLAT20_DIAG
        {                                       /* (arrival to frame: EV_L, or more if late) */
            uint32_t q = EV_SEL(take, EV_SEL(mn, 2u, EV_SEL(cable == 2u, 0u, 1u)), 3u), l = f + EV_L - (uint32_t)d;
            lat_n[q]++;
            lat_sum[q] += l;
            lat_min[q] = EV_SEL(l < lat_min[q], l, lat_min[q]);
            lat_max[q] = EV_SEL(l > lat_max[q], l, lat_max[q]);
        }
#endif
        rt += take & (um ^ 1u);
        rm += take & um;
    }
    ev.held[0] = h0; ev.held[1] = h1; ev.held[2] = h2; ev.held[3] = h3;
    ev.hold = ehold; ev.gate = gate; ev.wheel = wheel; ev.button = button; ev.nrpn = nrpn; ev.last = last; ev.note = note;
    ev.late += late;
    {
        uint32_t expired = clk_to > 260u;
        ev.clk_last_t = clk_last_t;
        ev.clk_dt = EV_SEL(expired, 0u, clk_dt);
        ev.clk_cnt = clk_cnt;
        ev.clk_seen = EV_SEL(expired, 0u, clk_seen);
        ev.clk_timeout = EV_SEL(expired, 261u, clk_to);
        ev.clk_pulse = clk_pulse;
        ev.clk_mg = clk_mg;
        ev.clk_pos = clk_pos;
    }
    fq_lost += lost;
    RING_PUBLISH();
    mi_r = rt;
    mr_r = rm;
    fq_w = fw;
}

/* A 32-frame call's patch changes and player (ev_call): a preset loaded at it (the whole patch, a word at a time,
 * selected), then its knob and cable changes in order. A knob's glide starts at its frame (ms20_knob_at); a cable, a
 * switch's position and a preset take effect at the call's first frame (the render works out the sets and the block's
 * constants once a call). Then the player's word, frame by frame: from ev_chg where it changed, else the last. */
static FM1_HOT void ev_call(uint32_t c, uint32_t *fr)
{
    uint32_t i, j, n = ev.nop[c];
    if (ev.rep >> c & 1u)
        for (i = 0; i < 25u; i++)
            ap.w[i] = mbox.w[i];
    for (j = 0; j < n; j++) {                   /* (EV_OPS at most) */
        uint32_t o = ev.op[c][j], kind = o & 3u, fo = o >> 2 & 31u, x = o >> 8 & 255u, val = o >> 16;
        uint32_t knob = kind != 3u, cab = (kind == 3u) & (val < MS_NJACK), k = EV_SEL(knob & (x < MS_NPARAM), x, 0u);
        uint32_t r0 = ms20_knob(&ap.p, k), r1 = EV_SEL(kind == 2u, (uint32_t)ap.p.p[k] * MS_FINE + val, val), cc = x >> 1 & 7u, ce = x & 1u;
        r1 = EV_SEL(r1 > MS_KNOB_MAX, MS_KNOB_MAX, r1);
        r1 = EV_SEL(knob, r1, r0);
        ap.p.p[k] = (uint8_t)(r1 / MS_FINE);
        ap.p.f[k] = (uint8_t)(r1 % MS_FINE);
        ms20_knob_at(&syn, k, r0, r1, fo, 32u);
        ap.p.cable[cc][ce] = (uint8_t)EV_SEL(cab, val, ap.p.cable[cc][ce]);
    }
    if (ev.clk_pulse >> c & 1u) {
        syn.midi_clk_rem = 220u;
        if (syn.sync_en && !syn.nets.plug[DST_SYNC_OUT])   /* (SYNC OUT *'s normal: MIDI CLK *, a cable overrides it) */
            syn.sync_rem = 110u;
    }
    if (ev.clk_mg >> c & 1u) {                  /* a downbeat of the MG's division: a new cycle, rising from its bottom */
        syn.mg = syn.mg_peak ? MG_TH : -MG_TH;  /* (GLOBAL's MG PHASE: START at the bottom, rising, or PEAK: the top, falling) */
        syn.mg_up = syn.mg_peak ? 0u : 1u;
    }
    if (ev.cm >> c & 1u) {                      /* a change in this call: the word frame by frame */
        for (j = 0; j < 32u; j++) {
            uint32_t w = ev.chg[c * 32u + j], mk = 0u - (w >> 31);
            ev.cur = (w & mk) | (ev.cur & ~mk);
            fr[j] = ev.cur & ~EV_CHG;
            ev.chg[c * 32u + j] = 0;
        }
        ev.fru = 0;
    } else if (!ev.fru) {                       /* none: the last word all the call (fr as it is, if it is that already) */
        for (j = 0; j < 32u; j++)
            fr[j] = ev.cur & ~EV_CHG;
        ev.fru = 1;
    }
}

/* the half rendered: the patch and the player published for the main loop (a word at a time: no memcpy here) */
static FM1_HOT void ev_publish(void)
{
    uint32_t k = apub_i ^ 1u, i;
    for (i = 0; i < 25u; i++)
        apub[k].w[i] = ap.w[i];
    RING_PUBLISH();
    apub_i = k;
    pub_word = ev.cur & ~EV_CHG;
    pub_last = ev.last;
    pub_hold = ev.hold;
    pub_bpm10 = ev.clk_dt ? (600000000u + (ev.clk_dt >> 1)) / ev.clk_dt : 0u;
    RING_PUBLISH();
    pub_mr = mr_r;
}

#ifdef FLAT20_DUMMY_ENGINE
/* A stand-in for ms20_run of fixed length, to measure what the hardware alone varies by (the interrupts, the caches,
 * the USB): dummy_n rotations of a quadrature oscillator a frame (a dependent chain of float multiplies and adds, no
 * branch but the loops'), a quiet tone out. Patch, keys and knobs are read by nobody. dummy_n: FLAT20_DUMMY_ENGINE, or
 * 4 x CC 4's value (the length tried out without another build) */
static volatile uint32_t dummy_n = FLAT20_DUMMY_ENGINE;
static FM1_HOT void dummy_render(float *out, uint32_t n)
{
    static float c = 1.f, s;
    const float k = 0.0002f;                    /* (a turn of 0.0002 dummy_n a frame: 90 Hz .. 1.4 kHz) */
    uint32_t i, j, m = dummy_n;
    for (i = 0; i < n; i++) {
        for (j = 0; j < m; j++) {
            s += k * c;                         /* (the magic circle: stable, its amplitude bounded) */
            c -= k * s;
        }
        out[i] = 0.01f * s;
    }
}
/* (the engine stays in the image, where it was: the same layout) */
static void (*volatile dummy_keep)(ms20_t *, const ms20_patch_t *, const uint32_t *, float *, uint32_t)
    __attribute__((used)) = ms20_run;
#endif

/* n frames (a multiple of 32: the platform asks for 32 at a time, a half buffer in HALF_FRAMES / 32 calls), the half's
 * events read at its first */
static FM1_HOT void app_audio(int32_t *out, uint32_t n)
{
    static float buf[32];
    static uint32_t fr[32];
    uint32_t i, b;
#ifndef DINGHY_HOST
    uint32_t t0 = fm1_ticks();
#endif
    if (!syn_ok) {
        ms20_init(&syn);
        syn_ok = 1;
    }
    for (b = 0; b + 32u <= n; b += 32u, out += 32) {
        if (!ev.pos) {
            ev_block();
            syn.mg_midi_hz = ev.clk_dt ? 1000000.f / (float)ev.clk_dt : 0.f;
        }
        ev_call(ev.pos >> 5, fr);
#ifndef DIAG_NOFLOAT
#ifdef FLAT20_DUMMY_ENGINE
        dummy_render(buf, 32u);
#else
        ms20_run(&syn, &ap.p, fr, buf, 32u);
        sync_out_on = syn.sync_on;
        sync_out_mask = syn.sync_mask;
#endif
#endif
        for (i = 0; i < 32u; i++) {
#ifndef DIAG_NOFLOAT
            float x = buf[i] * 30000.f;           /* +-2.5 V at SIGNAL OUT: 0.92 of full scale */
            int32_t v = (int32_t)(x > 32767.f ? 32767.f : x < -32767.f ? -32767.f : x);
#else
            int32_t v = 0;
#endif
            out[i] += v;                        /* (APP_MONO: one channel) */
        }
        ev.pos += 32u;
        if (ev.pos == HALF_FRAMES) {
            ev_publish();
            ev.pos = 0;
            ev.frame += HALF_FRAMES;
        }
    }
#ifndef DINGHY_HOST
    {                                           /* (the platform asks for 32 frames at a time: 8 calls are a half buffer) */
        static uint32_t acc_t, acc_n;
        acc_t += fm1_ticks() - t0;              /* (ticks: one rounding a block, not eight) */
        acc_n += n;
        if (acc_n >= 256u) {                    /* a block: the same few integer steps whatever it took */
            uint32_t us = acc_t / FM1_TICKS_PER_US, d, b2;
            if (us > 16383u)
                us = 16383u;                    /* (STATE's most; and d * cpu_hmul stays in 32 bits) */
            if (us > cpu_peak)
                cpu_peak = us;
            if (us > cpu_link)
                cpu_link = us;
            if (us < cpu_min)
                cpu_min = us;
            cpu_n++;
            d = us - cpu_hbase;
            d &= ~(uint32_t)((int32_t)d >> 31); /* (under the window: bin 0) */
            b2 = d * cpu_hmul >> 16;
            b2 = b2 < LINK_NHIST - 1u ? b2 : LINK_NHIST - 1u;
            cpu_hist[b2] += cpu_hist[b2] < 16383u;
            acc_t = acc_n = 0;
        }
    }
#endif
}

/* APP_TICK (platform.c: the timer interrupt, 10 kHz, right after a step of the key scan): the keys and the PLAY / REC
 * buttons as they change, into the MIDI in ring as cable 2 (a note at key_base, the octave as the main loop has it when
 * the key goes down: its release lets go of that note), stamped now; the encoders' last detents' times (enc_t: the
 * main loop's stamps). A change the ring has no room for is tried again on the next tick. */
#ifndef DINGHY_HOST
static volatile uint32_t enc_t[7];
#endif
static void app_tick(void)
{
    static uint32_t pn, pb;
    static uint8_t kn[27];
    uint32_t n = fm1_in.notes, bt = fm1_in.buttons, x = n ^ pn, k;
    for (k = 0; x && k < 27u; k++) {
        if (!(x >> k & 1u))
            continue;
        if (n >> k & 1u) {
            uint32_t nt = mi_w - mi_r >= MIQ ? 255u : hb_key_note(H, key_base + k, k, 100u);   /* fm1-dock (take.py) */
            if (mi_w - mi_r >= MIQ)
                continue;
            if (nt < 128u && !midi_in_put(0x29u | 0x90u << 8 | nt << 16 | 100u << 24))
                continue;
            kn[k] = (uint8_t)nt;                /* (255: no note there; nothing to let go of) */
        } else if (kn[k] < 128u && !midi_in_put(0x28u | 0x80u << 8 | (uint32_t)kn[k] << 16)) {
            continue;
        }
        pn ^= 1u << k;
    }
    x = bt ^ pb;
    if ((x >> BTN_REC & 1u) && midi_in_put(0x2Bu | 0xB0u << 8 | 64u << 16 | (bt >> BTN_REC & 1u) * 127u << 24))
        pb ^= 1u << BTN_REC;
    if ((x >> BTN_PLAY & 1u) && (!(bt >> BTN_PLAY & 1u) || midi_in_put(0x2Bu | 0xB0u << 8 | EV_HOLD << 16 | 127u << 24)))
        pb ^= 1u << BTN_PLAY;
}

/* ---- the main loop's side of the events */
static uint32_t ev_now(void)                    /* (the main loop's own events' stamp when nothing earlier says when) */
{
#ifdef DINGHY_HOST
    return host_ticks();
#else
    return fm1_ticks();
#endif
}
/* an encoder's detents and when the last of them was scanned */
static int32_t enc_take(uint32_t e, uint32_t *t)
{
    int32_t v;
#ifdef DINGHY_HOST
    v = fm1_enc_take(e);
    *t = host_ticks();
#else
    v = fm1_enc_take(e);
    *t = fm1_ticks();                           /* fm1-dock: no scan time (take.py) */
#endif
    return v;
}
/* one of the main loop's events to the audio side (EVM_*), arrived at t; -1: the ring is full (the change is lost: the
 * main loop's view goes back to what plays when its events are all in, view_sync) */
static int ev_send(uint32_t kind, uint32_t a, uint32_t b, uint32_t t)
{
    if (mr_w - mr_r >= MRQ)
        return -1;
    mr_q[mr_w % MRQ] = 0x30u | kind | a << 8 | b << 16;
    mr_t[mr_w % MRQ] = t;
    RING_PUBLISH();
    mr_w++;
    return 0;
}
/* a preset to the audio side: the whole patch through the mailbox (mbox), once the last one is in */
static uint32_t load_at = ~0u, load_pend, load_pt;   /* (the main ring's index of the last EVM_LOAD; one waiting, its stamp) */
static int load_send(uint32_t t)
{
    if (load_at != ~0u && (int32_t)(pub_mr - load_at) <= 0)
        return -1;                              /* (the last is not in yet: the mailbox is still its) */
    memcpy(&mbox.p, &patch, sizeof patch);
    RING_PUBLISH();
    load_at = mr_w;
    if (ev_send(EVM_LOAD, 0u, 0u, t)) {
        load_at = ~0u;
        return -1;
    }
    return 0;
}
/* the main loop's view of the patch: what plays (apub), whenever its own changes are all in (else its own, ahead); the
 * wheel the same */
static int32_t wheel_view;
static int view_synced(void) { return pub_mr == mr_w && !load_pend; }
static void view_sync(void)
{
    uint32_t k;
    if (!view_synced())
        return;
    do {
        k = apub_i;
        RING_PUBLISH();
        memcpy(&patch, &apub[k].p, sizeof patch);
        RING_PUBLISH();
    } while (k != apub_i);                      /* (published again meanwhile: once more) */
    wheel_view = (int32_t)(pub_word >> MS_FR_WSH & 255u) - 127;
}
static void knob_send(uint32_t pi, uint32_t t)  /* knob pi as the view has it now */
{
    ev_send(EVM_KNOB, pi, ms20_knob(&patch, pi), t);
}
static void cables_send(const uint8_t old[MS_NCABLE][2], uint32_t t)   /* the cable ends the view has moved */
{
    uint32_t c, e;
    for (c = 0; c < MS_NCABLE; c++)
        for (e = 0; e < 2u; e++)
            if (patch.cable[c][e] != old[c][e])
                ev_send(EVM_CABLE, c * 2u + e, patch.cable[c][e], t);
}

/* ---- the controls: what the screen calls them and how it shows them */
enum { K_DIAL, K_BI, K_ENUM };                  /* 0.0 .. 10.0; -5.0 .. +5.0; one of four names */
typedef struct { uint8_t kind; const char *const *names; } pinfo_t;   /* (the panel's words for each: LOOK) */
static const char *const N_W1[4] = {"TRI", "SAW", "PULSE", "NOISE"};
static const char *const N_W2[4] = {"SAW", "SQR", "PULSE", "RING"};
static const char *const N_S1[4] = {"32'", "16'", "8'", "4'"};
static const char *const N_S2[4] = {"16'", "8'", "4'", "2'"};
static const pinfo_t PINFO[MS_NPARAM] = {
    [P_V1WAVE] = {K_ENUM, N_W1}, [P_V1PW] = {K_DIAL, 0}, [P_V1SCALE] = {K_ENUM, N_S1},
    [P_PORTA] = {K_DIAL, 0}, [P_V2WAVE] = {K_ENUM, N_W2}, [P_V2PITCH] = {K_BI, 0},
    [P_V2SCALE] = {K_ENUM, N_S2}, [P_TUNE] = {K_BI, 0}, [P_MIX1] = {K_DIAL, 0},
    [P_MIX2] = {K_DIAL, 0}, [P_FM_MG] = {K_DIAL, 0}, [P_FM_EG] = {K_DIAL, 0},
    [P_HP_CUT] = {K_DIAL, 0}, [P_HP_PEAK] = {K_DIAL, 0}, [P_HP_MG] = {K_DIAL, 0},
    [P_HP_EG] = {K_DIAL, 0}, [P_LP_CUT] = {K_DIAL, 0}, [P_LP_PEAK] = {K_DIAL, 0},
    [P_LP_MG] = {K_DIAL, 0}, [P_LP_EG] = {K_DIAL, 0}, [P_MG_WAVE] = {K_DIAL, 0},
    [P_MG_RATE] = {K_DIAL, 0}, [P_E1_DELAY] = {K_DIAL, 0}, [P_E1_ATK] = {K_DIAL, 0},
    [P_E1_REL] = {K_DIAL, 0}, [P_E2_HOLD] = {K_DIAL, 0}, [P_E2_ATK] = {K_DIAL, 0},
    [P_E2_DEC] = {K_DIAL, 0}, [P_E2_SUS] = {K_DIAL, 0}, [P_E2_REL] = {K_DIAL, 0},
    [P_VOLUME] = {K_DIAL, 0}, [P_ESP_CV] = {K_BI, 0},
    [P_ESP_LEVEL] = {K_DIAL, 0}, [P_ESP_LOW] = {K_DIAL, 0}, [P_ESP_HIGH] = {K_DIAL, 0},
    [P_ESP_THR] = {K_DIAL, 0},
};
#define NPAGE 10u
#define PG_PATCH 9u
static const struct { uint8_t p[4]; } PAGE[NPAGE] = {   /* each page's knobs, in order; its titles: SECT */
    {{P_V1WAVE, P_V1PW, P_V1SCALE, P_PORTA}},
    {{P_V2WAVE, P_V2PITCH, P_V2SCALE, P_TUNE}},
    {{P_MIX1, P_MIX2, P_FM_MG, P_FM_EG}},
    {{P_HP_CUT, P_HP_PEAK, P_HP_MG, P_HP_EG}},
    {{P_LP_CUT, P_LP_PEAK, P_LP_MG, P_LP_EG}},
    {{P_MG_WAVE, P_MG_RATE, P_E1_ATK, P_E1_REL}},
    {{P_E2_ATK, P_E2_DEC, P_E2_SUS, P_E2_REL}},
    {{P_E1_DELAY, P_E2_HOLD, P_VOLUME, P_ESP_CV}},
    {{P_ESP_LEVEL, P_ESP_LOW, P_ESP_HIGH, P_ESP_THR}},
    {{0, 0, 0, 0}},
};
/* the jacks as the MS-20's panel prints them: its own label, after the name of the box it belongs to where the label alone
 * (OUT, IN, CLOCK) would not say which jack. The MG's two OUTs are told apart on the panel by a picture of the wave:
 * TRIANGLE and SQUARE here, the picture on the screen (jack_mark). (*: an FM-1 jack, not on an MS-20) */
static const char *const SRC_NAME[MS_NSRC] = {"-", "KBD CV OUT", "KBD TRIG OUT", "MG OUT TRIANGLE", "MG OUT SQUARE",
    "EG 1 OUT", "EG 1 REV OUT", "EG 2 REV OUT", "S&H OUT", "VCA OUT", "WHITE", "PINK", "WHEEL", "SWITCH", "SIGNAL OUT",
    "PHONES", "AMP OUT", "BAND PASS OUT", "F-V CV OUT", "ENV OUT", "ESP TRIG OUT", "VCO 1 *", "VCO 2 *", "MIDI CLK *"};
static const char *const DST_NAME[MS_NDST] = {"-", "TOTAL", "FREQ", "VCO 1+2 CV IN", "VCO 2 CV IN", "EXT SIGNAL IN",
    "HP CUTOFF FREQ", "LP CUTOFF FREQ", "INITIAL GAIN", "TRIG IN", "EG 1 TRIG IN", "S&H IN", "S&H CLOCK", "VCA IN",
    "VCA CONTROL INPUT", "SIGNAL IN", "LINE OUT *", "SYNC OUT *"};
static const char *jack_name(uint32_t j)
{
    return j == 0u || j >= MS_NJACK ? "-" : j < MS_NSRC ? SRC_NAME[j] : DST_NAME[j - (MS_NSRC - 1u)];
}

/* ---- presets: 27 factory patches until SAVE overwrites a slot (blob 0); a new firmware starts from them again */
#define NPRESET 27u
#define W(i) ((i) * 32 + 16)                    /* a four-way switch's position as a stored value */
#define K(x) ((uint8_t)((x) * 12.7f + 0.5f))    /* a knob as its scale reads, 0 .. 10 */
static const ms20_patch_t FACTORY[NPRESET] = {
    /* every knob where a fresh panel would have it: dials at 0, the centred ones (PITCH, MASTER TUNE, CV ADJUST) at
     * their middle, and only what it takes to hear a key at 10: VCO 1's LEVEL, the low-pass's CUTOFF, EG2's SUSTAIN and
     * VOLUME. Both VCOs a sawtooth at 8'; no cables */
    {.name = "INIT", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(10), [P_LP_CUT] = K(10), [P_E2_SUS] = K(10), [P_VOLUME] = K(10), [P_ESP_CV] = 64}},
    /* The "Flat Beat" bass as GAK's KORG Sound Icons video sets it on an MS-20 mini: one square at 32', the low-pass
     * open with a little PEAK, EG2 with only a DECAY, and one cable: EG2's REV OUT into the low-pass's CUTOFF FREQ, its
     * EG2 / EXT at the top. The envelope upside down: the filter shuts as the note starts and opens as it dies away. */
    {.name = "FLAT BEAT", .p = {
        [P_V1WAVE] = W(2), [P_V1PW] = 0, [P_V1SCALE] = W(0), [P_PORTA] = K(2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64,
        [P_V2SCALE] = W(1), [P_TUNE] = 64, [P_MIX1] = K(9.5), [P_HP_CUT] = K(0.3), [P_LP_CUT] = K(10),
        [P_LP_PEAK] = K(4.5), [P_LP_EG] = K(10), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3), [P_E2_DEC] = K(1.6),
        [P_E2_SUS] = 0, [P_E2_REL] = 0, [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2),
        [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_EG2_REV), MS_JACK_IN(DST_LP_CUT)}}},
    /* The "Da Funk" lead as the same series sets it: two sawtooths a fourth apart, both PEAKs at 8, and EG1's OUT
     * (0 V rising to +5 V) into the high-pass's CUTOFF FREQ: the high-pass sweeps up into every note. */
    {.name = "DA FUNK", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_PORTA] = K(2.3), [P_V2WAVE] = W(0), [P_V2PITCH] = 99,
        [P_V2SCALE] = W(0), [P_TUNE] = 64, [P_MIX1] = K(9), [P_MIX2] = K(9), [P_HP_CUT] = K(0.5), [P_HP_PEAK] = K(8),
        [P_HP_EG] = K(9), [P_LP_CUT] = K(9.5), [P_LP_PEAK] = K(8), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3),
        [P_E1_ATK] = K(1.5), [P_E1_REL] = K(5), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10), [P_E2_REL] = K(3),
        [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4),
        [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_EG1), MS_JACK_IN(DST_HP_CUT)}}},
    /* both filters near singing, EG2 pulling the low-pass up from below (SUSTAIN at 6: the filters get EG2 less that) */
    {.name = "SCREAMER", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_PORTA] = K(3), [P_V2WAVE] = W(1), [P_V2PITCH] = 66,
        [P_V2SCALE] = W(1), [P_TUNE] = 64, [P_MIX1] = K(10), [P_MIX2] = K(10), [P_HP_CUT] = K(3.5),
        [P_HP_PEAK] = K(7.5), [P_LP_CUT] = K(6.5), [P_LP_PEAK] = K(8), [P_LP_EG] = K(7), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(3), [P_E2_ATK] = K(0.5), [P_E2_DEC] = K(4), [P_E2_SUS] = K(6), [P_E2_REL] = K(3),
        [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4),
        [P_ESP_THR] = K(3)}},
    /* the high-pass singing along (PEAK just past where it starts), swept by the MG */
    {.name = "HP SQUEAL", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(1), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(10), [P_HP_CUT] = K(4.5), [P_HP_PEAK] = K(9), [P_HP_MG] = K(6), [P_LP_CUT] = K(10),
        [P_MG_WAVE] = K(5), [P_MG_RATE] = K(0.8), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10), [P_E2_REL] = K(3),
        [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4),
        [P_ESP_THR] = K(3)}},
    {.name = "RING BELL", .p = {
        [P_V1WAVE] = W(2), [P_V1SCALE] = W(2), [P_V2WAVE] = W(3), [P_V2PITCH] = 100, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = 0, [P_MIX2] = K(10), [P_LP_CUT] = K(7.5), [P_LP_EG] = K(5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3),
        [P_E2_DEC] = K(5), [P_E2_SUS] = 0, [P_E2_REL] = K(5), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5),
        [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* The MS-20's "sample and hold" follows while its clock is high: the MG's rectangle, made narrow by WAVE FORM,
     * lets a moment of noise through and holds it. S&H OUT into TOTAL: the MG / T.EXT knobs now turn it up. */
    {.name = "S&H RANDOM", .p = {
        [P_V1WAVE] = W(2), [P_V1PW] = K(3), [P_V1SCALE] = W(2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1),
        [P_TUNE] = 64, [P_MIX1] = K(10), [P_FM_MG] = K(6.5), [P_LP_CUT] = K(6), [P_LP_PEAK] = K(6), [P_LP_MG] = K(5),
        [P_MG_WAVE] = K(9.4), [P_MG_RATE] = K(3.5), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10), [P_E2_REL] = K(1.5),
        [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4),
        [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_WHITE), MS_JACK_IN(DST_SH_IN)}, {MS_JACK_OUT(SRC_MG_RECT), MS_JACK_IN(DST_SH_CLOCK)}, {MS_JACK_OUT(SRC_SH), MS_JACK_IN(DST_TOTAL)}}},
    /* Vibrato that comes in late: the MG through the modulation VCA into TOTAL. With nothing in its CONTROL INPUT the
     * VCA is opened by EG1: DELAY and ATTACK are how late and how slowly. */
    {.name = "DELAY VIB", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(10), [P_FM_MG] = K(2.4), [P_LP_CUT] = K(7.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3),
        [P_E1_DELAY] = K(4), [P_E1_ATK] = K(4), [P_E1_REL] = K(2), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10),
        [P_E2_REL] = K(3), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2),
        [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_MG_TRI), MS_JACK_IN(DST_MVCA_IN)}, {MS_JACK_OUT(SRC_MVCA), MS_JACK_IN(DST_TOTAL)}}},
    /* the headphone output back into EXT SIGNAL IN: the MS-20's own overdrive (VOLUME is how much) */
    {.name = "FEEDBACK", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(1), [P_V2WAVE] = W(1), [P_V2PITCH] = 64, [P_V2SCALE] = W(0), [P_TUNE] = 64,
        [P_MIX1] = K(7), [P_MIX2] = K(7), [P_LP_CUT] = K(6), [P_LP_PEAK] = K(6), [P_LP_EG] = K(5), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(3), [P_E2_DEC] = K(4), [P_E2_SUS] = K(7), [P_E2_REL] = K(1.5), [P_VOLUME] = K(8.5),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_PHONES), MS_JACK_IN(DST_EXT_IN)}}},
    /* the MG's rectangle into TRIG IN: a trigger is a contact to ground, so the note sounds while the rectangle is low.
     * The keys only choose the pitch. */
    {.name = "AUTO TRIG", .p = {
        [P_V1WAVE] = W(2), [P_V1SCALE] = W(1), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(10), [P_LP_CUT] = K(4.5), [P_LP_PEAK] = K(6.5), [P_LP_EG] = K(7), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(4), [P_E2_DEC] = K(2.2), [P_E2_SUS] = 0, [P_E2_REL] = K(1), [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_MG_RECT), MS_JACK_IN(DST_TRIG)}}},
    /* no oscillator: the low-pass sings, EG2 throws its pitch down */
    {.name = "KICK", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = 0, [P_LP_CUT] = K(1.7), [P_LP_PEAK] = K(10), [P_LP_EG] = K(6.5), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(3), [P_E2_DEC] = K(2.3), [P_E2_SUS] = 0, [P_E2_REL] = K(2.3), [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    {.name = "WIND", .p = {
        [P_V1WAVE] = W(3), [P_V1SCALE] = W(2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(10), [P_HP_CUT] = K(4), [P_LP_CUT] = K(6), [P_LP_PEAK] = K(8.3), [P_LP_MG] = K(6.5),
        [P_MG_WAVE] = K(5), [P_MG_RATE] = K(0.2), [P_E2_ATK] = K(4.5), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10),
        [P_E2_REL] = K(5.5), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2),
        [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* EG1 / EXT: the VCOs get EG1 as -5 V at rest, so the note climbs to its pitch and falls away after */
    {.name = "EG1 SWOOP", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_V2WAVE] = W(1), [P_V2PITCH] = 64, [P_V2SCALE] = W(0), [P_TUNE] = 64,
        [P_MIX1] = K(10), [P_MIX2] = K(8), [P_FM_EG] = K(5.5), [P_LP_CUT] = K(7), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(3), [P_E1_ATK] = K(2.5), [P_E1_REL] = K(3.5), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10),
        [P_E2_REL] = K(4.5), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2),
        [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* a plug in VCO 2 CV IN takes VCO 2 off the keyboard: here the wheel is its pitch, in Hz / V (ALGORITHM) */
    {.name = "WHEEL>VCO2", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(8.5), [P_MIX2] = K(8.5), [P_LP_CUT] = K(7.5), [P_LP_PEAK] = K(4), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(3), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10), [P_E2_REL] = K(1.5), [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_WHEEL), MS_JACK_IN(DST_VCO2_CV)}}},
    /* The external signal processor listening to the synthesizer itself: its frequency-to-voltage converter plays
     * VCO 2 from VCO 1's pitch (CV ADJUST tunes it: at 10 the converter gives the keyboard's volts, unison at 8'),
     * with the converter's lag. SIGNAL LEVEL where PEAK lights, as the owner's manual has it set. */
    {.name = "F-V TRACK", .p = {
        [P_V1WAVE] = W(0), [P_V1SCALE] = W(2), [P_V2WAVE] = W(1), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(7), [P_MIX2] = K(9), [P_LP_CUT] = K(7.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3),
        [P_E2_DEC] = K(5), [P_E2_SUS] = K(10), [P_E2_REL] = K(1.5), [P_VOLUME] = K(10), [P_ESP_CV] = K(10),
        [P_ESP_LEVEL] = K(7), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_VCO1), MS_JACK_IN(DST_ESP_IN)}, {MS_JACK_OUT(SRC_ESP_FV), MS_JACK_IN(DST_VCO2_CV)}}},
    /* FLAT ALEX: one pulse at 32', both filters low with some PEAK (the high-pass tuned for a bump around 40-80 Hz), the
     * MG and EG2 sweeping the low-pass nearly all the way, EG2 a long decay to half. MG WAVE is the performance control:
     * 10 (the ramp) wubs, 0 (the sawtooth) snaps the filter open and lets it fall. Bb, A and C; on the last note, hold
     * it and turn MG RATE up. MG and EG2 into the low-pass are steep between 9 and 10: trim them by ear. */
    {.name = "FLAT ALEX", .p = {
        [P_V1WAVE] = W(2), [P_V1PW] = 0, [P_V1SCALE] = W(0), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1),
        [P_TUNE] = 64, [P_MIX1] = K(9.5), [P_MIX2] = 0, [P_HP_CUT] = K(1.7), [P_HP_PEAK] = K(4.5), [P_LP_CUT] = K(1.5),
        [P_LP_PEAK] = K(5), [P_LP_MG] = K(9.5), [P_LP_EG] = K(9.5), [P_MG_WAVE] = K(10), [P_MG_RATE] = K(1.7),
        [P_E2_ATK] = 0, [P_E2_DEC] = K(9.5), [P_E2_SUS] = K(4.5), [P_E2_REL] = 0, [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* Visage - "Fade to Grey" (1980): punchy resonant synth-pop bass */
    {.name = "FADE TO GRY", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(1), [P_V2WAVE] = W(1), [P_V2PITCH] = 65, [P_V2SCALE] = W(0), [P_TUNE] = 64,
        [P_MIX1] = K(9.5), [P_MIX2] = K(8.5), [P_HP_CUT] = K(1.5), [P_HP_PEAK] = K(3.5), [P_LP_CUT] = K(4.5),
        [P_LP_PEAK] = K(4.5), [P_LP_EG] = K(6.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3), [P_E2_DEC] = K(2.5),
        [P_E2_SUS] = K(2.5), [P_E2_REL] = K(1.5), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2),
        [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* The Normal - "Warm Leatherette" (1978): stark minimal-wave pulse bass */
    {.name = "LEATHERETTE", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(1), [P_V2WAVE] = W(1), [P_V2PITCH] = 64, [P_V2SCALE] = W(0), [P_TUNE] = 64,
        [P_MIX1] = K(9.5), [P_MIX2] = K(9.5), [P_HP_CUT] = K(1.8), [P_HP_PEAK] = K(5.5), [P_LP_CUT] = K(3.8),
        [P_LP_PEAK] = K(7.2), [P_LP_EG] = K(8.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3), [P_E2_DEC] = K(1.9),
        [P_E2_SUS] = K(1), [P_E2_REL] = K(1), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2),
        [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* Fad Gadget - "Collapsing New People" (1984): metallic ring-mod industrial bass/lead */
    {.name = "FAD GADGET", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(1), [P_V2WAVE] = W(3), [P_V2PITCH] = 84, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(8.5), [P_MIX2] = K(6.5), [P_HP_CUT] = K(2.5), [P_HP_PEAK] = K(6), [P_LP_CUT] = K(4.8),
        [P_LP_PEAK] = K(7), [P_LP_EG] = K(8), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3), [P_E2_DEC] = K(2.4),
        [P_E2_SUS] = K(1.5), [P_E2_REL] = K(1.5), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2),
        [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* Jean-Michel Jarre - "Equinoxe" / "Magnetic Fields" (1978-81): dual-filter cosmic lead (EG1 -> HPF) */
    {.name = "JARRE SWEEP", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(2), [P_PORTA] = K(2), [P_V2WAVE] = W(2), [P_V2PITCH] = 64,
        [P_V2SCALE] = W(2), [P_TUNE] = 64, [P_MIX1] = K(8.5), [P_MIX2] = K(6.5), [P_HP_CUT] = K(1.5),
        [P_HP_PEAK] = K(5), [P_HP_EG] = K(5.5), [P_LP_CUT] = K(4.2), [P_LP_PEAK] = K(7.8), [P_LP_MG] = K(3),
        [P_LP_EG] = K(6.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(1.8), [P_E1_ATK] = K(3.5), [P_E1_REL] = K(4.5),
        [P_E2_ATK] = K(1.8), [P_E2_DEC] = K(5.5), [P_E2_SUS] = K(5), [P_E2_REL] = K(4.5), [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_EG1), MS_JACK_IN(DST_HP_CUT)}}},
    /* Aphex Twin - "Didgeridoo" (1992): dual-formant resonant MG-modulated acid drone/bass */
    {.name = "DIDGERIDOO", .p = {
        [P_V1WAVE] = W(2), [P_V1PW] = K(7.5), [P_V1SCALE] = W(0), [P_V2WAVE] = W(0), [P_V2PITCH] = 64,
        [P_V2SCALE] = W(0), [P_TUNE] = 64, [P_MIX1] = K(9), [P_MIX2] = K(8), [P_HP_CUT] = K(3.2), [P_HP_PEAK] = K(8.2),
        [P_HP_MG] = K(5.5), [P_LP_CUT] = K(5.5), [P_LP_PEAK] = K(8.2), [P_LP_MG] = K(4.5), [P_MG_WAVE] = K(3.5),
        [P_MG_RATE] = K(4.2), [P_E2_DEC] = K(5), [P_E2_SUS] = K(10), [P_E2_REL] = K(2.5), [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* Stereolab - "French Disko" (1993): nasal motorik pulse organ/lead */
    {.name = "STEREOLAB", .p = {
        [P_V1WAVE] = W(2), [P_V1PW] = K(6.5), [P_V1SCALE] = W(2), [P_V2WAVE] = W(2), [P_V2PITCH] = 65,
        [P_V2SCALE] = W(2), [P_TUNE] = 64, [P_MIX1] = K(8.5), [P_MIX2] = K(7.5), [P_FM_MG] = K(1), [P_HP_CUT] = K(3.8),
        [P_HP_PEAK] = K(5.5), [P_LP_CUT] = K(8.2), [P_LP_PEAK] = K(4), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3.6),
        [P_E2_DEC] = 0, [P_E2_SUS] = K(10), [P_E2_REL] = K(0.8), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5),
        [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* Portishead - "Sour Times" (1994): theremin-like triangle lead with delayed vibrato */
    {.name = "SOUR TIMES", .p = {
        [P_V1WAVE] = W(0), [P_V1SCALE] = W(2), [P_PORTA] = K(5.2), [P_V2WAVE] = W(0), [P_V2PITCH] = 64,
        [P_V2SCALE] = W(1), [P_TUNE] = 64, [P_MIX1] = K(10), [P_FM_MG] = K(2.2), [P_LP_CUT] = K(6.8),
        [P_LP_PEAK] = K(3.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3.2), [P_E1_DELAY] = K(2.5), [P_E1_ATK] = K(3.5),
        [P_E1_REL] = K(2), [P_E2_ATK] = K(2), [P_E2_DEC] = K(5), [P_E2_SUS] = K(9), [P_E2_REL] = K(4.5),
        [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4),
        [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_MG_TRI), MS_JACK_IN(DST_MVCA_IN)}, {MS_JACK_OUT(SRC_MVCA), MS_JACK_IN(DST_TOTAL)}}},
    /* The Prodigy - "Voodoo People" (1994): screaming rave acid lead */
    {.name = "VOODOO PPL", .p = {
        [P_V1WAVE] = W(2), [P_V1PW] = K(6.5), [P_V1SCALE] = W(2), [P_PORTA] = K(2.8), [P_V2WAVE] = W(0),
        [P_V2PITCH] = 67, [P_V2SCALE] = W(1), [P_TUNE] = 64, [P_MIX1] = K(10), [P_MIX2] = K(10), [P_HP_CUT] = K(3),
        [P_HP_PEAK] = K(8), [P_LP_CUT] = K(5.2), [P_LP_PEAK] = K(8.5), [P_LP_EG] = K(7.5), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(3), [P_E2_DEC] = K(2.8), [P_E2_SUS] = K(4), [P_E2_REL] = K(1.8), [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* Air - "Sexy Boy" (1998): fuzzy detuned Moon Safari riff */
    {.name = "SEXY BOY", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(1), [P_PORTA] = K(1.5), [P_V2WAVE] = W(0), [P_V2PITCH] = 66,
        [P_V2SCALE] = W(1), [P_TUNE] = 64, [P_MIX1] = K(10), [P_MIX2] = K(9), [P_HP_CUT] = K(2.2), [P_HP_PEAK] = K(7),
        [P_LP_CUT] = K(6.5), [P_LP_PEAK] = K(7.5), [P_LP_EG] = K(4.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3),
        [P_E2_DEC] = K(3.5), [P_E2_SUS] = K(6), [P_E2_REL] = K(2), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5),
        [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* Goldfrapp - "Strict Machine" (2003): driving electroclash sub-saw + pulse bass */
    {.name = "STRICT MCH", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(0), [P_PORTA] = K(1.8), [P_V2WAVE] = W(2), [P_V2PITCH] = 65,
        [P_V2SCALE] = W(0), [P_TUNE] = 64, [P_MIX1] = K(10), [P_MIX2] = K(9), [P_HP_CUT] = K(2), [P_HP_PEAK] = K(7.5),
        [P_LP_CUT] = K(5.8), [P_LP_PEAK] = K(8), [P_LP_EG] = K(6.5), [P_MG_WAVE] = K(5), [P_MG_RATE] = K(3),
        [P_E2_DEC] = K(3), [P_E2_SUS] = K(7), [P_E2_REL] = K(1.8), [P_VOLUME] = K(10), [P_ESP_CV] = K(6.5),
        [P_ESP_LEVEL] = K(0.2), [P_ESP_LOW] = K(2), [P_ESP_HIGH] = K(4), [P_ESP_THR] = K(3)}},
    /* The external signal processor as a fuzz: SIGNAL OUT into its input amplifier,
     * and its BAND PASS OUT, not SIGNAL OUT, to the mixer (LINE OUT, the FM-1's). SIGNAL LEVEL is the drive: under
     * about 5 it is clean, past it the amplifier clips. LOW CUT and HIGH CUT are its tone. Crunchy: one sawtooth at
     * 16' through the high-pass with a lot of PEAK, the amplifier near the top (125: 9.8 on the screen) and the band
     * pass wide open */
    {.name = "ESP FUZZ", .p = {
        [P_V1WAVE] = W(1), [P_V1SCALE] = W(1), [P_V2WAVE] = W(0), [P_V2PITCH] = 64, [P_V2SCALE] = W(1), [P_TUNE] = 64,
        [P_MIX1] = K(10), [P_HP_CUT] = K(3.6), [P_HP_PEAK] = K(8.5), [P_LP_CUT] = K(10), [P_MG_WAVE] = K(5),
        [P_MG_RATE] = K(3), [P_E2_DEC] = K(0.3), [P_E2_SUS] = K(10), [P_E2_REL] = 0, [P_VOLUME] = K(10),
        [P_ESP_CV] = K(6.5), [P_ESP_LEVEL] = 125, [P_ESP_LOW] = 0, [P_ESP_HIGH] = K(10), [P_ESP_THR] = K(3)},
        .cable = {{MS_JACK_OUT(SRC_SIGNAL), MS_JACK_IN(DST_ESP_IN)}, {MS_JACK_OUT(SRC_ESP_BPF), MS_JACK_IN(DST_LINE_OUT)}}},
};
static ms20_patch_t bank[NPRESET];
static struct { uint8_t oct, preset, sync_out, mg_midi, mg_peak; } set = {0, 1, 0, 0, 0};

/* Bank in flash (blob 0): the build's stamp, then NPRESET patches. Until 1.0 a bank is only good for the build that
 * saved it: any other (a firmware installed since) finds another stamp and starts from FACTORY, the saves gone, and
 * so do the settings (ms20_main). FLAT20_STAMP: tools/build.py, a hash of the firmware's sources */
#ifndef FLAT20_STAMP
#ifdef DINGHY_HOST
#define FLAT20_STAMP 0u                         /* (the host build: tests write their own blob 0) */
#else
#error "FLAT20_STAMP: build with tools/build.py"
#endif
#endif
static struct { uint32_t stamp; ms20_patch_t bank[NPRESET]; } store;
_Static_assert(sizeof store <= SECTOR_MAX, "the bank fits its blob");
/* fm1-dock: a bank its FLAT-20 0.3.2 saved (format 3: 26 patches of 64 bytes, without f): the presets the player had
 * changed go in over the factory's (a preset left as 0.3.2's factory had it, by its hash, is the factory's of now);
 * the inputs' jacks are one up since (MIDI CLK is a new output before them). -1: no such bank (take.py) */
static int bank_032(void)
{
    static const uint32_t OLD[26] = {
        0x1FE58E3Cu, 0x099BBFF4u, 0x05C7322Du, 0x34E72B62u, 0xB76F5F03u, 0x3D4653CDu, 0x8B0A0449u, 0xA2429390u, 0xFFCB6279u,
        0xFF191F18u, 0x5DF7E104u, 0x0D2BE0B1u, 0xF7875C87u, 0xE3A1E4ABu, 0xBF47C7A6u, 0x640B927Fu, 0x2CC0BA06u, 0xBD1DE751u,
        0xBAE48D1Du, 0xD10A3D0Du, 0xD16EC92Du, 0xC883E91Du, 0x356387DEu, 0x301CBE29u, 0x1C5F8422u, 0x502ADB99u};
    static struct { uint32_t format; uint8_t b[26][64]; } o;
    uint32_t i, k, c;
    _Static_assert(NPRESET >= 26u && MS_NPARAM == 36u && MS_NCABLE == 8u && MS_NSRC == 24u, "0.3.2's patch");
    if (blob_load(0, &o, sizeof o) || o.format != 3u)
        return -1;
    memcpy(bank, FACTORY, sizeof bank);
    for (i = 0; i < 26u; i++) {
        uint32_t x = 2166136261u;
        for (k = 0; k < 64u; k++)
            x = (x ^ o.b[i][k]) * 16777619u;
        if (x == OLD[i])
            continue;
        memset(&bank[i], 0, sizeof bank[i]);
        memcpy(&bank[i], o.b[i], 64u);
        for (c = 0; c < 2u * MS_NCABLE; c++)
            if (bank[i].cable[c / 2u][c & 1u] > 22u)
                bank[i].cable[c / 2u][c & 1u]++;
    }
    return 0;
}
static int bank_load(void)
{
    if (blob_load(0, &store, sizeof store) || store.stamp != (uint32_t)FLAT20_STAMP)
        return bank_032();
    memcpy(bank, store.bank, sizeof bank);
    return 0;
}
static void bank_save(void)
{
    store.stamp = (uint32_t)FLAT20_STAMP;
    memcpy(store.bank, bank, sizeof bank);
    blob_save(0, &store, sizeof store);
}

static uint32_t eg_shown[2];                    /* the span EG1's and EG2's graphs show (eg_span); 0: start afresh */

static void load_preset(uint32_t i, uint32_t t)   /* (t: when it was asked for) */
{
    memcpy(&patch, &bank[i % NPRESET], sizeof patch);
    bump.on = 0;
    if (load_send(t)) {                         /* (the last preset not in yet: this one goes when it is) */
        load_pend = 1;
        load_pt = t;
    }
    eg_shown[0] = eg_shown[1] = 0;              /* (another patch: its envelopes' own spans, no hysteresis) */
}

/* ---- the player as the audio side last played it (ev_publish): the LEDs, the screen, the link */
static uint32_t pl_gate(void) { return (pub_word & MS_FR_GATE) != 0u; }
static uint32_t pl_button(void) { return (pub_word & MS_FR_BTN) != 0u; }
static int quiet(void) { return !pl_gate() && !syn.e2_st; }

/* ---- the screen: a piece of the MS-20's front panel. White print on black, sections ruled off with their titles, a
 * knob with its scale for each of the FM-1's four knobs, red lamps. The pictures and the lettering are drawn ahead
 * (tools/gen_panel_art.py -> gen/panel_art.h); here, integer only, the pointer, the scales and the rules.
 *   y   0 .. 117   the page: titles, four knobs
 *   y 118 .. 213   a graph of what the page does (or, for a moment, the preset's name when it changes)
 *   y 216 .. 239   the lamps (MG, TRIG, ESP, PEAK, HOLD, EDIT), the octave, the wheel
 * The patch panel's page takes the graph's place for its eight cables. */
#include "panel_art.h"
#define C_INK RGB(228, 226, 218)                /* the panel's print */
#define C_INK2 RGB(138, 138, 132)               /* quieter print: values, hints */
#define C_RULE RGB(120, 120, 116)
#define C_SEL RGB(44, 44, 40)
#define C_OUT RGB(230, 159, 0)                  /* a graph's signal; IN: what went into that stage (Okabe-Ito orange and */
#define C_IN RGB(86, 180, 233)                  /* sky blue: told apart with any of the common colour blindnesses) */
#define C_LOW RGB(230, 50, 35)                  /* the battery, nearly empty (as a lit lamp) */
#define BAND_H 124u
#define COL_W 60
#define GRAPH_Y 124u
#define GRAPH_H 90u
#define STATUS_Y 216u
#define KNOB_Y 63                               /* the knobs' centers in the band */
static const uint16_t CABLE_C[MS_NCABLE] = {    /* the Mac panel's cable colours, slot by slot */
    RGB(242, 199, 31), RGB(217, 64, 46), RGB(46, 122, 217), RGB(64, 173, 79),
    RGB(237, 138, 36), RGB(153, 92, 212), RGB(43, 186, 196), RGB(232, 232, 222)};

static char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *put_u(char *p, uint32_t v)
{
    char t[10];
    uint32_t n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = t[--n];
    return p;
}

/* A knob's reading on its scale, from where it is in sixteenths, rounded to the nearest: one decimal (0.0 .. 10.0,
 * -5.0 .. +5.0), or three while SEL is held or the knob has sixteenths, where a sixteenth is 0.005 of the scale
 * (10 / 2032, 5 / 1008): each fine detent changes the reading, and a coarse one reads the same in both. */
static uint32_t fine_view;                      /* SEL held on a knob page */
/* MG sync (set.mg_midi): the MG's FREQUENCY knob picks one of 13 divisions of the MIDI beat (ms20_run: MG_DIV), a
 * detent a division, not a continuous rate. The knob rests in the middle of the division's span of its 128 steps. */
#define MG_NDIV 13u
static const char *const MG_DIV_LBL[MG_NDIV] = {
    "4/1", "2/1", "1/1", "1/2", "1/4D", "1/4", "1/8D", "1/4T", "1/8", "1/8T", "1/16", "1/16T", "1/32"
};
static inline uint32_t mg_div_of(uint32_t p) { uint32_t d = (p * MG_NDIV) >> 7; return d >= MG_NDIV ? MG_NDIV - 1u : d; }
static inline int mg_synced(uint32_t pi) { return pi == P_MG_RATE && set.mg_midi; }
static inline int32_t mg_div_rest(uint32_t d) { return (int32_t)((d * 128u + 64u) / MG_NDIV); }   /* where a division's knob rests, 0..127 */
/* the scale while synced: a tick at each division, five named (1/16, 15 px, has no room beside its tick in a 60 px
 * column: the reading below says it) */
static const uint8_t MG_DIV_NAMED[5] = {0, 2, 5, 8, 12};                 /* 4/1, 1/1, 1/4, 1/8, 1/32 */
static void value_text(uint32_t pi, char *b)
{
    if (mg_synced(pi)) {
        *put_s(b, MG_DIV_LBL[mg_div_of(patch.p[pi])]) = 0;
        return;
    }
    uint32_t v = patch.p[pi], n = ms20_knob(&patch, pi), fine = fine_view || patch.f[pi] != 0u, a, d;
    int32_t x;
    const pinfo_t *f = &PINFO[pi];
    if (f->kind == K_ENUM) {
        *put_s(b, f->names[(v >> 5) & 3u]) = 0;
        return;
    }
    a = fine ? 1000u : 10u;                              /* (the scale's units, times a) */
    if (f->kind == K_BI) {                               /* -5 .. +5: 64 is 0, 1 and 127 are -5 and +5 */
        int32_t q = (int32_t)n - 64 * (int32_t)MS_FINE, r = 63 * (int32_t)MS_FINE;
        x = (q * 5 * (int32_t)a + (q < 0 ? -r / 2 : r / 2)) / r;
        if (x < -5 * (int32_t)a) x = -5 * (int32_t)a;    /* (0 is a little past -5) */
        *b++ = x < 0 ? '-' : '+';
        if (x < 0) x = -x;
    } else {                                             /* 0 .. 10 */
        x = (int32_t)((n * 10u * a + MS_KNOB_MAX / 2u) / MS_KNOB_MAX);
    }
    b = put_u(b, (uint32_t)x / a);
    *b++ = '.';
    for (d = a / 10u; d; d /= 10u)
        *b++ = (char)('0' + (uint32_t)x / d % 10u);
    *b = 0;
}

/* -- drawing: positions in 1/16 pixel ("q"), a pixel's coverage out of 16 (4 x 4 samples) */
static int32_t isin(int32_t d)                  /* degrees -> Q14 */
{
    d %= 360;
    if (d < 0) d += 360;
    return d <= 90 ? SIN_Q14[d] : d <= 180 ? SIN_Q14[180 - d] : d <= 270 ? -SIN_Q14[d - 180] : -SIN_Q14[360 - d];
}
static void polar(int32_t cx, int32_t cy, int32_t r, int32_t a, int32_t *x, int32_t *y)   /* a: clockwise from up */
{
    *x = cx + (r * isin(a)) / 16384;
    *y = cy - (r * isin(a + 90)) / 16384;
}
static void cv_mix(int32_t x, int32_t y, uint16_t c, uint32_t a)   /* c over the canvas, a / 16 of it */
{
    uint16_t *p;
    uint32_t o, r, g, b;
    y += cv_oy;
    CV_BREATHE(2u);                             /* fm1-dock (take.py) */
    if ((uint32_t)x >= cv_w || (uint32_t)y >= cv_h || !a)
        return;
    p = &cv_px[(uint32_t)y * cv_w + (uint32_t)x];
    if (a >= 16u) { *p = swap16(c); return; }
    o = swap16(*p);
    r = ((c >> 11) * a + (o >> 11) * (16u - a)) >> 4;
    g = (((c >> 5) & 63u) * a + ((o >> 5) & 63u) * (16u - a)) >> 4;
    b = ((c & 31u) * a + (o & 31u) * (16u - a)) >> 4;
    *p = swap16(r << 11 | g << 5 | b);
}
static uint32_t isqrt(uint32_t v)
{
    uint32_t r = 0, bit = 1u << 30;
    while (bit > v) bit >>= 2;
    for (; bit; bit >>= 2) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
    }
    return r;
}
/* a stroke from a to b (q), hw (q) either side of it, round ends */
static void cv_seg(int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t hw, uint16_t c)
{
    int32_t dx = bx - ax, dy = by - ay, len = (int32_t)isqrt((uint32_t)(dx * dx + dy * dy)), ux, uy, x, y, i, j;
    int32_t x0 = ((ax < bx ? ax : bx) - hw) >> 4, x1 = ((ax > bx ? ax : bx) + hw) >> 4;
    int32_t y0 = ((ay < by ? ay : by) - hw) >> 4, y1 = ((ay > by ? ay : by) + hw) >> 4;
    ux = len ? dx * 1024 / len : 1024;
    uy = len ? dy * 1024 / len : 0;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            uint32_t n = 0;
            for (j = 0; j < 4; j++)
                for (i = 0; i < 4; i++) {
                    int32_t qx = x * 16 + 2 + 4 * i - ax, qy = y * 16 + 2 + 4 * j - ay;
                    int32_t t = (qx * ux + qy * uy) / 1024, e = (qx * uy - qy * ux) / 1024;
                    if (t < 0) e = (int32_t)isqrt((uint32_t)(qx * qx + qy * qy));
                    else if (t > len) { int32_t rx = qx - dx, ry = qy - dy; e = (int32_t)isqrt((uint32_t)(rx * rx + ry * ry)); }
                    if (e < 0) e = -e;
                    n += e <= hw;
                }
            cv_mix(x, y, c, n);
        }
}
static void cv_img(int32_t x, int32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    uint32_t i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            cv_mix(x + (int32_t)i, y + (int32_t)j, px[j * w + i], 16u);
}
static int32_t text_c(int32_t cx, int32_t y, const felucca_font_t *f, const char *s, uint16_t c)
{
    return cv_text(cx - text_w(f, s) / 2, y, f, s, c);
}
static void hline(int32_t x, int32_t y, int32_t w, uint16_t c) { cv_rect(x, y, w, 1, c); }
static void vline(int32_t x, int32_t y, int32_t h, uint16_t c) { cv_rect(x, y, 1, h, c); }

/* the switches' and the scales' little pictures, centred on (x, y) in q: as printed on the panel */
enum { M_TRI = 1, M_SAW, M_RAMP, M_SQR, M_PULSE, M_NARROW, M_NOISE, M_PWM };
static uint16_t mark_ink = C_INK;             /* (the MG graph's caption draws them in its traces' colours) */
static void mark(int32_t m, int32_t x, int32_t y)
{
    const int32_t w = 56, h = 42, s = 9;        /* half width, half height, stroke (q) */
    switch (m) {
    case M_TRI: cv_seg(x - w, y + h, x, y - h, s, mark_ink); cv_seg(x, y - h, x + w, y + h, s, mark_ink); break;
    case M_SAW: cv_seg(x - w, y + h, x - w, y - h, s, mark_ink); cv_seg(x - w, y - h, x + w, y + h, s, mark_ink); break;
    case M_RAMP: cv_seg(x - w, y + h, x + w, y - h, s, mark_ink); cv_seg(x + w, y - h, x + w, y + h, s, mark_ink); break;
    case M_SQR: case M_PULSE: case M_NARROW: {
        int32_t f = m == M_SQR ? 0 : m == M_PULSE ? -w * 5 / 10 : -w * 7 / 10;
        cv_seg(x - w, y + h, x - w, y - h, s, mark_ink); cv_seg(x - w, y - h, x + f, y - h, s, mark_ink);
        cv_seg(x + f, y - h, x + f, y + h, s, mark_ink); cv_seg(x + f, y + h, x + w, y + h, s, mark_ink);
        break;
    }
    case M_NOISE: {
        static const int8_t ys[8] = {0, -10, 6, -4, 10, -8, 3, 0};
        int32_t i;
        for (i = 0; i < 7; i++)
            cv_seg(x - w + i * 2 * w / 7, y + ys[i] * h / 10, x - w + (i + 1) * 2 * w / 7, y + ys[i + 1] * h / 10, s, mark_ink);
        break;
    }
    case M_PWM:                                 /* a pulse whose width moves: an arrow across its top */
        mark(M_PULSE, x, y);
        cv_seg(x - w, y - h - 24, x + w, y - h - 24, 7, mark_ink);
        cv_seg(x + w, y - h - 24, x + w - 20, y - h - 40, 7, mark_ink);
        cv_seg(x - w, y - h - 24, x - w + 20, y - h - 40, 7, mark_ink);
        break;
    }
}

/* -- the controls as the panel prints them */
enum { S_DIAL, S_BI, S_PW, S_MGWAVE, S_SW };    /* the scale around a knob */
typedef struct { const char *l1, *l2; uint8_t scale; int8_t marks[4]; } look_t;   /* marks: a picture, or -1..-4 a name */
static const look_t LOOK[MS_NPARAM] = {
    [P_V1WAVE] = {"WAVE FORM", 0, S_SW, {M_TRI, M_SAW, M_PWM, M_NOISE}}, [P_V1PW] = {"PW", 0, S_PW, {0}},
    [P_V1SCALE] = {"SCALE", 0, S_SW, {-1, -2, -3, -4}}, [P_PORTA] = {"TIME", 0, S_DIAL, {0}},
    [P_V2WAVE] = {"WAVE FORM", 0, S_SW, {M_SAW, M_SQR, M_PULSE, -4}}, [P_V2PITCH] = {"PITCH", 0, S_BI, {0}},
    [P_V2SCALE] = {"SCALE", 0, S_SW, {-1, -2, -3, -4}}, [P_TUNE] = {"", 0, S_BI, {0}},
    [P_MIX1] = {"VCO 1 LEVEL", 0, S_DIAL, {0}}, [P_MIX2] = {"VCO 2 LEVEL", 0, S_DIAL, {0}},
    [P_FM_MG] = {"MG/T.EXT", 0, S_DIAL, {0}}, [P_FM_EG] = {"EG1/EXT", 0, S_DIAL, {0}},
    [P_HP_CUT] = {"CUTOFF", "FREQUENCY", S_DIAL, {0}}, [P_HP_PEAK] = {"PEAK", 0, S_DIAL, {0}},
    [P_HP_MG] = {"MG/T.EXT", 0, S_DIAL, {0}}, [P_HP_EG] = {"EG2/EXT", 0, S_DIAL, {0}},
    [P_LP_CUT] = {"CUTOFF", "FREQUENCY", S_DIAL, {0}}, [P_LP_PEAK] = {"PEAK", 0, S_DIAL, {0}},
    [P_LP_MG] = {"MG/T.EXT", 0, S_DIAL, {0}}, [P_LP_EG] = {"EG2/EXT", 0, S_DIAL, {0}},
    [P_MG_WAVE] = {"WAVE FORM", 0, S_MGWAVE, {0}}, [P_MG_RATE] = {"FREQUENCY", 0, S_DIAL, {0}},
    [P_E1_DELAY] = {"DELAY TIME", 0, S_DIAL, {0}}, [P_E1_ATK] = {"ATTACK", "TIME", S_DIAL, {0}},
    [P_E1_REL] = {"RELEASE", "TIME", S_DIAL, {0}}, [P_E2_HOLD] = {"HOLD TIME", 0, S_DIAL, {0}},
    [P_E2_ATK] = {"ATTACK", "TIME", S_DIAL, {0}}, [P_E2_DEC] = {"DECAY", "TIME", S_DIAL, {0}},
    [P_E2_SUS] = {"SUSTAIN", "LEVEL", S_DIAL, {0}}, [P_E2_REL] = {"RELEASE", "TIME", S_DIAL, {0}},
    [P_VOLUME] = {"VOLUME", 0, S_DIAL, {0}}, [P_ESP_CV] = {"CV ADJUST", 0, S_BI, {0}},
    [P_ESP_LEVEL] = {"SIGNAL", "LEVEL", S_DIAL, {0}}, [P_ESP_LOW] = {"LOW CUT", "FREQ", S_DIAL, {0}},
    [P_ESP_HIGH] = {"HIGH CUT", "FREQ", S_DIAL, {0}}, [P_ESP_THR] = {"THRESHOLD", "LEVEL", S_DIAL, {0}},
};
/* each page's sections: a title (one or two lines, as the panel sets them) over n columns from column c */
typedef struct { const char *t1, *t2; uint8_t c, n; } sect_t;
static const sect_t SECT[NPAGE][4] = {
    {{"VOLTAGE CONTROLLED", "OSCILLATOR 1", 0, 3}, {"PORTAMENTO", 0, 3, 1}},
    {{"VOLTAGE CONTROLLED", "OSCILLATOR 2", 0, 3}, {"MASTER", "TUNE", 3, 1}},
    {{"VCO MIXER", 0, 0, 2}, {"FREQUENCY", "MODULATION", 2, 2}},
    {{"VOLTAGE CONTROLLED", "HIGHPASS FILTER", 0, 4}},
    {{"VOLTAGE CONTROLLED", "LOWPASS FILTER", 0, 4}},
    {{"MODULATION", "GENERATOR", 0, 2}, {"ENVELOPE", "GENERATOR 1", 2, 2}},
    {{"ENVELOPE", "GENERATOR 2", 0, 4}},
    {{"EG 1", 0, 0, 1}, {"EG 2", 0, 1, 1}, {"", 0, 2, 1}, {"F-V", "CONVERTER", 3, 1}},   /* (VOLUME: no box on the panel) */
    {{"EXTERNAL SIGNAL", "PROCESSOR", 0, 4}},
    {{"PATCH PANEL", 0, 0, 4}},
};

/* the battery, top right: three bars at the stock firmware's thresholds (ADC 531 / 561 / 591, not yet checked against
 * a meter), red with none left, a bolt while a USB host powers it (platform.c: batt_raw, batt_ext) */
static uint32_t batt_shown = 3u;                /* 0 .. 3 bars, 4 = USB power */
static uint32_t batt_now(void)
{
    static const int32_t th[3] = {531, 561, 591};
    uint32_t l = batt_shown > 3u ? 3u : batt_shown;
    if (batt_ext()) return 4u;
    if (!batt_raw) return batt_shown;           /* (not read yet) */
    while (l < 3u && batt_raw >= th[l] + 4) l++;   /* a level moves once the reading is 4 past it: the ADC wanders */
    while (l > 0u && batt_raw < th[l - 1u] - 4) l--;
    return l;
}
static void batt_paint(int32_t x0)              /* at x 221 .. 235, y 0 .. 6 of the screen */
{
    int32_t x = 221 - x0, i;
    uint16_t c = batt_shown == 0u ? C_LOW : C_INK;
    cv_rect(x, 0, 13, 1, c); cv_rect(x, 6, 13, 1, c); cv_rect(x, 0, 1, 7, c); cv_rect(x + 12, 0, 1, 7, c);
    cv_rect(x + 13, 2, 2, 3, c);
    if (batt_shown == 4u) {                     /* a bolt */
        int32_t q = x * 16;
        cv_seg(q + 128, 24, q + 84, 60, 10, C_OUT);
        cv_seg(q + 84, 60, q + 124, 56, 10, C_OUT);
        cv_seg(q + 124, 56, q + 80, 92, 10, C_OUT);
    } else {
        for (i = 0; i < (int32_t)batt_shown; i++) cv_rect(x + 2 + 3 * i, 2, 2, 3, c);
    }
}
static void draw_batt(void)
{
    cv_begin(16, 7, C_BLACK);
    batt_paint(221);
    cv_blit(221, 0);
}

/* the page's titles and rules, as seen through a canvas whose left edge is at x0 on the screen */
static void draw_frame(uint32_t pg, int32_t x0)
{
    uint32_t s;
    for (s = 0; s < 4u && SECT[pg][s].t1; s++) {
        const sect_t *t = &SECT[pg][s];
        int32_t x = (int32_t)t->c * COL_W - x0, w = (int32_t)t->n * COL_W, l;
        if (t->c)
            vline(x, 8, (int32_t)BAND_H - 9, C_RULE);
        for (l = 0; l < 2; l++) {
            const char *z = l ? t->t2 : t->t1;
            const felucca_font_t *f = text_w(&FONT_TTL, z ? z : "") > w - 6 ? &FONT_LBL : &FONT_TTL;   /* (a long one, smaller) */
            if (!z) break;
            if (w >= 2 * COL_W) cv_text(x + 5, 8 + 10 * l, f, z, C_INK);
            else text_c(x + w / 2, 8 + 10 * l, f, z, C_INK);
        }
    }
    if (pg != PG_PATCH) hline(-x0, (int32_t)BAND_H - 1, 240, C_RULE);
    batt_paint(x0);
    for (s = 0; s < NPAGE; s++) {               /* where we are: a dot for each page, this one drawn out long */
        int32_t cx = (120 - (int32_t)(NPAGE - 1u) * 5 + (int32_t)s * 10 - x0) * 16 + 8;
        if (s == pg) cv_seg(cx - 56, 3 * 16 + 8, cx + 56, 3 * 16 + 8, 22, C_INK);
        else cv_seg(cx, 3 * 16 + 8, cx, 3 * 16 + 8, 20, C_RULE);
    }
}

/* a knob and its scale, centred on (cx, cy) pixels in the canvas */
static void draw_knob(uint32_t pi, int32_t cx, int32_t cy)
{
    const look_t *lk = &LOOK[pi];
    int32_t qx = cx * 16 + 8, qy = cy * 16 + 8, v = patch.p[pi], a, i, x0, y0, x1, y1;
    char s[12];
    if (lk->scale == S_SW) {                    /* a four-way switch: a mark at each position */
        static const int16_t ang[4] = {-45, -15, 15, 45};
        for (i = 0; i < 4; i++) {
            polar(qx, qy, 248, ang[i], &x0, &y0);
            polar(qx, qy, 296, ang[i], &x1, &y1);
            cv_seg(x0, y0, x1, y1, 8, C_INK);
            polar(qx, qy, 26 * 16, ang[i], &x0, &y0);
            if (lk->marks[i] > 0) mark(lk->marks[i], x0, y0);
            else text_c(x0 >> 4, (y0 >> 4) - 4, &FONT_LBL, PINFO[pi].names[-lk->marks[i] - 1], C_INK);
        }
        a = ang[(v >> 5) & 3];
    } else if (mg_synced(pi)) {                 /* the MG on the MIDI clock: a tick a division, where its detent rests */
        for (i = 0; i < (int32_t)MG_NDIV; i++) {
            int32_t t = -150 + (mg_div_rest((uint32_t)i) * (int32_t)MS_FINE * 300 + 63 * (int32_t)MS_FINE) / (int32_t)MS_KNOB_MAX;
            polar(qx, qy, 248, t, &x0, &y0);
            polar(qx, qy, 284, t, &x1, &y1);
            cv_seg(x0, y0, x1, y1, 7, C_INK);
        }
        for (i = 0; i < 5; i++) {               /* each name just clear of its tick's end: its box's nearest edge at 18.5 px */
            const char *n = MG_DIV_LBL[MG_DIV_NAMED[i]];
            int32_t t = -150 + (mg_div_rest(MG_DIV_NAMED[i]) * (int32_t)MS_FINE * 300 + 63 * (int32_t)MS_FINE) / (int32_t)MS_KNOB_MAX;
            int32_t sx = isin(t), sy = isin(t + 90), w = text_w(&FONT_NUM, n);
            int32_t r = 296 + (w * 8 * (sx < 0 ? -sx : sx) + 64 * (sy < 0 ? -sy : sy)) / 16384;
            polar(qx, qy, r, t, &x0, &y0);
            text_c(x0 >> 4, (y0 >> 4) - 3, &FONT_NUM, n, C_INK);
        }
        a = -150 + ((int32_t)ms20_knob(&patch, pi) * 300 + 63 * (int32_t)MS_FINE) / (int32_t)MS_KNOB_MAX;
    } else {                                    /* a pot: ticks at 0 .. 10 over 300 degrees */
        for (i = 0; i <= 10; i++) {
            int32_t t = -150 + 30 * i;
            polar(qx, qy, 248, t, &x0, &y0);
            polar(qx, qy, 288, t, &x1, &y1);
            cv_seg(x0, y0, x1, y1, 7, C_INK);
            if (lk->scale == S_DIAL || lk->scale == S_BI) {
                char *p = s;
                if (lk->scale == S_DIAL) p = put_u(p, (uint32_t)i);
                else { if (i != 5) *p++ = i < 5 ? '-' : '+'; p = put_u(p, (uint32_t)(i < 5 ? 5 - i : i - 5)); }
                *p = 0;
                polar(qx, qy, lk->scale == S_BI ? 24 * 16 : 23 * 16, t, &x0, &y0);
                text_c(x0 >> 4, (y0 >> 4) - 3, &FONT_NUM, s, C_INK);
            }
        }
        if (lk->scale == S_PW) {
            polar(qx, qy, 25 * 16, -150, &x0, &y0); mark(M_SQR, x0 - 16, y0);
            polar(qx, qy, 25 * 16, 150, &x0, &y0); mark(M_NARROW, x0 + 16, y0);
        } else if (lk->scale == S_MGWAVE) {
            polar(qx, qy, 24 * 16, 0, &x0, &y0); mark(M_TRI, x0, y0);
            polar(qx, qy, 25 * 16, -150, &x0, &y0); mark(M_SAW, x0 - 16, y0);
            polar(qx, qy, 25 * 16, 150, &x0, &y0); mark(M_RAMP, x0 + 16, y0);
        }
        a = -150 + ((int32_t)ms20_knob(&patch, pi) * 300 + 63 * (int32_t)MS_FINE) / (int32_t)MS_KNOB_MAX;
    }
    cv_img(cx - KNOB_C, cy - KNOB_C, KNOB_N, KNOB_N, KNOB_PX);
    polar(qx, qy, 3 * 16, a, &x0, &y0);
    polar(qx, qy, (KNOB_R - 1) * 16, a, &x1, &y1);
    cv_seg(x0, y0, x1, y1, 13, C_INK);
}

static void draw_col(uint32_t pg, uint32_t k)   /* one knob's column of the band */
{
    uint32_t pi = PAGE[pg].p[k];
    const look_t *lk = &LOOK[pi];
    char v[12];
    int32_t y = KNOB_Y + 27;
    cv_begin(COL_W, BAND_H, C_BLACK);
    draw_frame(pg, (int32_t)k * COL_W);
    draw_knob(pi, COL_W / 2, KNOB_Y);
    text_c(COL_W / 2, y, &FONT_LBL, mg_synced(pi) ? "RATE" : lk->l1, C_INK);
    if (lk->l2) text_c(COL_W / 2, y + 10, &FONT_LBL, lk->l2, C_INK);
    value_text(pi, v);
    text_c(COL_W / 2, y + 22, &FONT_LBL, v, C_INK2);
    cv_blit(k * (uint32_t)COL_W, 0);
}

/* one end of a cable on the patch page: the jack's name in w pixels (smaller if it must be), the MG's OUTs with the
 * picture of their wave as the panel has it; "LOOSE" if only the other end is in, "-" if neither */
static void jack_text(int32_t x, int32_t y, int32_t w, uint32_t j, uint32_t other, uint16_t col)
{
    const char *n = j ? jack_name(j) : other ? "LOOSE" : "-";
    const felucca_font_t *f;
    int32_t m = j == MS_JACK_OUT(SRC_MG_TRI) ? M_TRI : j == MS_JACK_OUT(SRC_MG_RECT) ? M_SQR : 0;
    if (m) n = "MG OUT";
    f = text_w(&FONT_TTL, n) + (m ? 18 : 0) > w ? &FONT_LBL : &FONT_TTL;
    x = cv_text(x, y, f, n, j ? col : C_INK2);
    if (m) mark(m, (x + 9) * 16, (y + 4) * 16);
}

/* what the FM-1 plays, under the cables: LINE OUT * (the lead to the mixer) and what is in it. With no plug, its normal:
 * SIGNAL OUT, dim; a cable in it, the jack at its other end in that cable's colour ("LOOSE": a plug to nothing, silence) */
static void draw_line_out(int32_t y)
{
    const uint32_t lo = MS_JACK_IN(DST_LINE_OUT);
    uint32_t c, from = 0, cab = MS_NCABLE;
    int32_t x, q = (y + 4) * 16;
    for (c = 0; c < MS_NCABLE; c++)
        if (patch.cable[c][0] == lo || patch.cable[c][1] == lo) { cab = c; from = patch.cable[c][patch.cable[c][0] == lo]; }
    hline(2, y - 3, 236, C_RULE);
    x = cv_text(10, y, &FONT_LBL, "TO THE MIXER: LINE OUT *", C_INK2);
    cv_seg((x + 5) * 16, q, (x + 17) * 16, q, 9, C_INK2);  /* an arrow back, from the source */
    cv_seg((x + 5) * 16, q, (x + 10) * 16, q - 56, 9, C_INK2);
    cv_seg((x + 5) * 16, q, (x + 10) * 16, q + 56, 9, C_INK2);
    if (cab == MS_NCABLE) {
        x = cv_text(x + 22, y, &FONT_LBL, "SIGNAL OUT", C_INK);
        cv_text(x + 4, y, &FONT_LBL, "(NORMAL)", C_INK2);
    } else {
        cv_text(x + 22, y, &FONT_LBL, from ? jack_name(from) : "LOOSE", CABLE_C[cab]);
    }
}

static void draw_patch(uint32_t sel, int32_t y0, uint32_t h)   /* the patch panel: eight cables, the chosen one lit */
{
    uint32_t c;
    cv_begin(240, h, C_BLACK);                  /* (rows y0 .. y0 + h of it: a canvas holds 240 x 64) */
    cv_oy = -y0;
    draw_frame(PG_PATCH, 0);
    cv_text(236 - text_w(&FONT_LBL, "K1 CABLE  K2 K3 ENDS  K4 PULL"), 10, &FONT_LBL, "K1 CABLE  K2 K3 ENDS  K4 PULL", C_INK2);
    for (c = 0; c < MS_NCABLE; c++) {
        uint32_t a = patch.cable[c][0], b = patch.cable[c][1];
        int32_t y = 26 + (int32_t)c * 22, q = (y + 10) * 16 + 8;
        uint16_t col = a || b ? C_INK : C_INK2;
        if (c == sel) cv_rect(2, y, 236, 21, C_SEL);
        text_c(10, y + 7, &FONT_LBL, (const char[]){(char)('1' + c), 0}, C_INK2);
        if (a || b) cv_seg(18 * 16, q, 26 * 16, q, 48, CABLE_C[c]);   /* the cable's colour, as on the Mac panel */
        else cv_seg(18 * 16, q, 26 * 16, q, 10, C_RULE);
        jack_text(32, y + 7, 92, a, b, col);
        cv_seg(127 * 16, q, 139 * 16, q, 9, C_INK2);       /* the panel's arrow */
        cv_seg(139 * 16, q, 134 * 16, q - 56, 9, C_INK2);
        cv_seg(139 * 16, q, 134 * 16, q + 56, 9, C_INK2);
        jack_text(144, y + 7, 92, b, a, col);
    }
    draw_line_out(204);
    cv_oy = 0;
    cv_blit(0, (uint32_t)y0);
}

static void draw_band(uint32_t pg, uint32_t sel, uint32_t cols)   /* cols: which knob columns (bit k), 15 = all */
{
    uint32_t k;
    if (pg == PG_PATCH) {                       /* (the patch panel takes the graph's place too) */
        for (k = 0; k < 4u; k++)
            draw_patch(sel, (int32_t)(k * (STATUS_Y / 4u)), STATUS_Y / 4u);
        return;
    }
    for (k = 0; k < 4u; k++)
        if (cols >> k & 1u)
            draw_col(pg, k);
}

/* ---- the graph under the knobs: what the page does. The oscillators', the mixer's, the filters' and the ESP's pages:
 * a scope on that signal, straight from the engine (syn.scope). The envelopes' and the MG's: their shapes, worked out
 * from the knobs with the engine's own resistors and capacitors (ms20.h), to scale. */
static int16_t gr_lo[2][240], gr_hi[2][240];    /* each trace's extent in each pixel column (y) */
static uint16_t gr_col[2];
static uint32_t gr_n;                           /* traces */
static const char *gr_l1, *gr_l2, *gr_cl, *gr_cr;   /* captions: top left, top middle; under the graph, left and right */
static uint16_t gr_ccl, gr_ccr;
static uint32_t gr_inline;                      /* the right caption follows the left one (not right-aligned) */
static const char *gr_c2;                       /* the second graph's caption, under its half (C_OUT) */
static char gr_r[24];
static int32_t gr_mark[4], gr_nmark;            /* x of the dashed lines (the key let go) */
static int16_t gr_tick[256];                    /* x of the envelopes' time ticks, under the trace (eg_ticks) */
static uint8_t gr_tmaj[256];                    /* ... and which are the taller ones */
static uint32_t gr_ntick;
static int32_t gr_mid;                          /* a scope's 0 V line, or -1 */
static int16_t snap[MS_SCOPE_N];

static void trace_pt(uint32_t t, int32_t x, int32_t y, int32_t py)   /* a curve's point, joined to the last one */
{
    if (x < 0 || x >= 240) return;
    gr_lo[t][x] = (int16_t)(y < py ? y : py);
    gr_hi[t][x] = (int16_t)(y > py ? y : py);
}
static void trace_clear(void)
{
    uint32_t t, x;
    for (t = 0; t < 2u; t++)
        for (x = 0; x < 240u; x++) gr_lo[t][x] = 1, gr_hi[t][x] = 0;   /* (lo > hi: nothing) */
    gr_n = 0; gr_nmark = 0; gr_ntick = 0; gr_mid = -1; gr_l1 = gr_l2 = gr_cl = gr_cr = gr_c2 = 0; gr_inline = 0; gr_r[0] = 0;
}

/* an RC's time constant in microseconds: a pot of rmax ohms on an A taper at knob step v, rmin in series, c in nF */
static uint32_t tau_us(uint32_t v, uint32_t rmax, uint32_t rmin, uint32_t c_nf)
{
    uint32_t r = (TAPER_Q16[v & 127u] * (rmax >> 8) >> 8) + rmin;   /* ohms (32 bits all the way: no 64-bit divide here) */
    return r * (c_nf / 10u) / 100u;
}
static int32_t decay_q12(uint32_t t, uint32_t tau)   /* exp(-t / tau), Q12 */
{
    uint32_t i, k, f;
    while (t > 8388607u) { t >>= 1; tau >>= 1; }   /* (t x 512 in 32 bits) */
    i = tau ? t * 512u / tau : 1u << 20;
    k = i >> 4; f = i & 15u;
    if (k >= 256u) return 0;
    return (int32_t)((EXP_Q12[k] * (16u - f) + EXP_Q12[k + 1u] * f) >> 4);
}
/* An envelope graph's width in time: 10 MS, 20, 50, 100 ... 100 S, the title saying which (eg_title). Only crossing one
 * of these rescales the graph, so a time knob shows as its segment growing or shrinking, not as the others squeezed to
 * make room. And as an auto-ranging meter's range, with hysteresis: it grows the moment the envelope outgrows it, but
 * shrinks under a turning knob only when the envelope has fallen below a quarter of it, and otherwise once the knobs
 * have been still for EG_SETTLE_MS. The two thresholds are far apart, so a knob at the edge of two spans cannot make
 * the graph flicker between them. env: 0 EG1, 1 EG2 */
#define EG_SETTLE_MS 1000u
static uint32_t t_turn, turn_settle;            /* the last knob edit (fm1_ms); a redraw owed when the knobs come to rest */
static uint32_t eg_span(uint32_t env, uint32_t total)
{
    static const uint32_t SPAN[] = {10000u, 20000u, 50000u, 100000u, 200000u, 500000u, 1000000u, 2000000u, 5000000u,
                                    10000000u, 20000000u, 50000000u, 100000000u};
    uint32_t i, want, cur = eg_shown[env];
    for (i = 0; i + 1u < sizeof SPAN / sizeof SPAN[0] && SPAN[i] < total; i++) {}
    want = SPAN[i];
    if (cur < want) cur = want;
    else if (want < cur && (fm1_ms - t_turn >= EG_SETTLE_MS || total < cur / 4u)) cur = want;
    return eg_shown[env] = cur;
}
/* The time ticks under the trace: a tall one every second, at every span, and short ones at the tenths between them
 * while they stay 3 px apart. For a graph from x0 that runs at us_px but stands still for plateau px at knee us (the
 * key held). */
static void eg_ticks(int32_t x0, int32_t w, uint32_t span, uint32_t us_px, uint32_t knee, int32_t plateau)
{
    uint32_t step = 100000u >= 3u * us_px ? 100000u : 1000000u, tt;
    for (tt = 0; tt <= span && gr_ntick < sizeof gr_tick / sizeof gr_tick[0]; tt += step) {
        int32_t x = (int32_t)(tt / us_px) + (tt > knee ? plateau : 0);
        if (x >= w) break;
        gr_tmaj[gr_ntick] = (uint8_t)(tt % 1000000u == 0u);
        gr_tick[gr_ntick++] = (int16_t)(x0 + x);
    }
}
static const char *eg_title(char *buf, const char *name, uint32_t env)   /* "EG 1  20 S", "EG 2  500 MS" */
{
    uint32_t span = eg_shown[env];
    char *p = put_s(put_s(buf, name), "  ");
    *(span < 1000000u ? put_s(put_u(p, span / 1000u), " MS") : put_s(put_u(p, span / 1000000u), " S")) = 0;
    return buf;
}
static char gr_t1[32], gr_t2[32];               /* the envelope graphs' titles */

/* EG2 (and its HOLD) across x0 .. x0 + w: attack to 5.42 V (it aims at 8.87 V: ms20.h, EG_TH2), decay to SUSTAIN, the
 * key held a while, HOLD, release. The switches' resistances as ms20.h's eg_ron has them (218 ohms at the attack's P
 * channel, two of some 205 at the decay's, 221 at the release's). HOLD here is 0.77 of VR34 x C42 (the circuit's C42
 * from ~0.3 V to 8.25 V of the 11 M-loaded 15 V: 0.78 at 3, 0.76 at 5, 0.87 at 10; a picture). Time runs to scale
 * (eg_span), but for the key held; returns the span. */
static uint32_t graph_eg2(uint32_t t, int32_t x0, int32_t w, int32_t top, int32_t h, int with_hold)
{
    uint32_t ta = tau_us(patch.p[P_E2_ATK], 2000000u, 496u, 6800u), td = tau_us(patch.p[P_E2_DEC], 1000000u, 1410u, 6800u);
    uint32_t tr = tau_us(patch.p[P_E2_REL], 1000000u, 221u, 6800u), sus = patch.p[P_E2_SUS] * 4930u / 127u;   /* mV */
    uint32_t hold = with_hold ? TAPER_Q16[patch.p[P_E2_HOLD]] * (15400000u >> 8) >> 8 : 0u;
    uint32_t a = ta * 944u / 1000u, d = sus < 5420u ? 4u * td : 0u, r = 4u * tr, span = eg_span(1u, a + d + hold + r), us_px;
    int32_t plateau = w / 6, x, py = top + h, gx;
    us_px = span / (uint32_t)(w - plateau) + 1u;
    gx = x0 + (int32_t)((a + d) / us_px) + plateau;
    for (x = 0; x < w; x++) {
        uint32_t tt, mv;
        int32_t xr = x - (int32_t)((a + d) / us_px), y;
        if (xr < 0) {                           /* attack, decay */
            tt = (uint32_t)x * us_px;
            if (tt < a) mv = 8870u - (uint32_t)(8870 * decay_q12(tt, ta) >> 12);
            else mv = sus + (uint32_t)((int32_t)(5420u - sus) * decay_q12(tt - a, td) >> 12);
        } else if (xr < plateau) {
            mv = sus + (uint32_t)((int32_t)(5420u - sus) * decay_q12(d, td) >> 12);
        } else {                                /* the key let go: HOLD, then the release */
            uint32_t lv = sus + (uint32_t)((int32_t)(5420u - sus) * decay_q12(d, td) >> 12);
            tt = (uint32_t)(xr - plateau) * us_px;
            mv = tt < hold ? lv : (uint32_t)((int32_t)lv * decay_q12(tt - hold, tr) >> 12);
        }
        y = top + h - (int32_t)(mv > 5420u ? 5420u : mv) * h / 5420;
        trace_pt(t, x0 + x, y, x ? py : y);
        py = y;
    }
    gr_mark[gr_nmark++] = gx;
    eg_ticks(x0, w, span, us_px, a + d, plateau);
    return span;
}
/* EG1 across x0 .. x0 + w: DELAY, an attack toward the top while the key is down, release; to scale (eg_span) but the
 * key; returns the span. DELAY here is 0.83 of VR27 x C39 (the circuit's, ms20.h EG_R155: 0.82 .. 0.89 across the knob;
 * a picture) */
static uint32_t graph_eg1(uint32_t t, int32_t x0, int32_t w, int32_t top, int32_t h, int with_delay)
{
    uint32_t ta = tau_us(patch.p[P_E1_ATK], 2000000u, 221u, 3300u), tr = tau_us(patch.p[P_E1_REL], 2000000u, 859u, 3300u);
    uint32_t dl = with_delay ? TAPER_Q16[patch.p[P_E1_DELAY]] * (11300000u >> 8) >> 8 : 0u;
    uint32_t a = 4u * ta, r = 4u * tr, span = eg_span(0u, dl + a + r), us_px, top_q12 = 4096u - (uint32_t)decay_q12(a, ta);
    int32_t plateau = w / 6, x, py = top + h;
    us_px = span / (uint32_t)(w - plateau) + 1u;
    for (x = 0; x < w; x++) {
        int32_t xr = x - (int32_t)((dl + a) / us_px), y;
        uint32_t q;
        if (xr < 0) {
            uint32_t tt = (uint32_t)x * us_px;
            q = tt < dl ? 0u : 4096u - (uint32_t)decay_q12(tt - dl, ta);
        } else if (xr < plateau) {
            q = top_q12;
        } else {
            q = (uint32_t)((int32_t)top_q12 * decay_q12((uint32_t)(xr - plateau) * us_px, tr) >> 12);
        }
        y = top + h - (int32_t)q * h / 4096;
        trace_pt(t, x0 + x, y, x ? py : y);
        py = y;
    }
    gr_mark[gr_nmark++] = x0 + (int32_t)((dl + a) / us_px) + plateau;
    eg_ticks(x0, w, span, us_px, dl + a, plateau);
    return span;
}
/* the MG: its integrator ramps up through one side of WAVE FORM and down through the other (TRI), and the Schmitt
 * trigger's square follows (RECT); two cycles across x0 .. x0 + w. Also its rate, in Hz. */
static void graph_mg(int32_t x0, int32_t w, int32_t top, int32_t h)
{
    uint32_t v = patch.p[P_MG_RATE], wv = patch.p[P_MG_WAVE];
    uint32_t lo = 48u + v * 10000u / 127u, hi = 2200u + (127u - v) * 10000u / 127u, rth = lo * hi / 12248u + 8200u;
    uint32_t up = wv * 1000000u / 127u + rth, tot = 1000000u + 2u * rth, cyc = (uint32_t)w / 2u, x, hz100;
    int32_t py = top + h, pr = 0, mid = top + h / 2;
    for (x = 0; x < (uint32_t)w; x++) {
        uint32_t ph = (x % cyc) * tot / cyc;   /* where in the cycle, in "ohms" */
        int32_t y = ph < up ? top + h - (int32_t)(ph * (uint32_t)h / up) : top + (int32_t)((ph - up) * (uint32_t)h / (tot - up));
        int32_t yr = ph < up ? mid - h / 4 : mid + h / 4;
        trace_pt(0, x0 + (int32_t)x, y, x ? py : y);
        trace_pt(1, x0 + (int32_t)x, yr, x ? pr : yr);
        py = y;
        pr = yr;
    }
    if (set.mg_midi && pub_bpm10 > 0u) {
        char *p = put_s(gr_r, MG_DIV_LBL[mg_div_of(v)]);
        *p++ = ' ';
        p = put_u(p, pub_bpm10 / 10u);
        *p++ = '.';
        p = put_u(p, pub_bpm10 % 10u);
        *put_s(p, " BPM") = 0;
    } else {
        hz100 = 100000000u / ((tot / 10u) * 4899u / lo);   /* a cycle: 489.9 us x tot / lo */
        {
            char *p = put_s(gr_r, "");
            p = put_u(p, hz100 / 100u);
            *p++ = '.';
            p = put_u(p, hz100 / 10u % 10u);
            *put_s(p, " HZ") = 0;
        }
    }
}

/* the scope: two cycles of the page's signal, held still by the oscillator it comes from. The engine marks where in
 * its record that VCO began each cycle and how fast its phase turns (syn.scope_wrap, scope_inc), as a scope's external
 * trigger would: no guessing from zero crossings, which a resonant filter or two VCOs at once make many of. The
 * sample divider is set from that same period, so two cycles fill 240 .. 960 samples. A second, dimmer trace: what
 * went into the stage (the filters' pages). fs: full scale of each, mV */
static uint32_t graph_scope(int32_t top, int32_t h, const int32_t fs[2], uint32_t trig)
{
    uint32_t w = syn.scope_w, wn = syn.scope_wn, inc = syn.scope_inc, n = MS_SCOPE_N, i, t, x;
    uint32_t div = syn.scope_div ? syn.scope_div : 1u, span = n, start = 0, per, nd = 1;
    int32_t mid = top + h / 2;
    if (trig && inc) {
        per = 0xFFFFFFFFu / inc;                /* a cycle, in samples at 88.2 kHz */
        while (2u * per / nd > 960u && nd < 256u) nd *= 2u;
        if (nd != div) { syn.scope_div = (uint16_t)nd; return 0; }   /* (the record changes pace: next time) */
        span = 2u * per / div;
        if (span < 8u) span = 8u;
        if (span > n) span = n;
        for (i = 0; i < 8u && i < wn; i++) {   /* the newest cycle start with two cycles recorded after it */
            uint32_t s0 = syn.scope_wrap[(wn - 1u - i) & 7u];
            if (w - s0 <= n && w - s0 >= span) { start = n - (w - s0); break; }
        }
        {
            uint32_t hz10 = ((inc >> 12) * 861u) >> 10;   /* 88200 x inc / 2^32, x 10 */
            char *q = put_u(gr_r, hz10 / 10u);
            *q++ = '.';
            q = put_u(q, hz10 % 10u);
            *put_s(q, " HZ") = 0;
        }
    } else {
        syn.scope_div = 4u;                     /* (nothing to hold it by: the last 46 ms as they come) */
        start = 0;
        span = n;
    }
    gr_mid = mid;
    for (t = 0; t < 2u; t++) {
        if (!fs[t]) continue;
        for (i = 0; i < n; i++)
            snap[i] = syn.scope[t][(w + i) & (n - 1u)];   /* the oldest first */
        for (x = 0; x < 240u; x++) {
            uint32_t i0 = start + x * span / 240u, i1 = start + (x + 1u) * span / 240u, j;
            int32_t mn, mx;
            if (i1 <= i0) i1 = i0 + 1u;
            if (i1 > n) i1 = n;
            mn = mx = i0 ? snap[i0 - 1u] : snap[0];
            for (j = i0; j < i1; j++) { if (snap[j] < mn) mn = snap[j]; if (snap[j] > mx) mx = snap[j]; }
            mn = mid - mn * (h / 2) / fs[t];
            mx = mid - mx * (h / 2) / fs[t];
            gr_lo[t][x] = (int16_t)(mx < top ? top : mx > top + h ? top + h : mx);
            gr_hi[t][x] = (int16_t)(mn > top + h ? top + h : mn < top ? top : mn);
        }
    }
    gr_col[0] = C_OUT;
    gr_col[1] = C_IN;
    gr_n = fs[1] ? 2u : 1u;
    return 1;
}

/* each page's scope: OUT, the signal (C_OUT), and IN, what went into that stage (C_IN), their full scales (mV) and
 * captions. (The filters work at a few hundred millivolts inside the KORG35: their scale is twenty times finer.) */
static const struct { uint8_t src[2]; uint16_t fs[2]; const char *name, *scale, *out, *in; } SCOPE[NPAGE] = {
    {{SRC_VCO1, 0}, {5000, 0}, "VCO 1", "+-5 V", "VCO 1", 0},
    {{SRC_VCO2, 0}, {5000, 0}, "VCO 2", "+-5 V", "VCO 2", 0},
    {{MS_SCOPE_MIX, 0}, {5000, 0}, "VCO MIXER", "+-5 V", "VCO MIXER -> HP FILTER", 0},
    {{MS_SCOPE_HP, MS_SCOPE_MIX}, {250, 5000}, "HP FILTER", "+-0.25 V", "OUT: HP FILTER", "IN: VCO MIXER"},
    {{MS_SCOPE_LP, MS_SCOPE_HP}, {250, 250}, "LP FILTER", "+-0.25 V", "OUT: LP FILTER", "IN: HP FILTER"},
    {{0, 0}, {0, 0}, 0, 0, 0, 0}, {{0, 0}, {0, 0}, 0, 0, 0, 0}, {{0, 0}, {0, 0}, 0, 0, 0, 0},
    {{SRC_ESP_BPF, 0}, {5000, 0}, "BAND PASS FILTER", "+-5 V", "BAND PASS OUT", 0},
    {{0, 0}, {0, 0}, 0, 0, 0, 0},
};
#define GRAPH_TOP 11                            /* the traces' area in the strip */
#define GRAPH_HT 64

/* the oscillator a page's scope holds still by: its own on the VCO pages; downstream, VCO 1 unless it is not heard */
static uint32_t scope_trig(uint32_t pg)
{
    if (pg == 0u) return 1u;
    if (pg == 1u) return 2u;
    if (pg >= 2u && pg <= 4u) return patch.p[P_MIX1] || !patch.p[P_MIX2] ? 1u : 2u;
    return 0u;
}

static uint32_t graph_compute(uint32_t pg)      /* 0: nothing new to show */
{
    trace_clear();
    if (SCOPE[pg].src[0]) {
        int32_t fs[2] = {SCOPE[pg].fs[0], SCOPE[pg].fs[1]};
        gr_l1 = SCOPE[pg].name;
        gr_l2 = SCOPE[pg].scale;
        if (SCOPE[pg].in) {                     /* IN on the left, OUT on the right; one trace: its name on the left */
            gr_cl = SCOPE[pg].in; gr_ccl = C_IN;
            gr_cr = SCOPE[pg].out; gr_ccr = C_OUT;
        } else {
            gr_cl = SCOPE[pg].out; gr_ccl = C_OUT;
        }
        return graph_scope(GRAPH_TOP, GRAPH_HT, fs, scope_trig(pg));
    } else if (pg == 5u) {                      /* MG / EG 1 */
        graph_mg(4, 112, GRAPH_TOP + 4, GRAPH_HT - 8);
        *put_s(put_s(gr_t1, "MG  "), gr_r) = 0;  /* (its rate over its own graph: EG 1's title takes the right) */
        gr_l1 = gr_t1; gr_r[0] = 0;
        gr_col[0] = C_OUT; gr_col[1] = C_IN; gr_n = 2;
        graph_eg1(0, 128, 108, GRAPH_TOP, GRAPH_HT, 1);
        gr_l2 = eg_title(gr_t2, "EG 1", 0u);
        gr_cl = "MG OUT"; gr_ccl = C_INK2;      /* (and the panel's pictures of its two waves: gr_inline) */
        gr_inline = 1;
        gr_c2 = "EG 1 OUT";
    } else if (pg == 6u) {                      /* EG 2 */
        graph_eg2(0, 4, 232, GRAPH_TOP, GRAPH_HT, 1);
        gr_l1 = eg_title(gr_t1, "EG 2", 1u);
        gr_col[0] = C_OUT; gr_n = 1;
        gr_cl = "EG 2"; gr_ccl = C_OUT;
        gr_cr = "- - -  KEY UP"; gr_ccr = C_INK2;
    } else if (pg == 7u) {                      /* MORE: both envelopes with DELAY and HOLD */
        graph_eg1(0, 4, 112, GRAPH_TOP, GRAPH_HT, 1);
        graph_eg2(1, 124, 112, GRAPH_TOP, GRAPH_HT, 1);
        gr_l1 = eg_title(gr_t1, "EG 1", 0u);
        gr_l2 = eg_title(gr_t2, "EG 2", 1u);
        gr_col[0] = gr_col[1] = C_OUT; gr_n = 2;
        gr_cl = "EG 1 OUT"; gr_ccl = C_OUT;
        gr_c2 = "EG 2";
    }
    return 1;
}
static void graph_paint(int32_t y0, uint32_t h)   /* rows y0 .. y0 + h of the strip */
{
    uint32_t t, x;
    int32_t i;
    cv_begin(240, h, C_BLACK);
    cv_oy = -y0;
    if (gr_mid >= 0) {                          /* the scope's graticule: 0 V, and dots at the quarters */
        for (x = 0; x < 240u; x += 4u) cv_rect((int32_t)x, gr_mid, 1, 1, C_RULE);
        for (i = 1; i < 4; i++)
            for (x = 0; x <= (uint32_t)GRAPH_HT; x += 4u) cv_rect(i * 60, GRAPH_TOP + (int32_t)x, 1, 1, C_SEL);
    }
    for (i = 0; i < gr_nmark; i++)              /* the key let go */
        for (x = 0; x <= (uint32_t)GRAPH_HT; x += 3u) cv_rect(gr_mark[i], GRAPH_TOP + (int32_t)x, 1, 1, C_INK2);
    for (x = 0; x < gr_ntick; x++)              /* the envelopes' time ticks: seconds tall */
        cv_rect(gr_tick[x], GRAPH_TOP + GRAPH_HT + 1, 1, gr_tmaj[x] ? 3 : 1, C_RULE);
    for (t = gr_n; t-- > 0;)
        for (x = 0; x < 240u; x++)
            if (gr_lo[t][x] <= gr_hi[t][x])
                cv_rect((int32_t)x, gr_lo[t][x], 1, gr_hi[t][x] - gr_lo[t][x] + 1, gr_col[t]);
    if (gr_l1) cv_text(4, 0, &FONT_LBL, gr_l1, C_INK2);
    if (gr_l2) cv_text(gr_mid >= 0 ? 8 + text_w(&FONT_LBL, gr_l1) : 128, 0, &FONT_LBL, gr_l2, gr_mid >= 0 ? C_RULE : C_INK2);
    if (gr_cl) cv_text(4, GRAPH_TOP + GRAPH_HT + 4, &FONT_NUM, gr_cl, gr_ccl);
    if (gr_c2) cv_text(128, GRAPH_TOP + GRAPH_HT + 4, &FONT_NUM, gr_c2, C_OUT);
    if (gr_inline) {                            /* the MG: MG OUT and its two waves as the panel draws them, each in the
                                                   colour of its trace */
        int32_t x = 4 + text_w(&FONT_NUM, gr_cl) + 10, y = (GRAPH_TOP + GRAPH_HT + 4 + 3) * 16;
        mark_ink = C_OUT; mark(M_TRI, x * 16, y);
        mark_ink = C_IN; mark(M_SQR, (x + 14) * 16, y);
        mark_ink = C_INK;
    } else if (gr_cr)
        cv_text(236 - text_w(&FONT_NUM, gr_cr), GRAPH_TOP + GRAPH_HT + 4, &FONT_NUM, gr_cr, gr_ccr);
    if (gr_r[0]) cv_text(236 - text_w(&FONT_LBL, gr_r), 0, &FONT_LBL, gr_r, C_INK2);
    cv_oy = 0;
    cv_blit(0, GRAPH_Y + (uint32_t)y0);
}
/* the preset's name, for a moment, where the graph goes */
static void flash_paint(const char *what, int32_t y0, uint32_t h)
{
    char s[24], *p = s;
    uint32_t i;
    cv_begin(240, h, C_BLACK);
    cv_oy = -y0;
    text_c(120, 18, &FONT_TTL, what, C_INK2);
    if (set.preset + 1u < 10u) *p++ = '0';
    p = put_u(p, set.preset + 1u);
    *p++ = ' ';
    for (i = 0; i < sizeof patch.name && patch.name[i]; i++) *p++ = patch.name[i];
    *p = 0;
    text_c(120, 38, &FONT_BIG, s, C_INK);
    cv_oy = 0;
    cv_blit(0, GRAPH_Y + (uint32_t)y0);
}
static void draw_graph(uint32_t pg, const char *flash)
{
    if (pg == PG_PATCH) return;
    if (flash) { flash_paint(flash, 0, GRAPH_H / 2u); flash_paint(flash, GRAPH_H / 2u, GRAPH_H / 2u); return; }
    if (!graph_compute(pg)) return;
    graph_paint(0, GRAPH_H / 2u);
    graph_paint(GRAPH_H / 2u, GRAPH_H / 2u);
}

/* ---- the status line: the lamps (the engine's four, HOLD, EDITED), the octave, the wheel */
static const char *const LAMP_NAME[6] = {"MG", "TRIG", "ESP", "PEAK", "HOLD", "EDIT"};
#define LAMP_X(i) (14 + 26 * (int32_t)(i))
#define LAMP_Y (STATUS_Y + 3u)
static void draw_lamp(uint32_t i, uint32_t on)
{
    cv_begin(LAMP_N, LAMP_N, C_BLACK);
    cv_img(0, 0, LAMP_N, LAMP_N, LAMP_PX + (on ? LAMP_N * LAMP_N : 0));
    cv_blit((uint32_t)(LAMP_X(i) - LAMP_N / 2), LAMP_Y);
}
static void draw_status(uint32_t lamps, uint32_t pct)
{
    char s[16], *p = s;
    int32_t oct = (int8_t)set.oct, i, wx;
    cv_begin(240, 240u - STATUS_Y + 1u, C_BLACK);
    cv_oy = 1;                                  /* (from the rule above it, at STATUS_Y - 1) */
    hline(0, -1, 240, C_RULE);
    for (i = 0; i < 6; i++) {
        cv_img(LAMP_X(i) - LAMP_N / 2, 3, LAMP_N, LAMP_N, LAMP_PX + (lamps >> i & 1u ? LAMP_N * LAMP_N : 0));
        text_c(LAMP_X(i), 14, &FONT_NUM, LAMP_NAME[i], C_INK);
    }
    text_c(176, 2, &FONT_NUM, pct >= 80u ? "CPU" : "OCT", C_INK);
    if (pct >= 80u) { p = put_u(p, pct); *p++ = '%'; }
    else { *p++ = oct < 0 ? '-' : oct > 0 ? '+' : ' '; *p++ = (char)('0' + (oct < 0 ? -oct : oct)); }
    *p = 0;
    text_c(176, 11, &FONT_TTL, s, C_INK);
    text_c(215, 2, &FONT_NUM, "WHEEL", C_INK);
    for (i = -2; i <= 2; i++) vline(215 + i * 9, i ? 18 : 16, i ? 3 : 5, C_INK2);
    hline(197, 20, 37, C_RULE);
    wx = 215 + wheel_view * 18 / 127;
    cv_rect(wx < 215 ? wx : 215, 13, (wx < 215 ? 215 - wx : wx - 215) + 1, 2, C_INK);
    cv_rect(wx - 1, 11, 3, 6, C_INK);
    cv_oy = 0;
    cv_blit(0, STATUS_Y - 1u);
}

/* ---- what the audio side has played, for the main loop (the forward ring): the keys' echo on MIDI out, the screen,
 * `edited`, a program change (the preset loaded, stamped with the change's arrival), the measurements' CCs */
static uint32_t idle_ok, edited, midi_edit;
static uint32_t pc_t;                           /* (a program change's arrival: its preset's stamp) */
static void fwd_in(void)
{
    static uint32_t nrpn = 0x3FFFu;             /* (as ev_block follows it: whether a CC 6 moved a knob) */
    while (fq_r != fq_w) {
        uint32_t i = fq_r % FQ, p, t, st, ty, d1, d2, cable;
        RING_PUBLISH();
        p = fq_p[i];
        t = fq_t[i];
#ifdef DINGHY_HOST
        if (getenv("DINGHY_EVLOG"))             /* (tests/event_test.py: each event's stamp and the frame it was played at) */
            printf("%6u ms  played %08X stamp %u frame %u\n", fm1_ms, p, t, fq_f[i]);
#endif
        RING_PUBLISH();
        fq_r++;
        cable = p >> 4 & 15u; st = p >> 8 & 255u; d1 = p >> 16 & 127u; d2 = p >> 24 & 127u; ty = st & 0xF0u;
        if (cable == 3u)
            continue;                           /* (the main loop's own) */
        if (cable == 2u && (ty == 0x90u || ty == 0x80u)) {   /* a key: as a MIDI keyboard sends it */
            midi_send(ty, d1, ty == 0x90u ? 100u : 0u);
            continue;
        }
        if (ty == 0xE0u || (ty == 0xB0u && (d1 == 1u || d1 == 2u)))
            midi_edit |= 0x100u;                /* (the wheel: the status line) */
        else if (ty == 0xB0u) {
            if (d1 >= 16u && d1 < 16u + MS_NPARAM) midi_edit = (midi_edit & 0x100u) | 1u;   /* a knob */
            else if (d1 == 99u) nrpn = (nrpn & 127u) | d2 << 7;
            else if (d1 == 98u) nrpn = (nrpn & ~127u) | d2;
            else if (d1 == 101u || d1 == 100u) nrpn = 0x3FFFu;
            else if (d1 == 6u && nrpn >> 7 == 1u && (nrpn & 127u) < MS_NPARAM && PINFO[nrpn & 127u].kind != K_ENUM)
                midi_edit = (midi_edit & 0x100u) | 1u;
#ifdef FLAT20_DIAG
            else if (d1 == 3u && cable < 2u) diag_page = d2;   /* (a measurement's: the screen's page from the computer) */
            else if (d1 == 9u && cable < 2u) diag_save = 1;    /* (... and a save of the settings, unchanged) */
#endif
#ifdef FLAT20_DUMMY_ENGINE
            else if (d1 == 4u && cable < 2u) dummy_n = d2 ? 4u * d2 : FLAT20_DUMMY_ENGINE;   /* (the stand-in's length) */
#endif
        } else if (ty == 0xC0u && d1 < NPRESET) {
            midi_edit = (midi_edit & 0x100u) | (2u + d1);   /* a program change: the preset */
            pc_t = t;
        }
    }
}
/* STATE's CPU report from 0, its histogram's window base, width us. The interrupts wait meanwhile (a microsecond), so no
 * block is counted half in the old and half in the new */
static void cpu_restart(uint32_t base, uint32_t width)
{
    uint32_t i;
#ifndef DINGHY_HOST
    uint32_t f = irq_save();
#endif
    cpu_link = 0;
    cpu_min = ~0u;
    cpu_n = 0;
    cpu_hbase = base;
    cpu_hwidth = width;
    cpu_hmul = 65536u / width;
    for (i = 0; i < LINK_NHIST; i++)
        cpu_hist[i] = 0;
#ifndef DINGHY_HOST
    alnk_us_max = 0;
    alnk_us_min = ~0u;
#endif
#ifdef FLAT20_DIAG
    for (i = 0; i < 3u; i++) {
        lat_n[i] = lat_max[i] = lat_sum[i] = 0;
        lat_min[i] = ~0u;
    }
    diag_f0 = ev.frame;
    anchor_late = anchor_missed = anchor_n = 0;
#endif
#ifndef DINGHY_HOST
    irq_restore(f);
#endif
}
static void cpu_report(link_cpu_t *c)           /* (a snapshot: the interrupts wait, as above) */
{
    uint32_t i;
#ifndef DINGHY_HOST
    uint32_t f = irq_save();
#endif
    c->peak = cpu_link;
    c->n = cpu_n;
    c->min = c->n ? cpu_min : 0u;
#ifndef DINGHY_HOST
    c->irq_max = alnk_us_max;
    c->irq_min = alnk_us_min == ~0u ? 0u : alnk_us_min;
#else
    c->irq_max = c->irq_min = 0;
#endif
    c->base = cpu_hbase;
    c->width = cpu_hwidth;
    for (i = 0; i < LINK_NHIST; i++)
        c->hist[i] = cpu_hist[i];
#ifndef DINGHY_HOST
    irq_restore(f);
#endif
}

/* the panel on the computer patching: a whole new set of cables (ms20_link.h); as a knob moved over MIDI would be */
static int app_sysex(const uint8_t *p, uint32_t n)
{
    if (n >= 6u && p[0] == LINK_ID && p[5] == LINK_CPU) {
        uint32_t base, width;
        if (!link_cpu_take(p, n, &base, &width))
            cpu_restart(base, width);           /* (the computer measures from now: STATE's cpu and the rest) */
        return 1;
    }
    if (n < 6u || p[0] != LINK_ID || p[5] != LINK_CABLES)
        return 0;                               /* not ours: the update code's, or nobody's */
    {
        uint8_t old[MS_NCABLE][2];
        memcpy(old, patch.cable, sizeof old);
        if (!link_cables_take(p, n, patch.cable)) {
            bump.on = 0;
            cables_send(old, ev_now());
            midi_edit = (midi_edit & 0x100u) | 1u;   /* (the main loop redraws and marks the sound edited) */
        }
    }
    return 1;
}
static void app_idle(void)
{
    if (idle_ok)
        fwd_in();
}

static void turn(uint32_t pi, int32_t e, int fine, uint32_t t)   /* a knob: e detents; fine (SEL held): a sixteenth of a
                                                   step each; t: when the last detent was turned */
{
    int32_t v = patch.p[pi];
    if (mg_synced(pi)) {                        /* a detent, a division (SEL's fine steps would change nothing) */
        v = (int32_t)mg_div_of((uint32_t)v) + e;
        v = v < 0 ? 0 : v >= (int32_t)MG_NDIV ? (int32_t)MG_NDIV - 1 : v;
        ms20_set_knob(&patch, pi, mg_div_rest((uint32_t)v) * (int32_t)MS_FINE);
    } else if (PINFO[pi].kind == K_ENUM) {
        v = (v >> 5) + e;
        v = v < 0 ? 0 : v > 3 ? 3 : v;
        patch.p[pi] = (uint8_t)W(v);
    } else if (fine) {
        ms20_set_knob(&patch, pi, (int32_t)ms20_knob(&patch, pi) + e);
    } else if (pi == P_V2PITCH) {               /* VCO 2's PITCH: a detent is a semitone (five steps of 20 cents, ms20.h), on
                                                   the semitones from the middle, so turning it lands on intervals: 35 steps
                                                   up a fifth, 60 an octave. Off one (SEL, MIDI, an old patch), the first
                                                   detent goes to the next semitone that way; no further than an octave */
        int32_t n = (int32_t)ms20_knob(&patch, pi), c = 64 * (int32_t)MS_FINE, g = 5 * (int32_t)MS_FINE, r = n - c, k, t;
        k = r >= 0 ? r / g : -((-r + g - 1) / g);   /* the semitone at or below (floor) */
        if (k * g != r) {
            k += e > 0 ? 1 : 0;
            e += e > 0 ? -1 : 1;
        }
        k += e;
        k = k > 12 ? 12 : k < -12 ? -12 : k;
        t = c + k * g;
        if ((e > 0 && t < n) || (e < 0 && t > n)) t = n;   /* (past the octave already: no turning back for it) */
        ms20_set_knob(&patch, pi, t);
    } else {                                    /* a coarse detent is two steps, a fast one four */
        int32_t n = (int32_t)ms20_knob(&patch, pi), g = 2 * (int32_t)MS_FINE, s = (e > 2 || e < -2 ? 4 : 2) * (int32_t)MS_FINE;
        if (patch.f[pi]) {                      /* off a fine position: the first detent snaps to the next even step */
            n = e > 0 ? (n / g + 1) * g : n / g * g;   /* that way (a sixteenth is never on one) */
            e += e > 0 ? -1 : 1;
        }
        ms20_set_knob(&patch, pi, n + e * s);
    }
    knob_send(pi, t);
}

/* ---- the panel link (ms20_link.h): the patch to a computer, one way. STATE when something changes (at most every
 * 30 ms while a knob turns) and every second; LIVE (the key, the wheel, the switch, the lamps) and VIEW (the page, the
 * chosen cable, SEL) when they change, at most every 33 ms, and every second. A message the USB cannot take now is
 * tried again on the next pass. */
static void link_service(uint32_t now, uint32_t page, uint32_t sel, uint32_t fine)
{
    static ms20_patch_t sent;
    static link_meta_t sent_m;
    static link_live_t sent_l;
    static link_view_t sent_v;
    static uint32_t t_state, t_live, t_view, beat_state, beat_live, beat_view, primed_v;
    static uint32_t primed;
    uint8_t b[LINK_MAX];
    link_meta_t m;
    link_live_t l;
    link_view_t v;
    link_cpu_t c;
    m.preset = set.preset;
    m.flags = (uint8_t)((pub_hold ? 1u : 0u) | (edited ? 2u : 0u) | LINK_TAKES_CABLES | (set.mg_midi ? LINK_MG_SYNC : 0u)
                        | (set.sync_out ? LINK_SYNC_OUT : 0u));
    m.octave = (uint8_t)((int8_t)set.oct + 3);
    l.gate = (uint8_t)pl_gate();
    l.note = (uint8_t)(pub_last < 128u ? pub_last : 127u);
    l.wheel = wheel_view;
    l.button = (uint8_t)pl_button();
    l.lamps = syn.lamp;
    if (!primed || memcmp(&sent, &patch, sizeof patch) || memcmp(&sent_m, &m, sizeof m)) {
        if ((!primed || now - t_state >= 30u) && (cpu_report(&c), !sysex_send(b, link_state(b, &patch, &m, &c)))) {
            memcpy(&sent, &patch, sizeof patch);
            sent_m = m;
            t_state = beat_state = now;
            primed = 1;
        }
    } else if (now - beat_state >= 1000u && (cpu_report(&c), !sysex_send(b, link_state(b, &patch, &m, &c)))) {
        beat_state = now;
    }
    if (memcmp(&sent_l, &l, sizeof l)) {
        if (now - t_live >= 33u && !sysex_send(b, link_live(b, &l))) {
            sent_l = l;
            t_live = beat_live = now;
        }
    } else if (now - beat_live >= 1000u && !sysex_send(b, link_live(b, &l))) {
        beat_live = now;
    }
    v.page = (uint8_t)page;
    v.cable = (uint8_t)sel;
    v.flags = (uint8_t)(fine ? 1u : 0u);
    if (!primed_v || memcmp(&sent_v, &v, sizeof v)) {
        if ((!primed_v || now - t_view >= 33u) && !sysex_send(b, link_view(b, &v))) {
            sent_v = v;
            t_view = beat_view = now;
            primed_v = 1;
        }
    } else if (now - beat_view >= 1000u && !sysex_send(b, link_view(b, &v))) {
        beat_view = now;
    }
#ifdef FLAT20_DIAG
    {
        static uint32_t beat_diag;
        if (now - beat_diag >= 1000u) {
            link_lat_t d[3];
            uint32_t i, f = irq_save(), halves = (ev.frame - diag_f0) / HALF_FRAMES, late = anchor_late, missed = anchor_missed;
            uint32_t span = anchor_tn - anchor_t1, nh = anchor_n > 1u ? anchor_n - 1u : 1u, per;
            for (i = 0; i < 3u; i++) {
                d[i].n = lat_n[i];
                d[i].min = lat_min[i];
                d[i].max = lat_max[i];
                d[i].sum = lat_sum[i];
            }
            irq_restore(f);
            per = span / nh * 256u + span % nh * 256u / nh;   /* (the entries' period, 1/256 tick: HALF_TICKS if the
                                                   I2S clock is TIMER4's / FRAME_TICKS) */
            if (!sysex_send(b, link_diag(b, d, page, diag_saves, diag_save_us, halves, late, missed, per)))
                beat_diag = now;
        }
    }
#endif
}

/* the patch page's KNOB 2 / KNOB 3: one end of the chosen cable to the next jack (any jack, or none: a loose end). A jack
 * takes one plug, so one already in it comes out (that cable keeps its other end, loose); but only for as long as the
 * moving plug stays there. Turned on past it, the plug it bumped goes back in, so scrolling through the jacks to the one
 * wanted leaves the cables passed on the way as they were. Anything else on the page, or leaving it, keeps the bump. */
static void plug_end(uint32_t c, uint32_t end, int32_t e)
{
    uint32_t j, k, m;
    if (bump.on && bump.c == c && bump.end == end && patch.cable[c][end] == bump.j && !patch.cable[bump.k][bump.m])
        patch.cable[bump.k][bump.m] = bump.j;           /* (moving on: what it bumped goes back) */
    bump.on = 0;
    j = (uint32_t)((int32_t)patch.cable[c][end] + e + 4 * (int32_t)MS_NJACK) % MS_NJACK;
    if (j && j == patch.cable[c][end ^ 1u])          /* (not both ends in one jack: step past it) */
        j = (uint32_t)((int32_t)j + (e > 0 ? 1 : -1) + (int32_t)MS_NJACK) % MS_NJACK;
    patch.cable[c][end] = (uint8_t)j;
    for (k = 0; k < MS_NCABLE; k++)
        for (m = 0; m < 2u; m++)
            if (j && (k != c || m != end) && patch.cable[k][m] == j) {
                patch.cable[k][m] = 0;
                bump.on = 1; bump.c = (uint8_t)c; bump.end = (uint8_t)end;
                bump.k = (uint8_t)k; bump.m = (uint8_t)m; bump.j = (uint8_t)j;
            }
}

#define NGLO 3u
#define GLO_VIS 3u                              /* rows shown: all of them (the canvas is 240 x 124 px, drawn in two strips) */
#define GLO_X 16u
#define GLO_Y 61u
#define GLO_W 208u
#define GLO_H 118u
static void draw_glo_strip(uint32_t glo_sel, uint32_t glo_top, int32_t y0, uint32_t h)
{
    static const char *const opt_name[NGLO] = {"SYNC OUT", "MG CLOCK", "MG PHASE"};
    static const char *const opt_val[NGLO][3] = {{"OFF", "ON"}, {"FREE", "MIDI"}, {"START", "PEAK"}};
    static const uint8_t opt_n[NGLO] = {2, 2, 2};
    char buf[24], *p;
    uint32_t r, bpm = pub_bpm10, son = sync_out_on;
    cv_begin(GLO_W, h, RGB(14, 14, 12));
    cv_oy = -y0;
    /* 1px window border */
    hline(0, 0, (int32_t)GLO_W, C_RULE);
    hline(0, (int32_t)GLO_H - 1, (int32_t)GLO_W, C_RULE);
    vline(0, 0, (int32_t)GLO_H - 1, C_RULE);
    vline((int32_t)GLO_W - 1, 0, (int32_t)GLO_H - 1, C_RULE);
    /* header */
    cv_text(8, 7, &FONT_TTL, "GLOBAL", C_INK);
    if (son) cv_text(64, 7, &FONT_LBL, "L:SYNC", C_OUT);
    if (bpm) {
        p = put_u(buf, bpm / 10u);
        *p++ = '.';
        p = put_u(p, bpm % 10u);
        *put_s(p, " BPM") = 0;
    } else {
        *put_s(buf, "NO CLK") = 0;
    }
    cv_text((int32_t)GLO_W - 8 - text_w(&FONT_LBL, buf), 7, &FONT_LBL, buf, bpm ? C_INK : C_INK2);
    hline(4, 21, (int32_t)GLO_W - 8, C_RULE);
    /* scrollable option rows */
    for (r = 0; r < GLO_VIS && glo_top + r < NGLO; r++) {
        uint32_t idx = glo_top + r;
        int32_t ry = 25 + (int32_t)r * 23;
        uint32_t n = opt_n[idx], act = idx == 0u ? set.sync_out : idx == 1u ? set.mg_midi : set.mg_peak, o;
        int32_t x = (int32_t)GLO_W - 12;        /* every option, right to left; the active one in a lit pill */
        if (idx == glo_sel) cv_rect(4, ry, (int32_t)GLO_W - 12, 21, C_SEL);
        cv_text(10, ry + 6, &FONT_TTL, opt_name[idx], idx == glo_sel ? C_INK : C_INK2);
        for (o = n; o-- > 0u;) {                /* (the text is drawn over black: cv_text shades toward black, not toward what is
                                                   behind it, so the active one is outlined and lit, not a filled pill) */
            int32_t w = text_w(&FONT_TTL, opt_val[idx][o]), px = x - w - 6;
            if (o == act) {
                hline(px, ry + 2, w + 6, C_OUT); hline(px, ry + 18, w + 6, C_OUT);
                vline(px, ry + 2, 17, C_OUT); vline(px + w + 5, ry + 2, 17, C_OUT);
            }
            cv_text(px + 3, ry + 6, &FONT_TTL, opt_val[idx][o], o == act ? C_OUT : C_INK2);
            x = px - 2;
        }
    }
    /* scrollbar (only if the rows do not all show) */
    if (NGLO > GLO_VIS) {
        int32_t sy = 25, sh = (int32_t)GLO_VIS * 23 - 2;
        int32_t th = sh * (int32_t)GLO_VIS / (int32_t)NGLO;
        int32_t ty = sy + (sh - th) * (int32_t)glo_top / (int32_t)(NGLO - GLO_VIS);
        cv_rect((int32_t)GLO_W - 6, sy, 2, sh, C_SEL);
        cv_rect((int32_t)GLO_W - 6, ty, 2, th, C_INK2);
    }
    /* footer */
    hline(4, (int32_t)GLO_H - 21, (int32_t)GLO_W - 8, C_RULE);
    text_c((int32_t)GLO_W / 2, (int32_t)GLO_H - 15, &FONT_LBL, "K1 SCROLL  K2 SET  K4 RESET", C_INK2);
    cv_oy = 0;
    cv_blit(GLO_X, GLO_Y + (uint32_t)y0);
}
static void draw_glo(uint32_t glo_sel, uint32_t glo_top)
{
    uint32_t h = GLO_H / 2u;
    draw_glo_strip(glo_sel, glo_top, 0, h);
    draw_glo_strip(glo_sel, glo_top, (int32_t)h, h);
}

/* the splash (assets/splash.png through tools/gen_panel_art.py): runs of a palette colour, drawn 48 rows at a time */
static void draw_splash(void)
{
    uint32_t r = 0, left = 0, y, i;
    uint16_t c = 0;
    for (y = 0; y < 240u; y += 48u) {
        cv_begin(240, 48, C_BLACK);
        for (i = 0; i < 240u * 48u; i++) {
            if (!left) { c = swap16(SPLASH_PAL[SPLASH_RLE[r] & 31u]); left = SPLASH_RLE[r + 1u] + 1u; r += 2u; }
            cv_px[i] = c;
            left--;
        }
        cv_blit(0, y);
    }
}

/* fm1-dock: app_main's loop-wide variables, for app_init and app_loop (modules/flat20/take.py) */
static uint32_t k, page = 4, sel = 0, redraw = 7, t_change = 0, set_dirty = 0, bank_dirty = 0, t_cpu = 0, pct_drawn = ~0u;
static uint32_t lamps_drawn = ~0u, lamps, pct = 0, t_graph = 0, flash_until = 0;
static const char *flash = 0;
static uint32_t splash = 1, t_boot, page0, preset0;
static int32_t wheel0;
static uint32_t save_req = 0;
static uint32_t glo_open = 0, glo_sel = 0, glo_top = 0, bpm_drawn = ~0u, sync_drawn = ~0u;
static void app_init(void)                      /* fm1-dock: app_main up to its loop */
{
    if (settings_load(&set, sizeof set) || (int8_t)set.oct < -3 || (int8_t)set.oct > 3 || set.preset >= NPRESET
        || set.sync_out > 2u || set.mg_midi > 1u || set.mg_peak > 1u)
        set.oct = 0, set.preset = 1, set.sync_out = 0, set.mg_midi = 0, set.mg_peak = 0;
    set.sync_out = set.sync_out != 0u;          /* (a development build's PATCH / MG / MIDI: OFF / ON / ON) */
    if (bank_load()) {                          /* a new firmware (or none saved): the factory presets, settings as at a first start */
        memcpy(bank, FACTORY, sizeof bank);
        set.oct = 0, set.preset = 1, set.sync_out = 0, set.mg_midi = 0, set.mg_peak = 0;
    }
    syn.sync_en = set.sync_out;
    syn.mg_midi_en = set.mg_midi;
    syn.mg_peak = set.mg_peak;
    key_base = (uint32_t)((int32_t)KEY0 + 12 * (int8_t)set.oct);
    load_preset(set.preset, ev_now());
    draw_splash();                              /* (it stays until the main loop's first draw: see `splash` below) */
    t_boot = fm1_ms;                            /* (after the saved settings: their preset is not a change) */
    page0 = page;
    preset0 = set.preset;
    wheel0 = wheel_view;
}

static void app_loop(void)                      /* fm1-dock: a pass of app_main's loop, from the host's draw() */
{
    do {
        uint32_t keys, rel, b, fine, te;
        int32_t oct = (int8_t)set.oct, e;
        uint32_t base = (uint32_t)((int32_t)KEY0 + 12 * oct);
        platform_poll();
        if (load_pend && !load_send(load_pt))   /* (a preset waiting for the last to be in) */
            load_pend = 0;
        view_sync();                            /* (what plays, unless the main loop's own changes are on their way) */
        keys = fm1_in.notes;                    /* (the keys themselves: APP_TICK; this only ends the splash) */

        b = fm1_input_edges(&rel);
        if (b & (1u << BTN_OCT_DOWN) && oct > -3) { set.oct = (uint8_t)(oct - 1); set_dirty = 1; t_change = fm1_ms; redraw |= 8u; }
        if (b & (1u << BTN_OCT_UP) && oct < 3) { set.oct = (uint8_t)(oct + 1); set_dirty = 1; t_change = fm1_ms; redraw |= 8u; }
        key_base = (uint32_t)((int32_t)KEY0 + 12 * (int8_t)set.oct);   /* (the keys pressed from now: APP_TICK) */
        if (b & (1u << BTN_GLO)) { glo_open ^= 1u; redraw |= 0x1Fu; }
        if (b & (1u << BTN_HOME)) { glo_open = 0; page = page == 0u ? 1u : page == 1u ? 2u : 0u; redraw |= 0x1Fu; }
        if (b & (1u << BTN_FX)) { glo_open = 0; page = page == 4u ? 3u : 4u; redraw |= 0x1Fu; }
        if (b & (1u << BTN_ENV)) { glo_open = 0; page = page == 6u ? 7u : 6u; redraw |= 0x1Fu; }
        if (b & (1u << BTN_LFO)) { glo_open = 0; page = 5u; redraw |= 0x1Fu; }
        if (b & (1u << BTN_EDIT)) { glo_open = 0; page = page == PG_PATCH ? 8u : PG_PATCH; redraw |= 0x1Fu; }
        (void)rel;                              /* (PLAY and REC: APP_TICK, as the keys) */
        if (b & (1u << BTN_SAVE))
            save_req = 1;
        if (save_req && view_synced()) {        /* (what plays: the main loop's changes all in) */
            save_req = 0;
            memcpy(&bank[set.preset], &patch, sizeof patch);
            bank_dirty = 1;
            edited = 0;
            t_change = fm1_ms;
            flash = "SAVED"; flash_until = fm1_ms + 1500u; redraw |= 16u;
        }

        if ((e = fm1_enc_take(ENC_SELECT)) != 0) {
            glo_open = 0;
            page = (uint32_t)((int32_t)page + e + 4 * (int32_t)NPAGE) % NPAGE;
            redraw |= 0x1Fu;
        }
#ifdef FLAT20_DIAG
        if (diag_page != ~0u) {
            if (diag_page < NPAGE) { page = diag_page; redraw |= 3u; }
            diag_page = ~0u;
        }
        if (diag_save) {
            diag_save = 0;
            set_dirty = 1;
            t_change = fm1_ms - 2001u;
        }
#endif
        e = enc_take(ENC_PRESETS, &te);
        if ((midi_edit & 0xFFu) >= 2u) {         /* a program change: at its arrival's stamp */
            e = (int32_t)((midi_edit & 0xFFu) - 2u) - (int32_t)set.preset;
            te = pc_t;
            if (!e) { load_preset(set.preset, te); edited = 0; flash = "PROGRAM"; flash_until = fm1_ms + 1500u; redraw |= 2u; }
            midi_edit &= 0x100u;
        }
        if (e != 0) {
            int32_t p = (int32_t)set.preset + e;
            set.preset = (uint8_t)(p < 0 ? 0 : p >= (int32_t)NPRESET ? (int32_t)NPRESET - 1 : p);
            load_preset(set.preset, te);
            edited = 0;
            set_dirty = 1;
            t_change = fm1_ms;
            flash = "PROGRAM"; flash_until = fm1_ms + 1500u; redraw |= 2u;
        }
        if ((e = enc_take(ENC_ALGORITHM, &te)) != 0) {   /* the wheel: -5 .. +5 V */
            int32_t wv = wheel_view + e * (e > 1 || e < -1 ? 8 : 4);   /* 32 detents each way; a fast turn goes further */
            wheel_view = wv < -127 ? -127 : wv > 127 ? 127 : wv;
            ev_send(EVM_WHEEL, 0u, (uint32_t)(wheel_view + 127), te);
            redraw |= 8u;
        }
        if (page != PG_PATCH) bump.on = 0;      /* (off the patch panel: a plug bumped there stays out) */
        fine = (fm1_in.buttons >> BTN_SEL & 1u) && page != PG_PATCH;   /* SEL held: the knobs fine (its lamp lit) */
        if (fine != fine_view) { fine_view = fine; redraw |= 15u << 8; }   /* (the readings in three decimals, or one) */
        for (k = 0; k < 4u; k++) {
            uint8_t old[MS_NCABLE][2];
            if ((e = enc_take(ENC_KNOB1 + k, &te)) == 0)
                continue;
            memcpy(old, patch.cable, sizeof old);
            if (glo_open) {
                if (k == 0u) {
                    glo_sel = (uint32_t)((int32_t)glo_sel + e + (int32_t)NGLO * 16) % NGLO;
                    if (glo_sel < glo_top) glo_top = glo_sel;
                    if (glo_sel >= glo_top + GLO_VIS) glo_top = glo_sel - GLO_VIS + 1u;
                    redraw |= 0x1Fu;
                } else if (k == 1u) {
                    if (glo_sel == 0u) {
                        int32_t m = (int32_t)set.sync_out + e;
                        set.sync_out = (uint8_t)(m < 0 ? 0 : m > 1 ? 1 : m);
                        syn.sync_en = set.sync_out;
                    } else if (glo_sel == 1u) {
                        int32_t m = (int32_t)set.mg_midi + e;
                        set.mg_midi = (uint8_t)(m < 0 ? 0 : m > 1 ? 1 : m);
                        syn.mg_midi_en = set.mg_midi;
                    } else {
                        int32_t m = (int32_t)set.mg_peak + e;
                        set.mg_peak = (uint8_t)(m < 0 ? 0 : m > 1 ? 1 : m);
                        syn.mg_peak = set.mg_peak;
                    }
                    set_dirty = 1; t_change = fm1_ms; redraw |= 0x1Fu;
                } else if (k == 3u && e < 0) {
                    if (glo_sel == 0u) { set.sync_out = 0; syn.sync_en = 0; }
                    else if (glo_sel == 1u) { set.mg_midi = 0; syn.mg_midi_en = 0; }
                    else { set.mg_peak = 0; syn.mg_peak = 0; }
                    set_dirty = 1; t_change = fm1_ms; redraw |= 0x1Fu;
                }
                continue;
            }
            if (page != PG_PATCH) {
                turn(PAGE[page].p[k], e, (int)fine, te);
                flash = 0;                      /* (on with the work: the name gives way to the graph) */
                edited = 1;
                t_turn = fm1_ms; turn_settle = 1;
                redraw |= 0x100u << k;        /* (just that knob's column) */
                continue;
            } else if (k == 0u) {
                bump.on = 0;                    /* (another cable: the bump stands) */
                sel = (uint32_t)((int32_t)sel + e + 64) % MS_NCABLE;
                redraw |= 2u;
                continue;
            } else if (k == 1u) {
                plug_end(sel, 0u, e);
            } else if (k == 2u) {
                plug_end(sel, 1u, e);
            } else if (e < 0) {
                bump.on = 0;
                patch.cable[sel][0] = patch.cable[sel][1] = 0;
            } else {
                continue;
            }
            cables_send(old, te);
            edited = 1;
            redraw |= 2u;
        }

        fwd_in();
        if (midi_edit & 0x100u) { midi_edit &= ~0x100u; redraw |= 8u; }
        if (midi_edit == 1u) {                   /* a CC moved a knob */
            midi_edit = 0;
            edited = 1;
            t_turn = fm1_ms; turn_settle = 1;
            redraw |= 2u;
        }
        if (turn_settle && fm1_ms - t_turn >= EG_SETTLE_MS) { turn_settle = 0; redraw |= 16u; }   /* (a span may shrink) */

        for (k = 0; k < 27u; k++)
            fm1_led_key(KEY_LED(k), pl_gate() && pub_last == base + k);
        fm1_led_key(BTN_OCT_DOWN, oct < 0);
        fm1_led_key(BTN_OCT_UP, oct > 0);
        fm1_led_key(BTN_HOME, page < 3u);
        fm1_led_key(BTN_FX, page == 3u || page == 4u);
        fm1_led_key(BTN_LFO, page == 5u);
        fm1_led_key(BTN_ENV, page == 6u || page == 7u);
        fm1_led_key(BTN_EDIT, page >= 8u);
        fm1_led_key(BTN_PLAY, pub_hold != 0u);
        fm1_led_key(BTN_REC, pl_button());
        fm1_led_key(BTN_SAVE, edited);
        fm1_led_key(BTN_SEL, (int)fine);
        fm1_led_key(BTN_GLO, (int)glo_open);

        link_service(fm1_ms, page, sel, fine);
        syn.scope_src[1] = page == PG_PATCH ? 0u : SCOPE[page].src[1];
        syn.scope_src[0] = page == PG_PATCH ? 0u : SCOPE[page].src[0];
        syn.scope_trig = (uint8_t)scope_trig(page);
        if (splash && (fm1_ms - t_boot >= 1500u || keys || b || page != page0 || set.preset != preset0 ||
                       wheel_view != wheel0 || edited)) {
            splash = 0;
            lcd_fill(0, 0, 240, 240, C_BLACK);
            redraw |= 0x1Fu;
            lamps_drawn = ~0u;
        }
        if (splash) {                           /* (what changes meanwhile is drawn when it goes) */
            if (flash) flash_until = fm1_ms + 1500u;
            goto drawn;
        }
        idle_ok = 1;
        if (glo_open) {
            if (pub_bpm10 != bpm_drawn || sync_out_on != sync_drawn) redraw |= 0x1Fu;
            if (redraw & 0xF1Fu) {
                draw_glo(glo_sel, glo_top);
                bpm_drawn = pub_bpm10;
                sync_drawn = sync_out_on;
            }
        } else {
            if (page == 5u && set.mg_midi && pub_bpm10 != bpm_drawn) {
                redraw |= 16u;
                bpm_drawn = pub_bpm10;
            }
            if (redraw & 3u) draw_band(page, sel, 15u);
            else if (redraw >> 8 & 15u) draw_band(page, sel, redraw >> 8 & 15u);
            if (redraw & 0xF03u) redraw |= 16u;     /* (the shapes follow the knobs) */
            if (flash && (int32_t)(fm1_ms - flash_until) >= 0) { flash = 0; redraw |= 16u; }
            if (!flash && SCOPE[page].src[0] && fm1_ms - t_graph >= 80u) redraw |= 16u;   /* a scope: some 12 a second */
            if (redraw & 16u) { draw_graph(page, flash); t_graph = fm1_ms; }
        }
        if ((k = batt_now()) != batt_shown) { batt_shown = k; draw_batt(); }
        lamps = (syn.lamp & 15u) | (pub_hold ? 16u : 0u) | (edited ? 32u : 0u);
        if (fm1_ms - t_cpu > 500u) {             /* the render's worst time in the last half second, of its 5.8 ms */
            pct = cpu_peak / 58u;
            cpu_peak = 0;
            t_cpu = fm1_ms;
        }
        if ((redraw & 8u) || lamps_drawn == ~0u || (pct >= 80u) != (pct_drawn >= 80u) || (pct >= 80u && pct != pct_drawn)) {
            draw_status(lamps, pct);            /* (the CPU only when it is near its end) */
            pct_drawn = pct;
        } else {
            for (k = 0; k < 6u; k++)
                if ((lamps ^ lamps_drawn) >> k & 1u) draw_lamp(k, lamps >> k & 1u);
        }
        lamps_drawn = lamps;
        redraw = 0;
        idle_ok = 0;
    drawn:

        if ((set_dirty || bank_dirty) && quiet() && fm1_ms - t_change > 2000u) {   /* when silent: an erase stalls the sound */
#ifdef FLAT20_DIAG
            uint32_t t_save = fm1_ticks();
#endif
            if (set_dirty) settings_save(&set, sizeof set);
            if (bank_dirty) bank_save();
            set_dirty = bank_dirty = 0;
#ifdef FLAT20_DIAG
            t_save = (fm1_ticks() - t_save) / FM1_TICKS_PER_US;
            diag_saves++;
            if (t_save > diag_save_us) diag_save_us = t_save;
#endif
        }
    } while (0);
}
