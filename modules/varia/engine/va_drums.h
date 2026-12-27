/* SPDX-License-Identifier: GPL-3.0-only */
/* VARIA DRUMS: a synthesized drum kit, 16 instruments, no samples. Each instrument has 2..5 TYPES (a recipe for one
 * of three generators) and 9 parameters; 8 preset kits set them all. One voice an instrument (a new hit retriggers
 * it, the old one faded out over ~1.5 ms: no click); the closed hat chokes the open one. Single precision,
 * va_math.h's functions, rendered a block at a time into a stereo bus through the kit's CHARACTER (a compressor that
 * glues the hits, then a soft saturation that is also the bus's limiter) and its LEVEL.
 *
 * The generators (va_drums.c: what each type sets):
 *   DRUM   a sine with an exponential pitch sweep, an amp decay, a click, a band-passed noise layer, drive
 *          (KICK, the toms, CONGA)
 *   SNARE  two tuned sine bodies and band-passed noise with their own decays; the noise as bursts 10 ms apart then a
 *          tail (CLAP); short and high (RIM, CLAVE)
 *   METAL  up to six square oscillators at inharmonic ratios and noise, band-passed and high-passed, a fast and a
 *          slow decay, an attack (the hats, CRASH, RIDE, COWBELL, TAMB, SHAKER)
 * The parameters, 0..127 (64: the type as it is made; LEVEL 100):
 *   TYPE   the recipe (0 .. vd_types() - 1)          TUNE   64 + semitones (40..88)
 *   DECAY  x 1/4 .. x 4                              CLICK  DRUM the click; SNARE the bodies' drop; METAL the attack
 *   TONE   DRUM the sweep's depth; SNARE, METAL the band's frequency
 *   NOISE  the noise against the tone (+-0.5)        DRIVE  x 1/4 .. x 4 into the voice's saturation
 *   LEVEL  (LEVEL / 100)^2                           PAN    64 centre, 0 left, 127 right */
#ifndef VA_DRUMS_H
#define VA_DRUMS_H
#include <stdint.h>

#define VD_N 16
/* in the pads' order: the SMK-37's pads send 36 + the instrument (bottom row 36..43, top row 44..51) */
enum { VD_KICK, VD_RIM, VD_SNARE, VD_CLAP, VD_CLAVE, VD_LTOM, VD_CHH, VD_CONGA,
       VD_SHAKER, VD_MTOM, VD_OHH, VD_COWBELL, VD_HTOM, VD_CRASH, VD_TAMB, VD_RIDE };
enum { VD_TYPE, VD_TUNE, VD_DECAY, VD_CLICK, VD_TONE, VD_NOISE, VD_DRIVE, VD_LEVEL, VD_PAN, VD_NP };
#define VD_MAGIC 0xD6u
#define VD_NKITS 8
typedef struct { uint8_t p[VD_N][VD_NP]; uint8_t level, character, map, magic; } vd_cfg_t;   /* map: 0 PADS, 1 GM */

typedef struct {
    float env, ke, e2, k2, pe, kp, at, kat;     /* the main decay, the second (bodies, click, fast part), sweep, attack */
    float ph, inc, ph2, inc2, dep;              /* the sines: phases (0..1), increments, the sweep's depth */
    uint32_t mph[6], minc[6];                   /* the square oscillators */
    float bc[4], bs[2], hc[4], hs[2];           /* the band-pass and the high-pass (state-variable, TPT) */
    float gl, gr, dc, last, mix, aux, kb, pre, nrm;   /* pan gains; the retrigger's fade; the balance; the drive */
    const void *rc;                             /* the recipe */
    uint16_t cnt, wait;                         /* wait: frames into the next block before it starts */
    uint8_t on, burst, knee;                    /* knee: the tone's decay past its knee (1 the body, 2 a snare's bodies) */
} vd_voice_t;

typedef struct {
    vd_voice_t v[VD_N];
    const vd_cfg_t *cfg;
    uint32_t rng;
    float genv;                                 /* the bus compressor's level */
    float bl[256], br[256];
} vd_kit_t;

extern const char vd_name[VD_N][7];
extern const char vd_kit_name[VD_NKITS][8];
int vd_types(int s);                            /* instrument s's types */
const char *vd_type_name(int s, int t);
void vd_kit_load(vd_cfg_t *c, int kit);         /* a preset kit (0: STANDARD, every type 0 as made) */
#define vd_defaults(c) vd_kit_load((c), 0)
int vd_cfg_ok(vd_cfg_t *c);                     /* 1: a kit's settings as saved (out-of-range values clamped) */
void vd_init(vd_kit_t *k, const vd_cfg_t *c);
int vd_sound(uint32_t note, uint32_t map);      /* the instrument a note plays, -1 none */
void vd_trigger(vd_kit_t *k, int s, uint32_t vel);   /* (vel 1..127) */
void vd_trigger_at(vd_kit_t *k, int s, uint32_t vel, uint32_t at);   /* at frames into the next block rendered */
void vd_stop(vd_kit_t *k);
int vd_active(const vd_kit_t *k);
void vd_render(vd_kit_t *k, float *L, float *R, int n);   /* adds n <= 256 frames */

#endif
