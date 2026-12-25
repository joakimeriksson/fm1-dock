/*
 * kr55_tables.c - flash-resident tables for the Krypton library.
 *
 * The sine quadrant and the soft-clip curve follow the shared fixed-point DSP
 * layer's one-shared-table policy. The rhythm patterns are stored as
 * active-low ROM step bytes, exactly as the mask ROM holds them.
 *
 * The sine table stores only the first quadrant, as a file-scope `const`
 * array. The full period is rebuilt once, on the first context creation, into
 * a table shared by every context and voice; no context carries a copy.
 *
 * The stored values are exact: every entry equals
 *
 *     floor(32767 * sin(2*pi*i/1024) + 0.5)      for i = 0..256
 *
 * (round-half-up, the same convention the test harness uses). The peak at
 * index 256 is exactly 32767. Mirroring and negation reproduce the remaining
 * quadrants.
 *
 * Regenerate the table with: python3 tools/gen_sine_table.py
 */

#include <stdlib.h>

#include "kr55_internal.h"

const int16_t kr55_sine_quad1[KR55_SINE_QUAD_SIZE] = {
         0,    201,    402,    603,    804,   1005,   1206,   1407,
      1608,   1809,   2009,   2210,   2410,   2611,   2811,   3012,
      3212,   3412,   3612,   3811,   4011,   4210,   4410,   4609,
      4808,   5007,   5205,   5404,   5602,   5800,   5998,   6195,
      6393,   6590,   6786,   6983,   7179,   7375,   7571,   7767,
      7962,   8157,   8351,   8545,   8739,   8933,   9126,   9319,
      9512,   9704,   9896,  10087,  10278,  10469,  10659,  10849,
     11039,  11228,  11417,  11605,  11793,  11980,  12167,  12353,
     12539,  12725,  12910,  13094,  13279,  13462,  13645,  13828,
     14010,  14191,  14372,  14553,  14732,  14912,  15090,  15269,
     15446,  15623,  15800,  15976,  16151,  16325,  16499,  16673,
     16846,  17018,  17189,  17360,  17530,  17700,  17869,  18037,
     18204,  18371,  18537,  18703,  18868,  19032,  19195,  19357,
     19519,  19680,  19841,  20000,  20159,  20317,  20475,  20631,
     20787,  20942,  21096,  21250,  21403,  21554,  21705,  21856,
     22005,  22154,  22301,  22448,  22594,  22739,  22884,  23027,
     23170,  23311,  23452,  23592,  23731,  23870,  24007,  24143,
     24279,  24413,  24547,  24680,  24811,  24942,  25072,  25201,
     25329,  25456,  25582,  25708,  25832,  25955,  26077,  26198,
     26319,  26438,  26556,  26674,  26790,  26905,  27019,  27133,
     27245,  27356,  27466,  27575,  27683,  27790,  27896,  28001,
     28105,  28208,  28310,  28411,  28510,  28609,  28706,  28803,
     28898,  28992,  29085,  29177,  29268,  29358,  29447,  29534,
     29621,  29706,  29791,  29874,  29956,  30037,  30117,  30195,
     30273,  30349,  30424,  30498,  30571,  30643,  30714,  30783,
     30852,  30919,  30985,  31050,  31113,  31176,  31237,  31297,
     31356,  31414,  31470,  31526,  31580,  31633,  31685,  31736,
     31785,  31833,  31880,  31926,  31971,  32014,  32057,  32098,
     32137,  32176,  32213,  32250,  32285,  32318,  32351,  32382,
     32412,  32441,  32469,  32495,  32521,  32545,  32567,  32589,
     32609,  32628,  32646,  32663,  32678,  32692,  32705,  32717,
     32728,  32737,  32745,  32752,  32757,  32761,  32765,  32766,
     32767,
};

int16_t *kr55_sine = 0;

static void rebuild_sine(int16_t *table)
{
    unsigned int i;

    for (i = 0u; i <= 256u; i++) {
        table[i] = kr55_sine_quad1[i];
    }
    for (i = 257u; i <= 511u; i++) {
        table[i] = kr55_sine_quad1[512u - i];
    }
    for (i = 512u; i <= 767u; i++) {
        table[i] = (int16_t)-kr55_sine_quad1[i - 512u];
    }
    for (i = 768u; i < KR55_SINE_TABLE_SIZE; i++) {
        table[i] = (int16_t)-kr55_sine_quad1[1024u - i];
    }
    /* One extra slot mirrors entry 0, so an interpolating lookup can read
     * table[index + 1] without a wrap mask at index 1023. */
    table[KR55_SINE_TABLE_SIZE] = table[0];
}

/* Linear interpolation over the stored table. `phase` is 28-bit, so the top
 * ten bits select the entry and the low 18 bits are the fraction. The table
 * holds Q15 values, so the interpolation rounds back to Q15. The steepest
 * step is 201, so the 32-bit product with the fraction stays well inside an
 * int32_t. When the rebuilt table is present, the extra slot at
 * KR55_SINE_TABLE_SIZE mirrors entry 0, so the second read needs no wrap
 * mask and the lookup skips the per-entry kr55_sine_at checks. The flash
 * quadrant remains the fallback when the allocation failed. */
int16_t kr55_sine_interp(uint32_t phase)
{
    uint32_t index = (phase >> 18) & 0x3FFu;
    uint32_t frac = phase & 0x3FFFFu;
    int32_t a;
    int32_t b;
    int32_t d;

    if (kr55_sine != 0) {
        const int16_t *table = kr55_sine;

        a = table[index];
        b = table[index + 1u];
    } else {
        a = kr55_sine_at(index);
        b = kr55_sine_at((index + 1u) & 0x3FFu);
    }

    d = (b - a) * (int32_t)frac;

    return (int16_t)(a + ((d + (1 << 17)) >> 18));
}

void kr55_sine_init(void)
{
    static int initialized = 0;
    int16_t *table;

    if (initialized) {
        return;
    }
    initialized = 1;

    table = (int16_t *)malloc(((size_t)KR55_SINE_TABLE_SIZE + 1u) *
                              sizeof(int16_t));
    if (table == 0) {
        /* The quadrant in flash is bit-exact with the full table, so the
         * lookups fall back to it and the library still works. */
        return;
    }

    /* The table is filled before it is published: a second thread that
     * creates a context while this one is building must not find a
     * half-written table. */
    rebuild_sine(table);
    kr55_sine = table;
}

/* Soft-clip transfer curve. Entry i corresponds to u = -1 + 2*i/255 and
 * stores softclip(3*u) / 10 in Q31, where softclip(x) = x*(27 + x^2) /
 * (27 + 9*x^2). The engine multiplies by 10 after the lookup to restore the
 * +/-10 saturation range.
 *
 * The curve is exactly odd, and the lookup always takes the magnitude and
 * applies the sign afterwards, so only the non-negative half (entries
 * 128..255) is computed. Entry 127 is the negated entry 128 and is rebuilt on
 * the fly. The table is built once at library start from the cubic in exact
 * integer arithmetic, so it costs RAM instead of a flash image. The formula
 * with x = (6*i - 765) / 255 gives
 *
 *     f = n*(27*255^2 + n^2) / (255*(27*255^2 + 9*n^2)),  n = 6*i - 765
 *
 * and the stored value is round(f * (2^31 - 1)). The largest intermediate is
 * about 3.8e18, inside int64_t. */
int32_t kr55_softclip_half[KR55_SOFTCLIP_HALF_SIZE];

void kr55_softclip_init(void)
{
    static int initialized = 0;
    unsigned int i;

    if (initialized) {
        return;
    }

    for (i = 128u; i <= 255u; i++) {
        int64_t n = (int64_t)(6u * i) - 765;
        int64_t d2 = 255 * 255;
        int64_t num = n * (27 * d2 + n * n);
        int64_t den = 255 * (27 * d2 + 9 * n * n);
        int64_t value = (num * (int64_t)INT32_MAX + den / 2) / den;

        kr55_softclip_half[i - 128u] = (value > INT32_MAX)
                                           ? INT32_MAX
                                           : (int32_t)value;
    }
    /* The table is filled before the flag is set: as with the sine table, a
     * second context creation must not find a half-written table. */
    initialized = 1;
}


/* Tom body shaper table: the light clip curve over [0, 1] with 16 segments,
 * holding 10*f(x) in Q12. The tom body reaches the clip at unity drive and
 * its envelope keeps |x| <= 1, so the generic +/-3 range, the x/3 reciprocal
 * and the x10 restore are unnecessary. Interpolating in Q12 and shifting to
 * Q31 returns the same 10*f units as kr55_softclip_q31. The 17 int16 entries
 * (34 bytes) are const, so they live in flash. The largest value (31858) fits
 * int16_t. The inline lookup lives in kr55_internal.h. */
const int16_t kr55_softclip_tom_table[17] = {
    0, 2557, 5096, 7601, 10054, 12441, 14749, 16965,
    19080, 21086, 22978, 24753, 26408, 27944, 29363, 30666,
    31858,
};


/* Waltz, group 1 variations A/B/C (3/4, 24 steps). A 3/4 bar uses 12 of the
 * 16 steps in each physical ROM bar; the step counter skips addresses 23-20
 * and 7-4, so the musical order is 31-24, 19-16, 15-12, 11-8, 3-0. The arrays
 * below are stored in that order. */

/* All rhythm ROM images packed back-to-back exactly as the mask ROM holds
 * them. The pattern table stores a 16-bit byte offset into this image
 * instead of a pointer, which keeps an entry to four bytes and removes
 * the per-array alignment padding. The offsets below carry the old array
 * names, so the pattern table still reads as a list of ROM images. */
#define KR55_ROM_BYTES 1944u

const uint8_t kr55_rom[KR55_ROM_BYTES] = {
    0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xff, 0xff, 0xfa, 0xff, 0xff, 0xff,
    0xf9, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xff, 0xff, 0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xff, 0xfb,
    0xf9, 0xff, 0xff, 0xff, 0xfa, 0xff, 0xfd, 0xff, 0xfb, 0xff, 0xff, 0xfb, 0xf8, 0xff, 0xff, 0xff,
    0xf2, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf7, 0xff,
    0xf5, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xfc, 0xff, 0xbd, 0xff, 0xfc, 0xff, 0xdd, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xfc, 0xff, 0xfc, 0xff, 0xfe, 0xff, 0xfd, 0xff, 0xbe, 0xbf, 0xbf, 0xbf,
    0xff, 0xff, 0xff, 0xff, 0xde, 0xdf, 0xdd, 0xdf, 0xf6, 0xff, 0xf7, 0xff, 0xf7, 0xff, 0x77, 0xff,
    0xf7, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf7, 0xff, 0x77, 0xff, 0xf7, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf7, 0xf7,
    0xf7, 0xff, 0xf5, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xfa, 0xff, 0xfb, 0xff, 0xfb, 0xff, 0xf9, 0xff,
    0xfb, 0xff, 0xfa, 0xff, 0xfa, 0xff, 0xfb, 0xfb, 0xfb, 0xff, 0xf9, 0xff, 0xfb, 0xff, 0xfa, 0xff,
    0xf6, 0xff, 0xb5, 0xbd, 0xb5, 0xff, 0xd5, 0xff, 0xd5, 0xff, 0xd4, 0xff, 0xb4, 0xff, 0xb5, 0xff,
    0xb5, 0xff, 0xd5, 0xff, 0xd5, 0xff, 0xd4, 0xff, 0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xff, 0xfb,
    0xf9, 0xff, 0xff, 0xff, 0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xff, 0xff, 0x72, 0xff, 0xd7, 0xff,
    0xb7, 0xff, 0x32, 0xff, 0xd7, 0xff, 0xf7, 0xff, 0x72, 0xff, 0xb7, 0xff, 0x32, 0xbf, 0xb7, 0xbf,
    0xf6, 0xff, 0xf7, 0xff, 0xf7, 0xff, 0xf4, 0xff, 0xf7, 0xff, 0xf7, 0xff, 0xf4, 0xf7, 0xe7, 0xf7,
    0xf4, 0xf7, 0xe7, 0xf7, 0xf6, 0xff, 0xe7, 0xff, 0xf6, 0xff, 0xe7, 0xff, 0xf6, 0xff, 0xe7, 0xff,
    0xf4, 0xfd, 0xa5, 0xbd, 0x96, 0x9f, 0xc7, 0xdf, 0x76, 0xff, 0xf7, 0xff, 0x37, 0xff, 0xf6, 0xff,
    0x76, 0xff, 0xb7, 0xff, 0x56, 0xff, 0xd7, 0xff, 0x76, 0xff, 0xf7, 0xff, 0x37, 0xff, 0x56, 0xff,
    0x76, 0xff, 0xb7, 0xff, 0x56, 0xff, 0x57, 0xff, 0x36, 0xff, 0xf7, 0xf7, 0xf7, 0xff, 0x37, 0xff,
    0xb6, 0xff, 0xf7, 0xff, 0x56, 0xff, 0xd7, 0xff, 0xb6, 0xff, 0xf7, 0xf7, 0x77, 0xff, 0xb7, 0xff,
    0x36, 0xff, 0xf7, 0xff, 0xd6, 0xff, 0x97, 0xff, 0x56, 0xff, 0xb7, 0xff, 0xf7, 0xff, 0x37, 0xff,
    0xd6, 0xff, 0xb7, 0xff, 0x56, 0xff, 0xb7, 0xff, 0xd6, 0xff, 0xb7, 0xff, 0x77, 0xff, 0xb7, 0xff,
    0x56, 0xff, 0xb7, 0xff, 0xd6, 0xff, 0xb7, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf7, 0xff, 0xd7, 0xff,
    0x10, 0xb2, 0xff, 0xb2, 0x10, 0xff, 0xd0, 0xff, 0xfc, 0xff, 0xff, 0xfc, 0xff, 0xff, 0xfc, 0xff,
    0xb8, 0xff, 0xff, 0x98, 0xff, 0xff, 0xd8, 0xff, 0xfa, 0xff, 0xfb, 0xff, 0x7b, 0xff, 0xfa, 0xff,
    0xfa, 0xff, 0xfb, 0xff, 0x7b, 0xff, 0xfb, 0xff, 0xfa, 0xff, 0xfa, 0xff, 0x7b, 0xff, 0xfa, 0xff,
    0xfa, 0xff, 0xfb, 0xff, 0x7b, 0xff, 0xfa, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0x77, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0x77, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0x77, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0x77, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf7, 0xf7, 0xf5, 0xff, 0xf6, 0xf7,
    0xf6, 0xff, 0xf7, 0xf7, 0xf5, 0xff, 0xf6, 0xf7, 0xf6, 0xff, 0xf7, 0xf7, 0xf5, 0xff, 0xf6, 0xf7,
    0xf6, 0xff, 0xf7, 0xf7, 0xf5, 0xf7, 0xe6, 0xff, 0x7f, 0xff, 0xff, 0xff, 0x7f, 0xff, 0xff, 0xff,
    0x76, 0xf7, 0xe7, 0xff, 0xf4, 0xfd, 0xfd, 0xfd, 0xf6, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xd7, 0xff, 0xd5, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf7, 0xfe, 0xf5, 0xff, 0xf7, 0xff,
    0xf7, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf6, 0xfe, 0xf5, 0xff, 0xf7, 0xff,
    0xf7, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xe6, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf7, 0xfe,
    0xf6, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xf6, 0xff,
    0xf7, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0x76, 0xff, 0xf7, 0xff, 0x7d, 0xff, 0xf6, 0xff,
    0x7e, 0xff, 0xf7, 0xfe, 0x7d, 0xff, 0xf6, 0xff, 0x7e, 0xff, 0xf7, 0xff, 0x7d, 0xff, 0xf6, 0xff,
    0x7e, 0xff, 0xe6, 0xff, 0x75, 0xff, 0xe6, 0xff, 0xfc, 0xfd, 0xff, 0xfd, 0xbe, 0xbf, 0xff, 0xbf,
    0xdc, 0xdd, 0xff, 0xfd, 0xde, 0xfe, 0xfc, 0xde, 0xf4, 0xfd, 0xe5, 0xfd, 0xb6, 0xbf, 0xa7, 0xbf,
    0xd6, 0xdf, 0xc7, 0xdf, 0xf6, 0xfe, 0xe4, 0xfe, 0xf2, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xff, 0xff,
    0xfb, 0xff, 0xfe, 0xff, 0xf9, 0xff, 0xfe, 0xff, 0xfb, 0xff, 0xfe, 0xff, 0xf9, 0xff, 0xfe, 0xff,
    0xfb, 0xff, 0xfe, 0xff, 0xf9, 0xff, 0xe6, 0xff, 0xf6, 0xff, 0xe7, 0xff, 0xf5, 0xff, 0xe7, 0xff,
    0xf6, 0xff, 0xe6, 0xff, 0xf5, 0xff, 0xe7, 0xff, 0xf7, 0xff, 0xe6, 0xff, 0xf5, 0xff, 0xe6, 0xff,
    0xf7, 0xff, 0xe6, 0xff, 0xf5, 0xff, 0xe6, 0xff, 0xf6, 0xff, 0xf7, 0xf7, 0xf5, 0xff, 0xf7, 0xf7,
    0xf6, 0xff, 0xf6, 0xf7, 0xf5, 0xff, 0xf7, 0xf7, 0xf6, 0xff, 0xf7, 0xf7, 0xf5, 0xff, 0xf7, 0xf7,
    0xf6, 0xe7, 0xfe, 0xf7, 0xf5, 0xe7, 0xfe, 0xf7, 0xfe, 0xff, 0xff, 0xff, 0xfe, 0xff, 0xff, 0xff,
    0xfe, 0xff, 0xe7, 0xff, 0xf4, 0xfd, 0xdf, 0xdf, 0xf6, 0xff, 0xe7, 0xff, 0xf4, 0xfd, 0xe7, 0xfd,
    0xf6, 0xfd, 0xc7, 0xdf, 0xf4, 0xfd, 0xc7, 0xdf, 0xf6, 0xf7, 0xf7, 0xf6, 0xf5, 0xf7, 0xf6, 0xf7,
    0xf7, 0xf7, 0xf6, 0xf7, 0xf5, 0xf7, 0xf6, 0xf7, 0xf6, 0xf7, 0xf7, 0xf6, 0xf5, 0xf7, 0xf6, 0xf7,
    0xf6, 0xe6, 0xff, 0xf7, 0xf4, 0xe6, 0xff, 0xf7, 0xf6, 0xff, 0xf7, 0xf6, 0xf5, 0xff, 0xf7, 0xf7,
    0xf6, 0xff, 0xf6, 0xf6, 0xf5, 0xff, 0xf7, 0xf6, 0xf6, 0xff, 0xf7, 0xf6, 0xf5, 0xff, 0xf7, 0xf7,
    0xf6, 0xe7, 0xfe, 0xf6, 0xf5, 0xe6, 0xff, 0xf6, 0x76, 0xf7, 0xe7, 0xff, 0x74, 0xf7, 0xe7, 0xff,
    0x76, 0xf7, 0xe7, 0xff, 0x74, 0xd7, 0xe7, 0xff, 0x76, 0xf7, 0xe7, 0xff, 0x74, 0xf7, 0xe7, 0xff,
    0x76, 0xf7, 0xe7, 0xff, 0x75, 0xd6, 0xe7, 0x7e, 0xfe, 0xff, 0xff, 0xff, 0xfe, 0xff, 0xff, 0xff,
    0xfc, 0xff, 0xff, 0xfe, 0xfc, 0xff, 0xfd, 0xfc, 0xfc, 0xfd, 0xfb, 0xff, 0xfc, 0xfd, 0xfb, 0xff,
    0xbc, 0xbd, 0xfb, 0xff, 0xdc, 0xff, 0xdd, 0xdc, 0xfe, 0xff, 0xfd, 0xff, 0xfe, 0xff, 0xfd, 0xff,
    0xfe, 0xff, 0xfd, 0xff, 0xfe, 0xff, 0xfd, 0xff, 0xfe, 0xff, 0xfd, 0xff, 0xfe, 0xff, 0xfd, 0xff,
    0xfe, 0xff, 0xfd, 0xfd, 0xfd, 0xff, 0xfc, 0xff, 0xf6, 0xff, 0xff, 0xf7, 0xf4, 0xff, 0xff, 0xf7,
    0xf6, 0xff, 0xff, 0xf7, 0xf4, 0xff, 0xff, 0xf7, 0xf6, 0xff, 0xff, 0xf7, 0xf4, 0xff, 0xff, 0xf7,
    0xf6, 0xff, 0xff, 0xf7, 0xf4, 0xff, 0xff, 0xf7, 0xf6, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xf5, 0xff,
    0xf6, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xf5, 0xff,
    0xf6, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xf5, 0xff, 0xfc, 0xff, 0xff, 0xff, 0xfc, 0xff, 0xff, 0xfd,
    0xfc, 0xff, 0xfd, 0xff, 0xfc, 0xff, 0xfd, 0xff, 0xfc, 0xff, 0xfd, 0xff, 0xfc, 0xfd, 0xfd, 0xfd,
    0xff, 0xff, 0xfc, 0xff, 0xfc, 0xff, 0xff, 0xff, 0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xfb, 0xff,
    0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xfb, 0xff, 0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xfb, 0xff,
    0xfa, 0xff, 0xff, 0xff, 0xf9, 0xff, 0xfb, 0xff, 0xfa, 0xff, 0xff, 0xff, 0x7a, 0xff, 0xfb, 0xff,
    0xfa, 0xff, 0xff, 0xff, 0xda, 0xff, 0xdb, 0xff, 0xfa, 0xff, 0xff, 0xff, 0x7a, 0xff, 0xfb, 0xff,
    0xfa, 0xff, 0xff, 0xff, 0xda, 0xff, 0xdb, 0xff, 0xf2, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xf7, 0xff,
    0xf2, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf2, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xf7, 0xff,
    0xf2, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0x7f, 0xff, 0xff, 0xff, 0x7f, 0xff, 0xff, 0xff,
    0x7f, 0xff, 0xff, 0xff, 0x7d, 0xff, 0xfb, 0xff, 0xfa, 0xfd, 0xff, 0xff, 0xf8, 0xff, 0xf9, 0xff,
    0xfa, 0xfd, 0xfd, 0xff, 0xfa, 0xdd, 0xd9, 0xff, 0xb6, 0xff, 0xf7, 0xff, 0xf7, 0xff, 0xb6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xb7, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xb7, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xb7, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xb6, 0xff, 0xf7, 0xff, 0xb7, 0xff, 0xf6, 0xff,
    0xb6, 0xff, 0xb7, 0xff, 0xf7, 0xff, 0xb6, 0xff, 0xf6, 0xff, 0xb7, 0xff, 0xf7, 0xff, 0xb6, 0xff,
    0xf6, 0xff, 0xb7, 0xff, 0xb7, 0xff, 0xf6, 0xff, 0x36, 0xff, 0xf7, 0xbf, 0x77, 0xff, 0xb6, 0xff,
    0x76, 0xff, 0xb7, 0xff, 0x57, 0xbf, 0xd6, 0xff, 0x36, 0xff, 0xf7, 0xbf, 0x77, 0xff, 0xb6, 0xff,
    0x76, 0xe7, 0xb7, 0xff, 0x57, 0xa7, 0xd6, 0xff, 0xbe, 0xff, 0xff, 0xff, 0xbf, 0xff, 0xff, 0xff,
    0xbf, 0xff, 0xbf, 0xff, 0xff, 0xff, 0x9e, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xb5, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0x94, 0xff, 0x94, 0xff, 0xe6, 0xff, 0x72, 0xff, 0xf7, 0xff, 0x73, 0xff, 0x76, 0xff,
    0x72, 0xff, 0xf7, 0xff, 0x53, 0xff, 0x56, 0xff, 0x72, 0xff, 0xf7, 0xff, 0x73, 0xff, 0x76, 0xff,
    0x72, 0xff, 0xf7, 0xff, 0x53, 0xff, 0x56, 0xff, 0x76, 0xff, 0xf7, 0xff, 0x33, 0xff, 0xd6, 0xff,
    0x76, 0xff, 0x77, 0xff, 0x97, 0xff, 0x56, 0xff, 0xf6, 0xff, 0x33, 0xff, 0xf7, 0xff, 0x56, 0xff,
    0x76, 0xff, 0x77, 0xff, 0x16, 0xff, 0xd6, 0xff, 0x34, 0xff, 0xf7, 0xff, 0x37, 0xff, 0xf4, 0xff,
    0x54, 0xff, 0xd7, 0xff, 0xb7, 0xff, 0xf4, 0xff, 0xf6, 0xff, 0x35, 0xff, 0xf7, 0xff, 0x34, 0xff,
    0x54, 0xff, 0x57, 0xff, 0x37, 0xff, 0xb6, 0xff, 0x1e, 0xff, 0xff, 0xff, 0x1e, 0xff, 0xff, 0xff,
    0x1e, 0xff, 0xff, 0xff, 0x1e, 0xff, 0xfe, 0xff, 0x76, 0xff, 0xf5, 0xff, 0x75, 0xff, 0xf4, 0xff,
    0x74, 0xff, 0x57, 0xff, 0x56, 0xff, 0xd6, 0xff, 0xf6, 0xff, 0xf7, 0xf7, 0xf7, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf7, 0xf7, 0xf7, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xff, 0xff,
    0xf6, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xf4, 0xff, 0xf6, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xff, 0xff,
    0xf6, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xf4, 0xff, 0xf6, 0xff, 0xff, 0xff, 0xff, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xff, 0xff, 0xf4, 0xff, 0xff, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xff, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xff, 0xff, 0xf4, 0xff, 0xff, 0xff, 0xf0, 0xff, 0xff, 0xff, 0xf0, 0xff, 0xff, 0xf0,
    0xf0, 0xff, 0xf0, 0xff, 0xf0, 0xff, 0xf0, 0xff, 0xfe, 0xff, 0xf5, 0xf5, 0xfe, 0xff, 0xf5, 0xf5,
    0xfe, 0xff, 0xf5, 0xff, 0xf4, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf6, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xf5, 0xff, 0xf6, 0xff, 0xfa, 0xff, 0xfb, 0xfb, 0xf9, 0xff, 0xf8, 0xff,
    0xfa, 0xff, 0xfb, 0xff, 0xf9, 0xff, 0xfa, 0xff, 0xfa, 0xff, 0xfb, 0xfb, 0xf9, 0xff, 0xf8, 0xff,
    0xfa, 0xff, 0xfb, 0xff, 0xf9, 0xff, 0xfa, 0xff, 0xf6, 0xff, 0xe7, 0xff, 0xf4, 0xff, 0xe7, 0xff,
    0xf6, 0xff, 0xe6, 0xff, 0xf5, 0xff, 0xe6, 0xff, 0xf6, 0xff, 0xe7, 0xff, 0xf4, 0xff, 0xe7, 0xff,
    0xf6, 0xff, 0xe6, 0xff, 0xf5, 0xff, 0xe6, 0xff, 0xfe, 0xff, 0xff, 0xff, 0xfe, 0xff, 0xff, 0xff,
    0xbe, 0xbf, 0xdf, 0xff, 0xfc, 0xff, 0xfd, 0xfd, 0xf6, 0xff, 0xe7, 0xff, 0xf5, 0xff, 0xe6, 0xff,
    0xf4, 0xff, 0xe5, 0xff, 0xf5, 0xfd, 0xe6, 0xfd, 0xf6, 0xf7, 0xf7, 0xf7, 0xf5, 0xf7, 0xf7, 0xf6,
    0xf6, 0xf7, 0xf6, 0xf7, 0xf5, 0xf7, 0xf7, 0xf6, 0xf6, 0xf7, 0xf7, 0xf7, 0xf5, 0xf7, 0xf7, 0xf6,
    0xf6, 0xe7, 0xfe, 0xf6, 0xf5, 0xe6, 0xff, 0xf6, 0xf6, 0xff, 0xfb, 0xfe, 0xf4, 0xff, 0xfb, 0xff,
    0xf6, 0xff, 0xfb, 0xfe, 0xf5, 0xfe, 0xfb, 0xff, 0xf6, 0xff, 0xfb, 0xfe, 0xf4, 0xff, 0xfb, 0xff,
    0xf6, 0xff, 0xfb, 0xfe, 0xf5, 0xfe, 0xfb, 0xfe, 0x76, 0xf7, 0xe7, 0xf6, 0x74, 0xf7, 0xe7, 0xf7,
    0x76, 0xf7, 0xe7, 0xf6, 0x54, 0xd7, 0xe7, 0xf6, 0x76, 0xf7, 0xe7, 0xf6, 0x74, 0xf7, 0xe7, 0xf7,
    0x76, 0xf7, 0xe7, 0x76, 0xd4, 0x57, 0x67, 0xf6, 0xf4, 0xf5, 0xe7, 0xff, 0xb6, 0xb7, 0xe7, 0xff,
    0xd6, 0xd7, 0xe7, 0xff, 0xf4, 0xf7, 0xe5, 0xfd, 0xf4, 0xfd, 0xc7, 0xff, 0xf4, 0xfd, 0xc7, 0xff,
    0xf4, 0xfd, 0xc7, 0xff, 0xf4, 0xfd, 0xe5, 0xfd, 0xf6, 0xf7, 0xf7, 0xf7, 0xf4, 0xf7, 0xf7, 0xf7,
    0xf6, 0xf7, 0xf7, 0xf7, 0xf4, 0xf7, 0xe7, 0xff, 0xf6, 0xf7, 0xf7, 0xf7, 0xf4, 0xf7, 0xf7, 0xf7,
    0xf6, 0xf7, 0xf7, 0xf7, 0xf4, 0xf7, 0xe7, 0xff, 0xf6, 0xf7, 0xe7, 0xff, 0xf4, 0xf7, 0xe7, 0xff,
    0xf6, 0xf7, 0xe7, 0xff, 0xf4, 0xf7, 0xe7, 0xff, 0xf6, 0xf7, 0xe7, 0xff, 0xf4, 0xf7, 0xe7, 0xff,
    0xf6, 0xf7, 0xe7, 0xff, 0xf4, 0xf7, 0xe7, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf4, 0xff, 0xf7, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xf4, 0xff, 0xf7, 0xff, 0xf6, 0xff, 0xf7, 0xff, 0xf4, 0xff, 0xf7, 0xff,
    0xf6, 0xff, 0xf7, 0xff, 0xf4, 0xff, 0xf7, 0xff, 0xfe, 0xff, 0xbf, 0xff, 0xfe, 0xff, 0x9f, 0xff,
    0xfc, 0xfd, 0xfd, 0xff, 0xfc, 0xff, 0xfd, 0xfd, 0xf6, 0xff, 0xe7, 0xff, 0xf4, 0xbf, 0xe7, 0xfd,
    0xf4, 0xdf, 0xe7, 0xfd, 0xd6, 0xdf, 0xe5, 0xdf,
};

enum kr55_rom_offset {
    kr55_waltz_rom = 0u,
    kr55_jazz_waltz_rom = 24u,
    kr55_rock_waltz_rom = 48u,
    kr55_waltz_intro_rom = 72u,
    kr55_waltz_fill_rom = 88u,
    kr55_ballad1_rom = 104u,
    kr55_ballad2_rom = 128u,
    kr55_ballad3_rom = 152u,
    kr55_ballad_intro_rom = 176u,
    kr55_ballad_fill_rom = 188u,
    kr55_54_1_rom = 200u,
    kr55_54_2_rom = 220u,
    kr55_54_3_rom = 240u,
    kr55_54_intro_rom = 260u,
    kr55_mambo_rom = 280u,
    kr55_rumba_rom = 312u,
    kr55_beguine_rom = 344u,
    kr55_mambo_intro_rom = 376u,
    kr55_mambo_fill_rom = 392u,
    kr55_pops1_rom = 408u,
    kr55_pops2_rom = 440u,
    kr55_pops3_rom = 472u,
    kr55_pops_intro_rom = 504u,
    kr55_pops_fill_rom = 520u,
    kr55_rock4_rom = 536u,
    kr55_rock5_rom = 568u,
    kr55_rock6_rom = 600u,
    kr55_rock456_intro_rom = 632u,
    kr55_rock456_fill_rom = 648u,
    kr55_rock10_rom = 664u,
    kr55_rock11_rom = 696u,
    kr55_rock12_rom = 728u,
    kr55_rock10_11_12_intro_rom = 760u,
    kr55_rock10_11_12_fill_rom = 776u,
    kr55_disco4_rom = 792u,
    kr55_disco5_rom = 824u,
    kr55_disco6_rom = 856u,
    kr55_disco456_intro_rom = 888u,
    kr55_disco456_fill_rom = 904u,
    kr55_fox_trot1_rom = 920u,
    kr55_shuffle2_rom = 952u,
    kr55_march3_rom = 984u,
    kr55_fox_shuffle_march_intro_rom = 1016u,
    kr55_fox_shuffle_march_fill_rom = 1032u,
    kr55_swing1_rom = 1048u,
    kr55_swing2_rom = 1080u,
    kr55_swing3_rom = 1112u,
    kr55_swing_intro_rom = 1144u,
    kr55_swing_fill_rom = 1160u,
    kr55_bossanova1_rom = 1176u,
    kr55_bossanova2_rom = 1208u,
    kr55_bossanova3_rom = 1240u,
    kr55_bossanova_intro_rom = 1272u,
    kr55_bossanova_fill_rom = 1288u,
    kr55_cha_cha_rom = 1304u,
    kr55_samba_rom = 1336u,
    kr55_afro_rom = 1368u,
    kr55_cha_cha_samba_afro_intro_rom = 1400u,
    kr55_cha_cha_samba_afro_fill_rom = 1416u,
    kr55_enka_rom = 1432u,
    kr55_tango_rom = 1464u,
    kr55_habanera_rom = 1496u,
    kr55_enka_tango_habanera_intro_rom = 1528u,
    kr55_enka_tango_habanera_fill_rom = 1544u,
    kr55_rock1_rom = 1560u,
    kr55_rock2_rom = 1592u,
    kr55_rock3_rom = 1624u,
    kr55_rock123_intro_rom = 1656u,
    kr55_rock123_fill_rom = 1672u,
    kr55_rock7_rom = 1688u,
    kr55_rock8_rom = 1720u,
    kr55_rock9_rom = 1752u,
    kr55_rock789_intro_rom = 1784u,
    kr55_rock789_fill_rom = 1800u,
    kr55_disco1_rom = 1816u,
    kr55_disco2_rom = 1848u,
    kr55_disco3_rom = 1880u,
    kr55_disco123_intro_rom = 1912u,
    kr55_disco123_fill_rom = 1928u,
};

/* Pattern IDs, one per entry in the pattern table. */
enum kr55_pattern_id {
    kr55_pattern_waltz = 0,
    kr55_pattern_jazz_waltz = 1,
    kr55_pattern_rock_waltz = 2,
    kr55_pattern_waltz_intro = 3,
    kr55_pattern_waltz_fill = 4,
    kr55_pattern_ballad1 = 5,
    kr55_pattern_ballad2 = 6,
    kr55_pattern_ballad3 = 7,
    kr55_pattern_ballad_intro = 8,
    kr55_pattern_ballad_fill = 9,
    kr55_pattern_54_1 = 10,
    kr55_pattern_54_2 = 11,
    kr55_pattern_54_3 = 12,
    kr55_pattern_54_intro = 13,
    kr55_pattern_mambo = 14,
    kr55_pattern_rumba = 15,
    kr55_pattern_beguine = 16,
    kr55_pattern_mambo_intro = 17,
    kr55_pattern_mambo_fill = 18,
    kr55_pattern_pops1 = 19,
    kr55_pattern_pops2 = 20,
    kr55_pattern_pops3 = 21,
    kr55_pattern_pops_intro = 22,
    kr55_pattern_pops_fill = 23,
    kr55_pattern_rock4 = 24,
    kr55_pattern_rock5 = 25,
    kr55_pattern_rock6 = 26,
    kr55_pattern_rock456_intro = 27,
    kr55_pattern_rock456_fill = 28,
    kr55_pattern_rock10 = 29,
    kr55_pattern_rock11 = 30,
    kr55_pattern_rock12 = 31,
    kr55_pattern_rock10_11_12_intro = 32,
    kr55_pattern_rock10_11_12_fill = 33,
    kr55_pattern_disco4 = 34,
    kr55_pattern_disco5 = 35,
    kr55_pattern_disco6 = 36,
    kr55_pattern_disco456_intro = 37,
    kr55_pattern_disco456_fill = 38,
    kr55_pattern_fox_trot1 = 39,
    kr55_pattern_shuffle2 = 40,
    kr55_pattern_march3 = 41,
    kr55_pattern_fox_shuffle_march_intro = 42,
    kr55_pattern_fox_shuffle_march_fill = 43,
    kr55_pattern_swing1 = 44,
    kr55_pattern_swing2 = 45,
    kr55_pattern_swing3 = 46,
    kr55_pattern_swing_intro = 47,
    kr55_pattern_swing_fill = 48,
    kr55_pattern_bossanova1 = 49,
    kr55_pattern_bossanova2 = 50,
    kr55_pattern_bossanova3 = 51,
    kr55_pattern_bossanova_intro = 52,
    kr55_pattern_bossanova_fill = 53,
    kr55_pattern_cha_cha = 54,
    kr55_pattern_samba = 55,
    kr55_pattern_afro = 56,
    kr55_pattern_cha_cha_samba_afro_intro = 57,
    kr55_pattern_cha_cha_samba_afro_fill = 58,
    kr55_pattern_enka = 59,
    kr55_pattern_tango = 60,
    kr55_pattern_habanera = 61,
    kr55_pattern_enka_tango_habanera_intro = 62,
    kr55_pattern_enka_tango_habanera_fill = 63,
    kr55_pattern_rock1 = 64,
    kr55_pattern_rock2 = 65,
    kr55_pattern_rock3 = 66,
    kr55_pattern_rock123_intro = 67,
    kr55_pattern_rock123_fill = 68,
    kr55_pattern_rock7 = 69,
    kr55_pattern_rock8 = 70,
    kr55_pattern_rock9 = 71,
    kr55_pattern_rock789_intro = 72,
    kr55_pattern_rock789_fill = 73,
    kr55_pattern_disco1 = 74,
    kr55_pattern_disco2 = 75,
    kr55_pattern_disco3 = 76,
    kr55_pattern_disco123_intro = 77,
    kr55_pattern_disco123_fill = 78,
};

static const struct kr55_pattern kr55_pattern_table[] = {
    [kr55_pattern_waltz] = { 24u, kr55_waltz_rom },
    [kr55_pattern_jazz_waltz] = { 24u, kr55_jazz_waltz_rom },
    [kr55_pattern_rock_waltz] = { 24u, kr55_rock_waltz_rom },
    [kr55_pattern_waltz_intro] = { 16u, kr55_waltz_intro_rom },
    [kr55_pattern_waltz_fill] = { 16u, kr55_waltz_fill_rom },
    [kr55_pattern_ballad1] = { 24u, kr55_ballad1_rom },
    [kr55_pattern_ballad2] = { 24u, kr55_ballad2_rom },
    [kr55_pattern_ballad3] = { 24u, kr55_ballad3_rom },
    [kr55_pattern_ballad_intro] = { 12u, kr55_ballad_intro_rom },
    [kr55_pattern_ballad_fill] = { 12u, kr55_ballad_fill_rom },
    [kr55_pattern_54_1] = { 20u, kr55_54_1_rom },
    [kr55_pattern_54_2] = { 20u, kr55_54_2_rom },
    [kr55_pattern_54_3] = { 20u, kr55_54_3_rom },
    [kr55_pattern_54_intro] = { 20u, kr55_54_intro_rom },
    [kr55_pattern_mambo] = { KR55_PATTERN_MAX_STEPS, kr55_mambo_rom },
    [kr55_pattern_rumba] = { KR55_PATTERN_MAX_STEPS, kr55_rumba_rom },
    [kr55_pattern_beguine] = { KR55_PATTERN_MAX_STEPS, kr55_beguine_rom },
    [kr55_pattern_mambo_intro] = { 16u, kr55_mambo_intro_rom },
    [kr55_pattern_mambo_fill] = { 16u, kr55_mambo_fill_rom },
    [kr55_pattern_pops1] = { KR55_PATTERN_MAX_STEPS, kr55_pops1_rom },
    [kr55_pattern_pops2] = { KR55_PATTERN_MAX_STEPS, kr55_pops2_rom },
    [kr55_pattern_pops3] = { KR55_PATTERN_MAX_STEPS, kr55_pops3_rom },
    [kr55_pattern_pops_intro] = { 16u, kr55_pops_intro_rom },
    [kr55_pattern_pops_fill] = { 16u, kr55_pops_fill_rom },
    [kr55_pattern_rock4] = { KR55_PATTERN_MAX_STEPS, kr55_rock4_rom },
    [kr55_pattern_rock5] = { KR55_PATTERN_MAX_STEPS, kr55_rock5_rom },
    [kr55_pattern_rock6] = { KR55_PATTERN_MAX_STEPS, kr55_rock6_rom },
    [kr55_pattern_rock456_intro] = { 16u, kr55_rock456_intro_rom },
    [kr55_pattern_rock456_fill] = { 16u, kr55_rock456_fill_rom },
    [kr55_pattern_rock10] = { KR55_PATTERN_MAX_STEPS, kr55_rock10_rom },
    [kr55_pattern_rock11] = { KR55_PATTERN_MAX_STEPS, kr55_rock11_rom },
    [kr55_pattern_rock12] = { KR55_PATTERN_MAX_STEPS, kr55_rock12_rom },
    [kr55_pattern_rock10_11_12_intro] = { 16u, kr55_rock10_11_12_intro_rom },
    [kr55_pattern_rock10_11_12_fill] = { 16u, kr55_rock10_11_12_fill_rom },
    [kr55_pattern_disco4] = { KR55_PATTERN_MAX_STEPS, kr55_disco4_rom },
    [kr55_pattern_disco5] = { KR55_PATTERN_MAX_STEPS, kr55_disco5_rom },
    [kr55_pattern_disco6] = { KR55_PATTERN_MAX_STEPS, kr55_disco6_rom },
    [kr55_pattern_disco456_intro] = { 16u, kr55_disco456_intro_rom },
    [kr55_pattern_disco456_fill] = { 16u, kr55_disco456_fill_rom },
    [kr55_pattern_fox_trot1] = { KR55_PATTERN_MAX_STEPS, kr55_fox_trot1_rom },
    [kr55_pattern_shuffle2] = { KR55_PATTERN_MAX_STEPS, kr55_shuffle2_rom },
    [kr55_pattern_march3] = { KR55_PATTERN_MAX_STEPS, kr55_march3_rom },
    [kr55_pattern_fox_shuffle_march_intro] = { 16u, kr55_fox_shuffle_march_intro_rom },
    [kr55_pattern_fox_shuffle_march_fill] = { 16u, kr55_fox_shuffle_march_fill_rom },
    [kr55_pattern_swing1] = { KR55_PATTERN_MAX_STEPS, kr55_swing1_rom },
    [kr55_pattern_swing2] = { KR55_PATTERN_MAX_STEPS, kr55_swing2_rom },
    [kr55_pattern_swing3] = { KR55_PATTERN_MAX_STEPS, kr55_swing3_rom },
    [kr55_pattern_swing_intro] = { 16u, kr55_swing_intro_rom },
    [kr55_pattern_swing_fill] = { 16u, kr55_swing_fill_rom },
    [kr55_pattern_bossanova1] = { KR55_PATTERN_MAX_STEPS, kr55_bossanova1_rom },
    [kr55_pattern_bossanova2] = { KR55_PATTERN_MAX_STEPS, kr55_bossanova2_rom },
    [kr55_pattern_bossanova3] = { KR55_PATTERN_MAX_STEPS, kr55_bossanova3_rom },
    [kr55_pattern_bossanova_intro] = { 16u, kr55_bossanova_intro_rom },
    [kr55_pattern_bossanova_fill] = { 16u, kr55_bossanova_fill_rom },
    [kr55_pattern_cha_cha] = { KR55_PATTERN_MAX_STEPS, kr55_cha_cha_rom },
    [kr55_pattern_samba] = { KR55_PATTERN_MAX_STEPS, kr55_samba_rom },
    [kr55_pattern_afro] = { KR55_PATTERN_MAX_STEPS, kr55_afro_rom },
    [kr55_pattern_cha_cha_samba_afro_intro] = { 16u, kr55_cha_cha_samba_afro_intro_rom },
    [kr55_pattern_cha_cha_samba_afro_fill] = { 16u, kr55_cha_cha_samba_afro_fill_rom },
    [kr55_pattern_enka] = { KR55_PATTERN_MAX_STEPS, kr55_enka_rom },
    [kr55_pattern_tango] = { KR55_PATTERN_MAX_STEPS, kr55_tango_rom },
    [kr55_pattern_habanera] = { KR55_PATTERN_MAX_STEPS, kr55_habanera_rom },
    [kr55_pattern_enka_tango_habanera_intro] = { 16u, kr55_enka_tango_habanera_intro_rom },
    [kr55_pattern_enka_tango_habanera_fill] = { 16u, kr55_enka_tango_habanera_fill_rom },
    [kr55_pattern_rock1] = { KR55_PATTERN_MAX_STEPS, kr55_rock1_rom },
    [kr55_pattern_rock2] = { KR55_PATTERN_MAX_STEPS, kr55_rock2_rom },
    [kr55_pattern_rock3] = { KR55_PATTERN_MAX_STEPS, kr55_rock3_rom },
    [kr55_pattern_rock123_intro] = { 16u, kr55_rock123_intro_rom },
    [kr55_pattern_rock123_fill] = { 16u, kr55_rock123_fill_rom },
    [kr55_pattern_rock7] = { KR55_PATTERN_MAX_STEPS, kr55_rock7_rom },
    [kr55_pattern_rock8] = { KR55_PATTERN_MAX_STEPS, kr55_rock8_rom },
    [kr55_pattern_rock9] = { KR55_PATTERN_MAX_STEPS, kr55_rock9_rom },
    [kr55_pattern_rock789_intro] = { 16u, kr55_rock789_intro_rom },
    [kr55_pattern_rock789_fill] = { 16u, kr55_rock789_fill_rom },
    [kr55_pattern_disco1] = { KR55_PATTERN_MAX_STEPS, kr55_disco1_rom },
    [kr55_pattern_disco2] = { KR55_PATTERN_MAX_STEPS, kr55_disco2_rom },
    [kr55_pattern_disco3] = { KR55_PATTERN_MAX_STEPS, kr55_disco3_rom },
    [kr55_pattern_disco123_intro] = { 16u, kr55_disco123_intro_rom },
    [kr55_pattern_disco123_fill] = { 16u, kr55_disco123_fill_rom },
};
/* Bank indices into the stored table. The public krypton_variation values are
 * a button bitmask (A=1, B=2, C=4), so they are not usable as array subscripts
 * directly. */
enum { KR55_BANK_A = 0, KR55_BANK_B = 1, KR55_BANK_C = 2 };

static const uint8_t kr55_patterns
    [KRYPTON_RHYTHM_GROUP_COUNT][KRYPTON_VARIATION_COUNT] = {
        [KRYPTON_GROUP_1_WALTZ][KR55_BANK_A] = kr55_pattern_waltz,
        [KRYPTON_GROUP_1_WALTZ][KR55_BANK_B] = kr55_pattern_jazz_waltz,
        [KRYPTON_GROUP_1_WALTZ][KR55_BANK_C] = kr55_pattern_rock_waltz,
        [KRYPTON_GROUP_2_BALLAD][KR55_BANK_A] = kr55_pattern_ballad1,
        [KRYPTON_GROUP_2_BALLAD][KR55_BANK_B] = kr55_pattern_ballad2,
        [KRYPTON_GROUP_2_BALLAD][KR55_BANK_C] = kr55_pattern_ballad3,
        [KRYPTON_GROUP_3_5_4][KR55_BANK_A] = kr55_pattern_54_1,
        [KRYPTON_GROUP_3_5_4][KR55_BANK_B] = kr55_pattern_54_2,
        [KRYPTON_GROUP_3_5_4][KR55_BANK_C] = kr55_pattern_54_3,
        [KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE][KR55_BANK_A] =
            kr55_pattern_mambo,
        [KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE][KR55_BANK_B] =
            kr55_pattern_rumba,
        [KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE][KR55_BANK_C] =
            kr55_pattern_beguine,
        [KRYPTON_GROUP_5_POPS][KR55_BANK_A] = kr55_pattern_pops1,
        [KRYPTON_GROUP_5_POPS][KR55_BANK_B] = kr55_pattern_pops2,
        [KRYPTON_GROUP_5_POPS][KR55_BANK_C] = kr55_pattern_pops3,
        [KRYPTON_GROUP_6_ROCK_4_5_6][KR55_BANK_A] = kr55_pattern_rock4,
        [KRYPTON_GROUP_6_ROCK_4_5_6][KR55_BANK_B] = kr55_pattern_rock5,
        [KRYPTON_GROUP_6_ROCK_4_5_6][KR55_BANK_C] = kr55_pattern_rock6,
        [KRYPTON_GROUP_7_ROCK_10_11_12][KR55_BANK_A] =
            kr55_pattern_rock10,
        [KRYPTON_GROUP_7_ROCK_10_11_12][KR55_BANK_B] =
            kr55_pattern_rock11,
        [KRYPTON_GROUP_7_ROCK_10_11_12][KR55_BANK_C] =
            kr55_pattern_rock12,
        [KRYPTON_GROUP_8_DISCO_4_5_6][KR55_BANK_A] =
            kr55_pattern_disco4,
        [KRYPTON_GROUP_8_DISCO_4_5_6][KR55_BANK_B] =
            kr55_pattern_disco5,
        [KRYPTON_GROUP_8_DISCO_4_5_6][KR55_BANK_C] =
            kr55_pattern_disco6,
        [KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH][KR55_BANK_A] =
            kr55_pattern_fox_trot1,
        [KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH][KR55_BANK_B] =
            kr55_pattern_shuffle2,
        [KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH][KR55_BANK_C] =
            kr55_pattern_march3,
        [KRYPTON_GROUP_10_SWING][KR55_BANK_A] = kr55_pattern_swing1,
        [KRYPTON_GROUP_10_SWING][KR55_BANK_B] = kr55_pattern_swing2,
        [KRYPTON_GROUP_10_SWING][KR55_BANK_C] = kr55_pattern_swing3,
        [KRYPTON_GROUP_11_BOSSANOVA][KR55_BANK_A] =
            kr55_pattern_bossanova1,
        [KRYPTON_GROUP_11_BOSSANOVA][KR55_BANK_B] =
            kr55_pattern_bossanova2,
        [KRYPTON_GROUP_11_BOSSANOVA][KR55_BANK_C] =
            kr55_pattern_bossanova3,
        [KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO][KR55_BANK_A] =
            kr55_pattern_cha_cha,
        [KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO][KR55_BANK_B] =
            kr55_pattern_samba,
        [KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO][KR55_BANK_C] =
            kr55_pattern_afro,
        [KRYPTON_GROUP_13_ENKA_TANGO_HABANERA][KR55_BANK_A] =
            kr55_pattern_enka,
        [KRYPTON_GROUP_13_ENKA_TANGO_HABANERA][KR55_BANK_B] =
            kr55_pattern_tango,
        [KRYPTON_GROUP_13_ENKA_TANGO_HABANERA][KR55_BANK_C] =
            kr55_pattern_habanera,
        [KRYPTON_GROUP_14_ROCK_1_2_3][KR55_BANK_A] =
            kr55_pattern_rock1,
        [KRYPTON_GROUP_14_ROCK_1_2_3][KR55_BANK_B] =
            kr55_pattern_rock2,
        [KRYPTON_GROUP_14_ROCK_1_2_3][KR55_BANK_C] =
            kr55_pattern_rock3,
        [KRYPTON_GROUP_15_ROCK_7_8_9][KR55_BANK_A] =
            kr55_pattern_rock7,
        [KRYPTON_GROUP_15_ROCK_7_8_9][KR55_BANK_B] =
            kr55_pattern_rock8,
        [KRYPTON_GROUP_15_ROCK_7_8_9][KR55_BANK_C] =
            kr55_pattern_rock9,
        [KRYPTON_GROUP_16_DISCO_1_2_3][KR55_BANK_A] =
            kr55_pattern_disco1,
        [KRYPTON_GROUP_16_DISCO_1_2_3][KR55_BANK_B] =
            kr55_pattern_disco2,
        [KRYPTON_GROUP_16_DISCO_1_2_3][KR55_BANK_C] =
            kr55_pattern_disco3
    };

static const uint8_t kr55_intro_patterns
    [KRYPTON_RHYTHM_GROUP_COUNT] = {
        [KRYPTON_GROUP_1_WALTZ] = kr55_pattern_waltz_intro,
        [KRYPTON_GROUP_2_BALLAD] = kr55_pattern_ballad_intro,
        [KRYPTON_GROUP_3_5_4] = kr55_pattern_54_intro,
        [KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE] = kr55_pattern_mambo_intro,
        [KRYPTON_GROUP_5_POPS] = kr55_pattern_pops_intro,
        [KRYPTON_GROUP_6_ROCK_4_5_6] = kr55_pattern_rock456_intro,
        [KRYPTON_GROUP_7_ROCK_10_11_12] = kr55_pattern_rock10_11_12_intro,
        [KRYPTON_GROUP_8_DISCO_4_5_6] = kr55_pattern_disco456_intro,
        [KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH] =
            kr55_pattern_fox_shuffle_march_intro,
        [KRYPTON_GROUP_10_SWING] = kr55_pattern_swing_intro,
        [KRYPTON_GROUP_11_BOSSANOVA] = kr55_pattern_bossanova_intro,
        [KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO] =
            kr55_pattern_cha_cha_samba_afro_intro,
        [KRYPTON_GROUP_13_ENKA_TANGO_HABANERA] =
            kr55_pattern_enka_tango_habanera_intro,
        [KRYPTON_GROUP_14_ROCK_1_2_3] = kr55_pattern_rock123_intro,
        [KRYPTON_GROUP_15_ROCK_7_8_9] = kr55_pattern_rock789_intro,
        [KRYPTON_GROUP_16_DISCO_1_2_3] = kr55_pattern_disco123_intro
    };

static const uint8_t kr55_fill_patterns
    [KRYPTON_RHYTHM_GROUP_COUNT] = {
        [KRYPTON_GROUP_1_WALTZ] = kr55_pattern_waltz_fill,
        [KRYPTON_GROUP_2_BALLAD] = kr55_pattern_ballad_fill,
        [KRYPTON_GROUP_3_5_4] = kr55_pattern_54_intro,
        [KRYPTON_GROUP_4_MAMBO_RUMBA_BEGUINE] = kr55_pattern_mambo_fill,
        [KRYPTON_GROUP_5_POPS] = kr55_pattern_pops_fill,
        [KRYPTON_GROUP_6_ROCK_4_5_6] = kr55_pattern_rock456_fill,
        [KRYPTON_GROUP_7_ROCK_10_11_12] = kr55_pattern_rock10_11_12_fill,
        [KRYPTON_GROUP_8_DISCO_4_5_6] = kr55_pattern_disco456_fill,
        [KRYPTON_GROUP_9_FOX_TROT_SHUFFLE_MARCH] =
            kr55_pattern_fox_shuffle_march_fill,
        [KRYPTON_GROUP_10_SWING] = kr55_pattern_swing_fill,
        [KRYPTON_GROUP_11_BOSSANOVA] = kr55_pattern_bossanova_fill,
        [KRYPTON_GROUP_12_CHA_CHA_SAMBA_AFRO] =
            kr55_pattern_cha_cha_samba_afro_fill,
        [KRYPTON_GROUP_13_ENKA_TANGO_HABANERA] =
            kr55_pattern_enka_tango_habanera_fill,
        [KRYPTON_GROUP_14_ROCK_1_2_3] = kr55_pattern_rock123_fill,
        [KRYPTON_GROUP_15_ROCK_7_8_9] = kr55_pattern_rock789_fill,
        [KRYPTON_GROUP_16_DISCO_1_2_3] = kr55_pattern_disco123_fill
    };

const struct kr55_pattern *kr55_pattern_lookup(uint8_t group, uint8_t variation)
{
    uint8_t bank;

    if (group >= (uint8_t)KRYPTON_RHYTHM_GROUP_COUNT) {
        return 0;
    }
    if (variation == (uint8_t)KRYPTON_VARIATION_A) {
        bank = KR55_BANK_A;
    } else if (variation == (uint8_t)KRYPTON_VARIATION_B) {
        bank = KR55_BANK_B;
    } else if (variation == (uint8_t)KRYPTON_VARIATION_C) {
        bank = KR55_BANK_C;
    } else {
        return 0;
    }

    return &kr55_pattern_table[kr55_patterns[group][bank]];
}

const struct kr55_pattern *kr55_pattern_intro(uint8_t group)
{
    if (group >= (uint8_t)KRYPTON_RHYTHM_GROUP_COUNT) {
        return 0;
    }
    return &kr55_pattern_table[kr55_intro_patterns[group]];
}

const struct kr55_pattern *kr55_pattern_fill(uint8_t group)
{
    if (group >= (uint8_t)KRYPTON_RHYTHM_GROUP_COUNT) {
        return 0;
    }
    return &kr55_pattern_table[kr55_fill_patterns[group]];
}
