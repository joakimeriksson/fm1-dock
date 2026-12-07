/* SPDX-License-Identifier: GPL-3.0-only */
/* OBERVAVE: zvenson's OberVave 3.0 (github.com/zvenson/obervave, bcddc4b), an 8-voice analog-style
 * polysynth on four tracks with a mixer, effects and a step sequencer, as a fm1-dock module: its own app
 * (obervave/obervave.c, split by take.py: app_init, app_loop) on fm1-dock's host (obervave/platform.c,
 * from obv_platform.inc). Its voices, effects and sequencer render in the host's audio interrupt (as on
 * Dinghy, one core); its panel, screen and MIDI are the host's. HOME held 1.5 s alone opens fm1-dock's
 * module list. */
#include "obervave/obervave.c"

static void render(int32_t *out, uint32_t n)
{
    if (n == HALF_FRAMES)
        app_audio(out, n);
}

static void ui(uint32_t ev, int32_t arg) { hbf_event(ev, arg); }
static void midi(uint32_t st, uint32_t d1, uint32_t d2) { hbf_midi(st, d1, d2); }
static void note(uint32_t ch, uint32_t key, uint32_t vel) { hbf_midi(0x90u | (ch & 15u), key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { hbf_midi(0xB0u | (ch & 15u), num, val); }

static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and sequence: a note as its play layer's keys play
                                                      one (keys_in) */
{
    note &= 127u;
    midi_send((vel ? 0x90u : 0x80u) | MIDI_OUT_CH, note, vel);
    note_in(vel ? 1u : 0u, note, vel);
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
}

HB_DESC = {HB_ABI, "OBERVAVE", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_ASK, midi};
