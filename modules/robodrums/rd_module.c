/* SPDX-License-Identifier: GPL-3.0-only */
/* ROBODRUMS: KLINGKLANG's electronic drums with their Synthanorma rows, as a fm1-dock module (rd_engine.c,
 * rd_presets.h).
 *
 *   Keys F3..C#4   the nine voices (KICK SNARE TSCHAK HAT-C HAT-O TOM-L TOM-H CLAVE WOOD): each strikes its voice
 *                  and picks it; on the ROWS page, stopped, it switches its step at the cursor on or off; in REC
 *                  while running it writes the step playing. The next nine keys (D4..A#4) switch a step's accent
 *   SELECT         the cursor; ALGORITHM the pattern (eight, then USER 1-4); PRESETS the kit (four, then USER 1-4)
 *   SEQ            ROWS: KNOB1..4 tempo, swing, length, the accent's depth
 *   EDIT           VOICE: the picked voice's tune, decay, tone, level; OCT- / OCT+ the voice before / after
 *   PLAY           the pattern from its first step, or stops it; REC: record; ARP: the picked voice muted / back
 *   SAVE           on ROWS the pattern into a USER slot, on VOICE the kit
 * MIDI: the General MIDI drum notes on any channel (36 kick, 38 snare, 39 tschak, 42 / 46 hats, 45 / 50 toms,
 * 75 clave, 76 wood), PC the kit, CC 80 the pattern run (64 and up) or stopped, start / continue / stop (FA / FB / FC), and MIDI clock (F8) keeps the tempo. */
#include "hb_module.h"
#include "kk_ui.h"
#include "rd_engine.h"
#include "rd_presets.h"

#define N_USER 4
#define SET_MAGIC 0x31445252u                   /* "RRD1" */
#define BANK_MAGIC 0x42445252u

static const hb_host_t *H;
static rd_t rd;
#include "rd_strike.h"
static struct { uint32_t magic; uint8_t kit, pat, page, voice; rd_kit_t k; rd_pat_t p; } set;   /* 148 bytes */
static struct { uint32_t magic; rd_kit_t k[N_USER]; rd_pat_t p[N_USER]; } bank;
static uint32_t rec, cursor, drawn_page = ~0u, drawn_state = ~0u, drawn_pos = ~0u, t_save, dirty, grid_dirty = 1;
static uint32_t drawn_vals[4] = {~0u, ~0u, ~0u, ~0u};
/* under the VOICE page's values: what the buttons do there */
static const kk_key_t KEYS[] = {{HB_BTN_OCT_DOWN, 0}, {HB_BTN_OCT_UP, "VOICE"}, {HB_BTN_ARP, "MUTE"},
    {HB_BTN_SEQ, "ROWS"}, {HB_ENC_PRESETS | KK_ENC, "KIT"}, {HB_ENC_ALGORITHM | KK_ENC, "PATTERN"}};
#define N_KEYS (sizeof KEYS / sizeof KEYS[0])

enum { PG_ROWS, PG_VOICE, N_PAGES };
static const char *const VNAME[RD_VOICES] = {"KICK", "SNARE", "TSCHAK", "HAT C", "HAT O", "TOM L", "TOM H", "CLAVE", "WOOD"};
static const char *const VSHORT[RD_VOICES] = {"BD", "SD", "TS", "HC", "HO", "TL", "TH", "CL", "WD"};
static const uint8_t GM[RD_VOICES] = {36, 38, 39, 42, 46, 45, 50, 75, 76};
static const kk_prm_t ROWS[4] = {
    {"TEMPO", KK_OFF(rd_pat_t, tempo), 40, 240, KK_NUM, 0, 0}, {"SWING", KK_OFF(rd_pat_t, swing), 0, 100, KK_NUM, 0, 0},
    {"LENGTH", KK_OFF(rd_pat_t, len), 1, RD_STEPS, KK_NUM, 0, 0}, {0, 0, 0, 0, 0, 0, 0},
};
static const kk_prm_t VOICE[4] = {
    {"TUNE", KK_OFF(rd_vpar_t, tune), 0, 100, KK_NUM, 0, 0}, {"DECAY", KK_OFF(rd_vpar_t, decay), 0, 100, KK_NUM, 0, 0},
    {"TONE", KK_OFF(rd_vpar_t, tone), 0, 100, KK_NUM, 0, 0}, {"LEVEL", KK_OFF(rd_vpar_t, level), 0, 100, KK_NUM, 0, 0},
};
static const kk_prm_t ACCENT = {"ACCENT", KK_OFF(rd_kit_t, accent), 0, 100, KK_NUM, 0, 0};

static void touched(void) { dirty = 1; t_save = H->ms(); }
static void apply_kit(void) { rd_set_kit(&rd, &set.k); touched(); }
static void apply_pat(void) { rd_set_pat(&rd, &set.p); touched(); grid_dirty = 1; }
static uint32_t plen(void) { return set.p.len ? (set.p.len > RD_STEPS ? RD_STEPS : set.p.len) : 16u; }
static void load_kit(uint32_t i)
{
    set.kit = (uint8_t)i;
    set.k = i < RD_N_KITS ? RD_KITS[i] : bank.k[(i - RD_N_KITS) % N_USER];
    apply_kit();
    drawn_page = ~0u;
}
static void load_pat(uint32_t i)
{
    set.pat = (uint8_t)i;
    set.p = i < RD_N_PATS ? RD_PATS[i] : bank.p[(i - RD_N_PATS) % N_USER];
    if (cursor >= plen()) cursor = 0;
    apply_pat();
    drawn_page = ~0u;
}

/* ---- the screen: the rows of switches, sixteen steps at a time (the half the cursor is in) */
static void draw_grid(uint32_t full)
{
    uint32_t r, s, half = cursor / 16u, len = plen();
    int pos = rd_position(&rd);
    uint32_t state = cursor | set.voice << 6 | rec << 10 | (uint32_t)rd.running << 11 | rd.mute << 12;
    if (full) grid_dirty = 1;
    if (!grid_dirty && state == drawn_state && (uint32_t)pos == drawn_pos) return;
    for (r = 0; r < RD_VOICES; r++) {
        int32_t y = 48 + (int32_t)r * 16;
        uint16_t lc = rd.mute >> r & 1u ? KK_DIM : r == set.voice ? KK_RED : KK_GREY;
        if (grid_dirty || state != drawn_state) H->text(0, y, 22, 0, VSHORT[r], lc, 0);
        for (s = 0; s < 16u; s++) {
            uint32_t k = half * 16u + s, on = set.p.on[r] >> k & 1u, acc = set.p.acc[r] >> k & 1u;
            int32_t x = 24 + (int32_t)s * 13;
            uint16_t c = k >= len ? KK_BLACK : on ? (acc ? KK_WHITE : KK_RED) : (s & 3u) == 0 ? HB_RGB(70, 70, 76) : KK_DIM;
            if ((int)k == pos && k < len) c = on ? KK_WHITE : KK_GREY;
            H->fill(x, y + 2, 11, 12, c);
        }
    }
    /* the cursor under the rows */
    H->fill(24, 194, 208, 3, KK_BLACK);
    H->fill(24 + (int32_t)(cursor % 16u) * 13, 194, 11, 3, KK_WHITE);
    if (grid_dirty || state != drawn_state) {
        char t[32], *p = kk_put_s(t, VNAME[set.voice]);
        p = kk_put_s(p, rd.mute >> set.voice & 1u ? " MUTED" : "");
        p = kk_put_s(p, "  STEP "); p = kk_put_u(p, cursor + 1u); p = kk_put_s(p, "/"); kk_put_u(p, len);
        H->text(4, 200, 232, 0, t, KK_WHITE, 0);
        p = kk_put_s(t, "TEMPO "); p = kk_put_u(p, set.p.tempo);
        H->text(4, 220, 116, 0, t, KK_GREY, 0);
        H->text(120, 220, 116, 0, rec ? "REC" : rd.running ? "RUNNING" : "STOPPED", rec || rd.running ? KK_RED : KK_GREY, 2);
    }
    grid_dirty = 0;
    drawn_state = state;
    drawn_pos = (uint32_t)pos;
}
static uint32_t drums(void)
{
    uint32_t i, k = 0;
    for (i = 0; i < RD_VOICES; i++) k |= (uint32_t)(rd.vo[i].active != 0) << i;
    return k;
}
static void draw(uint32_t full)
{
    uint32_t k;
    if (full || set.page != drawn_page) {
        char slot[8], *p;
        H->fill(0, 0, 240, 240, KK_BLACK);
        p = kk_put_s(slot, set.kit < RD_N_KITS ? "K" : "U");
        kk_put_u(p, set.kit < RD_N_KITS ? set.kit + 1u : set.kit - RD_N_KITS + 1u);
        kk_head(H, "ROBODRUMS", set.page == PG_ROWS ? set.p.name : set.k.name, slot,
                set.page == PG_ROWS ? "SYNTHANORMA ROWS" : VNAME[set.voice]);
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        if (set.page == PG_ROWS) draw_grid(1);
        else kk_keys(H, 202, 240, KEYS, N_KEYS, 0);
    }
    if (set.page == PG_ROWS) draw_grid(0);
    else {
        static uint32_t drawn_voice = ~0u;
        if (drawn_voice != set.voice) {
            H->text(4, 22, 170, 0, VNAME[set.voice], KK_GREY, 0);
            for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
            drawn_voice = set.voice;
        }
        kk_params(H, VOICE, (const uint8_t *)&set.k.v[set.voice], drawn_vals, 64);
        {
            static uint32_t drawn_acc = ~0u;   /* the kit's accent and volume under the voice's four */
            kk_prm_t q[4] = {ACCENT, {"VOLUME", KK_OFF(rd_kit_t, volume), 0, 100, KK_NUM, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}};
            if (full || drawn_vals[0] == ~0u) drawn_acc = ~0u;
            if (drawn_acc != (uint32_t)(set.k.accent | set.k.volume << 8)) {
                uint32_t dv[4] = {~0u, ~0u, 0xFFFFFFFEu, 0xFFFFFFFEu};
                kk_params(H, q, (const uint8_t *)&set.k, dv, 132);
                drawn_acc = (uint32_t)(set.k.accent | set.k.volume << 8);
            }
        }
    }
    if (dirty && H->ms() - t_save > 2000u) {
        set.magic = SET_MAGIC;
        H->save(&set, sizeof set);
        dirty = 0;
    }
    kk_leds(H, KK_B(HB_BTN_SEQ) | KK_B(HB_BTN_EDIT) | KK_B(HB_BTN_ENV) | KK_B(HB_BTN_PLAY) | KK_B(HB_BTN_REC) |
               KK_B(HB_BTN_ARP) | KK_B(HB_BTN_SAVE) | KK_B(HB_BTN_OCT_DOWN) | KK_B(HB_BTN_OCT_UP),
            KK_B(set.page == PG_ROWS ? HB_BTN_SEQ : HB_BTN_EDIT) | (rd.running ? KK_B(HB_BTN_PLAY) : 0u) |
            (rec ? KK_B(HB_BTN_REC) : 0u),
            drums());                               /* a drum's key (F3..C#4) while it sounds */
}

/* ---- the panel */
static void key_down(uint32_t k, int32_t vel)
{
    uint32_t v = k % RD_VOICES, acc = k >= RD_VOICES && k < 2u * RD_VOICES;
    if (k >= 2u * RD_VOICES) return;
    set.voice = (uint8_t)v;
    if (acc) {                                  /* the second nine: the accent at the cursor */
        set.p.acc[v] ^= 1u << cursor;
        if (set.p.acc[v] >> cursor & 1u) set.p.on[v] |= 1u << cursor;
        apply_pat();
        return;
    }
    rd_hit(&rd, v, vel > 0 ? (uint32_t)vel : 110u);
    if (set.page != PG_ROWS) { grid_dirty = 1; return; }
    if (rec && rd.running) {                    /* written at the step playing */
        int pos = rd_position(&rd);
        if (pos >= 0) set.p.on[v] |= 1u << (uint32_t)pos;
        apply_pat();
    } else if (!rd.running) {
        set.p.on[v] ^= 1u << cursor;
        if (!(set.p.on[v] >> cursor & 1u)) set.p.acc[v] &= ~(1u << cursor);
        apply_pat();
    }
    grid_dirty = 1;
}
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: key_down(id, arg); return;
    case HB_EV_BTN_DOWN:
        switch (id) {
        case HB_BTN_SEQ: set.page = PG_ROWS; touched(); break;
        case HB_BTN_EDIT: case HB_BTN_ENV: set.page = PG_VOICE; touched(); break;
        case HB_BTN_PLAY: rd_run(&rd, !rd.running); if (rd.running) rec = 0; grid_dirty = 1; break;
        case HB_BTN_REC: rec = !rec; grid_dirty = 1; break;
        case HB_BTN_ARP: rd.mute ^= 1u << set.voice; grid_dirty = 1; break;
        case HB_BTN_OCT_DOWN: set.voice = (uint8_t)(set.voice ? set.voice - 1u : RD_VOICES - 1u); grid_dirty = 1; break;
        case HB_BTN_OCT_UP: set.voice = (uint8_t)((set.voice + 1u) % RD_VOICES); grid_dirty = 1; break;
        case HB_BTN_SAVE:
            if (set.page == PG_ROWS) {
                uint32_t u = set.pat >= RD_N_PATS ? set.pat - RD_N_PATS : 0;
                bank.p[u] = set.p;
                set.pat = (uint8_t)(RD_N_PATS + u);
            } else {
                uint32_t u = set.kit >= RD_N_KITS ? set.kit - RD_N_KITS : 0;
                bank.k[u] = set.k;
                set.kit = (uint8_t)(RD_N_KITS + u);
            }
            bank.magic = BANK_MAGIC;
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "robodrums: saved" : "robodrums: save failed");
            touched();
            drawn_page = ~0u;
            break;
        default: break;
        }
        return;
    case HB_EV_ENC:
        switch (id) {
        case HB_ENC_PRESETS: load_kit(kk_clamp((int32_t)set.kit + arg, 0, (int32_t)(RD_N_KITS + N_USER - 1u))); return;
        case HB_ENC_ALGORITHM: load_pat(kk_clamp((int32_t)set.pat + arg, 0, (int32_t)(RD_N_PATS + N_USER - 1u))); return;
        case HB_ENC_SELECT: cursor = kk_wrap((int32_t)cursor + arg, (int32_t)plen()); grid_dirty = 1; return;
        default: break;
        }
        if (id < HB_ENC_KNOB1 || id > HB_ENC_KNOB4) return;
        if (set.page == PG_ROWS) {
            if (id == HB_ENC_KNOB4) { kk_turn(&ACCENT, (uint8_t *)&set.k, arg); apply_kit(); return; }
            kk_turn(&ROWS[id - HB_ENC_KNOB1], (uint8_t *)&set.p, arg);
            if (cursor >= plen()) cursor = 0;
            apply_pat();
        } else {
            kk_turn(&VOICE[id - HB_ENC_KNOB1], (uint8_t *)&set.k.v[set.voice], arg);
            apply_kit();
        }
        return;
    default: return;
    }
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    uint32_t k;
    switch (st & 0xF0u) {
    case 0x90:
        if (!d2) break;
        if (d1 == 38u) ring_hit(d2);
        for (k = 0; k < RD_VOICES; k++) if (GM[k] == d1) { rd_hit(&rd, k, d2); break; }
        if (d1 == 37u || d1 == 40u) rd_hit(&rd, RD_SNARE, d2);   /* (side stick, electric snare) */
        if (d1 == 44u) rd_hit(&rd, RD_HATC, d2);
        break;
    case 0xC0: if (d1 < RD_N_KITS + N_USER) { rd.sweep_mode = 0; ring.level = 0; load_kit(d1); } break;
    case 0xB0:
        if (d1 == 80u) rd_run(&rd, d2 >= 64u);  /* the pattern run / stopped (a pack's tracker) */
        else if (d1 == 86u) ring.level = d2;
        else if (d1 == 87u) ring.key = d2 > 107u ? 107u : d2;
        else if (d1 == 85u) rd.sweep_mode = d2 >= 64u;
        else if (d1 == 7u) rd.ch_vol = (int32_t)(d2 * 65536u / 100u);   /* the channel's volume: 100 as the kit */
        break;
    case 0xF0: rd_midi_rt(&rd, st); break;   /* F8 FA FB FC, in the audio interrupt (HB_F_MIDI_RT) */
    default: break;
    }
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | ch, key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | ch, num, val); }
static void render(int32_t *out, uint32_t n) { rd_render(&rd, out, n); ring_render(out, n); }

static int init(const hb_host_t *h)
{
    uint32_t i;
    H = h;
    rd_init(&rd);
    ring.key = 69; ring.level = ring.gain = 0;
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) { bank.k[i] = RD_KITS[0]; bank.p[i] = RD_PATS[0]; }
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.kit = 0; set.pat = 0; set.page = PG_ROWS; set.voice = 0;
        set.k = RD_KITS[0];
        set.p = RD_PATS[0];
    }
    if (set.page >= N_PAGES) set.page = PG_ROWS;
    if (set.voice >= RD_VOICES) set.voice = 0;
    rd_set_kit(&rd, &set.k);
    rd_set_pat(&rd, &set.p);
    rec = cursor = 0;
    dirty = 0;
    drawn_page = ~0u;
    grid_dirty = 1;
    H->log("robodrums: ready");
    return 0;
}
static void release(void) { rd_run(&rd, 0); }

HB_DESC = {HB_ABI, "ROBODRUMS", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_DRAW_MIDI, midi};
