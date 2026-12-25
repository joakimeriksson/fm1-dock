/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>

#include "hb_module.h"
#include "krypton.h"
#include "kr1_assets.h"
#include "kr1_display.h"
#include "kr1_font.h"
#include "kr_notes.h"

/* The GLOBAL menu's top line. Keep KR1_VERSION in step with module.cfg; the
 * module version is only metadata in the .dock header, not a compiler define. */
#define KR1_VERSION "2"
#define KR1_STR_(x) #x
#define KR1_STR(x) KR1_STR_(x)
#define KR1_KRYPTON_VERSION KR1_STR(KRYPTON_VERSION_MAJOR) "." \
                            KR1_STR(KRYPTON_VERSION_MINOR) "." \
                            KR1_STR(KRYPTON_VERSION_PATCH)

#define C_PANEL      HB_RGB(54, 55, 47)
#define C_PANEL_DARK HB_RGB(44, 45, 39)
#define C_PRINT      HB_RGB(231, 223, 199)
#define C_DIM        HB_RGB(184, 176, 154)
#define C_ROW_A      HB_RGB(239, 192, 124)
#define C_ROW_B      HB_RGB(240, 236, 223)
#define C_ROW_C      HB_RGB(154, 201, 122)
#define C_A          HB_RGB(227, 106, 0)
#define C_B          HB_RGB(214, 200, 160)
#define C_C          HB_RGB(63, 155, 24)
#define C_RED        HB_RGB(255, 69, 41)
#define C_BTN        HB_RGB(184, 177, 161)
#define C_KEY        HB_RGB(27, 27, 24)
#define C_KEY_EDGE   HB_RGB(70, 70, 64)
#define C_KEY_HOLE   HB_RGB(13, 13, 12)
#define C_KEY_SHADOW HB_RGB(6, 7, 6)
#define C_LAMP       HB_RGB(107, 95, 79)
#define C_INTRO_BG   HB_RGB(42, 43, 37)
#define C_ORANGE     HB_RGB(227, 106, 0)
#define C_HILITE     HB_RGB(58, 59, 51)
#define C_BLACK      HB_RGB(0, 0, 0)

#define KEY_SIZE 20
#define KEY_GAP  4
#define KEY_X    4
#define KEY_YU   114
#define KEY_YL   138
#define ABC_STRIP_Y 96

/* The beat lamps, rhythm name and status line shared by the idle, key-detail
 * and knob-focus views. Keeping this strip when a view switch does not change
 * its contents avoids a distracting repaint over the slow panel bus. */
#define TOP_H 70

static const uint16_t ABC_BTN[3] = { C_A, C_B, C_C };

static const hb_host_t *H;

static uint32_t have_drawn;
static uint32_t c_view;                         /* 0 idle, 1 detail, 2 presets, 3 focus, 4 menu */
static uint32_t c_group, c_var, c_running, c_beat, c_tempo, c_swing, c_mode, c_lamps;
static uint32_t c_ext;
static uint32_t c_variation_buttons;
static uint32_t c_top_valid, c_top_group, c_top_var, c_top_running, c_top_beat,
                c_top_tempo, c_top_swing, c_top_mode, c_top_ext;
static uint32_t c_menu_sel, c_midi_on, c_midi_sync, c_midi_ch;
static uint32_t c_detail_group, c_presets_index;
static uint32_t c_page, c_fx_mode, c_save_notice;
static uint32_t c_gv[6], c_gp[6];

static void sync_common(const kr1_settings_t *s, uint32_t group, uint32_t vi,
                        uint32_t running, uint32_t beat, uint32_t page)
{
    uint32_t i;

    c_group = group;
    c_var = vi;
    c_running = running;
    c_beat = beat;
    c_tempo = s->tempo_bpm;
    c_swing = s->swing_pct;
    c_ext = (s->midi_on && s->midi_sync) ? 1u : 0u;
    c_page = page;
    c_fx_mode = s->fx_mode;
    c_mode = s->swing_mode;
    for (i = 0u; i < 6u; i++) {
        c_gv[i] = s->group_vol_pct[i];
        c_gp[i] = s->group_pan_pct[i];
    }
}

static uint32_t groups_changed(const kr1_settings_t *s)
{
    uint32_t i;

    for (i = 0u; i < 6u; i++)
        if (s->group_vol_pct[i] != c_gv[i] || s->group_pan_pct[i] != c_gp[i])
            return 1u;
    return 0u;
}

static const char *const GROUP_NAME[16][3] = {
    { "WALTZ", "JAZZ WALTZ", "ROCK WALTZ" },
    { "BALLAD 1", "BALLAD 2", "BALLAD 3" },
    { "5/4 BEAT 1", "5/4 BEAT 2", "5/4 BEAT 3" },
    { "MAMBO", "RUMBA", "BEGUINE" },
    { "POPS 1", "POPS 2", "POPS 3" },
    { "ROCK 4", "ROCK 5", "ROCK 6" },
    { "ROCK 10", "ROCK 11", "ROCK 12" },
    { "DISCO 4", "DISCO 5", "DISCO 6" },
    { "FOXTROT", "SHUFFLE", "MARCH" },
    { "SWING 1", "SWING 2", "SWING 3" },
    { "BOSSA NOVA 1", "BOSSA NOVA 2", "BOSSA NOVA 3" },
    { "CHA CHA", "SAMBA", "AFRO" },
    { "ENKA", "TANGO", "HABANERA" },
    { "ROCK 1", "ROCK 2", "ROCK 3" },
    { "ROCK 7", "ROCK 8", "ROCK 9" },
    { "DISCO 1", "DISCO 2", "DISCO 3" }
};

/* The six panel volume groups, as the front panel faders are labelled. */
static const char *const VOL_GROUP_NAME[6] = {
    "BASS DRUM", "SNARE", "CYMBAL", "HI-HAT", "TOM / CONGA", "RIM / CLAVES"
};

static uint32_t s_len(const char *s)
{
    uint32_t n = 0;
    while (s[n])
        n++;
    return n;
}

static void s_copy(char *d, const char *s)
{
    while ((*d++ = *s++) != 0)
        ;
}

static void s_add(char *d, const char *s)
{
    while (*d)
        d++;
    s_copy(d, s);
}

static void s_uint(char *d, uint32_t v)
{
    char t[4];
    uint32_t n = 0, i;
    if (v >= 100u)
        t[n++] = (char)('0' + v / 100u % 10u);
    if (v >= 10u)
        t[n++] = (char)('0' + v / 10u % 10u);
    t[n++] = (char)('0' + v % 10u);
    for (i = 0; i < n; i++)
        d[i] = t[i];
    d[n] = 0;
}

static void s_fixed2(char *d, uint32_t q16)
{
    uint32_t h = (q16 * 100u + 32768u) >> 16;
    char t[8];
    uint32_t n = 0;
    if (h >= 1000u)
        t[n++] = (char)('0' + h / 1000u % 10u);
    if (h >= 100u)
        t[n++] = (char)('0' + h / 100u % 10u);
    t[n++] = '.';
    t[n++] = (char)('0' + h / 10u % 10u);
    t[n++] = (char)('0' + h % 10u);
    t[n] = 0;
    s_copy(d, t);
}

static void s_fixed1(char *d, uint32_t tenths)
{
    char t[3];

    s_uint(d, tenths / 10u);
    t[0] = '.';
    t[1] = (char)('0' + tenths % 10u);
    t[2] = 0;
    s_add(d, t);
}

static void text_strip(int32_t x, int32_t y, int32_t w, uint32_t big,
                       const char *s, uint16_t fg, uint16_t bg, uint32_t align)
{
    int32_t tw = H->text_w(big, s), tx = 0;
    if (align == 1u)
        tx = (w - tw) / 2;
    else if (align == 2u)
        tx = w - tw;
    if (tx < 0)
        tx = 0;
    H->cv_begin(w, big ? 32 : 16, bg);
    H->cv_text(tx, 0, big, s, fg);
    H->cv_blit(x, y);
}

static void text_strip_bold(int32_t x, int32_t y, int32_t w, uint32_t big,
                            const char *s, uint16_t fg, uint16_t bg,
                            uint32_t align)
{
    int32_t tw = H->text_w(big, s) + 1, tx = 0;
    if (align == 1u)
        tx = (w - tw) / 2;
    else if (align == 2u)
        tx = w - tw;
    if (tx < 0)
        tx = 0;
    H->cv_begin(w, big ? 32 : 16, bg);
    H->cv_text(tx, 0, big, s, fg);
    H->cv_text(tx + 1, 0, big, s, fg);
    H->cv_blit(x, y);
}

/* Real bold for captions: the same text twice, one pixel apart on each axis. */
static void text_strip_heavy(int32_t x, int32_t y, int32_t w, const char *s,
                             uint16_t fg, uint16_t bg, uint32_t align)
{
    int32_t tw = H->text_w(0, s) + 1, tx = 0;
    if (align == 1u)
        tx = (w - tw) / 2;
    else if (align == 2u)
        tx = w - tw;
    if (tx < 0)
        tx = 0;
    H->cv_begin(w, 16, bg);
    H->cv_text(tx, 0, 0, s, fg);
    H->cv_text(tx + 1, 0, 0, s, fg);
    H->cv_text(tx, 1, 0, s, fg);
    H->cv_text(tx + 1, 1, 0, s, fg);
    H->cv_blit(x, y);
}

static int32_t font_text_w(const kr1_font_t *f, const char *s)
{
    int32_t w = 0;
    while (*s) {
        uint32_t ch = (uint8_t)*s++;
        if (ch < f->first || ch > f->last)
            ch = (uint32_t)'?';
        w += (int32_t)f->adv[ch - f->first];
    }
    return w;
}

static void font_glyphs(int32_t x, int32_t y, const kr1_font_t *f,
                        const char *s, uint16_t fg)
{
    while (*s) {
        uint32_t ch = (uint8_t)*s++;
        uint32_t row;
        const uint8_t *g;
        if (ch < f->first || ch > f->last)
            ch = (uint32_t)'?';
        g = f->data + f->off[ch - f->first];
        for (row = 0; row < f->h; row++) {
            uint32_t col;
            for (col = 0; col < f->w; col++) {
                if (g[row * f->bpr + (col >> 3)] & (0x80u >> (col & 7u)))
                    H->cv_pixel(x + (int32_t)col, y + (int32_t)row, fg);
            }
        }
        x += (int32_t)f->adv[ch - f->first];
    }
}

static void font_strip(int32_t x, int32_t y, int32_t w,
                       const kr1_font_t *f, const char *s,
                       uint16_t fg, uint16_t bg, uint32_t align)
{
    int32_t tw = font_text_w(f, s), tx = 0;
    if (align == 1u)
        tx = (w - tw) / 2;
    else if (align == 2u)
        tx = w - tw;
    if (tx < 0)
        tx = 0;
    H->cv_begin(w, (int32_t)f->h, bg);
    font_glyphs(tx, 0, f, s, fg);
    H->cv_blit(x, y);
}

static void disc(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    int32_t dy;
    for (dy = -r; dy <= r; dy++) {
        int32_t dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r)
            dx++;
        H->fill(cx - dx, cy + dy, 2 * dx + 1, 1, c);
    }
}

/* The disc above, into the current host canvas. H->fill draws to the screen,
 * so the knob art cannot use disc() while it is being composed in a canvas. */
static void cv_disc(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    int32_t dy;
    for (dy = -r; dy <= r; dy++) {
        int32_t dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r)
            dx++;
        H->cv_line(cx - dx, cy + dy, cx + dx, cy + dy, c);
    }
}

/* Shadow on the upper rim and highlight on the lower rim of a circular
 * depression; one pixel per row on each side. */
static void rim_arcs(int32_t cx, int32_t cy, int32_t r,
                     uint16_t top, uint16_t bottom)
{
    int32_t dx;
    for (dx = -r; dx <= r; dx++) {
        int32_t y = 0;
        while ((y + 1) * (y + 1) + dx * dx <= r * r)
            y++;
        if (y > 0) {
            H->fill(cx + dx, cy - y, 1, 1, top);
            H->fill(cx + dx, cy + y, 1, 1, bottom);
        }
    }
}

static uint32_t variation_index(uint32_t rhythm)
{
    uint32_t v = rhythm & 0x0Fu;
    if (v == KRYPTON_VARIATION_C)
        return 2u;
    if (v == KRYPTON_VARIATION_B)
        return 1u;
    if (v == KRYPTON_VARIATION_A)
        return 0u;
    return 3u;
}

static uint32_t selected_group(const kr1_settings_t *s)
{
    return KR1_RHYTHM_IS_NONE(s->rhythm) ? KR1_GROUP_NONE
                                        : KR1_RHYTHM_GROUP(s->rhythm);
}

static uint16_t row_colour(uint32_t vi)
{
    return vi == 0u ? C_ROW_A : vi == 1u ? C_ROW_B : vi == 2u ? C_ROW_C : C_PRINT;
}

static void draw_beat_lamp(uint32_t i, uint32_t lit)
{
    int32_t x = 24 + (int32_t)i * 27, y = 12;

    /* Clear the cell first: the lit disc is one pixel larger than the dark
     * one, so drawing the dark lamp alone would leave a red ring behind. */
    H->fill(x - 7, y - 7, 14, 14, C_PANEL);
    if (lit)
        disc(x, y, 6, C_RED);
    else
        disc(x, y, 5, C_LAMP);
}

static void draw_beat_lamps(uint32_t running, uint32_t beat)
{
    uint32_t i;

    H->fill(0, 0, 240, 24, C_PANEL);
    for (i = 0; i < 8u; i++)
        draw_beat_lamp(i, running && i == beat);
}

/* Incremental beat-lamp update: on a beat step only the lamp that went dark
 * and the one that lit are touched, so the whole top strip is not flashed
 * over the slow panel bus. Used from every view whose strip is already on
 * screen (the full paints have redrawn it themselves). */
static void update_beat_lamps(uint32_t running, uint32_t beat)
{
    if (running != c_running) {
        draw_beat_lamps(running, beat);
    } else if (running && beat != c_beat) {
        draw_beat_lamp(c_beat, 0u);
        draw_beat_lamp(beat, 1u);
    }
}

static void draw_name(uint32_t group, uint32_t vi)
{
    const char *name = GROUP_NAME[group][vi < 3u ? vi : 0u];
    uint32_t col = row_colour(vi);

    H->fill(0, 24, 240, 30, C_PANEL);
    if (group >= 16u) {
        /* The custom font covers ASCII 32..90 only, so the lowercase
         * "(none)" uses the host font. */
        text_strip(0, 31, 240, 0, "(none)", C_DIM, C_PANEL, 1);
        return;
    }
    font_strip(0, 27, 240, &kr1_font_display, name, (uint16_t)col, C_PANEL, 1);
}

static void draw_status(const kr1_settings_t *s, uint32_t running)
{
    char t[16];
    int32_t x, w;
    uint32_t ext = s->midi_on && s->midi_sync;
    const char *run = running ? "RUN" : "STOP";

    H->cv_begin(240, 16, C_PANEL);
    H->cv_text(8, 0, 0, run, running ? C_RED : C_DIM);
    H->cv_text(9, 0, 0, run, running ? C_RED : C_DIM);

    if (ext) {
        s_copy(t, "EXT");
    } else {
        s_uint(t, s->tempo_bpm);
        s_add(t, " BPM");
    }
    H->cv_text(48, 0, 0, t, C_PRINT);
    H->cv_text(49, 0, 0, t, C_PRINT);

    if (ext) {
        s_copy(t, "SWING 2:1");
    } else {
        s_copy(t, "SWING ");
        s_uint(t + s_len(t), kr1_swing_display_pct(s->swing_pct));
        s_add(t, "%");
    }
    x = 112;
    H->cv_text(x, 0, 0, t, C_DIM);

    s_copy(t, s->swing_mode == KRYPTON_SWING_ALL_RHYTHMS ? "ALL" : "ONLY");
    w = H->text_w(0, t);
    H->cv_text(232 - w, 0, 0, t, C_A);
    H->cv_blit(0, 54);
}

static uint32_t top_ext(const kr1_settings_t *s)
{
    return (s->midi_on && s->midi_sync) ? 1u : 0u;
}

static void top_forget(void)
{
    c_top_valid = 0u;
}

static void top_remember(const kr1_settings_t *s, uint32_t group, uint32_t vi,
                         uint32_t running, uint32_t beat)
{
    c_top_valid = 1u;
    c_top_group = group;
    c_top_var = vi;
    c_top_running = running;
    c_top_beat = beat;
    c_top_tempo = s->tempo_bpm;
    c_top_swing = s->swing_pct;
    c_top_mode = s->swing_mode;
    c_top_ext = top_ext(s);
}

/* Redraw the beat lamps, rhythm name and status line only where they changed,
 * and clear the body below them. A view switch whose top is unchanged leaves
 * that strip alone instead of repainting it. */
static void paint_top(const kr1_settings_t *s, uint32_t group, uint32_t vi,
                      uint32_t running, uint32_t beat, uint32_t full)
{
    uint32_t status_changed;

    if (full || !c_top_valid) {
        H->fill(0, 0, 240, 240, C_PANEL);
        draw_beat_lamps(running, beat);
        draw_name(group, vi);
        draw_status(s, running);
    } else {
        H->fill(0, TOP_H, 240, 240 - TOP_H, C_PANEL);
        if (group != c_top_group || vi != c_top_var)
            draw_name(group, vi);
        status_changed = running != c_top_running ||
                         s->tempo_bpm != c_top_tempo ||
                         s->swing_pct != c_top_swing ||
                         s->swing_mode != c_top_mode ||
                         top_ext(s) != c_top_ext;
        if (status_changed)
            draw_status(s, running);
        update_beat_lamps(running, beat);
    }
    top_remember(s, group, vi, running, beat);
}

static void draw_save_notice(void)
{
    const int32_t x = 72, y = 71, w = 96, h = 18;

    H->fill(x, y, w, h, C_PANEL_DARK);
    H->fill(x, y, w, 1, C_ROW_C);
    H->fill(x, y + h - 1, w, 1, C_ROW_C);
    H->fill(x, y, 1, h, C_ROW_C);
    H->fill(x + w - 1, y, 1, h, C_ROW_C);
    H->text(x, y + 1, w, 0, "SAVED", C_ROW_C, 1);
}

static void draw_key_outline(int32_t x, int32_t y, uint16_t outline)
{
    H->fill(x - 1, y - 1, KEY_SIZE + 2, 2, outline);
    H->fill(x - 1, y + KEY_SIZE - 1, KEY_SIZE + 2, 2, outline);
    H->fill(x - 1, y, 2, KEY_SIZE, outline);
    H->fill(x + KEY_SIZE - 1, y, 2, KEY_SIZE, outline);
}

static void draw_key(int32_t x, int32_t y, uint32_t selected, uint16_t outline)
{
    H->fill(x, y, KEY_SIZE, KEY_SIZE, C_KEY);
    H->fill(x, y, KEY_SIZE, 1, C_KEY_EDGE);
    disc(x + KEY_SIZE / 2, y + KEY_SIZE / 2, 5, C_KEY_HOLE);
    rim_arcs(x + KEY_SIZE / 2, y + KEY_SIZE / 2, 5, C_KEY_SHADOW, C_KEY_EDGE);
    if (selected)
        draw_key_outline(x, y, outline);
}

static void draw_abc_highlight(uint32_t c, int32_t y)
{
    int32_t x = 200, yy = y + (int32_t)c * 28;

    H->fill(x - 1, yy - 1, 34, 2, C_PRINT);
    H->fill(x - 1, yy + 23, 34, 2, C_PRINT);
    H->fill(x - 1, yy, 2, 24, C_PRINT);
    H->fill(x + 31, yy, 2, 24, C_PRINT);
}

/* Remove a highlight box, restoring the button edge it covered. */
static void erase_abc_highlight(uint32_t c, int32_t y)
{
    int32_t x = 200, yy = y + (int32_t)c * 28;

    H->fill(x - 1, yy - 1, 34, 1, C_PANEL);
    H->fill(x - 1, yy + 24, 34, 1, C_PANEL);
    H->fill(x - 1, yy, 1, 24, C_PANEL);
    H->fill(x + 32, yy, 1, 24, C_PANEL);
    H->fill(x, yy, 32, 1, ABC_BTN[c]);
    H->fill(x, yy + 23, 32, 1, ABC_BTN[c]);
    H->fill(x, yy + 1, 1, 22, ABC_BTN[c]);
    H->fill(x + 31, yy + 1, 1, 22, ABC_BTN[c]);
}

static void draw_abc_strip(uint32_t buttons, int32_t y)
{
    uint32_t c;

    for (c = 0u; c < 3u; c++) {
        int32_t x = 200, yy = y + (int32_t)c * 28;
        char t[2];
        H->fill(x, yy, 32, 24, ABC_BTN[c]);
        t[0] = (char)('A' + (int32_t)c);
        t[1] = 0;
        text_strip_bold(x, yy + 4, 32, 0, t, C_KEY, ABC_BTN[c], 1);
        if (buttons & (1u << c))
            draw_abc_highlight(c, y);
    }
}

static void draw_keys(uint32_t group, uint32_t vi, uint32_t buttons)
{
    uint32_t c;
    uint16_t outline = row_colour(vi);

    H->fill(0, 90, 240, 92, C_PANEL);
    for (c = 0; c < 8u; c++) {
        uint32_t gl = c;
        uint32_t gu = 8u + c;
        int32_t x = KEY_X + (int32_t)c * (KEY_SIZE + KEY_GAP);
        draw_key(x, KEY_YU, group == gu, outline);
        draw_key(x, KEY_YL, group == gl, outline);
    }

    H->fill(196, 90, 44, 92, C_PANEL);
    draw_abc_strip(buttons, ABC_STRIP_Y);
}

static void sync_abc_highlights(uint32_t from, uint32_t to)
{
    uint32_t c;

    for (c = 0u; c < 3u; c++) {
        uint32_t bit = 1u << c;
        if ((from & bit) == (to & bit))
            continue;
        if (from & bit)
            erase_abc_highlight(c, ABC_STRIP_Y);
        else
            draw_abc_highlight(c, ABC_STRIP_Y);
    }
}

static void update_group_outline(uint32_t group, uint32_t vi)
{
    uint32_t c;
    int32_t x, y;

    if (group >= 16u)
        return;
    c = group < 8u ? group : group - 8u;
    x = KEY_X + (int32_t)c * (KEY_SIZE + KEY_GAP);
    y = group < 8u ? KEY_YL : KEY_YU;
    draw_key_outline(x, y, row_colour(vi));
}

static void play_icon(int32_t x, int32_t y)
{
    int32_t i;
    for (i = 0; i < 14; i++) {
        int32_t w = i <= 7 ? i + 1 : 14 - i;
        H->fill(x, y + i, w, 1, C_KEY);
    }
}

/* The transport row's three state elements, each redrawn on its own so a
 * beat-rate change never repaints the whole strip on the slow panel bus. */
static void draw_start_lamp(uint32_t running)
{
    H->fill(4 + 66, 188 + 22, 10, 10, running ? C_RED : C_KEY);
}

static void draw_intro_fill_lamps(uint32_t lamps)
{
    const int32_t y = 188;

    H->fill(94 + 4, y + 3, 8, 8, C_INTRO_BG);
    H->fill(94 + 50, y + 3, 8, 8, C_INTRO_BG);
    disc(94 + 8, y + 7, 3, lamps & KRYPTON_LAMP_INTRO ? C_RED : C_LAMP);
    disc(94 + 54, y + 7, 3, lamps & KRYPTON_LAMP_FILL_IN ? C_RED : C_LAMP);
}

static void draw_swing_switch(uint32_t mode)
{
    const int32_t x = 162, y = 188;

    H->fill(x + 4, y + 20, 66, 20, C_KEY);
    font_strip(x + 4, y + 24, 33, &kr1_font_small, "ONLY",
               mode == KRYPTON_SWING_ONLY ? C_KEY : C_DIM,
               mode == KRYPTON_SWING_ONLY ? C_A : C_KEY, 1);
    font_strip(x + 37, y + 24, 33, &kr1_font_small, "ALL",
               mode == KRYPTON_SWING_ALL_RHYTHMS ? C_KEY : C_DIM,
               mode == KRYPTON_SWING_ALL_RHYTHMS ? C_A : C_KEY, 1);
}

static void draw_bottom(uint32_t running, uint32_t mode, uint32_t lamps)
{
    const int32_t y = 188;

    H->fill(0, 184, 240, 56, C_PANEL);

    H->fill(4, y, 84, 44, C_BTN);
    font_strip(4, y + 4, 84, &kr1_font_small, "START/STOP", C_KEY, C_BTN,
               1);
    play_icon(4 + 12, y + 21);
    draw_start_lamp(running);

    H->fill(94, y, 62, 44, C_INTRO_BG);
    font_strip(94, y + 15, 62, &kr1_font_small, "INTRO", C_DIM,
               C_INTRO_BG, 1);
    font_strip(94, y + 29, 62, &kr1_font_small, "FILL IN", C_DIM,
               C_INTRO_BG, 1);
    draw_intro_fill_lamps(lamps);

    H->fill(162, y, 74, 44, C_INTRO_BG);
    font_strip(162, y + 2, 74, &kr1_font_small, "SWING", C_DIM,
               C_INTRO_BG, 1);
    draw_swing_switch(mode);
}

static void update_bottom(uint32_t running, uint32_t mode, uint32_t lamps)
{
    if (running != c_running)
        draw_start_lamp(running);
    if (lamps != c_lamps)
        draw_intro_fill_lamps(lamps);
    if (mode != c_mode)
        draw_swing_switch(mode);
}

/* The value text and level bar of one mixer column, drawn onto background
 * that is already cleared. */
static void draw_mixer_value_contents(const kr1_settings_t *s, uint32_t g,
                                      uint32_t i)
{
    uint32_t pct = s->fx_mode == 1u ? s->group_pan_pct[g]
                                   : s->group_vol_pct[g];
    int32_t x = 2 + (int32_t)i * 79;
    char v[8];
    int32_t vw;

    if (s->fx_mode == 1u) {
        if (pct == 50u) {
            s_copy(v, "C");
        } else {
            v[0] = pct < 50u ? 'L' : 'R';
            s_uint(v + 1, pct < 50u ? 50u - pct : pct - 50u);
        }
    } else {
        s_uint(v, pct);
    }
    vw = font_text_w(&kr1_font_display, v);
    font_strip(x + (77 - vw) / 2, 134, vw, &kr1_font_display, v, C_PRINT,
               C_PANEL_DARK, 0);
    H->fill(x + 4, 166, 65, 3, C_KEY);
    H->fill(x + 4, 166, (int32_t)(65u * pct / 100u), 3, C_ROW_A);
}

/* The value and the level bar of one mixer column, without the instrument
 * name above them. Erasing from the value row down keeps the name in place
 * when a group knob moves. */
static void draw_mixer_value(const kr1_settings_t *s, uint32_t g, uint32_t i)
{
    int32_t x = 2 + (int32_t)i * 79;

    H->fill(x, 134, 77, 35, C_PANEL_DARK);
    draw_mixer_value_contents(s, g, i);
}

/* One full mixer column: the group name, its value and the level bar. Turning
 * a group knob while the mixer is open repaints only the value and bar of the
 * column it changed, so several knobs moving at once stay stable instead of
 * flickering and the names are left untouched. */
static void draw_mixer_cell(const kr1_settings_t *s, uint32_t g, uint32_t i)
{
    int32_t x = 2 + (int32_t)i * 79;

    H->fill(x, 116, 77, 60, C_PANEL_DARK);
    font_strip(x, 120, 77, &kr1_font_small, VOL_GROUP_NAME[g], C_DIM,
               C_PANEL_DARK, 1);
    draw_mixer_value_contents(s, g, i);
}

static uint32_t mixer_cell_changed(const kr1_settings_t *s, uint32_t g)
{
    if (s->fx_mode == 1u)
        return s->group_pan_pct[g] != c_gp[g];
    return s->group_vol_pct[g] != c_gv[g];
}

/* The mixer pages replace the rhythm-key bed with the page/mode header and
 * the three knob values; the name, status line and beat lamps stay above. */
static void draw_mixer(const kr1_settings_t *s, uint32_t page)
{
    uint32_t base = page == 2u ? 3u : 0u;
    uint32_t i;

    char hdr[32];

    H->fill(0, 90, 240, 92, C_PANEL);
    s_copy(hdr, "VOL ");
    s_uint(hdr + 4, page);
    s_add(hdr, s->fx_mode == 1u ? " - INSTRUMENTS PAN"
                               : " - INSTRUMENTS VOLUME");
    text_strip_heavy(0, 94, 240, hdr, C_ROW_A, C_PANEL, 1);
    for (i = 0u; i < 3u; i++)
        draw_mixer_cell(s, base + i, i);
}

static void draw_idle_full(const kr1_settings_t *s, uint32_t page, uint32_t group,
                           uint32_t vi, uint32_t buttons, uint32_t running,
                           uint32_t beat, uint32_t lamps, uint32_t full)
{
    paint_top(s, group, vi, running, beat, full);
    if (page != 0u)
        draw_mixer(s, page);
    else
        draw_keys(group, vi, buttons);
    draw_bottom(running, s->swing_mode, lamps);
}

static void draw_idle(const kr1_settings_t *s, const kr1_snapshot_t *snap,
                      uint32_t page, uint32_t buttons, uint32_t full)
{
    uint32_t group = selected_group(s);
    uint32_t vi = variation_index(s->rhythm);
    uint32_t running = snap->running ? 1u : 0u;
    uint32_t beat = running ? ((snap->step / 4u) & 7u) : 0xFFFFFFFFu;
    uint32_t tempo = s->tempo_bpm;
    uint32_t swing = s->swing_pct;
    uint32_t mode = s->swing_mode;
    uint32_t ext = (s->midi_on && s->midi_sync) ? 1u : 0u;
    uint32_t lamps = snap->lamps;

    if (full || !have_drawn || c_view != 0u) {
        draw_idle_full(s, page, group, vi, buttons, running, beat, lamps,
                       full);
        have_drawn = 1u;
    } else {
        update_beat_lamps(running, beat);
        if (group != c_group) {
            draw_name(group, vi);
            if (page == 0u)
                draw_keys(group, vi, buttons);
        } else {
            if (vi != c_var) {
                draw_name(group, vi);
                if (page == 0u && page == c_page)
                    update_group_outline(group, vi);
            }
            if (page == 0u && page == c_page &&
                buttons != c_variation_buttons)
                sync_abc_highlights(c_variation_buttons, buttons);
        }
        if (running != c_running || tempo != c_tempo ||
            swing != c_swing || mode != c_mode || ext != c_ext)
            draw_status(s, running);
        if (page != c_page || s->fx_mode != c_fx_mode) {
            if (page != 0u)
                draw_mixer(s, page);
            else
                draw_keys(group, vi, buttons);
        } else if (page != 0u) {
            uint32_t base = page == 2u ? 3u : 0u;
            uint32_t i;

            for (i = 0u; i < 3u; i++) {
                uint32_t g = base + i;
                if (mixer_cell_changed(s, g))
                    draw_mixer_value(s, g, i);
            }
        } else if (groups_changed(s)) {
            draw_keys(group, vi, buttons);
        }
        update_bottom(running, mode, lamps);
    }

    top_remember(s, group, vi, running, beat);
    c_view = 0u;
    c_lamps = lamps;
    c_variation_buttons = buttons;
    sync_common(s, group, vi, running, beat, page);
}

/* ---- key detail view ---------------------------------------------------- */

static void draw_big_key(int32_t x, int32_t y, int32_t w)
{
    int32_t cx = x + w / 2, cy = y + w / 2, r = w * 30 / 100;

    H->fill(x - 2, y - 2, w + 4, w + 4, C_PANEL_DARK);
    H->fill(x, y, w, w, C_KEY);
    H->fill(x - 1, y - 1, w + 2, 1, C_PRINT);
    H->fill(x - 1, y + w, w + 2, 1, C_PRINT);
    H->fill(x - 1, y, 1, w, C_PRINT);
    H->fill(x + w, y, 1, w, C_PRINT);
    H->fill(x + 5, y + 3, w - 10, 1, C_KEY_EDGE);
    disc(cx, cy, r, C_KEY_HOLE);
    rim_arcs(cx, cy, r, C_KEY_SHADOW, C_KEY_EDGE);
}

static void draw_detail_art(uint32_t group, uint32_t vi, uint32_t buttons)
{
    static const int32_t UPPER_ROWS[3] = { 82, 102, 122 };
    static const int32_t LOWER_ROWS[3] = { 162, 182, 202 };
    const int32_t *rows = group >= 8u ? UPPER_ROWS : LOWER_ROWS;
    int32_t key_y = group >= 8u ? 154 : 88;
    int32_t bracket_y = group >= 8u ? 142 : 154;
    int32_t i;

    /* Printed bracket art, with a gap between the key and the bracket. */
    H->fill(44, bracket_y, 141, 1, C_DIM);
    if (group >= 8u) {
        H->fill(44, bracket_y - 4, 1, 4, C_DIM);
        H->fill(184, bracket_y - 4, 1, 4, C_DIM);
        H->fill(120, bracket_y, 1, key_y - bracket_y, C_DIM);
    } else {
        H->fill(44, bracket_y, 1, 4, C_DIM);
        H->fill(184, bracket_y, 1, 4, C_DIM);
        H->fill(120, key_y + 56, 1, bracket_y - (key_y + 56), C_DIM);
    }

    draw_big_key(92, key_y, 56);
    draw_abc_strip(buttons, ABC_STRIP_Y);

    for (i = 0; i < 3; i++) {
        int32_t yy = rows[i];
        int on = ((int32_t)vi == i);
        uint16_t bg = on ? C_HILITE : C_PANEL;
        uint16_t col = row_colour((uint32_t)i);
        char letter[2];
        letter[0] = (char)('A' + i);
        letter[1] = 0;
        if (on)
            H->fill(40, yy - 2, 148, 20, C_HILITE);
        text_strip_bold(44, yy, 14, 0, letter, col, bg, 0);
        text_strip(60, yy, 128, 0, GROUP_NAME[group][i], col, bg, 0);
        if (on) {
            /* Draw the frame over the text strips: the name's opaque
             * background reaches the right edge and would erase it. */
            H->fill(40, yy - 2, 148, 1, C_PRINT);
            H->fill(40, yy + 17, 148, 1, C_PRINT);
            H->fill(40, yy - 2, 1, 20, C_PRINT);
            H->fill(187, yy - 2, 1, 20, C_PRINT);
        }
    }
}

static void draw_detail(const kr1_settings_t *s, const kr1_snapshot_t *snap,
                        uint32_t page, uint32_t detail_group,
                        uint32_t buttons, uint32_t full)
{
    uint32_t group = selected_group(s);
    uint32_t vi = variation_index(s->rhythm);
    uint32_t running = snap->running ? 1u : 0u;
    uint32_t beat = running ? ((snap->step / 4u) & 7u) : 0xFFFFFFFFu;
    uint32_t tempo = s->tempo_bpm;
    uint32_t swing = s->swing_pct;
    uint32_t mode = s->swing_mode;
    uint32_t ext = (s->midi_on && s->midi_sync) ? 1u : 0u;

    if (detail_group > 15u)
        detail_group = 0u;

    if (full || !have_drawn || c_view != 1u ||
        detail_group != c_detail_group || group != c_group ||
        vi != c_var || buttons != c_variation_buttons ||
        running != c_running || tempo != c_tempo ||
        swing != c_swing || mode != c_mode || ext != c_ext) {
        paint_top(s, group, vi, running, beat, full);
        draw_detail_art(detail_group, vi, buttons);
        have_drawn = 1u;
    } else {
        update_beat_lamps(running, beat);
    }

    top_remember(s, group, vi, running, beat);
    c_view = 1u;
    c_detail_group = detail_group;
    c_variation_buttons = buttons;
    sync_common(s, group, vi, running, beat, page);
}

/* ---- PRESETS browse overlay --------------------------------------------- */

static int32_t presets_start(uint32_t index)
{
    int32_t start = (int32_t)index - 2;

    if (start < 0)
        start = 0;
    if (start > 43)
        start = 43;
    return start;
}

static void draw_presets_counter(uint32_t index)
{
    char t[12];

    s_uint(t, index + 1u);
    s_add(t, "/48");
    text_strip(140, 58, 80, 0, t, C_DIM, C_PANEL_DARK, 2);
}

static void draw_presets_row(int32_t pos, uint32_t ri, uint32_t index)
{
    int32_t yy = 84 + pos * 26;
    uint32_t g = ri / 3u;
    uint32_t vii = ri % 3u;
    uint32_t on = ri == index;
    uint16_t col = row_colour(vii);
    uint16_t bg = on ? C_HILITE : C_PANEL_DARK;
    char num[4], letter[2];

    H->fill(20, yy - 2, 200, 19, bg);
    if (on) {
        H->fill(20, yy - 2, 200, 1, C_PRINT);
        H->fill(20, yy + 16, 200, 1, C_PRINT);
        H->fill(20, yy - 2, 1, 19, C_PRINT);
        H->fill(219, yy - 2, 1, 19, C_PRINT);
    }
    s_uint(num, g + 1u);
    letter[0] = (char)('A' + (int32_t)vii);
    letter[1] = 0;
    text_strip(24, yy, 22, 0, num, on ? C_PRINT : C_DIM, bg, 0);
    if (on)
        text_strip_bold(50, yy, 140, 0, GROUP_NAME[g][vii], col, bg, 0);
    else
        text_strip(50, yy, 140, 0, GROUP_NAME[g][vii], col, bg, 0);
    text_strip(196, yy, 20, 0, letter, col, bg, 2);
}

static void draw_presets_overlay(uint32_t index)
{
    int32_t start, i;

    H->fill(10, 54, 220, 174, C_PANEL_DARK);
    H->fill(10, 54, 220, 1, C_ORANGE);
    H->fill(10, 227, 220, 1, C_ORANGE);
    H->fill(10, 54, 1, 174, C_ORANGE);
    H->fill(229, 54, 1, 174, C_ORANGE);

    text_strip_bold(20, 58, 170, 0, "PRESETS", C_ROW_A, C_PANEL_DARK, 1);
    draw_presets_counter(index);

    start = presets_start(index);
    for (i = 0; i < 5; i++)
        draw_presets_row(i, (uint32_t)(start + i), index);
}

static void draw_presets(const kr1_settings_t *s, const kr1_snapshot_t *snap,
                         uint32_t index, uint32_t full)
{
    uint32_t group = selected_group(s);
    uint32_t vi = variation_index(s->rhythm);
    uint32_t running = snap->running ? 1u : 0u;
    uint32_t beat = running ? ((snap->step / 4u) & 7u) : 0xFFFFFFFFu;

    if (index > 47u)
        index = 47u;

    if (full || !have_drawn || c_view != 2u) {
        H->fill(0, 0, 240, 240, C_PANEL);
        draw_beat_lamps(running, beat);
        draw_name(group, vi);
        draw_presets_overlay(index);
        have_drawn = 1u;
    } else {
        if (group != c_group || vi != c_var)
            draw_name(group, vi);
        update_beat_lamps(running, beat);
        if (index != c_presets_index) {
            int32_t old_start = presets_start(c_presets_index);
            int32_t new_start = presets_start(index);
            int32_t pos;
            for (pos = 0; pos < 5; pos++) {
                int32_t ori = old_start + pos, nri = new_start + pos;
                /* Redraw moved rows and the rows whose highlight flipped. */
                if (ori != nri || ori == (int32_t)c_presets_index ||
                    nri == (int32_t)index)
                    draw_presets_row(pos, (uint32_t)nri, index);
            }
            draw_presets_counter(index);
        }
    }

    /* The overlay covers the status line, so the next view must repaint it. */
    top_forget();
    c_view = 2u;
    c_presets_index = index;
    c_group = group;
    c_var = vi;
    c_running = running;
    c_beat = beat;
}

/* ---- knob focus view ---------------------------------------------------- */

#define FOCUS_CX 120
#define FOCUS_CY 130                           /* large knob centre, below the status line */
#define FOCUS_CANVAS_Y 74                      /* the knob art's 96-row canvas */
#define FOCUS_R_LARGE 28

static uint32_t c_focus, c_focus_posx, c_focus_raw;
static uint16_t note_ram[KR_NOTE_STRAIGHT_W * KR_NOTE_STRAIGHT_H > KR_NOTE_SWUNG_W * KR_NOTE_SWUNG_H
                         ? KR_NOTE_STRAIGHT_W * KR_NOTE_STRAIGHT_H
                         : KR_NOTE_SWUNG_W * KR_NOTE_SWUNG_H];

/* Twelve positions 30 degrees apart from 120 degrees (lower left) around the
 * top to 60 degrees (lower right); the bottommost (90 degrees) is omitted. */
static const int16_t FOCUS_COS[11] = {
    -16384, -28378, -32767, -28378, -16384, 0,
    16384, 28378, 32767, 28378, 16384
};
static const int16_t FOCUS_SIN[11] = {
    28378, 16384, 0, -16384, -28378, -32768,
    -28378, -16384, 0, 16384, 28378
};

static void tick_pos(int32_t cx, int32_t cy, int32_t r, uint32_t i,
                     int32_t *x, int32_t *y)
{
    if (i > 10u)
        i = 10u;
    *x = cx + (int32_t)((int32_t)FOCUS_COS[i] * r / 32768);
    *y = cy + (int32_t)((int32_t)FOCUS_SIN[i] * r / 32768);
}

/* The marker direction for a fractional tick position (Q8, 0 .. 10*256). The
 * tick vectors are interpolated so the pointer moves on every knob change, not
 * only when it reaches the next tick. */
#define FOCUS_POS_SCALE 256u

static void marker_dir(uint32_t posx, int32_t *ux, int32_t *uy)
{
    uint32_t i = posx / FOCUS_POS_SCALE;
    int32_t f = (int32_t)(posx % FOCUS_POS_SCALE);

    if (i >= 10u) {
        *ux = FOCUS_COS[10];
        *uy = FOCUS_SIN[10];
        return;
    }
    *ux = (int32_t)FOCUS_COS[i] +
          ((int32_t)FOCUS_COS[i + 1u] - (int32_t)FOCUS_COS[i]) * f /
              (int32_t)FOCUS_POS_SCALE;
    *uy = (int32_t)FOCUS_SIN[i] +
          ((int32_t)FOCUS_SIN[i + 1u] - (int32_t)FOCUS_SIN[i]) * f /
              (int32_t)FOCUS_POS_SCALE;
}

static void marker_ends(int32_t cx, int32_t cy, int32_t r, uint32_t posx,
                        int32_t *x0, int32_t *y0, int32_t *x1, int32_t *y1)
{
    int32_t ux, uy;

    marker_dir(posx, &ux, &uy);
    *x0 = cx + (int32_t)(ux * 10 / 32768);
    *y0 = cy + (int32_t)(uy * 10 / 32768);
    *x1 = cx + (int32_t)(ux * (r - 7) / 32768);
    *y1 = cy + (int32_t)(uy * (r - 7) / 32768);
}

/* The marker lies on the knob's solid face, so its bounding box can be erased
 * with the face colour and redrawn alone instead of repainting the view. */
static void marker_bounds(int32_t cx, int32_t cy, int32_t r, uint32_t posx,
                          int32_t *bx, int32_t *by, int32_t *bw, int32_t *bh)
{
    int32_t x0, y0, x1, y1, minx, miny, maxx, maxy;

    marker_ends(cx, cy, r, posx, &x0, &y0, &x1, &y1);
    minx = x0 < x1 ? x0 : x1;
    maxx = x0 > x1 ? x0 : x1;
    miny = y0 < y1 ? y0 : y1;
    maxy = y0 > y1 ? y0 : y1;
    *bx = minx - 1;
    *by = miny - 1;
    *bw = maxx - minx + 3;                     /* one pixel line, inclusive ends */
    *bh = maxy - miny + 3;
}

static void draw_marker(int32_t cx, int32_t cy, int32_t r, uint32_t posx)
{
    int32_t x0, y0, x1, y1, bx, by, bw, bh;

    marker_ends(cx, cy, r, posx, &x0, &y0, &x1, &y1);
    marker_bounds(cx, cy, r, posx, &bx, &by, &bw, &bh);
    H->cv_begin(bw, bh, C_KEY);
    H->cv_line(x0 - bx, y0 - by, x1 - bx, y1 - by, C_PRINT);
    H->cv_blit(bx, by);
}

static void erase_marker(int32_t cx, int32_t cy, int32_t r, uint32_t posx)
{
    int32_t bx, by, bw, bh;

    marker_bounds(cx, cy, r, posx, &bx, &by, &bw, &bh);
    H->fill(bx, by, bw, bh, C_KEY);
}

static void draw_knob(int32_t cx, int32_t cy, int32_t r)
{
    uint32_t i;
    int32_t x0, y0, x1, y1;

    for (i = 1u; i <= 9u; i++) {
        tick_pos(cx, cy, r + 4, i, &x0, &y0);
        tick_pos(cx, cy, r + 9, i, &x1, &y1);
        H->cv_line(x0, y0, x1, y1, C_DIM);
    }
    cv_disc(cx, cy, r + 2, C_HILITE);
    cv_disc(cx, cy, r, C_KEY_EDGE);
    cv_disc(cx, cy, r - 3, C_KEY);
    cv_disc(cx, cy, 7, C_HILITE);
}

static void blit_note(uint32_t swung, int32_t x, int32_t y)
{
    uint32_t w, h, i;
    const uint16_t *p = swung ? kr1_note_swung(&w, &h) : kr1_note_straight(&w, &h);

    if (!p || w == 0u || h == 0u ||
        w * h > sizeof note_ram / sizeof note_ram[0])
        return;
    for (i = 0; i < w * h; i++)
        note_ram[i] = p[i];
    H->blit(x - (int32_t)w / 2, y - (int32_t)h / 2, (int32_t)w, (int32_t)h,
            note_ram);
}

/* One scale label per tick position; NULL leaves the position unlabelled.
 * The end positions are labelled even on a large knob, whose end ticks are
 * omitted. */
static const char *focus_label(uint32_t kind, uint32_t i)
{
    static const char *const DIGIT[10] = {
        "0", "1", "2", "3", "4", "5", "6", "7", "8", "9"
    };

    switch (kind) {
    case KR1_FOCUS_TEMPO:
        if (i == 0u)
            return "SLOW";
        if (i == 10u)
            return "FAST";
        return DIGIT[i];
    case KR1_FOCUS_MASTER:
        if (i == 0u || i == 10u)
            return i == 0u ? "MIN" : "MAX";
        return 0;
    default:
        return 0;                              /* swing uses note bitmaps */
    }
}

#ifdef KR1_TEST
const char *kr1_focus_label(uint32_t kind, uint32_t i)
{
    return focus_label(kind, i);
}
#endif

static void draw_focus_labels(uint32_t kind, int32_t cy, uint32_t r)
{
    uint32_t i;

    for (i = 0; i <= 10u; i++) {
        const char *t = focus_label(kind, i);
        int32_t x, y;

        tick_pos(FOCUS_CX, cy, (int32_t)r + 20, i, &x, &y);
        if (t) {
            const kr1_font_t *f = &kr1_font_small;
            int32_t lw = font_text_w(f, t);
            font_strip(x - lw / 2, y - (int32_t)f->h / 2, lw, f, t, C_DIM,
                       C_PANEL, 0);
        } else if (kind == KR1_FOCUS_SWING && (i == 0u || i == 10u)) {
            blit_note(i == 10u, x, y);
        }
    }
}

static void draw_focus_value(uint32_t kind, const kr1_settings_t *s)
{
    char t[24];

    text_strip_heavy(0, 188, 240, kind == KR1_FOCUS_TEMPO ? "TEMPO"
                             : kind == KR1_FOCUS_SWING ? "SWING"
                                                      : "MASTER",
                     C_DIM, C_PANEL, 1);
    if (kind == KR1_FOCUS_TEMPO) {
        uint32_t tenths = kr1_tempo_tenths(s);

        if (tenths % 10u)
            s_fixed1(t, tenths);
        else
            s_uint(t, tenths / 10u);
        s_add(t, " BPM");
    } else if (kind == KR1_FOCUS_SWING) {
        s_uint(t, kr1_swing_display_pct(s->swing_pct));
        s_add(t, "%");
    } else {
        s_fixed2(t, (uint32_t)kr1_master_q16(s->master_pct));
    }
    font_strip(0, 204, 240, &kr1_font_display, t, C_PRINT, C_PANEL, 1);
}

static void draw_focus(const kr1_settings_t *s, const kr1_snapshot_t *snap,
                       uint32_t page, uint32_t kind, uint32_t full)
{
    uint32_t running = snap->running ? 1u : 0u;
    uint32_t beat = running ? ((snap->step / 4u) & 7u) : 0xFFFFFFFFu;
    int32_t r = FOCUS_R_LARGE;
    int32_t cy = FOCUS_CY;
    uint32_t posx = 0u;
    uint32_t raw = 0u;

    switch (kind) {
    case KR1_FOCUS_TEMPO: {
        /* The panel's reverse-log taper, close enough for the pointer: ten
         * steps from 38 to 380 BPM, the middle one at 120. Interpolate within
         * a step in tenths of a BPM so fine changes also move the pointer
         * where a step is wide enough to show it. */
        static const uint16_t BPM_AT[11] = {
            38u, 48u, 60u, 76u, 95u, 120u, 151u, 190u, 239u, 300u, 380u
        };
        uint32_t i = 0u, span, off;

        raw = kr1_tempo_tenths(s);
        while (i < 10u && raw >= (uint32_t)BPM_AT[i + 1u] * 10u)
            i++;
        if (i >= 10u) {
            posx = 10u * FOCUS_POS_SCALE;
        } else {
            span = ((uint32_t)BPM_AT[i + 1u] - BPM_AT[i]) * 10u;
            off = raw > (uint32_t)BPM_AT[i] * 10u
                      ? raw - (uint32_t)BPM_AT[i] * 10u : 0u;
            posx = i * FOCUS_POS_SCALE + off * FOCUS_POS_SCALE / span;
        }
        break;
    }
    case KR1_FOCUS_SWING:
        raw = s->swing_pct;
        posx = (uint32_t)s->swing_pct * 10u * FOCUS_POS_SCALE / 100u;
        break;
    case KR1_FOCUS_MASTER:
        raw = s->master_pct;
        posx = (uint32_t)s->master_pct * 10u * FOCUS_POS_SCALE / 100u;
        break;
    default:
        break;
    }
    if (posx > 10u * FOCUS_POS_SCALE)
        posx = 10u * FOCUS_POS_SCALE;

    if (full || !have_drawn || c_view != 3u || kind != c_focus ||
        running != c_running || selected_group(s) != c_group ||
        variation_index(s->rhythm) != c_var) {
        paint_top(s, selected_group(s), variation_index(s->rhythm), running,
                  beat, full);
        H->cv_begin(240, 96, C_PANEL);
        draw_knob(FOCUS_CX, cy - FOCUS_CANVAS_Y, r);
        H->cv_blit(0, FOCUS_CANVAS_Y);
        draw_marker(FOCUS_CX, cy, r, posx);
        draw_focus_labels(kind, cy, (uint32_t)r);
        draw_focus_value(kind, s);
        have_drawn = 1u;
    } else {
        update_beat_lamps(running, beat);
        /* Redraw just the pointer as the value moves, and repaint the status
         * and value text when the raw value changes. */
        if (posx != c_focus_posx) {
            erase_marker(FOCUS_CX, cy, r, c_focus_posx);
            draw_marker(FOCUS_CX, cy, r, posx);
        }
        if (raw != c_focus_raw)
            draw_focus_value(kind, s);
        if (running != c_top_running || s->tempo_bpm != c_top_tempo ||
            s->swing_pct != c_top_swing || s->swing_mode != c_top_mode ||
            top_ext(s) != c_top_ext)
            draw_status(s, running);
    }

    top_remember(s, selected_group(s), variation_index(s->rhythm), running,
                 beat);
    c_view = 3u;
    c_focus = kind;
    c_focus_posx = posx;
    c_focus_raw = raw;
    sync_common(s, selected_group(s), variation_index(s->rhythm), running, beat,
                page);
}

/* ---- GLOBAL / MIDI menu ------------------------------------------------- */

#define MENU_ROW_TOP 58
#define MENU_ROW_H   28
#define MENU_TEXT_H  16

static void draw_menu_row(int32_t top, uint32_t sel, const char *label,
                          const char *value, uint32_t dim)
{
    uint16_t bg = sel ? C_HILITE : C_BLACK;

    H->fill(0, top, 240, MENU_ROW_H, bg);
    H->cv_begin(240, MENU_TEXT_H, bg);
    H->cv_text(12, 0, 0, label, sel ? C_ROW_A : C_PRINT);
    H->cv_text(150, 0, 0, value, dim ? C_DIM : sel ? C_ROW_A : C_PRINT);
    H->cv_blit(0, top + (MENU_ROW_H - MENU_TEXT_H) / 2);
}

static void draw_menu_header(void)
{
    const char *lib = "libkrypton " KR1_KRYPTON_VERSION;
    int32_t w = H->text_w(0, lib);

    H->text(8, 8, 120, 0, "VER " KR1_VERSION, C_ROW_A, 0);
    H->text(232 - w, 8, w, 0, lib, C_DIM, 0);
    H->fill(0, 26, 240, 1, C_KEY_EDGE);
    H->text(0, 36, 240, 0, "OPTIONS", C_DIM, 1);
}

static void draw_menu(const kr1_settings_t *s, uint32_t sel, uint32_t full)
{
#ifdef KR1_MIDI_IN
    char t[4];
#endif
    uint32_t ext = s->midi_on && s->midi_sync;
    uint32_t dim = s->midi_on ? 0u : 1u;
    uint32_t fresh = full || !have_drawn || c_view != 4u;

    if (fresh) {
        H->fill(0, 0, 240, 240, C_BLACK);
        draw_menu_header();
        H->text(0, 212, 240, 0, "SEL: CHANGE    HOME: BACK", C_DIM, 1);
    }
    {
        uint32_t row[3] = { 0u, 0u, 0u };

        if (fresh) {
            row[0] = row[1] = 1u;
#ifdef KR1_MIDI_IN
            row[2] = 1u;
#endif
        } else if (s->midi_on != c_midi_on) {
            row[0] = row[1] = 1u;
#ifdef KR1_MIDI_IN
            row[2] = 1u;
#endif
        } else {
            if (sel != c_menu_sel) {
                row[c_menu_sel] = 1u;
                row[sel] = 1u;
            }
            if (s->midi_sync != c_midi_sync)
                row[1] = 1u;
#ifdef KR1_MIDI_IN
            if (s->midi_ch != c_midi_ch)
                row[2] = 1u;
#endif
        }

        if (row[0])
            draw_menu_row(MENU_ROW_TOP + 0 * MENU_ROW_H, sel == 0u, "MIDI",
                          s->midi_on ? "ON" : "OFF", 0u);
        if (row[1])
            draw_menu_row(MENU_ROW_TOP + 1 * MENU_ROW_H, sel == 1u, "SYNC",
                          ext ? "EXT" : "OFF", dim);
#ifdef KR1_MIDI_IN
        if (row[2]) {
            s_uint(t, s->midi_ch);
            draw_menu_row(MENU_ROW_TOP + 2 * MENU_ROW_H, sel == 2u, "CHANNEL",
                          t, dim);
        }
#endif
    }

    have_drawn = 1u;
    top_forget();
    c_view = 4u;
    c_menu_sel = sel;
    c_midi_on = s->midi_on;
    c_midi_sync = s->midi_sync;
    c_midi_ch = s->midi_ch;
}

void kr1_display_reset(const hb_host_t *h)
{
    H = h;
    have_drawn = 0u;
    top_forget();
    c_view = 0xFFFFFFFFu;
    c_save_notice = 0u;
}

void kr1_display_draw(const kr1_settings_t *s, const kr1_snapshot_t *snap,
                      const kr1_view_t *view, uint32_t full)
{
    uint32_t notice = view->save_notice ? 1u : 0u;
    uint32_t notice_changed = notice != c_save_notice;
    uint32_t view_before = c_view;

    if (notice_changed)
        full = 1u;
    if (view->menu_active)
        draw_menu(s, view->menu_sel, full);
    else if (view->presets_active)
        draw_presets(s, snap, view->presets_index, full);
    else if (view->detail_active)
        draw_detail(s, snap, view->page, view->detail_group,
                    view->variation_buttons, full);
    else if (view->focus_kind != KR1_FOCUS_NONE)
        draw_focus(s, snap, view->page, view->focus_kind, full);
    else
        draw_idle(s, snap, view->page, view->variation_buttons, full);
    if (notice && (full || notice_changed || c_view != view_before))
        draw_save_notice();
    c_save_notice = notice;
}
