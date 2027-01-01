/* SPDX-License-Identifier: GPL-3.0-only */
/* OBERVAVE: zvenson's OberVave 4.0 (github.com/zvenson/obervave, f90e541), an 8-voice analog-style
 * polysynth on four tracks with a mixer, effects and a step sequencer, as a fm1-dock module: its own app
 * (obervave/obervave.c, split by take.py: app_init, app_loop) on fm1-dock's host (obervave/platform.c,
 * from obv_platform.inc). Its voices, effects and sequencer render in the host's audio interrupt, the reverb and
 * part of the voices on the host's second core where it lends it (OberVave 3.8's split); its panel, screen and MIDI
 * are the host's. Without 4.0's radio (Wi-Fi, Ableton Link, Bluetooth MIDI: the host owns BLE). HOME held 1.5 s
 * alone opens fm1-dock's module list. One module for the FM-1 and the SMK-37 alike: init() reads the host's board into
 * obv_smk, and on an SMK-37 OberVave's own SMK-37 interface runs (obv_smk.h: the pads as steps, FADER BANK, < >, the
 * faders, the keys' velocity; obv_platform.inc). */
#include "obervave/obervave.c"

static void render(int32_t *out, uint32_t n)
{
    if (n == HALF_FRAMES) {
        /* CLK OUT (3.7): the clocks of the last half, each at the first block after its time, give or take half a
         * block (OberVave's own: a 10 kHz timer the module does not have) */
        clk_tick(fm1_ticks() + HALF_FRAMES * (FM1_TICKS_PER_US * 10000u) / 441u / 2u);
        app_audio(out, n);
    }
}

static void ui(uint32_t ev, int32_t arg)
{
    if (HB_EV_KIND(ev) == HB_EV_KEY_DOWN && HB_EV_ID(ev) < 27u)   /* (its velocity: the SMK-37's keys, obv_smk.h) */
        obv_kvel[HB_EV_ID(ev)] = (uint8_t)(arg > 0 && arg < 128 ? arg : 0);
    hbf_event(ev, arg);
}
/* the SMK-37's controls, as the host sends them (its OPTIONS > PADS: NOTES): a pad, notes 36 .. 51 on channel 10 (the
 * bottom row 36 .. 43, the top row 44 .. 51): OberVave's step pads; a fader, CC 70 .. 73 on channel 1; the wheels on
 * channel 1, as OberVave's SMK-37 build has them whatever its MIDI CH: the bend into the same bend as MIDI's, the mod
 * wheel (CC 1) a vibrato from the program's LFO (ctl_vib) when WHEEL (SETUP) is LFO, else WHEEL's parameter. 1: taken */
static int smk_midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t cmd = st & 0xF0u, ch = st & 15u;
    if (ch == 9u && (cmd == 0x90u || cmd == 0x80u) && d1 >= 36u && d1 <= 51u) {
        obv_pad_put(d1 >= 44u ? d1 - 44u : d1 - 36u + 8u, cmd == 0x90u ? d2 & 0x7Fu : 0u);
        return 1;
    }
    if (ch) return 0;
    if (cmd == 0xB0u && d1 >= 70u && d1 <= 73u) { obv_fader[d1 - 70u] = (uint8_t)(d2 & 0x7Fu); return 1; }
    if (cmd == 0xB0u && d1 == 1u) {
        if (set.wheel % NWHEEL == 0u) { ctl_vib = (int32_t)(d2 & 0x7Fu); return 1; }
        ctl_vib = 0;                            /* (WHEEL changed away from LFO: no vibrato left behind) */
    }
    if (cmd == 0xE0u) { ctl_bend = (int32_t)(d1 | d2 << 7) - 8192; return 1; }
    return 0;
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (obv_smk && st < 0xF0u && smk_midi(st, d1, d2)) return;
    if (st >= 0xF8u) midi_rt(st);               /* (HB_F_MIDI_RT: clock and transport in the audio interrupt, just before
                                                 * render, as OberVave takes them where they arrive; the main loop is told) */
    hbf_midi(st, d1, d2);
    if (st < 0xF8u) app_idle();                 /* (HB_F_DRAW_MIDI: within its drawing, idle_ok, the notes are taken at once,
                                                 * as OberVave's own LCD_IDLE does; else its loop reads them. Never for the
                                                 * clock: that comes in the audio interrupt) */
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | (ch & 15u), key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | (ch & 15u), num, val); }

static uint8_t kp_part[128];                    /* the track a PLAY note began on: its note off goes there too */
static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and sequence: a note as its play layer's keys play
                                                      one (keys_in) */
{
    note &= 127u;
    midi_send((vel ? 0x90u : 0x80u) | MIDI_OUT_CH, note, vel);
    if (vel) kp_part[note] = (uint8_t)(seq_trk % NTRK);
    note_in(vel ? 1u : 0u, note, vel, kp_part[note]);
    if (notes_shown()) dirty_steps = dirty_page = 1;
}

static void draw(uint32_t full)
{
    if (full) {                                 /* (back from the module list: the screen and the LEDs again) */
        dirty_hdr = dirty_page = dirty_tags = 1;
        leds_q = ~0u;
        obv_leds_resend();
    }
    app_loop();
    hb_key0(H, (int32_t)KEY0 + 12 * set.oct);   /* (the SMK-37's outer keys go on from this octave) */
}

static int init(const hb_host_t *h)
{
    H = h;
    obv_smk = HB_HOST_HAS(h, board) && h->board == HB_BOARD_SMK37;   /* an older host (no board field) is an FM-1's */
    cpu1_state = HB_HOST_HAS(h, c1_wait) && h->c1_run && h->c1_wait ? CPU1_OK : CPU1_OFF;
    app_init();
    obv_leds_resend();
    hb_play_entry(H, key_play);
    H->log("obervave: OberVave " APP_VER);
    return 0;
}

/* switched away (or a bank written from the computer): its voices off, and what it was about to save, saved now. OberVave
 * says SAVED at once but writes its programs and settings only when silent, 2 s after; standalone it always gets there,
 * here a switch to another synth before then lost them (#152) */
static void release(void)
{
    uint32_t i;
    ctl_panic = 1;
    for (i = 0; i < NPSECT; i++)
        if (ps_dirty >> i & 1u) psect_save(i, &psect[i], sizeof psect[i]);
    ps_dirty = 0;
    if (set_dirty) settings_save(&set, sizeof set);
    set_dirty = 0;
    if (pend_slot) {                            /* (3.5) MEMORY's SAVE, which waits for the sound to stop as well */
        i = pend_slot - 1u;
        slot_save(i, &pat_old, sizeof pat_old, &psnd[i], sizeof psnd[i]);
        pend_slot = 0;
    }
}

HB_DESC = {HB_ABI, "OBERVAVE", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_MIDI_RT | HB_F_DRAW_MIDI | HB_F_XBTN, midi};   /* (XBTN: the SMK's FADER BANK, < >; an
                                                                                   * FM-1 has none) */
