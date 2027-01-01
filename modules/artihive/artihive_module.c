/* SPDX-License-Identifier: GPL-3.0-only */
/* ARTIHIVE: KHAV's ARTIHIVE 2.0.3 (github.com/KHAVld/ARTIHIVE, ed53f4b), an eight-voice drone and polyphonic
 * synthesizer on four interacting FM pairs, as a fm1-dock module: its own app (artihive/artihive.c, split by
 * take.py: app_init, app_loop) on fm1-dock's host (artihive/platform.c, from artihive_platform.inc). Its voices,
 * delay and compressor render in the host's audio interrupt (as on Dinghy, one core); its panel, screen and MIDI
 * are the host's. Its poly mode's keys ask the host for their notes (hb_key_note: TRANSPOSE, PLAY; take.py
 * changes artihive.c for it). HOME held 1.5 s alone opens fm1-dock's module list. */
#include "artihive/artihive.c"

static void render(int32_t *out, uint32_t n)
{
    if (n == HALF_FRAMES)
        app_audio(out, n);
}

static void ah_ui(uint32_t ev, int32_t arg) { hbf_event(ev, arg); }
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    hbf_midi(st, d1, d2);
    app_idle();                                 /* (HB_F_DRAW_MIDI: within its drawing, idle_ok, taken at once, as its own
                                                 * LCD_IDLE does; else its loop reads it) */
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | (ch & 15u), key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | (ch & 15u), num, val); }

/* PLAY's arpeggio and sequence: a note as its poly mode's keys play one (a voice, its MIDI out); in drone mode its keys
 * are voices, not notes: nothing. A voice of the host's is key 27's */
static void key_play(uint32_t note, uint32_t vel)
{
    uint32_t v;
    if (!a_poly || note > 127u)
        return;
    if (vel) {
        v = poly_alloc(27u);
        poly_voice_key[v] = 27;
        poly_voice_note[v] = (int16_t)note;
        poly_voice_dn[v] = 0;
        poly_age[v] = ++poly_clock;
        vvel[v] = 127u;
        touch_mask |= 1u << v;
        poly_set_pitch(v);
        ui.voice = (uint8_t)v;
        ui.pair = (uint8_t)(v >> 1);
        midi_send(0x90u | (ui.ch ? ui.ch - 1u : 0u), note, 127u);
        poly_played = 1;
        return;
    }
    for (v = 0; v < NV; v++)                    /* (taken by a key since: nothing, as a key's) */
        if (poly_voice_key[v] == 27 && poly_voice_note[v] == (int16_t)note) {
            touch_mask &= ~(1u << v);
            vvel[v] = 0;
            poly_voice_key[v] = -1;
            midi_send(0x80u | (ui.ch ? ui.ch - 1u : 0u), note, 0);
            return;
        }
}

static void draw(uint32_t full)
{
    hb_key0(H, 12 * ((int32_t)poly_octave + 1) + (int32_t)poly_root);   /* (the SMK-37's outer keys go on from this octave) */
    if (full) {                                 /* (back from the module list: the screen and the LEDs again) */
        draw_panel_bg();
        draw_header();
        draw_page();
        draw_body();
        draw_voices();
        draw_status();
        ah_leds_resend();
    }
    app_loop();
}

static int init(const hb_host_t *h)
{
    H = h;
    app_init();
    hb_play_entry(H, key_play);
    ah_leds_resend();
    H->log("artihive: ARTIHIVE " APP_VER);
    return 0;
}

static void release(void)                       /* (its voices off) */
{
    latch_mask = touch_mask = 0;
    gates();
}

HB_DESC = {HB_ABI, "ARTIHIVE", init, release, note, cc, render, ah_ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_DRAW_MIDI, midi};
