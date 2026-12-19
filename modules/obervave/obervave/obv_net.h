/* fm1-dock: OberVave's firmware/src/obv_net.h without the radio (modules/obervave/take.py) */
/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 PolarPatch (Arctic Scream 2.1.9's net.c: Link's pulses, MIDI over Wi-Fi from FM-1 Again, the
 * SysEx join); OberVave's changes */
/* (4.0) NETWORK (GLO's fifth page, after SETUP): Wi-Fi, Ableton Link and Bluetooth MIDI on the FM-1's own radio
 * (platform.c obv_radio.h: Optimist's stacks as fm1-base carries them, wired as Arctic Scream did).
 *   WIFI       OFF, JOIN (the networks it was given, the best one heard: tools/obervave_wifi.py join SSID PASSWORD over
 *              USB), HOTSPOT (the FM-1 is the network: its name and password on the page; a phone or a laptop joins
 *              it, no router needed)
 *   LINK       OFF, ON = SYNC LINK (SETUP's SYNC shows it too): the tempo, the beat and PLAY / STOP shared with
 *              Ableton Live, Note and every Link app on the network. Its pulses go into midi_rt as a MIDI clock's
 *              would, each at its own time (the 10 kHz timer: link_q), so the clock lock of 3.9 follows the session;
 *              PLAY starts at the session's next bar, STOP from anyone stops all; the tempo knob sets the session's
 *              tempo, and another peer's comes here. CLK OUT sends the session's clock on over USB
 *   BLUETOOTH  OFF, ON: Bluetooth MIDI ("OberVave XXXX"), in as from USB (notes, CCs; not its clock)
 * MIDI out goes to the radio too: what USB-MIDI sends, and (THRU) the notes that come in over USB or the jack.
 * The radio starts when one of them is first turned on (or at power-on, kept so), and its first second is silent
 * (platform.c radio_quiet). A build without the radio (the host, the SMK-37) shows the page and does nothing. */

enum { NW_OFF, NW_JOIN, NW_HOTSPOT, NNW };
static const char *const NW_NAME[NNW] = {"OFF", "JOIN", "HOTSPOT"};
static int32_t nw_wifi, nw_bt;                  /* NETWORK's knobs (LINK is set.sync_int == SYNC_LINK) */
static int32_t nw_wifi_was = -1, nw_link_was = -1, nw_bt_was = -1;
#define NW_LINK() (set.sync_int % NSYNC == SYNC_LINK)

static char *nw_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *nw_u(char *p, uint32_t v) { fmt_u(p, v); return p + slen(p); }

/* fm1-dock: no radio (modules/obervave/take.py), the stubs of OberVave's build without it */
static void al_tick(void) {}
static int al_play(int on) { (void)on; return 0; }
static void nw_apply(void) {}
static void nw_boot(void) { nw_bt = set.net_bt & 1u; }
static void nw_frame_poll(void) {}
static int nw_midi_in(uint8_t *st, uint8_t *d1, uint8_t *d2) { (void)st, (void)d1, (void)d2; return 0; }
static void nw_thru(uint8_t st, uint8_t d1, uint8_t d2) { (void)st, (void)d1, (void)d2; }
static int nw_status(char *a, char *b, char *c, char *d)
{
    *b = *c = *d = 0;
    nw_s(a, "NO RADIO IN THIS BUILD");
    return 0;
}
static void nw_tick(void)                       /* main loop, each pass */
{
    if ((uint8_t)nw_bt != set.net_bt) { set.net_bt = (uint8_t)nw_bt; set_dirty = 1; set_t = fm1_ms; }
    nw_apply();
#if !OBV_RADIO
    nw_wifi_was = nw_wifi, nw_link_was = NW_LINK(), nw_bt_was = nw_bt;
#endif
    al_tick();
}
static void nw_turn(uint32_t k, int32_t e)      /* NETWORK's knobs */
{
    int32_t d = e > 0 ? 1 : -1;
    if (k == 0) nw_wifi = clampi(nw_wifi + d, 0, NNW - 1);
    else if (k == 1) sync_set(d > 0 ? SYNC_LINK : 0u);   /* (LINK off: SYNC AUTO again) */
    else if (k == 2) nw_bt = d > 0;
}
