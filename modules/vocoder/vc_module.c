/* SPDX-License-Identifier: GPL-3.0-only */
/* VOCODER: KLINGKLANG's robot voice as a fm1-dock module (vc_engine.c, vc_presets.h): a built-in phoneme
 * speaker into a twenty-band vocoder after the Sennheiser VSM 201, the keys playing its carrier.
 *
 *   Keys          the carrier, four notes. KEYS RETRIG: the first key down says the phrase from its start; FREE: only
 *                 when the voice is not speaking already, so a running phrase (from a key or PLAY) goes on under new
 *                 notes (LOOP keeps it going); CUE: never (a song's CC 75 says it, the keys only give its pitch)
 *   PLAY          says the phrase (on the DRONE note when no key is held), PLAY again hushes it
 *   ALGORITHM     the phrase (the built-in ones, then a song's words); PRESETS the patch (six, then USER 1-4)
 *   EDIT          SPEAKER: phrase, speed, the drone's note, the drone on / off
 *   GLO           VOCODER: shift (the carrier's bands against the voice's), release, sibilance, emphasis
 *   ENV           CARRIER: wave, sub-octave, attack, release
 *   FX            OUTPUT: volume, the speaker dry, loop, keys (RETRIG / FREE / CUE)
 *   LFO           VOICE: MODE VOCODER (the voice onto the carrier by the twenty bands) or LPC (by the recording's
 *                 own filter, LPC-10 as the talking toys of 1978: no bands); SOURCE RECORD (a built-in phrase's
 *                 recording, vc_lpc.h, tools/lpc_encode.py) or PHONEME (the speaker). A song's words: the speaker
 *   OCT- / OCT+   the keys' octave; SAVE: the patch into a USER slot; ARP: all notes off
 * MIDI: notes play the carrier, PC the patch, CC 74 the shift, CC 75 the phrase (127: a song's next line, 126: back
 * to its first), CC 76 KEYS (0 RETRIG, 64 FREE, 127 CUE), CC 77 the speed,
 * start / stop (FA / FC) PLAY.
 * An external voice: channel 16 poly aftertouch, note = band 0..19 (100 Hz .. 8 kHz), value = its level, from a
 * computer or phone that analyses a microphone (tools/voice2midi.py): over USB, DIN or BLE MIDI alike, it takes the
 * speaker's place while it comes (a quarter second without it, the speaker again). */
#include "hb_module.h"
#include "kk_ui.h"
#include "vc_engine.h"
#include "vc_presets.h"
#ifdef KK_SONG_LPC
#include "tracker.h"
#include "vc_song.h"
_Static_assert(TR_WORDS == VS_ROWS && TR_WLEN == VS_WIDTH, "LPC1 requires PKS2 word layout");
static vc_song_t clips;
#endif

#define N_USER 4
#define SET_MAGIC 0x34435654u                   /* "TVC4": with VOICE (version 4) */
#define BANK_MAGIC 0x44435654u
#define SET_MAGIC3 0x33435654u                  /* version 3's, a patch without VOICE: taken over */
#define BANK_MAGIC3 0x43435654u
#define N_PATCHES3 6u                           /* (its presets: the USER slots came after six) */
typedef struct { uint8_t b[16]; char name[12]; } vc_patch3_t;

static const hb_host_t *H;
static vc_t vc;
static struct { uint32_t magic; uint8_t patch, oct, page, spare; vc_patch_t p; } set;
static struct { uint32_t magic; vc_patch_t p[N_USER]; } bank;
static uint32_t drawn_page = ~0u, t_save, dirty, loaded_phrase = ~0u, held_keys, drawn_speak = ~0u;
static uint32_t drawn_vals[4] = {~0u, ~0u, ~0u, ~0u};
static int32_t drawn_bar[VC_BANDS];

enum { PG_SPEAK, PG_VOC, PG_CAR, PG_OUT, PG_VOICE, N_PAGES };
static const char *const WAVE_N[] = {"SAW", "PULSE", "BOTH"};
static const char *const MODE_N[] = {"VOCODER", "LPC"};
static const char *const SRC_N[] = {"RECORD", "PHONEME"};
static const char *const KEYS_N[] = {"RETRIG", "FREE", "CUE"};
static const char *const BANDS[] = {""};
#define P(f) KK_OFF(vc_patch_t, f)
static const kk_prm_t PRM[N_PAGES][4] = {
    { {"PHRASE", P(phrase), 0, VC_N_PHRASES - 1, KK_NUM, 0, 0}, {"SPEED", P(speed), 0, 100, KK_NUM, 0, 0},
      {"DRONE", P(drone), 24, 84, KK_NUM, 0, 0}, {"DRONE", P(drone_on), 0, 1, KK_ONOFF, 0, 0} },
    { {"SHIFT", P(shift), 0, 12, KK_SIGNED, BANDS, 6}, {"RELEASE", P(release), 0, 100, KK_NUM, 0, 0},
      {"SIBIL", P(sibil), 0, 100, KK_NUM, 0, 0}, {"EMPHAS", P(emph), 0, 100, KK_NUM, 0, 0} },
    { {"WAVE", P(wave), 0, 2, KK_NAMES, WAVE_N, 0}, {"SUB OCT", P(sub), 0, 100, KK_NUM, 0, 0},
      {"ATTACK", P(attack), 0, 100, KK_TIME, 0, 0}, {"RELEASE", P(rel), 0, 100, KK_TIME, 0, 0} },
    { {"VOLUME", P(volume), 0, 100, KK_NUM, 0, 0}, {"DRY", P(dry), 0, 100, KK_NUM, 0, 0},
      {"LOOP", P(loop), 0, 1, KK_ONOFF, 0, 0}, {"KEYS", P(free), 0, 2, KK_NAMES, KEYS_N, 0} },
    { {"MODE", P(mode), 0, 1, KK_NAMES, MODE_N, 0}, {"SOURCE", P(src), 0, 1, KK_NAMES, SRC_N, 0},
      {0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0} },
};
#undef P
static const kk_key_t KEYS[] = {{HB_BTN_EDIT, "SPEAK"}, {HB_BTN_GLO, "BANDS"}, {HB_BTN_ENV, "CARRIER"},
    {HB_BTN_FX, "OUT"}, {HB_BTN_LFO, "VOICE"}, {HB_BTN_PLAY, "SAY"}};   /* the pages' order first */
#define N_KEYS (sizeof KEYS / sizeof KEYS[0])
static const char *const PAGE_N[N_PAGES] = {"SPEAKER", "VOCODER VSM", "CARRIER", "OUTPUT", "VOICE"};

static void touched(void) { dirty = 1; t_save = H->ms(); }
static void patch3(vc_patch_t *d, const vc_patch3_t *o)   /* version 3's patch: the same, VOICE as it was */
{
    uint32_t i;
    uint8_t *w = (uint8_t *)d;
    for (i = 0; i < sizeof *o; i++) w[i] = ((const uint8_t *)o)[i];
    d->mode = VC_MODE_VOC;
    d->src = VC_SRC_SPEAKER;
    d->spare[0] = d->spare[1] = 0;
}
/* A song's words (HB_F_DATA): a pack hands them over when its song loads, a computer may too. data() takes
 * 'w' (all cleared) and 'W' [index 0..23] [phoneme text, NUL-terminated]; they are phrases 64..87 (CC 75, ALGORITHM)
 * while they are here, in RAM only. 'T' [index] [the words as written]: what the screen shows while it says them
 * (else SONG WORD and its number); VC_WORD_TEXT 0 builds without them (576 bytes less) */
#define VC_WORDS 24u
#define VC_WORD_LEN 48u
#define VC_WORD0 64u
#ifndef VC_WORD_TEXT
#define VC_WORD_TEXT 1
#endif
#define VC_TEXT_LEN 24u
static char words[VC_WORDS][VC_WORD_LEN];
#if VC_WORD_TEXT
static char texts[VC_WORDS][VC_TEXT_LEN];
#endif
static uint32_t words_gen;
static uint32_t line_at;                        /* the song's next line (CC 75 127): its words in order */
static uint32_t is_word(uint32_t ph) { return ph >= VC_WORD0 && ph < VC_WORD0 + VC_WORDS && words[ph - VC_WORD0][0]; }
static void phrase_in(void)
{
    uint32_t key;
    if (!is_word(set.p.phrase) && set.p.phrase >= VC_N_PHRASES) set.p.phrase = 0;
    key = set.p.phrase | (uint32_t)(set.p.src & 1u) << 7 | words_gen << 8;
    if (loaded_phrase == key) return;
    {
        const char *t = is_word(set.p.phrase) ? words[set.p.phrase - VC_WORD0] : VC_PHRASES[set.p.phrase].text;
#ifdef KK_SONG_LPC
        if (is_word(set.p.phrase) && set.p.src == VC_SRC_REC) {
            unsigned i = set.p.phrase - VC_WORD0;
            if (clips.count[i]) {
                vc_song_frames(&vc, clips.bytes + clips.at[i], clips.count[i]);
                loaded_phrase = key;
                return;
            }
        }
#endif
        vc_load_phrase(&vc, t);                 /* (English, '~': the English speaker's frames) */
        /* a built-in phrase's recording (SOURCE RECORD), where it has one; a song's words: the speaker */
        if (t[0] != '~')
            vc_load_lpc(&vc, !is_word(set.p.phrase) && set.p.src == VC_SRC_REC ? VC_PHRASES[set.p.phrase].name : 0);
    }
    loaded_phrase = key;
}
static uint32_t next_phrase(uint32_t ph, int32_t step)   /* ALGORITHM: the built-in phrases, then the song's words */
{
    uint32_t i, n = VC_N_PHRASES + VC_WORDS, at = is_word(ph) ? VC_N_PHRASES + ph - VC_WORD0 : ph;
    for (i = 0; i < n; i++) {
        at = (uint32_t)kk_wrap((int32_t)at + (step < 0 ? -1 : 1), (int32_t)n);
        if (at < VC_N_PHRASES) return at;
        if (words[at - VC_N_PHRASES][0]) return VC_WORD0 + at - VC_N_PHRASES;
    }
    return ph;
}
static const char *phrase_name(void)
{
    static char nm[16];
    char *p;
    if (!is_word(set.p.phrase)) return VC_PHRASES[set.p.phrase < VC_N_PHRASES ? set.p.phrase : 0].name;
#if VC_WORD_TEXT
    if (texts[set.p.phrase - VC_WORD0][0]) return texts[set.p.phrase - VC_WORD0];   /* (as the song writes it) */
#endif
    p = kk_put_s(nm, "SONG WORD ");
    kk_put_u(p, set.p.phrase - VC_WORD0 + 1u);
    return nm;
}
static int data(const uint8_t *p, uint32_t n)
{
    uint32_t i, k;
    if (n >= 1u && p[0] == 'w') {
        for (i = 0; i < VC_WORDS; i++) words[i][0] = 0;
#if VC_WORD_TEXT
        for (i = 0; i < VC_WORDS; i++) texts[i][0] = 0;
#endif
#ifdef KK_SONG_LPC
        vs_read(&clips, tr_song.words, tr_song.n_words);
#endif
        line_at = 0;
    } else if (n >= 3u && p[0] == 'W' && p[1] < VC_WORDS) {
        char *w = words[p[1]];
        for (i = 2, k = 0; i < n && p[i] && k + 1u < VC_WORD_LEN; i++)
            if (p[i] >= 32u && p[i] < 127u) w[k++] = (char)p[i];
        w[k] = 0;
#if VC_WORD_TEXT
    } else if (n >= 3u && p[0] == 'T' && p[1] < VC_WORDS) {
        char *w = texts[p[1]];
        for (i = 2, k = 0; i < n && p[i] && k + 1u < VC_TEXT_LEN; i++)
            if (p[i] >= 32u && p[i] < 127u) w[k++] = (char)p[i];
        w[k] = 0;
        drawn_speak = ~0u;                      /* (shown at once, if it is the phrase) */
        return 0;
#endif
    } else {
        return 1;
    }
    words_gen++;
    phrase_in();
    drawn_speak = ~0u;
    return 0;
}
static void apply_patch(void) { vc_set_patch(&vc, &set.p); phrase_in(); touched(); }
static void load_patch(uint32_t i)
{
    set.patch = (uint8_t)i;
    set.p = i < VC_N_PATCHES ? VC_PATCHES[i] : bank.p[(i - VC_N_PATCHES) % N_USER];
    apply_patch();
    drawn_page = ~0u;
}

/* ---- the screen */
#define LPC_METER0 (5 * 8)                      /* the LPC meter's floor: 30 dB under an amplitude of one */
static void draw_meter(void)
{
    uint32_t b, lpcm = vc.lpc && set.p.mode == VC_MODE_LPC;
    int32_t y0 = 140, h = 50, lv[VC_BANDS];
    if (lpcm) vc_lpc_levels(&vc, lv);           /* LPC: no bands run; the filter's shape at their centres */
    for (b = 0; b < VC_BANDS; b++) {
        int32_t e = vc.meter[b] >> 12, bar = 0;    /* Q24 -> Q12 */
        /* a log scale: 6 dB a step of 5 pixels, 10 steps */
        if (lpcm) bar = kk_clamp((lv[b] + LPC_METER0) * 5 / 8, 0, h);
        else while (e > 8 && bar < h) { e >>= 1; bar += 5; }
        if (bar > h) bar = h;
        if (bar == drawn_bar[b]) continue;
        drawn_bar[b] = bar;
        H->fill(4 + (int32_t)b * 11, y0, 9, h - bar, KK_DIM);
        H->fill(4 + (int32_t)b * 11, y0 + h - bar, 9, bar, b == 0 || b == VC_BANDS - 1 ? KK_GREY : KK_RED);
    }
}
static uint32_t sounding(void)                  /* the keys of the carrier's notes */
{
    uint32_t i, k = 0;
    for (i = 0; i < VC_VOICES; i++)
        if (vc.v[i].gate) k |= kk_key_bit(vc.v[i].note, 41 + 12 * (int32_t)set.oct);
    return k;
}
static void draw(uint32_t full)
{
    uint32_t k, speak = vc.speaking;
    hb_key0(H, 41 + 12 * (int32_t)set.oct);
    if (full || set.page != drawn_page) {
        char slot[8], *p;
        H->fill(0, 0, 240, 240, KK_BLACK);
        p = kk_put_s(slot, set.patch < VC_N_PATCHES ? "P" : "U");
        kk_put_u(p, set.patch < VC_N_PATCHES ? set.patch + 1u : set.patch - VC_N_PATCHES + 1u);
        kk_head(H, "VOCODER", set.p.name, slot, PAGE_N[set.page]);
        drawn_page = set.page;
        for (k = 0; k < 4u; k++) drawn_vals[k] = ~0u;
        for (k = 0; k < VC_BANDS; k++) drawn_bar[k] = -1;
        drawn_speak = ~0u;
        H->text(4, 192, 232, 0, "100HZ    20 BANDS    8KHZ", KK_DIM, 1);
        kk_keys(H, 206, 240, KEYS, N_KEYS, 1u << set.page);
    }
    kk_params(H, PRM[set.page], (const uint8_t *)&set.p, drawn_vals, 50);
    if (speak != drawn_speak || full) {
        drawn_speak = speak;                    /* (before it draws: a CC may change the phrase meanwhile) */
        H->text(4, 118, 232, 0, phrase_name(), speak ? KK_RED : KK_WHITE, 1);
    }
    draw_meter();
    if (dirty && H->ms() - t_save > 2000u) {
        set.magic = SET_MAGIC;
        H->save(&set, sizeof set);
        dirty = 0;
    }
    {
        static const uint8_t PAGE_BTN[] = {[PG_SPEAK] = HB_BTN_EDIT, [PG_VOC] = HB_BTN_GLO, [PG_CAR] = HB_BTN_ENV,
                                           [PG_OUT] = HB_BTN_FX, [PG_VOICE] = HB_BTN_LFO};
        kk_leds(H, KK_B(HB_BTN_EDIT) | KK_B(HB_BTN_GLO) | KK_B(HB_BTN_ENV) | KK_B(HB_BTN_FX) | KK_B(HB_BTN_LFO) |
                   KK_B(HB_BTN_PLAY) | KK_B(HB_BTN_ARP) | KK_B(HB_BTN_SAVE) | KK_B(HB_BTN_OCT_DOWN) | KK_B(HB_BTN_OCT_UP),
                KK_B(PAGE_BTN[set.page]) | (speak ? KK_B(HB_BTN_PLAY) : 0u), sounding());
    }
}

/* ---- the panel */
/* the keys ask the host for their notes (HB_F_ASK: TRANSPOSE, PLAY's scale lock and arpeggio); each key's up lets go
 * of what its down played, whatever the octave is by then */
static uint8_t key_held[27] = {[0 ... 26] = HB_NO_NOTE};
static void key_say(void)                       /* a first key: RETRIG says the phrase; FREE unless it is speaking;
                                                 * CUE never (the song's CC 75 says it, the keys only play its pitch) */
{
    if (set.p.free == 0u || (set.p.free == 1u && !vc.speaking)) vc_say(&vc);
}
static void key_down(uint32_t k)
{
    uint32_t note = hb_key_note(H, 41u + k + 12u * set.oct, k, 100u);
    if (k < 27u) key_held[k] = (uint8_t)note;
    if (note == HB_NO_NOTE) return;
    if (!held_keys) key_say();                  /* the first key says the phrase (KEYS) */
    held_keys++;
    vc_note_on(&vc, note, 100);
}
static void key_up(uint32_t k)
{
    if (k >= 27u || key_held[k] == HB_NO_NOTE) return;
    vc_note_off(&vc, key_held[k]);
    key_held[k] = HB_NO_NOTE;
    if (held_keys) held_keys--;
}
static void key_play(uint32_t note, uint32_t vel)   /* PLAY's arpeggio and steps: as a MIDI note */
{
    if (vel) { if (!vc.held) key_say(); vc_note_on(&vc, note, vel); }
    else vc_note_off(&vc, note);
}
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev);
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN: key_down(id); return;
    case HB_EV_KEY_UP: key_up(id); return;
    case HB_EV_BTN_DOWN:
        switch (id) {
        case HB_BTN_EDIT: set.page = PG_SPEAK; touched(); break;
        case HB_BTN_GLO: set.page = PG_VOC; touched(); break;
        case HB_BTN_ENV: set.page = PG_CAR; touched(); break;
        case HB_BTN_FX: set.page = PG_OUT; touched(); break;
        case HB_BTN_LFO: set.page = PG_VOICE; touched(); break;
        case HB_BTN_PLAY: if (vc.speaking) vc_hush(&vc); else vc_say(&vc); break;
        case HB_BTN_ARP: vc_all_off(&vc); held_keys = 0; break;
        case HB_BTN_SAVE: {
            uint32_t u = set.patch >= VC_N_PATCHES ? set.patch - VC_N_PATCHES : 0;
            bank.p[u] = set.p;
            bank.magic = BANK_MAGIC;
            set.patch = (uint8_t)(VC_N_PATCHES + u);
            H->log(H->bank_save(&bank, sizeof bank) == 0 ? "vocoder: saved" : "vocoder: save failed");
            touched();
            drawn_page = ~0u;
            break;
        }
        case HB_BTN_OCT_DOWN: if (set.oct > 0) { set.oct--; touched(); } break;
        case HB_BTN_OCT_UP: if (set.oct < 4u) { set.oct++; touched(); } break;
        default: break;
        }
        return;
    case HB_EV_ENC:
        if (id == HB_ENC_PRESETS) { load_patch(kk_clamp((int32_t)set.patch + arg, 0, (int32_t)(VC_N_PATCHES + N_USER - 1u))); return; }
        if (id == HB_ENC_ALGORITHM) {
            set.p.phrase = (uint8_t)next_phrase(set.p.phrase, arg);
            apply_patch();
            drawn_speak = ~0u;
            vc_say(&vc);
            return;
        }
        if (id < HB_ENC_KNOB1 || id > HB_ENC_KNOB4) return;
        kk_turn(&PRM[set.page][id - HB_ENC_KNOB1], (uint8_t *)&set.p, arg);
        apply_patch();
        drawn_speak = ~0u;
        return;
    default: return;
    }
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2)
{
    switch (st & 0xF0u) {
    case 0x90:
        if (d2) { if (!vc.held) key_say(); vc_note_on(&vc, d1, d2); }
        else vc_note_off(&vc, d1);
        break;
    case 0x80: vc_note_off(&vc, d1); break;
    case 0xA0:                                  /* channel 16 poly aftertouch: the external voice's bands */
        if ((st & 15u) == 15u) vc_ext_band(&vc, d1, d2);
        break;
    case 0xC0: if (d1 < VC_N_PATCHES + N_USER) load_patch(d1); break;
    case 0xB0:
        if (d1 == 7u) vc.ch_vol = (int32_t)(d2 * 65536u / 100u);   /* the channel's volume: 100 as the patch */
        else if (d1 == 74u) { set.p.shift = (uint8_t)(d2 * 12u / 127u); apply_patch(); }
        else if (d1 == 75u) {                  /* the phrase: 0.. the built-in ones, 64.. the song's words; 127 the
                                                 * song's next line (its words in order), 126 back to its first */
            if (d2 == 126u) { line_at = 0; break; }
            if (d2 == 127u) {
                uint32_t i, k;
                for (i = 0; i < VC_WORDS; i++) {
                    k = (line_at + i) % VC_WORDS;
                    if (words[k][0]) break;
                }
                if (i == VC_WORDS) break;
                line_at = k + 1u;
                set.p.phrase = (uint8_t)(VC_WORD0 + k);
            } else {
                set.p.phrase = (uint8_t)(d2 >= VC_WORD0 ? (d2 - VC_WORD0 < VC_WORDS ? d2 : 0u) : d2 % VC_N_PHRASES);
            }
            apply_patch();
            if (set.p.free == 2u) vc_say(&vc);   /* CUE: the song says it now */
            drawn_speak = ~0u;
        }
        else if (d1 == 76u) set.p.free = (uint8_t)(d2 * 3u / 128u);   /* KEYS: RETRIG, FREE, CUE (not saved) */
        else if (d1 == 77u) { set.p.speed = (uint8_t)(d2 * 100u / 127u); apply_patch(); }   /* the speaker's speed */
        else if (d1 == 123u || d1 == 120u) { vc_all_off(&vc); vc_hush(&vc); }   /* (all off: the phrase too) */
        break;
    case 0xF0:
        if (st == 0xFAu || st == 0xFBu) vc_say(&vc);
        else if (st == 0xFCu) vc_hush(&vc);
        break;
    default: break;
    }
}
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | ch, key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | ch, num, val); }
static void render(int32_t *out, uint32_t n) { vc_render(&vc, out, n); }

static int init(const hb_host_t *h)
{
    uint32_t i;
    H = h;
    hb_play_entry(H, key_play);                 /* PLAY's arpeggio and steps play as the keys do */
    vc_init(&vc);
    if (H->bank_load(&bank, sizeof bank) || bank.magic != BANK_MAGIC) {
        struct { uint32_t magic; vc_patch3_t p[N_USER]; } b3;
        uint32_t ok3 = !H->bank_load(&b3, sizeof b3) && b3.magic == BANK_MAGIC3;
        for (i = 0; i < N_USER; i++) bank.p[i] = VC_PATCHES[0];
        if (ok3) for (i = 0; i < N_USER; i++) patch3(&bank.p[i], &b3.p[i]);   /* version 3's USER patches, kept */
        bank.magic = BANK_MAGIC;
    }
    if (H->load(&set, sizeof set) || set.magic != SET_MAGIC) {
        struct { uint32_t magic; uint8_t patch, oct, page, spare; vc_patch3_t p; } s3;
        if (!H->load(&s3, sizeof s3) && s3.magic == SET_MAGIC3) {
            set.oct = s3.oct; set.page = s3.page;
            set.patch = (uint8_t)(s3.patch < N_PATCHES3 ? s3.patch : s3.patch - N_PATCHES3 + VC_N_PATCHES);
            patch3(&set.p, &s3.p);
        } else {
            set.oct = 1;
            set.page = PG_SPEAK;
            set.patch = 0;
            set.p = VC_PATCHES[0];
        }
        set.magic = SET_MAGIC;
    }
    if (set.page >= N_PAGES) set.page = PG_SPEAK;
    if (set.oct > 4u) set.oct = 1;
    loaded_phrase = ~0u;
    held_keys = 0;
    vc_set_patch(&vc, &set.p);
    phrase_in();
    dirty = 0;
    drawn_page = ~0u;
    H->log("vocoder: ready");
    return 0;
}
static void release(void) { vc_hush(&vc); vc_all_off(&vc); held_keys = 0; }

HB_DESC = {HB_ABI, "VOCODER", init, release, note, cc, render, ui, draw, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_MIDI_RT | HB_F_ASK | HB_F_DATA | HB_F_DRAW_MIDI, midi, data};
