/* SPDX-License-Identifier: GPL-3.0-only */
/* LPC1 lives after the first NUL of each PKS2 phoneme row. Old players stop at
 * the NUL. Only read this in the pack's word reset, never in the audio callback. */
#ifndef VC_SONG_H
#define VC_SONG_H
#include <stdint.h>
#define VS_ROWS 24u
#define VS_WIDTH 48u
typedef struct {
    uint8_t bytes[VS_ROWS * (VS_WIDTH - 1u)];
    uint16_t at[VS_ROWS];
    uint8_t count[VS_ROWS];
} vc_song_t;

static void vs_clear(vc_song_t *s)
{
    for (unsigned i = 0; i < VS_ROWS; i++) s->count[i] = 0;
}

static int vs_read(vc_song_t *s, const char rows[VS_ROWS][VS_WIDTH], unsigned lines)
{
    uint8_t *b = s->bytes;
    unsigned n = 0, end, used = 0, crc = 65535u;
    vs_clear(s);
    if (!lines || lines > VS_ROWS) return 0;
    for (unsigned i = 0; i < VS_ROWS; i++) {
        unsigned j = 0;
        while (j < VS_WIDTH && rows[i][j]) j++;
        if (j == VS_WIDTH) return 0;
        while (++j < VS_WIDTH) b[n++] = (uint8_t)rows[i][j];
    }
    if (n < 8 || b[0] != 'L' || b[1] != 'P' || b[2] != 'C' || b[3] != '1') return 0;
    end = 8u + b[4] + (b[5] << 8);
    if (end > n) return 0;
    for (unsigned i = 8; i < end; i++) {
        crc ^= (unsigned)b[i] << 8;
        for (unsigned j = 0; j < 8; j++)
            crc = ((crc << 1) ^ ((crc & 0x8000u) ? 0x1021u : 0u)) & 65535u;
    }
    if (crc != (unsigned)b[6] + (b[7] << 8)) return 0;
    for (unsigned i = 8; i < end;) {
        if (end - i < 4) goto bad;
        unsigned mask = b[i] | (b[i+1] << 8) | (b[i+2] << 16);
        unsigned frames = b[i+3];
        i += 4;
        if (!mask || (mask >> lines) || (mask & used) || !frames || frames * 7u > end - i) goto bad;
        for (unsigned j = 0; j < lines; j++) if (mask & (1u << j)) {
            if (!rows[j][0]) goto bad;
            s->at[j] = (uint16_t)i;
            s->count[j] = (uint8_t)frames;
        }
        used |= mask;
        i += frames * 7u;
    }
    return used != 0;
bad:
    vs_clear(s);
    return 0;
}
#endif
