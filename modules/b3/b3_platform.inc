/* SPDX-License-Identifier: GPL-3.0-only */
/* What B3 ORGAN's platform.c (Dinghy's) gives its dinghy.c, on the fm1-dock host: copied to b3/platform.c by
 * take.py, where b3.c includes it (.inc here: not a module source).
 *
 * One module for both keyboards: b3_module.c's init() reads the host's board into b3_smk, and everything that differs is a
 * run-time test of it (dinghy.c's #if BOARD_SMK37, in take.py's output). The FM-1's 27 keys, 14 buttons and 7 knobs are put
 * into the SMK-37's numbering (the FM-1's keys are keybed keys 5 .. 31 of the SMK's 37), so the app has one set of ids.
 *
 * Dinghy's platform.c reads the hardware; this one is fed by the host. On an FM-1 what reaches a module is
 * what dinghy.c already reads there, under the same ids as the host's (hb_module.h): the 27 keys F3 .. G5 (ui() HB_EV_KEY_*, bit
 * k of fm1_in.notes; their LEDs HB_LED_KEY(k) = 14 + k), the 14 buttons (HB_BTN_*, OCT-, OCT+ and HOME too), the 7 knobs
 * (HB_ENC_*), and the USB / TRS MIDI the host passes on (channel 1 upper, 2 lower, 3 pedal). The FM-1's keys do not send
 * MIDI out in B3 ORGAN's own firmware, so the module sends none. The rest of this comment is the SMK-37's.
 *
 * What reaches a module on an SMK-37 (SMK37.md, "Controls"):
 *   keys F3 .. G5     ui() HB_EV_KEY_*: the FM-1's 27, with their velocity: keybed keys 5 .. 31 (fm1_in.keys)
 *   buttons           ui() HB_EV_BTN_*: the SMK's printed names arrive as the FM-1's (PATCH = HOME, PARA = EDIT, ...),
 *                     KNOB BANK, FADER BANK, < > with HB_F_XBTN; here put back to the ids dinghy.c uses on the SMK
 *   knobs             ui() HB_EV_ENC: K2 K3 K4 = SELECT ALGORITHM PRESETS, K5 .. K8 = KNOB1 .. 4 (K1 is the host's MASTER)
 *   the pads          midi(): notes 36 .. 51 on channel 10 (the bottom row 36 .. 43, the top row 44 .. 51), OPTIONS > PADS: NOTES
 *   the faders        midi(): CC 70 .. 73 on channel 1
 *   the mod wheel     midi(): CC 1 (organ_cc_ch turns it into the Leslie's speed: down slow, middle stop, up fast)
 *   the outer keys    midi(): notes on channel 1 (they play the upper manual; the host sends them out over USB itself)
 * Not here: the pads' colours (the host lights a pad that is hit), the pitch wheel (the host sends the bend out itself),
 * the expression pedal's jack, the battery, the web editor's SysEx (a module hears channel messages only). */
#include <stdint.h>
#include "hb_module.h"

#ifndef APP_NAME
#define APP_NAME "B3 ORGAN"
#endif
#ifndef APP_VER
#define APP_VER "0.8.1"
#endif
#define FELUCCA_UART 0
#define FS 44100u
#define HALF_FRAMES 256u

static const hb_host_t *H;
static uint8_t b3_smk;                          /* 1: running on an SMK-37 (set by init() from the host's board); 0: an FM-1 */
#define fm1_ms (H->ms())
static inline uint32_t fm1_ticks(void) { return H->ticks(); }
#define FM1_TICKS_PER_US 24u

void *memcpy(void *d, const void *s, unsigned n);   /* (modules/lib/hb_lib.c) */
void *memset(void *d, int c, unsigned n);

/* ---- the panel by name, as Dinghy's platform.c has it for the SMK-37; the FM-1 uses the same ids (it has no KNOB BANK, FADER BANK, < >) */
enum { BTN_KNOB_BANK = 0, BTN_FADER_BANK = 1, BTN_LEFT = 2, BTN_RIGHT = 3, BTN_OCT_DOWN = 4, BTN_OCT_UP = 5,
       BTN_ARP = 6, BTN_LFO = 7, BTN_SEL = 8, BTN_ENV = 9, BTN_GLO = 10, BTN_SAVE = 11, BTN_HOME = 12, BTN_EDIT = 13,
       BTN_FX = 14, BTN_SEQ = 15, BTN_PLAY = 16, BTN_REC = 17 };
enum { ENC_KNOB1 = 0, ENC_KNOB2 = 1, ENC_KNOB3 = 2, ENC_KNOB4 = 3, ENC_SELECT = 4, ENC_ALGORITHM = 5, ENC_SWELL = 6,
       ENC_MASTER = 7 };
#define ENC_PRESETS ENC_SWELL                   /* the host's PRESETS knob: the SMK's swell, the FM-1's presets */
#define KEY_LED(k) (18u + (k))                  /* the FM-1's key LEDs (the SMK's keys have none), after the buttons' */
#define FM1_NENC 8u
#define SMK_KEY_F3 5u                           /* keybed key 5 = F3: keys 5 .. 31 are the host's 27 (the FM-1's are those) */
#define B3_NBTN 18u
#define B3_NLED (18u + 27u)
/* the host's button id (HB_BTN_*) -> Dinghy's id on the SMK; 0xFF: none */
static const uint8_t B3_BTN_OF[18] = {
    [HB_BTN_OCT_DOWN] = BTN_OCT_DOWN, [HB_BTN_OCT_UP] = BTN_OCT_UP, [HB_BTN_FX] = BTN_FX, [HB_BTN_SEL] = BTN_SEL,
    [HB_BTN_ENV] = BTN_ENV, [HB_BTN_LFO] = BTN_LFO, [HB_BTN_EDIT] = BTN_EDIT, [HB_BTN_GLO] = BTN_GLO,
    [HB_BTN_HOME] = BTN_HOME, [HB_BTN_SAVE] = BTN_SAVE, [HB_BTN_ARP] = BTN_ARP, [HB_BTN_SEQ] = BTN_SEQ,
    [HB_BTN_PLAY] = BTN_PLAY, [HB_BTN_REC] = BTN_REC, [HB_BTN_KNOB_BANK] = BTN_KNOB_BANK,
    [HB_BTN_FADER_BANK] = BTN_FADER_BANK, [HB_BTN_LEFT] = BTN_LEFT, [HB_BTN_RIGHT] = BTN_RIGHT};
/* Dinghy's button id -> the host's LED id (the SMK's extras: HB_LED_XBTN) */
static const uint8_t B3_LED_OF[18] = {
    [BTN_KNOB_BANK] = HB_LED_XBTN(HB_BTN_KNOB_BANK), [BTN_FADER_BANK] = HB_LED_XBTN(HB_BTN_FADER_BANK),
    [BTN_LEFT] = HB_LED_XBTN(HB_BTN_LEFT), [BTN_RIGHT] = HB_LED_XBTN(HB_BTN_RIGHT),
    [BTN_OCT_DOWN] = HB_BTN_OCT_DOWN, [BTN_OCT_UP] = HB_BTN_OCT_UP, [BTN_ARP] = HB_BTN_ARP, [BTN_LFO] = HB_BTN_LFO,
    [BTN_SEL] = HB_BTN_SEL, [BTN_ENV] = HB_BTN_ENV, [BTN_GLO] = HB_BTN_GLO, [BTN_SAVE] = HB_BTN_SAVE,
    [BTN_HOME] = HB_BTN_HOME, [BTN_EDIT] = HB_BTN_EDIT, [BTN_FX] = HB_BTN_FX, [BTN_SEQ] = HB_BTN_SEQ,
    [BTN_PLAY] = HB_BTN_PLAY, [BTN_REC] = HB_BTN_REC};
/* the host's encoder id (HB_ENC_*) -> Dinghy's: K5 .. K8 are KNOB1 .. 4; the host's PRESETS knob (K4) is the swell (the SMK
 * has < > for the presets); SELECT, ALGORITHM as they are */
static const uint8_t B3_ENC_OF[7] = {[HB_ENC_SELECT] = ENC_SELECT, [HB_ENC_ALGORITHM] = ENC_ALGORITHM,
                                     [HB_ENC_KNOB1] = ENC_KNOB1, [HB_ENC_KNOB2] = ENC_KNOB2, [HB_ENC_KNOB3] = ENC_KNOB3,
                                     [HB_ENC_KNOB4] = ENC_KNOB4, [HB_ENC_PRESETS] = ENC_SWELL};

/* ---- the panel as dinghy.c reads it (fm1_in, the edges, the encoders), filled from ui() */
static struct {
    uint64_t keys;                              /* bit k = keybed key k (0 = C3); the FM-1's F3 .. G5 are 5 .. 31 */
    uint8_t key_vel[37];                        /* MIDI velocity 1 .. 127 of each key's last press, 0: not sensed */
    int16_t fader[4];                           /* 0 .. 127 (up 127); -1 until the host has sent it: the app waits */
    uint16_t wheel[2], pedal;                   /* (not here: 0 reads as "no wheel", "no pedal") */
    uint32_t frames;
} fm1_in = {0, {0}, {-1, -1, -1, -1}, {0, 0}, 0, 0};

static uint64_t b3_lvl, b3_tap;                 /* keys held; keys that went down since the last pass (a quick tap) */
static uint32_t b3_pressed, b3_released;
static int32_t b3_enc[8];

static void b3_event(uint32_t ev, int32_t arg)  /* the module's ui() */
{
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN:
        if (id < 27u) {
            uint32_t kb = id + SMK_KEY_F3;
            b3_lvl |= (uint64_t)1 << kb;
            b3_tap |= (uint64_t)1 << kb;
            fm1_in.key_vel[kb] = (uint8_t)(arg > 0 && arg < 128 ? arg : 0);
        }
        break;
    case HB_EV_KEY_UP:
        if (id < 27u) b3_lvl &= ~((uint64_t)1 << (id + SMK_KEY_F3));
        break;
    case HB_EV_BTN_DOWN:
    case HB_EV_BTN_UP:
        if (id < B3_NBTN) {
            uint32_t d = B3_BTN_OF[id];
            if (!d && id != HB_BTN_KNOB_BANK) break;   /* (BTN_KNOB_BANK is 0 too: the table's empty places are 0) */
            if (HB_EV_KIND(ev) == HB_EV_BTN_DOWN) b3_pressed |= 1u << d;
            else b3_released |= 1u << d;
        }
        break;
    case HB_EV_ENC:
        if (id < 7u) b3_enc[B3_ENC_OF[id]] += arg;
        break;
    default: break;
    }
}
/* from draw(), before each pass of the app: what it sees as down is what is held and what was struck since the last
 * pass (a tap that went up again within one pass still sounds, for one pass) */
static void b3_sync(void)
{
    uint64_t k = b3_lvl | b3_tap;
    b3_tap = 0;
    fm1_in.keys = k;
}

/* buttons pressed since the last call (bit = Dinghy's button id); *released the ones let go */
static uint32_t fm1_input_edges(uint32_t *released)
{
    uint32_t p = b3_pressed;
    if (released) *released = b3_released;
    b3_pressed = b3_released = 0;
    return p;
}
static int32_t fm1_enc_take(uint32_t e)
{
    int32_t c;
    if (e >= 8u) return 0;
    c = b3_enc[e];
    b3_enc[e] = 0;
    return c;
}

/* ---- the LEDs: B3 sets every one on every pass; the host hears only the changes */
static uint64_t b3_lit, b3_sent;
static uint32_t b3_led_id(uint32_t id)         /* the host's LED id; 0xFFFF: this board has none */
{
    if (id >= 18u) return b3_smk ? 0xFFFFu : HB_LED_KEY(id - 18u);   /* the FM-1's key LEDs */
    if (id < 4u && !b3_smk) return 0xFFFFu;     /* KNOB BANK, FADER BANK, < >: the SMK's */
    return B3_LED_OF[id];
}
static void fm1_led_key(uint32_t id, int on)
{
    uint64_t b = (uint64_t)1 << id;
    if (id >= B3_NLED || b3_led_id(id) == 0xFFFFu) return;   /* (the SMK's keys have no LEDs; the FM-1 no extra buttons) */
    b3_lit = on ? b3_lit | b : b3_lit & ~b;
    if ((b3_lit ^ b3_sent) & b) {
        H->led(b3_led_id(id), on ? 1u : 0u);
        b3_sent ^= b;
    }
}
static void b3_leds_resend(void)                /* (back from the host's module list: every LED again) */
{
    uint32_t id;
    for (id = 0; id < B3_NLED; id++)
        if (b3_led_id(id) != 0xFFFFu) H->led(b3_led_id(id), (uint32_t)(b3_lit >> id & 1u));
    b3_sent = b3_lit;
}

/* ---- MIDI in (the module's midi()), out */
#define B3_MQ 64u
static uint32_t b3_mq[B3_MQ], b3_mq_r, b3_mq_w;
static volatile uint8_t midi_in_overflow;
static int32_t b3_padq[32];
static uint32_t b3_padq_r, b3_padq_w;
static uint8_t smk_pad_events;                  /* (dinghy.c sets it: the pads are its events) */

static void b3_midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t cmd = st & 0xF0u;
    if (st >= 0xF0u || cmd == 0xE0u || cmd == 0xA0u || cmd == 0xD0u) return;   /* the bend, aftertouch: not an organ's */
    if (b3_smk) {
    if ((st & 15u) == 9u && (cmd == 0x90u || cmd == 0x80u) && d1 >= 36u && d1 <= 51u) {   /* a pad (Dinghy's: 0 .. 7 the top row) */
        uint32_t p = d1 >= 44u ? d1 - 44u : d1 - 36u + 8u, vel = cmd == 0x90u ? d2 & 0x7Fu : 0u;
        if (b3_padq_w - b3_padq_r < 32u) b3_padq[b3_padq_w++ % 32u] = (int32_t)(p << 8 | vel);
        return;
    }
    if ((st & 15u) == 0u && cmd == 0xB0u && d1 >= 70u && d1 <= 73u) {   /* a fader (the app takes it over bank by bank) */
        fm1_in.fader[d1 - 70u] = (int16_t)(d2 & 0x7Fu);
        return;
    }
    }
    if (b3_mq_w - b3_mq_r >= B3_MQ) { midi_in_overflow = 1; return; }
    b3_mq[b3_mq_w++ % B3_MQ] = st | d1 << 8 | d2 << 16;
}
static int midi_get(uint8_t *st, uint8_t *d1, uint8_t *d2)
{
    uint32_t m;
    if (b3_mq_r == b3_mq_w) return 0;
    m = b3_mq[b3_mq_r++ % B3_MQ];
    *st = (uint8_t)m;
    *d1 = (uint8_t)(m >> 8);
    *d2 = (uint8_t)(m >> 16);
    return 1;
}
static void midi_send(uint32_t st, uint32_t d1, uint32_t d2) { H->midi_send(st, d1, d2); }

/* the pads: an event is pad << 8 | velocity (0: let go); no colours here (the host lights a pad that is hit) */
static int32_t smk_pad_take(void)
{
    if (b3_padq_r == b3_padq_w) return -1;
    return b3_padq[b3_padq_r++ % 32u];
}
/* the pads' colours: B3's own (its drawbars' brown, white and cold blue, the bottom row as bright as the drawbar is out), kept here;
 * b3_module.c's pad_lights() sends them to a host that takes any colour (HB_PAD_RGB) after the dark / amber / teal that every host
 * takes, so an older host shows those and a newer one the colours */
#ifndef HB_PAD_RGB                              /* (a host before it: the same value, which it ignores) */
#define HB_PAD_RGB(r, g, b) (0x01000000u | ((uint32_t)((r) & 0xFFu) << 16) | ((uint32_t)((g) & 0xFFu) << 8) | (uint32_t)((b) & 0xFFu))
#endif
static uint32_t b3_pad_rgb[16];
static void padled_set(uint32_t p, uint8_t r, uint8_t g, uint8_t b) { if (p < 16u) b3_pad_rgb[p] = HB_PAD_RGB(r, g, b); }
static void padled_flush(void) {}

/* the wheels and the pedal (not here: fm1_in.wheel / .pedal stay 0, which the app reads as "none"; the mod wheel's CC 1
 * reaches the Leslie through organ_cc_ch, the pitch wheel goes out over MIDI by the host): dinghy.c names these */
typedef struct { int32_t c; } smk_pw_t;
#define SMK_PW_ST 2
static int32_t smk_pw_bend(smk_pw_t *w, int32_t p, uint32_t now_ms) { (void)w; (void)p; (void)now_ms; return 0; }

/* ---- the web editor's SysEx: a module hears channel messages only. dinghy.c's editor stays, silent */
static int sysex_get(const uint8_t **p, uint32_t *n) { (void)p; (void)n; return 0; }
static void sysex_done(void) {}
static int sysex_send(const uint8_t *p, uint32_t n) { (void)p; (void)n; return 0; }

/* ---- the second core: organ_split hands it the odd tonewheels (organ_core.h); render() only. An older host has none:
 * then the same thread runs both halves (organ_core.h's default) */
static uint8_t fm1_c1_on;
static int b3_c1_run(void (*fn)(uint32_t), uint32_t arg) { return fm1_c1_on ? H->c1_run(fn, arg) : 0; }
static int b3_c1_wait(void) { return H->c1_wait(); }
#define ORGAN_C1_RUN(fn, arg) b3_c1_run((fn), (arg))
#define ORGAN_C1_WAIT() b3_c1_wait()

/* ---- the screen: gfx.c's canvas onto the host's (blit: bytes as the panel takes them, as gfx.c makes them) */
static void lcd_sync(void) {}
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c) { H->fill((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, c); }
static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    H->blit((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, px);
}
#define CV_MAX (240u * 64u)                     /* (Dinghy's: the biggest text box drawn at once) */
#include "gfx.c"

/* ---- the settings: the host's settings record (240 B max) and, for the user's programs 112 .. 127, the module's own
 * 8 KiB bank (a save erases it: the sound stalls ~100 ms; the app saves when nothing sounds) */
static int settings_load(void *p, uint32_t n) { return n <= 240u ? H->load(p, n) : -1; }
static int settings_save(const void *p, uint32_t n)
{
    if (n > 240u) return -1;
    H->save(p, n);
    return 0;
}
/* the app's own data (B3's user programs, up to 1 KiB): the module's bank, the host's own flash area for it */
static int data_load(void *p, uint32_t n) { return n <= 1024u && HB_HOST_HAS(H, bank_load) && H->bank_load ? H->bank_load(p, n) : -1; }
static int data_save(const void *p, uint32_t n) { return n <= 1024u && HB_HOST_HAS(H, bank_save) && H->bank_save ? H->bank_save(p, n) : -1; }

static void platform_poll(void) {}              /* (the host polls USB, the keys, MIDI) */
