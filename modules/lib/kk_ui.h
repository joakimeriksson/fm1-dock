/* SPDX-License-Identifier: GPL-3.0-only */
/* KLINGKLANG's shared panel: a header (the instrument, the patch, the page), four values a page on KNOB1..4,
 * the way fm1-dock's ARP 2600 draws them. Main loop only. Patches are structs of uint8_t fields, so a page is
 * four (name, offset, range, how to show it) rows. */
#ifndef KK_UI_H
#define KK_UI_H
#include <stdint.h>
#include "hb_module.h"

#define KK_BLACK 0u
#define KK_WHITE 0xFFFFu
#define KK_GREY HB_RGB(110, 110, 110)
#define KK_DIM HB_RGB(48, 48, 52)
#define KK_RED HB_RGB(230, 30, 30)              /* the pack's colour: red on black, as the Kling Klang panels */

enum { KK_NUM, KK_NAMES, KK_TIME, KK_SIGNED, KK_ONOFF };
typedef struct {
    const char *name;
    uint8_t off, lo, hi, kind;
    const char *const *names;                   /* KK_NAMES: names[v - lo]; KK_SIGNED: names[0] a unit or 0 */
    int8_t zero;                                /* KK_SIGNED: the value shown as 0 */
} kk_prm_t;
#define KK_OFF(type, f) ((uint8_t)__builtin_offsetof(type, f))

static char *kk_put_u(char *p, uint32_t v)
{
    char t[11];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}
static char *kk_put_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *kk_put_i(char *p, int32_t v, int plus)
{
    if (v < 0) { *p++ = '-'; v = -v; } else if (v > 0 && plus) *p++ = '+';
    return kk_put_u(p, (uint32_t)v);
}
static void kk_note_name(char *d, uint32_t n)
{
    static const char *const N[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    char *p = kk_put_s(d, N[n % 12u]);
    kk_put_i(p, (int32_t)(n / 12u) - 1, 0);
}
/* a time knob 0..100 (1 ms .. 10 s, as kk_ms_of) as text */
static void kk_time_text(char *d, uint32_t v)
{
    uint32_t ms = 1u, k;
    char *p = d;
    for (k = 0; k < v / 8u; k++) ms = ms * 2u + ms / 8u;
    ms += ms * (v % 8u) / 11u;
    if (ms >= 1000u) { p = kk_put_u(p, ms / 1000u); *p++ = '.'; p = kk_put_u(p, ms / 100u % 10u); kk_put_s(p, " s"); }
    else { p = kk_put_u(p, ms); kk_put_s(p, " ms"); }
}
static void kk_value_text(char *d, const kk_prm_t *q, uint32_t v)
{
    switch (q->kind) {
    case KK_NAMES: kk_put_s(d, q->names[v - q->lo]); break;
    case KK_ONOFF: kk_put_s(d, v ? "ON" : "OFF"); break;
    case KK_TIME: kk_time_text(d, v); break;
    case KK_SIGNED: { char *p = kk_put_i(d, (int32_t)v - q->zero, 1); if (q->names) kk_put_s(p, q->names[0]); break; }
    default: kk_put_u(d, v); break;
    }
}

/* the header: the instrument (red), the patch, the page; 44 rows */
static void kk_head(const hb_host_t *H, const char *instr, const char *patch, const char *slot, const char *page)
{
    H->fill(0, 0, 240, 44, KK_BLACK);
    H->text(4, 2, 116, 0, instr, KK_RED, 0);
    H->text(120, 2, 116, 0, patch, KK_WHITE, 2);
    H->text(4, 22, 170, 0, page, KK_GREY, 0);
    H->text(176, 22, 60, 0, slot, KK_GREY, 2);
    H->fill(0, 43, 240, 1, KK_DIM);
}
/* four values in columns, drawn when they change (drawn[]: ~0u to force) */
static void kk_params(const hb_host_t *H, const kk_prm_t *prm, const uint8_t *base, uint32_t *drawn, int32_t y)
{
    uint32_t k;
    for (k = 0; k < 4u; k++) {
        const kk_prm_t *q = &prm[k];
        int32_t x = 4 + (int32_t)k * 59, w;
        uint32_t v;
        char d[16];
        if (!q->name) {
            if (drawn[k] != 0xFFFFFFFEu) { H->fill(x, y, 56, 64, KK_BLACK); drawn[k] = 0xFFFFFFFEu; }
            continue;
        }
        v = base[q->off];
        if (v == drawn[k]) continue;
        drawn[k] = v;
        kk_value_text(d, q, v);
        H->fill(x, y, 56, 64, KK_BLACK);
        H->text(x, y, 56, 0, q->name, KK_GREY, 1);
        H->text(x, y + 22, 56, 0, d, KK_WHITE, 1);
        w = (int32_t)((v - q->lo) * 52u / (q->hi - q->lo ? (uint32_t)(q->hi - q->lo) : 1u));
        H->fill(x + 2, y + 48, 52, 6, KK_DIM);
        H->fill(x + 2, y + 48, w, 6, KK_RED);
    }
}
/* a knob turned on a value: clamped to its range; a short range (a switch, a few names) a step a detent */
static void kk_turn(const kk_prm_t *q, uint8_t *base, int32_t arg)
{
    int32_t v;
    if (!q->name) return;
    if (q->hi - q->lo <= 12) arg = arg > 0 ? 1 : arg < 0 ? -1 : 0;
    v = (int32_t)base[q->off] + arg;
    base[q->off] = (uint8_t)(v < q->lo ? q->lo : v > q->hi ? q->hi : v);
}
/* ---- the controls by the names on the board: an SMK-37 prints other names on the FM-1's buttons and knobs */
static uint32_t kk_smk37(const hb_host_t *H) { return HB_HOST_HAS(H, board) && H->board == HB_BOARD_SMK37; }
#define KK_ENC 0x80u                            /* kk_name(H, HB_ENC_x | KK_ENC): an encoder's name */
static const char *kk_name(const hb_host_t *H, uint32_t id)
{
    static const char *const BTN_FM1[14] = {"OCT-", "OCT+", "FX", "SEL", "ENV", "LFO", "EDIT", "GLO", "HOME",
        "SAVE", "ARP", "SEQ", "PLAY", "REC"};
    static const char *const BTN_SMK[14] = {"OCT-", "OCT+", "FX", "SCALE", "CHORD", "N.REPEAT", "PARA", "GLOBE",
        "PATCH", "BT", "ARP", "SEQ", "PLAY", "REC"};
    static const char *const ENC_FM1[7] = {"SELECT", "ALGORITHM", "KNOB1", "KNOB2", "KNOB3", "KNOB4", "PRESETS"};
    static const char *const ENC_SMK[7] = {"K2", "K3", "K5", "K6", "K7", "K8", "K4"};
    uint32_t smk = kk_smk37(H);
    if (id & KK_ENC) { id &= 0x7Fu; return id < 7u ? (smk ? ENC_SMK : ENC_FM1)[id] : "?"; }
    return id < 14u ? (smk ? BTN_SMK : BTN_FM1)[id] : "?";
}
static int32_t kk_text_w(const hb_host_t *H, const char *s)
{
    int32_t n = 0;
    if (HB_HOST_HAS(H, text_w)) return H->text_w(0, s);
    while (*s++) n += 7;
    return n;
}
/* what the buttons do, as "EDIT OSC  GLO FILTER ...": the control's name white (red when lit[i]), what it does
 * grey, wrapped onto rows of 18 from y; the rows from y to y_end cleared first */
typedef struct { uint8_t id; const char *what; } kk_key_t;
static void kk_keys(const hb_host_t *H, int32_t y, int32_t y_end, const kk_key_t *k, uint32_t n, uint32_t lit)
{
    int32_t x = 4;
    uint32_t i;
    H->fill(0, y, 240, y_end - y, KK_BLACK);
    for (i = 0; i < n; i++) {
        const char *nm = kk_name(H, k[i].id);
        int32_t wn = kk_text_w(H, nm), ww = k[i].what ? kk_text_w(H, k[i].what) : 0, w = wn + (ww ? 5 + ww : 0);
        if (x > 4 && x + w > 236) { x = 4; y += 18; }
        if (y + 16 > y_end) return;
        H->text(x, y, wn, 0, nm, lit >> i & 1u ? KK_RED : KK_WHITE, 0);
        if (ww) H->text(x + wn + 5, y, ww, 0, k[i].what, KK_GREY, 0);
        x += w + 12;
    }
}
/* the panel's lights: each button that does something here glows (the host's dim light: what can be pressed), those
 * in btn_lit lit (the page shown, PLAY running, ...); a note key glows while its note sounds (keys: bit k, key k), from
 * the keys, a sequence or a song alike. SEL and HOME are the host's. Set again every draw: in a pack another part (or
 * the tracker) had them before */
#define KK_B(b) (1u << (b))
static void kk_leds(const hb_host_t *H, uint32_t btn_use, uint32_t btn_lit, uint32_t keys)
{
    uint32_t i;
    for (i = 0; i < 14u; i++)
        if (i != HB_BTN_SEL && i != HB_BTN_HOME)
            H->led(i, btn_lit >> i & 1u ? 1u : btn_use >> i & 1u ? 2u : 0u);
    for (i = 0; i < 27u; i++)
        H->led(HB_LED_KEY(i), keys >> i & 1u ? 2u : 0u);
}
/* the key a note sounds on (bit k of the 27), base the first key's note; 0: off the keys */
static uint32_t kk_key_bit(int32_t note, int32_t base)
{
    return note >= base && note < base + 27 ? 1u << (note - base) : 0u;
}
static uint32_t kk_clamp(int32_t v, int32_t lo, int32_t hi) { return (uint32_t)(v < lo ? lo : v > hi ? hi : v); }
static uint32_t kk_wrap(int32_t v, int32_t n) { return (uint32_t)(((v % n) + n) % n); }

#endif
