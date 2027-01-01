/* SPDX-License-Identifier: GPL-3.0-only */
/* XCHORD as an fm1-dock module: FM1-xchord's core and app (xchord.c, xc_app.c, xc_synth.c, the same files the
 * standalone firmware builds) on the dock's host table. The chords go out through H->midi_send, which the dock
 * sends to USB-MIDI and to its Bluetooth (peripheral or central, the dock's own setting); the preview sound (0.4,
 * SOUND, OFF by default) through render(), the host applying the MASTER knob. MIDI in (midi(): every message,
 * the clock too) drives the sequencer's EXT sync. All of the panel and the screen are the module's
 * (HB_F_PANEL | HB_F_SCREEN); HOME held 1.5 s opens the dock's module list. The keys' velocity comes from the
 * dock's key sensing (the bottom two rows; the top row senses none: it plays the FIXED velocity). Settings: the
 * module's own record (H->save, 220 bytes; 0.2 .. 0.3's 216 and 0.1's 196 are taken too); the preset slots and
 * the sequence: its first bank, packed (0.3's unpacked slots taken). The in-scale keys' light: the host's
 * led_level (a host before it: the glow). */
#include "hb_module.h"
#include "xc_app.h"

static const hb_host_t *H;
static xc_app_t app;

static void p_cv_begin(int32_t w, int32_t h, uint16_t bg) { H->cv_begin(w, h, bg); }
static void p_cv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c) { H->cv_rect(x, y, w, h, c); }
static void p_cv_text(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t c) { H->cv_text(x, y, big, s, c); }
static int32_t p_text_w(uint32_t big, const char *s)
{
    if (H->size >= __builtin_offsetof(hb_host_t, text_w) + sizeof H->text_w && H->text_w)
        return H->text_w(big, s);
    {
        int32_t n = 0;
        while (s[n])
            n++;
        return n * (big ? 16 : 8);
    }
}
static void p_cv_blit(int32_t x, int32_t y) { H->cv_blit(x, y); }

/* the host's lights: 0 off, 1 lit, 2 the glow, 3 the module's level (a host with led_level: hb_module.h
 * HB_LED_L1..L4, the same steps as the app's light 1..4); the app's: XL_OFF, XL_GLOW, XL_SCALE, XL_LIT.
 * A host before led_level, or a header without it (upstream fm1-dock's: no HB_LED_LEVEL), the in-scale keys glow
 * (0.1's look) */
static void p_leds(const uint8_t *keys, const uint8_t *buttons, uint32_t light)
{
    static uint8_t shown[XC_NKEYS + XB_N], valid, lvl;
#ifdef HB_LED_LEVEL
    uint32_t i, has = HB_HOST_HAS(H, led_level) && H->led_level;
    if (has && (!valid || lvl != light)) {
        H->led_level(light);
        lvl = (uint8_t)light;
    }
#else
#define HB_LED_LEVEL 2u                         /* (never used: has is 0) */
    uint32_t i, has = 0;
    (void)light;
    (void)lvl;
#endif
    for (i = 0; i < XC_NKEYS + XB_N; i++) {
        uint8_t v = i < XC_NKEYS ? keys[i] : buttons[i - XC_NKEYS];
        if (valid && shown[i] == v)
            continue;
        shown[i] = v;
        H->led(i < XC_NKEYS ? HB_LED_KEY(i) : i - XC_NKEYS,
               v == XL_LIT ? 1u : v == XL_GLOW ? 2u : v == XL_SCALE ? (has ? HB_LED_LEVEL : 2u) : 0u);
    }
    valid = 1;
}
/* the last 256 note-ons' times (H->ticks, 24 MHz): fm1-dock's emulator tests read them for the sequencer's jitter */
volatile uint32_t xc_mon[256], xc_mon_n;
static void p_midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if ((st & 0xF0u) == 0x90u && d2)
        xc_mon[xc_mon_n++ & 255u] = H->ticks();
    H->midi_send(st, d1, d2);
}
static int p_save(const void *p, uint32_t n)
{
    H->save(p, n);                     /* (kept in flash when nothing plays) */
    return 0;
}

/* the preset slots and the sequence: the module's first bank (8 KiB of the host's bank area, 2,936 B used),
 * written by SAVE and by the autosave when the sequence changed (a bank save stalls the sound ~100 ms: the
 * autosave waits for silence and a stopped sequencer) */
static int p_save_presets(const void *p, uint32_t n) { return n <= HB_BANK_MAX ? H->bank_save(p, n) : -1; }

static const xc_plat_t PLAT = {p_cv_begin, p_cv_rect, p_cv_text, p_text_w, p_cv_blit, p_leds, p_midi, p_save,
                               p_save_presets, 0, 0, "XCHORD", 0, 1};   /* (the screen a band a call, 0.4.1) */

static int init(const hb_host_t *h)
{
    static xc_settings_t s;
    static uint8_t bank[XC_PRESET_V3 * XC_NPRESETS];   /* (0.3's, the larger) */
    uint32_t n = sizeof s, bn = 0;
    H = h;
    if (H->load(&s, n) != 0)           /* 0.4's record, else 0.2 .. 0.3's, else 0.1's: the same start */
        n = H->load(&s, XC_SETTINGS_V2) == 0 ? XC_SETTINGS_V2 : H->load(&s, XC_SETTINGS_V1) == 0 ? XC_SETTINGS_V1 : 0u;
    if (H->bank_load) {
        if (H->bank_load(bank, XC_STORE_SIZE) == 0)
            bn = XC_STORE_SIZE;
        else if (H->bank_load(bank, sizeof bank) == 0)
            bn = sizeof bank;
    }
    xc_app_init(&app, &PLAT, n ? &s : 0, n, bn ? bank : 0, bn, H->ms());
    xc_seed(&app.x, H->rand());        /* (RANDOM velocity) */
    H->log("xchord: FM1-xchord " XC_APP_VER);
    return 0;
}

static void release(void) { xc_app_release(&app); }

static void note(uint32_t ch, uint32_t key, uint32_t vel) { (void)ch; (void)key; (void)vel; }   /* (midi() has it all) */
static void cc(uint32_t ch, uint32_t num, uint32_t val) { (void)ch; (void)num; (void)val; }
static void render(int32_t *out, uint32_t n) { xc_app_audio(&app, out, n); }   /* the preview sound (0: OFF) */
static void midi(uint32_t st, uint32_t d1, uint32_t d2)   /* MIDI in, main loop: the clock (EXT sync) */
{
    app.now = H->ms();
    xc_app_midi_in(&app, st, d1, d2);
}

static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    app.now = H->ms();
    switch (HB_EV_KIND(ev)) {
    case HB_EV_BTN_DOWN: xc_app_button(&app, id, 1); break;
    case HB_EV_BTN_UP: xc_app_button(&app, id, 0); break;
    case HB_EV_ENC: xc_app_enc(&app, id, arg); break;
    case HB_EV_KEY_DOWN: xc_app_key(&app, id, 1, arg > 0 ? (uint32_t)arg : 0u); break;
    case HB_EV_KEY_UP: xc_app_key(&app, id, 0, 0); break;
    default: break;
    }
}

static void draw(uint32_t full)
{
    xc_app_tick(&app, H->ms());
    xc_app_draw(&app, (int)full);
}

/* HB_F_DRAW_MIDI: MIDI reaches midi() while the host sends to the screen too: the clock steps the
 * sequencer on time (EXT sync). It draws nothing, loads and saves nothing. */
#ifndef HB_F_DRAW_MIDI
#define HB_F_DRAW_MIDI 0u                       /* (an older fm1-dock's header) */
#endif
HB_DESC = {HB_ABI, "XCHORD", init, release, note, cc, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_DRAW_MIDI, midi};
