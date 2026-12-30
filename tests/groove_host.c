/* SPDX-License-Identifier: GPL-3.0-only */
/* tests/groove_test.py's: a song file played by tracker.c (-DUSE_TRACKER) or groove.c, each callback and MIDI message
 * with its frame, on stdout. argv: song, blocks, clock (0 our own, 1 MIDI clock), a script for groove.c's own parts */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef USE_TRACKER
#include "../modules/lib/tracker.c"
#define SONG tr_song
#define BEGIN tr_begin
#define STEP tr_step
#define RT tr_rt
#define FLUSH tr_flush
#else
#include "../modules/lib/groove.c"
#define SONG gr_song
#define BEGIN gr_begin
#define STEP gr_step
#define RT gr_rt
#define FLUSH gr_flush
#endif
static unsigned long at;
static void note(uint32_t t, uint32_t n, uint32_t v) { printf("%lu N %u %u %u\n", at, t, n, v); }
static void fx(uint32_t t, uint32_t c, uint32_t v) { printf("%lu F %u %u %u\n", at, t, c, v); }
static void tick(void) { printf("%lu T\n", at); }
static void midi(uint32_t a, uint32_t b, uint32_t c) { printf("%lu M %02x %u %u\n", at, a, b, c); }
#ifndef USE_TRACKER
static void rows_out(uint32_t sc, uint32_t t)   /* a scene's note clip: its id, how many use it, its rows */
{
    uint32_t id = gr_song.scene[sc].note[t];
    printf("%lu C %u %u %u %u", at, sc, t, id, gr_uses(id));
    for (uint32_t r = 0; id && r < GR_ROWS; r++) {
        const uint8_t *b = &gr_song.clip[id - 1u].b[r * 4u];
        if (b[0] | b[1] | b[2] | b[3]) printf(" %u:%u,%u,%u,%u", r, b[0], b[1], b[2], b[3]);
    }
    puts("");
}
static uint8_t z[40000];
static uint32_t zn, zr;
static void zput(uint32_t b) { z[zn++] = (uint8_t)b; }
static int zget(void) { return zr < zn ? z[zr++] : -1; }
static void ztrip(void)                         /* packed, unpacked: the same; cut short anywhere: refused */
{
    static gr_song_t was;
    uint32_t all;
    was = gr_song;
    gr_pack(zput);
    memset(&gr_song, 0xA5, sizeof gr_song);
    if (gr_unpack(zget) || memcmp(&was, &gr_song, sizeof was)) { puts("0 Z bad"); return; }
    for (all = zn, zn = 0; zn < all; zn++) { zr = 0; if (!gr_unpack(zget)) { puts("0 Z cut"); return; } }
    gr_song = was;
    puts("0 Z ok");
}
#endif
int main(int argc, char **argv)
{
    static hb_host_t h;
    static const tr_cb_t cb = {note, fx, tick, 0, 0, 0};
    static const uint8_t ch[5] = {0, 1, 2, 3, 9};
    unsigned long blocks = strtoul(argv[2], 0, 10), b;
    int ext = atoi(argv[3]);
    const char *script = argc > 4 ? argv[4] : "";
    FILE *f = fopen(argv[1], "rb");
    h.size = sizeof h;
    h.midi_send = (__typeof__(h.midi_send))midi;
#ifdef USE_TRACKER
    tr_init(&h, &cb, ch, 0);
#else
    gr_init(&h, &cb, ch);
#endif
    if (!f || fread(&SONG, 1, sizeof SONG, f) != sizeof SONG || fgetc(f) != EOF) return 2;
#ifdef USE_TRACKER
    if (ext) t_song = 1; else t_req = REQ_SONG;
#else
    if (gr_check()) return 3;
    if (ext) t_song = 1; else gr_play(0);
#endif
    if (ext) { RT(0xF8); RT(0xFA); }
    for (b = 0; b < blocks; b++) {
#ifndef USE_TRACKER
        { char k; unsigned long when; int v, n; const char *p = script;   /* "q100:3 t200:-2 s400:0" */
          while (sscanf(p, " %c%lu:%d%n", &k, &when, &v, &n) == 3) {
              if (when == b) { if (k == 'q') gr_queue((uint32_t)v); if (k == 't') gr_transpose(v); if (k == 's') gr_halt();
                               if (k == 'l') gr_loop_scene((uint32_t)v); if (k == 'e') gr_queue_song((uint32_t)v); if (k == 'm') gr_mute((uint32_t)v); if (k == 'z') ztrip();
                               if (k == 'p') gr_play((uint32_t)v);
                               if (k == 'k') { at = b * 256ul; printf("%lu K %u %d %d %d\n", at, gr_key((uint32_t)v >> 16, (uint32_t)v >> 8 & 255u, (uint32_t)v & 255u), v >> 16, v >> 8 & 255, v & 255); }
                               if (k == 'c') { at = b * 256ul; printf("%lu E %u\n", at, gr_empty((uint32_t)v >> 8, (uint32_t)v & 255u)); }
                               if (k == 'x') gr_key_end();
                               if (k == 'd') rows_out((uint32_t)v >> 8, (uint32_t)v & 255u); }
              p += n; } }
#else
        (void)script;
#endif
        if (ext && b % 4u == 0u) { at = b * 256ul; RT(0xF8); }
        BEGIN();
        for (uint32_t d = 0, k; d < 256u; d += k) { at = b * 256ul + d; k = STEP(256u - d); if (!k) return 4; }
        at = b * 256ul + 255u;
        FLUSH();
    }
    return 0;
}
