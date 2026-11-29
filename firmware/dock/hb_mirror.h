/* SPDX-License-Identifier: GPL-3.0-only */
/* BIG SCREEN's interface (hb_module.h "BIG SCREEN"): the add-on's descriptor, and what the host gives it.
 *
 * The host has no copy of the screen (240 x 240 RGB565 would be 112.5 KiB): what a viewer sees is what was drawn
 * since it said hello. So the add-on encodes each rectangle as it is drawn (px, fill: lcd.c, the main loop, the
 * pixels still in RAM) and sends it at once; a viewer that asks for all of the screen gets the host to draw all of
 * it again (host->redraw: the page or picker, the module's draw(1)). */
#ifndef HB_MIRROR_H
#define HB_MIRROR_H
#include <stdint.h>

#define HB_MI_MAGIC 0x524D4248u                 /* "HBMR" */
#define HB_MI_ABI   1u

enum { MI_S_IDLE = 0, MI_S_V2 = 2 };            /* state(): nobody looks, a version 2 viewer does */

typedef struct {
    int  (*send)(const uint8_t *p, uint32_t n); /* one whole SysEx (F0 .. F7) to USB; waits for room (up to 0.5 s);
                                                 * < 0: not sent (unplugged, nobody reads) */
    void (*redraw)(void);                       /* draw all of the screen again, soon (the main loop) */
    uint32_t (*ms)(void);                       /* ms since power-on */
} hb_mirror_host_t;

typedef struct {
    uint32_t magic, abi;                        /* HB_MI_MAGIC, HB_MI_ABI */
    void (*init)(const hb_mirror_host_t *h);
    /* a SysEx from USB, the bytes between F0 and F7 (p[0] = 0x7D); 1: it was the add-on's. It may come from
     * anywhere the host reads USB: only notes what it says, sends nothing */
    int  (*sysex)(const uint8_t *p, uint32_t n);
    /* drawn: w x h pixels, row by row, stored byte-swapped as the panel takes them; fill: one colour (as a number) */
    void (*px)(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px);
    void (*fill)(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t c);
    void (*poll)(void);                         /* the main loop, after the screen is drawn: answers, the frame's end */
    uint32_t (*state)(void);                    /* MI_S_* */
    uint32_t (*sent)(void);                     /* bytes sent since power-on (a test's, the ABOUT's) */
} hb_mirror_t;
#ifdef __APPLE__                                /* (tests/mirror_test.c, on a Mac: no such section there) */
#define HB_MIRROR const hb_mirror_t hb_module __attribute__((used))
#else
#define HB_MIRROR const hb_mirror_t hb_module __attribute__((section(".hb_desc"), used))
#endif

#endif
