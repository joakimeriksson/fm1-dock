/* SPDX-License-Identifier: GPL-3.0-only */
/* FM1-xchord app: the FM-1's panel and screen around the core (xchord.h). Platform-free too: the
 * standalone firmware and the fm1-dock module give it an xc_plat_t (drawing, LEDs, MIDI out, save)
 * and feed it the panel's events. Panel ids are fm1-dock's (hb_module.h): the standalone maps its
 * own to these. */
#ifndef XC_APP_H
#define XC_APP_H
#include "xchord.h"
#include "xc_synth.h"

#ifndef XC_APP_VER
#define XC_APP_VER "0.4.3"
#endif

enum { XB_OCT_DOWN, XB_OCT_UP, XB_FX, XB_SEL, XB_ENV, XB_LFO, XB_EDIT, XB_GLO, XB_HOME, XB_SAVE, XB_ARP,
       XB_SEQ, XB_PLAY, XB_REC, XB_N };
enum { XK_SELECT, XK_ALGORITHM, XK_K1, XK_K2, XK_K3, XK_K4, XK_PRESETS, XK_N };
/* pages: PERFORMANCE (HOME; K1..K4 send CCs), EDIT (SEL; a key and its chord), CC EDIT (ENV; the CC numbers),
 * SETUP / VELOCITY / SOUND + SYNC / BLUETOOTH (FX, 0.4; SEQ before), SEQUENCER (SEQ, 0.4) */
enum { XP_PERF, XP_EDIT, XP_CC, XP_SETUP, XP_VELO, XP_SOUND, XP_BT, XP_SEQ, XP_SEQSET, XP_N };
/* (XP_SEQSET, 0.4.2: the sequencer's setup on FX after SOUND: K1 AUDITION on / off) */
#define XC_HOME_TAP_MS 1000u           /* HOME let go sooner: a tap (longer: the dock's module list is coming) */
/* the lights' levels (xc_plat_t.leds): off, the glow (a dim landmark), the in-scale keys' level (x.s.light,
 * 1..XC_LIGHT_MAX: the platform's own brightness steps, 1 the glow's, brighter up), lit */
enum { XL_OFF, XL_GLOW, XL_SCALE, XL_LIT };

#define XC_RGB(r, g, b) ((uint16_t)((((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | ((b) >> 3)))
#define XC_CV_H 96                     /* the tallest canvas band (fm1-dock's canvas is 240 x 96) */

typedef struct {
    /* a canvas band: drawn off screen, then put on it at (x, y); fonts: big 0 (~16 px), 1 (~32 px) */
    void (*cv_begin)(int32_t w, int32_t h, uint16_t bg);
    void (*cv_rect)(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c);
    void (*cv_text)(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t c);
    int32_t (*text_w)(uint32_t big, const char *s);
    void (*cv_blit)(int32_t x, int32_t y);
    /* lights: keys[k] and buttons[XB_*] XL_* (XL_SCALE at level `light`, x.s.light); called when they change */
    void (*leds)(const uint8_t *keys, const uint8_t *buttons, uint32_t light);
    void (*midi)(uint32_t st, uint32_t d1, uint32_t d2);
    int (*save)(const void *p, uint32_t n);         /* the settings (x.s, autosaved); 0: saved */
    /* the preset slots and the sequence played, packed (xc_store_pack, XC_STORE_SIZE bytes): SAVE, and the
     * autosave when the sequence changed; 0: saved (0: none kept) */
    int (*save_presets)(const void *p, uint32_t n);
    /* Bluetooth (the standalone firmware; 0 in the dock, whose BLE is the host's) */
    void (*bt_mode)(uint32_t mode);                 /* 0 off, 1 peripheral, 2 central */
    const char *(*bt_state)(void);
    const char *name;                               /* "XCHORD 0.1" */
    /* 0.4.1: the platform's timer ISR calls xc_app_isr every ms (the sequencer and the strum on time; the main
     * loop's xc_app_tick then leaves them alone), and xc_app_isr_clock with the MIDI clock */
    uint8_t isr_poll;
    /* 0.4.1: xc_app_draw puts one band (or a piece of one) on the screen a call, so the main loop between them
     * (the dock's: MIDI in, the sequencer in xc_app_tick) waits for no long redraw */
    uint8_t draw_slices;
} xc_plat_t;

typedef struct {
    xc_t x;
    const xc_plat_t *p;
    uint32_t now;
    uint8_t page;
    uint8_t ccedit;                    /* CC EDIT: the bank being edited (0 A, 1 B) */
    uint32_t home_ms;                  /* HOME pressed at (a tap acts on the release) */
    uint32_t dirty;                    /* bands to draw: bit 0 top, 1 chord, 2 keyboard, 3 bottom */
    uint32_t drawing;                  /* draw_slices: the frame's bands (and pieces) still to draw */
    volatile uint8_t busy;             /* a main loop call is changing the voices (xc_app_isr waits) */
    uint32_t drawn_ms;
    uint32_t seen_changed, change_ms, saved_changed;
    uint32_t seen_seq, saved_seq;      /* x.seq_changed seen / saved */
    uint32_t seen_sounding;
    uint8_t seen_armed;
    int8_t seen_last;
    int8_t seen_pos;
    uint8_t seen_run;
    char toast[40];
    uint8_t toast_big;                 /* the toast in the big font, in the chord's place ("CH 5") */
    uint32_t toast_ms;
    uint8_t led_k[XC_NKEYS], led_b[XB_N], led_valid, led_light;
    xc_preset_t pre[XC_NPRESETS];      /* the preset slots (SELECT recalls, SAVE stores the current one) */
    uint8_t pre_dirty;                 /* slots to be saved (0.1's settings moved into slot 1; 0.3's slots) */
    uint8_t seen_same;
    /* SEQUENCER: the step keys held (bit s; a tap toggles, a turn or a modifier edits), those edited while held,
     * the black keys taken as modifiers (their release swallowed) */
    uint32_t steps_held, steps_edited, mod_keys;
    int8_t step_first;                 /* 0.4.2: the first step held (the one named, its span lit), -1 none */
    int8_t seq_param;                  /* the value shown big while held: -1 / 0 the chord, 1 length, 2 vel, 3 CC */
    int8_t end_key;                    /* the end step last pressed (a double tap: INF), -1 none */
    uint32_t step_ms, end_ms;          /* when the held steps / that end step were pressed */
    uint8_t store[XC_STORE_SIZE];      /* the packed slots, for save_presets */
    xc_synth_t syn;                    /* the preview sound (x.s.sound) */
} xc_app_t;

/* saved: the settings (xc_load); pre / pre_n: the slots as save_presets wrote them (XC_STORE_SIZE; 0.2 .. 0.3's
 * xc_preset_t[16] of XC_PRESET_V3 bytes each also taken), 0: none */
void xc_app_init(xc_app_t *a, const xc_plat_t *p, const void *saved, uint32_t saved_n, const void *pre,
                 uint32_t pre_n, uint32_t now);
void xc_app_key(xc_app_t *a, uint32_t k, int down, uint32_t vel);
void xc_app_button(xc_app_t *a, uint32_t b, int down);
void xc_app_enc(xc_app_t *a, uint32_t e, int32_t clicks);
void xc_app_midi_in(xc_app_t *a, uint32_t st, uint32_t d1, uint32_t d2);   /* MIDI in: the clock (EXT sync) */
void xc_app_tick(xc_app_t *a, uint32_t now);       /* strum, the sequencer, autosave, LEDs (often) */
void xc_app_isr(xc_app_t *a, uint32_t now);        /* isr_poll: the timer ISR, every ms: the sequencer, the strum */
int xc_app_isr_clock(xc_app_t *a, uint32_t st, uint32_t now);   /* isr_poll: a MIDI real-time byte; 0: busy, try
                                                                 * again later (keep it queued) */
void xc_app_draw(xc_app_t *a, int full);           /* what changed (full: all of it) */
extern char xc_app_big[40];                        /* the big text drawn last ("LENGTH: 8"; the tests) */
void xc_app_release(xc_app_t *a);                  /* switched away / an update: every note off, sequencer stopped */
/* the audio interrupt: the preview sound added into n stereo frames (Q15; nothing when SOUND is OFF) */
static inline void xc_app_audio(xc_app_t *a, int32_t *out, uint32_t n) { xc_syn_render(&a->syn, out, n); }

#endif
