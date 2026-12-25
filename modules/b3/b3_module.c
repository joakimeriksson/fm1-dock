/* SPDX-License-Identifier: GPL-3.0-only */
/* B3 ORGAN: R-Jeb's tonewheel organ (github.com/R-Jeb/setBfree-fm1, B3 ORGAN 0.8.1), modelled on setBfree (91 wheels,
 * nine drawbars, setBfree's tapering and leakage, key click, vibrato and chorus, percussion, overdrive, reverb and a
 * Leslie; its 110 programs and default controllers; three manuals: upper, lower, pedal), as a fm1-dock module for the
 * FM-1 and SMK-37 alike (one .dock: init() reads the host's board into b3_smk): its own app (b3/b3.c, split by take.py:
 * app_init, app_loop) on fm1-dock's host (b3/platform.c, from b3_platform.inc). The organ renders in the host's audio interrupt, its odd tonewheels on the second core when the
 * host has one; its panel, screen and MIDI are the host's. HOME (PATCH) held 1.5 s alone opens fm1-dock's module list. On an SMK-37 the pads show the drawbars (pad_lights). */
#include "b3/b3.c"

static void render(int32_t *out, uint32_t n)
{
    if (n == HALF_FRAMES)
        app_audio(out, n);
}

static void ui(uint32_t ev, int32_t arg) { b3_event(ev, arg); }
static void midi(uint32_t st, uint32_t d1, uint32_t d2) { b3_midi(st, d1, d2); }
static void note(uint32_t ch, uint32_t key, uint32_t vel) { b3_midi(0x90u | (ch & 15u), key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { b3_midi(0xB0u | (ch & 15u), num, val); }

/* PLAY's arpeggio and sequence (hb_play_entry): a note as the keys play one, on the manual the keys have now; its end
 * is the note it started, on the manual it started it. On the SMK-37 it goes to MIDI out too, as the keys' notes do (the
 * play entry is the module's whole "a key plays this note"). The arpeggio and the held keys share organ_note's panel
 * bits, so an arpeggio note lets go of the organ's note only when no held key sounds the same one on the same manual. */
static uint8_t play_man[128], play_n[128];      /* manual + 1, the organ's note: 0 none */
static int key_holds(uint32_t man, uint32_t o)  /* a key held now sounds note o on manual man (b3.c's held / heldm) */
{
    uint32_t k;
    for (k = 0; k < NKEYS; k++)
        if (held[k] == o && heldm[k] == man) return 1;
    return 0;
}
static void play_off(uint32_t n)
{
    uint32_t man = play_man[n] - 1u;
    if (!key_holds(man, play_n[n])) organ_note(man, 1u, play_n[n], 0, 0);
    if (b3_smk) midi_send(0x80u | SMK_MIDI_CH, n, 64u);
    play_man[n] = 0;
}
static void key_play(uint32_t n, uint32_t vel)
{
    if (n > 127u) return;
    if (vel) {
        uint32_t m = P.keys, o = n;
        if (b3_smk && m == 2u) o = n > 12u * SMK_PEDAL_OCT ? n - 12u * SMK_PEDAL_OCT : 0u;   /* the pedal manual: two octaves down (SMK-37) */
        if (play_man[n]) play_off(n);
        play_man[n] = (uint8_t)(m + 1u);
        play_n[n] = (uint8_t)o;
        organ_note(m, 1u, o, 1, 0);
        if (b3_smk) midi_send(0x90u | SMK_MIDI_CH, n, vel > 127u ? 127u : vel);
    } else if (play_man[n]) {
        play_off(n);
    }
}

#if defined(HB_LED_PAD)
/* The pads show the drawbars. B3 ORGAN's own firmware lights each pad in its drawbar's colour, as bright as the drawbar is out;
 * a module cannot do that: fm1-dock 1.1.3 lets it mark a pad dark, amber or teal, nothing else (no white, no brightness; a pad
 * held shows the host's own press colour). So the two rows do two jobs:
 *   the top row says WHICH drawbar a column is, always: the organ's own colours with the two the host has, 16' and 5 1/3'
 *       brown (amber), 8' and 4' and 2' white (teal), 2 2/3' and 1 3/5' and 1 1/3' black (unlit): amber amber teal teal . teal . .
 *   the bottom row says HOW FAR it is out: dark 0; teal 1 .. 4; amber 5 .. 8.
 * It follows the pads' bank (PATCH): the upper manual, then the lower. (The 1' is the fader's, not a pad's.)
 * A host that takes any colour (HB_PAD_RGB, fm1-dock after 1.1.3) gets B3's own colours after that, as its firmware lights them
 * (b3_pad_rgb, from its padled_set): the top row dim in its drawbar's colour, the bottom row as bright as the drawbar is out. Each
 * change sends dark / amber / teal first, then the colour: an older host ignores the colour and keeps the first; a newer one
 * shows the colour, which the first does not undo, as it is sent after it. */
static const uint8_t PAD_ID[8] = {1, 1, 2, 2, 0, 2, 0, 0};   /* the top row, by column: 0 dark, 1 amber, 2 teal */
static uint8_t pad_lit[16];                     /* what the host was last told: dark / amber / teal, */
static uint32_t pad_rgb_sent[16];               /* and the colour */
static void pad_light(uint32_t p, uint8_t v, uint32_t again)
{
    uint32_t first = again || pad_lit[p] != v;
    if (first) { pad_lit[p] = v; H->led(HB_LED_PAD(p), v); }
    if (first || pad_rgb_sent[p] != b3_pad_rgb[p]) { pad_rgb_sent[p] = b3_pad_rgb[p]; if (b3_pad_rgb[p]) H->led(HB_LED_PAD(p), b3_pad_rgb[p]); }
}
static void pad_lights(uint32_t again)
{
    volatile uint8_t *db = smk_bars(pad_bank);
    uint32_t c;
    for (c = 0; c < 8u; c++) {
        uint8_t v = db[c], lo = v == 0u ? 0u : v <= 4u ? 2u : 1u;   /* the bottom pad (pad 8 + c) */
        pad_light(8u + c, lo, again);
        pad_light(c, PAD_ID[c], again);
    }
}
#endif

static void draw(uint32_t full)
{
#if defined(HB_LED_PAD)
    uint32_t again = full;
#endif
    if (full) {                                 /* (back from the module list: the screen and the LEDs again) */
        lcd_fill(0, 0, 240, 240, C_BLACK);
        drawn_screen = 99;                      /* (every band is drawn again) */
        logo_drawn = 0;
        for (i = 0; i < 22u; i++)
            hash[i] = 0xFFFFFFFFu;
        t_load = 0;
        b3_leds_resend();
    }
    b3_sync();
    app_loop();
#if defined(HB_LED_PAD)
    if (b3_smk) pad_lights(again);               /* (an SMK-37's pads) */
#endif
    hb_key0(H, (uint32_t)(53 + 12 * oct));      /* (the SMK-37's outer keys go on from this octave) */
}

static int init(const hb_host_t *h)
{
    H = h;
    b3_smk = HB_HOST_HAS(h, board) && h->board == HB_BOARD_SMK37;   /* an older host (no board field) is an FM-1's */
    fm1_c1_on = HB_HOST_HAS(h, c1_wait) && h->c1_run != 0 && h->c1_wait != 0;
    app_init();
    b3_leds_resend();
    hb_play_entry(H, key_play);
    H->log("b3: B3 ORGAN " APP_VER);
    return 0;
}

static void release(void)                       /* (the host has stopped its render: no key held) */
{
    uint32_t i;
    pk_lo = pk_hi = mk_lo = mk_hi = pl_lo = pl_hi = ml_lo = ml_hi = pp_k = mp_k = 0;
    for (i = 0; i < 128u; i++) play_man[i] = 0;
}

/* HB_F_EXPR (a host with the SMK-37's PEDAL: EXPRESSION): the pedal jack reaches the organ as CC 11, its swell, as on
 * B3 ORGAN's own SMK-37 firmware. A host without it has no HB_F_EXPR in hb_module.h, and the module asks for nothing. */
#ifndef HB_F_EXPR
#define HB_F_EXPR 0u
#endif
HB_DESC = {HB_ABI, "B3 ORGAN", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_XBTN | HB_F_EXPR, midi};   /* (XBTN: the SMK's extra buttons; an FM-1 has none) */
