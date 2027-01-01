/* SPDX-License-Identifier: GPL-3.0-only */
/* HYP-1: RedtailWorks' hypnotic techno and acid machine (github.com/RustyPawz/fm1-HYP1, 1.5.83 825bf72; a fork of Charles
 * Vestal's AMB-1, its files in hyp/ unchanged but for RAM, see take.py) as a fm1-dock module: a breathing pad, a deep
 * drone, a generative 303 line and grain over drums you sequence, ten pieces, FX on the keys. Its app on fm1-dock's host
 * (hyp_platform.inc: fm1-base's platform calls); its engine renders in the host's audio interrupt, as on fm1-base (one
 * core), with the FPU as fm1-base builds it (module.cfg). HOME held 1.5 s alone opens fm1-dock's module list. */
#include "hyp_platform.inc"
#include "app.c"

static int32_t hyp_buf[2u * APP_BLOCK];
static void hyp_render(int32_t *out, uint32_t n)
{
    uint32_t t0 = H->ticks(), i;
    if (n != APP_BLOCK)
        return;
    app_render(hyp_buf, n, 4096u);          /* (the host applies MASTER) */
    for (i = 0; i < 2u * n; i++) {          /* fm1-base's 24 bits into the host's Q15, added */
        int32_t v = out[i] + (hyp_buf[i] >> 8);
        out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
    }
    hyp_load = (H->ticks() - t0) * 100u / (5805u * 24u);
    if (hyp_load >= 100u)
        hyp_xruns++;
}

static void hyp_ui(uint32_t ev, int32_t arg) { hbf_event(ev, arg); }
/* at once, by its own reader, within its drawing too (HB_F_DRAW_MIDI: it draws, loads and saves nothing) */
static void hyp_midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (rm.on)
        hbf_midi(st, d1, d2);               /* its remote mode: the browser's lights, which rm_tick reads, not midi_in */
    else
        hbf_play(st, d1, d2, midi_in);
}
static void hyp_note(uint32_t ch, uint32_t key, uint32_t vel) { hyp_midi(0x90u | (ch & 15u), key, vel); }
static void hyp_cc(uint32_t ch, uint32_t num, uint32_t val) { hyp_midi(0xB0u | (ch & 15u), num, val); }

/* back from the module list: the whole screen and the lights again, the page, the piece and the music as they were.
 * Not ui_init (app_ui_init): HYP-1's replays the boot cards and starts the music; this is its own full redraw, as a
 * new theme or leaving the remote has it (ui.c) */
static void hyp_redraw(void)
{
    ui.btn = plat_buttons();                /* what's held now (HOME) does nothing when let go */
    ui.keys = plat_keys();
    ui.btn_used = ui.btn;
    ui.shift_keys = ui.keys;
    if (ui.splash)
        draw_splash();
    else if (rm.on)
        rm_draw();
    else {
        ui.sig[0] = ui.sig[1] = ui.sig[2] = 0;
        lcd_fill(0, 0, 240, 240, K_BG);
    }
    hyp_lights(1);
}

static uint32_t hyp_last_frame;
static void hyp_draw(uint32_t full)
{
    if (full)
        hyp_redraw();
    if (H->ms() - hyp_last_frame >= 16u) {  /* ~60 frames a second at most, input in between (fm1-base's loop) */
        hyp_last_frame = H->ms();
        app_frame();
    } else {
        app_input_only();
    }
}

static int hyp_init(const hb_host_t *h)
{
    H = h;
    app_init();
    app_ui_init();
    hyp_lights(1);
    H->log("hyp: HYP-1 (RustyPawz/fm1-HYP1 1.5.83)");
    return 0;
}

static void hyp_release(void) { app_panic(); }

HB_DESC = {HB_ABI, "HYP-1", hyp_init, hyp_release, hyp_note, hyp_cc, hyp_render, hyp_ui, hyp_draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_DRAW_MIDI, hyp_midi};
