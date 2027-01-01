/* SPDX-License-Identifier: GPL-3.0-only */
/* KR-1: the Korg KR-55 rhythm machine as an fm1-dock module.
 *
 * Phases 0-3: the dry engine, the rhythm-selection panel, the mixer pages and
 * the knob focus view. libkrypton owns the sound; this file only hands it
 * settings from the main loop through a request mailbox and publishes the
 * pattern view back for the display. The first version is deliberately built
 * without reverb support: KRYPTON_FX_REVERB is not defined, so FX cycles
 * VOLUME and PAN only.
 */
#include <string.h>

#include "hb_module.h"
#include "krypton.h"
#include "kr1_arena.h"
#include "kr1_assets.h"
#include "kr1_display.h"
#include "kr1_mailbox.h"
#include "kr1_settings.h"

#define KR1_BLOCK 256u
#define KR1_SAMPLE_RATE 44100u
#define KR1_BTN_COUNT 14u

static const hb_host_t *H;
static krypton_context ctx;
static int16_t scratch[2u * KR1_BLOCK];
static uint32_t was_running;

static kr1_settings_t set;
/* The mixer page is a session view only: it is never part of the settings
 * record, and the module always starts on the main page. */
static uint32_t page;
/* The record last written to flash. Rhythm, tempo and swing changes stay out
 * of automatic saves by taking these values from here until SAVE is pressed. */
static kr1_settings_t saved;
static kr1_snapshot_t snapshot;
static volatile uint32_t run_want;
/* With external MIDI sync the transport belongs to the DAW: PLAY or SEQ arms
 * a start, and the DAW's start/continue plays it (PLAY: the main pattern,
 * SEQ: the group's intro). Blink the arming button(s) while armed and
 * stopped; a start plays only a stopped, armed transport, clocks are
 * followed only while the transport runs, and a stop only acts on a running
 * transport. The clock's stop drops the arm, so the next start plays
 * nothing until the user re-arms. The arm is otherwise cleared by pressing
 * the arming button again (a press on the running transport also stops it
 * locally and drops the arm), by leaving external sync, and in init/release. */
#define KR1_ARM_NONE 0u
#define KR1_ARM_PLAY 1u                         /* a start plays the main pattern */
#define KR1_ARM_SEQ  2u                         /* a start plays the intro */
static volatile uint32_t ext_armed;
static uint32_t dirty;
static uint32_t t_dirty;
static uint32_t save_want;
static uint32_t save_notice_on;
static uint32_t save_notice_t0;
/* Bumped by ui() for every selection or intro/fill change. render() polls the
 * pattern view when it sees a value it has not polled for yet; a monotonic
 * counter cannot lose an update the way a clear-on-read flag can. */
static volatile uint32_t snapshot_want;
static uint32_t snapshot_seen;

/* MIDI in. HB_F_MIDI_RT hands clock and transport to midi() from the audio
 * interrupt, just before render(); notes and controllers arrive from the main
 * loop. The audio-side config is the copy the interrupt reads; apply_request()
 * updates it. Notes cross from the main loop to render() through this ring. */
static volatile uint8_t midi_on, midi_sync, midi_ch;
static volatile uint8_t midi_transport;         /* 1 start, 2 stop, 0 none */
static volatile uint32_t midi_clocks;           /* F8 ticks waiting for render() */
/* KR1_MIDI_IN: triggering instruments from incoming MIDI notes is disabled by
 * default. A note can call into libkrypton at an arbitrary point in the block,
 * and the CPU headroom is too small to promise it stays inside the budget.
 * The MIDI on/off and clock-sync options are always available. */
#ifdef KR1_MIDI_IN
#define KR1_MIDI_Q 32u
static volatile uint8_t midi_q[KR1_MIDI_Q];
static volatile uint32_t midi_q_head, midi_q_tail;
#endif

/* The GLO button opens a small global menu; it is a session view. */
static uint32_t menu_active;
static uint32_t menu_sel;

/* The sixteen white keys of F3..G5, left to right, are groups 1..16. The
 * black keys (group -1) are not rhythm selectors. */
static const int8_t KEY_TO_GROUP[27] = {
    0, -1, 1, -1, 2, -1, 3, 4, -1, 5, -1, 6, 7, -1,
    8, -1, 9, -1, 10, 11, -1, 12, -1, 13, 14, -1, 15
};
static const uint8_t GROUP_TO_KEY[16] = {
    0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26
};

/* The right-hand black keys MONO, POLY and F#5 are A/B/C; the OP4/OP5 pair
 * is the two-position swing ONLY/ALL switch. The GLO hard button opens the
 * global/MIDI menu. */
static const uint8_t ABC_KEY[3] = { 20u, 22u, 25u };
static const uint32_t ABC_VARIATION[3] = {
    KRYPTON_VARIATION_A, KRYPTON_VARIATION_B, KRYPTON_VARIATION_C
};
#define SWING_KEY_ONLY 8u                       /* OP4, C#4 */
#define SWING_KEY_ALL 10u                       /* OP5, D#4 */

/* General MIDI percussion, folded onto libkrypton's twelve voices the same
 * way kr79 does (the GM1 kit 35..81 plus the GM2 extensions around it). The
 * library has no note map; this is the module's. Notes outside 27..87 do
 * nothing. Gated with the note trigger itself (see KR1_MIDI_IN above). */
#ifdef KR1_MIDI_IN
static const int8_t GM_DRUM[61] = {
    10,  1, 10, 10,  9,  9,  9, 11,  0,  0,  9,  1,  1,  1,  7,  3,
     7,  3,  8,  4,  8,  8,  2,  8,  2,  2, 11,  9,  2, 11,  2, 10,
     2,  6,  5,  6,  6,  5,  6,  5, 11, 11, 10, 10, 10, 10, 10, 10,
    10, 10, 10, 10, 10, 11, 11, 10, 11, 11, 10,  0,  0
};

static int32_t instr_for_note(uint32_t note)
{
    if (note < 27u || note > 87u)
        return -1;
    return GM_DRUM[note - 27u];
}
#endif

#define KR1_KEY_HOLD_MS 1500u
#define KR1_DETAIL_TAP_MS 500u
#define KR1_PRESETS_TIMEOUT_MS 1500u
#define KR1_FOCUS_TIMEOUT_MS 1800u
#define KR1_SAVE_NOTICE_MS 1500u
#define KR1_ARM_BLINK_MS 400u

/* key_mask is the physical keys held. group_latch is the selection asserted to
 * the library: a short press latches a rhythm key and a long hold releases it
 * while still held, so several keys can stay selected after the fingers are
 * gone. The *_prelatched masks remember which keys a long press may release,
 * the *_long_fired masks keep its release from acting twice, and a fresh
 * gesture that starts on an unlatched key replaces the selection. */
static uint16_t key_mask;                       /* rhythm keys held, bit n = group n */
static uint16_t group_latch;                    /* selected rhythm keys, bit n = group n */
static uint16_t group_prelatched;
static uint16_t group_long_fired;               /* a hold already released this key */
static uint32_t group_down_ms[16];
static uint32_t group_chord;                    /* the gesture pressed several keys */
static uint32_t abc_down;                       /* A/B/C banks held, KRYPTON_VARIATION_* bits */
static uint32_t abc_latch;                      /* selected A/B/C banks */
static uint32_t abc_prelatched;
static uint32_t abc_long_fired;                 /* a hold already released this bank */
static uint32_t abc_chord;                      /* the gesture pressed several banks */
static uint32_t abc_down_ms[3];

static uint32_t detail_active;
static uint32_t detail_group;
static uint32_t detail_t0;

static uint32_t presets_active;
static uint32_t presets_index;
static uint32_t presets_t0;

static uint16_t led_mask;
static uint32_t led_variation = ~0u;
static uint32_t led_swing_mode = ~0u;
static uint8_t led_btn[14];

/* Knob focus view: which knob was turned last and when, so it returns to the
 * idle screen on a timeout. The FX mode is persisted; the page is not. */
static uint32_t focus_kind;
static uint32_t focus_t0;

/* Tempo knob acceleration. A slow turn moves in tenths of a BPM, while a
 * faster turn moves in whole BPM; the rate comes from the click count of the
 * event and the time since the previous tempo event. */
static uint32_t tempo_knob_ms;
static uint32_t tempo_knob_have_ms;
static int32_t tempo_knob_dir;

static kr1_view_t ui_view;

static void mark_dirty(void)
{
    dirty = 1u;
    t_dirty = H->ms();
}

static uint32_t cur_group(void)
{
    return KR1_RHYTHM_GROUP(set.rhythm);
}

static uint32_t cur_variation(void)
{
    return KR1_RHYTHM_VARIATION(set.rhythm);
}

static uint32_t highest_group(uint16_t mask)
{
    uint32_t g = 0u;
    while (mask >> (g + 1u))
        g++;
    return g;
}

static uint32_t variation_index(uint32_t variation)
{
    if (variation == KRYPTON_VARIATION_C)
        return 2u;
    if (variation == KRYPTON_VARIATION_B)
        return 1u;
    return 0u;
}

/* The library's A/B/C priority chain: C beats B beats A. */
static uint32_t resolve_variation(uint32_t mask)
{
    if (mask & KRYPTON_VARIATION_C)
        return KRYPTON_VARIATION_C;
    if (mask & KRYPTON_VARIATION_B)
        return KRYPTON_VARIATION_B;
    if (mask & KRYPTON_VARIATION_A)
        return KRYPTON_VARIATION_A;
    return KRYPTON_VARIATION_NONE;
}

static void request_snapshot(void)
{
    snapshot_want = snapshot_want + 1u;
}

static void set_selection(uint32_t group, uint32_t variation)
{
    if (group == KR1_GROUP_NONE) {
        set.rhythm = KR1_RHYTHM_NONE(variation);
        return;
    }
    if (group > 15u)
        group = 15u;
    set.rhythm = (uint16_t)((group << 4) | (variation & 0x0Fu));
}

static void post_select_mask(uint32_t variation)
{
    kr1_request_post(KR1_REQ_SELECT, group_latch, (int32_t)variation);
    request_snapshot();
}

static void post_select(void)
{
    post_select_mask(cur_variation());
}

static void focus_show(uint32_t kind)
{
    focus_kind = kind;
    focus_t0 = H->ms();
    mark_dirty();
}

/* Rate-sensitive tempo step in tenths of a BPM for one detent. A deliberate
 * turn is slower than about ten detents per second; spinning the knob reaches
 * several tens per second. Reversing always uses the fine step, so an
 * overshoot can be corrected precisely. */
static uint32_t tempo_step_tenths(int32_t arg)
{
    uint32_t now = H->ms();
    uint32_t clicks = arg < 0 ? (uint32_t)-arg : (uint32_t)arg;
    uint32_t dt, speed, step;
    int32_t dir = arg < 0 ? -1 : 1;

    if (!tempo_knob_have_ms || now - tempo_knob_ms > 500u)
        dt = 500u;                     /* first event or a long pause */
    else
        dt = now - tempo_knob_ms;
    if (dt == 0u)
        dt = 1u;
    speed = clicks * 1000u / dt;       /* detents per second */
    if (speed < 10u)
        step = 1u;                     /* 0.1 BPM per detent */
    else if (speed < 30u)
        step = 5u;                     /* 0.5 BPM per detent */
    else if (speed < 50u)
        step = 10u;                    /* 1 BPM per detent */
    else if (speed < 70u)
        step = 20u;                    /* 2 BPM per detent */
    else
        step = 50u;                    /* 5 BPM per detent */
    if (tempo_knob_have_ms && dir != tempo_knob_dir)
        step = 1u;                     /* correct an overshoot precisely */
    tempo_knob_ms = now;
    tempo_knob_have_ms = 1u;
    tempo_knob_dir = dir;
    return step;
}

/* The knob a group page's KNOB1..3 drives: groups 1-3 on page 1, 4-6 on
 * page 2, zero-based. */
static uint32_t page_group_base(void)
{
    return page == 2u ? 3u : 0u;
}

static void post_group_value(uint32_t group)
{
    uint32_t pct = set.fx_mode == 1u ? set.group_pan_pct[group]
                                    : set.group_vol_pct[group];
    kr1_request_post(set.fx_mode == 1u ? KR1_REQ_GROUP_PAN
                                      : KR1_REQ_GROUP_VOLUME,
                     (int32_t)group, (int32_t)pct);
}

static uint32_t preset_index_from_rhythm(void)
{
    if (KR1_RHYTHM_IS_NONE(set.rhythm))
        return 0u;
    return cur_group() * 3u + variation_index(cur_variation());
}

static void update_key_leds(uint32_t force)
{
    uint16_t mask = group_latch;
    uint32_t g;

    /* Light exactly the latched selection; with no button latched no rhythm
     * key is lit. */
    if (!force && mask == led_mask)
        return;
    for (g = 0u; g < 16u; g++)
        H->led(HB_LED_KEY(GROUP_TO_KEY[g]),
               (mask >> g) & 1u ? 1u : 0u);
    led_mask = mask;
}

/* A/B/C and swing show their state on the black keys' LEDs, on or off the
 * transport: they are settings, not performance lamps. The host drops LED
 * writes while its module picker is open, so a full redraw forces them out
 * again rather than trusting the cache. */
static void update_control_leds(uint32_t force)
{
    uint32_t var = abc_latch;
    uint32_t mode = set.swing_mode == KRYPTON_SWING_ALL_RHYTHMS ? 1u : 0u;
    uint32_t i;

    if (force || var != led_variation) {
        for (i = 0u; i < 3u; i++)
            H->led(HB_LED_KEY(ABC_KEY[i]),
                   (var & ABC_VARIATION[i]) ? 1u : 0u);
        led_variation = var;
    }
    if (force || mode != led_swing_mode) {
        H->led(HB_LED_KEY(SWING_KEY_ONLY), mode == 0u ? 1u : 0u);
        H->led(HB_LED_KEY(SWING_KEY_ALL), mode == 1u ? 1u : 0u);
        led_swing_mode = mode;
    }
}

/* The fm1-dock light convention, as the sibling modules use it: a button
 * that does something in the current view glows dimly (2), the open view's
 * own button and a running transport are lit (1), and the rest are off (0).
 * SEL and HOME are driven here too. The host's picker saves and restores the
 * SEL LED around its own use; it does not drive HOME. */
static void update_button_leds(uint32_t force)
{
    uint8_t want[KR1_BTN_COUNT];
    uint32_t saved_ok = !run_want && !snapshot.running;
    uint32_t i;

    for (i = 0u; i < KR1_BTN_COUNT; i++)
        want[i] = 0u;

    if (menu_active) {
        want[HB_BTN_GLO] = 1u;                  /* the menu's own button */
        want[HB_BTN_HOME] = 2u;                 /* also closes the menu */
        want[HB_BTN_SEL] = 2u;                  /* changes the value */
        want[HB_BTN_PLAY] = 2u;                 /* still works from the menu */
    } else {
        want[HB_BTN_GLO] = 2u;
        want[HB_BTN_SEL] = page != 0u ? 1u : 2u; /* a mixer page is open */
        want[HB_BTN_HOME] = 2u;
        want[HB_BTN_FX] = page != 0u ? 2u : 0u;  /* VOLUME/PAN on a mixer page */
        want[HB_BTN_SAVE] = saved_ok ? 2u : 0u;  /* ignored while playing */
        want[HB_BTN_SEQ] = 2u;                  /* intro/fill */
        want[HB_BTN_PLAY] = run_want ? 1u : 2u;
    }
    if (ext_armed && midi_on && midi_sync && !run_want) {
        uint32_t on = ((H->ms() / KR1_ARM_BLINK_MS) & 1u) ? 0u : 1u;
        want[HB_BTN_PLAY] = on;
        if (ext_armed == KR1_ARM_SEQ)
            want[HB_BTN_SEQ] = on;             /* the intro is what a start plays */
    }
    if (run_want)
        want[HB_BTN_PLAY] = 1u;                 /* the transport still runs */

    for (i = 0u; i < KR1_BTN_COUNT; i++) {
        if (force || want[i] != led_btn[i]) {
            H->led(i, want[i]);
            led_btn[i] = want[i];
        }
    }
}

static void apply_request(const kr1_request_t *r)
{
    if (!ctx)
        return;
    switch (r->kind) {
    case KR1_REQ_START:
        krypton_start(ctx);
        break;
    case KR1_REQ_STOP:
        krypton_stop(ctx);
        break;
    case KR1_REQ_RHYTHM:
        krypton_select_rhythm(ctx, (uint32_t)r->a);
        break;
    case KR1_REQ_TEMPO:
        if (!(midi_on && midi_sync))            /* the external clock owns it */
            krypton_set_tempo(ctx, (uint16_t)r->a, (uint16_t)r->b);
        break;
    case KR1_REQ_SWING:
        krypton_set_swing(ctx, r->a);
        break;
    case KR1_REQ_SWING_MODE:
        if (r->a == KRYPTON_SWING_ONLY ||
            r->a == KRYPTON_SWING_ALL_RHYTHMS)
            krypton_set_swing_mode(ctx, (krypton_swing_mode)r->a);
        break;
    case KR1_REQ_MASTER:
        krypton_set_master_volume(ctx, kr1_master_q16((uint32_t)r->a));
        break;
    case KR1_REQ_GROUP_VOLUME:
        if (r->a >= 0 && r->a < KRYPTON_VOLUME_GROUP_COUNT)
            krypton_set_group_volume(ctx, (krypton_volume_group)r->a,
                                     kr1_group_volume_q16((uint32_t)r->b));
        break;
    case KR1_REQ_GROUP_PAN:
        if (r->a >= 0 && r->a < KRYPTON_VOLUME_GROUP_COUNT)
            krypton_set_group_pan(ctx, (krypton_volume_group)r->a,
                                  kr1_group_pan_q16((uint32_t)r->b));
        break;
    case KR1_REQ_INTRO_FILL:
        krypton_intro_fill(ctx);
        break;
    case KR1_REQ_SELECT:
        krypton_select_rhythms(ctx, (uint32_t)r->a,
                               (krypton_variation)r->b);
        break;
    case KR1_REQ_MIDI: {
        uint32_t v = (uint32_t)r->a;
        midi_on = (uint8_t)(v & 1u);
        midi_sync = (uint8_t)((v >> 1) & 1u);
        midi_ch = (uint8_t)((v >> 8) & 0x1Fu);
        if (!midi_ch)
            midi_ch = 10u;
        if (midi_on && midi_sync)
            krypton_set_tempo(ctx, 0u, 0u);
        else
            krypton_set_tempo(ctx, (uint16_t)((uint32_t)r->b & 0xFFFFu),
                              (uint16_t)((uint32_t)r->b >> 16));
        if (!(midi_on && midi_sync))
            ext_armed = KR1_ARM_NONE;   /* leaving external sync: drop any arm */
        break;
    }
    default:
        break;
    }
}

static void publish_if_needed(void)
{
    struct krypton_pattern_view view;
    uint32_t running;
    uint32_t want;

    if (!ctx)
        return;
    running = (uint32_t)krypton_running(ctx);
    want = snapshot_want;
    /* While stopped, do not poll the pattern view: the UI has nothing to
     * animate. Poll on the running -> stopped edge and once for each
     * selection change so the intro/fill lamps and playhead stay current. */
    if (running || was_running || want != snapshot_seen) {
        snapshot_seen = want;
        if (krypton_get_pattern_view(ctx, &view))
            kr1_snapshot_publish(&view);
    }
    was_running = running;
}

static void render(int32_t *out, uint32_t n)
{
    kr1_request_t r;

    while (kr1_request_take(&r))
        apply_request(&r);
    if (!ctx) {
        midi_transport = 0u;
        midi_clocks = 0u;
#ifdef KR1_MIDI_IN
        midi_q_tail = midi_q_head;
#endif
        return;
    }
    if (midi_transport == 1u) {                 /* the followed clock's start */
        /* A start plays only a stopped, armed transport. Unarmed it plays
         * nothing, and a start received while the transport runs is inert:
         * the playhead keeps its step instead of restarting. */
        if (ext_armed == KR1_ARM_SEQ && !krypton_running(ctx)) {
            krypton_intro_fill(ctx);           /* a stopped press starts the intro */
            run_want = 1u;
        } else if (ext_armed == KR1_ARM_PLAY && !krypton_running(ctx)) {
            krypton_start(ctx);
            run_want = 1u;
        }
        /* Not armed, or already running: the clock's start does nothing. */
    } else if (midi_transport == 2u) {
        /* A stop only acts on a running transport: it stops it and drops
         * the arm. While stopped the message is inert and a waiting arm
         * survives it, so a stray stop does not cancel the wait. */
        if (krypton_running(ctx)) {
            krypton_stop(ctx);
            run_want = 0u;
            ext_armed = KR1_ARM_NONE;           /* a stop drops the arm */
        }
    }
    midi_transport = 0u;
    if (krypton_running(ctx)) {
        while (midi_clocks) {                   /* followed clock, between process() calls */
            midi_clocks--;
            krypton_clock_tick(ctx);
        }
    } else {
        midi_clocks = 0u;                       /* a clock sent while stopped is not queued */
    }
#ifdef KR1_MIDI_IN
    while (midi_q_tail != midi_q_head) {        /* notes queued by the main loop */
        uint32_t t = midi_q_tail;
        uint8_t ins = midi_q[t % KR1_MIDI_Q];
        __asm__ volatile("" ::: "memory");
        midi_q_tail = t + 1u;
        krypton_trigger(ctx, (krypton_instr)ins, 127u);
    }
#endif
    while (n > 0u) {
        uint32_t frames = n > KR1_BLOCK ? KR1_BLOCK : n;
        uint32_t i;

        krypton_process(ctx, scratch, frames);
        for (i = 0; i < 2u * frames; i++)
            out[i] += (int32_t)scratch[i];
        out += 2u * frames;
        n -= frames;
    }
    publish_if_needed();
}

/* MIDI in. The host gives clock and transport here from the audio interrupt
 * (HB_F_MIDI_RT) and notes/controllers from the main loop. Note triggering is
 * gated by KR1_MIDI_IN: see the comment on the queue above. */
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
#ifdef KR1_MIDI_IN
    int32_t ins;
#endif

    if (!midi_on)
        return;
    if (st >= 0xF8u) {                          /* realtime: clock and transport */
        if (!midi_sync)
            return;
        if (st == 0xF8u) {
            if (midi_clocks < 256u)
                midi_clocks++;
        } else if (st == 0xFAu || st == 0xFBu) {
            midi_transport = 1u;
        } else if (st == 0xFCu) {
            midi_transport = 2u;
        }
        return;
    }
#ifdef KR1_MIDI_IN
    if ((st & 0xF0u) != 0x90u || d2 == 0u)      /* velocity 0 is a note off */
        return;
    if ((st & 0x0Fu) != (uint32_t)(midi_ch - 1u))
        return;
    ins = instr_for_note(d1);
    if (ins < 0)
        return;
    {
        uint32_t h = midi_q_head;
        if (h - midi_q_tail < KR1_MIDI_Q) {
            midi_q[h % KR1_MIDI_Q] = (uint8_t)ins;
            __asm__ volatile("" ::: "memory");
            midi_q_head = h + 1u;
        }
    }
#else
    (void)d1;
    (void)d2;
#endif
}

static void save_explicit(void)
{
    kr1_settings_save(H, &set);
    saved = set;
    dirty = 0u;
    save_notice_on = 1u;
    save_notice_t0 = H->ms();
}

/* The automatic save keeps the mixer and the other session settings current
 * but leaves the selected rhythm, tempo and swing at their last SAVEd values. */
static void save_automatic(void)
{
    kr1_settings_t rec = set;

    rec.rhythm = saved.rhythm;
    rec.tempo_bpm = saved.tempo_bpm;
    rec.tempo_frac_q16 = saved.tempo_frac_q16;
    rec.swing_pct = saved.swing_pct;
    rec.swing_mode = saved.swing_mode;
    if (memcmp(&rec, &saved, sizeof rec) != 0) {
        kr1_settings_save(H, &rec);
        saved = rec;
    }
}

static void apply_all_settings(void)
{
    uint32_t g;

    if (KR1_RHYTHM_IS_NONE(set.rhythm))
        krypton_select_rhythms(ctx, 0u,
                               (krypton_variation)cur_variation());
    else
        krypton_select_rhythm(ctx, set.rhythm);
    if (midi_on && midi_sync)
        krypton_set_tempo(ctx, 0u, 0u);         /* external clock: the ticks drive */
    else
        krypton_set_tempo(ctx, set.tempo_bpm, set.tempo_frac_q16);
    krypton_set_swing(ctx, kr1_swing_q16(set.swing_pct));
    krypton_set_swing_mode(ctx, set.swing_mode == KRYPTON_SWING_ALL_RHYTHMS
                                     ? KRYPTON_SWING_ALL_RHYTHMS
                                     : KRYPTON_SWING_ONLY);
    krypton_set_master_volume(ctx, kr1_master_q16(set.master_pct));
    for (g = 0; g < KRYPTON_VOLUME_GROUP_COUNT; g++) {
        krypton_set_group_volume(ctx, (krypton_volume_group)g,
                                 kr1_group_volume_q16(set.group_vol_pct[g]));
        krypton_set_group_pan(ctx, (krypton_volume_group)g,
                              kr1_group_pan_q16(set.group_pan_pct[g]));
    }
}

static int init(const hb_host_t *h)
{
    uint32_t group, variation;

    H = h;
    if (ctx) {
        krypton_stop(ctx);
        krypton_destroy_context(ctx);
        ctx = 0;
    }
    /* The host has cleared .bss, so the library's once-only sine table is
     * gone too: start the arena from zero for this session. */
    kr1_arena_reset();
    kr1_request_reset();
    (void)kr1_settings_load(H, &set);
    /* The mixer page is a session view, not something to restore: a module
     * start always shows the rhythm keys. */
    page = 0u;
    saved = set;
    midi_on = set.midi_on ? 1u : 0u;
    midi_sync = (midi_on && set.midi_sync) ? 1u : 0u;
    midi_ch = set.midi_ch ? set.midi_ch : 10u;
    midi_transport = 0u;
    midi_clocks = 0u;
#ifdef KR1_MIDI_IN
    midi_q_head = midi_q_tail = 0u;
#endif
    menu_active = 0u;
    menu_sel = 0u;

    ctx = krypton_create_context(KR1_SAMPLE_RATE);
    if (!ctx) {
        H->log("kr1: no context (arena full?)");
        return 1;
    }

    apply_all_settings();
    krypton_stop(ctx);
    group = cur_group();
    variation = cur_variation();
    /* Seed the snapshot once, stopped: render() cannot run before init()
     * returns, so reading the engine here is safe. This fills the intro/fill
     * availability and the lamp bits the cleared snapshot would leave dark. */
    kr1_snapshot_clear(KR1_RHYTHM_IS_NONE(set.rhythm) ? KR1_GROUP_NONE : group,
                       variation);
    {
        struct krypton_pattern_view view;
        if (krypton_get_pattern_view(ctx, &view))
            kr1_snapshot_publish(&view);
        (void)kr1_snapshot_take(&snapshot);
    }

    was_running = 0u;
    run_want = 0u;
    ext_armed = KR1_ARM_NONE;
    dirty = 0u;
    save_want = 0u;
    save_notice_on = 0u;
    save_notice_t0 = 0u;
    snapshot_want = 0u;
    snapshot_seen = 0u;
    t_dirty = H->ms();
    key_mask = 0u;
    group_latch = KR1_RHYTHM_IS_NONE(set.rhythm)
                      ? 0u : (uint16_t)(1u << group);
    group_prelatched = 0u;
    group_long_fired = 0u;
    group_chord = 0u;
    {
        uint32_t g;
        for (g = 0u; g < 16u; g++)
            group_down_ms[g] = 0u;
    }
    abc_down = 0u;
    abc_latch = variation;
    abc_prelatched = 0u;
    abc_long_fired = 0u;
    abc_chord = 0u;
    abc_down_ms[0] = abc_down_ms[1] = abc_down_ms[2] = 0u;
    detail_active = 0u;
    detail_group = 0u;
    presets_active = 0u;
    presets_index = 0u;
    led_mask = 0u;
    led_variation = ~0u;
    led_swing_mode = ~0u;
    {
        uint32_t b;
        for (b = 0u; b < KR1_BTN_COUNT; b++)
            led_btn[b] = 0xFFu;
    }
    focus_kind = KR1_FOCUS_NONE;
    focus_t0 = 0u;
    tempo_knob_ms = 0u;
    tempo_knob_have_ms = 0u;
    tempo_knob_dir = 0;
    ui_view.page = 0u;
    ui_view.detail_active = 0u;
    ui_view.detail_group = 0u;
    ui_view.presets_active = 0u;
    ui_view.presets_index = 0u;
    ui_view.focus_kind = KR1_FOCUS_NONE;
    {
        uint32_t g;
        for (g = 0u; g < 16u; g++)
            H->led(HB_LED_KEY(GROUP_TO_KEY[g]), 0u);
    }
    update_key_leds(0u);
    update_control_leds(0u);
    update_button_leds(1u);
    kr1_display_reset(H);

    H->log_u32("kr1: arena used ", (uint32_t)kr1_arena_used());
    H->log_u32("kr1: rhythm ", (uint32_t)set.rhythm);
    H->log_u32("kr1: tempo ", (uint32_t)set.tempo_bpm);
    H->log("kr1: ready, dry build (no reverb)");
    return 0;
}

static void release(void)
{
    if (ctx) {
        krypton_stop(ctx);
        krypton_destroy_context(ctx);
        ctx = 0;
    }
    if (save_want) {
        save_want = 0u;
        save_explicit();
    } else if (dirty) {
        dirty = 0u;
        save_automatic();
    }
    {
        uint32_t g;
        for (g = 0u; g < KR1_BTN_COUNT; g++) {
            H->led(g, 0u);
            led_btn[g] = 0xFFu;
        }
        for (g = 0u; g < 16u; g++)
            H->led(HB_LED_KEY(GROUP_TO_KEY[g]), 0u);
        for (g = 0u; g < 3u; g++)
            H->led(HB_LED_KEY(ABC_KEY[g]), 0u);
    }
    H->led(HB_LED_KEY(SWING_KEY_ONLY), 0u);
    H->led(HB_LED_KEY(SWING_KEY_ALL), 0u);
    led_mask = 0u;
    led_variation = ~0u;
    led_swing_mode = ~0u;
    was_running = 0u;
    run_want = 0u;
    ext_armed = KR1_ARM_NONE;
}

static int32_t abc_key_index(uint32_t id)
{
    uint32_t i;
    for (i = 0u; i < 3u; i++)
        if (id == ABC_KEY[i])
            return (int32_t)i;
    return -1;
}

static void abc_press(uint32_t i)
{
    uint32_t bit = 1u << i;

    /* A fresh gesture on an unlatched bank replaces the selected banks;
     * pressing an already latched bank keeps the others while it is held, so
     * a long press can release just that one. A bank added while another is
     * held is a chord. */
    if (abc_down == 0u) {
        abc_chord = 0u;
        if (!(abc_latch & bit))
            abc_latch = 0u;
    } else {
        abc_chord = 1u;
    }
    if (abc_latch & bit)
        abc_prelatched |= bit;
    else
        abc_prelatched &= ~bit;
    abc_down |= bit;
    abc_latch |= bit;
    abc_down_ms[i] = H->ms();
    /* There is no short/long distinction for a bank that was not latched, so
     * assert the selection on key-down instead of waiting for the release. */
    set_selection(group_latch ? highest_group(group_latch) : KR1_GROUP_NONE,
                  resolve_variation(abc_latch));
    post_select_mask(abc_latch);
    mark_dirty();
}

static void abc_up(uint32_t i)
{
    uint32_t bit = 1u << i;
    uint32_t held;

    if (!(abc_down & bit))
        return;
    abc_down &= ~bit;
    held = H->ms() - abc_down_ms[i];
    /* A short release keeps every bank of the gesture, so the result does not
     * depend on the release order. A lone short press on an unlatched bank
     * selects it; a short press on one bank of a multi-bank selection isolates
     * it. A lone long press releases a bank that was already latched when it
     * went down (poll_long_press); a long press during a chord does not
     * unselect, so holding several keys at once never clears the selection. */
    if (abc_long_fired & bit) {
        abc_long_fired &= ~bit;
    } else if (held >= KR1_KEY_HOLD_MS && !abc_chord) {
        if (abc_prelatched & bit)
            abc_latch &= ~bit;
    } else if (!abc_chord) {
        abc_latch = bit;
    }
    abc_prelatched &= ~bit;
    set_selection(group_latch ? highest_group(group_latch) : KR1_GROUP_NONE,
                  resolve_variation(abc_latch));
    post_select_mask(abc_latch);
    mark_dirty();
}

static void set_swing_mode(uint32_t mode)
{
    if (mode != KRYPTON_SWING_ONLY && mode != KRYPTON_SWING_ALL_RHYTHMS)
        return;
    if (set.swing_mode == mode)
        return;
    set.swing_mode = (uint8_t)mode;
    kr1_request_post(KR1_REQ_SWING_MODE, (int32_t)mode, 0);
    mark_dirty();
}

/* Push the MIDI settings to the audio side, with the tempo to restore when the
 * external clock is not in use. */
static void post_midi_config(void)
{
    kr1_request_post(KR1_REQ_MIDI,
                     (int32_t)((set.midi_on ? 1u : 0u) |
                               (set.midi_sync ? 2u : 0u) |
                               ((uint32_t)set.midi_ch << 8)),
                     (int32_t)((uint32_t)set.tempo_bpm |
                               ((uint32_t)set.tempo_frac_q16 << 16)));
    mark_dirty();
}

/* Change the highlighted GLOBAL menu value: SELECT turns it, SEL steps it. */
static void menu_edit(int32_t dir)
{
    (void)dir;

    if (menu_sel == 0u) {
        set.midi_on = set.midi_on ? 0u : 1u;
    } else if (menu_sel == 1u) {
        set.midi_sync = set.midi_sync ? 0u : 1u;
    }
#ifdef KR1_MIDI_IN
    else {
        int32_t c = (int32_t)set.midi_ch + (dir < 0 ? -1 : 1);
        if (c < 1)
            c = 1;
        else if (c > 16)
            c = 16;
        set.midi_ch = (uint8_t)c;
    }
#endif
    post_midi_config();
}

/* PLAY: start/stop the sequencer locally, or under external MIDI sync arm a
 * start that plays the main pattern (see ext_armed). Pressing PLAY again while
 * armed cancels; while running it stops locally. */
static void play_pressed(void)
{
    if (midi_on && midi_sync) {
        if (run_want) {
            ext_armed = KR1_ARM_NONE;
            run_want = 0u;
            kr1_request_post(KR1_REQ_STOP, 0, 0);
        } else {
            ext_armed = (ext_armed == KR1_ARM_PLAY)
                            ? KR1_ARM_NONE : KR1_ARM_PLAY;
        }
    } else {
        run_want = !run_want;
        kr1_request_post(run_want ? KR1_REQ_START : KR1_REQ_STOP, 0, 0);
    }
}

static void key_down(uint32_t id)
{
    int32_t g, a;

    presets_active = 0u;
    focus_kind = KR1_FOCUS_NONE;
    a = abc_key_index(id);
    if (a >= 0) {
        abc_press((uint32_t)a);
        return;
    }
    if (id == SWING_KEY_ONLY || id == SWING_KEY_ALL) {
        set_swing_mode(id == SWING_KEY_ALL ? KRYPTON_SWING_ALL_RHYTHMS
                                           : KRYPTON_SWING_ONLY);
        return;
    }
    if (id >= 27u)
        return;
    g = KEY_TO_GROUP[id];
    if (g < 0)
        return;                             /* the other black keys are inert */
    {
        uint16_t bit = (uint16_t)(1u << (uint32_t)g);

        /* A fresh gesture on an unlatched key replaces the selection; pressing
         * a key that is already latched keeps the rest while it is held so a
         * long press can release just that one. A key added while another is
         * held makes the gesture a chord. */
        if (key_mask == 0u) {
            group_chord = 0u;
            if (!(group_latch & bit))
                group_latch = 0u;
        } else {
            group_chord = 1u;
        }
        if (group_latch & bit)
            group_prelatched |= bit;
        else
            group_prelatched &= (uint16_t)~bit;
        key_mask |= bit;
        group_latch |= bit;
        group_down_ms[g] = H->ms();
    }
    set_selection(highest_group(group_latch), cur_variation());
    post_select();
    detail_active = 1u;
    detail_group = (uint32_t)g;
    detail_t0 = H->ms();
    mark_dirty();
}

static void key_up(uint32_t id)
{
    int32_t g, a;
    uint16_t bit;

    a = abc_key_index(id);
    if (a >= 0) {
        abc_up((uint32_t)a);
        return;
    }
    if (id == SWING_KEY_ONLY || id == SWING_KEY_ALL)
        return;
    if (id >= 27u)
        return;
    g = KEY_TO_GROUP[id];
    if (g < 0)
        return;
    bit = (uint16_t)(1u << (uint32_t)g);
    if (!(key_mask & bit))
        return;
    key_mask &= (uint16_t)~bit;
    /* A short release keeps the key latched, so a chord stays selected after
     * the fingers are gone. A lone short press on an unlatched key selects it;
     * a short press on one key of a multi-key selection isolates it. A lone
     * long press releases a key that was already latched when it went down
     * (poll_long_press); the other latched keys stay selected. A long press
     * during a chord does not unselect, so holding several keys at once never
     * clears the selection. */
    if (group_long_fired & bit) {
        group_long_fired &= (uint16_t)~bit;
    } else if (H->ms() - group_down_ms[g] >= KR1_KEY_HOLD_MS && !group_chord) {
        if (group_prelatched & bit)
            group_latch &= (uint16_t)~bit;
    } else if (!group_chord) {
        group_latch = bit;
    }
    group_prelatched &= (uint16_t)~bit;
    set_selection(group_latch ? highest_group(group_latch) : KR1_GROUP_NONE,
                  cur_variation());
    if (group_latch == 0u)
        detail_active = 0u;
    post_select();
    if (key_mask)
        detail_group = highest_group(key_mask);
    detail_t0 = H->ms();
    mark_dirty();
}

/* Apply a long press as soon as the threshold passes, from the main loop, so
 * the selection changes while the key is still held instead of on release.
 * Only a key that was already latched when it went down is unselected: a long
 * press on an unlatched key keeps it, acting like a short press. A gesture
 * that pressed several keys together never unselects. */
static void poll_long_press(uint32_t now)
{
    uint16_t groups_changed = 0u;
    uint32_t abc_changed = 0u;
    uint32_t i;

    for (i = 0u; i < 16u; i++) {
        uint16_t bit = (uint16_t)(1u << i);
        if (!(key_mask & bit) || (group_long_fired & bit))
            continue;
        if (now - group_down_ms[i] < KR1_KEY_HOLD_MS || group_chord)
            continue;
        group_long_fired |= bit;
        if (group_prelatched & bit) {
            group_latch &= (uint16_t)~bit;
            groups_changed = 1u;
        }
    }
    if (groups_changed) {
        set_selection(group_latch ? highest_group(group_latch)
                                  : KR1_GROUP_NONE,
                      cur_variation());
        if (group_latch == 0u)
            detail_active = 0u;
        post_select();
        if (key_mask)
            detail_group = highest_group(key_mask);
        detail_t0 = now;
        mark_dirty();
    }

    for (i = 0u; i < 3u; i++) {
        uint32_t bit = 1u << i;
        if (!(abc_down & bit) || (abc_long_fired & bit))
            continue;
        if (now - abc_down_ms[i] < KR1_KEY_HOLD_MS || abc_chord)
            continue;
        abc_long_fired |= bit;
        if (abc_prelatched & bit) {
            abc_latch &= ~bit;
            abc_changed = 1u;
        }
    }
    if (abc_changed) {
        set_selection(group_latch ? highest_group(group_latch)
                                  : KR1_GROUP_NONE,
                      resolve_variation(abc_latch));
        post_select_mask(abc_latch);
        mark_dirty();
    }
}

static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    uint32_t kind = HB_EV_KIND(ev);
    int32_t v;

    /* GLOBAL menu: GLO or HOME closes it, PRESETS moves, SELECT or SEL edits.
     * PLAY still works from every screen (start/stop, or arm under external
     * sync), so it works here too without closing the menu. */
    if (menu_active) {
        if (kind == HB_EV_BTN_DOWN) {
            if (id == HB_BTN_GLO || id == HB_BTN_HOME)
                menu_active = 0u;
            else if (id == HB_BTN_PLAY)
                play_pressed();         /* arms under external sync too */
            else if (id == HB_BTN_SEL) {
                menu_edit(0);
            }
        } else if (kind == HB_EV_ENC) {
            if (id == HB_ENC_PRESETS) {
                int32_t s = (int32_t)menu_sel;
#ifdef KR1_MIDI_IN
                const int32_t last = 2;
#else
                const int32_t last = 1;
#endif
                if (arg > 0)
                    s++;
                else if (arg < 0)
                    s--;
                if (s < 0)
                    s = 0;
                else if (s > last)
                    s = last;
                if ((uint32_t)s != menu_sel)
                    menu_sel = (uint32_t)s;
            } else if (id == HB_ENC_SELECT && arg != 0) {
                menu_edit(arg);
            }
        }
        if (kind == HB_EV_BTN_DOWN)
            update_button_leds(0u);
        return;
    }

    switch (kind) {
    case HB_EV_BTN_DOWN:
        detail_active = 0u;
        presets_active = 0u;
        focus_kind = KR1_FOCUS_NONE;
        if (id == HB_BTN_HOME) {
            /* HOME is ours on a short press; a 1.5 s hold alone is the host's
             * module picker. Return to the rhythm-key page from any view. */
            page = 0u;
            mark_dirty();
        } else if (id == HB_BTN_PLAY) {
            play_pressed();
        } else if (id == HB_BTN_SEQ) {
            /* A stopped intro/fill press starts the transport, so the next
             * PLAY press must stop it instead of restarting from step 1. Under
             * external sync a stopped SEQ arms the intro and waits for the
             * clock's start; a press while the transport runs is the regular
             * fill and leaves the transport and the arm alone. */
            if (midi_on && midi_sync && !run_want && !snapshot.running) {
                ext_armed = (ext_armed == KR1_ARM_SEQ)
                                ? KR1_ARM_NONE : KR1_ARM_SEQ;
                request_snapshot();
            } else {
                if (!run_want)
                    run_want = 1u;
                kr1_request_post(KR1_REQ_INTRO_FILL, 0, 0);
                request_snapshot();
            }
        } else if (id == HB_BTN_SEL) {
            page = (page + 1u) % 3u;
            mark_dirty();
        } else if (id == HB_BTN_FX) {
            /* Only the volume pages have a parameter mode: the main page's
             * knobs are swing, master, a spare and tempo. */
            if (page != 0u) {
                set.fx_mode = (uint8_t)((set.fx_mode + 1u) % 2u);
                mark_dirty();
            }
        } else if (id == HB_BTN_GLO) {
            menu_active = 1u;
            menu_sel = 0u;
        } else if (id == HB_BTN_SAVE) {
            /* A flash write would stall audio, so a SAVE press only counts
             * while the transport is stopped. */
            if (!run_want && !snapshot.running)
                save_want = 1u;
        }
        break;
    case HB_EV_KEY_DOWN:
        key_down(id);
        break;
    case HB_EV_KEY_UP:
        key_up(id);
        break;
    case HB_EV_ENC:
        if (id == HB_ENC_PRESETS) {
            int32_t idx = presets_active
                              ? (int32_t)presets_index
                              : (int32_t)preset_index_from_rhythm();
            uint32_t g, var;

            idx += arg;
            while (idx < 0)
                idx += 48;
            idx %= 48;
            presets_index = (uint32_t)idx;
            presets_active = 1u;
            presets_t0 = H->ms();
            detail_active = 0u;
            focus_kind = KR1_FOCUS_NONE;
            key_mask = 0u;
            g = (uint32_t)idx / 3u;
            var = 1u << ((uint32_t)idx % 3u);   /* A=1, B=2, C=4 */
            group_latch = (uint16_t)(1u << g);
            group_prelatched = 0u;
            group_long_fired = 0u;
            abc_latch = var;
            abc_prelatched = 0u;
            abc_long_fired = 0u;
            abc_chord = 0u;
            set_selection(g, var);
            kr1_request_post(KR1_REQ_RHYTHM, (int32_t)set.rhythm, 0);
            request_snapshot();
            mark_dirty();
            break;
        }
        detail_active = 0u;
        presets_active = 0u;
        if (id == HB_ENC_KNOB4) {           /* tempo on every page */
            uint32_t step, old_tenths;
            int32_t tenths;

            if (set.midi_on && set.midi_sync)
                break;                      /* the external clock owns the tempo */
            step = tempo_step_tenths(arg);
            old_tenths = kr1_tempo_tenths(&set);
            tenths = (int32_t)old_tenths + (int32_t)step * arg;
            if (tenths < 380)
                tenths = 380;
            else if (tenths > 3800)
                tenths = 3800;
            if (step >= 10u) {
                /* A whole-BPM step should not carry the fraction left by a
                 * fine turn along: snap to an integer in the direction of
                 * the change. */
                if (arg > 0)
                    tenths = (tenths + 9) / 10 * 10;
                else
                    tenths = tenths / 10 * 10;
            }
            focus_show(KR1_FOCUS_TEMPO);
            if ((uint32_t)tenths != old_tenths) {
                kr1_tempo_set_tenths(&set, (uint32_t)tenths);
                kr1_request_post(KR1_REQ_TEMPO, set.tempo_bpm,
                                 set.tempo_frac_q16);
                mark_dirty();
            }
            break;
        }
        /* KNOB1..3: swing, master and the spare on the main page; the three
         * group controls of the current page on the volume pages. */
        if (id < HB_ENC_KNOB1 || id > HB_ENC_KNOB3)
            break;
        if (page == 0u) {
            if (id == HB_ENC_KNOB1) {       /* swing amount */
                if (set.midi_on && set.midi_sync)
                    break;                  /* external clock locks the 2:1 feel */
                v = (int32_t)set.swing_pct + 2 * arg;
                if (v < 0)
                    v = 0;
                else if (v > 100)
                    v = 100;
                focus_show(KR1_FOCUS_SWING);
                if ((uint8_t)v != set.swing_pct) {
                    set.swing_pct = (uint8_t)v;
                    kr1_request_post(KR1_REQ_SWING,
                                     kr1_swing_q16((uint32_t)v), 0);
                    mark_dirty();
                }
            } else if (id == HB_ENC_KNOB2) {   /* master volume */
                v = (int32_t)set.master_pct + 2 * arg;
                if (v < 0)
                    v = 0;
                else if (v > 100)
                    v = 100;
                focus_show(KR1_FOCUS_MASTER);
                if ((uint8_t)v != set.master_pct) {
                    set.master_pct = (uint8_t)v;
                    kr1_request_post(KR1_REQ_MASTER, v, 0);
                    mark_dirty();
                }
            }
            /* KNOB3 is spare on the main page. */
            break;
        }
        {
            uint32_t g = page_group_base() + (id - HB_ENC_KNOB1);
            uint8_t *val = set.fx_mode == 1u ? &set.group_pan_pct[g]
                                             : &set.group_vol_pct[g];
            v = (int32_t)*val + 2 * arg;
            if (v < 0)
                v = 0;
            else if (v > 100)
                v = 100;
            /* A mixer page shows the group values in place. Keep that view
             * instead of opening the knob focus view, so turning several
             * knobs at once updates each column instead of jumping between
             * focus screens. */
            if (focus_kind != KR1_FOCUS_NONE) {
                focus_kind = KR1_FOCUS_NONE;
                mark_dirty();
            }
            if ((uint8_t)v != *val) {
                *val = (uint8_t)v;
                post_group_value(g);
                mark_dirty();
            }
        }
        break;
    default:
        break;
    }
    if (kind == HB_EV_BTN_DOWN)
        update_button_leds(0u);
}

static void draw(uint32_t full)
{
    kr1_snapshot_t s;
    uint32_t now = H->ms();

    if (kr1_snapshot_take(&s))
        snapshot = s;

    poll_long_press(now);

    if (detail_active && key_mask == 0u &&
        now - detail_t0 > KR1_DETAIL_TAP_MS)
        detail_active = 0u;
    if (presets_active && now - presets_t0 > KR1_PRESETS_TIMEOUT_MS)
        presets_active = 0u;
    if (focus_kind != KR1_FOCUS_NONE && now - focus_t0 > KR1_FOCUS_TIMEOUT_MS)
        focus_kind = KR1_FOCUS_NONE;

    /* Save from the main loop only, and only while stopped: a flash erase
     * would stall audio if it ran during playback. An explicit SAVE writes
     * the whole record; the debounced save leaves rhythm, tempo and swing at
     * their last SAVEd values. */
    if ((save_want || dirty) && !run_want && !snapshot.running) {
        if (save_want) {
            save_want = 0u;
            save_explicit();
        } else if (now - t_dirty > 2000u) {
            dirty = 0u;
            save_automatic();
        }
    }
    if (save_notice_on &&
        now - save_notice_t0 > KR1_SAVE_NOTICE_MS)
        save_notice_on = 0u;

    update_key_leds(full);
    update_control_leds(full);
    update_button_leds(full);

    ui_view.page = page;
    ui_view.detail_active = detail_active;
    ui_view.detail_group = detail_group;
    ui_view.presets_active = presets_active;
    ui_view.presets_index = presets_index;
    ui_view.focus_kind = focus_kind;
    ui_view.variation_buttons = abc_latch;
    ui_view.menu_active = menu_active;
    ui_view.menu_sel = menu_sel;
    ui_view.save_notice = save_notice_on;
    kr1_display_draw(&set, &snapshot, &ui_view, full);
}

#ifdef KR1_TEST
/* Hook for the host-side tempo-acceleration tests. */
uint32_t kr1_test_tempo_tenths(void)
{
    return kr1_tempo_tenths(&set);
}
#endif

/* HB_F_DRAW_MIDI: MIDI reaches midi() while the host sends to the screen too: it only queues for
 * render(), draws nothing, loads and saves nothing. */
#ifndef HB_F_DRAW_MIDI
#define HB_F_DRAW_MIDI 0u                       /* (an older fm1-dock's header) */
#endif
HB_DESC = {HB_ABI, "KR-1", init, release, 0, 0, render, ui, draw, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_DRAW_MIDI, midi};
