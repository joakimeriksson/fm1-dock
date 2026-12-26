/* SPDX-License-Identifier: GPL-3.0-only */
/* Host-side test of the B3 ORGAN module: the module's real code (modules/b3/b3_module.c) on a fake fm1-dock host, as
 * either board's host (BOARD_SMK37 1: the SMK-37's, 0: the FM-1's: tests/b3_check.sh runs both). Not part of the module; a sanity
 * check of the port's logic on this computer, not of the chip. */
#include <stdio.h>
#include <stdlib.h>
/* the descriptor without the module image's section: a host build needs none, and Mach-O (macOS) wants "segment,section" */
#define HB_DESC const hb_module_t hb_module __attribute__((used))
#include "b3_module.c"

static uint32_t fake_ms = 1000, led_state[256], led_calls, blits, fills, midi_n;
static uint32_t midi_log[512];
static uint8_t saved[256];
static uint32_t saved_n, save_calls;
static int c1_enable, c1_jobs, board = BOARD_SMK37 ? HB_BOARD_SMK37 : HB_BOARD_FM1, key_note_mode;   /* key_note_mode 1: HB_NO_NOTE */
static void (*play_fn)(uint32_t, uint32_t);
static const char *load_file;

static uint32_t h_ms(void) { return fake_ms; }
static uint32_t h_ticks(void) { return fake_ms * 24000u; }
static void h_log(const char *s) { printf("  LOG: %s\n", s); }
static void h_log_u32(const char *s, uint32_t v) { (void)s; (void)v; }
static void h_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; fills++; }
static void h_text(int32_t x, int32_t y, int32_t w, uint32_t big, const char *s, uint16_t fg, uint32_t center) { (void)x; (void)y; (void)w; (void)big; (void)s; (void)fg; (void)center; }
static void h_cv_begin(int32_t w, int32_t h, uint16_t bg) { (void)w; (void)h; (void)bg; }
static void h_cv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
static void h_cv_line(int32_t a, int32_t b, int32_t c, int32_t d, uint16_t e) { (void)a; (void)b; (void)c; (void)d; (void)e; }
static void h_cv_pixel(int32_t x, int32_t y, uint16_t c) { (void)x; (void)y; (void)c; }
static void h_cv_text(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t fg) { (void)x; (void)y; (void)big; (void)s; (void)fg; }
static void h_cv_blit(int32_t x, int32_t y) { (void)x; (void)y; }
/* led_state: what a host before HB_PAD_RGB shows (it ignores a colour); led_rgb: the colour a newer host shows over it (dark /
 * amber / teal sent after it undoes it, as the host's smk_pad_indicator does) */
static uint32_t led_rgb[256];
static void h_led(uint32_t id, uint32_t on)
{
    if (on > 2u) led_rgb[id & 255u] = on;
    else { led_state[id & 255u] = on; led_rgb[id & 255u] = 0; }
    led_calls++;
}
static uint32_t h_rand(void) { return 12345u; }
static int h_load(void *p, uint32_t n)
{
    FILE *f;
    if (!load_file || !(f = fopen(load_file, "rb"))) return -1;
    {
        uint8_t hdr[4];
        size_t r = fread(hdr, 1, 4, f);
        uint32_t sz = hdr[0] | hdr[1] << 8;
        if (r != 4 || sz != n) { fclose(f); return -1; }
        r = fread(p, 1, n, f);
        fclose(f);
        return r == n ? 0 : -1;
    }
}
static void h_save(const void *p, uint32_t n)
{
    uint8_t *q = (uint8_t *)p;
    uint32_t i;
    for (i = 0; i < n && i < sizeof saved; i++) saved[i] = q[i];
    saved_n = n;
    save_calls++;
}
static void h_midi_send(uint32_t st, uint32_t d1, uint32_t d2) { if (midi_n < 170u) { midi_log[midi_n * 3] = st; midi_log[midi_n * 3 + 1] = d1; midi_log[midi_n * 3 + 2] = d2; } midi_n++; }
static uint32_t h_master(void) { return 4096; }
static void h_blit(int32_t x, int32_t y, int32_t w, int32_t h, const uint16_t *px) { (void)x; (void)y; (void)w; (void)h; (void)px; blits++; }
static int32_t h_text_w(uint32_t big, const char *s) { (void)big; (void)s; return 8; }
static int h_bank_none(void *p, uint32_t n) { (void)p; (void)n; return -1; }
static uint32_t bank_saves, bank_bytes;
static int h_bank_save_none(const void *p, uint32_t n) { (void)p; bank_saves++; bank_bytes = n; return 0; }
static uint32_t h_sense_keys(void) { return 0; }
static int h_key_sense(uint32_t k, hb_key_sense_t *o) { (void)k; (void)o; return -1; }
static void h_sense_set(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { (void)a; (void)b; (void)c; (void)d; }
static int h_bank_load_n(uint32_t i, void *p, uint32_t n) { (void)i; (void)p; (void)n; return -1; }
static int h_bank_save_n(uint32_t i, const void *p, uint32_t n) { (void)i; (void)p; (void)n; return -1; }
static uint32_t h_bank_free(void) { return 0; }
static int h_c1_run(void (*fn)(uint32_t), uint32_t arg) { if (!c1_enable) return 0; fn(arg); c1_jobs++; return 1; }
static int h_c1_wait(void) { return 0; }
static void h_key_base(uint32_t n) { (void)n; }
static const void *h_pack_find(const char *n, uint32_t *s) { (void)n; (void)s; return 0; }
static uint32_t asked_note = 999, asked_k = 999;
static uint32_t h_key_note(uint32_t note, uint32_t k, uint32_t vel) { (void)vel; asked_note = note; asked_k = k; return key_note_mode == 1 ? HB_NO_NOTE : note; }
static void h_play_entry(void (*p)(uint32_t, uint32_t)) { play_fn = p; }
static void h_key_ch(uint32_t c) { (void)c; }

static hb_host_t host;
static void host_setup(void)
{
    host = (hb_host_t){.abi = HB_ABI, .size = sizeof(hb_host_t), .ms = h_ms, .ticks = h_ticks, .log = h_log, .log_u32 = h_log_u32,
        .fill = h_fill, .text = h_text, .cv_begin = h_cv_begin, .cv_rect = h_cv_rect, .cv_line = h_cv_line, .cv_pixel = h_cv_pixel,
        .cv_text = h_cv_text, .cv_blit = h_cv_blit, .led = h_led, .rand = h_rand, .load = h_load, .save = h_save,
        .midi_send = h_midi_send, .master = h_master, .blit = h_blit, .text_w = h_text_w, .bank_load = h_bank_none,
        .bank_save = h_bank_save_none, .sense_keys = h_sense_keys, .key_sense = h_key_sense, .sense_set = h_sense_set,
        .bank_load_n = h_bank_load_n, .bank_save_n = h_bank_save_n, .bank_free = h_bank_free, .c1_run = h_c1_run,
        .c1_wait = h_c1_wait, .board = (uint32_t)board, .key_base = h_key_base, .pack_find = h_pack_find,
        .key_note = h_key_note, .play_entry = h_play_entry, .key_ch = h_key_ch};
}

static int fails;
#define CHECK(cond, ...) do { if (cond) printf("  ok   "); else { printf("  FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static int32_t outbuf[512];
static int32_t peak;
static uint32_t out_hash = 2166136261u;
/* a pass: the host's draw(), then a block of audio */
static void pass(void)
{
    uint32_t i;
    fake_ms += 6;
    hb_module.draw(0);
    for (i = 0; i < 512u; i++) outbuf[i] = 0;
    hb_module.render(outbuf, 256);
    for (i = 0; i < 512u; i++) {
        int32_t v = outbuf[i];
        if (v > peak) peak = v;
        if (-v > peak) peak = -v;
        out_hash = (out_hash ^ (uint32_t)v) * 16777619u;
    }
}
static void passes(int n) { while (n-- > 0) pass(); }
static void ev(uint32_t e, int32_t arg) { hb_module.ui(e, arg); }

static int open_module(void)
{
    int rc;
    host_setup();
    rc = hb_module.init(&host);
    /* B3 starts on its logo: the first knob or button only brings the controls back (b3.c), as on the unit */
    hb_module.ui(HB_EV_ENC | HB_ENC_KNOB1, 1);
    hb_module.draw(0);
    return rc;
}

static void sc_basic(void)
{
    int rc = open_module();
#if BOARD_SMK37
    uint32_t i, found = 0;
#endif
    printf("[basic] init, keys, MIDI out, key up, decay\n");
    CHECK(rc == 0, "init returned %d", rc);
    CHECK(P.db[0] == 8 && P.db[1] == 8 && P.db[2] == 8 && P.db[3] == 0, "default registration 88 8000 000 (got %u%u%u%u)", P.db[0], P.db[1], P.db[2], P.db[3]);
#if BOARD_SMK37
    CHECK((hb_module.flags & HB_F_XBTN) && (hb_module.flags & HB_F_PANEL) && (hb_module.flags & HB_F_ASK), "descriptor flags %x", hb_module.flags);
#else
    CHECK((hb_module.flags & HB_F_PANEL) && (hb_module.flags & HB_F_ASK) && (hb_module.flags & HB_F_SCREEN), "descriptor flags %x", hb_module.flags);
#endif
    passes(3);
    CHECK(peak == 0, "silent before any key (peak %d)", peak);
    ev(HB_EV_KEY_DOWN | 12, 90);
    passes(30);
    CHECK(peak > 500, "a key sounds (peak %d)", peak);
    CHECK(peak <= 32767, "one note does not clip (peak %d)", peak);
    CHECK(asked_note == 65u && asked_k == 12u, "the host was asked for key 12 = note 65 (F4 from F3): note %u key %u", asked_note, asked_k);
#if BOARD_SMK37
    for (i = 0; i < midi_n && i < 170u; i++) if (midi_log[i * 3] == 0x90u && midi_log[i * 3 + 1] == 65u && midi_log[i * 3 + 2] == 90u) found = 1;
    CHECK(found, "MIDI out: note on 65 (F4 = key 12 from F3) velocity 90");
#else
    CHECK(led_state[HB_LED_KEY(12)] == 1, "the key's LED lights (HB_LED_KEY(12) = %u)", HB_LED_KEY(12));
    CHECK(midi_n == 0u, "the FM-1's keys send no MIDI out, as in B3 ORGAN's own firmware (%u messages)", midi_n);
#endif
    ev(HB_EV_KEY_UP | 12, 0);
    passes(2);
#if BOARD_SMK37
    found = 0;
    for (i = 0; i < midi_n && i < 170u; i++) if (midi_log[i * 3] == 0x80u && midi_log[i * 3 + 1] == 65u) found = 1;
    CHECK(found, "MIDI out: note off 65");
#else
    CHECK(led_state[HB_LED_KEY(12)] == 0, "the key's LED goes out");
#endif
    passes(400);
    CHECK(quiet(), "the note dies away (quiet)");
    /* a tap: down and up before the app looks */
    peak = 0;
    ev(HB_EV_KEY_DOWN | 5, 0);
    ev(HB_EV_KEY_UP | 5, 0);
    passes(30);
    CHECK(peak > 100, "a quick tap still sounds (peak %d)", peak);
#if BOARD_SMK37
    for (i = 0, found = 0; i < midi_n && i < 170u; i++) if (midi_log[i * 3] == 0x90u && midi_log[i * 3 + 1] == 58u && midi_log[i * 3 + 2] == 100u) found = 1;
    CHECK(found, "unsensed key (velocity 0) sends velocity 100");
#endif
    passes(400);
    hb_module.draw(1);
    CHECK(1, "draw(full) runs");
    CHECK(blits > 10u && fills > 0u, "the screen was drawn (%u blits, %u fills)", blits, fills);
}

static void sc_chord(void)    /* full chord at full velocity: no clipping */
{
    uint32_t k;
    open_module();
    printf("[chord] ten keys, full velocity, all drawbars out\n");
    for (k = 0; k < NB; k++) P.db[k] = 8;
    P.dbl[0] = 8;
    for (k = 0; k < 10u; k++) ev(HB_EV_KEY_DOWN | (3u * k), 127);
    passes(200);
    CHECK(peak > 2000, "loud (peak %d)", peak);
    CHECK(peak <= 32767, "ten keys, all drawbars out, do not clip (peak %d)", peak);
}

#if BOARD_SMK37
static void sc_pads(void)
{
    uint32_t t;
    open_module();
    printf("[pads] pads move drawbars\n");
    passes(2);
    CHECK(P.db[0] == 8, "start db[0]=%u", P.db[0]);
    hb_module.midi(0x99, 44, 100);          /* top row, column 0: in */
    passes(2);
    CHECK(P.db[0] == 7, "top pad 44 pushes the 16' in one step (db[0]=%u)", P.db[0]);
    for (t = 0; t < 40u; t++) pass();       /* held: a step every 125 ms (~ 6 ms a pass) */
    CHECK(P.db[0] < 7, "a held pad keeps going (db[0]=%u)", P.db[0]);
    hb_module.midi(0x99, 44, 0);
    passes(30);
    {
        uint32_t v = P.db[0];
        passes(40);
        CHECK(P.db[0] == v, "released pad stops (db[0]=%u)", P.db[0]);
    }
    hb_module.midi(0x99, 36, 90);           /* bottom row, column 0: out */
    passes(2);
    hb_module.midi(0x89, 36, 0);
    CHECK(P.db[0] >= 1, "bottom pad 36 pulls it back out (db[0]=%u)", P.db[0]);
    /* the bank switch: PATCH */
    ev(HB_EV_BTN_DOWN | HB_BTN_HOME, 0); ev(HB_EV_BTN_UP | HB_BTN_HOME, 0);
    passes(2);
    CHECK(pad_bank == 1 && screen == 1, "PATCH switches the pads and the screen to the lower manual (bank %u screen %u)", pad_bank, screen);
    {
        uint32_t before = P.dbl[0];
        hb_module.midi(0x99, 44, 90); passes(2); hb_module.midi(0x89, 44, 0);
        CHECK(P.dbl[0] == (before ? before - 1 : 0), "bank 2 top pad pushes the lower manual in (dbl[0] %u -> %u)", before, P.dbl[0]);
    }
}

static void sc_buttons(void)
{
    uint32_t i;
    open_module();
    printf("[buttons] the SMK's buttons, LEDs, knobs\n");
    passes(2);
    {
        uint32_t perc = P.perc, vup = P.vup, les = P.les, od = P.od, keys = P.keys;
        ev(HB_EV_BTN_DOWN | HB_BTN_ARP, 0); ev(HB_EV_BTN_UP | HB_BTN_ARP, 0); passes(2);
        CHECK(P.perc != perc, "ARP toggles percussion (%u -> %u)", perc, P.perc);
        ev(HB_EV_BTN_DOWN | HB_BTN_KNOB_BANK, 0); ev(HB_EV_BTN_UP | HB_BTN_KNOB_BANK, 0); passes(2);
        CHECK(P.vup != vup, "KNOB BANK toggles the upper vibrato (%u -> %u)", vup, P.vup);
        CHECK(led_state[HB_LED_XBTN(HB_BTN_KNOB_BANK)] == P.vup, "KNOB BANK LED follows (led %u, vup %u)", led_state[HB_LED_XBTN(HB_BTN_KNOB_BANK)], P.vup);
        ev(HB_EV_BTN_DOWN | HB_BTN_SAVE, 0); ev(HB_EV_BTN_UP | HB_BTN_SAVE, 0); passes(2);
        CHECK(P.les == (les + 1u) % 3u, "BT cycles the Leslie (%u -> %u)", les, P.les);
        ev(HB_EV_BTN_DOWN | HB_BTN_FX, 0); ev(HB_EV_BTN_UP | HB_BTN_FX, 0); passes(2);
        CHECK(P.od != od, "FX toggles the overdrive (%u -> %u)", od, P.od);
        CHECK(led_state[HB_BTN_FX] == P.od, "FX LED follows");
        ev(HB_EV_BTN_DOWN | HB_BTN_EDIT, 0); ev(HB_EV_BTN_UP | HB_BTN_EDIT, 0); passes(2);
        CHECK(P.keys == (keys + 1u) % 3u, "PARA picks the keys' manual (%u -> %u)", keys, P.keys);
    }
    {
        uint32_t pgm = P.pgm;
        ev(HB_EV_BTN_DOWN | HB_BTN_RIGHT, 0); ev(HB_EV_BTN_UP | HB_BTN_RIGHT, 0); passes(2);
        CHECK(P.pgm != pgm, "> steps the preset (%u -> %u)", pgm, P.pgm);
    }
    {
        uint32_t o = (uint32_t)oct;
        ev(HB_EV_BTN_DOWN | HB_BTN_OCT_UP, 0); ev(HB_EV_BTN_UP | HB_BTN_OCT_UP, 0); passes(2);
        CHECK((uint32_t)oct == o + 1u, "OCT+ shifts the octave (%u -> %d)", o, oct);
        CHECK(led_state[HB_BTN_OCT_UP] == 1, "OCT+ LED lit");
    }
    {
        uint32_t sw = P.swell;
        ev(HB_EV_ENC | HB_ENC_PRESETS, -3); passes(2);
        CHECK(P.swell == (sw >= 12u ? sw - 12u : 0u), "K4 (host PRESETS) is the swell (%u -> %u)", sw, P.swell);
        ev(HB_EV_ENC | HB_ENC_SELECT, 1); passes(2);
        CHECK(sel[0] == 3, "K2 SELECT picks the next drawbar (sel %u)", sel[0]);
        ev(HB_EV_ENC | HB_ENC_ALGORITHM, -1); passes(2);
        CHECK(P.db[3] == 0, "K3 ALGORITHM at the 4' (already 0) stays 0");
        ev(HB_EV_ENC | HB_ENC_ALGORITHM, 2); passes(2);
        CHECK(P.db[3] == 2, "K3 ALGORITHM raises the 4' drawbar to 2 (%u)", P.db[3]);
        ev(HB_EV_ENC | HB_ENC_KNOB1, 1); passes(2);
        CHECK(screen == 1, "K5 (KNOB1) changes screen (%u)", screen);
        { uint32_t d = P.drv; ev(HB_EV_ENC | HB_ENC_KNOB3, 2); passes(2); CHECK(P.drv == d + 2u, "K7 (KNOB3) drive %u -> %u", d, P.drv); }
        { uint32_t r = P.rev; ev(HB_EV_ENC | HB_ENC_KNOB4, 1); passes(2); CHECK(P.rev != r, "K8 (KNOB4) reverb %u -> %u", r, P.rev); }
    }
    /* every LED id the module sent is one the host knows: 0..13 FM-1 ids or HB_LED_XBTN(14..17) */
    for (i = 0; i < 256u; i++)
        if (led_state[i] && !(i <= HB_BTN_REC || (i >= HB_LED_XBTN(HB_BTN_KNOB_BANK) && i <= HB_LED_XBTN(HB_BTN_RIGHT)) || (i >= HB_LED_PAD(0) && i <= HB_LED_PAD(15)))) { CHECK(0, "unexpected LED id %u lit", i); }
    CHECK(1, "LED ids are all the host's");
}

#define PADLED(p) led_state[HB_LED_PAD(p)]
static void sc_padlights(void)   /* the top row names the drawbar (its colour), the bottom row says how far it is out */
{
    uint32_t c, i;
    static const uint8_t ID[8] = {1, 1, 2, 2, 0, 2, 0, 0};            /* amber amber teal teal . teal . . */
    static const uint8_t LO[9] = {0, 2, 2, 2, 2, 1, 1, 1, 1};         /* bottom pad: dark, teal 1-4, amber 5-8 */
    open_module();
    printf("[pad lights] top row: which drawbar; bottom row: how far out\n");
    passes(3);
    for (c = 0; c < 8u; c++) CHECK(PADLED(c) == ID[c], "top pad %u shows its drawbar's colour (%u, wanted %u)", c, PADLED(c), ID[c]);
    CHECK(PADLED(8) == 1 && PADLED(10) == 1, "the 16' and 8' are out (8): bottom pads amber (%u, %u)", PADLED(8), PADLED(10));
    CHECK(PADLED(11) == 0, "the 4' is in (0): its bottom pad dark (%u)", PADLED(11));
    for (i = 0; i < 9u; i++) {
        P.db[0] = (uint8_t)i; P.db[7] = (uint8_t)(8u - i);
        passes(2);
        CHECK(PADLED(8) == LO[i] && PADLED(0) == 1, "16' at %u: bottom pad %u (wanted %u), top pad still amber (%u)", i, PADLED(8), LO[i], PADLED(0));
        CHECK(PADLED(15) == LO[8 - i] && PADLED(7) == 0, "while the 1 1/3' at %u: bottom pad %u (wanted %u), top pad still unlit (%u)", 8 - i, PADLED(15), LO[8 - i], PADLED(7));
    }
    for (c = 1; c < 7u; c++) P.db[c] = 0;
    P.db[0] = 4; P.dbl[0] = 8; P.dbl[1] = 1;
    passes(2);
    ev(HB_EV_BTN_DOWN | HB_BTN_HOME, 0); ev(HB_EV_BTN_UP | HB_BTN_HOME, 0); passes(3);
    CHECK(PADLED(8) == 1 && PADLED(9) == 2, "PATCH: the bottom row follows the lower manual (16' at 8, 8' at 1: %u, %u)", PADLED(8), PADLED(9));
    CHECK(PADLED(0) == 1 && PADLED(2) == 2 && PADLED(4) == 0, "and the top row keeps its colours (%u, %u, %u)", PADLED(0), PADLED(2), PADLED(4));
    for (i = 0; i < 256u; i++) led_state[i] = 0;
    hb_module.draw(1); passes(1);
    CHECK(PADLED(8) == 1 && PADLED(9) == 2 && PADLED(0) == 1 && PADLED(2) == 2 && PADLED(4) == 0, "back from the module list the pads are lit again");
    ev(HB_EV_BTN_DOWN | HB_BTN_HOME, 0); ev(HB_EV_BTN_UP | HB_BTN_HOME, 0); passes(3);
    CHECK(PADLED(8) == 2, "PATCH again: the upper manual's 16' at 4 (bottom teal: %u)", PADLED(8));
}

#define PADRGB(p) led_rgb[HB_LED_PAD(p)]
#define RGB_R(c) ((c) >> 16 & 255u)
#define RGB_G(c) ((c) >> 8 & 255u)
#define RGB_B(c) ((c) & 255u)
static void sc_padrgb(void)      /* a host with HB_PAD_RGB: B3's own colours, the bottom row as bright as the drawbar is out */
{
    uint32_t c, i, prev = 0;
    open_module();
    printf("[pad colours] B3's own: brown, white, blue; the bottom row brighter the further out; older hosts keep amber / teal\n");
    passes(3);
    for (c = 0; c < 16u; c++) CHECK((PADRGB(c) & 0xFF000000u) == 0x01000000u, "pad %u has a colour (%08x)", c, PADRGB(c));
    CHECK(RGB_R(PADRGB(0)) > RGB_B(PADRGB(0)) && RGB_R(PADRGB(0)) > RGB_G(PADRGB(0)), "16' top pad: brown (%06x)", PADRGB(0) & 0xFFFFFFu);
    CHECK(RGB_R(PADRGB(2)) > 0 && RGB_R(PADRGB(2)) == RGB_G(PADRGB(2)), "8' top pad: white (%06x)", PADRGB(2) & 0xFFFFFFu);
    CHECK(RGB_B(PADRGB(4)) > RGB_R(PADRGB(4)) && RGB_B(PADRGB(4)) > RGB_G(PADRGB(4)), "2 2/3' top pad: blue (%06x)", PADRGB(4) & 0xFFFFFFu);
    CHECK(RGB_R(PADRGB(8)) > RGB_R(PADRGB(0)), "the 16' out at 8: bottom brighter than top (%06x, %06x)", PADRGB(8) & 0xFFFFFFu, PADRGB(0) & 0xFFFFFFu);
    for (i = 0; i < 9u; i++) {
        P.db[0] = (uint8_t)i;
        passes(2);
        CHECK(i == 0u || RGB_R(PADRGB(8)) > prev, "16' at %u: bottom pad brighter than at %u (%u > %u)", i, i - 1u, RGB_R(PADRGB(8)), prev);
        CHECK(PADLED(8) == (i == 0u ? 0u : i <= 4u ? 2u : 1u), "and an older host still gets %u (dark / teal / amber)", PADLED(8));
        prev = RGB_R(PADRGB(8));
    }
    for (i = 0; i < 256u; i++) { led_state[i] = 0; led_rgb[i] = 0; }
    hb_module.draw(1); passes(1);
    CHECK(PADRGB(0) && PADRGB(8) && PADLED(0) == 1, "back from the module list: colour and amber / teal both again");
}

static void sc_faders(void)
{
    open_module();
    printf("[faders] a fader takes over once it reaches the value\n");
    passes(2);
    CHECK(P.db[8] == 0, "1' starts at 0");
    hb_module.midi(0xB0, 70, 127); passes(2);
    CHECK(P.db[8] == 0, "first reading only learns the place (db[8]=%u)", P.db[8]);
    hb_module.midi(0xB0, 70, 60); passes(2);
    CHECK(P.db[8] == 4, "fader 1 half way down pulls the 1' to 4 (db[8]=%u)", P.db[8]);
    hb_module.midi(0xB0, 71, 64); passes(2);
    hb_module.midi(0xB0, 71, 120); passes(2);
    CHECK(eq_p[0] > 18, "fader 2 up raises the equalizer's bass (eq %u)", eq_p[0]);
    hb_module.midi(0xB0, 1, 127); passes(2);
    CHECK(P.les == 2, "mod wheel up (CC 1 = 127): Leslie fast (%u)", P.les);
    hb_module.midi(0xB0, 1, 0); passes(2);
    CHECK(P.les == 1, "mod wheel down (CC 1 = 0): Leslie slow (%u)", P.les);
}

#endif /* BOARD_SMK37: pads, buttons, faders */

static void sc_outer(void)
{
    open_module();
    printf("[outer keys / MIDI in]\n");
    passes(2);
    hb_module.midi(0x90, 40, 100);          /* an outer key: C2 region, channel 1 */
    passes(40);
    CHECK(peak > 100, "an outer key's note sounds (peak %d)", peak);
    hb_module.midi(0x80, 40, 0);
    passes(400);
    CHECK(quiet(), "and ends");
    hb_module.midi(0xE0, 0, 64);            /* pitch bend: ignored */
    hb_module.midi(0xF8, 0, 0);             /* clock: ignored */
    passes(2);
    CHECK(1, "bend / clock ignored without a crash");
    peak = 0;
    play_fn(60, 100); passes(40);
    CHECK(peak > 100, "PLAY entry sounds a note (peak %d)", peak);
    play_fn(60, 0); passes(400);
    CHECK(quiet(), "PLAY entry's note ends");
#if BOARD_SMK37
    {
        uint32_t i, on = 0, off = 0;
        midi_n = 0;
        play_fn(62, 100); passes(2); play_fn(62, 0); passes(2);
        for (i = 0; i < midi_n && i < 170u; i++) {
            if (midi_log[i * 3] == 0x90u && midi_log[i * 3 + 1] == 62u && midi_log[i * 3 + 2] == 100u) on = 1;
            if (midi_log[i * 3] == 0x80u && midi_log[i * 3 + 1] == 62u) off = 1;
        }
        CHECK(on && off, "PLAY entry's note goes to MIDI out on the SMK-37, as the keys' do (on %u off %u)", on, off);
        passes(400);
    }
#endif
    ev(HB_EV_KEY_DOWN | 12, 90); passes(4);     /* a held key (F4 = 65) and the arpeggio on the same note */
    play_fn(65, 100); passes(4); play_fn(65, 0); passes(4);
    CHECK((pk_lo | pk_hi) != 0, "the arpeggio letting go of 65 leaves the held key's 65 sounding");
    ev(HB_EV_KEY_UP | 12, 0); passes(400);
    CHECK(quiet(), "and the key's note ends when it is let go");
}

#if BOARD_SMK37
static void sc_userpgm(void)   /* SEQ REC: store the sound in one of the user's programs */
{
    open_module();
    printf("[user programs] SEQ REC, then SEQ REC again stores\n");
    passes(2);
    ev(HB_EV_BTN_DOWN | HB_BTN_REC, 0); ev(HB_EV_BTN_UP | HB_BTN_REC, 0); passes(3);
    CHECK(sv_on == 1 && sv_slot >= 112u, "SEQ REC opens the save window on slot %u", sv_slot);
    CHECK(led_state[HB_BTN_REC] == 0 || led_state[HB_BTN_REC] == 1, "SEQ REC LED answers");
    ev(HB_EV_BTN_DOWN | HB_BTN_RIGHT, 0); ev(HB_EV_BTN_UP | HB_BTN_RIGHT, 0); passes(2);
    CHECK(sv_slot == 113u, "> picks the next slot (%u)", sv_slot);
    ev(HB_EV_BTN_DOWN | HB_BTN_REC, 0); ev(HB_EV_BTN_UP | HB_BTN_REC, 0); passes(3);
    CHECK(sv_on == 0 && user_pgm(113u) != 0, "SEQ REC again stores program 113 (%s)", user_pgm(113u) ? user_pgm(113u)->name : "none");
    passes(3);
    CHECK(bank_saves == 1u && bank_bytes == sizeof UPGM, "written to the module's own bank when quiet (%u save, %u bytes)", bank_saves, bank_bytes);
}
#else
/* ---- the FM-1 build: its 14 buttons, 7 knobs, key LEDs and MIDI, as B3 ORGAN's own FM-1 firmware has them */
static void press(uint32_t b) { ev(HB_EV_BTN_DOWN | b, 0); ev(HB_EV_BTN_UP | b, 0); passes(2); }

static void sc_buttons(void)
{
    uint32_t i;
    open_module();
    printf("[buttons] the FM-1's buttons, LEDs, knobs\n");
    passes(2);
    {
        uint32_t perc = P.perc, p3 = P.perc3, fast = P.fast, soft = P.soft, vup = P.vup, vlo = P.vlo, les = P.les, od = P.od, keys = P.keys;
        press(HB_BTN_ENV);  CHECK(P.perc != perc, "ENV toggles percussion on screen 1 (%u -> %u)", perc, P.perc);
        CHECK(led_state[HB_BTN_ENV] == P.perc, "ENV LED follows");
        press(HB_BTN_ARP);  CHECK(P.perc3 != p3, "ARP toggles the 2nd / 3rd (%u -> %u)", p3, P.perc3);
        press(HB_BTN_SEQ);  CHECK(P.fast != fast, "SEQ toggles fast / slow decay (%u -> %u)", fast, P.fast);
        press(HB_BTN_PLAY); CHECK(P.soft != soft, "PLAY toggles soft / normal (%u -> %u)", soft, P.soft);
        press(HB_BTN_FX);   CHECK(P.vup != vup, "FX toggles the upper vibrato (%u -> %u)", vup, P.vup);
        CHECK(led_state[HB_BTN_FX] == P.vup, "FX LED follows the screen's manual");
        press(HB_BTN_LFO);  CHECK(P.les == (les + 1u) % 3u, "LFO cycles the Leslie (%u -> %u)", les, P.les);
        CHECK(led_state[HB_BTN_LFO] == (P.les != 0), "LFO LED lit while the Leslie turns");
        press(HB_BTN_SEL);  CHECK(P.od != od, "SEL toggles the overdrive (%u -> %u)", od, P.od);
        CHECK(led_state[HB_BTN_SEL] == P.od, "SEL LED follows");
        press(HB_BTN_REC);  CHECK(P.keys == (keys + 1u) % 3u, "REC picks the keys' manual (%u -> %u)", keys, P.keys);
        CHECK(led_state[HB_BTN_REC] == (P.keys != 0), "REC LED lit off the upper manual");
        ev(HB_EV_ENC | HB_ENC_KNOB1, 1); passes(2);
        CHECK(screen == 1, "KNOB1 changes the screen to the lower manual (%u)", screen);
        perc = P.perc; vlo = P.vlo;
        press(HB_BTN_ENV); CHECK(P.perc == perc, "ENV does nothing off screen 1 (percussion stays %u)", P.perc);
        press(HB_BTN_FX);  CHECK(P.vlo != vlo, "FX toggles the lower manual's vibrato there (%u -> %u)", vlo, P.vlo);
        ev(HB_EV_ENC | HB_ENC_KNOB1, -1); passes(2);
    }
    {
        uint32_t o = (uint32_t)oct;
        press(HB_BTN_OCT_UP);
        CHECK((uint32_t)oct == o + 1u, "OCT+ shifts the octave (%u -> %d)", o, oct);
        CHECK(led_state[HB_BTN_OCT_UP] == 1, "OCT+ LED lit");
        press(HB_BTN_OCT_DOWN); press(HB_BTN_OCT_DOWN);
        CHECK(oct == -1 && led_state[HB_BTN_OCT_DOWN] == 1, "OCT- twice: octave %d, its LED lit", oct);
        press(HB_BTN_OCT_UP);
    }
    {
        uint32_t pgm = P.pgm, d = P.drv, r = P.rev, vt = P.vtype;
        ev(HB_EV_ENC | HB_ENC_PRESETS, 1); passes(2);
        CHECK(P.pgm != pgm, "PRESETS steps the program (%u -> %u)", pgm, P.pgm);
        ev(HB_EV_ENC | HB_ENC_SELECT, 1); passes(2);
        CHECK(sel[0] == 3, "SELECT picks the next drawbar (sel %u)", sel[0]);
        ev(HB_EV_ENC | HB_ENC_ALGORITHM, 2); passes(2);
        CHECK(P.db[3] == 2, "ALGORITHM raises the 4' drawbar to 2 (%u)", P.db[3]);
        ev(HB_EV_ENC | HB_ENC_KNOB2, 1); passes(2);
        CHECK(P.vtype == vt + 1u, "KNOB2 vibrato type %u -> %u", vt, P.vtype);
        ev(HB_EV_ENC | HB_ENC_KNOB3, 2); passes(2);
        CHECK(P.drv == d + 2u, "KNOB3 drive %u -> %u", d, P.drv);
        ev(HB_EV_ENC | HB_ENC_KNOB4, 1); passes(2);
        CHECK(P.rev != r, "KNOB4 reverb %u -> %u", r, P.rev);
    }
    ev(HB_EV_BTN_DOWN | HB_BTN_HOME, 0); ev(HB_EV_BTN_UP | HB_BTN_HOME, 0); passes(2);
    CHECK(1, "HOME reaches the module without a crash (the host's picker is on its 1.5 s hold)");
    /* every LED id the module sent is one the host has: buttons 0 .. 13, keys HB_LED_KEY(0 .. 26) = 14 .. 40; no SMK-37 id */
    for (i = 0; i < 256u; i++)
        if (led_state[i] && i > HB_LED_KEY(26)) { CHECK(0, "unexpected LED id %u lit", i); }
    CHECK(1, "LED ids are all the FM-1's");
}

static void sc_keyleds(void)
{
    uint32_t k;
    open_module();
    printf("[key LEDs] each of the 27 keys lights its own LED while held\n");
    passes(2);
    for (k = 0; k < 27u; k += 13u) {
        ev(HB_EV_KEY_DOWN | k, 100); passes(3);
        CHECK(led_state[HB_LED_KEY(k)] == 1, "key %u lights LED %u", k, HB_LED_KEY(k));
        ev(HB_EV_KEY_UP | k, 0); passes(3);
        CHECK(led_state[HB_LED_KEY(k)] == 0, "and it goes out");
    }
    ev(HB_EV_KEY_DOWN | 26, 0); passes(30);
    CHECK(asked_note == 53u + 26u && asked_k == 26u, "the top key G5 asks the host for note %u (key %u)", asked_note, asked_k);
    ev(HB_EV_KEY_UP | 26, 0); passes(3);
    ev(HB_EV_KEY_DOWN | 0, 0); passes(30);
    CHECK(asked_note == 53u && asked_k == 0u, "the bottom key F3 asks for note %u (key %u)", asked_note, asked_k);
    ev(HB_EV_KEY_UP | 0, 0); passes(3);
}

static void sc_save_window(void)    /* SAVE, PRESETS picks the slot, SAVE stores: the user's programs 112 .. 127 */
{
    open_module();
    printf("[user programs] SAVE, the PRESETS knob, SAVE stores\n");
    passes(2);
    press(HB_BTN_SAVE);
    CHECK(sv_on == 1 && sv_slot >= 112u, "SAVE opens the save window on slot %u", sv_slot);
    ev(HB_EV_ENC | HB_ENC_PRESETS, 1); passes(2);
    CHECK(sv_slot == 113u, "PRESETS picks the next slot (%u)", sv_slot);
    press(HB_BTN_SAVE); passes(3);
    CHECK(sv_on == 0 && user_pgm(113u) != 0, "SAVE again stores program 113 (%s)", user_pgm(113u) ? user_pgm(113u)->name : "none");
    passes(3);
    CHECK(bank_saves == 1u && bank_bytes == sizeof UPGM, "written to the module's own bank when quiet (%u save, %u bytes)", bank_saves, bank_bytes);
}

static void sc_midi_in(void)        /* USB / TRS MIDI: channel 1 upper, 2 lower, 3 pedal; programs and controllers */
{
    uint32_t i;
    open_module();
    printf("[MIDI in] channels, program change, controllers\n");
    passes(2);
    for (i = 0; i < 3u; i++) {
        peak = 0;
        hb_module.midi(0x90u | i, i == 2u ? 40u : 60u, 100); passes(40);
        CHECK(peak > 100, "channel %u note sounds (%s manual, peak %d)", i + 1u, i == 0u ? "upper" : i == 1u ? "lower" : "pedal", peak);
        hb_module.midi(0x80u | i, i == 2u ? 40u : 60u, 0); passes(400);
        CHECK(quiet(), "and ends");
    }
    hb_module.midi(0xC0, 10, 0); passes(2);
    CHECK(P.pgm == 11u, "program change 10 selects program 11 (%u)", P.pgm);
    hb_module.midi(0xB0, 70, 127); passes(2);                       /* setBfree: 127 is pushed in (0), 0 pulled out (8) */
    CHECK(P.db[0] == 0, "CC 70 = 127 on channel 1 pushes the upper 16' in (%u)", P.db[0]);
    hb_module.midi(0xB1, 70, 127); passes(2);
    CHECK(P.dbl[0] == 0, "CC 70 on channel 2 is the lower manual's 16' (%u)", P.dbl[0]);
    hb_module.midi(0xB2, 72, 64); passes(2);
    CHECK(P.dbp[1] != 8 && P.dbp[1] != 0, "CC 72 on channel 3 is the pedal's 8' (%u)", P.dbp[1]);
    hb_module.midi(0xB0, 11, 20); passes(2);
    CHECK(P.swell == 20u, "CC 11 sets the swell (%u)", P.swell);
    hb_module.midi(0xB0, 1, 127); passes(2);
    CHECK(P.les == 2, "mod wheel CC 1 = 127: Leslie fast (%u)", P.les);
    hb_module.midi(0xB0, 123, 0); passes(2);
    CHECK(1, "all notes off reaches the organ");
}
#endif /* BOARD_SMK37 */

static void sc_nonote(void)
{
    uint32_t i, any = 0;
    key_note_mode = 1;
    open_module();
    printf("[HB_NO_NOTE] the host takes the key (PLAY's arpeggio)\n");
    passes(2);
    ev(HB_EV_KEY_DOWN | 12, 90); passes(30);
    CHECK(peak == 0, "the key plays nothing (peak %d)", peak);
    for (i = 0; i < midi_n && i < 170u; i++) if ((midi_log[i * 3] & 0xF0u) == 0x90u) any = 1;
    CHECK(!any, "and sends no MIDI");
    ev(HB_EV_KEY_UP | 12, 0); passes(5);
    CHECK(quiet(), "key up leaves nothing stuck");
}

static void sc_board(void)
{
    int rc;
    printf("[board] one module, either board\n");
    board = HB_BOARD_FM1;
    rc = open_module();
    CHECK(rc == 0 && !b3_smk, "init accepts an FM-1 and runs its way (%d)", rc);
    board = HB_BOARD_SMK37;
    rc = open_module();
    CHECK(rc == 0 && b3_smk, "init accepts an SMK-37 and runs its way (%d)", rc);
    board = BOARD_SMK37 ? HB_BOARD_SMK37 : HB_BOARD_FM1;     /* (back to the board of this run) */
}

static void sc_save(void)     /* arg: writes settings to a file, a second run loads them */
{
    FILE *f;
    open_module();
    printf("[settings] change, wait, save\n");
    passes(2);
    P.db[0] = 3; P.perc = 1; P.les = 2; oct = 1;
    passes(1);
    fake_ms += 3000;
    passes(3);
    CHECK(save_calls >= 1u, "saved after 2 s of quiet (%u saves, %u bytes)", save_calls, saved_n);
    CHECK(saved_n <= 240u, "record fits the host's 240 bytes (%u)", saved_n);
    f = fopen(load_file, "wb");
    if (f) { uint8_t hdr[4] = {(uint8_t)saved_n, (uint8_t)(saved_n >> 8), 0, 0}; fwrite(hdr, 1, 4, f); fwrite(saved, 1, saved_n, f); fclose(f); }
}
static void sc_load(void)
{
    open_module();
    printf("[settings] reload after a power-off\n");
    CHECK(P.db[0] == 3 && P.perc == 1 && P.les == 2 && oct == 1, "restored (db0 %u perc %u les %u oct %d)", P.db[0], P.perc, P.les, oct);
}

static void sc_hash(void)     /* the same playing on one core and two: the sound is the same */
{
    uint32_t k;
    open_module();
    for (k = 0; k < 6u; k++) ev(HB_EV_KEY_DOWN | (2u * k + 3u), 100);
    passes(60);
#if BOARD_SMK37
    ev(HB_EV_BTN_DOWN | HB_BTN_SAVE, 0); ev(HB_EV_BTN_UP | HB_BTN_SAVE, 0);
#else
    ev(HB_EV_BTN_DOWN | HB_BTN_LFO, 0); ev(HB_EV_BTN_UP | HB_BTN_LFO, 0);
#endif
    passes(60);
    printf("HASH %08x peak %d c1 jobs %d\n", out_hash, peak, c1_jobs);
}

static int same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
int main(int argc, char **argv)
{
    const char *sc = argc > 1 ? argv[1] : "basic";
    if (argc > 2) load_file = argv[2];
    if (getenv("C1")) c1_enable = atoi(getenv("C1"));
    if (same(sc, "basic")) sc_basic();
    else if (same(sc, "chord")) sc_chord();
    else if (same(sc, "buttons")) sc_buttons();
    else if (same(sc, "outer")) sc_outer();
    else if (same(sc, "nonote")) sc_nonote();
#if BOARD_SMK37
    else if (same(sc, "pads")) sc_pads();
    else if (same(sc, "faders")) sc_faders();
    else if (same(sc, "padlights")) sc_padlights();
    else if (same(sc, "padrgb")) sc_padrgb();
    else if (same(sc, "userpgm")) sc_userpgm();
#else
    else if (same(sc, "keyleds")) sc_keyleds();
    else if (same(sc, "userpgm")) sc_save_window();
    else if (same(sc, "midi")) sc_midi_in();
#endif
    else if (same(sc, "board")) sc_board();
    else if (same(sc, "save")) sc_save();
    else if (same(sc, "load")) sc_load();
    else if (same(sc, "cores")) sc_hash();
    if (fails) printf("== %d FAILED\n", fails);
    return fails != 0;
}
