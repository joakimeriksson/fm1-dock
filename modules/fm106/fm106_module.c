/* SPDX-License-Identifier: GPL-3.0-only */
/* FM-106: PatttF's Roland Juno-106 for the FM-1 (github.com/PatttF/fm-106, db59d58; its DSP after
 * ultramaster_kr106, its dual-core audio after Melodee), a 6-voice polysynth with 128 factory presets, user
 * presets, the BBD chorus, insert effects, an arpeggiator and a step sequencer, as a fm1-dock module: its
 * own app (fm106/fm106.c, taken by take.py) on fm1-dock's host (fm106/platform.c, from fm106_platform.inc).
 * Its voices render in the host's audio interrupt, voices 3..5 on the second core when the host lends it
 * (c1_run), else all six on core 0; its panel, screen and MIDI are the host's. HOME held 1.5 s alone opens
 * fm1-dock's module list. */
#include "fm106/fm106.c"

static void render(int32_t *out, uint32_t n)
{
    if (n == HALF_FRAMES)
        app_audio(out, n);
}

static void ui(uint32_t ev, int32_t arg) { hbf_event(ev, arg); }
/* MIDI in is taken as it comes, while FM-106 draws too (HB_F_DRAW_MIDI), by its loop's own code (fm106.c fm106_midi_in:
 * it draws nothing, the loop does later). CCs, clock, start and stop with the notes: one that waited for the loop would
 * hold up every note after it. What waits all the same, and what comes after it: what edits the pattern or its view
 * while that may be on its way to the screen, or puts up a banner; a bank or program (the host brings none in draw()) */
static int fm106_waits(uint32_t st, uint32_t d1)
{
    uint32_t ty = st & 0xF0u;
    if (st >= 0xF0u) return 0;
    if (ty == 0x80u || ty == 0x90u) return g_seq_rec_arm || (g_current_page == PAGE_SEQ && !g_synth.seq.playing);
    if (ty == 0xB0u) return d1 == 0u || d1 == 32u || (d1 >= 99u && d1 <= 101u) || (d1 >= 108u && d1 <= 113u) ||
                            d1 == g_param_cc[40] || d1 == g_seq_cc[2] || d1 == g_seq_cc[5];
    return ty == 0xC0u;
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (hbf_now() && !fm106_waits(st, d1)) {
        hbf_took(st, d2, 0);
        fm106_midi_in((uint8_t)st, (uint8_t)d1, (uint8_t)d2);
    } else
        hbf_midi(st, d1, d2);
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | (ch & 15u), key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | (ch & 15u), num, val); }

static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and sequence: a note as its keys play one */
{
    if (vel) {
        if (g_synth.midi_local) fm106_key_on(&g_synth, note, vel);
        midi_send(0x90u | ((g_synth.midi_out_ch - 1u) & 0x0Fu), note, vel);
    } else {
        if (g_synth.midi_local) fm106_key_off(&g_synth, note);
        midi_send(0x80u | ((g_synth.midi_out_ch - 1u) & 0x0Fu), note, 0);
    }
}

static void draw(uint32_t full)
{
    if (full) {                                 /* (back from the module list: the screen and the LEDs again) */
        g_dirty_screen = 1;
        fm106_leds_resend();
    }
    fm106_app_frame();
    hb_key0(H, (int32_t)KEY0 + 12 * g_synth.octave_shift);   /* (the SMK-37's outer keys go on from this octave) */
}

static int init(const hb_host_t *h)
{
    H = h;
    audio_worker_online = HB_HOST_HAS(H, c1_wait);
    fm106_app_init();
    fm106_leds_resend();
    hb_play_entry(H, key_play);
    H->log("fm106: FM-106 " APP_VER);
    return 0;
}

static void release(void) { fm106_all_notes_off(&g_synth); }   /* (the host has stopped its render) */

HB_DESC = {HB_ABI, "FM-106", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_DRAW_MIDI, midi};
