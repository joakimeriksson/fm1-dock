/* SPDX-License-Identifier: GPL-3.0-only */
/* FLAT-20: thenewwazoo's FLAT-20 (github.com/thenewwazoo/FLAT-20, 5446056, 0.8.0; GPL-3.0), a Korg MS-20 modelled part
 * by part from the service manual: two VCOs, the KORG35 high- and low-pass filters, the modulation generator, two
 * envelopes, the external signal processor and the patch panel, 26 presets, as a fm1-dock module: its own app
 * (flat20/flat20.c, split by take.py: app_init, app_loop) on fm1-dock's host (flat20/platform.c, from
 * flat20_platform.inc). Its engine renders in the host's audio interrupt (as on Dinghy, one core, with the FPU as
 * FLAT-20 builds it: module.cfg); its panel, screen and MIDI are the host's. HOME held 1.5 s alone opens fm1-dock's
 * module list. Not here: the panel link to FLAT-20's Mac app. */
#include "flat20/flat20.c"

static void render(int32_t *out, uint32_t n)
{
    static int32_t mono[HALF_FRAMES];
    uint32_t i;
    if (n != HALF_FRAMES)
        return;
    audio_anchor = H->ticks();                  /* (its events are played at a constant time after they came: ev_block) */
    for (i = 0; i < n; i++)
        mono[i] = 0;
    app_audio(mono, n);                         /* (one channel: APP_MONO) */
    for (i = 0; i < n; i++) {
        out[2u * i] += mono[i];
        out[2u * i + 1u] += mono[i];
    }
}

/* MIDI: into the ring the audio side plays from, whatever the screen does (HB_F_DRAW_MIDI). By way of hbf_mq, which keeps
 * what the ring has no room for just now, and says what to do when a note's end is lost; the ring's last places are for
 * the keys */
static void midi_pump(void)
{
    uint8_t st, d1, d2;
    while (mi_w - mi_r < MIQ - 32u && midi_get(&st, &d1, &d2))
        midi_in_put((st >= 0xF8u ? 0xFu : st >> 4) | (uint32_t)st << 8 | (uint32_t)d1 << 16 | (uint32_t)d2 << 24);
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    hbf_midi(st, d1, d2);
    midi_pump();
}
static void ui(uint32_t ev, int32_t arg)
{
    hbf_event(ev, arg);
    app_tick();                                 /* (the keys, PLAY and REC into the ring at once) */
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | (ch & 15u), key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | (ch & 15u), num, val); }

static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and sequence: a note as its keys play one */
{
    midi_in_put((vel ? 0x29u | 0x90u << 8 : 0x28u | 0x80u << 8) | (note & 127u) << 16 | vel << 24);
}

static void draw(uint32_t full)
{
    midi_pump();                                /* what found the ring full, and a key let go meanwhile (app_tick) */
    app_tick();
    if (full && !splash) {                      /* (back from the module list: the screen and the LEDs again) */
        lcd_fill(0, 0, 240, 240, C_BLACK);
        redraw |= 0x1Fu;
        lamps_drawn = ~0u;
        batt_shown = ~0u;
    }
    app_loop();
    hb_key0(H, (int32_t)KEY0 + 12 * (int8_t)set.oct);   /* (the SMK-37's outer keys go on from this octave) */
}

static int init(const hb_host_t *h)
{
    H = h;
    app_init();
    hb_play_entry(H, key_play);
    H->log("flat20: FLAT-20 " APP_VER);
    return 0;
}

static void release(void)                       /* (its keys and HOLD off) */
{
    midi_in_put(0x0Bu | 0xB0u << 8 | 123u << 16);
}

HB_DESC = {HB_ABI, "FLAT-20", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_DRAW_MIDI, midi};
