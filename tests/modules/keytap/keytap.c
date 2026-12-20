/* SPDX-License-Identifier: GPL-3.0-only */
/* KEYTAP: a test module (tests/smk_test.py) that logs which way each note reaches it: "keytap note" (note(): ch << 8 |
 * key), "keytap midi" (midi(): status << 8 | note). Built twice: KEYTAP has no panel (the host plays its keys), KEYTAP2
 * (KT_PANEL) plays its own keys with an OCTAVE of its own and asks the host for each key's note (HB_F_ASK,
 * "keytap key": the note it got), but never tells the host its octave (no hb_key0), as an add-on built that way. */
#include "hb_module.h"

static const hb_host_t *H;
static int32_t oct;

static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    if (vel)
        H->log_u32("keytap note", ch << 8 | key);
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if ((st & 0xF0u) == 0x90u && d2)
        H->log_u32("keytap midi", st << 8 | d1);
}
static void cc(uint32_t ch, uint32_t num, uint32_t val) { (void)ch; (void)num; (void)val; }
static void render(int32_t *out, uint32_t n) { (void)out; (void)n; }
static void draw(uint32_t full) { (void)full; }
static void release(void) {}

#if KT_PANEL
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev), n;
    switch (HB_EV_KIND(ev)) {
    case HB_EV_BTN_DOWN:
        if (id == HB_BTN_OCT_DOWN && oct > -2) oct--;
        if (id == HB_BTN_OCT_UP && oct < 2) oct++;
        break;
    case HB_EV_KEY_DOWN:
        if (id < 27u && (n = hb_key_note(H, (uint32_t)(53 + 12 * oct) + id, id, arg > 0 ? (uint32_t)arg : 100u)) != HB_NO_NOTE)
            H->log_u32("keytap key", n);
        break;
    case HB_EV_KEY_UP:
        if (id < 27u) hb_key_note(H, (uint32_t)(53 + 12 * oct) + id, id, 0);
        break;
    default: break;
    }
}
#define KT_NAME "KEYTAP2"
#define KT_FLAGS (HB_F_PANEL | HB_F_ASK)
#else
static void ui(uint32_t ev, int32_t arg) { (void)ev; (void)arg; }
#define KT_NAME "KEYTAP"
#define KT_FLAGS 0
#endif

static int init(const hb_host_t *h)
{
    H = h;
    oct = 0;
    return 0;
}

HB_DESC = {HB_ABI, KT_NAME, init, release, note, cc, render, ui, draw, 0, 0, KT_FLAGS, midi};
