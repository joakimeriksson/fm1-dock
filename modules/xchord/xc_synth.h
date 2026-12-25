/* SPDX-License-Identifier: GPL-3.0-only */
/* FM1-xchord's preview sound (0.4): a small integer synth that plays what xchord sends, on the FM-1's own output
 * (MIDI out is unchanged). Platform-free: the standalone firmware's audio ISR and the dock module's render()
 * call xc_syn_render; the app posts the MIDI it sends (xc_syn_post) from the main loop through a lock-free ring
 * (one writer, one reader), so nothing the ISR reads is changed under it.
 *
 *   EPIANO   a two-operator FM tine (1:1), its brightness decaying faster than its level
 *   DUBSTAB  two detuned saws through a resonant low-pass whose cutoff falls fast, a short decay, an echo
 *   PAD      two detuned saws, two gentle one-pole low-passes, a slow attack and release
 *
 * 8 voices (the oldest stolen), 44.1 kHz, Q15 out (L = R), no tables beyond 12 phase increments. */
#ifndef XC_SYNTH_H
#define XC_SYNTH_H
#include <stdint.h>

#define XC_SYN_VOICES 8
#define XC_SYN_QN 128u                 /* events waiting (a power of two) */
#define XC_SYN_ECHO 11025u             /* DUBSTAB's echo: 250 ms */

typedef struct {
    uint32_t ph0, ph1, inc0, inc1;
    uint32_t env;                      /* the level, Q24 */
    uint32_t fenv;                     /* EPIANO: the FM index, DUBSTAB: the cutoff, Q24 */
    int32_t a, b;                      /* the filters' states */
    int32_t vg;                        /* the voice's gain from its velocity, Q15 */
    uint32_t age;
    uint8_t note, gate, stage;         /* stage 0 idle, 1 attack, 2 decay / sustain, 3 release */
} xc_svoice_t;

typedef struct {
    volatile uint32_t qw, qr;
    uint32_t q[XC_SYN_QN];
    uint32_t sound;                    /* the render's: XC_SND_* (xchord.h) */
    uint32_t age, epos;
    int32_t elp;
    xc_svoice_t v[XC_SYN_VOICES];
    int16_t echo[XC_SYN_ECHO];
} xc_synth_t;

void xc_syn_init(xc_synth_t *s);
void xc_syn_post(xc_synth_t *s, uint32_t st, uint32_t d1, uint32_t d2);   /* main loop: a MIDI message sent */
void xc_syn_sound(xc_synth_t *s, uint32_t sound);  /* main loop: the patch (every voice off) */
void xc_syn_render(xc_synth_t *s, int32_t *out, uint32_t n);   /* ISR: adds n stereo frames, Q15 */
uint32_t xc_syn_active(const xc_synth_t *s);       /* voices sounding (the tests) */

#endif
