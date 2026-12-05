/* SPDX-License-Identifier: GPL-3.0-only */
/* hb_host_sim: fm1-dock's host on this computer, for the module factory (tools/check_module.py). One module, its own
 * sources compiled beside this file (with ASan and UBSan), runs unchanged against an hb_host_t of stubs. A script
 * drives it over time; out come the sound (a stereo WAV, as the module renders it, before the MASTER knob), the
 * screen (PPM, where the script asks) and OUT.json: what render() did in each phase of the script.
 * From fm1-klingklang's tests/kk_host.c (826d8b1), with the checks the factory needs added.
 *
 *   tools/check_module.py builds it (Linux; Docker on a Mac: modules name ELF sections):
 *   cc -g -O1 -fsanitize=address,undefined,float-cast-overflow -DHB_DESC="const hb_module_t hb_module" \
 *      -Ifirmware/dock -Ifirmware/gen -Imodules/lib sdk/host/hb_host_sim.c <the module's sources> -o OUT/sim
 *   OUT/sim OUT script.txt          -> OUT.wav, OUT.json, OUT-<ms>.ppm
 *
 * The script, one event a line (# a comment), times in ms from the start, in order:
 *   T phase NAME          from here the stats count under NAME (sdk/scripts/behaviour.txt names its parts)
 *   T on  NOTE [VEL]      MIDI note on, channel 1 (midi() if the module has it, else note())
 *   T off NOTE            MIDI note off
 *   T cc  NUM VAL         MIDI control change (64 sustain, 123 all notes off)
 *   T pat NOTE VAL        MIDI poly aftertouch, channel 16
 *   T pc  NUM             MIDI program change
 *   T rt  BYTE            MIDI realtime, decimal (248 F8 clock, 250 FA start, 251 FB continue, 252 FC stop)
 *   T play NOTE [VEL]     a note through the module's play entry (hb_play_entry); VEL 0 lets go
 *   T wd  IDX TEXT        a song's word to the module (data(): 'W' IDX TEXT); T wd 255 clears them all ('w')
 *   T clk BPM             MIDI clock from here at BPM (24 a quarter note); 0 stops it
 *   T kd  K [VEL]         panel key K (0 = F3 .. 26 = G5) down   (HB_F_PANEL modules)
 *   T ku  K               panel key up
 *   T bd  ID / bu ID      button down / up (HB_BTN_*)
 *   T enc ID CLICKS       an encoder (HB_ENC_*)
 *   T shot                the screen to OUT-<T>.ppm
 *   T end                 stop here (the WAV ends at T)
 *
 * What it checks as it goes (OUT.json, per phase): the peak of what render() added; samples over full scale
 * (+-32767: they clip); wild samples (beyond 4x full scale: an overflow or garbage); whether render() wrote past
 * its n frames (a guard after the buffer); the first time each happened. A NaN that reaches an int is UBSan's
 * float-cast-overflow (the sample alone does not show it: arm64 makes it 0, x86 INT_MIN). The host time a block
 * takes is a rough guide only: the device is another CPU (fm1-emu counts its cycles). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <execinfo.h>
#include "hb_module.h"

typedef struct {
    uint8_t h, pad, first, last;
    const uint8_t *adv, *bw;
    const uint16_t *off;
    const uint8_t *data;
} felucca_font_t;
#include "felucca_font.h"

extern const hb_module_t hb_module;

static uint32_t now_ms;
static uint16_t fb[240 * 240];
static uint16_t cv[240 * 96];
static int32_t cv_w, cv_h;
static uint8_t settings[256];
static uint32_t settings_n;
static uint8_t banks[256][HB_BANK_MAX];
static uint32_t bank_n[256];
static uint32_t rnd = 12345u;

static void px(uint16_t *buf, int32_t w, int32_t h, int32_t x, int32_t y, uint16_t c)
{
    if (x >= 0 && y >= 0 && x < w && y < h) buf[y * w + x] = c;
}
static uint32_t glyph(const felucca_font_t *f, uint32_t ch)
{
    if (ch >= 'a' && ch <= 'z' && f->last < 'a') ch -= 32u;
    if (ch < f->first || ch > f->last) ch = '?';
    return ch - f->first;
}
static int32_t text_into(uint16_t *buf, int32_t w, int32_t h, int32_t x, int32_t y, const felucca_font_t *f,
                         const char *s, uint16_t c)
{
    for (; *s; s++) {
        uint32_t gi = glyph(f, (uint8_t)*s), gx, gy, bw = f->bw[gi], bpr = (bw + 7u) / 8u;
        const uint8_t *gd = f->data + f->off[gi];
        for (gy = 0; gy < f->h; gy++)
            for (gx = 0; gx < bw; gx++)
                if (gd[gy * bpr + gx / 8u] >> (7u - (gx & 7u)) & 1u)
                    px(buf, w, h, x - f->pad + (int32_t)gx, y + (int32_t)gy, c);
        x += f->adv[gi];
    }
    return x;
}
static int32_t tw(const felucca_font_t *f, const char *s)
{
    int32_t w = 0;
    for (; *s; s++) w += f->adv[glyph(f, (uint8_t)*s)];
    return w;
}

static uint32_t init_ms;                        /* the time init() spent: it waits on ms() as on the FM-1 */
static int in_init;
static uint32_t h_ms(void)                      /* the audio's time; in init(), 1 ms on each call, so a module */
{                                               /* that waits on the clock (S1VAVE's splash) gets there */
    if (in_init) return ++init_ms;
    return init_ms + now_ms;                    /* (the script's times and the stats stay the audio's) */
}
static uint32_t h_ticks(void) { return (uint32_t)clock(); }
static void h_log(const char *s) { fprintf(stderr, "log: %s\n", s); }
static void h_log_u32(const char *s, uint32_t v) { fprintf(stderr, "log: %s%08x\n", s, v); }
static void h_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    for (int32_t j = y; j < y + h; j++)
        for (int32_t i = x; i < x + w; i++) px(fb, 240, 240, i, j, c);
}
static void h_text(int32_t x, int32_t y, int32_t w, uint32_t big, const char *s, uint16_t fg, uint32_t center)
{
    const felucca_font_t *f = big ? &FONT_L : &FONT_S;
    int32_t t = tw(f, s), tx = center == 1 ? (w - t) / 2 : center == 2 ? w - t : 0;
    h_fill(x, y, w, f->h, 0);
    /* clipped to the box, as the host's canvas is */
    static uint16_t line[240 * 32];
    for (int32_t i = 0; i < 240 * 32; i++) line[i] = 0;
    text_into(line, w, f->h, tx, 0, f, s, fg);
    for (int32_t j = 0; j < (int32_t)f->h; j++)
        for (int32_t i = 0; i < w; i++) px(fb, 240, 240, x + i, y + j, line[j * w + i]);
}
static void h_cv_begin(int32_t w, int32_t h, uint16_t bg)
{
    cv_w = w; cv_h = h;
    for (int32_t i = 0; i < w * h && i < 240 * 96; i++) cv[i] = bg;
}
static void h_cv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    for (int32_t j = y; j < y + h; j++)
        for (int32_t i = x; i < x + w; i++) px(cv, cv_w, cv_h, i, j, c);
}
static void h_cv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    int32_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        px(cv, cv_w, cv_h, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
static void h_cv_pixel(int32_t x, int32_t y, uint16_t c) { px(cv, cv_w, cv_h, x, y, c); }
static void h_cv_text(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t fg)
{
    text_into(cv, cv_w, cv_h, x, y, big ? &FONT_L : &FONT_S, s, fg);
}
static void h_cv_blit(int32_t x, int32_t y)
{
    for (int32_t j = 0; j < cv_h; j++)
        for (int32_t i = 0; i < cv_w; i++) px(fb, 240, 240, x + i, y + j, cv[j * cv_w + i]);
}
static void h_led(uint32_t id, uint32_t on) { (void)id; (void)on; }
static uint32_t h_rand(void) { rnd = rnd * 1664525u + 1013904223u; return rnd; }
static int h_load(void *p, uint32_t n)
{
    if (!settings_n || settings_n != n) return -1;
    memcpy(p, settings, n);
    return 0;
}
static void h_save(const void *p, uint32_t n) { if (n <= 240u) { memcpy(settings, p, n); settings_n = n; } }
static void h_midi_send(uint32_t st, uint32_t d1, uint32_t d2) { (void)st; (void)d1; (void)d2; }
static uint32_t h_master(void) { return 4096u; }
static void h_blit(int32_t x, int32_t y, int32_t w, int32_t h, const uint16_t *p)
{
    for (int32_t j = 0; j < h; j++)
        for (int32_t i = 0; i < w; i++) {
            uint16_t v = p[j * w + i];
            px(fb, 240, 240, x + i, y + j, (uint16_t)(v >> 8 | v << 8));
        }
}
static int32_t h_text_w(uint32_t big, const char *s) { return tw(big ? &FONT_L : &FONT_S, s); }
static int h_bank_load_n(uint32_t idx, void *p, uint32_t n)
{
    if (idx > 255u || !bank_n[idx]) return -1;
    if (!n) return (int)bank_n[idx];
    memcpy(p, banks[idx], n < bank_n[idx] ? n : bank_n[idx]);
    return (int)(n < bank_n[idx] ? n : bank_n[idx]);
}
static int h_bank_save_n(uint32_t idx, const void *p, uint32_t n)
{
    if (idx > 255u || n > HB_BANK_MAX) return -1;
    memcpy(banks[idx], p, n);
    bank_n[idx] = n;
    return 0;
}
static int h_bank_load(void *p, uint32_t n) { return bank_n[0] == n && n ? (memcpy(p, banks[0], n), 0) : -1; }
static int h_bank_save(const void *p, uint32_t n) { return h_bank_save_n(0, p, n); }
static uint32_t h_bank_free(void) { return 8u; }
static uint32_t h_sense_keys(void) { return 0; }
static int h_key_sense(uint32_t k, hb_key_sense_t *o) { (void)k; (void)o; return -1; }
static void h_sense_set(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { (void)a; (void)b; (void)c; (void)d; }
static int h_c1_run(void (*fn)(uint32_t), uint32_t arg) { (void)fn; (void)arg; return 0; }
static int h_c1_wait(void) { return 0; }
static void h_key_base(uint32_t n) { (void)n; }
/* data packs: HB_SIM_PACKS="NAME=FILE,..." (tools/hbsim.py writes each pack's data to a file); read once, kept */
static const void *h_pack_find(const char *name, uint32_t *size)
{
    static struct { char name[24]; void *p; uint32_t n; } got[8];
    const char *env = getenv("HB_SIM_PACKS"), *e;
    size_t nl = strlen(name);
    for (int i = 0; i < 8 && got[i].p; i++)
        if (!strcmp(got[i].name, name)) { if (size) *size = got[i].n; return got[i].p; }
    for (e = env; e && *e; e = strchr(e, ',') ? strchr(e, ',') + 1 : 0) {
        if (strncmp(e, name, nl) || e[nl] != '=') continue;
        char path[512];
        size_t pl = strcspn(e + nl + 1, ",");
        snprintf(path, sizeof path, "%.*s", (int)pl, e + nl + 1);
        FILE *f = fopen(path, "rb");
        if (!f) return 0;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        void *p = malloc((size_t)n);
        if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(p); return 0; }
        fclose(f);
        for (int i = 0; i < 8; i++)
            if (!got[i].p) { snprintf(got[i].name, sizeof got[i].name, "%s", name); got[i].p = p; got[i].n = (uint32_t)n; break; }
        if (size) *size = (uint32_t)n;
        return p;
    }
    return 0;
}
/* Keys and notes (fm1-dock 1.1): KK_TRANSPOSE=N in the environment transposes an HB_F_ASK module's keys by N
 * semitones, as the host's TRANSPOSE does; key up answers what key down gave */
static uint8_t ask_held[27];
static uint32_t h_key_note(uint32_t note, uint32_t k, uint32_t vel)
{
    int32_t n = (int32_t)note + (getenv("KK_TRANSPOSE") ? atoi(getenv("KK_TRANSPOSE")) : 0);
    if (k >= 27u) return note;
    if (!vel) return ask_held[k] ? ask_held[k] - 1u : HB_NO_NOTE;
    if (n < 0 || n > 127) return HB_NO_NOTE;
    ask_held[k] = (uint8_t)(n + 1);
    return (uint32_t)n;
}
static void (*play_fn)(uint32_t note, uint32_t vel);
static void h_play_entry(void (*play)(uint32_t note, uint32_t vel)) { play_fn = play; }
static void h_key_ch(uint32_t ch) { (void)ch; }

static hb_host_t HOST = {        /* KK_BOARD=smk37 in the environment: an SMK-37's host */
    HB_ABI, sizeof(hb_host_t), h_ms, h_ticks, h_log, h_log_u32, h_fill, h_text, h_cv_begin, h_cv_rect, h_cv_line,
    h_cv_pixel, h_cv_text, h_cv_blit, h_led, h_rand, h_load, h_save, h_midi_send, h_master, h_blit, h_text_w,
    h_bank_load, h_bank_save, h_sense_keys, h_key_sense, h_sense_set, h_bank_load_n, h_bank_save_n, h_bank_free,
    h_c1_run, h_c1_wait, HB_BOARD_FM1, h_key_base, h_pack_find, h_key_note, h_play_entry, h_key_ch,
};

static void shot(const char *out, uint32_t t)
{
    char name[512];
    snprintf(name, sizeof name, "%s-%05u.ppm", out, t);
    FILE *f = fopen(name, "wb");
    if (!f) return;
    fprintf(f, "P6\n240 240\n255\n");
    for (int i = 0; i < 240 * 240; i++) {
        uint16_t c = fb[i];
        uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63u) << 2), (uint8_t)((c & 31u) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void wav_header(FILE *f, uint32_t frames)
{
    uint32_t data = frames * 4u, v;
    fwrite("RIFF", 1, 4, f); v = 36u + data; fwrite(&v, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    v = 16; fwrite(&v, 4, 1, f);
    uint16_t pcm = 1, ch = 2, bits = 16, align = 4;
    fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f);
    v = 44100; fwrite(&v, 4, 1, f); v = 44100u * 4u; fwrite(&v, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}

static void midi3(uint32_t st, uint32_t d1, uint32_t d2)
{
    const hb_module_t *m = &hb_module;
    if (m->midi) { m->midi(st, d1, d2); return; }
    switch (st & 0xF0u) {
    case 0x90: m->note(st & 15u, d1, d2); break;
    case 0x80: m->note(st & 15u, d1, 0); break;
    case 0xB0: if (m->cc) m->cc(st & 15u, d1, d2); break;
    default: break;
    }
}

#define GUARD 64                                /* words after the block: render() must leave them 0 */
#define MAX_PHASES 32
typedef struct {
    char name[32];
    uint32_t start_ms;
    int64_t peak;
    uint32_t clip, wild, guard;                 /* samples (guard: blocks) */
    int64_t first_clip, first_wild, first_guard;   /* ms, -1: never */
    double worst_ms;
} phase_t;
static phase_t ph[MAX_PHASES];
static int nph;
static void ph_begin(const char *name)
{
    if (nph && ph[nph - 1].start_ms == now_ms && !ph[nph - 1].peak) nph--;   /* an empty phase: renamed */
    if (nph == MAX_PHASES) return;
    phase_t *p = &ph[nph++];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", name);
    p->start_ms = now_ms;
    p->first_clip = p->first_wild = p->first_guard = -1;
}
static void ph_note(uint32_t *n, int64_t *first)
{
    if (!(*n)++) *first = now_ms;
}
static void stats_json(const char *out, uint32_t frames, int init_rc)
{
    char name[512];
    snprintf(name, sizeof name, "%s.json", out);
    FILE *f = fopen(name, "w");
    if (!f) { perror(name); return; }
    fprintf(f, "{\"init\": %d, \"ms\": %u, \"phases\": [", init_rc, (unsigned)((uint64_t)frames * 1000u / 44100u));
    for (int i = 0; i < nph; i++) {
        phase_t *p = &ph[i];
        fprintf(f, "%s\n  {\"name\": \"%s\", \"start_ms\": %u, \"end_ms\": %u, \"peak\": %lld, \"clip\": %u, "
                "\"first_clip_ms\": %lld, \"wild\": %u, \"first_wild_ms\": %lld, \"guard\": %u, "
                "\"first_guard_ms\": %lld, \"worst_host_ms\": %.4f}", i ? "," : "", p->name, p->start_ms,
                i + 1 < nph ? ph[i + 1].start_ms : (unsigned)((uint64_t)frames * 1000u / 44100u), (long long)p->peak,
                p->clip, (long long)p->first_clip, p->wild, (long long)p->first_wild, p->guard,
                (long long)p->first_guard, p->worst_ms);
    }
    fprintf(f, "\n]}\n");
    fclose(f);
}

/* the watchdog: init() gets WATCHDOG_INIT_S seconds of this computer's time (FM-1 SID renders 32 blocks of reSID
 * in it, slow under the sanitizers), each render() block WATCHDOG_S; then the stack, and exit 3 */
#define WATCHDOG_INIT_S 60u
#define WATCHDOG_S 10u
static const char *volatile in_call = "init";
static void watchdog(int sig)
{
    static const char msg[] = "hb_host_sim: watchdog: ";
    void *bt[32];
    (void)sig;
    write(2, msg, sizeof msg - 1);
    write(2, in_call, strlen(in_call));
    write(2, " did not return in time (init 60 s, a block 10 s)\n", 50);
    backtrace_symbols_fd(bt, backtrace(bt, 32), 2);
    _exit(3);
}

int main(int argc, char **argv)
{
    const hb_module_t *m = &hb_module;
    char wavname[512], line[256];
    FILE *sc, *wav;
    uint32_t frames = 0, blocks_since_draw = 0;
    double worst = 0, total = 0;
    uint32_t nblocks = 0;
    int32_t peak = 0, clipped = 0;
    double clk_next = 0, clk_every = 0;         /* the clock: its next tick and its length, frames */
    if (argc < 3) { fprintf(stderr, "usage: %s OUT script.txt\n", argv[0]); return 2; }
    if (getenv("KK_BOARD") && !strcmp(getenv("KK_BOARD"), "smk37")) HOST.board = HB_BOARD_SMK37;
    sc = fopen(argv[2], "r");
    if (!sc) { perror(argv[2]); return 2; }
    snprintf(wavname, sizeof wavname, "%s.wav", argv[1]);
    wav = fopen(wavname, "wb");
    if (!wav) { perror(wavname); return 2; }
    wav_header(wav, 0);
    if (m->abi != HB_ABI) { fprintf(stderr, "abi %u\n", m->abi); return 1; }
    ph_begin("start");
    signal(SIGALRM, watchdog);
    alarm(WATCHDOG_INIT_S);
    in_init = 1;
    int rc = m->init(&HOST);
    in_init = 0;
    alarm(0);
    if (rc) { fprintf(stderr, "init failed: %d\n", rc); stats_json(argv[1], 0, rc); return 1; }
    m->draw(1);
    for (;;) {
        uint32_t t = 0, a = 0, b = 0;
        char cmd[16] = "";
        int got = 0, done = 0;
        if (!fgets(line, sizeof line, sc)) { done = 1; t = now_ms + 1000u; }
        else {
            if (line[0] == '#' || line[0] == '\n') continue;
            got = sscanf(line, "%u %15s %u %u", &t, cmd, &a, &b);
            if (got < 2) continue;
        }
        /* render up to t */
        while (frames < (uint64_t)t * 44100u / 1000u) {
            int32_t blk[512 + GUARD] = {0};
            clock_t c0;
            while (clk_every > 0 && clk_next < frames + 256) { if (m->midi) m->midi(0xF8, 0, 0); clk_next += clk_every; }
            c0 = clock();
            in_call = "render";
            alarm(WATCHDOG_S);
            m->render(blk, 256);
            alarm(0);
            double dt = (double)(clock() - c0) / CLOCKS_PER_SEC * 1e3;
            if (dt > worst) worst = dt;
            if (dt > ph[nph - 1].worst_ms) ph[nph - 1].worst_ms = dt;
            total += dt; nblocks++;
            int16_t pcm[512];
            for (int i = 512; i < 512 + GUARD; i++)
                if (blk[i]) { ph_note(&ph[nph - 1].guard, &ph[nph - 1].first_guard); break; }
            for (int i = 0; i < 512; i++) {
                int32_t v = blk[i];
                int64_t av = v < 0 ? -(int64_t)v : v;
                if (v > peak) peak = v;
                if (-v > peak) peak = -v;
                if (av > ph[nph - 1].peak) ph[nph - 1].peak = av;
                if (av > 4 * 32767) ph_note(&ph[nph - 1].wild, &ph[nph - 1].first_wild);
                else if (av > 32767) ph_note(&ph[nph - 1].clip, &ph[nph - 1].first_clip);
                if (v > 32767 || v < -32767) clipped++;
                pcm[i] = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
            }
            fwrite(pcm, 2, 512, wav);
            frames += 256;
            now_ms = (uint32_t)((uint64_t)frames * 1000u / 44100u);
            if (++blocks_since_draw >= 4) { m->draw(0); blocks_since_draw = 0; }
        }
        if (done || !strcmp(cmd, "end")) break;
        if (!strcmp(cmd, "phase")) { char nm[32] = ""; sscanf(line, "%*u %*s %31s", nm); ph_begin(nm); }
        else if (!strcmp(cmd, "on")) midi3(0x90, a, got > 3 ? b : 100u);
        else if (!strcmp(cmd, "off")) midi3(0x80, a, 0);
        else if (!strcmp(cmd, "cc")) midi3(0xB0, a, b);
        else if (!strcmp(cmd, "pat")) { if (m->midi) m->midi(0xAF, a, b); }
        else if (!strcmp(cmd, "pc")) { if (m->midi) m->midi(0xC0, a, 0); }
        else if (!strcmp(cmd, "rt")) { if (m->midi) m->midi(a, 0, 0); }
        else if (!strcmp(cmd, "play")) { if (play_fn) play_fn(a, got > 3 ? b : 100u); }
        else if (!strcmp(cmd, "wd") && (m->flags & HB_F_DATA)) {   /* the text: the rest of the line after IDX */
            uint8_t pl[HB_DATA_MAX];
            uint32_t n = 0;
            const char *t = strstr(line, "wd");
            t += 2; while (*t == ' ') t++; while (*t && *t != ' ') t++; while (*t == ' ') t++;
            if (a == 255u) { pl[n++] = 'w'; }
            else { pl[n++] = 'W'; pl[n++] = (uint8_t)a; while (*t && *t != '\n' && n + 1u < sizeof pl) pl[n++] = (uint8_t)*t++; pl[n++] = 0; }
            printf("data %c%s: %d\n", pl[0], a == 255u ? "" : " ", m->data(pl, n));
        }
        else if (!strcmp(cmd, "clk")) { clk_every = a ? 44100.0 * 60.0 / (a * 24.0) : 0; clk_next = frames; }
        else if (!strcmp(cmd, "kd")) m->ui(HB_EV_KEY_DOWN | a, got > 3 ? (int32_t)b : 0);
        else if (!strcmp(cmd, "ku")) m->ui(HB_EV_KEY_UP | a, 0);
        else if (!strcmp(cmd, "bd")) m->ui(HB_EV_BTN_DOWN | a, 0);
        else if (!strcmp(cmd, "bu")) m->ui(HB_EV_BTN_UP | a, 0);
        else if (!strcmp(cmd, "enc")) m->ui(HB_EV_ENC | a, (int32_t)(int)b);
        else if (!strcmp(cmd, "shot")) { m->draw(0); shot(argv[1], t); }
        else fprintf(stderr, "? %s", line);
    }
    m->release();
    fseek(wav, 0, SEEK_SET);
    wav_header(wav, frames);
    fclose(wav);
    stats_json(argv[1], frames, 0);
    printf("%s: %.2f s, peak %d (%.1f dBFS), %d samples over full scale, render worst %.3f ms avg %.3f ms a block (host)\n",
           wavname, frames / 44100.0, peak, peak ? 20 * __builtin_log10(peak / 32767.0) : -120.0, clipped, worst,
           nblocks ? total / nblocks : 0);
    return 0;
}
