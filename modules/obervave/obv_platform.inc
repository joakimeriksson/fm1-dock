/* SPDX-License-Identifier: GPL-3.0-only */
/* What OberVave's platform.c (Dinghy's) gives its obervave.c, on the fm1-dock host: copied to
 * obervave/platform.c by take.py, where obervave.c includes it (.inc here: not a module source). The panel, the time and MIDI
 * (modules/lib/hb_fm1.h); the LEDs, lit and the glow (hb_host_t.led 1 / 2); the screen: OberVave's
 * own gfx.c (its canvas and font) onto the host's fill and blit; the storage on the host's: the
 * settings in the module's settings record (240 B), the user programs and the pattern slots in its
 * banks (bank_load_n / bank_save_n, a few KB each; the bank area is shared by every module, so a
 * slot that finds no free bank is not saved, and OberVave says so). The second core (3.8): the host's (c1_run,
 * c1_wait). MIDI clock out (3.7 CLK OUT): from render(), on the host's MIDI out. What a module cannot have:
 * OberVave 1.5's old patterns (blob_load: their conversion), the radio (4.0: OBV_RADIO 0, as OberVave's SMK-37 build; the host owns BLE), the battery
 * (the host does not read it: the header shows none), LIGHTS (no backlight in the host's LEDs; take.py hides the
 * knob), SYNC USB / TRS (one clock from the host: AUTO / INT, take.py), FM-1 Mirror and the backup page (the host's
 * BIG SCREEN and the page's Presets; take.py).
 *
 * One module for both boards (#127): init() reads the host's board into obv_smk, and OberVave's SMK-37 interface
 * (obv_smk.h, its #if BOARD_SMK37 a run-time test in take.py's output) runs on an SMK-37: the pads are the steps
 * (PADS NOTES: notes 36 .. 51 on channel 10 from the host, here pad events; lit by the host's three pad levels),
 * FADER BANK and < > (HB_F_XBTN, their LEDs HB_LED_XBTN), the faders (CC 70 .. 73 on channel 1) in two banks, the
 * keys' velocity, the SMK's printed button names in the hints. The host's own on an SMK-37: K1 MASTER, the outer keys
 * (notes on channel 1, from hb_key0's octave), the wheels (the bend; CC 1, the vibrato: obervave_module.c). Not here:
 * the panel check (KNOB BANK held), the pads' own colours. */
#include <stdint.h>
#define fm1_led_key hbf_led_key                 /* (hb_fm1.h's, lit only: this file's has the glow beside it) */
#include "hb_fm1.h"
#undef fm1_led_key

#ifndef APP_NAME
#define APP_NAME "OBERVAVE"
#endif
#ifndef APP_VER
#define APP_VER "4.0"
#endif
#define OBV_RADIO 0                             /* (4.0's Wi-Fi, Link, Bluetooth MIDI: not in a module, as on OberVave's SMK-37) */
#define FS 44100u
#define HALF_FRAMES 256u

/* the panel by name, as Dinghy's platform.c */
enum { BTN_OCT_DOWN = 0, BTN_OCT_UP = 1, BTN_FX = 2, BTN_SEL = 3, BTN_ENV = 4, BTN_LFO = 5, BTN_EDIT = 6,
       BTN_GLO = 7, BTN_HOME = 8, BTN_SAVE = 9, BTN_ARP = 10, BTN_SEQ = 11, BTN_PLAY = 12, BTN_REC = 13 };
enum { ENC_SELECT = 0, ENC_ALGORITHM = 1, ENC_KNOB1 = 2, ENC_KNOB2 = 3, ENC_KNOB3 = 4, ENC_KNOB4 = 5, ENC_PRESETS = 6 };
#define KEY_LED(k) (14u + (k))
/* the SMK-37's own buttons (HB_F_XBTN), by the host's ids (fm1_in.buttons, the edges: hb_fm1.h takes them up to
 * HB_BTN_RIGHT); their LEDs through obv_xled, not fm1_led_key (whose ids 14 .. are the FM-1's key LEDs) */
enum { BTN_KNOB_BANK = HB_BTN_KNOB_BANK, BTN_FADER_BANK = HB_BTN_FADER_BANK, BTN_LEFT = HB_BTN_LEFT, BTN_RIGHT = HB_BTN_RIGHT };
static uint8_t obv_smk;                         /* 1: running on an SMK-37 (init(), from the host's board); 0: an FM-1 */
#define FM1_NKEY 37u                            /* (the SMK-37's keybed; its key 5 = F3, the FM-1's key 0) */
#define SMK_KEY_F3 5u
static uint8_t obv_kvel[27];                    /* the velocity of each key's last press (ui() HB_EV_KEY_DOWN's arg), 0: none */
static uint8_t obv_fader[4];                    /* the SMK-37's faders as the host last sent them (CC 70 .. 73), 0 .. 127 */

void *memcpy(void *d, const void *s, unsigned n);   /* (modules/lib/hb_lib.c) */
void *memset(void *d, int c, unsigned n);
static int memcmp(const void *a, const void *b, unsigned n)
{
    const uint8_t *p = a, *q = b;
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p < *q ? -1 : 1;
    return 0;
}

/* the main loop's few moments with the audio interrupt's state (the CPU's own flag, no register) */
static void fm1_irq_off(void) { __asm__ volatile("cli" ::: "memory"); }
static void fm1_irq_on(void) { __asm__ volatile("csync\n\tsti" ::: "memory"); }

/* ---- the LEDs: lit, and the glow under it */
static uint64_t obv_lit, obv_glow, obv_sent_lit, obv_sent_glow;
static void obv_led(uint32_t id)
{
    uint64_t b = (uint64_t)1 << id;
    uint32_t v = (obv_lit & b) ? 1u : (obv_glow & b) ? 2u : 0u, was = (obv_sent_lit & b) ? 1u : (obv_sent_glow & b) ? 2u : 0u;
    if (v != was) {
        H->led(id, v);
        obv_sent_lit = (obv_sent_lit & ~b) | (v == 1u ? b : 0);
        obv_sent_glow = (obv_sent_glow & ~b) | (v == 2u ? b : 0);
    }
}
static void fm1_led_key(uint32_t id, int on)
{
    if (id >= 41u || (obv_smk && id >= 14u)) return;   /* (the SMK-37's keys have no LEDs) */
    obv_lit = on ? obv_lit | (uint64_t)1 << id : obv_lit & ~((uint64_t)1 << id);
    obv_led(id);
}
static void fm1_led_key_glow(uint32_t id, int on)
{
    if (id >= 41u || (obv_smk && id >= 14u)) return;
    obv_glow = on ? obv_glow | (uint64_t)1 << id : obv_glow & ~((uint64_t)1 << id);
    obv_led(id);
}
/* the SMK-37's FADER BANK, < > (KNOB BANK: none here) */
static uint8_t obv_xlit, obv_xsent;
static void obv_xled(uint32_t id, int on)
{
    uint8_t b = (uint8_t)(1u << (id - HB_BTN_KNOB_BANK));
    obv_xlit = on ? obv_xlit | b : obv_xlit & (uint8_t)~b;
    if ((obv_xlit ^ obv_xsent) & b) {
        H->led(HB_LED_XBTN(id), on ? 1u : 0u);
        obv_xsent ^= b;
    }
}
/* ---- the SMK-37's pads (obv_smk.h): their events from midi() (pad << 8 | velocity, 0: let go; pads 0 .. 7 the top row),
 * their colours as the host can show them (HB_LED_PAD: 0 the pad's idle, 1 amber, 2 teal): OberVave's bright ones (the
 * playhead, the held step, a pad playing live) amber, a set step teal, an empty one (and its faint beat glow) idle */
static uint16_t obv_padq[16];
static uint32_t obv_padq_r, obv_padq_w;
static void obv_pad_put(uint32_t p, uint32_t vel)
{
    if (obv_padq_w - obv_padq_r < 16u) obv_padq[obv_padq_w++ % 16u] = (uint16_t)(p << 8 | vel);
}
static int32_t smk_pad_take(void)
{
    if (obv_padq_r == obv_padq_w) return -1;
    return obv_padq[obv_padq_r++ % 16u];
}
static int32_t smk_extkey_take(void) { return -1; }   /* (the outer keys: the host's notes, on channel 1) */
static uint8_t obv_pad_want[16], obv_pad_sent[16];
static void padled_set(uint32_t p, uint8_t r, uint8_t g, uint8_t b)
{
    uint32_t m = r > g ? r : g;
    m = m > b ? m : b;
    if (p < 16u) obv_pad_want[p] = (uint8_t)(m >= 72u ? 1u : m >= 20u ? 2u : 0u);
}
static void padled_flush(void)
{
#ifdef HB_LED_PAD
    uint32_t p;
    for (p = 0; p < 16u; p++)
        if (obv_pad_want[p] != obv_pad_sent[p]) {
            obv_pad_sent[p] = obv_pad_want[p];
            H->led(HB_LED_PAD(p), obv_pad_want[p]);
        }
#endif
}
static void obv_leds_resend(void)               /* (back from the host's module list: every LED again) */
{
    uint32_t id;
    obv_sent_lit = ~obv_lit;
    obv_sent_glow = 0;
    for (id = 0; id < 41u; id++)
        obv_led(id);
    if (obv_smk) {
        obv_xsent = (uint8_t)~obv_xlit;
        obv_xled(BTN_FADER_BANK, obv_xlit >> 1 & 1u);
        obv_xled(BTN_LEFT, obv_xlit >> 2 & 1u);
        obv_xled(BTN_RIGHT, obv_xlit >> 3 & 1u);
        for (id = 0; id < 16u; id++) obv_pad_sent[id] = (uint8_t)~obv_pad_want[id];
        padled_flush();
    }
}

/* ---- MIDI out: the main loop's, and the clock's from render() (3.7 CLK OUT), which waits while the main loop writes */
static volatile uint8_t midi_send_busy;
static void obv_midi_send(uint32_t st, uint32_t d1, uint32_t d2)
{
    midi_send_busy = 1;
    H->midi_send(st, d1, d2);
    midi_send_busy = 0;
}
static void midi_out_event(uint32_t pkt) { H->midi_send(pkt >> 8 & 0xFFu, pkt >> 16 & 0xFFu, pkt >> 24 & 0xFFu); }
#define midi_send obv_midi_send                 /* (not hb_fm1.h's: this one says when it writes) */

/* ---- what OberVave reads of the hardware itself: the battery (the host does not read it: none), MASTER (VIBE LINK
 * sends it on: the host's MASTER gain back as the pot's 0..1023), LIGHTS' backlight (the host's LEDs have none) */
enum { FM1_ADC_BATT, FM1_ADC_MASTER };
static int32_t fm1_adc_read(uint32_t ch)
{
    uint32_t g;
    if (ch != FM1_ADC_MASTER) return -1;
    g = H->master();
    return (int32_t)(g >= 4096u ? 1023u : g * 1023u / 4096u);
}
#define FM1_NCOL 1u
static uint8_t fm1_led_bg[FM1_NCOL];            /* (setup_apply writes them; nothing reads them) */
static uint32_t fm1_led_bg_ns;

/* ---- the second core (3.8): the host's, lent to render() one job at a time (hb_host_t c1_run / c1_wait). A half it
 * does not take (core 1 screened in the first ~0.75 s, or held) runs on one core (take.py: c1_half_start). OberVave's
 * C1_LOST holds it for good, as here: cpu1_state FAILED, one core until the module starts again */
#define FELUCCA_CPU1 1
enum { CPU1_OFF, CPU1_NOSTART, CPU1_FAILED, CPU1_OK };
static uint8_t cpu1_state;                      /* (init: CPU1_OK on a host that has c1_run) */
static int fm1_cpu1_run(void (*fn)(uint32_t), uint32_t a) { return H->c1_run(fn, a); }
static int fm1_cpu1_wait(void) { return H->c1_wait(); }
static void fm1_cpu1_hold(void) {}              /* (the host holds it: a late job, c1_wait -1) */
static inline uint32_t fm1_cpu1_ld(const volatile uint32_t *x) { __asm__ volatile("csync" ::: "memory"); return *x; }
static inline void fm1_cpu1_st(volatile uint32_t *x, uint32_t v) { *x = v; __asm__ volatile("csync" ::: "memory"); }

/* ---- the screen: gfx.c's canvas onto the host's (blit: bytes as the panel takes them, as gfx.c makes them) */
static void lcd_sync(void) {}
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c) { H->fill((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, c); }
static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    H->blit((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, px);
}
#define CV_MAX (240u * 112u)                   /* (OberVave's tallest strip: 112 rows; Dinghy's 120) */
#include "gfx.c"

/* ---- the storage */
#define SETTINGS_MAX (4096u - 12u)              /* (Dinghy's: a sector; OberVave sizes its program sectors by it) */
/* the settings: the host's settings record (240 B), or the module's first bank if they outgrow it */
static int settings_load(void *p, uint32_t n) { return n <= 240u ? H->load(p, n) : H->bank_load(p, n); }
static int settings_save(const void *p, uint32_t n)
{
    if (n > 240u) return H->bank_save(p, n);
    H->save(p, n);
    return 0;
}
#define NBLOB 8u
static int blob_load(uint32_t i, void *p, uint32_t n) { (void)i; (void)p; (void)n; return -1; }   /* (1.5's patterns) */
static int blob_save(uint32_t i, const void *p, uint32_t n) { (void)i; (void)p; (void)n; return -1; }

/* a piece of n bytes in banks from idx on (HB_BANK_MAX each); the host's banks need an ABI-2 host
 * that has them (hb_host_t.size) */
static int obv_banks(void) { return H->size >= (uint32_t)((const char *)&H->bank_free - (const char *)H) + sizeof H->bank_free; }
static int obv_put(uint32_t idx, const void *p, uint32_t n)
{
    const uint8_t *b = p;
    if (!obv_banks()) return -1;
    while (n) {
        uint32_t k = n < HB_BANK_MAX ? n : HB_BANK_MAX;
        if (H->bank_save_n(idx++, b, k)) return -1;
        b += k; n -= k;
    }
    return 0;
}
static int obv_get(uint32_t idx, void *p, uint32_t n)
{
    uint8_t *b = p;
    if (!obv_banks()) return -1;
    while (n) {
        uint32_t k = n < HB_BANK_MAX ? n : HB_BANK_MAX;
        if (H->bank_load_n(idx++, b, k) != (int)k) return -1;
        b += k; n -= k;
    }
    return 0;
}
#define OBV_BANKS(n) (((n) + HB_BANK_MAX - 1u) / HB_BANK_MAX)
/* the user programs: bank 1, 2; the pattern slots after them, 4 banks each (a: the pattern, b: its sounds) */
#define NPSECT 2u
static int psect_load(uint32_t i, void *p, uint32_t n) { return i < NPSECT && n <= HB_BANK_MAX ? obv_get(1u + i, p, n) : -1; }
static int psect_save(uint32_t i, const void *p, uint32_t n) { return i < NPSECT && n <= HB_BANK_MAX ? obv_put(1u + i, p, n) : -1; }
#define SLOT_MAX (4u * HB_BANK_MAX)
static int slot_load(uint32_t i, void *a, uint32_t na, void *b, uint32_t nb)
{
    uint32_t at = 3u + 4u * i;
    if (OBV_BANKS(na) + OBV_BANKS(nb) > 4u) return -1;
    return obv_get(at, a, na) || obv_get(at + OBV_BANKS(na), b, nb) ? -1 : 0;
}
static int slot_save(uint32_t i, const void *a, uint32_t na, const void *b, uint32_t nb)
{
    uint32_t at = 3u + 4u * i;
    if (OBV_BANKS(na) + OBV_BANKS(nb) > 4u) return -1;
    return obv_put(at + OBV_BANKS(na), b, nb) || obv_put(at, a, na) ? -1 : 0;   /* (the pattern last: it marks the slot) */
}

static void platform_poll(void) {}              /* (the host polls USB, the keys, MIDI) */
