/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Javier (Animatek)
 * Built on fm1-base's template (MPL-2.0, Charles Vestal).
 *
 * ATEK303 on the FM-1: the ATEK303 voice and the ATEK303 SEQ's acid pattern generator.
 *
 *   PLAY            the sequencer runs / stops (internal clock, or MIDI clock when it comes in)
 *   SEQ             GENERATE: a new pattern (a new seed). With LOCK on: mutate all three layers. Running:
 *                   at the next bar (16 steps; NEXT until then)
 *   ENV / LFO / ARP mutate TIME / NOTES (octaves) / SLIDES and ACCENTS, on the page of 16 steps on view
 *   EDIT            the step editor (a piano roll with UP, DOWN, GATE, ACC and SLIDE rows). EDIT goes round the
 *                   sequence's three: the editor -> the SEQ page -> the PATT page -> the editor.
 *                     SELECT moves the cursor over the whole pattern (the page on view follows it);
 *                     a key sets the step's note and moves on; K1 its note a semitone, K2 its octave (UP / DOWN),
 *                     K3 ACC / SLIDE (none, ACC, SLIDE, both), K4 its gate (REST, NOTE, TIE); OCT- held + K4 the
 *                     pattern's STEPS; ENV toggles its ACCENT, LFO its SLIDE; REC undoes; HOME leaves.
 *                     A note outside the scale turns the scale CHROMATIC (nothing is lost)
 *   ALGO            the WAVE (SAW, the extra layer's combinations, SQUARE), from any page
 *   HOME            the four sound pages in turn: VCF, VOICE, PATT, SEQ (again: the next one); from the
 *                   editor, the preset list or an effect page, straight to VCF
 *   REC             undo the last mutation or edit
 *   GLO             OPTIONS (colour, MIDI, fine tuning); any button but OCT- closes them (OCT- + HOME opens them too)
 *   OCT- + SEQ      LOCK: GENERATE mutates instead of making a new seed (SEQ lit while on)
 *   keys            stopped: play the voice (mono; legato slides; a hard press is an accent).
 *                   Running: transpose the pattern (the key is the new root, as on a 303)
 *   OCT- / OCT+     the octave
 *   SELECT          the page; K1..K4 its four knobs:
 *                     1 VOICE   CUTOFF, RESO, ENV MOD, DECAY
 *                     2 VOICE   ACCENT, TUNE, WAVE (SAW, the extra layer's combinations, SQUARE), GATE (the
 *                               sequencer's gate length)
 *                     3 PATTERN DENSITY, RANGE, ACCENTS, SLIDES (they regrow the pattern from its seed)
 *                     4 PATTERN STEPS, SCALE, TEMPO, ROOT
 *                     5 DELAY   TIME (synced: 1/16 .. 1/4.), FEEDBACK, TONE, MIX (ping-pong)
 *                     6 CHORUS  TYPE (CHORUS, FLANGER), RATE, DEPTH, MIX
 *                     7 DRIVE   TYPE (OFF, OVERDRIVE, RAT, FUZZ), DRIVE, TONE, LEVEL
 *                     (the pages' order; the sound goes drive -> chorus -> delay -> reverb)
 *                     8 REVERB  DECAY, DAMP, PRE-DELAY, MIX (Dattorro's plate)
 *   FX              jumps to the effect pages (again: the next one)
 *   SAVE            the SAVE screen: a PRESET is everything (pattern, voice, effects, tempo, scale, root).
 *                   It opens on the preset loaded (the list's cursor, or the first empty slot); PRESETS picks
 *                   the slot (of 32), SELECT a new random acid name; SAVE saves, and over a slot in use asks
 *                   OVERWRITE? (NO / YES, NO first; any encoder turns it); any other button cancels
 *   PRESETS         the encoder opens the PRESET LIST (the 32 slots) and moves through it; a saved preset
 *                   loads as the cursor reaches it (running: at the end of the pattern, as on a 303; NEXT
 *                   until then). A fresh FM-1 comes with 8 factory presets in slots 1..8.
 *                   In the list (SEL lit): SEL loads the one selected at once (running too); the white keys are
 *                   the presets of the cursor's half (1..16 or 17..32: the one loaded lit, the saved ones dim) and load
 *                   at once; ENV twice deletes the one selected, SAVE opens the SAVE screen on it, HOME closes it (it closes by itself after 6 s untouched)
 *   MIDI in         stopped: notes play the voice; running: notes transpose. Clock, start, stop and
 *                   continue drive the sequencer. CC 74 cutoff, 75 reso, 76 env mod, 77 decay,
 *                   78 accent, 79 tune, 80 wave (the numbers K1..K4 send on the VCF page)
 *   MIDI out (USB)  on OPTIONS' channel: the sequencer's notes, the clock, and with OPTIONS > KNOB CC OUT, K1..K4 on
 *                   the main page as CC 74..77 (the value of the parameter the knob moves there, 0..127, as it changes)
 *
 * Threads: the voice and the sequencer live in the audio interrupt. The main loop posts the keys,
 * the knobs and the buttons to a queue the render drains at the start of each block; MIDI in is
 * read there too. The screen reads the render's state as it is (a step drawn one frame late is
 * harmless). Part of fm1-base's unity build, after the platform: gfx.c and announce.c are in scope. */
#include "fastmath.h"
#include "atek_voice.h"
#include "acid_pattern.h"
#include "fx.h"

/* the Animatek palette, as on the VCV Rack modules (UZZ-VCV-RACK src/ui/CommonWidgets.hpp, AcidEditor.hpp):
 * the screens are slate, the values in the displays' blue, the selection in the logo's blue */
#undef C_BLACK
#define C_BLACK RGB(0x16, 0x18, 0x1C)          /* the panels' slate */
#define AK_AMBER RGB(0xFD, 0x9A, 0x00)          /* the Animatek amber: what waits (NEXT), OVERWRITE */
/* the colour (OPTIONS > COLOR): the Animatek palette of the UZZ modules for VCV Rack (UZZ-VCV-RACK src/ui/Palette.hpp,
 * 27/11), in its order. As on the modules (CommonWidgets.hpp tintBlue / displayBlue), each blue of the screens becomes
 * the colour at the same depth: the logo's blue is the colour, a darker blue a darker one, the displays' light blue
 * the colour a third of the way to white. The greys stay */
static const struct {
    const char *name;
    uint8_t r, g, b;
} PALETTE[] = {{"BLUE", 0x2C, 0x7F, 0xFF},   {"ORANGE", 0xFD, 0x9A, 0x00}, {"GREEN", 0x24, 0xB9, 0x79},
               {"PURPLE", 0xC0, 0x84, 0xFC}, {"CYAN", 0x22, 0xD3, 0xEE},   {"ROSE", 0xFB, 0x71, 0x85}};
#define NTHEMES (int)(sizeof PALETTE / sizeof PALETTE[0])
static uint16_t c_logo, c_tie, c_accent, c_slide, c_octave;
#define C_LOGO c_logo                          /* the dials, bars, the page selected, the cursor */
#define AK_NOTE c_logo                         /* the acid editor's colours */
#define AK_TIE c_tie
#define AK_ACCENT c_accent
#define AK_SLIDE c_slide
#define AK_OCTAVE c_octave
static uint16_t theme_depth(int i, uint32_t depth)   /* the colour at a blue's depth (its blue channel, 0..255) */
{
    return RGB(PALETTE[i].r * depth / 255u, PALETTE[i].g * depth / 255u, PALETTE[i].b * depth / 255u);
}
static uint16_t theme_lift(int i, uint32_t n, uint32_t d)   /* the colour n/d of the way to white */
{
    return RGB(PALETTE[i].r + (255u - PALETTE[i].r) * n / d, PALETTE[i].g + (255u - PALETTE[i].g) * n / d,
               PALETTE[i].b + (255u - PALETTE[i].b) * n / d);
}
static void theme_apply(int i)                 /* over fm1-base's palette (gfx.c pal[]: C_LINE, C_DIM, C_GRAY, C_AMB, C_HI) */
{
    i = i >= 0 && i < NTHEMES ? i : 0;
    pal[0] = RGB(0x2C, 0x2C, 0x2C);            /* rules, empty bars, the dials' track (grey) */
    pal[1] = RGB(0x5A, 0x5A, 0x5A);            /* inactive (grey) */
    pal[2] = RGB(0x9A, 0xA2, 0xB5);            /* labels: the panels' separator grey */
    pal[3] = theme_depth(i, 0xC4);             /* secondary: was 7F9CC4 */
    pal[4] = theme_lift(i, 1, 3);              /* values: the displays' colour */
    c_logo = theme_depth(i, 0xFF);             /* the colour itself */
    c_tie = theme_depth(i, 0x9C);              /* a tie: was 1E4E9C */
    c_accent = theme_lift(i, 3, 4);            /* an accent: pale (was CFE6FF) */
    c_slide = theme_lift(i, 1, 3);             /* a slide: lighter than a note */
    c_octave = pal[3];
}

#define SET_MAGIC 0x41543634u                  /* "AT64" (64 steps): another magic loads the defaults */
#define ACCENT_VEL 100u
#define SR 44100.0f
#define CHUNK 32u                              /* the sequencer's resolution: 0.7 ms */

/* the sequencer's knobs, beside the voice's (0..1 like them, or a count) */
enum { SQ_DENSITY, SQ_RANGE, SQ_ACCENT, SQ_SLIDE, SQ_GATE, SQ_NKNOBS };

typedef struct {
    uint32_t magic;
    float param[AT_NPARAMS];
    float seqk[SQ_NKNOBS];
    int8_t octave;                             /* -2 .. +2 */
    uint8_t page;
    uint8_t steps;                             /* 1..64 */
    uint8_t scale;
    uint8_t root;                              /* 0..11 */
    uint8_t locked;
    uint16_t tempo;                            /* BPM */
    uint32_t mutation_counter;
    acid_pattern_t pattern;
    float fx[FX_NPARAMS];                      /* the effects: knobs 0..1, types and TIME as indices */
} settings_t;
static settings_t set;
static uint8_t set_dirty;
static volatile uint8_t backup_hold;           /* a backup streams over USB: SAVE waits */

/* ------------------------------------------------------------------ presets --- */
/* 32 presets, 8 to a store object (4 objects; with 64 steps a preset is about 470 bytes, of the 480 an eighth
 * of an object leaves: checked below). A preset is the
 * whole settings record and a name; the page it was saved on is not restored. */
#define NPRESETS 32
#define PRESETS_PER_OBJ 8
typedef struct {
    char name[15];
    uint8_t used;
    settings_t s;
} preset_t;
static preset_t presets[NPRESETS];
typedef char preset_fits[sizeof(preset_t) * PRESETS_PER_OBJ <= PLAT_STORE_MAX ? 1 : -1];
static int8_t cur_preset = -1;                 /* the one loaded (or saved) last, -1 none */

/* the OPTIONS menu (OCT- + HOME): the unit's own choices, apart from the settings so no preset carries them (OBJ_OPTIONS,
 * saved as the menu closes). Each an index into its choices */
#define OPT_MAGIC 0x4F505434u                  /* "OPT4": CUTOFF MIN added, the last fine tuning (OPT3 and OPT2 records move
                                                  over; older: the defaults) */
#define OPT3_MAGIC 0x4F505433u                 /* "OPT3": KNOB CC OUT added, before CUTOFF MIN */
#define OPT2_MAGIC 0x4F505432u                 /* "OPT2": CLK OFFSET added, before KNOB CC OUT */
enum { OP_COLOR, OP_MIDI_IN, OP_MIDI_OUT, OP_SEQ_OUT, OP_CLOCK_OUT, OP_CLK_OFS, OP_KNOB_CC, OP_FINE,
       OP_N = OP_FINE + AT_NOPTS };
#define CLK_OFS_MAX 40                         /* OPTIONS > CLK OFFSET: -40 .. +40 ms, stored + 40 */
typedef struct {
    uint32_t magic;
    uint8_t v[OP_N];
} options_t;
static options_t opt;
static void options_defaults(void)
{
    int i;
    opt.magic = OPT_MAGIC;
    opt.v[OP_COLOR] = 0;                       /* ANIMATEK */
    opt.v[OP_MIDI_IN] = 0;                     /* every channel */
    opt.v[OP_MIDI_OUT] = 0;                    /* channel 1 */
    opt.v[OP_SEQ_OUT] = 1;                     /* the sequencer's notes out */
    opt.v[OP_CLOCK_OUT] = 0;
    opt.v[OP_CLK_OFS] = CLK_OFS_MAX - 16;      /* -16 ms: a Digitakt on the TRS jack, by ear in fm1-dock (14/11) */
    opt.v[OP_KNOB_CC] = 0;                     /* K1..K4 as CC 74..77 out: off until asked for */
    for (i = 0; i < AT_NOPTS; i++)
        opt.v[OP_FINE + i] = AT_OPT_DEFAULT[i];
}
static int opt_count(int i)                    /* how many choices item i has */
{
    static const uint8_t N[OP_FINE] = {0, 17, 16, 2, 2, 2 * CLK_OFS_MAX + 1, 2};
    return i == OP_COLOR ? NTHEMES : i < OP_FINE ? N[i] : AT_OPT_N[i - OP_FINE];
}
static void options_load(void)
{
    int i, n = plat_store_load(OBJ_OPTIONS, &opt, sizeof opt), ok = n == (int)sizeof opt && opt.magic == OPT_MAGIC;
    if (n > 0 && opt.magic == 0x4F505431u) {   /* fm1-dock: an OPT1 record (its 1.2): CLK OFFSET in, at 0 ms (take.py) */
        for (i = OP_N - 3; i > OP_CLK_OFS; i--)
            opt.v[i] = opt.v[i - 1];
        opt.v[OP_CLK_OFS] = CLK_OFS_MAX;
        opt.magic = OPT2_MAGIC;
    }
    if (n > 0 && opt.magic == OPT2_MAGIC) {    /* an OPT2 record: KNOB CC OUT goes in before the fine tuning, the rest stays */
        for (i = OP_N - 2; i > OP_KNOB_CC; i--)
            opt.v[i] = opt.v[i - 1];
        opt.v[OP_KNOB_CC] = 0;
        opt.magic = OPT3_MAGIC;
    }
    if (n > 0 && opt.magic == OPT3_MAGIC) {    /* an OPT3 record (1.5, 1.6): CUTOFF MIN at the end, as the 303's */
        opt.v[OP_N - 1] = AT_OPT_DEFAULT[AT_OPT_CUT_MIN];
        opt.magic = OPT_MAGIC;
        ok = 1;
    }
    for (i = 0; ok && i < OP_N; i++)
        ok = opt.v[i] < opt_count(i);
    if (!ok)
        options_defaults();
}
static uint32_t midi_out_ch(void) { return opt.v[OP_MIDI_OUT] & 15u; }
static void midi_note_out(int note, uint32_t vel)   /* a note to USB on the OPTIONS channel (vel 0: off); main loop or render */
{
    uint32_t ch = midi_out_ch();
    if (vel)
        plat_midi_send(0x09u | (0x90u | ch) << 8 | (uint32_t)note << 16 | vel << 24, TO_USB);
    else
        plat_midi_send(0x08u | (0x80u | ch) << 8 | (uint32_t)note << 16, TO_USB);
}
static void midi_rt_out(uint32_t st) { plat_midi_send(0x0Fu | st << 8, TO_USB); }   /* clock, start, stop */
#ifdef PLAT_HOST
static uint32_t knob_cc_count;                 /* (the simulator's tests: how many the knobs sent) */
#endif
static void midi_cc_out(uint32_t cc, uint32_t v)   /* a control change to USB on the OPTIONS channel; main loop */
{
    plat_midi_send(0x0Bu | (0xB0u | midi_out_ch()) << 8 | (cc & 127u) << 16 | (v & 127u) << 24, TO_USB);
}

/* random acid names: two words, at most 14 characters */
static const char *const NAME_A[] = {"ACID", "RUBBER", "TOXIC", "HYPER", "SQUELCH", "LASER", "MELTED", "ELECTRIC",
                                     "BUBBLE", "WOBBLY", "SILVER", "CHROME", "PLASTIC", "LIQUID", "NEON", "RAW",
                                     "TWISTED", "FUZZY", "BENT", "WARPED", "SNAKE", "JACKIN", "DIRTY", "COSMIC"};
static const char *const NAME_B[] = {"WORM", "LINE", "BASS", "JACK", "RAVE", "PULSE", "MELT", "DROP", "TRIP", "BLOB",
                                     "SNAKE", "SQUID", "LOOP", "TRAX", "BOX", "WAVE", "ZAP", "FROG", "GOO", "BUZZ",
                                     "SLIDE", "SMILE", "FIZZ", "CRAWL"};
static uint32_t name_rng = 0x303A303Au;
static void acid_name(char *out)
{
    uint32_t a, b, i, n = 0;
    const char *p;
    name_rng ^= name_rng << 13;
    name_rng ^= name_rng >> 17;
    name_rng ^= name_rng << 5;
    a = (name_rng >> 4) % (sizeof NAME_A / sizeof NAME_A[0]);
    b = (name_rng >> 12) % (sizeof NAME_B / sizeof NAME_B[0]);
    if (NAME_A[a][0] == NAME_B[b][0] && NAME_A[a][1] == NAME_B[b][1])
        b = (b + 1u) % (sizeof NAME_B / sizeof NAME_B[0]);   /* no "SNAKE SNAKE" */
    for (p = NAME_A[a]; *p && n < 14u; p++)
        out[n++] = *p;
    if (n < 13u)
        out[n++] = ' ';
    for (p = NAME_B[b]; *p && n < 14u; p++)
        out[n++] = *p;
    for (i = n; i < 15u; i++)
        out[i] = 0;
}

static at_voice_t voice;

/* ---------------------------------------------- main loop -> render queue --- */
enum { EV_NOTE_ON, EV_NOTE_OFF, EV_PARAM, EV_PANIC, EV_PLAY, EV_GENERATE, EV_MUTATE, EV_UNDO, EV_REGROW,
       EV_ROOT, EV_FX, EV_EDIT, EV_LOAD, EV_APPLY, EV_OPTION };
/* the editor's operations (EV_EDIT: a = step, b = op | value << 8). ED_SETGATE and ED_SETART set a step as given (the
 * web editor's STEP_SET); ED_KEEP on op: the same edit as the one before it, so UNDO goes back past both */
enum { ED_NOTE, ED_GATE, ED_ACC, ED_SLIDE, ED_OCT, ED_SEMI, ED_ARTIC, ED_SETGATE, ED_SETART };
#define ED_KEEP 0x80u
#define QN 64u
static uint32_t q[QN];
static volatile uint32_t q_w, q_r;
static void post(uint32_t kind, uint32_t a, uint32_t b)
{
    uint32_t w = q_w;
    if (w - q_r >= QN)
        return;
    q[w % QN] = kind | (a & 0xFFu) << 8 | (b & 0xFFFFu) << 16;
    q_w = w + 1u;
}

/* ------------------------------------------------- the held notes (render) --- */
#define NHELD 16
static int8_t held[NHELD];
static uint8_t nheld;
static volatile int32_t ui_note = -1;
static volatile uint8_t ui_accent, ui_slide;

static void voice_follow(int accent)
{
    if (nheld) {
        int note = held[nheld - 1];
        ui_slide = (uint8_t)voice.gate;
        at_gate(&voice, 1, note, accent, 0);
        ui_note = note;
        ui_accent = (uint8_t)accent;
    } else {
        at_gate(&voice, 0, voice.held_note < 0 ? 36 : voice.held_note, 0, 0);
        ui_note = -1;
        ui_accent = ui_slide = 0;
    }
}
static void held_on(int note, uint32_t vel)
{
    uint32_t i, j;
    for (i = j = 0; i < nheld; i++)
        if (held[i] != note)
            held[j++] = held[i];
    nheld = (uint8_t)j;
    if (nheld == NHELD) {
        for (i = 1; i < NHELD; i++)
            held[i - 1] = held[i];
        nheld--;
    }
    held[nheld++] = (int8_t)note;
    voice_follow(vel >= ACCENT_VEL);
}
static void held_off(int note)
{
    uint32_t i, j, top = nheld && held[nheld - 1] == note;
    for (i = j = 0; i < nheld; i++)
        if (held[i] != note)
            held[j++] = held[i];
    nheld = (uint8_t)j;
    if (top || !nheld)
        voice_follow(0);
}

/* ----------------------------------------------------- the sequencer (render) --- */
/* Atek303Seq::process, step by step: the clock, then gate, tie and slide from the grid. */
static struct {
    acid_grid_t grid;
    acid_pattern_t undo;
    uint32_t undo_counter;
    uint8_t has_undo;
    volatile uint8_t running;
    volatile uint8_t step;
    uint8_t started;                           /* the first step is under way */
    uint8_t ext;                               /* following MIDI clock */
    uint8_t ticks;                             /* MIDI clock ticks into this step (6 a step) */
    uint32_t ext_last;                         /* render samples at the last step from MIDI clock */
    float ext_p;                               /* MIDI clock: a step's length, smoothed (samples; 0: not yet) */
    uint32_t clk_steps, fired;                 /* MIDI clock: the steps it asked for since the start, the steps played */
    uint32_t due;                              /* MIDI clock: when the step held for CLK OFFSET plays (samples) */
    uint8_t due_on;
    uint32_t now;                              /* samples since boot (render) */
    float step_time, period;                   /* seconds */
    uint8_t was_gate;
    uint8_t out_note;                          /* the sequencer's note sounding on MIDI out, + 1 (0: none) */
    uint8_t out_ticks;                         /* MIDI clock out: the ticks sent into this step (6 a step) */
} sq;
static volatile uint32_t midi_count;

static acid_params_t gen_params(void)
{
    acid_params_t p;
    acid_params_default(&p);
    p.steps = ACID_MAX_STEPS;
    p.scale = set.scale;
    p.density = fm_maxf(0.05f, set.seqk[SQ_DENSITY]);
    p.accent = set.seqk[SQ_ACCENT];
    p.slide = set.seqk[SQ_SLIDE];
    p.range = set.seqk[SQ_RANGE];
    p.tie = 0.4f;
    return p;
}
static volatile uint32_t grid_version;
#ifdef PLAT_HOST
static acid_grid_t sq_before;                  /* the tests: the grid before the last change */
#endif
static void seq_render_grid(void)
{
#ifdef PLAT_HOST
    sq_before = sq.grid;
#endif
    acid_render(&set.pattern, &sq.grid);
    grid_version++;
}
static uint32_t seed_entropy;
static void seq_generate(int new_seed)
{
    acid_params_t p = gen_params();
    uint32_t seed = set.pattern.seed;
    if (new_seed) {
        seed_entropy = seed_entropy * 1664525u + 1013904223u + sq.now;
        seed = seed_entropy ? seed_entropy : 1u;
    }
    acid_generate(&set.pattern, &p, seed);
    set.mutation_counter = 0;
    sq.has_undo = 0;
    seq_render_grid();
}
static int seq_mutate(int layer, int lo)          /* on the page of 16 from lo, as the SEQ module's pages */
{
    acid_pattern_t before = set.pattern;
    uint32_t last = set.mutation_counter;
    if (acid_mutate_burst_range(&set.pattern, layer, set.mutation_counter + 1u, layer == ACID_MUT_ARTICULATION ? 3 : 2,
                                set.scale, &last, lo, lo + 16)) {
        sq.undo = before;
        sq.undo_counter = set.mutation_counter;
        set.mutation_counter = last;
        sq.has_undo = 1;
        seq_render_grid();
        return 1;
    }
    return 0;
}
static int seq_mutate_all(void)
{
    acid_pattern_t before = set.pattern;
    uint32_t before_counter = set.mutation_counter, cursor = before_counter;
    int layer;
    for (layer = ACID_MUT_TIME; layer <= ACID_MUT_ARTICULATION; layer++) {
        uint32_t last = cursor;
        if (!acid_mutate_burst(&set.pattern, layer, cursor + 1u, layer == ACID_MUT_ARTICULATION ? 3 : 2, set.scale,
                               &last)) {
            set.pattern = before;
            return 0;
        }
        cursor = last;
    }
    sq.undo = before;
    sq.undo_counter = before_counter;
    set.mutation_counter = cursor;
    sq.has_undo = 1;
    seq_render_grid();
    return 1;
}
static int seq_undo(void)
{
    if (!sq.has_undo)
        return 0;
    set.pattern = sq.undo;
    set.mutation_counter = sq.undo_counter;
    sq.has_undo = 0;
    seq_render_grid();
    return 1;
}
/* a preset chosen while the sequencer runs waits for the end of the pattern, as on a 303 (render) */
static volatile int8_t pend_preset = -1;
static volatile uint8_t pend_gen;              /* SEQ while running: the new pattern waits for the next bar */
static volatile uint8_t ui_event, ui_event_ok; /* the outcome of a button, for the screen (the render sets it) */
static void seq_generate_now(void)
{
    ui_event_ok = (uint8_t)(set.locked ? seq_mutate_all() : (seq_generate(1), 1));
    ui_event = (uint8_t)(EV_GENERATE + 1);
}
static volatile int8_t loaded_preset = -1;     /* the last one the render loaded, and a count the screen follows */
static volatile uint8_t loaded_n;
static void preset_apply(int a)                /* a preset, whole, but the page */
{
    uint8_t page = set.page;
    int k;
    if (a < 0 || a >= NPRESETS || !presets[a].used)
        return;
    set = presets[a].s;
    set.page = page;
    for (k = 0; k < AT_NPARAMS; k++)
        at_set(&voice, k, set.param[k]);
    for (k = 0; k < FX_NPARAMS; k++)
        fx_set(k, set.fx[k]);
    acid_sanitize_ex(&set.pattern, set.scale, 1);
    sq.has_undo = 0;
    seq_render_grid();
    loaded_preset = (int8_t)a;
    loaded_n++;
}
static void seq_play(int on)
{
    if (on && !sq.running) {
        nheld = 0;
        sq.step = 0;
        sq.step_time = 0.0f;
        sq.started = 1;
        sq.ticks = 0;
        sq.out_ticks = 0;
        if (opt.v[OP_CLOCK_OUT] && !sq.ext)
            midi_rt_out(0xFAu);                /* start: the clock follows from the first step */
    }
    if (!on && sq.running && opt.v[OP_CLOCK_OUT] && !sq.ext)
        midi_rt_out(0xFCu);
    sq.running = (uint8_t)on;
    if (!on) {
        if (sq.out_note) {                     /* the note out ends */
            midi_note_out(sq.out_note - 1, 0);
            sq.out_note = 0;
        }
        if (pend_gen) {                        /* stopped: what waited, now */
            pend_gen = 0;
            seq_generate_now();
        }
        if (pend_preset >= 0) {                /* stopped: the one waiting loads now */
            int a = pend_preset;
            pend_preset = -1;
            preset_apply(a);
        }
        sq.started = 0;
        at_gate(&voice, 0, voice.held_note < 0 ? 36 : voice.held_note, 0, 0);
        ui_note = -1;
        ui_accent = ui_slide = 0;
        sq.was_gate = 0;
    }
}
static int seq_len(void) { return set.steps < 1 ? 1 : set.steps > ACID_MAX_STEPS ? ACID_MAX_STEPS : set.steps; }
static void seq_next_step(void)
{
    int len = seq_len();
    sq.step = (uint8_t)((sq.step + 1) % len);
    sq.step_time = 0.0f;
    sq.out_ticks = 0;
    if (sq.step % 16 == 0 && pend_gen) {       /* a bar ended: the new pattern from here */
        pend_gen = 0;
        seq_generate_now();
    }
    if (sq.step == 0 && pend_preset >= 0) {    /* the pattern ended: the one waiting starts on its first step */
        int a = pend_preset;
        pend_preset = -1;
        preset_apply(a);
    }
}
/* the gate, tie and slide of the step under way (Atek303Seq::process), into the voice */
static void seq_apply(void)
{
    int len = seq_len(), step = sq.step >= len ? 0 : sq.step, next = (step + 1) % len, si = set.scale;
    const acid_grid_t *g = &sq.grid;
    int active = sq.started && g->gate[step], next_active = sq.started && g->gate[next];
    int tie_in = active && g->tie[step], tie_out = active && next_active && g->tie[next];
    int step_semi = acid_semi_of(g->deg[step], g->oct[step], si);
    /* a slide into another note glides; into the same note it is legato (held, no new attack), as on a 303;
     * into a rest or a tie it does nothing. (Generated patterns never slide to the same note.) */
    int slide = active && g->slide[step] && next_active && !tie_in && !g->tie[next];
    float period = sq.period;
    float gap = fm_maxf(0.0015f, 0.03f * period);
    float normal_hold = fm_minf(set.seqk[SQ_GATE] * period, period - gap);
    float tied_hold = period - gap;
    int gate = active && (tie_out || sq.step_time < (tie_in ? tied_hold : normal_hold));
    int note = 36 + 12 * (set.octave + 1) + set.root + step_semi;
    int accent = active && g->accent[step];
    if (note < 0)
        note = 0;
    if (note > 127)
        note = 127;
    at_gate(&voice, gate, note, accent, slide);
    if ((uint32_t)(gate ? note + 1 : 0) != sq.out_note) {   /* MIDI out: a new note before the last one's end (legato) */
        uint8_t last = sq.out_note;
        sq.out_note = 0;
        if (gate && opt.v[OP_SEQ_OUT]) {
            midi_note_out(note, accent ? 127u : 80u);
            sq.out_note = (uint8_t)(note + 1);
        }
        if (last)
            midi_note_out(last - 1, 0);
    }
    if (gate) {
        ui_note = note;
        ui_accent = (uint8_t)accent;
        ui_slide = (uint8_t)slide;
    } else if (sq.was_gate)
        ui_note = -1;
    sq.was_gate = (uint8_t)gate;
}
static void seq_fire(void);
static void seq_chunk(uint32_t n)              /* the internal clock, n samples on */
{
    float dt = (float)n / SR;
    if (!sq.running)
        return;
    if (!sq.ext) {
        sq.period = 15.0f / (float)(set.tempo < 30u ? 30u : set.tempo);   /* a sixteenth */
        if (sq.step_time >= sq.period)
            seq_next_step();
    } else if (sq.due_on && (int32_t)(sq.now - sq.due) >= 0) {   /* CLK OFFSET: the step held or guessed, now */
        sq.due_on = 0;
        if (sq.fired <= sq.clk_steps)          /* (never more than one ahead of the clock) */
            seq_fire();
    }
    seq_apply();
    if (!sq.ext && opt.v[OP_CLOCK_OUT])         /* MIDI clock out, 24 a quarter: tick k of the step at k/6 of it */
        while (sq.out_ticks < 6u && sq.step_time >= (float)sq.out_ticks * sq.period * (1.0f / 6.0f)) {
            midi_rt_out(0xF8u);
            sq.out_ticks++;
        }
    sq.step_time += dt;
}
static void seq_fire(void)                     /* MIDI clock: a step plays (CLK OFFSET's count) */
{
    sq.fired++;
    seq_next_step();
}
static void seq_clock(uint32_t st)             /* render: MIDI realtime messages */
{
    if (st == 0xFAu) {                         /* start */
        sq.ext = 1;
        sq.running = 0;
        seq_play(1);
        sq.clk_steps = sq.fired = 0;
        sq.due_on = 0;
        sq.ext_p = 0.0f;
        sq.ticks = 255;                        /* the clock after a start is the first step's own: the next
                                                * step comes on the 7th, as a DAW counts (it wraps to 0 here) */
        sq.ext_last = sq.now;
    } else if (st == 0xFBu) {                  /* continue */
        sq.ext = 1;
        sq.running = 1;
        sq.started = 1;
        sq.fired = sq.clk_steps;
        sq.due_on = 0;
    } else if (st == 0xFCu) {                  /* stop */
        seq_play(0);
    } else if (st == 0xF8u) {
        sq.ext = 1;
        if (!sq.running)
            return;
        if (++sq.ticks >= 6u) {
            uint32_t span = sq.now - sq.ext_last;
            int32_t ofs = (int32_t)opt.v[OP_CLK_OFS] - CLK_OFS_MAX;            /* ms */
            sq.ticks = 0;
            if (span > 0u) {
                sq.period = fm_clampf((float)span / SR, 0.002f, 4.0f);
                if (sq.clk_steps)                 /* (the first span runs from the start) */
                    sq.ext_p = sq.ext_p > 0.0f ? sq.ext_p + 0.25f * ((float)span - sq.ext_p) : (float)span;
            }
            sq.ext_last = sq.now;
            sq.clk_steps++;
            /* CLK OFFSET: + holds this step that many ms; - plays the next one that much before the clock asks for it,
             * a step's length on (smoothed: the clock comes at a render block's grain). A step the clock asks for and
             * not yet played plays now (the first after a start, or a tempo change faster than the guess) */
            if (ofs >= 0) {
                if (sq.due_on)
                    seq_fire();
                sq.due = sq.now + (uint32_t)((float)ofs * (SR / 1000.0f));
                sq.due_on = 1;
                if (!ofs) {
                    sq.due_on = 0;
                    seq_fire();
                }
            } else {
                if (sq.fired < sq.clk_steps)
                    seq_fire();
                sq.due_on = 0;
                if (sq.ext_p > 0.0f) {
                    float ahead = sq.ext_p + (float)ofs * (SR / 1000.0f);
                    sq.due = sq.now + (uint32_t)(ahead > 0.0f ? ahead : 0.0f);
                    sq.due_on = 1;
                }
            }
        }
    }
}

/* the editor (render): change one step of the rendered grid and bring it back into the pattern */
static int degree_of(int semi, int *d, int *o)      /* semitones from the root -> degree, octave; 0: not in the scale */
{
    const acid_scale_t *sc = &ACID_SCALES[set.scale];
    int pc = ((semi % 12) + 12) % 12, i;
    for (i = 0; i < sc->n; i++)
        if (sc->s[i] == pc) {
            *d = i;
            *o = (semi - pc) / 12;
            return 1;
        }
    return 0;
}
static void grid_to_chromatic(acid_grid_t *g)       /* every step's degree as a semitone: CROM keeps every pitch */
{
    int s2;
    for (s2 = 0; s2 < ACID_MAX_STEPS; s2++) {
        int semi = acid_semi_of(g->deg[s2], g->oct[s2], set.scale), pc = ((semi % 12) + 12) % 12;
        g->deg[s2] = (int8_t)pc;
        g->oct[s2] = (int8_t)((semi - pc) / 12);
    }
    set.scale = ACID_SCALES_LEN - 1;
}
static void seq_edit(int step, int op, int val)
{
    acid_grid_t g = sq.grid;
    int d = 0, o = 0, semi, keep = op & (int)ED_KEEP;
    op &= ~(int)ED_KEEP;
    if (step < 0 || step >= ACID_MAX_STEPS)
        return;
    if (!keep) {
        sq.undo = set.pattern;
        sq.undo_counter = set.mutation_counter;
        sq.has_undo = 1;
    }
    if (op == ED_NOTE || op == ED_SEMI) {
        semi = op == ED_NOTE ? val - 64 : acid_semi_of(g.deg[step], g.oct[step], set.scale) + (val ? 1 : -1);
        if (semi < -24)
            semi = -24;
        if (semi > 35)
            semi = 35;
        if (!degree_of(semi, &d, &o)) {
            grid_to_chromatic(&g);
            degree_of(semi, &d, &o);
        }
        g.deg[step] = (int8_t)d;
        g.oct[step] = (int8_t)(o < -2 ? -2 : o > 2 ? 2 : o);
        if (op == ED_NOTE) {
            g.gate[step] = 1;
            g.tie[step] = 0;
        }
    } else if (op == ED_GATE) {                    /* REST -> NOTE -> TIE -> REST (a tie needs a note before) */
        int state = !g.gate[step] ? 0 : g.tie[step] ? 2 : 1, prev = step > 0 && g.gate[step - 1];
        state = (state + (val ? 1 : 2)) % 3;
        if (state == 2 && !prev)
            state = val ? 0 : 1;
        g.gate[step] = (uint8_t)(state != 0);
        g.tie[step] = (uint8_t)(state == 2);
        if (state == 2) {
            g.deg[step] = g.deg[step - 1];
            g.oct[step] = g.oct[step - 1];
        }
    } else if (op == ED_ACC) {
        if (g.gate[step] && !g.tie[step])
            g.accent[step] = (uint8_t)!g.accent[step];
    } else if (op == ED_SLIDE) {
        if (g.gate[step] && !g.tie[step])
            g.slide[step] = (uint8_t)!g.slide[step];
    } else if (op == ED_ARTIC) {                   /* K3: none -> ACC -> SLIDE -> ACC + SLIDE (no wrap) */
        int a = (g.accent[step] ? 1 : 0) | (g.slide[step] ? 2 : 0);
        if (!g.gate[step] || g.tie[step])
            return;
        a += val ? 1 : -1;
        if (a < 0 || a > 3)
            return;
        g.accent[step] = (uint8_t)(a & 1);
        g.slide[step] = (uint8_t)(a >> 1);
    } else if (op == ED_OCT) {
        o = g.oct[step] + (val ? 1 : -1);
        g.oct[step] = (int8_t)(o < -2 ? -2 : o > 2 ? 2 : o);
    } else if (op == ED_SETGATE) {                 /* 0 rest, 1 note, 2 tie (a tie needs a note before: else a note) */
        int state = val > 2 ? 1 : val;
        if (state == 2 && !(step > 0 && g.gate[step - 1]))
            state = 1;
        g.gate[step] = (uint8_t)(state != 0);
        g.tie[step] = (uint8_t)(state == 2);
        if (state == 2) {
            g.deg[step] = g.deg[step - 1];
            g.oct[step] = g.oct[step - 1];
        }
        if (state != 1)
            g.accent[step] = g.slide[step] = 0;
    } else if (op == ED_SETART) {                  /* accent | slide << 1, on a note */
        if (!g.gate[step] || g.tie[step])
            return;
        g.accent[step] = (uint8_t)(val & 1);
        g.slide[step] = (uint8_t)(val >> 1 & 1);
    }
    acid_import(&set.pattern, &g, set.pattern.time_length, set.pattern.seed, 3);
    acid_sanitize_ex(&set.pattern, set.scale, 1);   /* the player's slides stay, valid or not */
    seq_render_grid();
}

static void midi_in(void)                      /* render: the packets that came in */
{
    /* the same numbers as K1..K4 send on the VCF page (74..77), then accent, tune and wave */
    static const uint8_t CC_PARAM[7][2] = {{74, AT_CUTOFF}, {75, AT_RESONANCE}, {76, AT_ENVMOD}, {77, AT_DECAY},
                                           {78, AT_ACCENT}, {79, AT_TUNING}, {80, AT_WAVE}};
    uint32_t pkt, i;
    int port;
    while (plat_midi_in(&pkt, &port)) {
        uint32_t st = (pkt >> 8) & 0xFFu, d1 = (pkt >> 16) & 0x7Fu, d2 = pkt >> 24;
        if (st >= 0xF8u) {
            if (st != 0xFEu)
                seq_clock(st);
            continue;
        }
        if (opt.v[OP_MIDI_IN] && st < 0xF0u && (st & 15u) != opt.v[OP_MIDI_IN] - 1u)
            continue;                          /* OPTIONS: another channel */
        midi_count++;
        if ((st & 0xF0u) == 0x90u && d2) {
            if (sq.running)
                set.root = (uint8_t)(d1 % 12u);
            else
                held_on((int)d1, d2);
        } else if ((st & 0xF0u) == 0x80u || (st & 0xF0u) == 0x90u) {
            if (!sq.running)
                held_off((int)d1);
        } else if ((st & 0xF0u) == 0xB0u) {
            if (d1 == 123u && !sq.running) {
                nheld = 0;
                voice_follow(0);
            }
            for (i = 0; i < 7u; i++)
                if (d1 == CC_PARAM[i][0]) {
                    at_set(&voice, CC_PARAM[i][1], (float)d2 / 127.0f);
                    set.param[CC_PARAM[i][1]] = (float)d2 / 127.0f;
                }
        }
    }
}


static float mono[APP_BLOCK], fxl[APP_BLOCK], fxr[APP_BLOCK];

/* the output stage, before MASTER: +6 dB, a limiter (both sides together: 1 ms attack, 80 ms release, to 0.8) and a
 * soft clip from 0.8 for what the attack lets through, so the peaks are rounded to just under full scale instead of
 * cut. A 303 is one voice with resonant peaks, 12-18 dB over its average: without it the level is low and the loud
 * presets clip hard */
#define LIM_MAKEUP 2.0f
#define LIM_THR 0.8f
#define LIM_ATT 0.0224f                        /* 1 - exp(-1 / (1 ms at 44.1 kHz)) */
#define LIM_REL 0.99972f                       /* exp(-1 / (80 ms at 44.1 kHz)) */
static float lim_env;
static float soft_clip(float x)                /* linear to LIM_THR, then a tanh knee up to 1.0 */
{
    float a = fm_fabsf(x);
    if (a <= LIM_THR)
        return x;
    a = LIM_THR + (1.0f - LIM_THR) * fm_tanhf((a - LIM_THR) * (1.0f / (1.0f - LIM_THR)));
    return x < 0.0f ? -a : a;
}
static void limit(float *l, float *r)
{
    float p = fm_maxf(fm_fabsf(*l *= LIM_MAKEUP), fm_fabsf(*r *= LIM_MAKEUP)), g;
    if (p > lim_env)
        lim_env += (p - lim_env) * LIM_ATT;
    else
        lim_env = p + (lim_env - p) * LIM_REL;
    g = lim_env > LIM_THR ? LIM_THR / lim_env : 1.0f;
    *l = soft_clip(*l * g);
    *r = soft_clip(*r * g);
}

/* The render in three steps, so that a build with a second core (fm1-dock's module) can run the effects of one block
 * there while this core makes the voice of the next: app_render_events (what the main loop posted, MIDI in: all that
 * changes the voice's, the sequencer's and the effects' settings), app_render_fx (the effects, the limiter and the
 * gain: a mono block into the output; it touches nothing the other two do) and app_render_voice (the sequencer and
 * the voice: a mono block). app_render, the platform's, is the three in turn. */
static void app_render_events(void)
{
    while (q_r != q_w) {
        uint32_t e = q[q_r % QN], kind = e & 0xFFu, a = (e >> 8) & 0xFFu, b = e >> 16;
        if (kind == EV_NOTE_ON)
            held_on((int)a, b);
        else if (kind == EV_NOTE_OFF)
            held_off((int)a);
        else if (kind == EV_PARAM)
            at_set(&voice, (int)a, (float)b / 1000.0f);
        else if (kind == EV_PANIC) {
            nheld = 0;
            if (!sq.running) {
                at_panic(&voice);
                ui_note = -1;
            }
        } else if (kind == EV_PLAY) {
            sq.ext = 0;
            seq_play(!sq.running);
        } else if (kind == EV_GENERATE) {
            if (sq.running && sq.started)
                pend_gen = 1;                  /* on at the next bar (16 steps) */
            else
                seq_generate_now();
        } else if (kind == EV_MUTATE) {
            ui_event_ok = (uint8_t)seq_mutate((int)a, (int)b);
            ui_event = (uint8_t)(EV_MUTATE + 1);
        } else if (kind == EV_UNDO) {
            ui_event_ok = (uint8_t)seq_undo();
            ui_event = (uint8_t)(EV_UNDO + 1);
        } else if (kind == EV_REGROW)
            seq_generate(0);
        else if (kind == EV_FX)
            fx_set((int)a, (float)b / 1000.0f);
        else if (kind == EV_EDIT)
            seq_edit((int)a, (int)(b & 0xFFu), (int)(b >> 8));
        else if (kind == EV_APPLY) {           /* a restore: the settings as they are now, into the sound */
            int k;
            for (k = 0; k < AT_NPARAMS; k++)
                at_set(&voice, k, set.param[k]);
            for (k = 0; k < FX_NPARAMS; k++)
                fx_set(k, set.fx[k]);
            acid_sanitize(&set.pattern, set.scale);
            sq.has_undo = 0;
            seq_render_grid();
        } else if (kind == EV_OPTION)            /* OPTIONS: a fine-tuning choice into the voice */
            at_option(&voice, (int)a, (int)b);
        else if (kind == EV_LOAD && a < NPRESETS && presets[a].used) {
            if (b)                             /* SEL or a key in the list: at once, running or not */
                pend_preset = -1;
            if (sq.running && sq.started && !b)
                pend_preset = (int8_t)a;       /* on at the end of the pattern */
            else
                preset_apply((int)a);
        }
        q_r++;
    }
    midi_in();
    fx_tempo(sq.running && sq.ext ? sq.period : 15.0f / (float)(set.tempo < 30u ? 30u : set.tempo));
}
static void app_render_voice(float *out, uint32_t n)
{
    uint32_t off;
    for (off = 0; off < n; off += CHUNK) {     /* the sequencer at 0.7 ms, the voice between */
        uint32_t c = n - off < CHUNK ? n - off : CHUNK;
        seq_chunk(c);
        at_render(&voice, out + off, c);
        sq.now += c;
    }
}
static void app_render_fx(const float *in, int32_t *lr, uint32_t n, uint32_t master_q12)
{
    uint32_t i;
    float gain = (float)master_q12 / 4096.0f * 8300000.0f;
    static float gain_now;
    fx_process(in, fxl, fxr, n);
    for (i = 0; i < n; i++) {
        gain_now += (gain - gain_now) * 0.004f;
        limit(&fxl[i], &fxr[i]);
        lr[2 * i] = (int32_t)fm_clampf(fxl[i] * gain_now, -8388000.0f, 8388000.0f);
        lr[2 * i + 1] = (int32_t)fm_clampf(fxr[i] * gain_now, -8388000.0f, 8388000.0f);
    }
}
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12)
{
    if (n > APP_BLOCK)
        n = APP_BLOCK;
    app_render_events();
    app_render_voice(mono, n);
    app_render_fx(mono, lr, n, master_q12);
}

void app_panic(void)
{
    nheld = 0;
    sq.running = 0;
    sq.started = 0;
    at_panic(&voice);
    ui_note = -1;
}

/* --------------------------------------------------------------- settings --- */
static void settings_defaults(void)
{
    int i;
    static at_voice_t d;
    acid_params_t p;
    at_init(&d, SR);
    set.magic = SET_MAGIC;
    for (i = 0; i < AT_NPARAMS; i++)
        set.param[i] = d.param[i];
    set.param[AT_CUTOFF] = 0.08f;              /* Javier's start (2026-11-07): 369 Hz, reso 80 %, env mod 4 %, */
    set.param[AT_RESONANCE] = 0.80f;           /* decay 707 ms; density 100 %, range 80 %, accents 51 %, slides 44 % */
    set.param[AT_ENVMOD] = 0.34f;
    set.param[AT_DECAY] = 0.50f;
    acid_params_default(&p);
    set.seqk[SQ_DENSITY] = 1.0f;
    set.seqk[SQ_RANGE] = 0.80f;
    set.seqk[SQ_ACCENT] = 0.51f;
    set.seqk[SQ_SLIDE] = 0.44f;
    set.seqk[SQ_GATE] = 0.85f;
    set.octave = -1;
    set.page = 0;
    set.steps = 16;
    set.scale = 0;
    set.root = 0;
    set.locked = 0;
    set.tempo = 125;
    set.mutation_counter = 0;
    p.scale = 0;
    p.density = set.seqk[SQ_DENSITY];          /* the first pattern grows from those knobs */
    p.range = set.seqk[SQ_RANGE];
    p.accent = set.seqk[SQ_ACCENT];
    p.slide = set.seqk[SQ_SLIDE];
    acid_generate(&set.pattern, &p, 0x41544B33u);
    set.fx[FX_DRIVE_TYPE] = 0.0f;              /* the effects: every one off (its mix at 0) */
    set.fx[FX_DRIVE] = 0.5f;
    set.fx[FX_TONE] = 0.6f;
    set.fx[FX_LEVEL] = 0.6f;
    set.fx[FX_MOD_TYPE] = 0.0f;
    set.fx[FX_MOD_RATE] = 0.3f;
    set.fx[FX_MOD_DEPTH] = 0.5f;
    set.fx[FX_MOD_MIX] = 0.0f;
    set.fx[FX_DLY_TIME] = 3.0f;                /* 1/8 dotted, the acid classic */
    set.fx[FX_DLY_FEEDBACK] = 0.45f;
    set.fx[FX_DLY_TONE] = 0.5f;
    set.fx[FX_DLY_MIX] = 0.0f;
    set.fx[FX_REV_DECAY] = 0.6f;
    set.fx[FX_REV_DAMP] = 0.4f;
    set.fx[FX_REV_PRE] = 0.2f;
    set.fx[FX_REV_MIX] = 0.0f;   /* "ATK3": the same first pattern on every FM-1 */
}

#if __has_include("factory_presets.h") && !(defined(PLAT_HOST) && !defined(PLAT_WEB))
#include "factory_presets.h"                   /* FACTORY_BANKS: Javier's presets, from a backup (the FM-1 and the web
                                                * emulator; the host simulator keeps the table below: its tests count on it) */
#endif
/* the factory presets: what an empty bank starts with (slots 1..8). The pattern grows from the seed with the
 * preset's own pattern knobs, so it is the same on every FM-1; delete one and it stays deleted */
typedef struct {
    const char *name;
    float v[AT_NPARAMS];                       /* TUNE, CUTOFF, RESO, ENV MOD, DECAY, ACCENT, WAVE (0 saw, 1 square) */
    float sk[SQ_NKNOBS];                       /* DENSITY, RANGE, ACCENTS, SLIDES, GATE */
    uint8_t steps, scale, root;
    uint16_t tempo;
    uint32_t seed;
    float fx[FX_NPARAMS];                      /* drive (type, drive, tone, level), chorus (type, rate, depth, mix),
                                                  delay (time, feedback, tone, mix), reverb (decay, damp, pre, mix) */
} factory_t;
static const factory_t FACTORY[] = {
    {"ACID CLASSIC", {.5f, .30f, .78f, .62f, .38f, .70f, 0}, {.65f, .45f, .60f, .50f, .85f}, 16, 0, 0, 125, 0x303A0001u,
     {0, .5f, .6f, .6f, 0, .3f, .5f, 0, 3, .40f, .5f, .18f, .6f, .4f, .2f, .08f}},
    {"SQUARE SQUELCH", {.5f, .24f, .86f, .70f, .30f, .75f, 1}, {.70f, .50f, .65f, .55f, .80f}, 16, 0, 2, 130, 0x303A0002u,
     {1, .45f, .55f, .6f, 0, .3f, .5f, 0, 2, .35f, .5f, .12f, .6f, .4f, .2f, 0}},
    {"RUBBER BASS", {.5f, .18f, .45f, .40f, .55f, .55f, 0}, {.80f, .25f, .40f, .35f, .90f}, 16, 1, 9, 120, 0x303A0003u,
     {0, .5f, .6f, .6f, 0, .3f, .5f, 0, 3, .45f, .5f, 0, .6f, .4f, .2f, .05f}},
    {"PHRYGIAN RAT", {.5f, .28f, .82f, .66f, .34f, .72f, 0}, {.65f, .50f, .60f, .45f, .80f}, 16, 2, 4, 135, 0x303A0004u,
     {2, .55f, .5f, .55f, 0, .3f, .5f, 0, 3, .30f, .45f, .10f, .6f, .4f, .2f, 0}},
    {"DUB ACID", {.5f, .32f, .72f, .55f, .50f, .60f, 0}, {.45f, .40f, .50f, .40f, .75f}, 16, 4, 7, 118, 0x303A0005u,
     {0, .5f, .6f, .6f, 0, .25f, .5f, .15f, 5, .62f, .35f, .32f, .75f, .5f, .3f, .18f}},
    {"HYPER ACID", {.5f, .35f, .90f, .80f, .28f, .85f, 0}, {.90f, .60f, .70f, .65f, .70f}, 16, 0, 0, 145, 0x303A0006u,
     {3, .40f, .6f, .5f, 0, .3f, .5f, 0, 0, .30f, .6f, .10f, .6f, .4f, .2f, 0}},
    {"FLANGE WORM", {.5f, .30f, .80f, .60f, .40f, .65f, 1}, {.60f, .45f, .55f, .60f, .85f}, 16, 5, 5, 128, 0x303A0007u,
     {0, .5f, .6f, .6f, 1, .20f, .6f, .45f, 3, .35f, .5f, .10f, .6f, .4f, .2f, 0}},
    {"SPACE MELT", {.5f, .26f, .70f, .50f, .70f, .50f, 1}, {.40f, .55f, .40f, .60f, .90f}, 16, 3, 11, 100, 0x303A0008u,
     {0, .5f, .6f, .6f, 0, .25f, .6f, .35f, 4, .55f, .4f, .30f, .85f, .35f, .4f, .35f}},
};
#define NFACTORY ((int)(sizeof FACTORY / sizeof FACTORY[0]))
static void factory_presets(void)              /* into slots 0.. of an empty bank A, through the settings record */
{
    settings_t keep = set;
    int i, k;
    for (i = 0; i < NFACTORY; i++) {
        const factory_t *f = &FACTORY[i];
        acid_params_t p;
        settings_defaults();
        for (k = 0; k < AT_NPARAMS; k++)
            set.param[k] = f->v[k];
        for (k = 0; k < SQ_NKNOBS; k++)
            set.seqk[k] = f->sk[k];
        for (k = 0; k < FX_NPARAMS; k++)
            set.fx[k] = f->fx[k];
        set.steps = f->steps;
        set.scale = f->scale;
        set.root = f->root;
        set.tempo = f->tempo;
        p = gen_params();
        acid_generate(&set.pattern, &p, f->seed);
        for (k = 0; k < 15 && f->name[k]; k++)
            presets[i].name[k] = f->name[k];
        for (; k < 15; k++)
            presets[i].name[k] = 0;
        presets[i].s = set;
        presets[i].used = 1;
    }
    set = keep;
}

static void bytes_copy(void *d, const void *s, uint32_t n)
{
    uint8_t *a = (uint8_t *)d;
    const uint8_t *b = (const uint8_t *)s;
    while (n--)
        *a++ = *b++;
}
static int settings_ok(const settings_t *t)
{
    int i, ok = t->magic == SET_MAGIC && t->octave >= -2 && t->octave <= 2 && t->page < 8u && t->steps >= 1u
                && t->steps <= ACID_MAX_STEPS && t->scale < ACID_SCALES_LEN && t->root < 12u && t->tempo >= 30u
                && t->tempo <= 300u;
    for (i = 0; ok && i < AT_NPARAMS; i++)
        ok = t->param[i] >= 0.0f && t->param[i] <= 1.0f;
    for (i = 0; ok && i < SQ_NKNOBS; i++)
        ok = t->seqk[i] >= 0.0f && t->seqk[i] <= 1.0f;
    for (i = 0; ok && i < FX_NPARAMS; i++)
        ok = t->fx[i] >= 0.0f && t->fx[i] <= 6.0f;
    return ok;
}
/* the settings and the presets from the store. What is missing (a fresh FM-1) comes from the factory: Javier's own
 * (factory_presets.h, made from a backup by tools/factory_from_backup.py) or, without it, the table above */
static void store_load(void)
{
    int i, b;
    int ok = plat_store_load(OBJ_SETTINGS, &set, sizeof set) == (int)sizeof set && settings_ok(&set);
    for (b = 0; b < NPRESETS / PRESETS_PER_OBJ; b++) {
        preset_t *bank = &presets[b * PRESETS_PER_OBJ];
        if (plat_store_load((uint32_t)(OBJ_PRESETS_A + b), bank, sizeof(preset_t) * PRESETS_PER_OBJ)
            != (int)(sizeof(preset_t) * PRESETS_PER_OBJ)) {
            int k;
            for (k = 0; k < PRESETS_PER_OBJ; k++)
                bank[k].used = 0;
#ifdef FACTORY_BANKS
            if (FACTORY_BANK_LEN[b] == sizeof(preset_t) * PRESETS_PER_OBJ)
                bytes_copy(bank, FACTORY_BANK[b], sizeof(preset_t) * PRESETS_PER_OBJ);
#else
            if (b == 0)
                factory_presets();
#endif
        }
    }
    for (i = 0; i < NPRESETS; i++)              /* a preset from another layout is not loaded */
        if (presets[i].used && (presets[i].used != 1u || !settings_ok(&presets[i].s)))
            presets[i].used = 0;
    if (!ok) {
        settings_defaults();
#ifdef FACTORY_BANKS
        if (presets[0].used) {                 /* a fresh FM-1 starts on preset 01 (its name in the header) */
            set = presets[0].s;
            set.page = 0;
            cur_preset = 0;
        } else if (sizeof FACTORY_SETTINGS == sizeof set) {   /* else the state Javier's FM-1 was in */
            settings_t t;
            bytes_copy(&t, FACTORY_SETTINGS, sizeof t);
            if (settings_ok(&t))
                set = t;
        }
#endif
    }
}

void app_init(void)
{
    int i;
    at_init(&voice, SR);
    options_load();
    for (i = 0; i < AT_NOPTS; i++)
        at_option(&voice, i, opt.v[OP_FINE + i]);
    store_load();
    acid_sanitize(&set.pattern, set.scale);
    for (i = 0; i < AT_NPARAMS; i++)
        at_set(&voice, i, set.param[i]);
    fx_init(SR);
    for (i = 0; i < FX_NPARAMS; i++)
        fx_set(i, set.fx[i]);
    seq_render_grid();
    sq.period = 15.0f / (float)set.tempo;
    name_rng ^= set.pattern.seed;
    seed_entropy = set.pattern.seed;
}

/* --------------------------------------------------------------------- UI --- */
/* a knob of a page: a voice parameter (0..), or a sequencer control */
enum { K_NONE = -1, K_SQ = 100, K_STEPS = 200, K_SCALE, K_TEMPO, K_ROOT, K_FX = 300 };
#define NPAGES 8
static const char *const PAGE_TITLE[NPAGES] = {"VOICE", "VOICE", "PATTERN", "PATTERN", "DELAY", "CHORUS", "DRIVE", "REVERB"};
static const char *const PAGE_NAME[NPAGES][4] = {{"CUTOFF", "RESO", "ENV MOD", "DECAY"},
                                            {"ACCENT", "TUNE", "WAVE", "GATE"},
                                            {"DENSITY", "RANGE", "ACCENTS", "SLIDES"},
                                            {"STEPS", "SCALE", "TEMPO", "ROOT"},
                                            {"TIME", "FEEDBACK", "TONE", "MIX"},
                                            {"TYPE", "RATE", "DEPTH", "MIX"},
                                            {"TYPE", "DRIVE", "TONE", "LEVEL"},
                                            {"DECAY", "DAMP", "PRE-DELAY", "MIX"}};
static const int PAGE_KNOB[NPAGES][4] = {{AT_CUTOFF, AT_RESONANCE, AT_ENVMOD, AT_DECAY},
                                    {AT_ACCENT, AT_TUNING, AT_WAVE, K_SQ + SQ_GATE},
                                    {K_SQ + SQ_DENSITY, K_SQ + SQ_RANGE, K_SQ + SQ_ACCENT, K_SQ + SQ_SLIDE},
                                    {K_STEPS, K_SCALE, K_TEMPO, K_ROOT},
                                    {K_FX + FX_DLY_TIME, K_FX + FX_DLY_FEEDBACK, K_FX + FX_DLY_TONE, K_FX + FX_DLY_MIX},
                                    {K_FX + FX_MOD_TYPE, K_FX + FX_MOD_RATE, K_FX + FX_MOD_DEPTH, K_FX + FX_MOD_MIX},
                                    {K_FX + FX_DRIVE_TYPE, K_FX + FX_DRIVE, K_FX + FX_TONE, K_FX + FX_LEVEL},
                                    {K_FX + FX_REV_DECAY, K_FX + FX_REV_DAMP, K_FX + FX_REV_PRE, K_FX + FX_REV_MIX}};

static struct {
    char msg[2][24];
    uint32_t msg_until;
    uint32_t keys, btn;
    uint32_t regrow_at;                        /* a pattern knob turned: regrow when it rests */
    uint8_t edit, cursor;                      /* the step editor, and the step it points at */
    uint8_t save;                              /* the SAVE screen: 0 none, 1 slot and name, 2 OVERWRITE? */
    int8_t save_slot;                          /* where it goes */
    uint8_t save_yes;                          /* the confirmation's choice (NO by default) */
    uint8_t save_named;                        /* SELECT gave it a new name: the slot's name no longer follows */
    char save_name[15];
    uint8_t list;                              /* the preset list is up */
    int8_t list_cur;                           /* its cursor: a slot, 0..31 */
    uint32_t list_until;                       /* it closes by itself then */
    uint32_t del_t;                            /* ENV pressed once in the list: a second press deletes */
    uint8_t redraw;
    uint8_t loaded_seen;
    uint8_t oct_hold, oct_used;                /* OCT- held, and used in a combination meanwhile (+ HOME, + K4) */
    uint8_t opts, opt_cur, opt_dirty;          /* the OPTIONS menu: up, its item, changed (saved as it closes) */
} ui;

static void text_cat(char *d, const char *s)
{
    while (*d)
        d++;
    while (*s)
        *d++ = *s++;
    *d = 0;
}
static void int_text(int32_t v, char *b)
{
    char t[12];
    int n = 0;
    uint32_t u = (uint32_t)(v < 0 ? -v : v);
    do
        t[n++] = (char)('0' + u % 10u);
    while ((u /= 10u) && n < 11);
    if (v < 0)
        *b++ = '-';
    while (n)
        *b++ = t[--n];
    *b = 0;
}
static void pct_text(float x, char *b)
{
    int_text((int32_t)(100.0f * x + 0.5f), b);
    text_cat(b, " %");
}

static float knob_value(int k)                 /* 0..1, for the bar */
{
    if (k >= 0 && k < AT_NPARAMS)
        return set.param[k];
    if (k >= K_SQ && k < K_SQ + SQ_NKNOBS)
        return set.seqk[k - K_SQ];
    if (k == K_STEPS)
        return (float)set.steps / (float)ACID_MAX_STEPS;
    if (k == K_SCALE)
        return (float)set.scale / (float)(ACID_SCALES_LEN - 1);
    if (k == K_TEMPO)
        return (float)(set.tempo - 30) / 270.0f;
    if (k == K_ROOT)
        return (float)set.root / 11.0f;
    if (k == K_FX + FX_DRIVE_TYPE)
        return set.fx[FX_DRIVE_TYPE] / (float)(FX_DRIVE_TYPES - 1);
    if (k == K_FX + FX_MOD_TYPE)
        return set.fx[FX_MOD_TYPE];
    if (k == K_FX + FX_DLY_TIME)
        return set.fx[FX_DLY_TIME] / (float)(FX_DLY_TIMES - 1);
    if (k >= K_FX && k < K_FX + FX_NPARAMS)
        return set.fx[k - K_FX];
    return 0.0f;
}
static void knob_text(int k, char *b)
{
    char t[12];
    float x = knob_value(k);
    b[0] = 0;
    if (k == AT_CUTOFF) {
        float lo = AT_CUT_MIN_HZ[opt.v[OP_FINE + AT_OPT_CUT_MIN] % 3u];   /* (OPTIONS > CUTOFF MIN) */
        int_text((int32_t)(lo * fm_powf(2394.0f / lo, x) + 0.5f), t);
        text_cat(b, t);
        text_cat(b, " HZ");
    } else if (k == AT_DECAY) {
        int_text((int32_t)(200.0f * fm_powf(12.5f, x) + 0.5f), t);
        text_cat(b, t);
        text_cat(b, " MS");
    } else if (k == AT_TUNING) {
        int_text((int32_t)(400.0f + 80.0f * x + 0.5f), t);
        text_cat(b, t);
        text_cat(b, " HZ");
    } else if (k == AT_WAVE)                   /* the oscillator list: SAW, the combinations, SQUARE */
        text_cat(b, AT_OSC_NAME[at_osc_index(x)]);
    else if (k == AT_ENVMOD)
        pct_text(x * x * x, b);
    else if (k == K_STEPS)
        int_text(set.steps, b);
    else if (k == K_SCALE)
        text_cat(b, ACID_SCALES[set.scale].short_name);
    else if (k == K_TEMPO) {
        int_text(set.tempo, t);
        text_cat(b, t);
        text_cat(b, sq.ext ? " EXT" : " BPM");
    } else if (k == K_ROOT)
        text_cat(b, ACID_NOTE_NAMES[set.root]);
    else if (k == K_FX + FX_DRIVE_TYPE)
        text_cat(b, FX_DRIVE_NAME[(int)set.fx[FX_DRIVE_TYPE]]);
    else if (k == K_FX + FX_MOD_TYPE)
        text_cat(b, FX_MOD_NAME[(int)set.fx[FX_MOD_TYPE]]);
    else if (k == K_FX + FX_DLY_TIME)
        text_cat(b, FX_DLY_NAME[(int)set.fx[FX_DLY_TIME]]);
    else if (k == K_FX + FX_MOD_RATE) {        /* tenths of a hertz: "0.3 HZ", "6.4 HZ" */
        int32_t d = (int32_t)(0.5f * fm_powf(2.0f, 7.0f * x) + 0.5f);
        int_text(d / 10, t);
        text_cat(b, t);
        text_cat(b, ".");
        int_text(d % 10, t);
        text_cat(b, t);
        text_cat(b, " HZ");
    } else if (k == K_FX + FX_REV_PRE) {
        int_text((int32_t)(50.0f * x + 0.5f), t);
        text_cat(b, t);
        text_cat(b, " MS");
    } else
        pct_text(x, b);
}

/* the screen reader (fm1-reader, speak() below): a message went to it this frame, so speak() leaves be what it changed */
static uint8_t sp_said;
/* a message for a moment in the header, and to a screen reader: flags ANN_NOW, or ANN_NOW | ANN_KEEP when something did
 * not happen (said whole: what follows does not cut it off) */
static void say_as(const char *a, const char *b, uint32_t flags)
{
    uint32_t i;
    char t[48];
    for (i = 0; i < 23u && a && a[i]; i++)
        ui.msg[0][i] = a[i];
    ui.msg[0][i] = 0;
    for (i = 0; i < 23u && b && b[i]; i++)
        ui.msg[1][i] = b[i];
    ui.msg[1][i] = 0;
    ui.msg_until = plat_ms() + 1300u;
    ui.redraw = 1;
    if (ann_on()) {
        t[0] = 0;
        text_cat(t, ui.msg[0]);
        if (ui.msg[1][0]) {
            text_cat(t, " ");
            text_cat(t, ui.msg[1]);
        }
        ann_say(t, 0, flags);
        sp_said = 1;
    }
}
void app_say(const char *a, const char *b) { say_as(a, b, ANN_NOW); }
static void app_warn(const char *a, const char *b) { say_as(a, b, ANN_NOW | ANN_KEEP); }

static uint8_t redraw_head, redraw_low;        /* the main page's header alone (the note, PLAY), its dials alone */
static void knob_turn(int k, int32_t det)
{
    int32_t v;
    float step = det > 1 || det < -1 ? 0.02f : 0.01f;
    if (k >= 0 && k < AT_NPARAMS) {
        float x = set.param[k];
        if (k == AT_WAVE) {                    /* one entry of the list a detent */
            int i = at_osc_index(x) + (det > 0 ? 1 : -1);
            if (i < 0 || i >= AT_NOSC)
                return;
            x = (float)i / (float)(AT_NOSC - 1);
        } else
            x = fm_clampf(x + (float)det * step, 0.0f, 1.0f);
        if (x == set.param[k])
            return;
        set.param[k] = x;
        post(EV_PARAM, (uint32_t)k, (uint32_t)(x * 1000.0f + 0.5f));
    } else if (k >= K_SQ && k < K_SQ + SQ_NKNOBS) {
        float *x = &set.seqk[k - K_SQ];
        float y = fm_clampf(*x + (float)det * step, k == K_SQ + SQ_GATE ? 0.05f : 0.0f, 1.0f);
        if (y == *x)
            return;
        *x = y;
        if (k != K_SQ + SQ_GATE)
            ui.regrow_at = plat_ms() + 120u;   /* regrow from the same seed once the knob rests */
    } else if (k == K_STEPS) {
        v = set.steps + det;
        set.steps = (uint8_t)(v < 1 ? 1 : v > ACID_MAX_STEPS ? ACID_MAX_STEPS : v);
    } else if (k == K_SCALE) {
        v = set.scale + (det > 0 ? 1 : -1);
        set.scale = (uint8_t)(v < 0 ? 0 : v >= ACID_SCALES_LEN ? ACID_SCALES_LEN - 1 : v);
    } else if (k == K_TEMPO) {
        v = set.tempo + det;
        set.tempo = (uint16_t)(v < 30 ? 30 : v > 300 ? 300 : v);
    } else if (k == K_ROOT) {
        v = (set.root + det % 12 + 12) % 12;
        set.root = (uint8_t)v;
    } else if (k == K_FX + FX_DRIVE_TYPE || k == K_FX + FX_MOD_TYPE || k == K_FX + FX_DLY_TIME) {
        int p = k - K_FX;
        int top = p == FX_DRIVE_TYPE ? FX_DRIVE_TYPES - 1 : p == FX_MOD_TYPE ? FX_MOD_TYPES - 1 : FX_DLY_TIMES - 1;
        v = (int32_t)set.fx[p] + (det > 0 ? 1 : -1);
        v = v < 0 ? 0 : v > top ? top : v;
        if ((float)v == set.fx[p])
            return;
        set.fx[p] = (float)v;
        post(EV_FX, (uint32_t)p, (uint32_t)(v * 1000));
    } else if (k >= K_FX && k < K_FX + FX_NPARAMS) {
        int p = k - K_FX;
        float y = fm_clampf(set.fx[p] + (float)det * step, 0.0f, 1.0f);
        if (y == set.fx[p])
            return;
        set.fx[p] = y;
        post(EV_FX, (uint32_t)p, (uint32_t)(y * 1000.0f + 0.5f));
    }
    set_dirty = 1;
    if (ui.opts || ui.save || ui.list || ui.edit)
        ui.redraw = 1;
    else
        redraw_low = 1;                        /* the main page: the dials alone */
}

static void octave_step(int32_t d)
{
    int32_t o = set.octave + d;
    char t[4];
    if (o < -2 || o > 2)
        return;
    post(EV_PANIC, 0, 0);
    set.octave = (int8_t)o;
    set_dirty = 1;
    t[0] = o < 0 ? '-' : '+';
    t[1] = (char)('0' + (o < 0 ? -o : o));
    t[2] = 0;
    app_say("OCTAVE", t);
}

static void preset_say(int i, const char *what)
{
    char t[24];
    t[0] = (char)('0' + (i + 1) / 10);
    t[1] = (char)('0' + (i + 1) % 10);
    t[2] = ' ';
    t[3] = 0;
    text_cat(t, presets[i].name);
    app_say(what, t);
}
/* the preset, whole, into a slot under a name */
static void preset_save(int slot, const char *name)
{
    int i, bank, ok;
    for (i = 0; i < 15; i++)
        presets[slot].name[i] = name[i];
    presets[slot].s = set;
    presets[slot].used = 1;
    bank = slot / PRESETS_PER_OBJ;
    ok = plat_store_save((uint32_t)(OBJ_PRESETS_A + bank), &presets[bank * PRESETS_PER_OBJ],
                         sizeof(preset_t) * PRESETS_PER_OBJ) == 0;
    ok = ok && plat_store_save(OBJ_SETTINGS, &set, sizeof set) == 0;   /* and the state at power-on */
    if (!ok) {
        app_warn("SAVE", "FAILED");
        return;
    }
    cur_preset = (int8_t)slot;
    set_dirty = 0;
    preset_say(slot, "SAVED");
}
static void save_new_name(void)
{
    name_rng ^= plat_ms() * 2654435761u;       /* when it was asked for: a different name each time */
    if (!name_rng)
        name_rng = 1u;
    acid_name(ui.save_name);
}
static void save_slot_to(int slot)             /* the slot's own name follows, unless SELECT gave a new one */
{
    int i;
    ui.save_slot = (int8_t)slot;
    if (ui.save_named)
        return;
    if (presets[slot].used)
        for (i = 0; i < 15; i++)
            ui.save_name[i] = presets[slot].name[i];
    else
        save_new_name();
}
/* SAVE: the screen opens on the preset loaded (or the list's cursor, or the first empty slot) */
static void save_open(void)
{
    int i, slot = ui.list ? ui.list_cur : cur_preset;
    if (slot < 0) {
        for (i = 0; i < NPRESETS && presets[i].used; i++)
            ;
        slot = i < NPRESETS ? i : 0;
    }
    ui.save = 1;
    ui.save_yes = 0;
    ui.save_named = 0;
    ui.list = 0;
    ui.edit = 0;
    save_slot_to(slot);
}
/* the PRESETS encoder: the first turn opens the list on the preset loaded; then each detent moves the cursor
 * over the 32 slots, and a saved preset under it loads at once */
static void preset_step(int32_t d)
{
    if (!ui.list) {
        ui.list = 1;
        ui.list_cur = (int8_t)(cur_preset >= 0 ? cur_preset : 0);
    } else {
        int c = ((ui.list_cur + d) % NPRESETS + NPRESETS) % NPRESETS;
        ui.list_cur = (int8_t)c;
        if (presets[c].used)
            post(EV_LOAD, (uint32_t)c, 0);     /* running: it waits for the end of the pattern (NEXT) */
    }
    ui.del_t = 0;
    ui.list_until = plat_ms() + 6000u;
    ui.redraw = 1;
}
/* in the list, SEL or a white key: the preset loads at once (running too, without waiting for the pattern's end) */
static const uint8_t WHITE_KEY[16] = PLAT_WHITE_KEYS;
static int list_half(void) { return ui.list_cur >= 16 ? 16 : 0; }   /* the white keys: presets 1..16 or 17..32 */
static void preset_load_now(int c)
{
    ui.list_cur = (int8_t)c;
    ui.list_until = plat_ms() + 6000u;
    ui.del_t = 0;
    if (presets[c].used)
        post(EV_LOAD, (uint32_t)c, 1);
    else
        app_warn("EMPTY", "NOT LOADED");
    ui.redraw = 1;
}
static void preset_delete(int slot)
{
    int bank = slot / PRESETS_PER_OBJ;
    uint32_t i;
    presets[slot].used = 0;
    for (i = 0; i < sizeof presets[slot].name; i++)
        presets[slot].name[i] = 0;
    if (plat_store_save((uint32_t)(OBJ_PRESETS_A + bank), &presets[bank * PRESETS_PER_OBJ],
                        sizeof(preset_t) * PRESETS_PER_OBJ) != 0) {
        app_warn("DELETE", "FAILED");
        return;
    }
    if (cur_preset == slot)
        cur_preset = -1;
    app_say("DELETED", "");
}

static int32_t view_base(void);
/* the editor: SELECT moves the cursor over the whole pattern (wrapping at its end); the page on view follows it */
static void edit_move(int32_t d)
{
    int32_t len = seq_len(), c = ((int32_t)ui.cursor + d) % len;
    ui.cursor = (uint8_t)(c < 0 ? c + len : c);
}
/* ------------------------------------------------------------ OPTIONS --- */
static const char *const OPT_LABEL[OP_N] = {"COLOR", "MIDI IN CH", "MIDI OUT CH", "SEQ NOTES OUT", "CLOCK OUT",
    "CLK OFFSET", "KNOB CC OUT", "PULSE WIDTH", "SQUARE DROOP", "SAW RESET", "SAW DROOP", "FILTER DRIVE", "SLIDE TIME", "AUTO LEGATO",
    "OTA SATURATION", "OUT SATURATION", "ANALOG DRIFT", "UNIT", "CUTOFF MIN"};
static const char *const OPT_SECTION[OP_N] = {"DISPLAY", "MIDI", 0, 0, 0, 0, 0, "FINE TUNING", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static void opt_value_text(int i, char *t)
{
    static const char *const FINE[AT_NOPTS][5] = {
        {"44 %", "47 %", "50 %", "53 %", "56 %"}, {"NONE", "8 HZ", "15 HZ", "30 HZ", "60 HZ"},
        {"1 US", "3 US", "8 US", "20 US"}, {"0.7 HZ", "3 HZ", "8 HZ", "15 HZ"}, {"0 DB", "+6 DB", "+12 DB"},
        {"60 MS", "120 MS", "220 MS"}, {"OFF", "ON"}, {"NONE", "SOFT", "HARD"}, {"NONE", "SOFT", "HARD"},
        {"NONE", "SUBTLE", "MARKED", "HEAVY"}, {"1", "2", "3", "4"}, {"314 HZ", "60 HZ", "30 HZ"}};
    int v = opt.v[i];
    t[0] = 0;
    if (i == OP_COLOR)
        text_cat(t, PALETTE[v].name);
    else if (i == OP_MIDI_IN && v == 0)
        text_cat(t, "ALL");
    else if (i == OP_MIDI_IN || i == OP_MIDI_OUT)
        int_text(i == OP_MIDI_IN ? v : v + 1, t);
    else if (i == OP_CLK_OFS) {                /* "+12 MS", "0 MS", "-5 MS" */
        if (v > CLK_OFS_MAX)
            text_cat(t, "+");
        int_text(v - CLK_OFS_MAX, t + (v > CLK_OFS_MAX));
        text_cat(t, " MS");
    }
    else if (i < OP_FINE)
        text_cat(t, v ? "ON" : "OFF");
    else
        text_cat(t, FINE[i - OP_FINE][v]);
}
static void opt_change(int i, int32_t e)       /* a step through item i's choices (no wrap) */
{
    int32_t v = opt.v[i] + (e > 0 ? 1 : -1), n = opt_count(i);
    if (v < 0 || v >= n)
        return;
    opt.v[i] = (uint8_t)v;
    ui.opt_dirty = 1;
    if (i == OP_COLOR) {
        theme_apply(v);
        lcd_fill(0, 0, 240, 240, C_BLACK);
    } else if (i >= OP_FINE)
        post(EV_OPTION, (uint32_t)(i - OP_FINE), (uint32_t)v);
}
static void opt_close(void)
{
    ui.opts = 0;
    if (ui.opt_dirty && !backup_hold) {
        ui.opt_dirty = 0;
        if (plat_store_save(OBJ_OPTIONS, &opt, sizeof opt) == 0)
            app_say("OPTIONS", "SAVED");
        else
            app_warn("OPTIONS", "NOT SAVED");
    }
    ui.redraw = 1;
}
static void home_pages(void)                   /* HOME: the four sound pages in turn (VCF, VOICE, PATT, SEQ); from the
                                                  editor, the list or an effect page, straight to VCF */
{
    set.page = (uint8_t)(ui.edit || ui.list || set.page >= 3u ? 0u : set.page + 1u);
    ui.edit = 0;
    ui.list = 0;
    set_dirty = 1;
    ui.redraw = 1;
}

static uint8_t key_held[NKEYS];               /* fm1-dock: the note each key played at key down (0xFF none; take.py) */
static void input(void)
{
    uint32_t keys, btn = plat_buttons(), k;
    int32_t e;
    if (ui.loaded_seen != loaded_n) {          /* a preset went in (now, or at the end of the pattern) */
        ui.loaded_seen = loaded_n;
        cur_preset = loaded_preset;
        set_dirty = 0;
        ui.redraw = 1;
    }
    touch_poll();
    keys = touch_keys();
    for (k = 0; k < NKEYS; k++) {
        uint32_t bit = 1u << k;
        int32_t note = 53 + (int32_t)k + 12 * set.octave;
        if (ui.list && (keys & bit) && !(ui.keys & bit)) {   /* the list: a white key is a preset (1..16 or 17..32) */
            int w;
            for (w = 0; w < 16; w++)
                if (WHITE_KEY[w] == k)
                    preset_load_now(list_half() + w);
            key_held[k] = (uint8_t)note;       /* fm1-dock (take.py) */
            continue;                          /* (its release: a note off for nothing, harmless) */
        }
        if ((keys & bit) && !(ui.keys & bit)) {
            uint32_t v = touch_vel(k);
            if (ui.edit) {                     /* the editor: the key is the step's note; on to the next step */
                int32_t base = 36 + 12 * (set.octave + 1) + set.root;
                post(EV_EDIT, ui.cursor, (uint32_t)ED_NOTE | (uint32_t)(note - base + 64) << 8);
                if (!sq.running)
                    post(EV_NOTE_ON, (uint32_t)note, v);   /* and hear it */
                edit_move(1);
                set_dirty = 1;
                ui.redraw = 1;
            } else if (sq.running) {           /* transpose: the key is the new root */
                set.root = (uint8_t)(note % 12);
                set_dirty = 1;
                app_say("ROOT", ACID_NOTE_NAMES[set.root]);
            } else {                           /* fm1-dock: the note asked of the host (TRANSPOSE, PLAY; take.py) */
                note = (int32_t)hb_key_note(H, (uint32_t)note, k, v ? v : 1u);
                if (note == (int32_t)HB_NO_NOTE) {
                    key_held[k] = 0xFFu;
                    continue;
                }
                post(EV_NOTE_ON, (uint32_t)note, v);
            }
            key_held[k] = (uint8_t)note;
            midi_note_out(note, v ? v : 1u);
        } else if (!(keys & bit) && (ui.keys & bit)) {
            if (key_held[k] == 0xFFu)          /* fm1-dock: no note at key down: none to end; else the one played */
                continue;
            note = key_held[k];
            if (!sq.running)
                post(EV_NOTE_OFF, (uint32_t)note, 0);   /* (in the editor too: the note heard ends) */
            midi_note_out(note, 0);
        }
    }
    for (k = 0; k < NB; k++) {
        uint32_t bit = 1u << k;
        if (!(btn & bit) || (ui.btn & bit))
            continue;
        if (k == B_SAVE && backup_hold) {      /* a backup is streaming: nothing is written meanwhile */
            app_warn("SAVE", "BACKUP RUNNING");
            continue;
        }
        if (ui.save) {                         /* the SAVE screen: SAVE goes on, any other button cancels */
            if (k == B_SAVE && (ui.save == 1 && presets[ui.save_slot].used)) {
                ui.save = 2;                   /* a slot in use: OVERWRITE? NO / YES */
                ui.save_yes = 0;
            } else if (k == B_SAVE && (ui.save == 1 || ui.save_yes)) {
                ui.save = 0;
                preset_save(ui.save_slot, ui.save_name);
            } else if (k == B_SAVE)
                ui.save = 1;                   /* NO: back to choosing */
            else {
                ui.save = 0;
                app_warn("SAVE CANCELLED", "NOT SAVED");
            }
            ui.redraw = 1;
            continue;
        }
        if (ui.opts) {                         /* OPTIONS: HOME (or any button but OCT-) closes it, saved */
            if (k == B_OCTDN) {                /* (OCT- + HOME again: closes; its release changes nothing) */
                ui.oct_hold = 1;
                ui.oct_used = 1;
            } else
                opt_close();
            continue;
        }
        if (ui.list && k == B_SEL) {           /* SEL: the one under the cursor, at once */
            preset_load_now(ui.list_cur);
            continue;
        }
        if (ui.list && k == B_ENV) {           /* delete: twice, within two seconds */
            int c = ui.list_cur;
            ui.list_until = plat_ms() + 6000u;
            if (!presets[c].used)
                app_warn("EMPTY", "NOT DELETED");
            else if (ui.del_t && plat_ms() - ui.del_t < 2000u) {
                ui.del_t = 0;
                preset_delete(c);
            } else {
                ui.del_t = plat_ms() | 1u;
                app_say("ENV AGAIN", "TO DELETE");
            }
            ui.redraw = 1;
        } else if (k == B_OCTDN) {
            ui.oct_hold = 1;                   /* on release, unless held for a combination meanwhile: + HOME
                                                  OPTIONS, + K4 in the editor STEPS */
            ui.oct_used = 0;
        }
        else if (k == B_OCTUP)
            octave_step(1);
        else if (k == B_PLAY)
            post(EV_PLAY, 0, 0);
        else if (k == B_FX) {                  /* the effect pages: in, then the next one */
            set.page = (uint8_t)(set.page < 4u || set.page == NPAGES - 1u ? 4u : set.page + 1u);
            set_dirty = 1;
            ui.redraw = 1;
        }
        else if (k == B_SEQ && ui.oct_hold) {  /* OCT- + SEQ: LOCK (GENERATE mutates instead of a new seed) */
            ui.oct_used = 1;
            set.locked = (uint8_t)!set.locked;
            set_dirty = 1;
            app_say("LOCK", set.locked ? "ON: MUTATE" : "OFF: NEW SEED");
        } else if (k == B_SEQ) {
            post(EV_GENERATE, 0, 0);
            set_dirty = 1;
        } else if (k == B_EDIT) {              /* the sequence's three: the editor -> SEQ -> PATT -> the editor */
            if (ui.edit) {
                ui.edit = 0;
                set.page = 3u;
                set_dirty = 1;
            } else if (set.page == 3u && !ui.list) {
                set.page = 2u;
                set_dirty = 1;
            } else {
                ui.edit = 1;
                ui.list = 0;
                if (ui.cursor >= seq_len())
                    ui.cursor = 0;
            }
            ui.redraw = 1;
        } else if (ui.edit && (k == B_ENV || k == B_LFO)) {
            post(EV_EDIT, ui.cursor, k == B_ENV ? ED_ACC : ED_SLIDE);
            set_dirty = 1;
        } else if (k == B_ENV || k == B_LFO || k == B_ARP) {
            post(EV_MUTATE, k == B_ENV ? ACID_MUT_TIME : k == B_LFO ? ACID_MUT_PITCH : ACID_MUT_ARTICULATION,
                 (uint32_t)view_base());       /* the page on view */
            set_dirty = 1;
        } else if (k == B_GLO || (k == B_HOME && ui.oct_hold)) {   /* GLOBAL (or OCT- + HOME): OPTIONS */
            ui.oct_used = 1;
            ui.opts = 1;
            ui.edit = ui.list = 0;
            ui.redraw = 1;
        } else if (k == B_HOME)
            home_pages();
        else if (k == B_REC)
            post(EV_UNDO, 0, 0);
        else if (k == B_SAVE) {
            save_open();
            ui.redraw = 1;
        }
    }
    if (ui.oct_hold && !(btn >> B_OCTDN & 1u)) {   /* OCT- let go: the octave, unless a combination used it */
        ui.oct_hold = 0;
        if (!ui.oct_used)
            octave_step(-1);
    }
    for (k = 0; k < NE; k++) {
        if ((e = plat_enc((int)k)) == 0)
            continue;
        if (ui.save) {                         /* PRESETS: the slot; SELECT: a new name; in OVERWRITE? any: NO / YES */
            if (ui.save == 2)
                ui.save_yes = (uint8_t)(e > 0);
            else if (k == EN_PRESET)
                save_slot_to(((ui.save_slot + e) % NPRESETS + NPRESETS) % NPRESETS);
            else if (k == EN_SELECT || k == EN_K1) {
                ui.save_named = 1;
                save_new_name();
            }
            ui.redraw = 1;
            continue;
        }
        if (ui.opts) {                         /* OPTIONS: SELECT the item, any other its value */
            if (k == EN_SELECT) {
                int32_t c = ui.opt_cur + (e > 0 ? 1 : -1);
                if (c >= 0 && c < OP_N)
                    ui.opt_cur = (uint8_t)c;
            } else
                opt_change(ui.opt_cur, e);
            ui.redraw = 1;
            continue;
        }
        if (k == EN_PRESET) {                  /* through the saved presets, loading each */
            preset_step(e);
            continue;
        }
        if (ui.edit && k == EN_K4 && ui.oct_hold) {   /* OCT- held + K4: the pattern's length */
            int32_t v = set.steps + e;
            char t[8];
            set.steps = (uint8_t)(v < 1 ? 1 : v > ACID_MAX_STEPS ? ACID_MAX_STEPS : v);
            if (ui.cursor >= set.steps)
                ui.cursor = (uint8_t)(set.steps - 1);
            ui.oct_used = 1;
            set_dirty = 1;
            int_text(set.steps, t);
            app_say("STEPS", t);
        } else if (ui.edit && k == EN_SELECT) {
            edit_move(e);
            ui.redraw = 1;
        } else if (ui.edit && k >= EN_K1 && k <= EN_K4) {   /* K1 a semitone, K2 octave, K3 ACC / SLIDE, K4 gate */
            static const uint8_t OP[4] = {ED_SEMI, ED_OCT, ED_ARTIC, ED_GATE};
            post(EV_EDIT, ui.cursor, (uint32_t)OP[k - EN_K1] | (e > 0 ? 1u : 0u) << 8);
            set_dirty = 1;
        } else if (k == EN_ALGO) {             /* ALGO: the wave, wherever you are (the VOICE page's WAVE) */
            char t[24];
            int before = at_osc_index(set.param[AT_WAVE]);
            knob_turn(AT_WAVE, e > 0 ? 1 : -1);
            t[0] = 0;
            text_cat(t, AT_OSC_NAME[at_osc_index(set.param[AT_WAVE])]);
            if (at_osc_index(set.param[AT_WAVE]) == before)   /* at an end of the list: say so */
                text_cat(t, e > 0 ? ", LAST" : ", FIRST");
            app_say("WAVE", t);
        } else if (k == EN_SELECT) {
            set.page = (uint8_t)((set.page + (e > 0 ? 1u : NPAGES - 1u)) % NPAGES);
            set_dirty = 1;
            ui.redraw = 1;
        } else if (k >= EN_K1 && k <= EN_K4) {   /* the page's knob, and its CC out: K1..K4 = CC 74..77 */
            static int16_t cc_sent[4] = {-1, -1, -1, -1};
            int i = k - EN_K1, kn = PAGE_KNOB[set.page][i];
            if (kn != K_NONE) {
                int32_t v;
                knob_turn(kn, e);
                v = (int32_t)(knob_value(kn) * 127.0f + 0.5f);
                v = v < 0 ? 0 : v > 127 ? 127 : v;
                if (opt.v[OP_KNOB_CC] && v != cc_sent[i]) {   /* (OPTIONS > KNOB CC OUT) */
                    cc_sent[i] = (int16_t)v;
                    midi_cc_out(74u + (uint32_t)i, (uint32_t)v);
#ifdef PLAT_HOST
                    knob_cc_count++;
#endif
                }
            }
        }
    }
    if (ui.regrow_at && plat_ms() >= ui.regrow_at) {
        ui.regrow_at = 0;
        post(EV_REGROW, 0, 0);
    }
    if (ui_event) {                            /* what a pattern button did */
        static const char *const NAME[] = {"", "", "", "", "", "GENERATE", "MUTATE", "UNDO"};
        uint8_t ev = ui_event - 1u;
        ui_event = 0;
        if (ev < 8u)
            say_as(NAME[ev], ui_event_ok ? "OK" : "NO CHANGE", ui_event_ok ? ANN_NOW : ANN_NOW | ANN_KEEP);
    }
    if (keys != ui.keys || btn != ui.btn)
        ui.redraw = 1;
    ui.keys = keys;
    ui.btn = btn;
    {
        /* lit: SAVE with changes, PLAY, SEQ with LOCK on, EDIT in the editor, GLOBAL in OPTIONS, SEL in the list.
         * In the list the white keys are its presets: the one loaded lit, the saved ones at the mid level */
        uint32_t b = btn | (set_dirty ? 1u << B_SAVE : 0u) | (sq.running ? 1u << B_PLAY : 0u)
                     | (set.locked ? 1u << B_SEQ : 0u) | (ui.edit ? 1u << B_EDIT : 0u)
                     | (ui.opts ? 1u << B_GLO : 0u) | (ui.list ? 1u << B_SEL : 0u),
                 kl = keys, km = 0;
        if (ui.list) {
            int w, half = list_half();
            for (w = 0; w < 16; w++) {
                uint32_t bit = 1u << WHITE_KEY[w];
                if (half + w == cur_preset)
                    kl |= bit;
                else if (presets[half + w].used)
                    km |= bit;
            }
        }
        plat_glow(1);
        plat_leds(b, kl);
        plat_lights_mid(0, km);
    }
}

void app_input_only(void) { input(); }

static void note_name(int32_t note, char *b)
{
    char o[12];
    b[0] = 0;
    text_cat(b, ACID_NOTE_NAMES[note % 12]);
    int_text(note / 12 - 1, o);
    text_cat(b, o);
}

/* the 16 steps on view (a page of the 64, as the ATEK303 SEQ's 1:4 .. 4:4): running, the one that plays; the
 * editor's, the cursor's; stopped, the first */
static int32_t view_base(void)
{
    int32_t s = ui.edit ? ui.cursor : sq.running ? sq.step : 0;
    return s / 16 * 16;
}

/* the page navigator at the foot: no lines, the tabs around the page with dots between them, the page in the theme's
 * colour, the others grey, and the page's number on the right ("2/8") */
static const char *const PAGE_TAB[NPAGES] = {"VCF", "VOICE", "PATT", "SEQ", "DELAY", "CHOR", "DRIVE", "REVRB"};
static void draw_nav(int32_t y)
{
    const int32_t X0 = 10, GAP = 13, ty = y + 4;   /* GAP: a tab's end to the next one's start, its dot in the middle */
    int32_t first, last, k, x, room, nw;
    char num[8], d[4];
    num[0] = 0;
    int_text((int32_t)set.page + 1, d);
    text_cat(num, d);
    text_cat(num, "/");
    int_text(NPAGES, d);
    text_cat(num, d);
    nw = text_w(&FONT_XS, num);
    room = 240 - X0 - nw - 16;                  /* the tabs' width, the number's kept clear */
    first = last = set.page;                    /* as many tabs as fit, from the page outwards (the next one first) */
    for (;;) {
        int32_t w = 0, grown = 0;
        for (k = first; k <= last; k++)
            w += text_w(&FONT_XS, PAGE_TAB[k]) + (k > first ? GAP : 0);
        if (last + 1 < NPAGES && w + GAP + text_w(&FONT_XS, PAGE_TAB[last + 1]) <= room) {
            last++;
            w += GAP + text_w(&FONT_XS, PAGE_TAB[last]);
            grown = 1;
        }
        if (first > 0 && w + GAP + text_w(&FONT_XS, PAGE_TAB[first - 1]) <= room) {
            first--;
            grown = 1;
        }
        if (!grown)
            break;
    }
    for (k = first, x = X0; k <= last; k++) {
        if (k > first) {
            cv_rect(x + GAP / 2 - 1, ty + 7, 2, 2, C_DIM);   /* the dot between two tabs */
            x += GAP;
        }
        x = cv_text(x, ty, &FONT_XS, PAGE_TAB[k], k == set.page ? C_LOGO : C_GRAY);
    }
    cv_text(240 - X0 - nw, ty, &FONT_XS, num, C_GRAY);
}

/* the step editor: a piano roll of one octave (the pitch class, root included), the octave in the UP and
 * DOWN rows below, then GATE, ACC and SLIDE, as on a 303's own pattern sheet */
#define ED_X 30                                /* the grid's left edge; 16 columns of 13 */
#define ED_W 13
static int32_t step_pc(const acid_grid_t *g, int st)
{
    int semi = acid_semi_of(g->deg[st], g->oct[st], set.scale) + set.root;
    return ((semi % 12) + 12) % 12;
}
static int32_t step_oct(const acid_grid_t *g, int st)
{
    int semi = acid_semi_of(g->deg[st], g->oct[st], set.scale) + set.root;
    return (semi - (((semi % 12) + 12) % 12)) / 12;
}
static void draw_editor(void)
{
    static const uint8_t BLACK[12] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
    static const char *const ROW[5] = {"UP", "DOWN", "GATE", "ACC", "SLIDE"};
    const acid_grid_t *g = &sq.grid;
    int32_t n, i, r, len = seq_len(), cur = ui.cursor, base = view_base(), play = sq.running ? sq.step - base : -1;
    const uint16_t NOTE = AK_NOTE, ACC = AK_ACCENT, TIE = AK_TIE;
    const uint16_t SLIDE = AK_SLIDE, ROWA = RGB(0x16, 0x18, 0x1C), ROWB = RGB(0x22, 0x25, 0x2B);
    /* the roll: 12 rows of 8 px, B at the top */
    cv_begin(240, 100, C_BLACK);
    for (r = 0; r < 12; r++) {
        int32_t y = 2 + (11 - r) * 8;
        cv_rect(2, y, 26, 7, BLACK[r] ? RGB(20, 20, 24) : RGB(200, 200, 206));
        if (r == 0)
            cv_text(17, y - 3, &FONT_T, "C", C_BLACK);
        cv_rect(ED_X, y, 16 * ED_W, 7, BLACK[r] ? ROWA : ROWB);
    }
    for (i = 4; i < 16; i += 4)
        cv_rect(ED_X + i * ED_W - 1, 2, 1, 96, C_DIM);
    for (n = 0; n < 16; n++) {
        int32_t x = ED_X + n * ED_W, y;
        i = base + n;
        if (i >= len) {
            cv_rect(x, 2, ED_W, 96, C_BLACK);
            continue;
        }
        if (i == cur) {                        /* the cursor's column, lit */
            for (r = 0; r < 12; r++)
                cv_rect(x, 2 + (11 - r) * 8, ED_W, 7, BLACK[r] ? RGB(44, 50, 72) : RGB(58, 66, 92));
            cv_rect(x, 0, ED_W, 1, C_WHITE);
            cv_rect(x, 99, ED_W, 1, C_WHITE);
        }
        if (!g->gate[i])
            continue;
        y = 2 + (11 - step_pc(g, i)) * 8;
        cv_rect(x + 1, y + 1, ED_W - 2, 5, g->tie[i] ? TIE : g->accent[i] ? ACC : NOTE);
        if (g->slide[i] && i + 1 < len && g->gate[i + 1] && n < 15) {   /* the slide: a line to the next note */
            int32_t y2 = 2 + (11 - step_pc(g, i + 1)) * 8;
            cv_line(x + ED_W - 2, y + 3, x + ED_W + ED_W / 2, y2 + 3, SLIDE);
        }
    }
    if (play >= 0 && play < 16)
        cv_rect(ED_X + play * ED_W, 1, ED_W, 1, C_HI);
    cv_blit(0, 32);
    /* the five rows, and what the controls do */
    cv_begin(240, 108, C_BLACK);
    for (r = 0; r < 5; r++) {
        int32_t y = 4 + r * 16;
        cv_text(2, y + 1, &FONT_T, ROW[r], C_GRAY);
        for (n = 0; n < 16; n++) {
            int32_t x = ED_X + n * ED_W, i = base + n, oc = step_oct(g, i);
            uint16_t c = RGB(28, 30, 40);
            int on = i < len && g->gate[i];
            if (i >= len)
                c = C_BLACK;
            else if (r == 0 && on && oc > 0)
                c = oc > 1 ? ACC : AK_OCTAVE;
            else if (r == 1 && on && oc < 0)
                c = oc < -1 ? ACC : AK_OCTAVE;
            else if (r == 2 && on)
                c = g->tie[i] ? TIE : NOTE;
            else if (r == 3 && on && g->accent[i])
                c = ACC;
            else if (r == 4 && on && g->slide[i]) {   /* dim: set, but into a rest or a tie it does nothing */
                int nx = (i + 1) % len;
                c = g->gate[nx] && !g->tie[nx] ? SLIDE : RGB(0, 70, 100);
            }
            cv_rect(x + 1, y, ED_W - 2, 13, c);
            if (i == cur)
                cv_rect(x, y + 14, ED_W, 1, C_WHITE);
        }
    }
    cv_text(2, 86, &FONT_T, "SEL STEP  K1 NOTE  K2 OCT  K3 ACC/SLD  K4 GATE", C_DIM);
    cv_text(2, 97, &FONT_T, "KEY NOTE ENV ACC LFO SLD REC UNDO OCT-+K4 LEN", C_DIM);
    cv_blit(0, 132);
}

/* the preset list: 8 rows of the 32 slots around the cursor; the one loaded in colour, the cursor lit */
static void draw_list(void)
{
    int32_t top = ui.list_cur - 3, r, band;
    char t[24];
    if (top < 0)
        top = 0;
    if (top > NPRESETS - 8)
        top = NPRESETS - 8;
    for (band = 0; band < 2; band++) {
        cv_begin(240, band ? 124 : 84, C_BLACK);   /* the whole area: 32 .. 240 */
        for (r = band ? 4 : 0; r < (band ? 8 : 4); r++) {
            int32_t i = top + r, y = (r - (band ? 4 : 0)) * 20 + (band ? 0 : 4);
            int cur = i == ui.list_cur;
            if (cur)
                cv_rect(4, y, 232, 19, RGB(0x22, 0x25, 0x2B));
            t[0] = (char)('0' + (i + 1) / 10);
            t[1] = (char)('0' + (i + 1) % 10);
            t[2] = 0;
            cv_text(10, y + 2, &FONT_B, t, cur ? C_WHITE : C_DIM);
            if (presets[i].used) {
                cv_text(40, y + 2, &FONT_B, presets[i].name, i == cur_preset ? C_HI : cur ? C_WHITE : C_GRAY);
                if (i == pend_preset)          /* chosen, on at the end of the pattern */
                    cv_text(196, y + 3, &FONT_XS, "NEXT", AK_AMBER);
            } else
                cv_text(40, y + 3, &FONT_XS, "- EMPTY -", C_DIM);
        }
        if (band) {
            cv_text(4, 84, &FONT_T, "PRESETS MOVE  SEL / WHITE KEYS LOAD NOW", C_DIM);
            cv_text(4, 94, &FONT_T, "ENV x2 DELETE  SAVE HERE  HOME CLOSE", C_DIM);
        }
        cv_blit(0, band ? 116 : 32);
    }
}

/* OPTIONS: the items, 8 on view, the section's name over the first of each */
static void draw_options(void)
{
    int32_t top = ui.opt_cur - 3, r, band;
    char t[24];
    if (top < 0)
        top = 0;
    if (top > OP_N - 8)
        top = OP_N - 8;
    for (band = 0; band < 2; band++) {
        cv_begin(240, band ? 124 : 84, C_BLACK);
        for (r = band ? 4 : 0; r < (band ? 8 : 4); r++) {
            int32_t i = top + r, y = (r - (band ? 4 : 0)) * 20 + (band ? 0 : 4);
            int cur = i == ui.opt_cur;
            if (cur)
                cv_rect(4, y, 232, 19, RGB(0x22, 0x25, 0x2B));
            if (OPT_SECTION[i])
                cv_rect(4, y, 232, 1, C_LINE);
            cv_text(10, y + 4, &FONT_XS, OPT_LABEL[i], cur ? C_WHITE : C_GRAY);
            opt_value_text(i, t);
            cv_text(230 - text_w(&FONT_XS, t), y + 4, &FONT_XS, t, cur ? C_HI : C_AMB);
        }
        if (band) {
            const char *sec = 0;
            int32_t i;
            for (i = ui.opt_cur; i >= 0 && !sec; i--)
                sec = OPT_SECTION[i];
            cv_text(4, 84, &FONT_T, sec, C_LOGO);
            cv_text(4, 96, &FONT_T, "SEL ITEM  K1-K4 VALUE  HOME CLOSE", C_DIM);
        }
        cv_blit(0, band ? 116 : 32);
    }
}

/* the SAVE screen (as on the FMini-1): slot, OVERWRITE or EMPTY, the name; then OVERWRITE? NO / YES */
static void draw_save(void)
{
    char t[24];
    int32_t band, x;
    int used = presets[ui.save_slot].used;
    for (band = 0; band < 2; band++) {
        cv_begin(240, band ? 124 : 84, C_BLACK);
        cv_rect(4, 0, 2, band ? 120 : 84, C_LOGO);   /* a frame down the sides */
        cv_rect(234, 0, 2, band ? 120 : 84, C_LOGO);
        if (band)
            cv_rect(4, 118, 232, 2, C_LOGO);
        else
            cv_rect(4, 0, 232, 2, C_LOGO);
        if (ui.save == 1 && !band) {
            t[0] = (char)('0' + (ui.save_slot + 1) / 100);
            t[1] = (char)('0' + (ui.save_slot + 1) / 10 % 10);
            t[2] = (char)('0' + (ui.save_slot + 1) % 10);
            t[3] = 0;
            cv_text(120 - text_w(&FONT_B, "SAVE PRESET") / 2, 8, &FONT_B, "SAVE PRESET", C_WHITE);
            x = cv_text(18, 40, &FONT_B, t, C_WHITE);
            cv_text(x + 12, 44, &FONT_XS, used ? "OVERWRITE" : "EMPTY", used ? AK_AMBER : C_GRAY);
        } else if (ui.save == 1) {
            cv_text(120 - text_w(&FONT_B, ui.save_name) / 2, 0, &FONT_B, ui.save_name, C_HI);
            cv_text(16, 40, &FONT_T, "PRESETS  SLOT", C_GRAY);
            cv_text(130, 40, &FONT_T, "SELECT  NAME", C_GRAY);
            cv_text(16, 60, &FONT_T, "SAVE = NEXT", C_GRAY);
            cv_text(130, 60, &FONT_T, "OTHER = CANCEL", C_GRAY);
        } else if (!band) {
            t[0] = (char)('0' + (ui.save_slot + 1) / 100);
            t[1] = (char)('0' + (ui.save_slot + 1) / 10 % 10);
            t[2] = (char)('0' + (ui.save_slot + 1) % 10);
            t[3] = ' ';
            t[4] = 0;
            text_cat(t, presets[ui.save_slot].name);
            cv_text(120 - text_w(&FONT_B, "OVERWRITE?") / 2, 12, &FONT_B, "OVERWRITE?", C_WHITE);
            cv_text(120 - text_w(&FONT_XS, t) / 2, 50, &FONT_XS, t, C_GRAY);
        } else {
            int32_t i;
            for (i = 0; i < 2; i++) {          /* NO / YES: the chosen one filled */
                int on = i == ui.save_yes;
                int32_t bx = 22 + i * 104;
                const char *w = i ? "YES" : "NO";
                cv_rect(bx, 0, 92, 44, on ? C_LOGO : C_LINE);
                if (!on)
                    cv_rect(bx + 2, 2, 88, 40, C_BLACK);
                cv_text(bx + 46 - text_w(&FONT_B, w) / 2, 12, &FONT_B, w, C_WHITE);
            }
            cv_text(16, 60, &FONT_T, "TURN  NO / YES", C_GRAY);
            cv_text(130, 60, &FONT_T, "SAVE = OK", C_GRAY);
        }
        cv_blit(0, band ? 116 : 32);
    }
}

/* the battery, top right of the header: 3 bars (amber when empty), blue when USB powers the FM-1, none when not
 * read yet (or the web emulator's). Returns where the header's right-aligned text ends, left of it */
static int32_t draw_battery(int b)
{
    int32_t i;
    uint16_t c = b == 4 ? C_LOGO : b == 0 ? AK_AMBER : C_HI;
    if (b < 0)
        return 232;
    cv_rect(213, 10, 20, 12, c);
    cv_rect(214, 11, 18, 10, C_BLACK);
    cv_rect(233, 13, 2, 6, c);
    for (i = 0; i < (b == 4 ? 3 : b); i++)
        cv_rect(216 + 5 * i, 13, 4, 6, c);       /* 2 px of black around them, as above and below */
    return 206;
}

/* ------------------------------------------------------------------ dials --- */
/* a pixel of colour c over what is on the canvas, a (0..255) of it */
static void px_blend(int32_t x, int32_t y, uint16_t c, uint32_t a)
{
    uint16_t *p;
    uint32_t bg, r, g, b;
    y += cv_oy;
    if (a == 0u || (uint32_t)x >= cv_w || y < cv_y0 || y >= cv_y1)
        return;
    p = &cv_px[(uint32_t)y * cv_w + (uint32_t)x];
    if (a >= 255u) {
        *p = swap16(c);
        return;
    }
    bg = swap16(*p);
    r = ((c >> 11) * a + (bg >> 11) * (255u - a)) / 255u;
    g = (((c >> 5) & 63u) * a + ((bg >> 5) & 63u) * (255u - a)) / 255u;
    b = ((c & 31u) * a + (bg & 31u) * (255u - a)) / 255u;
    *p = swap16((uint16_t)(r << 11 | g << 5 | b));
}
static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
static float fast_atan2(float y, float x)      /* |error| < 0.002 rad: enough for a pixel */
{
    float ax = x < 0.0f ? -x : x, ay = y < 0.0f ? -y : y, mx = ax > ay ? ax : ay, a, s, r;
    if (mx == 0.0f)
        return 0.0f;
    a = (ax < ay ? ax : ay) / mx;
    s = a * a;
    r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax)
        r = 1.57079637f - r;
    if (x < 0.0f)
        r = 3.14159274f - r;
    return y < 0.0f ? -r : r;
}
/* a dial as on a hardware panel: a 270-degree track with the value lit in col, the cap and its pointer.
 * (cx, cy) the centre, R the track's outer radius; anti-aliased pixel by pixel */
#define DIAL_SWEEP 4.71238898f                 /* 270 degrees, the gap at the bottom */
static void draw_dial(float cx, float cy, float R, float v, uint16_t col)
{
    const float RIN = R - 4.0f, RB = R - 8.0f, HALF = DIAL_SWEEP * 0.5f;
    const uint16_t CAP = RGB(0x2A, 0x2E, 0x36), RIM = RGB(0x3C, 0x42, 0x4C), PTR = RGB(0xF2, 0xF4, 0xF8);
    float tv = clamp01(v) * DIAL_SWEEP, pa = tv - HALF;
    float ux = fm_sinf(pa), uy = -fm_cosf(pa), p0 = RB * 0.30f, p1 = RB - 2.0f;
    int32_t x, y, y0 = (int32_t)(cy - R - 1.0f), y1 = (int32_t)(cy + R + 2.0f);
    /* row by row: the work a pixel only on the edges and the track; the cap's inside filled in one run */
    for (y = y0; y < y1; y++) {
        float dy = (float)y + 0.5f - cy, dy2 = dy * dy, ho2 = (R + 1.0f) * (R + 1.0f) - dy2, ho, hi, hc;
        int32_t xo0, xo1, xi0, xi1;
        if (!(y & 3)) hbf_breathe();           /* fm1-dock (take.py) */
        if (ho2 <= 0.0f)
            continue;
        ho = fm_sqrtf(ho2);
        xo0 = (int32_t)(cx - ho);
        xo1 = (int32_t)(cx + ho) + 1;
        hi = (RIN - 1.0f) * (RIN - 1.0f) - dy2 > 0.0f ? fm_sqrtf((RIN - 1.0f) * (RIN - 1.0f) - dy2) : -1.0f;
        xi0 = hi >= 0.0f ? (int32_t)(cx - hi) + 1 : xo1;   /* inside the track: none of it on this row */
        xi1 = hi >= 0.0f ? (int32_t)(cx + hi) : xo1;
        for (x = xo0; x < xo1; x++) {          /* the track: its two runs on this row */
            float dx, d, cov, o;
            if (x == xi0 && xi1 > xi0) {
                x = xi1 - 1;
                continue;
            }
            dx = (float)x + 0.5f - cx;
            d = fm_sqrtf(dx * dx + dy2);
            cov = clamp01(d - (RIN - 0.5f));
            o = clamp01(R + 0.5f - d);
            cov = cov < o ? cov : o;
            if (cov > 0.0f) {
                float a = fast_atan2(dx, -dy), t = a + HALF, ends = clamp01((HALF - (a < 0.0f ? -a : a)) * d + 0.5f),
                      lit = clamp01((tv - t) * d + 0.5f);
                cov *= ends;
                if (cov > 0.0f) {
                    px_blend(x, y, C_LINE, (uint32_t)(cov * 255.0f));
                    px_blend(x, y, col, (uint32_t)(cov * lit * 255.0f));
                }
            }
        }
        if (RB + 1.0f > (dy < 0.0f ? -dy : dy)) {   /* the cap: its edge pixels blended, the rest one run */
            int32_t c0, c1;
            hc = fm_sqrtf((RB + 1.0f) * (RB + 1.0f) - dy2);
            c0 = (int32_t)(cx - hc);
            c1 = (int32_t)(cx + hc) + 1;
            hi = (RB - 1.5f) * (RB - 1.5f) - dy2 > 0.0f ? fm_sqrtf((RB - 1.5f) * (RB - 1.5f) - dy2) : -1.0f;
            for (x = c0; x < c1; x++) {
                float dx, d;
                if (hi >= 0.0f && x == (int32_t)(cx - hi) + 1) {
                    int32_t e = (int32_t)(cx + hi);
                    cv_rect(x, y, e - x, 1, CAP);
                    x = e - 1;
                    continue;
                }
                dx = (float)x + 0.5f - cx;
                d = fm_sqrtf(dx * dx + dy2);
                px_blend(x, y, RIM, (uint32_t)(clamp01(RB + 0.5f - d) * 255.0f));
                px_blend(x, y, CAP, (uint32_t)(clamp01(RB - 0.5f - d) * 255.0f));
            }
        }
    }
    {                                          /* the pointer: anti-aliased, over its own small box */
        float ax = cx + ux * p0, ay = cy + uy * p0, bx = cx + ux * p1, by = cy + uy * p1;
        int32_t xa = (int32_t)((ax < bx ? ax : bx) - 2.0f), xb = (int32_t)((ax > bx ? ax : bx) + 2.0f),
                ya = (int32_t)((ay < by ? ay : by) - 2.0f), yb = (int32_t)((ay > by ? ay : by) + 2.0f);
        for (y = ya; y <= yb; y++)
            for (x = xa; x <= xb; x++) {
                float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy, t = dx * ux + dy * uy, ex, ey;
                t = t < p0 ? p0 : t > p1 ? p1 : t;
                ex = dx - t * ux;
                ey = dy - t * uy;
                px_blend(x, y, PTR, (uint32_t)(clamp01(1.8f - fm_sqrtf(ex * ex + ey * ey)) * 255.0f));
            }
    }
}
/* the value under a dial: the body face if it fits the column, the small one if not */
static void dial_label(int32_t cx, int32_t y, const char *s, uint16_t c, const felucca_font_t *f, int32_t wmax)
{
    int32_t w = text_w(f, s);
    if (w > wmax && f != &FONT_XS) {
        f = &FONT_XS;
        w = text_w(f, s);
    }
    cv_text(cx - w / 2, y, f, s, c);
}

/* ------------------------------------------------------------- the ride --- */
/* the band over the dials: a ride in the mountains for the acid days (our own drawing, after the idea of Bicycle Day,
 * 1943). The road scrolls and the rider pedals at the sequencer's tempo (half a turn of the cranks a beat); stopped,
 * all stands. Drawn whole each frame into a 240 x ANIM_H canvas */
#define ANIM_Y 32
#define ANIM_H 80
#define ANIM_MS 100u                           /* 10 frames a second while it moves */
static float anim_beats;                       /* the ride so far, in beats */
static float fracf(float v) { return v - (float)(int32_t)v - (v < 0.0f && v != (float)(int32_t)v ? -1.0f : 0.0f); }
static uint16_t mix565(uint16_t a, uint16_t b, float t)   /* a .. b, t 0..1 */
{
    uint32_t k = (uint32_t)(clamp01(t) * 255.0f);
    uint32_t r = ((a >> 11) * (255u - k) + (b >> 11) * k) / 255u, g = (((a >> 5) & 63u) * (255u - k) + ((b >> 5) & 63u) * k) / 255u,
             bl = ((a & 31u) * (255u - k) + (b & 31u) * k) / 255u;
    return (uint16_t)(r << 11 | g << 5 | bl);
}
/* the ride's shapes, cheap: whole pixels in horizontal runs, a square root a row at most (no blending): the FM-1 draws
 * the band 15 times a second with the sound running */
static int32_t rd_round(float v) { return (int32_t)(v < 0.0f ? v - 0.5f : v + 0.5f); }
static void rd_disc(float cx, float cy, float r, uint16_t c)   /* filled */
{
    int32_t y, y0 = rd_round(cy - r), y1 = rd_round(cy + r);
    if (r < 1.0f) {
        cv_pset(rd_round(cx - 0.5f), rd_round(cy - 0.5f), c);
        return;
    }
    for (y = y0; y < y1; y++) {
        float dy = (float)y + 0.5f - cy, h2 = r * r - dy * dy, hw;
        int32_t xa, xb;
        if (h2 <= 0.0f)
            continue;
        hw = fm_sqrtf(h2);
        xa = rd_round(cx - hw);
        xb = rd_round(cx + hw);
        cv_rect(xa, y, xb - xa, 1, c);
    }
}
static void rd_ring(float cx, float cy, float r, float w, uint16_t c)   /* a ring w wide around radius r */
{
    float ro = r + w * 0.5f, ri = r - w * 0.5f;
    int32_t y, y0 = rd_round(cy - ro), y1 = rd_round(cy + ro);
    for (y = y0; y < y1; y++) {
        float dy = (float)y + 0.5f - cy, o2 = ro * ro - dy * dy, i2 = ri * ri - dy * dy, ho, hi;
        if (o2 <= 0.0f)
            continue;
        ho = fm_sqrtf(o2);
        if (i2 <= 0.0f) {                      /* the top and bottom: one run */
            cv_rect(rd_round(cx - ho), y, rd_round(cx + ho) - rd_round(cx - ho), 1, c);
            continue;
        }
        hi = fm_sqrtf(i2);
        cv_rect(rd_round(cx - ho), y, rd_round(cx - hi) - rd_round(cx - ho), 1, c);
        cv_rect(rd_round(cx + hi), y, rd_round(cx + ho) - rd_round(cx + hi), 1, c);
    }
}
static void rd_stroke(float x0, float y0, float x1, float y1, float w, uint16_t c)   /* a line w wide */
{
    int32_t ax = rd_round(x0), ay = rd_round(y0), bx = rd_round(x1), by = rd_round(y1), t = rd_round(w), o;
    int32_t dx = bx > ax ? bx - ax : ax - bx, dy = by > ay ? ay - by : by - ay, sx = ax < bx ? 1 : -1, sy = ay < by ? 1 : -1,
            err = dx + dy, guard = 600;
    if (t < 1)
        t = 1;
    o = t / 2;
    while (guard--) {                          /* Bresenham, a t x t square a step */
        int32_t e2 = 2 * err;
        if (t == 1)
            cv_pset(ax, ay, c);
        else
            cv_rect(ax - o, ay - o, t, t, c);
        if (ax == bx && ay == by)
            break;
        if (e2 >= dy) {
            err += dy;
            ax += sx;
        }
        if (e2 <= dx) {
            err += dx;
            ay += sy;
        }
    }
}
/* the biomes, one after another as the ride goes on: mountains, desert, beach, city. Each layer takes its biome from
 * its own world position (BIOME_LEN px of the far layer, longer for the nearer ones in step with their speed), so a
 * seam crosses the screen as one edge in depth; a biome lasts about 16 bars */
enum { BI_MOUNTAIN, BI_TAIGA, BI_TUNDRA, BI_FOREST, BI_PRAIRIE, BI_MEDIT, BI_DESERT, BI_SAVANNA, BI_JUNGLE, BI_RIVER,
       BI_BEACH, BI_CITY, NBIOMES };
#define BIOME_LEN 400.0f                       /* the far layer's world px a biome */
#define BIOME_ROUND ((float)NBIOMES * BIOME_LEN / (0.2f * 32.0f))   /* beats: one round of the biomes */
#define RIDE_CYCLE (4.0f * BIOME_ROUND)        /* where the ride wraps */
static uint32_t rd_hash(int32_t n)
{
    uint32_t h = (uint32_t)n * 2654435761u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}
static int biome_at(float u, float len)
{
    float f = u / len;
    int32_t i = (int32_t)f - (f < 0.0f ? 1 : 0);
    return (int)(((i % NBIOMES) + NBIOMES) % NBIOMES);
}
/* a leg from the hip to the foot on its pedal: the knee where two links of l meet, ahead of the rider */
static void rd_leg_thin(float hx, float hy, float fx, float fy, float l, float w, uint16_t c)
{
    float dx = fx - hx, dy = fy - hy, d = fm_sqrtf(dx * dx + dy * dy), a, kx, ky;
    if (d > 2.0f * l - 0.01f)
        d = 2.0f * l - 0.01f;
    a = fm_sqrtf(l * l - d * d * 0.25f) / (d > 0.0f ? d : 1.0f);
    kx = hx + dx * 0.5f + dy * a;              /* the perpendicular that points forward (+x) */
    ky = hy + dy * 0.5f - dx * a;
    if (kx < hx + dx * 0.5f) {
        kx = hx + dx * 0.5f - dy * a;
        ky = hy + dy * 0.5f + dx * a;
    }
    rd_stroke(hx, hy, kx, ky, w, c);
    rd_stroke(kx, ky, fx, fy, w, c);
}
static float rd_hill(float u, float p1, float p2)  /* jagged peaks: two triangle waves, 0..1 */
{
    float a = fracf(u / p1), b = fracf(u / p2);
    a = a < 0.5f ? a * 2.0f : 2.0f - a * 2.0f;
    b = b < 0.5f ? b * 2.0f : 2.0f - b * 2.0f;
    return a * 0.65f + b * 0.35f;
}
static uint16_t ride_sl, ride_sr;           /* the sky's two colours in the last frame drawn */
static void draw_ride_at(int32_t at_y, float bike_x, int with_oct)
{
    /* the sky of each biome, left and right, and whether it is night (moon and stars) */
    static const uint16_t SKY_L[NBIOMES] = {RGB(0x1C, 0x3A, 0xA8), RGB(0x4A, 0x78, 0xA8), RGB(0x0C, 0x18, 0x38), RGB(0x6A, 0xA8, 0xD8),
                                            RGB(0x58, 0xB0, 0xF0), RGB(0x2E, 0x8C, 0xE0), RGB(0xE8, 0x7A, 0x34), RGB(0xF0, 0x6A, 0x28),
                                            RGB(0x3A, 0x9A, 0xA0), RGB(0x6C, 0xC0, 0xF0), RGB(0x34, 0xA8, 0xE6), RGB(0x24, 0x0E, 0x48)},
                          SKY_R[NBIOMES] = {RGB(0xC8, 0x24, 0x3A), RGB(0xB8, 0xD0, 0xE0), RGB(0x1E, 0x40, 0x60), RGB(0xF0, 0xC0, 0x80),
                                            RGB(0xC8, 0xE8, 0xFF), RGB(0xFF, 0xE6, 0xA0), RGB(0xFF, 0xD2, 0x6E), RGB(0xFF, 0xC0, 0x40),
                                            RGB(0xB4, 0xE0, 0xA0), RGB(0xD8, 0xF0, 0xFF), RGB(0xA4, 0xE4, 0xFF), RGB(0xC8, 0x2A, 0x8C)};
    static const uint8_t NIGHT[NBIOMES] = {1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const uint16_t YEL = RGB(0xFF, 0xD8, 0x2A), SNOW = RGB(0xF0, 0xF4, 0xFF), ROAD = RGB(0x26, 0x28, 0x2E),
                   INK = RGB(0x10, 0x10, 0x14),
                   BIKE = RGB(0x10, 0x10, 0x14);
    const float GY = 70.0f;
    float s = anim_beats * 32.0f, crank = anim_beats * 3.14159274f;
    float sf = s * 0.2f, sn = s * 0.5f, lenn = BIOME_LEN * 2.5f;   /* the far and near layers' scroll; near's biome length */
    int32_t x, y, k, sky_b;
    uint16_t sl, sr;
    char t[16];
    cv_begin(240, ANIM_H, C_BLACK);
    {                                          /* the sky: the biome at the centre, blended into it as it arrives */
        float f = (120.0f + sf) / BIOME_LEN, fr = fracf(f), bl = clamp01(fr / 0.15f);
        int b = biome_at(120.0f + sf, BIOME_LEN), pb = (b + NBIOMES - 1) % NBIOMES;
        sl = mix565(SKY_L[pb], SKY_L[b], bl);
        sr = mix565(SKY_R[pb], SKY_R[b], bl);
        ride_sl = sl;                          /* (for the intro's sky above the band) */
        ride_sr = sr;
        sky_b = bl < 0.5f ? pb : b;
    }
    for (x = 0; x < 240; x++)
        cv_rect(x, 0, 1, ANIM_H, mix565(sl, sr, ((float)x - 95.0f) / 50.0f));
    if (NIGHT[sky_b]) {
        for (k = 0; k < 7; k++) {              /* stars that blink, the moon */
            static const uint8_t SX[7] = {48, 70, 12, 88, 60, 34, 100}, SY[7] = {8, 20, 30, 10, 34, 24, 28};
            if (fracf(anim_beats * 0.25f + (float)k * 0.37f) < 0.8f)
                rd_disc((float)SX[k], (float)SY[k], 0.9f, SNOW);
        }
        rd_disc(22.0f, 15.0f, 9.0f, YEL);
        rd_disc(26.5f, 12.5f, 8.0f, sl);
    }
    if (sky_b == BI_TUNDRA)                    /* the northern lights: a green curtain rippling */
        for (x = 40; x < 190; x++) {
            float c = 12.0f + 5.0f * fm_sinf((float)x * 0.05f + anim_beats * 0.4f) + 2.0f * fm_sinf((float)x * 0.13f - anim_beats * 0.7f),
                  e = clamp01(((float)x - 40.0f) / 30.0f) * clamp01((190.0f - (float)x) / 30.0f);
            for (y = 0; y < 16; y++)
                px_blend(x, (int32_t)c + y, y < 4 ? RGB(0x9A, 0xFF, 0xC8) : RGB(0x3C, 0xE0, 0x8A),
                         (uint32_t)(e * (1.0f - (float)y / 16.0f) * 170.0f));
        }
    for (k = 0; k < 10; k++) {                 /* the sun: an acid smiley, its rays turning */
        float a = (float)k * 0.62831853f + anim_beats * 0.2f;
        rd_stroke(212.0f + 12.0f * fm_cosf(a), 17.0f + 12.0f * fm_sinf(a), 212.0f + 16.0f * fm_cosf(a), 17.0f + 16.0f * fm_sinf(a), 1.6f, YEL);
    }
    rd_disc(212.0f, 17.0f, 9.5f, YEL);
    rd_disc(209.0f, 14.5f, 1.2f, INK);
    rd_disc(215.0f, 14.5f, 1.2f, INK);
    for (k = 0; k <= 8; k++) {
        float a = 0.45f + (float)k * 0.28f;
        rd_disc(212.0f + 5.5f * fm_cosf(a), 17.0f + 5.5f * fm_sinf(a), 0.8f, INK);
    }
    for (x = 0; x < 240; x++) {                /* the far layer (a fifth of the road's speed) */
        if (!(x & 31)) hbf_breathe();          /* fm1-dock (take.py) */
        float u = (float)x + sf;
        int32_t top, ux = (int32_t)u, cell;
        uint32_t h;
        switch (biome_at(u, BIOME_LEN)) {
        case BI_MOUNTAIN:                      /* peaks, snow on their tops */
            top = (int32_t)(54.0f - 40.0f * rd_hill(u, 97.0f, 41.0f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x3A, 0x8C, 0x52));
            if (top < 30)
                cv_rect(x, top, 1, (30 - top) / 2 + 2, SNOW);
            break;
        case BI_TAIGA:                         /* a ridge of firs: teeth on a long swell */
            top = (int32_t)(40.0f + 6.0f * fm_sinf(u * 0.02f) + 9.0f * rd_hill(u, 9.0f, 13.0f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x1E, 0x4A, 0x3E));
            break;
        case BI_TUNDRA:                        /* low snowfields */
            top = (int32_t)(50.0f + 3.0f * fm_sinf(u * 0.03f) + 2.0f * fm_sinf(u * 0.07f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xB8, 0xC8, 0xDC));
            break;
        case BI_FOREST: {                      /* autumn crowns, a colour each */
            static const uint16_t AUT[4] = {RGB(0xE0, 0x6A, 0x1E), RGB(0xC8, 0x34, 0x22), RGB(0xF0, 0xB0, 0x2A), RGB(0x9A, 0x5A, 0x1E)};
            float f;
            cell = ux / 11 - (u < 0.0f ? 1 : 0);
            h = rd_hash(cell);
            f = fracf(u / 11.0f) - 0.5f;
            top = 38 + (int32_t)(h % 7u) + (int32_t)(28.0f * f * f);
            cv_rect(x, top, 1, ANIM_H - top, AUT[h >> 8 & 3u]);
            break;
        }
        case BI_PRAIRIE:                       /* rolling grass to the horizon */
            top = (int32_t)(50.0f + 4.0f * fm_sinf(u * 0.02f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x8C, 0xC0, 0x60));
            break;
        case BI_MEDIT:                         /* olive hills, a white village here and there */
            top = (int32_t)(52.0f - 14.0f * rd_hill(u, 151.0f, 67.0f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x7A, 0x96, 0x4E));
            cell = ux / 30 - (u < 0.0f ? 1 : 0);
            h = rd_hash(cell * 5 + 1);
            if ((h & 3u) == 0u) {
                int32_t cx = ux - cell * 30;
                if (cx >= 10 && cx < 18) {
                    cv_rect(x, top - 6, 1, 6, RGB(0xF4, 0xF0, 0xE6));
                    cv_rect(x, top - 8, 1, 2, RGB(0xC0, 0x5A, 0x34));
                }
            }
            break;
        case BI_DESERT: {                      /* mesas: flat tops, a darker band under them */
            float hh = rd_hill(u, 131.0f, 57.0f);
            top = (int32_t)(56.0f - 26.0f * (hh > 0.6f ? 1.0f : hh / 0.6f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xB8, 0x5C, 0x3A));
            cv_rect(x, top + 5, 1, 3, RGB(0x94, 0x44, 0x2C));
            break;
        }
        case BI_SAVANNA:                       /* a far plain, a lone hill */
            top = (int32_t)(52.0f - 8.0f * clamp01(1.0f - fracf(u / 190.0f) * 4.0f) * fm_sinf(fracf(u / 190.0f) * 12.566f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xA8, 0x88, 0x48));
            break;
        case BI_JUNGLE: {                      /* a high wall of canopy */
            float f;
            cell = ux / 13 - (u < 0.0f ? 1 : 0);
            h = rd_hash(cell);
            f = fracf(u / 13.0f) - 0.5f;
            top = 26 + (int32_t)(h % 10u) + (int32_t)(32.0f * f * f);
            cv_rect(x, top, 1, ANIM_H - top, (h & 256u) ? RGB(0x1E, 0x6A, 0x3A) : RGB(0x16, 0x56, 0x30));
            break;
        }
        case BI_RIVER:                         /* the far bank's woods */
            top = (int32_t)(46.0f + 2.0f * fm_sinf(u * 0.05f) + 3.0f * rd_hill(u, 7.0f, 11.0f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x3A, 0x8A, 0x4A));
            break;
        case BI_BEACH:                         /* the sea to the horizon, glints drifting */
            top = 46;
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x1E, 0x6E, 0xC8));
            for (y = top + 3; y < 60; y += 4)
                if ((rd_hash(ux / 6 * 31 + y + (int32_t)(anim_beats * 2.0f)) & 7u) == 0u)
                    cv_pset(x, y, RGB(0xC8, 0xEC, 0xFF));
            break;
        default: {                             /* the city: towers by the cell, lit windows */
            int32_t cx;
            cell = ux / 14 - (u < 0.0f ? 1 : 0);
            cx = ux - cell * 14;
            h = rd_hash(cell);
            top = 16 + (int32_t)(h % 30u);
            if (cx < 12) {
                cv_rect(x, top, 1, ANIM_H - top, RGB(0x2A, 0x1C, 0x46));
                if ((cx & 3) == 2)
                    for (y = top + 3; y < 62; y += 4)
                        if ((rd_hash(cell * 97 + y) & 3u) == 0u)
                            cv_rect(x, y, 1, 2, (h & 16u) ? RGB(0xFF, 0xD8, 0x6A) : RGB(0x5D, 0xE8, 0xFF));
            }
            break;
        }
        }
    }
    for (x = 0; x < 240; x++) {                /* the near layer (half the road's speed) */
        if (!(x & 31)) hbf_breathe();          /* fm1-dock (take.py) */
        float u = (float)x + sn;
        int32_t top, ux = (int32_t)u;
        uint32_t h = rd_hash(ux);
        switch (biome_at(u, lenn)) {
        case BI_MOUNTAIN:                      /* green hills, dotted like a sheet of blotter */
            top = (int32_t)(56.0f + 4.0f * fm_sinf(u * 0.045f) + 2.5f * fm_sinf(u * 0.11f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x2E, 0xB0, 0x4E));
            if (((ux % 8) + 8) % 8 == 0)
                for (y = top + 3; y < (int32_t)GY; y += 6)
                    cv_pset(x, y, RGB(0x24, 0x90, 0x40));
            break;
        case BI_TAIGA:                         /* snow on the ground */
        case BI_TUNDRA:
            top = (int32_t)(60.0f + 2.0f * fm_sinf(u * 0.04f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xEC, 0xF2, 0xFA));
            if ((h & 15u) == 0u)               /* moss and stones showing */
                cv_rect(x, top + 3 + (int32_t)(h >> 8 & 3u), 2, 1, RGB(0x8A, 0x98, 0x88));
            break;
        case BI_FOREST:                        /* leaf litter */
            top = (int32_t)(60.0f + 1.5f * fm_sinf(u * 0.06f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x6A, 0x5A, 0x2E));
            if ((h & 3u) == 0u)
                cv_pset(x, top + 2 + (int32_t)(h >> 4 & 7u), (h & 64u) ? RGB(0xE0, 0x6A, 0x1E) : RGB(0xF0, 0xB0, 0x2A));
            break;
        case BI_PRAIRIE:                       /* tall grass, a few flowers */
            top = 60;
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x6C, 0xB0, 0x40));
            cv_rect(x, top - 1 - (int32_t)(h & 3u), 1, 1 + (int32_t)(h & 3u), RGB(0x6C, 0xB0, 0x40));
            if ((h & 31u) == 0u)
                cv_pset(x, top - 3, (h & 32u) ? RGB(0xFF, 0xE0, 0x40) : RGB(0xF0, 0x50, 0x60));
            break;
        case BI_MEDIT:                         /* dry ochre ground, scrub */
            top = 61;
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xC8, 0xA8, 0x6C));
            if ((h & 7u) == 0u)
                cv_rect(x, top - 2, 1, 3, RGB(0x6A, 0x7A, 0x3E));
            break;
        case BI_DESERT:                        /* dunes */
            top = (int32_t)(58.0f + 4.0f * fm_sinf(u * 0.03f) + 1.5f * fm_sinf(u * 0.09f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xE8, 0xB8, 0x72));
            cv_rect(x, top, 1, 1, RGB(0xF6, 0xD6, 0x9A));
            break;
        case BI_SAVANNA:                       /* golden grass */
            top = 60;
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xD8, 0xA8, 0x48));
            cv_rect(x, top - 1 - (int32_t)(h & 3u), 1, 1 + (int32_t)(h & 3u), RGB(0xC8, 0x94, 0x38));
            break;
        case BI_JUNGLE:                        /* the undergrowth, leaves catching the light */
            top = (int32_t)(57.0f + 2.0f * fm_sinf(u * 0.08f));
            cv_rect(x, top, 1, ANIM_H - top, RGB(0x2A, 0x84, 0x36));
            if ((h & 7u) == 0u)
                cv_rect(x, top + 2 + (int32_t)(h >> 5 & 7u), 2, 1, RGB(0x5A, 0xC0, 0x4E));
            break;
        case BI_RIVER:                         /* the water by the road, ripples drifting; a grass verge */
            cv_rect(x, 58, 1, 10, RGB(0x3C, 0x8C, 0xD0));
            if ((rd_hash(ux / 5 * 13 + (int32_t)(anim_beats * 2.0f)) & 7u) == 0u)
                cv_rect(x, 60 + (int32_t)(h & 3u) * 2, 1, 1, RGB(0xC8, 0xEC, 0xFF));
            cv_rect(x, 68, 1, 2, RGB(0x4A, 0xA0, 0x40));
            break;
        case BI_BEACH:                         /* the sand and the foam's edge */
            top = (int32_t)(61.0f + 1.5f * fm_sinf(u * 0.05f + anim_beats));
            cv_rect(x, top - 1, 1, 1, SNOW);
            cv_rect(x, top, 1, ANIM_H - top, RGB(0xF0, 0xDC, 0xA0));
            break;
        default:                               /* the pavement */
            cv_rect(x, 62, 1, ANIM_H - 62, RGB(0x3A, 0x3C, 0x48));
            if ((ux & 15) == 0)
                cv_rect(x, 62, 1, ANIM_H - 62, RGB(0x2A, 0x2C, 0x36));
            break;
        }
    }
    {                                          /* the near layer's things, a cell of 64 px */
        int32_t c0 = (int32_t)(sn / 64.0f) - 1, c;
        const uint16_t TRUNK = RGB(0x7A, 0x50, 0x2E);
        for (c = c0; c <= c0 + 5; c++) {
            uint32_t h = rd_hash(c * 7 + 3);
            float ox = (float)c * 64.0f + (float)(h % 40u), px = ox - sn, sw = 1.5f * fm_sinf(anim_beats * 1.5707963f);
            if ((h & 0x300u) == 0u)
                continue;                      /* a quarter of the cells empty */
            switch (biome_at(ox, lenn)) {
            case BI_TAIGA:                     /* a fir, snow on its tiers */
                rd_stroke(px, 64.0f, px, 58.0f, 2.0f, TRUNK);
                for (k = 0; k < 3; k++) {
                    float ty = 34.0f + (float)k * 7.0f, hw = 4.0f + (float)k * 2.5f;
                    int32_t yy;
                    for (yy = 0; yy < 10; yy++)
                        cv_rect((int32_t)(px - hw * (float)yy / 10.0f), (int32_t)ty + yy, (int32_t)(2.0f * hw * (float)yy / 10.0f) + 1, 1,
                                yy < 2 ? SNOW : RGB(0x1E, 0x5A, 0x3E));
                }
                break;
            case BI_TUNDRA:                    /* a boulder with a cap of snow */
                rd_disc(px, 61.0f, 4.0f, RGB(0x6A, 0x70, 0x7A));
                rd_disc(px - 0.5f, 58.5f, 2.5f, SNOW);
                break;
            case BI_FOREST: {                  /* a broadleaf in autumn */
                static const uint16_t AUT[3] = {RGB(0xE0, 0x6A, 0x1E), RGB(0xC8, 0x34, 0x22), RGB(0xF0, 0xB0, 0x2A)};
                rd_stroke(px, 63.0f, px, 46.0f, 2.6f, TRUNK);
                rd_disc(px, 42.0f, 8.0f, AUT[h % 3u]);
                rd_disc(px - 5.0f, 46.0f, 5.0f, AUT[(h + 1u) % 3u]);
                rd_disc(px + 5.0f, 45.0f, 5.5f, AUT[h % 3u]);
                break;
            }
            case BI_PRAIRIE:                   /* a windmill of the old farms, its sails turning to the beat */
                if ((h & 0xC00u) == 0u) {
                    float a = anim_beats * 1.5707963f;
                    rd_stroke(px, 63.0f, px, 40.0f, 2.0f, RGB(0x8A, 0x8C, 0x94));
                    for (k = 0; k < 4; k++, a += 1.5707963f)
                        rd_stroke(px, 40.0f, px + 9.0f * fm_cosf(a), 40.0f + 9.0f * fm_sinf(a), 1.4f, RGB(0xD8, 0xDA, 0xE0));
                }
                break;
            case BI_MEDIT:                     /* a cypress, or an olive tree */
                if (h & 0x400u) {
                    rd_stroke(px, 62.0f, px, 36.0f, 5.0f, RGB(0x24, 0x4E, 0x2A));
                } else {
                    rd_stroke(px, 63.0f, px + 1.0f, 52.0f, 2.2f, TRUNK);
                    rd_disc(px, 49.0f, 5.5f, RGB(0x8A, 0xA0, 0x6A));
                    rd_disc(px + 4.0f, 51.0f, 4.0f, RGB(0x7A, 0x90, 0x5A));
                }
                break;
            case BI_DESERT:                    /* a cactus */
                rd_stroke(px, 64.0f, px, 46.0f, 4.0f, RGB(0x2E, 0x8A, 0x3C));
                rd_stroke(px - 5.0f, 52.0f, px - 5.0f, 47.0f, 3.0f, RGB(0x2E, 0x8A, 0x3C));
                rd_stroke(px - 5.0f, 54.0f, px, 54.0f, 3.0f, RGB(0x2E, 0x8A, 0x3C));
                rd_stroke(px + 5.0f, 50.0f, px + 5.0f, 45.0f, 3.0f, RGB(0x2E, 0x8A, 0x3C));
                rd_stroke(px + 5.0f, 51.0f, px, 51.0f, 3.0f, RGB(0x2E, 0x8A, 0x3C));
                break;
            case BI_SAVANNA:                   /* an acacia: a forked trunk, a flat crown */
                rd_stroke(px, 63.0f, px - 1.0f, 48.0f, 2.4f, RGB(0x4A, 0x34, 0x22));
                rd_stroke(px - 1.0f, 50.0f, px - 7.0f, 42.0f, 1.6f, RGB(0x4A, 0x34, 0x22));
                rd_stroke(px - 1.0f, 49.0f, px + 6.0f, 42.0f, 1.6f, RGB(0x4A, 0x34, 0x22));
                rd_stroke(px - 14.0f, 40.0f, px + 13.0f, 40.0f, 5.0f, RGB(0x4E, 0x6A, 0x2A));
                break;
            case BI_JUNGLE: {                  /* a giant fern, its fronds swaying */
                for (k = 0; k < 5; k++) {
                    float a = 3.5f + (float)k * 0.6f + sw * 0.05f;
                    rd_stroke(px, 60.0f, px + 14.0f * fm_cosf(a), 52.0f + 10.0f * fm_sinf(a), 3.0f, RGB(0x3A, 0xA8, 0x44));
                }
                break;
            }
            case BI_RIVER:                     /* reeds at the water's edge */
                for (k = 0; k < 4; k++) {
                    float rx0 = px + (float)k * 3.0f;
                    rd_stroke(rx0, 67.0f, rx0 + sw * 0.6f, 50.0f + (float)(k & 1) * 4.0f, 1.0f, RGB(0x5A, 0x8A, 0x3A));
                    if (k & 1)
                        rd_stroke(rx0 + sw * 0.6f, 50.0f, rx0 + sw * 0.6f, 55.0f, 2.2f, RGB(0x6A, 0x44, 0x24));
                }
                break;
            case BI_BEACH: {                   /* a palm, its fronds swaying to the beat */
                float tx = px + 6.0f + sw, ty = 30.0f;
                rd_stroke(px, 64.0f, px + 3.0f, 46.0f, 3.0f, RGB(0x8A, 0x5A, 0x32));
                rd_stroke(px + 3.0f, 46.0f, tx, ty, 2.6f, RGB(0x8A, 0x5A, 0x32));
                for (k = 0; k < 5; k++) {
                    float a = 3.4f + (float)k * 0.75f;
                    rd_stroke(tx, ty, tx + 13.0f * fm_cosf(a), ty + 4.0f + 9.0f * fm_sinf(a) * 0.6f + 6.0f, 2.2f, RGB(0x2E, 0xA0, 0x44));
                }
                break;
            }
            case BI_CITY:                      /* a street lamp, its glow */
                rd_stroke(px, 63.0f, px, 40.0f, 1.6f, RGB(0x5A, 0x5C, 0x6A));
                rd_stroke(px, 40.0f, px + 5.0f, 40.0f, 1.6f, RGB(0x5A, 0x5C, 0x6A));
                rd_disc(px + 5.0f, 42.0f, 4.0f, RGB(0x6A, 0x50, 0x6A));
                rd_disc(px + 5.0f, 42.0f, 2.0f, RGB(0xFF, 0xE8, 0x9A));
                break;
            default:
                break;
            }
        }
    }
    cv_rect(0, (int32_t)GY, 240, ANIM_H - (int32_t)GY, ROAD);   /* the road */
    {                                          /* its dashes are the pattern: a step each 8 px (the road's 32 px a beat),
                                                * the one playing under the bike, the next ones coming from the right.
                                                * A note grey, a rest a dark dash, an accent yellow, a slide cyan
                                                * reaching to the next note; a tie joins the note before */
        const acid_grid_t *g = &sq.grid;
        const uint16_t REST = RGB(0x34, 0x37, 0x3E), CYAN = RGB(0x22, 0xD3, 0xEE);
        int32_t len = seq_len(), first;
        float phase = sq.running && sq.period > 0.0f ? clamp01(sq.step_time / sq.period) : 0.0f,
              x0 = bike_x - 4.0f - phase * 8.0f;  /* where the step playing begins */
        first = -(int32_t)((x0 + 8.0f) / 8.0f) - 1;
        for (k = first; x0 + (float)k * 8.0f < 240.0f; k++) {
            int32_t i = (((int32_t)sq.step + k) % len + len) % len, nx = (i + 1) % len, dx = (int32_t)(x0 + (float)k * 8.0f), w = 6;
            uint16_t c = REST;
            if (g->gate[i]) {
                c = g->accent[i] && !g->tie[i] ? YEL : C_GRAY;
                if (g->tie[i])
                    dx -= 2, w = 8;            /* no gap: held from the note before */
                if (g->slide[i] && !g->tie[i] && g->gate[nx] && !g->tie[nx]) {
                    cv_rect(dx, (int32_t)GY + 4, 8, 2, CYAN);   /* the slide, on to the next note */
                    continue;
                }
            }
            cv_rect(dx, (int32_t)GY + 4, w, 2, c);
        }
    }
    {                                          /* the bike and its rider */
        const uint16_t SKIN = RGB(0xF4, 0xF0, 0xE8), SHIRT = RGB(0xFF, 0xD8, 0x2A);
        const float R1 = 11.0f, BX1 = bike_x;
        float rx = BX1 - 18.0f, fx = BX1 + 18.0f, wy = GY - R1, cx = BX1, cy = GY - 9.0f, sx = BX1 - 6.0f, sy = GY - 28.0f,
              hx = BX1 + 11.0f, hy = GY - 27.0f, wh = s / R1;
        float p1x = cx + 5.0f * fm_cosf(crank), p1y = cy + 5.0f * fm_sinf(crank), p2x = cx - 5.0f * fm_cosf(crank),
              p2y = cy - 5.0f * fm_sinf(crank);
        float bob = 0.6f * fm_sinf(crank * 2.0f), hipx = sx, hipy = sy - 3.0f + bob, shx = BX1 + 3.0f, shy = GY - 46.0f + bob;
        rd_leg_thin(hipx, hipy, p2x, p2y, 12.0f, 3.0f, RGB(0xB4, 0xB0, 0xA8));   /* the far leg, in shade */
        for (k = 0; k < 2; k++) {              /* the wheels: tyre and three turning spokes */
            float wx = k ? fx : rx;
            int j;
            rd_ring(wx, wy, R1 - 1.0f, 2.2f, BIKE);
            for (j = 0; j < 3; j++) {
                float a = wh + (float)j * 1.04719755f;
                rd_stroke(wx - (R1 - 2.0f) * fm_cosf(a), wy - (R1 - 2.0f) * fm_sinf(a), wx + (R1 - 2.0f) * fm_cosf(a),
                          wy + (R1 - 2.0f) * fm_sinf(a), 0.8f, BIKE);
            }
        }
        rd_stroke(rx, wy, cx, cy, 1.6f, BIKE);    /* the frame */
        rd_stroke(cx, cy, sx, sy, 1.6f, BIKE);
        rd_stroke(sx, sy, rx, wy, 1.6f, BIKE);
        rd_stroke(sx, sy, hx, hy + 2.0f, 1.6f, BIKE);
        rd_stroke(hx, hy + 2.0f, cx, cy, 1.6f, BIKE);
        rd_stroke(hx, hy, fx, wy, 1.6f, BIKE);
        rd_stroke(sx - 3.0f, sy, sx + 3.0f, sy, 1.8f, BIKE);   /* saddle, bar */
        rd_stroke(hx, hy, hx + 3.0f, hy - 2.0f, 1.8f, BIKE);
        rd_stroke(p1x, p1y, p2x, p2y, 1.2f, BIKE);   /* the cranks */
        for (k = 0; k < 6; k++)                /* the body: a yellow shirt */
            rd_stroke(hipx - 2.5f + (float)k, hipy, shx - 2.5f + (float)k, shy, 1.2f, SHIRT);
        rd_stroke(shx, shy + 1.0f, hx + 2.0f, hy - 1.0f, 2.2f, SKIN);   /* the arm */
        rd_disc(shx + 2.0f, shy - 7.5f, 5.6f, SKIN);   /* the head, a smile looking ahead */
        rd_disc(shx + 4.3f, shy - 10.0f, 0.9f, INK);
        for (k = 0; k < 5; k++) {              /* the smile: a curve up to the cheek */
            float a0 = 0.2f + (float)k * 0.36f, a1 = a0 + 0.36f;
            rd_stroke(shx + 3.6f + 2.8f * fm_cosf(a0), shy - 7.6f + 2.8f * fm_sinf(a0), shx + 3.6f + 2.8f * fm_cosf(a1),
                      shy - 7.6f + 2.8f * fm_sinf(a1), 1.1f, INK);
        }
        rd_leg_thin(hipx, hipy, p1x, p1y, 12.0f, 3.0f, SKIN);   /* the near leg */
    }
    if (!with_oct) {
        cv_blit(0, (uint32_t)at_y);
        return;
    }
    t[0] = 0;                                  /* the octave (and LOCK) on the road */
    text_cat(t, set.locked ? "LOCK  OCT " : "OCT ");
    {
        char o[4];
        o[0] = set.octave < 0 ? '-' : '+';
        o[1] = (char)('0' + (set.octave < 0 ? -set.octave : set.octave));
        o[2] = 0;
        text_cat(t, o);
    }
    cv_rect(228 - text_w(&FONT_T, t), (int32_t)GY, text_w(&FONT_T, t) + 12, ANIM_H - (int32_t)GY, ROAD);
    cv_text(234 - text_w(&FONT_T, t), (int32_t)GY - 1, &FONT_T, t, C_HI);
    cv_blit(0, (uint32_t)at_y);
}
static void draw_ride(void) { draw_ride_at(ANIM_Y, 112.0f, 1); }

/* the intro, after the splash: the rider comes in from the left while the four biomes rush past, slowing to a stop
 * in the mountains (a whole round: the ride then starts where it ends), and the name appears. Any key skips it */
#define INTRO_RIDE_MS 2600u                    /* the biomes rush past, slowing to a stop */
#define INTRO_SHRINK_AT 3000u                  /* then sky and ground draw back into the band */
#define INTRO_END_MS 3500u
static uint32_t intro_t0;
static uint8_t intro_on;
static void draw_header(void);
static void draw_lower(void);
static float ease3(float p) { float q = 1.0f - clamp01(p); return 1.0f - q * q * q; }
/* the intro, over the whole screen: the band where the ride stays after (ANIM_Y), the sky going on above it and a
 * foreground below the road (its biome's ground, faster than the road), the name on it. At the end sky and ground
 * draw back into the band and the screen is the ride's; any key skips it */
static void draw_intro(uint32_t ms)
{
    /* the foreground's ground in each biome */
    static const uint16_t GROUND[NBIOMES] = {RGB(0x2E, 0xB0, 0x4E), RGB(0xEC, 0xF2, 0xFA), RGB(0xEC, 0xF2, 0xFA), RGB(0x6A, 0x5A, 0x2E),
                                             RGB(0x6C, 0xB0, 0x40), RGB(0xC8, 0xA8, 0x6C), RGB(0xE8, 0xB8, 0x72), RGB(0xD8, 0xA8, 0x48),
                                             RGB(0x2A, 0x84, 0x36), RGB(0x4A, 0xA0, 0x40), RGB(0xF0, 0xDC, 0xA0), RGB(0x3A, 0x3C, 0x48)};
    const int32_t TOP = ANIM_Y, BOT = 240 - (ANIM_Y + ANIM_H);
    float e = ease3((float)ms / (float)INTRO_RIDE_MS), eb = ease3((float)ms / (float)(INTRO_RIDE_MS * 7u / 10u)),
          c = ease3(((float)ms - (float)INTRO_SHRINK_AT) / (float)(INTRO_END_MS - INTRO_SHRINK_AT)),
          k = clamp01(((float)ms - 1300.0f) / 700.0f) * (1.0f - clamp01(((float)ms - (float)INTRO_SHRINK_AT) / 150.0f)),
          sg = e * BIOME_ROUND * 32.0f * 1.5f;   /* the foreground's scroll */
    int32_t x, y, top_h = (int32_t)((float)TOP * (1.0f - c) + 0.5f), bot_h = (int32_t)((float)BOT * (1.0f - c) + 0.5f), w;
    anim_beats = e * BIOME_ROUND;              /* one round of the biomes, ending where the ride starts */
    draw_ride_at(ANIM_Y, -30.0f + 142.0f * eb, 0);
    cv_begin(240, (uint32_t)TOP, C_BLACK);     /* the sky above, drawing back down into the band, the header under it */
    if (ms >= INTRO_SHRINK_AT)
        draw_header();
    for (x = 0; x < 240; x++)
        cv_rect(x, TOP - top_h, 1, top_h, mix565(ride_sl, ride_sr, ((float)x - 95.0f) / 50.0f));
    cv_blit(0, 0);
    cv_begin(240, (uint32_t)BOT, C_BLACK);     /* the ground below, drawing back up under the road: the dials under it */
    if (ms >= INTRO_SHRINK_AT)
        draw_lower();
    for (x = 0; x < 240; x++) {
        float u = (float)x + sg;
        int32_t ux = (int32_t)u;
        uint16_t g = GROUND[biome_at(u, BIOME_LEN * 7.5f)];
        cv_rect(x, 0, 1, bot_h, g);
        if ((rd_hash(ux / 2) & 7u) == 0u)       /* tufts and stones going by */
            for (y = 4 + (int32_t)(rd_hash(ux) & 7u); y < bot_h; y += 11)
                cv_rect(x, y, 1, 2, mix565(g, RGB(0x10, 0x10, 0x14), 0.25f));
    }
    if (k > 0.0f) {                            /* the name, a shadow under it to read on any ground */
        uint16_t gc = GROUND[biome_at(120.0f + sg, BIOME_LEN * 7.5f)];   /* (faded in from the ground under it) */
        w = text_w(&FONT_L, APP_NAME);
        cv_text((240 - w) / 2 + 2, 30, &FONT_L, APP_NAME, mix565(gc, RGB(0x10, 0x10, 0x14), k));
        cv_text((240 - w) / 2, 28, &FONT_L, APP_NAME, mix565(gc, C_WHITE, k));
        w = text_w(&FONT_B, "ANIMATEK");
        cv_text((240 - w) / 2 + 1, 71, &FONT_B, "ANIMATEK", mix565(gc, RGB(0x10, 0x10, 0x14), k));
        cv_text((240 - w) / 2, 70, &FONT_B, "ANIMATEK", mix565(gc, C_LOGO, k));
    }
    cv_blit(0, ANIM_Y + ANIM_H);
}

/* the header, into the canvas begun (240 x 32): the name or what is going on, the battery */
static void draw_header(void)
{
    char t[24];
    int32_t right;
    uint32_t now = plat_ms();
    right = draw_battery(plat_battery());
    if (now < ui.msg_until && !ui.save) {
        int32_t x = cv_text(10, 6, &FONT_B, ui.msg[0], C_WHITE);
        cv_text(x + 8, 6, &FONT_B, ui.msg[1], C_HI);
    } else {
        int32_t x = cv_text(10, 6, &FONT_B, ui.opts ? "OPTIONS" : ui.save ? "SAVE" : ui.list ? "PRESETS" : ui.edit ? "EDIT" : cur_preset >= 0 ? presets[cur_preset].name : APP_NAME, C_WHITE);
        if (ui.edit) {                         /* the step under the cursor: number, note, accent, slide */
            const acid_grid_t *gg = &sq.grid;
            int st = ui.cursor;
            t[0] = 0;
            text_cat(t, "STEP ");
            {
                char nn[4];
                int_text(st + 1, nn);
                text_cat(t, nn);
                if (seq_len() > 16) {          /* the page, as the SEQ module's 1:4 .. 4:4 */
                    text_cat(t, "  ");
                    int_text(st / 16 + 1, nn);
                    text_cat(t, nn);
                    text_cat(t, ":");
                    int_text((seq_len() + 15) / 16, nn);
                    text_cat(t, nn);
                }
            }
            x = cv_text(x + 8, 8, &FONT_XS, t, C_GRAY);
            t[0] = 0;
            if (gg->gate[st]) {
                note_name(36 + 12 * (set.octave + 1) + set.root + acid_semi_of(gg->deg[st], gg->oct[st], set.scale), t);
                if (gg->tie[st])
                    text_cat(t, " TIE");
                if (gg->accent[st])
                    text_cat(t, " ACC");
                if (gg->slide[st])
                    text_cat(t, " SLD");
            } else
                text_cat(t, "REST");
            cv_text(right - text_w(&FONT_XS, t), 8, &FONT_XS, t, C_HI);
        } else
            cv_text(x + 8, 8, &FONT_XS, pend_preset >= 0 || pend_gen ? "NEXT" : sq.running ? "PLAY" : "", pend_preset >= 0 || pend_gen ? AK_AMBER : C_HI);
    }
}

/* under the ride, into the canvas begun (240 x 128): the dials, then the pages at the foot */
static void draw_lower(void)
{
    char t[24];
    int i;
    for (i = 0; i < 4; i++) {                  /* K1 .. K4 in a row, as the knobs under the screen */
        int kn = PAGE_KNOB[set.page][i];
        int32_t cx = i * 60 + 30;
        if (kn == K_NONE)
            continue;
        dial_label(cx, 4, PAGE_NAME[set.page][i], C_GRAY, &FONT_XS, 58);
        draw_dial((float)cx, 46.0f, 24.0f, knob_value(kn), C_LOGO);
        knob_text(kn, t);
        dial_label(cx, 76, t, C_HI, &FONT_B, 58);
    }
    draw_nav(104);
}

static void draw(void)
{
    cv_begin(240, 32, C_BLACK);
    draw_header();
    cv_blit(0, 0);
    if (ui.opts) {
        draw_options();
        return;
    }
    if (ui.save) {
        draw_save();
        return;
    }
    if (ui.list) {
        draw_list();
        return;
    }
    if (ui.edit) {
        draw_editor();
        return;
    }
    draw_ride();                               /* 32 .. 112: the ride */
    cv_begin(240, 240 - (ANIM_Y + ANIM_H), C_BLACK);   /* 112 .. 240: the dials and the pages */
    draw_lower();
    cv_blit(0, ANIM_Y + ANIM_H);
}

/* the first screen: the intro's first frame (the scene, no rider yet); app_frame carries it on */
void app_splash(void)
{
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_intro(0);
}

/* ------------------------------------------------------- screen reader --- */
/* What changed on the screen, for a screen reader on the computer (fm1-reader: base/device/announce.c sends it, and
 * words.tsv says how to read it). Once a frame: everything when the reader asks (WHERE) or starts; the screen when
 * the page, the list, the editor, OPTIONS or SAVE comes up; then each knob, step, row or choice as it changes. */
static char sp_buf[241];                       /* the text being built: in the pool, not on the 8 KiB system stack */
static uint32_t sp_n;
static struct {
    uint8_t started, running, save, save_yes, opt_cur, opt_v, edit_cursor;
    int8_t list_cur, save_slot, preset, pend;
    uint32_t ctx, step_sig, name_sig;
    uint32_t ctx_t, last_sig;                  /* when the screen changed; the last readout said */
    char val[4][16];
} sp;
static void sp_cat(const char *s)
{
    while (s && *s && sp_n < sizeof sp_buf - 1u)
        sp_buf[sp_n++] = *s++;
    sp_buf[sp_n] = 0;
}
static void sp_int(int32_t v)
{
    char t[12];
    int_text(v, t);
    sp_cat(t);
}
static uint32_t sp_hash(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }
static int sp_same(const char *a, const char *b)   /* the device has no libc: strcmp */
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}
static int sp_starts(const char *s, const char *p)  /* s begins with p */
{
    while (*p && *s == *p)
        s++, p++;
    return !*p;
}
static uint32_t sp_text_sig(const char *s)
{
    uint32_t h = 2166136261u;
    while (s && *s)
        h = sp_hash(h, (uint8_t)*s++);
    return h;
}
static uint32_t sp_context(void)               /* which screen is up: a new one is said whole */
{
    return ui.save ? 100u + ui.save : ui.opts ? 200u : ui.list ? 300u : ui.edit ? 400u : 500u + set.page;
}
static void sp_knob(int i)                     /* "CUTOFF 1200 HZ" */
{
    char t[16];
    sp_cat(PAGE_NAME[set.page][i]);
    sp_cat(" ");
    knob_text(PAGE_KNOB[set.page][i], t);
    sp_cat(t);
}
static uint32_t sp_step_sig(int st)
{
    const acid_grid_t *g = &sq.grid;
    uint32_t h = 2166136261u;
    h = sp_hash(h, (uint32_t)st);
    h = sp_hash(h, (uint32_t)seq_len());
    h = sp_hash(h, g->gate[st] | g->tie[st] << 1 | g->accent[st] << 2 | g->slide[st] << 3);
    return sp_hash(h, (uint32_t)(step_pc(g, st) + 12 * step_oct(g, st) + 64));
}
static void sp_step(int st)                    /* "STEP 5 OF 16, C3 ACC SLD", "STEP 6 OF 16, REST" */
{
    const acid_grid_t *g = &sq.grid;
    char t[12];
    sp_cat("STEP ");
    sp_int(st + 1);
    sp_cat(" OF ");
    sp_int(seq_len());
    sp_cat(", ");
    if (!g->gate[st]) {
        sp_cat("REST");
        return;
    }
    note_name(36 + 12 * (set.octave + 1) + set.root + acid_semi_of(g->deg[st], g->oct[st], set.scale), t);
    sp_cat(t);
    if (g->tie[st])
        sp_cat(" TIE");
    if (g->accent[st])
        sp_cat(" ACC");
    if (g->slide[st])
        sp_cat(" SLD");
}
static void sp_slot(int i)                     /* "PRESET 3, ACID WORM", "PRESET 4, EMPTY" */
{
    sp_cat("PRESET ");
    sp_int(i + 1);
    sp_cat(", ");
    sp_cat(presets[i].used ? presets[i].name : "EMPTY");
}
static void sp_option(int i, int with_section)   /* "MIDI. MIDI IN CH ALL, 2 OF 17" */
{
    char t[16];
    if (with_section && OPT_SECTION[i] && !sp_starts(OPT_LABEL[i], OPT_SECTION[i])) {
        sp_cat(OPT_SECTION[i]);
        sp_cat(". ");
    }
    sp_cat(OPT_LABEL[i]);
    sp_cat(" ");
    opt_value_text(i, t);
    sp_cat(t);
    sp_cat(", ");
    sp_int(i + 1);
    sp_cat(" OF ");
    sp_int(OP_N);
}
static void sp_save_slot(void)                 /* "SLOT 9, EMPTY. NAME ACID WORM" */
{
    sp_cat("SLOT ");
    sp_int(ui.save_slot + 1);
    sp_cat(presets[ui.save_slot].used ? ", OVERWRITE. NAME " : ", EMPTY. NAME ");
    sp_cat(ui.save_name);
}
/* the screen up now: its name, what is on it, and (whole) what its controls do */
static void sp_screen(int whole)
{
    int i;
    sp_n = 0;
    sp_buf[0] = 0;
    if (ui.save == 2) {
        sp_cat("OVERWRITE? ");
        sp_slot(ui.save_slot);
        sp_cat(ui.save_yes ? ". YES" : ". NO");
        sp_cat(". TURN: NO OR YES. SAVE: OK");
    } else if (ui.save) {
        sp_cat("SAVE PRESET. ");
        sp_save_slot();
        if (whole)
            sp_cat(". PRESETS: SLOT. SELECT: NAME. SAVE: NEXT. ANY OTHER BUTTON: CANCEL");
    } else if (ui.opts) {
        const char *sec = 0;
        for (i = ui.opt_cur; i >= 0 && !sec; i--)
            sec = OPT_SECTION[i];
        sp_cat("OPTIONS. ");
        if (!sp_starts(OPT_LABEL[ui.opt_cur], sec)) {   /* "MIDI. MIDI IN CH": the section once */
            sp_cat(sec);
            sp_cat(". ");
        }
        sp_option(ui.opt_cur, 0);
        if (whole)
            sp_cat(". SELECT: ITEM. KNOBS: VALUE. HOME: CLOSE");
    } else if (ui.list) {
        sp_cat("PRESETS. ");
        sp_slot(ui.list_cur);
        if (ui.list_cur == cur_preset)
            sp_cat(", LOADED");
        sp_cat(", ");
        sp_int(ui.list_cur + 1);
        sp_cat(" OF ");
        sp_int(NPRESETS);
        if (whole)
            sp_cat(". PRESETS: MOVE. SEL OR A WHITE KEY: LOAD. ENV TWICE: DELETE. HOME: CLOSE");
    } else if (ui.edit) {
        sp_cat("EDIT. ");
        sp_step(ui.cursor);
        if (whole)
            sp_cat(". SELECT: STEP. KEYS: NOTE. K1 NOTE, K2 OCT, K3 ACC OR SLD, K4 GATE. ENV: ACC. LFO: SLD. REC: UNDO");
    } else {
        sp_cat(PAGE_TAB[set.page]);
        sp_cat(" PAGE. ");
        for (i = 0; i < 4; i++) {
            sp_knob(i);
            sp_cat(i < 3 ? ". " : "");
        }
    }
}
static void sp_snap(void)
{
    int i;
    sp.ctx = sp_context();
    for (i = 0; i < 4; i++)
        knob_text(PAGE_KNOB[set.page][i], sp.val[i]);
    sp.edit_cursor = ui.cursor;
    sp.step_sig = sp_step_sig(ui.cursor);
    sp.list_cur = ui.list_cur;
    sp.opt_cur = ui.opt_cur;
    sp.opt_v = opt.v[ui.opt_cur];
    sp.save = ui.save;
    sp.save_slot = ui.save_slot;
    sp.save_yes = ui.save_yes;
    sp.name_sig = sp_text_sig(ui.save_name);
    sp.preset = cur_preset;
    sp.pend = pend_preset;
}
static void speak(void)
{
    uint32_t now = plat_ms();
    int where = ann_where(), i, changed = -1;
    if (!ann_on()) {
        sp.started = 0;
        sp_said = 0;
        return;
    }
    if (!sp.started || where) {                /* everything: the header, then the screen with its controls */
        char o[4];
        sp.started = 1;
        sp.running = sq.running;
        sp_snap();
        sp_n = 0;
        sp_buf[0] = 0;
        sp_cat(APP_NAME);
        if (cur_preset >= 0) {
            sp_cat(". ");
            sp_slot(cur_preset);
        }
        sp_cat(sq.running ? ". PLAYING" : ". STOPPED");
        sp_cat(". OCT ");
        o[0] = set.octave < 0 ? '-' : '+';
        o[1] = (char)('0' + (set.octave < 0 ? -set.octave : set.octave));
        o[2] = 0;
        sp_cat(o);
        if (set.locked)
            sp_cat(". LOCK");
        ann_say(sp_buf, 0, ANN_NOW);
        sp_screen(1);
        ann_say(sp_buf, 0, 0);
        sp_said = 0;
        return;
    }
    if (sq.running != sp.running) {            /* PLAY, STOP, or a MIDI start / stop */
        sp.running = sq.running;
        ann_say(sq.running ? "PLAYING" : "STOPPED", 0, ANN_NOW);
    }
    if (sp_said) {                             /* a button said what it did (and what it changed) */
        sp_said = 0;
        sp.last_sig = 0;
        sp_snap();
        return;
    }
    if (pend_preset != sp.pend) {              /* chosen while playing: it waits for the end of the pattern */
        sp.pend = pend_preset;
        if (pend_preset >= 0)
            ann_say("NEXT, AT THE END OF THE PATTERN", 0, 0);
    }
    if (cur_preset != sp.preset && !ui.save) {   /* a preset went in (now, or at the end of the pattern) */
        sp.preset = cur_preset;
        if (cur_preset >= 0 && ui.list)        /* the list: its row is being said, so just that it went in */
            ann_say("LOADED", 0, 0);
        else if (cur_preset >= 0) {
            sp_n = 0;
            sp_buf[0] = 0;
            sp_cat("LOADED ");
            sp_slot(cur_preset);
            ann_say(sp_buf, 0, 0);
        }
    }
    if (sp_context() != sp.ctx) {              /* a new screen: said when it settles */
        int first = (sp.ctx >= 500u) != (sp_context() >= 500u) || sp.ctx < 500u;   /* not a page of the same kind */
        sp_snap();
        sp_screen(first);
        sp.ctx_t = now | 1u;
        sp.last_sig = 0;
        ann_later(sp_buf, ANN_NOW, 200u, now);
        return;
    }
    sp_n = 0;
    sp_buf[0] = 0;
    if (ui.save) {
        if (ui.save_yes != sp.save_yes)
            sp_cat(ui.save_yes ? "YES" : "NO");
        else if (ui.save_slot != sp.save_slot || sp_text_sig(ui.save_name) != sp.name_sig) {
            if (ui.save_slot != sp.save_slot)
                sp_save_slot();
            else {
                sp_cat("NAME ");
                sp_cat(ui.save_name);
            }
        }
    } else if (ui.opts) {
        if (ui.opt_cur != sp.opt_cur)
            sp_option(ui.opt_cur, 1);
        else if (opt.v[ui.opt_cur] != sp.opt_v) {
            char t[16];
            opt_value_text(ui.opt_cur, t);
            sp_cat(OPT_LABEL[ui.opt_cur]);
            sp_cat(" ");
            sp_cat(t);
        }
    } else if (ui.list) {
        if (ui.list_cur != sp.list_cur) {
            sp_slot(ui.list_cur);
            sp_cat(", ");
            sp_int(ui.list_cur + 1);
            sp_cat(" OF ");
            sp_int(NPRESETS);
        }
    } else if (ui.edit) {
        if (ui.cursor != sp.edit_cursor || sp_step_sig(ui.cursor) != sp.step_sig)
            sp_step(ui.cursor);
    } else {
        for (i = 0; i < 4 && changed < 0; i++) {   /* a knob turning */
            char t[16];
            knob_text(PAGE_KNOB[set.page][i], t);
            if (!sp_same(t, sp.val[i]))
                changed = i;
        }
        if (changed >= 0)
            sp_knob(changed);
    }
    sp_snap();
    if (!sp_n)
        return;
    if (sp.ctx_t && now - sp.ctx_t < 600u) {   /* turned just after the screen changed: its name is not said yet,
                                                  so the screen again, with the new value (else "DECAY 53 %" alone) */
        sp_screen(0);
        ann_later(sp_buf, ANN_NOW, 200u, now);
        return;
    }
    sp.ctx_t = 0;
    if (sp_text_sig(sp_buf) == sp.last_sig)    /* the same text as the last readout: nothing new to hear */
        return;
    sp.last_sig = sp_text_sig(sp_buf);
    ann_later(sp_buf, ANN_NOW, 120u, now);
}

#ifdef PLAT_HOST
/* every page, knob value, step, row, option and message as the reader gets them ("speakdump"): KIND <tab> text.
 * fm1-reader's tools/audit.mjs puts them in words with web/words/ and checks them */
static void sp_dump(const char *kind) { printf("%s\t%s\n", kind, sp_buf); }
void app_speak_dump(void)
{
    static const char *const MSG[][2] = {{"SAVE", "FAILED"}, {"DELETE", "FAILED"}, {"OPTIONS", "SAVED"},
        {"OPTIONS", "NOT SAVED"}, {"SAVE", "BACKUP RUNNING"}, {"SAVE CANCELLED", "NOT SAVED"}, {"EMPTY", "NOT LOADED"},
        {"ENV AGAIN", "TO DELETE"}, {"DELETED", ""}, {"LOCK", "ON: MUTATE"}, {"LOCK", "OFF: NEW SEED"},
        {"GENERATE", "OK"}, {"MUTATE", "NO CHANGE"}, {"UNDO", "OK"}, {"OCTAVE", "-2"}, {"OCTAVE", "+1"},
        {"STEPS", "16"}, {"ROOT", "F#"}, {"WAVE", "DETUNE+SUB"}, {"WAVE", "SAW, FIRST"}, {"WAVE", "SQUARE, LAST"}, {"SAVED", "09 ACID WORM"}, {"NEXT, AT THE END OF THE PATTERN", ""}, {"LOADED", ""}};
    settings_t keep = set;
    uint8_t kopt[OP_N];
    int i, j, v;
    for (i = 0; i < OP_N; i++)
        kopt[i] = opt.v[i];
    for (i = 0; i < (int)(sizeof MSG / sizeof MSG[0]); i++) {
        sp_n = 0;
        sp_cat(MSG[i][0]);
        if (MSG[i][1][0]) {
            sp_cat(" ");
            sp_cat(MSG[i][1]);
        }
        sp_dump("MSG");
    }
    ui.save = ui.opts = ui.list = ui.edit = 0;
    for (int pg = 0; pg < NPAGES; pg++) {     /* each page, whole, and each knob over its range */
        set.page = (uint8_t)pg;
        sp_screen(1);
        sp_dump("PAGE");
        for (j = 0; j < 4; j++) {
            int k = PAGE_KNOB[set.page][j];
            for (v = 0; v <= 20; v++) {
                float x = (float)v / 20.0f;
                if (k >= 0 && k < AT_NPARAMS)
                    set.param[k] = x;
                else if (k >= K_FX)
                    set.fx[k - K_FX] = k == K_FX + FX_DRIVE_TYPE ? (float)(v % FX_DRIVE_TYPES)
                                     : k == K_FX + FX_MOD_TYPE ? (float)(v % FX_MOD_TYPES)
                                     : k == K_FX + FX_DLY_TIME ? (float)(v % FX_DLY_TIMES) : x;
                else if (k == K_SCALE)
                    set.scale = (uint8_t)(v % ACID_SCALES_LEN);
                else if (k == K_ROOT)
                    set.root = (uint8_t)(v % 12);
                else if (k == K_STEPS)
                    set.steps = (uint8_t)(1 + v * 3);
                else if (k == K_TEMPO)
                    set.tempo = (uint16_t)(60 + v * 6);
                else if (k >= K_SQ && k < K_SQ + SQ_NKNOBS)
                    set.seqk[k - K_SQ] = x;
                sp_n = 0;
                sp_knob(j);
                sp_dump("KNOB");
            }
            set = keep;
            set.page = (uint8_t)pg;
        }
    }
    set = keep;
    ui.edit = 1;                               /* the editor: its screen and every step */
    for (i = 0; i < seq_len(); i++) {
        ui.cursor = (uint8_t)i;
        sp_screen(i == 0);
        sp_dump("EDIT");
    }
    ui.edit = 0;
    ui.list = 1;
    for (i = 0; i < NPRESETS; i++) {
        ui.list_cur = (int8_t)i;
        sp_screen(i == 0);
        sp_dump("LIST");
    }
    ui.list = 0;
    ui.opts = 1;
    for (i = 0; i < OP_N; i++) {
        ui.opt_cur = (uint8_t)i;
        for (v = 0; v < opt_count(i); v++) {
            opt.v[i] = (uint8_t)v;
            sp_n = 0;
            sp_option(i, 1);
            sp_dump("OPT");
        }
        sp_screen(1);
        sp_dump("OPTIONS");
    }
    for (i = 0; i < OP_N; i++)
        opt.v[i] = kopt[i];
    ui.opts = 0;
    ui.save = 1;
    ui.save_slot = 8;
    sp_screen(1);
    sp_dump("SAVE");
    ui.save = 2;
    ui.save_slot = 0;
    sp_screen(1);
    sp_dump("SAVE");
    ui.save = 0;
    ui.list_cur = 0;
    ui.cursor = 0;
}
#endif

/* ------------------------------------------------------------ the web editor's SysEx (atek303/EDITOR-PROPUESTA.md) --- */
/* F0 7D 41 54 <cmd> <data> F7 ("AT"; 7D the non-commercial ID; fm1-base takes 7D 4C .. and the screen reader 7D 53 52).
 * One request, one answer with the same cmd; the editor sends one at a time. Asleep until an editor speaks: nothing
 * runs here but for a frame that comes in, and WATCH (the pushes) ends by itself 3 s after the last request.
 * The parameters are the 32 knobs of the 8 pages: id = page * 4 + knob (PAGE_KNOB), a value in 14 bits (two 7-bit
 * bytes, LSB first): 0..16383 for a continuous one, the number itself for a list or a count. Every value goes with its
 * text as the screen shows it. Frames out stay under ~320 bytes (the SysEx ring holds 384): the preset list goes in
 * runs of 16 at most, a preset record in parts of PX_PART bytes.
 *   1 INFO        -> version string, protocol, params (32), presets (32), pages (8), record size (2 bytes), part size
 *   2 DESC id     -> id, kind (0 continuous, 1 list, 2 count), min v14, max v14, page, label, page name, list count,
 *                    the list's names
 *   3 GET id      -> id, v14, text            4 SET id v14 -> id, v14 (as set: clamped), text
 *   5 DUMP        -> preset loaded + 1 (0: none), changes not saved (0/1), page, 32 x v14
 *   6 WATCH 0/1   -> 0/1                       7 PING -> 0
 *   8 CHANGED     (pushed while watching) id, v14, text: a parameter changed on the FM-1 (not the editor's own SET)
 *   9 RELOAD      (pushed) preset + 1: another preset came in (or a restore): read DUMP again
 *  10 PATTERN     -> steps, root, octave + 2, scale, locked, undo (0/1), running, step, version, the scale's notes (12
 *                    bits from the root, 7 + 5: bit n, n semitones up), then the 64 steps as
 *                    two bytes each: rest 0 / note 1 / tie 2 | accent << 2 | slide << 3, and the semitones from the
 *                    root + 24 (0..59)
 *  12 STEP_SET    step, state (0 rest, 1 note, 2 tie), semitones + 24, accent, slide -> step, rc. As the step editor
 *                    sets it (a note out of the scale turns the scale to CHROM, as on the FM-1); one UNDO undoes it
 *  13 STEP        (pushed while watching) step, running, version: the step playing, or the pattern changed (read
 *                    PATTERN again); a pass every 40 ms at most
 *  14 SEQ         op [, arg] -> op, locked: 0 GENERATE (LOCK on: mutates), 1/2/3 MUTATE time / pitch / articulation
 *                    on the page of 16 arg (0..3), 4 UNDO, 5 LOCK arg (0/1)
 *  15 TRANSPORT   0 stop, 1 play, 2 ask -> running, tempo v14
 *  16 PAGE        [page] -> page: the page on the FM-1's screen (0..7; with page, go there, as SELECT would; not
 *                    while SAVE or OPTIONS is open). Pushed too while watching, when the FM-1 turns to another page
 *  20 PRESET_LIST start, count (1..16)   -> start, count, then per slot: used (0/1), name
 *  21 PRESET_GET  slot, part             -> slot, part, record size (2 bytes), pack7 of the record's bytes in that part
 *  22 PRESET_PUT  slot, part, size (2), pack7 data -> slot, part, rc (written when the last part comes in)
 *  23 PRESET_LOAD slot [, now]           -> slot, rc (running: at the end of the pattern, as on the FM-1; now 1: at once)
 *  24 PRESET_SAVE slot, name             -> slot, rc: the sound as it is, into the slot
 *  25 PRESET_ERASE slot                  -> slot, rc
 *  26 PRESET_RENAME slot, name           -> slot, rc: the name only, the sound in the slot stays as it is
 * rc: 0 done (or more parts to come), 1 bad arguments, 2 the flash failed, 3 empty, 4 not an ATEK303 preset, 5 busy
 * (a USB backup streams) */
#define PX_PROTO 1u
#define PX_NPARAMS (NPAGES * 4)
#define PX_PART 240u                           /* the record's bytes a part (pack7: 275 on the wire) */
enum { PX_CONT, PX_LIST, PX_COUNT };
enum { RC_OK, RC_ARGS, RC_FLASH, RC_EMPTY, RC_RECORD, RC_BUSY };
static struct {
    uint8_t on;                                /* WATCH */
    int8_t preset;                             /* the preset the editor was last told of */
    uint32_t last_req, last_scan, session;
    int32_t sent[PX_NPARAMS];                  /* the values the editor has, so a change is pushed once */
    preset_t stage;                            /* a preset coming in by parts (PRESET_PUT) */
    uint32_t stage_got;                        /* its bytes in so far, in order */
    int8_t stage_slot;
    uint8_t step_sent, run_sent, ver_sent;     /* what STEP last told the editor */
    uint8_t page_sent;                         /* the page PAGE last told it */
    uint32_t last_step_push;
} px;
static uint8_t px_buf[340];
static uint32_t px_n;

static int px_knob(int id) { return id >= 0 && id < PX_NPARAMS ? PAGE_KNOB[id / 4][id % 4] : K_NONE; }
static int px_kind(int k)
{
    if (k == AT_WAVE || k == K_SCALE || k == K_ROOT || k == K_FX + FX_DRIVE_TYPE || k == K_FX + FX_MOD_TYPE
        || k == K_FX + FX_DLY_TIME)
        return PX_LIST;
    return k == K_STEPS || k == K_TEMPO ? PX_COUNT : PX_CONT;
}
static void px_range(int k, int32_t *lo, int32_t *hi)
{
    *lo = 0;
    *hi = 16383;
    if (k == AT_WAVE)
        *hi = AT_NOSC - 1;
    else if (k == K_SCALE)
        *hi = ACID_SCALES_LEN - 1;
    else if (k == K_ROOT)
        *hi = 11;
    else if (k == K_FX + FX_DRIVE_TYPE)
        *hi = FX_DRIVE_TYPES - 1;
    else if (k == K_FX + FX_MOD_TYPE)
        *hi = FX_MOD_TYPES - 1;
    else if (k == K_FX + FX_DLY_TIME)
        *hi = FX_DLY_TIMES - 1;
    else if (k == K_STEPS) {
        *lo = 1;
        *hi = ACID_MAX_STEPS;
    } else if (k == K_TEMPO) {
        *lo = 30;
        *hi = 300;
    }
}
static const char *px_list_name(int k, int i)
{
    if (k == AT_WAVE)
        return AT_OSC_NAME[i];
    if (k == K_SCALE)
        return ACID_SCALES[i].short_name;
    if (k == K_ROOT)
        return ACID_NOTE_NAMES[i];
    if (k == K_FX + FX_DRIVE_TYPE)
        return FX_DRIVE_NAME[i];
    if (k == K_FX + FX_MOD_TYPE)
        return FX_MOD_NAME[i];
    return FX_DLY_NAME[i];
}
static int32_t px_q(float x) { return (int32_t)(fm_clampf(x, 0.0f, 1.0f) * 16383.0f + 0.5f); }
static int32_t px_get(int k)
{
    if (k == AT_WAVE)
        return at_osc_index(set.param[AT_WAVE]);
    if (k >= 0 && k < AT_NPARAMS)
        return px_q(set.param[k]);
    if (k >= K_SQ && k < K_SQ + SQ_NKNOBS)
        return px_q(set.seqk[k - K_SQ]);
    if (k == K_STEPS)
        return set.steps;
    if (k == K_SCALE)
        return set.scale;
    if (k == K_TEMPO)
        return set.tempo;
    if (k == K_ROOT)
        return set.root;
    if (px_kind(k) == PX_LIST)
        return (int32_t)set.fx[k - K_FX];
    return px_q(set.fx[k - K_FX]);
}
/* a value from the editor, as a turn of the knob would set it: the same events to the render, the same redraw */
static void px_set(int k, int32_t v)
{
    int32_t lo, hi;
    px_range(k, &lo, &hi);
    v = v < lo ? lo : v > hi ? hi : v;
    if (k >= 0 && k < AT_NPARAMS) {
        float x = k == AT_WAVE ? (float)v / (float)(AT_NOSC - 1) : (float)v / 16383.0f;
        if (x == set.param[k])
            return;
        set.param[k] = x;
        post(EV_PARAM, (uint32_t)k, (uint32_t)(x * 1000.0f + 0.5f));
    } else if (k >= K_SQ && k < K_SQ + SQ_NKNOBS) {
        float y = fm_clampf((float)v / 16383.0f, k == K_SQ + SQ_GATE ? 0.05f : 0.0f, 1.0f);
        if (y == set.seqk[k - K_SQ])
            return;
        set.seqk[k - K_SQ] = y;
        if (k != K_SQ + SQ_GATE)
            ui.regrow_at = plat_ms() + 120u;   /* regrow from the same seed once it rests, as the knob does */
    } else if (k == K_STEPS) {
        set.steps = (uint8_t)v;
        if (ui.cursor >= set.steps)
            ui.cursor = (uint8_t)(set.steps - 1);
    } else if (k == K_SCALE)
        set.scale = (uint8_t)v;
    else if (k == K_TEMPO)
        set.tempo = (uint16_t)v;
    else if (k == K_ROOT)
        set.root = (uint8_t)v;
    else if (px_kind(k) == PX_LIST) {
        if ((float)v == set.fx[k - K_FX])
            return;
        set.fx[k - K_FX] = (float)v;
        post(EV_FX, (uint32_t)(k - K_FX), (uint32_t)(v * 1000));
    } else {
        float y = (float)v / 16383.0f;
        if (y == set.fx[k - K_FX])
            return;
        set.fx[k - K_FX] = y;
        post(EV_FX, (uint32_t)(k - K_FX), (uint32_t)(y * 1000.0f + 0.5f));
    }
    set_dirty = 1;
    if (ui.opts || ui.save || ui.list || ui.edit)
        ui.redraw = 1;
    else
        redraw_low = 1;
}

/* the answer being built */
static void px_begin(uint32_t cmd)
{
    px_buf[0] = 0xF0;
    px_buf[1] = 0x7D;
    px_buf[2] = 0x41;
    px_buf[3] = 0x54;
    px_buf[4] = (uint8_t)cmd;
    px_n = 5;
}
static void px_byte(uint32_t b)
{
    if (px_n < sizeof px_buf - 1u)
        px_buf[px_n++] = (uint8_t)(b & 0x7Fu);
}
static void px_v14(int32_t v)
{
    px_byte((uint32_t)v);
    px_byte((uint32_t)v >> 7);
}
static void px_str(const char *s, uint32_t max)   /* ASCII, ended by a 0 */
{
    uint32_t i;
    for (i = 0; s && i < max && s[i]; i++)
        px_byte((uint8_t)s[i] < 0x80u ? (uint8_t)s[i] : (uint8_t)'?');
    px_byte(0);
}
static void px_pack7(const uint8_t *p, uint32_t n)   /* groups of 7, each after a byte of their top bits */
{
    uint32_t i, j;
    for (i = 0; i < n; i += 7) {
        uint32_t g = n - i < 7u ? n - i : 7u, hi = 0;
        for (j = 0; j < g; j++)
            hi |= (uint32_t)(p[i + j] >> 7) << j;
        px_byte(hi);
        for (j = 0; j < g; j++)
            px_byte(p[i + j]);
    }
}
static uint32_t px_unpack7(const uint8_t *p, uint32_t n, uint8_t *out, uint32_t max)   /* bytes out, or max + 1 */
{
    uint32_t i = 0, o = 0, j;
    while (i < n) {
        uint32_t hi = p[i++], g = n - i < 7u ? n - i : 7u;
        for (j = 0; j < g; j++) {
            if (o >= max)
                return max + 1u;
            out[o++] = (uint8_t)(p[i + j] | (((hi >> j) & 1u) << 7));
        }
        i += g;
    }
    return o;
}
static void px_send(void)
{
    px_buf[px_n++] = 0xF7;
    plat_sysex_send(px_buf, px_n);
}
static void px_value(int id)                   /* id, v14, the text as on the screen */
{
    char t[24];
    int k = px_knob(id);
    px_byte((uint32_t)id);
    px_v14(px_get(k));
    knob_text(k, t);
    px_str(t, sizeof t);
}

static int px_store_bank(int slot)
{
    int bank = slot / PRESETS_PER_OBJ;
    return plat_store_save((uint32_t)(OBJ_PRESETS_A + bank), &presets[bank * PRESETS_PER_OBJ],
                           sizeof(preset_t) * PRESETS_PER_OBJ) == 0;
}
static void px_name(char *dst, const uint8_t *s, uint32_t n)   /* a preset name from the editor: A-Z 0-9 space - */
{
    uint32_t i, o = 0;
    for (i = 0; i < 15u; i++)
        dst[i] = 0;
    for (i = 0; i < n && s[i] && o < 14u; i++) {
        char c = (char)s[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-')
            dst[o++] = c;
    }
}

int app_sysex(const uint8_t *p, uint32_t n)
{
    uint32_t cmd, i;
    const uint8_t *a;
    if (n < 3u || p[0] != 0x7Du || p[1] != 0x41u || p[2] != 0x54u)
        return 0;                              /* not ours */
    if (n < 4u)
        return 1;
    cmd = p[3];
    a = p + 4;
    n -= 4u;
    px.last_req = plat_ms();
    switch (cmd) {
    case 1:                                    /* INFO */
        px_begin(1);
        px_str(APP_VERSION, 16);
        px_byte(PX_PROTO);
        px_byte(PX_NPARAMS);
        px_byte(NPRESETS);
        px_byte(NPAGES);
        px_v14((int32_t)sizeof(preset_t));
        px_byte(PX_PART);
        px_byte(PX_PART >> 7);
        px_send();
        break;
    case 2: {                                  /* DESC */
        int id, k, pg;
        int32_t lo, hi;
        if (n != 1u || (k = px_knob(id = a[0])) == K_NONE)
            break;
        pg = id / 4;
        px_range(k, &lo, &hi);
        px_begin(2);
        px_byte((uint32_t)id);
        px_byte((uint32_t)px_kind(k));
        px_v14(lo);
        px_v14(hi);
        px_byte((uint32_t)pg);
        px_str(PAGE_NAME[pg][id % 4], 16);
        px_str(PAGE_TAB[pg], 16);
        if (px_kind(k) == PX_LIST) {
            px_byte((uint32_t)(hi + 1));
            for (i = 0; i <= (uint32_t)hi; i++)
                px_str(px_list_name(k, (int)i), 16);
        } else
            px_byte(0);
        px_send();
        break;
    }
    case 3:                                    /* GET */
        if (n != 1u || px_knob(a[0]) == K_NONE)
            break;
        px_begin(3);
        px_value(a[0]);
        px_send();
        break;
    case 4:                                    /* SET */
        if (n != 3u || px_knob(a[0]) == K_NONE)
            break;
        px_set(px_knob(a[0]), (int32_t)(a[1] | (uint32_t)a[2] << 7));
        px.sent[a[0]] = px_get(px_knob(a[0]));   /* the editor knows it: no push of its own change */
        px_begin(4);
        px_value(a[0]);
        px_send();
        break;
    case 5:                                    /* DUMP */
        px_begin(5);
        px_byte((uint32_t)(cur_preset + 1));
        px_byte(set_dirty ? 1u : 0u);
        px_byte(set.page);
        for (i = 0; i < PX_NPARAMS; i++) {
            px.sent[i] = px_get(px_knob((int)i));
            px_v14(px.sent[i]);
        }
        px.preset = cur_preset;
        px_send();
        break;
    case 6:                                    /* WATCH */
        if (n != 1u)
            break;
        px.on = a[0] ? 1u : 0u;
        px.session = plat_usb_session();
        px.page_sent = set.page;
        px.preset = cur_preset;
        for (i = 0; i < PX_NPARAMS; i++)
            px.sent[i] = px_get(px_knob((int)i));
        px_begin(6);
        px_byte(px.on);
        px_send();
        break;
    case 7:                                    /* PING */
        px_begin(7);
        px_byte(0);
        px_send();
        break;
    case 10: {                                 /* PATTERN */
        const acid_grid_t *g = &sq.grid;
        px_begin(10);
        px_byte((uint32_t)seq_len());
        px_byte(set.root);
        px_byte((uint32_t)(set.octave + 2));
        px_byte(set.scale);
        px_byte(set.locked ? 1u : 0u);
        px_byte(sq.has_undo ? 1u : 0u);
        px_byte(sq.running ? 1u : 0u);
        px_byte(sq.step);
        px_byte(grid_version);
        {
            uint32_t mask = 0, k;
            for (k = 0; k < (uint32_t)ACID_SCALES[set.scale].n; k++)
                mask |= 1u << (((ACID_SCALES[set.scale].s[k] % 12) + 12) % 12);
            px_byte(mask);
            px_byte(mask >> 7);
        }
        for (i = 0; i < ACID_MAX_STEPS; i++) {
            int semi = acid_semi_of(g->deg[i], g->oct[i], set.scale) + 24;
            uint32_t st = !g->gate[i] ? 0u : g->tie[i] ? 2u : 1u;
            px_byte(st | (g->accent[i] ? 4u : 0u) | (g->slide[i] ? 8u : 0u));
            px_byte((uint32_t)(semi < 0 ? 0 : semi > 59 ? 59 : semi));
        }
        px.ver_sent = (uint8_t)(grid_version & 0x7Fu);
        px_send();
        break;
    }
    case 12: {                                 /* STEP_SET */
        uint32_t st, rc = RC_OK;
        if (n != 5u || a[0] >= ACID_MAX_STEPS)
            break;
        st = a[1];
        if (st > 2u || a[2] > 59u)
            rc = RC_ARGS;
        else if (st == 1u) {                   /* the note, then its accent and slide: one edit for UNDO */
            post(EV_EDIT, a[0], (uint32_t)ED_NOTE | (uint32_t)(a[2] - 24u + 64u) << 8);
            post(EV_EDIT, a[0], (uint32_t)(ED_SETART | ED_KEEP) | (uint32_t)((a[3] ? 1u : 0u) | (a[4] ? 2u : 0u)) << 8);
        } else
            post(EV_EDIT, a[0], (uint32_t)ED_SETGATE | st << 8);
        if (rc == RC_OK) {
            set_dirty = 1;
            ui.redraw = 1;
        }
        px_begin(12);
        px_byte(a[0]);
        px_byte(rc);
        px_send();
        break;
    }
    case 14: {                                 /* SEQ: the pattern's buttons */
        uint32_t op, arg;
        if (n < 1u || (op = a[0]) > 5u)
            break;
        arg = n > 1u ? a[1] : 0u;
        if (op == 0u)
            post(EV_GENERATE, 0, 0);
        else if (op <= 3u)
            post(EV_MUTATE, op == 1u ? ACID_MUT_TIME : op == 2u ? ACID_MUT_PITCH : ACID_MUT_ARTICULATION,
                 (arg & 3u) * 16u);
        else if (op == 4u)
            post(EV_UNDO, 0, 0);
        else
            set.locked = arg ? 1u : 0u;
        set_dirty = 1;
        ui.redraw = 1;
        px_begin(14);
        px_byte(op);
        px_byte(set.locked ? 1u : 0u);
        px_send();
        break;
    }
    case 15: {                                 /* TRANSPORT */
        uint32_t want;
        if (n != 1u || a[0] > 2u)
            break;
        want = a[0] == 2u ? sq.running : a[0];
        if (a[0] != 2u && want != sq.running)
            post(EV_PLAY, 0, 0);
        px_begin(15);
        px_byte(want ? 1u : 0u);
        px_v14(set.tempo);
        px_send();
        break;
    }
    case 16:                                   /* PAGE */
        if (n > 1u || (n == 1u && a[0] >= NPAGES))
            break;
        if (n == 1u && !ui.save && !ui.opts && set.page != a[0]) {
            set.page = a[0];
            ui.edit = 0;
            ui.list = 0;
            set_dirty = 1;
            ui.redraw = 1;
        }
        px.page_sent = set.page;
        px_begin(16);
        px_byte(set.page);
        px_send();
        break;
    case 26: {                                 /* PRESET_RENAME */
        uint32_t slot, rc = RC_OK;
        char name[15];
        if (n < 1u || (slot = a[0]) >= NPRESETS)
            break;
        px_name(name, a + 1, n - 1u);
        if (!presets[slot].used)
            rc = RC_EMPTY;
        else if (!name[0])
            rc = RC_ARGS;
        else if (backup_hold)
            rc = RC_BUSY;
        else {
            for (i = 0; i < 15u; i++)
                presets[slot].name[i] = name[i];
            rc = px_store_bank((int)slot) ? RC_OK : RC_FLASH;
        }
        px_begin(26);
        px_byte(slot);
        px_byte(rc);
        px_send();
        ui.redraw = 1;
        break;
    }
    case 20: {                                 /* PRESET_LIST */
        uint32_t start, count;
        if (n != 2u || (start = a[0]) >= NPRESETS || (count = a[1]) < 1u || count > 16u)
            break;
        if (start + count > NPRESETS)
            count = NPRESETS - start;
        px_begin(20);
        px_byte(start);
        px_byte(count);
        for (i = start; i < start + count; i++) {
            px_byte(presets[i].used);
            px_str(presets[i].used ? presets[i].name : "", 15);
        }
        px_send();
        break;
    }
    case 21: {                                 /* PRESET_GET */
        uint32_t slot, part, off, len;
        if (n != 2u || (slot = a[0]) >= NPRESETS || (off = (part = a[1]) * PX_PART) >= sizeof(preset_t))
            break;
        len = sizeof(preset_t) - off < PX_PART ? (uint32_t)sizeof(preset_t) - off : PX_PART;
        px_begin(21);
        px_byte(slot);
        px_byte(part);
        px_v14((int32_t)sizeof(preset_t));
        px_pack7((const uint8_t *)&presets[slot] + off, len);
        px_send();
        break;
    }
    case 22: {                                 /* PRESET_PUT */
        uint32_t slot, part, size, got, rc = RC_OK;
        if (n < 5u || (slot = a[0]) >= NPRESETS)
            break;
        part = a[1];
        size = a[2] | (uint32_t)a[3] << 7;
        if (size != sizeof(preset_t))
            rc = RC_RECORD;
        else if (backup_hold)
            rc = RC_BUSY;
        else if (part * PX_PART != (part ? px.stage_got : 0u) || (part && px.stage_slot != (int8_t)slot))
            rc = RC_ARGS;                      /* the parts in order, one preset at a time */
        else {
            if (!part)
                px.stage_got = 0;
            px.stage_slot = (int8_t)slot;
            got = px_unpack7(a + 4, n - 4u, (uint8_t *)&px.stage + px.stage_got, (uint32_t)sizeof(preset_t) - px.stage_got);
            if (got > (uint32_t)sizeof(preset_t) - px.stage_got || (got != PX_PART && px.stage_got + got != sizeof(preset_t)))
                rc = RC_ARGS;
            else if ((px.stage_got += got) == sizeof(preset_t)) {   /* the last part: check it, then keep it */
                if (px.stage.s.magic != SET_MAGIC || !px.stage.used)
                    rc = RC_RECORD;
                else {
                    px_name(presets[slot].name, (const uint8_t *)px.stage.name, 15);
                    presets[slot].s = px.stage.s;
                    presets[slot].used = 1;
                    rc = px_store_bank((int)slot) ? RC_OK : RC_FLASH;
                }
                px.stage_got = 0;
            }
        }
        if (rc != RC_OK)
            px.stage_got = 0;
        px_begin(22);
        px_byte(slot);
        px_byte(part);
        px_byte(rc);
        px_send();
        ui.redraw = 1;
        break;
    }
    case 23:                                   /* PRESET_LOAD */
    case 25: {                                 /* PRESET_ERASE */
        uint32_t slot, rc = RC_OK;
        if (n < 1u || (slot = a[0]) >= NPRESETS)
            break;
        if (!presets[slot].used)
            rc = RC_EMPTY;
        else if (cmd == 23)
            post(EV_LOAD, slot, n > 1u && a[1] ? 1u : 0u);
        else if (backup_hold)
            rc = RC_BUSY;
        else {
            preset_delete((int)slot);
            rc = presets[slot].used ? RC_FLASH : RC_OK;
        }
        px_begin(cmd);
        px_byte(slot);
        px_byte(rc);
        px_send();
        ui.redraw = 1;
        break;
    }
    case 24: {                                 /* PRESET_SAVE */
        uint32_t slot, rc = RC_OK;
        char name[15];
        if (n < 1u || (slot = a[0]) >= NPRESETS)
            break;
        px_name(name, a + 1, n - 1u);
        if (!name[0])
            rc = RC_ARGS;
        else if (backup_hold)
            rc = RC_BUSY;
        else {
            preset_save((int)slot, name);
            rc = cur_preset == (int8_t)slot && !set_dirty ? RC_OK : RC_FLASH;
        }
        px.preset = cur_preset;
        px_begin(24);
        px_byte(slot);
        px_byte(rc);
        px_send();
        ui.redraw = 1;
        break;
    }
    default:
        break;                                 /* unknown: no answer */
    }
    return 1;
}

/* the pushes, from app_frame: nothing to do unless an editor watches */
static void px_tick(uint32_t now)
{
    uint32_t i, pushed = 0;
    if (!px.on)
        return;
    if (now - px.last_req > 3000u || plat_usb_session() != px.session) {
        px.on = 0;                             /* the editor went away: asleep again */
        return;
    }
    if (now - px.last_scan < 20u)
        return;
    px.last_scan = now;
    if (cur_preset != px.preset) {             /* another preset: the editor reads everything again */
        px.preset = cur_preset;
        for (i = 0; i < PX_NPARAMS; i++)
            px.sent[i] = px_get(px_knob((int)i));
        px_begin(9);
        px_byte((uint32_t)(cur_preset + 1));
        px_send();
        return;
    }
    if (set.page != px.page_sent && plat_sysex_room() >= 16u) {   /* the FM-1 turned to another page: PAGE */
        px.page_sent = set.page;
        px_begin(16);
        px_byte(set.page);
        px_send();
    }
    if (now - px.last_step_push >= 40u && plat_sysex_room() >= 16u
        && (sq.step != px.step_sent || sq.running != px.run_sent || (grid_version & 0x7Fu) != px.ver_sent)) {
        px.last_step_push = now;               /* the step playing, or a new pattern: STEP */
        px.step_sent = sq.step;
        px.run_sent = sq.running;
        px.ver_sent = (uint8_t)(grid_version & 0x7Fu);
        px_begin(13);
        px_byte(px.step_sent);
        px_byte(px.run_sent);
        px_byte(px.ver_sent);
        px_send();
    }
    for (i = 0; i < PX_NPARAMS && pushed < 4u; i++) {   /* a few a pass, the latest value of each */
        int32_t v = px_get(px_knob((int)i));
        if (v == px.sent[i] || plat_sysex_room() < 48u)
            continue;
        px.sent[i] = v;
        px_begin(8);
        px_value((int)i);
        px_send();
        pushed++;
    }
}

void app_ui_init(void)
{
    theme_apply(opt.v[OP_COLOR]);
    touch_on(1);
    lcd_fill(0, 0, 240, 240, C_BLACK);
    intro_on = 1;
    intro_t0 = plat_ms();
    ui.redraw = 1;
}

void app_frame(void)
{
    static int32_t last_note = -2;
    static uint8_t last_acc, last_slide, last_step = 255, last_run;
    static uint32_t last_seed, last_count, last_grid;
    static int last_batt = -2;
    uint32_t now = plat_ms();
    input();
    speak();
    ann_tick(now);
    px_tick(now);
    if (intro_on) {                            /* the intro: its frames until it ends or a key is touched */
        static uint32_t last_intro;
        uint32_t ms = now - intro_t0;
        if (ui.keys || ui.btn || ms >= INTRO_END_MS) {
            intro_on = 0;
            anim_beats = 0.0f;                 /* (the same scene a round on) */
            lcd_fill(0, 0, 240, 240, C_BLACK);
            ui.redraw = 1;
        } else {
            if (now - last_intro >= 30u) {
                last_intro = now;
                draw_intro(ms);
            }
            return;
        }
    }
    if (plat_battery() != last_batt) {         /* the battery's bars (header) */
        last_batt = plat_battery();
        ui.redraw = 1;
    }
    if (ui_note != last_note || ui_accent != last_acc || ui_slide != last_slide || sq.step != last_step
        || sq.running != last_run || set.pattern.seed != last_seed || set.mutation_counter != last_count || grid_version != last_grid) {
        last_grid = grid_version;
        last_note = ui_note;
        last_acc = ui_accent;
        last_slide = ui_slide;
        last_step = sq.step;
        last_run = sq.running;
        last_seed = set.pattern.seed;
        last_count = set.mutation_counter;
        if (ui.opts || ui.save || ui.list || ui.edit)
            ui.redraw = 1;                     /* (the main page: nothing of this shows; its header, below) */
    }
    {                                          /* the main page's header: the preset, PLAY or NEXT */
        static uint32_t last_head = 0xFFFFFFFFu;
        uint32_t hd = (uint32_t)(cur_preset + 1) | (uint32_t)sq.running << 8 | (uint32_t)(pend_preset >= 0 || pend_gen) << 9;
        if (hd != last_head) {
            last_head = hd;
            redraw_head = 1;
        }
    }
    if (ui.list && now >= ui.list_until) {
        ui.list = 0;
        ui.redraw = 1;
    }
    if (ui.msg_until && now >= ui.msg_until) {
        ui.msg_until = 0;
        ui.redraw = 1;
    }
    {                                          /* the ride moves at the tempo while the sequencer runs */
        static uint32_t last_anim;
        uint32_t dt = now - last_anim;
        if (dt >= ANIM_MS) {
            last_anim = now;
            if (sq.running && dt < 500u) {
                anim_beats += (float)dt * 0.001f / (4.0f * sq.period);
                if (anim_beats > RIDE_CYCLE)   /* (keeps the floats fine: the biomes have come round) */
                    anim_beats -= RIDE_CYCLE;
                if (!ui.redraw && !ui.opts && !ui.save && !ui.list && !ui.edit)
                    draw_ride();
            }
        }
    }
    if (ui.redraw) {
        ui.redraw = 0;
        redraw_head = 0;
        redraw_low = 0;
        draw();
    } else {
        if (redraw_head) {
            redraw_head = 0;
            cv_begin(240, 32, C_BLACK);
            draw_header();
            cv_blit(0, 0);
        }
        if (redraw_low) {
            redraw_low = 0;
            cv_begin(240, 240 - (ANIM_Y + ANIM_H), C_BLACK);
            draw_lower();
            cv_blit(0, ANIM_Y + ANIM_H);
        }
    }
}

/* backup and restore over USB (fm1-base: tools/fm1_backup.py, --magic AT64): the settings and the four preset banks.
 * Saving happens only on SAVE, so there is nothing to flush; while a backup streams, SAVE waits */
int app_backup_playing(void) { return sq.running; }
void app_backup_flush(void) {}
void app_backup_hold(int on) { backup_hold = (uint8_t)on; }
void app_backup_restored(void)
{
    store_load();
    cur_preset = -1;
    pend_preset = -1;
    pend_gen = 0;
    set_dirty = 0;
    post(EV_APPLY, 0, 0);
    ui.redraw = 1;
}

#ifdef PLAT_HOST
int app_expect(const char *what, int *got)
{
    if (!strcmp(what, "note"))
        *got = ui_note;
    else if (!strcmp(what, "octave"))
        *got = set.octave;
    else if (!strcmp(what, "page"))
        *got = set.page;
    else if (!strcmp(what, "dirty"))
        *got = set_dirty;
    else if (!strcmp(what, "accent"))
        *got = ui_accent;
    else if (!strcmp(what, "slide"))
        *got = ui_slide;
    else if (!strcmp(what, "wave"))           /* the WAVE list's entry, 0 (SAW) .. AT_NOSC - 1 (SQUARE) */
        *got = at_osc_index(set.param[AT_WAVE]);
    else if (!strcmp(what, "cutoff"))
        *got = (int)(set.param[AT_CUTOFF] * 100.0f + 0.5f);
    else if (!strcmp(what, "watching"))       /* the web editor's WATCH: on while it keeps asking */
        *got = px.on;
    else if (!strcmp(what, "knobcc"))         /* the knob CCs sent (K1..K4 as CC 74..77) */
        *got = (int)knob_cc_count;
    else if (!strcmp(what, "reso"))
        *got = (int)(set.param[AT_RESONANCE] * 100.0f + 0.5f);
    else if (!strcmp(what, "envmod"))
        *got = (int)(set.param[AT_ENVMOD] * 100.0f + 0.5f);
    else if (!strcmp(what, "running"))
        *got = sq.running;
    else if (!strcmp(what, "step"))
        *got = sq.step;
    else if (!strcmp(what, "seed"))
        *got = (int)(set.pattern.seed & 0x7FFFFFFFu);
    else if (!strcmp(what, "mutations"))
        *got = (int)set.mutation_counter;
    else if (!strcmp(what, "root"))
        *got = set.root;
    else if (!strcmp(what, "tempo"))
        *got = set.tempo;
    else if (!strcmp(what, "drive_type"))
        *got = (int)set.fx[FX_DRIVE_TYPE];
    else if (!strcmp(what, "dly_mix"))
        *got = (int)(set.fx[FX_DLY_MIX] * 100.0f + 0.5f);
    else if (!strcmp(what, "edit"))
        *got = ui.edit;
    else if (!strcmp(what, "cursor"))
        *got = ui.cursor;
    else if (!strncmp(what, "gate", 4) && what[4])   /* gateN: step N rest 0, note 1, tie 2 */
        *got = sq.grid.gate[atoi(what + 4) & 63] ? (sq.grid.tie[atoi(what + 4) & 63] ? 2 : 1) : 0;
    else if (!strncmp(what, "acc", 3) && what[3])
        *got = sq.grid.accent[atoi(what + 3) & 63];
    else if (!strncmp(what, "sld", 3) && what[3])
        *got = sq.grid.slide[atoi(what + 3) & 63];
    else if (!strncmp(what, "semi", 4) && what[4])   /* semiN: step N, semitones from the root */
        *got = acid_semi_of(sq.grid.deg[atoi(what + 4) & 63], sq.grid.oct[atoi(what + 4) & 63], set.scale);
    else if (!strcmp(what, "scale"))
        *got = set.scale;
    else if (!strcmp(what, "list"))
        *got = ui.list;
    else if (!strcmp(what, "listcur"))
        *got = ui.list_cur;
    else if (!strcmp(what, "preset"))
        *got = cur_preset;
    else if (!strcmp(what, "save"))
        *got = ui.save;
    else if (!strcmp(what, "opts"))
        *got = ui.opts;
    else if (!strcmp(what, "optcur"))
        *got = ui.opt_cur;
    else if (!strcmp(what, "optval"))          /* the value of the item under the cursor */
        *got = opt.v[ui.opt_cur];
    else if (!strcmp(what, "color"))
        *got = opt.v[OP_COLOR];
    else if (!strcmp(what, "drift"))
        *got = voice.drift;
    else if (!strcmp(what, "saveslot"))
        *got = ui.save_slot;
    else if (!strcmp(what, "steps"))
        *got = set.steps;
    else if (!strcmp(what, "stepgt15"))
        *got = sq.step > 15;
    else if (!strcmp(what, "samepage1")) {    /* the steps outside the first page as before the last change */
        int k, same = 1;
        for (k = 16; k < ACID_MAX_STEPS; k++)
            same = same && sq.grid.gate[k] == sq_before.gate[k] && sq.grid.deg[k] == sq_before.deg[k]
                   && sq.grid.oct[k] == sq_before.oct[k] && sq.grid.accent[k] == sq_before.accent[k]
                   && sq.grid.slide[k] == sq_before.slide[k] && sq.grid.tie[k] == sq_before.tie[k];
        *got = same;
    } else if (!strcmp(what, "pendgen"))
        *got = pend_gen;
    else if (!strcmp(what, "pending"))
        *got = pend_preset;
    else if (!strcmp(what, "npresets")) {
        int k, n = 0;
        for (k = 0; k < NPRESETS; k++)
            n += presets[k].used;
        *got = n;
    } else if (!strcmp(what, "locked"))
        *got = set.locked;
    else if (!strcmp(what, "notes"))
        *got = acid_semi_of(0, 0, 0) + set.pattern.pitch_length;
    else
        return 0;
    return 1;
}
#endif
