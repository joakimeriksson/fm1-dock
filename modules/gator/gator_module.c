/* SPDX-License-Identifier: GPL-3.0-only */
/* GATOR: npi3pak's macro-oscillator synth inspired by Mutable Instruments Plaits (github.com/npi3pak/fm1-gator,
 * 0.6, 92f923e; its DSP is Emilie Gillet's Plaits and stmlib, MIT), as a fm1-dock module: 24 models in 3 banks, the
 * low-pass gate, an envelope, two LFOs and an 8-slot modulation matrix, 16 presets, mono. Its app and voice
 * (gator/app.c, gator/macro.cc and Plaits, taken by take.py, unchanged but for its keys' notes, asked of the host:
 * hb_key_note, TRANSPOSE, PLAY) on fm1-dock's host (gator_platform.inc).
 * Plaits renders in the host's audio interrupt at the codec's 44.1 kHz family rate (FW_FS48 0, module.cfg), with the
 * FPU as GATOR builds its C++. A key's pressure is GATOR's aftertouch (AFT); its keys play at velocity 100, as on
 * GATOR. HOME held 1.5 s alone opens fm1-dock's module list. */
#include "gator_platform.inc"
#include "app.c"

static int32_t gator_buf[2u * FW_BLOCK];
static void gator_render(int32_t *out, uint32_t n)
{
    const uint32_t t0 = H->ticks();
    uint32_t i, us;
    if (n > FW_BLOCK)
        return;
    app_audio(gator_buf, n);                    /* (Q15, as the host's) */
    for (i = 0; i < 2u * n; i++) {
        int32_t v = out[i] + gator_buf[i];
        out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
    }
    us = (H->ticks() - t0) / 24u;               /* (audio.c's load, which the app shows and guards on) */
    fw_stats.cpu_q8 = (fw_stats.cpu_q8 * 15u + (us * 256u) / (FW_BLOCK * 1000000u / FW_FS)) / 16u;
}

static uint32_t gator_at;                       /* the aftertouch the keys sent last */
static void gator_ui(uint32_t ev, int32_t arg)
{
    const uint32_t ch = global.channel > 0 ? (uint32_t)global.channel - 1u : 0u;   /* (GATOR's MIDI CH, OMNI: 1) */
    if (HB_EV_KIND(ev) == HB_EV_KEY_PRESSURE) { /* a held key's pressure: channel pressure, GATOR's AFT */
        gator_at = (uint32_t)arg & 127u;
        hbf_midi(0xD0u | ch, gator_at, 0);
        return;
    }
    hbf_event(ev, arg);
    if (HB_EV_KIND(ev) == HB_EV_KEY_UP && !fm1_in.notes && gator_at) {
        gator_at = 0;                           /* (the last key up: none) */
        hbf_midi(0xD0u | ch, 0, 0);
    }
}
/* at once, by its own reader, within its drawing too (HB_F_DRAW_MIDI: it draws, loads and saves nothing) */
static void gator_midi(uint32_t st, uint32_t d1, uint32_t d2) { hbf_play(st, d1, d2, handle_midi); }
static void gator_note(uint32_t ch, uint32_t key, uint32_t vel) { gator_midi(0x90u | (ch & 15u), key, vel); }
static void gator_cc(uint32_t ch, uint32_t num, uint32_t val) { gator_midi(0xB0u | (ch & 15u), num, val); }

static void gator_key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and sequence: a note as its keys play one */
{
    if (vel) note_on(note, vel); else note_off(note);
}

static uint32_t gator_frame;
static void gator_draw(uint32_t full)
{
    fw_input_t in;
    if (full) {                                 /* (the start, and back from the module list: all of it again) */
        lcd_fill(0, 0, 240, 240, C_BLACK);
        dirty = D_ALL;
        gator_leds_resend();
    }
    if (!full && H->ms() - gator_frame < FW_FRAME_MS)
        return;                                 /* (main.c's loop: a frame every 15 ms) */
    gator_frame = H->ms();
    fm1_ms = gator_frame;
    fw_input_read(&in);
    app_frame(&in);
    hb_key0(H, (int32_t)FW_KEY_BASE_NOTE + 12 * octave);   /* (the SMK-37's outer keys go on from this octave) */
}

static int gator_init(const hb_host_t *h)
{
    H = h;
    fm1_ms = H->ms();
    app_init();
    hb_play_entry(H, gator_key_play);
    H->log("gator: GATOR 0.6 (npi3pak/fm1-gator 92f923e)");
    return 0;
}

static void gator_release(void) { macro_all_notes_off(); }

HB_DESC = {HB_ABI, "GATOR", gator_init, gator_release, gator_note, gator_cc, gator_render, gator_ui, gator_draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_DRAW_MIDI, gator_midi};
