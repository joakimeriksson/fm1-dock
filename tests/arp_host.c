/* SPDX-License-Identifier: GPL-3.0-only */
/* modules/arp2600's engine on this computer, for tests/arp_check.py: 16-bit mono raw renders.
 *   arp_host note PATCH MIDI OUT.raw      two seconds, the key held for one
 *   arp_host seq PATCH SEQ OUT.raw        eight seconds of a sequence
 *   arp_host sweep OUT.raw                noise through the ladder, the cutoff 10..90 in steps, 0.5 s each
 *   arp_host echo PATCH SEQ OUT.raw       as seq, through the host's echo (hb_echo.c: 1/8. of the tempo, 45 %, tone 50, send 35 %): stereo;
 *                                         only in a tree that has the echo (the processing section), else as seq
 *   arp_host edit s2|volume FROM TO       a held note edited, against the same note left alone, at 64 moments: prints the
 *                                         largest sample-to-sample step of their difference over 100 ms, how far it is
 *                                         then from a note played with TO from the start, and the note's peak
 *   arp_host play PATCH OUT.raw           arp_play: C3 0.5 s, LEGATO to G3 0.5 s, SLIDE to C4 0.5 s, released 0.5 s,
 *                                         C3 again plain 0.5 s, released 0.5 s, C3 ACCENT 0.5 s, released 0.5 s */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arp_engine.h"
#include "arp_presets.h"
#if __has_include("../firmware/src/hb_echo.c")
#include "../firmware/src/hb_echo.c"
#define HAS_ECHO 1
#else
#define HAS_ECHO 0
#endif

static arp_t a, b;
static int32_t blk[2 * 256];

static int32_t ecin[256], wet[2 * 256];
static int echo;
static void render(FILE *f, uint32_t frames)
{
    while (frames) {
        uint32_t n = frames > 256u ? 256u : frames, i;
        memset(blk, 0, sizeof blk);
        arp_render(&a, blk, n);
#if HAS_ECHO
        if (echo) {                             /* the host's order: the bass's send into the echo, the repeats beside the dry */
            memset(wet, 0, sizeof wet);
            for (i = 0; i < n; i++) ecin[i] = ((blk[2 * i] + blk[2 * i + 1]) >> 1) * 35 / 100;
            ec_run(ecin, wet, n);
            for (i = 0; i < 2u * n; i++) blk[i] += wet[i];
        }
#endif
        for (i = 0; i < n; i++) {
            int32_t v = blk[2 * i], w = blk[2 * i + 1];
            int16_t s = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v), r = (int16_t)(w > 32767 ? 32767 : w < -32767 ? -32767 : w);
            fwrite(&s, 2, 1, f);
            if (echo) fwrite(&r, 2, 1, f);
        }
        frames -= n;
    }
}

static int edit(int s2, int from, int to)
{
    static arp_t c;
    static int32_t o[2 * 4410], q[2 * 4410], r[2 * 4410];
    arp_patch_t p = ARP_PATCHES[9], p2;
    int32_t jump = 0, peak = 1, off = 0;
    int k, i;
    /* a smooth wave, so that what jumps is the edit: one triangle, the filter still */
    p.vco1_wave = ARP_TRI; p.vco1_lvl = 100; p.vco2_lvl = p.sub_lvl = p.noise_lvl = p.ring_lvl = 0;
    p.cutoff = 50; p.reso = p.env_amt = p.lfo_vcf = p.sh_vcf = p.lfo_pitch = p.lfo_pw = p.env_pitch = 0;
    p.a2 = p.d2 = 0; p.s2 = 100; p.volume = 60;
    if (s2) p.s2 = (uint8_t)from; else p.volume = (uint8_t)from;
    p2 = p;
    if (s2) p2.s2 = (uint8_t)to; else p2.volume = (uint8_t)to;
    arp_set_patch(&a, &p); arp_note_on(&a, 45, 100);
    arp_init(&c); arp_set_patch(&c, &p2); arp_note_on(&c, 45, 100);
    for (i = 0; i < 5; i++) { arp_render(&a, o, 4410); arp_render(&c, r, 4410); }
    for (k = 0; k < 64; k++) {
        arp_t a2 = a, c2 = c;
        int32_t d, was = 0;
        b = a;
        arp_set_patch(&b, &p2);
        memset(o, 0, sizeof o); memset(q, 0, sizeof q); memset(r, 0, sizeof r);
        arp_render(&a2, o, 4410); arp_render(&c2, r, 4410); arp_render(&b, q, 4410);
        for (i = 0; i < 4410; i++) {
            d = q[2 * i] - o[2 * i];            /* what the edit does: its largest step, sample to sample */
            if (abs(d - was) > jump) jump = abs(d - was);
            was = d;
            if (abs(o[2 * i]) > peak) peak = abs(o[2 * i]);
            if (abs(r[2 * i]) > peak) peak = abs(r[2 * i]);
            if (i >= 4000 && abs(q[2 * i] - r[2 * i]) > off) off = abs(q[2 * i] - r[2 * i]);
        }
        arp_render(&a, o, 29); arp_render(&c, r, 29);   /* the next moment */
    }
    printf("%d %d %d\n", (int)jump, (int)off, (int)peak);
    return 0;
}

int main(int argc, char **argv)
{
    FILE *f;
    if (argc < 3) return 2;
    arp_init(&a);
    if (!strcmp(argv[1], "edit") && argc > 4) return edit(argv[2][0] == 's', atoi(argv[3]), atoi(argv[4]));
    if (!strcmp(argv[1], "note")) {
        arp_set_patch(&a, &ARP_PATCHES[atoi(argv[2]) % ARP_N_PATCHES]);
        f = fopen(argv[4], "wb");
        arp_note_on(&a, (uint32_t)atoi(argv[3]), 100);
        render(f, ARP_SR);
        arp_note_off(&a, (uint32_t)atoi(argv[3]));
        render(f, ARP_SR);
    } else if (!strcmp(argv[1], "play")) {
        arp_set_patch(&a, &ARP_PATCHES[atoi(argv[2]) % ARP_N_PATCHES]);
        f = fopen(argv[3], "wb");
        arp_play(&a, 48, 0); render(f, ARP_SR / 2);
        arp_play(&a, 55, ARP_PLAY_LEGATO); render(f, ARP_SR / 2);
        arp_play(&a, 60, ARP_PLAY_SLIDE); render(f, ARP_SR / 2);
        arp_release(&a); render(f, ARP_SR / 2);
        arp_play(&a, 48, 0); render(f, ARP_SR / 2);
        arp_release(&a); render(f, ARP_SR / 2);
        arp_play(&a, 48, ARP_PLAY_ACCENT); render(f, ARP_SR / 2);
        arp_release(&a); render(f, ARP_SR / 2);
    } else if (!strcmp(argv[1], "seq") || !strcmp(argv[1], "echo")) {
        arp_set_patch(&a, &ARP_PATCHES[atoi(argv[2]) % ARP_N_PATCHES]);
        arp_set_seq(&a, &ARP_SEQS[atoi(argv[3]) % ARP_N_SEQS]);
#if HAS_ECHO
        if ((echo = argv[1][0] == 'e') != 0) { ec_clear(); ec_prep(ec_div_ms(3, a.seq.tempo), 45, 50); }
#endif
        f = fopen(argv[4], "wb");
        arp_run(&a, 1);
        render(f, 8 * ARP_SR);
    } else {
        arp_patch_t p = ARP_PATCHES[0];
        uint32_t c;
        p.vco1_lvl = p.vco2_lvl = p.sub_lvl = 0;
        p.noise_lvl = 100;
        p.reso = 0;
        p.env_amt = 0;
        p.kbd = 0;
        p.drive = 20;
        p.a2 = 0; p.s2 = 100; p.r2 = 50;
        f = fopen(argv[2], "wb");
        for (c = 10; c <= 90; c += 20) {
            p.cutoff = (uint8_t)c;
            arp_set_patch(&a, &p);
            if (c == 10) arp_note_on(&a, 60, 100);
            render(f, ARP_SR / 2);
        }
    }
    fclose(f);
    return 0;
}
