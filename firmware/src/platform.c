/* SPDX-License-Identifier: GPL-3.0-only */
/* Dinghy's platform: everything an FM-1 firmware needs before it can be fun, taken unchanged from
 * SLOOP / Felucca / sloopDX and wired up here. You should not need to touch this file.
 *
 *   boot + boot guard   a firmware that crashes at boot falls back to the USB rescue, then to the ROM
 *   USB rescue          OCT- held at power-on: no audio, only the updater (the web installer still works)
 *   updater             the M-UPGRADE SysEx path: the web installer / the hub can always reach the FM-1
 *   USB-MIDI            in and out (midi_get, midi_send)
 *   USB audio           the output as a class-compliant 16-bit stereo input, 44.1 or 48 kHz
 *   keys, knobs, LEDs   fm1_in.notes / buttons, fm1_input_edges, fm1_enc_take, fm1_led_key (hal/fm1_input.h)
 *   screen              240 x 240, lcd_fill, draw_text_box with FONT_S (16 px) / FONT_L (32 px) (gfx.c)
 *   settings            one 4 KiB flash sector with a CRC (settings_load / settings_save)
 *   crash screen        the PC of a fault, then a reboot
 *   the second core     started at power-on, proved, then lent to the app (cpu1.c: cpu1_run / cpu1_wait)
 *
 * The app (dinghy.c) includes this file first and supplies:
 *   static void app_audio(int32_t *out, uint32_t n)   audio ISR: n stereo frames, L R L R, Q15 (+-32767), out is zero
 *   static void app_main(void)                        never returns; calls platform_poll() often (every few ms)
 * and may define, before the include:
 *   APP_FAULT_HOOK  a function called with the fault (fm1_crash_t) before the crash screen
 *   APP_EARLY_INIT  a function called once before the timer and USB start
 *   APP_SYSEX       int f(const uint8_t *p, uint32_t n): a USB SysEx frame (the 7-bit bytes between F0 and F7)
 *                   before the updater sees it; 1: the app's (taken), 0: not
 *   CV_MAX          the canvas size in pixels (default 240 x 64)
 */
/* the panel by name: buttons (fm1_in.buttons, fm1_input_edges, fm1_led_key: bit / id), the encoders
 * (fm1_enc_take); the 27 note keys are fm1_in.notes bit 0 (F3) .. 26 (G5), LED id 14 + key */
enum { BTN_OCT_DOWN = 0, BTN_OCT_UP = 1, BTN_FX = 2, BTN_SEL = 3, BTN_ENV = 4, BTN_LFO = 5, BTN_EDIT = 6,
       BTN_GLO = 7, BTN_HOME = 8, BTN_SAVE = 9, BTN_ARP = 10, BTN_SEQ = 11, BTN_PLAY = 12, BTN_REC = 13 };
enum { ENC_SELECT = 0, ENC_ALGORITHM = 1, ENC_KNOB1 = 2, ENC_KNOB2 = 3, ENC_KNOB3 = 4, ENC_KNOB4 = 5, ENC_PRESETS = 6 };
#define KEY_LED(k) (14u + (k))

#ifdef DINGHY_HOST
#include "../../tests/host.c"                  /* on a computer: a fake FM-1 (tests/host.c) */
#else
#include <stdint.h>
#include "fm1_time.h"
static void clock_before_reset(void);          /* (the stock clock back before a reset: fm1_sys.h, fm1_clock.h) */
#define FM1_BEFORE_RESET() clock_before_reset()
#include "fm1_sys.h"
#include "fm1_power.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
#if BOARD_SMK37
#include "smk_input.h"                          /* the SMK-37's panel, as an FM-1 with extras (fm1_adc.h's too) */
#else
#include "fm1_input.h"
#endif
#include "fm1_timer.h"
#include "fm1_lcd_hw.h"
#include "fm1_audio.h"
#if !BOARD_SMK37
#include "fm1_adc.h"
#endif
#include "bootguard.h"

#ifndef APP_NAME
#define APP_NAME "DINGHY"
#endif
#ifndef FELUCCA_ID
#define FELUCCA_ID "FM-1_990"                   /* package identity: 99N = Dinghy build N (tools/build.py) */
#endif
#ifndef APP_VER
#define APP_VER "0.0"
#endif

bootguard_t bootguard __attribute__((section(".noinit")));
static volatile uint32_t fm1_ms;                /* milliseconds since power-on (TIMER5) */

#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#include "cpu1.c"
#include "libc.c"
#include "lcd.c"
#ifndef CV_MAX
#define CV_MAX (240u * 64u)                     /* the biggest text box drawn at once */
#endif
#include "gfx.c"

#define FS 44100u                               /* the sample rate */
#define HALF_FRAMES 256u                        /* I2S half buffer: 5.8 ms (as sloopDX: the USB audio band is set for it) */
#define HALF_WORDS (HALF_FRAMES * 2u)
#define FELUCCA_OTA 1
#define FELUCCA_CDC 0
#define FELUCCA_UAC 1
#define FELUCCA_UART 0
#include "usb.c"

/* ---- flash: read anywhere; erase / program only the update's staging area and the settings sector */
#ifndef SETTINGS_AT
#define SETTINGS_AT 0x000FC000u                 /* one 4 KiB sector of Felucca's globals area */
#endif
#ifndef APP_FL_LO                               /* the app's own flash area, if it has one */
#define APP_FL_LO 0u
#define APP_FL_HI 0u
#endif
#ifndef APP_FL_KEEP_LO                          /* inside that area, what the app never writes */
#define APP_FL_KEEP_LO 0u
#define APP_FL_KEEP_HI 0u
#endif
#define FL_RANGE_OK(off, n) ((FL_IN(off, n, FL_OTA_LO, FL_OTA_HI) || FL_IN(off, n, SETTINGS_AT, SETTINGS_AT + 0x1000u) || \
                              FL_IN(off, n, APP_FL_LO, APP_FL_HI)) && \
                             ((uint32_t)(off) + (uint32_t)(n) <= APP_FL_KEEP_LO || (uint32_t)(off) >= APP_FL_KEEP_HI))
#include "fm1_flash.h"
#include "fm1_clock.h"
static void clock_before_reset(void) { fm1_clock_restore(); }
static uint8_t flash_ok;
static uint32_t flash_id;                       /* the SPI flash's JEDEC id (0x9F), read once at boot: fm1-dock's ABOUT */
static int st_read(uint32_t off, void *dst, uint32_t n)
{
    uint8_t *d = dst;
    while (n) {
        uint32_t k = n > 256u ? 256u : n, f = irq_save();
        int rc = FL_FAR(fl_read_ram)(off, d, k);
        irq_restore(f);
        if (rc)
            return rc;
        off += k;
        d += k;
        n -= k;
    }
    return 0;
}

static uint8_t recovery_active;
#if BOARD_SMK37
#define OTA_IDENTITY (recovery_active ? SMK_MODEL "_000" : FELUCCA_ID)
#else
#define OTA_IDENTITY (recovery_active ? "FM-1_000" : FELUCCA_ID)
#endif
#include "ota.c"
static void recovery_poll(void);
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void)
{
    fm1_wdt_feed();
    if (recovery_active) recovery_poll();
}
static int ota_in_area(uint32_t off, uint32_t n) { return FL_IN(off, n, OTA_AREA, OTA_AREA + OTA_AREA_LEN); }
static int ota_erase(uint32_t off)
{
    uint32_t took;
    if (!ota_in_area(off, 0x1000u) || (off & 0xFFFu))
        return -8;
    return fl_erase4k(off, &took);
}
static int ota_prog(uint32_t off, const void *p, uint32_t n)
{
    if (!ota_in_area(off, n))
        return -8;
    return fl_write(off, p, n);
}
static int ota_fread(uint32_t off, void *p, uint32_t n) { return st_read(off, p, n); }
static void ota_show(uint32_t step, int32_t code)
{
    static const char *const STEP[] = {"", "PACKAGE", "CHECK HEAD", "LOADER", "CONFIRM", "RESTART"};
    if (recovery_active) return;
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(0, 92, 240, &FONT_S, "UPDATE", C_WHITE, 1);
    if (step < 9u)
        draw_text_box(0, 124, 240, &FONT_S, STEP[step < 6u ? step : 0], C_WHITE, 1);
    else
        draw_text_box(0, 124, 240, &FONT_S, code == 1 ? "DRY RUN OK" : "FAILED", C_WHITE, 1);
#ifdef OTA_EADDONS
    if (step == 9u && code == OTA_EADDONS) {   /* (ota.c ota_keep_check: nothing was written) */
        draw_text_box(0, 156, 240, &FONT_S, "ADD-ONS WHERE IT GOES:", C_WHITE, 1);
        draw_text_box(0, 180, 240, &FONT_S, "REMOVE THEM FIRST", C_WHITE, 1);
        draw_text_box(0, 204, 240, &FONT_S, "NOTHING WAS WRITTEN", C_WHITE, 1);   /* (#201) */
    }
#endif
}
static void ota_commit(const uint8_t *parm)
{
    bootguard_clear(&bootguard);
    usb_detach();
    fm1_delay_ms(30);
    fm1_enter_update(parm);
}
#include "recovery.c"

/* ---- settings: [magic][length][crc32] then the bytes; settings_save erases the sector (~50 ms with
 * the interrupts off: the sound drops out), so save when nothing plays, not on every knob step */
#define SETTINGS_MAGIC 0x59474E44u              /* "DNGY" */
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu, k;
    while (n--) {
        c ^= *p++;
        for (k = 0; k < 8u; k++)
            c = c & 1u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}
static int settings_load(void *p, uint32_t n)   /* 0: loaded; else p is untouched */
{
    static uint8_t buf[256];
    uint32_t h[3];
    if (!flash_ok || n > sizeof buf || st_read(SETTINGS_AT, h, sizeof h) || h[0] != SETTINGS_MAGIC || h[1] != n)
        return -1;
    if (st_read(SETTINGS_AT + sizeof h, buf, n) || crc32(buf, n) != h[2])
        return -1;
    memcpy(p, buf, n);
    return 0;
}
static int settings_save(const void *p, uint32_t n)   /* p in RAM, n <= 256 */
{
    uint32_t h[3] = {SETTINGS_MAGIC, n, 0}, took;
    int rc;
    if (!flash_ok || n > 256u)
        return -1;
    h[2] = crc32(p, n);
    if ((rc = fl_erase4k(SETTINGS_AT, &took)) != 0)
        return rc;
    if ((rc = fl_write(SETTINGS_AT + sizeof h, p, n)) != 0)
        return rc;
    return fl_write(SETTINGS_AT, (const uint8_t *)h, sizeof h);   /* the header last: a cut save stays invalid */
}

/* ---- MIDI over USB: 4-byte USB-MIDI packets, cable 0 */
static int midi_get(uint8_t *st, uint8_t *d1, uint8_t *d2)   /* 1: a message (status, data 1, data 2) */
{
    uint32_t pk;
    if (mi_r == mi_w)
        return 0;
    pk = midi_in_q[mi_r % MQ];
    mi_r++;
    *st = (uint8_t)(pk >> 8);
    *d1 = (uint8_t)(pk >> 16);
    *d2 = (uint8_t)(pk >> 24);
    return 1;
}
static void midi_send(uint32_t st, uint32_t d1, uint32_t d2)   /* from the main loop only */
{
    midi_out_event((st >> 4) | st << 8 | (d1 & 0x7Fu) << 16 | (d2 & 0x7Fu) << 24);
}

/* ---- the timer: 10 kHz key scan, milliseconds, USB at 2 kHz. It outranks the audio ISR; nested in a
 * render it only scans, counts and feeds the USB audio stream (as sloopDX main.c) */
static volatile uint8_t in_audio;
void fm1_timer5_irq(void)
{
    static uint32_t sub, owed, last, acc;
    uint32_t t0 = fm1_ticks(), usb_due = sub % 5u == 0u;
    fm1_timer5_ack();
    fm1_input_tick();
    acc += t0 - last;
    last = t0;
    while (acc >= 1000u * FM1_TICKS_PER_US) {
        acc -= 1000u * FM1_TICKS_PER_US;
        fm1_ms++;
    }
    if (usb_due)
        owed = 1;
    if (++sub == 10u)
        sub = 0;
    if (in_audio) {
        if (usb_due)
            uac_service();
        return;
    }
    if (owed) {
        usb_poll();
#ifdef APP_T5_POLL
        APP_T5_POLL();                          /* the app's 2 kHz part (fm1-dock: BLE MIDI in) */
#endif
    }
    owed = 0;
}
extern void isr_timer5(void);

/* ---- the sound: ALNK0 I2S, two halves; the app renders, the MASTER knob scales (and the app's level: fm1-dock's
 * MIDI CC 7), Q15 -> 24 bit (-6 dBFS ceiling). A change of the two is spread over the block, a step per frame: a
 * controller's jump (CC 7 127 -> 0) does not click. */
static int32_t abuf[2u * HALF_WORDS] __attribute__((aligned(4)));
static volatile int32_t master_q12 = 2048;
static uint32_t master_k10 = 0xFFFFu;           /* the pot as read, 0..1023 (0xFFFF: not yet) */
static volatile int32_t app_vol_q12 = 4096;     /* the app's level on the knob's, Q12 (4096: as the knob alone) */
static void app_audio(int32_t *out, uint32_t n);
static void app_main(void);
/* Quiet: a flash erase holds the interrupts off for tens of milliseconds (fm1_flash.h), so no block is rendered and
 * the DMA plays its two halves over and over (an 11.6 ms loop: a buzz, a crackle). The app erases only once the sound
 * has been quiet a while: audio_loud_ms is the last block that moved more than AUDIO_QUIET (16-bit steps, peak to
 * peak on a channel, counted from the block before's last frame, at the speaker's level), and audio_hold() fills both
 * halves with the last frame just before the erase, so the DMA plays that one level while the flash is busy. */
#define AUDIO_QUIET 32
static volatile uint32_t audio_loud_ms;
static int32_t audio_last[2];
static __attribute__((unused)) void audio_hold(void)   /* (the main loop, right before an erase) */
{
    uint32_t i;
    int32_t l = audio_last[0] << 7, r = audio_last[1] << 7;
    for (i = 0; i < 2u * HALF_WORDS; i += 2u) {
        abuf[i] = l;
        abuf[i + 1u] = r;
    }
}

#if HALF_FRAMES != 256u
#error "the gain's ramp steps 1/256 of the change a frame"
#endif
void fm1_alnk0_irq(void)                       /* via isr_alnk0 (hal/fm1_isr.S) */
{
    static int32_t gain_was = 2048;             /* the last block's gain, Q12 */
    uint8_t p;
    in_audio = 1;
    p = fm1_audio_pending();
    fm1_audio_ack_aux(p);
    if (p & FM1_AUDIO_HALF) {
        int32_t *o = &abuf[fm1_audio_free_half() * HALF_WORDS];
        int32_t gain = (master_q12 * app_vol_q12) >> 12, gq = gain_was << 8, dg = gain - gain_was;   /* gq: Q20 */
        uint32_t i, b;
        int32_t lo0 = audio_last[0], hi0 = lo0, lo1 = audio_last[1], hi1 = lo1;   /* (Quiet, above) */
        for (i = 0; i < HALF_WORDS; i++)
            o[i] = 0;
        uac_render_start();
        app_audio(o, HALF_FRAMES);
        for (i = 0; i < HALF_WORDS; i += 2u) {  /* (the gain unchanged: as o * gain >> 12, bit for bit) */
            int32_t g, v;
            gq += dg;
            g = gq >> 8;
            v = (o[i] * g) >> 12;
            o[i] = v = v > 32767 ? 32767 : v < -32767 ? -32767 : v;
            lo0 = v < lo0 ? v : lo0;
            hi0 = v > hi0 ? v : hi0;
            v = (o[i + 1u] * g) >> 12;
            o[i + 1u] = v = v > 32767 ? 32767 : v < -32767 ? -32767 : v;
            lo1 = v < lo1 ? v : lo1;
            hi1 = v > hi1 ? v : hi1;
        }
        gain_was = gain;
        audio_last[0] = o[HALF_WORDS - 2u];
        audio_last[1] = o[HALF_WORDS - 1u];
        if (hi0 - lo0 > AUDIO_QUIET || hi1 - lo1 > AUDIO_QUIET)
            audio_loud_ms = fm1_ms;
        for (b = 0; b < HALF_FRAMES; b += 32u)
            uac_tap(o + 2u * b, 32u);           /* the computer records what the speaker plays */
        for (i = 0; i < HALF_WORDS; i++)
            o[i] <<= 7;
        fm1_audio_ack_half();
    }
    in_audio = 0;
}
extern void isr_alnk0(void);

/* ---- the main loop's duties: watchdog, USB, the installer's update request, the MASTER knob */
#ifdef APP_SYSEX
static int APP_SYSEX(const uint8_t *p, uint32_t n);
#endif
static void platform_poll(void)
{
    static int32_t knob_avg = 512 * 16;
    int32_t a;
    fm1_wdt_feed();
    usb_retry(fm1_ms);
#ifdef APP_SYSEX
    {
        const uint8_t *p;
        uint32_t n;
        if (ota_frame_get(&p, &n) && APP_SYSEX(p, n))
            ota_frame_done();                   /* the app's own SysEx: not the updater's */
    }
#endif
    ota_service();
    if (usb.ota_req) {
        usb.ota_req = 0;
#ifdef LCD_MIRROR
        lcd_mi = 0;                             /* (BIG SCREEN: nothing of it between the updater's frames) */
#endif
        lcd_yield = 0;
        if (flash_ok)
            ota_session();                      /* returns only if nothing was committed */
    }
    if (usb.uboot_req) {
#ifdef LCD_MIRROR
        lcd_mi = 0;
#endif
        lcd_yield = 0;
        fm1_audio_stop();
        lcd_fill(0, 0, 240, 240, C_BLACK);
        draw_text_box(0, 110, 240, &FONT_S, "UBOOT (USB)", C_WHITE, 1);
        usb_detach();
        fm1_delay_ms(30);
        bootguard.pending = 0;
        fm1_enter_uboot();
    }
    if (fm1_ms >= 30000u && bootguard.pending)
        bootguard_clear(&bootguard);            /* 30 s up: this firmware boots */
#if BOARD_SMK37
    a = fm1_adc_read(FM1_ADC_MASTER);           /* (K1, an endless knob, as the pot) */
#else
    a = fm1_an.con ? (fm1_an.master_ok ? (int32_t)fm1_an.master : -1) : fm1_adc_read(FM1_ADC_MASTER);
#endif
    if (a >= 0) {                               /* (with the keys sensed, the scan converts the pot too) */
        uint32_t k10;
        knob_avg += (a * 16 - knob_avg) / 8;
        k10 = (uint32_t)(knob_avg / 16);
        master_q12 = (int32_t)((k10 * k10) >> 8);
        master_k10 = k10;
    }
}

#ifdef APP_FAULT_HOOK
static void APP_FAULT_HOOK(const fm1_crash_t *c);   /* the app's: record the fault before the crash screen */
#endif
#ifdef APP_EARLY_INIT
static void APP_EARLY_INIT(void);
#endif
static void fm1_fault(const fm1_crash_t *c)
{
    char b[12];
    uint32_t i, t0, v[3] = {c->vec, c->pc, c->rets};
    fm1_cpu1_hold();                            /* the second core first: it may be in the module that crashed */
    fm1_audio_stop();
#ifdef LCD_MIRROR
    lcd_mi = 0;                                 /* (BIG SCREEN: not from here; it may be what crashed) */
#endif
    lcd_yield = 0;                              /* (nor PLAY's tick) */
#ifdef APP_FAULT_HOOK
    APP_FAULT_HOOK(c);
#endif
    lcd_fill(0, 0, 240, 240, RGB(160, 0, 0));
    draw_text_box(0, 20, 240, &FONT_S, APP_NAME " CRASH", C_WHITE, 1);
    for (i = 0; i < 3u; i++) {
        uint32_t k;
        for (k = 0; k < 8u; k++) b[k] = "0123456789ABCDEF"[(v[i] >> (28u - 4u * k)) & 15u];
        b[8] = 0;
        draw_text_box(10, 60 + i * 20, 220, &FONT_S, b, C_WHITE, 0);
    }
    t0 = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - t0) < 8000u * 1000u * FM1_TICKS_PER_US)
        fm1_wdt_feed();
    fm1_reboot();
}

void fm1_cstart(void)
{
    extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
    extern uint32_t _pool_start[], _pool_end[], _rt_start[], _rt_end[], _rt_load[];
    extern uint32_t _c1_start[], _c1_end[], _c1_load[];
    uint32_t *s, *d, p3, boot_mode;
    fm1_time_init();
    fm1_power_init();                           /* the supplies as M-VAVE's firmware starts them, VDC14 1.60 V and
                                                 * SYSVDD 1.38 V with them (fm1_power.h: Melodee's, Optimist's) */
    fm1_reset_reason();
    p3 = fm1_boot.p3_rst;
    fm1_wdt_arm(0x0D);
    if ((p3 & 1u) && !(p3 & (4u | 0x40u)))
        bootguard_clear(&bootguard);
    boot_mode = bootguard_begin(&bootguard);
    if (boot_mode == BOOT_ROM)
        fm1_enter_uboot();
    fm1_irq_init();
    for (d = _bss_start; d < _bss_end; d++) *d = 0;
    for (d = _pool_start; d < _pool_end; d++) *d = 0;
    for (s = _data_load, d = _data_start; d < _data_end; s++, d++) *d = *s;
    for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++) *d = *s;
    for (s = _c1_load, d = _c1_start; d < _c1_end; s++, d++) *d = *s;   /* the second core's loop (fm1_cpu1.h) */
    fm1_clock_restore();                        /* (RAM code copied) a watchdog reset at 396 MHz (dock.c cpu_raise) keeps
                                                 * PLL1's: stock again before the boot slot's hand-over and the rest */
#ifdef APP_BOOT_HOOK
    if (boot_mode == BOOT_NORMAL)
        APP_BOOT_HOOK(p3);                      /* the app may hand the FM-1 to another firmware here, before
                                                 * the guard, the screen, USB and audio (fm1-dock's boot slot) */
#endif
    fm1_mailbox_clear();
    fm1_guard_enable(FM1_GUARD_STACK | FM1_GUARD_WRITE | FM1_GUARD_BUS | FM1_GUARD_PC);
    fm1_boot.p3_rst = (uint8_t)p3;
    if (boot_mode == BOOT_RECOVERY || recovery_key())
        recovery_main();                        /* OCT- at power-on: the USB rescue */
    flash_ok = FL_JEDEC_OK(flash_id = FL_FAR(fl_jedec_ram)());
    ota_boot_cleanup();
    lcd_init();
    lcd_fill(0, 0, 240, 240, C_BLACK);
    fm1_input_init();
    fm1_adc_init();
    cpu1_boot();                                /* the second core: before the audio and the timers (X0X: started
                                                 * later it never reaches its entry); if it does not answer, one core */
    fm1_audio_init(abuf, HALF_WORDS, isr_alnk0, 3);   /* (abuf is zero: .bss) */
#ifdef APP_EARLY_INIT
    APP_EARLY_INIT();                           /* the app's own peripherals, before the timer runs */
#endif
    usb_start(25);
    fm1_timer5_start(isr_timer5, 4);
    fm1_guard_lock_top();
    fm1_irq_enable_all();
    app_main();
    for (;;)
        platform_poll();
}
#endif
