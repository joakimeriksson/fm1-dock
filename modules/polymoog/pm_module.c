/* SPDX-License-Identifier: GPL-3.0-only */
/* POLYMOOG: KLINGKLANG's Polymoog 203a as a fm1-dock module (pm_engine.c, pm_presets.h).
 *
 *   Keys          play, six notes at once, velocity sensitive (the keys' force where the board senses it)
 *   PRESETS       the patch (factory 1-12, USER 1-4, then factory 13-14)
 *   EDIT          OSCILLATORS, FILTER, MODULATION in turn; ENV: LOUDNESS, FILTER CONTOUR; GLO: RESONATORS;
 *                 FX: ENSEMBLE. KNOB1..4 turn the page's four values
 *   OCT- / OCT+   the keys' octave; SAVE: the patch into a USER slot; ARP: all notes off
 * MIDI: notes, PC the patch, CC 74 the cutoff, CC 1 the vibrato's depth, CC 93 the ensemble's mix, CC 91 / 92 / 95 the echo's
 * level (0: none, as it starts), time (3 ms a step) and repeats. */
#include "hb_module.h"
#include "kk_ui.h"
#include "pm_engine.h"
#include "pm_presets.h"

#define N_USER 4
#define SET_MAGIC 0x314D5050u                   /* "PPM1" */
#define BANK_MAGIC 0x424D5050u

static const hb_host_t *H;
static pm_t pm;
#include "pm_hold.h"
static uint8_t echo[3] = {0, 122, 45};          /* CC 91, 92, 95: off until a song sets it */
static struct { uint32_t magic; uint8_t patch, oct, page, spare; pm_patch_t p; } set;
static struct { uint32_t magic; pm_patch_t p[N_USER]; } bank;
static uint32_t drawn_page = ~0u, t_save, dirty, drawn_keys = ~0u;
static uint32_t drawn_vals[4] = {~0u, ~0u, ~0u, ~0u};
static uint32_t keys_down;                      /* the panel's keys held (the screen) */

enum { PG_OSC, PG_VCF, PG_MOD, PG_AENV, PG_FENV, PG_RES, PG_ENS, N_PAGES };
static const char *const WAVE_N[] = {"SAW", "PULSE", "OFF", "RING", "FIX RING"};
static const char *const OCT_N[] = {"-1", "0", "+1"};
#define P(f) KK_OFF(pm_patch_t, f)
static const kk_prm_t PRM[N_PAGES][4] = {
    { {"WAVE 1", P(wave1), 0, 2, KK_NAMES, WAVE_N, 0}, {"WAVE 2", P(wave2), 0, PM_RING_FIXED, KK_NAMES, WAVE_N, 0},
      {"TUNE", P(detune), 0, 100, KK_NUM, 0, 0}, {"WIDTH", P(pw), 5, 50, KK_NUM, 0, 0} },
    { {"CUTOFF", P(cutoff), 0, 100, KK_NUM, 0, 0}, {"RESON", P(reso), 0, 100, KK_NUM, 0, 0},
      {"CONTOUR", P(env_amt), 0, 100, KK_NUM, 0, 0}, {"KEYBD", P(kbd), 0, 100, KK_NUM, 0, 0} },
    { {"VIB RATE", P(vib_rate), 0, 100, KK_NUM, 0, 0}, {"VIBRATO", P(vib_depth), 0, 100, KK_NUM, 0, 0},
      {"VELOCITY", P(vel), 0, 100, KK_NUM, 0, 0}, {"OCTAVE", P(oct), 0, 2, KK_NAMES, OCT_N, 0} },
    { {"ATTACK", P(a), 0, 100, KK_TIME, 0, 0}, {"DECAY", P(d), 0, 100, KK_TIME, 0, 0},
      {"SUSTAIN", P(s), 0, 100, KK_NUM, 0, 0}, {"RELEASE", P(r), 0, 100, KK_TIME, 0, 0} },
    { {"ATTACK", P(fa), 0, 100, KK_TIME, 0, 0}, {"DECAY", P(fd), 0, 100, KK_TIME, 0, 0},
      {"SUSTAIN", P(fs), 0, 100, KK_NUM, 0, 0}, {"RELEASE", P(fr), 0, 100, KK_TIME, 0, 0} },
    { {"RES 1", P(r1), 0, 100, KK_NUM, 0, 0}, {"RES 2", P(r2), 0, 100, KK_NUM, 0, 0},
      {"RES 3", P(r3), 0, 100, KK_NUM, 0, 0}, {"AMOUNT", P(res_amt), 0, 100, KK_NUM, 0, 0} },
    { {"RATE", P(ens_rate), 0, 100, KK_NUM, 0, 0}, {"DEPTH", P(ens_depth), 0, 100, KK_NUM, 0, 0},
      {"MIX", P(ens_mix), 0, 100, KK_NUM, 0, 0}, {"VOLUME", P(volume), 0, 100, KK_NUM, 0, 0} },
};
#undef P
static const char *const PAGE_N[N_PAGES] = {"OSCILLATORS", "FILTER", "MODULATION", "LOUDNESS CONTOUR",
    "FILTER CONTOUR", "RESONATORS", "ENSEMBLE"};

static const kk_key_t KEYS[] = {{HB_BTN_EDIT, "SOUND"}, {HB_BTN_ENV, "CONTOUR"}, {HB_BTN_GLO, "RESON"},
    {HB_BTN_FX, "ENSEMBLE"}, {HB_ENC_PRESETS | KK_ENC, "PATCH"}, {HB_BTN_ARP, "ALL OFF"}};
#define N_KEYS (sizeof KEYS / sizeof KEYS[0])
static const uint8_t KEY_LIT[N_PAGES] = {1, 1, 1, 2, 2, 4, 8};

static void touched(void) { dirty = 1; t_save = H->ms(); }
static void apply_patch(void) { pm_set_patch(&pm, &set.p); touched(); }
/* Keep the original user programs at MIDI 12..15 as the factory bank grows. */
#define PM_USER_PC 12u
static int is_user(uint32_t i) { return i >= PM_USER_PC && i < PM_USER_PC + N_USER; }
static uint32_t factory_index(uint32_t i) { return i < PM_USER_PC ? i : i - N_USER; }
static void load_patch(uint32_t i)
{
    set.patch = (uint8_t)i;
    set.p = is_user(i) ? bank.p[i - PM_USER_PC] : PM_PATCHES[factory_index(i)];
    apply_patch();
    drawn_page = ~0u;
}

static void draw(uint32_t full)
{
    uint32_t k;
    hb_key0(H, 41 + 12 * (int32_t)set.oct);
    if (full || set.page != drawn_page) {
        char slot[8], *p;
        H->fill(0, 0, 240, 240, KK_BLACK);
        p = kk_put_s(slot, is_user(set.patch) ? "U" : "P");
        kk_put_u(p, is_user(set.patch) ? set.patch - PM_USER_PC + 1u : factory_index(set.patch) + 1u);
        kk_head(H, "POLYMOOG", set.p.name, slot, PAGE_N[set.page]);
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        drawn_keys = ~0u;
        kk_keys(H, 172, 240, KEYS, N_KEYS, KEY_LIT[set.page]);
    }
    kk_params(H, PRM[set.page], (const uint8_t *)&set.p, drawn_vals, 64);
    {                                           /* the six voices: lit while they sound */
        uint32_t lit = 0;
        for (k = 0; k < PM_VOICES; k++) lit |= (uint32_t)(pm.v[k].ae.stage != 0) << k | (uint32_t)pm.v[k].gate << (k + 8);
        if (lit != drawn_keys) {
            for (k = 0; k < PM_VOICES; k++) {
                uint16_t c = lit >> (k + 8) & 1u ? KK_RED : lit >> k & 1u ? HB_RGB(110, 20, 20) : KK_DIM;
                H->fill(20 + (int32_t)k * 34, 138, 28, 22, c);
            }
            drawn_keys = lit;
        }
    }
    if (dirty && H->ms() - t_save > 2000u) {
        set.magic = SET_MAGIC;
        H->save(&set, sizeof set);
        dirty = 0;
    }
    {
        static const uint8_t PAGE_BTN[N_PAGES] = {HB_BTN_EDIT, HB_BTN_EDIT, HB_BTN_EDIT, HB_BTN_ENV, HB_BTN_ENV,
                                                  HB_BTN_GLO, HB_BTN_FX};
        uint32_t keys = 0;
        for (k = 0; k < PM_VOICES; k++)
            if (pm.v[k].gate) keys |= kk_key_bit(pm.v[k].note, 41 + 12 * (int32_t)set.oct);
        kk_leds(H, KK_B(HB_BTN_EDIT) | KK_B(HB_BTN_ENV) | KK_B(HB_BTN_GLO) | KK_B(HB_BTN_FX) | KK_B(HB_BTN_ARP) |
                   KK_B(HB_BTN_SAVE) | KK_B(HB_BTN_OCT_DOWN) | KK_B(HB_BTN_OCT_UP),
                KK_B(PAGE_BTN[set.page]), keys);
    }
}

static void cycle(const uint8_t *pages, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) if (set.page == pages[i]) { set.page = pages[(i + 1u) % n]; touched(); return; }
    set.page = pages[0];
    touched();
}
/* the keys ask the host for their notes (HB_F_ASK: TRANSPOSE, PLAY's scale lock and arpeggio); each key's up lets go
 * of what its down played, whatever the octave is by then */
static uint8_t key_held[27] = {[0 ... 26] = HB_NO_NOTE};
static void key_down(uint32_t k, uint32_t vel)
{
    uint32_t note = hb_key_note(H, 41u + k + 12u * set.oct, k, vel);
    if (k < 27u) key_held[k] = (uint8_t)note;
    if (note == HB_NO_NOTE) return;
    pm_note(&pm, note, vel);
    keys_down++;
}
static void key_up(uint32_t k)
{
    if (k >= 27u || key_held[k] == HB_NO_NOTE) return;
    pm_note(&pm, key_held[k], 0);
    key_held[k] = HB_NO_NOTE;
    if (keys_down) keys_down--;
}
static void key_play(uint32_t note, uint32_t vel) { pm_note(&pm, note, vel); }   /* PLAY's arpeggio and steps */
static void ui(uint32_t ev, int32_t arg)
{
    static const uint8_t EDIT_PG[] = {PG_OSC, PG_VCF, PG_MOD};
    static const uint8_t ENV_PG[] = {PG_AENV, PG_FENV};
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: key_down(id, arg > 0 ? (uint32_t)arg : 100u); return;
    case HB_EV_KEY_UP: key_up(id); return;
    case HB_EV_BTN_DOWN:
        switch (id) {
        case HB_BTN_EDIT: cycle(EDIT_PG, 3); break;
        case HB_BTN_ENV: cycle(ENV_PG, 2); break;
        case HB_BTN_GLO: set.page = PG_RES; touched(); break;
        case HB_BTN_FX: set.page = PG_ENS; touched(); break;
        case HB_BTN_ARP: { pm_all_off(&pm); pad_end(); } keys_down = 0; break;
        case HB_BTN_OCT_DOWN: if (set.oct > 0) { set.oct--; touched(); } break;
        case HB_BTN_OCT_UP: if (set.oct < 4u) { set.oct++; touched(); } break;
        case HB_BTN_SAVE: {
            uint32_t u = is_user(set.patch) ? set.patch - PM_USER_PC : 0;
            bank.p[u] = set.p;
            bank.magic = BANK_MAGIC;
            set.patch = (uint8_t)(PM_USER_PC + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "polymoog: saved" : "polymoog: save failed");
            touched();
            drawn_page = ~0u;
            break;
        }
        default: break;
        }
        return;
    case HB_EV_ENC:
        if (id == HB_ENC_PRESETS) { load_patch(kk_clamp((int32_t)set.patch + arg, 0, (int32_t)(PM_N_PATCHES + N_USER - 1u))); return; }
        if (id < HB_ENC_KNOB1 || id > HB_ENC_KNOB4) return;
        kk_turn(&PRM[set.page][id - HB_ENC_KNOB1], (uint8_t *)&set.p, arg);
        apply_patch();
        return;
    default: return;
    }
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    if (st == 0xF8u) { pad_clock(); return; }
    if (st == 0xFCu || st == 0xFAu) pad_end();
    switch (st & 0xF0u) {
    case 0x90: pm_note(&pm, d1, d2); break;
    case 0x80: pm_note(&pm, d1, 0); break;
    case 0xC0: if (d1 < PM_N_PATCHES + N_USER) load_patch(d1); break;
    case 0xB0:
        if (d1 >= 102u && d1 <= 115u) pad_cc(d1, d2);
        else if (d1 == 7u) pm.ch_vol = (int32_t)(d2 * 65536u / 100u);   /* the channel's volume: 100 as the patch */
        else if (d1 == 74u) { set.p.cutoff = (uint8_t)(d2 * 100u / 127u); apply_patch(); }
        else if (d1 == 1u) { set.p.vib_depth = (uint8_t)(d2 * 100u / 127u); apply_patch(); }
        else if (d1 == 93u) { set.p.ens_mix = (uint8_t)(d2 * 100u / 127u); apply_patch(); }
        else if (d1 == 91u || d1 == 92u || d1 == 95u) {   /* the echo: 91 its level, 92 its time (3 ms a step), 95 repeats */
            echo[d1 == 91u ? 0 : d1 == 92u ? 1 : 2] = (uint8_t)d2;
            pm_set_echo(&pm, echo[0] * 100u / 127u, echo[2] * 100u / 127u, echo[1] * 3u);
        }
        else if (d1 == 123u || d1 == 120u) { pm_all_off(&pm); pad_end(); }
        break;
    default: break;
    }
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { (void)ch; pm_note(&pm, key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | ch, num, val); }
static void render(int32_t *out, uint32_t n) { pm_render(&pm, out, n); pad_render(out, n); }

static int init(const hb_host_t *h)
{
    uint32_t i;
    H = h;
    hb_play_entry(H, key_play);                 /* PLAY's arpeggio and steps play as the keys do */
    pm_init(&pm);
    pad = (pm_hold_t){0};
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) bank.p[i] = PM_PATCHES[0];
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.oct = 1;
        set.page = PG_OSC;
        set.patch = 0;
        set.p = PM_PATCHES[0];
    }
    if (set.patch >= PM_N_PATCHES + N_USER) set.patch = 0;
    if (set.page >= N_PAGES) set.page = PG_OSC;
    if (set.oct > 4u) set.oct = 1;
    pm_set_patch(&pm, &set.p);
    keys_down = 0;
    dirty = 0;
    drawn_page = ~0u;
    H->log("polymoog: ready");
    return 0;
}
static void release(void) { pm_all_off(&pm); pad_end(); }

HB_DESC = {HB_ABI, "POLYMOOG", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_ASK | HB_F_MIDI_RT | HB_F_DRAW_MIDI, midi};
