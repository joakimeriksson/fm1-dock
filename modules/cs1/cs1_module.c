/* SPDX-License-Identifier: GPL-3.0-only */
/* CS-1: twochannels' CS-80-style synthesizer (github.com/twochannels/CS-1, 0.3.2, 4e0ebe3) as a
 * fm1-dock module: its own app, cs1/cs1.c, unchanged but for its platform include (now cs1_platform.h) and
 * its keys' notes, asked of the host (hb_key_note: TRANSPOSE, PLAY), with its voice, effects, sounds, pages, user presets and MIDI. The host runs
 * CS-1's app_init() at init and its app_loop() from draw(); the voice renders in the host's
 * audio interrupt; the keys' sensing is the host's (cs1_platform.h). What a module cannot have:
 * cs1_platform.h (the second core, ...). HOME held 1.5 s alone opens fm1-dock's module list (a short
 * HOME is CS-1's). */
#include "cs1_platform.h"
#include "cs1/cs1.c"

static void render(int32_t *out, uint32_t n)
{
    if (n == HALF_FRAMES)
        app_audio(out, n);
}

static uint32_t sensed_down;                    /* the keys that landed sensed (bit k): their lift is sensed too */
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t k = HB_EV_ID(ev);
    if (HB_EV_KIND(ev) == HB_EV_KEY_PRESSURE)
        return;                                 /* (CS-1 works out its own, key_lean) */
    if (HB_EV_KIND(ev) == HB_EV_KEY_DOWN && arg > 0 && k < 27u) {
        sensed_down |= 1u << k;
        cs1_sense_ev(EV_ON, k, (uint32_t)arg);
    } else if (HB_EV_KIND(ev) == HB_EV_KEY_UP && k < 27u && sensed_down >> k & 1u) {
        sensed_down &= ~(1u << k);
        cs1_sense_ev(EV_OFF, k, 0);
    }
    hbf_event(ev, arg);
}
/* MIDI in is taken as it comes, while CS-1 draws too (HB_F_DRAW_MIDI), by its loop's own code (cs1.c midi_take: it draws
 * nothing, the loop does later). All of it: a CC that waited for the loop would hold up every note after it. Only a
 * program change waits (the host never brings one within draw()), and what comes while something waits */
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (hbf_now() && (st & 0xF0u) != 0xC0u) {
        hbf_took(st, d2, 0);
        midi_take((uint8_t)st, (uint8_t)d1, (uint8_t)d2);
    } else
        hbf_midi(st, d1, d2);
}
static void draw(uint32_t full)
{
    if (full) page_drawn = ~0u;                 /* (back from the module list: the page again) */
    cs1_sense_sync();
    app_loop();
    hb_key0(H, KEY0 + 12 * oct());   /* (the SMK-37's outer keys go on from this octave) */
}

static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    (void)ch;
    if (vel) note_on(key, vel);
    else note_off(key);
}
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | (ch & 15u), num, val); }

static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and sequence: a note as its keys play one */
{
    if (vel) { note_on(note, vel); midi_send(0x90, note, vel); }
    else { note_off(note); midi_send(0x80, note, 0); }
}

static int init(const hb_host_t *h)
{
    H = h;
    app_init();
    hb_play_entry(H, key_play);
    H->log("cs1: CS-1 " APP_VER);
    return 0;
}

static void release(void)
{
    uint32_t v;
    for (v = 0; v < NV; v++)
        voices[v].gate = 0;
}

HB_DESC = {HB_ABI, "CS-1", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_DRAW_MIDI, midi};
