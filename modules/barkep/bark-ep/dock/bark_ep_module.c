/* SPDX-License-Identifier: GPL-3.0-only */
/* Bark EP module entry point for fm1-dock (HB_ABI = 2). */
#define RH_CC_EN 0
#include "bark-ep.c"

FR_COLD static uint32_t dock_key_vel_get(uint32_t k)
{
    uint32_t touch = kv_touch();
    if (touch == KV_FIXED || k >= KV_NK)
        return set.key_vel;
    if (dock_key_vel[k] > 0) {
        uint32_t v = dock_key_vel[k];
        uint32_t out = kv_vmap(kv_upow(((v - 1u) * 32768u + 63u) / 126u, touch), set.key_vel);
        if (kvm.ctx_have && fm1_ms - kvm.ctx_t <= KV_CTX_MS)
            kvm.ctx_q8 = (uint32_t)((int32_t)kvm.ctx_q8 + ((int32_t)(out << 8) - (int32_t)kvm.ctx_q8) / 4);
        else
            kvm.ctx_q8 = out << 8;
        kvm.ctx_have = 1;
        kvm.ctx_t = fm1_ms;
        return out;
    }
    return kv_vel(k);
}

static int32_t dock_last_k0 = -1;

static void dock_key0_sync(void)
{
    int32_t k0 = 53 + 12 * (int32_t)set.oct + (int32_t)set.sc_trans;
    if (k0 < 0) k0 = 0;
    else if (k0 > 127) k0 = 127;
    if (k0 != dock_last_k0) {
        hb_key0(H, (uint32_t)k0);
        dock_last_k0 = k0;
    }
}

FR_COLD static int mod_init(const hb_host_t *h)
{
    H = h;
    dock_led_lit = 0;
    dock_last_k0 = -1;
    memset(dock_key_vel, 0, sizeof dock_key_vel);
    if (HB_HOST_HAS(H, sense_set))
        H->sense_set(1u, 1u, 70u, KV_CEIL);
    app_init();
    dock_key0_sync();
    return 0;
}

FR_COLD static void mod_release(void)
{
    eng_q(EV_ALL_OFF, 0, 0);
    fm1_in.notes = 0;
    fm1_in.buttons = 0;
}

/* MIDI is played now, not in the main loop's next pass: a whole screen may be drawn before that (HB_F_DRAW_MIDI: the host
 * hands it over while it sends to the screen too). Never within itself */
static void midi_now(uint32_t st, uint32_t d1, uint32_t d2)
{
    static uint8_t in;
    hbf_midi(st, d1, d2);
    if (in) return;
    in = 1;
    midi_in();
    in = 0;
}

static void mod_note(uint32_t ch, uint32_t key, uint32_t vel)
{
    midi_now((vel ? 0x90u : 0x80u) | (ch & 15u), key & 127u, vel & 127u);
}

static void mod_cc(uint32_t ch, uint32_t num, uint32_t val)
{
    midi_now(0xB0u | (ch & 15u), num & 127u, val & 127u);
}

static void mod_midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    midi_now(st, d1, d2);
}

static void mod_render(int32_t *out, uint32_t n)
{
    app_audio(out, n);
}

static void mod_ui(uint32_t ev, int32_t arg)
{
    if (HB_EV_KIND(ev) == HB_EV_KEY_DOWN) {
        uint32_t id = HB_EV_ID(ev);
        if (id < 27u) {
            hb_key_sense_t ks;
            if (id < KV_NA && HB_HOST_HAS(H, key_sense) && H->key_sense(id, &ks) == 0 && ks.dland > 0) {
                kv.raw[id] = ks.dland;
                kv.ready |= 1u << id;
                dock_key_vel[id] = 0;
            } else {
                dock_key_vel[id] = (uint8_t)(arg > 0 && arg <= 127 ? arg : 0);
            }
        }
    }
    hbf_event(ev, arg);
}

static void mod_draw(uint32_t full)
{
    if (full) ui_draw_page_change();
    app_step();
    dock_key0_sync();
}

#ifndef HB_F_DRAW_MIDI
#define HB_F_DRAW_MIDI 0u                       /* (an older fm1-dock's header) */
#endif
__attribute__((section(".hb_desc"), used))
const hb_module_t hb_module = {
    .abi = HB_ABI,
    .name = "BARK-EP",
    .init = mod_init,
    .release = mod_release,
    .note = mod_note,
    .cc = mod_cc,
    .render = mod_render,
    .ui = mod_ui,
    .draw = mod_draw,
    .params = 0,
    .n_params = 0,
    .flags = HB_F_SCREEN | HB_F_PANEL | HB_F_DRAW_MIDI,   /* (MIDI, the clock in its place among the notes) */
    .midi = mod_midi,
};
