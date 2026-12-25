/* SPDX-License-Identifier: GPL-3.0-only */
/* Bark EP platform shim for fm1-dock (HB_MODULE=1).
 * Included by firmware/src/platform.c in place of the standalone hardware HAL. */
#pragma once
#include <stdint.h>
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
void *memmove(void *dst, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
#include "hb_fm1.h"

#ifndef APP_NAME
#define APP_NAME "BARK EP"
#endif
#ifndef APP_VER
#define APP_VER "dock"
#endif
#define FS 44100u
#ifndef HALF_FRAMES
#define HALF_FRAMES 256u
#endif
#ifndef FM1_NBTN
#define FM1_NBTN 14u
#endif
#ifndef RING_PUBLISH
#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#endif

static volatile uint8_t uart_midi_on = 1;
static volatile uint8_t usb_pre_master;
static volatile int32_t usb_in_q12 = 4096;
static uint8_t fm1_led_duty[2] = {16u, 16u};
static void fm1_led_group_ids(uint32_t id0, uint32_t id1) { (void)id0; (void)id1; }
static void fm1_led_build(void) {}
static int usb_link(void) { return 1; }
static int usb_rec(void) { return 0; }

/* LED glow layer: ui_leds() sets bright first, then glow; do not overwrite a lit key LED with dim glow. */
static uint32_t dock_led_lit;
static void dock_led_key(uint32_t id, int on)
{
    if (id >= 14u && id < 41u) {
        if (on) dock_led_lit |= 1u << (id - 14u);
        else dock_led_lit &= ~(1u << (id - 14u));
    }
    fm1_led_key(id, on);
}
#define fm1_led_key dock_led_key
static void fm1_led_key_glow(uint32_t id, int on)
{
    if (on && id >= 14u && id < 41u && !(dock_led_lit >> (id - 14u) & 1u))
        H->led(id, 2u);
}

/* Host-provided key velocity (0 = fall back to set.key_vel). */
static uint8_t dock_key_vel[27];
static uint32_t dock_key_vel_get(uint32_t k);

/* Screen: 240 x 240 RGB565 via fm1-dock host (H->fill host-endian, H->blit big-endian). */
static void lcd_sync(void) {}
static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c)
{
    H->fill((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, c);
}
static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    H->blit((int32_t)x, (int32_t)y, (int32_t)w, (int32_t)h, px);
}
#define CV_MAX (240u * 62u)
#include "gfx.c"

/* Storage: bank 0 holds settings_t (256 B) + user presets (ST_TAIL_N = 1536 B);
 * bank 1 (via bank_load_n / bank_save_n when available) holds the sequencer pattern (SQ_A).
 * Main-loop-only scratch reuses cv_px (29,760 B, never live across ui_draw() calls) to save RAM. */
static uint8_t flash_ok = 1;
static uint8_t *st_tail;
typedef uint8_t dock_st_rec_t[2048];
#define st_rec (*(dock_st_rec_t *)(void *)cv_px)
static uint32_t set_at, set_seq;
static const void *dock_sq_ev_p;
static uint32_t dock_sq_ev_n;

FR_COLD static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu, k;
    while (n--) { c ^= *p++; for (k = 0; k < 8u; k++) c = c & 1u ? (c >> 1) ^ 0xEDB88320u : c >> 1; }
    return ~c;
}
FR_COLD static uint32_t st_id(uint32_t crc, uint32_t seq)
{
    uint32_t v = crc ^ (seq * 0x9E3779B1u);
    return v ? v : 1u;
}
FR_COLD static uint32_t settings_old_id(void) { return 0; }
FR_COLD static int settings_load_old(void *p, uint32_t n) { (void)p; (void)n; return -1; }

FR_COLD static int settings_load(void *p, uint32_t n)
{
    if (n != 256u || n + ST_TAIL_N > sizeof st_rec) return -1;
    if (H->bank_load(st_rec, n + ST_TAIL_N) != 0) return -1;
    memcpy(p, st_rec, n);
    if (st_tail) memcpy(st_tail, st_rec + n, ST_TAIL_N);
    return 0;
}
FR_COLD static int settings_save(const void *p, uint32_t n)
{
    if (n != 256u || n + ST_TAIL_N > sizeof st_rec) return -1;
    memcpy(st_rec, p, n);
    if (st_tail) memcpy(st_rec + n, st_tail, ST_TAIL_N);
    return H->bank_save(st_rec, n + ST_TAIL_N);
}
FR_COLD static int settings_save_start(const void *p, uint32_t n) { return settings_save(p, n); }
FR_COLD static int settings_save_poll(void) { return 0; }
FR_COLD static int settings_check(void) { return 0; }

FR_COLD static int st_read(uint32_t at, void *dst, uint32_t n)
{
    uint8_t *buf = (uint8_t *)(void *)cv_px;
    if (at >= SQ_A && at + n <= SQ_A + 3616u) {
        if (at == SQ_A) {
            if (!HB_HOST_HAS(H, bank_load_n) ||
                H->bank_load_n(1u, buf, 3616u) < 16)
                memset(buf, 0xFF, 3616u);
        }
        memcpy(dst, buf + (at - SQ_A), n);
        return 0;
    }
    return -1;
}
FR_COLD static int fl_op_start(uint32_t at, const uint8_t *p, uint32_t n)
{
    uint32_t off;
    if (at >= SQ_A && at < SQ_A + 4096u) off = at - SQ_A;
    else if (at >= SQ_B && at < SQ_B + 4096u) off = at - SQ_B;
    else return -1;
    if (!p) {
        dock_sq_ev_p = 0;
        dock_sq_ev_n = 0;
        return 0;
    }
    if (off >= 16u) {
        /* seq.c writes sq_ev in 256-byte chunks starting at off == 16; remember base and total length. */
        if (off == 16u) { dock_sq_ev_p = p; dock_sq_ev_n = n; }
        else if (dock_sq_ev_p && off == 16u + dock_sq_ev_n) dock_sq_ev_n += n;
        return 0;
    }
    if (off == 0 && n == 16u && HB_HOST_HAS(H, bank_save_n)) {
        uint8_t *buf = (uint8_t *)(void *)cv_px;
        uint32_t tot = 16u + dock_sq_ev_n;
        if (tot > 3616u) return -1;
        memcpy(buf, p, 16u);
        if (dock_sq_ev_n && dock_sq_ev_p) memcpy(buf + 16u, dock_sq_ev_p, dock_sq_ev_n);
        return H->bank_save_n(1u, buf, tot);
    }
    return 0;
}
FR_COLD static int fl_op_poll(void) { return 0; }

static void platform_poll(void) {}
