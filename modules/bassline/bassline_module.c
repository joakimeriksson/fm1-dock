/* SPDX-License-Identifier: GPL-3.0-only */
/* BASSLINE: Mighty-stack444's BASSLINE (github.com/Mighty-stack444/Bassline-fm1, 0.2 622d011; its files in bassline/
 * unchanged, see take.py), bass lines for the FM-1, as a fm1-dock module: ten basses played one note at a time with
 * glide and legato, shaped and bent live, a loop of 1 to 8 bars recorded live or step by step, a chord progression lit
 * on the keys, a bass arpeggiator and chord suggestions. Its app on fm1-dock's host (bassline_platform.inc: its
 * platform calls); its engine renders in the host's audio interrupt, as on its own firmware (one core), with the FPU
 * as BASSLINE builds it (module.cfg). BASSLINE grew from FoMni: this is modules/fomni/fomni_module.c's frame. HOME held
 * 1.5 s alone opens fm1-dock's module list. */
#include "bassline_platform.inc"
#include "project.c"
#include "ui.c"

#define OM_BLOCK 256u
static int32_t om_buf[2u * OM_BLOCK];
static void bassline_render(int32_t *out, uint32_t n)
{
    uint32_t t0 = H->ticks(), i;
    if (n != OM_BLOCK)
        return;
    om_render(om_buf, n, 4096u);            /* (the host applies MASTER) */
    for (i = 0; i < 2u * n; i++) {          /* BASSLINE's 24 bits into the host's Q15, added */
        int32_t v = out[i] + (om_buf[i] >> 8);
        out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
    }
    om_load = (H->ticks() - t0) * 100u / (5805u * 24u);
}

static void bassline_ui(uint32_t ev, int32_t arg) { hbf_event(ev, arg); }
/* at once, by its own reader, within its drawing too (HB_F_DRAW_MIDI: it draws, loads and saves nothing) */
static void bassline_midi(uint32_t st, uint32_t d1, uint32_t d2) { hbf_play(st, d1, d2, midi_in); }
static void bassline_note(uint32_t ch, uint32_t key, uint32_t vel) { bassline_midi(0x90u | (ch & 15u), key, vel); }
static void bassline_cc(uint32_t ch, uint32_t num, uint32_t val) { bassline_midi(0xB0u | (ch & 15u), num, val); }

static uint32_t om_last_frame;
static void bassline_draw(uint32_t full)
{
    if (full) {                             /* (back from the module list: the whole screen and the lights again) */
        ui_init();
        om_lights(1);
    }
    if (H->ms() - om_last_frame >= 16u) {   /* ~60 frames a second at most, input in between (its main loop) */
        om_last_frame = H->ms();
        ui_frame();
    } else {
        ui_input_only();
    }
}

static int bassline_init(const hb_host_t *h)
{
    H = h;
    om_init();
    project_load();                         /* defaults when nothing (or another format) is saved */
    project_apply();
    ui_init();
    om_lights(1);
    H->log("bassline: BASSLINE (Mighty-stack444/Bassline-fm1 0.2 622d011)");
    return 0;
}

static void bassline_release(void)
{
    om_play(0, 0, 0);
    om_panic();
}

HB_DESC = {HB_ABI, "BASSLINE", bassline_init, bassline_release, bassline_note, bassline_cc, bassline_render,
           bassline_ui, bassline_draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_DRAW_MIDI, bassline_midi};
