/* SPDX-License-Identifier: GPL-3.0-only */
/* MINIMOOG: KLINGKLANG's Minimoog Model D with its Synthanorma-style sequencer, as a fm1-dock module
 * (mm_engine.c, mm_presets.h). The panel and the screen are its own (HOME held 1.5 s alone: fm1-dock's list).
 *
 *   Keys          play, mono, single trigger, glide; while the sequence runs they transpose it (C3 as written)
 *   OCT- / OCT+   the keys' octave; in REC on the SEQ page: a REST / a TIE written at the cursor
 *   PRESETS       the patch (eight, then USER 1-4); ALGORITHM: the sequence (six, then USER 1-4)
 *   EDIT          OSC 1, OSC 2, OSC 3, MIXER in turn; GLO: FILTER; ENV: FILTER CONTOUR, LOUDNESS CONTOUR;
 *                 LFO: MODULATION; FX: OUTPUT. KNOB1..4 turn the page's four values
 *   SEQ           SEQUENCER: SELECT the step, KNOB1 its note, KNOB2 its gate (REST SHORT HALF LONG TIE),
 *                 KNOB3 its accent, KNOB4 the tempo; SEQ again: SEQ SETUP (length 1..32, swing)
 *   REC           the keys write steps at the cursor and move on (the sequence stopped)
 *   PLAY          the sequence from its first step, or stops it
 *   SAVE          the patch into a USER slot (on the SEQ pages: the sequence)
 *   ARP           all notes off, the transposition back
 * MIDI: notes, the pitch wheel, CC 1 the mod wheel, CC 74 the cutoff, CC 71 the emphasis, CC 80 the sequence run
 * (64 and up) or stopped, CC 91 / 92 / 95 the echo's level, time (3 ms a step) and repeats (as the POLYMOOG's: off
 * until a song sets it), PC the patch,
 * start / continue / stop (FA / FB / FC) run the sequence, and while MIDI clock (F8) comes it keeps the tempo. */
#include "hb_module.h"
#include "kk_ui.h"
#include "mm_engine.h"
#include "mm_presets.h"

#define N_USER 4
#define SET_MAGIC 0x314D4D4Bu                   /* "KMM1" */
#define BANK_MAGIC 0x424D4D4Bu                  /* "KMMB" */

static const hb_host_t *H;
static mm_t mm;
static struct { uint32_t magic; uint8_t patch, seq, oct, page; mm_patch_t p; kk_seq_t s; } set;   /* 200 bytes */
static struct { uint32_t magic; mm_patch_t p[N_USER]; kk_seq_t s[N_USER]; } bank;
static uint32_t rec, cursor, drawn_page = ~0u, drawn_state = ~0u, drawn_pos = ~0u, t_save, dirty, bank_ok;
static uint32_t drawn_vals[4] = {~0u, ~0u, ~0u, ~0u};
/* CC 85 alternates a filter accent. Zero resets the phase. Nonzero values
 * leave the first pass alone and slide to the cutoff on every second trigger.
 * A normal CC 74 before the trigger establishes the base timbre. */
static uint8_t alternate_cut;
static uint8_t echo[3] = {0, 122, 45};          /* CC 91, 92, 95: off until a song sets it */

enum { PG_OSC1, PG_OSC2, PG_OSC3, PG_MIX, PG_VCF, PG_FENV, PG_LENV, PG_MOD, PG_OUT, PG_SEQ, PG_SETUP, N_PAGES };
static const char *const RANGE_N[] = {"LO", "32'", "16'", "8'", "4'", "2'"};
static const char *const WAVE_N[] = {"TRI", "SHARK", "SAW", "SQUARE", "WIDE", "NARROW"};
static const char *const WAVE3_N[] = {"TRI", "REVSAW", "SAW", "SQUARE", "WIDE", "NARROW"};
static const char *const KBD_N[] = {"OFF", "1/3", "2/3", "FULL"};
static const char *const SEMI[] = {" st"};
static const char *const CENT[] = {"c"};
#define P(f) KK_OFF(mm_patch_t, f)
static const kk_prm_t PRM[PG_SEQ][4] = {
    { {"RANGE", P(o1_range), 0, 5, KK_NAMES, RANGE_N, 0}, {"WAVE", P(o1_wave), 0, 5, KK_NAMES, WAVE_N, 0},
      {"LEVEL", P(o1_lvl), 0, 100, KK_NUM, 0, 0}, {"GLIDE", P(glide), 0, 100, KK_NUM, 0, 0} },
    { {"RANGE", P(o2_range), 0, 5, KK_NAMES, RANGE_N, 0}, {"WAVE", P(o2_wave), 0, 5, KK_NAMES, WAVE_N, 0},
      {"TUNE", P(o2_tune), 0, 14, KK_SIGNED, SEMI, 7}, {"FINE", P(o2_fine), 0, 100, KK_SIGNED, CENT, 50} },
    { {"RANGE", P(o3_range), 0, 5, KK_NAMES, RANGE_N, 0}, {"WAVE", P(o3_wave), 0, 5, KK_NAMES, WAVE3_N, 0},
      {"TUNE", P(o3_tune), 0, 14, KK_SIGNED, SEMI, 7}, {"KEYBD", P(o3_kbd), 0, 1, KK_ONOFF, 0, 0} },
    { {"OSC 2", P(o2_lvl), 0, 100, KK_NUM, 0, 0}, {"OSC 3", P(o3_lvl), 0, 100, KK_NUM, 0, 0},
      {"NOISE", P(noise), 0, 100, KK_NUM, 0, 0}, {"LOOP", P(loop), 0, 100, KK_NUM, 0, 0} },
    { {"CUTOFF", P(cutoff), 0, 100, KK_NUM, 0, 0}, {"EMPHAS", P(emphasis), 0, 100, KK_NUM, 0, 0},
      {"CONTOUR", P(contour), 0, 100, KK_NUM, 0, 0}, {"KEYBD", P(kbd), 0, 3, KK_NAMES, KBD_N, 0} },
    { {"ATTACK", P(fa), 0, 100, KK_TIME, 0, 0}, {"DECAY", P(fd), 0, 100, KK_TIME, 0, 0},
      {"SUSTAIN", P(fs), 0, 100, KK_NUM, 0, 0}, {"DECAY SW", P(f_rel), 0, 1, KK_ONOFF, 0, 0} },
    { {"ATTACK", P(la), 0, 100, KK_TIME, 0, 0}, {"DECAY", P(ld), 0, 100, KK_TIME, 0, 0},
      {"SUSTAIN", P(ls), 0, 100, KK_NUM, 0, 0}, {"DECAY SW", P(l_rel), 0, 1, KK_ONOFF, 0, 0} },
    { {"WHEEL", P(wheel), 0, 100, KK_NUM, 0, 0}, {"OSC3>NS", P(mod_mix), 0, 100, KK_NUM, 0, 0},
      {"TO OSC", P(mod_osc), 0, 1, KK_ONOFF, 0, 0}, {"TO FILT", P(mod_filt), 0, 1, KK_ONOFF, 0, 0} },
    { {"VOLUME", P(volume), 0, 100, KK_NUM, 0, 0}, {"ACCENT", P(accent), 0, 100, KK_NUM, 0, 0},
      {"BEND", P(bend), 0, 12, KK_SIGNED, SEMI, 0}, {"RING MOD", P(ring), 0, 100, KK_NUM, 0, 0} },
};
#undef P
static const kk_prm_t SETUP[4] = {
    {"LENGTH", KK_OFF(kk_seq_t, len), 1, KK_SEQ_MAX, KK_NUM, 0, 0}, {"TEMPO", KK_OFF(kk_seq_t, tempo), 40, 240, KK_NUM, 0, 0},
    {"SWING", KK_OFF(kk_seq_t, swing), 0, 100, KK_NUM, 0, 0}, {0, 0, 0, 0, 0, 0, 0},
};
static const char *const PAGE_N[N_PAGES] = {"OSCILLATOR 1", "OSCILLATOR 2", "OSCILLATOR 3", "MIXER", "FILTER",
    "FILTER CONTOUR", "LOUDNESS CONTOUR", "MODULATION", "OUTPUT", "SYNTHANORMA", "SEQ SETUP"};
/* what the buttons open, under the values; the page's own lit */
static const kk_key_t KEYS[] = {{HB_BTN_EDIT, "OSC"}, {HB_BTN_GLO, "FILTER"}, {HB_BTN_ENV, "CONTOUR"},
    {HB_BTN_LFO, "MOD"}, {HB_BTN_FX, "OUT"}, {HB_BTN_SEQ, "STEPS"}, {HB_ENC_PRESETS | KK_ENC, "PATCH"},
    {HB_ENC_ALGORITHM | KK_ENC, "SEQUENCE"}};
#define N_KEYS (sizeof KEYS / sizeof KEYS[0])
static const uint8_t KEY_LIT[N_PAGES] = {1, 1, 1, 1, 2, 4, 4, 8, 16, 32, 32};
static const char *const GATE_N[KK_N_GATES] = {"REST", "SHORT", "HALF", "LONG", "TIE"};

static void touched(void) { dirty = 1; t_save = H->ms(); }
static void apply_patch(void) { mm_set_patch(&mm, &set.p); touched(); }
static void apply_seq(void) { mm_set_seq(&mm, &set.s); touched(); }
static void load_patch(uint32_t i)
{
    set.patch = (uint8_t)i;
    set.p = i < MM_N_PATCHES ? MM_PATCHES[i] : bank.p[(i - MM_N_PATCHES) % N_USER];
    apply_patch();
    drawn_page = ~0u;
}
static void load_seq(uint32_t i)
{
    set.seq = (uint8_t)i;
    set.s = i < MM_N_SEQS ? MM_SEQS[i] : bank.s[(i - MM_N_SEQS) % N_USER];
    apply_seq();
    drawn_page = ~0u;
}

/* ---- the screen */
static void slot_text(char *d, uint32_t i, uint32_t n_factory, const char *f)
{
    char *p = kk_put_s(d, i < n_factory ? f : "U");
    kk_put_u(p, i < n_factory ? i + 1u : i - n_factory + 1u);
}
static void draw_head(void)
{
    char slot[8];
    int seqp = set.page >= PG_SEQ;
    slot_text(slot, seqp ? set.seq : set.patch, seqp ? MM_N_SEQS : MM_N_PATCHES, seqp ? "S" : "P");
    kk_head(H, "MINIMOOG", seqp ? set.s.name : set.p.name, slot, PAGE_N[set.page]);
}
static void draw_seq(uint32_t full)
{
    uint32_t i, len = set.s.len ? set.s.len : 16u, half = cursor / 16u;
    int pos = kk_seq_pos(&mm.clk, &set.s);
    uint32_t state = cursor | rec << 6 | (uint32_t)mm.clk.running << 7 | (uint32_t)set.s.tempo << 8 | len << 16;
    char t[28], *p;
    if (full) { H->fill(0, 44, 240, 196, KK_BLACK); drawn_pos = ~0u; drawn_state = ~0u; }
    if (state != drawn_state || (uint32_t)pos != drawn_pos) {
        for (i = 0; i < 16u; i++) {
            uint32_t k = half * 16u + i;
            const kk_step_t *s = &set.s.step[k];
            int32_t x = 2 + (int32_t)(i % 8u) * 30, y = 52 + (int32_t)(i / 8u) * 46;
            uint16_t bg = (int)k == pos ? KK_RED : k >= len ? KK_BLACK : s->gate == KK_REST ? KK_DIM : KK_GREY;
            uint16_t fg = (int)k == pos ? KK_RED : k >= len ? KK_DIM : KK_WHITE;
            H->fill(x, y, 28, 40, bg);
            H->fill(x + 2, y + 2, 24, 36, KK_BLACK);
            if (k == cursor) { H->fill(x, y, 28, 2, KK_WHITE); H->fill(x, y + 38, 28, 2, KK_WHITE); }
            if (s->gate == KK_REST) { H->text(x + 2, y + 12, 24, 0, "-", fg, 1); continue; }
            kk_note_name(t, s->note);
            H->text(x + 2, y + 4, 24, 0, t, fg, 1);
            H->text(x + 2, y + 21, 24, 0, s->gate == KK_TIE ? "~" : s->gate == KK_LONG ? "=" : s->gate == KK_HALF ? "-" : ".",
                    s->accent ? KK_RED : fg, 1);
        }
        drawn_pos = (uint32_t)pos;
    }
    if (state != drawn_state) {
        const kk_step_t *s = &set.s.step[cursor];
        H->fill(0, 146, 240, 94, KK_BLACK);
        p = kk_put_s(t, "STEP "); p = kk_put_u(p, cursor + 1u); p = kk_put_s(p, "/"); p = kk_put_u(p, len); p = kk_put_s(p, "  ");
        if (s->gate == KK_REST) kk_put_s(p, "REST");
        else { kk_note_name(p, s->note); while (*p) p++; *p++ = ' '; p = kk_put_s(p, GATE_N[s->gate]); if (s->accent) kk_put_s(p, " >"); }
        H->text(4, 150, 232, 0, t, KK_WHITE, 0);
        p = kk_put_s(t, "TEMPO "); kk_put_u(p, set.s.tempo);
        H->text(4, 172, 120, 0, t, KK_GREY, 0);
        H->text(124, 172, 112, 0, mm.clk.running ? "RUNNING" : "STOPPED", mm.clk.running ? KK_RED : KK_GREY, 2);
        H->text(4, 196, 160, 0, half ? "STEPS 17-32" : "STEPS 1-16", KK_GREY, 0);
        H->text(164, 196, 72, 0, rec ? "REC" : "", KK_RED, 2);
        H->text(4, 220, 232, 0, rec ? "KEYS WRITE  OCT- REST  OCT+ TIE" : kk_smk37(H) ? "K5-K8: NOTE GATE ACC BPM" :
                "KNOBS: NOTE GATE ACC BPM", KK_GREY, 1);
        drawn_state = state;
    }
}
static void draw(uint32_t full)
{
    uint32_t k;
    hb_key0(H, 41 + 12 * (int32_t)set.oct);
    if (full || set.page != drawn_page) {
        H->fill(0, 0, 240, 240, KK_BLACK);
        draw_head();
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        if (set.page == PG_SEQ) draw_seq(1);
        if (set.page != PG_SEQ) {
            kk_keys(H, 170, 240, KEYS, N_KEYS, KEY_LIT[set.page]);
            drawn_pos = ~0u;
        }
    }
    if (set.page == PG_SEQ) draw_seq(0);
    else {
        kk_params(H, set.page == PG_SETUP ? SETUP : PRM[set.page], set.page == PG_SETUP ? (const uint8_t *)&set.s : (const uint8_t *)&set.p,
                  drawn_vals, 64);
        if (mm.clk.running && (H->ms() & 512u) != drawn_pos) {
            drawn_pos = H->ms() & 512u;
            H->text(4, 150, 232, 0, "SEQUENCE RUNNING", drawn_pos ? KK_RED : KK_GREY, 1);
        } else if (!mm.clk.running && drawn_pos != 7u) {
            drawn_pos = 7u;
            H->fill(4, 150, 232, 16, KK_BLACK);
        }
    }
    if (dirty && H->ms() - t_save > 2000u) {
        set.magic = SET_MAGIC;
        H->save(&set, sizeof set);
        dirty = 0;
    }
    {
        static const uint8_t PAGE_BTN[N_PAGES] = {HB_BTN_EDIT, HB_BTN_EDIT, HB_BTN_EDIT, HB_BTN_EDIT, HB_BTN_GLO,
                                                  HB_BTN_ENV, HB_BTN_ENV, HB_BTN_LFO, HB_BTN_FX, HB_BTN_SEQ, HB_BTN_SEQ};
        kk_leds(H, KK_B(HB_BTN_EDIT) | KK_B(HB_BTN_GLO) | KK_B(HB_BTN_ENV) | KK_B(HB_BTN_LFO) | KK_B(HB_BTN_FX) |
                   KK_B(HB_BTN_SEQ) | KK_B(HB_BTN_PLAY) | KK_B(HB_BTN_REC) | KK_B(HB_BTN_ARP) | KK_B(HB_BTN_SAVE) |
                   KK_B(HB_BTN_OCT_DOWN) | KK_B(HB_BTN_OCT_UP),
                KK_B(PAGE_BTN[set.page]) | (mm.clk.running ? KK_B(HB_BTN_PLAY) : 0u) | (rec ? KK_B(HB_BTN_REC) : 0u),
                mm.gate ? kk_key_bit((mm.target_q16 + 0x8000) >> 16, 41 + 12 * (int32_t)set.oct) : 0u);
    }
}

/* ---- the panel */
static void page_to(uint32_t pg) { set.page = (uint8_t)pg; touched(); }
static void cycle4(const uint8_t *pages, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) if (set.page == pages[i]) { page_to(pages[(i + 1u) % n]); return; }
    page_to(pages[0]);
}
static void write_step(uint32_t gate, uint32_t note)
{
    kk_step_t *s = &set.s.step[cursor];
    s->gate = (uint8_t)gate;
    if (note < 128u) s->note = (uint8_t)note;
    cursor = (cursor + 1u) % (set.s.len ? set.s.len : 16u);
    apply_seq();
}
/* the keys ask the host for their notes (HB_F_ASK: TRANSPOSE, PLAY's scale lock and arpeggio); each key's up lets go
 * of what its down played, whatever the octave is by then */
static uint8_t key_held[27] = {[0 ... 26] = HB_NO_NOTE};
static void key_down(uint32_t k)
{
    uint32_t note = hb_key_note(H, 41u + k + 12u * set.oct, k, 100u);   /* F2 at oct 0, F3 at oct 1 */
    if (k < 27u) key_held[k] = (uint8_t)note;
    if (note == HB_NO_NOTE) return;
    if (rec && set.page == PG_SEQ && !mm.clk.running) write_step(set.s.step[cursor].gate == KK_REST || set.s.step[cursor].gate == KK_TIE ? KK_HALF : set.s.step[cursor].gate, note);
    mm_note_on(&mm, note, 100);
}
static void key_up(uint32_t k)
{
    if (k < 27u && key_held[k] != HB_NO_NOTE) { mm_note_off(&mm, key_held[k]); key_held[k] = HB_NO_NOTE; }
}
static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and steps: a note as a key plays one */
{
    if (vel) mm_note_on(&mm, note, vel); else mm_note_off(&mm, note);
}
static void ui(uint32_t ev, int32_t arg)
{
    static const uint8_t EDIT_PG[] = {PG_OSC1, PG_OSC2, PG_OSC3, PG_MIX};
    static const uint8_t ENV_PG[] = {PG_FENV, PG_LENV};
    static const uint8_t SEQ_PG[] = {PG_SEQ, PG_SETUP};
    uint32_t id = HB_EV_ID(ev);
    int32_t v;
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: key_down(id); return;
    case HB_EV_KEY_UP: key_up(id); return;
    case HB_EV_BTN_DOWN:
        switch (id) {
        case HB_BTN_EDIT: cycle4(EDIT_PG, 4); break;
        case HB_BTN_GLO: page_to(PG_VCF); break;
        case HB_BTN_ENV: cycle4(ENV_PG, 2); break;
        case HB_BTN_LFO: page_to(PG_MOD); break;
        case HB_BTN_FX: page_to(PG_OUT); break;
        case HB_BTN_SEQ: cycle4(SEQ_PG, 2); break;
        case HB_BTN_PLAY: mm_run(&mm, !mm.clk.running); if (!mm.clk.running) rec = 0; drawn_state = ~0u; break;
        case HB_BTN_REC: rec = !rec; if (rec) page_to(PG_SEQ); drawn_state = ~0u; break;
        case HB_BTN_ARP: mm_all_off(&mm); mm.clk.transpose = 0; break;
        case HB_BTN_SAVE:
            if (set.page >= PG_SEQ) {
                uint32_t u = set.seq >= MM_N_SEQS ? set.seq - MM_N_SEQS : 0;
                bank.s[u] = set.s;
                set.seq = (uint8_t)(MM_N_SEQS + u);
            } else {
                uint32_t u = set.patch >= MM_N_PATCHES ? set.patch - MM_N_PATCHES : 0;
                bank.p[u] = set.p;
                set.patch = (uint8_t)(MM_N_PATCHES + u);
            }
            bank.magic = BANK_MAGIC;
            bank_ok = H->bank_save(&bank, sizeof bank) == 0;
            H->log(bank_ok ? "minimoog: saved" : "minimoog: save failed");
            touched();
            drawn_page = ~0u;
            break;
        case HB_BTN_OCT_DOWN:
            if (rec && set.page == PG_SEQ) write_step(KK_REST, 128u);
            else if (set.oct > 0) { set.oct--; touched(); }
            break;
        case HB_BTN_OCT_UP:
            if (rec && set.page == PG_SEQ) write_step(KK_TIE, 128u);
            else if (set.oct < 4u) { set.oct++; touched(); }
            break;
        default: break;
        }
        return;
    case HB_EV_ENC:
        switch (id) {
        case HB_ENC_PRESETS:
            load_patch(kk_clamp((int32_t)set.patch + arg, 0, (int32_t)(MM_N_PATCHES + N_USER - 1u)));
            return;
        case HB_ENC_ALGORITHM:
            load_seq(kk_clamp((int32_t)set.seq + arg, 0, (int32_t)(MM_N_SEQS + N_USER - 1u)));
            return;
        case HB_ENC_SELECT:
            if (set.page == PG_SEQ) { cursor = kk_wrap((int32_t)cursor + arg, set.s.len ? set.s.len : 16); drawn_state = ~0u; }
            return;
        default: break;
        }
        if (id < HB_ENC_KNOB1 || id > HB_ENC_KNOB4) return;
        if (set.page == PG_SEQ) {
            kk_step_t *s = &set.s.step[cursor];
            switch (id) {
            case HB_ENC_KNOB1: s->note = (uint8_t)kk_clamp((int32_t)s->note + arg, 12, 108); if (s->gate == KK_REST) s->gate = KK_HALF; break;
            case HB_ENC_KNOB2: s->gate = (uint8_t)kk_clamp((int32_t)s->gate + (arg > 0 ? 1 : -1), 0, KK_N_GATES - 1); break;
            case HB_ENC_KNOB3: s->accent = arg > 0; break;
            default: v = (int32_t)set.s.tempo + arg; set.s.tempo = (uint8_t)kk_clamp(v, 40, 240); break;
            }
            apply_seq();
            drawn_state = ~0u;
        } else if (set.page == PG_SETUP) {
            kk_turn(&SETUP[id - HB_ENC_KNOB1], (uint8_t *)&set.s, arg);
            if (cursor >= set.s.len) cursor = 0;
            apply_seq();
        } else {
            kk_turn(&PRM[set.page][id - HB_ENC_KNOB1], (uint8_t *)&set.p, arg);
            apply_patch();
        }
        return;
    default: return;
    }
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    switch (st & 0xF0u) {
    case 0x90: if (d2) mm_note_on(&mm, d1, d2); else mm_note_off(&mm, d1); break;
    case 0x80: mm_note_off(&mm, d1); break;
    case 0xE0: mm_bend(&mm, (int32_t)(d1 | d2 << 7)); break;
    case 0xC0: if (d1 < MM_N_PATCHES + N_USER) load_patch(d1); break;
    case 0xB0:
        if (d1 == 1u) mm.wheel_live = (int32_t)(d2 * 65536u / 127u);
        else if (d1 == 7u) mm.ch_vol = (int32_t)(d2 * 65536u / 100u);   /* the channel's volume: 100 as the patch */
        /* CC 16 trims the upper oscillators as a pair, relative to patch levels.
         * Any patch edit or program change restores the original balance. */
        else if (d1 == 16u) {
            mm.patch.o2_lvl = (uint8_t)(set.p.o2_lvl * d2 / 127u);
            mm.patch.o3_lvl = (uint8_t)(set.p.o3_lvl * d2 / 127u);
        }
        else if (d1 == 85u) {
            if (!d2) alternate_cut = 0;
            else if ((alternate_cut ^= 1u) == 0) {
                int32_t from = set.p.cutoff;
                set.p.cutoff = (uint8_t)(d2 * 100u / 127u);
                apply_patch();
                /* 800 groups of eight samples, about 145 ms at 44.1 kHz. */
                mm.cutoff_offset = (from - set.p.cutoff) * (110 * Q16 / 100);
                mm.cutoff_step = mm.cutoff_offset / 800;
            }
        }
        /* CC 86 is a cutoff change for the non-sliding pass only. */
        else if (d1 == 74u || (d1 == 86u && alternate_cut)) { set.p.cutoff = (uint8_t)(d2 * 100u / 127u); apply_patch(); }
        else if (d1 == 71u) { set.p.emphasis = (uint8_t)(d2 * 100u / 127u); apply_patch(); }
        else if (d1 == 80u) mm_run(&mm, d2 >= 64u);   /* the sequence run / stopped (a pack's tracker) */
        else if (d1 == 91u || d1 == 92u || d1 == 95u) {   /* the echo: 91 its level, 92 its time (3 ms a step), 95 repeats */
            echo[d1 == 91u ? 0 : d1 == 92u ? 1 : 2] = (uint8_t)d2;
            mm_set_echo(&mm, echo[0] * 100u / 127u, echo[2] * 100u / 127u, echo[1] * 3u);
        }
        else if (d1 == 123u || d1 == 120u) mm_all_off(&mm);
        break;
    case 0xF0: kk_seq_midi_rt(&mm.clk, st); break;   /* F8 FA FB FC, in the audio interrupt (HB_F_MIDI_RT) */
    default: break;
    }
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { (void)ch; if (vel) mm_note_on(&mm, key, vel); else mm_note_off(&mm, key); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | ch, num, val); }
static void render(int32_t *out, uint32_t n) { mm_render(&mm, out, n); }

static int init(const hb_host_t *h)
{
    uint32_t i;
    H = h;
    hb_play_entry(H, key_play);                 /* PLAY's arpeggio and steps play as the keys do */
    alternate_cut = 0;
    mm_init(&mm);
    mm_set_echo(&mm, 0, echo[2] * 100u / 127u, echo[1] * 3u);
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        for (i = 0; i < N_USER; i++) { bank.p[i] = MM_PATCHES[0]; bank.s[i] = MM_SEQS[0]; }
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        set.magic = SET_MAGIC;
        set.oct = 1;
        set.page = PG_SEQ;
        set.patch = 0;
        set.seq = 0;
        set.p = MM_PATCHES[0];
        set.s = MM_SEQS[0];
    }
    if (set.page >= N_PAGES) set.page = PG_SEQ;
    if (set.oct > 4u) set.oct = 1;
    if (!set.s.len || set.s.len > KK_SEQ_MAX) set.s.len = 16;
    mm_set_patch(&mm, &set.p);
    mm_set_seq(&mm, &set.s);
    rec = cursor = 0;
    dirty = 0;
    drawn_page = ~0u;
    H->log("minimoog: ready");
    return 0;
}
static void release(void) { mm_run(&mm, 0); mm_all_off(&mm); }

HB_DESC = {HB_ABI, "MINIMOOG", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK | HB_F_DRAW_MIDI, midi};
