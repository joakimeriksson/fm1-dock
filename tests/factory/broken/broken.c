/* SPDX-License-Identifier: GPL-3.0-only */
/* A synth broken on purpose, one bug at a time (module.cfg's cflags pick it): tools/check_module.py must fail each,
 * naming the cause. The module factory's Phase 1 acceptance (tests/factory/broken/README.md).
 *   BUG_NAN       a level computed as inf * 0 at a note of velocity 100: NaN reaches the int it is mixed as
 *   BUG_OVERFLOW  the mix scaled by 64 and never clamped: far beyond full scale
 *   BUG_STUCK     note off ignored: the note never stops */
#include "hb_module.h"

static const hb_host_t *H;
#define NV 4u
static struct { uint32_t inc, ph; int32_t gate, amp; uint8_t note; } voice[NV];
#ifdef BUG_NAN
static float level[NV];
#endif

static int32_t tri(uint32_t ph) { int32_t x = (int32_t)(ph >> 16) - 32768; return (x < 0 ? -x : x) * 2 - 32767; }

static void render(int32_t *out, uint32_t n)
{
    for (uint32_t v = 0; v < NV; v++) {
        if (!voice[v].amp && !voice[v].gate) continue;
        for (uint32_t i = 0; i < n; i++) {
            int32_t g = voice[v].gate, s;
            voice[v].amp += voice[v].amp < g ? 1 : voice[v].amp > g ? -1 : 0;
            voice[v].ph += voice[v].inc;
            s = (tri(voice[v].ph) * voice[v].amp) >> 15;
#ifdef BUG_NAN
            s = (int32_t)((float)s * level[v]);
#endif
#ifdef BUG_OVERFLOW
            s *= 64;
#endif
            out[2u * i] += s;
            out[2u * i + 1u] += s;
        }
    }
}

static void note(uint32_t ch, uint32_t key, uint32_t vel)
{
    uint32_t v;
    (void)ch;
    if (key > 127u) return;
    if (!vel) {
#ifndef BUG_STUCK
        for (v = 0; v < NV; v++) if (voice[v].note == key) voice[v].gate = 0;
#endif
        return;
    }
    for (v = 0; v < NV - 1u && voice[v].gate; v++) {}
    voice[v].note = (uint8_t)key;
    voice[v].inc = (uint32_t)(8372u * 97391u) >> (10u - key / 12u);   /* ~C9 >> octaves: pitch only roughly */
    voice[v].gate = (int32_t)(vel * 60u);
#ifdef BUG_NAN
    {
        volatile float zero = (float)vel - 100.0f;          /* 0 at velocity 100 */
        level[v] = (1.0f / zero) * zero;                    /* inf * 0 = NaN */
    }
#endif
}

static void cc(uint32_t ch, uint32_t num, uint32_t val)
{
    (void)ch; (void)val;
    if (num == 123u) for (uint32_t v = 0; v < NV; v++) voice[v].gate = 0;    /* all notes off: right in every variant */
}
static void ui(uint32_t ev, int32_t arg) { (void)ev; (void)arg; }
static void draw(uint32_t full) { if (full) H->fill(0, HB_TOP, 240, 240 - HB_TOP, 0); }
static int init(const hb_host_t *h) { H = h; return 0; }
static void release(void) { for (uint32_t v = 0; v < NV; v++) voice[v].gate = voice[v].amp = 0; }

HB_DESC = {HB_ABI, "BROKEN", init, release, note, cc, render, ui, draw, 0, 0, 0, 0};
