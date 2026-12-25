/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Jeremy-MW */
/* Host harness: compiles freeverb.c as is and drives it in 256-frame blocks.
 * usage: host in.raw(int16 stereo) out.raw [ROOM DAMP WIDTH MIX [FRAME K V]]
 * the optional last three: at FRAME, set value K to V (a knob turned during play) */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#define __attribute__(x)
#include FXSRC
int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb");
    long sz, frames, i, j;
    int16_t *in, *out;
    int32_t buf[512];
    uint32_t k;
    if (!f) return 1;
    fseek(f, 0, SEEK_END); sz = ftell(f); rewind(f);
    frames = sz / 4; in = malloc(sz); out = malloc(sz);
    if (fread(in, 1, sz, f) != (size_t)sz) return 1;
    fclose(f);
    hb_module.init();
    for (k = 0; k < hb_module.n_params; k++) {
        int32_t v = (int)k + 3 < argc ? atoi(argv[k + 3]) : hb_module.params[k].def;
        if (v < hb_module.params[k].min || v > hb_module.params[k].max) { fprintf(stderr, "param %u out of range\n", k); return 2; }
        hb_module.set(k, v);
    }
    for (i = 0; i < frames; i += 256) {
        long n = frames - i < 256 ? frames - i : 256;
        if (argc >= 10 && i == atol(argv[7])) hb_module.set((uint32_t)atoi(argv[8]), atoi(argv[9]));
        for (j = 0; j < 2 * n; j++) buf[j] = in[2 * i + j];
        hb_module.run(buf, (uint32_t)n);
        for (j = 0; j < 2 * n; j++) {
            if (buf[j] > 32767 || buf[j] < -32767) { fprintf(stderr, "OUT OF RANGE %d\n", buf[j]); return 3; }
            out[2 * i + j] = (int16_t)buf[j];
        }
    }
    f = fopen(argv[2], "wb"); fwrite(out, 1, sz, f); fclose(f);
    return 0;
}
