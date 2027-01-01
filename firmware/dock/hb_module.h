/* SPDX-License-Identifier: GPL-3.0-only */
/* fm1-dock's module interface, version 1: what a module exports (hb_module_t, the descriptor at
 * the start of its image) and what the host gives it (hb_host_t, passed to init). Tables only: a
 * module links against nothing of the host's, and the host checks `abi` before any call.
 *
 * A module runs in place from flash and has one fixed RAM region (HB_MOD_RAM), shared by all
 * modules: only one runs at a time. The host copies its .data there, clears its .bss and calls
 * init(); switching away calls release(). render() runs in the audio interrupt; everything else
 * runs in the main loop.
 *
 * Rules (as Dinghy's, docs/RULES.md): integers only, no 64-bit division, no hardware registers,
 * no waiting. Draw only below HB_TOP (the host's line at the top). */
#ifndef HB_MODULE_H
#define HB_MODULE_H
#include <stdint.h>

#define HB_ABI 2u                               /* 2: flags, midi(), blit(), text_w(), key events */

/* memory a module may use (modules/module.ld places .data / .bss here) */
#define HB_MOD_RAM      0x01C30000u             /* .data + .bss, 272 KiB */
#define HB_MOD_RAM_SIZE 0x44000u
#define HB_MOD_RT       0x01C04000u             /* .ram_text, 16 KiB: call it through a pointer (XIP -> RAM is */
#define HB_MOD_RT_SIZE  0x4000u                 /* beyond the 23-bit call range), see HB_FAR */

#define HB_TOP 24                               /* screen rows above this are the host's (not with HB_F_SCREEN) */

/* hb_module_t.flags */
#define HB_F_SCREEN 1u                          /* all of the screen is the module's: the host draws only its picker */
#define HB_F_PANEL  2u                          /* all keys and buttons are the module's, OCT- / OCT+ / HOME too, as
                                                 * events; the host plays no note itself. HOME held 1.5 s alone opens
                                                 * the picker (the module gets the HOME release first) */
#define HB_F_DATA   4u                          /* the descriptor has data(): what the computer sends the module
                                                 * (tools/dock.py's MODULE frames) reaches it */
#define HB_F_MIDI_RT 16u                        /* midi() gets clock, start, continue and stop (F8 FA FB FC, d1 = d2 = 0)
                                                 * in the audio interrupt, just before render(): at most a block late,
                                                 * whatever the main loop is doing (drawing). Without the flag they come
                                                 * in the main loop, as before */
#define HB_F_ASK    32u                         /* a panel module whose keys play pitches asks the host for each key's
                                                 * note (hb_key_note, "Keys and notes" below): TRANSPOSE, PLAY's scale
                                                 * lock reach its keys. Without it the host leaves them alone */
#define HB_F_EXPR   64u                         /* the SMK-37's pedal jack, OPTIONS > PEDAL EXPRESSION, reaches the synth
                                                 * as CC 11 on the keys' channel (127: full; never on an FM-1). Without
                                                 * the flag the pedal's CC 11 goes out only (USB, BLE, the jack) */
#define HB_F_DRAW_MIDI 128u                     /* MIDI in (USB, BLE, the jack: notes, CCs, the pedal, clock too without
                                                 * HB_F_MIDI_RT) reaches midi() / note() also while the host waits for the screen
                                                 * within the module's own draw(): a redraw does not hold a note up. Without it
                                                 * all of it waits for draw()'s end (tests/midi_late_test.py says how long). Only
                                                 * for a module whose handlers are safe there: they do not draw (it does nothing
                                                 * then, and all is drawn again), load or save, and draw() clears its "redraw"
                                                 * flags before it draws, not after. Bank select and program change always wait,
                                                 * and what came after them. An older host does none of it. docs/RESPONSIVE.md: the checklist */
#define HB_F_XBTN   8u                          /* the SMK-37's own buttons reach ui() too, as HB_BTN_KNOB_BANK ..
                                                 * HB_BTN_RIGHT (never on an FM-1); their LEDs are HB_LED_XBTN(id) */

/* ui() events: kind in the top byte, the id below; arg is the encoder's clicks */
enum {
    HB_EV_BTN_DOWN = 0x01000000u,               /* | button id (BTN_FX ...; not OCT-/OCT+/HOME: the host's) */
    HB_EV_BTN_UP   = 0x02000000u,
    HB_EV_ENC      = 0x03000000u,               /* | encoder id (ENC_SELECT ... ENC_PRESETS), arg = clicks */
    HB_EV_KEY_DOWN = 0x04000000u,               /* | note key k (0 = F3 .. 26 = G5): HB_F_PANEL only; arg = the
                                                 * velocity (1..127) of a key whose force is sensed, 0 if not */
    HB_EV_KEY_UP   = 0x05000000u,
    HB_EV_KEY_PRESSURE = 0x06000000u,           /* | key k held, arg = its pressure 0..127 (aftertouch; sensed keys,
                                                 * HB_F_PANEL only; a module with midi() but no panel gets An) */
};
#define HB_EV_KIND(ev) ((ev) & 0xFF000000u)
#define HB_EV_ID(ev)   ((ev) & 0xFFu)

/* panel ids, as platform.c names them */
enum { HB_BTN_OCT_DOWN = 0, HB_BTN_OCT_UP = 1, HB_BTN_FX = 2, HB_BTN_SEL = 3, HB_BTN_ENV = 4, HB_BTN_LFO = 5,
       HB_BTN_EDIT = 6, HB_BTN_GLO = 7, HB_BTN_HOME = 8, HB_BTN_SAVE = 9, HB_BTN_ARP = 10, HB_BTN_SEQ = 11,
       HB_BTN_PLAY = 12, HB_BTN_REC = 13 };
enum { HB_ENC_SELECT = 0, HB_ENC_ALGORITHM = 1, HB_ENC_KNOB1 = 2, HB_ENC_KNOB2 = 3, HB_ENC_KNOB3 = 4,
       HB_ENC_KNOB4 = 5, HB_ENC_PRESETS = 6 };
#define HB_LED_KEY(k) (14u + (k))               /* note key k's LED (0 = F3 .. 26 = G5) */
/* the SMK-37's buttons beyond the FM-1's (HB_F_XBTN), and their LEDs: not HB_LED_KEY's ids, which are the keys' */
enum { HB_BTN_KNOB_BANK = 14, HB_BTN_FADER_BANK = 15, HB_BTN_LEFT = 16, HB_BTN_RIGHT = 17 };
#define HB_LED_XBTN(id) (0x80u | (id))
/* SMK-37 pad indicators: 0 restores the pad's idle color, 1 marks a downbeat, 2 marks another beat.
 * Pads 0..7 are the top row, left to right. A held pad retains its press color. */
#define HB_LED_PAD(p) (0xA0u + (p))

/* the descriptor: at the start of the module's image (modules/module.ld) */
#ifndef HB_DESC
#ifdef HB_PART                                  /* a part of a pack (modules/lib/pack.c): its descriptor by the name
                                                 * HB_PART (-DHB_PART=pack_arp2600), the module's own is the pack's */
#define HB_DESC const hb_module_t HB_PART __attribute__((used))
#else
#define HB_DESC const hb_module_t hb_module __attribute__((section(".hb_desc"), used))
#endif
#endif
/* a call from flash into the module's .ram_text: through a pointer the compiler cannot fold */
static inline void *hb_far(void *p) { void *volatile q = p; return q; }
#define HB_FAR(fn) ((__typeof__(&fn))hb_far((void *)&fn))

#define HB_RGB(r, g, b) ((uint16_t)((((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | ((b) >> 3)))

/* one key's force readings (hb_host_t.key_sense) */
typedef struct hb_key_sense {
    uint8_t state;                              /* 0 open, 1 touched, 2 down, 3 lifting (sense.c's) */
    uint8_t vel;                                /* the last landing's velocity */
    uint16_t v;                                 /* the last reading pulled up (1023 open .. ~186 the diode) */
    uint16_t d;                                 /* the last driven reading (0: none), HB_SENSE_DBASE: no pill */
    uint16_t dland;                             /* the driven reading the velocity came from */
} hb_key_sense_t;
#define HB_SENSE_DBASE 185u

typedef struct hb_host {
    uint32_t abi;                               /* HB_ABI */
    uint32_t size;                              /* sizeof(hb_host_t): later versions only append */
    /* time */
    uint32_t (*ms)(void);                       /* milliseconds since power-on */
    uint32_t (*ticks)(void);                    /* the 24 MHz counter (busy time, not for waiting) */
    /* the log: a ring in RAM that survives a reset (tools/dock.py log) */
    void (*log)(const char *s);
    void (*log_u32)(const char *s, uint32_t v); /* s then v in hex */
    /* the screen, 240 x 240, RGB565; text sizes 0 (16 px) and 1 (32 px) */
    void (*fill)(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c);
    void (*text)(int32_t x, int32_t y, int32_t w, uint32_t big, const char *s, uint16_t fg, uint32_t center);
    /* a canvas (up to 240 x 96): drawn off screen, then put on it in one go */
    void (*cv_begin)(int32_t w, int32_t h, uint16_t bg);
    void (*cv_rect)(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c);
    void (*cv_line)(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c);
    void (*cv_pixel)(int32_t x, int32_t y, uint16_t c);
    void (*cv_text)(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t fg);
    void (*cv_blit)(int32_t x, int32_t y);
    /* LEDs: buttons by id, note keys HB_LED_KEY(k); on: 0 off, 1 lit, 2 the glow (a dim light: what
     * could be pressed; a host before the glow lights it) */
    void (*led)(uint32_t id, uint32_t on);
    uint32_t (*rand)(void);
    /* this module's own settings record (up to 240 bytes), kept in flash when nothing plays (the host writes it once
     * the sound has been quiet 1.5 s, 2 s after the change, and only if it differs from the flash's; save() itself
     * only copies it: call it as often as it changes) */
    int (*load)(void *p, uint32_t n);           /* 0: loaded */
    void (*save)(const void *p, uint32_t n);
    void (*midi_send)(uint32_t st, uint32_t d1, uint32_t d2);
    uint32_t (*master)(void);                   /* the MASTER pot as a gain, Q12 (the host applies it) */
    /* ABI 2 */
    void (*blit)(int32_t x, int32_t y, int32_t w, int32_t h, const uint16_t *px);   /* pixels as the panel takes
                                                 * them (RGB565, high byte first); done when it returns */
    int32_t (*text_w)(uint32_t big, const char *s);   /* the width text() / cv_text() give s */
    /* this module's own 8 KiB of flash (found by its name), for what does not fit its settings
     * record (user presets): up to HB_BANK_MAX bytes with a CRC, p in the module's RAM; a save
     * erases the bank (the sound stalls ~100 ms) and is read back. A save that fails (not 0: no bank
     * free, or the flash) is also said by the host, NOT SAVED over the screen for 2.5 s, once until the
     * next button: a module need not say it, and should not say SAVED before it has the answer. A computer can read, write and
     * erase a bank too (the page's Presets, tools/dock.py bank-get / bank-put): a module that plays when its bank is
     * written or erased is stopped before (release()) and started after (init()), so it loads what is there */
    int (*bank_load)(void *p, uint32_t n);      /* 0: loaded (n as saved) */
    int (*bank_save)(const void *p, uint32_t n);
    /* the keys' force (Velo's sensing, by way of CS-1, in the host's key scan; a module checks size first): the
     * keys whose force is sensed now (bit k, 0: none / off: the bottom two rows, 20 keys); one key's
     * readings; and, while this module runs, the sensing's own settings (on, DRIVE 0..4, the
     * velocity curve x 100, the reading of the lightest press that seats) */
    uint32_t (*sense_keys)(void);
    int (*key_sense)(uint32_t k, hb_key_sense_t *out);   /* 0: filled */
    void (*sense_set)(uint32_t on, uint32_t drive, uint32_t curve, uint32_t ceil);
    /* more banks than the first (a module checks size first): bank idx 1..HB_BANK_IDX_MAX, each found by
     * the module's name and idx, up to HB_BANK_MAX bytes with a CRC (FM-1 SID's songs, a few banks each).
     * load: up to n bytes into p (in the module's RAM), returns their length, -1 none (n 0: the length
     * only); save: n bytes from p, n 0 gives the bank back; free: banks a save could still take. The
     * bank area is 9 banks for every module here: a save may find none (-1) */
    int (*bank_load_n)(uint32_t idx, void *p, uint32_t n);
    int (*bank_save_n)(uint32_t idx, const void *p, uint32_t n);
    uint32_t (*bank_free)(void);
    /* the second core (a module checks size first), from render() only: c1_run hands it fn(arg), one job at a
     * time, and returns 1 when it took it, 0 when there is none (not started, still being screened in the
     * first ~0.75 s, failed its checks, or a job is out): then the module does the work itself. c1_wait waits for the job: 0 done; -1 it did not end in
     * time: core 1 is held from then on and the module does the work itself (so a job must stand being
     * run again from the start, from where core 1 left its state). Between the two the module
     * must not touch what the job reads or writes; render() waits before it returns (the host waits for
     * a job left out). fn runs on core 1 from the module's flash or .ram_text, on a 2.8 KiB stack, with
     * the same rules as render(), and no host call but ticks() */
    int (*c1_run)(void (*fn)(uint32_t), uint32_t arg);
    int (*c1_wait)(void);
    /* the board the host runs on (a module checks size first): HB_BOARD_FM1, HB_BOARD_SMK37 (its K5..K8 are
     * the FM-1's KNOB1..4, for a module that names them) */
    uint32_t board;
    /* a panel module (HB_F_PANEL) with its own octave says the note its key 0 (F3) plays, n 0 none (the host's
     * octave): an SMK-37's outer keys, the host's, go on from it (a module checks size first) */
    void (*key_base)(uint32_t n);
    /* a data pack in the dock (HB_F_PACK, "Data packs" below), found by its name: where its bytes are, read in
     * place from flash as the module's own code is, and *size their length; 0: no such pack here. What it returns
     * holds until release(): a pack added or deleted restarts the module playing (a module checks size first) */
    const void *(*pack_find)(const char *name, uint32_t *size);
    /* Keys and notes (1.1; a module checks size first: hb_key_note, hb_play_entry below). key_note: key k (0..26) of
     * an HB_F_ASK module goes down (vel > 0) or up (0) and would play note: the note to play (TRANSPOSE, PLAY's scale
     * lock), or HB_NO_NOTE (none: PLAY's arpeggio took the key, or past MIDI's notes). At key up it answers what it
     * gave at key down, whatever changed since. play_entry: the module's own "a key plays this note" (vel 0: lets go),
     * what its key down / up do once they have their note (its voices, its own MIDI out); the host's arpeggio and
     * sequencer play it from the main loop, never from the audio interrupt. From init(), once */
    uint32_t (*key_note)(uint32_t note, uint32_t k, uint32_t vel);
    void (*play_entry)(void (*play)(uint32_t note, uint32_t vel));
    /* a module of parts, each on its own MIDI channel (a pack, modules/lib/pack.c): the channel (0..15) the unit's keys play it on
     * from now, and PLAY's arpeggio and steps from the next one they start (each keeps the channel it began on; 0 at
     * the module's start). MIDI out follows it when MIDI CH is ALL (a module checks size first) */
    void (*key_ch)(uint32_t ch);
    /* the sound playing now, as the synth names it ("B3 ORGAN Gospel PERC": its name and its sound, in memory the
     * module keeps; "" none), for whoever shows or follows it (FM-1 Big Screen shows it, and its Rich sound plays the
     * closest instrument); called when it changes (a module checks size first) */
    void (*sound_name)(const char *s);
    /* within draw(), in a calculation that takes longer than 4 ms without a drawing call: MIDI in that waits is handed
     * over now, to a module with HB_F_DRAW_MIDI (else, and outside draw(), nothing happens). Every 2 ms or so (a module
     * checks size first) */
    void (*breathe)(void);
} hb_host_t;
enum { HB_BOARD_FM1 = 0, HB_BOARD_SMK37 = 1 };
/* the host has field f of hb_host_t (an older one ends before it) */
#define HB_HOST_HAS(h, f) ((h)->size >= (uint32_t)(__builtin_offsetof(hb_host_t, f) + sizeof (h)->f))
/* the note a panel module's key 0 plays now, told to the host (an older one has no use for it): from draw(), every
 * pass, so an SMK-37's outer keys follow the module's own OCT buttons at once */
static inline void hb_key0(const hb_host_t *h, int32_t note)
{
    if (HB_HOST_HAS(h, key_base) && note > 0 && note < 128)
        h->key_base((uint32_t)note);
}
#define HB_NO_NOTE 0xFFu                        /* key_note: no note for this key */
/* key k (0..26) goes down (vel > 0) or up (0) and would play note: the note it plays (an older host: note itself).
 * In the one place a key becomes a note: note = hb_key_note(H, 53 + 12 * oct + k, k, vel); at key up too */
static inline uint32_t hb_key_note(const hb_host_t *h, uint32_t note, uint32_t k, uint32_t vel)
{
    return HB_HOST_HAS(h, key_note) ? h->key_note(note, k, vel) : note;
}
static inline void hb_play_entry(const hb_host_t *h, void (*play)(uint32_t note, uint32_t vel))   /* from init() */
{
    if (HB_HOST_HAS(h, play_entry))
        h->play_entry(play);
}
#define HB_BANK_MAX 8176u
#define HB_BANK_IDX_MAX 255u

typedef struct hb_param {
    const char *name;
    int32_t lo, hi, def;
} hb_param_t;

typedef struct hb_module {
    uint32_t abi;                               /* HB_ABI */
    const char *name;
    int  (*init)(const hb_host_t *h);           /* 0: ready; anything else and the host falls back */
    void (*release)(void);                      /* notes are cut, the module is switched away */
    void (*note)(uint32_t ch, uint32_t key, uint32_t vel);   /* vel 0: note off */
    void (*cc)(uint32_t ch, uint32_t num, uint32_t val);
    void (*render)(int32_t *out, uint32_t n);   /* audio interrupt: add n stereo frames (L R, Q15) into out */
    void (*ui)(uint32_t ev, int32_t arg);
    void (*draw)(uint32_t full);                /* main loop, often: draw what changed (full: all of it) */
    const hb_param_t *params;                   /* for a generic page (may be 0) */
    uint32_t n_params;
    uint32_t flags;                             /* HB_F_SCREEN, HB_F_PANEL */
    void (*midi)(uint32_t st, uint32_t d1, uint32_t d2);   /* 0: note() / cc() only; else every channel message */
    /* HB_F_DATA only (a descriptor without the flag ends at midi): a MODULE frame's payload from the
     * computer, up to HB_DATA_MAX bytes, in the main loop; 0: taken, else the module's own error (1..255),
     * which goes back to the computer. Nothing of it is kept by the host */
    int (*data)(const uint8_t *p, uint32_t n);
} hb_module_t;
#define HB_DESC_MIN ((uint32_t)__builtin_offsetof(hb_module_t, data))   /* a descriptor without HB_F_DATA */
#define HB_DATA_MAX 512u
/* A file to a module (tools/dock.py send, the pages' WebMIDI): data() gets 'B' [size u32][arg u32] (a
 * file begins: arg is the module's, FM-1 SID's subtune), then 'D' [at u32][bytes] in order from at 0 (the
 * computer sends a chunk again when no answer came: one already taken is taken again), then 'E' (all of it
 * is there). Into the module's RAM only: the flash is the host's, and nothing of the file outlives the
 * module's switching away. */
enum { HB_FILE_BEGIN = 'B', HB_FILE_DATA = 'D', HB_FILE_END = 'E' };

/* A module in flash (and in a .dock file; .hrbr before 0.5): this header, the relocations, then the image.
 *   image: .text + .rodata (code_size), .data's initial values (data_size), .ram_text (rt_size)
 * The image starts at the first 256-byte boundary after the relocations, linked to run there (`base`); relocs[] are offsets of 32-bit words in the image that
 * hold module addresses. Whoever moves it adds (new base - base) to them and sets base. The
 * descriptor is at image offset desc. crc is CRC-32 over the header up to crc, the relocations
 * and the image. */
#define HB_MAGIC 0x52425248u                    /* "HRBR" */
typedef struct {
    uint32_t magic, abi, flags;
    char name[24];
    uint32_t version;
    uint32_t code_size, data_size, bss_size, rt_size;
    uint32_t worst_cycles;                      /* per 256-frame block, measured (0: unknown) */
    uint32_t desc;                              /* the descriptor's offset in the image */
    uint32_t base;                              /* the image's run address */
    uint32_t n_relocs;
    uint32_t reserved;                          /* 0 */
    uint32_t crc;
} hb_file_t;                                    /* 80 bytes; then n_relocs u32, 0xFF to a 256-byte boundary, the image */

/* the slot table: one 4 KiB sector of these; an entry is written after its module, and an
 * erased entry (all 0xFF) ends the table */
#define HB_SLOT_MAGIC 0x544F4C53u               /* "SLOT" */
#define HB_SLOTS 32u
typedef struct {
    uint32_t magic;
    uint32_t at;                                /* XIP address of the hb_file_t */
    uint32_t size;                              /* header + relocs + image */
    uint32_t crc;                               /* the module's hb_file_t.crc */
} hb_slot_t;

/* Probes (tools/probe.py): a program that runs once, from RAM, to measure or test something on
 * the FM-1 and in fm1-emu alike; never written to flash. Built as a module (hb_file_t.flags
 * HB_F_PROBE, probes/probe.ld), sent with BEGIN / DATA, run with RUN: the host relocates it where
 * it was received (code from HB_MOD_RAM up), puts its .data / .bss at HB_PROBE_RAM, calls run()
 * in the main loop (the module stopped, interrupts on) and replies with what it wrote to out.
 * The result is in NOINIT: a probe that crashes or hangs into the watchdog leaves its output so
 * far and the crash's PC, for RESULT after the reboot. Unlike a module, a probe may do anything
 * (wait, turn interrupts off, read hardware registers); the flash is the host's alone. */
#define HB_F_PROBE      0x100u                  /* hb_file_t.flags */
#define HB_PROBE_MAGIC  0x424F5250u             /* "PROB" */
#define HB_PROBE_FILE   0x30000u                /* a probe's file: 192 KiB */
#define HB_PROBE_RAM    (HB_MOD_RAM + HB_PROBE_FILE)   /* its .data + .bss, 80 KiB */
#define HB_PROBE_RAM_SIZE (HB_MOD_RAM_SIZE - HB_PROBE_FILE)
#define HB_PROBE_OUT    8192u                   /* its output */
#define HB_PROBE_ARG    512u                    /* its argument (RUN's payload) */
typedef struct hb_probe_ctx {
    const hb_host_t *host;                      /* the module service table (ticks, log, ...) */
    const uint8_t *arg;                         /* RUN's argument */
    uint32_t arg_n;
    uint8_t *out;                               /* HB_PROBE_OUT bytes, in NOINIT */
    volatile uint32_t out_n;                    /* what of out is the result (kept as it grows: a crash keeps it) */
    void (*wdt_feed)(void);                     /* the watchdog bites after 8 s */
    uint32_t ticks_per_us;                      /* host->ticks(): TIMER4, 24 */
} hb_probe_ctx_t;
typedef struct hb_probe {
    uint32_t magic;                             /* HB_PROBE_MAGIC */
    const char *name;
    int32_t (*run)(hb_probe_ctx_t *c);          /* its return value goes to the computer */
} hb_probe_t;
#define HB_PROBE const hb_probe_t hb_module __attribute__((section(".hb_desc"), used))

/* Effects: a module of another kind (hb_file_t.flags HB_F_FX, tools/hbmod.py `kind = effect`, modules/fx.ld). The
 * host runs one effect on what the module playing renders, before the EQ, under whatever synth plays: OPTIONS,
 * EFFECT picks it among those in the dock and shows its values. An effect is added and removed as a synth is (the
 * page, tools/dock.py deploy / delete) and takes room in the same flash; it is not in the list of synths.
 *
 * It runs in place from flash and has a RAM of its own, HB_FX_RAM, 24 KiB of the host's: a synth keeps all of
 * HB_MOD_RAM. No .ram_text. Its descriptor is an hb_fx_t at the start of its image:
 *   init()   in the main loop when the effect is picked: its .data copied, its .bss cleared; 0: ready
 *   set()    in the main loop: value k of its params (within min..max); once each after init(), then as the
 *            player turns them. Make it safe against run(), which may interrupt it (one word written last)
 *   run()    in the audio interrupt, after the synth's render: n frames (up to 256) interleaved L R, each
 *            +-32767, changed in place. Integers; no host call; its time counts as the synth's: when the blocks
 *            run late with an effect on, the host drops the effect first (TOO SLOW) and the synth plays on
 * The host keeps each effect's values (the EFFECT record) and draws its page from params: up to HB_FX_PARAMS,
 * each a name, a range, where it starts, its step a detent, and a unit ("%", "ms", "" ...).
 * Two more, both optional (0: the params' name, the number and its unit), for an effect whose lines depend on
 * one another (modules/fxtrio: a MODE, and what the other three are called in it), asked in the main loop when
 * the page is drawn:
 *   label()  value k's name now (0: params[k].name)
 *   show()   value k's v as text into out, up to 11 characters and a 0 ("FLANGER", "185 ms") */
/* Data packs: read-only data a module uses but does not carry (Vector37's wavetables), added, kept and deleted as
 * a module is (tools/hbmod.py --pack, `needs =` in a module.cfg): an hb_file_t flagged HB_F_PACK whose image is the
 * data (code_size its length), with no relocations, no descriptor (desc 0) and nothing in RAM. Not in the list of
 * synths: a module finds one by name (hb_host_t.pack_find) and reads it where it is. One added stands in for the
 * image's of its name, as a module does. */
#define HB_F_PACK       0x1000u                 /* hb_file_t.flags */

#define HB_F_FX         0x800u                  /* hb_file_t.flags */
#define HB_FX_ABI       1u
#define HB_FX_RAM       0x01C1A000u             /* an effect's .data + .bss */
#define HB_FX_RAM_SIZE  0x6000u
#define HB_FX_PARAMS    4u
typedef struct {
    const char *name, *unit;
    int16_t min, max, def, step;
} hb_fx_param_t;
typedef struct hb_fx {
    uint32_t abi;                               /* HB_FX_ABI */
    const char *name;
    uint32_t n_params;                          /* 0..HB_FX_PARAMS */
    const hb_fx_param_t *params;
    int (*init)(void);
    void (*set)(uint32_t k, int32_t v);
    void (*run)(int32_t *lr, uint32_t n);
    const char *(*label)(uint32_t k);
    void (*show)(uint32_t k, int32_t v, char *out);
} hb_fx_t;
#define HB_FX const hb_fx_t hb_module __attribute__((section(".hb_desc"), used))

/* BLUETOOTH: BLE-MIDI as an add-on (1.1; before it a fixed slot of every image): an hb_file_t flagged HB_F_BLE
 * (tools/hbmod.py `kind = ble`, modules/ble.ld, modules/ble), at most one in the dock. Its descriptor is HX's
 * (firmware/src/ble/hx.h hx_api_t) at the start of its image; it runs in place from flash beside whatever synth plays,
 * its interrupts its own, with RAM of its own: .data + .bss at HB_BLE_RAM, .ram_text at HB_BLE_RT, both the host's
 * (a synth keeps all of HB_MOD_RAM). The host sets them up at boot, before HX's init; added or removed, the unit
 * restarts. */
#define HB_F_BLE        0x2000u                 /* hb_file_t.flags */
#define HB_BLE_RAM      0x01C18000u             /* its .data + .bss */
#define HB_BLE_RAM_SIZE 0x2000u
#define HB_BLE_RT       0x01C03F00u             /* its .ram_text: the last of the host's RAM for code (app.ld RAMTEXT),
                                                 * inside the window code may run from (dock.c hb_pc_limits) */
#define HB_BLE_RT_SIZE  0x100u

/* BIG SCREEN: the screen shown on a computer or phone (Big Screen v2, konsumer/foma bigscreen, the viewers
 * pfkellogg/fm1-mirror and its Android one), as an add-on: an hb_file_t flagged HB_F_MIRROR (tools/hbmod.py
 * `kind = mirror`, modules/mirror.ld, modules/mirror), at most one in the dock. Its descriptor is hb_mirror_t
 * (firmware/dock/hb_mirror.h) at the start of its image; it runs in place from flash, in the main loop only, with RAM
 * of its own at HB_MI_RAM; no RAM for code. The host hands it every rectangle drawn (lcd.c), while a viewer looks;
 * added or removed, the unit restarts. */
#define HB_F_MIRROR     0x4000u                 /* hb_file_t.flags */
#define HB_MI_RAM       0x01C17800u             /* its .data + .bss: the last 2 KiB of the host's RAM (app.ld) */
#define HB_MI_RAM_SIZE  0x800u

/* Input stages: an add-on in the input path (docs/INPUT-PLAN.md 10), PLAY's arpeggiator, sequencer and scale lock: an
 * hb_file_t flagged HB_F_STAGE (tools/hbmod.py `kind = stage`, modules/stage.ld), at most one in the dock. Its
 * descriptor is hb_stage_t (firmware/dock/hb_stage.h) at the start of its image; it runs in place from flash, in the
 * main loop only, with RAM of its own at HB_ST_RAM; no RAM for code. OPTIONS shows its line (its name) and draws its
 * page from its params; added or removed, the unit restarts. */
#define HB_F_STAGE      0x8000u                 /* hb_file_t.flags */
#define HB_ST_RAM       0x01C17400u             /* its .data + .bss: 1 KiB below BIG SCREEN's (app.ld) */
#define HB_ST_RAM_SIZE  0x400u

/* (0.9 and before: the boot slot, a whole firmware fm1-dock started at power-on, flagged HB_F_BOOT; removed. A file
 * with these flags is refused, and a table entry for one is forgotten) */
#define HB_F_BOOT       0x200u                  /* hb_file_t.flags */
#define HB_F_BOOT_NODATA 0x400u

#endif
